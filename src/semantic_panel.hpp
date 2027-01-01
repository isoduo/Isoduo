#pragma once
// The semantics interface: what the semantic tree (semantic_tree.cpp) and the platform accessibility providers may ask
// of the UI environment. It is a panel over a UiState that holds nothing else and forwards each call once
// (semantic_panel.cpp), so code that includes only this header reaches no other member. Each function is documented
// where UiState declares it (core_internal.hpp). The semantic bookkeeping itself (nodes, instances, subscribers,
// pending events) stays inside UiState behind the first six entry points.
#include "core_types.hpp"
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace isoduo::detail {
class ComponentType;

class SemanticPanel {
public:
    SemanticPanel(UiState& ui) : ui_(ui) {}

    // Queries. The first four are the semantic tree's own reads.
    Query<NodeSnapshot> semanticGet(const NodeRef& ref, std::optional<std::uint64_t> expected = {});
    static Query<NodeSnapshot> getExisting(Ui&, const NodeRef&, std::uint64_t instance);
    static Query<NodeSnapshot> closedMenuOwner(Ui&, const SemanticEvent&);
    static Result performExisting(Ui&, const NodeRef&, std::uint64_t instance, Verb, Argument = {});
    Query<std::vector<NodeRef>> semanticChildren(const NodeRef& parent);
    Query<Palette> semanticPalette();
    Query<Color> semanticTextColor(const NodeRef& ref, std::string_view name);
    Query<bool> animating() const;
    Query<std::optional<HoverTarget>> hoverQuery() const;
    Query<TextSpan> wordAt(std::string_view id, unsigned offset);
    Query<TextSpan> paragraphAt(std::string_view id, unsigned offset);
    Query<unsigned> wordStop(std::string_view id, unsigned offset, bool forward);
    const Component* find(std::string_view id) const;
    ComponentHandle layoutHandle(const NodeSnapshot& node);
    bool currentComponent(const NodeSnapshot& node) const;

    // Events.
    Query<Subscription> subscribeSemantics(std::function<void(const SemanticEvent&)> callback);
    void dispatchSemanticEvents();

    // Checks before an operation.
    Result mutationAccess() const;
    Result available(std::string_view id, bool ignoreRendererFailure = false) const;
    bool textComposing(std::string_view id) const;
    Result rejectUsage(std::string_view operation, std::u16string message, std::string_view component = {},
                       bool writeDebugOutput = true);
    bool removalPending(std::string_view id) const;
    bool rendererFailed() const;

    // Operations.
    Result focus(std::string_view id);
    Result openMenu(std::string_view id, std::optional<MenuPosition> at, std::optional<OptionValue> item,
                    std::optional<unsigned> textOffset = std::nullopt);
    Result closeMenu();
    Result menuExecute(std::string_view itemId);
    Result menuHighlight(std::string_view itemId);
    Result settleDialog(const Id& id, bool confirmed);
    Result simulateHover(std::string_view id, const std::optional<OptionValue>& item);
    Result clearSimulatedHover();

    // What the platform accessibility providers read.
    std::optional<EditSession> edit(std::string_view id) const;
    NodeRef semanticParent(const NodeRef& ref) const;
    std::vector<unsigned> wordUnitBoundaries(std::string_view id) const;
    std::vector<unsigned> paragraphBoundaries(std::string_view id) const;

    std::optional<Result> perform(const ComponentType& type, const NodeRef& ref, Verb verb, const Argument& argument,
                                  const NodeSnapshot& node, std::function<Result()> invalidArgument);
    bool confirmPending(const ComponentType& type, std::string_view id) const;

private:
    UiState& ui_;
};
}
