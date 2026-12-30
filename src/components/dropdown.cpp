// The dropdown component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "dropdown_state.hpp"

namespace isoduo {
namespace detail {
std::optional<OptionValue> FieldPolicy<DropdownHandle>::shown(const std::optional<OptionValue>& value) const {
    const bool enabled = value && std::any_of(items.begin(), items.end(), [&](const auto& option) {
        return option.enabled && option.value == *value;
    });
    return enabled ? value : std::nullopt;
}

template <> struct TypeModule<DropdownHandle> {
    // ---- State: the data connection, whose policy holds the items, and the popup's own: the candidate row and its
    // scrolling. The connection's value is the draft, which is what the closed box shows.
    struct State final : FieldInstance<DropdownConnection> {
        std::optional<OptionValue> candidate;
        ScrollState scroll;
        bool reveal = true;  // the next layout of the popup scrolls the candidate into view
    };
    template <class Inspect>
    static Result inspect(const ComponentRead& c, std::string_view site, Inspect&& inspectState) {
        return c.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto* state = instance.state<State>();
            if (!state) throw std::logic_error("Component has no dropdown state");
            return inspectState(*state);
        });
    }
    static bool confirmed(const ComponentRead& c) {
        bool pending = false;
        inspect(c, "Dropdown: confirm pending", [&](const State& state) -> Result {
            pending = bool(state.connection.confirmed);
            return {};
        });
        return pending;
    }
    static Result installItems(ComponentWrite& c, std::vector<OptionItem>& items) {
        return c.updateInstance("Ui::addDropdown", [&](ComponentWrite::Instance& instance) -> Result {
            instance.state<State>()->connection.policy.items = std::move(items);
            return {};
        });
    }
    static Result checkItem(const State& state, const OptionValue& value, std::u16string_view disabledMessage) {
        const auto& items = state.connection.policy.items;
        const auto found = std::ranges::find(items, value, &OptionItem::value);
        if (found == items.end()) return {Status::invalidValue, u"Unknown option"};
        if (!found->enabled) return {Status::disabled, std::u16string(disabledMessage)};
        return {};
    }
    static PopupParts popupParts(const State& state) {
        return {state.scroll.offset, state.reveal, state.candidate, state.connection.policy.items.size()};
    }
    static std::optional<PopupParts> popup(const ComponentRead& c) {
        std::optional<PopupParts> parts;
        inspect(c, "Dropdown: popup snapshot", [&](const State& state) -> Result {
            parts = popupParts(state);
            return {};
        });
        return parts;
    }
    static void clearPopupCandidate(ComponentWrite& c) {
        c.clearPopupInstanceCandidate([](ComponentWrite::Instance& instance) {
            instance.state<State>()->candidate.reset();
        });
    }
    static bool settlePopup(ComponentWrite& c, const PopupParts& expected, int offset, ScrollRegion* region) {
        bool settled = false;
        c.updateInstance("Dropdown: settle popup layout", [&](ComponentWrite::Instance& instance) -> Result {
            auto& state = *instance.state<State>();
            if (state.scroll.offset != expected.offset || state.reveal != expected.reveal ||
                state.candidate != expected.candidate || state.connection.policy.items.size() != expected.items) return {};
            state.scroll.offset = offset;
            state.reveal = false;
            // The retained frame uses the instance's stable scroll address and its original handle.
            if (region) region->state = &state.scroll;
            settled = true;
            return {};
        });
        return settled;
    }
    static bool ownsPopupScroll(const ComponentRead& c, const ScrollRegion& region) {
        bool owns = false;
        inspect(c, "Dropdown: match popup scroll", [&](const State& state) -> Result {
            owns = region.state == &state.scroll;
            return {};
        });
        return owns;
    }
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer; each
    // declaration borrows its value, items or handle until it has run.
    static auto select(const OptionValue& value) {
        return Operation{"DropdownHandle::select",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto r = c.availableOption(value); !r) return r;
                const bool groupWrite = c.hasGroupWriteTiming();
                const auto check = inspect(c, "DropdownHandle::select", [&](const State& state) -> Result {
                    if (auto available = checkItem(state, value, u"Option is disabled"); !available) return available;
                    if (!state.connection.writable(groupWrite)) return {Status::notSupported, u"Connect an explicit write timing before editing"};
                    return {};
                });
                if (check.status == Status::invalidValue || check.status == Status::notSupported) return usage(check.message);
                if (!check) return check;
                if (c.dispatching()) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&value](ComponentWrite& c) -> Result {
                bool same = false;
                if (auto access = c.inspectInstance("DropdownHandle::select", [&](const ComponentRead::Instance& instance, bool) -> Result {
                        same = instance.state<State>()->connection.value == value;
                        return {};
                    }); !access) return access;
                if (same) return {};
                (void)c.setError(u"");  // choosing an item clears the error even when no write answers
                return DropdownConnection::edit(c, value);
            }};
    }
    static auto open() {
        return Operation{"DropdownHandle::open",
            [](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                const bool groupWrite = c.hasGroupWriteTiming();
                bool writable = false;
                if (auto access = inspect(c, "DropdownHandle::open", [&](const State& state) -> Result {
                        writable = state.connection.writable(groupWrite);
                        return {};
                    }); !access) return access;
                if (!writable) return usage(u"Connect an explicit write timing before editing");
                return {};
            },
            [](ComponentWrite& c) -> Result {
                if (auto r = c.focus(); !r) return r;
                if (auto r = c.openPopup(); !r) return r;
                const auto result = c.updateInstance("DropdownHandle::open", [](ComponentWrite::Instance& instance) -> Result {
                    auto& state = *instance.state<State>();
                    const auto& value = state.connection.value;
                    const auto& items = state.connection.policy.items;
                    auto current = std::find_if(items.begin(), items.end(), [&](const auto& o) { return o.enabled && value && o.value == *value; });
                    if (current == items.end()) current = std::find_if(items.begin(), items.end(), [](const auto& o) { return o.enabled; });
                    state.reveal = true;
                    state.scroll.offset = 0;
                    state.candidate = current == items.end() ? std::nullopt : std::optional<OptionValue>(current->value);
                    return {};
                });
                if (result) c.invalidate();
                return result;
            }};
    }
    static auto cancel() {
        return Operation{"DropdownHandle::cancel",
            [](const ComponentRead& c, const UsageError&) -> Result { return c.available(); },
            [](ComponentWrite& c) -> Result {
                c.closePopup();
                return {};
            }};
    }
    static auto focus() {
        return Operation{"DropdownHandle::focus",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return c.focusable();
            },
            [](ComponentWrite& c) { return c.focus(); }};
    }
    // The candidate row of the open popup.
    static auto focusItem(const OptionValue& value) {
        return Operation{"DropdownHandle::focus",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto r = c.availableOption(value); !r) return r;
                const auto check = inspect(c, "DropdownHandle::focus", [&](const State& state) -> Result {
                    return checkItem(state, value, {});
                });
                if (check.status == Status::invalidValue) return usage(check.message);
                if (!check) return check;
                if (!c.popupOpen()) return usage(u"The dropdown is closed");
                return {};
            },
            [&value](ComponentWrite& c) -> Result {
                if (auto r = c.focus(); !r) return r;
                if (auto r = c.available(); !r) return r;
                if (!c.popupOpen() || !c.focused()) return {Status::busy, u"The dropdown is no longer active"};
                const auto result = c.updateInstance("DropdownHandle::focus", [&](ComponentWrite::Instance& instance) -> Result {
                    auto& state = *instance.state<State>();
                    if (auto available = checkItem(state, value, {}); !available) return available;
                    state.candidate = value;
                    state.reveal = true;
                    return {};
                });
                if (result) c.invalidate();
                return result;
            }};
    }
    static auto confirm() { return confirmOperation<DropdownHandle>("DropdownHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the dropdown has none.
    static std::optional<Result> perform(ComponentWrite& c, const NodeRef& ref, Verb verb) {
        if (ref.item) {
            const OptionValue item = *ref.item;  // a callback may change the caller's reference
            if (verb == Verb::select) return c.perform(select(item));
            if (verb == Verb::focus) return c.perform(focusItem(item));
            return std::nullopt;
        }
        if (verb == Verb::open) return c.perform(open());
        if (verb == Verb::cancel) return c.perform(cancel());
        if (verb == Verb::focus) return c.perform(focus());
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (verb == Verb::confirm && confirmed(c)) {
            return c.perform(confirm());
        }
        return std::nullopt;
    }
    // ---- The user's own input. A choice runs on the declaration both channels use, without usage diagnostics; opening
    // goes through the typed handle, so input on a dropdown with no write timing is reported to the application.
    static Result choose(ComponentWrite& c, const OptionValue& value) { return c.runAsInput(select(value)); }
    static Result openByInput(ComponentWrite& c) { return c.handle<DropdownHandle>().open(); }
    static Result keyDown(ComponentWrite& c, KeyPress key) {
        return c.scoped([&]() -> Result {
            if (key.key == Key::escape) { c.closePopup(); return {}; }
            if (key.key == Key::enter || key.key == Key::space) {
                if (key.repeat) return {};
                if (!c.popupOpen()) return openByInput(c);
                std::optional<OptionValue> candidate;
                if (auto access = inspect(c, "dropdown key selection", [&](const State& state) -> Result {
                        candidate = state.candidate;
                        return {};
                    }); !access) return access;
                c.closePopup();
                return candidate ? choose(c, *candidate) : Result{};
            }
            if (!c.popupOpen()) return {};
            int direction = key.key == Key::down || key.key == Key::right ? 1 : key.key == Key::up || key.key == Key::left ? -1 : 0;
            if (key.key == Key::home) direction = 1;
            if (key.key == Key::end) direction = -1;
            if (!direction) return {};
            const auto result = c.updateInstance("dropdown candidate navigation", [&](ComponentWrite::Instance& instance) -> Result {
                auto& state = *instance.state<State>();
                const auto& items = state.connection.policy.items;
                int n = static_cast<int>(items.size()), index = direction > 0 ? -1 : n;
                if (key.key != Key::home && key.key != Key::end)
                    for (int i = 0; i < n; ++i) if (state.candidate && items[i].value == *state.candidate) { index = i; break; }
                state.reveal = true;
                for (int i = index + direction; i >= 0 && i < n; i += direction)
                    if (items[i].enabled) { state.candidate = items[i].value; break; }
                return {};
            });
            if (result) c.invalidate();
            return result;
        });
    }
    // A press on a row of the open popup records that row's value; the release chooses it only over the same row.
    static void pointerDown(ComponentWrite& c, std::optional<std::size_t> option) {
        std::optional<OptionValue> value;
        if (c.popupOpen() && option) {
            if (!inspect(c, "dropdown pointer press", [&](const State& state) -> Result {
                    const auto& items = state.connection.policy.items;
                    if (*option < items.size()) value = items[*option].value;
                    return {};
                })) return;
        }
        c.armPointer(option, std::move(value));
    }
    static Result pointerUp(ComponentWrite& c, const PointerRelease& release) {
        if (release.pressedValue) {
            if (!c.popupOpen() || !release.option) return {};
            bool same = false;
            if (auto access = inspect(c, "dropdown pointer release", [&](const State& state) -> Result {
                    const auto& items = state.connection.policy.items;
                    same = *release.option < items.size() && items[*release.option].value == *release.pressedValue;
                    return {};
                }); !access) return access;
            if (!same) return {};
            const auto value = *release.pressedValue;
            c.closePopup();
            return choose(c, value);
        }
        if (release.pressedOption || release.option) return {};
        return openByInput(c);
    }
    // `items` is moved from when the operation applies.
    static auto setItems(std::vector<OptionItem>& items) {
        return Operation{"DropdownHandle::setItems",
            [&items](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (c.dispatching()) return {Status::busy, u"Operation is already executing"};
                if (!validOptionIds(items)) return usage(u"Items require distinct nonempty IDs");
                return {};
            },
            [&items](ComponentWrite& c) -> Result {
                if (auto access = c.updateInstance("DropdownHandle::setItems", [&](ComponentWrite::Instance& instance) -> Result {
                        auto& state = *instance.state<State>();
                        auto& field = state.connection;
                        field.policy.items = std::move(items);
                        field.value = field.policy.shown(field.value);
                        state.candidate = field.policy.shown(state.candidate);
                        return {};
                    }); !access) return access;
                c.invalidate();
                return c.notify();
            }};
    }
};

namespace {
using Module = TypeModule<DropdownHandle>;
using S = ComponentState;
class Dropdown final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::candidate, S::error, S::conflict}); }
    bool opensPopup() const override { return true; }
    std::optional<PopupParts> popup(const ComponentRead& c) const override { return Module::popup(c); }
    void clearPopupCandidate(ComponentWrite& c) const override { Module::clearPopupCandidate(c); }
    bool settlePopup(ComponentWrite& c, const PopupParts& expected, int offset, ScrollRegion* region) const override {
        return Module::settlePopup(c, expected, offset, region);
    }
    bool ownsPopupScroll(const ComponentRead& c, const ScrollRegion& region) const override {
        return Module::ownsPopupScroll(c, region);
    }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        const bool expanded = c.popupOpen();
        Module::inspect(c, "dropdown description", [&](const Module::State& state) -> Result {
            const auto& f = state.connection;
            s.sourceConflict = diverged(f.connected, f.origin, f.sourceValue, f.value);
            s.expanded = expanded;
            s.candidate = state.candidate;
            for (const auto& option : f.policy.items) {
                bool selected = f.value && *f.value == option.value;
                s.items.push_back({option.value, option.label, option.enabled, selected});
                if (selected) s.value = option.label;
            }
            return {};
        });
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const bool groupWrite = c.hasGroupWriteTiming();
        Module::inspect(c, "dropdown admissions", [&](const Module::State& state) -> Result {
            if (state.connection.writable(groupWrite)) out.push_back(Admission::select);
            return {};
        });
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
    bool confirmPending(const ComponentRead& c) const override {
        return Module::confirmed(c);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        auto write = c.write();
        return Module::perform(write, c.ref, c.verb);
    }
    std::string_view name() const override { return "dropdown"; }
    Role role() const override { return Role::dropdown; }
    std::optional<Role> itemRole() const override { return Role::dropdownOption; }
    bool requiresTypedCreation() const override { return true; }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<DropdownHandle>(); }
    void arrange(ComponentLayout& c) const override {
        const auto read = c.read();
        auto& p = c.placement; auto s = c.describe();
        // The box (and its ring) frames the name, the value row and any error text: all of it keeps a ring's thickness
        // from the edge, focused or not.
        const int ring = read.focusRingWidth(c.appearance, c.scale);
        int line = c.measure.lineHeight(p.textSize), row = std::max(read.appearanceCalls(c.appearance).buttonHeight(line, c.scale, read.settings().density), line + 2 * ring);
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
        const int radius = scaled(c.scale, c.read().appearanceCalls(c.appearance).radius());
        const auto shape = c.focusVisible ? c.focusRing(bounds, radius, palette.surface, c.semantics.invalid)
            : c.frame(bounds, radius, scaled(c.scale, c.presentation().inset), c.semantics.invalid ? palette.error : c.semantics.enabled ? palette.outline : palette.border, palette.surface,
                      c.semantics.invalid ? PaintRole::errorIndicator : PaintRole::content);
        if (c.hovered()) c.hover(shape.inner, shape.innerRadius);
        paintLines(c, c.placement.lines, c.placement.textSize, c.semantics.enabled ? palette.text : palette.muted);
        if (c.placement.lines.size() > 1) {
            const auto& line = c.placement.lines[1].bounds;
            // The marker's room is never less than a ring plus a glyph (at most one em wide), so it stays inside the ring.
            const int markerRoom = std::max(scaled(c.scale, c.presentation().dropdownMarkerSpace), c.read().focusRingWidth(c.appearance, c.scale) + c.placement.textSize);
            c.text(c.presentation().dropdownMarker, c.placement.textSize, bounds.x + std::max(0, bounds.w - markerRoom), line.y,
                   c.semantics.enabled ? palette.text : palette.muted);
        }
        paintLines(c, c.placement.descriptionLines, c.placement.textSize, palette.muted);
        paintErrors(c, c.placement.errorLines, c.placement.textSize, palette.error);
    }
    bool handlesKey(const ComponentRead& c, KeyPress key) const override {
        return plainKey(key) && (key.key == Key::enter || key.key == Key::space || (c.popupOpen() && (arrowKey(key.key) || key.key == Key::escape)));
    }
    Result keyDown(ComponentWrite& c, KeyPress key) const override { return Module::keyDown(c, key); }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t> option) const override { Module::pointerDown(c, option); }
    Result pointerUp(ComponentWrite& c, const PointerRelease& release) const override { return Module::pointerUp(c, release); }
};
}
const ComponentType& dropdownType() {
    static const Dropdown type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using DropdownModule = detail::TypeModule<DropdownHandle>;
Query<DropdownHandle> Ui::addDropdown(ComponentConfig config, std::vector<OptionItem> items) {
    return detail::add<DropdownHandle>(state_.get(), ComponentKind::dropdown, std::move(config), "Ui::addDropdown",
        [&items](detail::ComponentWrite& c) { if (!DropdownModule::installItems(c, items)) throw std::logic_error("Cannot initialize dropdown items"); },
        [&items](const detail::ComponentRead&) {
            return detail::validOptionIds(items) ? Result{} : Result{Status::invalidValue, u"items must have distinct nonempty IDs"};
        });
}
Result DropdownHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result DropdownHandle::open() const {
    return detail::execute(*this, DropdownModule::open());
}
Result DropdownHandle::cancel() const {
    return detail::execute(*this, DropdownModule::cancel());
}
Result DropdownHandle::focus() const {
    return detail::execute(*this, DropdownModule::focus());
}
Result DropdownHandle::focus(OptionValue value) const {
    return detail::execute(*this, DropdownModule::focusItem(value));
}
Result DropdownHandle::enable(bool enabled) const {
    return detail::execute(*this, detail::Operation{"DropdownHandle::enable",
        [](const detail::ComponentRead& c, const detail::UsageError&) { return c.configurationAccess(); },
        [enabled](detail::ComponentWrite& c) -> Result { c.enable(enabled); return {}; }});
}
Result DropdownHandle::setItems(std::vector<OptionItem> items) const {
    return detail::execute(*this, DropdownModule::setItems(items));
}
Result DropdownHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::execute(*this, detail::sourceOperation<DropdownHandle>(source));
}
Result DropdownHandle::connectImmediate(std::function<Result(const Change<DropdownHandle>&)> write) const {
    return detail::execute(*this, detail::fieldWriteOperation<DropdownHandle>(std::move(write), true));
}
Result DropdownHandle::connectConfirmed(std::function<Result(const Change<DropdownHandle>&)> write) const {
    return detail::execute(*this, detail::fieldWriteOperation<DropdownHandle>(std::move(write), false));
}
Result DropdownHandle::confirm() const {
    return detail::execute(*this, DropdownModule::confirm());
}
Result DropdownHandle::useLatest() const {
    return detail::execute(*this, detail::useLatestOperation<DropdownHandle>("DropdownHandle::useLatest"));
}
Result DropdownHandle::select(OptionValue value) const {
    return detail::execute(*this, DropdownModule::select(value));
}
Query<ComponentSnapshot> DropdownHandle::describe() const {
    return detail::describeOf(*this);
}
Query<std::optional<OptionValue>> DropdownHandle::draft() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<std::optional<OptionValue>> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        std::optional<OptionValue> value;
        auto access = DropdownModule::inspect(c, "DropdownHandle::draft", [&](const DropdownModule::State& state) -> Result {
            value = state.connection.value;
            return {};
        });
        if (!access) return {access.status, std::move(access.message), std::nullopt};
        return {Status::ok, {}, std::move(value)};
    });
}
}
#include "component_wall.hpp"
