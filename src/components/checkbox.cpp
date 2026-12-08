// The checkbox component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../field_connection.hpp"

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<CheckboxHandle> {
    // ---- State: the data connection. Its value is the draft, which is what the box shows.
    using State = FieldInstance<CheckboxConnection>;
    static const CheckboxConnection* connection(const UiState& ui, std::string_view id) {
        const auto* state = ui.instanceState<State>(id);
        return state ? &state->connection : nullptr;
    }
    // ---- Operations. Each declaration borrows its id or handle until it has run.
    // toggle is also the checkbox's bound action.
    static auto toggle(const Id& id) {
        return Operation{"CheckboxHandle::toggle",
            [&id](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.available(id); !access) return access;
                if (!ui.fieldAt<CheckboxHandle>(id).writable()) return usage(u"Connect an explicit write timing before editing");
                if (ui.dispatching_) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&id](UiState& ui) -> Result {
                auto& field = ui.fieldAt<CheckboxHandle>(id);
                return field.edit(ui, CheckboxHandle(&ui, ui.componentLifetime(id), id), !field.value);
            }};
    }
    static auto focus(const Id& id) {
        return Operation{"CheckboxHandle::focus",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                return ui.focusable(*ui.find(id));
            },
            [&id](UiState& ui) { return ui.focus(id); }};
    }
    static auto confirm(const CheckboxHandle& handle) { return confirmOperation(handle, "CheckboxHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the checkbox has none.
    static std::optional<Result> perform(UiState& ui, const Id& id, Verb verb) {
        const CheckboxHandle box(&ui, ui.componentLifetime(id), id);
        if (verb == Verb::toggle) return ui.performDeclared(box.id_, toggle(box.id_));
        if (verb == Verb::focus) return ui.performDeclared(box.id_, focus(box.id_));
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (verb == Verb::confirm && ui.fieldAt<CheckboxHandle>(box.id_).confirmed)
            return ui.performDeclared(box.id_, confirm(box));
        return std::nullopt;
    }
    static CheckboxHandle create(UiState& ui, Component control) {
        OperationScope scope(&ui);
        Id id = ui.addInstance(std::move(control));  // not const: the bound action must move without copying
        ui.bind(id, [&ui, id] { return ui.runOperation(id, CallChannel::semantic, toggle(id)); },
                StopReasonKind::internalError);
        return CheckboxHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<CheckboxHandle>;
using S = ComponentState;
class Checkbox final : public Command {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::error, S::conflict}); }
    std::optional<std::u16string> displayText(const UiState& ui, const Component& c) const override {
        if (const auto* field = Module::connection(ui, c.id)) return std::u16string(field->value ? u"true" : u"false");
        return std::nullopt;
    }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override {
        if (const auto* field = Module::connection(ui, c.id)) {
            s.checked = field->value;
            s.sourceConflict = diverged(field->connected, field->origin, field->sourceValue, field->value);
        }
    }
    void describeAdmissions(const UiState& ui, const Component& c, const ComponentSnapshot& s, std::vector<Admission>& out) const override {
        const auto* field = Module::connection(ui, c.id);
        if (!s.executing && (!field || field->writable())) out.push_back(Admission::activate);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.admits(Admission::activate)) out.push_back(Verb::toggle);
    }
    bool confirmPending(const UiState& ui, const Component& c) const override {
        const auto* field = Module::connection(ui, c.id);
        return field && bool(field->confirmed);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (!c.ref.item) return Module::perform(c.ui, c.ref.id, c.verb);
        return std::nullopt;
    }
    std::string_view name() const override { return "checkbox"; }
    Role role() const override { return Role::checkbox; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<CheckboxHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        Command::arrange(c);
        int extra = scaled(c.scale, c.presentation().checkboxExtra);
        c.placement.bounds.w = std::min(c.width, c.placement.bounds.w + extra);
        for (auto& line : c.placement.lines) line.bounds.x += extra;
        auto semantics = *c.ui.describe(c.control.id);
        c.placement.bounds.h = conflictLines(c, c.placement.bounds.h, semantics.sourceConflict);
        c.placement.bounds.h = errorLines(c, c.placement.bounds.h, semantics);
    }
    void paint(ComponentPaint& c) const override {
        Command::paint(c);
        paintLines(c, c.placement.descriptionLines, c.placement.textSize, c.palette().muted);
        paintErrors(c, c.placement.errorLines, c.placement.textSize, c.palette().error);
        auto p = c.palette();
        int size = scaled(c.scale, c.presentation().indicator);
        int x = c.placement.bounds.x + std::max(scaled(c.scale, c.presentation().gap), focusRingWidth(c.ui, c.appearance, c.scale));  // never under the ring
        int y = c.placement.bounds.y + (commandBox(c, size).h - size) / 2;

        c.fill({x, y, size, size}, c.semantics.enabled ? p.outline : p.border);
        int inset = scaled(c.scale, c.presentation().inset);
        c.fill({x + inset, y + inset, size - inset * 2, size - inset * 2}, p.surface);
        if (c.semantics.checked.value_or(false))
            c.fill({x + 2 * inset, y + 2 * inset, size - 4 * inset, size - 4 * inset}, p.accent);
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override { return plainKey(key) && (key.key == Key::enter || key.key == Key::space); }
    Result keyDown(UiState& ui, KeyPress key) const override { return key.key == Key::space ? commandKeyDown(ui, key) : Result{}; }
    void pointerDown(UiState& ui, const Component&, std::optional<std::size_t>) const override { commandPointerDown(ui); }
protected:
    int indicatorPx(const UiState& ui, const Appearance& appearance, float scale) const override {
        return scaled(scale, AppearanceCalls(appearance, ui).componentPresentation(ui.presentation().density).indicator);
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
    constexpr std::string_view operation = "Ui::addCheckbox";
    return detail::UiState::publicBoundary(state_.get(), [&]() -> Query<CheckboxHandle> {
        detail::Component component(ComponentKind::checkbox, std::move(config));
        if (auto admitted = detail::admitCreation(*state_, component, operation); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, CheckboxModule::create(*state_, std::move(component))};
    }, operation);
}
Result CheckboxHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result CheckboxHandle::toggle() const {
    return detail::UiState::execute(*this, CheckboxModule::toggle(id_));
}
Result CheckboxHandle::useLatest() const {
    return detail::UiState::execute(*this, detail::UiState::useLatestOperation(*this, "CheckboxHandle::useLatest"));
}
Result CheckboxHandle::focus() const {
    return detail::UiState::execute(*this, CheckboxModule::focus(id_));
}
Result CheckboxHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"CheckboxHandle::enable",
        [this](detail::UiState& ui, const detail::UsageError&) { return ui.configurationAccess(id_); },
        [this, enabled](detail::UiState& ui) -> Result { ui.enable(id_, enabled); return {}; }});
}
Result CheckboxHandle::connectSource(Source<bool> source) const {
    return detail::UiState::execute(*this, detail::Operation{"CheckboxHandle::connectSource",
        [&](detail::UiState& ui, const detail::UsageError& usage) -> Result {
            if (auto r = ui.configurationAccess(id_); !r) return r;
            if (!source.read || !source.subscribe) return usage(u"A boolean source requires read and subscribe");
            return {};
        },
        [&](detail::UiState& ui) { return ui.fieldAt<CheckboxHandle>(id_).connect(ui, id_, std::move(source)); }});
}
Result CheckboxHandle::connectImmediate(std::function<Result(const Change<CheckboxHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.fieldAt<CheckboxHandle>(id_); }, std::move(write), true));
}
Result CheckboxHandle::connectConfirmed(std::function<Result(const Change<CheckboxHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.fieldAt<CheckboxHandle>(id_); }, std::move(write), false));
}
Result CheckboxHandle::confirm() const {
    return detail::UiState::execute(*this, CheckboxModule::confirm(*this));
}
Query<ComponentSnapshot> CheckboxHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<bool> CheckboxHandle::draft() const {
    return detail::UiState::operate(*this, [&]() -> Query<bool> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, ui_->fieldAt<CheckboxHandle>(id_).value};
    });
}
}
