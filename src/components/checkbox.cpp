// The checkbox component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../field_connection.hpp"

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<CheckboxHandle> {
    // ---- State: the data connection. Its value is the draft, which is what the box shows.
    using State = FieldInstance<CheckboxConnection>;
    static const CheckboxConnection* connection(const ComponentRead& c) {
        const auto* state = c.state<State>();
        return state ? &state->connection : nullptr;
    }
    // The connection of a component known to be a checkbox; a missing one is an internal framework error.
    static const CheckboxConnection& field(const ComponentRead& c) {
        if (const auto* connected = connection(c)) return *connected;
        throw std::logic_error("Component has no field state");
    }
    static CheckboxConnection& field(ComponentWrite& c) {
        if (auto* state = c.state<State>()) return state->connection;
        throw std::logic_error("Component has no field state");
    }
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer; each
    // declaration borrows its handle until it has run.
    // toggle is also the checkbox's bound action.
    static auto toggle() {
        return Operation{"CheckboxHandle::toggle",
            [](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                if (!field(c).writable()) return usage(u"Connect an explicit write timing before editing");
                if (c.dispatching()) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [](ComponentWrite& c) -> Result {
                auto& box = field(c);
                return box.edit(c, !box.value);
            }};
    }
    static auto focus() {
        return Operation{"CheckboxHandle::focus",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return c.focusable();
            },
            [](ComponentWrite& c) { return c.focus(); }};
    }
    static auto confirm(const CheckboxHandle& handle) { return confirmOperation(handle, "CheckboxHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the checkbox has none.
    static std::optional<Result> perform(ComponentWrite& c, Verb verb) {
        if (verb == Verb::toggle) return c.perform(toggle());
        if (verb == Verb::focus) return c.perform(focus());
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (verb == Verb::confirm && field(c).confirmed) {
            const auto box = c.handle<CheckboxHandle>();
            return c.perform(confirm(box));
        }
        return std::nullopt;
    }
};

namespace {
using Module = UiState::TypeModule<CheckboxHandle>;
using S = ComponentState;
class Checkbox final : public Command {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::error, S::conflict}); }
    std::optional<std::u16string> displayText(const ComponentRead& c) const override {
        if (const auto* field = Module::connection(c)) return std::u16string(field->value ? u"true" : u"false");
        return std::nullopt;
    }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        if (const auto* field = Module::connection(c)) {
            s.checked = field->value;
            s.sourceConflict = diverged(field->connected, field->origin, field->sourceValue, field->value);
        }
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot& s, std::vector<Admission>& out) const override {
        const auto* field = Module::connection(c);
        if (!s.executing && (!field || field->writable())) out.push_back(Admission::activate);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.admits(Admission::activate)) out.push_back(Verb::toggle);
    }
    bool confirmPending(const ComponentRead& c) const override {
        const auto* field = Module::connection(c);
        return field && bool(field->confirmed);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (c.ref.item) return std::nullopt;
        auto write = c.write();
        return Module::perform(write, c.verb);
    }
    std::string_view name() const override { return "checkbox"; }
    Role role() const override { return Role::checkbox; }
    ComponentHandle handle(const ComponentRead& c) const override { return c.handle<CheckboxHandle>(); }
    void arrange(ComponentLayout& c) const override {
        Command::arrange(c);
        int extra = scaled(c.scale, c.presentation().checkboxExtra);
        c.placement.bounds.w = std::min(c.width, c.placement.bounds.w + extra);
        for (auto& line : c.placement.lines) line.bounds.x += extra;
        auto semantics = *c.read().describe();
        c.placement.bounds.h = conflictLines(c, c.placement.bounds.h, semantics.sourceConflict);
        c.placement.bounds.h = errorLines(c, c.placement.bounds.h, semantics);
    }
    void paint(ComponentPaint& c) const override {
        Command::paint(c);
        paintLines(c, c.placement.descriptionLines, c.placement.textSize, c.palette().muted);
        paintErrors(c, c.placement.errorLines, c.placement.textSize, c.palette().error);
        auto p = c.palette();
        int size = scaled(c.scale, c.presentation().indicator);
        int x = c.placement.bounds.x + std::max(scaled(c.scale, c.presentation().gap), c.read().focusRingWidth(c.appearance, c.scale));  // never under the ring
        int y = c.placement.bounds.y + (commandBox(c, size).h - size) / 2;

        c.fill({x, y, size, size}, c.semantics.enabled ? p.outline : p.border);
        int inset = scaled(c.scale, c.presentation().inset);
        c.fill({x + inset, y + inset, size - inset * 2, size - inset * 2}, p.surface);
        if (c.semantics.checked.value_or(false))
            c.fill({x + 2 * inset, y + 2 * inset, size - 4 * inset, size - 4 * inset}, p.accent);
    }
    bool handlesKey(const ComponentRead&, KeyPress key) const override { return plainKey(key) && (key.key == Key::enter || key.key == Key::space); }
    Result keyDown(ComponentWrite& c, KeyPress key) const override { return key.key == Key::space ? commandKeyDown(c, key) : Result{}; }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t>) const override { commandPointerDown(c); }
protected:
    int indicatorPx(const ComponentRead& c, const Appearance& appearance, float scale) const override {
        return scaled(scale, c.appearanceCalls(appearance).componentPresentation(c.settings().density).indicator);
    }
};
}
const ComponentType& checkboxType() {
    static const Checkbox type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using CheckboxModule = detail::UiState::TypeModule<CheckboxHandle>;
Query<CheckboxHandle> Ui::addCheckbox(ComponentConfig config) {
    return detail::UiState::add<CheckboxHandle>(state_.get(), ComponentKind::checkbox, std::move(config), "Ui::addCheckbox",
        [](detail::ComponentWrite& c) { c.bindOperation(StopReasonKind::internalError, [] { return CheckboxModule::toggle(); }); });
}
Result CheckboxHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result CheckboxHandle::toggle() const {
    return detail::UiState::execute(*this, CheckboxModule::toggle());
}
Result CheckboxHandle::useLatest() const {
    return detail::UiState::execute(*this, detail::UiState::useLatestOperation(*this, "CheckboxHandle::useLatest"));
}
Result CheckboxHandle::focus() const {
    return detail::UiState::execute(*this, CheckboxModule::focus());
}
Result CheckboxHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"CheckboxHandle::enable",
        [](const detail::ComponentRead& c, const detail::UsageError&) { return c.configurationAccess(); },
        [enabled](detail::ComponentWrite& c) -> Result { c.enable(enabled); return {}; }});
}
Result CheckboxHandle::connectSource(Source<bool> source) const {
    return detail::UiState::execute(*this, detail::UiState::sourceOperation(*this, source));
}
Result CheckboxHandle::connectImmediate(std::function<Result(const Change<CheckboxHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(*this, std::move(write), true));
}
Result CheckboxHandle::connectConfirmed(std::function<Result(const Change<CheckboxHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(*this, std::move(write), false));
}
Result CheckboxHandle::confirm() const {
    return detail::UiState::execute(*this, CheckboxModule::confirm(*this));
}
Query<ComponentSnapshot> CheckboxHandle::describe() const {
    return detail::UiState::describeOf(*this);
}
Query<bool> CheckboxHandle::draft() const {
    return detail::UiState::inquire(*this, [&](const detail::ComponentRead& c) -> Query<bool> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, CheckboxModule::field(c).value};
    });
}
}
