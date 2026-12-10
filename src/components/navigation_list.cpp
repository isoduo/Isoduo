// The navigation list component type module (module.hpp says what a module holds). Its per-instance state and what it
// does with pages are also the tabs' (pages.hpp).
#include "pages.hpp"
#include <set>

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<NavigationListHandle> {
    // ---- State: the pages, with the selected one, the keyboard candidate and the page change callback.
    using State = PagesState;
    // ---- Operations. The rest are the pages' own, under these names where a name is the type's.
    static constexpr std::string_view selectName = "NavigationListHandle::select";
    static constexpr std::string_view focusName = "NavigationListHandle::focus";
    // ---- Input.
    // Up, down, home and end select the next enabled page in that direction; nothing wraps.
    static Result selectByKey(UiState& ui, KeyPress key) {
        OperationScope scope(&ui);
        const Id id = ui.focused();  // activation moves focus, which ui.focused() refers to
        if (auto r = ui.available(id); !r) return r;
        const auto& t = ui.pagesAt(id);
        int index = static_cast<int>(t.candidate), last = static_cast<int>(t.pages.size()) - 1;
        if (key.key == Key::home) index = -1;
        else if (key.key == Key::end) index = last + 1;
        else if (key.key != Key::up && key.key != Key::down) return {};
        const int direction = key.key == Key::up || key.key == Key::end ? -1 : 1;
        for (index += direction; index >= 0 && index <= last; index += direction)
            if (t.pages[static_cast<std::size_t>(index)].enabled)
                return PageModule::activateByInput(ui, id, t.pages[static_cast<std::size_t>(index)].value);
        return {};
    }
    static bool refusesPress(const UiState& ui, const Id& id, std::optional<std::size_t> option) {
        if (!option) return false;
        const auto& pages = ui.pagesAt(id).pages;
        return *option >= pages.size() || !pages[*option].enabled;
    }
    // ---- Creation.
    // The index of the initial page, or why the pages are refused.
    static Result validPages(const UiState& ui, const std::vector<NavigationPage>& pages, const OptionValue& initial,
                             std::size_t& index) {
        const auto refuse = [](std::u16string message) { return Result{Status::invalidValue, std::move(message)}; };
        if (pages.empty()) return refuse(u"pages must contain at least one navigation page");
        const auto selected = std::find_if(pages.begin(), pages.end(),
                                           [&](const auto& p) { return p.value == initial && p.enabled; });
        if (selected == pages.end()) return refuse(u"initial must identify an enabled page");
        index = static_cast<std::size_t>(selected - pages.begin());
        std::set<std::string> values;
        std::set<Id> members;
        for (const auto& page : pages) {
            if (page.value.id.empty() || page.value.id.find_first_not_of(" \t\r\n") == std::string::npos ||
                !values.insert(page.value.id).second)
                return refuse(u"pages must have distinct IDs that are neither empty nor whitespace");
            for (const auto& handle : page.members) {
                auto member = ui.layoutId(handle);
                if (!member || !ui.find(*member) || ui.removalPending(*member) || ui.pageMembers_.contains(*member) ||
                    ui.dialogMember(*member) || !members.insert(*member).second)
                    return refuse(u"pages must have distinct live members that belong to no page or dialog");
            }
        }
        return {};
    }
    static NavigationListHandle create(UiState& ui, Component component, std::vector<NavigationPage> pages,
                                       std::size_t initial) {
        CreationScope scope(ui, component);
        const Id id = PageModule::add(ui, std::move(component), std::move(pages), initial);
        return NavigationListHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<NavigationListHandle>;
using Pages = UiState::PageModule;
using S = ComponentState;
class NavigationList final : public ComponentType {
public:
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected}); }
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override { Pages::describe(ui, c.id, s); }
    void describeNode(const UiState&, const Component&, const ComponentSnapshot&, const NodeRef&, NodeSnapshot& n) const override { n.selectionRequired = true; }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { ComponentType::verbs(c, out); return; }
        if (c.admits(Admission::focus) || c.admits(Admission::select)) out.push_back(Verb::select);
        if (c.admits(Admission::focus)) out.push_back(Verb::focus);
        if (c.ui.hasMenu(c.component) && !c.ui.rendererFailed()) out.push_back(Verb::contextMenu);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        return Pages::perform(c.ui, c.ref, c.verb, Module::selectName, Module::focusName);
    }
    std::string_view name() const override { return "navigation_list"; }
    Role role() const override { return Role::list; }
    std::optional<Role> itemRole() const override { return Role::listItem; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<NavigationListHandle>(c); }
    int naturalWidth(const ComponentLayout& c) const override {
        auto semantic = c.ui.describe(c.component.id);
        int width = 0;
        for (const auto& option : semantic->items) width = std::max(width, static_cast<int>(c.measure.measure(option.label, c.placement.textSize).width));
        return std::max(scaled(c.scale, 160), width + scaled(c.scale, 48));
    }
    void arrange(ComponentLayout& c) const override {
        auto semantic = *c.ui.describe(c.component.id);
        int line = c.measure.lineHeight(c.placement.textSize);
        bool material = AppearanceCalls(c.appearance, c.ui).name() == "Material-inspired";
        int padding = material ? 32 : 16;
        if (c.ui.presentation().density == Density::compact) padding /= 2;
        int height = std::max({scaled(c.scale, 24), line + scaled(c.scale, padding), line + 2 * focusRingWidth(c.ui, c.appearance, c.scale)});
        for (std::size_t i = 0; i < semantic.items.size(); ++i) {
            int y = static_cast<int>(i) * height;
            c.placement.options.push_back({0, y, c.width, height});
            auto label = semantic.items[i].label;
            if (!semantic.items[i].enabled) label += u" (disabled)";
            c.placement.lines.push_back({{scaled(c.scale, 16), y + (height-line)/2, c.width-scaled(c.scale, 32), line}, std::move(label)});
        }
        c.placement.bounds = {0, 0, c.width, height * static_cast<int>(semantic.items.size())};
    }
    void paint(ComponentPaint& c) const override {
        auto palette = c.palette();
        bool material = AppearanceCalls(c.appearance, c.ui).name() == "Material-inspired";
        c.fill(c.placement.bounds, material ? palette.surface : palette.panel);
        if (!material) c.fill({c.placement.bounds.x+c.placement.bounds.w-scaled(c.scale,1), c.placement.bounds.y, scaled(c.scale,1), c.placement.bounds.h}, palette.border);
        for (std::size_t i=0; i<c.placement.options.size(); ++i) {
            const auto& option = c.semantics.items[i]; auto rect = c.placement.options[i];
            const int radius = material ? rect.h / 2 : scaled(c.scale, 6);
            ComponentPaint::RingShape shape{rect, radius, radius};
            // Programmatic focus can frame a page without selecting it.
            if (c.focusVisible && c.semantics.candidate == option.value)
                shape = c.focusRing(rect, radius, material ? palette.surface : palette.panel, c.semantics.invalid);
            if (option.selected) {
                marked(c, PaintRole::selection, [&] {
                    c.rounded(shape.inner, shape.innerRadius, palette.selection);
                    if (!material) c.fill({shape.inner.x, shape.inner.y, scaled(c.scale, 3), shape.inner.h}, palette.accent);
                });
            }
            if (c.hovered(option.value)) c.hover(shape.inner, shape.innerRadius);
            const auto& line = c.placement.lines[i];
            c.text(line.text, c.placement.textSize, line.bounds.x, line.bounds.y, option.enabled && c.semantics.enabled ? palette.text : palette.muted);
        }
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override {
        return plainKey(key) && (key.key == Key::up || key.key == Key::down || key.key == Key::home || key.key == Key::end);
    }
    Result keyDown(UiState& ui, KeyPress key) const override { return Module::selectByKey(ui, key); }
    bool ignoresPress(const UiState& ui, const Component& c, std::optional<std::size_t> option) const override {
        return Module::refusesPress(ui, c.id, option);
    }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override { ui.armPointer(c.id, option); }
    Result pointerUp(UiState& ui, const PointerRelease& release) const override {
        return Pages::release(ui, release.id, release.pressedOption, release.option);
    }
};
}
const ComponentType& navigationListType() {
    static const NavigationList type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using NavigationModule = detail::UiState::TypeModule<NavigationListHandle>;
using NavigationPages = detail::UiState::PageModule;
Query<NavigationListHandle> Ui::addNavigationList(ComponentConfig config, std::vector<NavigationPage> pages,
                                                  OptionValue initial) {
    constexpr std::string_view operation = "Ui::addNavigationList";
    return detail::publicBoundary(state_.get(), [&]() -> Query<NavigationListHandle> {
        detail::Component component(ComponentKind::navigationList, std::move(config));
        if (auto admitted = detail::admitCreation(*state_, component, operation); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        // Only after admission: the pages are checked against this UI's components, on its thread.
        std::size_t index = 0;
        if (auto valid = NavigationModule::validPages(*state_, pages, initial, index); !valid) {
            auto refused = state_->rejectUsage(operation, std::move(valid.message), component.id);
            return {refused.status, std::move(refused.message), std::nullopt};
        }
        return {Status::ok, {}, NavigationModule::create(*state_, std::move(component), std::move(pages), index)};
    }, operation);
}
Result NavigationListHandle::select(OptionValue page) const {
    return detail::UiState::execute(*this, NavigationPages::activate(id_, page, NavigationModule::selectName));
}
Result NavigationListHandle::addMember(OptionValue page, ComponentHandle component) const {
    return detail::UiState::execute(*this, NavigationPages::addMember(id_, page, component));
}
Result NavigationListHandle::focus() const {
    return detail::UiState::execute(*this, NavigationPages::focus(id_, NavigationModule::focusName));
}
Result NavigationListHandle::focus(OptionValue page) const {
    return detail::UiState::execute(*this, NavigationPages::focusPage(id_, page, NavigationModule::focusName));
}
Result NavigationListHandle::enablePage(OptionValue page, bool enabled) const {
    return detail::UiState::execute(*this, NavigationPages::enablePage(id_, page, enabled));
}
Result NavigationListHandle::onPageChange(std::function<void(OptionValue, OptionValue)> callback) const {
    return detail::UiState::execute(
        *this, NavigationPages::onPageChange(id_, callback, "NavigationListHandle::onPageChange"));
}
Query<ComponentSnapshot> NavigationListHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<OptionValue> NavigationListHandle::selected() const {
    return detail::UiState::operate(*this, [&]() -> Query<OptionValue> { return NavigationPages::active(*ui_, id_); });
}
}
