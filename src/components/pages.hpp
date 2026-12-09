#pragma once
// What the two paged component types, tabs and the navigation list, share: the operations on pages, their description
// and their input. Both keep a UiState::PagesState per instance; each module says what its public functions are called.
#include "module.hpp"

namespace isoduo::detail {
struct UiState::PageModule {
    static std::size_t indexOf(const PagesState& state, const OptionValue& page) {
        const auto it = std::find_if(state.pages.begin(), state.pages.end(), [&](const auto& p) { return p.value == page; });
        return static_cast<std::size_t>(it - state.pages.begin());  // pages.size(): unknown
    }
    // ---- Operations. Each declaration borrows its arguments until it has run; `name` is the public function's.
    // activate is the tabs' activate and the navigation list's select.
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
    // The host's own input (a key, a click, going to an error): the same declaration, with no usage diagnostics.
    static Result activateByInput(UiState& ui, const Id& id, OptionValue page) {
        return ui.runOperation(id, CallChannel::semantic, activate(id, page, {}));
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
    static auto focus(const Id& id, std::string_view name) {
        return Operation{name,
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
    static auto onPageChange(const Id& id, std::function<void(OptionValue, OptionValue)>& callback,
                             std::string_view name) {
        return Operation{name,
            [&id](UiState& ui, const UsageError&) { return ui.configurationAccess(id); },
            [&id, &callback](UiState& ui) -> Result { ui.pagesAt(id).changed = std::move(callback); return {}; }};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the pages have none.
    static std::optional<Result> perform(UiState& ui, const NodeRef& ref, Verb verb, std::string_view activateName,
                                         std::string_view focusName) {
        const Id id = ref.id;  // a callback may change the caller's reference
        if (ref.item) {
            const OptionValue page = *ref.item;
            if (verb == Verb::select) return ui.performDeclared(id, activate(id, page, activateName));
            if (verb == Verb::focus) return ui.performDeclared(id, focusPage(id, page, focusName));
        } else if (verb == Verb::focus) {
            return ui.performDeclared(id, focus(id, focusName));
        }
        return std::nullopt;
    }
    // ---- Creation, once the type has accepted the pages: the instance, its members and its first page.
    static Id add(UiState& ui, Component component, std::vector<TabPage> pages, std::size_t initial) {
        Id id = ui.addInstance(std::move(component));
        for (std::size_t i = 0; i < pages.size(); ++i)
            for (const auto& handle : pages[i].members) ui.pageMembers_.emplace(*ui.layoutId(handle), std::make_pair(id, i));
        auto& state = ui.pagesAt(id);
        state.pages = std::move(pages);
        state.active = state.candidate = initial;
        return id;
    }
    // ---- Queries and description.
    static Query<OptionValue> active(const UiState& ui, const Id& id) {
        if (auto r = ui.configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
        const auto& t = ui.pagesAt(id);
        return {Status::ok, {}, t.pages.at(t.active).value};
    }
    // The candidate, the options with their error marks, the selected page's label.
    static void describe(const UiState& ui, std::string_view id, ComponentSnapshot& s) {
        const auto* t = ui.instanceState<PagesState>(id);
        if (!t || t->pages.empty()) return;  // a navigation list supplied as data has no pages
        s.candidate = t->pages[t->candidate].value;
        for (std::size_t i = 0; i < t->pages.size(); ++i) {
            const auto& page = t->pages[i];
            bool invalid = false;
            for (const auto& member : page.members) {
                auto memberId = ui.layoutId(member);
                if (memberId) {
                    auto error = ui.errors_.find(*memberId);
                    if (error != ui.errors_.end() && !error->second.empty()) { invalid = true; break; }
                }
            }
            s.items.push_back({page.value, page.label, page.enabled, i == t->active, invalid});
            if (i == t->active) s.value = page.label;
        }
    }
    // ---- Input. A release over the page the press armed selects it.
    static Result release(UiState& ui, const Id& id, std::optional<std::size_t> pressed,
                          std::optional<std::size_t> released) {
        const auto& pages = ui.pagesAt(id).pages;
        if (!pressed || pressed != released || *released >= pages.size()) return {};
        return activateByInput(ui, id, pages[*released].value);
    }
};
}
