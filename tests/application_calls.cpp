#include <gtest/gtest.h>
// The failure boundary around framework calls into application code (ADR 0022), for the field write-backs and the
// event callbacks: what the public handles answer after application code throws, and that every in-progress flag is
// lowered again.
#include "check.hpp"
#include "components/checkbox_state.hpp"
#include "components/list_state.hpp"
#include "components/pages.hpp"
#include "components/text_field_state.hpp"
#include "core_internal.hpp"
#include <array>
#include <memory>
#include <stdexcept>
#include <string>

// A stopped UI refuses every public operation, so the in-progress flags are only observable from inside.
namespace isoduo::detail {
struct ApplicationCallProbe {
    template <class Handle, class Read>
    static auto readField(Ui& ui, const char* id, Read read) {
        const auto context = readOf(access(ui), {id});
        if (!context) throw std::logic_error("Component has no record");
        std::optional<std::invoke_result_t<Read, const ConnectionOf<Handle>&>> value;
        const auto result = context->inspectInstance("Check field state", [&](const ComponentRead::Instance& instance, bool) -> Result {
            value.emplace(read(detail::fieldAt<Handle>(instance)));
            return {};
        });
        if (!result) throw std::logic_error("Component has no field state");
        return *value;
    }
    template <class Handle>
    static bool submitting(Ui& ui, const char* id) {
        return readField<Handle>(ui, id, [](const auto& field) { return field.submitting; });
    }
    static bool textSubmitting(Ui& ui, const char* id) { return submitting<TextFieldHandle>(ui, id); }
    static bool checkboxSubmitting(Ui& ui, const char* id) { return submitting<CheckboxHandle>(ui, id); }
    static bool listSubmitting(Ui& ui, const char* id) { return submitting<ListHandle>(ui, id); }
    static bool invoking(Ui& ui) { return access(ui).invoking_; }
    static std::string executing(Ui& ui) { return access(ui).executing_; }
    static bool dialogTransitioning(Ui& ui) { return access(ui).dialogTransitioning_; }
    static bool switching(Ui& ui, const char* id) {
        const auto context = readOf(access(ui), {id});
        if (!context) throw std::logic_error("Component has no record");
        std::optional<bool> switching;
        const auto result = context->inspectInstance("Check page switch cleanup", [&](const ComponentRead::Instance& instance, bool) -> Result {
            if (const auto* pages = instance.state<PagesState>()) switching = !pages->switching.expired();
            return {};
        });
        if (!result || !switching) throw std::logic_error("Component has no page state");
        return *switching;
    }
    static std::size_t listSize(Ui& ui, const char* id) {
        return readField<ListHandle>(ui, id, [](const auto& field) { return field.policy.items.size(); });
    }
    static bool notifyingFocus(Ui& ui) { return access(ui).notifyingFocus_; }
    static bool semanticDispatching(Ui& ui) { return access(ui).semanticDispatching_; }
    static std::size_t pendingFocus(Ui& ui) { return access(ui).pendingFocus_.size(); }
    static void bindFramework(Ui& ui, const char* id, std::function<Result()> action) {
        access(ui).bind(id, std::move(action), StopReasonKind::internalError);
    }
    template <class OnThrow, class Flags, class Call>
    static auto call(Ui& ui, OnThrow onThrow, const Flags& flags, Call&& body) {
        return access(ui).callApplication(onThrow, flags, std::forward<Call>(body));
    }
};
}  // namespace isoduo::detail

namespace {
using namespace isoduo;
using test::check;
using Probe = detail::ApplicationCallProbe;

[[noreturn]] void failWrite() { throw std::runtime_error("write failed"); }

void checkStopped(Ui& ui, const char* where) {
    const auto& stop = ui.stopReason();
    check(stop && stop->kind == StopReasonKind::applicationException, "The application exception stops the UI environment");
    check(stop->where == where && stop->message == "write failed", "The stop names the call site and its message");
}

void containedCall() {
    auto ui = test::createUi();
    bool first = false, second = false, during = false;
    const auto answer = Probe::call(*ui, detail::Contain{}, std::array{&first, static_cast<bool*>(nullptr), &second},
                                    [&]() -> int { during = first && second; failWrite(); });
    check(!answer && during, "A contained exception gives no answer; the flags are raised during the call");
    check(!first && !second, "The flags are lowered after the exception");
    check(!ui->stopReason() && ui->addButton({.id = "next"}).get(), "The UI environment keeps running");
}

void stoppingCall() {
    auto ui = test::createUi();
    bool flag = false;
    const auto answer = Probe::call(*ui, detail::Stop{"site"}, std::array{&flag}, [&]() -> int { failWrite(); });
    check(!answer && !flag, "A stopping exception gives no answer and lowers the flag");
    checkStopped(*ui, "site");
}

void answeredCall() {
    auto ui = test::createUi();
    bool flag = false;
    const auto answer = Probe::call(*ui, detail::Stop{"site"}, std::array{&flag}, [&] { return flag ? 7 : 0; });
    check(answer && *answer == 7 && !flag, "The call's own answer comes back and the flag is lowered");
    check(!ui->stopReason(), "A normal return keeps the UI running");
}

void voidCall() {
    auto ui = test::createUi();
    bool flag = false, during = false;
    const auto answered = Probe::call(*ui, detail::Stop{"site"}, std::array{&flag}, [&] { during = flag; });
    check(answered && during && !flag, "A call without a result still answers, with the flag raised only during it");
    const auto thrown = Probe::call(*ui, detail::Stop{"site"}, std::array{&flag}, [&] { failWrite(); });
    check(!thrown && !flag, "A call without a result gives no answer when it throws");
    checkStopped(*ui, "site");
}

void stopReasonOfCall() {
    auto ui = test::createUi();
    const auto answer = Probe::call(*ui, detail::Stop{"site", StopReasonKind::internalError}, std::array<bool*, 0>{},
                                    [&]() -> int { failWrite(); });
    const auto& stop = ui->stopReason();
    check(!answer && stop && stop->kind == StopReasonKind::internalError, "The call site chooses the stop reason");
}

void rethrownCall() {
    auto ui = test::createUi();
    bool flag = false, reached = false;
    try {
        Probe::call(*ui, detail::StopAndRethrow{"site"}, std::array{&flag}, [&]() -> int { failWrite(); });
    } catch (const std::runtime_error& error) {
        reached = std::string(error.what()) == "write failed";
    }
    check(reached && !flag, "The application's own exception reaches the caller and the flag is lowered");
    checkStopped(*ui, "site");
    const auto answer = Probe::call(*ui, detail::StopAndRethrow{"later"}, std::array{&flag}, [] { return 7; });
    check(answer && *answer == 7, "A normal return comes back");
}

void immediateWrite() {
    auto ui = test::createUi();
    auto box = test::requireValue(ui->addCheckbox({.id = "box"}));
    check(bool(box.connectSource({[] { return false; }, test::ignoreNotifications})), "Connect the source");
    check(bool(box.connectImmediate([](const Change<CheckboxHandle>&) -> Result { failWrite(); })), "Connect the write");
    const auto result = box.toggle();
    check(result.status == Status::failed && result.message == u"Modification failed", "The edit reports the failed write");
    checkStopped(*ui, "writeImmediately");
    check(!Probe::checkboxSubmitting(*ui, "box"), "The field is no longer submitting");
    check(box.toggle().status == Status::failed, "The stopped UI refuses later edits");
}

void textImmediateWrite() {
    auto ui = test::createUi();
    auto text = test::requireValue(ui->addTextField({.id = "text"}));
    check(bool(text.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})), "Connect the source");
    check(bool(text.connectImmediate([](const Change<TextFieldHandle>&) -> Result { failWrite(); })), "Connect the write");
    const auto result = text.setValue(u"typed");
    check(result.status == Status::failed && result.message == u"Modification failed", "The edit reports the failed write");
    checkStopped(*ui, "submitField: write");
    check(!Probe::textSubmitting(*ui, "text") && !Probe::invoking(*ui), "No write remains in progress");
}

void textConfirmedWrite(bool rich) {
    auto ui = test::createUi();
    auto text = test::requireValue(ui->addTextField({.id = "text", .multiline = rich, .rich = rich}));
    if (rich)
        check(bool(text.connectRichSource({[] { return RichText{}; }, test::ignoreNotifications})), "Connect the rich source");
    else
        check(bool(text.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})), "Connect the source");
    bool duringWrite = false;
    auto write = [&](const auto&) -> Result {
        duringWrite = Probe::textSubmitting(*ui, "text") && Probe::invoking(*ui);
        failWrite();
    };
    check(bool(rich ? text.connectRichConfirmed(write) : text.connectConfirmed(write)), "Connect the write");
    check(bool(text.setValue(u"draft")), "Edit the draft");
    const auto result = text.confirm();
    check(result.status == Status::failed && result.message == u"Modification failed", "Confirm reports the failed write");
    check(duringWrite, "The write runs marked as in progress");
    checkStopped(*ui, "submitField: write");
    check(!Probe::textSubmitting(*ui, "text") && !Probe::invoking(*ui), "No write remains in progress");
}

void fieldConfirmedWrite() {
    auto ui = test::createUi();
    auto box = test::requireValue(ui->addCheckbox({.id = "box"}));
    check(bool(box.connectSource({[] { return false; }, test::ignoreNotifications})), "Connect the source");
    bool duringWrite = false;
    check(bool(box.connectConfirmed([&](const Change<CheckboxHandle>&) -> Result {
        duringWrite = Probe::checkboxSubmitting(*ui, "box") && Probe::invoking(*ui);
        failWrite();
    })), "Connect the write");
    check(bool(box.toggle()), "Edit the draft");
    const auto result = box.confirm();
    check(result.status == Status::failed && result.message == u"Modification failed", "Confirm reports the failed write");
    check(duringWrite, "The write runs marked as in progress");
    checkStopped(*ui, "confirmField: write");
    check(!Probe::checkboxSubmitting(*ui, "box") && !Probe::invoking(*ui), "No write remains in progress");
}

void listSelection() {
    auto ui = test::createUi();
    auto list = test::requireValue(ui->addList({.id = "list"}, {{{"a"}, u"Alpha"}}));
    check(bool(list.connectSource({[] { return std::optional<OptionValue>(); }, test::ignoreNotifications})),
          "Connect the source");
    bool duringWrite = false;
    check(bool(list.connectImmediate([&](const Change<ListHandle>&) -> Result {
        duringWrite = Probe::listSubmitting(*ui, "list");
        failWrite();
    })), "Connect the write");
    const auto result = list.select({"a"});
    check(result.status == Status::failed && result.message == u"Modification failed", "Select reports the failed write");
    check(duringWrite, "The write runs marked as in progress");
    checkStopped(*ui, "ListHandle::select: write");
    check(!Probe::listSubmitting(*ui, "list"), "The list is no longer submitting");
}

void confirmationGroup() {
    auto ui = test::createUi();
    auto text = test::requireValue(ui->addTextField({.id = "text"}));
    auto box = test::requireValue(ui->addCheckbox({.id = "box"}));
    auto apply = test::requireValue(ui->addButton({.id = "apply"}));
    check(bool(text.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})), "Connect the text");
    check(bool(box.connectSource({[] { return false; }, test::ignoreNotifications})), "Connect the checkbox");
    bool duringWrite = false;
    check(bool(ui->connectConfirmation(apply, {text, box},
        [&](const std::vector<ConfirmFieldChange>&) -> ConfirmationResult {
            duringWrite = Probe::textSubmitting(*ui, "text") && Probe::checkboxSubmitting(*ui, "box");
            failWrite();
        })), "Connect the group");
    const auto result = apply.invoke();
    check(result.status == Status::failed && result.message.empty(), "The button reports the failed submit");
    check(duringWrite, "Every member is marked as in progress");
    checkStopped(*ui, "connectConfirmation: submit");
    check(!Probe::textSubmitting(*ui, "text") && !Probe::checkboxSubmitting(*ui, "box") && !Probe::invoking(*ui),
          "No member remains in progress");
}

void buttonAction() {
    auto ui = test::createUi();
    auto button = test::requireValue(ui->addButton({.id = "go"}));
    bool duringCall = false;
    check(bool(button.bind([&]() -> Result {
        duringCall = Probe::invoking(*ui) && Probe::executing(*ui) == "go";
        failWrite();
    })), "Bind the action");
    const auto result = button.invoke();
    check(result.status == Status::failed && result.message == u"Action failed and the UI stopped",
          "Invoke reports the failed action");
    check(duringCall, "The action runs marked as in progress");
    checkStopped(*ui, "invoke: action");
    check(!Probe::invoking(*ui) && Probe::executing(*ui).empty(), "No action remains in progress");
}

void replacingButtonAction(bool semantic) {
    auto ui = test::createUi();
    auto button = test::requireValue(ui->addButton({.id = "go"}));
    const auto invoke = [&] { return semantic ? ui->semantics().perform({"go"}, Verb::invoke) : button.invoke(); };
    auto lifetime = std::make_shared<int>(0);
    std::weak_ptr<int> running = lifetime;
    int replacementCalls = 0;
    bool retained = false;
    bool executing = false;
    Status nested = Status::ok;
    check(bool(button.bind([&, lifetime = std::move(lifetime), invocations = 0]() mutable {
        ++*lifetime;
        if (++invocations == 1) return Result{};
        auto* const observed = &retained;
        auto* const calls = &replacementCalls;
        const auto observer = running;
        executing = test::requireValue(button.executing());
        nested = invoke().status;
        const bool replaced = bool(button.bind([calls] {
            ++*calls;
            return Result{};
        }));
        if (auto live = observer.lock()) *observed = *live == 2;
        return replaced && button.enable(false) ? Result{Status::ok, u"completed"} : Result{Status::failed, {}};
    })), "Bind the original action");
    check(bool(invoke()), "The first invocation preserves the original action's state");
    const auto completed = invoke();
    check(completed.status == Status::ok && completed.message == u"completed",
          "The original action keeps its result after disabling its button");
    check(retained && running.expired(), "The original capture lives through replacement and until return");
    check(nested == Status::busy && executing && !test::requireValue(button.executing()),
          "Nested invocation rejects while the outer command is executing");
    check(invoke().status == Status::disabled && replacementCalls == 0,
          "The disabled button rejects invocation without running the replacement");
    check(bool(button.enable(true)) && bool(invoke()) && replacementCalls == 1,
          "Reenabling the button admits the replacement once");
}

void removingInvokedButton(bool semantic) {
    auto ui = test::createUi();
    auto button = test::requireValue(ui->addButton({.id = "go"}));
    const auto oldInstance = test::requireValue(ui->semantics().get({"go"})).instance;
    const auto invoke = [&] { return semantic ? ui->semantics().perform({"go"}, Verb::invoke) : button.invoke(); };
    int originalCalls = 0;
    Status nestedTyped = Status::ok;
    Status nestedSemantic = Status::ok;
    check(bool(button.bind([&] {
        ++originalCalls;
        if (auto removed = button.remove(); !removed) return removed;
        nestedTyped = button.invoke().status;
        nestedSemantic = ui->semantics().perform({"go"}, Verb::invoke).status;
        return Result{Status::ok, u"removed"};
    })), "Bind the self-removing action");
    const auto completed = invoke();
    check(completed.status == Status::ok && completed.message == u"removed" && originalCalls == 1,
          "The retired button's command keeps its completed result");
    check(nestedTyped == Status::notFound && nestedSemantic == Status::notFound,
          "Pending removal refuses nested invocation through either channel");
    check(!ui->stopReason() && ui->semantics().get({"go"}).status == Status::notFound,
          "Removal retires the node without stopping the UI");

    auto replacement = test::requireValue(ui->addButton({.id = "go"}));
    int replacementCalls = 0;
    check(bool(replacement.bind([&] { ++replacementCalls; return Result{}; })), "Bind the new instance");
    check(test::requireValue(ui->semantics().get({"go"})).instance != oldInstance,
          "The replacement receives a new semantic instance number");
    check(button.invoke().status == Status::notFound && replacementCalls == 0,
          "The original handle cannot run the new command");
    check(bool(ui->semantics().perform({"go"}, Verb::invoke)) && replacementCalls == 1,
          "A fresh semantic request runs the replacement once");
}

// An action the framework binds itself records its own stop reason.
void frameworkAction() {
    auto ui = test::createUi();
    auto button = test::requireValue(ui->addButton({.id = "go"}));
    Probe::bindFramework(*ui, "go", []() -> Result { failWrite(); });
    check(button.invoke().status == Status::failed, "Invoke reports the failed action");
    const auto& stop = ui->stopReason();
    check(stop && stop->kind == StopReasonKind::internalError && stop->where == "invoke: action",
          "The stop keeps the action's own reason");
    check(!Probe::invoking(*ui) && Probe::executing(*ui).empty(), "No action remains in progress");
}

void dialogResult() {
    auto ui = test::createUi();
    auto inside = test::requireValue(ui->addButton({.id = "inside"}));
    auto opener = test::requireValue(ui->addButton({.id = "opener"}));
    bool duringCall = false;
    auto dialog = test::requireValue(ui->addDialog("dialog", {inside}, inside, opener, [&](bool) {
        duringCall = Probe::dialogTransitioning(*ui);
        failWrite();
    }));
    check(bool(dialog.open(opener)), "Open the dialog");
    const auto result = dialog.settle(true);
    check(result.status == Status::failed && result.message == u"Dialog result failed", "Settle reports the failed callback");
    check(duringCall, "The result callback runs with the dialog in transition");
    checkStopped(*ui, "settleDialog: result callback");
    check(!Probe::dialogTransitioning(*ui), "No dialog remains in transition");
}

void pageChange() {
    auto ui = test::createUi();
    auto tabs = test::requireValue(ui->addTabs({.id = "tabs"}, {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}}));
    bool duringCall = false;
    check(bool(tabs.onPageChange([&](OptionValue, OptionValue) {
        duringCall = Probe::switching(*ui, "tabs");
        failWrite();
    })), "Observe page changes");
    const auto result = tabs.activate({"two"});
    check(result.status == Status::failed && result.message == u"Page change notification failed",
          "Activate reports the failed notification");
    check(duringCall, "The notification runs while the page change is in progress");
    checkStopped(*ui, "activateTab: notify");
    check(!Probe::switching(*ui, "tabs"), "No page change remains in progress");
}

void listItems() {
    auto ui = test::createUi();
    auto list = test::requireValue(ui->addList({.id = "list"}, {{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}}));
    check(bool(list.connectSource({[] { return std::optional<OptionValue>({"a"}); }, test::ignoreNotifications})),
          "Connect the source");
    bool duringWrite = false;
    check(bool(list.connectImmediate([&](const Change<ListHandle>&) -> Result {
        duringWrite = Probe::listSubmitting(*ui, "list");
        failWrite();
    })), "Connect the write");
    const auto result = list.setItems({{{"c"}, u"Gamma"}});
    check(result.status == Status::failed && result.message == u"Modification failed", "Set items reports the failed write");
    check(duringWrite, "The write runs marked as in progress");
    checkStopped(*ui, "ListHandle::setItems: write");
    check(!Probe::listSubmitting(*ui, "list"), "The list is no longer submitting");
    check(Probe::listSize(*ui, "list") == 2, "The failed write leaves the items as they were");
}

void focusNotification() {
    auto ui = test::createUi();
    auto text = test::requireValue(ui->addTextField({.id = "text"}));
    auto button = test::requireValue(ui->addButton({.id = "next"}));
    bool duringCall = false;
    check(bool(text.onBlur([&] {
        duringCall = Probe::notifyingFocus(*ui) && Probe::pendingFocus(*ui) == 1;
        failWrite();
    })), "Observe the blur");
    check(bool(text.focus()), "Focus the text field");
    const auto result = button.focus();
    check(result.status == Status::failed && result.message == u"Focus notification failed and the UI stopped",
          "Focus reports the failed notification");
    check(duringCall, "The notification runs while focus notifications are being delivered");
    checkStopped(*ui, "moveFocus: notify");
    check(!Probe::notifyingFocus(*ui) && Probe::pendingFocus(*ui) == 0, "No focus notification remains in progress");
}

void nestedChangeNotification() {
    auto ui = test::createUi();
    auto button = test::requireValue(ui->addButton({.id = "go"}));
    auto first = test::requireValue(ui->addCheckbox({.id = "first"}));
    auto second = test::requireValue(ui->addCheckbox({.id = "second"}));
    int actions = 0;
    int replacements = 0;
    int originalReturns = 0;
    Status duringOuter = Status::ok;
    check(bool(button.bind([&]() -> Result { ++actions; return {}; })), "Connect the action");
    bool model = false;
    check(bool(first.connectSource({[&] { return model; }, test::ignoreNotifications})), "Connect the outer source");
    check(bool(second.connectSource({[] { return false; }, test::ignoreNotifications})), "Connect the nested source");
    check(bool(first.connectImmediate([&](const auto& change) { model = change.value; return Result{}; })), "Connect the outer write");
    check(bool(ui->onChange([&] {
        check(bool(ui->onChange([&] { ++replacements; })), "Replace the notification");
        check(bool(second.useLatest()), "Deliver the nested notification");
        duringOuter = button.invoke().status;
        ++originalReturns;
    })), "Connect the notification");
    check(bool(first.toggle()), "Deliver the outer notification");
    check(duringOuter == Status::busy && actions == 0, "A nested notification leaves the outer action admission busy");
    check(bool(first.toggle()), "Deliver a later notification");
    check(originalReturns == 1 && replacements == 2, "The original returns and the replacement receives both later calls");
    check(bool(button.invoke()) && actions == 1, "The action is admitted after the outer notification returns");
}

void motionNotification() {
    auto ui = test::createUi();
    check(bool(ui->onMotionPreferenceChange([](MotionPreference) { failWrite(); })), "Observe the motion preference");
    const auto result = ui->simulateSystemMotion(MotionPreference::reduce);
    check(result.status == Status::failed && result.message == u"Motion preference notification failed",
          "The change reports the failed notification");
    checkStopped(*ui, "effectiveMotionChanged: notify");
}
void motionNotificationStopsAfterNestedFailure() {
    auto ui = test::createUi();
    auto peer = test::createUi();
    auto button = test::requireValue(ui->addButton({.id = "go"}));
    auto peerButton = test::requireValue(peer->addButton({.id = "go"}));
    int failures = 0;
    int peerActions = 0;
    check(bool(button.bind([&]() -> Result { ++failures; failWrite(); })), "Connect the failing action");
    check(bool(peerButton.bind([&]() -> Result { ++peerActions; return {}; })), "Connect the independent action");
    check(bool(ui->onMotionPreferenceChange([&](MotionPreference) {
        check(button.invoke().status == Status::failed, "The nested action stops the environment");
    })), "Observe motion");
    const auto result = ui->simulateSystemMotion(MotionPreference::reduce);
    check(result.status == Status::failed, "The outer motion operation observes the nested stop");
    checkStopped(*ui, "invoke: action");
    check(button.invoke().status == Status::failed && failures == 1, "The stopped environment refuses another action");
    check(bool(peerButton.invoke()) && peerActions == 1 && !peer->stopReason(), "The independent environment still runs");
}

void semanticSubscriber() {
    auto ui = test::createUi();
    int calls = 0;
    bool duringCall = false;
    auto first = ui->semantics().subscribe([&](const SemanticEvent&) {
        ++calls;
        duringCall = Probe::semanticDispatching(*ui);
        failWrite();
    });
    auto second = ui->semantics().subscribe([&](const SemanticEvent&) { ++calls; });
    check(first && second && ui->addButton({.id = "go"}).get(), "Subscribe and change the tree");
    ui->semantics().dispatchEvents();
    check(calls == 1 && duringCall, "The failing subscriber ends the delivery");
    checkStopped(*ui, "SemanticTree::dispatchEvents: subscriber");
    check(!Probe::semanticDispatching(*ui), "No delivery remains in progress");
}
}

namespace {
TEST(application_calls, containedCall) { containedCall(); }
TEST(application_calls, stoppingCall) { stoppingCall(); }
TEST(application_calls, answeredCall) { answeredCall(); }
TEST(application_calls, voidCall) { voidCall(); }
TEST(application_calls, stopReasonOfCall) { stopReasonOfCall(); }
TEST(application_calls, rethrownCall) { rethrownCall(); }
TEST(application_calls, immediateWrite) { immediateWrite(); }
TEST(application_calls, textImmediateWrite) { textImmediateWrite(); }
TEST(application_calls, textConfirmedWrite_false) { textConfirmedWrite(false); }
TEST(application_calls, textConfirmedWrite_true) { textConfirmedWrite(true); }
TEST(application_calls, fieldConfirmedWrite) { fieldConfirmedWrite(); }
TEST(application_calls, listSelection) { listSelection(); }
TEST(application_calls, confirmationGroup) { confirmationGroup(); }
TEST(application_calls, buttonAction) { buttonAction(); }
TEST(application_calls, replacingButtonAction) { replacingButtonAction(false); }
TEST(application_calls, replacingButtonActionSemantically) { replacingButtonAction(true); }
TEST(application_calls, removingInvokedButton) { removingInvokedButton(false); }
TEST(application_calls, removingInvokedButtonSemantically) { removingInvokedButton(true); }
TEST(application_calls, frameworkAction) { frameworkAction(); }
TEST(application_calls, dialogResult) { dialogResult(); }
TEST(application_calls, pageChange) { pageChange(); }
TEST(application_calls, listItems) { listItems(); }
TEST(application_calls, focusNotification) { focusNotification(); }
TEST(application_calls, motionNotification) { motionNotification(); }
TEST(application_calls, semanticSubscriber) { semanticSubscriber(); }
TEST(application_calls, motionNotificationStopsAfterNestedFailure) { motionNotificationStopsAfterNestedFailure(); }
TEST(application_calls, nestedChangeNotification) { nestedChangeNotification(); }
}
