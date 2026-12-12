#pragma once
// What the two paged component types, tabs and the navigation list, share: the state of their pages, the operations on
// pages, their description and their input. Each module says what its public functions are called. Both reach the shared
// UI foundation only through the component context (ADR 0024): a check step takes the read layer, an apply step the write
// layer. The foundation keeps each member's owner and page index. It asks this module about the page itself.
#include "module.hpp"
#include <functional>
#include <stdexcept>

namespace isoduo::detail {
// A page as the state keeps it: its members by ID only. The read layer sees this state, and the handles of the
// application's TabPage would let it change the components they name.
struct StoredPage {
    OptionValue value;
    std::u16string label;
    bool enabled = true;
    std::vector<Id> members;
};
// The instance state of tabs and of a navigation list: the pages with the active one, the keyboard candidate and the page
// change callback.
struct PagesState final : InstanceState {
    std::vector<StoredPage> pages;
    std::size_t active = 0, candidate = 0;
    bool switching = false;
    StoredCallback<std::function<void(OptionValue, OptionValue)>> changed;
};

struct PageModule {
    static std::size_t indexOf(const PagesState& state, const OptionValue& page) {
        const auto it = std::find_if(state.pages.begin(), state.pages.end(), [&](const auto& p) { return p.value == page; });
        return static_cast<std::size_t>(it - state.pages.begin());  // pages.size(): unknown
    }
    // The pages of a component known to have them; a missing state is an internal framework error.
    template <class Layer> static auto& pagesOf(Layer& c) {
        auto* state = c.template state<PagesState>();
        if (!state) throw std::logic_error("Component has no pages");
        return *state;
    }
    static std::size_t memberCount(ComponentRead::Instance c) {
        std::size_t members = 0;
        if (const auto* state = c.state<PagesState>())
            for (const auto& page : state->pages) members += page.members.size();
        return members;
    }
    static void removeMember(ComponentWrite::Instance c, std::size_t index, const Id& id) {
        std::erase(pagesOf(c).pages[index].members, id);
    }
    static bool active(ComponentRead::Instance c, std::size_t index) { return pagesOf(c).active == index; }
    static const OptionValue& value(ComponentRead::Instance c, std::size_t index) { return pagesOf(c).pages[index].value; }
    // ---- Operations. Synchronous steps borrow the caller's arguments so declaring them cannot allocate.
    // The tabs' bound action keeps nullopt by value and looks up the keyboard candidate when it runs.
    using PageTarget = std::optional<std::reference_wrapper<const OptionValue>>;
    static const OptionValue& target(const PagesState& state, PageTarget page) {
        return page ? page->get() : state.pages[state.candidate].value;
    }
    // activate is the tabs' activate and the navigation list's select.
    static auto activate(PageTarget page, std::string_view name) {
        return Operation{name,
            [page](const ComponentRead& c, const UsageError& usage) -> Result {
                const auto& t = pagesOf(c);
                const auto& value = target(t, page);
                if (auto r = c.availableOption(value); !r) return r;
                if (t.switching) return {Status::busy, u"Page change is already in progress"};
                const auto index = indexOf(t, value);
                if (index == t.pages.size()) return usage(u"Unknown page");
                if (!t.pages[index].enabled) return {Status::disabled, u"Page is disabled"};
                return {};
            },
            [page](ComponentWrite& c) -> Result {
                auto& t = pagesOf(c);
                const OptionValue chosen = target(t, page);
                const auto next = indexOf(t, chosen);
                t.switching = true;
                struct SwitchingGuard { bool& flag; ~SwitchingGuard() { flag = false; } } guard{t.switching};
                if (next == t.active) { t.candidate = next; return {}; }
                // Finish an edit while its page is still admitted.
                if (c.focusInPage(t.active))
                    if (auto r = c.pullFocus(); !r) return r;
                c.closeOverlays();
                auto old = t.pages[t.active].value;
                t.active = t.candidate = next;
                c.refreshTooltips();
                if (t.changed && !c.callApplication("activateTab: notify", [&] { t.changed.get()(old, chosen); }))
                    return {Status::failed, u"Page change notification failed"};
                c.invalidate();
                return {};
            }};
    }
    // The host's own input (a key, a click, going to an error): the same declaration, with no usage diagnostics.
    static Result activateByInput(ComponentWrite& c, OptionValue page) {
        return c.runAsInput(activate(page, {}));
    }
    static auto focusPage(const OptionValue& page, std::string_view name) {
        return Operation{name,
            [&page](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto r = c.availableOption(page); !r) return r;
                const auto& t = pagesOf(c);
                const auto index = indexOf(t, page);
                if (index == t.pages.size()) return usage(u"Unknown page");
                if (!t.pages[index].enabled) return {Status::disabled, {}};
                return {};
            },
            [&page](ComponentWrite& c) -> Result {
                auto& t = pagesOf(c);
                const auto index = indexOf(t, page);
                if (auto r = c.focus(); !r) return r;
                // Blur callbacks can change page admission while focus moves.
                if (auto r = c.availableOption(page); !r) return r;
                if (!t.pages[index].enabled) return {Status::disabled, {}};
                t.candidate = index;
                c.requestReveal();
                c.invalidate();
                return {};
            }};
    }
    static auto focus(std::string_view name) {
        return Operation{name,
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return c.focusable();
            },
            [](ComponentWrite& c) { return c.focus(); }};
    }
    static auto enablePage(const OptionValue& page, bool enabled) {
        return Operation{"enablePage",
            [&page, enabled](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto r = c.configurationAccess(); !r) return r;
                const auto& t = pagesOf(c);
                const auto index = indexOf(t, page);
                if (index == t.pages.size()) return usage(u"Unknown page");
                if (!enabled && index == t.active) return usage(u"Active page cannot be disabled");
                return {};
            },
            [&page, enabled](ComponentWrite& c) -> Result {
                auto& t = pagesOf(c);
                const auto index = indexOf(t, page);
                t.pages[index].enabled = enabled;
                if (!enabled && index == t.candidate) t.candidate = t.active;
                c.invalidate();
                return {};
            }};
    }
    static auto addMember(const OptionValue& page, const ComponentHandle& component) {
        return Operation{"addMember",
            [&page, &component](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto r = c.configurationAccess(); !r) return r;
                const auto member = c.idOf(component);
                if (!member || !c.exists(*member) || c.removalPending(*member) || c.inPage(*member) || c.inDialog(*member))
                    return usage(u"The member must be live in this UI and belong to no page or dialog");
                const auto& t = pagesOf(c);
                if (indexOf(t, page) == t.pages.size()) return usage(u"Unknown page");
                return {};
            },
            [&page, &component](ComponentWrite& c) -> Result {
                auto& t = pagesOf(c);
                const auto index = indexOf(t, page);
                const auto member = *c.idOf(component);
                t.pages[index].members.push_back(member);
                c.holdPageMember(member, index);
                c.invalidate();
                return {};
            }};
    }
    static auto onPageChange(std::function<void(OptionValue, OptionValue)>& callback, std::string_view name) {
        return Operation{name,
            [](const ComponentRead& c, const UsageError&) { return c.configurationAccess(); },
            [&callback](ComponentWrite& c) -> Result { pagesOf(c).changed = std::move(callback); return {}; }};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the pages have none.
    static std::optional<Result> perform(ComponentWrite& c, const NodeRef& ref, Verb verb, std::string_view activateName,
                                         std::string_view focusName) {
        if (ref.item) {
            const OptionValue page = *ref.item;
            if (verb == Verb::select) return c.perform(activate(page, activateName));
            if (verb == Verb::focus) return c.perform(focusPage(page, focusName));
        } else if (verb == Verb::focus) {
            return c.perform(focus(focusName));
        }
        return std::nullopt;
    }
    // ---- Creation, once the type has accepted the pages: the component's members and its first page.
    static void start(ComponentWrite& c, std::vector<TabPage> pages, std::size_t initial) {
        auto& state = pagesOf(c);
        for (std::size_t i = 0; i < pages.size(); ++i) {
            auto& page = pages[i];
            StoredPage stored{std::move(page.value), std::move(page.label), page.enabled, {}};
            for (const auto& handle : page.members) {
                stored.members.push_back(*c.idOf(handle));
                c.holdPageMember(stored.members.back(), i);
            }
            state.pages.push_back(std::move(stored));
        }
        state.active = state.candidate = initial;
    }
    // ---- Queries and description.
    static Query<OptionValue> active(const ComponentRead& c) {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        const auto& t = pagesOf(c);
        return {Status::ok, {}, t.pages.at(t.active).value};
    }
    // The candidate, the options with their error marks, the selected page's label.
    static void describe(const ComponentRead& c, ComponentSnapshot& s) {
        const auto* t = c.state<PagesState>();
        if (!t || t->pages.empty()) return;  // a navigation list supplied as data has no pages
        s.candidate = t->pages[t->candidate].value;
        for (std::size_t i = 0; i < t->pages.size(); ++i) {
            const auto& page = t->pages[i];
            bool invalid = false;
            for (const auto& member : page.members)
                if (c.hasError(member)) { invalid = true; break; }
            s.items.push_back({page.value, page.label, page.enabled, i == t->active, invalid});
            if (i == t->active) s.value = page.label;
        }
    }
    // ---- Input. A release over the page the press armed selects it.
    static Result release(ComponentWrite& c, std::optional<std::size_t> pressed, std::optional<std::size_t> released) {
        const auto& pages = pagesOf(c).pages;
        if (!pressed || pressed != released || *released >= pages.size()) return {};
        return activateByInput(c, pages[*released].value);
    }
};
}
