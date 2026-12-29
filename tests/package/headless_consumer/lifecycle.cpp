#include <isoduo/testing.hpp>
#include <isoduo/layout.hpp>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>
#include <stdexcept>
#include <utility>

namespace {
thread_local bool rejectAllocation = false;
thread_local bool allocationRejected = false;
}

void* operator new(std::size_t bytes) {
    if (std::exchange(rejectAllocation, false)) {
        allocationRejected = true;
        throw std::bad_alloc{};
    }
    if (auto* memory = std::malloc(bytes ? bytes : 1)) return memory;
    throw std::bad_alloc{};
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { ::operator delete(memory); }

namespace {
using isoduo::Status;
using isoduo::Ui;
using isoduo::TestingSession;

class EmptyMeasure final : public isoduo::TextMeasure {
    isoduo::TextRun measureText(std::u16string_view, int) override { return {}; }
    int measureLineHeight(int pixels) override { return pixels; }
};

void check(bool passed, const char* message) {
    if (passed) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

void creationFailure() {
    rejectAllocation = true;
    auto failed = TestingSession::create();
    check(allocationRejected && failed.status == Status::failed && !failed.value,
          "Allocation failure must leave no session");
    check(bool(TestingSession::create()), "Creation must recover after allocation failure");
}

void virtualTime() {
    using namespace std::chrono_literals;
    using namespace isoduo;
    auto created = TestingSession::create();
    check(bool(created), "Create a session for virtual time");
    auto& session = **created.get();
    auto access = session.ui();
    check(bool(access), "Access virtual-time UI");
    auto& ui = **access.get();
    auto area = ui.addDrawingArea({.id = "clock"});
    check(bool(area), "Add drawing area");
    auto& drawing = *area.get();
    ScrollState scroll;
    EmptyMeasure measure;
    auto page = layout::drawingArea(drawing, 20);
    int paints = 0;
    check(bool(drawing.onDraw([&](const DrawingEnvironment&) {
        ++paints;
        return Result{};
    })), "Install draw callback");
    arrange(page, ui, webAppearance(), measure, 100, 100, 1, scroll);
    check(paints == 1, "Initial layout paints once");
    check(bool(ui.simulateSystemMotion(MotionPreference::reduce)), "Enable reduced motion");
    std::vector<std::chrono::steady_clock::time_point> times;
    check(bool(drawing.onFrame([&](const FrameInfo& frame) {
        check(frame.motionPreference == MotionPreference::reduce, "Deliver reduced motion to callback");
        check(session.runFrame().status == Status::busy, "Reject recursive frames");
        check(session.advanceTime(1ms).status == Status::busy, "Reject changing the running frame time");
        check(session.runUntilIdle(1, 1ms).status == Status::busy, "Reject recursive waits");
        times.push_back(frame.time);
        if (auto result = drawing.requestRedraw(); !result) return result;
        return drawing.requestFrame();
    })), "Install a continuously rescheduled callback");
    check(bool(drawing.requestFrame()), "Request a frame");
    check(session.runUntilIdle(1, 0ms).status == Status::invalidValue, "Reject a nonpositive frame interval");
    check(session.advanceTime(-1ms).status == Status::invalidValue, "Reject negative virtual time");
    check(bool(session.advanceTime(16ms)), "Advance the virtual clock");
    check(times.empty(), "Time advancement preserves the explicitly requested callback");
    check(bool(session.runFrame()) && times.size() == 1, "Run the request once");
    check(times.front().time_since_epoch() == 16ms, "Use the advanced virtual time as the first frame sample");
    int paintsAfterFrame = paints;
    check(bool(session.advanceTime(0ms)) && paints == paintsAfterFrame, "Time advancement leaves paint deferred");
    arrange(page, ui, webAppearance(), measure, 100, 100, 1, scroll);
    check(paints == paintsAfterFrame + 1 && times.size() == 1, "Deliver deferred paint without replaying the callback");
    check(bool(session.runFrame()) && times.size() == 2 && times.back() == times.front(),
          "Dispatch a distinct request at an equal frame time");

    arrange(layout::column({}), ui, webAppearance(), measure, 100, 100, 1, scroll);
    check(bool(session.advanceTime(4ms)) && bool(session.runUntilIdle(1, 1ms)) && times.size() == 2,
          "An invisible area preserves its request while the timeline advances");
    arrange(page, ui, webAppearance(), measure, 100, 100, 1, scroll);
    auto limited = session.runUntilIdle(3, 5ms);
    check(limited.status == Status::busy && limited.message.find(u"Frame limit") != std::u16string::npos,
          "Continuous callbacks reach a useful frame limit");
    check(times.size() == 5 && times[2] - times[1] == 4ms &&
          times[3] - times[2] == 5ms && times[4] - times[3] == 5ms,
          "Resume at the current time and sample each bounded frame once");
    check(bool(drawing.cancelFrame()) && bool(session.runUntilIdle(0, 1ms)), "An idle UI needs no frame budget");

    check(bool(ui.simulateSystemMotion(MotionPreference::noPreference)), "Restore full motion");
    auto start = times.back();
    std::vector<int> positions;
    check(bool(drawing.onFrame([&](const FrameInfo& frame) {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(frame.time - start);
        positions.push_back(static_cast<int>(elapsed.count()));
        if (elapsed < 20ms) return drawing.requestFrame();
        return Result{};
    })), "Install an application animation driven by frame time");
    check(bool(drawing.requestFrame()) && bool(session.runUntilIdle(3, 10ms)), "Finish the animation within three frames");
    check(positions == std::vector<int>{0, 10, 20}, "Observe the start, midpoint, and end without sleeping");
}

void independentSessions() {
    auto first = TestingSession::create();
    auto second = TestingSession::create();
    check(first && second, "Create two headless sessions");
    auto firstUi = (*first.get())->ui();
    auto secondUi = (*second.get())->ui();
    check(firstUi && secondUi, "Access both headless environments");
    isoduo::ComponentConfig buttonConfig;
    buttonConfig.id = "button";
    auto firstButton = (*firstUi.get())->addButton(buttonConfig);
    auto secondButton = (*secondUi.get())->addButton(std::move(buttonConfig));
    check(firstButton && secondButton, "Independent environments accept the same component ID");
    first.value.reset();
    check(bool(secondButton.get()->describe()), "Destroying one session must leave the other usable");
}

void tooltipTimer() {
    using namespace std::chrono_literals;
    using namespace isoduo;
    auto created = TestingSession::create();
    check(bool(created), "Create tooltip timer session");
    auto& session = **created.get();
    auto access = session.ui();
    check(bool(access), "Access tooltip timer UI");
    auto& ui = **access.get();
    auto source = ui.addButton({.id = "source", .label = u"Help"});
    auto area = ui.addDrawingArea({.id = "clock"});
    check(source && area, "Compose the tooltip source and drawing area");
    auto tip = ui.addTooltip("help", *source.get(), u"Tooltip text", 100);
    check(bool(tip), "Create a tooltip with a 100 ms deadline");
    auto visible = [&] {
        auto value = tip.get()->visible();
        check(bool(value), "Query tooltip visibility");
        return *value.get();
    };
    EmptyMeasure measure;
    ScrollState scroll;
    auto page = layout::column({layout::component(*source.get()), layout::drawingArea(*area.get(), 20)});
    arrange(page, ui, webAppearance(), measure, 100, 100, 1, scroll);
    int frames = 0;
    check(bool(area.get()->onFrame([&](const FrameInfo&) {
        ++frames;
        return Result{};
    })), "Install an independent frame callback");
    check(bool(session.advanceTime(0ms)) && bool(ui.simulateHover(*source.get())), "Start a virtual tooltip visit");
    check(bool(area.get()->requestFrame()), "Request a frame independently of the tooltip timer");
    check(bool(session.advanceTime(99ms)) && !visible() && frames == 0, "Tooltip waits until its deadline");
    check(bool(session.advanceTime(1ms)) && visible() && frames == 0,
          "Tooltip opens at 100 ms without consuming the explicit frame");
    check(bool(session.runFrame()) && frames == 1 && visible(), "Deliver the explicit frame at the due time");
    check(bool(ui.clearSimulatedHover()) && !visible(), "Leaving closes the visible tooltip");
    check(bool(ui.simulateHover(*source.get())) && !visible(), "A new visit gets a fresh deadline");
    check(bool(session.advanceTime(99ms)) && bool(ui.clearSimulatedHover()), "Cancel the new visit before it is due");
    check(bool(session.advanceTime(100ms)) && !visible() && frames == 1, "The canceled timer cannot replay");
    check(bool(ui.simulateHover(*source.get())), "Start a visit for bounded processing");
    check(session.runUntilIdle(0, 100ms).status == Status::busy && !visible(), "A pending timer needs a budget");
    check(bool(session.runUntilIdle(2, 100ms)) && visible() && frames == 1,
          "Bounded processing can reach the tooltip deadline without a frame request");
    check(bool(ui.clearSimulatedHover()) && bool(ui.simulateHover(*source.get())), "Start a visit before clipping");
    arrange(layout::drawingArea(*area.get(), 20), ui, webAppearance(), measure, 100, 100, 1, scroll);
    check(bool(session.runUntilIdle(0, 100ms)) && bool(session.advanceTime(500ms)) && !visible(),
          "A clipped tooltip source does not keep the idle loop awake");
    arrange(page, ui, webAppearance(), measure, 100, 100, 1, scroll);
    check(!visible() && bool(session.advanceTime(100ms)) && visible(), "Visibility restarts the canceled dwell");
}

void borrowedLifetimeAndThread() {
    auto application = Ui::create();
    check(bool(application), "Create application environment");
    auto& ui = **application.get();
    auto borrowed = TestingSession::borrow(ui);
    check(bool(borrowed), "Borrow the application environment on its UI thread");
    std::jthread other([&] {
        check(TestingSession::borrow(ui).status == Status::wrongThread, "A foreign thread cannot borrow the application UI");
        check((*borrowed.get())->ui().status == Status::wrongThread, "A foreign thread cannot access the session UI");
    });
    other.join();
    application.value.reset();
    check((*borrowed.get())->ui().status == Status::notFound, "A destroyed application UI must expire its borrow");
}

void stoppedUi() {
    std::function<void()> changed;
    bool failRead = false;
    auto application = Ui::create();
    check(bool(application), "Create UI for stopped-session case");
    auto& ui = **application.get();
    auto borrowed = TestingSession::borrow(ui);
    isoduo::ComponentConfig textConfig;
    textConfig.id = "text";
    auto text = ui.addTextField(std::move(textConfig));
    check(borrowed && text, "Borrow running UI and add source field");
    isoduo::Source<std::u16string> source;
    source.read = [&] {
        if (failRead) throw std::runtime_error("source failed");
        return std::u16string(u"ready");
    };
    source.subscribe = [&](std::function<void()> callback) -> std::function<void()> {
        changed = std::move(callback);
        return [] {};
    };
    check(bool(text.get()->connectSource(std::move(source))) && changed,
          "Install a public source and capture its notification");
    failRead = true;
    changed();
    check(bool(ui.stopReason()), "The failed source read must stop the environment");
    check((*borrowed.get())->ui().status == Status::failed && TestingSession::borrow(ui).status == Status::failed,
          "Existing and new borrows must reject a stopped UI");
    auto& session = **borrowed.get();
    check(session.advanceTime({}).status == Status::failed && session.runFrame().status == Status::failed &&
          session.runUntilIdle(1, std::chrono::milliseconds(1)).status == Status::failed,
          "A stopped UI rejects all virtual frame operations");
}
}

int main() {
    creationFailure();
    std::thread parallel(virtualTime);
    virtualTime();
    tooltipTimer();
    parallel.join();
    virtualTime();
    independentSessions();
    borrowedLifetimeAndThread();
    stoppedUi();
}
