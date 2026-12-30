#include "check.hpp"
#include <gtest/gtest.h>
#include "core_internal.hpp"
#include "diagnostic_queue.hpp"
#include "fake_measure.hpp"
#include "fake_window.hpp"
#include "isoduo/appearance.hpp"
#include "renderer_recovery.hpp"
#include <vector>

using namespace isoduo;
using test::check;

namespace {
using Disposition = detail::HostSession::FrameDisposition;
using FrameOpportunity = detail::HostSession::FrameOpportunity;

struct Session {
    std::unique_ptr<Ui> owner = test::createUi();
    Ui& ui = *owner;
    detail::HostClaim claim{ui};
    test::FakeWindow window;
    test::FakeMeasure measure;
    ScrollState scroll;
    DrawingAreaHandle area = test::requireValue(ui.addDrawingArea({.id = "area", .label = u"Area"}));
    std::optional<DrawingAreaHandle> other;
    std::optional<SliderHandle> slider;
    std::optional<LabelHandle> label;
    std::optional<TextFieldHandle> field;
    std::function<void()> observeLayout;
    int areaHeight = 20;
    detail::HostSession host{window, claim, ui, webAppearance(), measure,
                            [this] {
        if (observeLayout) observeLayout();
        std::vector<layout::Node> items{layout::drawingArea(area, areaHeight)};
        if (other) items.push_back(layout::drawingArea(*other, 20));
        if (slider) items.push_back(layout::component(*slider));
        if (label) items.push_back(layout::component(*label));
        if (field) items.push_back(layout::component(*field));
        return layout::column(std::move(items), 0, 0);
    }, scroll};

    explicit Session(bool initiallyInvalid = false) {
        host.startClocks();
        check(bool(area.onDraw([](const DrawingEnvironment&) { return Result{}; })), "Install a drawing callback");
        if (initiallyInvalid) {
            other = test::requireValue(ui.addDrawingArea({.id = "missing", .label = u"Missing"}));
            check(bool(other->remove()), "Make the initial page invalid");
        }
        host.arrange();
        claim.state().onInvalidate([this] { host.invalidate(); });
    }
};

using FrameTimes = std::vector<detail::HostSession::Clock::time_point>;

void awaitPaintWithContinuation(Session& session, FrameTimes& calls) {
    const auto original = session.window.time;
    check(bool(session.area.onFrame([&](const FrameInfo& frame) {
        calls.push_back(frame.time);
        if (calls.size() != 1) return Result{};
        if (auto redraw = session.area.requestRedraw(); !redraw) return redraw;
        return session.area.requestFrame();
    })) && bool(session.area.requestFrame()), "Request a redraw and continuation");
    const auto dispatch = session.host.prepareFrame(false, false, FrameOpportunity::dispatch);
    check(dispatch.disposition == Disposition::awaitingPaint && dispatch.scheduleFrame &&
          calls == FrameTimes{original}, "Dispatch once and await paint with a pending continuation");
}

struct FakeRendererHost : detail::RendererRecovery::Host {
    struct Renderer : detail::Renderer {
        RendererCapabilities capabilities() const override { return {}; }
        void restoreAtlas(const std::vector<const detail::AtlasPage*>&) override {}
    };

    bool failRebuild = false;
    int resumes = 0;

    std::unique_ptr<detail::Renderer> createRenderer() override {
        if (failRebuild) {
            throw detail::StartupError{{StartupFailureKind::resource, {}, {}, u"Rebuild failed"}};
        }
        return std::make_unique<Renderer>();
    }
    std::vector<const detail::AtlasPage*> rendererAtlasPages() const override { return {}; }
    void closeAfterRendererFailure() override { check(false, "Recovery must stay explicit"); }
    void resumeAfterRendererRebuild() override { ++resumes; }
};

void prepareAcrossRendererFailure(bool observePause) {
    Session session;
    FakeRendererHost rendererHost;
    detail::DiagnosticQueue diagnostics{{}, &session.ui};
    detail::RendererRecovery recovery{rendererHost, session.host, session.claim, diagnostics, nullptr};
    recovery.initialize();

    FrameTimes calls;
    awaitPaintWithContinuation(session, calls);

    recovery.fail({{RendererFailureKind::deviceReset, 0, u"Renderer reset"}, {}});
    check(recovery.failed() && session.window.discardedFrames == 1, "Drop the frame on renderer failure");
    rendererHost.failRebuild = true;
    check(recovery.rebuild(false).status == Status::failed && recovery.failed() && rendererHost.resumes == 0,
          "A failed explicit rebuild leaves the renderer paused");
    check(session.area.onDraw([](const DrawingEnvironment&) { return Result{}; }).status == Status::rendererFailed,
          "A failed rebuild keeps the UI read-only");
    if (observePause) {
        const auto paused = session.host.prepareFrame(false, false, FrameOpportunity::paint);
        check(paused.disposition == Disposition::paused && !paused.scheduleFrame && calls.size() == 1,
              "Renderer failure suppresses handoff and frame callbacks");
    }
    rendererHost.failRebuild = false;
    session.window.time += std::chrono::seconds(1);
    check(bool(recovery.rebuild(false)) && !recovery.failed() && rendererHost.resumes == 1,
          "Explicit rebuild succeeds");
    if (observePause) {
        const auto hidden = session.host.prepareFrame(false, true, FrameOpportunity::paint);
        check(hidden.disposition == Disposition::paused && !hidden.scheduleFrame && calls.size() == 1,
              "A hidden window remains paused after the renderer recovers");
        session.window.time += std::chrono::seconds(1);
    }

    const auto paint = session.host.prepareFrame(false, false, FrameOpportunity::paint);
    check(paint.disposition == Disposition::draw && paint.time == session.window.time,
          "The first paint after rebuild hands off the preserved redraw at a fresh sample");
    check(calls.size() == 2 && calls.back() == session.window.time && !paint.scheduleFrame,
          "Only the outstanding continuation runs at the restored time");
    const auto idle = session.host.prepareFrame();
    check(idle.disposition == Disposition::complete && !idle.scheduleFrame && calls.size() == 2,
          "Recovered work is consumed once");
}

void rendererRebuildDiscardsUnfinishedTime() { prepareAcrossRendererFailure(false); }
void rendererRecoveryWaitsForVisibility() { prepareAcrossRendererFailure(true); }

enum class WindowPause { hidden, minimized, occluded };

void prepareAcrossWindowPause(WindowPause reason, bool cancel) {
    Session session;
    FrameTimes calls;
    awaitPaintWithContinuation(session, calls);

    const auto originalClient = session.window.client;
    if (reason == WindowPause::minimized) session.window.client = {0, 0, 1.f};
    if (reason == WindowPause::occluded) session.window.obscured = true;
    const auto paused = session.host.prepareFrame(false, reason == WindowPause::hidden, FrameOpportunity::paint);
    check(paused.disposition == Disposition::paused && !paused.scheduleFrame && calls.size() == 1,
          "Window pause suppresses handoff and callbacks");
    if (cancel) check(bool(session.area.cancelFrame()), "Cancel the continuation while paused");

    session.window.time += std::chrono::seconds(1);
    session.window.client = reason == WindowPause::minimized ? detail::ClientGeometry{480, 300, 2.f} : originalClient;
    session.window.obscured = false;
    const auto restored = session.host.prepareFrame(false, false, FrameOpportunity::paint);
    check(restored.disposition == Disposition::draw && restored.time == session.window.time && !restored.scheduleFrame,
          "Restore hands off the pending redraw with fresh time");
    if (cancel) check(calls.size() == 1, "The canceled continuation stays canceled after restore");
    else check(calls.size() == 2 && calls.back() == session.window.time,
               "Only the outstanding continuation runs, at the restored time");
    if (reason == WindowPause::minimized) {
        const auto& frame = session.host.frame();
        const auto* area = frame.find(session.area);
        check(area && area->bounds.h == 40 && frame.viewport.w == 480 && frame.viewport.h == 300,
              "The first restored frame reflects the current size and scale");
    }
    const auto idle = session.host.prepareFrame();
    check(idle.disposition == Disposition::complete && !idle.scheduleFrame && calls.size() == (cancel ? 1 : 2),
          "Restored work is consumed once");
}

void hiddenWindowResumesWithFreshTime() { prepareAcrossWindowPause(WindowPause::hidden, false); }
void minimizedWindowResumesWithCurrentGeometry() { prepareAcrossWindowPause(WindowPause::minimized, false); }
void occludedWindowResumesWithFreshTime() { prepareAcrossWindowPause(WindowPause::occluded, false); }
void cancelingDuringPauseKeepsRedraw() { prepareAcrossWindowPause(WindowPause::hidden, true); }

void redrawAndContinuationAreIndependent() {
    Session session;
    int calls = 0;
    check(bool(session.area.onFrame([&](const FrameInfo&) {
        if (++calls == 1) {
            if (auto redraw = session.area.requestRedraw(); !redraw) return redraw;
            return session.area.requestFrame();
        }
        return Result{};
    })), "Install a frame callback");
    check(bool(session.area.requestFrame()), "Request a frame");
    const auto first = session.host.prepareFrame();
    check(calls == 1, "The callback runs once during preparation");
    check(first.disposition == Disposition::draw && first.scheduleFrame, "Draw now and schedule a continuation");
    const auto second = session.host.prepareFrame();
    check(calls == 2, "The continuation runs in a later frame");
    check(second.disposition == Disposition::complete && !second.scheduleFrame,
          "The continuation completes without drawing or scheduling");
}

void deferredPaintKeepsRedrawAndContinuation() {
    using Opportunity = detail::HostSession::FrameOpportunity;
    Session session;
    int calls = 0;
    const auto sample = session.window.time;
    check(bool(session.area.onFrame([&](const FrameInfo& frame) {
        if (++calls == 1) {
            check(frame.time == sample, "Dispatch uses the original sample");
            if (auto redraw = session.area.requestRedraw(); !redraw) return redraw;
            return session.area.requestFrame();
        }
        check(frame.time == session.window.time, "The continuation samples its own time");
        return Result{};
    })) && bool(session.area.requestFrame()), "Request a split frame");
    const auto dispatch = session.host.prepareFrame(false, false, Opportunity::dispatch);
    check(dispatch.disposition == Disposition::awaitingPaint && dispatch.scheduleFrame && calls == 1,
          "Dispatch waits for paint independently of the continuation");
    session.window.time += std::chrono::milliseconds(200);
    const auto overdue = session.host.prepareFrame(false, false, Opportunity::dispatch);
    check(overdue.disposition == Disposition::awaitingPaint && overdue.scheduleFrame && calls == 1,
          "An overdue continuation waits for handoff");
    const auto paint = session.host.prepareFrame(true, false, Opportunity::paint);
    check(paint.disposition == Disposition::draw && paint.scheduleFrame && paint.time == sample && calls == 1,
          "Paint hands off the original frame without redispatching");
    const auto next = session.host.prepareFrame(false, false, Opportunity::dispatch);
    check(next.disposition == Disposition::complete && !next.scheduleFrame && calls == 2,
          "The continuation completes without drawing after handoff");
}
void delayedPaintUsesCurrentLayoutAndOriginalTime() {
    using Opportunity = detail::HostSession::FrameOpportunity;
    Session first;
    Session second;
    auto slider = test::requireValue(first.ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 5}));
    first.slider = slider;
    int volume = 45;
    check(bool(slider.connectSource({[&] { return volume; }, test::ignoreNotifications})) &&
          bool(slider.connectImmediate([&](const Change<SliderHandle>& change) {
              volume = change.value;
              return Result{};
          })), "Connect the slider");
    first.host.arrange();
    check(bool(slider.focus()) && bool(first.claim.state().keyDown({.key = Key::right})), "Start the transition");

    int firstCalls = 0;
    int secondCalls = 0;
    const auto sample = first.window.time;
    check(bool(first.area.onFrame([&](const FrameInfo& frame) {
        ++firstCalls;
        check(frame.time == sample, "The first environment dispatches at its own time");
        if (auto redraw = first.area.requestRedraw(); !redraw) return redraw;
        return first.area.requestFrame();
    })) && bool(first.area.requestFrame()), "Start the first environment's frame");
    check(first.host.prepareFrame(false, false, Opportunity::dispatch).disposition == Disposition::awaitingPaint,
          "The first environment waits for paint");

    first.window.time += std::chrono::milliseconds(200);
    first.window.client = {480, 300, 2.f};
    const auto added = test::requireValue(first.ui.addDrawingArea({.id = "added", .label = u"Added"}));
    first.other = added;
    check(bool(first.area.cancelFrame()), "Cancel just the continuation during the gap");
    second.window.time += std::chrono::seconds(2);
    check(bool(second.area.onFrame([&](const FrameInfo& frame) {
        ++secondCalls;
        check(frame.time == second.window.time, "The second environment samples its own clock");
        return second.area.requestRedraw();
    })) && bool(second.area.requestFrame()), "Start an independent frame");
    const auto independent = second.host.prepareFrame();
    check(independent.disposition == Disposition::draw && independent.time == second.window.time &&
          !independent.scheduleFrame && secondCalls == 1, "The second environment hands off while the first waits");

    std::optional<double> ratio;
    first.observeLayout = [&] { ratio = first.claim.state().sliderAnimatedRatio("volume"); };
    const auto paint = first.host.prepareFrame(false, false, Opportunity::paint);
    const auto& frame = first.host.frame();
    const auto* placement = frame.find(added);
    check(paint.disposition == Disposition::draw && paint.time == sample && firstCalls == 1,
          "Paint delivers the original redraw after the continuation is canceled");
    check(ratio == 0.45, "Delayed layout observes the original transition position");
    check(placement && placement->bounds.h == 40 && frame.viewport.w == 480 && frame.viewport.h == 300,
          "Paint lays out current content at the latest width, height, and scale");
    check(paint.scheduleFrame, "The transition still needs its endpoint");
    first.observeLayout = {};
    const auto endpoint = first.host.prepareFrame();
    check(endpoint.disposition == Disposition::draw && !endpoint.scheduleFrame &&
          firstCalls == 1 && secondCalls == 1, "The endpoint draws without running the canceled callback");
}
void callbacksCanContinueWithoutDrawing() {
    using namespace std::chrono_literals;
    Session session;
    int calls = 0;
    check(bool(session.area.onFrame([&](const FrameInfo&) {
        return ++calls < 3 ? session.area.requestFrame() : Result{};
    })) && bool(session.area.requestFrame()), "Start the callback sequence");
    for (int frame = 1; frame <= 3; ++frame) {
        const auto result = session.host.prepareFrame();
        check(calls == frame && result.disposition == Disposition::complete, "Run once without handing off for drawing");
        check(result.scheduleFrame == (frame < 3), "Schedule only while a continuation remains");
        if (frame < 3) {
            const auto due = session.window.time + 16ms;
            check(session.host.nextDeadline(false) == due && !session.host.animationDue(due - 1ms) &&
                  session.host.animationDue(due), "A callback-only frame advances the next unpaced deadline");
        } else {
            check(!session.host.nextDeadline(false), "The completed callback sequence leaves no deadline");
        }
        session.window.time += 16ms;
    }
    check(session.window.redraws == 0, "The callbacks asked the window for no redraws");
}

void requestsShareOneNondecreasingSample() {
    Session session;
    auto other = test::requireValue(session.ui.addDrawingArea({.id = "other", .label = u"Other"}));
    session.other = other;
    session.host.invalidateLayout();
    using Time = detail::HostSession::Clock::time_point;
    std::vector<std::pair<int, Time>> calls;
    const auto sample = session.window.time;
    check(bool(other.onFrame([&](const FrameInfo& frame) {
        calls.emplace_back(2, frame.time);
        if (calls.size() == 1) {
            session.window.time += std::chrono::milliseconds(1);
            return other.requestFrame();
        }
        return Result{};
    })), "Install the second area's callback");
    check(bool(session.area.onFrame([&](const FrameInfo& frame) {
        calls.emplace_back(1, frame.time);
        return Result{};
    })), "Install the first area's callback");
    check(bool(other.requestFrame()) && bool(session.area.requestFrame()), "Accept the requests in reverse page order");
    const auto first = session.host.prepareFrame();
    check(calls == std::vector<std::pair<int, Time>>{{2, sample}, {1, sample}},
          "The batch runs in acceptance order at one sampled time");
    check(first.disposition == Disposition::draw && first.scheduleFrame && first.time == sample,
          "New visibility requires drawing and the callback renewed its request");

    session.window.time = sample - std::chrono::milliseconds(1);
    const auto second = session.host.prepareFrame();
    check(calls.size() == 3 && calls.back() == std::pair{2, sample}, "The next frame can have the same time");
    check(second.disposition == Disposition::complete && !second.scheduleFrame,
          "The callback alone leaves the session idle");
}

void stoppedFrameLeavesIndependentSessionRunning() {
    Session stopped;
    Session independent;
    auto later = test::requireValue(stopped.ui.addDrawingArea({.id = "later"}));
    stopped.other = later;
    stopped.host.invalidateLayout();
    stopped.host.arrange();

    int laterCalls = 0, independentCalls = 0;
    bool independentCompleted = false;
    independent.window.time += std::chrono::milliseconds(33);
    const auto independentTime = independent.window.time;
    check(later.onFrame([&](const FrameInfo&) { ++laterCalls; return Result{}; }) &&
          independent.area.onFrame([&](const FrameInfo& frame) {
              ++independentCalls;
              check(frame.time == independentTime, "The other session samples its own clock");
              return Result{};
          }), "Install the surviving and skipped callbacks");
    check(stopped.area.onFrame([&](const FrameInfo&) -> Result {
        const auto prepared = independent.host.prepareFrame();
        independentCompleted = prepared.disposition == Disposition::complete && !prepared.scheduleFrame;
        check(bool(stopped.area.requestRedraw()), "Accept redraw before stopping");
        throw std::runtime_error("frame callback stops this session");
    }) && stopped.area.requestFrame() && later.requestFrame() && independent.area.requestFrame(),
        "Accept the requests in both sessions");

    const auto failed = stopped.host.prepareFrame();
    check(failed.disposition == Disposition::stopped && !failed.scheduleFrame && laterCalls == 0,
          "The stopped frame skips later application callbacks, drawing and scheduling");
    check(stopped.ui.stopReason() && stopped.ui.stopReason()->message == "frame callback stops this session",
          "The original frame exception stops the session");
    check(independentCompleted && independentCalls == 1 && !independent.ui.stopReason(),
          "A session with the same area identifier completes independently inside the stopped frame");
}

void lastTransitionHandsOffItsEndpoint() {
    Session session;
    auto slider = test::requireValue(session.ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 5}));
    session.slider = slider;
    int volume = 45;
    check(bool(slider.connectSource({[&] { return volume; }, test::ignoreNotifications})) &&
          bool(slider.connectImmediate([&](const Change<SliderHandle>& change) {
              volume = change.value;
              return Result{};
          })), "Connect the slider");
    session.host.arrange();
    check(bool(slider.focus()) && bool(session.claim.state().keyDown({.key = Key::right})), "Start the transition");
    const auto start = session.window.time;
    check(bool(session.area.onFrame([&](const FrameInfo& frame) {
        check(frame.time == start, "The callback gets the frame sample");
        session.window.time += std::chrono::milliseconds(200);
        check(session.claim.state().sliderAnimatedRatio("volume") == 0.45,
              "The transition still uses the sampled time during the callback");
        return Result{};
    })) && bool(session.area.requestFrame()), "Request a callback during the transition");

    const auto first = session.host.prepareFrame();
    check(first.disposition == Disposition::draw && first.scheduleFrame && first.time == start, "Draw and continue the transition");
    const auto last = session.host.prepareFrame();
    check(last.disposition == Disposition::draw && !last.scheduleFrame, "Draw the endpoint without a future wakeup");
    check(volume == 50 && !session.claim.state().sliderAnimatedRatio("volume"), "The transition reached its endpoint");
    const auto idle = session.host.prepareFrame();
    check(idle.disposition == Disposition::complete && !idle.scheduleFrame, "Idle preparation does not draw or schedule");
}

void stopDiscardsAnUnfinishedFrameAndRequests() {
    using Opportunity = detail::HostSession::FrameOpportunity;
    Session session;
    int calls = 0;
    check(bool(session.area.onFrame([&](const FrameInfo&) {
        ++calls;
        return session.area.requestFrame();
    })) && bool(session.area.requestFrame()), "Queue a callback and continuation");
    const auto dispatch = session.host.prepareFrame(true, false, Opportunity::dispatch);
    check(dispatch.disposition == Disposition::awaitingPaint && dispatch.scheduleFrame && calls == 1,
          "The timer leaves unfinished paint and a continuation");

    session.window.client.width -= 1;
    session.observeLayout = [] { throw std::runtime_error("page stopped during paint"); };
    const auto paint = session.host.prepareFrame(false, false, Opportunity::paint);
    check(paint.disposition == Disposition::stopped && !paint.time && !paint.scheduleFrame &&
          session.ui.stopReason() && calls == 1, "A stop in resumed layout prevents handoff or scheduling");
    session.window.obscured = true;
    check(!session.host.nextDeadline(false), "A stopped UI does not schedule a later visibility check");
    check(!session.claim.state().hasFrameRequests(), "A stopped UI cancels its outstanding frame request");
    const auto next = session.host.prepareFrame(true);
    check(next.disposition == Disposition::stopped && !next.time && !next.scheduleFrame && calls == 1,
          "Later native paint still reports the stop");
}

void nestedPaintLeavesOneHandoff() {
    using Opportunity = detail::HostSession::FrameOpportunity;
    Session session;
    Session other;
    const auto sample = session.window.time;
    other.window.time += std::chrono::seconds(1);
    int calls = 0;
    int otherCalls = 0;
    check(bool(other.area.onFrame([&](const FrameInfo& frame) {
        ++otherCalls;
        check(frame.time == other.window.time, "The other environment uses its own clock");
        return Result{};
    })) && bool(other.area.requestFrame()), "Request a frame in the other environment");
    check(bool(session.area.onFrame([&](const FrameInfo&) {
        ++calls;
        const auto nested = session.host.prepareFrame(true, false, Opportunity::paint);
        check(nested.disposition == Disposition::busy && !nested.time && !nested.scheduleFrame,
              "A nested paint leaves the current preparation in charge");
        const auto independent = other.host.prepareFrame(true);
        check(independent.disposition == Disposition::draw && independent.time == other.window.time && otherCalls == 1,
              "The other environment can hand off while the callback runs");
        return Result{};
    })) && bool(session.area.requestFrame()), "Request the callback that receives nested paint");

    const auto dispatch = session.host.prepareFrame(false, false, Opportunity::dispatch);
    check(dispatch.disposition == Disposition::awaitingPaint && !dispatch.scheduleFrame && calls == 1,
          "Dispatch retains the redraw requested by nested paint");
    session.window.time += std::chrono::seconds(2);
    const auto paint = session.host.prepareFrame(false, false, Opportunity::paint);
    check(paint.disposition == Disposition::draw && paint.time == sample && !paint.scheduleFrame && calls == 1,
          "Later paint hands off the retained redraw at the original sample");
    const auto idle = session.host.prepareFrame();
    check(idle.disposition == Disposition::complete && !idle.scheduleFrame && calls == 1,
          "A satisfied redraw does not cause another handoff");
}

void callbackLayoutPassYieldsWithAnInvalidation() {
    Session session;
    int layouts = 0;
    session.observeLayout = [&] {
        if (++layouts == 2) session.host.invalidateLayout();
    };
    session.host.invalidateLayout();
    check(bool(session.area.onFrame([&](const FrameInfo&) {
        check(layouts == 1, "Initial layout runs before dispatch");
        session.areaHeight = 40;
        session.host.invalidateLayout();
        return Result{};
    })) && bool(session.area.requestFrame()), "Request a layout change from the callback");

    const auto first = session.host.prepareFrame();
    const auto* placement = session.host.frame().find(session.area);
    check(first.disposition == Disposition::draw && first.scheduleFrame && first.redrawNextFrame && layouts == 2 &&
          placement && placement->bounds.h == 40, "One post-callback layout shows the change and leaves work scheduled");
    const auto next = session.host.prepareFrame();
    check(next.disposition == Disposition::draw && !next.scheduleFrame && !next.redrawNextFrame && layouts == 3,
          "The next frame consumes the invalidation from the final layout pass");
}

void sourceReadRetiresAComponentFromTheFrame() {
    Session session;
    const auto retired = test::requireValue(session.ui.addDrawingArea({.id = "retired", .label = u"Retired"}));
    session.other = retired;
    session.label = test::requireValue(session.ui.addLabel({.id = "reader", .label = u"Reader"}));
    session.host.arrange();
    check(session.host.frame().find(retired), "The last layout placed the area");
    int retiredDraws = 0;
    int survivingDraws = 0;
    check(bool(retired.onDraw([&](const DrawingEnvironment&) { ++retiredDraws; return Result{}; })) &&
          bool(session.area.onDraw([&](const DrawingEnvironment&) { ++survivingDraws; return Result{}; })),
          "Request drawing from both areas during the next layout");
    bool removed = false;
    check(bool(session.label->connectSource([&] {
        if (!removed) removed = bool(retired.remove());
        return std::u16string(u"Current label");
    })), "Install the source that retires the area during layout");
    check(!removed, "The area is live until layout reads the source");
    const auto prepared = session.host.prepareFrame();
    check(removed && prepared.disposition == Disposition::draw && session.host.frame().find(session.area) &&
          !session.host.frame().find(retired) && retiredDraws == 0 && survivingDraws == 1,
          "Layout still hands off surviving content after reentrant retirement");
}

void failedCallbackCancelsOnlyItsContinuation() {
    Session session;
    int calls = 0;
    const auto diagnostics = session.ui.diagnostics().size();
    check(bool(session.area.onFrame([&](const FrameInfo&) {
        ++calls;
        if (auto next = session.area.requestFrame(); !next) return next;
        if (auto redraw = session.area.requestRedraw(); !redraw) return redraw;
        return Result{Status::failed, u"Application declined the frame"};
    })) && bool(session.area.requestFrame()), "Request the callback that returns failure");
    const auto frame = session.host.prepareFrame();
    check(frame.disposition == Disposition::draw && !frame.scheduleFrame && !session.ui.stopReason() &&
          session.ui.diagnostics().size() == diagnostics + 1, "Report failure once and preserve the redraw");
    const auto next = session.host.prepareFrame();
    check(next.disposition == Disposition::complete && !next.scheduleFrame && calls == 1 &&
          session.ui.diagnostics().size() == diagnostics + 1, "The failed callback's continuation is canceled");
}

void stopDuringInitialLayoutSkipsDispatch() {
    Session session;
    int calls = 0;
    int layouts = 0;
    check(bool(session.area.onFrame([&](const FrameInfo&) { ++calls; return Result{}; })) &&
          bool(session.area.requestFrame()), "Queue a callback ahead of initial layout");
    session.host.invalidateLayout();
    session.observeLayout = [&] { ++layouts; throw std::runtime_error("initial layout stopped"); };
    const auto frame = session.host.prepareFrame(true);
    check(frame.disposition == Disposition::stopped && !frame.scheduleFrame && !frame.time &&
          session.ui.stopReason() && layouts == 1 && calls == 0, "Initial layout stop skips dispatch and handoff");
}

void thrownCallbackSkipsLaterCallbacksAndLayout() {
    Session session;
    const auto other = test::requireValue(session.ui.addDrawingArea({.id = "other", .label = u"Other"}));
    session.other = other;
    session.host.arrange();
    int calls = 0;
    int layouts = 0;
    session.observeLayout = [&] { ++layouts; };
    check(bool(session.area.onFrame([&](const FrameInfo&) -> Result {
        session.host.invalidateLayout();
        throw std::runtime_error("frame callback stopped");
    })) && bool(session.area.requestFrame()) &&
          bool(other.onFrame([&](const FrameInfo&) { ++calls; return Result{}; })) && bool(other.requestFrame()),
          "Queue the throwing callback before another eligible callback");
    const auto frame = session.host.prepareFrame();
    check(frame.disposition == Disposition::stopped && !frame.scheduleFrame && !frame.time &&
          session.ui.stopReason() && calls == 0 && layouts == 0, "A throw stops dispatch before later callbacks or layout");
}

// Connects a slider and steps it, so a transition runs from 45 to 50.
void startSliderTransition(Session& session, int& volume) {
    auto slider = test::requireValue(session.ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 5}));
    session.slider = slider;
    check(bool(slider.connectSource({[&volume] { return volume; }, test::ignoreNotifications})) &&
          bool(slider.connectImmediate([&volume](const Change<SliderHandle>& change) {
              volume = change.value;
              return Result{};
          })), "Connect the slider");
    session.host.arrange();
    check(bool(slider.focus()) && bool(session.claim.state().keyDown({.key = Key::right})), "Start the transition");
}

void transitionLaysOutOnceAcrossDispatchAndPaint() {
    using namespace std::chrono_literals;
    for (const bool waitingRequest : {false, true}) {
        Session session;
        int volume = 45;
        startSliderTransition(session, volume);
        int calls = 0;
        if (waitingRequest) {
            // A request whose area the page does not place cannot run, and an animation alone does not place it.
            auto absent = test::requireValue(session.ui.addDrawingArea({.id = "absent", .label = u"Absent"}));
            check(bool(absent.onFrame([&](const FrameInfo&) { ++calls; return Result{}; })) &&
                  bool(absent.requestFrame()), "Queue a request the page does not place");
        }
        check(session.host.prepareFrame(true, false, FrameOpportunity::paint).disposition == Disposition::draw,
              "Settle the input that started the transition");
        std::vector<std::optional<double>> ratios;
        session.observeLayout = [&] { ratios.push_back(session.claim.state().sliderAnimatedRatio("volume")); };
        for (const auto advance : {50ms, 500ms}) {
            ratios.clear();
            session.window.time += advance;
            const auto sample = session.window.time;
            const auto dispatch = session.host.prepareFrame(false, false, FrameOpportunity::dispatch);
            check(dispatch.disposition == Disposition::awaitingPaint, "The animated frame waits for paint");
            session.window.time += 3ms;
            const auto paint = session.host.prepareFrame(true, false, FrameOpportunity::paint);
            const bool endpoint = advance == 500ms;
            check(paint.disposition == Disposition::draw && paint.time == sample && paint.scheduleFrame == !endpoint,
                  "Paint hands off the dispatched sample");
            check(ratios.size() == 1, "One animated frame runs the page once");
            check(ratios.front().has_value() == !endpoint, "The layout shows the sampled transition state");
        }
        check(calls == 0 && !session.ui.stopReason(), "The unplaced request keeps waiting");
    }
}

void readyCallbackLaysOutBeforeAndAfterDispatch() {
    using namespace std::chrono_literals;
    Session session;
    int volume = 45;
    startSliderTransition(session, volume);
    session.host.prepareFrame(true, false, FrameOpportunity::paint);
    int layouts = 0;
    int calls = 0;
    session.observeLayout = [&] { ++layouts; };
    check(bool(session.area.onFrame([&](const FrameInfo&) {
        check(layouts == 1, "Visibility is established before the callback");
        ++calls;
        return Result{};
    })) && bool(session.area.requestFrame()), "Queue a ready callback");
    session.window.time += 50ms;
    session.host.prepareFrame(false, false, FrameOpportunity::dispatch);
    const auto paint = session.host.prepareFrame(true, false, FrameOpportunity::paint);
    check(paint.disposition == Disposition::draw && calls == 1 && layouts == 2,
          "Paint lays out again after the callback");
}

void changedPageAdmitsAWaitingRequestAtDispatch() {
    Session session;
    int calls = 0;
    auto later = test::requireValue(session.ui.addDrawingArea({.id = "later", .label = u"Later"}));
    check(bool(later.onFrame([&](const FrameInfo&) { ++calls; return Result{}; })) && bool(later.requestFrame()),
          "Queue a request the page does not place yet");
    session.host.prepareFrame();
    check(calls == 0, "The unplaced request waits");
    session.other = later;
    session.host.invalidateLayout();
    session.host.prepareFrame(false, false, FrameOpportunity::dispatch);
    check(calls == 1, "Dispatch lays out the changed page to run the waiting request");
}

void caretMoveDuringACallbackUsesCurrentLines() {
    const std::u16string wrapped(200, u'a');
    std::vector<unsigned> carets;
    for (const bool duringCallback : {false, true}) {
        Session session;
        const auto field = test::requireValue(session.ui.addTextField(
            {.id = "note", .label = u"Note", .multiline = true, .visibleLines = 3}));
        session.field = field;
        std::u16string note = u"short";
        check(bool(field.connectSource({[&] { return note; }, test::ignoreNotifications})) &&
              bool(field.connectImmediate([&](const Change<TextFieldHandle>& change) {
                  note = change.value;
                  return Result{};
              })), "Connect the field");
        session.claim.state().onRelayout([&] { session.host.relayout(); });
        session.host.arrange();
        check(bool(field.focus()), "Focus the field");
        session.host.prepareFrame(true, false, FrameOpportunity::paint);
        const auto edit = [&] {
            check(bool(field.setValue(wrapped)) && bool(field.select(0, 0)) &&
                  bool(session.claim.state().keyDown({.key = Key::down})), "Replace the text and move the caret down");
            carets.push_back(session.claim.state().hostEdit("note")->selection.caret);
            return Result{};
        };
        if (!duringCallback) {
            edit();
            continue;
        }
        const auto sample = session.window.time;
        check(bool(session.area.onFrame([&](const FrameInfo&) { return edit(); })) && bool(session.area.requestFrame()),
              "Deliver the input while a callback runs");
        const auto dispatch = session.host.prepareFrame(false, false, FrameOpportunity::dispatch);
        check(dispatch.disposition == Disposition::awaitingPaint,
              "The frame still waits for paint after input laid it out");
        session.window.time += std::chrono::milliseconds(20);
        const auto paint = session.host.prepareFrame(true, false, FrameOpportunity::paint);
        check(paint.disposition == Disposition::draw && paint.time == sample, "Paint keeps the callback's sample");
    }
    check(carets.size() == 2 && carets[0] > 0 && carets[0] < wrapped.size(), "Down moves to the next wrapped line");
    check(carets[1] == carets[0], "A callback does not change where Down moves the caret");
}

void relayoutFromInsideThePageDoesNotRecurse() {
    Session session;
    int layouts = 0;
    session.observeLayout = [&] {
        if (++layouts < 3) session.host.relayout();
    };
    session.host.relayout();
    check(layouts == 1, "A layout in progress is not restarted");
}

void requestMadeByPaintLayoutRunsNextFrame() {
    using namespace std::chrono_literals;
    Session session;
    int volume = 45;
    startSliderTransition(session, volume);
    session.host.prepareFrame(true, false, FrameOpportunity::paint);
    int calls = 0;
    bool asked = false;
    check(bool(session.area.onFrame([&](const FrameInfo&) { ++calls; return Result{}; })), "Install a frame callback");
    session.observeLayout = [&] {
        if (!std::exchange(asked, true)) check(bool(session.area.requestFrame()), "The page requests a frame");
    };
    session.window.time += 50ms;
    session.host.prepareFrame(false, false, FrameOpportunity::dispatch);
    const auto paint = session.host.prepareFrame(true, false, FrameOpportunity::paint);
    check(asked && calls == 0 && paint.scheduleFrame, "A request from the paint layout is scheduled");
    session.window.time += 16ms;
    session.host.prepareFrame(false, false, FrameOpportunity::dispatch);
    check(calls == 1, "The next dispatch runs it");
}
}

TEST(host_session_frame, redraw_and_continuation_are_independent) {
    redrawAndContinuationAreIndependent();
}

TEST(host_session_frame, callbacks_can_continue_without_drawing) {
    callbacksCanContinueWithoutDrawing();
}

TEST(host_session_frame, requests_share_one_nondecreasing_sample) {
    requestsShareOneNondecreasingSample();
}

TEST(host_session_frame, stopped_frame_leaves_independent_session_running) {
    stoppedFrameLeavesIndependentSessionRunning();
}

TEST(host_session_frame, last_transition_hands_off_its_endpoint) {
    lastTransitionHandsOffItsEndpoint();
}

TEST(host_session_frame, renderer_rebuild_discards_unfinished_time) {
    rendererRebuildDiscardsUnfinishedTime();
}

TEST(host_session_frame, renderer_recovery_waits_for_visibility) {
    rendererRecoveryWaitsForVisibility();
}

TEST(host_session_frame, hidden_window_resumes_with_fresh_time) {
    hiddenWindowResumesWithFreshTime();
}

TEST(host_session_frame, minimized_window_resumes_with_current_geometry) {
    minimizedWindowResumesWithCurrentGeometry();
}

TEST(host_session_frame, occluded_window_resumes_with_fresh_time) {
    occludedWindowResumesWithFreshTime();
}

TEST(host_session_frame, canceling_during_pause_keeps_redraw) {
    cancelingDuringPauseKeepsRedraw();
}

TEST(host_session_frame, deferred_paint_keeps_redraw_and_continuation) {
    deferredPaintKeepsRedrawAndContinuation();
}

TEST(host_session_frame, delayed_paint_uses_current_layout_and_original_time) {
    delayedPaintUsesCurrentLayoutAndOriginalTime();
}

TEST(host_session_frame, native_paint_refreshes_external_page_state) {
    for (const bool initiallyInvalid : {true, false}) {
        Session session(initiallyInvalid);
        if (!initiallyInvalid) {
            session.other = test::requireValue(session.ui.addDrawingArea({.id = "missing", .label = u"Missing"}));
            check(bool(session.other->remove()), "Make the page invalid after a valid layout");
            session.host.prepareFrame(true, false, FrameOpportunity::paint);
        }
        check(bool(session.host.frame().find(session.area)) == !initiallyInvalid,
              "The invalid page preserves the last valid layout, if any");

        int layouts = 0;
        session.observeLayout = [&] { ++layouts; };
        session.other.reset();
        session.areaHeight = 30;
        for (const int height : {30, 40}) {
            session.areaHeight = height;
            const auto paint = session.host.prepareFrame(true, false, FrameOpportunity::paint);
            const auto* placement = session.host.frame().find(session.area);
            check(paint.disposition == Disposition::draw && placement && placement->bounds.h == height,
                  "Native paint publishes the current page after an external change");
            check(!paint.scheduleFrame && !paint.redrawNextFrame, "A refreshed page needs no further frame");
        }
        check(layouts == 2, "Each native paint arranges the page once");
    }
}

TEST(host_session_frame, stop_discards_an_unfinished_frame_and_requests) {
    stopDiscardsAnUnfinishedFrameAndRequests();
}

TEST(host_session_frame, nested_paint_leaves_one_handoff) {
    nestedPaintLeavesOneHandoff();
}

TEST(host_session_frame, callback_layout_pass_yields_with_an_invalidation) {
    callbackLayoutPassYieldsWithAnInvalidation();
}

TEST(host_session_frame, source_read_retires_a_component_from_the_frame) {
    sourceReadRetiresAComponentFromTheFrame();
}

TEST(host_session_frame, failed_callback_cancels_only_its_continuation) {
    failedCallbackCancelsOnlyItsContinuation();
}

TEST(host_session_frame, stop_during_initial_layout_skips_dispatch) {
    stopDuringInitialLayoutSkipsDispatch();
}

TEST(host_session_frame, thrown_callback_skips_later_callbacks_and_layout) {
    thrownCallbackSkipsLaterCallbacksAndLayout();
}

TEST(host_session_frame, transition_lays_out_once_across_dispatch_and_paint) {
    transitionLaysOutOnceAcrossDispatchAndPaint();
}

TEST(host_session_frame, ready_callback_lays_out_before_and_after_dispatch) {
    readyCallbackLaysOutBeforeAndAfterDispatch();
}

TEST(host_session_frame, changed_page_admits_a_waiting_request_at_dispatch) {
    changedPageAdmitsAWaitingRequestAtDispatch();
}

TEST(host_session_frame, caret_move_during_a_callback_uses_current_lines) {
    caretMoveDuringACallbackUsesCurrentLines();
}

TEST(host_session_frame, relayout_from_inside_the_page_does_not_recurse) {
    relayoutFromInsideThePageDoesNotRecurse();
}

TEST(host_session_frame, request_made_by_paint_layout_runs_next_frame) {
    requestMadeByPaintLayoutRunsNextFrame();
}
