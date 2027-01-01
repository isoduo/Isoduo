#include <gtest/gtest.h>
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include "core_internal.hpp"
#include "component_type.hpp"
#include "test_probe.hpp"
#include "check.hpp"
#include "fake_measure.hpp"
#include <algorithm>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <type_traits>

using namespace isoduo;
using test::check;
using test::CallingMeasure;
namespace {
const std::vector<OptionItem> choices{{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}};
struct RemovableKind {
    ComponentKind kind;
    ComponentHandle (*create)(Ui&, ComponentConfig);
};
const RemovableKind removableKinds[] = {
    {ComponentKind::label, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addLabel(std::move(c))); }},
    {ComponentKind::textField, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addTextField(std::move(c))); }},
    {ComponentKind::checkbox, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addCheckbox(std::move(c))); }},
    {ComponentKind::radioGroup, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addRadioGroup(std::move(c), choices)); }},
    {ComponentKind::slider, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addSlider(std::move(c), {0, 100, 5})); }},
    {ComponentKind::progress, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addProgress(std::move(c))); }},
    {ComponentKind::dropdown, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addDropdown(std::move(c), choices)); }},
    {ComponentKind::list, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addList(std::move(c), choices)); }},
    {ComponentKind::button, [](Ui& ui, ComponentConfig c) -> ComponentHandle { return test::requireValue(ui.addButton(std::move(c))); }},
};
ComponentHandle make(Ui& ui, const RemovableKind& kind, std::string id = "removed") {
    return kind.create(ui, {.id = std::move(id), .label = u"Fallback"});
}
Result remove(const ComponentHandle& handle) {
    return std::visit([](const auto& h) -> Result {
        if constexpr (requires { h.remove(); }) return h.remove();
        else return {Status::notSupported, {}};
    }, handle);
}
Query<ComponentSnapshot> describe(const ComponentHandle& handle) {
    return std::visit([](const auto& h) -> Query<ComponentSnapshot> {
        if constexpr (requires { h.describe(); }) return h.describe();
        else return {Status::notSupported, {}, {}};
    }, handle);
}
using Subscribe = std::function<std::function<void()>(std::function<void()>)>;
Result connect(const ComponentHandle& handle, bool& changed, int& reads, Subscribe subscribe) {
    return std::visit([&](const auto& h) -> Result {
        using H = std::decay_t<decltype(h)>;
        if constexpr (std::is_same_v<H, LabelHandle> || std::is_same_v<H, TextFieldHandle>)
            return h.connectSource(Source<std::u16string>{[&] { ++reads; return std::u16string(changed ? u"Changed" : u"Initial"); }, subscribe});
        else if constexpr (std::is_same_v<H, CheckboxHandle>)
            return h.connectSource(Source<bool>{[&] { ++reads; return changed; }, subscribe});
        else if constexpr (std::is_same_v<H, SliderHandle> || std::is_same_v<H, ProgressHandle>)
            return h.connectSource(Source<int>{[&] { ++reads; return changed ? 80 : 20; }, subscribe});
        else if constexpr (std::is_same_v<H, RadioGroupHandle> || std::is_same_v<H, DropdownHandle> || std::is_same_v<H, ListHandle>)
            return h.connectSource(Source<std::optional<OptionValue>>{[&] { ++reads; return std::optional<OptionValue>{{changed ? "b" : "a"}}; }, subscribe});
        else return {Status::notSupported, {}};
    }, handle);
}
void allEightKindsCanBeRemoved() {
    for (const auto& kind : removableKinds) {
        std::cout << "ComponentKind " << static_cast<int>(kind.kind) << '\n';
        bool changed = false;
        int reads = 0, cancellations = 0, invalidations = 0;
        std::function<void()> notification;
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto handle = make(ui, kind);
        const bool readsSource = std::visit([](const auto& h) {
            return requires { h.connectSource(Source<std::u16string>{}); } || requires { h.connectSource(Source<bool>{}); } ||
                   requires { h.connectSource(Source<int>{}); } || requires { h.connectSource(Source<std::optional<OptionValue>>{}); };
        }, handle);
        const auto connected = connect(handle, changed, reads, [&](auto callback) {
            notification = std::move(callback);
            return [&] { ++cancellations; notification(); };
        });
        check(!readsSource || bool(connected), "Every source-bearing kind connects");
        auto savedNotification = notification;
        if (savedNotification) {
            auto initial = describe(handle);
            changed = true;
            savedNotification();
            check(test::requireValue(describe(handle)) != test::requireValue(initial), "A live source notification changes the displayed component snapshot");
            changed = false;
            savedNotification();
        }
        auto first = ui.addTextField({.id = "first", .label = u"First"}).value.value();
        auto last = ui.addTextField({.id = "last", .label = u"Last"}).value.value();
        test::FakeMeasure measure;
        auto tree = [&](int mode, bool includeRemoved) {
            std::vector<layout::Node> children{layout::component(first)};
            if (includeRemoved) children.push_back(layout::component(handle));
            children.push_back(layout::component(last));
            auto content = mode == 0 ? layout::column(std::move(children), 13) :
                           mode == 1 ? layout::row(std::move(children), 13) : layout::grid(std::move(children), 120, 13);
            return layout::scroll(std::move(content));
        };
        auto frame = [&](int mode, bool includeRemoved) {
            ScrollState scroll;
            return arrange(tree(mode, includeRemoved), ui, webAppearance(), measure, 300, 900, 1, scroll);
        };
        check(frame(0, true).items.size() == 3, "The original page includes the component");
        const bool focused = test::requireValue(describe(handle)).focusable;
        if (focused) check(bool(ui.semantics().perform({"removed"}, Verb::focus)), "A focusable component receives focus");
        int blurs = 0, focusMoves = 0;
        std::visit([&](const auto& h) {
            if constexpr (requires { h.onBlur([] {}); }) h.onBlur([&] { ++blurs; });
        }, handle);
        detail::access(ui).onFocus([&](const auto& from, const auto& to) { if (from == "removed" && to.empty()) ++focusMoves; });
        std::vector<SemanticEvent> events;
        auto subscription = test::requireValue(ui.semantics().subscribe([&](const auto& e) { events.push_back(e); }));
        check(bool(describe(handle)), "The component starts alive");
        auto trigger = ui.addButton({.id = "trigger", .label = u"Remove"}).value.value();
        auto groupButton = ui.addButton({.id = "group", .label = u"Group"}).value.value();
        trigger.bind([&] {
            check(bool(remove(handle)), "Owner removal is accepted inside a callback");
            check(cancellations == 0, "Physical teardown waits for the safe point");
            check(describe(handle).status == Status::notFound && ui.semantics().get({"removed"}).status == Status::notFound,
                  "Both interfaces refuse the pending component");
            std::visit([&](const auto& h) {
                if constexpr (std::is_constructible_v<ConfirmField, decltype(h)>)
                    check(ui.connectConfirmation(groupButton, {h}, [](const auto&) { return ConfirmationResult{}; }).status == Status::invalidValue,
                          "A pending field cannot enter a new confirmation group");
            }, handle);
            const int beforeReads = reads;
            invalidations = 0;
            detail::access(ui).onInvalidate([&] { ++invalidations; });
            changed = true;
            if (savedNotification) savedNotification();
            check(reads == beforeReads && invalidations == 0, "Pending source notifications neither read nor repaint");
            detail::access(ui).onInvalidate({});
            for (int mode = 0; mode < 3; ++mode) {
                auto pending = frame(mode, true), compact = frame(mode, false);
                check(pending.items.size() == 2 && pending.extent == compact.extent &&
                      pending.find(last)->bounds == compact.find(last)->bounds, "Pending removal also collapses during reentrant layout");
            }
            return Result{};
        });
        check(bool(trigger.invoke()), "The callback returns safely");
        check(blurs == 0 && focusMoves == (focused ? 1 : 0), "Removal skips field blur callbacks and keeps the host focus notification");
        check(cancellations == (readsSource ? 1 : 0), "Removal cancels the source once when present");
        check(describe(handle).status == Status::notFound, "A removed handle is invalid");
        check(remove(handle).status == Status::notFound, "Removal cannot be repeated");
        ui.semantics().dispatchEvents();
        check(std::any_of(events.begin(), events.end(), [](const auto& e) { return e.kind == SemanticEventKind::structureChanged; }),
              "The semantic tree announces the removed structure");
        for (int mode = 0; mode < 3; ++mode) {
            std::cout << "layout " << mode << '\n';
            auto stale = frame(mode, true);
            check(stale.result.status == Status::invalidValue && stale.items.empty(),
                  "A reference to a removed component invalidates column, row and grid layouts");
            auto updated = frame(mode, false);
            check(updated.result.status == Status::ok && updated.items.size() == 2 && updated.find(first) && updated.find(last),
                  "A tree rebuilt without the removed component lays out both survivors");
        }
        auto replacement = make(ui, kind);
        check(handle != replacement && describe(handle).status == Status::notFound, "Reusing an id never revives the old handle");
        const auto replacementBefore = describe(replacement);
        invalidations = 0;
        detail::access(ui).onInvalidate([&] { ++invalidations; });
        if (savedNotification) savedNotification();
        check(invalidations == 0 && test::requireValue(describe(replacement)) == test::requireValue(replacementBefore), "A late callback cannot reach the replacement");
        detail::access(ui).onInvalidate({});
        check(bool(first.remove()) && bool(last.remove()), "The surviving layout entries can also be removed");
        for (int mode = 0; mode < 3; ++mode) {
            auto empty = frame(mode, true);
            check(empty.items.empty() && empty.extent == 0, "A layout with every original instance removed has no residual gaps");
        }
    }
}
// Every built-in type, in ComponentKind order.
std::vector<RemovableKind> builtInKinds() {
    std::vector<RemovableKind> kinds(std::begin(removableKinds), std::end(removableKinds));
    static const std::vector<TabPage> pages{{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}};
    kinds.push_back({ComponentKind::drawingArea, [](Ui& ui, ComponentConfig c) -> ComponentHandle {
        return test::requireValue(ui.addDrawingArea({.id = std::move(c.id), .label = std::move(c.label)}));
    }});
    kinds.push_back({ComponentKind::tabs, [](Ui& ui, ComponentConfig c) -> ComponentHandle {
        return test::requireValue(ui.addTabs({.id = std::move(c.id)}, pages));
    }});
    kinds.push_back({ComponentKind::navigationList, [](Ui& ui, ComponentConfig c) -> ComponentHandle {
        return test::requireValue(ui.addNavigationList({.id = std::move(c.id)}, pages, {"one"}));
    }});
    std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.kind < b.kind; });
    return kinds;
}
// Hands the component what its type holds for the application: a source subscription, else a callback. Whatever it
// holds keeps `token` alive. True when it was a source.
bool attach(const ComponentHandle& handle, std::shared_ptr<int> token, int& reads, const Subscribe& subscribe) {
    bool changed = false;
    const auto connected = std::visit([&](const auto& h) -> Result {
        if constexpr (requires { h.bind(std::function<Result()>{}); })
            return h.bind([token] { return Result{}; });
        else if constexpr (requires { h.onDraw(std::function<Result(const DrawingEnvironment&)>{}); })
            return h.onDraw([token](const DrawingEnvironment&) { return Result{}; });
        else if constexpr (requires { h.onPageChange(std::function<void(OptionValue, OptionValue)>{}); })
            return h.onPageChange([token](OptionValue, OptionValue) {});
        else return {Status::notSupported, {}};
    }, handle);
    if (connected) return false;
    check(bool(connect(handle, changed, reads, [token, subscribe](std::function<void()> callback) {
        return std::function<void()>([token, cancel = subscribe(std::move(callback))] { cancel(); });
    })), "A type without a callback connects a source");
    return true;
}
// The release rules every built-in type keeps: what the application hands a component is
// released once, at its removal or with the Ui. Tabs and navigation lists have no remove(), so only the Ui ends them.
void everyBuiltInTypeReleasesWhatItHoldsOnce() {
    const auto kinds = builtInKinds();
    check(kinds.size() == 12, "The table lists the twelve built-in types");
    for (std::size_t i = 0; i < kinds.size(); ++i)
        check(static_cast<std::size_t>(kinds[i].kind) == i, "The table lists every ComponentKind once");
    for (const auto& kind : kinds) {
        std::cout << "ComponentKind " << static_cast<int>(kind.kind) << '\n';
        int reads = 0, cancellations = 0;
        bool throwing = false;
        std::function<void()> notification;
        const Subscribe subscribe = [&](std::function<void()> callback) {
            notification = std::move(callback);
            return std::function<void()>([&] {
                ++cancellations;
                if (throwing) throw std::runtime_error("unsubscribe failed");
            });
        };
        std::unique_ptr<Ui> uiOwner;
        ComponentHandle handle;
        std::weak_ptr<int> held;
        bool hasSource = false;
        const auto start = [&] {
            cancellations = 0;
            uiOwner = test::createUi();
            handle = make(*uiOwner, kind);
            auto token = std::make_shared<int>(0);
            held = token;
            hasSource = attach(handle, std::move(token), reads, subscribe);
            check(!held.expired(), "A live component keeps what it was handed");
        };
        // Kept: the end of the Ui releases it.
        start();
        const int expected = hasSource ? 1 : 0;
        uiOwner.reset();
        check(held.expired() && cancellations == expected && describe(handle).status == Status::notFound,
              "The end of the Ui releases everything once");
        start();
        if (kind.kind == ComponentKind::tabs || kind.kind == ComponentKind::navigationList) {
            check(remove(handle).status == Status::notSupported, "A paged component cannot be removed");
            continue;
        }
        // Removed: released at once, and neither a late notification nor the Ui's end reaches it again.
        check(bool(remove(handle)) && held.expired() && cancellations == expected &&
              describe(handle).status == Status::notFound, "Removal releases everything once");
        const int readsBefore = reads;
        if (notification) notification();
        check(reads == readsBefore, "A removed component is no longer read");
        uiOwner.reset();
        check(cancellations == expected, "The end of the Ui does not cancel a removed source again");
        if (!hasSource) continue;
        // A cancellation that throws stops the Ui.
        start();
        throwing = true;
        remove(handle);
        const std::string_view site = "releaseInstanceState: unsubscribe";
        const auto& stop = uiOwner->stopReason();
        check(stop && stop->kind == StopReasonKind::applicationException && stop->message == "unsubscribe failed",
              "A failing cancellation stops the Ui");
        if (stop && stop->where != site)
            throw std::runtime_error("Stopped at \"" + stop->where + "\" instead of " + std::string(site));
        throwing = false;
    }
}
// A drawing area has no source; what the application hands it are its draw and frame callbacks. The generic release
// drops them with the component, or with the Ui.
void drawingAreaCallbacksAreReleasedWithTheComponent() {
    for (const bool removed : {true, false}) {
        auto uiOwner = test::createUi();
        auto area = test::requireValue(uiOwner->addDrawingArea({.id = "removed", .label = u"Fallback"}));
        auto capture = std::make_shared<int>(0);
        std::weak_ptr<int> captured = capture;
        check(bool(area.onDraw([capture](const DrawingEnvironment&) { return Result{}; })), "Register a draw callback");
        check(bool(area.onFrame([capture](const FrameInfo&) { return Result{}; })), "Register a frame callback");
        check(bool(area.requestFrame()), "Leave a frame request behind");
        capture.reset();
        check(!captured.expired(), "The component keeps its callbacks");
        if (removed) {
            check(bool(area.remove()) && captured.expired(), "Removal releases the callbacks");
            check(!test::requireValue(uiOwner->animating()), "Removal withdraws the frame request");
        }
        uiOwner.reset();
        check(captured.expired(), "The end of the Ui releases the callbacks");
    }
}
// Tabs and navigation lists have no remove(): the generic flow ends their state with the Ui, and takes a removed member
// out of its page.
void pagedStateEndsWithItsUiAndForgetsRemovedMembers() {
    const std::vector<TabPage> twoPages{{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}};
    const auto exercise = [](auto create) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto member = test::requireValue(ui.addButton({.id = "member", .label = u"Member"}));
        check(bool(member.bind([] { return Result{}; })), "The member has an action");
        auto pages = create(ui);
        check(bool(pages.addMember({"two"}, member)), "A page takes the member");
        auto capture = std::make_shared<int>(0);
        std::weak_ptr<int> captured = capture;
        check(bool(pages.onPageChange([capture](OptionValue, OptionValue) {})), "The page change callback is held");
        capture.reset();
        check(member.invoke().status == Status::hidden, "A member of an inactive page is hidden");
        check(bool(member.remove()), "A page member can be removed");
        auto replacement = test::requireValue(ui.addButton({.id = "member", .label = u"Replacement"}));
        check(bool(replacement.bind([] { return Result{}; })) && bool(replacement.invoke()),
              "A replacement with the same id belongs to no page");
        check(bool(pages.addMember({"two"}, replacement)) && replacement.invoke().status == Status::hidden,
              "The page accepts the replacement");
        check(!captured.expired(), "Live pages keep their callback");
        uiOwner.reset();
        check(captured.expired() && pages.describe().status == Status::notFound, "The end of the Ui releases the pages");
    };
    exercise([&](Ui& ui) { return test::requireValue(ui.addTabs({.id = "pages"}, twoPages)); });
    exercise([&](Ui& ui) { return test::requireValue(ui.addNavigationList({.id = "pages"}, twoPages, {"one"})); });
}
// A page's error mark follows the components it holds, whether they were given at creation or added: removing one ends its
// mark, and a component that reuses the ID is in no page until it is added.
void pageErrorMarkFollowsTheMembersItHolds() {
    const auto exercise = [](auto create, bool givenAtCreation) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
        const auto addMember = [&] { return test::requireValue(ui.addTextField({.id = "member", .label = u"Member"})); };
        auto member = addMember();
        std::vector<TabPage> twoPages{{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}};
        if (givenAtCreation) twoPages[1].members.push_back(member);
        auto pages = create(ui, twoPages);
        if (!givenAtCreation) check(bool(pages.addMember({"two"}, member)), "A page takes the member");
        const auto marked = [&] {
            const auto items = test::requireValue(pages.describe()).items;
            check(!items[0].invalid, "The other page has no error mark");
            return items[1].invalid;
        };
        check(!marked() && host.storageCounts()[2] == 1, "The page holds one member without an error");
        check(bool(member.setError(u"Bad")) && marked(), "The page shows its member's error");
        check(bool(member.remove()) && !marked() && host.storageCounts()[2] == 0, "Removal ends the membership and its mark");
        auto replacement = addMember();
        check(bool(replacement.setError(u"Bad")) && !marked(), "A component that reuses the ID is not a member");
        check(pages.addMember({"two"}, member).status == Status::invalidValue && !marked(), "The removed handle is not a member");
        check(bool(pages.addMember({"two"}, replacement)) && marked(), "The added replacement marks the page");
        check(bool(replacement.setError(u"")) && !marked(), "Clearing the error ends the mark");
    };
    for (const bool givenAtCreation : {false, true}) {
        exercise([](Ui& ui, const std::vector<TabPage>& twoPages) {
            return test::requireValue(ui.addTabs({.id = "pages"}, twoPages)); }, givenAtCreation);
        exercise([](Ui& ui, const std::vector<TabPage>& twoPages) {
            return test::requireValue(ui.addNavigationList({.id = "pages"}, twoPages, {"one"})); }, givenAtCreation);
    }
}
void confirmationLosesRemovedDraftsAndDissolves() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto first = ui.addTextField({.id = "first", .label = u"First"}).value.value();
    auto second = ui.addCheckbox({.id = "second", .label = u"Second"}).value.value();
    auto apply = ui.addButton({.id = "apply", .label = u"Apply"}).value.value();
    auto subscribe = [](auto) { return [] {}; };
    first.connectSource({[] { return std::u16string(u"Initial"); }, subscribe});
    second.connectSource({[] { return false; }, subscribe});
    int batches = 0;
    auto capture = std::make_shared<int>(0);
    std::weak_ptr<int> captured = capture;
    check(bool(ui.connectConfirmation(apply, {first, second}, [&, capture](const auto& changes) {
        ++batches;
        check(changes.size() == 1, "A removed draft is omitted from the batch");
        const auto& change = std::get<Change<CheckboxHandle>>(changes[0]);
        check(change.field == second && change.value && !change.origin, "Only the surviving field's draft and origin are written");
        return ConfirmationResult{};
    })), "The mixed confirmation group connects");
    capture.reset();
    check(bool(first.setValue(u"Discarded")) && bool(second.toggle()), "Both fields have drafts");
    check(bool(first.remove()) && bool(apply.invoke()) && batches == 1, "Partial removal leaves a usable confirmation");
    check(bool(second.remove()) && captured.expired(), "The last removal releases the group's write callback");
    check(test::requireValue(apply.describe()).enabled, "Dissolving the group preserves the button's enabled state");
    check(apply.invoke().status == Status::notSupported && batches == 1, "The ordinary button has no action");
    auto replacement = ui.addCheckbox({.id = "second", .label = u"Replacement"}).value.value();
    replacement.connectSource({[] { return false; }, subscribe});
    check(bool(ui.connectConfirmation(apply, {replacement}, [](const auto&) { return ConfirmationResult{}; })),
          "The former button can connect a new group with a new instance");
    apply.enable(false);
    check(bool(replacement.remove()) && !test::requireValue(apply.describe()).enabled, "Dissolving a new group preserves a disabled button too");
    apply.enable(true);
    check(bool(apply.bind([&] { ++batches; return Result{}; })) && bool(apply.invoke()) && batches == 2, "The former confirmation button can be rebound");
}
void confirmationButtonRemovalFinishesSubmission() {
    auto ui = test::createUi();
    const auto field = test::requireValue(ui->addTextField({.id = "field"}));
    const auto apply = test::requireValue(ui->addButton({.id = "apply"}));
    check(bool(field.connectSource({[] { return std::u16string(u"Original"); }, test::ignoreNotifications})),
          "Connect the read source");
    auto capture = std::make_shared<int>(0);
    std::weak_ptr<int> lifetime = capture;
    int submissions = 0;
    check(bool(ui->connectConfirmation(apply, {field}, [&, capture](const auto& changes) {
        ++submissions;
        check(changes.size() == 1, "Submit the field once");
        const auto& change = std::get<Change<TextFieldHandle>>(changes.front());
        check(change.field == field && change.value == u"Draft" && change.origin == u"Original",
              "Submit the draft and its origin");
        check(bool(apply.remove()), "Remove the confirmation button during submission");
        check(apply.describe().status == Status::notFound && apply.invoke().status == Status::notFound,
              "The removed button immediately refuses queries and invocations");
        check(apply.bind([] { return Result{}; }).status == Status::notFound,
              "The removed button refuses a new action");
        check(!lifetime.expired(), "The callback survives until the submission finishes");
        return ConfirmationResult{{Status::invalidValue, u"Form rejected"}, {{field, u"Field rejected"}}};
    })), "Connect the confirmation group");
    capture.reset();
    check(bool(field.setValue(u"Draft")), "Edit the field before submitting");
    const auto result = apply.invoke();
    check(result.status == Status::invalidValue && result.message == u"Form rejected" && submissions == 1,
          "The in-flight invocation returns the application result exactly once");
    const auto snapshot = test::requireValue(field.describe());
    check(snapshot.error == u"Field rejected", "The surviving field receives the submission error");
    check(apply.describe().status == Status::notFound && lifetime.expired(),
          "Safe cleanup leaves the button removed and releases its callback");
}

void recreatedConfirmationButtonHasIndependentSubmission() {
    auto ui = test::createUi();
    const auto field = test::requireValue(ui->addTextField({.id = "field"}));
    const auto original = test::requireValue(ui->addButton({.id = "apply"}));
    check(bool(field.connectSource({[] { return std::u16string(u"Original"); }, test::ignoreNotifications})),
          "Connect the field's read source");

    auto originalCapture = std::make_shared<int>(0);
    std::weak_ptr<int> originalLifetime = originalCapture;
    check(bool(ui->connectConfirmation(original, {field}, [originalCapture](const auto&) {
        ++*originalCapture;
        return ConfirmationResult{};
    })), "Connect the original Apply");
    originalCapture.reset();
    check(bool(field.setValue(u"Draft")), "Edit the field before replacing Apply");
    check(bool(original.remove()) && originalLifetime.expired(), "Removing Apply releases its callback");

    const auto replacement = test::requireValue(ui->addButton({.id = "apply"}));
    int submissions = 0;
    auto replacementCapture = std::make_shared<int>(0);
    std::weak_ptr<int> replacementLifetime = replacementCapture;
    check(bool(ui->connectConfirmation(replacement, {field}, [&, replacementCapture](const auto& changes) {
        submissions = ++*replacementCapture;
        check(changes.size() == 1, "Submit the reused field once");
        const auto& change = std::get<Change<TextFieldHandle>>(changes.front());
        check(change.field == field && change.value == u"Draft" && change.origin == u"Original",
              "The replacement submits the surviving draft and origin");
        return ConfirmationResult{};
    })), "Connect the replacement Apply to the surviving field");
    replacementCapture.reset();
    check(original.invoke().status == Status::notFound && submissions == 0,
          "The stale Apply handle refuses invocation");
    check(!replacementLifetime.expired() && bool(replacement.invoke()) && submissions == 1,
          "Only the replacement invokes its callback");
    check(bool(replacement.remove()) && replacementLifetime.expired(),
          "Removing the replacement releases its own callback");
}

void confirmationDissolutionPreservesSurvivingFields() {
    std::u16string model = u"Initial";
    std::function<void()> sourceChanged;
    auto ui = test::createUi();
    const auto draft = test::requireValue(ui->addTextField({.id = "draft"}));
    const auto follower = test::requireValue(ui->addTextField({.id = "follower"}));
    const auto apply = test::requireValue(ui->addButton({.id = "apply"}));
    const auto next = test::requireValue(ui->addButton({.id = "next"}));
    check(bool(draft.connectSource({[] { return std::u16string(u"Original"); }, test::ignoreNotifications})),
          "Connect the draft field's read source");
    check(bool(follower.connectSource({[&] { return model; }, [&](auto notify) {
        sourceChanged = std::move(notify);
        return [&] { sourceChanged = {}; };
    }})), "Connect the following field's read source");
    const auto accept = [](const auto&) { return ConfirmationResult{}; };
    check(bool(ui->connectConfirmation(apply, {draft, follower}, accept)), "Connect both fields to Apply");
    check(bool(draft.setValue(u"Pending")) && bool(apply.remove()), "Dissolve the group with a pending draft");
    check(draft.setValue(u"Unwired").status == Status::invalidValue &&
          follower.setValue(u"Unwired").status == Status::invalidValue,
          "Both fields require an explicit write timing after dissolution");
    check(test::requireValue(draft.draft()) == u"Pending", "Dissolution and the refused edit preserve the draft");
    check(bool(sourceChanged), "The following field stays subscribed");
    model = u"Updated";
    sourceChanged();
    check(test::requireValue(follower.draft()) == u"Updated", "A clean field still follows its read source");

    check(ui->connectConfirmation(next, {draft, follower, draft}, accept).status == Status::invalidValue,
          "Reject a registration with a duplicate after two eligible members");
    check(next.invoke().status == Status::notSupported, "The rejected registration leaves the button without an action");
    std::optional<Change<TextFieldHandle>> groupChange;
    check(bool(ui->connectConfirmation(next, {draft}, [&](const auto& changes) {
        check(changes.size() == 1, "Submit only the reconnected group member");
        groupChange = std::get<Change<TextFieldHandle>>(changes.front());
        return ConfirmationResult{};
    })), "The former draft member and the button are reusable");
    std::optional<Change<TextFieldHandle>> standaloneChange;
    check(bool(follower.connectImmediate([&](const Change<TextFieldHandle>& change) {
        standaloneChange = change;
        return Result{};
    })), "The other former member can connect a standalone write");
    check(bool(next.invoke()) && groupChange && groupChange->field == draft &&
          groupChange->value == u"Pending" && groupChange->origin == u"Original",
          "The new group submits the draft and origin preserved across dissolution");
    check(bool(follower.setValue(u"Standalone")) && standaloneChange && standaloneChange->field == follower &&
          standaloneChange->value == u"Standalone" && standaloneChange->origin == u"Updated",
          "The standalone write starts from the source update received after dissolution");
}

void confirmationGroupsAreIndependentAcrossEnvironments() {
    auto firstUi = test::createUi();
    auto secondUi = test::createUi();
    const auto firstField = test::requireValue(firstUi->addTextField({.id = "field"}));
    const auto secondField = test::requireValue(secondUi->addTextField({.id = "field"}));
    const auto firstApply = test::requireValue(firstUi->addButton({.id = "apply"}));
    const auto secondApply = test::requireValue(secondUi->addButton({.id = "apply"}));
    auto secondSemantics = secondUi->semantics();
    const auto admitsInvoke = [](Ui& ui) {
        const auto node = test::requireValue(ui.semantics().get({"apply"}));
        return std::ranges::find(node.verbs, Verb::invoke) != node.verbs.end();
    };
    check(bool(firstField.connectSource({[] { return std::u16string(u"First source"); }, test::ignoreNotifications})),
          "Connect the first environment's read source");
    check(bool(secondField.connectSource({[] { return std::u16string(u"Second source"); }, test::ignoreNotifications})),
          "Connect the second environment's read source");
    int firstSubmissions = 0;
    int secondSubmissions = 0;
    check(bool(secondUi->connectConfirmation(secondApply, {secondField}, [&](const auto& changes) {
        ++secondSubmissions;
        check(changes.size() == 1, "The second environment submits one field");
        const auto& change = std::get<Change<TextFieldHandle>>(changes.front());
        check(change.field == secondField && change.value == u"Second draft" &&
              change.origin == (secondSubmissions == 1 ? u"Second source" : u"Second draft"),
              "The second environment submits its own draft and origin");
        return ConfirmationResult{{Status::ok, u"Second accepted"}, {}};
    })), "Register the second environment's group");
    check(!admitsInvoke(*firstUi) && admitsInvoke(*secondUi) &&
          firstField.setValue(u"Unwired").status == Status::invalidValue,
          "Registration in the second environment leaves the first button and field unwired");
    check(bool(firstUi->connectConfirmation(firstApply, {firstField}, [&](const auto& changes) {
        ++firstSubmissions;
        check(changes.size() == 1, "The first environment submits one field");
        const auto& change = std::get<Change<TextFieldHandle>>(changes.front());
        check(change.field == firstField && change.value == u"First draft" && change.origin == u"First source",
              "The first environment submits its own draft and origin");
        return ConfirmationResult{{Status::invalidValue, u"First refused"}, {{firstField, u"First error"}}};
    })), "Register an independent group with identical identifiers");
    check(bool(firstField.setValue(u"First draft")) && bool(secondField.setValue(u"Second draft")), "Edit both fields");
    const auto rejected = firstApply.invoke();
    check(rejected.status == Status::invalidValue && rejected.message == u"First refused" &&
          firstSubmissions == 1 && secondSubmissions == 0,
          "Invoking the first button only submits the first group");
    check(test::requireValue(firstField.describe()).error == u"First error" &&
          test::requireValue(secondField.describe()).error.empty(), "The error stays in the first environment");
    const auto accepted = secondSemantics.perform({"apply"}, Verb::invoke);
    check(accepted.status == Status::ok && accepted.message == u"Second accepted" && secondSubmissions == 1,
          "The second button remains available through the semantic action");
    check(bool(firstField.remove()) && firstApply.invoke().status == Status::notSupported &&
          !admitsInvoke(*firstUi) && admitsInvoke(*secondUi),
          "Removing the first environment's last member dissolves its group");
    const auto after = secondSemantics.perform({"apply"}, Verb::invoke);
    check(after.status == Status::ok && after.message == u"Second accepted" &&
          firstSubmissions == 1 && secondSubmissions == 2,
          "The second group's semantic action still submits its member after the first group dissolves");
}

void removalDiscardsCompositionAndSkipsBlur() {
    for (bool rich : {false, true}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto field = ui.addTextField({.id = "field", .label = u"Field", .multiline = rich, .rich = rich}).value.value();
        int writes = 0, blurs = 0, beforeFocus = 0, moved = 0;
        auto subscribe = [](auto) { return [] {}; };
        if (rich) {
            field.connectRichSource({[] { return RichText{u"Initial", {}}; }, subscribe});
            field.connectRichImmediate([&](const auto&) { ++writes; return Result{}; });
        } else {
            field.connectSource({[] { return std::u16string(u"Initial"); }, subscribe});
            field.connectImmediate([&](const auto&) { ++writes; return Result{}; });
        }
        field.onBlur([&] { ++blurs; });
        auto& host = detail::access(ui);
        field.focus();
        host.beforeFocus([&] { ++beforeFocus; });
        host.onFocus([&](const auto& from, const auto& to) { if (from == "field" && to.empty()) ++moved; });
        check(bool(host.compositionUpdate(u"Uncommitted", 11)), "IME preedit starts through the existing host seam");
        check(bool(field.remove()), "A composing field can be removed");
        check(writes == 0 && blurs == 0 && beforeFocus == 0 && moved == 1,
              "Removal discards composition and blur validation, but reports host focus movement");
        check(host.compositionCommit(u"Late").status != Status::ok && writes == 0, "A late IME result lands nowhere");
    }
}
void nameLabelsFallBackAndOrphansReassociate() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "field", .label = u"Fallback"}).value.value();
    auto label = ui.addLabel({.id = "name", .value = u"Name", .target = "field", .labelKind = LabelKind::name}).value.value();
    std::vector<SemanticEvent> events;
    auto subscription = test::requireValue(ui.semantics().subscribe([&](const auto& e) { events.push_back(e); }));
    check(test::requireValue(field.describe()).name == u"Name", "The name label supplies the accessible name");
    auto trigger = ui.addButton({.id = "trigger", .label = u"Remove"}).value.value();
    std::u16string labelText = u"Name";
    label.connectSource([&] { return labelText; });
    trigger.bind([&] {
        check(bool(label.remove()), "Name label removal is accepted");
        labelText = u"Must not appear";
        check(test::requireValue(field.describe()).name == u"Fallback", "Pending name labels no longer supply text to their target");
        return Result{};
    });
    check(bool(trigger.invoke()) && test::requireValue(field.describe()).name == u"Fallback", "Removing the name label restores the fallback");
    ui.semantics().dispatchEvents();
    check(std::count_if(events.begin(), events.end(), [](const auto& e) {
        return e.kind == SemanticEventKind::propertyChanged && e.ref.id == "field" && e.property == "name";
    }) == 1, "The accessible name changes exactly once");
    label = ui.addLabel({.id = "name", .value = u"Name", .target = "field", .labelKind = LabelKind::name}).value.value();
    check(bool(field.remove()) && test::requireValue(label.describe()).value == u"Name", "Removing the target leaves its label alive");
    test::FakeMeasure measure;
    ScrollState scroll;
    auto frame = arrange(layout::column({layout::component(label)}), ui, webAppearance(), measure, 300, 300, 1, scroll);
    check(frame.find(label) && test::requireValue(label.describe()).visible, "An orphan label remains on screen");
    auto replacement = ui.addTextField({.id = "field", .label = u"New fallback"}).value.value();
    check(test::requireValue(replacement.describe()).name == u"Name" && test::requireValue(ui.semantics().get({"field"})).labelledBy == std::vector<NodeRef>{{"name"}},
          "The label automatically names a replacement with the same component id");
}
void dialogReferencesCannotBeRemoved() {
    for (const auto& kind : removableKinds) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto member = make(ui, kind);
        auto initial = ui.addTextField({.id = "initial", .label = u"Initial"}).value.value();
        auto fallback = ui.addButton({.id = "fallback", .label = u"Fallback"}).value.value();
        auto name = ui.addLabel({.id = "name", .value = u"Dialog"}).value.value();
        auto dialog = ui.addDialog("dialog", {member, initial, name}, initial, fallback, [](bool) {}, name);
        check(bool(dialog), "The dialog is assembled");
        const auto before = ui.diagnostics().size();
        check(remove(member).status == Status::invalidValue && initial.remove().status == Status::invalidValue &&
              fallback.remove().status == Status::invalidValue && name.remove().status == Status::invalidValue,
              "Members, both focus targets and the name label stay alive even while the dialog is closed");
        check(bool(dialog.value->open()) && remove(member).status == Status::invalidValue, "Open dialog membership is protected too");
        check(ui.diagnostics().size() == before + 5, "Each rejected dialog reference removal reports one usage diagnostic");
    }
}
void retainedFramesRejectRemovedScrollRegions() {
    enum class View { textField, verticalLabel, dropdown, list, scrollingLabel, contextMenu };
    enum class Removal { pending, committed, reusedId };
    for (auto view : {View::textField, View::verticalLabel, View::dropdown, View::list, View::scrollingLabel, View::contextMenu}) {
        for (auto removal : {Removal::pending, Removal::committed, Removal::reusedId}) {
            auto uiOwner = test::createUi(); auto& ui = *uiOwner;
            test::FakeMeasure measure;
            ScrollState pageScroll, componentScroll;
            auto create = [&]() -> ComponentHandle {
                if (view == View::textField)
                    return test::requireValue(ui.addTextField({.id = "scrolling", .value = u"one\ntwo\nthree\nfour\nfive\nsix", .multiline = true, .visibleLines = 2}));
                if (view == View::verticalLabel)
                    return test::requireValue(ui.addLabel({.id = "scrolling", .value = std::u16string(100, u'\u4e00'), .writingMode = WritingMode::vertical}));
                if (view == View::scrollingLabel)
                    return test::requireValue(ui.addLabel({.id = "scrolling", .value = std::u16string(500, u'x')}));
                if (view == View::contextMenu) {
                    auto button = test::requireValue(ui.addButton({.id = "scrolling", .label = u"Menu target"}));
                    std::vector<MenuItem> items;
                    for (int i = 0; i < 30; ++i) items.push_back({.id = "app.item" + std::to_string(i), .label = u"Command"});
                    check(bool(ui.addContextMenu(button, items, MenuMode::replace)) &&
                          bool(ui.openContextMenu(button, MenuPosition{0, 0})), "The scrolling context menu opens");
                    return button;
                }
                std::vector<OptionItem> items;
                for (int i = 0; i < 30; ++i) items.push_back({{std::to_string(i)}, u"Option"});
                if (view == View::list) return test::requireValue(ui.addList({.id = "scrolling"}, items));
                auto dropdown = test::requireValue(ui.addDropdown({.id = "scrolling", .label = u"Dropdown"}, items));
                dropdown.connectSource({[] { return std::optional<OptionValue>{{"0"}}; }, test::ignoreNotifications});
                dropdown.connectConfirmed([](const auto&) { return Result{}; });
                check(bool(dropdown.open()), "The scrolling dropdown opens");
                return dropdown;
            };
            auto handle = create();
            auto filler = test::requireValue(ui.addLabel({.id = "filler", .value = std::u16string(1000, u'x')}));
            auto root = [&](const ComponentHandle& h) {
                auto content = layout::component(h);
                if (view == View::verticalLabel) content = layout::verticalText(std::get<LabelHandle>(h), 100);
                if (view == View::scrollingLabel) content = layout::scrollText(std::get<LabelHandle>(h), componentScroll, 100);
                if (view == View::list) content = layout::scroll(std::move(content), componentScroll, 100);
                return layout::scroll(layout::column({std::move(content), layout::component(filler)}));
            };
            auto frame = arrange(root(handle), ui, webAppearance(), measure, 160, 220, 1, pageScroll);
            auto inner = std::find_if(frame.regions.begin(), frame.regions.end(), [&](const auto& r) { return r.state != &pageScroll; });
            const bool menu = view == View::contextMenu;
            check(menu ? frame.menuPanel() && frame.menuPanel()->menuMaximum > 0 : inner != frame.regions.end() && inner->maximum > 0,
                  "The component has an overflowing viewport");
            const Rect clip = menu ? frame.menuPanel()->bounds : inner->clip;
            const int x = clip.x + 1, y = clip.y + 1;
            check(test::requireValue(frame.wheel(ui, x, y, -24)), "The live region handles wheel input");
            auto rejectInput = [&] {
                std::optional<Frame> replacementFrame;
                ComponentHandle replacement;
                if (removal == Removal::reusedId) {
                    replacement = create();
                    replacementFrame = arrange(root(replacement), ui, webAppearance(), measure, 160, 220, 1, pageScroll);
                }
                const auto before = ui.semantics().get({"scrolling"});
                const int beforeComponent = componentScroll.offset;
                std::vector<int> replacementOffsets;
                if (replacementFrame) for (const auto& r : replacementFrame->regions) replacementOffsets.push_back(r.state->offset);
                check(!test::requireValue(frame.wheel(ui, x, y, -24)), "A retired viewport does not handle wheel input, even after id reuse");
                check(!test::requireValue(frame.hwheel(ui, x, y, -24)), "A retired viewport does not handle horizontal wheel input");
                check(!test::requireValue(frame.wheel(ui, x, y, -24, true)), "A retired viewport does not handle Shift-wheel input");
                if (!menu) {
                    check(!test::requireValue(frame.scrollTo(ui, *inner, inner->offsetForThumb(inner->horizontal ? inner->track.x : inner->track.y))),
                          "A retained thumb drag never accesses retired scroll state");
                    check(!test::requireValue(frame.scrollTo(ui, *inner, inner->maximum)), "A retained track click never accesses retired scroll state");
                }
                if (view == View::textField) {
                    const int selectX = clip.x + 12, selectY = clip.y + clip.h + 1;
                    check(!test::requireValue(frame.selectTo(ui, std::get<TextFieldHandle>(handle), selectX, selectY)), "Retired selection and autoscroll are ignored");
                    if (replacementFrame) {
                        check(!frame.find(std::get<TextFieldHandle>(replacement)), "An old frame cannot find a replacement's placement");
                        check(!test::requireValue(frame.selectTo(ui, std::get<TextFieldHandle>(replacement), selectX, selectY)), "Old geometry cannot select in a replacement");
                    }
                }
                check(pageScroll.offset == 0 && componentScroll.offset == beforeComponent, "Retired viewport input leaves other scrolling unchanged");
                const auto after = ui.semantics().get({"scrolling"});
                check(before.status == after.status && (!before || test::requireValue(before) == test::requireValue(after)), "Retired viewport input never changes a replacement");
                if (replacementFrame) {
                    std::size_t i = 0;
                    for (const auto& r : replacementFrame->regions)
                        check(r.state->offset == replacementOffsets[i++], "The replacement viewport never scrolls through the old frame");
                    if (menu) {
                        auto afterFrame = arrange(root(replacement), ui, webAppearance(), measure, 160, 220, 1, pageScroll);
                        check(afterFrame.menuPanel()->menuRows.front().bounds == replacementFrame->menuPanel()->menuRows.front().bounds,
                              "The replacement context menu never scrolls through the old frame");
                    }
                }
            };
            if (removal == Removal::pending) {
                auto trigger = test::requireValue(ui.addButton({.id = "trigger", .label = u"Remove"}));
                std::exception_ptr failure;
                trigger.bind([&] {
                    try { check(bool(remove(handle)), "Removal is accepted inside a callback"); rejectInput(); }
                    catch (...) { failure = std::current_exception(); }
                    return Result{};
                });
                check(bool(trigger.invoke()), "Pending removal input returns safely");
                if (failure) std::rethrow_exception(failure);
            } else {
                check(bool(remove(handle)), "Removal commits before input reaches the retained frame");
                rejectInput();
            }
        }
    }
}
// A removed component keeps no state to inspect, so what shows that a read was not applied is the host's repaint
// request: none may arrive before the removal safe point, where the source is cancelled.
template <class Handle, class Value> Result connectReadSource(const Handle& field, Source<Value> source) {
    if constexpr (std::is_same_v<Value, RichText>) return field.connectRichSource(std::move(source));
    else return field.connectSource(std::move(source));
}
template <class Value, class Add> void expectReadRequestingRemovalChangesNothing(Add add, Value read) {
    for (bool whileConnecting : {true, false}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto field = add(ui);
        bool removeOnRead = false;
        int repaints = 0, repaintsAtCancel = -1;
        std::function<void()> changed;
        detail::access(ui).onInvalidate([&] { ++repaints; });
        const std::function<void()> cancel = [&] { repaintsAtCancel = repaints; };
        // Armed by subscribe: the slider also reads before it, to validate the initial value.
        const auto connected = connectReadSource(field, Source<Value>{[&] {
            if (removeOnRead) check(bool(field.remove()), "Removal is accepted inside read");
            return read;
        }, [&](std::function<void()> notify) {
            changed = std::move(notify);
            removeOnRead = whileConnecting;
            return cancel;
        }});
        check(bool(connected), "The source connects");
        if (!whileConnecting) {
            repaints = 0;
            removeOnRead = true;
            changed();
        }
        check(repaintsAtCancel == 0, "A read that asked for removal changes nothing before the safe point");
        check(field.describe().status == Status::notFound && ui.semantics().get({"field"}).status == Status::notFound,
              "The component is removed");
    }
}
void sourceReadRequestingRemovalLeavesTheFieldAlone() {
    expectReadRequestingRemovalChangesNothing(
        [](Ui& ui) { return test::requireValue(ui.addCheckbox({.id = "field", .label = u"Field"})); }, true);
    expectReadRequestingRemovalChangesNothing(
        [](Ui& ui) { return test::requireValue(ui.addRadioGroup({.id = "field", .label = u"Field"}, choices)); },
        std::optional<OptionValue>{{"a"}});
    expectReadRequestingRemovalChangesNothing(
        [](Ui& ui) { return test::requireValue(ui.addSlider({.id = "field", .label = u"Field"}, {0, 10, 1})); }, 5);
    expectReadRequestingRemovalChangesNothing(
        [](Ui& ui) { return test::requireValue(ui.addTextField({.id = "field", .label = u"Field"})); },
        std::u16string(u"value"));
    expectReadRequestingRemovalChangesNothing(
        [](Ui& ui) { return test::requireValue(ui.addDropdown({.id = "field", .label = u"Field"}, choices)); },
        std::optional<OptionValue>{{"a"}});
    expectReadRequestingRemovalChangesNothing(
        [](Ui& ui) { return test::requireValue(ui.addList({.id = "field", .label = u"Field"}, choices)); },
        std::optional<OptionValue>{{"a"}});
    expectReadRequestingRemovalChangesNothing(
        [](Ui& ui) {
            return test::requireValue(ui.addTextField({.id = "field", .label = u"Field", .multiline = true, .rich = true}));
        },
        RichText{u"value", {{.start = 0, .length = 5, .bold = true, .color = {}}}});
}
void listSubscribeRequestingRemovalSkipsTheRead() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = test::requireValue(ui.addList({.id = "field", .label = u"Field"}, choices));
    int reads = 0, cancellations = 0;
    const auto connected = list.connectSource({[&] { ++reads; return std::optional<OptionValue>{{"a"}}; },
        [&](std::function<void()>) {
            check(bool(list.remove()), "Removal is accepted inside subscribe");
            return std::function<void()>([&] { ++cancellations; });
        }});
    check(bool(connected) && reads == 0, "A list whose subscribe asked for removal is not read");
    check(cancellations == 1 && list.describe().status == Status::notFound, "The list is removed and disconnected");
}

void sliderRemovalDistinguishesValidationFromTheSubscribedRead() {
    for (const bool duringValidation : {true, false}) {
        int reads = 0, subscriptions = 0, cancellations = 0;
        int repaints = 0, afterRemoval = -1, atCancel = -1;
        auto owner = test::createUi();
        detail::access(*owner).onInvalidate([&] { ++repaints; });
        const auto slider = test::requireValue(owner->addSlider({.id = "slider"}, {0, 10, 1}));
        const Source<int> source{
            [&] {
                if (++reads == (duringValidation ? 1 : 2)) {
                    check(bool(slider.remove()), "The slider accepts removal inside its source read");
                    afterRemoval = repaints;
                }
                return 5;
            },
            [&](std::function<void()>) {
                ++subscriptions;
                return std::function<void()>([&] { ++cancellations; atCancel = repaints; });
            }};
        const auto connected = slider.connectSource(source);
        check(slider.describe().status == Status::notFound, "The slider is gone when connection returns");
        check(cancellations == (duringValidation ? 0 : 1), "Removal cancels before the connection returns");
        if (!duringValidation) check(atCancel == afterRemoval, "The retired source does not repaint before cancellation");
        owner.reset();
        if (duringValidation) {
            check(connected.status == Status::notFound && reads == 1 && subscriptions == 0 && cancellations == 0,
                  "Removal during validation prevents subscription");
        } else {
            check(connected.status == Status::ok && reads == 2 && subscriptions == 1 && cancellations == 1,
                  "Removal during the subscribed read keeps the connection result and cancels once");
        }
    }
}
// An operation's semantic capture runs snapshot readers, which are application code. A creation one of them makes
// under the id of a creation already in progress is refused, so no instance, and none of its subscriptions, is lost.
void creationDuringTheCaptureCannotTakeTheIdInProgress() {
    int subscriptions = 0, cancellations = 0;
    bool armed = false;
    Status outer = Status::failed, inner = Status::ok;
    {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        const auto reader = test::requireValue(ui.addList({.id = "reader", .label = u"Reader"}, choices));
        // Named rather than nested: MSVC 14.44 fails with an internal compiler error on the nested form.
        const auto cancel = [&] { ++cancellations; };
        const auto subscribe = [&](std::function<void()>) {
            ++subscriptions;
            return std::function<void()>(cancel);
        };
        const auto read = [&] {
            if (std::exchange(armed, false)) {
                auto created = ui.addCheckbox({.id = "field", .label = u"Inner"});
                inner = created.status;
                if (created) (void)created.get()->connectSource({[] { return true; }, subscribe});
            }
            return std::optional<OptionValue>{{"a"}};
        };
        check(bool(reader.connectSource({read, test::ignoreNotifications})),
              "Connect a snapshot reader that creates a component");
        auto subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
        armed = true;
        outer = ui.addCheckbox({.id = "field", .label = u"Outer"}).status;
    }
    check(cancellations == subscriptions, "The end of the Ui cancels every subscription the application made");
    check(outer == Status::ok && inner == Status::invalidValue,
          "The creation in progress keeps its id and the one made during its capture is refused");
}
// A creation checks its arguments, reserves its id, captures the semantic tree and checks again (#311): a snapshot reader
// is application code and can remove what the creation was about to use.
struct CaptureAction {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    std::function<void()> action;
    std::optional<Subscription> subscription;
    // Runs `action` once, inside the next operation's semantic capture.
    CaptureAction() {
        const auto reader = test::requireValue(ui.addList({.id = "reader", .label = u"Reader"}, choices));
        check(bool(reader.connectSource({[this] {
                  if (auto run = std::exchange(action, {})) run();
                  return std::optional<OptionValue>{{"a"}};
              }, test::ignoreNotifications})), "Connect a snapshot reader that runs an action");
        subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
    }
};
void dialogMemberRemovedDuringTheCaptureFailsTheCreation() {
    CaptureAction world;
    auto& ui = world.ui;
    const auto inside = test::requireValue(ui.addButton({.id = "inside", .label = u"Inside"}));
    const auto fallback = test::requireValue(ui.addButton({.id = "fallback", .label = u"Fallback"}));
    world.action = [&] { check(bool(inside.remove()), "The reader removes a member of the dialog"); };
    const auto created = ui.addDialog("dialog", {inside}, inside, fallback, [](bool) {});
    check(created.status == Status::invalidValue && !created.get(),
          "A dialog whose member the capture removed is refused");
    check(!ui.stopReason(), "The refused dialog does not stop the UI");
    const auto other = test::requireValue(ui.addButton({.id = "other", .label = u"Other"}));
    check(bool(ui.addDialog("dialog", {other}, other, fallback, [](bool) {})),
          "The refused dialog leaves its id free");
}
void tooltipSourceRemovedDuringTheCaptureFailsTheCreation() {
    CaptureAction world;
    auto& ui = world.ui;
    const auto source = test::requireValue(ui.addLabel({.id = "source", .label = u"Source"}));
    std::optional<LabelHandle> replacement;
    world.action = [&] {
        check(bool(source.remove()), "The reader removes the tooltip's source");
        replacement = test::requireValue(ui.addLabel({.id = "source", .label = u"Replacement"}));
    };
    const auto created = ui.addTooltip("tip", source, u"Help");
    check(created.status == Status::invalidValue && !created.get(),
          "A tooltip whose source the capture removed is refused");
    check(!ui.stopReason() && replacement, "The refused tooltip does not stop the UI");
    check(bool(ui.addTooltip("tip", *replacement, u"Help")),
          "The refused tooltip leaves neither its id nor the source id taken");
}
void pageMemberRemovedDuringTheCaptureFailsTheCreation() {
    for (const bool navigation : {false, true}) {
        CaptureAction world;
        auto& ui = world.ui;
        const auto member = test::requireValue(ui.addButton({.id = "member", .label = u"Member"}));
        world.action = [&] { check(bool(member.remove()), "The reader removes a member of the page"); };
        const auto refused = [&] {
            const std::vector<TabPage> pages{{{"one"}, u"One", true, {member}}};
            return navigation ? ui.addNavigationList({.id = "pages"}, pages, {"one"}).status
                              : ui.addTabs({.id = "pages"}, pages).status;
        }();
        check(refused == Status::invalidValue && !ui.stopReason(),
              navigation ? "A navigation list whose member the capture removed is refused"
                         : "Tabs whose member the capture removed are refused");
        check(bool(ui.addLabel({.id = "pages", .label = u"Free"})), "The refused creation leaves its id free");
    }
}
void addingPageMemberRechecksTheOriginal() {
    const auto exercise = [](auto create) {
        CaptureAction world;
        auto& ui = world.ui;
        const auto pages = create(ui);
        const auto member = test::requireValue(ui.addButton({.id = "member", .label = u"Member"}));
        world.action = [&] { check(bool(member.remove()), "Capture removes the proposed member"); };
        check(pages.addMember({"two"}, member).status == Status::invalidValue &&
              member.describe().status == Status::notFound && !ui.stopReason(),
              "The page refuses the retired member");
        const auto snapshot = test::requireValue(pages.describe());
        check(snapshot.candidate == OptionValue{"one"} && snapshot.items.front().selected,
              "An interrupted addition leaves candidate and active page intact");
        const auto replacement = test::requireValue(ui.addButton({.id = "member", .label = u"Replacement"}));
        check(bool(replacement.bind([] { return Result{}; })) && bool(replacement.invoke()),
              "The replacement starts outside the inactive page");
        check(bool(pages.addMember({"two"}, replacement)) && replacement.invoke().status == Status::hidden,
              "The page can explicitly add the replacement");
    };
    const std::vector<TabPage> pages{{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}};
    exercise([&](Ui& ui) { return test::requireValue(ui.addTabs({.id = "pages"}, pages)); });
    exercise([&](Ui& ui) { return test::requireValue(ui.addNavigationList({.id = "pages"}, pages, {"one"})); });
}
// ---- A source read made for a semantic snapshot runs in no operation, so a removal it makes commits under the reader.
struct DisturbedRead {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    ComponentHandle victim;
    std::string victimId;
    int skip = 0, reads = 0;
    bool armed = false, acted = false;
    void read() {
        if (!armed) return;
        ++reads;
        if (skip-- != 0) return;
        armed = false;
        acted = true;
        check(bool(remove(victim)), "The source removes the component");
    }
    void arm(int after) { skip = after; reads = 0; armed = true; acted = false; }
    // The closure owns what it answers, so destroying it while it runs is visible to the sanitizer.
    template <class Value> Source<Value> source(Value value) {
        return {[this, value] { read(); return value; }, test::ignoreNotifications};
    }
};
// `queried` is the node whose read reaches the source.
struct ReadSubject {
    const char* name;
    const char* queried;
    void (*build)(DisturbedRead&);
};
const std::u16string sourceText(40, u'v');
void nameLabel(DisturbedRead& world, bool removeTheLabel) {
    const auto field = test::requireValue(world.ui.addTextField({.id = "field", .label = u"Fallback"}));
    const auto label = test::requireValue(world.ui.addLabel({.id = "name", .target = "field", .labelKind = LabelKind::name}));
    check(bool(label.connectSource(world.source(sourceText))), "Connect the name label");
    world.victim = removeTheLabel ? ComponentHandle(label) : ComponentHandle(field);
    world.victimId = removeTheLabel ? "name" : "field";
}
const ReadSubject readSubjects[] = {
    {"label", "subject", [](DisturbedRead& world) {
         const auto label = test::requireValue(world.ui.addLabel({.id = "subject"}));
         check(bool(label.connectSource(world.source(sourceText))), "Connect the label");
         world.victim = label; world.victimId = "subject";
     }},
    {"field removed by its name label", "field", [](DisturbedRead& world) { nameLabel(world, false); }},
    {"name label removing itself", "field", [](DisturbedRead& world) { nameLabel(world, true); }},
    {"list", "subject", [](DisturbedRead& world) {
         const auto list = test::requireValue(world.ui.addList({.id = "subject", .label = u"List"}, choices));
         check(bool(list.connectSource(world.source(std::optional<OptionValue>{{"a"}}))), "Connect the list");
         world.victim = list; world.victimId = "subject";
     }},
    {"progress", "subject", [](DisturbedRead& world) {
         const auto progress = test::requireValue(world.ui.addProgress({.id = "subject", .label = u"Progress"}));
         check(bool(progress.connectSource(world.source(50))), "Connect the progress bar");
         world.victim = progress; world.victimId = "subject";
     }},
};
// An operation that reads nothing itself, between the two captures: every read it causes is a snapshot's.
void sourceRemovingDuringAnEventCapture() {
    for (const auto& subject : readSubjects) {
        int reads = 0;
        for (;; ++reads) {
            std::cout << subject.name << ", read " << reads + 1 << std::endl;
            DisturbedRead world;
            subject.build(world);
            const auto other = test::requireValue(world.ui.addButton({.id = "other", .label = u"Other"}));
            const auto subscription = test::requireValue(world.ui.semantics().subscribe([](const SemanticEvent&) {}));
            world.arm(reads);
            check(bool(other.enable(false)) && !world.ui.stopReason(), "The operation survives the removal");
            if (!world.acted) break;
            world.ui.semantics().dispatchEvents();
            check(world.ui.semantics().get({world.victimId}).status == Status::notFound &&
                  describe(world.victim).status == Status::notFound, "The removed component is gone");
        }
        check(reads >= 2, "The source is read by the capture before the operation and by the one after it");
    }
}
// The public read functions make the same reads, with no subscriber.
void sourceRemovingDuringAPublicRead() {
    struct Reader {
        const char* name;
        Status (*call)(Ui&, const char*);
    };
    const Reader readers[] = {
        {"get", [](Ui& ui, const char* id) {
             const auto node = ui.semantics().get({id});
             check(bool(node) == bool(node.get()), "An answered node has a value");
             return node.status;
         }},
        {"children", [](Ui& ui, const char* id) { return ui.semantics().children({id}).status; }},
        {"describe", [](Ui& ui, const char* id) {
             const auto handle = detail::access(ui).layoutHandle(id);
             const auto snapshot = describe(handle);
             check(bool(snapshot) == bool(snapshot.get()), "An answered description has a value");
             return snapshot.status;
         }},
    };
    for (const auto& subject : readSubjects)
        for (const auto& reader : readers)
            for (const bool inOperation : {false, true})
                for (int reads = 0;; ++reads) {
                    std::cout << subject.name << ", " << reader.name << (inOperation ? " in an operation" : "")
                              << ", read " << reads + 1 << std::endl;
                    DisturbedRead world;
                    subject.build(world);
                    Status status = Status::failed;
                    const auto call = [&] {
                        world.arm(reads);
                        status = reader.call(world.ui, subject.queried);
                        world.armed = false;
                        return Result{};
                    };
                    if (inOperation) {
                        const auto button = test::requireValue(world.ui.addButton({.id = "run", .label = u"Run"}));
                        check(bool(button.bind(call)) && bool(button.invoke()), "The action reads the tree");
                    } else {
                        (void)call();
                    }
                    check(!world.ui.stopReason(), "The read does not stop the UI");
                    if (!world.acted) break;
                    check(status == (world.victimId == subject.queried ? Status::notFound : Status::ok),
                          "A removed component answers notFound, and the others still answer");
                }
}
void semanticDescriptionKeepsLiveLabels() {
    for (bool throughHandle : {true, false}) {
        auto owner = test::createUi();
        auto& ui = *owner;
        const auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Fallback"}));
        const auto first = test::requireValue(ui.addLabel({.id = "z-name", .value = u"Original name", .target = "field",
                                                           .labelKind = LabelKind::name}));
        const auto second = test::requireValue(ui.addLabel({.id = "a-description", .target = "field",
                                                            .labelKind = LabelKind::description}));
        bool armed = false;
        int reads = 0;
        check(bool(second.connectSource({[&] {
            if (std::exchange(armed, false)) {
                ++reads;
                check(bool(first.remove()), "A later label removes the visited name label");
                check(bool(field.readOnly(true)), "The surviving field becomes read-only");
            }
            return std::u16string(u"Description");
        }, test::ignoreNotifications})), "Connect the description source");
        const auto initial = test::requireValue(field.describe());
        check(initial.labels == std::vector<Id>{"z-name", "a-description"}, "Labels follow declaration order");
        armed = true;
        if (throughHandle) {
            const auto snapshot = test::requireValue(field.describe());
            check(snapshot.name == u"Fallback" && snapshot.labels == std::vector<Id>{"a-description"} &&
                  snapshot.readOnly, "The handle describes the surviving relationships and admission");
        } else {
            const auto node = test::requireValue(ui.semantics().get({"field"}));
            check(node.name == u"Fallback" && node.labelledBy.empty() && node.readOnly,
                  "The semantic node describes the surviving relationships and admission");
        }
        check(reads == 1, "The description removes the earlier label once");
        check(bool(ui.addLabel({.id = "z-name", .value = u"Replacement name", .target = "field",
                                .labelKind = LabelKind::name})), "Reuse the retired label's identifier");
        const auto snapshot = test::requireValue(field.describe());
        const auto node = test::requireValue(ui.semantics().get({"field"}));
        check(snapshot.labels == std::vector<Id>{"a-description", "z-name"} &&
              node.labelledBy == std::vector<NodeRef>{{"z-name"}} && node.name == u"Replacement name",
              "Fresh queries see the replacement relationship in declaration order");
        check(static_cast<const CommonState&>(node) == static_cast<const CommonState&>(snapshot),
              "Both snapshots agree on shared fields");
    }
}
void retiredDescriptionSkipsLaterReaders() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto button = test::requireValue(ui.addButton({.id = "button", .label = u"Button"}));
    const auto name = test::requireValue(ui.addLabel({.id = "name", .target = "button", .labelKind = LabelKind::name}));
    const auto description = test::requireValue(ui.addLabel({.id = "description", .target = "button",
                                                             .labelKind = LabelKind::description}));
    bool armed = false;
    int reads = 0;
    check(bool(name.connectSource({[&] {
        if (std::exchange(armed, false)) check(bool(button.remove()), "The name read retires its target");
        return std::u16string(u"Name");
    }, test::ignoreNotifications})), "Connect the name source");
    check(bool(description.connectSource({[&] { ++reads; return std::u16string(u"Description"); },
                                           test::ignoreNotifications})), "Connect the description source");
    int invocations = 0;
    check(bool(button.bind([&] { ++invocations; return Result{}; })), "Bind the original button");
    reads = 0;
    armed = true;
    check(ui.semantics().perform({"button"}, Verb::invoke).status == Status::notFound && reads == 0 && invocations == 0,
          "Retirement stops action admission and subsequent description reads");
}
void semanticDeliveryKeepsHistoricalInstances() {
    auto owner = test::createUi();
    auto& ui = *owner;
    auto tree = ui.semantics();
    const auto original = test::requireValue(ui.addButton({.id = "button", .label = u"Original"}));
    const auto old = test::requireValue(tree.get({"button"}));
    std::vector<std::uint64_t> delivered;
    int firstSubscriberCalls = 0;
    Subscription firstSubscriber;
    ButtonHandle replacement;
    firstSubscriber = test::requireValue(tree.subscribe([&](const auto& event) {
        ++firstSubscriberCalls;
        check(event.kind == SemanticEventKind::propertyChanged && event.property == "enabled" &&
              event.instance == old.instance, "The first queued change identifies the original button");
        check(bool(firstSubscriber.reset()), "A subscriber can disconnect itself during delivery");
        check(bool(replacement.enable(false)), "The subscriber queues a change to the replacement");
        tree.dispatchEvents();
        check(delivered.empty(), "Nested dispatch leaves delivery with the outer call");
    }));
    const auto secondSubscriber = test::requireValue(tree.subscribe([&](const auto& event) {
        if (event.ref == NodeRef{"button"} && event.kind == SemanticEventKind::propertyChanged &&
            event.property == "enabled" && event.instance)
            delivered.push_back(*event.instance);
    }));
    check(bool(original.enable(false)) && bool(original.remove()), "Queue a change and retire its original target");
    replacement = test::requireValue(ui.addButton({.id = "button", .label = u"Replacement"}));
    const auto fresh = test::requireValue(tree.get({"button"}));
    check(fresh.instance != old.instance, "A fresh lookup returns the replacement identity");
    tree.dispatchEvents();
    tree.dispatchEvents();
    check(firstSubscriberCalls == 1 && delivered == std::vector{old.instance, fresh.instance},
          "The outer dispatcher delivers both identities once in queue order");
}
void semanticCaptureKeepsUnvisitedIdentity() {
    auto owner = test::createUi();
    auto& ui = *owner;
    auto tree = ui.semantics();
    const auto reader = test::requireValue(ui.addLabel({.id = "z-reader"}));
    const auto original = test::requireValue(ui.addButton({.id = "a-target", .label = u"Original"}));
    const auto name = test::requireValue(ui.addLabel({.id = "name", .target = "a-target", .labelKind = LabelKind::name}));
    check(bool(ui.addTooltip("tip", original, u"Original tip")), "Create an overlay on the original");
    int untilReplacement = -1;
    int replacementReads = 0;
    bool replaced = false;
    check(bool(reader.connectSource({[&] {
        if (--untilReplacement == 0) {
            check(bool(original.remove()), "The after capture retires an unvisited sibling");
            const auto replacement = test::requireValue(ui.addButton({.id = "a-target", .label = u"Replacement"}));
            check(bool(ui.addTooltip("tip", replacement, u"Replacement tip")), "Reuse the tooltip ID on the replacement");
            replaced = true;
        }
        return std::u16string(u"Reader");
    }, test::ignoreNotifications})), "Connect the first declared sibling");
    check(bool(name.connectSource({[&] {
        if (replaced) ++replacementReads;
        return std::u16string(u"Name");
    }, test::ignoreNotifications})), "Connect the target's name");
    const auto old = test::requireValue(tree.get({"a-target"}));
    const auto oldTip = test::requireValue(tree.get({"tip"}));
    const auto trigger = test::requireValue(ui.addButton({.id = "trigger", .label = u"Trigger"}));
    check(bool(trigger.bind([&] { untilReplacement = 1; return Result{}; })), "Arm the reader between captures");
    const auto subscription = test::requireValue(tree.subscribe([](const auto&) {}));
    check(bool(trigger.invoke()) && replaced && !ui.stopReason(), "Replace the sibling in the after capture");
    // The name label is also a node in its own right, so its own read still runs.
    check(replacementReads == 1, "The captured child slot never reads the replacement's name");
    const auto fresh = test::requireValue(tree.get({"a-target"}));
    check(fresh.instance != old.instance && fresh.name == u"Name" && replacementReads == 2,
          "A fresh lookup reads the replacement and its identifier-based name");
    const auto freshTip = test::requireValue(tree.get({"tip"}));
    check(freshTip.instance != oldTip.instance && freshTip.name == u"Replacement tip",
          "The replacement tooltip gets a separate instance");
}
void semanticHoverRechecksModalAdmission() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"}, choices));
    const auto inside = test::requireValue(ui.addButton({.id = "inside", .label = u"Inside"}));
    const auto outside = test::requireValue(ui.addButton({.id = "outside", .label = u"Outside"}));
    const auto dialog = test::requireValue(ui.addDialog("dialog", {inside}, inside, outside, [](bool) {}));
    int trigger = -1;
    check(bool(list.connectSource({[&] {
        if (--trigger == 0) check(bool(dialog.open()), "The hover read opens a modal dialog");
        return std::optional{OptionValue{"a"}};
    }, test::ignoreNotifications})), "Connect the list source");
    const NodeRef option{"list", OptionValue{"a"}};
    trigger = 2;
    check(ui.semantics().perform(option, Verb::hover).status == Status::blockedByModal,
          "Hover admission follows the modal state after the required option read");
    check(!test::requireValue(ui.semantics().hover()), "Blocked hover leaves the target untouched");
    check(bool(dialog.settle(false)) && bool(ui.semantics().perform(option, Verb::hover)) &&
          test::requireValue(ui.semantics().hover()) == option, "A fresh hover can reach the option again");
}
// A component removed after the capture read its node is still announced, and is not in the snapshot.
void removalAfterANodeWasCapturedIsAnnounced() {
    int readsPerOperation = 0;
    // Negative: only count the reads. Then the first read of each of the two captures.
    for (const int phase : {-1, 0, 1}) {
        DisturbedRead world;
        const auto earlier = test::requireValue(world.ui.addButton({.id = "earlier", .label = u"Earlier"}));
        const auto reader = test::requireValue(world.ui.addLabel({.id = "reader"}));
        check(bool(reader.connectSource(world.source(sourceText))), "Connect the reader");
        world.victim = earlier;
        const auto other = test::requireValue(world.ui.addButton({.id = "other", .label = u"Other"}));
        std::vector<SemanticEvent> events;
        const auto subscription = test::requireValue(world.ui.semantics().subscribe([&](const auto& e) { events.push_back(e); }));
        world.arm(phase < 0 ? -1 : phase * readsPerOperation / 2);
        check(bool(other.enable(false)), "The operation runs");
        if (phase < 0) { readsPerOperation = world.reads; continue; }
        check(world.acted, "The reader removed the earlier component");
        world.ui.semantics().dispatchEvents();
        check(std::any_of(events.begin(), events.end(), [](const auto& e) { return e.kind == SemanticEventKind::structureChanged; }),
              phase == 0 ? "A removal during the capture before is announced" : "A removal during the capture after is announced");
        check(std::none_of(events.begin(), events.end(), [](const auto& e) { return e.ref.id == "earlier"; }),
              "No event names the removed component");
    }
}
// The application side of a test type's subscriptions: who is listening, and how many states are alive.
struct Feed {
    std::map<std::string, std::function<void()>> listeners;
    std::map<std::string, int> received;
    int alive = 0;
    bool unsubscribeThrows = false;
    void publish() {
        const auto current = listeners;
        for (const auto& [id, listener] : current) listener();
    }
};
struct FeedState final : detail::InstanceState {
    Feed& feed;
    std::string id;
    int seen = 0;
    FeedState(Feed& source, std::string component) : feed(source), id(std::move(component)) {
        ++feed.alive;
        feed.listeners.emplace(id, [this] { ++seen; ++feed.received[id]; });
    }
    ~FeedState() override { --feed.alive; }
    void unsubscribe() override {
        feed.listeners.erase(id);
        if (feed.unsubscribeThrows) throw std::runtime_error("unsubscribe failed");
    }
};
// A test-only component type with per-instance state, registered like any other type.
class FeedType final : public detail::ComponentType {
public:
    explicit FeedType(Feed& source) : feed(source) {}
    Feed& feed;
    ComponentHandle handle(const detail::HandleIssuer& c) const override { return c.handle<ButtonHandle>(); }
    std::unique_ptr<detail::InstanceState> createState(const detail::Component& component) const override {
        return std::make_unique<FeedState>(feed, component.id);
    }
    void describe(const detail::ComponentRead& c, ComponentSnapshot& snapshot) const override {
        c.inspectInstance("Feed: describe", [&](const detail::ComponentRead::Instance& instance, bool) -> Result {
            if (const auto* state = instance.state<FeedState>()) snapshot.numericValue = state->seen;
            return {};
        });
    }
    void arrange(detail::ComponentLayout& layout) const override { layout.placement.bounds = {0, 0, 80, 30}; }
    void paint(detail::ComponentPaint&) const override {}
};
constexpr auto feedKind = static_cast<ComponentKind>(102);
static_assert(!std::is_constructible_v<detail::ComponentIdentity, Id>);
static_assert(!std::is_convertible_v<detail::ComponentLookup, detail::ComponentIdentity>);
static_assert(!std::is_constructible_v<detail::ComponentWrite, detail::ComponentRead>);
void staleComponentContextCannotRetarget() {
    auto ui = test::createUi();
    auto other = test::createUi();
    auto& state = detail::access(*ui);
    auto original = test::requireValue(ui->addButton({.id = "target", .label = u"Original"}));
    auto independent = test::requireValue(other->addButton({.id = "target", .label = u"Independent"}));
    detail::ComponentWrite context(state, *state.find("target"));
    test::requireValue(ui->addButton({.id = "unrelated"}));
    const auto before = context.describe();
    check(before && before->name == u"Original", "Unrelated insertion preserves the context");
    auto trigger = test::requireValue(ui->addButton({.id = "trigger"}));
    trigger.bind([&] {
        check(bool(original.remove()), "Request removal during a callback");
        check(context.label() == u"Original", "Pending removal preserves the original record");
        check(context.available().status == Status::notFound, "Pending removal rejects new work");
        return Result{};
    });
    const auto name = test::requireValue(ui->addLabel({.id = "name", .target = "target", .labelKind = LabelKind::name}));
    ButtonHandle replacement;
    bool replaceDuringRead = false;
    check(bool(name.connectSource({[&] {
        if (std::exchange(replaceDuringRead, false)) {
            check(bool(trigger.invoke()), "The nested operation commits removal");
            replacement = test::requireValue(ui->addButton({.id = "target", .label = u"Replacement"}));
        }
        return std::u16string(u"Replacement name");
    }, test::ignoreNotifications})), "Connect the name label");
    const auto subscription = test::requireValue(ui->semantics().subscribe([](const SemanticEvent&) {}));
    replaceDuringRead = true;
    context.enable(false);
    check(test::requireValue(ui->semantics().get({"target"})).name == u"Replacement name",
          "A fresh semantic lookup finds the replacement");
    check(context.lifetime().expired() && !context.describe(), "The old context cannot read the replacement");
    check(test::requireValue(replacement.describe()).enabled, "Resuming after semantic capture cannot disable the replacement");
    context.enable(false);
    check(test::requireValue(replacement.describe()).enabled, "The old context cannot change the replacement");
    check(test::requireValue(independent.describe()).enabled, "Equal identifiers in another UI remain independent");
}
void registeredTypeStateEndsWithItsComponent() {
    Feed feed;
    FeedType type(feed);
    detail::ScopedComponentType registration(feedKind, type);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{feedKind, {.id = "removed", .label = u"Removed"}}, {feedKind, {.id = "kept", .label = u"Kept"}}});
    auto seen = [&](const char* id) { return test::requireValue(ui.semantics().get({id})).numericValue; };
    check(feed.alive == 2 && feed.listeners.size() == 2, "Creating a component creates its type's state");
    feed.publish();
    check(seen("removed") == 1 && seen("kept") == 1, "Each component reads its own state");
    auto handle = std::get<ButtonHandle>(host.layoutHandle("removed"));
    auto trigger = test::requireValue(ui.addButton({.id = "trigger", .label = u"Remove"}));
    trigger.bind([&] {
        check(bool(handle.remove()) && feed.alive == 2 && feed.listeners.size() == 2, "The state lasts until the removal safe point");
        return Result{};
    });
    check(bool(trigger.invoke()), "The callback returns safely");
    check(feed.alive == 1, "Removal releases the component's state");
    check(feed.listeners.size() == 1 && feed.listeners.contains("kept"), "Removal ends the component's subscription only");
    feed.publish();
    check(feed.received["removed"] == 1 && feed.received["kept"] == 2, "A removed component is no longer notified");
    detail::TestProbe::seedTestComponents(host, {{feedKind, {.id = "removed", .label = u"Replacement"}}});
    check(feed.alive == 2 && seen("removed") == 0 && seen("kept") == 2, "A reused id starts with a new state");
}
void destroyingTheUiEndsRegisteredTypeSubscriptions() {
    Feed feed;
    FeedType type(feed);
    detail::ScopedComponentType registration(feedKind, type);
    auto uiOwner = test::createUi();
    detail::TestProbe::seedTestComponents(detail::access(*uiOwner), {{feedKind, {.id = "seeded", .label = u"Seeded"}}});
    auto direct = std::make_unique<detail::UiState>(std::vector<detail::Component>{{feedKind, {.id = "constructed", .label = u"Constructed"}}});
    check(feed.alive == 2 && feed.listeners.size() == 2, "Both ways of supplying components create state");
    uiOwner.reset();
    direct.reset();
    check(feed.listeners.empty(), "Destroying the UI ends every subscription");
    check(feed.alive == 0, "Destroying the UI releases every state");
    feed.publish();
    check(feed.received.empty(), "Nothing is notified after destruction");
}
void failedUnsubscribeAtRemovalStopsTheUi() {
    Feed feed;
    FeedType type(feed);
    detail::ScopedComponentType registration(feedKind, type);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{feedKind, {.id = "removed", .label = u"Removed"}}});
    feed.unsubscribeThrows = true;
    std::get<ButtonHandle>(host.layoutHandle("removed")).remove();
    check(ui.stopReason() && ui.stopReason()->kind == StopReasonKind::applicationException &&
          ui.stopReason()->message == "unsubscribe failed", "A failing unsubscribe stops the UI environment");
    check(feed.alive == 0, "The failed state is still released");
}
// ---- Writes that follow application code which removed their target.
// From the moment a removal is accepted the target takes no further write, although its record stays until the
// outermost operation ends. An operation that still had a write it needed answers notFound; one whose work was
// already done keeps its result.
struct ChangeCount {
    int count = 0;
    explicit ChangeCount(Ui& ui) { check(bool(ui.onChange([this] { ++count; })), "Observe change notifications"); }
};
void pendingTargetRefusesOwnerWrites() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Field"}));
    auto trigger = test::requireValue(ui.addButton({.id = "trigger", .label = u"Remove"}));
    check(bool(trigger.bind([&] {
        check(bool(field.remove()), "Removal is accepted inside an action");
        for (const auto& refused : {field.enable(false), field.readOnly(true), field.setTextAlign(TextAlign::right),
                                    field.setError(u"Late"), field.setValue(u"Late")})
            check(refused.status == Status::notFound, "A pending component refuses writes");
        check(ui.semantics().perform({"field"}, Verb::setValue, std::u16string(u"Late")).status == Status::notFound,
              "A pending component also refuses semantic writes");
        const auto* record = host.find("field");
        check(record && record->enabled && !record->readOnly && record->textAlign == TextAlign::left,
              "The record kept until the safe point is left unchanged");
        return Result{Status::ok, u"done"};
    })), "Bind the action");
    const auto invoked = trigger.invoke();
    check(invoked.status == Status::ok && invoked.message == u"done", "The action that removed another component keeps its result");
    check(!host.find("field"), "The component is gone after the operation");
}
// The write-back was the operation's work: its answer stands, the notification is sent once, and nothing more is
// written to the field it removed. An error label shows what was written: nothing.
void writeBackRemovingItsFieldKeepsItsResult() {
    for (bool accept : {true, false}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Field"}));
        auto error = test::requireValue(ui.addLabel({.id = "error", .target = "field", .labelKind = LabelKind::error}));
        check(bool(field.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})), "Connect");
        int writes = 0, changes = 0;
        std::u16string shown;
        check(bool(field.connectImmediate([&](const auto&) {
            ++writes;
            check(bool(field.remove()), "Removal is accepted inside the write-back");
            return accept ? Result{} : Result{Status::invalidValue, u"Refused"};
        })), "Connect the write");
        check(bool(ui.onChange([&] { ++changes; shown = test::requireValue(error.describe()).value; })), "Observe the change");
        const auto result = field.setValue(u"New");
        check(result.status == (accept ? Status::ok : Status::invalidValue), "The operation keeps the write-back's answer");
        check(writes == 1 && changes == 1, "One write and one notification");
        check(shown.empty(), "No error is written to a pending field");
        check(field.describe().status == Status::notFound, "The field is removed");
    }
}
void confirmationRemovingAMemberKeepsItsResult() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto box = test::requireValue(ui.addCheckbox({.id = "box", .label = u"Box"}));
    auto error = test::requireValue(ui.addLabel({.id = "error", .target = "box", .labelKind = LabelKind::error}));
    check(bool(box.connectSource({[] { return false; }, test::ignoreNotifications})), "Connect");
    auto button = test::requireValue(ui.addButton({.id = "save", .label = u"Save"}));
    check(bool(ui.connectConfirmation(button, {box}, [&](const auto&) {
        check(bool(box.remove()), "Removal is accepted inside submit");
        return ConfirmationResult{{Status::invalidValue, u"Refused"}, {{box, u"Refused"}}};
    })), "Group the field");
    check(bool(box.toggle()), "Edit the draft");
    int changes = 0;
    std::u16string shown;
    check(bool(ui.onChange([&] { ++changes; shown = test::requireValue(error.describe()).value; })), "Observe the change");
    const auto result = button.invoke();
    check(result.status == Status::invalidValue && result.message == u"Refused", "The group's answer stands");
    check(changes == 1, "One notification");
    check(shown.empty(), "No error is written to a pending member");
}
void confirmedCheckboxRefusalAfterRemoval() {
    for (bool semantic : {false, true}) {
        auto owner = test::createUi();
        auto& ui = *owner;
        const auto box = test::requireValue(ui.addCheckbox({.id = "box"}));
        std::function<void()> notify;
        int reads = 0, cancels = 0, writes = 0, repaints = 0;
        detail::access(ui).onInvalidate([&] { ++repaints; });
        const auto cancel = [&] { ++cancels; notify(); };
        const auto read = [&] { ++reads; return false; };
        const auto subscribe = [&](std::function<void()> changed) {
            notify = std::move(changed);
            return std::function<void()>(cancel);
        };
        check(bool(box.connectSource({read, subscribe})), "Connect the original checkbox");
        check(bool(box.connectConfirmed([&](const Change<CheckboxHandle>& change) {
            ++writes;
            check(change.field == box && change.value && !change.origin, "Confirm the original draft and origin");
            check(bool(box.remove()), "Remove the checkbox during confirmation");
            return Result{Status::invalidValue, u"Refused"};
        })), "Connect the confirming writer");
        check(bool(box.toggle()), "Edit the confirmed checkbox");
        ChangeCount changes(ui);
        const auto refused = semantic ? ui.semantics().perform({"box"}, Verb::confirm) : box.confirm();
        check(refused.status == Status::invalidValue && refused.message == u"Refused" &&
              writes == 1 && changes.count == 1 && cancels == 1,
              "The original outcome, notification and cancellation each survive removal");
        const auto replacement = test::requireValue(ui.addCheckbox({.id = "box"}));
        const int before = repaints;
        notify();
        check(reads == 1 && repaints == before && !test::requireValue(replacement.describe()).invalid,
              "Late delivery leaves the reused identifier alone");
    }
}
void mixedConfirmationKeepsOriginalBatch() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto box = test::requireValue(ui.addCheckbox({.id = "box"}));
    const auto radio = test::requireValue(ui.addRadioGroup({.id = "radio"}, choices));
    const auto slider = test::requireValue(ui.addSlider({.id = "slider"}, {0, 10, 1}));
    const auto button = test::requireValue(ui.addButton({.id = "apply"}));
    check(bool(box.connectSource({[] { return false; }, test::ignoreNotifications})), "Connect checkbox");
    check(bool(radio.connectSource({[] { return std::optional<OptionValue>{{"a"}}; }, test::ignoreNotifications})),
          "Connect radio group");
    check(bool(slider.connectSource({[] { return 2; }, test::ignoreNotifications})), "Connect slider");
    int submits = 0;
    check(bool(ui.connectConfirmation(button, {slider, box, radio}, [&](const auto& batch) {
        ++submits;
        if (submits == 1) {
            check(batch.size() == 3, "Submit all three members in declaration order");
            const auto& numeric = std::get<Change<SliderHandle>>(batch.at(0));
            const auto& checked = std::get<Change<CheckboxHandle>>(batch.at(1));
            const auto& selected = std::get<Change<RadioGroupHandle>>(batch.at(2));
            check(numeric.field == slider && numeric.origin == 2 && numeric.value == 6 &&
                  checked.field == box && !checked.origin && checked.value &&
                  selected.field == radio && selected.origin == OptionValue{"a"} && selected.value == OptionValue{"b"},
                  "Deliver the original handles, typed values and origins");
            check(button.invoke().status == Status::busy, "Reentry cannot submit the batch twice");
            check(bool(box.remove()), "Remove a batch member during submission");
            return ConfirmationResult{{Status::invalidValue, u"Refused"}, {{box, u"Retired"}, {radio, u"Choose again"}}};
        }
        check(batch.size() == 2 && std::get<Change<SliderHandle>>(batch.at(0)).field == slider &&
              std::get<Change<RadioGroupHandle>>(batch.at(1)).field == radio,
              "A later batch includes only the surviving members in order");
        return ConfirmationResult{};
    })), "Connect the mixed confirmation group");
    check(bool(slider.setValue(6)) && bool(box.toggle()) &&
          bool(ui.semantics().perform({"radio", OptionValue{"b"}}, Verb::select)), "Edit the mixed draft");
    ChangeCount changes(ui);
    const auto refused = ui.semantics().perform({"apply"}, Verb::invoke);
    check(refused.status == Status::invalidValue && refused.message == u"Refused" &&
          submits == 1 && changes.count == 1, "Report the original refusal exactly once");
    check(test::requireValue(slider.draft()) == 6 && test::requireValue(radio.draft()) == OptionValue{"b"} &&
          test::requireValue(radio.describe()).invalid, "Keep survivor drafts and map their errors");
    const auto replacement = test::requireValue(ui.addCheckbox({.id = "box"}));
    check(!test::requireValue(replacement.describe()).invalid, "The replacement inherits no error");
    check(bool(button.invoke()) && submits == 2 && changes.count == 2 &&
          !test::requireValue(radio.describe()).invalid, "A later acceptance clears the surviving error");
}
// A callback that runs during a choice: the capture's source read before anything changes, and the repaint request
// between the new draft and its write. A dropdown chooses from its open popup. Its Enter key closes the popup first, and
// that repaint comes before the draft.
enum class Phase { capture, repaint };
enum class Revoke { disable, remove, disableOption, readOnly };
enum class Choice { checkbox, radio, dropdown, slider };
enum class Via { typed, semantic, key };
void choiceCallbacksStopTheRemainingMutation() {
    for (const auto choice : {Choice::checkbox, Choice::radio, Choice::dropdown, Choice::slider})
        for (const auto phase : {Phase::capture, Phase::repaint})
            for (const auto revoke : {Revoke::disable, Revoke::remove, Revoke::disableOption, Revoke::readOnly}) {
                // Only these kinds have options, and only the slider can become read-only.
                if (revoke == Revoke::disableOption && choice != Choice::radio && choice != Choice::dropdown) continue;
                if (revoke == Revoke::readOnly && choice != Choice::slider) continue;
                for (const auto via : {Via::typed, Via::semantic, Via::key}) {
                    if (via == Via::key && choice != Choice::dropdown) continue;
                    SCOPED_TRACE(::testing::Message() << "choice " << static_cast<int>(choice) << " phase "
                        << static_cast<int>(phase) << " revoke " << static_cast<int>(revoke) << " via " << static_cast<int>(via));
                    auto owner = test::createUi();
                    auto& ui = *owner;
                    auto tree = ui.semantics();
                    int writes = 0;
                    const auto write = [&](const auto&) { ++writes; return Result{}; };
                    const auto optionA = [] { return std::optional<OptionValue>{{"a"}}; };
                    std::function<Result()> disable, discard, disableOption, readOnly, typed, semanticChoice;
                    std::function<bool(bool drafted)> draftIs;
                    std::function<bool()> dropdownDraftEmpty;
                    std::function<void()> prepare = [] {};
                    if (choice == Choice::checkbox) {
                        const auto field = test::requireValue(ui.addCheckbox({.id = "field"}));
                        check(bool(field.connectSource({[] { return false; }, test::ignoreNotifications})) &&
                              bool(field.connectImmediate(write)), "Connect checkbox");
                        disable = [=] { return field.enable(false); };
                        discard = [=] { return field.remove(); };
                        typed = [=] { return field.toggle(); };
                        semanticChoice = [&] { return tree.perform({"field"}, Verb::toggle); };
                        draftIs = [=](bool drafted) { return test::requireValue(field.draft()) == drafted; };
                    } else if (choice == Choice::radio) {
                        const auto field = test::requireValue(ui.addRadioGroup({.id = "field"}, choices));
                        check(bool(field.connectSource({optionA, test::ignoreNotifications})) &&
                              bool(field.connectImmediate(write)), "Connect radio group");
                        disable = [=] { return field.enable(false); };
                        discard = [=] { return field.remove(); };
                        disableOption = [=] { return field.enableOption({"b"}, false); };
                        typed = [=] { return field.select({"b"}); };
                        semanticChoice = [&] { return tree.perform({"field", OptionValue{"b"}}, Verb::select); };
                        draftIs = [=](bool drafted) {
                            return test::requireValue(field.draft()) == OptionValue{drafted ? "b" : "a"};
                        };
                    } else if (choice == Choice::dropdown) {
                        const auto field = test::requireValue(ui.addDropdown({.id = "field"}, choices));
                        check(bool(field.connectSource({optionA, test::ignoreNotifications})) &&
                              bool(field.connectImmediate(write)), "Connect dropdown");
                        prepare = [&ui, field] {
                            check(bool(field.open()) && test::requireValue(field.describe()).expanded &&
                                  bool(detail::access(ui).keyDown({.key = Key::down})), "Open the popup on the option");
                        };
                        disable = [=] { return field.enable(false); };
                        discard = [=] { return field.remove(); };
                        disableOption = [=] {
                            auto items = choices;
                            items[1].enabled = false;
                            return field.setItems(items);
                        };
                        typed = [=] { return field.select({"b"}); };
                        semanticChoice = [&] { return tree.perform({"field", OptionValue{"b"}}, Verb::select); };
                        draftIs = [=](bool drafted) {
                            return test::requireValue(field.draft()) == OptionValue{drafted ? "b" : "a"};
                        };
                        dropdownDraftEmpty = [=] { return !test::requireValue(field.draft()); };
                    } else {
                        const auto field = test::requireValue(ui.addSlider({.id = "field"}, {0, 10, 1}));
                        check(bool(field.connectSource({[] { return 1; }, test::ignoreNotifications})) &&
                              bool(field.connectImmediate(write)), "Connect slider");
                        disable = [=] { return field.enable(false); };
                        discard = [=] { return field.remove(); };
                        // No handle changes this after creation; the write-back guards it all the same.
                        readOnly = [&ui] { detail::access(ui).setReadOnly("field", true); return Result{}; };
                        typed = [=] { return field.setValue(6); };
                        semanticChoice = [&] { return tree.perform({"field"}, Verb::setValue, 6); };
                        draftIs = [=](bool drafted) { return test::requireValue(field.draft()) == (drafted ? 6 : 1); };
                    }
                    bool armed = false;
                    const auto change = [&] {
                        if (!std::exchange(armed, false)) return;
                        const auto& revocation = revoke == Revoke::disable ? disable
                            : revoke == Revoke::remove ? discard : revoke == Revoke::readOnly ? readOnly : disableOption;
                        check(bool(revocation()), "Change admission inside the callback");
                    };
                    Subscription events;
                    if (phase == Phase::capture) {
                        const auto reader = test::requireValue(ui.addLabel({.id = "reader"}));
                        check(bool(reader.connectSource([&] { change(); return std::u16string(u"read"); })),
                              "Connect the reader");
                        events = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
                    } else {
                        detail::access(ui).onInvalidate(change);
                    }
                    prepare();
                    armed = true;
                    const auto result = via == Via::typed ? typed() : via == Via::semantic ? semanticChoice()
                        : detail::access(ui).keyDown({.key = Key::enter});
                    EXPECT_FALSE(armed) << "The callback ran";
                    // A capture before the key takes the focus or the popup's candidate away, so Enter chooses nothing.
                    const bool nothingToChoose = via == Via::key && phase == Phase::capture;
                    EXPECT_EQ(result.status, revoke == Revoke::readOnly ? Status::readOnly
                        : revoke == Revoke::remove || (nothingToChoose && revoke == Revoke::disable) ? Status::notFound
                        : nothingToChoose ? Status::ok : Status::disabled);
                    EXPECT_EQ(writes, 0) << "Nothing is written back after the revocation";
                    // Before the draft changes it stays; a draft already taken stays unwritten. New dropdown items
                    // clear a draft they disable.
                    if (revoke == Revoke::remove) continue;
                    const bool drafted = phase == Phase::repaint && via != Via::key;
                    if (drafted && choice == Choice::dropdown && revoke == Revoke::disableOption)
                        EXPECT_TRUE(dropdownDraftEmpty());
                    else EXPECT_TRUE(draftIs(drafted));
                }
            }
}
struct ListFixture {
    std::unique_ptr<Ui> owner = test::createUi();
    ListHandle list = test::requireValue(owner->addList({.id = "list", .label = u"List"}, choices));
    std::optional<OptionValue> value{{"a"}};
    bool removeOnWrite = false;
    int reads = 0, removeOnRead = 0, disableOnRead = 0;
    int writes = 0;
    ListFixture() {
        check(bool(list.connectSource({[this] {
            ++reads;
            if (reads == disableOnRead) check(bool(list.enable(false)), "Disable the list inside the required read");
            if (reads == removeOnRead) check(bool(list.remove()), "Removal is accepted inside read");
            return value;
        }, test::ignoreNotifications})), "Connect the list");
        check(bool(list.connectImmediate([this](const auto& change) {
            ++writes;
            check(change.field == list && change.origin == value, "Write-back identifies the original list and selection");
            value = change.value;
            if (removeOnWrite) check(bool(list.remove()), "Removal is accepted inside the write-back");
            return Result{};
        })), "Connect the write");
    }
};
void listReadRemovingTheListStopsItsWrites() {
    enum class Call { select, reselect, setItems, semanticSelect, semanticReselect };
    for (const auto call : {Call::select, Call::reselect, Call::setItems, Call::semanticSelect, Call::semanticReselect}) {
        ListFixture f;
        ChangeCount changes(*f.owner);
        const bool semantic = call == Call::semanticSelect || call == Call::semanticReselect;
        const int expectedReads = semantic ? 2 : 1;
        const int before = f.reads;
        f.removeOnRead = before + expectedReads;
        const OptionValue row{call == Call::reselect || call == Call::semanticReselect ? "a" : "b"};
        Result result;
        if (semantic) result = f.owner->semantics().perform({"list", row}, Verb::select);
        else if (call == Call::setItems) result = f.list.setItems({{{"b"}, u"Beta"}});
        else result = f.list.select(row);
        check(result.status == Status::notFound, "A write that was still needed answers notFound");
        check(f.reads == before + expectedReads && f.writes == 0 && changes.count == 0,
              "A removed list gets no more reads, writes or notifications");
    }
}
void listSelectionRechecksAdmissionAfterReading() {
    for (const bool semantic : {false, true}) {
        ListFixture f;
        ChangeCount changes(*f.owner);
        check(bool(f.list.focus()), "Start with the first row as the candidate");
        const auto select = [&] {
            return semantic ? f.owner->semantics().perform({"list", OptionValue{"b"}}, Verb::select)
                            : f.list.select({"b"});
        };
        const int expectedReads = semantic ? 2 : 1;
        const int before = f.reads;
        f.disableOnRead = before + expectedReads;
        check(select().status == Status::disabled, "Selection rechecks admission after its required read");
        check(f.reads == before + expectedReads && f.writes == 0 && changes.count == 0,
              "Refusing selection neither rereads nor writes nor notifies");
        check(test::requireValue(f.list.describe()).candidate == OptionValue{"a"}, "Refusal keeps the candidate");

        check(bool(f.list.enable(true)), "Restore admission for an independent selection");
        const int retryReads = f.reads;
        check(bool(select()), "The independent selection succeeds");
        check(f.reads == retryReads + expectedReads && f.writes == 1 && changes.count == 1 &&
              f.value == OptionValue{"b"}, "The next selection reads once for its write, writes once and notifies once");
        check(test::requireValue(f.list.describe()).candidate == OptionValue{semantic ? "a" : "b"},
              "Only the typed selection moves the candidate");
    }
}
void completedListSelectionDoesNotRepaintPendingList() {
    for (const bool semantic : {false, true}) {
        ListFixture f;
        int repaints = 0, changes = 0, repaintsAtChange = -1;
        detail::access(*f.owner).onInvalidate([&] { ++repaints; });
        check(bool(f.owner->onChange([&] {
            ++changes;
            repaintsAtChange = repaints;
        })), "Observe the selection's notification");
        check(bool(f.list.connectImmediate([&](const Change<ListHandle>& change) {
            ++f.writes;
            check(change.field == f.list && change.origin == OptionValue{"a"} &&
                  change.value == OptionValue{"b"}, "The original list and the live origin reach the writer");
            f.value = change.value;
            check(bool(f.list.remove()), "Remove the list during its write");
            check(f.list.select({"a"}).status == Status::notFound, "Pending removal rejects reentrant selection");
            return Result{Status::ok, u"Saved"};
        })), "Install a writer that removes the target");
        const int before = f.reads;
        const auto result = semantic ? f.owner->semantics().perform({"list", OptionValue{"b"}}, Verb::select)
                                     : f.list.select({"b"});
        check(result.status == Status::ok && result.message == u"Saved", "The completed writer's result stands");
        check(f.reads == before + (semantic ? 2 : 1) && f.writes == 1 && changes == 1,
              "Selection performs one required origin read, one write and one notification");
        check(repaintsAtChange == 0 && repaints == 1, "Only removal repaints after the completed write");
        const auto replacement = test::requireValue(f.owner->addList({.id = "list", .label = u"Replacement"}, choices));
        repaints = 0;
        check(f.list.select({"b"}).status == Status::notFound && repaints == 0,
              "A stale handle cannot repaint a replacement using its identifier");
        check(!test::requireValue(replacement.describe()).candidate && changes == 1,
              "The replacement starts without a candidate and receives no stale notification");
    }
}
void listWriteRemovingTheList() {
    {
        ListFixture f; ChangeCount changes(*f.owner);
        f.removeOnWrite = true;
        check(bool(f.list.select({"b"})), "The selection was written: its result stands");
        check(f.writes == 1 && f.value == OptionValue{"b"} && changes.count == 1, "One selection write and one notification");
    }
    ListFixture f; ChangeCount changes(*f.owner);
    f.removeOnWrite = true;
    check(f.list.setItems({{{"b"}, u"Beta"}}).status == Status::notFound,
          "Clearing the selection was only a step: the items were never replaced");
    check(f.writes == 1 && !f.value && changes.count == 1, "The completed clear writes and notifies exactly once");
}
struct RemovingClipboard final : Clipboard {
    std::function<void()> onWrite, onRead;
    bool writeText(std::u16string_view) override { if (onWrite) onWrite(); return true; }
    Query<std::u16string> readText() override { if (onRead) onRead(); return {Status::ok, {}, u"Pasted"}; }
};
void clipboardRemovingTheFieldStopsTheEdit() {
    for (int call = 0; call < 3; ++call) {  // cut, copy, paste
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
        RemovingClipboard clipboard;
        host.setClipboard(&clipboard);
        auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Field"}));
        check(bool(field.connectSource({[] { return std::u16string(u"Text"); }, test::ignoreNotifications})), "Connect");
        int writes = 0;
        check(bool(field.connectImmediate([&](const auto&) { ++writes; return Result{}; })), "Connect the write");
        check(bool(field.select(0, 4)) && bool(field.focus()), "Select");
        bool removed = false;
        const auto removeField = [&] { removed = true; check(bool(field.remove()), "Removal is accepted inside the clipboard call"); };
        (call == 2 ? clipboard.onRead : clipboard.onWrite) = removeField;
        const auto result = call == 0 ? field.cut() : call == 1 ? field.copy() : host.keyDown({.ctrl = true, .letter = u'V'});
        check(removed, "The clipboard was called, which removed the field");
        check(result.status == (call == 1 ? Status::ok : Status::notFound), "Only a finished copy succeeds");
        check(writes == 0, "Nothing is written back for a removed field");
        host.setClipboard(nullptr);
    }
}
void menuRowWriteRemovesItsList() {
    ListFixture fixture;
    auto& ui = *fixture.owner;
    check(bool(ui.addContextMenu(fixture.list, {{.id = "run", .label = u"Run"}})), "Attach a list menu");
    int opened = 0;
    const auto subscription = test::requireValue(ui.semantics().subscribe([&](const SemanticEvent& event) {
        if (event.kind == SemanticEventKind::menuOpened) ++opened;
    }));
    fixture.removeOnWrite = true;
    const auto result = ui.openContextMenu(fixture.list, MenuPosition{8, 8}, OptionValue{"b"});
    ui.semantics().dispatchEvents();
    check(result.status == Status::notFound && fixture.writes == 1 && fixture.value == OptionValue{"b"},
          "The row write completes once, and the opening reports the retired target");
    check(opened == 0 && !test::requireValue(ui.contextMenuOpen()) &&
          ui.semantics().get({test::requireValue(menuNodeId("list"))}).status == Status::notFound,
          "The interrupted opening creates no menu or open event");
}
void menuOpeningWhoseTargetIsRemovedAnswersNotFound() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    RemovingClipboard clipboard;
    host.setClipboard(&clipboard);
    auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Field"}));
    clipboard.onRead = [&] { check(bool(field.remove()), "Removal is accepted while the menu reads the clipboard"); };
    check(host.openMenu("field", std::nullopt, std::nullopt).status == Status::notFound, "No menu opens on a removed component");
    host.setClipboard(nullptr);
}
// Moving the focus finishes a composition elsewhere, and that write-back removes the component about to take it.
void focusTargetRemovedByTheCompositionWriteBack() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Field"}));
    auto next = test::requireValue(ui.addButton({.id = "next", .label = u"Next"}));
    check(bool(field.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})), "Connect");
    check(bool(field.connectImmediate([&](const auto&) {
        check(bool(next.remove()), "Removal is accepted inside the write-back");
        return Result{};
    })), "Connect the write");
    check(bool(field.focus()) && bool(host.compositionUpdate(u"x", 1)), "Compose");
    std::vector<std::string> moves;
    host.onFocus([&](const auto&, const auto& to) { moves.push_back(to); });
    check(next.focus().status == Status::notFound, "The focus cannot move to a removed component");
    check(std::find(moves.begin(), moves.end(), "next") == moves.end(), "The removed component never takes the focus");
}
void focusTargetDisabledByTheCompositionWriteBack() {
    auto ui = test::createUi();
    detail::HostClaim claim(*ui);
    auto field = test::requireValue(ui->addTextField({.id = "field"}));
    auto next = test::requireValue(ui->addButton({.id = "next"}));
    int writes = 0;
    check(bool(field.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})), "Connect the source");
    check(bool(field.connectImmediate([&](const auto&) {
        ++writes;
        check(bool(next.enable(false)), "Disable the destination inside the write-back");
        return Result{};
    })), "Connect the write");
    check(bool(field.focus()) && bool(claim.state().compositionUpdate(u"x", 1)), "Compose");
    check(next.focus().status == Status::disabled, "Focus rechecks the surviving destination after write-back");
    check(claim.state().focused() == "field" && writes == 1, "The original focus and completed write are preserved");
    check(bool(next.enable(true)) && bool(next.focus()) && writes == 1, "A fresh focus succeeds without another write");
}
// Taking the focus runs the blur callback of the component that had it; these operations still have something to
// write afterwards.
void blurRemovingTheTargetStopsWhatFollows() {
    for (int call = 0; call < 3; ++call) {  // open a dropdown, focus a list item, focus a list
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto other = test::requireValue(ui.addTextField({.id = "other", .label = u"Other"}));
        auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown", .label = u"Dropdown"}, choices));
        auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"}, choices));
        const Source<std::optional<OptionValue>> source{[] { return std::optional<OptionValue>{{"a"}}; }, test::ignoreNotifications};
        check(bool(dropdown.connectSource(source)) && bool(list.connectSource(source)), "Connect");
        check(bool(dropdown.connectImmediate([](const auto&) { return Result{}; })), "Connect the write");
        check(bool(other.focus()), "Focus the other field");
        bool removed = false;
        check(bool(other.onBlur([&] {
            removed = true;
            check(bool(call == 0 ? dropdown.remove() : list.remove()), "Removal is accepted inside the blur callback");
        })), "Set the blur callback");
        const auto result = call == 0 ? dropdown.open() : call == 1 ? list.focus({"b"}) : list.focus();
        check(removed, "Taking the focus ran the blur callback, which removed the target");
        // Taking the focus was all the last one had to do.
        check(result.status == (call == 2 ? Status::ok : Status::notFound), "What was still to be written answers notFound");
    }
}
void blurDisablingTheDropdownPreventsOpening() {
    for (bool semantic : {false, true}) {
        auto owner = test::createUi();
        auto& ui = *owner;
        const auto other = test::requireValue(ui.addTextField({.id = "other"}));
        const auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown"}, choices));
        check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{{"a"}}; },
                                           test::ignoreNotifications})), "Connect the dropdown source");
        int writes = 0;
        check(bool(dropdown.connectImmediate([&](const auto&) { ++writes; return Result{}; })),
              "Connect the dropdown writer");
        check(bool(other.focus()), "Focus the field that will blur");
        check(bool(other.onBlur([&] {
            check(bool(dropdown.enable(false)), "Disable the dropdown during blur");
        })), "Connect the blur callback");
        const auto opened = semantic ? ui.semantics().perform({"dropdown"}, Verb::open) : dropdown.open();
        const auto snapshot = test::requireValue(dropdown.describe());
        check(opened.status == Status::disabled && !snapshot.expanded && !snapshot.candidate && writes == 0,
              "Opening rechecks dropdown admission after blur");
    }
}
void popupChoiceCompletesWhenItsWriterRemovesTheDropdown() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown"}, choices));
    check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{{"a"}}; },
                                       test::ignoreNotifications})), "Connect the dropdown source");
    int writes = 0;
    check(bool(dropdown.connectImmediate([&](const Change<DropdownHandle>& change) {
        ++writes;
        check(change.field == dropdown && change.origin == OptionValue{"a"} && change.value == OptionValue{"b"} &&
              !test::requireValue(dropdown.describe()).expanded, "Close the original popup before the writer runs");
        check(bool(dropdown.remove()), "Remove the dropdown during its selection write");
        return Result{Status::ok, u"Saved"};
    })), "Connect a writer that removes the dropdown");
    check(bool(ui.semantics().perform({"dropdown"}, Verb::open)), "Open the original popup");
    auto& host = detail::access(ui);
    check(bool(host.keyDown({.key = Key::down})), "Move the popup candidate");
    ChangeCount changes(ui);
    const auto chosen = host.keyDown({.key = Key::enter});
    check(chosen.status == Status::ok && chosen.message == u"Saved" && writes == 1 && changes.count == 1 &&
          dropdown.describe().status == Status::notFound, "Finish the original selection once");
    (void)host.keyDown({.key = Key::enter});
    check(writes == 1 && changes.count == 1, "Later input cannot repeat the retired selection");
}
void relayoutRemovingTheFieldStopsTheCaret() {
    for (Key key : {Key::home, Key::up}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
        auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Field", .multiline = true}));
        check(bool(field.focus()), "Focus");
        host.onRelayout([&] { check(bool(field.remove()), "Removal is accepted during the relayout"); });
        check(host.keyDown({.key = key}).status == Status::notFound, "The caret of a removed field does not move");
        host.onRelayout({});
    }
}
// ---- Semantic events dispatched while an operation runs.
// The events are delivered, and an accepted removal still waits for the outermost operation to end.

enum class ArrangeCallback { measure, source };
// Removes the field being arranged and dispatches, at each call arranging makes of the callback in turn.
void dispatchWhileArrangingKeepsThePendingRecord() {
    for (const auto callback : {ArrangeCallback::measure, ArrangeCallback::source}) {
        int calls = 0;
        for (;; ++calls) {
            auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
            auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Field", .value = u"Draft"}));
            bool armed = false, acted = false, accepted = false, kept = false;
            int skip = calls, delivered = 0;
            Status reused = Status::ok;
            const auto act = [&] {
                if (!armed || skip-- > 0) return;
                armed = false; acted = true;
                accepted = bool(field.remove());
                ui.semantics().dispatchEvents();
                kept = host.find("field") != nullptr;
                reused = ui.addButton({.id = "field", .label = u"Another kind"}).status;
            };
            CallingMeasure measure;
            if (callback == ArrangeCallback::measure) measure.call = act;
            else {
                // A name label's source is one that arranging the field reads.
                auto name = test::requireValue(ui.addLabel({.id = "name", .target = "field", .labelKind = LabelKind::name}));
                check(bool(name.connectSource(Source<std::u16string>{
                          [&] { act(); return std::u16string(u"Name from the source"); }, test::ignoreNotifications})),
                      "Connect the name source");
            }
            auto subscription = test::requireValue(ui.semantics().subscribe([&](const SemanticEvent&) { ++delivered; }));
            // Leaves an event for the dispatch to deliver.
            test::requireValue(ui.addButton({.id = "later", .label = u"Later"}));
            // A semantic capture reads sources before the operation has begun; without a subscriber every read is
            // one of the pass itself, and the undelivered event is dispatched all the same.
            if (callback == ArrangeCallback::source) subscription = Subscription{};
            const auto node = layout::column({layout::component(field)});
            ScrollState scroll;
            armed = true;
            const auto frame = arrange(node, ui, webAppearance(), measure, 300, 400, 1.f, scroll);
            if (!acted) break;
            check(accepted, "The removal is accepted during the pass");
            check(kept, "Dispatching during the pass leaves the removal pending");
            check(reused != Status::ok, "The id is in use until the removal is committed");
            check(callback == ArrangeCallback::source || delivered > 0, "The events are still delivered");
            check(bool(frame.result) && !ui.stopReason(), "The pass completes");
            check(!host.find("field"), "The component is removed when the pass ends");
            auto other = test::requireValue(ui.addButton({.id = "field", .label = u"Another kind"}));
            check(test::requireValue(other.describe()).kind == ComponentKind::button, "The id names the new component");
            check(bool(arrange(layout::column({layout::component(other)}), ui, webAppearance(), measure, 300, 400, 1.f, scroll).result),
                  "The new component is arranged");
        }
        check(calls > 0, "Arranging ran the callback");
    }
}
void dispatchInANestedOperationKeepsThePendingRecord() {
    for (const bool subscribed : {true, false}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
        auto removed = test::requireValue(ui.addTextField({.id = "removed", .label = u"Removed"}));
        auto first = test::requireValue(ui.addTextField({.id = "first", .label = u"First"}));
        auto second = test::requireValue(ui.addTextField({.id = "second", .label = u"Second"}));
        auto trigger = test::requireValue(ui.addButton({.id = "trigger", .label = u"Run"}));
        check(bool(first.focus()), "Focus");
        auto subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
        test::requireValue(ui.addButton({.id = "later", .label = u"Later"}));
        if (!subscribed) subscription = Subscription{};
        bool keptInside = false, keptAfterInner = false;
        // Three deep: the action, the focus change it makes and the blur callback that change runs.
        check(bool(first.onBlur([&] {
            check(bool(removed.remove()), "Removal is accepted inside a blur callback");
            ui.semantics().dispatchEvents();
            keptInside = host.find("removed") != nullptr;
        })), "Set the blur callback");
        check(bool(trigger.bind([&] {
            const auto moved = second.focus();
            ui.semantics().dispatchEvents();
            keptAfterInner = host.find("removed") != nullptr;
            return moved;
        })), "Bind the action");
        check(bool(trigger.invoke()) && !ui.stopReason(), "The action runs");
        check(keptInside && keptAfterInner, "Dispatching inside operations leaves the removal pending");
        check(!host.find("removed"), "The outermost operation removes the component");
    }
}
// Ending one removal runs application code (an unsubscribe), which may dispatch while the others wait.
void dispatchDuringACommitLeavesTheRestToIt() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    auto waiting = test::requireValue(ui.addTextField({.id = "waiting", .label = u"Waiting"}));
    auto retiring = test::requireValue(ui.addTextField({.id = "retiring", .label = u"Retiring"}));
    auto trigger = test::requireValue(ui.addButton({.id = "trigger", .label = u"Remove"}));
    auto later = test::requireValue(ui.addButton({.id = "later", .label = u"Later"}));
    bool waited = false;
    bool laterWaited = false;
    std::vector<Id> cancellations;
    Status written = Status::ok;
    Status queued = Status::failed;
    const Source<std::u16string> waitingSource{
        [] { return std::u16string(u"text"); },
        [&](std::function<void()>) {
            return std::function<void()>([&] { cancellations.push_back("waiting"); });
        }};
    check(bool(waiting.connectSource(waitingSource)), "Connect the waiting source");
    // Named, because cl.exe 19.44 stops with an internal error when this is written inside the connectSource() call.
    const Source<std::u16string> source{
        [] { return std::u16string(u"text"); },
        [&](std::function<void()>) {
            return std::function<void()>([&] {
                cancellations.push_back("retiring");
                ui.semantics().dispatchEvents();
                waited = host.find("waiting") != nullptr;
                written = retiring.enable(false).status;
                queued = later.remove().status;
                laterWaited = host.find("later") != nullptr;
                cancellations.push_back("returning");
            });
        }};
    check(bool(retiring.connectSource(source)), "Connect the source");
    auto subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
    check(bool(trigger.bind([&] {
        check(bool(waiting.remove()) && bool(retiring.remove()), "Both removals are accepted");
        return Result{};
    })), "Bind the action");
    check(bool(trigger.invoke()) && !ui.stopReason(), "The action runs");
    check(waited, "A dispatch during the commit does not commit inside it");
    check(written == Status::notFound, "The component being removed still refuses writes");
    check(queued == Status::ok && laterWaited, "A removal requested during cancellation waits for that callback");
    check(!host.find("waiting") && !host.find("retiring") && !host.find("later"), "The active commit drains all removals");
    uiOwner.reset();
    check(cancellations == std::vector<Id>{"retiring", "returning", "waiting"},
          "The next cancellation waits for the first to return and each source is canceled once");
}
// A wheel or thumb request takes the semantic "before" capture, which runs the application's source reads. What a read
// does there must neither be written to nor hand the scroll to a replacement.
enum class ScrolledKind { ownedRegion, textField, dropdownPopup, contextMenu };
enum class DisturbanceKind { removed, replaced, closed, reopened };
// A scrollable page with a subscriber and a source whose next read runs `duringRead` once.
struct ScrollWorld {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    test::FakeMeasure measure;
    ScrollState page;
    std::function<void()> duringRead;
    LabelHandle filler = test::requireValue(ui.addLabel({.id = "filler"}));
    std::optional<Subscription> subscription;
    ScrollWorld() {
        check(bool(filler.connectSource(Source<std::u16string>{[this] {
            if (auto act = std::exchange(duringRead, {})) act();
            return std::u16string(1000, u'x');
        }, test::ignoreNotifications})), "The filler reads a source");
        subscription.emplace(test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {})));
    }
    Frame show(const ComponentHandle& subject) {
        auto content = layout::component(subject);
        if (const auto* label = std::get_if<LabelHandle>(&subject)) content = layout::verticalText(*label, 100);
        return arrange(layout::scroll(layout::column({std::move(content), layout::component(filler)})), ui,
                       webAppearance(), measure, 160, 220, 1, page);
    }
};
ComponentHandle createScrolled(Ui& ui, ScrolledKind subject) {
    if (subject == ScrolledKind::ownedRegion)
        return test::requireValue(ui.addLabel({.id = "scrolling", .value = std::u16string(100, u'\u4e00'),
                                               .writingMode = WritingMode::vertical}));
    if (subject == ScrolledKind::textField)
        return test::requireValue(ui.addTextField({.id = "scrolling", .value = u"one\ntwo\nthree\nfour\nfive\nsix",
                                                   .multiline = true, .visibleLines = 2}));
    if (subject == ScrolledKind::contextMenu) {
        auto button = test::requireValue(ui.addButton({.id = "scrolling", .label = u"Menu target"}));
        std::vector<MenuItem> items;
        for (int i = 0; i < 30; ++i) items.push_back({.id = "app.item" + std::to_string(i), .label = u"Command"});
        check(bool(ui.addContextMenu(button, items, MenuMode::replace)) &&
              bool(ui.openContextMenu(button, MenuPosition{0, 0})), "The scrolling context menu opens");
        return button;
    }
    std::vector<OptionItem> items;
    for (int i = 0; i < 30; ++i) items.push_back({{std::to_string(i)}, u"Option"});
    auto dropdown = test::requireValue(ui.addDropdown({.id = "scrolling", .label = u"Dropdown"}, items));
    check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{{"0"}}; }, test::ignoreNotifications})) &&
          bool(dropdown.connectConfirmed([](const auto&) { return Result{}; })) && bool(dropdown.open()), "The scrolling dropdown opens");
    return dropdown;
}
// Where the subject is scrolled to, as a fresh arrangement shows it.
std::vector<int> scrollPositions(const Frame& frame) {
    std::vector<int> positions;
    for (const auto& region : frame.regions) positions.push_back(region.state->offset);
    for (const auto& item : frame.items) positions.push_back(static_cast<int>(item.view.first));
    if (const auto* menu = frame.menuPanel()) positions.push_back(menu->menuRows.front().bounds.y);
    return positions;
}
void expectScrollLeavesADisturbedSubjectAlone(ScrolledKind subject, std::initializer_list<DisturbanceKind> disturbances) {
    for (const auto disturbance : disturbances) {
        for (const bool thumb : {false, true}) {
            if (thumb && subject == ScrolledKind::contextMenu) continue;
            SCOPED_TRACE(testing::Message() << "disturbance " << static_cast<int>(disturbance) << (thumb ? ", scrollTo" : ", wheel"));
            ScrollWorld world;
            const auto handle = createScrolled(world.ui, subject);
            const auto frame = world.show(handle);
            const auto region = std::find_if(frame.regions.begin(), frame.regions.end(),
                                             [&](const auto& r) { return r.component == handle; });
            const bool menu = subject == ScrolledKind::contextMenu;
            ASSERT_TRUE(menu ? frame.menuPanel() && frame.menuPanel()->menuMaximum > 0
                             : region != frame.regions.end() && region->maximum > 0);
            const Rect clip = menu ? frame.menuPanel()->bounds : region->clip;
            ComponentHandle shown = handle;
            std::vector<int> before;
            world.duringRead = [&] {
                if (disturbance == DisturbanceKind::removed || disturbance == DisturbanceKind::replaced)
                    check(bool(remove(handle)), "A source read removes the scrolled component");
                else if (menu) check(bool(world.ui.closeContextMenu()), "A source read closes the menu");
                else detail::access(world.ui).closePopup();
                if (disturbance == DisturbanceKind::replaced) shown = createScrolled(world.ui, subject);
                if (disturbance == DisturbanceKind::reopened) {
                    if (menu) check(bool(world.ui.openContextMenu(handle, MenuPosition{0, 0})), "A source read reopens the menu");
                    else check(bool(std::get<DropdownHandle>(handle).open()), "A source read reopens the dropdown");
                }
                if (disturbance == DisturbanceKind::replaced || disturbance == DisturbanceKind::reopened)
                    before = scrollPositions(world.show(shown));
            };
            const auto moved = thumb ? frame.scrollTo(world.ui, *region, region->maximum)
                                     : frame.wheel(world.ui, clip.x + 1, clip.y + 1, -24);
            EXPECT_FALSE(world.duringRead) << "The request's capture reads the source";
            ASSERT_TRUE(bool(moved));
            EXPECT_FALSE(*moved.get()) << "Nothing moved";
            EXPECT_FALSE(world.ui.stopReason());
            EXPECT_EQ(world.page.offset, 0) << "The page behind stays put";
            if (disturbance == DisturbanceKind::replaced || disturbance == DisturbanceKind::reopened)
                EXPECT_EQ(scrollPositions(world.show(shown)), before) << "What took its place is not scrolled";
        }
    }
}
// What else the decision to scroll rested on is asked again after the capture.
void scrollRechecksItsDecisionAfterTheCapture() {
    enum class ScrollChangeKind { offsetMoved, offsetReachedTheEnd, dialogOpened };
    for (const auto change : {ScrollChangeKind::offsetMoved, ScrollChangeKind::offsetReachedTheEnd, ScrollChangeKind::dialogOpened}) {
        SCOPED_TRACE(testing::Message() << "change " << static_cast<int>(change));
        ScrollWorld world;
        const auto initial = test::requireValue(world.ui.addButton({.id = "initial", .label = u"Initial"}));
        const auto fallback = test::requireValue(world.ui.addButton({.id = "fallback", .label = u"Fallback"}));
        const auto dialog = test::requireValue(world.ui.addDialog("dialog", {initial}, initial, fallback, [](bool) {}));
        const auto frame = world.show(world.filler);
        const auto region = std::find_if(frame.regions.begin(), frame.regions.end(),
                                         [&](const auto& r) { return r.state == &world.page; });
        ASSERT_TRUE(region != frame.regions.end() && region->maximum > 50);
        const int maximum = region->maximum;
        world.duringRead = [&] {
            if (change == ScrollChangeKind::offsetMoved) world.page.offset = 20;
            else if (change == ScrollChangeKind::offsetReachedTheEnd) world.page.offset = maximum;
            else check(bool(dialog.open()), "A source read opens the dialog");
        };
        const auto moved = frame.wheel(world.ui, region->clip.x + 1, region->clip.y + 1, -24);
        EXPECT_FALSE(world.duringRead);
        ASSERT_TRUE(bool(moved));
        EXPECT_EQ(*moved.get(), change == ScrollChangeKind::offsetMoved);
        EXPECT_EQ(world.page.offset, change == ScrollChangeKind::offsetMoved ? 44 : change == ScrollChangeKind::offsetReachedTheEnd ? maximum : 0);
    }
    // A drag past a text field's edge scrolls one line from where the read left the field.
    for (const bool below : {true, false}) {
        SCOPED_TRACE(below ? "drag below the field" : "drag above the field");
        ScrollWorld world;
        const auto field = std::get<TextFieldHandle>(createScrolled(world.ui, ScrolledKind::textField));
        check(bool(field.setScrollLine(below ? 0 : 4)), "Start at one end");
        const auto frame = world.show(field);
        const auto view = frame.find(field)->view;
        world.duringRead = [&] { check(bool(field.setScrollLine(2)), "A source read scrolls the field"); };
        const auto moved = frame.selectTo(world.ui, field, view.text.x, below ? view.text.y + view.text.h + 5 : view.text.y - 5);
        EXPECT_FALSE(world.duringRead);
        ASSERT_TRUE(bool(moved));
        EXPECT_TRUE(*moved.get());
        EXPECT_EQ(test::requireValue(field.scrollLine()), below ? 3u : 1u);
        // Lines start at 0, 4, 8, 14, 19 and 24, and two are visible.
        EXPECT_EQ(detail::access(world.ui).editSnapshot("scrolling")->selection.caret, below ? 19u : 4u);
    }
}
}
namespace {
// Typed and composed text is meant for the field that had the input when the host delivered it: a read during the capture
// that takes that input away must not leave the text in another field.
void hostTextStaysOutOfTheFieldAReadGaveTheInputTo() {
    enum class DeliveryKind { commit, preeditStart, preeditUpdate, typed };
    enum class InputChangeKind { removed, replaced, focusMoved };
    for (const auto delivery : {DeliveryKind::commit, DeliveryKind::preeditStart, DeliveryKind::preeditUpdate, DeliveryKind::typed}) {
        for (const auto change : {InputChangeKind::removed, InputChangeKind::replaced, InputChangeKind::focusMoved}) {
            SCOPED_TRACE(testing::Message() << "delivery " << static_cast<int>(delivery) << ", change " << static_cast<int>(change));
            ScrollWorld world;
            auto& host = detail::access(world.ui);
            std::vector<std::u16string> written;
            const auto add = [&](const char* id) {
                auto field = test::requireValue(world.ui.addTextField({.id = id}));
                check(bool(field.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})) &&
                      bool(field.connectImmediate([&](const auto& value) { written.push_back(value.value); return Result{}; })),
                      "The field takes writes");
                return field;
            };
            const auto first = add("first"), second = add("second");
            check(bool(first.focus()), "The first field has the input");
            const bool composing = delivery == DeliveryKind::commit || delivery == DeliveryKind::preeditUpdate;
            if (composing) check(bool(host.compositionUpdate(u"x", 1)), "Compose");
            std::optional<TextFieldHandle> taker;
            std::size_t writtenByTheRead = 0;
            world.duringRead = [&] {
                if (change != InputChangeKind::focusMoved) check(bool(first.remove()), "A source read removes the field");
                taker = change == InputChangeKind::replaced ? add("first") : second;
                check(bool(taker->focus()), "A source read moves the input");
                writtenByTheRead = written.size();  // leaving a field commits its preedit
            };
            const auto result = delivery == DeliveryKind::commit ? host.compositionCommit(u"late")
                              : delivery == DeliveryKind::typed ? host.textInput(u"late")
                                                            : host.compositionUpdate(u"late", 4);
            EXPECT_FALSE(world.duringRead) << "The delivery's capture reads the source";
            EXPECT_EQ(result.status, change == InputChangeKind::focusMoved ? Status::busy : Status::notFound);
            EXPECT_EQ(written.size(), writtenByTheRead) << "The delivery writes nothing";
            ASSERT_TRUE(taker);
            const auto edit = host.editSnapshot(change == InputChangeKind::replaced ? "first" : "second");
            ASSERT_TRUE(edit);
            EXPECT_TRUE(edit->text.empty());
            EXPECT_FALSE(edit->composing);
            EXPECT_FALSE(world.ui.stopReason());
        }
    }
}
// Typed text goes to the context menu when one is open at delivery, so a read that closes or opens the menu gets neither
// a typed field nor a run command.
void typedTextFollowsTheMenuItWasDeliveredTo() {
    for (const bool openAtDelivery : {true, false}) {
        SCOPED_TRACE(testing::Message() << "menu open at delivery " << openAtDelivery);
        ScrollWorld world;
        auto& host = detail::access(world.ui);
        int writes = 0, commands = 0;
        const auto field = test::requireValue(world.ui.addTextField({.id = "field"}));
        check(bool(field.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})) &&
              bool(field.connectImmediate([&](const auto&) { ++writes; return Result{}; })), "The field takes writes");
        const auto button = test::requireValue(world.ui.addButton({.id = "button", .label = u"Menu target"}));
        check(bool(world.ui.addContextMenu(button, {{.id = "app.run", .label = u"Run", .accessKey = u'r',
                                                     .action = [&](const auto&) { ++commands; return Result{}; }}},
                                           MenuMode::replace)), "Attach the menu");
        check(bool(field.focus()), "The field has the input");
        const auto open = [&] { check(bool(world.ui.openContextMenu(button, MenuPosition{0, 0})), "The menu opens"); };
        if (openAtDelivery) open();
        world.duringRead = [&] {
            if (openAtDelivery) check(bool(world.ui.closeContextMenu()), "A source read closes the menu");
            else open();
        };
        EXPECT_EQ(host.textInput(u"r").status, Status::notFound);
        EXPECT_FALSE(world.duringRead);
        EXPECT_EQ(writes, 0);
        EXPECT_EQ(commands, 0);
    }
}
// A key is meant for what had the keyboard when it was delivered, as typed text is.
struct KeyWorld : ScrollWorld {
    detail::UiState& host = detail::access(ui);
    int writes = 0, pressed = 0, other = 0;
    std::optional<TextFieldHandle> field;
    ButtonHandle press = button("press", pressed), second = button("second", other);
    DropdownHandle dropdown = test::requireValue(ui.addDropdown({.id = "dropdown", .label = u"Dropdown"}, choices));
    DialogHandle dialog;
    KeyWorld() {
        field = addField();
        check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{{"a"}}; }, test::ignoreNotifications})) &&
              bool(dropdown.connectConfirmed([](const auto&) { return Result{}; })), "The dropdown is connected");
        const auto accept = test::requireValue(ui.addButton({.id = "accept", .label = u"Accept"}));
        check(bool(accept.bind([this] { ++other; return Result{}; })), "Bind the dialog's button");
        dialog = test::requireValue(ui.addDialog("dialog", {accept}, accept, press, [](bool) {}));
        check(bool(ui.addShortcut({Key::other, u'S', true}, second)) &&
              bool(ui.addContextMenu(press, {{.id = "app.run", .label = u"Run", .action = [this](const auto&) { ++other; return Result{}; }}},
                                     MenuMode::replace)), "Attach the shortcut and the menu");
    }
    ButtonHandle button(const char* id, int& count) {
        auto made = test::requireValue(ui.addButton({.id = id, .label = u"Button"}));
        check(bool(made.bind([&count] { ++count; return Result{}; })), "Bind the button");
        return made;
    }
    TextFieldHandle addField() {
        auto made = test::requireValue(ui.addTextField({.id = "field"}));
        check(bool(made.connectSource({[] { return std::u16string(u"ab"); }, test::ignoreNotifications})) &&
              bool(made.connectImmediate([this](const auto&) { ++writes; return Result{}; })), "The field takes writes");
        return made;
    }
    void openMenu() { check(bool(ui.openContextMenu(press, MenuPosition{0, 0})), "The menu opens"); }
};
void keyGoesNowhereWhenAReadTakesItsTarget() {
    struct Case {
        const char* name;
        KeyPress key;
        Status status;
        std::function<void(KeyWorld&)> before, read, expect;
    };
    const auto caretAtStart = [](KeyWorld& w) {
        check(bool(w.field->focus()) && bool(w.host.keyDown({Key::home})), "The field has the keyboard");
    };
    const auto onPress = [](KeyWorld& w) { check(bool(w.press.focus()), "The button has the keyboard"); };
    const auto toSecond = [](KeyWorld& w) { check(bool(w.second.focus()), "A source read moves the focus"); };
    const auto toField = [](KeyWorld& w) { check(bool(w.field->focus()), "A source read focuses the field"); };
    const auto untouched = [](KeyWorld& w) { EXPECT_EQ(w.writes + w.pressed + w.other, 0); };
    const Case cases[] = {
        {"delete, focus moved", {Key::del}, Status::busy, caretAtStart, toSecond, untouched},
        {"backspace, field removed", {Key::backspace}, Status::notFound, caretAtStart,
         [](KeyWorld& w) { check(bool(w.field->remove()), "A source read removes the field"); }, untouched},
        {"delete, field replaced", {Key::del}, Status::notFound, caretAtStart,
         [](KeyWorld& w) {
             check(bool(w.field->remove()), "A source read removes the field");
             w.field = w.addField();
             check(bool(w.field->focus()), "and focuses its replacement");
         }, untouched},
        {"enter, focus moved", {Key::enter}, Status::busy, onPress, toSecond, untouched},
        {"space, focus moved", {Key::space}, Status::busy, onPress, toSecond,
         [](KeyWorld& w) { EXPECT_TRUE(bool(w.host.keyUp(Key::space))); EXPECT_EQ(w.pressed + w.other, 0); }},
        {"shortcut, focus moved", {Key::other, false, true, false, u'S'}, Status::busy, onPress, toField, untouched},
        {"tab, focus taken", {Key::tab}, Status::busy, [](KeyWorld&) {}, toField,
         [](KeyWorld& w) { EXPECT_EQ(w.host.focused(), "field"); }},
        {"enter, dialog opened", {Key::enter}, Status::busy, onPress,
         [](KeyWorld& w) { check(bool(w.dialog.open()), "A source read opens the dialog"); }, untouched},
        {"escape, menu opened", {Key::escape}, Status::notFound, onPress, [](KeyWorld& w) { w.openMenu(); },
         [](KeyWorld& w) { EXPECT_TRUE(w.host.menuView()); }},
        {"enter, menu closed", {Key::enter}, Status::notFound, [](KeyWorld& w) { check(bool(w.press.focus()), "Focus"); w.openMenu(); },
         [](KeyWorld& w) { check(bool(w.ui.closeContextMenu()), "A source read closes the menu"); }, untouched},
        {"enter, popup closed", {Key::enter}, Status::notFound,
         [](KeyWorld& w) { check(bool(w.dropdown.focus()) && bool(w.dropdown.open()), "The dropdown is open"); },
         [](KeyWorld& w) { w.host.closePopup(); }, [](KeyWorld& w) { EXPECT_FALSE(w.host.popupOpen("dropdown")); }},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.name);
        KeyWorld world;
        c.before(world);
        world.duringRead = [&] { c.read(world); };
        EXPECT_EQ(world.host.keyDown(c.key).status, c.status);
        EXPECT_FALSE(world.duringRead) << "The key's capture reads the source";
        c.expect(world);
        EXPECT_FALSE(world.ui.stopReason());
    }
}
// Keys that need no focused component keep working when the reads of the capture leave their target alone.
void keysWithoutAFocusedComponentStillActAfterTheCapture() {
    KeyWorld world;
    const auto press = [&](KeyPress key) {
        world.duringRead = [] {};
        EXPECT_TRUE(bool(world.host.keyDown(key)));
        EXPECT_FALSE(world.duringRead) << "The key's capture reads the source";
    };
    press({Key::other, false, true, false, u'S'});
    EXPECT_EQ(world.other, 1) << "A shortcut";
    press({Key::tab});
    EXPECT_FALSE(world.host.focused().empty()) << "Tab";
    check(bool(world.press.focus()), "Focus the menu's target");
    press({Key::menu});
    EXPECT_TRUE(world.host.menuView()) << "The menu key";
    press({Key::escape});
    EXPECT_FALSE(world.host.menuView()) << "A key of the open menu";
    check(bool(world.dialog.open()), "Open the dialog");
    press({Key::escape});
    EXPECT_FALSE(test::requireValue(world.dialog.isOpen())) << "Escape for a dialog";
}
// Releasing Space invokes only the button it armed, whatever the reads of the release's capture do.
void spaceReleaseStaysWithTheButtonItArmed() {
    for (const bool removed : {false, true}) {
        SCOPED_TRACE(removed ? "button removed" : "focus moved");
        KeyWorld world;
        // The second button is nothing the dialog refers to, so it can be removed.
        check(bool(world.second.focus()) && bool(world.host.keyDown({Key::space})), "Space arms the button");
        world.duringRead = [&] {
            check(bool(removed ? world.second.remove() : world.press.focus()), "A source read takes the armed button");
        };
        EXPECT_TRUE(bool(world.host.keyUp(Key::space)));
        EXPECT_FALSE(world.duringRead) << "The release's capture reads the source";
        EXPECT_EQ(world.pressed + world.other, 0);
    }
}
// A dialog closed and opened again during the capture starts at its top: the wheel was meant for the earlier opening.
void wheelLeavesADialogReopenedByItsCapture() {
    ScrollWorld world;
    std::vector<ComponentHandle> members;
    std::vector<layout::Node> rows;
    for (int i = 0; i < 12; ++i) {
        const auto row = test::requireValue(world.ui.addButton({.id = "row" + std::to_string(i), .label = u"Row"}));
        members.push_back(row);
        rows.push_back(layout::component(row));
    }
    const auto first = std::get<ButtonHandle>(members.front());
    const auto fallback = test::requireValue(world.ui.addButton({.id = "fallback", .label = u"Fallback"}));
    const auto dialog = test::requireValue(world.ui.addDialog("dialog", members, first, fallback, [](bool) {}));
    const auto root = layout::modal(layout::component(world.filler), layout::column(std::move(rows)), dialog);
    const auto show = [&] { return arrange(root, world.ui, webAppearance(), world.measure, 300, 200, 1, world.page); };
    check(bool(dialog.open()), "Open the dialog");
    const auto frame = show();
    ASSERT_FALSE(frame.regions.empty());
    ASSERT_TRUE(frame.regions.front().modalContent && frame.regions.front().maximum > 0);
    world.duringRead = [&] { check(bool(dialog.settle(false)) && bool(dialog.open()), "A source read reopens the dialog"); };
    const auto moved = frame.wheel(world.ui, frame.modalPanel.x + 1, frame.modalPanel.y + 1, -24);
    EXPECT_FALSE(world.duringRead) << "The wheel's capture reads the source";
    ASSERT_TRUE(bool(moved));
    EXPECT_FALSE(*moved.get());
    EXPECT_EQ(show().regions.front().state->offset, 0);
}
// The pointer can leave while the capture for a hover refresh reads the sources: the position it was at is gone.
void hoverRefreshForgetsAPointerThatLeftDuringItsCapture() {
    ScrollWorld world;
    auto& host = detail::access(world.ui);
    std::uint64_t now = 0;
    host.tooltipClock([&] { return now; });
    host.windowActive(true);
    const auto button = test::requireValue(world.ui.addButton({.id = "button", .label = u"Hovered"}));
    const auto tip = test::requireValue(world.ui.addTooltip("tip", button, u"Tip", 100));
    const auto frame = world.show(button);
    const auto* placement = detail::findPlacement(frame, "button");
    ASSERT_TRUE(placement);
    host.pointerOver(frame, placement->bounds.x + 1, placement->bounds.y + 1, false);
    world.duringRead = [&] { host.pointerLeft(); };
    host.hoverRefresh(frame);
    EXPECT_FALSE(world.duringRead);
    now = 1000;
    host.refreshTooltips();
    EXPECT_FALSE(test::requireValue(tip.visible()));
    host.tooltipClock({});
}
TEST(removals, sliderRemovalDistinguishesValidationFromTheSubscribedRead) { sliderRemovalDistinguishesValidationFromTheSubscribedRead(); }
TEST(removals, allEightKindsCanBeRemoved) { allEightKindsCanBeRemoved(); }
TEST(removals, everyBuiltInTypeReleasesWhatItHoldsOnce) { everyBuiltInTypeReleasesWhatItHoldsOnce(); }
TEST(removals, drawingAreaCallbacksAreReleasedWithTheComponent) { drawingAreaCallbacksAreReleasedWithTheComponent(); }
TEST(removals, sourceReadRequestingRemovalLeavesTheFieldAlone) { sourceReadRequestingRemovalLeavesTheFieldAlone(); }
TEST(removals, listSubscribeRequestingRemovalSkipsTheRead) { listSubscribeRequestingRemovalSkipsTheRead(); }
TEST(removals, choiceCallbacksStopTheRemainingMutation) { choiceCallbacksStopTheRemainingMutation(); }
TEST(removals, creationDuringTheCaptureCannotTakeTheIdInProgress) { creationDuringTheCaptureCannotTakeTheIdInProgress(); }
TEST(removals, dialogMemberRemovedDuringTheCaptureFailsTheCreation) { dialogMemberRemovedDuringTheCaptureFailsTheCreation(); }
TEST(removals, tooltipSourceRemovedDuringTheCaptureFailsTheCreation) { tooltipSourceRemovedDuringTheCaptureFailsTheCreation(); }
TEST(removals, addingPageMemberRechecksTheOriginal) { addingPageMemberRechecksTheOriginal(); }
TEST(removals, pageMemberRemovedDuringTheCaptureFailsTheCreation) { pageMemberRemovedDuringTheCaptureFailsTheCreation(); }
TEST(removals, pagedStateEndsWithItsUiAndForgetsRemovedMembers) { pagedStateEndsWithItsUiAndForgetsRemovedMembers(); }
TEST(removals, pageErrorMarkFollowsTheMembersItHolds) { pageErrorMarkFollowsTheMembersItHolds(); }
TEST(removals, confirmationLosesRemovedDraftsAndDissolves) { confirmationLosesRemovedDraftsAndDissolves(); }
TEST(removals, confirmationButtonRemovalFinishesSubmission) { confirmationButtonRemovalFinishesSubmission(); }
TEST(removals, confirmationDissolutionPreservesSurvivingFields) { confirmationDissolutionPreservesSurvivingFields(); }
TEST(removals, confirmationGroupsAreIndependentAcrossEnvironments) { confirmationGroupsAreIndependentAcrossEnvironments(); }
TEST(removals, recreatedConfirmationButtonHasIndependentSubmission) { recreatedConfirmationButtonHasIndependentSubmission(); }
TEST(removals, removalDiscardsCompositionAndSkipsBlur) { removalDiscardsCompositionAndSkipsBlur(); }
TEST(removals, nameLabelsFallBackAndOrphansReassociate) { nameLabelsFallBackAndOrphansReassociate(); }
TEST(removals, dialogReferencesCannotBeRemoved) { dialogReferencesCannotBeRemoved(); }
TEST(removals, retainedFramesRejectRemovedScrollRegions) { retainedFramesRejectRemovedScrollRegions(); }
TEST(removals, registeredTypeStateEndsWithItsComponent) { registeredTypeStateEndsWithItsComponent(); }
TEST(removals, staleComponentContextCannotRetarget) { staleComponentContextCannotRetarget(); }
TEST(removals, destroyingTheUiEndsRegisteredTypeSubscriptions) { destroyingTheUiEndsRegisteredTypeSubscriptions(); }
TEST(removals, failedUnsubscribeAtRemovalStopsTheUi) { failedUnsubscribeAtRemovalStopsTheUi(); }
TEST(removals, pendingTargetRefusesOwnerWrites) { pendingTargetRefusesOwnerWrites(); }
TEST(removals, writeBackRemovingItsFieldKeepsItsResult) { writeBackRemovingItsFieldKeepsItsResult(); }
TEST(removals, confirmationRemovingAMemberKeepsItsResult) { confirmationRemovingAMemberKeepsItsResult(); }
TEST(removals, confirmedCheckboxRefusalAfterRemoval) { confirmedCheckboxRefusalAfterRemoval(); }
TEST(removals, mixedConfirmationKeepsOriginalBatch) { mixedConfirmationKeepsOriginalBatch(); }
TEST(removals, listReadRemovingTheListStopsItsWrites) { listReadRemovingTheListStopsItsWrites(); }
TEST(removals, listSelectionRechecksAdmissionAfterReading) { listSelectionRechecksAdmissionAfterReading(); }
TEST(removals, completedListSelectionDoesNotRepaintPendingList) { completedListSelectionDoesNotRepaintPendingList(); }
TEST(removals, listWriteRemovingTheList) { listWriteRemovingTheList(); }
TEST(removals, clipboardRemovingTheFieldStopsTheEdit) { clipboardRemovingTheFieldStopsTheEdit(); }
TEST(removals, menuRowWriteRemovesItsList) { menuRowWriteRemovesItsList(); }
TEST(removals, menuOpeningWhoseTargetIsRemovedAnswersNotFound) { menuOpeningWhoseTargetIsRemovedAnswersNotFound(); }
TEST(removals, focusTargetRemovedByTheCompositionWriteBack) { focusTargetRemovedByTheCompositionWriteBack(); }
TEST(removals, blurRemovingTheTargetStopsWhatFollows) { blurRemovingTheTargetStopsWhatFollows(); }
TEST(removals, blurDisablingTheDropdownPreventsOpening) { blurDisablingTheDropdownPreventsOpening(); }
TEST(removals, popupChoiceCompletesWhenItsWriterRemovesTheDropdown) { popupChoiceCompletesWhenItsWriterRemovesTheDropdown(); }
TEST(removals, relayoutRemovingTheFieldStopsTheCaret) { relayoutRemovingTheFieldStopsTheCaret(); }
TEST(removals, dispatchWhileArrangingKeepsThePendingRecord) { dispatchWhileArrangingKeepsThePendingRecord(); }
TEST(removals, dispatchInANestedOperationKeepsThePendingRecord) { dispatchInANestedOperationKeepsThePendingRecord(); }
TEST(removals, dispatchDuringACommitLeavesTheRestToIt) { dispatchDuringACommitLeavesTheRestToIt(); }
TEST(removals, sourceRemovingDuringAnEventCapture) { sourceRemovingDuringAnEventCapture(); }
TEST(removals, sourceRemovingDuringAPublicRead) { sourceRemovingDuringAPublicRead(); }
TEST(removals, semanticDescriptionKeepsLiveLabels) { semanticDescriptionKeepsLiveLabels(); }
TEST(removals, retiredDescriptionSkipsLaterReaders) { retiredDescriptionSkipsLaterReaders(); }
TEST(removals, semanticDeliveryKeepsHistoricalInstances) { semanticDeliveryKeepsHistoricalInstances(); }
TEST(removals, semanticCaptureKeepsUnvisitedIdentity) { semanticCaptureKeepsUnvisitedIdentity(); }
TEST(removals, semanticHoverRechecksModalAdmission) { semanticHoverRechecksModalAdmission(); }
TEST(removals, removalAfterANodeWasCapturedIsAnnounced) { removalAfterANodeWasCapturedIsAnnounced(); }
TEST(removals, focusTargetDisabledByTheCompositionWriteBack) { focusTargetDisabledByTheCompositionWriteBack(); }
TEST(removals, scrollLeavesAStateOwnedRegionRetiredByItsCapture) {
    expectScrollLeavesADisturbedSubjectAlone(ScrolledKind::ownedRegion, {DisturbanceKind::removed, DisturbanceKind::replaced});
}
TEST(removals, scrollLeavesATextFieldRetiredByItsCapture) {
    expectScrollLeavesADisturbedSubjectAlone(ScrolledKind::textField, {DisturbanceKind::removed, DisturbanceKind::replaced});
}
TEST(removals, scrollLeavesADropdownPopupRetiredByItsCapture) {
    expectScrollLeavesADisturbedSubjectAlone(ScrolledKind::dropdownPopup,
        {DisturbanceKind::removed, DisturbanceKind::replaced, DisturbanceKind::closed, DisturbanceKind::reopened});
}
TEST(removals, wheelLeavesAContextMenuClosedByItsCapture) {
    expectScrollLeavesADisturbedSubjectAlone(ScrolledKind::contextMenu,
        {DisturbanceKind::removed, DisturbanceKind::replaced, DisturbanceKind::closed, DisturbanceKind::reopened});
}
TEST(removals, scrollRechecksItsDecisionAfterTheCapture) { scrollRechecksItsDecisionAfterTheCapture(); }
TEST(removals, hostTextStaysOutOfTheFieldAReadGaveTheInputTo) { hostTextStaysOutOfTheFieldAReadGaveTheInputTo(); }
TEST(removals, typedTextFollowsTheMenuItWasDeliveredTo) { typedTextFollowsTheMenuItWasDeliveredTo(); }
TEST(removals, keyGoesNowhereWhenAReadTakesItsTarget) { keyGoesNowhereWhenAReadTakesItsTarget(); }
TEST(removals, keysWithoutAFocusedComponentStillActAfterTheCapture) { keysWithoutAFocusedComponentStillActAfterTheCapture(); }
TEST(removals, spaceReleaseStaysWithTheButtonItArmed) { spaceReleaseStaysWithTheButtonItArmed(); }
TEST(removals, wheelLeavesADialogReopenedByItsCapture) { wheelLeavesADialogReopenedByItsCapture(); }
TEST(removals, hoverRefreshForgetsAPointerThatLeftDuringItsCapture) { hoverRefreshForgetsAPointerThatLeftDuringItsCapture(); }
}
