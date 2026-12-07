#include "host_session.hpp"
#include <algorithm>
#include <array>
#include <vector>

namespace isoduo::detail {
namespace {
struct ArrangingScope {
    bool& flag;
    explicit ArrangingScope(bool& active) : flag(active) { flag = true; }
    ~ArrangingScope() { flag = false; }
};
constexpr auto frameInterval = std::chrono::milliseconds(16);
// Tooltip delays count whole milliseconds, so every reported time falls on one.
std::chrono::milliseconds wholeMilliseconds(HostSession::Clock::time_point time) {
    return std::chrono::floor<std::chrono::milliseconds>(time.time_since_epoch());
}
}

void HostSession::arrange(std::string_view reveal) {
    if (ui_.stopReason()) return;
    const ArrangingScope scope(arranging_);
    layoutDirty_ = false;
    geometry_ = window_.geometry();
    auto next = buildFrame(geometry_, reveal);
    if (ui_.stopReason()) return;
    if (next.result) {
        frame_ = std::move(next);
    } else if (next.result.status == Status::invalidValue) {
        // Keep the previous geometry. Retired instances can no longer be painted or hit.
        const auto retired = [this](const auto& entry) { return claim_.state().retiredComponent(entry.component); };
        std::erase_if(frame_.items, retired);
        std::erase_if(frame_.overlays, retired);
        std::erase_if(frame_.regions, retired);
    }
}

Frame HostSession::arrangePage(const ClientGeometry& geometry, std::string_view reveal) {
    const ArrangingScope scope(arranging_);
    return buildFrame(geometry, reveal);
}

Frame HostSession::buildFrame(const ClientGeometry& geometry, std::string_view reveal) {
    if (ui_.stopReason()) return {};
    auto root = claim_.state().callApplication(Stop{"page"}, std::array<bool*, 0>{}, [&] { return page_(); });
    if (!root || ui_.stopReason()) return {};
    return isoduo::arrange(*root, ui_, appearance_, measure_, geometry.width, geometry.height, geometry.scale,
                           scroll_, reveal);
}

bool HostSession::layoutNeeded() const { return layoutDirty_ || geometry_ != window_.geometry(); }

void HostSession::startClocks() {
    auto& state = claim_.state();
    // The clocks hold the window, which outlives the claim that removes them.
    state.animationTime([&window = window_] { return window.now(); });
    state.tooltipClock([&window = window_] { return static_cast<std::uint64_t>(wholeMilliseconds(window.now()).count()); });
}

std::optional<HostSession::Clock::time_point> HostSession::nextDeadline(bool hidden) const {
    std::optional<Clock::time_point> next;
    // An overdue frame is due at the current time.
    if (!hidden && !window_.pacesFrames() && wantsFrame())
        next = std::max(nextFrameAt_, Clock::time_point(wholeMilliseconds(window_.now())));
    if (const auto tooltip = claim_.state().tooltipDeadline()) {
        const Clock::time_point due{std::chrono::milliseconds(*tooltip)};
        if (!next || due < *next) next = due;
    }
    return next;
}

void HostSession::runDueTimers() {
    auto& state = claim_.state();
    const auto tooltip = state.tooltipDeadline();
    if (tooltip && *tooltip <= static_cast<std::uint64_t>(wholeMilliseconds(window_.now()).count())) state.refreshTooltips();
}

bool HostSession::wantsFrame() const {
    const auto& state = claim_.state();
    return transitionPending_ || state.animationRunning() || state.framesReady();
}

bool HostSession::animationDue() const {
    return wantsFrame() && (window_.pacesFrames() || window_.now() >= nextFrameAt_);
}

bool HostSession::beginAnimationFrame() {
    const bool running = claim_.state().animationRunning();
    const bool transition = transitionPending_ || running;
    transitionPending_ = running;
    nextFrameAt_ = Clock::time_point(wholeMilliseconds(window_.now())) + frameInterval;
    if (transition) invalidateLayout();
    return transition;
}

void HostSession::stopAnimations() {
    transitionPending_ = false;
    nextFrameAt_ = {};
    claim_.state().finishAnimations();
}
}
