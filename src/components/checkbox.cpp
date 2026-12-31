// The checkbox component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "checkbox_state.hpp"
#include "../appearance_adaptation.hpp"

namespace isoduo {
namespace detail {
template <> struct TypeModule<CheckboxHandle> {
    // ---- State: the data connection. Its value is the draft, which is what the box shows.
    using State = FieldInstance<CheckboxConnection>;
    struct Draft {
        bool value;
        bool conflict;
        bool writable;
        bool confirmed;
    };
    static std::optional<Draft> draft(const ComponentRead& c) {
        std::optional<Draft> result;
        const bool groupWrite = c.hasGroupWriteTiming();
        c.inspectInstance("Checkbox: inspect draft", [&](const ComponentRead::Instance& instance, bool) -> Result {
            if (const auto* state = instance.state<State>()) {
                const auto& field = state->connection;
                result = Draft{field.value, diverged(field.connected, field.origin, field.sourceValue, field.value),
                               field.writable(groupWrite), bool(field.confirmed)};
            }
            return {};
        });
        return result;
    }
    static Draft installedDraft(const ComponentRead& c) {
        if (const auto result = draft(c)) return *result;
        throw std::logic_error("Component has no field state");
    }
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer; each
    // declaration borrows its handle until it has run.
    // toggle is also the checkbox's bound action.
    static auto toggle() {
        return Operation{"CheckboxHandle::toggle",
            [](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                if (!installedDraft(c).writable) return usage(u"Connect an explicit write timing before editing");
                if (c.dispatching()) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [](ComponentWrite& c) -> Result {
                bool next = false;
                if (auto access = c.inspectInstance("CheckboxHandle::toggle", [&](const ComponentRead::Instance& instance, bool) -> Result {
                        next = !instance.require<State>().connection.value;
                        return {};
                    }); !access) return access;
                return CheckboxConnection::edit(c, next);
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
    static auto confirm() { return confirmOperation<CheckboxHandle>("CheckboxHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the checkbox has none.
    static std::optional<Result> perform(ComponentWrite& c, Verb verb) {
        if (verb == Verb::toggle) return c.perform(toggle());
        if (verb == Verb::focus) return c.perform(focus());
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (verb == Verb::confirm && installedDraft(c).confirmed) {
            return c.perform(confirm());
        }
        return std::nullopt;
    }
};

namespace {
using Module = TypeModule<CheckboxHandle>;
using S = ComponentState;
// The size of the box in physical pixels, from the presentation of the density in force.
int checkboxIndicatorPx(const ComponentRead& c, const Appearance& appearance, float scale) {
    return scaled(scale, c.appearanceCalls(appearance).componentPresentation(c.settings().density).indicator);
}
// A Command carrying the checkbox's indicator: the base appearance arranges through it, so the command box it lays
// out is the one the checkbox has always had.
class CheckboxCommand final : public Command {
protected:
    int indicatorPx(const ComponentRead& c, const Appearance& appearance, float scale) const override {
        return checkboxIndicatorPx(c, appearance, scale);
    }
};
// The checkbox's base appearance: the box on the left, the label text shifted right of it by `checkboxExtra`, the
// sizes and wording from the component presentation. Both official appearances use it.
class BaseCheckbox final : public CheckboxAdaptation {
public:
    void arrange(ComponentLayout& c, const ComponentSnapshot& semantics) const override {
        CheckboxCommand command;
        command.arrange(c);
        int extra = scaled(c.scale, c.presentation().checkboxExtra);
        c.placement.bounds.w = std::min(c.width, c.placement.bounds.w + extra);
        for (auto& line : c.placement.lines) line.bounds.x += extra;
        c.placement.bounds.h = conflictLines(c, c.placement.bounds.h, semantics.sourceConflict);
        c.placement.bounds.h = errorLines(c, c.placement.bounds.h, semantics);
    }
    void paintLabel(ComponentPaint& c) const override {
        paintLines(c, c.placement.lines, c.placement.textSize, c.semantics.enabled ? c.palette().text : c.palette().muted);
    }
    void paintMessages(ComponentPaint& c) const override {
        paintLines(c, c.placement.descriptionLines, c.placement.textSize, c.palette().muted);
        paintErrors(c, c.placement.errorLines, c.placement.textSize, c.palette().error);
    }
    void paintBox(ComponentPaint& c) const override {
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
};
class Checkbox final : public Command {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::error, S::conflict}); }
    std::optional<std::u16string> displayText(const ComponentRead& c) const override {
        if (const auto field = Module::draft(c)) return std::u16string(field->value ? u"true" : u"false");
        return std::nullopt;
    }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        if (const auto field = Module::draft(c)) {
            s.checked = field->value;
            s.sourceConflict = field->conflict;
        }
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot& s, std::vector<Admission>& out) const override {
        const auto field = Module::draft(c);
        if (!s.executing && (!field || field->writable)) out.push_back(Admission::activate);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.admits(Admission::activate)) out.push_back(Verb::toggle);
    }
    bool confirmPending(const ComponentRead& c) const override {
        const auto field = Module::draft(c);
        return field && field->confirmed;
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (c.ref.item) return std::nullopt;
        auto write = c.write();
        return Module::perform(write, c.verb);
    }
    std::string_view name() const override { return "checkbox"; }
    Role role() const override { return Role::checkbox; }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<CheckboxHandle>(); }
    // The arranging and drawing go through the appearance's adaptation of the checkbox, or the base appearance when it
    // has none (appearance_adaptation.hpp). What the framework owns stays here: it checks the parts the adaptation
    // answered with, and it draws the frame, focus ring and hover around the checkable area, which an adaptation
    // cannot leave out.
    void arrange(ComponentLayout& c) const override {
        const auto semantics = c.describe();
        adaptationOr(c.appearance, baseCheckboxAdaptation()).arrange(c, semantics);
        checkParts(c, semantics);
    }
    void paint(ComponentPaint& c) const override {
        const auto& adapted = adaptationOr(c.appearance, baseCheckboxAdaptation());
        paintFrame(c);
        adapted.paintLabel(c);
        adapted.paintMessages(c);
        adapted.paintBox(c);
    }
    bool handlesKey(const ComponentRead&, KeyPress key) const override { return plainKey(key) && (key.key == Key::enter || key.key == Key::space); }
    Result keyDown(ComponentWrite& c, KeyPress key) const override { return key.key == Key::space ? commandKeyDown(c, key) : Result{}; }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t>) const override { commandPointerDown(c); }
protected:
    int indicatorPx(const ComponentRead& c, const Appearance& appearance, float scale) const override {
        return checkboxIndicatorPx(c, appearance, scale);
    }
private:
    // The framework's check of an arrangement. The parts a checkbox has follow from its state alone: label text always,
    // an error while it has a message and a description while its source has moved on. An adaptation may place them
    // differently at each density but cannot add or drop one, so the parts before and after a density switch are the
    // same ones. The rows are checked against the component; their columns are not, because the base appearance's
    // label can extend past a component narrower than the space its box needs. An internal framework error
    // (ADR 0022), since only the framework's own adaptations exist.
    static void checkParts(const ComponentLayout& c, const ComponentSnapshot& semantics) {
        const auto& p = c.placement;
        auto fail = [](std::string_view what) { failAdaptation("the checkbox", what); };
        if (p.lines.empty()) fail("the label text is missing");
        checkMessageLines(c, semantics, "the checkbox");
        auto withinRows = [&p](const std::vector<Line>& lines) {
            for (const auto& line : lines)
                if (line.bounds.y < p.bounds.y || line.bounds.y + line.bounds.h > p.bounds.y + p.bounds.h) return false;
            return true;
        };
        if (!withinRows(p.lines) || !withinRows(p.descriptionLines) || !withinRows(p.errorLines))
            fail("a part lies outside the component");
    }
};
}
const CheckboxAdaptation& baseCheckboxAdaptation() {
    static const BaseCheckbox base;
    return base;
}
const ComponentType& checkboxType() {
    static const Checkbox type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using CheckboxModule = detail::TypeModule<CheckboxHandle>;
Query<CheckboxHandle> Ui::addCheckbox(ComponentConfig config) {
    return detail::add<CheckboxHandle>(state_.get(), ComponentKind::checkbox, std::move(config), "Ui::addCheckbox",
        [](detail::ComponentWrite& c) { c.bindOperation(StopReasonKind::internalError, [] { return CheckboxModule::toggle(); }); });
}
Result CheckboxHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result CheckboxHandle::toggle() const {
    return detail::execute(*this, CheckboxModule::toggle());
}
Result CheckboxHandle::useLatest() const {
    return detail::execute(*this, detail::useLatestOperation<CheckboxHandle>("CheckboxHandle::useLatest"));
}
Result CheckboxHandle::focus() const {
    return detail::execute(*this, CheckboxModule::focus());
}
Result CheckboxHandle::enable(bool enabled) const {
    return detail::execute(*this, detail::Operation{"CheckboxHandle::enable",
        [](const detail::ComponentRead& c, const detail::UsageError&) { return c.configurationAccess(); },
        [enabled](detail::ComponentWrite& c) -> Result { c.enable(enabled); return {}; }});
}
Result CheckboxHandle::connectSource(Source<bool> source) const {
    return detail::execute(*this, detail::sourceOperation<CheckboxHandle>(source));
}
Result CheckboxHandle::connectImmediate(std::function<Result(const Change<CheckboxHandle>&)> write) const {
    return detail::execute(*this, detail::fieldWriteOperation<CheckboxHandle>(std::move(write), true));
}
Result CheckboxHandle::connectConfirmed(std::function<Result(const Change<CheckboxHandle>&)> write) const {
    return detail::execute(*this, detail::fieldWriteOperation<CheckboxHandle>(std::move(write), false));
}
Result CheckboxHandle::confirm() const {
    return detail::execute(*this, CheckboxModule::confirm());
}
Query<ComponentSnapshot> CheckboxHandle::describe() const {
    return detail::describeOf(*this);
}
Query<bool> CheckboxHandle::draft() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<bool> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, CheckboxModule::installedDraft(c).value};
    });
}
}
#include "component_wall.hpp"
