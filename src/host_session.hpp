#pragma once
// Host logic shared by the native desktop hosts. A host translates native events into calls on a
// HostSession and supplies the window adapter it works through.
#include "client_geometry.hpp"
#include "core_internal.hpp"
#include "isoduo/layout.hpp"
#include <chrono>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>

namespace isoduo::detail {
class HostSession {
public:
    using Clock = std::chrono::steady_clock;

    // What a HostSession needs from the native window.
    class Window {
    public:
        virtual ~Window() = default;
        virtual ClientGeometry geometry() const = 0;
        // The time tooltips and animations run on.
        virtual Clock::time_point now() const { return Clock::now(); }
        // True when the window system says when to draw the next frame, so the session reports no time for it.
        virtual bool pacesFrames() const { return false; }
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
    // The current frame is out of date: the UI changed since it was arranged.
    void invalidateLayout() { layoutDirty_ = true; }
    // True after invalidateLayout() and while the window's geometry differs from the arranged one.
    bool layoutNeeded() const;
    const Frame& frame() const { return frame_; }
    // The geometry of the last arrange().
    const ClientGeometry& geometry() const { return geometry_; }
    // True while the page is being laid out.
    bool arranging() const { return arranging_; }

    // Scheduling. The session starts no timer and no thread: the host waits until nextDeadline() or the next
    // native event, whichever comes first.

    // Makes the window's time the UI's tooltip and animation clock. Releasing the claim removes it.
    void startClocks();
    // The next time the host has to act; empty when only a native event can bring more work. A hidden window
    // draws no frames, but its tooltip delays still expire.
    std::optional<Clock::time_point> nextDeadline(bool hidden) const;
    // Does the work that is due by now: shows the tooltips whose delay has passed.
    void runDueTimers();
    // True when a running transition or an application frame request wants a frame now.
    bool animationDue() const;
    // The host is about to draw. True when this frame advances a transition, including the frame that lands it;
    // the layout is then out of date.
    bool beginAnimationFrame();
    // Lands every running transition and forgets the pending frame time.
    void stopAnimations();

private:
    Frame buildFrame(const ClientGeometry& geometry, std::string_view reveal);
    bool wantsFrame() const;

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
    bool transitionPending_ = false;  // the last frame left a transition running
    Clock::time_point nextFrameAt_;
};
}
