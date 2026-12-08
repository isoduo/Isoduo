// The list component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../appearance_calls.hpp"
#include "../field_connection.hpp"

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<ListHandle> {
    // ---- State: the data connection, which only writes immediately and keeps no draft, with the items and the entry cursor.
    using State = FieldInstance<ListField>;
    static const ListField* connection(const UiState& ui, std::string_view id) {
        const auto* state = ui.instanceState<State>(id);
        return state ? &state->connection : nullptr;
    }
    // The same for a component known to be a list; a missing state is an internal framework error.
    static const ListField& fieldFor(const UiState& ui, std::string_view id) {
        const auto* field = connection(ui, id);
        if (!field) throw std::logic_error("Component has no field state");
        return *field;
    }
    static auto item(const std::vector<OptionItem>& items, const OptionValue& value) {
        return std::find_if(items.begin(), items.end(), [&](const auto& row) { return row.value == value; });
    }
    // ---- Operations. Each declaration borrows its id, value, items or handle until it has run.
    static auto connectSource(const Id& id, Source<std::optional<OptionValue>>& source) {
        return Operation{"ListHandle::connectSource",
            [&id, &source](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (!source.read || !source.subscribe) return usage(u"An option source requires read and subscribe");
                return {};
            },
            [&id, &source](UiState& ui) { return ui.fieldAt<ListHandle>(id).connect(ui, id, std::move(source)); }};
    }
    // The only write connection of a list. A later one replaces it.
    static auto connectImmediate(const Id& id, std::function<Result(const Change<ListHandle>&)>& write) {
        return Operation{"ListHandle::connectImmediate",
            [&id, &write](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                // An installed source is enough: it need not have delivered a value yet.
                if (!ui.fieldAt<ListHandle>(id).source.read || !write)
                    return usage(u"A connected source and a write callback are required");
                return {};
            },
            [&id, &write](UiState& ui) -> Result { ui.fieldAt<ListHandle>(id).immediate = std::move(write); return {}; }};
    }
    // `value` must not live in the list's own state: the write may change the items and the cursor.
    static auto select(const ListHandle& handle, const OptionValue& value) {
        return Operation{"ListHandle::select",
            [&handle, &value](UiState& ui, const UsageError& usage) -> Result {
                const auto& id = handle.id_;
                if (auto access = ui.availableOption(id, value); !access) return access;
                const auto& field = ui.fieldAt<ListHandle>(id);
                const auto found = item(field.items, value);
                const bool readOnly = ui.find(id)->readOnly;
                if (found == field.items.end() && !readOnly) return usage(u"Invalid list item");
                if (found != field.items.end() && !found->enabled) return {Status::disabled, u"List item is disabled"};
                if (readOnly) return {Status::readOnly, u"List is read only"};
                if (!field.source.read || !field.immediate) return usage(u"Connect an immediate write");
                if (ui.dispatching_ || field.submitting) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&handle, &value](UiState& ui) -> Result {
                auto& field = ui.fieldAt<ListHandle>(handle.id_);
                auto origin = ui.readSource(field.source.read, "ListHandle::select: read");
                if (!origin) return {Status::failed, {}};
                if (*origin == value) { field.cursor = value; if (ui.invalidate_) ui.invalidate_(); return {}; }
                Change<ListHandle> change{handle, value, std::move(*origin)};
                const auto result = field.writeThrough(ui, "ListHandle::select: write", change);
                if (result) {
                    field.cursor = value;
                    if (ui.invalidate_) ui.invalidate_();
                    if (auto notified = ui.notify(); !notified) return notified;
                }
                return result;
            }};
    }
    // A selection by key, pointer, menu row or semantic request: it reports no usage diagnostic.
    static Result selectByUser(const ListHandle& handle, OptionValue value) {
        return handle.ui_->performDeclared(handle.id_, select(handle, value));
    }
    static auto focus(const Id& id) {
        return Operation{"ListHandle::focus",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                return ui.focusable(*ui.find(id));
            },
            [&id](UiState& ui) { return ui.focus(id); }};
    }
    // Focus on one item: the list takes the focus and its entry cursor goes there.
    static auto focusItem(const Id& id, const OptionValue& value) {
        return Operation{"ListHandle::focus",
            [&id, &value](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id, true); !access) return access;
                const auto& items = ui.fieldAt<ListHandle>(id).items;
                const auto found = item(items, value);
                if (found == items.end()) return usage(u"Unknown item");
                if (auto access = ui.availableOption(id, value); !access) return access;
                if (!found->enabled) return {Status::disabled, {}};
                return {};
            },
            [&id, &value](UiState& ui) -> Result {
                auto& field = ui.fieldAt<ListHandle>(id);
                if (auto result = ui.focus(id); !result) return result;
                field.cursor = value;
                if (ui.revealRequested_) ui.revealRequested_(id);
                if (ui.invalidate_) ui.invalidate_();
                return {};
            }};
    }
    // focus(item) on a dead handle answers without text, so it cannot use execute().
    static Result focusTyped(const ListHandle& handle, const OptionValue& value) {
        auto operation = focusItem(handle.id_, value);
        const auto name = operation.name;
        return operateHandle(handle, [&]() -> Result {
            return handle.ui_->runOperation(handle.id_, CallChannel::typed, std::move(operation));
        }, goneWithoutText, name, false);
    }
    // Replaces the items. A selection that is no longer offered is cleared through the write; the cursor moves to the
    // nearest item that stays.
    static auto setItems(const ListHandle& handle, std::vector<OptionItem>& items) {
        const auto exists = [&items](const OptionValue& value) {
            return std::any_of(items.begin(), items.end(), [&](const auto& row) { return row.enabled && row.value == value; });
        };
        return Operation{"ListHandle::setItems",
            [&handle, &items, exists](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(handle.id_); !access) return access;
                if (!validItemIds(items)) return usage(u"Items require distinct nonempty IDs");
                const auto& field = ui.fieldAt<ListHandle>(handle.id_);
                if (ui.dispatching_ || field.submitting) return {Status::busy, u"Operation is already executing"};
                if (!field.immediate && field.sourceValue && !exists(*field.sourceValue))
                    return usage(u"Cannot clear selection without a write connection");
                return {};
            },
            [&handle, &items, exists](UiState& ui) -> Result {
                const auto& id = handle.id_;
                auto& field = ui.fieldAt<ListHandle>(id);
                std::optional<OptionValue> selected;
                if (field.immediate && field.source.read) {
                    // A write still reports the live selection immediately before it runs.
                    const auto read = field.source.read;
                    auto latest = ui.readSource(read, "ListHandle::setItems: read");
                    if (!latest) return {Status::failed, {}};
                    if (handle.lifetime_.expired()) return {Status::notFound, std::u16string(componentGone)};
                    if (auto access = ui.configurationAccess(id); !access) return access;
                    selected = std::move(*latest);
                }
                if (selected && !exists(*selected)) {
                    Change<ListHandle> change{handle, std::nullopt, selected};
                    if (auto result = field.writeThrough(ui, "ListHandle::setItems: write", change); !result) return result;
                }
                if (field.cursor && !exists(*field.cursor)) {
                    auto old = item(field.items, *field.cursor);
                    std::optional<OptionValue> replacement;
                    if (old != field.items.end()) {
                        for (auto it = old + 1; it != field.items.end(); ++it) if (exists(it->value)) { replacement = it->value; break; }
                        if (!replacement) for (auto it = old; it != field.items.begin();) { --it; if (exists(it->value)) { replacement = it->value; break; } }
                    }
                    field.cursor = replacement;
                }
                field.items = std::move(items);
                if (ui.invalidate_) ui.invalidate_();
                return {};
            }};
    }
    // The entry cursor starts on the selected item, else on the first enabled one, each time the list takes the focus.
    static Result focusArrived(UiState& ui, const Id& id) {
        auto& field = ui.fieldAt<ListHandle>(id);
        std::optional<OptionValue> selected;
        if (field.source.read) {
            auto read = ui.readSource(field.source.read, "moveFocus: read list selection");
            if (!read) return {Status::failed, {}};
            selected = std::move(*read);
        }
        auto valid = [&](const auto& row) { return row.enabled && selected && row.value == *selected; };
        auto target = std::find_if(field.items.begin(), field.items.end(), valid);
        if (target == field.items.end()) target = std::find_if(field.items.begin(), field.items.end(), [](const auto& row) { return row.enabled; });
        field.cursor = target == field.items.end() ? std::optional<OptionValue>{} : std::optional<OptionValue>{target->value};
        return {};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the list has none. select is a verb of
    // an item, focus a verb of an item and of the list.
    static std::optional<Result> perform(UiState& ui, const Id& id, const std::optional<OptionValue>& target, Verb verb) {
        const ListHandle list(&ui, ui.componentLifetime(id), id);
        if (verb == Verb::focus) {
            if (target) return ui.performDeclared(list.id_, focusItem(list.id_, *target));
            return ui.performDeclared(list.id_, focus(list.id_));
        }
        if (!target || verb != Verb::select) return std::nullopt;
        // A semantic selection does not move the entry cursor.
        OperationScope scope(&ui);
        const auto previous = ui.fieldAt<ListHandle>(list.id_).cursor;
        auto result = selectByUser(list, *target);
        if (auto* field = ui.fieldOf<ListHandle>(list.id_)) field->cursor = previous;
        return result;
    }
    // A row chosen from the context menu is selected and becomes the entry cursor.
    static void menuRowChosen(UiState& ui, const Id& id, const OptionValue& value) {
        (void)selectByUser(ListHandle(&ui, ui.componentLifetime(id), id), value);
        if (auto* field = ui.fieldOf<ListHandle>(id)) field->cursor = value;
    }
    static ListHandle create(UiState& ui, Component control, std::vector<OptionItem> items) {
        OperationScope scope(&ui);
        const Id id = ui.addInstance(std::move(control));
        ui.fieldAt<ListHandle>(id).items = std::move(items);
        return ListHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<ListHandle>;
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
    Result focusArrived(UiState& ui, const Id& id) const override { return Module::focusArrived(ui, id); }
    // A list row's own anchor for a keyboard-opened menu.
    std::optional<Rect> keyboardAnchor(UiState& state, const Placement& target, const std::optional<OptionValue>& item, int rowInset) const override {
        if (!item) return std::nullopt;
        auto semantic = state.describe(target.id);
        if (semantic) for (std::size_t i = 0; i < semantic->items.size() && i < target.options.size(); ++i)
            if (semantic->items[i].value == *item) {
                const auto& row = target.options[i];
                return Rect{row.x + rowInset, row.y, 0, row.h};
            }
        return std::nullopt;
    }
    // A menu is opened for a row; from the keyboard that is the current one.
    std::optional<OptionValue> menuCursor(const UiState& ui, const Component& c) const override { return Module::fieldFor(ui, c.id).cursor; }
    Result checkMenuItem(const UiState& ui, const Component& c, const OptionValue& item) const override {
        const auto& items = Module::fieldFor(ui, c.id).items;
        const auto row = Module::item(items, item);
        if (row == items.end()) return {Status::notFound, u"Item not found"};
        if (!row->enabled) return {Status::disabled, u"Item is disabled"};
        return {};
    }
    void menuRowChosen(UiState& ui, const std::string& id, const OptionValue& item) const override { Module::menuRowChosen(ui, id, item); }
    std::optional<Query<OptionValue>> menuRow(const UiState& ui, const Component& c, std::size_t option) const override {
        const auto& items = Module::fieldFor(ui, c.id).items;
        if (option >= items.size()) return std::nullopt;
        if (!items[option].enabled) return Query<OptionValue>{Status::disabled, u"Item is disabled", std::nullopt};
        return Query<OptionValue>{Status::ok, {}, items[option].value};
    }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override {
        const auto* field = Module::connection(ui, c.id);
        if (!field) return;
        std::optional<OptionValue> value;
        if (field->source.read) {
            auto read = ui.readSource(field->source.read, "List::describe: read");
            if (!read) return;
            value = std::move(*read);
        }
        s.candidate = field->cursor;
        for (const auto& item : field->items) {
            bool selected = value && *value == item.value;
            s.items.push_back({item.value, item.label, item.enabled, selected});
            if (selected) s.value = item.label;
        }
    }
    void describeAdmissions(const UiState& ui, const Component& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const auto* field = Module::connection(ui, c.id);
        if (!field) return;
        if (!c.readOnly && field->source.read && field->immediate &&
            std::any_of(field->items.begin(), field->items.end(), [](const auto& item) { return item.enabled; }))
            out.push_back(Admission::select);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { ComponentType::verbs(c, out); return; }
        if (c.admits(Admission::select)) out.push_back(Verb::select);
        if (c.admits(Admission::focus)) out.push_back(Verb::focus);
        if (c.ui.hasMenu(c.control) && !c.ui.rendererFailed()) out.push_back(Verb::contextMenu);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        return Module::perform(c.ui, c.ref.id, c.ref.item, c.verb);
    }
    std::string_view name() const override { return "list"; }
    Role role() const override { return Role::list; }
    std::optional<Role> itemRole() const override { return Role::listItem; }
    bool requiresTypedCreation() const override { return true; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<ListHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement; auto s = *c.ui.describe(c.control.id);
        // A row is tall enough for its ring, and its text starts a ring's thickness from the edge, focused or not.
        const int ring = focusRingWidth(c.ui, c.appearance, c.scale), textX = std::max(scaled(c.scale, c.presentation().gap), ring);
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
                const auto shape = c.focusRing(row, scaled(c.scale, AppearanceCalls(c.appearance, c.ui).radius()), c.backdrop(), c.semantics.invalid);
                shown = shape.inner; shownRadius = shape.innerRadius;
            }
            if (item.selected) marked(c, PaintRole::selection, [&] { if (shownRadius > 0) c.rounded(shown, shownRadius, palette.selection); else c.fill(shown, palette.selection); });
            if (c.hovered(item.value)) c.hover(shown, shownRadius);
            const auto bounds = p.lines[i].bounds;
            c.text(rowText(item, presentation), p.textSize, bounds.x, bounds.y,
                   item.enabled && c.semantics.enabled ? palette.text : palette.muted);
        }
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override { return plainKey(key) && (key.key == Key::space || arrowKey(key.key)); }
    Result keyDown(UiState& ui, KeyPress key) const override {
        UiState::OperationScope operation(&ui);
        const auto& field = Module::fieldFor(ui, ui.focused());
        auto handle = ui.layoutHandle(ui.focused());
        auto& list = std::get<ListHandle>(handle);
        if (key.key == Key::space) return field.cursor ? Module::selectByUser(list, *field.cursor) : Result{};
        if (!arrowKey(key.key)) return {};
        int n = static_cast<int>(field.items.size());
        int current = -1;
        for (int i = 0; i < n; ++i) if (field.cursor && field.items[i].value == *field.cursor) { current = i; break; }
        int step = key.key == Key::up || key.key == Key::left || key.key == Key::end ? -1 : 1;
        int start = key.key == Key::home ? 0 : key.key == Key::end ? n - 1 : current < 0 ? (step > 0 ? 0 : n - 1) : current + step;
        for (int i = start; i >= 0 && i < n; i += step) if (field.items[i].enabled) return Module::selectByUser(list, field.items[i].value);
        return {};
    }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override {
        const auto& items = Module::fieldFor(ui, c.id).items;
        ui.armPointer(c.id, option, option && *option < items.size() ? std::optional<OptionValue>(items[*option].value) : std::nullopt);
    }
    Result pointerUp(UiState& ui, const PointerRelease& release) const override {
        const auto& items = Module::fieldFor(ui, release.id).items;
        if (!release.pressedValue || !release.option || *release.option >= items.size() || items[*release.option].value != *release.pressedValue) return {};
        auto handle = ui.layoutHandle(release.id);
        return Module::selectByUser(std::get<ListHandle>(handle), *release.pressedValue);
    }
};
}
const ComponentType& listType() {
    static const List type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using ListModule = detail::UiState::TypeModule<ListHandle>;
Query<ListHandle> Ui::addList(ComponentConfig config, std::vector<OptionItem> items) {
    constexpr std::string_view operation = "Ui::addList";
    return detail::UiState::publicBoundary(state_.get(), [&]() -> Query<ListHandle> {
        detail::Component component(ComponentKind::list, std::move(config));
        const Result validItems = detail::validItemIds(items)
            ? Result{} : Result{Status::invalidValue, u"items must have distinct nonempty IDs"};
        if (auto admitted = detail::admitCreation(*state_, component, operation, validItems); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, ListModule::create(*state_, std::move(component), std::move(items))};
    }, operation);
}
Result ListHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result ListHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::UiState::execute(*this, ListModule::connectSource(id_, source));
}
Result ListHandle::connectImmediate(std::function<Result(const Change<ListHandle>&)> write) const {
    return detail::UiState::execute(*this, ListModule::connectImmediate(id_, write));
}
Result ListHandle::select(OptionValue value) const {
    return detail::UiState::execute(*this, ListModule::select(*this, value));
}
Result ListHandle::focus(OptionValue value) const {
    return ListModule::focusTyped(*this, value);
}
Result ListHandle::setItems(std::vector<OptionItem> items) const {
    return detail::UiState::execute(*this, ListModule::setItems(*this, items));
}
Result ListHandle::focus() const {
    return detail::UiState::execute(*this, ListModule::focus(id_));
}
Result ListHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"ListHandle::enable",
        [this](detail::UiState& ui, const detail::UsageError&) { return ui.configurationAccess(id_); },
        [this, enabled](detail::UiState& ui) -> Result { ui.enable(id_, enabled); return {}; }});
}
Query<ComponentSnapshot> ListHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
}
