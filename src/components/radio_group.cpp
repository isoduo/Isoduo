// The radio group component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../field_connection.hpp"

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<RadioGroupHandle> {
    // ---- State: the data connection, whose value is the selected option; its policy holds the options.
    using State = FieldInstance<RadioConnection>;
    static const RadioConnection* connection(const ComponentRead& c) {
        const auto* state = c.state<State>();
        return state ? &state->connection : nullptr;
    }
    // The connection of a component known to be a radio group; a missing one is an internal framework error.
    static const RadioConnection& field(const ComponentRead& c) {
        if (const auto* connected = connection(c)) return *connected;
        throw std::logic_error("Component has no field state");
    }
    static RadioConnection& field(ComponentWrite& c) {
        if (auto* state = c.state<State>()) return state->connection;
        throw std::logic_error("Component has no field state");
    }
    template <class Options> static auto option(Options& options, const OptionValue& value) {
        return std::find_if(options.begin(), options.end(), [&](const auto& item) { return item.value == value; });
    }
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer; each
    // declaration borrows its value or handle until it has run.
    static auto select(const OptionValue& value) {
        return Operation{"RadioGroupHandle::select",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.availableOption(value); !access) return access;
                const auto& radio = field(c);
                const auto found = option(radio.policy.options, value);
                if (found == radio.policy.options.end()) return usage(u"Unknown option");
                if (!found->enabled) return {Status::disabled, u"Option is disabled"};
                if (!radio.writable()) return usage(u"Connect an explicit write timing before editing");
                if (c.dispatching()) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&value](ComponentWrite& c) -> Result {
                auto& radio = field(c);
                if (radio.value == value) return {};
                return radio.edit(c, value);
            }};
    }
    // A selection by key or pointer. Like a semantic request it reports no usage diagnostic. `value` is copied: the write
    // may change the options it came from.
    static Result selectByUser(ComponentWrite& c, OptionValue value) {
        return c.runAsInput(select(value));
    }
    static auto enableOption(const OptionValue& value, bool enabled) {
        return Operation{"RadioGroupHandle::enableOption",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (option(field(c).policy.options, value) == field(c).policy.options.end()) return usage(u"Unknown option");
                return {};
            },
            [&value, enabled](ComponentWrite& c) -> Result {
                option(field(c).policy.options, value)->enabled = enabled;
                c.invalidate();
                return {};
            }};
    }
    static auto focus() {
        return Operation{"RadioGroupHandle::focus",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return c.focusable();
            },
            [](ComponentWrite& c) { return c.focus(); }};
    }
    static auto confirm(const RadioGroupHandle& handle) { return confirmOperation(handle, "RadioGroupHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the radio group has none. select is a
    // verb of an option, focus and confirm are verbs of the group.
    static std::optional<Result> perform(ComponentWrite& c, const std::optional<OptionValue>& item, Verb verb) {
        if (item) {
            const OptionValue choice = *item;  // a callback may change the caller's reference
            if (verb == Verb::select) return c.perform(select(choice));
            return std::nullopt;
        }
        if (verb == Verb::focus) return c.perform(focus());
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (verb == Verb::confirm && field(c).confirmed) {
            const auto radio = c.handle<RadioGroupHandle>();
            return c.perform(confirm(radio));
        }
        return std::nullopt;
    }
};

namespace {
using Module = UiState::TypeModule<RadioGroupHandle>;
using S = ComponentState;
class RadioGroup final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::error, S::conflict}); }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        const auto* field = Module::connection(c);
        if (!field) return;
        s.sourceConflict = diverged(field->connected, field->origin, field->sourceValue, field->value);
        for (const auto& option : field->policy.options) {
            bool selected = field->value && *field->value == option.value;
            s.items.push_back({option.value, option.label, option.enabled, selected});
            if (selected) s.value = option.label;
        }
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const auto* field = Module::connection(c);
        if (!field) return;
        if (field->writable() && std::any_of(field->policy.options.begin(), field->policy.options.end(), [](const auto& option) { return option.enabled; }))
            out.push_back(Admission::select);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (c.item) { if (c.admits(Admission::select)) out.push_back(Verb::select); }
        else ComponentType::verbs(c, out);
    }
    bool confirmPending(const ComponentRead& c) const override {
        const auto* field = Module::connection(c);
        return field && bool(field->confirmed);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        auto write = c.write();
        return Module::perform(write, c.ref.item, c.verb);
    }
    std::string_view name() const override { return "radio_group"; }
    Role role() const override { return Role::radioGroup; }
    std::optional<Role> itemRole() const override { return Role::radioOption; }
    ComponentHandle handle(const ComponentRead& c) const override { return c.handle<RadioGroupHandle>(); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        auto semantics = *c.read().describe();
        // The ring frames one option row: the row is tall enough for the label and the circle plus a ring above and below,
        // and both keep a ring's thickness from the row's edges.
        const int ring = c.read().focusRingWidth(c.appearance, c.scale), size = scaled(c.scale, c.presentation().indicator);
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
            int x = r.x + std::max(scaled(c.scale, c.presentation().gapSmall), c.read().focusRingWidth(c.appearance, c.scale)), y = r.y + (r.h - size) / 2;
            Rect shown = r; int shownRadius = 0;  // what hover covers: the row, or what the ring leaves of it
            if (framed == i) {
                const auto shape = c.focusRing(r, scaled(c.scale, c.read().appearanceCalls(c.appearance).radius()), c.backdrop(), c.semantics.invalid);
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
    bool handlesKey(const ComponentRead&, KeyPress key) const override { return plainKey(key) && arrowKey(key.key); }
    Result keyDown(ComponentWrite& c, KeyPress key) const override {
        return c.scoped([&]() -> Result {
            if (key.repeat) return {};
            int direction = key.key == Key::right || key.key == Key::down ? 1 : key.key == Key::left || key.key == Key::up ? -1 : 0;
            if (!direction) return {};
            const auto& options = Module::field(c).policy.options;
            const auto target = focusOption(*c.describe());
            int n = static_cast<int>(options.size()), index = direction > 0 ? -1 : n;
            for (int i = 0; i < n; ++i) if (options[i].value == target) { index = i; break; }
            for (int i = index + direction; i >= 0 && i < n; i += direction)
                if (options[i].enabled) return Module::selectByUser(c, options[i].value);
            // At the boundary an unselected focus option can still be selected (including a sole enabled option).
            return target ? Module::selectByUser(c, *target) : Result{};
        });
    }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t> option) const override { c.armPointer(option); }
    Result pointerUp(ComponentWrite& c, const PointerRelease& release) const override {
        const auto& options = Module::field(c).policy.options;
        if (!release.pressedOption || release.pressedOption != release.option || *release.option >= options.size()) return {};
        return Module::selectByUser(c, options[*release.option].value);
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
    return detail::UiState::add<RadioGroupHandle>(state_.get(), ComponentKind::radioGroup, std::move(config), "Ui::addRadioGroup",
        [&items](detail::ComponentWrite& c) { RadioGroupModule::field(c).policy.options = std::move(items); },
        [&items](const detail::ComponentRead&) {
            return detail::validOptionIds(items) ? Result{} : Result{Status::invalidValue, u"items must have distinct nonempty IDs"};
        });
}
Result RadioGroupHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result RadioGroupHandle::select(OptionValue value) const {
    return detail::UiState::execute(*this, RadioGroupModule::select(value));
}
Result RadioGroupHandle::useLatest() const {
    return detail::UiState::execute(*this, detail::UiState::useLatestOperation(*this, "RadioGroupHandle::useLatest"));
}
Result RadioGroupHandle::focus() const {
    return detail::UiState::execute(*this, RadioGroupModule::focus());
}
Result RadioGroupHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"RadioGroupHandle::enable",
        [](const detail::ComponentRead& c, const detail::UsageError&) { return c.configurationAccess(); },
        [enabled](detail::ComponentWrite& c) -> Result { c.enable(enabled); return {}; }});
}
Result RadioGroupHandle::enableOption(OptionValue value, bool enabled) const {
    return detail::UiState::execute(*this, RadioGroupModule::enableOption(value, enabled));
}
Result RadioGroupHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::UiState::execute(*this, detail::UiState::sourceOperation(*this, source));
}
Result RadioGroupHandle::connectImmediate(std::function<Result(const Change<RadioGroupHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(*this, std::move(write), true));
}
Result RadioGroupHandle::connectConfirmed(std::function<Result(const Change<RadioGroupHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(*this, std::move(write), false));
}
Result RadioGroupHandle::confirm() const {
    return detail::UiState::execute(*this, RadioGroupModule::confirm(*this));
}
Query<ComponentSnapshot> RadioGroupHandle::describe() const {
    return detail::UiState::describeOf(*this);
}
Query<std::optional<OptionValue>> RadioGroupHandle::draft() const {
    return detail::UiState::inquire(*this, [&](const detail::ComponentRead& c) -> Query<std::optional<OptionValue>> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, RadioGroupModule::field(c).value};
    });
}
}
