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
    static bool textSubmitting(Ui& ui, const char* id) { return access(ui).textState(id)->submitting; }
    static bool checkboxSubmitting(Ui& ui, const char* id) { return access(ui).fieldAt<CheckboxHandle>(id).submitting; }
    static bool listSubmitting(Ui& ui, const char* id) { return access(ui).fieldAt<ListHandle>(id).submitting; }
    static bool invoking(Ui& ui) { return access(ui).invoking_; }
    static std::string executing(Ui& ui) { return access(ui).executing_; }
    static bool dialogTransitioning(Ui& ui, const char* id) {
        return access(ui).dialogs_.at(id).transitioning && access(ui).dialogTransitioning_;
    }
    static bool anyDialogTransitioning(Ui& ui, const char* id) {
        return access(ui).dialogs_.at(id).transitioning || access(ui).dialogTransitioning_;
    }
    static bool switching(Ui& ui, const char* id) { return access(ui).instanceState<PagesState>(id)->switching; }
    static std::size_t listSize(Ui& ui, const char* id) { return access(ui).fieldAt<ListHandle>(id).policy.items.size(); }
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

void replacingButtonAction() {
    auto ui = test::createUi();
    auto button = test::requireValue(ui->addButton({.id = "go"}));
    auto lifetime = std::make_shared<int>(0);
    std::weak_ptr<int> running = lifetime;
    int replacementCalls = 0;
    bool retained = false;
    check(bool(button.bind([&, lifetime = std::move(lifetime), invocations = 0]() mutable {
        ++*lifetime;
        if (++invocations == 1) return Result{};
        auto* const observed = &retained;
        auto* const calls = &replacementCalls;
        const auto observer = running;
        const bool replaced = bool(button.bind([calls] {
            ++*calls;
            return Result{};
        }));
        if (auto live = observer.lock()) *observed = *live == 2;
        return replaced ? Result{} : Result{Status::failed, {}};
    })), "Bind the original action");
    check(bool(button.invoke()), "The first invocation preserves the original action's state");
    check(bool(button.invoke()), "The original action completes");
    check(retained && running.expired(), "The original capture lives through replacement and until return");
    check(replacementCalls == 0, "Replacing the action does not invoke it");
    check(bool(button.invoke()) && replacementCalls == 1, "The next invocation runs the replacement once");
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
        duringCall = Probe::dialogTransitioning(*ui, "dialog");
        failWrite();
    }));
    check(bool(dialog.open(opener)), "Open the dialog");
    const auto result = dialog.settle(true);
    check(result.status == Status::failed && result.message == u"Dialog result failed", "Settle reports the failed callback");
    check(duringCall, "The result callback runs with the dialog in transition");
    checkStopped(*ui, "settleDialog: result callback");
    check(!Probe::anyDialogTransitioning(*ui, "dialog"), "No dialog remains in transition");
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

void motionNotification() {
    auto ui = test::createUi();
    check(bool(ui->onMotionPreferenceChange([](MotionPreference) { failWrite(); })), "Observe the motion preference");
    const auto result = ui->simulateSystemMotion(MotionPreference::reduce);
    check(result.status == Status::failed && result.message == u"Motion preference notification failed",
          "The change reports the failed notification");
    checkStopped(*ui, "effectiveMotionChanged: notify");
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

// Legacy case: contained call
TEST(ApplicationCalls, containedCall) {
    containedCall();
}

// Legacy case: stopping call
TEST(ApplicationCalls, stoppingCall) {
    stoppingCall();
}

// Legacy case: answered call
TEST(ApplicationCalls, answeredCall) {
    answeredCall();
}

// Legacy case: void call
TEST(ApplicationCalls, voidCall) {
    voidCall();
}

// Legacy case: stop reason of call
TEST(ApplicationCalls, stopReasonOfCall) {
    stopReasonOfCall();
}

// Legacy case: rethrown call
TEST(ApplicationCalls, rethrownCall) {
    rethrownCall();
}

// Legacy case: immediate write
TEST(ApplicationCalls, immediateWrite) {
    immediateWrite();
}

// Legacy case: text immediate write
TEST(ApplicationCalls, textImmediateWrite) {
    textImmediateWrite();
}

// Legacy case: text confirmed write
TEST(ApplicationCalls, textConfirmedWrite) {
    textConfirmedWrite(false);
}

// Legacy case: rich text confirmed write
TEST(ApplicationCalls, richTextConfirmedWrite) {
    textConfirmedWrite(true);
}

// Legacy case: field confirmed write
TEST(ApplicationCalls, fieldConfirmedWrite) {
    fieldConfirmedWrite();
}

// Legacy case: list selection
TEST(ApplicationCalls, listSelection) {
    listSelection();
}

// Legacy case: confirmation group
TEST(ApplicationCalls, confirmationGroup) {
    confirmationGroup();
}

// Legacy case: button action
TEST(ApplicationCalls, buttonAction) {
    buttonAction();
}

// Legacy case: button action replaces itself
TEST(ApplicationCalls, replacingButtonAction) {
    replacingButtonAction();
}

// Legacy case: framework action
TEST(ApplicationCalls, frameworkAction) {
    frameworkAction();
}

// Legacy case: dialog result
TEST(ApplicationCalls, dialogResult) {
    dialogResult();
}

// Legacy case: page change
TEST(ApplicationCalls, pageChange) {
    pageChange();
}

// Legacy case: list items
TEST(ApplicationCalls, listItems) {
    listItems();
}

// Legacy case: focus notification
TEST(ApplicationCalls, focusNotification) {
    focusNotification();
}

// Legacy case: motion notification
TEST(ApplicationCalls, motionNotification) {
    motionNotification();
}

// Legacy case: semantic subscriber
TEST(ApplicationCalls, semanticSubscriber) {
    semanticSubscriber();
}
