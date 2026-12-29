// The button component type module (module.hpp says what a module holds).
// A button keeps no state of its own in its instance record: the bound action is shared with the other command-like types,
// and a confirmation button's membership belongs to the confirmation group.
#include "module.hpp"

namespace isoduo {
namespace detail {
template <> struct TypeModule<ButtonHandle> {
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer; each
    // declaration borrows its action until it has run.
    static auto invoke() {
        return Operation{"ButtonHandle::invoke",
            [](const ComponentRead& c, const UsageError&) { return c.invocable(); },
            [](ComponentWrite& c) { return c.invoke(); }};
    }
    static auto focus() {
        return Operation{"ButtonHandle::focus",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return c.focusable();
            },
            [](ComponentWrite& c) { return c.focus(); }};
    }
    static auto bind(std::function<Result()>& action) {
        return Operation{"ButtonHandle::bind",
            [&action](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto r = c.configurationAccess(); !r) return r;
                if (!action) return usage(u"An action is required");
                if (c.inConfirmationGroup()) return usage(u"Confirmation action cannot be rebound");
                return {};
            },
            [&action](ComponentWrite& c) -> Result {
                c.faultPoint(FaultPoint::buttonBind);
                c.bind(std::move(action));
                return {};
            }};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the button has none.
    static std::optional<Result> perform(ComponentWrite& c, Verb verb) {
        if (verb == Verb::invoke) return c.perform(invoke());
        if (verb == Verb::focus) return c.perform(focus());
        return std::nullopt;
    }
    // The first shortcut bound to the button, as the semantic tree spells it; empty without one.
    static std::u16string accelerator(const ComponentRead& c) {
        std::u16string text;
        if (const auto chord = c.shortcut()) {
            if (chord->ctrl) text += u"Ctrl+";
            if (chord->shift) text += u"Shift+";
            if (chord->letter) text += chord->letter;
            else {
                switch (chord->key) {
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
        }
        return text;
    }
};

namespace {
using Module = TypeModule<ButtonHandle>;
using S = ComponentState;
class Button final : public Command {
public:
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::executing}); }
    // Withhold activation admission while the action is executing.
    // Exposing the semantic invoke verb also requires a bound action.
    void describeAdmissions(const ComponentRead&, const ComponentSnapshot& s, std::vector<Admission>& out) const override { if (!s.executing) out.push_back(Admission::activate); }
    void describeNode(const ComponentRead& c, const ComponentSnapshot&, const NodeRef& ref, NodeSnapshot& n) const override {
        if (!ref.item) n.acceleratorKey += Module::accelerator(c);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.read().hasAction() && c.admits(Admission::activate)) out.push_back(Verb::invoke);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (c.ref.item) return std::nullopt;
        auto write = c.write();
        return Module::perform(write, c.verb);
    }
    std::string_view name() const override { return "button"; }
    Role role() const override { return Role::button; }
    bool handlesKey(const ComponentRead&, KeyPress key) const override { return plainKey(key) && (key.key == Key::enter || key.key == Key::space); }
    Result keyDown(ComponentWrite& c, KeyPress key) const override { return commandKeyDown(c, key); }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t>) const override { commandPointerDown(c); }
};
}
const ComponentType& buttonType() {
    static const Button type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using ButtonModule = detail::TypeModule<ButtonHandle>;
Query<ButtonHandle> Ui::addButton(ComponentConfig config) {
    return detail::add<ButtonHandle>(state_.get(), ComponentKind::button, std::move(config), "Ui::addButton");
}
Result ButtonHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result ButtonHandle::invoke() const {
    return detail::execute(*this, ButtonModule::invoke());
}
Result ButtonHandle::focus() const {
    return detail::execute(*this, ButtonModule::focus());
}
Result ButtonHandle::bind(std::function<Result()> action) const {
    return detail::execute(*this, ButtonModule::bind(action));
}
Result ButtonHandle::enable(bool enabled) const {
    return detail::execute(*this, detail::Operation{"ButtonHandle::enable",
        [](const detail::ComponentRead& c, const detail::UsageError&) { return c.configurationAccess(); },
        [enabled](detail::ComponentWrite& c) -> Result { c.enable(enabled); return {}; }});
}
Query<bool> ButtonHandle::executing() const {
    const auto snapshot = describe();
    if (!snapshot) return {snapshot.status, snapshot.message, std::nullopt};
    return {Status::ok, {}, snapshot.value->executing};
}
Query<ComponentSnapshot> ButtonHandle::describe() const {
    return detail::describeOf(*this);
}
}
#include "component_wall.hpp"
