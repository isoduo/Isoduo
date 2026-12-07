// The failure boundary around framework calls into application code (ADR 0022), for the field write-backs: what the
// public handles answer after a write throws, and that every in-progress write flag is lowered again.
#include "check.hpp"
#include "core_internal.hpp"
#include <array>
#include <stdexcept>
#include <string>

// A stopped UI refuses every public operation, so the in-progress flags are only observable from inside.
struct isoduo::detail::ApplicationCallProbe {
    static bool textSubmitting(Ui& ui, const char* id) { return access(ui).edits_.at(id).submitting; }
    static bool checkboxSubmitting(Ui& ui, const char* id) { return access(ui).bools_.at(id).submitting; }
    static bool listWriting(Ui& ui, const char* id) { return access(ui).lists_.at(id).writing; }
    static bool invoking(Ui& ui) { return access(ui).invoking_; }
    template <class OnThrow, class Flags, class Call>
    static auto call(Ui& ui, OnThrow onThrow, const Flags& flags, Call&& body) {
        return access(ui).callApplication(onThrow, flags, std::forward<Call>(body));
    }
};

namespace {
using namespace isoduo;
using test::check;
using Probe = detail::ApplicationCallProbe;

[[noreturn]] void failWrite() { throw std::runtime_error("write failed"); }

void checkStopped(Ui& ui, const char* where) {
    const auto& stop = ui.stopReason();
    check(stop && stop->kind == StopReasonKind::applicationException, "The write exception stops the UI environment");
    check(stop->where == where && stop->message == "write failed", "The stop names the write site and its message");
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

void textConfirmedWrite() {
    auto ui = test::createUi();
    auto text = test::requireValue(ui->addTextField({.id = "text"}));
    check(bool(text.connectSource({[] { return std::u16string(); }, test::ignoreNotifications})), "Connect the source");
    bool duringWrite = false;
    check(bool(text.connectConfirmed([&](const Change<TextFieldHandle>&) -> Result {
        duringWrite = Probe::textSubmitting(*ui, "text") && Probe::invoking(*ui);
        failWrite();
    })), "Connect the write");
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
        duringWrite = Probe::listWriting(*ui, "list");
        failWrite();
    })), "Connect the write");
    const auto result = list.select({"a"});
    check(result.status == Status::failed && result.message == u"Modification failed", "Select reports the failed write");
    check(duringWrite, "The write runs marked as in progress");
    checkStopped(*ui, "ListHandle::select: write");
    check(!Probe::listWriting(*ui, "list"), "The list is no longer writing");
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
}

int main() {
    const test::Case cases[] = {
        {"contained call", containedCall},
        {"stopping call", stoppingCall},
        {"answered call", answeredCall},
        {"immediate write", immediateWrite},
        {"text immediate write", textImmediateWrite},
        {"text confirmed write", textConfirmedWrite},
        {"field confirmed write", fieldConfirmedWrite},
        {"list selection", listSelection},
        {"confirmation group", confirmationGroup},
    };
    return test::run("application_calls", cases);
}
