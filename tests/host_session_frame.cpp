#include "check.hpp"
#include "core_internal.hpp"
#include "fake_measure.hpp"
#include "fake_window.hpp"
#include "isoduo/appearance.hpp"
#include <vector>

using namespace isoduo;
using test::check;

namespace {
using Disposition = detail::HostSession::FrameDisposition;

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
    detail::HostSession host{window, claim, ui, webAppearance(), measure,
                            [this] {
        std::vector<layout::Node> items{layout::drawingArea(area, 20)};
        if (other) items.push_back(layout::drawingArea(*other, 20));
        if (slider) items.push_back(layout::component(*slider));
        return layout::column(std::move(items), 0, 0);
    }, scroll};

    Session() {
        host.startClocks();
        check(bool(area.onDraw([](const DrawingEnvironment&) { return Result{}; })), "Install a drawing callback");
        host.arrange();
        claim.state().onInvalidate([this] { host.invalidate(); });
    }
};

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

void callbacksCanContinueWithoutDrawing() {
    Session session;
    int calls = 0;
    check(bool(session.area.onFrame([&](const FrameInfo&) {
        return ++calls < 3 ? session.area.requestFrame() : Result{};
    })) && bool(session.area.requestFrame()), "Start the callback sequence");
    for (int frame = 1; frame <= 3; ++frame) {
        const auto result = session.host.prepareFrame();
        check(calls == frame && result.disposition == Disposition::complete, "Run once without handing off for drawing");
        check(result.scheduleFrame == (frame < 3), "Schedule only while a continuation remains");
        session.window.time += std::chrono::milliseconds(16);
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
}

int main() {
    const test::Case cases[] = {
        {"redraw_and_continuation_are_independent", redrawAndContinuationAreIndependent},
        {"callbacks_can_continue_without_drawing", callbacksCanContinueWithoutDrawing},
        {"requests_share_one_nondecreasing_sample", requestsShareOneNondecreasingSample},
        {"stopped_frame_leaves_independent_session_running", stoppedFrameLeavesIndependentSessionRunning},
        {"last_transition_hands_off_its_endpoint", lastTransitionHandsOffItsEndpoint},
    };
    return test::run("host_session_frame", cases);
}
