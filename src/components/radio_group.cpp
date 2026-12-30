// The radio group component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "radio_group_state.hpp"
#include "../appearance_adaptation.hpp"

namespace isoduo {
namespace detail {
template <> struct TypeModule<RadioGroupHandle> {
    // ---- State: the data connection, whose value is the selected option; its policy holds the items.
    using State = FieldInstance<RadioConnection>;
    template <class Inspect>
    static Result inspect(const ComponentRead& c, std::string_view site, Inspect&& inspectState) {
        return c.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto* state = instance.state<State>();
            if (!state) throw std::logic_error("Component has no radio group state");
            return inspectState(*state);
        });
    }
    static bool confirmed(const ComponentRead& c) {
        bool pending = false;
        inspect(c, "RadioGroup: confirm pending", [&](const State& state) -> Result {
            pending = bool(state.connection.confirmed);
            return {};
        });
        return pending;
    }
    static Result installItems(ComponentWrite& c, std::vector<OptionItem>& items) {
        return c.updateInstance("Ui::addRadioGroup", [&](ComponentWrite::Instance& instance) -> Result {
            instance.require<State>().connection.policy.items = std::move(items);
            return {};
        });
    }
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer; each
    // declaration borrows its value or handle until it has run.
    static auto select(const OptionValue& value) {
        return Operation{"RadioGroupHandle::select",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.availableOption(value); !access) return access;
                const bool groupWrite = c.hasGroupWriteTiming();
                const auto check = inspect(c, "RadioGroupHandle::select", [&](const State& state) -> Result {
                    const auto& radio = state.connection;
                    const auto found = std::ranges::find(radio.policy.items, value, &OptionItem::value);
                    if (found == radio.policy.items.end()) return {Status::invalidValue, u"Unknown option"};
                    if (!found->enabled) return {Status::disabled, u"Option is disabled"};
                    if (!radio.writable(groupWrite)) return {Status::notSupported, u"Connect an explicit write timing before editing"};
                    return {};
                });
                if (check.status == Status::invalidValue || check.status == Status::notSupported) return usage(check.message);
                if (!check) return check;
                if (c.dispatching()) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&value](ComponentWrite& c) -> Result {
                bool same = false;
                if (auto access = c.inspectInstance("RadioGroupHandle::select", [&](const ComponentRead::Instance& instance, bool) -> Result {
                        same = instance.require<State>().connection.value == value;
                        return {};
                    }); !access) return access;
                return same ? Result{} : RadioConnection::edit(c, value);
            }};
    }
    // A selection by key or pointer. Like a semantic request it reports no usage diagnostic. `value` is copied: the write
    // may change the items it came from.
    static Result selectByUser(ComponentWrite& c, OptionValue value) {
        return c.runAsInput(select(value));
    }
    static auto enableOption(const OptionValue& value, bool enabled) {
        return Operation{"RadioGroupHandle::enableOption",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                const auto check = inspect(c, "RadioGroupHandle::enableOption", [&](const State& state) -> Result {
                    const auto& items = state.connection.policy.items;
                    return std::ranges::find(items, value, &OptionItem::value) == items.end() ? Result{Status::invalidValue, u"Unknown option"} : Result{};
                });
                return check.status == Status::invalidValue ? usage(check.message) : check;
            },
            [&value, enabled](ComponentWrite& c) -> Result {
                const auto result = c.updateInstance("RadioGroupHandle::enableOption", [&](ComponentWrite::Instance& instance) -> Result {
                    auto& items = instance.require<State>().connection.policy.items;
                    const auto found = std::ranges::find(items, value, &OptionItem::value);
                    if (found == items.end()) return {Status::invalidValue, u"Unknown option"};
                    found->enabled = enabled;
                    return {};
                });
                if (result) c.invalidate();
                return result;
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
    static auto confirm() { return confirmOperation<RadioGroupHandle>("RadioGroupHandle::confirm"); }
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
        if (verb == Verb::confirm && confirmed(c)) {
            return c.perform(confirm());
        }
        return std::nullopt;
    }
};

namespace {
// The radio group's base appearance: the circle on the left, the option text to its right, the sizes and wording from the
// component presentation. Both official appearances use it.
class BaseRadioGroup final : public RadioGroupAdaptation {
public:
    void arrange(ComponentLayout& c, const ComponentSnapshot& semantics) const override {
        auto& p = c.placement;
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
    void paintLabel(ComponentPaint& c) const override {
        const auto& item = c.placement;
        if (!item.lines.empty()) c.text(item.lines[0].text, item.textSize, item.lines[0].bounds.x, item.lines[0].bounds.y, c.semantics.enabled ? c.palette().text : c.palette().muted);
    }
    void paintItem(ComponentPaint& c, std::size_t i) const override {
        auto p = c.palette();
        const auto& item = c.placement;
        const auto& r = item.options[i]; const auto& option = c.semantics.items[i];
        int size = scaled(c.scale, c.presentation().indicator), inset = scaled(c.scale, c.presentation().focus);
        int x = r.x + std::max(scaled(c.scale, c.presentation().gapSmall), c.read().focusRingWidth(c.appearance, c.scale)), y = r.y + (r.h - size) / 2;
        auto color = option.enabled && c.semantics.enabled ? p.outline : p.border;
        c.rounded({x, y, size, size}, size / 2, color);
        c.rounded({x + inset, y + inset, size - 2 * inset, size - 2 * inset}, size / 2, option.selected ? p.accent : p.surface);
        const auto& label = item.lines[i + 1];
        c.text(label.text, item.textSize, label.bounds.x, label.bounds.y, option.enabled && c.semantics.enabled ? p.text : p.muted);
    }
    void paintMessages(ComponentPaint& c) const override {
        auto p = c.palette();
        paintLines(c, c.placement.descriptionLines, c.placement.textSize, p.muted);
        paintErrors(c, c.placement.errorLines, c.placement.textSize, p.error);
    }
};

using Module = TypeModule<RadioGroupHandle>;
using S = ComponentState;
class RadioGroup final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::error, S::conflict}); }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        Module::inspect(c, "radio group description", [&](const Module::State& state) -> Result {
            const auto& field = state.connection;
            s.sourceConflict = diverged(field.connected, field.origin, field.sourceValue, field.value);
            for (const auto& option : field.policy.items) {
                bool selected = field.value && *field.value == option.value;
                s.items.push_back({option.value, option.label, option.enabled, selected});
                if (selected) s.value = option.label;
            }
            return {};
        });
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const bool groupWrite = c.hasGroupWriteTiming();
        Module::inspect(c, "radio group admissions", [&](const Module::State& state) -> Result {
            const auto& field = state.connection;
            if (field.writable(groupWrite) && std::any_of(field.policy.items.begin(), field.policy.items.end(), [](const auto& option) { return option.enabled; }))
                out.push_back(Admission::select);
            return {};
        });
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (c.item) { if (c.admits(Admission::select)) out.push_back(Verb::select); }
        else ComponentType::verbs(c, out);
    }
    bool confirmPending(const ComponentRead& c) const override {
        return Module::confirmed(c);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        auto write = c.write();
        return Module::perform(write, c.ref.item, c.verb);
    }
    std::string_view name() const override { return "radio_group"; }
    Role role() const override { return Role::radioGroup; }
    std::optional<Role> itemRole() const override { return Role::radioOption; }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<RadioGroupHandle>(); }
    // The arranging and drawing go through the appearance's adaptation of the radio group, or the base appearance when it has
    // none (appearance_adaptation.hpp). What the framework owns stays here: it checks the parts the adaptation answered with,
    // and it draws each option's focus ring and hover from the option's area, which an adaptation cannot leave out.
    void arrange(ComponentLayout& c) const override {
        const auto semantics = c.describe();
        adaptationOr(c.appearance, baseRadioGroupAdaptation()).arrange(c, semantics);
        checkParts(c, semantics);
    }
    void paint(ComponentPaint& c) const override {
        const auto& adapted = adaptationOr(c.appearance, baseRadioGroupAdaptation());
        const auto& item = c.placement;
        adapted.paintLabel(c);
        // The ring and keyboard input use the same enabled option, even when selection is disabled.
        std::optional<std::size_t> framed;
        if (c.focusVisible) {
            const auto target = focusOption(c.semantics);
            for (std::size_t i = 0; i < c.semantics.items.size() && i < item.options.size(); ++i)
                if (c.semantics.items[i].value == target) { framed = i; break; }
        }
        for (std::size_t i = 0; i < item.options.size(); ++i) {
            const auto& r = item.options[i];
            Rect shown = r; int shownRadius = 0;  // what hover covers: the option's area, or what the ring leaves of it
            if (framed == i) {
                const auto shape = c.focusRing(r, scaled(c.scale, c.read().appearanceCalls(c.appearance).radius()), c.backdrop(), c.semantics.invalid);
                shown = shape.inner; shownRadius = shape.innerRadius;
            }
            if (c.hovered(c.semantics.items[i].value)) c.hover(shown, shownRadius);
            adapted.paintItem(c, i);
        }
        adapted.paintMessages(c);
    }
    bool handlesKey(const ComponentRead&, KeyPress key) const override { return plainKey(key) && arrowKey(key.key); }
    Result keyDown(ComponentWrite& c, KeyPress key) const override {
        return c.scoped([&]() -> Result {
            if (key.repeat) return {};
            int direction = key.key == Key::right || key.key == Key::down ? 1 : key.key == Key::left || key.key == Key::up ? -1 : 0;
            if (!direction) return {};
            const auto snapshot = c.describe();
            if (!snapshot) return {Status::notFound, std::u16string(componentGone)};
            const auto& items = snapshot->items;
            const auto target = focusOption(*snapshot);
            int n = static_cast<int>(items.size()), index = direction > 0 ? -1 : n;
            for (int i = 0; i < n; ++i) if (items[i].value == target) { index = i; break; }
            for (int i = index + direction; i >= 0 && i < n; i += direction)
                if (items[i].enabled) return Module::selectByUser(c, items[i].value);
            // At the boundary an unselected focus option can still be selected (including a sole enabled option).
            return target ? Module::selectByUser(c, *target) : Result{};
        });
    }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t> option) const override { c.armPointer(option); }
    Result pointerUp(ComponentWrite& c, const PointerRelease& release) const override {
        if (!release.pressedOption || release.pressedOption != release.option) return {};
        std::optional<OptionValue> value;
        if (auto access = c.inspectInstance("radio group pointer release", [&](const ComponentRead::Instance& instance, bool) -> Result {
                const auto& items = instance.require<Module::State>().connection.policy.items;
                if (*release.option < items.size()) value = items[*release.option].value;
                return {};
            }); !access) return access;
        return value ? Module::selectByUser(c, std::move(*value)) : Result{};
    }
private:
    // The framework's check of an arrangement. The parts a radio group has follow from its content alone: a group label, an
    // option and an option text for each item, an error while it has a message and a description while its source has moved on. An
    // adaptation may place them differently at each density but cannot add or drop one, so the parts before and after a
    // density switch are the same ones. An internal framework error (ADR 0022), since only the framework's own adaptations exist.
    static void checkParts(const ComponentLayout& c, const ComponentSnapshot& semantics) {
        const auto& p = c.placement;
        const std::size_t items = semantics.items.size();
        auto fail = [](std::string_view what) { failAdaptation("the radio group", what); };
        if (p.options.size() != items) fail("the options and their areas do not match one to one");
        if (p.lines.size() != items + 1) fail("the group label or an option text is missing or extra");
        checkMessageLines(c, semantics, "the radio group");
        for (const auto& area : p.options)
            if (!containsRect(p.bounds, area)) fail("an option's area lies outside the component");
    }
};
}
const RadioGroupAdaptation& baseRadioGroupAdaptation() {
    static const BaseRadioGroup base;
    return base;
}
const ComponentType& radioGroupType() {
    static const RadioGroup type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using RadioGroupModule = detail::TypeModule<RadioGroupHandle>;
Query<RadioGroupHandle> Ui::addRadioGroup(ComponentConfig config, std::vector<OptionItem> items) {
    return detail::add<RadioGroupHandle>(state_.get(), ComponentKind::radioGroup, std::move(config), "Ui::addRadioGroup",
        [&items](detail::ComponentWrite& c) { if (!RadioGroupModule::installItems(c, items)) throw std::logic_error("Cannot initialize radio group items"); },
        [&items](const detail::ComponentRead&) {
            return detail::validOptionIds(items) ? Result{} : Result{Status::invalidValue, u"items must have distinct nonempty IDs"};
        });
}
Result RadioGroupHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result RadioGroupHandle::select(OptionValue value) const {
    return detail::execute(*this, RadioGroupModule::select(value));
}
Result RadioGroupHandle::useLatest() const {
    return detail::execute(*this, detail::useLatestOperation<RadioGroupHandle>("RadioGroupHandle::useLatest"));
}
Result RadioGroupHandle::focus() const {
    return detail::execute(*this, RadioGroupModule::focus());
}
Result RadioGroupHandle::enable(bool enabled) const {
    return detail::execute(*this, detail::Operation{"RadioGroupHandle::enable",
        [](const detail::ComponentRead& c, const detail::UsageError&) { return c.configurationAccess(); },
        [enabled](detail::ComponentWrite& c) -> Result { c.enable(enabled); return {}; }});
}
Result RadioGroupHandle::enableOption(OptionValue value, bool enabled) const {
    return detail::execute(*this, RadioGroupModule::enableOption(value, enabled));
}
Result RadioGroupHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::execute(*this, detail::sourceOperation<RadioGroupHandle>(source));
}
Result RadioGroupHandle::connectImmediate(std::function<Result(const Change<RadioGroupHandle>&)> write) const {
    return detail::execute(*this, detail::fieldWriteOperation<RadioGroupHandle>(std::move(write), true));
}
Result RadioGroupHandle::connectConfirmed(std::function<Result(const Change<RadioGroupHandle>&)> write) const {
    return detail::execute(*this, detail::fieldWriteOperation<RadioGroupHandle>(std::move(write), false));
}
Result RadioGroupHandle::confirm() const {
    return detail::execute(*this, RadioGroupModule::confirm());
}
Query<ComponentSnapshot> RadioGroupHandle::describe() const {
    return detail::describeOf(*this);
}
Query<std::optional<OptionValue>> RadioGroupHandle::draft() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<std::optional<OptionValue>> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        std::optional<OptionValue> value;
        auto access = RadioGroupModule::inspect(c, "RadioGroupHandle::draft", [&](const RadioGroupModule::State& state) -> Result {
            value = state.connection.value;
            return {};
        });
        if (!access) return {access.status, std::move(access.message), std::nullopt};
        return {Status::ok, {}, std::move(value)};
    });
}
}
#include "component_wall.hpp"
