#include <gtest/gtest.h>
// Window timers while the window never runs out of painting. A drawing area that asks for the
// next frame and a redraw from every frame callback keeps a WM_PAINT pending, and Windows hands out WM_TIMER only
// after it. Every wait here goes through the real message queue: no case sends a timer message or asks the host to
// deliver one. Each case ends itself by wall-clock time, checked from the frame callback and from a watchdog thread,
// so none depends on the timers under test. Mouse messages other than the case's own are dropped, so the pointer of
// whoever is using the desktop cannot decide an outcome.
#include "desktop_host.hpp"
#include "check.hpp"
#include <windows.h>
#include <windowsx.h>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <thread>

using namespace isoduo;
using namespace std::chrono_literals;
using detail::dragScrollTimer;
using detail::presentRetryTimer;
using detail::sessionTimer;
using test::check;

namespace {
using Clock = std::chrono::steady_clock;
constexpr auto budget = 6s;         // how long a case may wait for what it expects
constexpr auto guard = 4s;          // the animation gives up by itself after this, so a starved loop still returns
constexpr auto boundedPump = 1500ms; // far above a frame, far below the guard

RenderBackendKind backend = RenderBackendKind::openGL;

constexpr WPARAM own = 0x10000;  // marks the mouse messages a case queues; the host reads only the key flags below it

// WM_TIMER messages the thread's queue actually handed out, by timer id.
std::map<UINT_PTR, int> delivered;
LRESULT CALLBACK filterQueue(int code, WPARAM removed, LPARAM data) {
    auto& message = *reinterpret_cast<MSG*>(data);
    if (code == HC_ACTION && (message.message == WM_MOUSELEAVE ||
        (message.message >= WM_MOUSEFIRST && message.message <= WM_MOUSELAST && !(message.wParam & own))))
        message.message = WM_NULL;
    if (code == HC_ACTION && removed == PM_REMOVE && message.message == WM_TIMER) ++delivered[message.wParam];
    return CallNextHookEx(nullptr, code, removed, data);
}

struct World {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    ScrollState scroll;
    DrawingAreaHandle spinner = test::requireValue(ui.addDrawingArea({.id = "spinner", .label = u"Spinner"}));
    ButtonHandle button = test::requireValue(ui.addButton({.id = "button", .label = u"Button"}));
    TextFieldHandle notes = test::requireValue(ui.addTextField(
        {.id = "notes", .label = u"Notes", .value = lines(), .multiline = true, .visibleLines = 3}));
    detail::RendererTestHooks hooks;
    std::unique_ptr<detail::DesktopHost> host;
    Clock::time_point stopAnimatingAt = Clock::now() + guard;
    bool animating = false, hidden = false;
    // Holding each presented frame longer than the session's frame interval leaves its timer due at the next paint.
    // Without this, the paints can do the timer's work and set the timer again before it is ever due. The wait comes
    // after the presentation: time spent while drawing is over before the frame's next deadline is chosen.
    bool slowFrames = false;
    int frameCalls = 0, activations = 0;
    Clock::duration longestPump{};
    // What a case expects, looked at from every frame while the animation runs: what only happens once it has
    // given up does not count.
    std::function<bool()> expected;
    bool metWhileAnimating = false;
    std::map<UINT_PTR, int> deliveredWhileAnimating;

    static std::u16string lines() {
        std::u16string text;
        for (int i = 0; i < 60; ++i) text += u"line\n";
        return text;
    }
    World() {
        check(bool(notes.connectSource({[] { return lines(); }, test::ignoreNotifications})) &&
              bool(notes.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; })), "Connect the field");
        button.bind([this] { ++activations; return Result{}; });
        // A redraw request without a draw function asks for nothing.
        check(bool(spinner.onDraw([](const DrawingEnvironment& env) {
            return env.fillRect({0, 0, 10, 10}, {1, 2, 3});
        })), "Draw the spinner");
        spinner.onFrame([this](const FrameInfo&) {
            ++frameCalls;
            if (!animating || Clock::now() >= stopAnimatingAt) return Result{};
            deliveredWhileAnimating = delivered;
            if (expected && expected()) metWhileAnimating = true;
            spinner.requestRedraw();
            return spinner.requestFrame();
        });
        DesktopConfig config;
        config.platformAccessibilityEnabled = false;
        config.renderBackend = backend;
        try {
            host = std::make_unique<detail::DesktopHost>(ui, webAppearance(), [this] {
                return layout::column({layout::drawingArea(spinner, 20), layout::component(button),
                                       layout::component(notes)}, 8, 8);
            }, scroll, config, false, true, &hooks);
        } catch (const detail::StartupError& error) {
            if (backend == RenderBackendKind::vulkan &&
                (error.failure.kind == StartupFailureKind::renderBackendUnavailable ||
                 error.failure.kind == StartupFailureKind::contextVersion)) std::exit(77);
            throw;
        }
        host->onPresented = [this] { if (slowFrames) std::this_thread::sleep_for(25ms); };
        host->hiddenSource([this] { return hidden; });
        host->coveredSource([] { return false; });
        // Twice: the system replaces a process's first ShowWindow with what its parent asked for.
        ShowWindow(host->window(), SW_SHOWNOACTIVATE);
        ShowWindow(host->window(), SW_SHOWNOACTIVATE);
        SendMessageW(host->window(), WM_SETFOCUS, 0, 0);  // a tooltip shows only in an active window
        pumpFor(200ms);
        delivered.clear();
    }

    Clock::duration pumpOnce() {
        const auto before = Clock::now();
        host->pump();
        return Clock::now() - before;
    }
    // Waits on the queue and pumps until done() or the time is up, keeping every pump's duration bounded.
    template <class Done> bool drive(Done done, Clock::duration time = budget) {
        const auto end = Clock::now() + time;
        for (;;) {
            if (done()) return true;
            if (Clock::now() >= end) return false;
            MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            longestPump = std::max(longestPump, pumpOnce());
            check(!host->failed(), "The host keeps running");
        }
    }
    // Drives until the expectation is met; while animating it must be met before the animation gives up.
    bool expect(std::function<bool()> condition) {
        metWhileAnimating = false;
        expected = condition;
        const bool met = drive([&] { return animating ? metWhileAnimating || Clock::now() >= stopAnimatingAt : condition(); });
        expected = {};
        return animating ? metWhileAnimating : met;
    }
    void checkBounded() { check(longestPump < boundedPump, "pump() returns in bounded time"); }
    void pumpFor(Clock::duration time) { drive([] { return false; }, time); }
    void animate() {
        animating = true;
        stopAnimatingAt = Clock::now() + guard;
        // The redraw makes paint() run the callbacks itself, so each frame leaves the next WM_PAINT pending.
        check(bool(spinner.requestFrame()) && bool(spinner.requestRedraw()), "Request the first frame");
    }
    void stop() {
        animating = false;
        pumpFor(200ms);
    }
    // The animation is still advancing, one frame callback after another.
    void stillAnimating() {
        const int before = frameCalls;
        check(drive([&] { return frameCalls >= before + 3; }), "The animation keeps advancing");
    }
    void post(UINT message, WPARAM w, POINT at) {
        check(PostMessageW(host->window(), message, w | own, MAKELPARAM(at.x, at.y)) != FALSE, "Queue input");
    }
    const Placement& placed(const Id& id) {
        const auto* value = detail::findPlacement(host->frame(), id);
        check(value != nullptr, "The component is placed");
        return *value;
    }
    bool tooltipShown() {
        for (const auto& item : host->frame().overlays)
            if (item.tooltip) return true;
        return false;
    }
    // What the queue holds and what is still set, for the record the ticket asks for. Ends the timers it reports.
    void report(const char* name, bool met) {
        const bool due = (HIWORD(GetQueueStatus(QS_TIMER)) & QS_TIMER) != 0;
        auto counts = animating ? deliveredWhileAnimating : delivered;
        std::cout << "  " << name << (animating ? " animating" : " stopped") << ": delivered session=" << counts[sessionTimer]
                  << " dragScroll=" << counts[dragScrollTimer] << " presentRetry=" << counts[presentRetryTimer]
                  << "; sessionDelay=" << host->scheduledTimerDelay() << " retriesSet=" << hooks.retryTimers
                  << " stillSet(drag,retry)=" << (KillTimer(host->window(), dragScrollTimer) != FALSE) << ','
                  << (KillTimer(host->window(), presentRetryTimer) != FALSE) << " timerDueUndelivered=" << due
                  << " frameCallbacks=" << frameCalls
                  << " longestPumpMs=" << std::chrono::duration_cast<std::chrono::milliseconds>(longestPump).count()
                  << " frames=" << host->frames() << " draws=" << hooks.vulkanDrawAttempts << " hover=" << bool(test::requireValue(ui.hover()))
                  << " result=" << (met ? "done" : "NOT done") << '\n';
    }
};

// HostSession::nextDeadline(): a tooltip falls due while nothing else arrives.
void tooltip(bool animated) {
    World world;
    check(bool(world.ui.addTooltip("tip", world.button, u"Tip", 200)), "Add a tooltip");
    world.slowFrames = animated;
    if (animated) world.animate();
    check(bool(world.ui.simulateHover(world.button)), "Hover the button");
    delivered.clear();
    const bool shown = world.expect([&] { return world.tooltipShown() && delivered[sessionTimer] > 0; });
    world.report("tooltip", shown);
    check(world.tooltipShown(), "The tooltip shows when its delay is over");
    check(shown, "The session timer is delivered");
    world.checkBounded();
    if (animated) world.stillAnimating();
}

// A text drag resting below the field scrolls on its timer, and stops when the drag ends.
void dragScroll(bool animated) {
    World world;
    const auto& field = world.placed("notes");
    const POINT inside{field.view.text.x + 4, field.view.text.y + 4};
    const POINT below{inside.x, field.bounds.y + field.bounds.h + 40};
    if (animated) world.animate();
    delivered.clear();
    world.post(WM_LBUTTONDOWN, MK_LBUTTON, inside);
    world.post(WM_MOUSEMOVE, MK_LBUTTON, below);
    const auto first = [&] { return world.placed("notes").view.first; };
    const bool scrolled = world.expect([&] { return first() >= 6; });
    world.report("drag", scrolled);
    check(scrolled, "The selection keeps scrolling while the pointer rests outside the field");
    world.checkBounded();
    if (animated) world.stillAnimating();
    world.post(WM_LBUTTONUP, 0, below);
    world.pumpFor(100ms);
    const auto ended = first();
    delivered.clear();
    world.pumpFor(300ms);
    check(first() == ended && delivered[dragScrollTimer] == 0, "Ending the drag ends the scrolling");
}

// A deferred frame schedules a retry. Only Vulkan defers one, so these cases run for that backend alone.
void presentRetry(bool animated) {
    World world;
    if (animated) world.animate();
    world.pumpFor(200ms);
    delivered.clear();
    const int frames = world.host->frames();
    world.hooks.acquireResultAtFrame = {world.hooks.vulkanDrawAttempts + 1, 2};  // VK_TIMEOUT
    world.spinner.requestRedraw();
    const bool retried = world.expect([&] { return delivered[presentRetryTimer] > 0; });
    const bool presented = world.host->frames() > frames;
    world.report("presentRetry", retried && presented);
    check(world.hooks.retryTimers == 1, "The deferred frame scheduled one retry");
    check(retried, "The retry timer is delivered, apart from the animation's own repaint");
    check(presented, "A frame is presented after the deferred one");
    world.checkBounded();
    if (animated) world.stillAnimating();
}

// Input, pause, resume and stop behave as they did, and a stopped animation leaves the window idle.
void playbackAndInput() {
    World world;
    world.animate();
    world.stillAnimating();
    const auto& button = world.placed("button");
    const POINT centre{button.bounds.x + button.bounds.w / 2, button.bounds.y + button.bounds.h / 2};
    world.post(WM_LBUTTONDOWN, MK_LBUTTON, centre);
    world.post(WM_LBUTTONUP, 0, centre);
    check(world.drive([&] { return world.activations == 1; }), "A click reaches the button while animating");
    world.checkBounded();
    world.hidden = true;
    world.host->hiddenSource([&] { return world.hidden; });
    world.pumpFor(100ms);
    const int paused = world.frameCalls;
    world.pumpFor(200ms);
    check(world.frameCalls == paused, "A hidden window pauses the animation");
    world.hidden = false;
    world.host->hiddenSource([&] { return world.hidden; });
    InvalidateRect(world.host->window(), nullptr, FALSE);
    check(world.drive([&] { return world.frameCalls > paused; }), "Showing the window resumes the animation");
    world.stop();
    const int paints = world.host->paintMessages();
    const int calls = world.frameCalls;
    world.pumpFor(300ms);
    check(world.host->paintMessages() == paints && world.frameCalls == calls && !world.host->scheduledTimerDelay(),
          "A stopped animation leaves nothing to paint or time");
}

// run() follows the same rule: the tooltip falls due and WM_CLOSE ends the loop while the animation goes on.
void runDeliversDueTimers() {
    World world;
    check(bool(world.ui.addTooltip("tip", world.button, u"Tip", 200)), "Add a tooltip");
    world.slowFrames = true;
    bool shownWhileAnimating = false;
    int shownAt = 0;
    const auto deadline = Clock::now() + budget;
    world.spinner.onFrame([&](const FrameInfo&) {
        ++world.frameCalls;
        if (world.tooltipShown() && delivered[sessionTimer] > 0 && !shownWhileAnimating) {
            shownWhileAnimating = true;
            shownAt = world.frameCalls;
        }
        if (Clock::now() >= deadline || (shownWhileAnimating && world.frameCalls == shownAt + 3))
            PostMessageW(world.host->window(), WM_CLOSE, 0, 0);
        world.spinner.requestRedraw();
        return Clock::now() >= deadline + 1s ? Result{} : world.spinner.requestFrame();
    });
    check(bool(world.spinner.requestFrame()) && bool(world.spinner.requestRedraw()) &&
          bool(world.ui.simulateHover(world.button)), "Start both");
    const int result = world.host->run();
    check(result == 0, "run() ends normally on WM_CLOSE");
    check(shownWhileAnimating && Clock::now() < deadline,
          "The session timer is delivered and the tooltip shows while run() keeps animating");
}

// A WM_QUIT posted by a frame still ends the loop, with its exit code.
void runKeepsQuit() {
    World world;
    bool posted = false;
    const auto deadline = Clock::now() + budget;
    world.spinner.onFrame([&](const FrameInfo&) {
        if (++world.frameCalls == 3) {
            posted = true;
            PostQuitMessage(7);
        }
        world.spinner.requestRedraw();
        return Clock::now() >= deadline ? Result{} : world.spinner.requestFrame();
    });
    check(bool(world.spinner.requestFrame()) && bool(world.spinner.requestRedraw()), "Start the animation");
    check(world.host->run() == 7 && posted, "run() returns the posted exit code");
}

// An application timer that falls due during the animation may close the host: pump() stops touching the window.
World* closing = nullptr;
void CALLBACK closeFromTimer(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    closing->host->close();
}
void timerMayCloseTheHost() {
    World world;
    closing = &world;
    world.animate();
    check(SetTimer(nullptr, 0, 50, closeFromTimer) != 0, "Set an application timer");
    const auto end = Clock::now() + budget;
    while (world.host->window() && Clock::now() < end) world.host->pump();
    check(!world.host->window() && Clock::now() < world.stopAnimatingAt,
          "The application's timer runs while the animation paints, and closes the host");
}

// A timer handled before a paint may post WM_QUIT; the loop still ends with its exit code.
void CALLBACK quitFromTimer(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    PostQuitMessage(9);
}
void timerMayPostQuit() {
    World world;
    const auto deadline = Clock::now() + budget - 2s;
    world.spinner.onFrame([&](const FrameInfo&) {
        if (++world.frameCalls == 3) check(SetTimer(nullptr, 0, 50, quitFromTimer) != 0, "Set an application timer");
        world.spinner.requestRedraw();
        return Clock::now() >= deadline ? Result{} : world.spinner.requestFrame();
    });
    check(bool(world.spinner.requestFrame()) && bool(world.spinner.requestRedraw()), "Start the animation");
    check(world.host->run() == 9 && Clock::now() < deadline, "run() returns the code the timer posted");
}

// Windows offers WM_PAINT for one window of a thread, the upper one here, for as long as it has a paint pending.
struct TwoWindows {
    World below, above;
    TwoWindows() {
        check(SetWindowPos(above.host->window(), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE,
              "Put one window above the other");
    }
    // Pumps through one host until done() or the upper animation gives up, with at most one paint of each window per call.
    template <class Done> bool pumpWhileAnimating(World& caller, Done done) {
        while (Clock::now() < above.stopAnimatingAt) {
            const int upper = above.host->paintMessages(), lower = below.host->paintMessages();
            MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            check(caller.pumpOnce() < boundedPump, "pump() returns in bounded time");
            check(above.host->paintMessages() - upper <= 1 && below.host->paintMessages() - lower <= 1,
                  "One call paints each window at most once");
            if (done()) return true;
        }
        return false;
    }
};

void redrawReachesTheWindowBelow() {
    TwoWindows windows;
    World &below = windows.below, &above = windows.above;
    above.animate();
    above.stillAnimating();
    for (World* caller : {&above, &below}) {
        const int paints = below.host->paintMessages();
        below.spinner.requestRedraw();
        check(windows.pumpWhileAnimating(*caller, [&] { return below.host->paintMessages() > paints; }),
              "A redraw of the window below is painted while the one above animates");
    }
}

void bothWindowsAnimate() {
    TwoWindows windows;
    World &below = windows.below, &above = windows.above;
    below.animate();
    above.animate();
    for (World* caller : {&above, &below}) {
        const int upper = above.frameCalls, lower = below.frameCalls;
        check(windows.pumpWhileAnimating(*caller, [&] { return above.frameCalls >= upper + 3 && below.frameCalls >= lower + 3; }),
              "Both animations advance");
    }
}

void runPaintsTheWindowBelow() {
    TwoWindows windows;
    World &below = windows.below, &above = windows.above;
    const auto deadline = Clock::now() + guard;
    const int lower = below.frameCalls;
    bool advanced = false;
    below.animate();
    above.spinner.onFrame([&](const FrameInfo&) {
        advanced = advanced || (Clock::now() < deadline && below.frameCalls >= lower + 3);
        if (advanced || Clock::now() >= deadline) PostMessageW(above.host->window(), WM_CLOSE, 0, 0);
        above.spinner.requestRedraw();
        return Clock::now() >= deadline ? Result{} : above.spinner.requestFrame();
    });
    check(bool(above.spinner.requestFrame()) && bool(above.spinner.requestRedraw()), "Start the upper animation");
    check(above.host->run() == 0 && advanced, "run() advances the window below while the one above animates");
}

// The window painted beside the one from the queue can stop the pumping host's UI: pump() dispatches nothing more.
void stopFromTheWindowBelowEndsThePump() {
    TwoWindows windows;
    World &below = windows.below, &above = windows.above;
    constexpr UINT queued = WM_APP + 100;
    const int upper = above.host->paintMessages();
    above.button.bind([]() -> Result { throw std::runtime_error("stop"); });
    bool armed = true, upperPaintedFirst = false;
    below.spinner.onFrame([&](const FrameInfo&) {
        if (!armed) return Result{};
        armed = false;
        upperPaintedFirst = above.host->paintMessages() > upper;
        MSG earlier{};  // whatever the paints have posted so far, so that the next message taken is this one
        while (PeekMessageW(&earlier, nullptr, 0, 0, PM_REMOVE | PM_QS_POSTMESSAGE)) DispatchMessageW(&earlier);
        check(PostThreadMessageW(GetCurrentThreadId(), queued, 0, 0) != FALSE, "Queue a message");
        check(!above.button.invoke(), "Stop the upper UI from below");
        return Result{};
    });
    check(bool(below.spinner.requestFrame()) && bool(below.spinner.requestRedraw()) &&
          bool(above.spinner.requestRedraw()), "Leave a paint pending in each window");
    above.host->pump();
    check(!armed && upperPaintedFirst, "The window below is painted beside the one above");
    check(above.ui.stopReason() && !above.host->window(), "The stopped host releases its window");
    MSG message{};
    check(PeekMessageW(&message, reinterpret_cast<HWND>(-1), queued, queued, PM_REMOVE) != FALSE,
          "The queued message is still in the queue");
}

void tooltipStopped() { tooltip(false); }
void tooltipAnimating() { tooltip(true); }
void dragStopped() { dragScroll(false); }
void dragAnimating() { dragScroll(true); }
void retryStopped() { presentRetry(false); }
void retryAnimating() { presentRetry(true); }
}

// Legacy case: tooltip_falls_due_when_stopped
TEST(DesktopTimers, tooltipStopped) {
    tooltipStopped();
}

// Legacy case: tooltip_falls_due_while_animating
TEST(DesktopTimers, tooltipAnimating) {
    tooltipAnimating();
}

// Legacy case: drag_scrolls_when_stopped
TEST(DesktopTimers, dragStopped) {
    dragStopped();
}

// Legacy case: drag_scrolls_while_animating
TEST(DesktopTimers, dragAnimating) {
    dragAnimating();
}

// Legacy case: playback_and_input
TEST(DesktopTimers, playbackAndInput) {
    playbackAndInput();
}

// Legacy case: run_delivers_due_timers
TEST(DesktopTimers, runDeliversDueTimers) {
    runDeliversDueTimers();
}

// Legacy case: run_keeps_wm_quit
TEST(DesktopTimers, runKeepsQuit) {
    runKeepsQuit();
}

// Legacy case: timer_may_close_the_host
TEST(DesktopTimers, timerMayCloseTheHost) {
    timerMayCloseTheHost();
}

// Legacy case: timer_may_post_quit
TEST(DesktopTimers, timerMayPostQuit) {
    timerMayPostQuit();
}

// Legacy case: redraw_reaches_the_window_below
TEST(DesktopTimers, redrawReachesTheWindowBelow) {
    redrawReachesTheWindowBelow();
}

// Legacy case: both_windows_animate
TEST(DesktopTimers, bothWindowsAnimate) {
    bothWindowsAnimate();
}

// Legacy case: run_paints_the_window_below
TEST(DesktopTimers, runPaintsTheWindowBelow) {
    runPaintsTheWindowBelow();
}

// Legacy case: stop_from_the_window_below_ends_the_pump
TEST(DesktopTimers, stopFromTheWindowBelowEndsThePump) {
    stopFromTheWindowBelowEndsThePump();
}

// Legacy case: deferred_frame_retries_when_stopped
TEST(DesktopDeferredFrames, retryStopped) {
    retryStopped();
}

// Legacy case: deferred_frame_retries_while_animating
TEST(DesktopDeferredFrames, retryAnimating) {
    retryAnimating();
}

int main(int argc, char** argv) {
    // The case inventory lists the cases without any of the setup below.
    if (argc == 2 && std::string_view(argv[1]) == "--gtest_list_tests") {
        testing::InitGoogleTest(&argc, argv);
        return RUN_ALL_TESTS();
    }
    if (argc != 2) return 1;
    backend = std::strcmp(argv[1], "vulkan") == 0 ? RenderBackendKind::vulkan : RenderBackendKind::openGL;
    std::cout << std::unitbuf;
    std::mutex mutex;
    std::condition_variable finished;
    bool done = false;
    std::thread watchdog([&] {
        std::unique_lock lock(mutex);
        if (!finished.wait_for(lock, 75s, [&] { return done; })) {
            std::cerr << "desktop_timers: watchdog expired\n";
            std::_Exit(3);
        }
    });
    const auto hook = SetWindowsHookExW(WH_GETMESSAGE, filterQueue, nullptr, GetCurrentThreadId());
    testing::InitGoogleTest(&argc, argv);
    if (backend != RenderBackendKind::vulkan) {
        GTEST_FLAG_SET(filter, "DesktopTimers.*");
    }
    const int result = hook ? RUN_ALL_TESTS() : 1;
    if (hook) UnhookWindowsHookEx(hook);
    {
        std::lock_guard lock(mutex);
        done = true;
    }
    finished.notify_one();
    watchdog.join();
    return result;
}
