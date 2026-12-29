// The list component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../appearance_calls.hpp"
#include "list_state.hpp"

namespace isoduo {
namespace detail {
template <> struct TypeModule<ListHandle> {
    // ---- State: the data connection, which only writes immediately and keeps no draft (its policy holds the items), and
    // the entry cursor.
    struct State final : FieldInstance<ListConnection> {
        std::optional<OptionValue> cursor;
    };
    static const ListConnection* connection(const ComponentRead& c) {
        const auto* state = c.state<State>();
        return state ? &state->connection : nullptr;
    }
    // The state of a component known to be a list; a missing one is an internal framework error.
    static const State& stateOf(const ComponentRead& c) {
        if (const auto* state = c.state<State>()) return *state;
        throw std::logic_error("Component has no field state");
    }
    static State& stateOf(ComponentWrite& c) {
        if (auto* state = c.state<State>()) return *state;
        throw std::logic_error("Component has no field state");
    }
    static auto item(const std::vector<OptionItem>& items, const OptionValue& value) {
        return std::find_if(items.begin(), items.end(), [&](const auto& row) { return row.value == value; });
    }
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer; each
    // declaration borrows its value, items or handle until it has run.
    // The only write connection of a list. A later one replaces it.
    static auto connectImmediate(std::function<Result(const Change<ListHandle>&)>& write) {
        return Operation{"ListHandle::connectImmediate",
            [&write](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                // An installed source is enough: it need not have delivered a value yet.
                if (!stateOf(c).connection.source || !write)
                    return usage(u"A connected source and a write callback are required");
                return {};
            },
            [&write](ComponentWrite& c) -> Result { stateOf(c).connection.immediate = std::move(write); return {}; }};
    }
    // `value` must not live in the list's own state: the write may change the items and the cursor.
    static auto select(const OptionValue& value, bool moveCandidate = true) {
        return Operation{"ListHandle::select",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.availableOption(value); !access) return access;
                const auto& field = stateOf(c).connection;
                const auto found = item(field.policy.items, value);
                const bool readOnly = c.component().readOnly;
                if (found == field.policy.items.end() && !readOnly) return usage(u"Invalid list item");
                if (found != field.policy.items.end() && !found->enabled) return {Status::disabled, u"List item is disabled"};
                if (readOnly) return {Status::readOnly, u"List is read only"};
                if (!field.source || !field.immediate) return usage(u"Connect an immediate write");
                if (c.dispatching() || field.submitting) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&value, moveCandidate](ComponentWrite& c) -> Result {
                auto& state = stateOf(c);
                auto& field = state.connection;
                const auto list = c.handle<ListHandle>();
                auto origin = field.source.read(c, "ListHandle::select: read");
                if (!origin.value) return {Status::failed, {}};
                if (auto access = c.configurationAccess(true); !access) return access;  // read may have removed the list
                if (!origin.current) return {Status::busy, u"The list read connection changed"};
                if (*origin.value == value) {
                    if (moveCandidate) state.cursor = value;
                    c.invalidate();
                    return {};
                }
                Change<ListHandle> change{list, value, std::move(*origin.value)};
                const auto installation = field.source.installation();
                const auto result = field.writeThrough(c, "ListHandle::select: write", change);
                if (result) {
                    if (field.source.installation() == installation) {
                        if (moveCandidate) state.cursor = value;
                        c.invalidate();
                    }
                    if (auto notified = c.notify(); !notified) return notified;
                }
                return result;
            }};
    }
    // A selection by key, pointer, menu row or semantic request: it reports no usage diagnostic. `value` is copied: the
    // write may change the items and the cursor it came from.
    static Result selectByUser(ComponentWrite& c, OptionValue value) {
        return c.perform(select(value));
    }
    static auto focus() {
        return Operation{"ListHandle::focus",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return c.focusable();
            },
            [](ComponentWrite& c) { return c.focus(); }};
    }
    // Focus on one item: the list takes the focus and its entry cursor goes there.
    static auto focusItem(const OptionValue& value) {
        return Operation{"ListHandle::focus",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(true); !access) return access;
                const auto& items = stateOf(c).connection.policy.items;
                const auto found = item(items, value);
                if (found == items.end()) return usage(u"Unknown item");
                if (auto access = c.availableOption(value); !access) return access;
                if (!found->enabled) return {Status::disabled, {}};
                return {};
            },
            [&value](ComponentWrite& c) -> Result {
                auto& state = stateOf(c);
                if (auto result = c.focus(); !result) return result;
                if (auto access = c.configurationAccess(true); !access) return access;  // focus runs application code
                state.cursor = value;
                c.requestReveal();
                c.invalidate();
                return {};
            }};
    }
    // Replaces the items. A selection that is no longer offered is cleared through the write; the cursor moves to the
    // nearest item that stays.
    static auto setItems(std::vector<OptionItem>& items) {
        const auto exists = [&items](const OptionValue& value) {
            return std::any_of(items.begin(), items.end(), [&](const auto& row) { return row.enabled && row.value == value; });
        };
        return Operation{"ListHandle::setItems",
            [&items, exists](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (!validOptionIds(items)) return usage(u"Items require distinct nonempty IDs");
                const auto& field = stateOf(c).connection;
                if (c.dispatching() || field.submitting) return {Status::busy, u"Operation is already executing"};
                if (!field.immediate && field.sourceValue && !exists(*field.sourceValue))
                    return usage(u"Cannot clear selection without a write connection");
                return {};
            },
            [&items, exists](ComponentWrite& c) -> Result {
                auto& state = stateOf(c);
                auto& field = state.connection;
                const auto list = c.handle<ListHandle>();
                const auto alive = c.lifetime();
                std::optional<OptionValue> selected;
                if (field.immediate && field.source) {
                    // A write still reports the live selection immediately before it runs.
                    auto latest = field.source.read(c, "ListHandle::setItems: read");
                    if (!latest.value) return {Status::failed, {}};
                    if (alive.expired()) return {Status::notFound, std::u16string(componentGone)};
                    if (auto access = c.configurationAccess(); !access) return access;
                    if (!latest.current) return {Status::busy, u"The list read connection changed"};
                    selected = std::move(*latest.value);
                }
                if (selected && !exists(*selected)) {
                    Change<ListHandle> change{list, std::nullopt, selected};
                    if (auto result = field.writeThrough(c, "ListHandle::setItems: write", change); !result) return result;
                    if (auto access = c.configurationAccess(); !access) return access;  // the items are still to be replaced
                }
                if (state.cursor && !exists(*state.cursor)) {
                    auto old = item(field.policy.items, *state.cursor);
                    std::optional<OptionValue> replacement;
                    if (old != field.policy.items.end()) {
                        for (auto it = old + 1; it != field.policy.items.end(); ++it) if (exists(it->value)) { replacement = it->value; break; }
                        if (!replacement) for (auto it = old; it != field.policy.items.begin();) { --it; if (exists(it->value)) { replacement = it->value; break; } }
                    }
                    state.cursor = replacement;
                }
                field.policy.items = std::move(items);
                c.invalidate();
                return {};
            }};
    }
    // The entry cursor starts on the selected item, else on the first enabled one, each time the list takes the focus.
    static Result focusArrived(ComponentWrite& c) {
        auto& state = stateOf(c);  // taken before the read: the read is application code
        auto& field = state.connection;
        std::optional<OptionValue> selected;
        if (field.source) {
            auto read = field.source.read(c, "moveFocus: read list selection");
            if (!read.value) return {Status::failed, {}};
            if (read.current) selected = std::move(*read.value);
            // A nested connection's refresh has already read its selection.
            else if (field.connected) selected = field.sourceValue;
        }
        auto valid = [&](const auto& row) { return row.enabled && selected && row.value == *selected; };
        auto& items = field.policy.items;
        auto target = std::find_if(items.begin(), items.end(), valid);
        if (target == items.end()) target = std::find_if(items.begin(), items.end(), [](const auto& row) { return row.enabled; });
        state.cursor = target == items.end() ? std::optional<OptionValue>{} : std::optional<OptionValue>{target->value};
        return {};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the list has none. select is a verb of
    // an item, focus a verb of an item and of the list.
    static std::optional<Result> perform(ComponentWrite& c, const std::optional<OptionValue>& target, Verb verb) {
        const std::optional<OptionValue> row = target;  // a callback may change the caller's reference
        if (verb == Verb::focus) {
            if (row) return c.perform(focusItem(*row));
            return c.perform(focus());
        }
        if (!row || verb != Verb::select) return std::nullopt;
        // A semantic selection does not move the entry cursor.
        return c.scoped([&] { return c.perform(select(*row, false)); });
    }
    // A row chosen from the context menu is selected and becomes the entry cursor.
    static void menuRowChosen(ComponentWrite& c, const OptionValue& value) {
        auto& state = stateOf(c);
        (void)selectByUser(c, value);
        state.cursor = value;
    }
};

namespace {
using Module = TypeModule<ListHandle>;
using S = ComponentState;
class List final : public ComponentType {
    static std::u16string rowText(const OptionSnapshot& item, const ComponentPresentation& presentation) {
        auto text = (item.selected ? presentation.selectedMarker : presentation.unselectedMarker) + item.label;
        if (!item.enabled) text += presentation.disabledSuffix;
        return text;
    }
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::candidate}); }
    bool hasRowCursor() const override { return true; }
    Result focusArrived(ComponentWrite& c) const override { return Module::focusArrived(c); }
    // A list row's own anchor for a keyboard-opened menu.
    std::optional<Rect> keyboardAnchor(const ComponentRead& c, const Placement& target, const std::optional<OptionValue>& item, int rowInset) const override {
        if (!item) return std::nullopt;
        auto semantic = c.describe();
        if (semantic) for (std::size_t i = 0; i < semantic->items.size() && i < target.options.size(); ++i)
            if (semantic->items[i].value == *item) {
                const auto& row = target.options[i];
                return Rect{row.x + rowInset, row.y, 0, row.h};
            }
        return std::nullopt;
    }
    // A menu is opened for a row; from the keyboard that is the current one.
    std::optional<OptionValue> menuCursor(const ComponentRead& c) const override { return Module::stateOf(c).cursor; }
    Result checkMenuItem(const ComponentRead& c, const OptionValue& item) const override {
        const auto& items = Module::stateOf(c).connection.policy.items;
        const auto row = Module::item(items, item);
        if (row == items.end()) return {Status::notFound, u"Item not found"};
        if (!row->enabled) return {Status::disabled, u"Item is disabled"};
        return {};
    }
    void menuRowChosen(ComponentWrite& c, const OptionValue& item) const override { Module::menuRowChosen(c, item); }
    std::optional<Query<OptionValue>> menuRow(const ComponentRead& c, std::size_t option) const override {
        const auto& items = Module::stateOf(c).connection.policy.items;
        if (option >= items.size()) return std::nullopt;
        if (!items[option].enabled) return Query<OptionValue>{Status::disabled, u"Item is disabled", std::nullopt};
        return Query<OptionValue>{Status::ok, {}, items[option].value};
    }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        const auto* field = Module::connection(c);
        if (!field) return;
        std::optional<OptionValue> value;
        if (field->source) {
            auto read = field->source.read(c, "List::describe: read").value;
            if (!read) return;
            value = std::move(*read);
            field = Module::connection(c);  // the read may have removed the list
            if (!field) return;
        }
        s.candidate = Module::stateOf(c).cursor;
        for (const auto& item : field->policy.items) {
            bool selected = value && *value == item.value;
            s.items.push_back({item.value, item.label, item.enabled, selected});
            if (selected) s.value = item.label;
        }
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const auto* field = Module::connection(c);
        if (!field) return;
        if (!c.component().readOnly && field->source && field->immediate &&
            std::any_of(field->policy.items.begin(), field->policy.items.end(), [](const auto& item) { return item.enabled; }))
            out.push_back(Admission::select);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { ComponentType::verbs(c, out); return; }
        if (c.admits(Admission::select)) out.push_back(Verb::select);
        if (c.admits(Admission::focus)) out.push_back(Verb::focus);
        if ((c.read().hasMenu() && !c.read().rendererFailed())) out.push_back(Verb::contextMenu);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        auto write = c.write();
        return Module::perform(write, c.ref.item, c.verb);
    }
    std::string_view name() const override { return "list"; }
    Role role() const override { return Role::list; }
    std::optional<Role> itemRole() const override { return Role::listItem; }
    bool requiresTypedCreation() const override { return true; }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<ListHandle>(); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement; auto s = *c.read().describe();
        // A row is tall enough for its ring, and its text starts a ring's thickness from the edge, focused or not.
        const int ring = c.read().focusRingWidth(c.appearance, c.scale), textX = std::max(scaled(c.scale, c.presentation().gap), ring);
        int line = c.measure.lineHeight(p.textSize), row = std::max(line + scaled(c.scale, c.presentation().rowPadding), line + 2 * ring);
        p.labelLines = block(c.measure, s.name + (s.enabled ? u"" : c.presentation().disabledSuffix), p.textSize, c.width);
        int y = heightOf(p.labelLines);
        if (y) y += scaled(c.scale, c.presentation().gapSmall);
        if (s.items.empty()) {
            p.lines.push_back({{textX, y, c.width, line}, c.presentation().noItems});
            y += row;
        }
        for (const auto& item : s.items) {
            p.options.push_back({0, y, c.width, row});
            p.lines.push_back({{textX, y + (row - line) / 2, roomAfter(c.width, scaled(c.scale, c.presentation().bodySpacing), textX, scaled(c.scale, c.presentation().gap)), line}, rowText(item, c.presentation())});
            y += row;
        }
        p.bounds = {0, 0, c.width, y};
    }
    void paint(ComponentPaint& c) const override {
        auto palette = c.palette(); const auto& p = c.placement;
        paintLines(c, p.labelLines, p.textSize, c.semantics.enabled ? palette.text : palette.muted);
        if (p.options.empty()) paintLines(c, p.lines, p.textSize, palette.muted);
        // The desktop can keep this geometry after the live collection changes.
        const auto rows = std::min(p.options.size(), c.semantics.items.size());
        const auto presentation = c.presentation();
        for (std::size_t i = 0; i < rows; ++i) {
            const auto& item = c.semantics.items[i]; const auto& row = p.options[i];
            // Avoid shaping and submitting text for rows entirely outside the viewport.
            const auto visible = intersect(row, p.clip);
            if (visible.w <= 0 || visible.h <= 0) continue;
            // The ring frames the candidate row; the selected row keeps its selection color inside it.
            Rect shown = row; int shownRadius = 0;
            if (c.focusVisible && c.semantics.candidate == item.value) {
                const auto shape = c.focusRing(row, scaled(c.scale, c.read().appearanceCalls(c.appearance).radius()), c.backdrop(), c.semantics.invalid);
                shown = shape.inner; shownRadius = shape.innerRadius;
            }
            if (item.selected) marked(c, PaintRole::selection, [&] { if (shownRadius > 0) c.rounded(shown, shownRadius, palette.selection); else c.fill(shown, palette.selection); });
            if (c.hovered(item.value)) c.hover(shown, shownRadius);
            const auto bounds = p.lines[i].bounds;
            c.text(rowText(item, presentation), p.textSize, bounds.x, bounds.y,
                   item.enabled && c.semantics.enabled ? palette.text : palette.muted);
        }
    }
    bool handlesKey(const ComponentRead&, KeyPress key) const override { return plainKey(key) && (key.key == Key::space || arrowKey(key.key)); }
    Result keyDown(ComponentWrite& c, KeyPress key) const override {
        return c.scoped([&]() -> Result {
            const auto& state = Module::stateOf(c);
            const auto& field = state.connection;
            if (key.key == Key::space) return state.cursor ? Module::selectByUser(c, *state.cursor) : Result{};
            if (!arrowKey(key.key)) return {};
            const auto& items = field.policy.items;
            int n = static_cast<int>(items.size());
            int current = -1;
            for (int i = 0; i < n; ++i) if (state.cursor && items[i].value == *state.cursor) { current = i; break; }
            int step = key.key == Key::up || key.key == Key::left || key.key == Key::end ? -1 : 1;
            int start = key.key == Key::home ? 0 : key.key == Key::end ? n - 1 : current < 0 ? (step > 0 ? 0 : n - 1) : current + step;
            for (int i = start; i >= 0 && i < n; i += step) if (items[i].enabled) return Module::selectByUser(c, items[i].value);
            return {};
        });
    }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t> option) const override {
        const auto& items = Module::stateOf(c).connection.policy.items;
        c.armPointer(option, option && *option < items.size() ? std::optional<OptionValue>(items[*option].value) : std::nullopt);
    }
    Result pointerUp(ComponentWrite& c, const PointerRelease& release) const override {
        const auto& items = Module::stateOf(c).connection.policy.items;
        if (!release.pressedValue || !release.option || *release.option >= items.size() || items[*release.option].value != *release.pressedValue) return {};
        return Module::selectByUser(c, *release.pressedValue);
    }
};
}
const ComponentType& listType() {
    static const List type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using ListModule = detail::TypeModule<ListHandle>;
Query<ListHandle> Ui::addList(ComponentConfig config, std::vector<OptionItem> items) {
    return detail::add<ListHandle>(state_.get(), ComponentKind::list, std::move(config), "Ui::addList",
        [&items](detail::ComponentWrite& c) { ListModule::stateOf(c).connection.policy.items = std::move(items); },
        [&items](const detail::ComponentRead&) {
            return detail::validOptionIds(items) ? Result{} : Result{Status::invalidValue, u"items must have distinct nonempty IDs"};
        });
}
Result ListHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result ListHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::execute(*this, detail::sourceOperation<ListHandle>(source));
}
Result ListHandle::connectImmediate(std::function<Result(const Change<ListHandle>&)> write) const {
    return detail::execute(*this, ListModule::connectImmediate(write));
}
Result ListHandle::select(OptionValue value) const {
    return detail::execute(*this, ListModule::select(value));
}
Result ListHandle::focus(OptionValue value) const {
    // focus(item) on a dead handle answers without text.
    return detail::execute(*this, ListModule::focusItem(value), detail::goneWithoutText);
}
Result ListHandle::setItems(std::vector<OptionItem> items) const {
    return detail::execute(*this, ListModule::setItems(items));
}
Result ListHandle::focus() const {
    return detail::execute(*this, ListModule::focus());
}
Result ListHandle::enable(bool enabled) const {
    return detail::execute(*this, detail::Operation{"ListHandle::enable",
        [](const detail::ComponentRead& c, const detail::UsageError&) { return c.configurationAccess(); },
        [enabled](detail::ComponentWrite& c) -> Result { c.enable(enabled); return {}; }});
}
Query<ComponentSnapshot> ListHandle::describe() const {
    return detail::describeOf(*this);
}
}
#include "component_wall.hpp"
