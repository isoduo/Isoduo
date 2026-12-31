#include "desktop_host.hpp"
#include "settings_demo.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace isoduo;
using namespace settingsDemo;

struct InputUnavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

POINT center(Rect bounds) {
    require(bounds.w > 0 && bounds.h > 0, "Expected visible input geometry");
    return {bounds.x + bounds.w / 2, bounds.y + bounds.h / 2};
}

class Trial {
public:
    Trial(const Appearance& appearance, bool geometryOnly)
        : host_(demo_.ui, appearance, [this] { return demo_.page(); }, demo_.scroll, DesktopConfig{}, false, geometryOnly),
          window_(host_.window()), geometryOnly_(geometryOnly) {
        host_.clientSize(800, 540);
        if (geometryOnly_) {
            settle();
            return;
        }
        ShowWindow(window_, SW_SHOW);
        SetForegroundWindow(window_);
        settle();
        if ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000)
            throw InputUnavailable("Mouse button already held");
    }

    ~Trial() {
        if (leftButtonDown_) {
            INPUT release{};
            release.type = INPUT_MOUSE;
            release.mi.dwFlags = MOUSEEVENTF_LEFTUP;
            // Release our injected press even if the foreground window changed.
            SendInput(1, &release, sizeof(INPUT));
        }
    }

    void run(std::string_view name) {
        require(bool(demo_.nav.select({"items"})), "Could not select Items");
        // The initial focus reveal can scroll General. Items shares its scroll
        // state, so explicitly start this fixture at the top of the new page.
        demo_.scroll.offset = 0;
        settle();
        std::cout << "Items maximum=" << frame().maximum << " offset=" << frame().offset
                  << " extent=" << frame().extent << '\n';
        require(frame().maximum > 0, "Items must have a scrollable page");
        require(frame().offset == 0, "Items must start at the top");
        if (name == "RI03") {
            dragPageToTop();
        } else if (name == "RI01") {
            marker();
        } else {
            modal();
        }
    }

private:
    Demo demo_{AboutInfo{}};
    detail::DesktopHost host_;
    HWND window_;
    bool geometryOnly_;
    bool leftButtonDown_ = false;

    const Frame& frame() const { return host_.frame(); }

    void guard() const {
        DWORD owner = 0;
        GetWindowThreadProcessId(window_, &owner);
        if (owner != GetCurrentProcessId() || GetForegroundWindow() != window_)
            throw InputUnavailable("Test window lost foreground ownership");
    }

    // Injected input arrives asynchronously. A step with a visible effect waits for it, for at most two seconds;
    // the caller's own assertion then reports a missing effect. Cursor moves, presses and the steps that assert
    // nothing moved have no effect to wait for, so they pump for a fixed time.
    void settle(const std::function<bool()>& reached = {}) {
        if (geometryOnly_) {
            host_.pump();
        } else {
            const auto end = GetTickCount64() + (reached ? 2000 : 100);
            do {
                host_.pump();
                guard();
                if (reached) {
                    host_.paint();
                    if (reached()) break;
                }
                Sleep(5);
            } while (GetTickCount64() < end);
        }
        host_.paint();
        require(!host_.failed(), "Desktop host failed");
    }

    void target(POINT point) const {
        guard();
        if (WindowFromPoint(point) != window_)
            throw InputUnavailable("Pointer target is outside the visible test window");
    }

    void move(POINT client, const std::function<bool()>& reached = {}) {
        require(ClientToScreen(window_, &client) != 0, "Could not map client point");
        target(client);
        if (!SetCursorPos(client.x, client.y)) throw InputUnavailable("Cursor movement unavailable");
        settle(reached);
    }

    void send(INPUT* inputs, UINT count, const std::function<bool()>& reached) {
        guard();
        const UINT sent = SendInput(count, inputs, sizeof(INPUT));
        // Part of a press and release may have been taken: the last event that was tells what is still held.
        if (sent > 0 && inputs[sent - 1].type == INPUT_MOUSE)
            leftButtonDown_ = inputs[sent - 1].mi.dwFlags == MOUSEEVENTF_LEFTDOWN;
        if (sent != count) throw InputUnavailable("Native input was refused");
        settle(reached);
    }

    void mouse(DWORD first, DWORD second = 0, const std::function<bool()>& reached = {}) {
        POINT point{};
        if (!GetCursorPos(&point)) throw InputUnavailable("Could not read cursor position");
        target(point);
        INPUT inputs[2]{};
        inputs[0].type = inputs[1].type = INPUT_MOUSE;
        inputs[0].mi.dwFlags = first;
        inputs[1].mi.dwFlags = second;
        send(inputs, second ? 2 : 1, reached);
    }

    void key(WORD code, DWORD flags, const std::function<bool()>& reached) {
        if (GetFocus() != window_) throw InputUnavailable("Test window lost keyboard focus");
        INPUT inputs[2]{};
        for (auto& input : inputs) {
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = flags ? 0 : code;
            input.ki.wScan = flags ? code : 0;
            input.ki.dwFlags = flags;
        }
        inputs[1].ki.dwFlags |= KEYEVENTF_KEYUP;
        send(inputs, 2, reached);
    }

    template<class Handle>
    Placement placed(const Handle& handle) const {
        const auto* placement = frame().find(handle);
        require(placement != nullptr, "Expected a placed demo component");
        return *placement;
    }

    void openNote() {
        require(bool(demo_.itemsAdd.invoke()), "Could not open Add Item");
        settle();
        require(frame().modal && demo_.itemDialog.isOpen().value == true, "Expected Add Item dialog");
    }

    void marker() {
        openNote();
        require(bool(demo_.itemNote.setValue(u"first line\nsecond line\nthird line")), "Could not seed note");
        settle();
        const auto note = placed(demo_.itemNote);
        require(note.view.lines.size() == 3 && note.view.first == 0, "Expected three note lines");
        // Start with the caret elsewhere so a right-click that leaves it unchanged also fails.
        require(bool(demo_.itemNote.focus()) && bool(demo_.itemNote.select(0, 0)), "Could not set initial caret");
        settle();
        const auto focused = placed(demo_.itemNote);
        require(focused.view.lines.size() == 3 && focused.view.first == 0, "Expected all three note lines after focus");
        const int secondRow = focused.view.text.y + focused.view.lines[1].top + focused.view.rowHeight / 2;
        const POINT markerTarget{focused.caretX(17), secondRow};
        require(intersect(focused.view.text, focused.clip).contains(markerTarget.x, markerTarget.y),
                "RI01 second-line marker target must be visible");
        if (geometryOnly_) return;
        move(markerTarget);
        mouse(MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, [this] { return frame().menuPanel() != nullptr; });
        const auto* menu = frame().menuPanel();
        require(menu && menu->id == "items.dialog.note/menu", "RI01 right-click did not open the note context menu");
        key(VK_ESCAPE, 0, [this] { return frame().menuPanel() == nullptr; });
        require(frame().menuPanel() == nullptr, "RI01 Escape did not dismiss the menu");
        const auto marked = [this] { return demo_.itemNote.draft().value == u"first line\nsecond# line\nthird line"; };
        key('#', KEYEVENTF_UNICODE, marked);
        require(marked(),
                "RI01 marker must land immediately after 'second' on line two");
    }

    void positionPageAtBottom() {
        const int maximum = frame().maximum;
        demo_.scroll.offset = maximum;
        settle();
        require(maximum > 0 && frame().offset == maximum, "Expected the Items page at the bottom");
    }

    void dragPageToTop() {
        positionPageAtBottom();
        const auto start = center(frame().thumb);
        const int travel = frame().track.h - frame().thumb.h;
        require(travel >= 8, "Expected room for intermediate thumb positions");
        require(frame().track.contains(start.x, start.y - travel), "RI03 drag endpoint must be on the track");
        if (geometryOnly_) return;
        std::array<int, 5> offsets{frame().offset};
        move(start);
        mouse(MOUSEEVENTF_LEFTDOWN);
        for (int step = 1; step <= 4; ++step) {
            move({start.x, start.y - travel * step / 4},
                 [&, previous = offsets[step - 1]] { return frame().offset < previous; });
            offsets[step] = frame().offset;
            std::cout << "RI03 step " << step << ": " << offsets[step] << '/' << offsets.front() << '\n';
        }
        mouse(MOUSEEVENTF_LEFTUP);
        require(std::ranges::adjacent_find(offsets, std::less_equal{}) == offsets.end(),
                "RI03 page motion must be strictly monotonic");
        require(offsets.back() == 0 && frame().offset == 0 && demo_.scroll.offset == 0,
                "RI03 page must stop at its original top");
    }

    void modal() {
        RECT windowBounds{};
        require(GetWindowRect(window_, &windowBounds) != 0 &&
                SetWindowPos(window_, nullptr, 0, 0, 660, windowBounds.bottom - windowBounds.top,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != 0 &&
                GetWindowRect(window_, &windowBounds) != 0 &&
                windowBounds.right - windowBounds.left == 660, "RI04 requires a 660-pixel window");
        settle();
        positionPageAtBottom();
        const auto start = center(frame().thumb);
        const int travel = frame().track.h - frame().thumb.h;
        require(travel >= 8, "RI04 requires a scrollable page behind the dialog");
        require(frame().track.contains(start.x, start.y - travel), "RI04 drag endpoint must be on the track");
        const int before = frame().offset;
        openNote();
        const auto dropdownOpen = [this] {
            return std::ranges::any_of(frame().overlays, [](const Placement& placement) {
                return placement.id == "items.dialog.note.color" && placement.dropdownPanel;
            });
        };
        require(!dropdownOpen(), "RI04 color dropdown should start closed");
        const auto colorPlacement = placed(demo_.itemNoteColor);
        const auto color = center(colorPlacement.bounds);
        require(colorPlacement.clip.contains(color.x, color.y), "RI04 color dropdown target must be visible");
        require(frame().offset == before, "RI04 setup must preserve the page offset");
        if (geometryOnly_) return;
        move(color);
        mouse(MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, dropdownOpen);
        require(dropdownOpen(), "RI04 color dropdown did not open");
        key(VK_ESCAPE, 0, [&] { return !dropdownOpen(); });
        require(!dropdownOpen() && frame().modal && frame().offset == before,
                "RI04 dropdown dismissal must leave the dialog and page position intact");
        move(start);
        mouse(MOUSEEVENTF_LEFTDOWN);
        bool pageStayedStill = frame().modal && frame().offset == before;
        for (int step = 1; step <= 3; ++step) {
            move({start.x, start.y - travel * step / 3});
            pageStayedStill = pageStayedStill && frame().modal && frame().offset == before;
        }
        mouse(MOUSEEVENTF_LEFTUP);
        require(pageStayedStill, "RI04 modal must block page movement during drag");
        require(frame().modal && frame().offset == before && demo_.scroll.offset == before,
                "RI04 modal must block page movement after drag");
    }
};
} // namespace

int main(int argc, char** argv) {
    const bool geometryOnly = argc == 4 && std::string_view(argv[3]) == "--geometry";
    char isolated[2]{};
    if (!geometryOnly && (GetEnvironmentVariableA("ISODUO_ISOLATED_POINTER_TRIAL", isolated, sizeof(isolated)) != 1 ||
        isolated[0] != '1')) {
        std::cerr << "Unavailable: isolated Windows input runner required\n";
        return 77;
    }
    try {
        require(argc == 3 || geometryOnly, "Expected appearance and RI case");
        const std::string_view appearance = argv[1];
        const std::string_view name = argv[2];
        require(appearance == "web" || appearance == "material", "Unknown appearance");
        require(name == "RI01" || name == "RI03" || name == "RI04", "Unknown RI case");
        if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
            throw InputUnavailable("Per-monitor DPI awareness unavailable");
        Trial(appearance == "web" ? webAppearance() : materialAppearance(), geometryOnly).run(name);
        std::cout << name << ' ' << appearance << " passed\n";
        return 0;
    } catch (const InputUnavailable& e) {
        std::cerr << "Unavailable: " << e.what() << '\n';
        return 77;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
