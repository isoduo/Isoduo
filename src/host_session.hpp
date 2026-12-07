#pragma once
// Host logic shared by the native desktop hosts. A host translates native events into calls on a
// HostSession and supplies the window adapter it works through.
#include "client_geometry.hpp"
#include "core_internal.hpp"
#include "isoduo/layout.hpp"
#include "pointer_routing.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>

namespace isoduo::detail {
// A native pointer event, in client pixels.
struct PointerInput {
    PointerAction action = PointerAction::move;
    int x = 0, y = 0;
    bool shift = false;
    std::uint64_t now = 0; // milliseconds on the host's monotonic clock
};

// A turn of the wheel at a point.
struct WheelInput {
    int x = 0, y = 0;
    int amount = 0;
    bool horizontal = false; // a horizontal wheel or tilt
    bool shift = false;
};

class HostSession {
public:
    // What a HostSession needs from the native window.
    class Window {
    public:
        virtual ~Window() = default;
        virtual ClientGeometry geometry() const = 0;
        // The window's contents are out of date: draw another frame.
        virtual void requestRedraw() {}
        // The session needs a current frame before it can act. A host that has more to do around layout
        // overrides this and calls arrange() itself.
        virtual void arrangeFrame(HostSession& session) { session.arrange(); }
        // Keeps the pointer's events coming while a press is held, also outside the window. Wayland and X11
        // do this by themselves.
        virtual void capturePointer() {}
        virtual void releasePointer() {}
    };

    HostSession(Window& window, HostClaim& claim, Ui& ui, const Appearance& appearance, TextMeasure& measure,
                std::function<layout::Node()> page, ScrollState& scroll)
        : window_(window), claim_(claim), ui_(ui), appearance_(appearance), measure_(measure),
          page_(std::move(page)), scroll_(scroll) {}

    // Lays the page out for the window's geometry and makes the result the current frame. A rejected
    // layout keeps the previous frame, minus the entries of removed components. Without a `reveal` of
    // its own it scrolls the pending target into view; either way the pending target is used up.
    void arrange(std::string_view reveal = {});
    // Lays the page out for any geometry and leaves the current frame alone.
    Frame arrangePage(const ClientGeometry& geometry, std::string_view reveal);
    // The same with another scroll state, so the session's own stays as it is.
    Frame arrangePage(const ClientGeometry& geometry, ScrollState& scroll, std::string_view reveal);
    // The current frame is out of date: the UI changed since it was arranged.
    void invalidateLayout() { layoutDirty_ = true; }
    // True after invalidateLayout() and while the window's geometry differs from the arranged one.
    bool layoutNeeded() const;
    const Frame& frame() const { return frame_; }
    // The geometry of the last arrange().
    const ClientGeometry& geometry() const { return geometry_; }
    // True while the page is being laid out.
    bool arranging() const { return arranging_; }

    // Scrolls `target` into view at the next arrange(). It replaces an earlier pending target.
    void reveal(Id target);
    // Forgets the pending target.
    void dropReveal() { reveal_.clear(); }
    // The target the next arrange() scrolls into view, or empty.
    const Id& revealTarget() const { return reveal_; }
    // A key press has reached the UI: a key that moves a row cursor reveals the focused component's row.
    void revealRowCursor(Key key);
    // Input has run: a component that gained focus through it is revealed.
    void afterInput(std::string_view focusBefore);

    // The UI changed: the frame needs layout and the window another draw.
    void invalidate();
    // A press, move or release of the left or right button.
    void pointer(const PointerInput& input);
    void wheel(const WheelInput& input);
    // The pointer left the window. A held drag keeps its hover.
    void pointerLeft();
    // The held press ends without acting: capture or window focus is lost, or the window is hidden.
    void cancelPointer();
    // When a text drag held outside its field next scrolls, on the clock of PointerInput::now.
    std::optional<std::uint64_t> dragDeadline() const { return textScrollDeadline_; }
    // Scrolls that drag again once its deadline is reached.
    void continueDrag(std::uint64_t now);
    // Cancels the pending repeat. The drag stays held; its next move may schedule a repeat again.
    void stopDragScroll() { textScrollDeadline_.reset(); }

private:
    Frame buildFrame(const ClientGeometry& geometry, ScrollState& scroll, std::string_view reveal);
    // Input and IME may already have arranged the state that is about to be used.
    void arrangeIfNeeded();
    void dragText(int x, int y, std::uint64_t now);
    void clearDrag();
    void capture();
    bool beginThumbDrag(const Placement* hit, int x, int y);

    Window& window_;
    HostClaim& claim_;
    Ui& ui_;
    const Appearance& appearance_;
    TextMeasure& measure_;
    std::function<layout::Node()> page_;
    ScrollState& scroll_;
    Frame frame_;
    Id reveal_;
    ClientGeometry geometry_;
    bool layoutDirty_ = true;
    bool arranging_ = false;
    bool leftPressed_ = false, rightPressed_ = false;
    bool captured_ = false;
    std::optional<TextFieldHandle> textDrag_;
    std::optional<std::uint64_t> textScrollDeadline_;
    std::pair<int, int> textDragPoint_{};
    Id sliderDrag_;
    std::optional<ThumbGrab> thumbDrag_;
};
}
