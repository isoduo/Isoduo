#pragma once
// Host logic shared by the native desktop hosts. A host translates native events into calls on a
// HostSession and supplies the window adapter it works through.
#include "client_geometry.hpp"
#include "core_internal.hpp"
#include "isoduo/layout.hpp"
#include "pointer_routing.hpp"
#include <chrono>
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
    using Clock = std::chrono::steady_clock;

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
        // Forgets a pending scroll-into-view target.
        virtual void dropReveal() {}
        // Keeps the pointer's events coming while a press is held, also outside the window. Wayland and X11
        // do this by themselves.
        virtual void capturePointer() {}
        virtual void releasePointer() {}
        // The time tooltips and animations run on.
        virtual Clock::time_point now() const { return Clock::now(); }
        // True when the window system says when to draw the next frame, so the session reports no time for it.
        virtual bool pacesFrames() const { return false; }
        // True while other windows cover this one and the window system will not say when it shows again.
        virtual bool covered() const { return false; }
    };

    HostSession(Window& window, HostClaim& claim, Ui& ui, const Appearance& appearance, TextMeasure& measure,
                std::function<layout::Node()> page, ScrollState& scroll)
        : window_(window), claim_(claim), ui_(ui), appearance_(appearance), measure_(measure),
          page_(std::move(page)), scroll_(scroll) {}

    // Lays the page out for the window's geometry and makes the result the current frame. A rejected
    // layout keeps the previous frame, minus the entries of removed components.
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

    // Scheduling. The session starts no timer and no thread: the host waits until nextDeadline() or the next
    // native event, whichever comes first. A held text drag reports its own time, dragDeadline().

    // Makes the window's time the UI's tooltip and animation clock. Releasing the claim removes it.
    void startClocks();
    // The next time the host has to act; empty when only a native event can bring more work. A hidden window
    // draws no frames, but its tooltip delays still expire. A covered window with a frame request is looked at
    // again after a while. A host that also needs the time it asked at passes it as now.
    std::optional<Clock::time_point> nextDeadline(bool hidden) { return nextDeadline(hidden, window_.now()); }
    std::optional<Clock::time_point> nextDeadline(bool hidden, Clock::time_point now);
    // Does the work that is due. A host whose native timer fired passes the deadline it set the timer for:
    // such a timer counts as reached even if the window's clock is a little behind it.
    void runDueTimers() { runDueTimers(window_.now()); }
    void runDueTimers(Clock::time_point reached);
    // True when a running transition or an application frame request wants a frame by then.
    bool animationDue() const { return animationDue(window_.now()); }
    bool animationDue(Clock::time_point reached) const;
    // True when the next frame has to be drawn, not just offered to the application's frame callbacks.
    bool transitionFramePending() const;
    // The host is about to draw. True when this frame advances a transition, including the frame that lands it;
    // the layout is then out of date.
    bool beginAnimationFrame();
    // Lands every running transition and forgets the pending frame time.
    void stopAnimations();

private:
    Frame buildFrame(const ClientGeometry& geometry, ScrollState& scroll, std::string_view reveal);
    bool wantsFrame() const;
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
    bool transitionPending_ = false;  // the last frame left a transition running
    Clock::time_point nextFrameAt_;
    std::optional<Clock::time_point> nextLookAt_;  // when to look at a covered window again
};
}
