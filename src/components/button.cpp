// The button component type module (module.hpp says what a module holds).
// A button keeps no state of its own in its instance record: the bound action is shared with the other command-like types,
// and a confirmation button's membership belongs to the confirmation group.
#include "module.hpp"

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<ButtonHandle> {
    // ---- Operations. Each declaration borrows its id or action until it has run.
    static auto invoke(const Id& id) {
        return Operation{"ButtonHandle::invoke",
            [&id](UiState& ui, const UsageError&) { return ui.invocable(id); },
            [&id](UiState& ui) { return ui.invoke(id); }};
    }
    static auto focus(const Id& id) {
        return Operation{"ButtonHandle::focus",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                return ui.focusable(*ui.find(id));
            },
            [&id](UiState& ui) { return ui.focus(id); }};
    }
    static auto bind(const Id& id, Action& action) {
        return Operation{"ButtonHandle::bind",
            [&id, &action](UiState& ui, const UsageError& usage) -> Result {
                if (auto r = ui.configurationAccess(id); !r) return r;
                if (!action) return usage(u"An action is required");
                if (ui.confirmationMembers_.contains(id)) return usage(u"Confirmation action cannot be rebound");
                return {};
            },
            [&id, &action](UiState& ui) -> Result {
                ui.faultPoint(FaultPoint::buttonBind);
                ui.bind(id, std::move(action));
                return {};
            }};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the button has none.
    static std::optional<Result> perform(UiState& ui, const Id& id, Verb verb) {
        const ButtonHandle button(&ui, ui.componentLifetime(id), id);
        if (verb == Verb::invoke) return ui.performDeclared(button.id_, invoke(button.id_));
        if (verb == Verb::focus) return ui.performDeclared(button.id_, focus(button.id_));
        return std::nullopt;
    }
    // The first shortcut bound to the button, as the semantic tree spells it; empty without one.
    static std::u16string accelerator(const UiState& ui, std::string_view id) {
        std::u16string text;
        for (const auto& binding : ui.shortcuts_) {
            if (binding.target != id) continue;
            const auto& chord = binding.chord;
            if (chord.ctrl) text += u"Ctrl+";
            if (chord.shift) text += u"Shift+";
            if (chord.letter) text += chord.letter;
            else {
                switch (chord.key) {
                case Key::enter: text += u"Enter"; break;
                case Key::space: text += u"Space"; break;
                case Key::left: text += u"Left"; break;
                case Key::right: text += u"Right"; break;
                case Key::up: text += u"Up"; break;
                case Key::down: text += u"Down"; break;
                case Key::home: text += u"Home"; break;
                case Key::end: text += u"End"; break;
                case Key::pageUp: text += u"PageUp"; break;
                case Key::pageDown: text += u"PageDown"; break;
                case Key::backspace: text += u"Backspace"; break;
                case Key::del: text += u"Delete"; break;
                default: break;
                }
            }
            break;
        }
        return text;
    }
    static ButtonHandle create(UiState& ui, Component component) {
        OperationScope scope(&ui);
        const Id id = ui.addInstance(std::move(component));
        return ButtonHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<ButtonHandle>;
using S = ComponentState;
class Button final : public Command {
public:
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::executing}); }
    void describeAdmissions(const UiState&, const Component&, const ComponentSnapshot& s, std::vector<Admission>& out) const override { if (!s.executing) out.push_back(Admission::activate); }
    void describeNode(const UiState& ui, const Component& c, const ComponentSnapshot&, const NodeRef& ref, NodeSnapshot& n) const override {
        if (!ref.item) n.acceleratorKey += Module::accelerator(ui, c.id);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.ui.hasAction(c.component.id) && c.admits(Admission::activate)) out.push_back(Verb::invoke);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (!c.ref.item) return Module::perform(c.ui, c.ref.id, c.verb);
        return std::nullopt;
    }
    std::string_view name() const override { return "button"; }
    Role role() const override { return Role::button; }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override { return plainKey(key) && (key.key == Key::enter || key.key == Key::space); }
    Result keyDown(UiState& ui, KeyPress key) const override { return commandKeyDown(ui, key); }
    void pointerDown(UiState& ui, const Component&, std::optional<std::size_t>) const override { commandPointerDown(ui); }
};
}
const ComponentType& buttonType() {
    static const Button type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using ButtonModule = detail::UiState::TypeModule<ButtonHandle>;
Query<ButtonHandle> Ui::addButton(ComponentConfig config) {
    constexpr std::string_view operation = "Ui::addButton";
    return detail::UiState::publicBoundary(state_.get(), [&]() -> Query<ButtonHandle> {
        detail::Component component(ComponentKind::button, std::move(config));
        if (auto admitted = detail::admitCreation(*state_, component, operation); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, ButtonModule::create(*state_, std::move(component))};
    }, operation);
}
Result ButtonHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result ButtonHandle::invoke() const {
    return detail::UiState::execute(*this, ButtonModule::invoke(id_));
}
Result ButtonHandle::focus() const {
    return detail::UiState::execute(*this, ButtonModule::focus(id_));
}
Result ButtonHandle::bind(std::function<Result()> action) const {
    return detail::UiState::execute(*this, ButtonModule::bind(id_, action));
}
Result ButtonHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"ButtonHandle::enable",
        [this](detail::UiState& ui, const detail::UsageError&) { return ui.configurationAccess(id_); },
        [this, enabled](detail::UiState& ui) -> Result { ui.enable(id_, enabled); return {}; }});
}
Query<bool> ButtonHandle::executing() const {
    const auto snapshot = describe();
    if (!snapshot) return {snapshot.status, snapshot.message, std::nullopt};
    return {Status::ok, {}, snapshot.value->executing};
}
Query<ComponentSnapshot> ButtonHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
}
