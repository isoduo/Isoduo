// The members of the component context (component_context.hpp) that reach into UiState. Everything here is the shared UI
// foundation speaking for a component; a module sees only the declarations.
#include "component_context.hpp"
#include "component_type.hpp"
#include "core_internal.hpp"
#include <algorithm>

namespace isoduo::detail {
std::optional<ComponentRead> readOf(UiState& ui, std::string_view id) {
    if (const auto* component = ui.find(id)) return ComponentRead(ui, *component);
    return std::nullopt;
}
std::optional<ComponentSnapshot> ComponentRead::describe() const { return ui_.describe(id_); }
Result ComponentRead::available(bool ignoreRendererFailure) const { return ui_.available(id_, ignoreRendererFailure); }
Result ComponentRead::configurationAccess(bool readOnly) const { return ui_.configurationAccess(id_, readOnly); }
Result ComponentRead::focusable() const { return ui_.focusable(component_); }
Result ComponentRead::invocable() const { return ui_.invocable(id_); }
bool ComponentRead::hasAction() const { return ui_.hasAction(id_); }
bool ComponentRead::hasContextMenu() const { return ui_.hasMenu(component_) && !ui_.rendererFailed(); }
bool ComponentRead::inConfirmationGroup() const { return ui_.confirmationMembers_.contains(id_); }
bool ComponentRead::referencedByDialog() const {
    const auto& id = id_;
    return ui_.dialogMember(id) || std::any_of(ui_.dialogs_.begin(), ui_.dialogs_.end(), [&](const auto& entry) {
        return entry.second.initial == id || entry.second.fallback == id || entry.second.nameLabel == id;
    });
}
bool ComponentRead::dispatching() const { return ui_.dispatching_; }
std::optional<Shortcut> ComponentRead::shortcut() const {
    for (const auto& binding : ui_.shortcuts_)
        if (binding.target == id_) return binding.chord;
    return std::nullopt;
}
Result ComponentRead::availableOption(const OptionValue& value) const { return ui_.availableOption(id_, value); }
bool ComponentRead::popupOpen() const { return ui_.popupOpen(id_); }
bool ComponentRead::armed() const { return ui_.pointerArmed_ == id_; }
bool ComponentRead::motionEnabled() const { return ui_.motionEnabled(); }
const ValueDrag* ComponentRead::valueDrag() const {
    return ui_.sliderDrag_ && ui_.sliderDrag_->id == id_ ? &*ui_.sliderDrag_ : nullptr;
}
std::optional<double> ComponentRead::animatedRatio() const { return ui_.sliderAnimatedRatio(id_); }
const PresentationSettings& ComponentRead::settings() const { return ui_.presentation(); }
AppearanceCalls ComponentRead::appearanceCalls(const Appearance& appearance) const { return AppearanceCalls(appearance, ui_); }
int ComponentRead::focusRingWidth(const Appearance& appearance, float scale) const {
    return detail::focusRingWidth(ui_, appearance, scale);
}
InstanceState* ComponentRead::instance() const {
    const auto entry = ui_.instances_.find(id_);
    return entry == ui_.instances_.end() ? nullptr : entry->second.state.get();
}

void ComponentWrite::enable(bool enabled) { ui_.enable(id(), enabled); }
Result ComponentWrite::focus() { return ui_.focus(id()); }
Result ComponentWrite::invoke() { return ui_.invoke(id()); }
void ComponentWrite::invalidate() { ui_.invalidate(); }
void ComponentWrite::armPointer(std::optional<std::size_t> option, std::optional<OptionValue> value) {
    ui_.armPointer(id(), option, std::move(value));
}
Result ComponentWrite::setError(std::u16string message) { return ui_.setError(id(), std::move(message)); }
Result ComponentWrite::notify() { return ui_.notify(); }
void ComponentWrite::openPopup() {
    ui_.closePopup();
    ui_.popupSource_ = id();
}
void ComponentWrite::closePopup() {
    if (ui_.popupSource_ == id()) ui_.closePopup();
}
void ComponentWrite::animate(double from, double to) { ui_.animations_.start(id(), from, to); }
void ComponentWrite::cancelAnimation() { ui_.animations_.cancel(id()); }
void ComponentWrite::requestReveal() {
    if (ui_.revealRequested_) ui_.revealRequested_(id());
}
Result ComponentWrite::startValueDrag(int x, Rect track, float scale) { return ui_.sliderPointerDown(id(), x, track, scale); }
void ComponentWrite::onBlur(std::function<void()> callback) {
    if (callback) ui_.blurCallbacks_.insert_or_assign(id(), std::move(callback));
    else ui_.blurCallbacks_.erase(id());
}
void ComponentWrite::removeSelf() { ui_.pendingRemovals_.push_back(id()); }
void ComponentWrite::bind(Action action, StopReasonKind failureKind) { ui_.bind(id(), std::move(action), failureKind); }
std::function<void()> ComponentWrite::sourceNotification() {
    return ui_.sourceNotification(ui_.componentLifetime(id()), id());
}
void ComponentWrite::faultPoint(FaultPoint point) { ui_.faultPoint(point); }
}
