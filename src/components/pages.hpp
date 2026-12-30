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
    std::weak_ptr<void> switching;  // the active operation owns the guard across application calls
    ReplaceableCallback<std::function<void(OptionValue, OptionValue)>> changed;
};

struct PageModule {
    static std::size_t indexOf(const PagesState& state, const OptionValue& page) {
        const auto it = std::find_if(state.pages.begin(), state.pages.end(), [&](const auto& p) { return p.value == page; });
        return static_cast<std::size_t>(it - state.pages.begin());  // pages.size(): unknown
    }
    // The pages of a component known to have them; a missing state is an internal framework error.
    template <class Instance> static auto& pagesOf(Instance& c) {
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
    static Result enabledPage(const PagesState& state, std::size_t index) {
        return state.pages[index].enabled ? Result{} : Result{Status::disabled, u"Page is disabled"};
    }
    // activate is the tabs' activate and the navigation list's select.
    static auto activate(PageTarget page, std::string_view name) {
        return Operation{name,
            [page, name](const ComponentRead& c, const UsageError& usage) -> Result {
                OptionValue value;
                if (auto r = c.inspectInstance(name, [&](const ComponentRead::Instance& instance, bool) -> Result {
                    value = target(pagesOf(instance), page);
                    return {};
                }); !r) return r;
                if (auto r = c.availableOption(value); !r) return r;
                auto admission = c.inspectInstance(name, [&](const ComponentRead::Instance& instance, bool) -> Result {
                    const auto& t = pagesOf(instance);
                    if (!t.switching.expired()) return {Status::busy, u"Page change is already in progress"};
                    const auto index = indexOf(t, value);
                    if (index == t.pages.size()) return {Status::invalidValue, {}};
                    if (!t.pages[index].enabled) return {Status::disabled, u"Page is disabled"};
                    return {};
                });
                return admission.status == Status::invalidValue ? usage(u"Unknown page") : admission;
            },
            [page, name](ComponentWrite& c) -> Result {
                OptionValue chosen;
                std::size_t previous = 0, next = 0;
                std::shared_ptr<void> transition;
                if (auto r = c.updateInstance(name, [&](ComponentWrite::Instance& instance) -> Result {
                    auto& t = pagesOf(instance);
                    chosen = target(t, page);
                    previous = t.active;
                    next = indexOf(t, chosen);
                    if (next == previous) t.candidate = next;
                    else t.switching = transition = std::make_shared<int>(0);
                    return {};
                }); !r || !transition) return r;

                // Finish an edit while its page is still admitted.
                if (c.focusInPage(previous))
                    if (auto r = c.pullFocus(); !r) return r;
                if (auto r = c.availableOption(chosen); !r) return r;
                if (auto r = c.inspectInstance(name, [&](const ComponentRead::Instance& instance, bool) -> Result {
                    return enabledPage(pagesOf(instance), next);
                }); !r) return r;
                c.closeOverlays();
                if (auto r = c.available(); !r) return r;
                OptionValue old;
                if (auto r = c.updateInstance(name, [&](ComponentWrite::Instance& instance) -> Result {
                    auto& t = pagesOf(instance);
                    if (auto admitted = enabledPage(t, next); !admitted) return admitted;
                    old = t.pages[t.active].value;
                    t.active = t.candidate = next;
                    return {};
                }); !r) return r;
                c.refreshTooltips();
                std::shared_ptr<std::function<void(OptionValue, OptionValue)>> held;
                if (auto r = c.updateInstance(name, [&](ComponentWrite::Instance& instance) -> Result {
                    held = pagesOf(instance).changed.hold();
                    return {};
                }); !r) return r;
                const auto changed = held ? *held : std::function<void(OptionValue, OptionValue)>{};
                if (changed && !c.callApplication("activateTab: notify", [&] { changed(old, chosen); }))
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
                const auto access = c.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
                    const auto& t = pagesOf(instance);
                    const auto index = indexOf(t, page);
                    if (index == t.pages.size()) return {Status::invalidValue, {}};
                    if (!t.pages[index].enabled) return {Status::disabled, {}};
                    return {};
                });
                return access.status == Status::invalidValue ? usage(u"Unknown page") : access;
            },
            [&page, name](ComponentWrite& c) -> Result {
                const OptionValue chosen = page;
                if (auto r = c.focus(); !r) return r;
                // Blur callbacks can change page admission while focus moves.
                if (auto r = c.availableOption(chosen); !r) return r;
                if (auto r = c.updateInstance(name, [&](ComponentWrite::Instance& instance) -> Result {
                    auto& t = pagesOf(instance);
                    const auto index = indexOf(t, chosen);
                    if (!t.pages[index].enabled) return {Status::disabled, {}};
                    t.candidate = index;
                    return {};
                }); !r) return r;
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
                bool known = false, active = false;
                if (auto access = c.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
                        const auto& t = pagesOf(instance);
                        const auto index = indexOf(t, page);
                        known = index != t.pages.size();
                        active = index == t.active;
                        return {};
                    }); !access) return access;
                if (!known) return usage(u"Unknown page");
                if (!enabled && active) return usage(u"Active page cannot be disabled");
                return {};
            },
            [&page, enabled](ComponentWrite& c) -> Result {
                if (auto r = c.updateInstance("enablePage", [&](ComponentWrite::Instance& instance) -> Result {
                    auto& t = pagesOf(instance);
                    const auto index = indexOf(t, page);
                    t.pages[index].enabled = enabled;
                    if (!enabled && index == t.candidate) t.candidate = t.active;
                    return {};
                }); !r) return r;
                c.invalidate();
                return {};
            }};
    }
    static auto addMember(const OptionValue& page, const ComponentHandle& component) {
        return Operation{"addMember",
            [&page, &component](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto r = c.configurationAccess(); !r) return r;
                if (!c.eligiblePageMember(component))
                    return usage(u"The member must be live in this UI and belong to no page or dialog");
                const auto access = c.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
                    const auto& t = pagesOf(instance);
                    return indexOf(t, page) == t.pages.size() ? Result{Status::invalidValue, {}} : Result{};
                });
                return access.status == Status::invalidValue ? usage(u"Unknown page") : access;
            },
            [&page, &component](ComponentWrite& c) -> Result {
                if (auto r = c.updateInstance("addMember", [&](ComponentWrite::Instance& instance) -> Result {
                    auto& t = pagesOf(instance);
                    const auto index = indexOf(t, page);
                    t.pages[index].members.push_back(c.holdPageMember(component, index));
                    return {};
                }); !r) return r;
                c.invalidate();
                return {};
            }};
    }
    static auto onPageChange(std::function<void(OptionValue, OptionValue)>& callback, std::string_view name) {
        return Operation{name,
            [](const ComponentRead& c, const UsageError&) { return c.configurationAccess(); },
            [&callback, name](ComponentWrite& c) -> Result {
                auto next = shareForReplacement(std::move(callback));
                decltype(next) retired;
                return c.updateInstance(name, [&](ComponentWrite::Instance& instance) -> Result {
                    retired = pagesOf(instance).changed.replace(std::move(next));
                    return {};
                });
            }};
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
        const auto installed = c.updateInstance("Pages::start", [&](ComponentWrite::Instance& instance) -> Result {
            auto& state = pagesOf(instance);
            for (std::size_t i = 0; i < pages.size(); ++i) {
                auto& page = pages[i];
                StoredPage stored{std::move(page.value), std::move(page.label), page.enabled, {}};
                for (const auto& handle : page.members) stored.members.push_back(c.holdPageMember(handle, i));
                state.pages.push_back(std::move(stored));
            }
            state.active = state.candidate = initial;
            return {};
        });
        if (!installed) throw std::logic_error("New paged component has no instance");
    }
    // ---- Queries and description.
    static Query<OptionValue> active(const ComponentRead& c) {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        std::optional<OptionValue> value;
        const auto access = c.inspectInstance("Pages::active", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& t = pagesOf(instance);
            value = t.pages.at(t.active).value;
            return {};
        });
        return {access.status, access.message, std::move(value)};
    }
    // The candidate, the options with their error marks, the selected page's label.
    static void describe(const ComponentRead& c, ComponentSnapshot& s) {
        c.inspectInstance("Pages::describe", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto* t = instance.state<PagesState>();
            if (!t || t->pages.empty()) return {};  // a navigation list supplied as data has no pages
            s.candidate = t->pages[t->candidate].value;
            for (std::size_t i = 0; i < t->pages.size(); ++i) {
                const auto& page = t->pages[i];
                s.items.push_back({page.value, page.label, page.enabled, i == t->active, c.pageHasError(i)});
                if (i == t->active) s.value = page.label;
            }
            return {};
        });
    }
    // ---- Input. A release over the page the press armed selects it.
    static Result release(ComponentWrite& c, std::optional<std::size_t> pressed, std::optional<std::size_t> released) {
        if (!pressed || pressed != released) return {};
        std::optional<OptionValue> chosen;
        if (auto r = c.inspectInstance("Pages::release", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& pages = pagesOf(instance).pages;
            if (*released < pages.size()) chosen = pages[*released].value;
            return {};
        }); !r) return r;
        return chosen ? activateByInput(c, std::move(*chosen)) : Result{};
    }
};
}
