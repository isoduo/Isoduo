// The navigation list component type module (module.hpp says what a module holds). Its per-instance state and what it
// does with pages are also the tabs' (pages.hpp).
#include "pages.hpp"
#include <set>

namespace isoduo {
namespace detail {
template <> struct TypeModule<NavigationListHandle> {
    // ---- State: the pages, with the selected one, the keyboard candidate and the page change callback.
    using State = PagesState;
    // ---- Operations. The rest are the pages' own, under these names where a name is the type's.
    static constexpr std::string_view selectName = "NavigationListHandle::select";
    static constexpr std::string_view focusName = "NavigationListHandle::focus";
    // ---- Input.
    // Up, down, home and end select the next enabled page in that direction; nothing wraps. The framework delivers a key inside
    // its own operation scope, so none is opened here.
    static Result selectByKey(ComponentWrite& c, KeyPress key) {
        if (auto r = c.available(); !r) return r;
        std::optional<OptionValue> chosen;
        if (auto r = c.inspectInstance("NavigationList::selectByKey", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& t = PageModule::pagesOf(instance);
            int index = static_cast<int>(t.candidate), last = static_cast<int>(t.pages.size()) - 1;
            if (key.key == Key::home) index = -1;
            else if (key.key == Key::end) index = last + 1;
            else if (key.key != Key::up && key.key != Key::down) return {};
            const int direction = key.key == Key::up || key.key == Key::end ? -1 : 1;
            for (index += direction; index >= 0 && index <= last; index += direction) {
                const auto& page = t.pages[static_cast<std::size_t>(index)];
                if (page.enabled) { chosen = page.value; break; }
            }
            return {};
        }); !r) return r;
        return chosen ? PageModule::activateByInput(c, std::move(*chosen)) : Result{};
    }
    static bool refusesPress(const ComponentRead& c, std::optional<std::size_t> option) {
        if (!option) return false;
        bool refuses = true;
        c.inspectInstance("NavigationList::refusesPress", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& pages = PageModule::pagesOf(instance).pages;
            refuses = *option >= pages.size() || !pages[*option].enabled;
            return {};
        });
        return refuses;
    }
    // ---- Creation.
    // The index of the initial page, or why the pages are refused.
    static Result validPages(const ComponentRead& c, const std::vector<NavigationPage>& pages, const OptionValue& initial,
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
                auto member = c.eligiblePageMember(handle);
                if (!member || !members.insert(*member).second)
                    return refuse(u"pages must have distinct live members that belong to no page or dialog");
            }
        }
        return {};
    }
};

namespace {
using Module = TypeModule<NavigationListHandle>;
using Pages = PageModule;
using S = ComponentState;
class NavigationList final : public ComponentType {
public:
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected}); }
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override { Pages::describe(c, s); }
    void describeNode(const ComponentRead&, const ComponentSnapshot&, const NodeRef&, NodeSnapshot& n) const override { n.selectionRequired = true; }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { ComponentType::verbs(c, out); return; }
        if (c.admits(Admission::focus) || c.admits(Admission::select)) out.push_back(Verb::select);
        if (c.admits(Admission::focus)) out.push_back(Verb::focus);
        const auto read = c.read();
        if (read.hasMenu() && !read.rendererFailed()) out.push_back(Verb::contextMenu);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        auto write = c.write();
        return Pages::perform(write, c.ref, c.verb, Module::selectName, Module::focusName);
    }
    std::string_view name() const override { return "navigation_list"; }
    Role role() const override { return Role::list; }
    std::optional<Role> itemRole() const override { return Role::listItem; }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<NavigationListHandle>(); }
    int naturalWidth(const ComponentLayout& c) const override {
        auto semantic = c.read().describe();
        int width = 0;
        for (const auto& option : semantic->items) width = std::max(width, static_cast<int>(c.measure.measure(option.label, c.placement.textSize).width));
        return std::max(scaled(c.scale, 160), width + scaled(c.scale, 48));
    }
    void arrange(ComponentLayout& c) const override {
        const auto read = c.read();
        auto semantic = c.describe();
        int line = c.measure.lineHeight(c.placement.textSize);
        bool material = read.appearanceCalls(c.appearance).name() == "Material-inspired";
        int padding = material ? 32 : 16;
        if (read.settings().density == Density::compact) padding /= 2;
        int height = std::max({scaled(c.scale, 24), line + scaled(c.scale, padding), line + 2 * read.focusRingWidth(c.appearance, c.scale)});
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
        bool material = c.read().appearanceCalls(c.appearance).name() == "Material-inspired";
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
    bool handlesKey(const ComponentRead&, KeyPress key) const override {
        return plainKey(key) && (key.key == Key::up || key.key == Key::down || key.key == Key::home || key.key == Key::end);
    }
    Result keyDown(ComponentWrite& c, KeyPress key) const override { return Module::selectByKey(c, key); }
    bool ignoresPress(const ComponentRead& c, std::optional<std::size_t> option) const override {
        return Module::refusesPress(c, option);
    }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t> option) const override { c.armPointer(option); }
    Result pointerUp(ComponentWrite& c, const PointerRelease& release) const override {
        return Pages::release(c, release.pressedOption, release.option);
    }
};
}
const ComponentType& navigationListType() {
    static const NavigationList type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using NavigationModule = detail::TypeModule<NavigationListHandle>;
using NavigationPages = detail::PageModule;
Query<NavigationListHandle> Ui::addNavigationList(ComponentConfig config, std::vector<NavigationPage> pages,
                                                  OptionValue initial) {
    std::size_t index = 0;  // the initial page, found by the check and used by the start
    return detail::add<NavigationListHandle>(state_.get(), ComponentKind::navigationList, std::move(config),
        "Ui::addNavigationList",
        [&pages, &index](detail::ComponentWrite& c) { NavigationPages::start(c, std::move(pages), index); },
        [&pages, &initial, &index](const detail::ComponentRead& c) { return NavigationModule::validPages(c, pages, initial, index); });
}
Result NavigationListHandle::select(OptionValue page) const {
    return detail::execute(*this, NavigationPages::activate(page, NavigationModule::selectName));
}
Result NavigationListHandle::addMember(OptionValue page, ComponentHandle component) const {
    return detail::execute(*this, NavigationPages::addMember(page, component));
}
Result NavigationListHandle::focus() const {
    return detail::execute(*this, NavigationPages::focus(NavigationModule::focusName));
}
Result NavigationListHandle::focus(OptionValue page) const {
    return detail::execute(*this, NavigationPages::focusPage(page, NavigationModule::focusName));
}
Result NavigationListHandle::enablePage(OptionValue page, bool enabled) const {
    return detail::execute(*this, NavigationPages::enablePage(page, enabled));
}
Result NavigationListHandle::onPageChange(std::function<void(OptionValue, OptionValue)> callback) const {
    return detail::execute(*this, NavigationPages::onPageChange(callback, "NavigationListHandle::onPageChange"));
}
Query<ComponentSnapshot> NavigationListHandle::describe() const {
    return detail::describeOf(*this);
}
Query<OptionValue> NavigationListHandle::selected() const {
    return detail::inquire(*this, [](const detail::ComponentRead& c) { return NavigationPages::active(c); });
}
}
#include "component_wall.hpp"
