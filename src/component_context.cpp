// The members of the component context (component_context.hpp) that reach into UiState. Everything here is the shared UI
// foundation speaking for a component; a module sees only the declarations.
#include "component_context.hpp"
#include "component_type.hpp"
#include "core_internal.hpp"
#include <algorithm>

namespace isoduo::detail {
std::optional<ComponentSnapshot> ComponentRead::describe() const { return ui_.describe(component_.id); }
Result ComponentRead::available(bool ignoreRendererFailure) const { return ui_.available(component_.id, ignoreRendererFailure); }
Result ComponentRead::configurationAccess(bool readOnly) const { return ui_.configurationAccess(component_.id, readOnly); }
Result ComponentRead::focusable() const { return ui_.focusable(component_); }
Result ComponentRead::invocable() const { return ui_.invocable(component_.id); }
bool ComponentRead::hasAction() const { return ui_.hasAction(component_.id); }
bool ComponentRead::inConfirmationGroup() const { return ui_.confirmationMembers_.contains(component_.id); }
bool ComponentRead::referencedByDialog() const {
    const auto& id = component_.id;
    return ui_.dialogMember(id) || std::any_of(ui_.dialogs_.begin(), ui_.dialogs_.end(), [&](const auto& entry) {
        return entry.second.initial == id || entry.second.fallback == id || entry.second.nameLabel == id;
    });
}
bool ComponentRead::dispatching() const { return ui_.dispatching_; }
std::optional<Shortcut> ComponentRead::shortcut() const {
    for (const auto& binding : ui_.shortcuts_)
        if (binding.target == component_.id) return binding.chord;
    return std::nullopt;
}
const PresentationSettings& ComponentRead::settings() const { return ui_.presentation(); }
AppearanceCalls ComponentRead::appearanceCalls(const Appearance& appearance) const { return AppearanceCalls(appearance, ui_); }
int ComponentRead::focusRingWidth(const Appearance& appearance, float scale) const {
    return detail::focusRingWidth(ui_, appearance, scale);
}
InstanceState* ComponentRead::instance() const {
    const auto entry = ui_.instances_.find(component_.id);
    return entry == ui_.instances_.end() ? nullptr : entry->second.state.get();
}

void ComponentWrite::enable(bool enabled) { ui_.enable(id(), enabled); }
Result ComponentWrite::focus() { return ui_.focus(id()); }
Result ComponentWrite::invoke() { return ui_.invoke(id()); }
void ComponentWrite::invalidate() { ui_.invalidate(); }
void ComponentWrite::removeSelf() { ui_.pendingRemovals_.push_back(id()); }
void ComponentWrite::bind(Action action, StopReasonKind failureKind) { ui_.bind(id(), std::move(action), failureKind); }
std::function<void()> ComponentWrite::sourceNotification() {
    return ui_.sourceNotification(ui_.componentLifetime(id()), id());
}
void ComponentWrite::faultPoint(FaultPoint point) { ui_.faultPoint(point); }
}
