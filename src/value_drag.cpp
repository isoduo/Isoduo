// The value drag of the shared UI foundation (a slider's pointer capture, and the thumb's animation that follows it). The
// hosts, layout and the engine use these UiState entry points; what a move or the end of a drag means to the component is
// its type's (ComponentType::valueDragMoved, valueDragEnded), which reaches the foundation through the component context.
#include "component_type.hpp"
#include "core_internal.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace isoduo::detail {
namespace {
// Pointer movement up to this many device-independent pixels from the press still counts as a click, not a drag.
constexpr double dragThresholdDip = 4;
}
bool UiState::beginValueDrag(const Placement& placement, int x, float scale) {
    auto* component = find(placement.id);
    if (!component) return false;
    ComponentWrite write(*this, *component);
    return componentType(component->kind).beginValueDrag(write, placement, x, scale);
}
// A pointer drag converts the mouse x to a value against the track captured at press, so a layout that moves under the pointer
// cannot change the value. The thumb is drawn at the pointer, not the value.
Result UiState::sliderPointerDown(const Id& id, int x, Rect track, float scale) {
    OperationScope operation(this);
    if (pointerArmed_ != id || track.w <= 0) return {Status::invalidValue, u"No slider drag is active"};
    // With motion the thumb stays on its tick (sliding there after a value change) until the pointer
    // moves like a drag; without motion it follows the pointer from the press, as in #73.
    sliderDrag_ = ValueDrag{id, static_cast<double>(track.x), static_cast<double>(track.w), x, x, !motionEnabled(),
                            static_cast<double>(track.x), static_cast<double>(track.w), static_cast<int>(std::lround(dragThresholdDip * std::max(scale, 0.f))),
                            ++sliderDragSequence_};
    return sliderPointer(id, x);
}
Result UiState::sliderPointer(const Id& id, int x) {
    OperationScope operation(this);
    if (pointerArmed_ != id || !sliderDrag_ || sliderDrag_->id != id) return {Status::invalidValue, u"No slider drag is active"};
    if (auto access = available(id); !access) {
        endSliderDrag(false);
        return access;
    }
    sliderDrag_->x = x;
    if (!sliderDrag_->held && std::abs(x - sliderDrag_->pressX) > sliderDrag_->threshold) {
        // A real drag: the thumb follows the hand, so a running slide to a tick is dropped.
        sliderDrag_->held = true;
        sliderLand(id);
    }
    auto* component = find(id);
    if (!component) throw std::logic_error("Dragged component has no record");
    ComponentWrite write(*this, *component);
    return componentType(component->kind).valueDragMoved(write);
}
std::optional<int> UiState::sliderDragX(std::string_view id) const {
    if (sliderDrag_ && pointerArmed_ == id && sliderDrag_->id == id) return sliderDrag_->x;
    return std::nullopt;
}
// A thumb transition is live only while it is still heading to what the component shows now: any other change (application
// code, undo, a semantic or UIA set, the data source) leaves it stale and the thumb is drawn at the new value at once.
bool UiState::sliderTransitionLive(std::string_view id) const {
    if (!animations_.active(id)) return false;
    const auto* component = components_.find(id);
    return component && componentType(component->kind).transitionLive(component->state.get());
}
std::optional<double> UiState::sliderAnimatedRatio(std::string_view id) const {
    if (!sliderTransitionLive(id)) return std::nullopt;
    return animations_.value(id);
}
void UiState::endSliderDrag(bool release) {
    if (!sliderDrag_) return;
    const auto drag = *sliderDrag_;
    sliderDrag_.reset();
    if (auto* component = find(drag.id)) {
        ComponentWrite write(*this, *component);
        componentType(component->kind).valueDragEnded(write, drag, release);
    }
}
// The latest frame's track for the dragged slider: the held thumb is drawn on it, wherever layout moved it.
void UiState::sliderTrackRefresh(const Frame& frame) {
    if (!sliderDrag_) return;
    if (const auto* item = findPlacement(frame, sliderDrag_->id); item && item->sliderTrack.w > 0) {
        sliderDrag_->seenOrigin = item->sliderTrack.x;
        sliderDrag_->seenWidth = item->sliderTrack.w;
    }
}
// The thumb is at its value from now on: nothing slides (any change that is not the user's own input on the slider).
void UiState::sliderLand(std::string_view id) { animations_.cancel(id); }
}
