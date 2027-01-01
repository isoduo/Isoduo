#include "semantic_panel.hpp"
#include "component_type.hpp"
#include "core_internal.hpp"
#include "menu_ids.hpp"

namespace isoduo::detail {
std::optional<Result> SemanticPanel::perform(const ComponentType& type, const NodeRef& ref, Verb verb,
                                             const Argument& argument, const NodeSnapshot& node,
                                             std::function<Result()> invalidArgument) {
    if (!currentComponent(node)) return Result{Status::notFound, {}};
    const auto* record = ui_.find(ref.id);
    if (!record) return Result{Status::notFound, {}};
    return type.perform({ui_, ui_.identityOf(*record), ref, verb, argument, node, std::move(invalidArgument)});
}
bool SemanticPanel::confirmPending(const ComponentType& type, std::string_view id) const {
    const auto read = readOf(ui_, {id});
    return read && type.confirmPending(*read);
}
Query<NodeSnapshot> SemanticPanel::semanticGet(const NodeRef& ref, std::optional<std::uint64_t> expected) {
    return ui_.semanticGet(ref, expected);
}
Query<NodeSnapshot> SemanticPanel::getExisting(Ui& ui, const NodeRef& ref, std::uint64_t instance) {
    auto& state = access(ui);
    return publicOperation(&state, [&] { return state.semanticGet(ref, instance); });
}
Query<NodeSnapshot> SemanticPanel::closedMenuOwner(Ui& ui, const SemanticEvent& event) {
    const auto owner = menuOwnerId(event.ref.id);
    if (!owner || !event.instance) return {Status::notFound, {}, {}};
    const auto& owners = access(ui).closedMenuOwners_;
    const auto entry = owners.find(*event.instance);
    if (entry == owners.end()) return {Status::notFound, {}, {}};
    return getExisting(ui, {std::string(*owner)}, entry->second);
}
Result SemanticPanel::performExisting(Ui& ui, const NodeRef& ref, std::uint64_t instance, Verb verb, Argument argument) {
    return access(ui).performSemanticExisting(ref, instance, verb, std::move(argument));
}
Query<std::vector<NodeRef>> SemanticPanel::semanticChildren(const NodeRef& parent) { return ui_.semanticChildren(parent); }
Query<Palette> SemanticPanel::semanticPalette() { return ui_.semanticPalette(); }
Query<Color> SemanticPanel::semanticTextColor(const NodeRef& ref, std::string_view name) {
    return ui_.semanticTextColor(ref, name);
}
Query<bool> SemanticPanel::animating() const { return ui_.animating(); }
Query<std::optional<HoverTarget>> SemanticPanel::hoverQuery() const { return ui_.hoverQuery(); }
Query<TextSpan> SemanticPanel::wordAt(std::string_view id, unsigned offset) { return ui_.wordAt(id, offset); }
Query<TextSpan> SemanticPanel::paragraphAt(std::string_view id, unsigned offset) { return ui_.paragraphAt(id, offset); }
Query<unsigned> SemanticPanel::wordStop(std::string_view id, unsigned offset, bool forward) {
    return ui_.wordStop(id, offset, forward);
}
const Component* SemanticPanel::find(std::string_view id) const { return ui_.find(id); }
bool SemanticPanel::currentComponent(const NodeSnapshot& node) const {
    const auto& id = node.ref.id;
    const auto instance = ui_.semanticInstances_.find(id);
    return instance != ui_.semanticInstances_.end() && instance->second == node.instance && !ui_.removalPending(id);
}
ComponentHandle SemanticPanel::layoutHandle(const NodeSnapshot& node) {
    if (!currentComponent(node)) return {};
    auto handle = ui_.layoutHandle(node.ref.id);
    if (!currentComponent(node)) return {};
    return handle;
}

Query<Subscription> SemanticPanel::subscribeSemantics(std::function<void(const SemanticEvent&)> callback) {
    return ui_.subscribeSemantics(std::move(callback));
}
void SemanticPanel::dispatchSemanticEvents() { ui_.dispatchSemanticEvents(); }

Result SemanticPanel::mutationAccess() const { return ui_.mutationAccess(); }
Result SemanticPanel::available(std::string_view id, bool ignoreRendererFailure) const {
    return ui_.available(id, ignoreRendererFailure);
}
bool SemanticPanel::textComposing(std::string_view id) const { return ui_.textComposing(id); }
Result SemanticPanel::rejectUsage(std::string_view operation, std::u16string message, std::string_view component,
                                  bool writeDebugOutput) {
    return ui_.rejectUsage(operation, std::move(message), component, writeDebugOutput);
}
bool SemanticPanel::removalPending(std::string_view id) const { return ui_.removalPending(id); }
bool SemanticPanel::rendererFailed() const { return ui_.rendererFailed(); }

Result SemanticPanel::focus(std::string_view id) { return ui_.focus(id); }
Result SemanticPanel::openMenu(std::string_view id, std::optional<MenuPosition> at, std::optional<OptionValue> item,
                               std::optional<unsigned> textOffset) {
    return ui_.openMenu(id, at, std::move(item), textOffset);
}
Result SemanticPanel::closeMenu() { return ui_.closeMenu(); }
Result SemanticPanel::menuExecute(std::string_view itemId) { return ui_.menuExecute(itemId); }
Result SemanticPanel::menuHighlight(std::string_view itemId) { return ui_.menuHighlight(itemId); }
Result SemanticPanel::settleDialog(const Id& id, bool confirmed) { return ui_.settleDialog(id, confirmed); }
Result SemanticPanel::simulateHover(std::string_view id, const std::optional<OptionValue>& item) {
    return ui_.simulateHover(id, item);
}
Result SemanticPanel::clearSimulatedHover() { return ui_.clearSimulatedHover(); }

std::optional<EditSession> SemanticPanel::edit(std::string_view id) const { return ui_.editSnapshot(id); }
NodeRef SemanticPanel::semanticParent(const NodeRef& ref) const { return ui_.semanticParent(ref); }
std::vector<unsigned> SemanticPanel::wordUnitBoundaries(std::string_view id) const { return ui_.wordUnitBoundaries(id); }
std::vector<unsigned> SemanticPanel::paragraphBoundaries(std::string_view id) const { return ui_.paragraphBoundaries(id); }
}
