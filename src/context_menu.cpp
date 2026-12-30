#include "core_internal.hpp"
#include "component_type.hpp"
#include "components/text_field_state.hpp"
#include "menu_ids.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>

// Context menu: one window-wide menu opened beside a component. It never moves core focus; the
// component keeps it, so "focus returns to the component" is a property of closing, not an action.
namespace isoduo {
Query<std::string> menuNodeId(std::string_view target) noexcept {
    try { return {Status::ok, {}, detail::makeMenuNodeId(target)}; }
    catch (...) { return {Status::failed, {}, {}}; }
}
Query<std::string> menuTargetId(std::string_view node) noexcept {
    if (auto owner = detail::menuOwnerId(node)) {
        try { return {Status::ok, {}, std::string(*owner)}; }
        catch (...) { return {Status::failed, {}, {}}; }
    }
    return {Status::notFound, {}, {}};
}
namespace {
char16_t fold(char16_t ch) { return ch >= u'a' && ch <= u'z' ? static_cast<char16_t>(ch - u'a' + u'A') : ch; }
bool reservedId(std::string_view id) { return id.starts_with("isoduo."); }
bool validItemId(std::string_view id) { return !id.empty() && !reservedId(id); }
constexpr auto invalidMenuIds = u"Use unique, nonempty menu item IDs without the isoduo. prefix";
}

bool detail::UiState::hasMenu(const Component& component) const {
    const bool builtin = componentType(component.kind).hasBuiltinMenu();
    auto attachment = menuAttachments_.find(component.id);
    if (attachment == menuAttachments_.end()) return builtin;
    switch (attachment->second.mode) {
    case MenuMode::off: return false;
    case MenuMode::replace: return !attachment->second.items.empty();
    case MenuMode::append: return builtin || !attachment->second.items.empty();
    }
    return false;
}
std::vector<detail::UiState::MenuEntry> detail::UiState::menuEntries(const Id& target) {
    std::vector<MenuEntry> raw;
    const auto* component = find(target);
    if (!component) return raw;
    const auto borrow = borrowComponent("menuEntries");
    const auto attachment = menuAttachments_.find(target);
    const auto mode = attachment == menuAttachments_.end() ? MenuMode::append : attachment->second.mode;
    if (mode == MenuMode::off) return raw;
    auto separator = [&] { MenuEntry entry; entry.separator = true; raw.push_back(std::move(entry)); };
    if (mode == MenuMode::append && componentType(component->kind).hasBuiltinMenu()) {
        const bool clipboardText = menu_ && menu_->target == target && menu_->clipboardText;
        componentType(component->kind).builtinMenuEntries(ComponentRead(*this, *component), clipboardText, raw);
    }
    if (attachment != menuAttachments_.end()) {
        if (!raw.empty() && !attachment->second.items.empty()) separator();
        for (const auto& item : attachment->second.items) {
            if (item.separator) { separator(); continue; }
            raw.push_back({item.id, item.label, item.shortcutHint, item.enabled, false, item.accessKey});
        }
    }
    std::vector<MenuEntry> entries;
    for (auto& entry : raw) {
        if (entry.separator && (entries.empty() || entries.back().separator)) continue;
        entries.push_back(std::move(entry));
    }
    while (!entries.empty() && entries.back().separator) entries.pop_back();
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (entries[i].separator) entries[i].id = "separator:" + std::to_string(i);
    return entries;
}
std::optional<detail::UiState::MenuView> detail::UiState::menuView() {
    if (!menu_) return std::nullopt;
    MenuView view;
    view.target = menu_->target; view.item = menu_->item; view.at = menu_->at;
    view.entries = menuEntries(view.target); view.highlighted = menu_->highlighted;
    view.anchorItem = view.item;
    if (!view.anchorItem)
        if (auto* component = find(view.target)) view.anchorItem = componentType(component->kind).menuCursor(ComponentRead(*this, *component));
    return view;
}
Result detail::UiState::validateMenuItems(const std::vector<MenuItem>& items) const {
    std::set<std::string> ids;
    for (const auto& item : items) {
        if (item.separator) continue;
        if (!validItemId(item.id) || !ids.insert(item.id).second)
            return {Status::invalidValue, invalidMenuIds};
    }
    return {};
}
Query<ContextMenuHandle> detail::UiState::attachMenu(const Id& target, std::vector<MenuItem> items, MenuMode mode) {
    OperationScope operation(this, true);
    if (auto result = operation.beginConfigured(target, [&]() -> Result {
        if (!componentType(find(target)->kind).acceptsContextMenu())
            return {Status::notSupported, u"Component does not support context menus"};
        if (menuAttachments_.contains(target))
            return rejectUsage("Ui::addContextMenu", u"Component already has a context menu", target);
        if (auto r = validateMenuItems(items); !r)
            return rejectUsage("Ui::addContextMenu", std::move(r.message), target);
        return {};
    }); !result) return {result.status, std::move(result.message), std::nullopt};
    menuAttachments_.emplace(target, MenuAttachment{mode, std::move(items)});
    return {Status::ok, {}, ContextMenuHandle(this, lifetime_, target)};
}
void detail::UiState::menuItemsChanged(const Id& target) {
    if (!menu_ || menu_->target != target) return;
    const auto* component = find(target);
    if (!component || !hasMenu(*component)) { closeMenu(); return; }
    auto entries = menuEntries(target);
    auto exists = [&](const std::string& id) {
        return !id.empty() && std::any_of(entries.begin(), entries.end(), [&](const auto& e) { return e.id == id && !e.separator; });
    };
    if (!exists(menu_->highlighted)) menu_->highlighted.clear();
    if (!exists(menu_->pressed)) menu_->pressed.clear();
    if (invalidate_) invalidate_();
}

Result detail::UiState::openMenu(std::string_view id, std::optional<MenuPosition> at, std::optional<OptionValue> item,
                                  std::optional<unsigned> textOffset) {
    const Id target(id);
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(target); !access) return access;
    if (auto r = available(target); !r) return r;
    const auto identity = identityOf(*find(target));
    const bool selectRow = item.has_value();
    bool takesFocus = false, builtin = false;
    const auto checkOpen = [&](const Component& component) -> Result {
        if (!hasMenu(component)) return {Status::notSupported, u"Component has no context menu"};
        if (dispatching_) return {Status::busy, u"An operation is already in progress"};
        if (!composing_.empty()) return {Status::busy, u"Finish or cancel text composition first"};
        return {};
    };
    if (auto r = withComponentRead(identity, "openMenu: target", [&](const Component& component) -> Result {
        if (auto admitted = checkOpen(component); !admitted) return admitted;
        takesFocus = bool(focusable(component));
        const auto& type = componentType(component.kind);
        builtin = type.hasBuiltinMenu();
        const ComponentRead read(*this, component);
        // With no explicit row, opening hands the current candidate to the application without selecting it.
        if (!item && !at) item = type.menuCursor(read);
        return item ? type.checkMenuItem(read, *item) : Result{};
    }); !r) return r;
    // Keep the outgoing identity local until the same-owner refresh commits. A nested
    // open can then publish a new popup without inheriting this identity or its rows.
    decltype(semanticInstances_)::node_type refreshedInstance;
    decltype(semanticMenuRows_) refreshedRows;
    if (menu_) {
        auto outgoing = semanticInstances_.extract(detail::makeMenuNodeId(menu_->target));
        if (menu_->target == target) {
            refreshedInstance = std::move(outgoing);
            refreshedRows.swap(semanticMenuRows_);
        } else {
            semanticMenuRows_.clear();
        }
        ++menuRevision_;
    }
    menu_.reset();
    const auto openingRevision = menuRevision_;
    const auto recheck = [&]() -> Result {
        if (auto r = componentAdmission(target, &identity.lifetime_); !r) return r;
        if (openingRevision != menuRevision_) return {Status::notFound, u"Context menu has changed"};
        if (auto r = available(target); !r) return r;
        return withComponentRead(identity, "openMenu: resume", [&](const Component& component) -> Result {
            if (auto r = checkOpen(component); !r) return r;
            return item ? componentType(component.kind).checkMenuItem(ComponentRead(*this, component), *item) : Result{};
        });
    };
    closePopup();
    if (takesFocus && at) pointerPressed();  // #72: pointer focus hides the focus indicator.
    if (auto r = recheck(); !r) return r;
    if (takesFocus) {
        if (auto r = moveFocus(target); !r) return r;
        refreshTooltips();
        if (auto r = recheck(); !r) return r;
    }
    if (textOffset) {  // a press on text outside the selection moves the caret there first
        bool moveCaret = false;
        if (auto r = componentAdmission(target, &identity.lifetime_); !r) return r;
        if (auto r = inspectOriginalInstance(identity, "openMenu: caret", [&](const ComponentRead::Instance& instance, bool) -> Result {
            if (const auto* field = TextFieldState::from(instance)) {
                const auto& session = field->editing();
                moveCaret = session.begin() == session.end() || *textOffset < session.begin() || *textOffset > session.end();
            }
            return {};
        }); !r) return r;
        if (moveCaret) select(target, *textOffset, *textOffset);
        if (auto r = recheck(); !r) return r;
    }
    if (item && selectRow) {
        // The row is selected first; a list that cannot be written still hands the row to the application.
        const auto invokeRow = [&] {
            auto& component = *find(target);
            ComponentWrite chosen(*this, component);
            componentType(component.kind).menuRowChosen(chosen, *item);
        };
        invokeRow();
        if (auto r = recheck(); !r) return r;
    }
    OpenMenu menu;
    menu.target = target; menu.at = at;
    if (builtin)
        menu.clipboardText = clipboard_
            ? bool(clipboardCallback("Clipboard::read", [&] { return clipboard_->readText(); }))
            : asyncClipboard_ && asyncClipboard_->hasText();
    if (stopped()) return {Status::failed, {}};
    if (auto r = recheck(); !r) return r;
    menu.item = std::move(item);
    if (refreshedInstance) semanticInstances_.insert(std::move(refreshedInstance));
    semanticMenuRows_.swap(refreshedRows);
    menu_ = std::move(menu);
    ++menuRevision_;
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::menuPointerOpen(std::string_view id, std::optional<std::size_t> option, std::optional<unsigned> textOffset, MenuPosition at) {
    const Id target(id);
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(target); !access) return access;
    if (auto r = available(target); !r) return r;
    const auto identity = identityOf(*find(target));
    std::optional<OptionValue> item;
    if (auto r = withComponentRead(identity, "menuPointerOpen: row", [&](const Component& component) -> Result {
        if (!hasMenu(component)) return {Status::notSupported, u"Component has no context menu"};
        if (option)
            if (auto row = componentType(component.kind).menuRow(ComponentRead(*this, component), *option)) {
                if (!*row) return {row->status, row->message};
                item = std::move(row->value);
            }
        return {};
    }); !r) return r;
    return openMenu(identity.id_, at, std::move(item), textOffset);
}
Result detail::UiState::closeMenu() {
    OperationScope operation(this);
    if (!menu_) return {};
    semanticInstances_.erase(detail::makeMenuNodeId(menu_->target));
    menu_.reset();
    ++menuRevision_;
    semanticMenuRows_.clear();
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::menuHighlight(std::string_view requested) {
    const Id itemId(requested);
    const auto revision = menuRevision_;
    OperationScope operation(this);
    if (revision != menuRevision_) return {Status::notFound, u"Context menu has changed"};
    if (!menu_) return {Status::hidden, u"Context menu is closed"};
    auto entries = menuEntries(menu_->target);
    auto entry = std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.id == itemId; });
    if (entry == entries.end()) return {Status::notFound, u"Menu item not found"};
    if (entry->separator) return {Status::invalidValue, u"Separators cannot receive focus"};
    if (menu_->highlighted != itemId) { menu_->highlighted = std::string(itemId); if (invalidate_) invalidate_(); }
    return {};
}
Result detail::UiState::menuPointerDown(std::string_view requested) {
    const Id itemId(requested);
    const auto revision = menuRevision_;
    OperationScope operation(this);
    if (revision != menuRevision_) return {Status::notFound, u"Context menu has changed"};
    if (!menu_) return {Status::hidden, u"Context menu is closed"};
    menu_->pressed.clear();
    auto highlighted = menuHighlight(itemId);
    if (highlighted && menu_ && revision == menuRevision_) menu_->pressed = itemId;
    return highlighted;
}
Result detail::UiState::menuPointerUp(std::string_view requested) {
    const Id itemId(requested);
    const auto revision = menuRevision_;
    OperationScope operation(this);
    if (revision != menuRevision_) return {Status::notFound, u"Context menu has changed"};
    if (!menu_) return {Status::hidden, u"Context menu is closed"};
    auto pressed = std::exchange(menu_->pressed, {});
    if (pressed != itemId) return {};
    return menuExecute(itemId);
}
Result detail::UiState::menuExecute(std::string_view requested) {
    const Id itemId(requested);
    const auto revision = menuRevision_;
    OperationScope operation(this);
    if (stopped()) return {Status::failed, {}};
    if (revision != menuRevision_) return {Status::notFound, u"Context menu has changed"};
    if (!menu_) return {Status::hidden, u"Context menu is closed"};
    const Id target = menu_->target;
    if (auto r = available(target); !r) return r;
    auto entries = menuEntries(target);
    auto entry = std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.id == itemId; });
    if (entry == entries.end()) return {Status::notFound, u"Menu item not found"};
    if (entry->separator) return {Status::invalidValue, u"Separators cannot be invoked"};
    if (!entry->enabled) return {Status::disabled, u"Menu item is disabled"};
    if (dispatching_) return {Status::busy, u"An operation is already in progress"};
    const bool builtin = reservedId(itemId);
    std::function<Result(const MenuContext&)> action;
    if (!builtin) {
        auto attachment = menuAttachments_.find(target);
        if (attachment == menuAttachments_.end()) return {Status::notFound, u"Menu item not found"};
        auto it = std::find_if(attachment->second.items.begin(), attachment->second.items.end(), [&](const auto& i) { return i.id == itemId; });
        if (it == attachment->second.items.end()) return {Status::notFound, u"Menu item not found"};
        action = it->action;
    }
    const auto identity = identityOf(*find(target));
    MenuContext context{typedHandle(*find(target)), menu_->item};
    closeMenu();  // the menu is gone before its command runs, so the command sees the restored focus
    if (!builtin && !action) return {};
    if (auto r = componentAdmission(target, &identity.lifetime_); !r) return r;
    if (auto r = available(target); !r) return r;
    if (builtin) return menuRunBuiltin(target, itemId);
    auto result = callApplication(Stop{"menuExecute: item action"}, std::array<bool*, 0>{},
                                  [&] { return action(context); });
    if (!result) return {Status::failed, u"Menu item invocation failed and the UI stopped"};
    return std::move(*result);
}
Result detail::UiState::menuRunBuiltin(const Id& target, std::string_view command) {
    auto* component = find(target);
    if (!component) return {Status::notFound, u"Menu item not found"};
    ComponentWrite write(*this, *component);
    return componentType(component->kind).runBuiltinMenu(write, command);
}
Result detail::UiState::menuKeyDown(KeyPress key) {
    const auto revision = menuRevision_;
    OperationScope operation(this);
    if (!menu_ || revision != menuRevision_) return {};
    // Escape, Alt and F10 close an open menu; the Apps key does not (a standard Win32 popup menu ignores it too).
    if (key.key == Key::escape || key.key == Key::alt || key.key == Key::f10) return closeMenu();
    auto entries = menuEntries(menu_->target);
    std::vector<std::size_t> selectable;
    std::size_t current = entries.size();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].separator) continue;
        if (entries[i].id == menu_->highlighted) current = selectable.size();
        selectable.push_back(i);
    }
    auto highlight = [&](std::size_t position) {
        menu_->highlighted = entries[selectable[position]].id;
        menu_->reveal = true;
        if (invalidate_) invalidate_();
        return Result{};
    };
    const auto count = selectable.size();
    switch (key.key) {
    case Key::down:
        if (!count) return {};
        return highlight(current >= count ? 0 : (current + 1) % count);
    case Key::up:
        if (!count) return {};
        return highlight(current >= count ? count - 1 : (current + count - 1) % count);
    case Key::home: return count ? highlight(0) : Result{};
    case Key::end: return count ? highlight(count - 1) : Result{};
    case Key::enter:
    case Key::space:
        if (key.repeat || menu_->highlighted.empty()) return {};
        return menuExecute(Id(menu_->highlighted));
    default: return {};  // the open menu owns the keyboard: shortcuts and editing keys do nothing
    }
}
Result detail::UiState::menuText(std::u16string_view text) {
    const auto revision = menuRevision_;
    OperationScope operation(this);
    for (auto ch : text) {
        if (!menu_ || revision != menuRevision_) break;
        if (ch < 0x20 || ch == 0x7f) continue;
        auto entries = menuEntries(menu_->target);
        std::vector<std::size_t> matches;
        std::size_t current = entries.size();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].id == menu_->highlighted) current = i;
            if (!entries[i].separator && entries[i].accessKey && fold(entries[i].accessKey) == fold(ch)) matches.push_back(i);
        }
        if (matches.empty()) continue;
        if (matches.size() == 1) {
            auto id = entries[matches.front()].id;
            menu_->highlighted = id; menu_->reveal = true;
            if (!entries[matches.front()].enabled) { if (invalidate_) invalidate_(); continue; }  // reachable, not runnable
            return menuExecute(id);
        }
        auto next = std::find_if(matches.begin(), matches.end(), [&](std::size_t i) { return current >= entries.size() || i > current; });
        menu_->highlighted = entries[next == matches.end() ? matches.front() : *next].id;
        menu_->reveal = true;
        if (invalidate_) invalidate_();
    }
    return {};
}
Result detail::UiState::deleteSelection(std::string_view id) {
    OperationScope operation(this);
    if (auto result = writable(id); !result) return result;
    const auto identity = identityOf(*find(id));
    bool selected = false;
    if (auto access = inspectOriginalInstance(identity, "deleteSelection", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& session = TextFieldState::from(instance)->editing();
            selected = session.begin() != session.end();
            return {};
        }); !access) return access;
    return selected ? replaceSelection(identity, u"") : Result{};
}
Query<MenuSnapshot> detail::UiState::menuInfo() {
    if (!menu_) return {Status::hidden, u"Context menu is closed", std::nullopt};
    if (auto r = configurationAccess(menu_->target, true); !r) return {r.status, r.message, std::nullopt};
    const auto revision = menuRevision_;
    OperationScope operation(this);
    if (stopped()) return {Status::failed, {}, std::nullopt};
    if (!menu_ || revision != menuRevision_) return {Status::notFound, u"Context menu has changed", std::nullopt};
    if (auto r = configurationAccess(menu_->target, true); !r) return {r.status, r.message, std::nullopt};
    MenuSnapshot info;
    info.target = typedHandle(*find(menu_->target));
    info.item = menu_->item;
    for (auto& entry : menuEntries(menu_->target))
        info.items.push_back({entry.id, entry.label, entry.enabled, entry.separator, entry.id == menu_->highlighted, entry.accessKey, entry.hint});
    return {Status::ok, {}, std::move(info)};
}

void detail::UiState::menuFrame(const Frame& frame) {
    semanticMenuRows_.clear();
    const auto* panel = frame.menuPanel();
    if (!panel) return;
    auto bounds = intersect(panel->bounds, panel->clip);
    if (bounds.w > 0 && bounds.h > 0) semanticBounds_[panel->id] = bounds;
    for (const auto& row : panel->menuRows) {
        auto visible = intersect(row.bounds, panel->menuInner);
        if (visible.w > 0 && visible.h > 0) semanticMenuRows_[row.id] = visible;
    }
}
std::optional<Query<NodeSnapshot>> detail::UiState::menuNode(const NodeRef& ref) {
    if (!menu_) return std::nullopt;
    const auto menuId = detail::makeMenuNodeId(menu_->target);
    if (ref.id != menuId) return std::nullopt;
    NodeSnapshot node;
    node.ref = ref;
    auto [instance, inserted] = semanticInstances_.try_emplace(menuId, 0);
    if (inserted) instance->second = ++nextSemanticInstance_;
    node.instance = instance->second;
    if (!ref.item) {
        node.role = Role::menu; node.name = u"Context menu";
        if (auto bounds = semanticBounds_.find(menuId); bounds != semanticBounds_.end()) node.bounds = bounds->second;
        node.visible = node.bounds.has_value();
        if (!rendererFailed_) node.verbs.push_back(Verb::cancel);
        return Query<NodeSnapshot>{Status::ok, {}, std::move(node)};
    }
    auto entries = menuEntries(menu_->target);
    auto entry = std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.id == ref.item->id; });
    if (entry == entries.end()) return Query<NodeSnapshot>{Status::notFound, {}, std::nullopt};
    node.role = entry->separator ? Role::menuSeparator : Role::menuItem;
    node.name = entry->label; node.acceleratorKey = entry->hint;
    if (entry->accessKey) node.accessKey = std::u16string(1, entry->accessKey);
    node.enabled = entry->enabled;
    node.focusable = !entry->separator;
    node.focused = !entry->separator && entry->id == menu_->highlighted;
    if (auto bounds = semanticMenuRows_.find(entry->id); bounds != semanticMenuRows_.end()) node.bounds = bounds->second;
    node.visible = node.bounds.has_value();
    if (!rendererFailed_ && !entry->separator) {
        node.verbs.push_back(Verb::focus);
        if (entry->enabled) node.verbs.push_back(Verb::invoke);
    }
    return Query<NodeSnapshot>{Status::ok, {}, std::move(node)};
}
std::optional<std::vector<NodeRef>> detail::UiState::menuChildren(const NodeRef& parent) {
    if (!menu_ || parent.item || parent.id != detail::makeMenuNodeId(menu_->target)) return std::nullopt;
    std::vector<NodeRef> children;
    for (const auto& entry : menuEntries(menu_->target)) children.push_back({parent.id, OptionValue{entry.id}});
    return children;
}

Result detail::UiState::menuAttachment(std::string_view target, MenuAttachment*& attachment, bool readOnly) {
    if (auto r = configurationAccess(target, readOnly); !r) return r;
    auto it = menuAttachments_.find(target);
    if (it == menuAttachments_.end()) return {Status::notFound, u"Menu no longer exists"};
    attachment = &it->second;
    return {};
}

// ---- public API
Result ContextMenuHandle::setMode(MenuMode mode) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        detail::UiState::MenuAttachment* menu;
        if (auto r = ui_->menuAttachment(id_, menu); !r) return r;
        menu->mode = mode;
        ui_->menuItemsChanged(id_);
        return {};
    });
}
Result ContextMenuHandle::setItems(std::vector<MenuItem> items) const {
    return detail::UiState::execute(*this, detail::Operation{"ContextMenuHandle::setItems",
        [&](detail::UiState& ui, const detail::UsageError& usage) -> Result {
            detail::UiState::MenuAttachment* menu = nullptr;
            if (auto r = ui.menuAttachment(id_, menu); !r) return r;
            if (auto r = ui.validateMenuItems(items); !r) return usage(std::move(r.message));
            return {};
        },
        [&](detail::UiState& ui) -> Result {
            detail::UiState::MenuAttachment* menu = nullptr;
            if (auto r = ui.menuAttachment(id_, menu); !r) return r;
            menu->items = std::move(items);
            ui.menuItemsChanged(id_);
            return {};
        }});
}
Result ContextMenuHandle::addItem(MenuItem item, std::string before) const {
    std::size_t position = 0;
    return detail::UiState::execute(*this, detail::Operation{"ContextMenuHandle::addItem",
        [&](detail::UiState& ui, const detail::UsageError& usage) -> Result {
            detail::UiState::MenuAttachment* menu = nullptr;
            if (auto r = ui.menuAttachment(id_, menu); !r) return r;
            const auto& items = menu->items;
            auto found = items.end();
            if (!before.empty()) {
                found = std::find_if(items.begin(), items.end(), [&](const auto& i) { return !i.separator && i.id == before; });
                if (found == items.end()) return {Status::notFound, u"Menu item not found"};
            }
            position = static_cast<std::size_t>(found - items.begin());
            if (!item.separator && (!validItemId(item.id) ||
                std::any_of(items.begin(), items.end(), [&](const auto& i) { return !i.separator && i.id == item.id; })))
                return usage(invalidMenuIds);
            return {};
        },
        [&](detail::UiState& ui) -> Result {
            detail::UiState::MenuAttachment* menu = nullptr;
            if (auto r = ui.menuAttachment(id_, menu); !r) return r;
            menu->items.insert(menu->items.begin() + static_cast<std::ptrdiff_t>(position), std::move(item));
            ui.menuItemsChanged(id_);
            return {};
        }});
}
Result ContextMenuHandle::removeItem(std::string id) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        detail::UiState::MenuAttachment* menu;
        if (auto r = ui_->menuAttachment(id_, menu); !r) return r;
        auto& items = menu->items;
        auto found = std::find_if(items.begin(), items.end(), [&](const auto& i) { return !i.separator && i.id == id; });
        if (found == items.end()) return {Status::notFound, u"Menu item not found"};
        items.erase(found);
        ui_->menuItemsChanged(id_);
        return {};
    });
}
Result ContextMenuHandle::updateItem(MenuItem item) const {
    std::size_t position = 0;
    return detail::UiState::execute(*this, detail::Operation{"ContextMenuHandle::updateItem",
        [&](detail::UiState& ui, const detail::UsageError& usage) -> Result {
            detail::UiState::MenuAttachment* menu = nullptr;
            if (auto r = ui.menuAttachment(id_, menu); !r) return r;
            if (item.separator) return usage(u"Separators have no ID and cannot be updated");
            auto& items = menu->items;
            auto found = std::find_if(items.begin(), items.end(), [&](const auto& i) { return !i.separator && i.id == item.id; });
            if (found == items.end()) return {Status::notFound, u"Menu item not found"};
            position = static_cast<std::size_t>(found - items.begin());
            return {};
        },
        [&](detail::UiState& ui) -> Result {
            detail::UiState::MenuAttachment* menu = nullptr;
            if (auto r = ui.menuAttachment(id_, menu); !r) return r;
            menu->items[position] = std::move(item);
            ui.menuItemsChanged(id_);
            return {};
        }});
}
Result ContextMenuHandle::enableItem(std::string id, bool enabled) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        detail::UiState::MenuAttachment* menu;
        if (auto r = ui_->menuAttachment(id_, menu); !r) return r;
        auto& items = menu->items;
        auto found = std::find_if(items.begin(), items.end(), [&](const auto& i) { return !i.separator && i.id == id; });
        if (found == items.end()) return {Status::notFound, u"Menu item not found"};
        found->enabled = enabled;
        ui_->menuItemsChanged(id_);
        return {};
    });
}
Query<std::vector<MenuItemSnapshot>> ContextMenuHandle::items() const {
    return detail::UiState::operate(*this, [&]() -> Query<std::vector<MenuItemSnapshot>> {
        detail::UiState::MenuAttachment* menu;
        if (auto r = ui_->menuAttachment(id_, menu, true); !r) return {r.status, r.message, std::nullopt};
        std::vector<MenuItemSnapshot> items;
        for (const auto& item : menu->items)
            items.push_back({item.id, item.label, item.enabled, item.separator, false, item.accessKey, item.shortcutHint});
        return {Status::ok, {}, std::move(items)};
    });
}

Query<ContextMenuHandle> Ui::addContextMenu(ComponentHandle target, std::vector<MenuItem> items, MenuMode mode) {
    return detail::publicOperation(state_.get(), [&]() -> Query<ContextMenuHandle> {
        if (auto access = state_->mutationAccess(); !access) return {access.status, access.message, {}};
        auto id = state_->layoutId(target);
        if (!id) return {Status::notFound, u"Component no longer exists", std::nullopt};
        return state_->attachMenu(*id, std::move(items), mode);
    });
}
Result Ui::openContextMenu(ComponentHandle target, std::optional<MenuPosition> at, std::optional<OptionValue> item) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        if (auto access = state_->mutationAccess(); !access) return access;
        detail::UiState::OperationScope operation(state_.get());
        auto id = state_->layoutId(target);
        if (!id) return {Status::notFound, u"Component no longer exists"};
        return state_->openMenu(*id, at, std::move(item));
    });
}
Result Ui::closeContextMenu() {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        detail::UiState::OperationScope operation(state_.get());
        if (auto r = state_->creationAccess(); !r && r.status != Status::rendererFailed) return r;
        return state_->closeMenu();
    });
}
Query<bool> detail::UiState::menuOpenQuery() const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread", std::nullopt};
    if (stopped()) return {Status::failed, u"UI is stopped", std::nullopt};
    return {Status::ok, {}, menu_.has_value()};
}
Query<bool> Ui::contextMenuOpen() const {
    return detail::publicOperation(state_.get(), [&]() -> Query<bool> {
        return state_->menuOpenQuery();
    });
}
Query<MenuSnapshot> Ui::contextMenu() const {
    return detail::publicOperation(state_.get(), [&]() -> Query<MenuSnapshot> {
        return state_->menuInfo();
    });
}
Result Ui::invokeMenuItem(std::string id) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        if (auto r = state_->creationAccess(); !r) return r;
        return state_->menuExecute(id);
    });
}
}
