#include "semantic_panel.hpp"
#include "core_internal.hpp"

namespace isoduo::detail {
Query<NodeSnapshot> SemanticPanel::semanticGet(const NodeRef& ref) { return ui_.semanticGet(ref); }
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
ComponentHandle SemanticPanel::layoutHandle(std::string_view id) { return ui_.layoutHandle(id); }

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

const EditSession* SemanticPanel::edit(std::string_view id) const { return ui_.edit(id); }
NodeRef SemanticPanel::semanticParent(const NodeRef& ref) const { return ui_.semanticParent(ref); }
std::vector<unsigned> SemanticPanel::wordUnitBoundaries(std::string_view id) const { return ui_.wordUnitBoundaries(id); }
std::vector<unsigned> SemanticPanel::paragraphBoundaries(std::string_view id) const { return ui_.paragraphBoundaries(id); }
}
