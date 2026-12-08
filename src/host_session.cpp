#include "host_session.hpp"
#include "component_type.hpp"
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
constexpr auto coveredInterval = std::chrono::milliseconds(250);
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
    auto next = buildFrame(geometry_, scroll_, reveal);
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
    return arrangePage(geometry, scroll_, reveal);
}

Frame HostSession::arrangePage(const ClientGeometry& geometry, ScrollState& scroll, std::string_view reveal) {
    const ArrangingScope scope(arranging_);
    return buildFrame(geometry, scroll, reveal);
}

Frame HostSession::buildFrame(const ClientGeometry& geometry, ScrollState& scroll, std::string_view reveal) {
    if (ui_.stopReason()) return {};
    auto root = claim_.state().callApplication(Stop{"page"}, std::array<bool*, 0>{}, [&] { return page_(); });
    if (!root || ui_.stopReason()) return {};
    return isoduo::arrange(*root, ui_, appearance_, measure_, geometry.width, geometry.height, geometry.scale,
                           scroll, reveal);
}

bool HostSession::layoutNeeded() const { return layoutDirty_ || geometry_ != window_.geometry(); }

void HostSession::invalidate() {
    invalidateLayout();
    window_.requestRedraw();
}

void HostSession::arrangeIfNeeded() {
    if (layoutNeeded()) window_.arrangeFrame(*this);
}

void HostSession::clearDrag() {
    textDrag_.reset();
    textScrollDeadline_.reset();
    sliderDrag_.clear();
    thumbDrag_.reset();
    // Cleared first: releasing can report a lost capture back to the session at once.
    if (std::exchange(captured_, false)) window_.releasePointer();
}

void HostSession::capture() {
    captured_ = true;
    window_.capturePointer();
}

void HostSession::cancelPointer() {
    auto& state = claim_.state();
    clearDrag();
    leftPressed_ = rightPressed_ = false;
    state.cancelPointer();
    state.pointerLeft();
}

void HostSession::pointerLeft() {
    if (!textDrag_ && !thumbDrag_ && sliderDrag_.empty()) claim_.state().pointerLeft();
}

bool HostSession::beginThumbDrag(const Placement* hit, int x, int y) {
    thumbDrag_ = pressThumb(ui_, frame_, hit, x, y);
    if (!thumbDrag_) return false;
    claim_.state().hoverCapture({}); // the thumb is not a component: keep what is hovered
    capture();
    invalidate();
    return true;
}

void HostSession::wheel(const WheelInput& input) {
    arrangeIfNeeded();
    if (ui_.stopReason()) return;
    if (input.horizontal && claim_.state().menuOpen()) return;
    const auto scrolled = input.horizontal ? frame_.hwheel(ui_, input.x, input.y, input.amount)
                                           : frame_.wheel(ui_, input.x, input.y, input.amount, input.shift);
    if (scrolled && *scrolled.get()) invalidate();
}

void HostSession::dragText(int x, int y, std::uint64_t now) {
    textDragPoint_ = {x, y};
    arrangeIfNeeded();
    if (ui_.stopReason()) return;
    const auto* field = textDrag_ ? frame_.find(*textDrag_) : nullptr;
    if (!field || claim_.state().focused() != field->id) { textScrollDeadline_.reset(); return; }
    const auto& view = field->view;
    const bool scrollAbove = y < view.text.y && view.first > 0;
    const bool scrollBelow = y >= view.text.y + view.text.h && view.first + view.visible < view.lines.size();
    if (field->multiline && (scrollAbove || scrollBelow)) textScrollDeadline_ = now + 60;
    else textScrollDeadline_.reset();
    const auto selected = frame_.selectTo(ui_, *textDrag_, x, y);
    if (selected && *selected.get()) invalidate();
}

void HostSession::continueDrag(std::uint64_t now) {
    if (!ui_.stopReason() && textScrollDeadline_ && *textScrollDeadline_ <= now)
        dragText(textDragPoint_.first, textDragPoint_.second, now);
}

void HostSession::pointer(const PointerInput& input) {
    auto& state = claim_.state();
    arrangeIfNeeded();
    if (ui_.stopReason()) return;
    if (input.action == PointerAction::rightPress) {
        state.pointerPressed();
        // A press outside the open menu only closes it; its release is swallowed with it.
        rightPressed_ = !(state.menuOpen() &&
                          routeMenuPointer(state, frame_, PointerAction::rightPress, input.x, input.y));
        return;
    }
    if (input.action == PointerAction::rightRelease && !std::exchange(rightPressed_, false)) return;
    if (input.action == PointerAction::press) {
        leftPressed_ = true;
        state.pointerPressed();
    }
    if (input.action == PointerAction::release && !std::exchange(leftPressed_, false)) return;
    if (state.menuOpen()) {
        if (routeMenuPointer(state, frame_, input.action, input.x, input.y)) leftPressed_ = false;
        return;
    }
    const auto* hit = hitPlacement(frame_, input.x, input.y);
    const auto option = hit ? frame_.optionAt(*hit, input.x, input.y) : std::nullopt;
    const Id id = hit ? hit->id : Id{};
    const bool selectsText = hit && componentType(hit->kind).selectsText();
    if (input.action == PointerAction::move || input.action == PointerAction::press)
        state.pointerOver(frame_, input.x, input.y);
    if (input.action == PointerAction::rightRelease) {
        if (const auto target = pointerMenuTarget(state, frame_, input.x, input.y))
            openPointerMenu(state, frame_, *target, input.x, input.y);
    } else if (input.action == PointerAction::move) {
        if (textDrag_) dragText(input.x, input.y, input.now);
        else if (!sliderDrag_.empty()) state.sliderPointer(sliderDrag_, input.x);
        else if (thumbDrag_ && dragThumb(ui_, frame_, *thumbDrag_, input.x, input.y)) invalidate();
    } else if (input.action == PointerAction::press) {
        if (!hit || !hit->dropdownPanel) state.closePopup();
        if (beginThumbDrag(hit, input.x, input.y) || !hit) return;
        const auto& type = componentType(hit->kind);
        if (!type.acceptsPointer() || !state.pointerDown(id, option)) return;
        capture();
        if (type.hasRowCursor()) window_.dropReveal(); // the pressed row is already visible
        // The press may have arranged the frame again, which replaces what hit points into.
        const auto* placed = findPlacement(frame_, id);
        if (!placed) return;
        if (selectsText) {
            auto handle = state.layoutHandle(id);
            const auto* field = std::get_if<TextFieldHandle>(&handle);
            const auto caret = placementTextHit(frame_, id, input.x, input.y);
            const auto cell = placementTextCell(frame_, id, input.x, input.y);
            if (field && state.textPointerDown(id, caret, cell, input.x, input.y, input.shift)) {
                textDrag_ = *field;
                state.hoverCapture(id);
            }
        } else if (type.beginValueDrag(state, *placed, input.x, geometry_.scale)) {
            sliderDrag_ = id;
        }
    } else if (input.action == PointerAction::release) {
        // A slider's release belongs to the slider that started the drag, wherever the pointer or focus is.
        if (!sliderDrag_.empty()) {
            state.sliderPointer(sliderDrag_, input.x);
            state.pointerUp(sliderDrag_);
        } else if (!textDrag_ && !thumbDrag_ && !id.empty()) {
            state.pointerUp(id, option);
        }
        state.cancelPointer();
        clearDrag();
        state.hoverRelease();
        state.pointerOver(frame_, input.x, input.y);
    }
}

void HostSession::startClocks() {
    auto& state = claim_.state();
    // The clocks hold the window, which outlives the claim that removes them.
    state.animationTime([&window = window_] { return window.now(); });
    state.tooltipClock([&window = window_] { return static_cast<std::uint64_t>(wholeMilliseconds(window.now()).count()); });
}

std::optional<HostSession::Clock::time_point> HostSession::nextDeadline(bool hidden, Clock::time_point now) {
    std::optional<Clock::time_point> next;
    const auto earlier = [&next](Clock::time_point due) { if (!next || due < *next) next = due; };
    const Clock::time_point current{wholeMilliseconds(now)};
    // An overdue frame is due at the current time.
    if (!hidden && !window_.pacesFrames() && wantsFrame()) earlier(std::max(nextFrameAt_, current));
    // The time of the next look is kept, so asking again does not postpone it.
    if (window_.covered() && claim_.state().hasFrameRequests()) {
        if (!nextLookAt_) nextLookAt_ = current + coveredInterval;
        earlier(*nextLookAt_);
    } else {
        nextLookAt_.reset();
    }
    if (const auto tooltip = claim_.state().tooltipDeadline())
        earlier(Clock::time_point(std::chrono::milliseconds(*tooltip)));
    return next;
}

void HostSession::runDueTimers(Clock::time_point reached) {
    // The host looks at the window when this time arrives; the next look gets a new time.
    if (nextLookAt_ && *nextLookAt_ <= reached) nextLookAt_.reset();
    // Tooltips compare their delays with their own reading of the clock, so one that is early stays hidden.
    auto& state = claim_.state();
    const auto tooltip = state.tooltipDeadline();
    if (tooltip && *tooltip <= static_cast<std::uint64_t>(wholeMilliseconds(reached).count())) state.refreshTooltips();
}

bool HostSession::wantsFrame() const {
    const auto& state = claim_.state();
    return transitionPending_ || state.animationRunning() || state.framesReady();
}

bool HostSession::animationDue(Clock::time_point reached) const {
    return wantsFrame() && (window_.pacesFrames() || reached >= nextFrameAt_);
}

bool HostSession::transitionFramePending() const { return transitionPending_ || claim_.state().animationRunning(); }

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
    nextLookAt_.reset();
    claim_.state().finishAnimations();
}
}
