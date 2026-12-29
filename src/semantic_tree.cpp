// The public semantic tree (include/isoduo/semantics.hpp). It reaches the UI environment only through SemanticPanel and
// runs each public function inside the operation boundary, so UiState's members are not visible here.
#include "isoduo/semantics.hpp"
#include "component_type.hpp"
#include "core_types.hpp"
#include "public_operation.hpp"
#include "semantic_panel.hpp"
#include <utility>
#include <variant>

namespace isoduo {
using detail::publicOperation;
using detail::SemanticPanel;

Query<NodeSnapshot> SemanticTree::get(const NodeRef& ref) const {
    return publicOperation(state_, [&]() -> Query<NodeSnapshot> {
        return SemanticPanel(*state_).semanticGet(ref);
    });
}
Query<std::vector<NodeRef>> SemanticTree::children(const NodeRef& parent) const {
    return publicOperation(state_, [&]() -> Query<std::vector<NodeRef>> {
        return SemanticPanel(*state_).semanticChildren(parent);
    });
}
Query<bool> SemanticTree::animating() const {
    return publicOperation(state_, [&]() -> Query<bool> {
        return SemanticPanel(*state_).animating();
    });
}
Query<Palette> SemanticTree::effectivePalette() const {
    return publicOperation(state_, [&]() -> Query<Palette> {
        return SemanticPanel(*state_).semanticPalette();
    });
}
Query<std::optional<NodeRef>> SemanticTree::hover() const {
    return publicOperation(state_, [&]() -> Query<std::optional<NodeRef>> {
        auto target = SemanticPanel(*state_).hoverQuery();
        if (!target) return {target.status, target.message, std::nullopt};
        if (!*target.get()) return {Status::ok, {}, std::optional<NodeRef>{}};
        return {Status::ok, {}, std::optional<NodeRef>{NodeRef{(*target.get())->id, (*target.get())->item}}};
    });
}
Result SemanticTree::clearSimulatedHover() {
    return publicOperation(state_, [&]() -> Result {
        return SemanticPanel(*state_).clearSimulatedHover();
    });
}
Query<Color> SemanticTree::textColor(const NodeRef& ref, std::string_view name) const {
    return publicOperation(state_, [&]() -> Query<Color> {
        return SemanticPanel(*state_).semanticTextColor(ref, name);
    });
}
Query<TextSpan> SemanticTree::textUnit(std::string_view id, TextUnitKind unit, unsigned offset) const {
    return publicOperation(state_, [&]() -> Query<TextSpan> {
        auto n = get({std::string(id)}); if (!n) return {n.status, n.message, std::nullopt};
        if (n.get()->role != Role::textField) return {Status::notSupported, {}, std::nullopt};
        SemanticPanel panel(*state_);
        return unit == TextUnitKind::word ? panel.wordAt(id, offset) : panel.paragraphAt(id, offset);
    });
}
Query<unsigned> SemanticTree::wordStop(std::string_view id, unsigned offset, bool forward) const {
    return publicOperation(state_, [&]() -> Query<unsigned> {
        auto n = get({std::string(id)}); if (!n) return {n.status, n.message, std::nullopt};
        if (n.get()->role != Role::textField) return {Status::notSupported, {}, std::nullopt};
        return SemanticPanel(*state_).wordStop(id, offset, forward);
    });
}
Query<std::u16string> SemanticTree::text(std::string_view id) const {
    return publicOperation(state_, [&]() -> Query<std::u16string> {
        auto n = get({std::string(id)}); if (!n) return {n.status, n.message, {}};
        if (n.get()->role != Role::textField) return {Status::notSupported, {}, {}};
        return {Status::ok, {}, n.get()->value};
    });
}
Query<Subscription> SemanticTree::subscribe(std::function<void(const SemanticEvent&)> callback) {
    return publicOperation(state_, [&]() -> Query<Subscription> {
        return SemanticPanel(*state_).subscribeSemantics(std::move(callback));
    });
}
void SemanticTree::dispatchEvents() {
    return publicOperation(state_, [&] {
        SemanticPanel(*state_).dispatchSemanticEvents();
    });
}
namespace {
bool supportsTextFlow(ComponentKind kind) { const auto* type = detail::findComponentType(kind); return type && type->supportsTextFlow(); }
bool matchesSemanticArgument(const detail::Component& component, Verb verb, const Argument& argument) {
    const bool text = component.kind == ComponentKind::textField;
    const bool label = component.kind == ComponentKind::label;
    const auto* number = std::get_if<int>(&argument);
    switch (verb) {
    case Verb::contextMenu:
        return std::holds_alternative<std::monostate>(argument) ||
               std::holds_alternative<MenuPosition>(argument) || std::holds_alternative<OptionValue>(argument);
    case Verb::setValue:
        if (text) return std::holds_alternative<std::u16string>(argument) || std::holds_alternative<RichText>(argument);
        return component.kind != ComponentKind::slider || number;
    case Verb::select:
        if (text) return std::holds_alternative<Selection>(argument);
        return !std::holds_alternative<OptionValue>(argument) || !detail::componentType(component.kind).itemRole();
    case Verb::paste: return !text || std::holds_alternative<std::u16string>(argument);
    case Verb::setStyle: return !text || std::holds_alternative<StyleEdit>(argument);
    case Verb::setTypingStyle: return !text || std::holds_alternative<TextStyle>(argument);
    case Verb::setWordSegmentation: return !text || std::holds_alternative<WordSegmentation>(argument);
    case Verb::selectWord:
    case Verb::selectParagraph:
    case Verb::doubleClick:
    case Verb::tripleClick: return !text || (number && *number >= 0);
    case Verb::scroll: return !text || !component.multiline || (number && *number >= 0);
    case Verb::setWritingMode: return !label || std::holds_alternative<WritingMode>(argument);
    case Verb::setVerticalDigits: return !label || number;
    case Verb::setTextAlign: return !supportsTextFlow(component.kind) || std::holds_alternative<TextAlign>(argument);
    case Verb::setJustifyMethod: return !supportsTextFlow(component.kind) || std::holds_alternative<JustifyMethod>(argument);
    case Verb::setLineSpacing: return !supportsTextFlow(component.kind) || std::holds_alternative<double>(argument);
    case Verb::setParagraphSpacing: return !supportsTextFlow(component.kind) || number;
    default: return true;
    }
}
}

Result SemanticTree::perform(const NodeRef& ref, Verb verb, Argument argument) {
    return performImpl(ref, verb, std::move(argument), {}, std::source_location::current());
}

Result SemanticTree::performImpl(const NodeRef& ref, Verb verb, Argument argument,
                                 std::optional<std::uint64_t> instance, std::source_location where) {
    return publicOperation(state_, [&]() -> Result {
        SemanticPanel panel(*state_);
        if (auto access = panel.mutationAccess(); !access) return access;
        Query<NodeSnapshot> node;
        if (instance) {
            node = get(ref);
            if (!node) return {node.status, std::move(node.message)};
            if (node.get()->instance != *instance) return {Status::notFound, {}};
        }
        auto rejectArgument = [&](bool readOnly) -> Result {
            if (auto result = panel.available(ref.id); !result) return result;
            if ((verb == Verb::setValue || verb == Verb::paste) && readOnly) return {Status::readOnly, {}};
            if (panel.textComposing(ref.id)) return {Status::busy, {}};
            return panel.rejectUsage("SemanticTree::perform", u"The argument does not match this semantic action", ref.id);
        };
        if (!ref.item && !panel.removalPending(ref.id))
            if (const auto* component = panel.find(ref.id); component && !matchesSemanticArgument(*component, verb, argument))
                return rejectArgument(component->readOnly);
        if (!instance) node = get(ref);
        if (!node) return {node.status, node.message};
        if (panel.rendererFailed()) return {Status::rendererFailed, {}};
        if (node.get()->role == Role::menu) return verb == Verb::cancel ? panel.closeMenu() : Result{Status::notSupported, {}};
        if (node.get()->role == Role::menuSeparator) return {Status::notSupported, {}};
        if (node.get()->role == Role::menuItem) {
            if (verb == Verb::invoke) return panel.menuExecute(ref.item->id);
            if (verb == Verb::focus || verb == Verb::hover) return panel.menuHighlight(ref.item->id);  // a menu row's hover is its highlight
            return {Status::notSupported, {}};
        }
        if (verb == Verb::hover) {
            if (node.get()->role == Role::dialog || node.get()->role == Role::tooltip) return {Status::notSupported, {}};
            return panel.simulateHover(ref.id, ref.item);
        }
        auto invalidArgument = [&] { return rejectArgument(node.get()->readOnly); };
        if (verb == Verb::contextMenu) {
            std::optional<MenuPosition> at; std::optional<OptionValue> item = ref.item;
            if (auto position = std::get_if<MenuPosition>(&argument)) at = *position;
            else if (auto value = std::get_if<OptionValue>(&argument)) item = *value;
            else if (!std::holds_alternative<std::monostate>(argument)) return invalidArgument();
            return panel.openMenu(ref.id, at, std::move(item));
        }
        const auto* component = panel.find(ref.id);
        const detail::ComponentType* type = component ? &detail::componentType(component->kind) : nullptr;
        if (type && !ref.item && verb == Verb::select && std::holds_alternative<OptionValue>(argument) && type->itemRole()) return invalidArgument();
        if (node.get()->role == Role::dialog && verb == Verb::cancel) return panel.settleDialog(ref.id, false);
        if (!type) return {Status::notSupported, {}};
        if (auto result = type->perform({panel.environment(), ref, verb, argument, *node.get(), invalidArgument})) return *result;
        // The shared focus verb, for a type that did not take it itself.
        if (!ref.item && verb == Verb::focus && (type->canFocus() || node.get()->focusable)) return panel.focus(ref.id);
        if (verb == Verb::confirm && !ref.item && type->confirmPending(*detail::readOf(panel.environment(), {ref.id})))
            return std::visit([](const auto& handle) -> Result {
                if constexpr (requires { handle.confirm(); }) return handle.confirm();
                else return {Status::notSupported, {}};
            }, panel.layoutHandle(ref.id));
        return {Status::notSupported, {}};
    }, where);
}
}
