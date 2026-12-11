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
std::u16string ComponentRead::text() const { return ui_.text(component_.id); }
std::u16string ComponentRead::errorOf(std::string_view id) const {
    const auto shown = ui_.errors_.find(id);
    return shown == ui_.errors_.end() ? std::u16string{} : shown->second;
}
bool ComponentRead::focused() const { return ui_.focused() == component_.id; }
bool ComponentRead::rendererFailed() const { return ui_.rendererFailed(); }
Result ComponentRead::checkTextFlow(TextAlign align, const UsageError& usage) const { return ui_.checkTextFlow(component_.id, align, usage); }
Result ComponentRead::checkTextFlow(JustifyMethod method, const UsageError& usage) const { return ui_.checkTextFlow(component_.id, method, usage); }
Result ComponentRead::checkTextFlow(double multiple, const UsageError& usage) const { return ui_.checkTextFlow(component_.id, multiple, usage); }
Result ComponentRead::checkTextFlow(int dip, const UsageError& usage) const { return ui_.checkTextFlow(component_.id, dip, usage); }
const PresentationSettings& ComponentRead::settings() const { return ui_.presentation(); }
AppearanceCalls ComponentRead::appearanceCalls(const Appearance& appearance) const { return AppearanceCalls(appearance, ui_); }
int ComponentRead::focusRingWidth(const Appearance& appearance, float scale) const {
    return detail::focusRingWidth(ui_, appearance, scale);
}
InstanceState* ComponentRead::instance() const {
    const auto entry = ui_.instances_.find(component_.id);
    return entry == ui_.instances_.end() ? nullptr : entry->second.state.get();
}

Result ComponentWrite::setError(std::u16string message) { return ui_.setError(id(), std::move(message)); }
void ComponentWrite::setReadOnly(bool readOnly) { ui_.setReadOnly(id(), readOnly); }
void ComponentWrite::storeTextFlow(TextAlign align) { ui_.storeTextFlow(id(), align); }
void ComponentWrite::storeTextFlow(JustifyMethod method) { ui_.storeTextFlow(id(), method); }
void ComponentWrite::storeTextFlow(double multiple) { ui_.storeTextFlow(id(), multiple); }
void ComponentWrite::storeTextFlow(int dip) { ui_.storeTextFlow(id(), dip); }
void ComponentWrite::setVerticalScroll(ScrollState& state, int maximum, int columnWidth) {
    ui_.setVerticalScroll(id(), state, maximum, columnWidth);
}
void ComponentWrite::clearVerticalScroll() { ui_.clearVerticalScroll(id()); }
Result ComponentWrite::unsubscribe(std::function<void()> disconnect, std::string_view where) {
    if (disconnect && !ui_.callApplication(Stop{where}, std::array<bool*, 0>{}, disconnect))
        return {Status::failed, u"Unsubscription failed"};
    return {};
}
void ComponentWrite::scheduleFrames() { if (ui_.scheduleFrames) ui_.scheduleFrames(); }
std::uint64_t ComponentWrite::nextFrameRequest() { return ++ui_.nextRequest_; }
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
