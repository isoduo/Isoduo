// The radio group component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../field_connection.hpp"

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<RadioGroupHandle> {
    // ---- State: the data connection, whose value is the selected option, and the options.
    using State = FieldInstance<RadioField>;
    static const RadioField* connection(const UiState& ui, std::string_view id) {
        const auto* state = ui.instanceState<State>(id);
        return state ? &state->connection : nullptr;
    }
    static auto option(std::vector<OptionItem>& options, const OptionValue& value) {
        return std::find_if(options.begin(), options.end(), [&](const auto& item) { return item.value == value; });
    }
    // ---- Operations. Each declaration borrows its id, value or handle until it has run.
    static auto select(const Id& id, const OptionValue& value) {
        return Operation{"RadioGroupHandle::select",
            [&id, &value](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.availableOption(id, value); !access) return access;
                auto& field = ui.fieldAt<RadioGroupHandle>(id);
                const auto found = option(field.options, value);
                if (found == field.options.end()) return usage(u"Unknown option");
                if (!found->enabled) return {Status::disabled, u"Option is disabled"};
                if (!field.writable()) return usage(u"Connect an explicit write timing before editing");
                if (ui.dispatching_) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&id, &value](UiState& ui) -> Result {
                auto& field = ui.fieldAt<RadioGroupHandle>(id);
                if (field.value == value) return {};
                return field.edit(ui, RadioGroupHandle(&ui, ui.componentLifetime(id), id), value);
            }};
    }
    // A selection by key or pointer. Like a semantic request it reports no usage diagnostic.
    static Result selectByUser(UiState& ui, const Id& id, const OptionValue& value) {
        return ui.runOperation(id, CallChannel::semantic, select(id, value));
    }
    static auto enableOption(const Id& id, const OptionValue& value, bool enabled) {
        return Operation{"RadioGroupHandle::enableOption",
            [&id, &value](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                auto& options = ui.fieldAt<RadioGroupHandle>(id).options;
                if (option(options, value) == options.end()) return usage(u"Unknown option");
                return {};
            },
            [&id, &value, enabled](UiState& ui) -> Result {
                option(ui.fieldAt<RadioGroupHandle>(id).options, value)->enabled = enabled;
                if (ui.invalidate_) ui.invalidate_();
                return {};
            }};
    }
    static auto focus(const Id& id) {
        return Operation{"RadioGroupHandle::focus",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                return ui.focusable(*ui.find(id));
            },
            [&id](UiState& ui) { return ui.focus(id); }};
    }
    static auto confirm(const RadioGroupHandle& handle) { return confirmOperation(handle, "RadioGroupHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the radio group has none. select is a
    // verb of an option, focus and confirm are verbs of the group.
    static std::optional<Result> perform(UiState& ui, const Id& id, const std::optional<OptionValue>& item, Verb verb) {
        const RadioGroupHandle radio(&ui, ui.componentLifetime(id), id);
        if (item) {
            if (verb == Verb::select) return ui.performDeclared(radio.id_, select(radio.id_, *item));
            return std::nullopt;
        }
        if (verb == Verb::focus) return ui.performDeclared(radio.id_, focus(radio.id_));
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (verb == Verb::confirm && ui.fieldAt<RadioGroupHandle>(radio.id_).confirmed)
            return ui.performDeclared(radio.id_, confirm(radio));
        return std::nullopt;
    }
    static RadioGroupHandle create(UiState& ui, Component control, std::vector<OptionItem> items) {
        OperationScope scope(&ui);
        const Id id = ui.addInstance(std::move(control));
        ui.fieldAt<RadioGroupHandle>(id).options = std::move(items);
        return RadioGroupHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<RadioGroupHandle>;
using S = ComponentState;
class RadioGroup final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::error, S::conflict}); }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override {
        const auto* field = Module::connection(ui, c.id);
        if (!field) return;
        s.sourceConflict = diverged(field->connected, field->origin, field->sourceValue, field->value);
        for (const auto& option : field->options) {
            bool selected = field->value && *field->value == option.value;
            s.items.push_back({option.value, option.label, option.enabled, selected});
            if (selected) s.value = option.label;
        }
    }
    void describeAdmissions(const UiState& ui, const Component& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const auto* field = Module::connection(ui, c.id);
        if (!field) return;
        if (field->writable() && std::any_of(field->options.begin(), field->options.end(), [](const auto& option) { return option.enabled; }))
            out.push_back(Admission::select);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (c.item) { if (c.admits(Admission::select)) out.push_back(Verb::select); }
        else ComponentType::verbs(c, out);
    }
    bool confirmPending(const UiState& ui, const Component& c) const override {
        const auto* field = Module::connection(ui, c.id);
        return field && bool(field->confirmed);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        return Module::perform(c.ui, c.ref.id, c.ref.item, c.verb);
    }
    std::string_view name() const override { return "radio_group"; }
    Role role() const override { return Role::radioGroup; }
    std::optional<Role> itemRole() const override { return Role::radioOption; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<RadioGroupHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        auto semantics = *c.ui.describe(c.control.id);
        // The ring frames one option row: the row is tall enough for the label and the circle plus a ring above and below,
        // and both keep a ring's thickness from the row's edges.
        const int ring = focusRingWidth(c.ui, c.appearance, c.scale), size = scaled(c.scale, c.presentation().indicator);
        int line = c.measure.lineHeight(p.textSize), row = std::max({scaled(c.scale, 24), line + scaled(c.scale, c.presentation().gap), line + 2 * ring, size + 2 * ring});
        const int circleX = std::max(scaled(c.scale, c.presentation().gapSmall), ring);
        const int labelX = std::max(scaled(c.scale, c.presentation().radioLabelOffset), circleX + size + scaled(c.scale, c.presentation().gap));
        p.lines.push_back({{0, 0, c.width, line}, semantics.name + (semantics.enabled ? u"" : c.presentation().disabledSuffix)});
        int y = line + scaled(c.scale, c.presentation().gapSmall);
        for (const auto& option : semantics.items) {
            p.options.push_back({0, y, c.width, row});
            p.lines.push_back({{labelX, y + (row - line) / 2, std::max(0, c.width - labelX - ring), line}, option.label + (option.enabled ? u"" : c.presentation().disabledSuffix)});
            y += row;
        }
        y = conflictLines(c, y, semantics.sourceConflict);
        y = errorLines(c, y, semantics);
        p.bounds = {0, 0, c.width, y};
    }
    void paint(ComponentPaint& c) const override {
        auto p = c.palette();
        const auto& item = c.placement;
        if (!item.lines.empty()) c.text(item.lines[0].text, item.textSize, item.lines[0].bounds.x, item.lines[0].bounds.y, c.semantics.enabled ? p.text : p.muted);
        // The ring and keyboard input use the same enabled option, even when selection is disabled.
        std::optional<std::size_t> framed;
        if (c.focusVisible) {
            const auto target = focusOption(c.semantics);
            for (std::size_t i = 0; i < c.semantics.items.size() && i < item.options.size(); ++i)
                if (c.semantics.items[i].value == target) { framed = i; break; }
        }
        for (std::size_t i = 0; i < item.options.size(); ++i) {
            const auto& r = item.options[i]; const auto& option = c.semantics.items[i];
            int size = scaled(c.scale, c.presentation().indicator), inset = scaled(c.scale, c.presentation().focus);
            int x = r.x + std::max(scaled(c.scale, c.presentation().gapSmall), focusRingWidth(c.ui, c.appearance, c.scale)), y = r.y + (r.h - size) / 2;
            Rect shown = r; int shownRadius = 0;  // what hover covers: the row, or what the ring leaves of it
            if (framed == i) {
                const auto shape = c.focusRing(r, scaled(c.scale, AppearanceCalls(c.appearance, c.ui).radius()), c.backdrop(), c.semantics.invalid);
                shown = shape.inner; shownRadius = shape.innerRadius;
            }
            if (c.hovered(option.value)) c.hover(shown, shownRadius);
            auto color = option.enabled && c.semantics.enabled ? p.outline : p.border;
            c.rounded({x, y, size, size}, size / 2, color);
            c.rounded({x + inset, y + inset, size - 2 * inset, size - 2 * inset}, size / 2, option.selected ? p.accent : p.surface);
            const auto& label = item.lines[i + 1];
            c.text(label.text, item.textSize, label.bounds.x, label.bounds.y, option.enabled && c.semantics.enabled ? p.text : p.muted);
        }
        paintLines(c, item.descriptionLines, item.textSize, p.muted);
        paintErrors(c, item.errorLines, item.textSize, p.error);
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override { return plainKey(key) && arrowKey(key.key); }
    Result keyDown(UiState& ui, KeyPress key) const override {
        UiState::OperationScope operation(&ui);
        if (key.repeat) return {};
        int direction = key.key == Key::right || key.key == Key::down ? 1 : key.key == Key::left || key.key == Key::up ? -1 : 0;
        if (!direction) return {};
        const Id id(ui.focused());  // a write may move the focus
        const auto* field = Module::connection(ui, id);
        if (!field) throw std::logic_error("Component has no field state");
        const auto target = focusOption(*ui.describe(id));
        int n = static_cast<int>(field->options.size()), index = direction > 0 ? -1 : n;
        for (int i = 0; i < n; ++i) if (field->options[i].value == target) { index = i; break; }
        for (int i = index + direction; i >= 0 && i < n; i += direction)
            if (field->options[i].enabled) return Module::selectByUser(ui, id, OptionValue(field->options[i].value));
        // At the boundary an unselected focus option can still be selected (including a sole enabled option).
        return target ? Module::selectByUser(ui, id, *target) : Result{};
    }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override { ui.armPointer(c.id, option); }
    Result pointerUp(UiState& ui, const PointerRelease& release) const override {
        const auto* field = Module::connection(ui, release.id);
        if (!field) throw std::logic_error("Component has no field state");
        if (!release.pressedOption || release.pressedOption != release.option || *release.option >= field->options.size()) return {};
        return Module::selectByUser(ui, release.id, OptionValue(field->options[*release.option].value));
    }
};
}
const ComponentType& radioGroupType() {
    static const RadioGroup type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using RadioGroupModule = detail::UiState::TypeModule<RadioGroupHandle>;
Query<RadioGroupHandle> Ui::addRadioGroup(ComponentConfig config, std::vector<OptionItem> items) {
    constexpr std::string_view operation = "Ui::addRadioGroup";
    return detail::UiState::publicBoundary(state_.get(), [&]() -> Query<RadioGroupHandle> {
        detail::Component component(ComponentKind::radioGroup, std::move(config));
        const Result validItems = detail::validItemIds(items)
            ? Result{} : Result{Status::invalidValue, u"items must have distinct nonempty IDs"};
        if (auto admitted = detail::admitCreation(*state_, component, operation, validItems); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, RadioGroupModule::create(*state_, std::move(component), std::move(items))};
    }, operation);
}
Result RadioGroupHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result RadioGroupHandle::select(OptionValue value) const {
    return detail::UiState::execute(*this, RadioGroupModule::select(id_, value));
}
Result RadioGroupHandle::useLatest() const {
    return detail::UiState::execute(*this, detail::UiState::useLatestOperation(*this, "RadioGroupHandle::useLatest"));
}
Result RadioGroupHandle::focus() const {
    return detail::UiState::execute(*this, RadioGroupModule::focus(id_));
}
Result RadioGroupHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"RadioGroupHandle::enable",
        [this](detail::UiState& ui, const detail::UsageError&) { return ui.configurationAccess(id_); },
        [this, enabled](detail::UiState& ui) -> Result { ui.enable(id_, enabled); return {}; }});
}
Result RadioGroupHandle::enableOption(OptionValue value, bool enabled) const {
    return detail::UiState::execute(*this, RadioGroupModule::enableOption(id_, value, enabled));
}
Result RadioGroupHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::UiState::execute(*this, detail::Operation{"RadioGroupHandle::connectSource",
        [&](detail::UiState& ui, const detail::UsageError& usage) -> Result {
            if (auto r = ui.configurationAccess(id_); !r) return r;
            if (!source.read || !source.subscribe) return usage(u"An option source requires read and subscribe");
            return {};
        },
        [&](detail::UiState& ui) { return ui.fieldAt<RadioGroupHandle>(id_).connect(ui, id_, std::move(source)); }});
}
Result RadioGroupHandle::connectImmediate(std::function<Result(const Change<RadioGroupHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.fieldAt<RadioGroupHandle>(id_); }, std::move(write), true));
}
Result RadioGroupHandle::connectConfirmed(std::function<Result(const Change<RadioGroupHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.fieldAt<RadioGroupHandle>(id_); }, std::move(write), false));
}
Result RadioGroupHandle::confirm() const {
    return detail::UiState::execute(*this, RadioGroupModule::confirm(*this));
}
Query<ComponentSnapshot> RadioGroupHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<std::optional<OptionValue>> RadioGroupHandle::draft() const {
    return detail::UiState::operate(*this, [&]() -> Query<std::optional<OptionValue>> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, ui_->fieldAt<RadioGroupHandle>(id_).value};
    });
}
}
