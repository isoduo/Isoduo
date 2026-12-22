#pragma once
#include "async_clipboard.hpp"
#include "client_geometry.hpp"
#include "isoduo/desktop.hpp"
#include "ime.hpp"
#include "linux_preferences.hpp"
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace isoduo::detail {
class EglWindow;
struct NativeEvent {
    enum class Kind {
        redraw, close, destroyed, focus, keyDown, keyUp, motion, leave, press, release,
        rightPress, rightRelease, wheel, horizontalWheel, captureLost, visibility, leftOutputs, clipboard, imeEdit
    };
    Kind kind;
    int x = 0, y = 0, amount = 0;
    bool focused = false, visible = false, shift = false;
    KeyPress key;
    std::u16string text;
    std::optional<std::uint32_t> inputSerial;
    std::optional<ClipboardDelivery> clipboard;
    std::optional<ImeEdit> ime;
    explicit NativeEvent(Kind value) : kind(value) {}
};
class LinuxWindow {
public:
    virtual ~LinuxWindow() = default;
    virtual const NativeWindow& reference() const = 0;
    virtual EglWindow& renderWindow() = 0;
    virtual void title(std::string_view value) = 0;
    virtual std::optional<std::pair<int, int>> screenOrigin() const { return {}; }
    virtual bool poll(int timeoutMs) = 0;
    std::function<void(int)> observeWait;
    virtual AsyncClipboard& clipboard() = 0;
    virtual void clipboardSerial(std::uint32_t) {}
    virtual void handoffClipboard() {}
    virtual void updateIme(const std::optional<ImeState>&, bool) {}
    virtual bool prepareFrame() { return true; }
    virtual void requestFrame() {}
    virtual void discardFrame() {}
    virtual void deferFrame() { discardFrame(); }
    virtual bool x11InputMethodOpen() const { return false; }
    virtual void fullscreenForTest() {}
    // X11 only: chooses how key releases are read, whatever the server offered at creation.
    virtual void detectableRepeatForTest(bool) {}
    // Windows without a window manager all open at the same origin. Wayland has no client positioning.
    virtual void placeForTest(int, int) {}
    virtual void pointerToClient(NativeEvent&) const {}
    ClientGeometry geometry() const { return geometry_; }
    void observePreferences(LinuxPreferenceMonitor& monitor) { preferences_ = &monitor; }
    std::vector<NativeEvent> events;

protected:
    int pollFileDescriptors(std::span<pollfd> descriptors, int timeout);
    void imeEdited(ImeEdit edit) {
        events.emplace_back(NativeEvent::Kind::imeEdit).ime = std::move(edit);
    }
    void clipboardDelivered(ClipboardDelivery delivery) {
        events.emplace_back(NativeEvent::Kind::clipboard).clipboard = std::move(delivery);
    }
    ClientGeometry geometry_;

private:
    LinuxPreferenceMonitor* preferences_ = nullptr;
};
std::unique_ptr<LinuxWindow> makeWaylandWindow(const DesktopConfig&);
std::unique_ptr<LinuxWindow> makeX11Window(const DesktopConfig&);
KeyPress linuxKey(unsigned symbol, bool shift, bool ctrl);
bool linuxKeyDownAllowed(unsigned symbol, bool alt);
}
