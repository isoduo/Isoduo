#include <gtest/gtest.h>
// What the Win32 host does with a native message after the application's own code, run for that message, closed the host
// (#311). The window is gone and the claim on the Ui is released, so the rest of the message may touch neither.
#include "desktop_host.hpp"
#include "check.hpp"
#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

using namespace isoduo;
using test::check;

namespace {
struct Page {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    ScrollState scroll;
    DesktopConfig config;
    Page() { config.platformAccessibilityEnabled = false; }
};

// The window handle of every redraw request a host makes. A request for no window (a null handle) is a redraw of every
// window the system can find, so a host whose window is gone makes none.
struct Redraws {
    std::vector<HWND> windows;
    void watch(detail::DesktopHost& host) { host.redrawObserver([this](HWND window) { windows.push_back(window); }); }
    bool askedForNoWindow() const { return std::find(windows.begin(), windows.end(), nullptr) != windows.end(); }
};

LPARAM at(int x, int y) { return MAKELPARAM(x, y); }

// A drag whose write closes the host: the move that carried it asks for no redraw of a window that is gone.
void moveThatClosesTheHostRequestsNoRedraw() {
    Page page;
    auto& ui = page.ui;
    int volume = 50;
    std::function<void()> onWrite;
    auto slider = test::requireValue(ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 1}));
    check(bool(slider.connectSource({[&] { return volume; }, test::ignoreNotifications})) &&
          bool(slider.connectImmediate([&](const Change<SliderHandle>& change) {
              volume = change.value;
              if (auto run = std::exchange(onWrite, {})) run();
              return Result{};
          })), "Connect the slider");
    detail::DesktopHost host(ui, webAppearance(), [&] { return layout::column({layout::component(slider)}, 0, 0); },
                             page.scroll, page.config, false, true, nullptr);
    Redraws redraws;
    redraws.watch(host);
    host.paint();
    const auto* placed = host.frame().find(slider);
    check(placed != nullptr, "The slider is placed");
    if (!placed) return;
    const auto track = placed->sliderTrack;
    const int y = track.y + track.h / 2;
    const HWND window = host.window();
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, at(track.x + track.w / 10, y));
    check(volume != 50 && !redraws.windows.empty(), "The press writes the value, and the host redraws its window");
    onWrite = [&] { host.close(); };
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, at(track.x + track.w * 9 / 10, y));
    check(!onWrite && host.window() == nullptr, "The drag's write closed the host");
    check(!redraws.askedForNoWindow(), "The closed host asked for no window to be redrawn");
}

// A press while the input method composes: the host asks it to finish first, and what that runs closes the host. That
// path needs an input context for the window; without one the case is skipped.
void pressThatClosesTheHostWhileFinishingTheComposition() {
    Page page;
    auto& ui = page.ui;
    auto name = test::requireValue(ui.addTextField({.id = "name", .label = u"Name", .value = u"ab"}));
    auto reader = test::requireValue(ui.addList({.id = "reader", .label = u"Reader"}, {{{"a"}, u"A"}}));
    detail::DesktopHost host(ui, webAppearance(), [&] {
        return layout::column({layout::component(name), layout::component(reader)}, 0, 0);
    }, page.scroll, page.config, false, true, nullptr);
    Redraws redraws;
    redraws.watch(host);
    bool close = false;
    check(bool(name.connectSource({[] { return std::u16string(u"ab"); }, test::ignoreNotifications})) &&
          bool(name.connectImmediate([](const Change<TextFieldHandle>&) { return Result{}; })), "Connect the field");
    // Giving up the composition captures the semantic tree, whose readers are application code.
    check(bool(reader.connectSource({[&] {
              if (std::exchange(close, false)) host.close();
              return std::optional<OptionValue>{};
          }, test::ignoreNotifications})), "Connect a reader that closes the host");
    auto subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
    host.paint();
    const auto* placed = host.frame().find(name);
    check(placed != nullptr, "The field is placed");
    if (!placed) return;
    check(bool(name.focus()) && bool(detail::access(ui).compositionUpdate(u"x", 1)), "The field composes");
    const HWND window = host.window();
    // The window has the focus before the press, so the press changes none (WM_SETFOCUS), and the host follows the
    // focused field with the window's input context.
    SetFocus(window);
    if (HIMC context = ImmGetContext(window)) {
        ImmReleaseContext(window, context);
    } else {
        std::cout << "SKIP the window has no input context\n";
        std::exit(77);
    }
    const auto editor = placed->textField.editor;
    close = true;
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, at(editor.x + 2, editor.y + editor.h / 2));
    check(!close && host.window() == nullptr, "Finishing the composition closed the host");
    check(!redraws.askedForNoWindow(), "The closed host asked for no window to be redrawn");
}
// The focus messages read the application's sources whenever the Ui captures the semantic tree, before and after each
// operation, and syncing the input method can run the page. Whichever of those closes the host, the message ends there
// (#331).
struct FocusPage : Page {
    ButtonHandle button = test::requireValue(ui.addButton({.id = "button", .label = u"Button"}));
    TextFieldHandle name = test::requireValue(ui.addTextField({.id = "name", .label = u"Name", .value = u"ab"}));
    TooltipHandle tip = test::requireValue(ui.addTooltip("tip", button, u"Tip", 100));
    ListHandle reader = test::requireValue(ui.addList({.id = "reader", .label = u"Reader"}, {{{"a"}, u"A"}}));
    int reads = 0;
    std::function<void()> onRead;
    detail::DesktopHost host{ui, webAppearance(), [this] {
        return layout::column({layout::component(button), layout::component(name), layout::component(reader)}, 0, 0);
    }, scroll, config, false, true, nullptr};
    Redraws redraws;
    Subscription subscription;

    FocusPage() {
        redraws.watch(host);
        check(bool(reader.connectSource({[this] {
                  ++reads;
                  if (onRead) onRead();
                  return std::optional<OptionValue>{};
              }, test::ignoreNotifications})), "Connect a reader");
        subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
        host.paint();
    }
    // How often one operation on the Ui that changes nothing reads the source: half before it and half after it.
    int readsOfOneOperation() {
        reads = 0;
        detail::access(ui).cancelInput();
        return reads;
    }
};

enum class Capture { before, after };

// Closes the host in one capture of the message's `operation`th operation on the Ui.
void closeDuring(FocusPage& page, UINT message, int operation, Capture capture) {
    const int perOperation = page.readsOfOneOperation();
    check(perOperation > 0 && perOperation % 2 == 0, "An operation reads the source before and after");
    const int closeAt = (operation - 1) * perOperation + (capture == Capture::before ? 1 : perOperation / 2 + 1);
    const HWND window = page.host.window();
    page.reads = 0;
    page.onRead = [&] { if (page.reads == closeAt) page.host.close(); };
    SendMessageW(window, message, 0, 0);
    page.onRead = {};
    check(page.host.window() == nullptr, "Reading the source closed the host");
    check(!page.redraws.askedForNoWindow(), "The closed host asked for no window to be redrawn");
    check(page.reads == operation * perOperation, "The message ran no operation on the Ui after the one the host closed in");
}

// A Ui no host has activated shows no tooltip.
void checkLeftInactive(FocusPage& page) {
    check(bool(page.ui.simulateHover(page.button)), "Rest the pointer on the button");
    detail::access(page.ui).tooltipTime(1000);
    check(!test::requireValue(page.tip.visible()), "The closed host left the released Ui inactive");
}

// A focus gain changes the Ui in one operation.
void focusGainThatClosesTheHost(Capture capture) {
    FocusPage page;
    closeDuring(page, WM_SETFOCUS, 1, capture);
    checkLeftInactive(page);
}

// With a focused field, syncing the input method then reads the edit session twice: the host's read (the second
// operation) and the session's (the third).
void focusGainThatClosesTheHostWhileSyncingTheInputMethod(int operation, Capture capture) {
    FocusPage page;
    check(bool(page.name.focus()) && !page.host.imeAssociated(), "The field has the focus; the input method is not synced");
    closeDuring(page, WM_SETFOCUS, operation, capture);
    check(!page.host.imeAssociated(), "The closed host attached no input context");
}

// With a focused field, a focus loss reads its edit session for the input method's log first, then changes the Ui in
// one operation. Without one, that change is its only operation.
void focusLossThatClosesTheHost(int operation, Capture capture, bool fieldFocused = true) {
    FocusPage page;
    if (fieldFocused) check(bool(page.name.focus()), "The field has the focus");
    SendMessageW(page.host.window(), WM_SETFOCUS, 0, 0);
    closeDuring(page, WM_KILLFOCUS, operation, capture);
}

// Syncing the input method arranges a focused field that the last frame does not have, which runs the page.
void focusThatClosesTheHostFromThePage() {
    Page page;
    auto& ui = page.ui;
    auto name = test::requireValue(ui.addTextField({.id = "name", .label = u"Name", .value = u"ab"}));
    auto button = test::requireValue(ui.addButton({.id = "button", .label = u"Button"}));
    bool showName = false;
    std::function<void()> onPage;
    detail::DesktopHost host(ui, webAppearance(), [&] {
        if (auto run = std::exchange(onPage, {})) run();
        return showName ? layout::column({layout::component(button), layout::component(name)}, 0, 0)
                        : layout::column({layout::component(button)}, 0, 0);
    }, page.scroll, page.config, false, true, nullptr);
    Redraws redraws;
    redraws.watch(host);
    host.paint();
    showName = true;
    check(bool(name.focus()) && host.frame().find(name) == nullptr, "The focused field is not arranged yet");
    onPage = [&] { host.close(); };
    SendMessageW(host.window(), WM_SETFOCUS, 0, 0);
    check(!onPage && host.window() == nullptr, "The page closed the host");
    check(!redraws.askedForNoWindow(), "The closed host asked for no window to be redrawn");
}
}

// Legacy case: a move that closes the host requests no redraw
TEST(DesktopClosedHost, moveThatClosesTheHostRequestsNoRedraw) {
    moveThatClosesTheHostRequestsNoRedraw();
}

// Legacy case: a press that closes the host while finishing the composition
TEST(DesktopClosedHost, pressThatClosesTheHostWhileFinishingTheComposition) {
    pressThatClosesTheHostWhileFinishingTheComposition();
}

// Legacy case: a focus gain closed by the capture before it
TEST(DesktopClosedHost, aFocusGainClosedByTheCaptureBeforeIt) {
    focusGainThatClosesTheHost(Capture::before);
}

// Legacy case: a focus gain closed by the capture after it
TEST(DesktopClosedHost, aFocusGainClosedByTheCaptureAfterIt) {
    focusGainThatClosesTheHost(Capture::after);
}

// Legacy case: a focus gain closed by the capture before the host's read of the edit session
TEST(DesktopClosedHost, aFocusGainClosedByTheCaptureBeforeTheHostSReadOfTheEditSession) {
    focusGainThatClosesTheHostWhileSyncingTheInputMethod(2, Capture::before);
}

// Legacy case: a focus gain closed by the capture after the host's read of the edit session
TEST(DesktopClosedHost, aFocusGainClosedByTheCaptureAfterTheHostSReadOfTheEditSession) {
    focusGainThatClosesTheHostWhileSyncingTheInputMethod(2, Capture::after);
}

// Legacy case: a focus gain closed by the capture before the session's read of the edit session
TEST(DesktopClosedHost, aFocusGainClosedByTheCaptureBeforeTheSessionSReadOfTheEditSession) {
    focusGainThatClosesTheHostWhileSyncingTheInputMethod(3, Capture::before);
}

// Legacy case: a focus gain closed by the capture after the session's read of the edit session
TEST(DesktopClosedHost, aFocusGainClosedByTheCaptureAfterTheSessionSReadOfTheEditSession) {
    focusGainThatClosesTheHostWhileSyncingTheInputMethod(3, Capture::after);
}

// Legacy case: a focus gain closed by the page
TEST(DesktopClosedHost, focusThatClosesTheHostFromThePage) {
    focusThatClosesTheHostFromThePage();
}

// Legacy case: a focus loss closed by the capture before the log's read
TEST(DesktopClosedHost, aFocusLossClosedByTheCaptureBeforeTheLogSRead) {
    focusLossThatClosesTheHost(1, Capture::before);
}

// Legacy case: a focus loss closed by the capture before it
TEST(DesktopClosedHost, aFocusLossClosedByTheCaptureBeforeIt) {
    focusLossThatClosesTheHost(2, Capture::before);
    focusLossThatClosesTheHost(1, Capture::before, false);
}

// Legacy case: a focus loss closed by the capture after it
TEST(DesktopClosedHost, aFocusLossClosedByTheCaptureAfterIt) {
    focusLossThatClosesTheHost(2, Capture::after);
    focusLossThatClosesTheHost(1, Capture::after, false);
}
