// The tabs component type module (module.hpp says what a module holds). Its per-instance state and what it does with
// pages are also the navigation list's (pages.hpp).
#include "pages.hpp"
#include <set>

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<TabsHandle> {
    // ---- State: the pages, with the active one, the keyboard candidate and the page change callback.
    using State = PagesState;
    // ---- Operations. The rest are the pages' own, under these names where a name is the type's.
    static constexpr std::string_view activateName = "TabsHandle::activate";
    static constexpr std::string_view focusName = "TabsHandle::focus";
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
    static TabsHandle create(UiState& ui, Component component, std::vector<TabPage> pages) {
        CreationScope scope(ui, component);
        Id id = PageModule::add(ui, std::move(component), std::move(pages), 0);  // not const: the bound action must move without copying
        ui.bind(id, [&ui, id] {
            const auto& t = ui.pagesAt(id);
            return PageModule::activateByInput(ui, id, t.pages[t.candidate].value);
        }, StopReasonKind::internalError);
        return TabsHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<TabsHandle>;
using Pages = UiState::PageModule;
using S = ComponentState;
class Tabs final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::candidate, S::error}); }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override { Pages::describe(ui, c.id, s); }
    void describeAdmissions(const UiState&, const Component&, const ComponentSnapshot& s, std::vector<Admission>& out) const override { if (!s.executing) out.push_back(Admission::activate); }
    void describeNode(const UiState&, const Component&, const ComponentSnapshot&, const NodeRef&, NodeSnapshot& n) const override { n.selectionRequired = true; }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { ComponentType::verbs(c, out); return; }
        if (c.admits(Admission::focus) || c.admits(Admission::select)) out.push_back(Verb::select);
        if (c.admits(Admission::focus)) out.push_back(Verb::focus);
    }
    std::optional<Result> perform(const PerformContext& c) const override { return Pages::perform(c.ui, c.ref, c.verb, Module::activateName, Module::focusName); }
    std::string_view name() const override { return "tabs"; }
    Role role() const override { return Role::tabs; }
    std::optional<Role> itemRole() const override { return Role::tabItem; }
    bool requiresTypedCreation() const override { return true; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<TabsHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto semantics = *c.ui.describe(c.component.id);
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
        return Pages::release(ui, release.id, release.pressedOption, release.option);
    }
};
}
const ComponentType& tabsType() {
    static const Tabs type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using TabsModule = detail::UiState::TypeModule<TabsHandle>;
using TabPages = detail::UiState::PageModule;
Query<TabsHandle> Ui::addTabs(ComponentConfig config, std::vector<TabPage> pages) {
    constexpr std::string_view operation = "Ui::addTabs";
    return detail::publicBoundary(state_.get(), [&]() -> Query<TabsHandle> {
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
    return detail::UiState::execute(*this, TabPages::activate(id_, page, TabsModule::activateName));
}
Result TabsHandle::addMember(OptionValue page, ComponentHandle component) const {
    return detail::UiState::execute(*this, TabPages::addMember(id_, page, component));
}
Result TabsHandle::focus() const {
    return detail::UiState::execute(*this, TabPages::focus(id_, TabsModule::focusName));
}
Result TabsHandle::focus(OptionValue page) const {
    return detail::UiState::execute(*this, TabPages::focusPage(id_, page, TabsModule::focusName));
}
Result TabsHandle::enablePage(OptionValue page, bool enabled) const {
    return detail::UiState::execute(*this, TabPages::enablePage(id_, page, enabled));
}
Result TabsHandle::onPageChange(std::function<void(OptionValue, OptionValue)> callback) const {
    return detail::UiState::execute(*this, TabPages::onPageChange(id_, callback, "TabsHandle::onPageChange"));
}
Query<ComponentSnapshot> TabsHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<OptionValue> TabsHandle::active() const {
    return detail::UiState::operate(*this, [&]() -> Query<OptionValue> { return TabPages::active(*ui_, id_); });
}
}
