// The data connection rules every field shares (ADR 0004, ADR 0022), run once per field kind and observed only through
// the public handle and the semantic tree.
#include "check.hpp"
#include "isoduo/semantics.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
using namespace isoduo;
using test::check;

// What the suite needs to know about a field kind: two values it can hold, and how a user changes the one shown into
// the other. A kind with more than two values also names a third. A kind whose immediate write does not run at the
// shared site names its own as writeSite.
struct Checkbox {
    using Handle = CheckboxHandle;
    using Value = bool;
    static constexpr Value first = true, second = false;  // neither connect nor a draft may rest on the unconnected false
    static Handle add(Ui& ui) { return test::requireValue(ui.addCheckbox({.id = "field", .label = u"Field"})); }
    static Result tryEdit(const Handle& field) { return field.toggle(); }
    static void edit(const Handle& field) { check(bool(tryEdit(field)), "The user changes the value"); }
    static std::optional<Value> shown(const CommonState& state) { return state.checked; }
};

struct RadioGroup {
    using Handle = RadioGroupHandle;
    using Value = std::optional<OptionValue>;
    static inline const Value first = OptionValue{"a"}, second = OptionValue{"b"}, third = OptionValue{"c"};
    static Handle add(Ui& ui) {
        return test::requireValue(ui.addRadioGroup({.id = "field", .label = u"Field"},
                                                   {{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C"}}));
    }
    static Result tryEdit(const Handle& field) {
        return field.select(test::requireValue(field.draft()) == first ? *second : *first);
    }
    static void edit(const Handle& field) { check(bool(tryEdit(field)), "The user changes the value"); }
    // The state names the selected option by its label.
    static Value shown(const CommonState& state) {
        if (state.value == u"A") return first;
        if (state.value == u"B") return second;
        if (state.value == u"C") return third;
        return std::nullopt;
    }
};

// A list keeps no draft (ADR 0004): it shows its source's selection and only writes immediately.
struct List {
    using Handle = ListHandle;
    using Value = std::optional<OptionValue>;
    static inline const Value first = OptionValue{"a"}, second = OptionValue{"b"};
    static constexpr std::string_view writeSite = "ListHandle::select: write";
    static Handle add(Ui& ui) {
        return test::requireValue(ui.addList({.id = "field", .label = u"Field"}, {{{"a"}, u"A"}, {{"b"}, u"B"}}));
    }
    static Result tryEdit(const Handle& field) {
        return field.select(shown(test::requireValue(field.describe())) == first ? *second : *first);
    }
    static void edit(const Handle& field) { check(bool(tryEdit(field)), "The user changes the value"); }
    // The state names the selected item by its label.
    static Value shown(const CommonState& state) { return RadioGroup::shown(state); }
};

template <class Kind> constexpr bool keepsDraft = requires(const typename Kind::Handle& field) { field.draft(); };

// The application's side of a read source.
template <class Value> struct Model {
    Value value;
    std::function<void()> changed;
    int cancellations = 0;
    Source<Value> source() {
        return {[this] { return value; }, [this](std::function<void()> notify) {
                    changed = std::move(notify);
                    return std::function<void()>([this] { ++cancellations; });
                }};
    }
};

template <class Kind> struct Fixture {
    // A source's owner outlives the Ui, which cancels its subscription when it is destroyed.
    Model<typename Kind::Value> model{Kind::first, {}, 0};
    std::unique_ptr<Ui> ui = test::createUi();
    typename Kind::Handle field = Kind::add(*ui);

    bool shows(typename Kind::Value expected) {
        if constexpr (keepsDraft<Kind>) {
            if (test::requireValue(field.draft()) != expected) return false;
        }
        const auto node = test::requireValue(ui->semantics().get({"field"}));
        return Kind::shown(test::requireValue(field.describe())) == expected && Kind::shown(node) == expected;
    }
    bool conflicted() { return test::requireValue(field.describe()).sourceConflict; }
    void publish(typename Kind::Value value) {
        model.value = value;
        model.changed();
    }
};

template <class Kind> void fieldWithoutDraftFollowsSource() {
    Fixture<Kind> f;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(f.shows(Kind::first) && !f.conflicted(), "Connecting shows the source value");
    f.publish(Kind::second);
    check(f.shows(Kind::second) && !f.conflicted(), "A change of the source is shown");
}

template <class Kind> void draftIsKeptAndMarked() {
    Fixture<Kind> f;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    std::optional<Change<typename Kind::Handle>> written;
    check(bool(f.field.connectConfirmed([&](const auto& change) {
        written = change;
        return Result{};
    })), "Connect a write the model does not follow");
    Kind::edit(f.field);
    check(f.shows(Kind::second), "The edit is a draft");
    f.publish(Kind::first);
    check(f.shows(Kind::second) && !f.conflicted(), "A source notification keeps the draft");
    check(bool(f.field.confirm()) && written && written->value == Kind::second && written->origin == Kind::first,
          "The draft starts from the value it was edited from");
    check(f.shows(Kind::second) && f.conflicted(), "A kept draft the source disagrees with is marked");
    f.publish(Kind::first);
    check(f.shows(Kind::second) && f.conflicted(), "A later notification keeps the draft and the mark");
    f.publish(Kind::second);
    check(f.shows(Kind::second) && !f.conflicted(), "The mark clears once the source agrees");
    f.publish(Kind::first);
    check(f.shows(Kind::first) && !f.conflicted(), "No draft is left: the field follows its source again");
}

// Only for a kind with a third value: the source can then move away from both the draft and the draft's origin.
template <class Kind> void draftIsMarkedWhenTheSourceMovesToAThirdValue() {
    Fixture<Kind> f;
    std::optional<Change<typename Kind::Handle>> written;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectConfirmed([&](const auto& change) {
        written = change;
        return Result{};
    })), "Connect a write the model does not follow");
    Kind::edit(f.field);
    f.publish(Kind::third);
    check(f.shows(Kind::second) && f.conflicted(), "The draft is kept and marked");
    check(bool(f.field.confirm()) && written && written->value == Kind::second && written->origin == Kind::first,
          "The draft still starts from the value it was edited from");
    check(bool(f.field.useLatest()) && f.shows(Kind::third) && !f.conflicted(), "Using the latest value shows it");
}

template <class Kind> void replacementStartsFromTheNewSource() {
    Model<typename Kind::Value> next{Kind::first, {}, 0};  // declared first so that it outlives the Ui
    Fixture<Kind> f;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    if constexpr (keepsDraft<Kind>) {
        check(bool(f.field.connectConfirmed([](const auto&) { return Result{}; })), "Connect a write");
        Kind::edit(f.field);
    } else {
        f.publish(Kind::second);
    }
    check(bool(f.field.connectSource(next.source())), "A second source connects");
    check(f.shows(Kind::first) && !f.conflicted(), "The new source replaces what was shown");
    check(f.model.cancellations == 1 && next.cancellations == 0, "Only the old subscription is cancelled");
}

// A write a model refuses, or accepts and stores; it records every change record it is handed.
template <class Kind> struct Write {
    Fixture<Kind>& f;
    std::optional<Change<typename Kind::Handle>> last{};
    int calls = 0;
    Result answer{};
    std::function<void()> during{};  // runs inside the next write only
    auto callback() {
        return [this](const Change<typename Kind::Handle>& change) {
            ++calls;
            last = change;
            // Taken out before it runs: a hook that edits the field again must not run twice or destroy itself.
            if (during) std::exchange(during, {})();
            if (answer) f.publish(change.value);
            return answer;
        };
    }
    bool handed(typename Kind::Value value, typename Kind::Value origin) const {
        return last && last->value == value && last->origin == origin;
    }
};

template <class Kind> bool showsError(Fixture<Kind>& f, std::u16string_view message) {
    const auto state = test::requireValue(f.field.describe());
    return state.error == message && state.invalid == !message.empty();
}

template <class Kind> void immediateWriteSucceeds() {
    Fixture<Kind> f;
    Write<Kind> write{f};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectImmediate(write.callback())), "Connect an immediate write");
    if constexpr (keepsDraft<Kind>)
        check(f.field.connectConfirmed(write.callback()).status == Status::invalidValue, "A field has one write timing");
    Kind::edit(f.field);
    check(write.calls == 1 && write.handed(Kind::second, Kind::first), "The edit is written once, with its origin");
    check(f.shows(Kind::second) && f.model.value == Kind::second && !f.conflicted() && showsError(f, u""),
          "The written value is the source value");
    Kind::edit(f.field);
    check(write.calls == 2 && write.handed(Kind::first, Kind::second), "The next edit starts from the written value");
}

template <class Kind> void immediateWriteIsRefused() {
    Fixture<Kind> f;
    Write<Kind> write{f};
    write.answer = {Status::invalidValue, u"Rejected"};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectImmediate(write.callback())), "Connect an immediate write");
    const auto refused = Kind::tryEdit(f.field);
    check(refused.status == Status::invalidValue && refused.message == u"Rejected", "The edit answers with the refusal");
    check(f.shows(Kind::second) && f.model.value == Kind::first && showsError(f, u"Rejected"),
          "The draft is kept and shows why it was refused");
    write.answer = {};
    Kind::edit(f.field);
    check(write.handed(Kind::first, Kind::first), "The draft keeps its origin until a write succeeds");
    check(f.shows(Kind::first) && !f.conflicted() && showsError(f, u""), "An accepted write clears the error");
}

template <class Kind> void runningImmediateWriteIsNotReentered() {
    Fixture<Kind> f;
    Write<Kind> write{f};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectImmediate(write.callback())), "Connect an immediate write");
    bool kept = false;
    write.during = [&] {
        Kind::edit(f.field);
        f.publish(Kind::second);
        kept = f.shows(Kind::first);
    };
    Kind::edit(f.field);
    check(write.calls == 1, "An edit made while the write runs does not start another write");
    check(kept, "A source change during the write does not replace the draft");
    Kind::edit(f.field);
    check(write.calls == 2, "The field writes again once the write returned");
}

// Without a draft a refusal leaves nothing behind: the field keeps showing its source and marks no error.
template <class Kind> void refusedImmediateWriteLeavesTheSourceValue() {
    Fixture<Kind> f;
    Write<Kind> write{f};
    write.answer = {Status::invalidValue, u"Rejected"};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectImmediate(write.callback())), "Connect an immediate write");
    const auto refused = Kind::tryEdit(f.field);
    check(refused.status == Status::invalidValue && refused.message == u"Rejected", "The edit answers with the refusal");
    check(write.calls == 1 && write.handed(Kind::second, Kind::first), "The edit is written once, with its origin");
    check(f.shows(Kind::first) && f.model.value == Kind::first && showsError(f, u""), "The source value stays shown");
    write.answer = {};
    Kind::edit(f.field);
    check(write.handed(Kind::second, Kind::first), "The next edit starts from the source value again");
    check(f.shows(Kind::second) && f.model.value == Kind::second, "An accepted write is shown through the source");
}

// Without a draft there is nothing to hold an edit made while the write runs, so it is refused as busy.
void listRefusesChangesWhileItsWriteRuns() {
    Fixture<List> f;
    Write<List> write{f};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectImmediate(write.callback())), "Connect an immediate write");
    Status nestedSelect = Status::ok, nestedItems = Status::ok;
    bool followed = false;
    write.during = [&] {
        nestedSelect = List::tryEdit(f.field).status;
        nestedItems = f.field.setItems({{{"a"}, u"A"}, {{"b"}, u"B"}}).status;
        f.publish(List::second);
        followed = f.shows(List::second);
    };
    List::edit(f.field);
    check(write.calls == 1 && nestedSelect == Status::busy && nestedItems == Status::busy,
          "Selecting or replacing items while the write runs is refused");
    check(followed, "A source change during the write is shown");
    List::edit(f.field);
    check(write.calls == 2, "The list writes again once the write returned");
}

template <class Kind> void immediateWriteThrows() {
    Fixture<Kind> f;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectImmediate([](const auto&) -> Result { throw std::runtime_error("write failed"); })),
          "Connect an immediate write");
    const auto failed = Kind::tryEdit(f.field);
    check(failed.status == Status::failed && failed.message == u"Modification failed", "The edit reports the failure");
    std::string_view site = "writeImmediately";
    if constexpr (requires { Kind::writeSite; }) site = Kind::writeSite;
    const auto& stop = f.ui->stopReason();
    check(stop && stop->where == site && stop->message == "write failed", "The UI stops");
}

template <class Kind> void confirmedWriteTakesTheDraft() {
    Fixture<Kind> f;
    Write<Kind> write{f};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(f.field.confirm().status == Status::invalidValue, "Confirm needs a confirmed write");
    check(bool(f.field.connectConfirmed(write.callback())), "Connect a confirmed write");
    check(f.field.connectImmediate(write.callback()).status == Status::invalidValue, "A field has one write timing");
    Kind::edit(f.field);
    check(write.calls == 0 && f.shows(Kind::second) && f.model.value == Kind::first, "An edit stays a draft");
    write.answer = {Status::invalidValue, u"Rejected"};
    Status nested = Status::ok;
    write.during = [&] { nested = f.field.confirm().status; };
    const auto refused = f.field.confirm();
    check(refused.status == Status::invalidValue && refused.message == u"Rejected", "Confirm answers with the refusal");
    check(nested == Status::busy && write.calls == 1, "A running confirmed write cannot be confirmed again");
    check(f.shows(Kind::second) && showsError(f, u"Rejected") && test::requireValue(f.field.describe()).focused,
          "The refused draft is kept, marked and focused");
    write.answer = {};
    check(bool(f.field.confirm()) && write.handed(Kind::second, Kind::first), "The draft is handed over again");
    check(f.shows(Kind::second) && f.model.value == Kind::second && !f.conflicted() && showsError(f, u""),
          "An accepted write clears the error");
}

template <class Kind> void draftTheSourceDidNotFollowKeepsItsOrigin() {
    Fixture<Kind> f;
    std::optional<Change<typename Kind::Handle>> written;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectConfirmed([&](const auto& change) {
        written = change;
        return Result{};
    })), "Connect a write the model does not follow");
    Kind::edit(f.field);
    check(bool(f.field.confirm()), "The write is accepted and the source stays behind");
    Kind::edit(f.field);
    check(bool(f.field.confirm()) && written && written->value == Kind::first && written->origin == Kind::second,
          "The next change record starts from the accepted value, not from the lagging source");
}

template <class Kind> void useLatestDiscardsTheDraft() {
    Fixture<Kind> f;
    Write<Kind> write{f};
    check(f.field.useLatest().status == Status::invalidValue, "There is no latest value without a source");
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    write.answer = {Status::invalidValue, u"Rejected"};
    check(bool(f.field.connectConfirmed(write.callback())), "Connect a confirmed write");
    Kind::edit(f.field);
    check(!f.field.confirm(), "The draft is refused");
    check(bool(f.field.useLatest()), "Use the latest source value");
    check(f.shows(Kind::first) && !f.conflicted() && showsError(f, u"") && write.calls == 1,
          "The draft and its error are discarded without a write");
    f.publish(Kind::second);
    check(f.shows(Kind::second), "The field follows its source again");
}

template <class Kind> void failedSubscribeLeavesTheUiRunning() {
    Fixture<Kind> f;
    int reads = 0;
    const Source<typename Kind::Value> failing{
        [&] {
            ++reads;
            return Kind::second;
        },
        [](std::function<void()>) -> std::function<void()> { throw std::runtime_error("subscribe failed"); }};
    const auto refused = f.field.connectSource(failing);
    check(refused.status == Status::failed && refused.message == u"Subscription failed", "Connecting reports the failure");
    check(!f.ui->stopReason() && reads == 0, "The UI keeps running and the failed source is not read");
    check(bool(f.field.connectSource(f.model.source())) && f.shows(Kind::first), "The field connects afterwards");
    check(f.field.connectSource(failing).status == Status::failed && !f.ui->stopReason(),
          "A failed replacement keeps the UI running");
    f.publish(Kind::second);
    check(f.shows(Kind::second) && f.model.cancellations == 0 && reads == 0, "The previous source stays connected");
}
}

int main() {
    const test::Case cases[] = {
        {"checkbox: follows its source", fieldWithoutDraftFollowsSource<Checkbox>},
        {"checkbox: keeps and marks a draft", draftIsKeptAndMarked<Checkbox>},
        {"checkbox: a new source replaces the draft", replacementStartsFromTheNewSource<Checkbox>},
        {"checkbox: failed subscribe", failedSubscribeLeavesTheUiRunning<Checkbox>},
        {"checkbox: immediate write", immediateWriteSucceeds<Checkbox>},
        {"checkbox: refused immediate write", immediateWriteIsRefused<Checkbox>},
        {"checkbox: running immediate write", runningImmediateWriteIsNotReentered<Checkbox>},
        {"checkbox: throwing immediate write", immediateWriteThrows<Checkbox>},
        {"checkbox: confirmed write", confirmedWriteTakesTheDraft<Checkbox>},
        {"checkbox: origin of a lagging draft", draftTheSourceDidNotFollowKeepsItsOrigin<Checkbox>},
        {"checkbox: use latest", useLatestDiscardsTheDraft<Checkbox>},
        {"radio group: follows its source", fieldWithoutDraftFollowsSource<RadioGroup>},
        {"radio group: keeps and marks a draft", draftIsKeptAndMarked<RadioGroup>},
        {"radio group: draft against a third value", draftIsMarkedWhenTheSourceMovesToAThirdValue<RadioGroup>},
        {"radio group: a new source replaces the draft", replacementStartsFromTheNewSource<RadioGroup>},
        {"radio group: failed subscribe", failedSubscribeLeavesTheUiRunning<RadioGroup>},
        {"radio group: immediate write", immediateWriteSucceeds<RadioGroup>},
        {"radio group: refused immediate write", immediateWriteIsRefused<RadioGroup>},
        {"radio group: running immediate write", runningImmediateWriteIsNotReentered<RadioGroup>},
        {"radio group: throwing immediate write", immediateWriteThrows<RadioGroup>},
        {"radio group: confirmed write", confirmedWriteTakesTheDraft<RadioGroup>},
        {"radio group: origin of a lagging draft", draftTheSourceDidNotFollowKeepsItsOrigin<RadioGroup>},
        {"radio group: use latest", useLatestDiscardsTheDraft<RadioGroup>},
        {"list: follows its source", fieldWithoutDraftFollowsSource<List>},
        {"list: a new source replaces the old one", replacementStartsFromTheNewSource<List>},
        {"list: failed subscribe", failedSubscribeLeavesTheUiRunning<List>},
        {"list: immediate write", immediateWriteSucceeds<List>},
        {"list: refused immediate write", refusedImmediateWriteLeavesTheSourceValue<List>},
        {"list: running immediate write", listRefusesChangesWhileItsWriteRuns},
        {"list: throwing immediate write", immediateWriteThrows<List>},
    };
    return test::run("field_connection", cases);
}
