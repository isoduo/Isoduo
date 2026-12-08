// The dropdown component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../field_connection.hpp"

namespace isoduo {
namespace detail {
std::optional<OptionValue> FieldPolicy<DropdownHandle>::shown(const std::optional<OptionValue>& value) const {
    const bool enabled = value && std::any_of(options.begin(), options.end(), [&](const auto& option) {
        return option.enabled && option.value == *value;
    });
    return enabled ? value : std::nullopt;
}

template <> struct UiState::TypeModule<DropdownHandle> {
    // ---- State: the data connection, whose policy holds the items, and the popup's own: the candidate row and its
    // scrolling. The connection's value is the draft, which is what the closed box shows.
    struct State final : FieldInstance<DropdownConnection> {
        std::optional<OptionValue> candidate;
        ScrollState scroll;
        bool reveal = true;  // the next layout of the popup scrolls the candidate into view
    };
    static const State* find(const UiState& ui, std::string_view id) { return ui.instanceState<State>(id); }
    // The same for a component known to be a dropdown; a missing state is an internal framework error.
    static State& at(UiState& ui, std::string_view id) {
        auto* state = ui.instanceState<State>(id);
        if (!state) throw std::logic_error("Component has no dropdown state");
        return *state;
    }
    static const OptionItem* item(const State& state, const OptionValue& value) {
        const auto& options = state.connection.policy.options;
        const auto it = std::find_if(options.begin(), options.end(), [&](const auto& o) { return o.value == value; });
        return it == options.end() ? nullptr : &*it;
    }
    static std::optional<PopupParts> popup(UiState& ui, std::string_view id) {
        auto* state = ui.instanceState<State>(id);
        if (!state) return std::nullopt;
        return PopupParts{state->scroll, state->reveal, state->candidate, state->connection.policy.options.size()};
    }
    // ---- Operations. Each declaration borrows its id, value or handle until it has run.
    static auto select(const Id& id, const OptionValue& value) {
        return Operation{"DropdownHandle::select",
            [&id, &value](UiState& ui, const UsageError& usage) -> Result {
                if (auto r = ui.availableOption(id, value); !r) return r;
                const auto& state = at(ui, id);
                const auto* option = item(state, value);
                if (!option) return usage(u"Unknown option");
                if (!option->enabled) return {Status::disabled, u"Option is disabled"};
                if (!state.connection.writable()) return usage(u"Connect an explicit write timing before editing");
                if (ui.dispatching_) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&id, &value](UiState& ui) -> Result {
                auto& field = at(ui, id).connection;
                if (field.value == value) return {};
                ui.setError(id, u"");  // choosing an item clears the error even when no write answers
                return field.edit(ui, DropdownHandle(&ui, ui.componentLifetime(id), id), value);
            }};
    }
    static auto open(const Id& id) {
        return Operation{"DropdownHandle::open",
            [&id](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.available(id); !access) return access;
                if (!at(ui, id).connection.writable()) return usage(u"Connect an explicit write timing before editing");
                return {};
            },
            [&id](UiState& ui) -> Result {
                auto& state = at(ui, id);
                if (auto r = ui.focus(id); !r) return r;
                ui.closePopup();
                ui.popupSource_ = id;
                const auto& value = state.connection.value;
                const auto& options = state.connection.policy.options;
                auto current = std::find_if(options.begin(), options.end(), [&](const auto& o) { return o.enabled && value && o.value == *value; });
                if (current == options.end()) current = std::find_if(options.begin(), options.end(), [](const auto& o) { return o.enabled; });
                state.reveal = true;
                state.scroll.offset = 0;
                state.candidate = current == options.end() ? std::nullopt : std::optional<OptionValue>(current->value);
                if (ui.invalidate_) ui.invalidate_();
                return {};
            }};
    }
    static auto cancel(const Id& id) {
        return Operation{"DropdownHandle::cancel",
            [&id](UiState& ui, const UsageError&) -> Result { return ui.available(id); },
            [&id](UiState& ui) -> Result {
                if (ui.popupSource_ == id) ui.closePopup();
                return {};
            }};
    }
    static auto focus(const Id& id) {
        return Operation{"DropdownHandle::focus",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                return ui.focusable(*ui.find(id));
            },
            [&id](UiState& ui) { return ui.focus(id); }};
    }
    // The candidate row of the open popup.
    static auto focusItem(const Id& id, const OptionValue& value) {
        return Operation{"DropdownHandle::focus",
            [&id, &value](UiState& ui, const UsageError& usage) -> Result {
                if (auto r = ui.availableOption(id, value); !r) return r;
                const auto* option = item(at(ui, id), value);
                if (!option) return usage(u"Unknown option");
                if (!option->enabled) return {Status::disabled, {}};
                if (!ui.popupOpen(id)) return usage(u"The dropdown is closed");
                return {};
            },
            [&id, &value](UiState& ui) -> Result {
                auto& state = at(ui, id);
                if (auto r = ui.focus(id); !r) return r;
                state.candidate = value;
                state.reveal = true;
                if (ui.invalidate_) ui.invalidate_();
                return {};
            }};
    }
    static auto confirm(const DropdownHandle& handle) { return confirmOperation(handle, "DropdownHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the dropdown has none.
    static std::optional<Result> perform(UiState& ui, const NodeRef& ref, Verb verb) {
        const DropdownHandle drop(&ui, ui.componentLifetime(ref.id), ref.id);
        if (ref.item) {
            if (verb == Verb::select) return ui.performDeclared(drop.id_, select(drop.id_, *ref.item));
            if (verb == Verb::focus) return ui.performDeclared(drop.id_, focusItem(drop.id_, *ref.item));
            return std::nullopt;
        }
        if (verb == Verb::open) return ui.performDeclared(drop.id_, open(drop.id_));
        if (verb == Verb::cancel) return ui.performDeclared(drop.id_, cancel(drop.id_));
        if (verb == Verb::focus) return ui.performDeclared(drop.id_, focus(drop.id_));
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (verb == Verb::confirm && at(ui, drop.id_).connection.confirmed)
            return ui.performDeclared(drop.id_, confirm(drop));
        return std::nullopt;
    }
    // ---- The user's own input. A choice runs on the declaration both channels use, without usage diagnostics; opening
    // goes through the typed handle, so input on a dropdown with no write timing is reported to the application.
    static Result choose(UiState& ui, const Id& id, const OptionValue& value) {
        return ui.runOperation(id, CallChannel::semantic, select(id, value));
    }
    static Result openByInput(UiState& ui, const Id& id) { return DropdownHandle(&ui, ui.componentLifetime(id), id).open(); }
    static Result keyDown(UiState& ui, KeyPress key) {
        OperationScope operation(&ui);
        const Id focused = ui.focused();  // a copy: a write may move the focus
        auto& state = at(ui, focused);
        if (key.key == Key::escape) { ui.closePopup(); return {}; }
        if (key.key == Key::enter || key.key == Key::space) {
            if (key.repeat) return {};
            if (!ui.popupOpen(focused)) return openByInput(ui, focused);
            const auto candidate = state.candidate;
            ui.closePopup();
            return candidate ? choose(ui, focused, *candidate) : Result{};
        }
        if (!ui.popupOpen(focused)) return {};
        int direction = key.key == Key::down || key.key == Key::right ? 1 : key.key == Key::up || key.key == Key::left ? -1 : 0;
        if (key.key == Key::home) direction = 1;
        if (key.key == Key::end) direction = -1;
        if (!direction) return {};
        const auto& options = state.connection.policy.options;
        int n = static_cast<int>(options.size()), index = direction > 0 ? -1 : n;
        if (key.key != Key::home && key.key != Key::end)
            for (int i = 0; i < n; ++i) if (state.candidate && options[i].value == *state.candidate) { index = i; break; }
        state.reveal = true;
        for (int i = index + direction; i >= 0 && i < n; i += direction)
            if (options[i].enabled) { state.candidate = options[i].value; break; }
        ui.invalidate();
        return {};
    }
    // A press on a row of the open popup records that row's value; the release chooses it only over the same row.
    static void pointerDown(UiState& ui, const Id& id, std::optional<std::size_t> option) {
        const auto& options = at(ui, id).connection.policy.options;
        ui.armPointer(id, option, ui.popupOpen(id) && option && *option < options.size() ? std::optional<OptionValue>(options[*option].value) : std::nullopt);
    }
    static Result pointerUp(UiState& ui, const PointerRelease& release) {
        const auto& options = at(ui, release.id).connection.policy.options;
        if (release.pressedValue) {
            if (!ui.popupOpen(release.id) || !release.option || *release.option >= options.size() || options[*release.option].value != *release.pressedValue) return {};
            ui.closePopup();
            return choose(ui, release.id, *release.pressedValue);
        }
        if (release.pressedOption || release.option) return {};
        return openByInput(ui, release.id);
    }
    // `items` is moved from when the operation applies.
    static auto setItems(const Id& id, std::vector<OptionItem>& items) {
        return Operation{"DropdownHandle::setItems",
            [&id, &items](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (ui.dispatching_) return {Status::busy, u"Operation is already executing"};
                if (!validOptionIds(items)) return usage(u"Items require distinct nonempty IDs");
                return {};
            },
            [&id, &items](UiState& ui) -> Result {
                auto& state = at(ui, id);
                auto& field = state.connection;
                field.policy.options = std::move(items);
                field.value = field.policy.shown(field.value);
                state.candidate = field.policy.shown(state.candidate);
                if (ui.invalidate_) ui.invalidate_();
                return ui.notify();
            }};
    }
    static DropdownHandle create(UiState& ui, Component control, std::vector<OptionItem> items) {
        OperationScope scope(&ui);
        const auto id = ui.addInstance(std::move(control));
        at(ui, id).connection.policy.options = std::move(items);
        return DropdownHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<DropdownHandle>;
using S = ComponentState;
class Dropdown final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::candidate, S::error, S::conflict}); }
    bool opensPopup() const override { return true; }
    std::optional<PopupParts> popup(UiState& ui, std::string_view id) const override { return Module::popup(ui, id); }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override {
        const auto* state = Module::find(ui, c.id);
        if (!state) return;
        const auto& f = state->connection;
        s.sourceConflict = diverged(f.connected, f.origin, f.sourceValue, f.value);
        s.expanded = ui.popupOpen(c.id); s.candidate = state->candidate;
        for (const auto& option : f.policy.options) {
            bool selected = f.value && *f.value == option.value;
            s.items.push_back({option.value, option.label, option.enabled, selected});
            if (selected) s.value = option.label;
        }
    }
    void describeAdmissions(const UiState& ui, const Component& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const auto* state = Module::find(ui, c.id);
        if (state && state->connection.writable()) out.push_back(Admission::select);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (c.item) {
            if (c.admits(Admission::select)) out.push_back(Verb::select);
            if (c.admits(Admission::focus) && c.semantics.expanded) out.push_back(Verb::focus);
            return;
        }
        ComponentType::verbs(c, out);
        if (c.admits(Admission::select)) { out.push_back(Verb::open); out.push_back(Verb::cancel); }
    }
    bool confirmPending(const UiState& ui, const Component& c) const override {
        const auto* state = Module::find(ui, c.id);
        return state && bool(state->connection.confirmed);
    }
    std::optional<Result> perform(const PerformContext& c) const override { return Module::perform(c.ui, c.ref, c.verb); }
    std::string_view name() const override { return "dropdown"; }
    Role role() const override { return Role::dropdown; }
    std::optional<Role> itemRole() const override { return Role::dropdownOption; }
    bool requiresTypedCreation() const override { return true; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<DropdownHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement; auto s = *c.ui.describe(c.control.id);
        // The box (and its ring) frames the name, the value row and any error text: all of it keeps a ring's thickness
        // from the edge, focused or not.
        const int ring = focusRingWidth(c.ui, c.appearance, c.scale);
        int line = c.measure.lineHeight(p.textSize), row = std::max(AppearanceCalls(c.appearance, c.ui).buttonHeight(line, c.scale, c.ui.presentation().density), line + 2 * ring);
        p.lines.push_back({{ring, ring, std::max(0, c.width - 2 * ring), line}, s.name + (s.enabled ? u"" : c.presentation().disabledSuffix)});
        const int valueX = std::max(scaled(c.scale, c.presentation().gap), ring);
        p.lines.push_back({{valueX, ring + line + (row - line) / 2, roomAfter(c.width, scaled(c.scale, c.presentation().bodySpacing), valueX, scaled(c.scale, c.presentation().gap)), line}, s.value.empty() ? c.presentation().noSelection : s.value});
        int y = ring + line + row;
        y = conflictLines(c, y, s.sourceConflict, ring);
        y = errorLines(c, y, s, ring);
        if (y > ring + line + row) y += ring;  // text under the value row also keeps clear of the bottom edge
        p.bounds = {0, 0, c.width, y};
    }
    void paint(ComponentPaint& c) const override {
        auto palette = c.palette();
        auto bounds = c.placement.bounds;
        if (c.placement.dropdownPanel) {
            c.clip(bounds);
            c.fill(bounds, palette.surface);
            if (c.placement.options.empty()) paintLines(c, c.placement.lines, c.placement.textSize, palette.muted);
            for (std::size_t i = 0; i < c.placement.options.size() &&
                 c.placement.optionStart + i < c.semantics.items.size(); ++i) {
                const auto& o = c.semantics.items[c.placement.optionStart + i];
                const auto& r = c.placement.options[i];
                if (c.semantics.candidate && *c.semantics.candidate == o.value) marked(c, PaintRole::selection, [&] { c.fill(r, palette.selection); });
                if (c.hovered(o.value)) c.hover(r);
                const auto& line = c.placement.lines[i];
                c.text(o.enabled ? o.label : o.label + c.presentation().disabledSuffix, c.placement.textSize, line.bounds.x, line.bounds.y, o.enabled ? palette.text : palette.muted);
            }
            return;
        }
        const int radius = scaled(c.scale, AppearanceCalls(c.appearance, c.ui).radius());
        const auto shape = c.focusVisible ? c.focusRing(bounds, radius, palette.surface, c.semantics.invalid)
            : c.frame(bounds, radius, scaled(c.scale, c.presentation().inset), c.semantics.invalid ? palette.error : c.semantics.enabled ? palette.outline : palette.border, palette.surface,
                      c.semantics.invalid ? PaintRole::errorIndicator : PaintRole::content);
        if (c.hovered()) c.hover(shape.inner, shape.innerRadius);
        paintLines(c, c.placement.lines, c.placement.textSize, c.semantics.enabled ? palette.text : palette.muted);
        if (c.placement.lines.size() > 1) {
            const auto& line = c.placement.lines[1].bounds;
            // The marker's room is never less than a ring plus a glyph (at most one em wide), so it stays inside the ring.
            const int markerRoom = std::max(scaled(c.scale, c.presentation().dropdownMarkerSpace), focusRingWidth(c.ui, c.appearance, c.scale) + c.placement.textSize);
            c.text(c.presentation().dropdownMarker, c.placement.textSize, bounds.x + std::max(0, bounds.w - markerRoom), line.y,
                   c.semantics.enabled ? palette.text : palette.muted);
        }
        paintLines(c, c.placement.descriptionLines, c.placement.textSize, palette.muted);
        paintErrors(c, c.placement.errorLines, c.placement.textSize, palette.error);
    }
    bool handlesKey(const UiState& ui, const Component& c, KeyPress key) const override {
        return plainKey(key) && (key.key == Key::enter || key.key == Key::space || (ui.popupOpen(c.id) && (arrowKey(key.key) || key.key == Key::escape)));
    }
    Result keyDown(UiState& ui, KeyPress key) const override { return Module::keyDown(ui, key); }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override { Module::pointerDown(ui, c.id, option); }
    Result pointerUp(UiState& ui, const PointerRelease& release) const override { return Module::pointerUp(ui, release); }
};
}
const ComponentType& dropdownType() {
    static const Dropdown type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using DropdownModule = detail::UiState::TypeModule<DropdownHandle>;
Query<DropdownHandle> Ui::addDropdown(ComponentConfig config, std::vector<OptionItem> items) {
    constexpr std::string_view operation = "Ui::addDropdown";
    return detail::UiState::publicBoundary(state_.get(), [&]() -> Query<DropdownHandle> {
        detail::Component component(ComponentKind::dropdown, std::move(config));
        Result distinct = detail::validOptionIds(items)
            ? Result{} : Result{Status::invalidValue, u"items must have distinct nonempty IDs"};
        if (auto admitted = detail::admitCreation(*state_, component, operation, std::move(distinct)); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, DropdownModule::create(*state_, std::move(component), std::move(items))};
    }, operation);
}
Result DropdownHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result DropdownHandle::open() const {
    return detail::UiState::execute(*this, DropdownModule::open(id_));
}
Result DropdownHandle::cancel() const {
    return detail::UiState::execute(*this, DropdownModule::cancel(id_));
}
Result DropdownHandle::focus() const {
    return detail::UiState::execute(*this, DropdownModule::focus(id_));
}
Result DropdownHandle::focus(OptionValue value) const {
    return detail::UiState::execute(*this, DropdownModule::focusItem(id_, value));
}
Result DropdownHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"DropdownHandle::enable",
        [this](detail::UiState& ui, const detail::UsageError&) { return ui.configurationAccess(id_); },
        [this, enabled](detail::UiState& ui) -> Result { ui.enable(id_, enabled); return {}; }});
}
Result DropdownHandle::setItems(std::vector<OptionItem> options) const {
    return detail::UiState::execute(*this, DropdownModule::setItems(id_, options));
}
Result DropdownHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::UiState::execute(*this, detail::Operation{"DropdownHandle::connectSource",
        [&](detail::UiState& ui, const detail::UsageError& usage) -> Result {
            if (auto r = ui.configurationAccess(id_); !r) return r;
            if (!source.read || !source.subscribe) return usage(u"An option source requires read and subscribe");
            return {};
        },
        [&](detail::UiState& ui) { return ui.fieldAt<DropdownHandle>(id_).connect(ui, id_, std::move(source)); }});
}
Result DropdownHandle::connectImmediate(std::function<Result(const Change<DropdownHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.fieldAt<DropdownHandle>(id_); }, std::move(write), true));
}
Result DropdownHandle::connectConfirmed(std::function<Result(const Change<DropdownHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.fieldAt<DropdownHandle>(id_); }, std::move(write), false));
}
Result DropdownHandle::confirm() const {
    return detail::UiState::execute(*this, DropdownModule::confirm(*this));
}
Result DropdownHandle::useLatest() const {
    return detail::UiState::execute(*this, detail::UiState::useLatestOperation(*this, "DropdownHandle::useLatest"));
}
Result DropdownHandle::select(OptionValue value) const {
    return detail::UiState::execute(*this, DropdownModule::select(id_, value));
}
Query<ComponentSnapshot> DropdownHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<std::optional<OptionValue>> DropdownHandle::draft() const {
    return detail::UiState::operate(*this, [&]() -> Query<std::optional<OptionValue>> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, ui_->fieldAt<DropdownHandle>(id_).value};
    });
}
}
