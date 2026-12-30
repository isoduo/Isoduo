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
    using Reader = ReadConnection<std::optional<OptionValue>>::Reader;

    template<class Local>
    static Result inspect(const ComponentRead& c, std::string_view site, Local&& local) {
        return c.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool readOnly) -> Result {
            const auto* state = instance.state<State>();
            if (!state) throw std::logic_error("Component has no list state");
            return local(*state, readOnly);
        });
    }
    template<class Local>
    static Result update(ComponentWrite& c, std::string_view site, Local&& local) {
        return c.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
            auto* state = instance.state<State>();
            if (!state) throw std::logic_error("Component has no list state");
            return local(*state);
        });
    }
    static Reader reader(const ComponentRead& c, std::string_view site) {
        Reader reader;
        inspect(c, site, [&](const State& state, bool) -> Result {
            reader = state.connection.source.hold();
            return {};
        });
        return reader;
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
                bool connected = false;
                if (auto access = inspect(c, "ListHandle::connectImmediate", [&](const State& state, bool) -> Result {
                        connected = bool(state.connection.source);
                        return {};
                    }); !access) return access;
                if (!connected || !write) return usage(u"A connected source and a write callback are required");
                return {};
            },
            [&write](ComponentWrite& c) -> Result {
                // Release the displaced callable outside the borrow.
                std::shared_ptr<std::function<Result(const Change<ListHandle>&)>> displaced;
                return update(c, "ListHandle::connectImmediate", [&](State& state) -> Result {
                    displaced = state.connection.immediate.hold();
                    state.connection.immediate = std::move(write);
                    return {};
                });
            }};
    }
    static Result checkSelection(const ComponentRead& c, const OptionValue& value) {
        return inspect(c, "ListHandle::select: check", [&](const State& state, bool readOnly) -> Result {
            const auto& field = state.connection;
            const auto found = item(field.policy.items, value);
            if (found == field.policy.items.end() && !readOnly) return {Status::invalidValue, u"Invalid list item"};
            if (found != field.policy.items.end() && !found->enabled) return {Status::disabled, u"List item is disabled"};
            if (readOnly) return {Status::readOnly, u"List is read only"};
            if (!field.source || !field.immediate) return {Status::invalidValue, u"Connect an immediate write"};
            if (c.dispatching() || field.submitting) return {Status::busy, u"Operation is already executing"};
            return {};
        });
    }
    // Takes an owned selection target. A write may change the items and the cursor.
    static auto select(const OptionValue& value, bool moveCandidate = true) {
        return Operation{"ListHandle::select",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.availableOption(value); !access) return access;
                auto result = checkSelection(c, value);
                if (result.status == Status::invalidValue) return usage(std::move(result.message));
                return result;
            },
            [&value, moveCandidate](ComponentWrite& c) -> Result {
                auto origin = reader(c, "ListHandle::select").read(c, "ListHandle::select: read");
                if (!origin.value) return {Status::failed, {}};
                if (auto access = c.configurationAccess(true); !access) return access;
                if (!origin.current) return {Status::busy, u"The list read connection changed"};
                // availableOption may describe the list on a modal block. Revalidation uses the local row instead.
                if (auto access = c.available(); !access) return access;
                if (auto access = checkSelection(c, value); !access) return access;
                if (*origin.value == value) {
                    if (moveCandidate) {
                        if (auto access = update(c, "ListHandle::select: candidate", [&](State& state) -> Result {
                                state.cursor = value;
                                return {};
                            }); !access) return access;
                    }
                    c.invalidate();
                    return {};
                }
                std::shared_ptr<const void> installation;
                if (auto access = inspect(c, "ListHandle::select: installation", [&](const State& state, bool) -> Result {
                        installation = state.connection.source.installation();
                        return {};
                    }); !access) return access;
                const Change<ListHandle> change{c.handle<ListHandle>(), value, std::move(*origin.value)};
                const auto result = ListConnection::writeThrough(c, "ListHandle::select: write", change);
                if (!result) return result;
                if (c.available() && checkSelection(c, value)) {
                    bool repaint = false;
                    update(c, "ListHandle::select: complete", [&](State& state) -> Result {
                        if (state.connection.source.installation() == installation) {
                            if (moveCandidate) state.cursor = value;
                            repaint = true;
                        }
                        return {};
                    });
                    if (repaint) c.invalidate();
                }
                if (auto notified = c.notify(); !notified) return notified;
                return result;
            }};
    }
    // Runs the declared selection through the component's action channel. Copy the value because application callbacks
    // may replace the items or move the candidate.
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
    static Result checkFocusItem(const ComponentRead& c, const OptionValue& value) {
        return inspect(c, "ListHandle::focus: row", [&](const State& state, bool) -> Result {
            const auto& items = state.connection.policy.items;
            const auto found = item(items, value);
            if (found == items.end()) return {Status::invalidValue, u"Unknown item"};
            return found->enabled ? Result{} : Result{Status::disabled, {}};
        });
    }
    // Focus on one item: the list takes the focus and its entry cursor goes there.
    static auto focusItem(const OptionValue& value) {
        return Operation{"ListHandle::focus",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(true); !access) return access;
                const auto row = checkFocusItem(c, value);
                if (row.status == Status::invalidValue) return usage(row.message);
                if (auto access = c.availableOption(value); !access) return access;
                return row;
            },
            [&value](ComponentWrite& c) -> Result {
                if (auto result = c.focus(); !result) return result;
                if (auto access = c.available(); !access) return access;
                if (auto row = checkFocusItem(c, value); !row) return row;
                if (auto access = update(c, "ListHandle::focus: candidate", [&](State& state) -> Result {
                        state.cursor = value;
                        return {};
                    }); !access) return access;
                c.requestReveal();
                if (c.available()) c.invalidate();
                return {};
            }};
    }
    // Replaces the items. Clear a selection that is no longer offered and recover the candidate in the old order.
    static auto setItems(std::vector<OptionItem>& items) {
        const auto exists = [&items](const OptionValue& value) {
            return std::any_of(items.begin(), items.end(), [&](const auto& row) { return row.enabled && row.value == value; });
        };
        return Operation{"ListHandle::setItems",
            [&items, exists](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (!validOptionIds(items)) return usage(u"Items require distinct nonempty IDs");
                auto result = inspect(c, "ListHandle::setItems: check", [&](const State& state, bool) -> Result {
                    const auto& field = state.connection;
                    if (c.dispatching() || field.submitting) return {Status::busy, u"Operation is already executing"};
                    if (!field.immediate && field.sourceValue && !exists(*field.sourceValue))
                        return {Status::invalidValue, u"Cannot clear selection without a write connection"};
                    return {};
                });
                if (result.status == Status::invalidValue) return usage(std::move(result.message));
                return result;
            },
            [&items, exists](ComponentWrite& c) -> Result {
                Reader read;
                if (auto access = inspect(c, "ListHandle::setItems", [&](const State& state, bool) -> Result {
                        if (state.connection.immediate) read = state.connection.source.hold();
                        return {};
                    }); !access) return access;
                if (read) {
                    auto latest = std::exchange(read, {}).read(c, "ListHandle::setItems: read");
                    if (!latest.value) return {Status::failed, {}};
                    if (auto access = c.configurationAccess(); !access) return access;
                    if (!latest.current) return {Status::busy, u"The list read connection changed"};
                    if (*latest.value && !exists(**latest.value)) {
                        const Change<ListHandle> change{c.handle<ListHandle>(), std::nullopt, std::move(*latest.value)};
                        if (auto result = ListConnection::writeThrough(c, "ListHandle::setItems: write", change); !result) return result;
                        if (auto access = c.configurationAccess(); !access) {
                            // The clear completed even if the original list can no longer accept its new items.
                            if (access.status == Status::notFound) (void)c.notify();
                            return access;
                        }
                    }
                }
                if (auto access = update(c, "ListHandle::setItems: replace", [&](State& state) -> Result {
                        auto& oldItems = state.connection.policy.items;
                        if (state.cursor && !exists(*state.cursor)) {
                            auto old = item(oldItems, *state.cursor);
                            std::optional<OptionValue> replacement;
                            if (old != oldItems.end()) {
                                for (auto it = old + 1; it != oldItems.end(); ++it)
                                    if (exists(it->value)) { replacement = it->value; break; }
                                if (!replacement) for (auto it = old; it != oldItems.begin();) {
                                    --it;
                                    if (exists(it->value)) { replacement = it->value; break; }
                                }
                            }
                            state.cursor = std::move(replacement);
                        }
                        oldItems = std::move(items);
                        return {};
                    }); !access) return access;
                c.invalidate();
                return {};
            }};
    }
    // Focus uses the replacement source's already-refreshed value if the running reader was displaced.
    static Result focusArrived(ComponentWrite& c) {
        auto read = reader(c, "moveFocus: list");
        const bool connected = bool(read);
        auto selection = std::exchange(read, {}).read(c, "moveFocus: read list selection");
        if (connected && !selection.value) return {Status::failed, {}};
        if (!c.available() || !c.focused()) return {};
        return update(c, "moveFocus: list candidate", [&](State& state) -> Result {
            const auto& field = state.connection;
            std::optional<OptionValue> selected;
            if (selection.current) selected = std::move(*selection.value);
            else if (connected && field.connected) selected = field.sourceValue;
            const auto& items = field.policy.items;
            auto target = std::find_if(items.begin(), items.end(), [&](const auto& row) {
                return row.enabled && selected && row.value == *selected;
            });
            if (target == items.end()) target = std::find_if(items.begin(), items.end(), [](const auto& row) { return row.enabled; });
            state.cursor = target == items.end() ? std::optional<OptionValue>{} : std::optional<OptionValue>{target->value};
            return {};
        });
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
        // A menu can still target an enabled row when the model declines selection or has no writer.
        const auto source = reader(c, "List::menuRowChosen");
        const auto result = selectByUser(c, value);
        if (result || !c.available() || !checkFocusItem(c, value)) return;
        update(c, "List::menuRowChosen: candidate", [&](State& state) -> Result {
            if (source.matches(state.connection.source)) state.cursor = value;
            return {};
        });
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
    std::optional<OptionValue> menuCursor(const ComponentRead& c) const override {
        std::optional<OptionValue> cursor;
        Module::inspect(c, "List::menuCursor", [&](const Module::State& state, bool) -> Result {
            cursor = state.cursor;
            return {};
        });
        return cursor;
    }
    Result checkMenuItem(const ComponentRead& c, const OptionValue& item) const override {
        auto result = Module::checkFocusItem(c, item);
        if (result.status == Status::invalidValue) return {Status::notFound, u"Item not found"};
        if (result.status == Status::disabled) return {Status::disabled, u"Item is disabled"};
        return result;
    }
    void menuRowChosen(ComponentWrite& c, const OptionValue& item) const override { Module::menuRowChosen(c, item); }
    std::optional<Query<OptionValue>> menuRow(const ComponentRead& c, std::size_t option) const override {
        std::optional<Query<OptionValue>> row;
        Module::inspect(c, "List::menuRow", [&](const Module::State& state, bool) -> Result {
            const auto& items = state.connection.policy.items;
            if (option < items.size()) {
                if (items[option].enabled) row = Query<OptionValue>{Status::ok, {}, items[option].value};
                else row = Query<OptionValue>{Status::disabled, u"Item is disabled", std::nullopt};
            }
            return {};
        });
        return row;
    }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        auto read = Module::reader(c, "List::describe");
        const bool connected = bool(read);
        auto selection = std::exchange(read, {}).read(c, "List::describe: read");
        if (connected && !selection.value) return;
        // A display query can show its running reader's answer even if the source has been replaced.
        Module::inspect(c, "List::describe: items", [&](const Module::State& state, bool) -> Result {
            s.candidate = state.cursor;
            for (const auto& item : state.connection.policy.items) {
                const bool selected = selection.value && *selection.value == item.value;
                s.items.push_back({item.value, item.label, item.enabled, selected});
                if (selected) s.value = item.label;
            }
            return {};
        });
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        Module::inspect(c, "List::describeAdmissions", [&](const Module::State& state, bool readOnly) -> Result {
            const auto& field = state.connection;
            if (!readOnly && field.source && field.immediate &&
                std::any_of(field.policy.items.begin(), field.policy.items.end(), [](const auto& item) { return item.enabled; }))
                out.push_back(Admission::select);
            return {};
        });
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
            std::optional<OptionValue> selection;
            if (auto access = Module::inspect(c, "List::keyDown", [&](const Module::State& state, bool) -> Result {
                    if (key.key == Key::space) {
                        selection = state.cursor;
                        return {};
                    }
                    if (!arrowKey(key.key)) return {};
                    const auto& items = state.connection.policy.items;
                    const int count = static_cast<int>(items.size());
                    int current = -1;
                    for (int i = 0; i < count; ++i)
                        if (state.cursor && items[i].value == *state.cursor) { current = i; break; }
                    const int step = key.key == Key::up || key.key == Key::left || key.key == Key::end ? -1 : 1;
                    const int start = key.key == Key::home ? 0 : key.key == Key::end ? count - 1 :
                                      current < 0 ? (step > 0 ? 0 : count - 1) : current + step;
                    for (int i = start; i >= 0 && i < count; i += step)
                        if (items[i].enabled) { selection = items[i].value; break; }
                    return {};
                }); !access) return access;
            return selection ? Module::selectByUser(c, std::move(*selection)) : Result{};
        });
    }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t> option) const override {
        std::optional<OptionValue> value;
        const auto access = Module::inspect(c, "List::pointerDown", [&](const Module::State& state, bool) -> Result {
            const auto& items = state.connection.policy.items;
            if (option && *option < items.size()) value = items[*option].value;
            return {};
        });
        if (access) c.armPointer(option, std::move(value));
    }
    Result pointerUp(ComponentWrite& c, const PointerRelease& release) const override {
        if (!release.pressedValue || !release.option) return {};
        bool sameRow = false;
        if (auto access = Module::inspect(c, "List::pointerUp", [&](const Module::State& state, bool) -> Result {
                const auto& items = state.connection.policy.items;
                sameRow = *release.option < items.size() && items[*release.option].value == *release.pressedValue;
                return {};
            }); !access) return access;
        return sameRow ? Module::selectByUser(c, *release.pressedValue) : Result{};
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
        [&items](detail::ComponentWrite& c) {
            ListModule::update(c, "Ui::addList", [&](ListModule::State& state) -> Result {
                state.connection.policy.items = std::move(items);
                return {};
            });
        },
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
