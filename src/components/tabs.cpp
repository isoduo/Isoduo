// The tabs component type module (module.hpp says what a module holds). The pages themselves (state, operations,
// description and release) are also a navigation list's: it reaches them through the UiState members defined at the end.
#include "module.hpp"
#include <set>

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<TabsHandle> {
    // ---- State: the pages, with the active one, the keyboard candidate and the page change callback.
    using State = PagesState;
    static std::unique_ptr<InstanceState> newState() { return std::make_unique<State>(); }
    static std::size_t indexOf(const State& state, const OptionValue& page) {
        const auto it = std::find_if(state.pages.begin(), state.pages.end(), [&](const auto& p) { return p.value == page; });
        return static_cast<std::size_t>(it - state.pages.begin());  // pages.size(): unknown
    }
    // ---- Operations. Each declaration borrows its arguments until it has run.
    // activate is also the tabs' bound action; `name` is the public function's, which a navigation list gives as its own.
    static auto activate(const Id& id, const OptionValue& page, std::string_view name) {
        return Operation{name,
            [&id, &page](UiState& ui, const UsageError& usage) -> Result {
                if (auto r = ui.availableOption(id, page); !r) return r;
                const auto& t = ui.pagesAt(id);
                if (t.switching) return {Status::busy, u"Page change is already in progress"};
                const auto index = indexOf(t, page);
                if (index == t.pages.size()) return usage(u"Unknown page");
                if (!t.pages[index].enabled) return {Status::disabled, u"Page is disabled"};
                return {};
            },
            [&id, &page](UiState& ui) -> Result {
                auto& t = ui.pagesAt(id);
                const auto next = indexOf(t, page);
                t.switching = true;
                struct SwitchingGuard { bool& flag; ~SwitchingGuard() { flag = false; } } guard{t.switching};
                if (next == t.active) { t.candidate = next; return {}; }
                // Finish an edit while its page is still admitted.
                if (auto member = ui.pageMembers_.find(ui.focus_);
                    member != ui.pageMembers_.end() && member->second.first == id && member->second.second == t.active)
                    if (auto r = ui.moveFocus(id); !r) return r;
                ui.closePopup();
                ui.closeMenu();
                auto old = t.pages[t.active].value;
                t.active = t.candidate = next;
                ui.refreshTooltips();
                if (t.changed && !ui.callApplication(Stop{"activateTab: notify"}, std::array<bool*, 0>{},
                                                     [&] { t.changed(old, page); }))
                    return {Status::failed, u"Page change notification failed"};
                ui.invalidate();
                return {};
            }};
    }
    static auto focusPage(const Id& id, const OptionValue& page, std::string_view name) {
        return Operation{name,
            [&id, &page](UiState& ui, const UsageError& usage) -> Result {
                if (auto r = ui.availableOption(id, page); !r) return r;
                const auto& t = ui.pagesAt(id);
                const auto index = indexOf(t, page);
                if (index == t.pages.size()) return usage(u"Unknown page");
                if (!t.pages[index].enabled) return {Status::disabled, {}};
                return {};
            },
            [&id, &page](UiState& ui) -> Result {
                auto& t = ui.pagesAt(id);
                const auto index = indexOf(t, page);
                if (auto r = ui.focus(id); !r) return r;
                // Blur callbacks can change page admission while focus moves.
                if (auto r = ui.availableOption(id, page); !r) return r;
                if (!t.pages[index].enabled) return {Status::disabled, {}};
                t.candidate = index;
                if (ui.revealRequested_) ui.revealRequested_(id);
                ui.invalidate();
                return {};
            }};
    }
    static auto focus(const Id& id) {
        return Operation{"TabsHandle::focus",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                return ui.focusable(*ui.find(id));
            },
            [&id](UiState& ui) { return ui.focus(id); }};
    }
    static auto enablePage(const Id& id, const OptionValue& page, bool enabled) {
        return Operation{"enablePage",
            [&id, &page, enabled](UiState& ui, const UsageError& usage) -> Result {
                if (auto r = ui.configurationAccess(id); !r) return r;
                const auto& t = ui.pagesAt(id);
                const auto index = indexOf(t, page);
                if (index == t.pages.size()) return usage(u"Unknown page");
                if (!enabled && index == t.active) return usage(u"Active page cannot be disabled");
                return {};
            },
            [&id, &page, enabled](UiState& ui) -> Result {
                auto& t = ui.pagesAt(id);
                const auto index = indexOf(t, page);
                t.pages[index].enabled = enabled;
                if (!enabled && index == t.candidate) t.candidate = t.active;
                ui.invalidate();
                return {};
            }};
    }
    static auto addMember(const Id& id, const OptionValue& page, const ComponentHandle& component) {
        return Operation{"addMember",
            [&id, &page, &component](UiState& ui, const UsageError& usage) -> Result {
                if (auto r = ui.configurationAccess(id); !r) return r;
                const auto member = ui.layoutId(component);
                if (!member || !ui.find(*member) || ui.removalPending(*member) || ui.pageMembers_.contains(*member) ||
                    ui.dialogMember(*member))
                    return usage(u"The member must be live in this UI and belong to no page or dialog");
                const auto& t = ui.pagesAt(id);
                if (indexOf(t, page) == t.pages.size()) return usage(u"Unknown page");
                return {};
            },
            [&id, &page, &component](UiState& ui) -> Result {
                auto& t = ui.pagesAt(id);
                const auto index = indexOf(t, page);
                const auto member = *ui.layoutId(component);
                t.pages[index].members.push_back(component);
                ui.pageMembers_.emplace(member, std::make_pair(id, index));
                ui.invalidate();
                return {};
            }};
    }
    static auto onPageChange(const Id& id, std::function<void(OptionValue, OptionValue)>& callback) {
        return Operation{"TabsHandle::onPageChange",
            [&id](UiState& ui, const UsageError&) { return ui.configurationAccess(id); },
            [&id, &callback](UiState& ui) -> Result { ui.pagesAt(id).changed = std::move(callback); return {}; }};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: tabs have none.
    static std::optional<Result> perform(UiState& ui, const NodeRef& ref, Verb verb) {
        const Id id = ref.id;  // a callback may change the caller's reference
        if (ref.item) {
            const OptionValue page = *ref.item;
            if (verb == Verb::select) return ui.performDeclared(id, activate(id, page, "TabsHandle::activate"));
            if (verb == Verb::focus) return ui.performDeclared(id, focusPage(id, page, "TabsHandle::focus"));
        } else if (verb == Verb::focus) {
            return ui.performDeclared(id, focus(id));
        }
        return std::nullopt;
    }
    // ---- Input.
    // The arrows move the candidate over the enabled pages without activating it.
    static void moveCandidate(UiState& ui, int direction) {
        auto& t = ui.pagesAt(ui.focused());
        int i = static_cast<int>(t.candidate);
        for (std::size_t n = 0; n < t.pages.size(); ++n) {
            i = (i + direction + static_cast<int>(t.pages.size())) % static_cast<int>(t.pages.size());
            if (t.pages[static_cast<std::size_t>(i)].enabled) { t.candidate = static_cast<std::size_t>(i); break; }
        }
        ui.invalidate();
    }
    // ---- Creation.
    static Result validPages(const UiState& ui, const std::vector<TabPage>& pages) {
        const auto refuse = [](std::u16string message) { return Result{Status::invalidValue, std::move(message)}; };
        if (pages.empty() || !pages.front().enabled) return refuse(u"pages must start with an enabled tab");
        std::set<std::string> values;
        std::set<Id> members;
        for (const auto& page : pages) {
            if (page.value.id.empty() || !values.insert(page.value.id).second)
                return refuse(u"pages must have distinct nonempty IDs");
            for (const auto& handle : page.members) {
                auto member = ui.layoutId(handle);
                if (!member || ui.removalPending(*member) || ui.pageMembers_.contains(*member) || !members.insert(*member).second)
                    return refuse(u"pages must have distinct live members that belong to no page");
            }
        }
        return {};
    }
    static TabsHandle create(UiState& ui, Component control, std::vector<TabPage> pages) {
        OperationScope scope(&ui);
        Id id = ui.addInstance(std::move(control));  // not const: the bound action must move without copying
        for (std::size_t i = 0; i < pages.size(); ++i)
            for (const auto& handle : pages[i].members) ui.pageMembers_.emplace(*ui.layoutId(handle), std::make_pair(id, i));
        ui.pagesAt(id).pages = std::move(pages);
        ui.bind(id, [&ui, id] {
            const auto& t = ui.pagesAt(id);
            return ui.activateTab(id, t.pages[t.candidate].value);
        }, StopReasonKind::internalError);
        return TabsHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<TabsHandle>;
using S = ComponentState;
class Tabs final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return Module::newState(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::candidate, S::error}); }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override { ui.describePages(c.id, s); }
    void describeAdmissions(const UiState&, const Component&, const ComponentSnapshot& s, std::vector<Admission>& out) const override { if (!s.executing) out.push_back(Admission::activate); }
    void describeNode(const UiState&, const Component&, const ComponentSnapshot&, const NodeRef&, NodeSnapshot& n) const override { n.selectionRequired = true; }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { ComponentType::verbs(c, out); return; }
        if (c.admits(Admission::focus) || c.admits(Admission::select)) out.push_back(Verb::select);
        if (c.admits(Admission::focus)) out.push_back(Verb::focus);
    }
    std::optional<Result> perform(const PerformContext& c) const override { return Module::perform(c.ui, c.ref, c.verb); }
    std::string_view name() const override { return "tabs"; }
    Role role() const override { return Role::tabs; }
    std::optional<Role> itemRole() const override { return Role::tabItem; }
    bool requiresTypedCreation() const override { return true; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<TabsHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto semantics = *c.ui.describe(c.control.id);
        // A tab is tall enough for its ring, and its label starts a ring's thickness from the edge, focused or not.
        const int ring = focusRingWidth(c.ui, c.appearance, c.scale), textX = std::max(scaled(c.scale, c.presentation().gapSmall), ring);
        const int lineHeight = c.measure.lineHeight(c.placement.textSize);
        int height = std::max(AppearanceCalls(c.appearance, c.ui).buttonHeight(lineHeight, c.scale, c.ui.presentation().density), lineHeight + 2 * ring);
        c.placement.labelLines = block(c.measure, semantics.name, c.placement.textSize, c.width);
        int top = heightOf(c.placement.labelLines);
        if (top) top += scaled(c.scale, c.presentation().gapSmall);
        int count = static_cast<int>(semantics.items.size());
        for (int i = 0; i < count; ++i) {
            int left = c.width * i / count, right = c.width * (i + 1) / count;
            c.placement.options.push_back({left, top, right - left, height});
            const auto& option = semantics.items[static_cast<std::size_t>(i)];
            std::u16string prefix = option.invalid ? c.presentation().invalidTabMarker : u"";
            if (!option.enabled) prefix += c.presentation().disabledTabMarker;
            auto label = option.label;
            const int room = roomAfter(right - left, scaled(c.scale, c.presentation().gap), textX, scaled(c.scale, c.presentation().gapSmall));
            while (!label.empty() && c.measure.measure(prefix + label, c.placement.textSize).width > room) {
                if (label.back() >= 0xdc00 && label.back() <= 0xdfff && label.size() > 1) label.pop_back();
                label.pop_back();
            }
            label = prefix + label;
            c.placement.lines.push_back({{left + textX, top + (height - c.measure.lineHeight(c.placement.textSize)) / 2,
                                         room, height}, std::move(label)});
        }
        c.placement.bounds = {0, 0, c.width, top + height};
    }
    void paint(ComponentPaint& c) const override {
        auto palette = c.palette();
        paintLines(c, c.placement.labelLines, c.placement.textSize, palette.text);
        for (std::size_t i = 0; i < c.placement.options.size(); ++i) {
            const auto& option = c.semantics.items[i]; auto rect = c.placement.options[i];
            // The ring frames the candidate tab; the tab keeps its fill, and the selected tab its underline, inside the ring.
            const Color tabFill = option.selected ? palette.selection : palette.surface;
            ComponentPaint::RingShape shape{rect, 0, 0};
            const bool framed = c.focusVisible && c.semantics.candidate && *c.semantics.candidate == option.value;
            if (framed) shape = c.focusRing(rect, scaled(c.scale, AppearanceCalls(c.appearance, c.ui).radius()), tabFill, c.semantics.invalid);
            marked(c, option.selected ? PaintRole::selection : PaintRole::content, [&] { if (framed) c.rounded(shape.inner, shape.innerRadius, tabFill); else c.fill(rect, tabFill); });
            if (c.hovered(option.value)) c.hover(shape.inner, shape.innerRadius);
            if (option.selected) {
                const int thickness = scaled(c.scale, c.presentation().focus);
                marked(c, PaintRole::selection, [&] { c.fill({shape.inner.x, shape.inner.y + shape.inner.h - thickness, shape.inner.w, thickness}, palette.accent); });
            }
            const auto& line = c.placement.lines[i];
            marked(c, option.invalid ? PaintRole::errorText : PaintRole::content, [&] { c.text(line.text, c.placement.textSize, line.bounds.x, line.bounds.y, option.enabled ? palette.text : palette.muted); });
        }
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override {
        return plainKey(key) && (key.key == Key::enter || key.key == Key::space || key.key == Key::left || key.key == Key::right);
    }
    Result keyDown(UiState& ui, KeyPress key) const override {
        UiState::OperationScope operation(&ui);
        if (key.key == Key::left || key.key == Key::right) {
            Module::moveCandidate(ui, key.key == Key::left ? -1 : 1);
            return {};
        }
        return commandKeyDown(ui, key);
    }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override { ui.armPointer(c.id, option); }
    Result pointerUp(UiState& ui, const PointerRelease& release) const override {
        return ui.releasePage(release.id, release.pressedOption, release.option);
    }
};
}
const ComponentType& tabsType() {
    static const Tabs type;
    return type;
}

// ---- The pages as a navigation list and the rest of UiState reach them. A navigation list is the same component inside
// (#94); it differs only in its type class and in the names of activate / select and active / selected.
Result UiState::activateTab(const Id& id, OptionValue page, std::string_view usageOperation) {
    // Without a name the request is the host's own input action.
    return runOperation(id, usageOperation.empty() ? CallChannel::semantic : CallChannel::typed,
                        TypeModule<TabsHandle>::activate(id, page, usageOperation));
}
Result UiState::focusPage(const Id& id, OptionValue page, std::string_view usageOperation) {
    return runOperation(id, CallChannel::typed, TypeModule<TabsHandle>::focusPage(id, page, usageOperation));
}
Result UiState::addPageMember(const Id& id, OptionValue page, ComponentHandle member) {
    return runOperation(id, CallChannel::typed, TypeModule<TabsHandle>::addMember(id, page, member));
}
Result UiState::enablePage(const Id& id, const OptionValue& page, bool enabled) {
    return runOperation(id, CallChannel::typed, TypeModule<TabsHandle>::enablePage(id, page, enabled));
}
Result UiState::onPageChange(const Id& id, std::function<void(OptionValue, OptionValue)> callback) {
    if (auto r = configurationAccess(id); !r) return r;
    pagesAt(id).changed = std::move(callback);
    return {};
}
Query<OptionValue> UiState::activePage(const Id& id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    const auto& t = pagesAt(id);
    return {Status::ok, {}, t.pages.at(t.active).value};
}
// The candidate, the options with their error marks, the selected page's label.
void UiState::describePages(std::string_view id, ComponentSnapshot& s) const {
    const auto* t = instanceState<PagesState>(id);
    if (!t || t->pages.empty()) return;  // a navigation list supplied as data has no pages
    s.candidate = t->pages[t->candidate].value;
    for (std::size_t i = 0; i < t->pages.size(); ++i) {
        const auto& page = t->pages[i];
        bool invalid = false;
        for (const auto& member : page.members) {
            auto memberId = layoutId(member);
            if (memberId) {
                auto error = errors_.find(*memberId);
                if (error != errors_.end() && !error->second.empty()) { invalid = true; break; }
            }
        }
        s.items.push_back({page.value, page.label, page.enabled, i == t->active, invalid});
        if (i == t->active) s.value = page.label;
    }
}
// A release over the page the press armed selects it.
Result UiState::releasePage(const Id& id, std::optional<std::size_t> pressed, std::optional<std::size_t> released) {
    const auto& pages = pagesAt(id).pages;
    if (!pressed || pressed != released || *released >= pages.size()) return {};
    return activateTab(id, pages[*released].value);
}
}

// ---- The public interface: creation and the typed handle.
using TabsModule = detail::UiState::TypeModule<TabsHandle>;
Query<TabsHandle> Ui::addTabs(ComponentConfig config, std::vector<TabPage> pages) {
    constexpr std::string_view operation = "Ui::addTabs";
    return detail::UiState::publicBoundary(state_.get(), [&]() -> Query<TabsHandle> {
        detail::Component component(ComponentKind::tabs, std::move(config));
        if (auto admitted = detail::admitCreation(*state_, component, operation); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        // Only after admission: the pages are checked against this UI's components, on its thread.
        if (auto valid = TabsModule::validPages(*state_, pages); !valid) {
            auto refused = state_->rejectUsage(operation, std::move(valid.message), component.id);
            return {refused.status, std::move(refused.message), std::nullopt};
        }
        return {Status::ok, {}, TabsModule::create(*state_, std::move(component), std::move(pages))};
    }, operation);
}
Result TabsHandle::activate(OptionValue page) const {
    return detail::UiState::execute(*this, TabsModule::activate(id_, page, "TabsHandle::activate"));
}
Result TabsHandle::addMember(OptionValue page, ComponentHandle component) const {
    return detail::UiState::execute(*this, TabsModule::addMember(id_, page, component));
}
Result TabsHandle::focus() const {
    return detail::UiState::execute(*this, TabsModule::focus(id_));
}
Result TabsHandle::focus(OptionValue page) const {
    return detail::UiState::execute(*this, TabsModule::focusPage(id_, page, "TabsHandle::focus"));
}
Result TabsHandle::enablePage(OptionValue page, bool enabled) const {
    return detail::UiState::execute(*this, TabsModule::enablePage(id_, page, enabled));
}
Result TabsHandle::onPageChange(std::function<void(OptionValue, OptionValue)> callback) const {
    return detail::UiState::execute(*this, TabsModule::onPageChange(id_, callback));
}
Query<ComponentSnapshot> TabsHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<OptionValue> TabsHandle::active() const {
    return detail::UiState::operate(*this, [&]() -> Query<OptionValue> { return ui_->activePage(id_); });
}
}
