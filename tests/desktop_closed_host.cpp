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
}

int main() {
    std::cout << std::unitbuf;  // a crash in a case must not lose the report of the ones before it
    const test::Case cases[] = {
        {"a move that closes the host requests no redraw", moveThatClosesTheHostRequestsNoRedraw},
        {"a press that closes the host while finishing the composition", pressThatClosesTheHostWhileFinishingTheComposition},
    };
    return test::run("desktop_closed_host", cases);
}
