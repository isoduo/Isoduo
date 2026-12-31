#include <gtest/gtest.h>
// Data connection rules observed through public handles, semantics, application callbacks and repaint requests.
#include "check.hpp"
#include "isoduo/semantics.hpp"
#include "core_internal.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace isoduo;
using test::check;

// What the suite needs to know about a field kind: two values it can hold, how a user changes the one shown into the
// other, where the UI says it stopped when the immediate write throws, and how often connecting reads the source
// before subscribing. A kind that runs the third-value case also names a third.
struct Checkbox {
    using Handle = CheckboxHandle;
    using Value = bool;
    static constexpr Value first = true, second = false;  // neither connect nor a draft may rest on the unconnected false
    static Handle add(Ui& ui, std::string id = "field") { return test::requireValue(ui.addCheckbox({.id = id, .label = u"Field"})); }
    static Result tryEdit(const Handle& field) { return field.toggle(); }
    static void edit(const Handle& field) { check(bool(tryEdit(field)), "The user changes the value"); }
    static std::optional<Value> shown(const CommonState& state) { return state.checked; }
    static constexpr int readsBeforeSubscribe = 0;
    static constexpr std::string_view immediateWriteSite = "writeImmediately";
};

struct PlainText {
    using Handle = TextFieldHandle;
    using Value = std::u16string;
    static inline const Value first = u"alpha", second = u"beta";
    static Handle add(Ui& ui, std::string id = "field") { return test::requireValue(ui.addTextField({.id = id, .label = u"Field"})); }
    static Result tryEdit(const Handle& field) {
        return field.setValue(test::requireValue(field.draft()) == first ? second : first);
    }
    static void edit(const Handle& field) { check(bool(tryEdit(field)), "The user changes the value"); }
    static std::optional<Value> shown(const CommonState& state) { return state.value; }
    static constexpr std::string_view immediateWriteSite = "submitField: write";
    static constexpr int readsBeforeSubscribe = 0;
};

// A rich text field under the names the suite uses: its value is the text with its styles.
struct RichFieldHandle {
    TextFieldHandle field;
    Result connectSource(Source<RichText> source) const { return field.connectRichSource(std::move(source)); }
    Result connectImmediate(std::function<Result(const Change<TextFieldHandle, RichText>&)> write) const {
        return field.connectRichImmediate(std::move(write));
    }
    Result connectConfirmed(std::function<Result(const Change<TextFieldHandle, RichText>&)> write) const {
        return field.connectRichConfirmed(std::move(write));
    }
    operator ConfirmField() const { return field; }
    Query<RichText> draft() const { return field.richValue(); }
    Query<ComponentSnapshot> describe() const { return field.describe(); }
    Result confirm() const { return field.confirm(); }
    Result useLatest() const { return field.useLatest(); }
    Result remove() const { return field.remove(); }
};
// The state shows the text only; draft() is where the styles are read back.
struct ShownText {
    std::u16string text;
    bool operator==(const RichText& value) const { return text == value.text; }
};

struct RichTextKind {
    using Handle = RichFieldHandle;
    using Value = RichText;
    static inline const Value first{u"alpha", {{.start = 0, .length = 5, .bold = true, .color = {}}}};
    static inline const Value second{u"beta", {{.start = 0, .length = 2, .italic = true, .color = {}}}};
    static inline const Value third{u"alpha", {{.start = 0, .length = 5, .underline = true, .color = {}}}};  // styles only
    static Handle add(Ui& ui, std::string id = "field") {
        return {test::requireValue(ui.addTextField({.id = id, .label = u"Field", .multiline = true, .rich = true}))};
    }
    static Result tryEdit(const Handle& handle) {
        return handle.field.setRichValue(test::requireValue(handle.draft()) == first ? second : first);
    }
    static void edit(const Handle& handle) { check(bool(tryEdit(handle)), "The user changes the value"); }
    static ShownText shown(const CommonState& state) { return {state.value}; }
    static constexpr std::string_view immediateWriteSite = "submitField: write";
    static constexpr int readsBeforeSubscribe = 0;
};

// The change record a kind's writes are handed.
template <class Kind> struct RecordOf { using Type = Change<typename Kind::Handle>; };
template <> struct RecordOf<RichTextKind> { using Type = Change<TextFieldHandle, RichText>; };
template <class Kind> using Record = typename RecordOf<Kind>::Type;

struct Slider {
    using Handle = SliderHandle;
    using Value = int;
    static constexpr Value first = 3, second = 7;  // neither is the unconnected minimum
    static Handle add(Ui& ui, std::string id = "field") { return test::requireValue(ui.addSlider({.id = id, .label = u"Field"}, {0, 10, 1})); }
    static Result tryEdit(const Handle& field) {
        return field.setValue(test::requireValue(field.draft()) == first ? second : first);
    }
    static void edit(const Handle& field) { check(bool(tryEdit(field)), "The user changes the value"); }
    static std::optional<Value> shown(const CommonState& state) { return state.numericValue; }
    static constexpr int readsBeforeSubscribe = 1;  // connecting validates the initial value
    static constexpr std::string_view immediateWriteSite = "writeImmediately";
};

struct RadioGroup {
    using Handle = RadioGroupHandle;
    using Value = std::optional<OptionValue>;
    static inline const Value first = OptionValue{"a"}, second = OptionValue{"b"}, third = OptionValue{"c"};
    static Handle add(Ui& ui, std::string id = "field") {
        return test::requireValue(ui.addRadioGroup({.id = id, .label = u"Field"},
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
    static constexpr int readsBeforeSubscribe = 0;
    static constexpr std::string_view immediateWriteSite = "writeImmediately";
};

struct Dropdown {
    using Handle = DropdownHandle;
    using Value = std::optional<OptionValue>;
    static inline const Value first = OptionValue{"a"}, second = OptionValue{"b"}, third = OptionValue{"c"};
    static Handle add(Ui& ui, std::string id = "field") {
        return test::requireValue(ui.addDropdown({.id = id, .label = u"Field"},
                                                 {{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C"}, {{"off"}, u"Off", false}}));
    }
    static Result tryEdit(const Handle& field) {
        return field.select(test::requireValue(field.draft()) == first ? *second : *first);
    }
    static void edit(const Handle& field) { check(bool(tryEdit(field)), "The user changes the value"); }
    // The state names the selected option by its label.
    static Value shown(const CommonState& state) { return RadioGroup::shown(state); }
    static constexpr int readsBeforeSubscribe = 0;
    static constexpr std::string_view immediateWriteSite = "writeImmediately";
};

// A list keeps no draft (ADR 0004): it shows its source's selection and only writes immediately.
struct List {
    using Handle = ListHandle;
    using Value = std::optional<OptionValue>;
    static inline const Value first = OptionValue{"a"}, second = OptionValue{"b"};
    static constexpr std::string_view immediateWriteSite = "ListHandle::select: write";
    static constexpr int readsBeforeSubscribe = 0;
    static Handle add(Ui& ui, std::string id = "field") {
        return test::requireValue(ui.addList({.id = id, .label = u"Field"}, {{{"a"}, u"A"}, {{"b"}, u"B"}}));
    }
    static Result tryEdit(const Handle& field) {
        return field.select(shown(test::requireValue(field.describe())) == first ? *second : *first);
    }
    static void edit(const Handle& field) { check(bool(tryEdit(field)), "The user changes the value"); }
    // The state names the selected item by its label.
    static Value shown(const CommonState& state) { return RadioGroup::shown(state); }
};

// A label and a progress bar only show their source: no draft, no write, and connecting does not read them.
struct ShownLabel {
    using Handle = LabelHandle;
    using Value = std::u16string;
    static inline const Value first = u"alpha", second = u"beta";
    static Handle add(Ui& ui, std::string id = "component") { return test::requireValue(ui.addLabel({.id = id})); }
    static std::optional<Value> shown(const CommonState& state) { return state.value; }
    static constexpr int readsWhileConnecting = 0;
};
struct ShownProgress {
    using Handle = ProgressHandle;
    using Value = int;
    static constexpr Value first = 3, second = 7;
    static Handle add(Ui& ui, std::string id = "component") { return test::requireValue(ui.addProgress({.id = id, .label = u"Progress"})); }
    static std::optional<Value> shown(const CommonState& state) { return state.numericValue; }
    static constexpr int readsWhileConnecting = 0;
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
    std::optional<Record<Kind>> written;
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
    std::optional<Record<Kind>> written;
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
    std::optional<Record<Kind>> last{};
    int calls = 0;
    Result answer{};
    std::function<void()> during{};  // runs inside the next write only
    auto callback() {
        return [this](const Record<Kind>& change) {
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
    const auto& stop = f.ui->stopReason();
    check(stop && stop->where == Kind::immediateWriteSite && stop->message == "write failed", "The UI stops");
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
    std::optional<Record<Kind>> written;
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

// A confirmation group of one field: the same kind of write model as Write, behind the group's single entry.
template <class Kind> struct Group {
    Fixture<Kind>& f;
    ButtonHandle apply = test::requireValue(f.ui->addButton({.id = "apply"}));
    std::optional<Record<Kind>> last{};
    ConfirmationResult answer{};

    void connect() {
        check(bool(f.ui->connectConfirmation(apply, {f.field}, [this](const std::vector<ConfirmFieldChange>& changes) {
            check(changes.size() == 1, "The group hands over one record per field");
            last = std::get<Record<Kind>>(changes.front());
            return answer;
        })), "Connect the group");
    }
    bool handed(typename Kind::Value value, typename Kind::Value origin) const {
        return last && last->value == value && last->origin == origin;
    }
};

template <class Kind> void groupAcceptsTheDraft() {
    Fixture<Kind> f;
    Group<Kind> group{f};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    group.connect();
    Kind::edit(f.field);
    group.answer = {{Status::invalidValue, u"Rejected"}, {{f.field, u"Rejected"}}};
    check(group.apply.invoke().status == Status::invalidValue, "The group is refused first");
    group.answer = {};
    check(bool(group.apply.invoke()) && group.handed(Kind::second, Kind::first), "The draft and its origin are submitted");
    check(f.shows(Kind::second) && f.conflicted() && showsError(f, u""),
          "The accepted draft stays over the lagging source, without the earlier error");
    check(bool(group.apply.invoke()) && group.handed(Kind::second, Kind::second),
          "The accepted value is the next record's origin");
}

template <class Kind> void groupRefusesTheField() {
    Fixture<Kind> f;
    Group<Kind> group{f};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    group.connect();
    Kind::edit(f.field);
    group.answer = {{Status::invalidValue, u"Rejected"}, {{f.field, u"Field rejected"}}};
    const auto refused = group.apply.invoke();
    check(refused.status == Status::invalidValue && refused.message == u"Rejected", "The button answers with the refusal");
    check(f.shows(Kind::second) && showsError(f, u"Field rejected") && test::requireValue(f.field.describe()).focused,
          "The refused draft is kept, marked and focused");
    check(!group.apply.invoke() && group.handed(Kind::second, Kind::first), "The draft keeps its origin");
}

template <class Kind> void groupSubmitThrows() {
    Fixture<Kind> f;
    auto apply = test::requireValue(f.ui->addButton({.id = "apply"}));
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.ui->connectConfirmation(apply, {f.field}, [](const std::vector<ConfirmFieldChange>&) -> ConfirmationResult {
        throw std::runtime_error("submit failed");
    })), "Connect the group");
    Kind::edit(f.field);
    const auto failed = apply.invoke();
    check(failed.status == Status::failed && failed.message.empty(), "The button reports the failed submit");
    const auto& stop = f.ui->stopReason();
    check(stop && stop->where == "connectConfirmation: submit" && stop->message == "submit failed", "The UI stops");
}

// A group of two members: the submit callback can replace the source of the first one; the second keeps its own.
template <class Kind> struct ReplacingGroup {
    // A source's owner outlives the Ui, which cancels its subscription when it is destroyed.
    Model<typename Kind::Value> keptModel{Kind::first, {}, 0};
    Model<typename Kind::Value> next{Kind::first, {}, 0};
    Model<typename Kind::Value> middle{Kind::second, {}, 0};
    Fixture<Kind> f;
    typename Kind::Handle kept = Kind::add(*f.ui, "kept");
    ButtonHandle apply = test::requireValue(f.ui->addButton({.id = "apply"}));
    ConfirmationResult answer{{Status::ok, u"Saved"}, {}};
    std::function<void()> during{};  // runs inside the next submission only
    std::vector<Record<Kind>> handed{};
    int calls = 0;

    // Connects both members with a draft of the second value over a source holding the first one.
    void connect(const Source<typename Kind::Value>& source) {
        check(bool(f.field.connectSource(source)) && bool(kept.connectSource(keptModel.source())), "The sources connect");
        check(bool(f.ui->connectConfirmation(apply, {f.field, kept}, [this](const std::vector<ConfirmFieldChange>& changes) {
            ++calls;
            handed.clear();
            for (const auto& change : changes) handed.push_back(std::get<Record<Kind>>(change));
            if (during) std::exchange(during, {})();
            return answer;
        })), "Connect the group");
        Kind::edit(f.field);
        Kind::edit(kept);
    }
    void replaceWith(const Source<typename Kind::Value>& source) {
        check(bool(f.field.connectSource(source)), "Replace the source during the submission");
    }
    bool record(std::size_t index, typename Kind::Value value, typename Kind::Value origin) const {
        return handed.size() == 2 && handed[index].value == value && handed[index].origin == origin;
    }
};

template <class Kind> std::u16string errorOf(const typename Kind::Handle& field) {
    return test::requireValue(field.describe()).error;
}
template <class Kind> bool focused(const typename Kind::Handle& field) { return test::requireValue(field.describe()).focused; }

enum class ReplacementKind { once, twice, sameSource };

template <class Kind> void groupAcceptanceLeavesAReplacedMember() {
    for (const auto replacement : {ReplacementKind::once, ReplacementKind::twice, ReplacementKind::sameSource}) {
        ReplacingGroup<Kind> g;
        const auto original = g.f.model.source();
        g.connect(original);
        g.during = [&] {
            if (replacement == ReplacementKind::sameSource) return g.replaceWith(original);
            if (replacement == ReplacementKind::twice) g.replaceWith(g.middle.source());
            g.replaceWith(g.next.source());
        };
        const auto saved = g.apply.invoke();
        check(saved && saved.message == u"Saved" && g.calls == 1, "The callback completes once and answers the button");
        check(g.f.shows(Kind::second) && !g.f.conflicted() && errorOf<Kind>(g.f.field).empty(),
              "The replaced member keeps its draft, with the origin the old batch found");
        check(bool(g.apply.invoke()) && g.record(0, Kind::second, Kind::first),
              "The replaced member's next record does not start from the old batch");
        check(g.record(1, Kind::second, Kind::second), "The member that kept its source starts from the accepted value");
    }
}

template <class Kind> void groupRejectionLeavesAReplacedMember() {
    ReplacingGroup<Kind> g;
    g.connect(g.f.model.source());
    g.answer = {{Status::invalidValue, u"Rejected"}, {{g.kept, u"Kept rejected"}, {g.f.field, u"Old rejected"}}};
    g.during = [&] { g.replaceWith(g.next.source()); };
    const auto refused = g.apply.invoke();
    check(refused.status == Status::invalidValue && refused.message == u"Rejected" && g.calls == 1,
          "The button answers with the refusal");
    check(errorOf<Kind>(g.f.field).empty() && !focused<Kind>(g.f.field), "The replaced member takes no error and no focus");
    check(errorOf<Kind>(g.kept) == u"Kept rejected" && focused<Kind>(g.kept),
          "The first refused member that is still current takes the focus");
    check(g.f.shows(Kind::second), "The replaced member keeps its draft");

    // With no other refused member, the focus stays where it was.
    ReplacingGroup<Kind> only;
    only.connect(only.f.model.source());
    only.answer = {{Status::invalidValue, u"Rejected"}, {{only.f.field, u"Old rejected"}}};
    only.during = [&] { only.replaceWith(only.next.source()); };
    check(!only.apply.invoke() && errorOf<Kind>(only.f.field).empty() && !focused<Kind>(only.f.field) &&
              !focused<Kind>(only.kept),
          "A refusal of only a replaced member moves no focus");
}

// A replacement that fails keeps the source that was submitted, so the batch still applies to the member.
void groupAcceptsAMemberWhoseReplacementFailed() {
    ReplacingGroup<Checkbox> g;
    g.connect(g.f.model.source());
    g.during = [&] {
        const Source<bool> failing{[] { return false; }, [](std::function<void()>) -> std::function<void()> {
                                       throw std::runtime_error("subscribe failed");
                                   }};
        check(g.f.field.connectSource(failing).status == Status::failed, "The replacement fails");
    };
    check(bool(g.apply.invoke()) && bool(g.apply.invoke()) && g.record(0, Checkbox::second, Checkbox::second),
          "The member's accepted value is its next origin");
}

// The new source's own error stays: the accepted old batch does not clear it.
void groupAcceptanceKeepsTheErrorOfAReplacedSource() {
    ReplacingGroup<Slider> g;
    g.connect(g.f.model.source());
    std::u16string refusal;
    g.during = [&] {
        g.replaceWith(g.next.source());
        g.next.value = 99;  // outside the slider's range
        g.next.changed();
        refusal = errorOf<Slider>(g.f.field);
    };
    check(bool(g.apply.invoke()) && !refusal.empty() && errorOf<Slider>(g.f.field) == refusal,
          "The accepted old batch leaves the new source's error");
}

// The member is left as a single-field confirm leaves one whose writer replaced its source, also when the new source
// holds a value of its own.
template <class Kind> void groupLeavesAReplacedMemberAsASingleConfirmDoes() {
    ReplacingGroup<Kind> g;
    g.next.value = Kind::third;
    g.connect(g.f.model.source());
    g.during = [&] { g.replaceWith(g.next.source()); };
    check(bool(g.apply.invoke()) && bool(g.apply.invoke()), "Both batches are accepted");

    Model<typename Kind::Value> next{Kind::third, {}, 0};
    Fixture<Kind> single;
    Write<Kind> write{single};
    check(bool(single.field.connectSource(single.model.source())) && bool(single.field.connectConfirmed(write.callback())),
          "Connect a single field");
    Kind::edit(single.field);
    write.during = [&] { check(bool(single.field.connectSource(next.source())), "Replace the source"); };
    check(bool(single.field.confirm()), "The single write is accepted");
    check(bool(single.field.confirm()) && write.last && g.handed.size() == 2 && g.handed[0].value == write.last->value &&
              g.handed[0].origin == write.last->origin && g.handed[0].origin == Kind::first,
          "Group and single confirmation hand over the same next record");
}

// One batch of every kind a group takes: one entry receives them in group order, and answers for all of them or names
// the fields it refuses.
void groupSubmitsEveryKindAsOneBatch() {
    const std::vector<OptionItem> options{{{"a"}, u"A"}, {{"b"}, u"B"}};
    auto ui = test::createUi();
    auto text = test::requireValue(ui->addTextField({.id = "text"}));
    auto rich = test::requireValue(ui->addTextField({.id = "rich", .multiline = true, .rich = true}));
    auto box = test::requireValue(ui->addCheckbox({.id = "box"}));
    auto radio = test::requireValue(ui->addRadioGroup({.id = "radio"}, options));
    auto slider = test::requireValue(ui->addSlider({.id = "slider"}, {0, 10, 1}));
    auto dropdown = test::requireValue(ui->addDropdown({.id = "dropdown"}, options));
    auto apply = test::requireValue(ui->addButton({.id = "apply"}));
    const RichText before{u"old", {{.start = 0, .length = 3, .bold = true, .color = {}}}};
    const RichText after{u"new", {{.start = 0, .length = 3, .italic = true, .color = {}}}};
    check(bool(text.connectSource({[] { return std::u16string(u"old"); }, test::ignoreNotifications})) &&
              bool(rich.connectRichSource({[&] { return before; }, test::ignoreNotifications})) &&
              bool(box.connectSource({[] { return false; }, test::ignoreNotifications})) &&
              bool(radio.connectSource({[] { return std::optional<OptionValue>{{"a"}}; }, test::ignoreNotifications})) &&
              bool(slider.connectSource({[] { return 3; }, test::ignoreNotifications})) &&
              bool(dropdown.connectSource({[] { return std::optional<OptionValue>{{"a"}}; }, test::ignoreNotifications})),
          "The sources connect");
    int calls = 0;
    std::vector<ConfirmFieldChange> batch;
    ConfirmationResult answer{{Status::invalidValue, u"Rejected"}, {{dropdown, u"Dropdown rejected"}, {box, u"Box rejected"}}};
    check(bool(ui->connectConfirmation(apply, {text, rich, box, radio, slider, dropdown},
        [&](const std::vector<ConfirmFieldChange>& changes) {
            ++calls;
            batch = changes;
            return answer;
        })), "Connect the group");
    check(bool(text.setValue(u"new")) && bool(rich.setRichValue(after)) && bool(box.toggle()) &&
              bool(radio.select({"b"})) && bool(slider.setValue(7)) && bool(dropdown.select({"b"})),
          "Every field takes a draft");
    // Whether the batch carries every draft, with the origins the last call should have left.
    const auto handed = [&](bool accepted) {
        if (batch.size() != 6) return false;
        const auto& t = std::get<Change<TextFieldHandle>>(batch[0]);
        const auto& r = std::get<Change<TextFieldHandle, RichText>>(batch[1]);
        const auto& c = std::get<Change<CheckboxHandle>>(batch[2]);
        const auto& g = std::get<Change<RadioGroupHandle>>(batch[3]);
        const auto& s = std::get<Change<SliderHandle>>(batch[4]);
        const auto& d = std::get<Change<DropdownHandle>>(batch[5]);
        const std::optional<OptionValue> a{{"a"}}, b{{"b"}};
        return t.field == text && t.value == u"new" && t.origin == (accepted ? u"new" : u"old") &&
               r.field == rich && r.value == after && r.origin == (accepted ? after : before) &&
               c.field == box && c.value && c.origin == accepted &&
               g.field == radio && g.value == b && g.origin == (accepted ? b : a) &&
               s.field == slider && s.value == 7 && s.origin == (accepted ? 7 : 3) &&
               d.field == dropdown && d.value == b && d.origin == (accepted ? b : a);
    };
    const auto error = [](const auto& field) { return test::requireValue(field.describe()).error; };
    check(!apply.invoke() && calls == 1 && handed(false), "One call receives every draft with its origin");
    check(error(box) == u"Box rejected" && error(dropdown) == u"Dropdown rejected" && error(text).empty() &&
              error(rich).empty() && error(radio).empty() && error(slider).empty(),
          "Only the refused fields are marked");
    check(test::requireValue(box.describe()).focused, "The first refused field in group order has the focus");
    answer = {};
    check(bool(apply.invoke()) && calls == 2 && handed(false), "A refused batch adopts no draft");
    check(error(box).empty() && error(dropdown).empty(), "Accepting the batch clears the errors");
    check(bool(apply.invoke()) && handed(true), "An accepted batch makes every submitted value an origin");
}

void groupAcceptsSubmittedTextWhileNewerEditsSurvive() {
    Fixture<PlainText> f;
    auto apply = test::requireValue(f.ui->addButton({.id = "apply"}));
    check(bool(f.field.connectSource(f.model.source())), "Connect the text source");
    int calls = 0;
    check(bool(f.ui->connectConfirmation(apply, {f.field}, [&](const auto& changes) {
        check(changes.size() == 1, "One field participates");
        const auto& change = std::get<Change<TextFieldHandle>>(changes.front());
        if (++calls == 1) {
            check(apply.invoke().status == Status::busy, "The running Apply button rejects reentry");
            check(bool(f.field.setValue(u"newer")), "Edit again during submission");
            f.publish(u"source");
            check(change.value == u"submitted" && change.origin == PlainText::first,
                  "Editing and source notifications leave the submitted record intact");
        } else {
            check(change.value == u"newer" && change.origin == u"submitted",
                  "Only the submitted value becomes the next origin");
        }
        return ConfirmationResult{{Status::ok, u"Saved"}, {}};
    })), "Connect Apply");
    check(bool(f.field.setValue(u"submitted")), "Edit the text before Apply");
    const auto saved = apply.invoke();
    check(saved && saved.message == u"Saved" && calls == 1 && f.shows(u"newer"),
          "Apply keeps the callback result and the newer draft");
    check(bool(apply.invoke()) && calls == 2, "Submit the newer draft separately");
    check(bool(f.field.undo()) && f.shows(u"submitted"), "Text undo still reaches the previous draft");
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
    check(!f.ui->stopReason() && reads == Kind::readsBeforeSubscribe,
          "The UI keeps running and the failed source is not read again");
    check(bool(f.field.connectSource(f.model.source())) && f.shows(Kind::first), "The field connects afterwards");
    check(f.field.connectSource(failing).status == Status::failed && !f.ui->stopReason(),
          "A failed replacement keeps the UI running");
    f.publish(Kind::second);
    check(f.shows(Kind::second) && f.model.cancellations == 0 && reads == 2 * Kind::readsBeforeSubscribe,
          "The previous source stays connected");
}

// The slider's policy: a source value outside its range or off its steps is refused with an error.
constexpr std::u16string_view invalidSliderValue = u"Source value is outside the slider's valid values";

void sliderValidatesTheInitialValue() {
    Fixture<Slider> f;
    int reads = 0, subscriptions = 0;
    const auto subscribe = [&](std::function<void()>) {
        ++subscriptions;
        return std::function<void()>([] {});
    };
    const auto diagnostics = f.ui->diagnostics().size();
    const auto refused = f.field.connectSource({[&] { return ++reads, 11; }, subscribe});
    check(refused.status == Status::invalidValue && refused.message == invalidSliderValue,
          "An out-of-range initial value is a usage error");
    check(reads == 1 && subscriptions == 0 && showsError(f, u""), "The refused source changes nothing");
    check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back().find("SliderHandle::connectSource") != std::string::npos,
          "The usage error is reported once");
    const auto removed = f.field.connectSource({[&] {
        check(bool(f.field.remove()), "Removal is accepted inside read");
        return 3;
    }, subscribe});
    check(removed.status == Status::notFound && subscriptions == 0,
          "A component removed by the initial read is not subscribed for");
}

void sliderReadsAgainAfterSubscribing() {
    Fixture<Slider> f;
    const auto changesWhileSubscribing = [&](int next) {
        auto source = f.model.source();
        source.subscribe = [subscribe = source.subscribe, &f, next](std::function<void()> notify) {
            f.model.value = next;
            return subscribe(std::move(notify));
        };
        return source;
    };
    check(bool(f.field.connectSource(changesWhileSubscribing(Slider::second))) && f.shows(Slider::second),
          "A change made between the two reads is shown");
    f.model.value = Slider::first;
    check(bool(f.field.connectSource(changesWhileSubscribing(11))) && showsError(f, invalidSliderValue),
          "A value that became invalid before the second read is shown as an error");
    check(f.field.useLatest().status == Status::invalidValue, "A refused value does not connect the field");
}

void sliderKeepsItsValueOnAnInvalidChange() {
    Fixture<Slider> f;
    Write<Slider> write{f};
    write.answer = {Status::invalidValue, u"Rejected"};
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectImmediate(write.callback())), "Connect an immediate write");
    check(!Slider::tryEdit(f.field) && showsError(f, u"Rejected"), "The field already shows an error");
    f.publish(11);
    check(f.shows(Slider::second) && showsError(f, invalidSliderValue), "The value is kept and the refusal is shown");
    f.publish(-1);
    check(f.shows(Slider::second) && showsError(f, invalidSliderValue), "A second invalid value changes nothing more");
    f.publish(Slider::first);
    check(f.shows(Slider::second) && showsError(f, u"Rejected"), "A valid value restores the earlier error");
}

// A single-line text field takes only valid single-line text from its source; anything else is passed over.
void textSourceValueTheFieldCannotHoldIsPassedOver() {
    Fixture<PlainText> f;
    f.model.value = u"two\nlines";
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(f.shows(u"") && f.field.useLatest().status == Status::invalidValue, "The field has no source value yet");
    f.publish(PlainText::first);
    check(f.shows(PlainText::first), "A valid value is shown");
    f.publish(u"two\nlines");
    check(f.shows(PlainText::first) && !f.conflicted() && showsError(f, u"") && !f.ui->stopReason(),
          "The field keeps the last valid value without an error or a mark");
}

// Text being composed is a draft too: the source does not replace it, and it cannot be confirmed.
void textCompositionHoldsOffTheSource() {
    Fixture<PlainText> f;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectConfirmed([](const auto&) { return Result{}; })), "Connect a write");
    check(bool(f.field.focus()), "The field takes focus");
    detail::access(*f.ui).compositionUpdate(u"x", 1);
    f.publish(PlainText::second);
    check(test::requireValue(f.field.draft()) == PlainText::first, "The source does not replace text under composition");
    check(f.field.confirm().status == Status::busy, "Text under composition cannot be confirmed");
}

// A rich field takes only a value that has a normal form, and takes that form.
void richSourceValueIsNormalizedOrPassedOver() {
    Fixture<RichTextKind> f;
    const RichText pastTheText{u"ab", {{.start = 0, .length = 3, .bold = true, .color = {}}}};
    f.model.value = pastTheText;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(f.shows(RichText{}) && f.field.useLatest().status == Status::invalidValue, "The field has no source value yet");
    f.publish({u"alpha", {{.start = 0, .length = 2, .bold = true, .color = {}},
                          {.start = 2, .length = 3, .bold = true, .color = {}}}});
    check(f.shows(RichTextKind::first) && !f.conflicted(), "A valid value is shown in its normal form");
    f.publish(pastTheText);
    check(f.shows(RichTextKind::first) && !f.conflicted() && showsError(f, u"") && !f.ui->stopReason(),
          "The field keeps the last valid value without an error or a mark");
}

void richCompositionHoldsOffTheSource() {
    Fixture<RichTextKind> f;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectConfirmed([](const auto&) { return Result{}; })), "Connect a write");
    check(bool(f.field.field.focus()), "The field takes focus");
    detail::access(*f.ui).compositionUpdate(u"x", 1);
    f.publish(RichTextKind::second);
    check(test::requireValue(f.field.draft()) == RichTextKind::first, "The source does not replace text under composition");
    check(f.field.confirm().status == Status::busy, "Text under composition cannot be confirmed");
}

void richSourceThrowingOnReadStopsTheUi() {
    Fixture<RichTextKind> f;
    const auto failed = f.field.connectSource({[]() -> RichText { throw std::runtime_error("read failed"); },
                                               [](std::function<void()>) { return std::function<void()>([] {}); }});
    check(failed.status == Status::failed && failed.message == u"Source read failed", "Connecting reports the failure");
    const auto& stop = f.ui->stopReason();
    check(stop && stop->where == "sourceChanged: rich read" && stop->message == "read failed", "The UI stops");
}

void textSourceThrowingOnReadStopsTheUi() {
    Fixture<PlainText> f;
    const auto failed = f.field.connectSource({[]() -> std::u16string { throw std::runtime_error("read failed"); },
                                               [](std::function<void()>) { return std::function<void()>([] {}); }});
    check(failed.status == Status::failed && failed.message == u"Source read failed", "Connecting reports the failure");
    const auto& stop = f.ui->stopReason();
    check(stop && stop->where == "sourceChanged: text read" && stop->message == "read failed", "The UI stops");
}

// The dropdown's policy: a source value that is not an enabled option is accepted but shown as no selection, and the
// field remembers it as the value a draft starts from. These are the values it cannot show: unknown and disabled.
const OptionValue unshowableValues[] = {{"missing"}, {"off"}};

void dropdownShowsNoSelectionForAValueItCannotShow() {
    for (const auto& unshowable : unshowableValues) {
        Fixture<Dropdown> f;
        std::optional<Change<DropdownHandle>> written;
        f.model.value = unshowable;
        check(bool(f.field.connectSource(f.model.source())), "The source connects");
        check(f.shows(std::nullopt) && !f.conflicted() && showsError(f, u""), "No option is selected, without an error");
        check(bool(f.field.connectConfirmed([&](const auto& change) {
            written = change;
            return Result{};
        })), "The value still connects the field");
        check(bool(f.field.confirm()) && written && !written->value && written->origin == unshowable,
              "The field remembers the value it does not show");
    }
}

void dropdownDraftStartsFromTheValueItCannotShow() {
    for (const auto& unshowable : unshowableValues) {
        Fixture<Dropdown> f;
        std::optional<Change<DropdownHandle>> written;
        check(bool(f.field.connectSource(f.model.source())), "The source connects");
        check(bool(f.field.connectConfirmed([&](const auto& change) {
            written = change;
            return Result{};
        })), "Connect a write");
        f.publish(unshowable);
        check(f.shows(std::nullopt) && !f.conflicted() && showsError(f, u""), "A field without a draft shows no selection");
        Dropdown::edit(f.field);
        check(bool(f.field.confirm()) && written && written->value == Dropdown::first && written->origin == unshowable,
              "A draft made over no selection starts from the source value");
    }
}

void dropdownUsesALatestValueItCannotShow() {
    for (const auto& unshowable : unshowableValues) {
        Fixture<Dropdown> f;
        std::optional<Change<DropdownHandle>> written;
        check(bool(f.field.connectSource(f.model.source())), "The source connects");
        check(bool(f.field.connectConfirmed([&](const auto& change) {
            written = change;
            return Result{};
        })), "Connect a write");
        Dropdown::edit(f.field);
        f.publish(unshowable);
        check(f.shows(Dropdown::second) && f.conflicted(), "The draft is kept and marked");
        check(bool(f.field.useLatest()) && f.shows(std::nullopt) && !f.conflicted(), "Using it selects nothing");
        check(bool(f.field.confirm()) && written && !written->value && written->origin == unshowable,
              "The latest value is remembered");
    }
}

// No selection differs from the remembered value, so the field counts it as a draft until the application accepts one.
void dropdownKeepsNoSelectionWhenTheSourceMovesOn() {
    Fixture<Dropdown> f;
    f.model.value = unshowableValues[0];
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    f.publish(Dropdown::first);
    check(f.shows(std::nullopt) && f.conflicted(), "No selection is kept and marked");
    check(bool(f.field.useLatest()) && f.shows(Dropdown::first) && !f.conflicted(), "Using the latest value shows it");
}

// The usage errors of a kind's source connection, and what useLatest says before there is a source.
template <class Kind> struct Refusals;
struct OptionRefusals {
    static constexpr std::string_view source = "An option source requires read and subscribe";
    static constexpr std::string_view latest = "Source is not connected";
};
template <> struct Refusals<Checkbox> {
    static constexpr std::string_view handle = "CheckboxHandle", connect = "connectSource";
    static constexpr std::string_view source = "A boolean source requires read and subscribe";
    static constexpr std::string_view latest = "Source is not connected";
};
template <> struct Refusals<PlainText> {
    static constexpr std::string_view handle = "TextFieldHandle", connect = "connectSource";
    static constexpr std::string_view source = "A text source requires read and subscribe";
    static constexpr std::string_view latest = "Text source is not connected";
};
template <> struct Refusals<RichTextKind> : Refusals<PlainText> {
    static constexpr std::string_view connect = "connectRichSource";
    static constexpr std::string_view source = "A rich text source requires read and subscribe";
};
template <> struct Refusals<RadioGroup> : OptionRefusals {
    static constexpr std::string_view handle = "RadioGroupHandle", connect = "connectSource";
};
template <> struct Refusals<Slider> {
    static constexpr std::string_view handle = "SliderHandle", connect = "connectSource";
    static constexpr std::string_view source = "A numeric source requires read and subscribe";
    static constexpr std::string_view latest = "Source is not connected";
};
template <> struct Refusals<Dropdown> : OptionRefusals {
    static constexpr std::string_view handle = "DropdownHandle", connect = "connectSource";
};
template <> struct Refusals<List> : OptionRefusals {
    static constexpr std::string_view handle = "ListHandle", connect = "connectSource";
};

// Whether a call was refused as a usage error, diagnosed under this operation with this message.
template <class Kind>
bool diagnosed(Fixture<Kind>& f, const Result& result, std::string_view operation, std::string_view message) {
    const auto expected = "Isoduo usageError " + std::string(operation) + ": " + std::string(message);
    return result.status == Status::invalidValue && !f.ui->diagnostics().empty() &&
        f.ui->diagnostics().back() == expected;
}

template <class Kind> void refusesWhatItCannotConnectOrWrite() {
    using Expected = Refusals<Kind>;
    Fixture<Kind> f;
    const auto member = [](std::string_view name) { return std::string(Expected::handle) + "::" + std::string(name); };
    const auto accept = [](const auto&) { return Result{}; };
    check(diagnosed(f, f.field.connectSource({{}, test::ignoreNotifications}), member(Expected::connect), Expected::source),
          "A source without read is refused");
    check(diagnosed(f, f.field.connectSource({[] { return Kind::first; }, {}}), member(Expected::connect), Expected::source),
          "A source without subscribe is refused");
    if constexpr (keepsDraft<Kind>) {
        constexpr std::string_view write = "Provide a write callback for an ungrouped connected source";
        check(diagnosed(f, f.field.connectImmediate(accept), "connectImmediate", write) &&
                  diagnosed(f, f.field.connectConfirmed(accept), "connectConfirmed", write),
              "A write needs a source first");
        check(diagnosed(f, f.field.confirm(), member("confirm"), "No confirmed write is connected"),
              "Nothing to confirm without a confirmed write");
        check(diagnosed(f, f.field.useLatest(), member("useLatest"), Expected::latest), "No latest value without a source");
        check(bool(f.field.connectSource(f.model.source())), "The source connects");
        if constexpr (std::is_same_v<Kind, RichTextKind>) {
            constexpr std::string_view missing = "A write callback is required";
            check(diagnosed(f, f.field.connectImmediate({}), member("connectRichImmediate"), missing) &&
                      diagnosed(f, f.field.connectConfirmed({}), member("connectRichConfirmed"), missing),
                  "An empty write is refused");
        } else {
            check(diagnosed(f, f.field.connectImmediate({}), "connectImmediate", write) &&
                      diagnosed(f, f.field.connectConfirmed({}), "connectConfirmed", write),
                  "An empty write is refused");
        }
    } else {
        constexpr std::string_view write = "A connected source and a write callback are required";
        check(diagnosed(f, f.field.connectImmediate(accept), member("connectImmediate"), write), "A write needs a source first");
        check(bool(f.field.connectSource(f.model.source())), "The source connects");
        check(diagnosed(f, f.field.connectImmediate({}), member("connectImmediate"), write), "An empty write is refused");
    }
    check(f.shows(Kind::first) && !f.ui->stopReason(), "The refusals changed nothing");
}

// A plain and a rich text field each take only their own connections, and say so without a diagnostic.
void textFieldRefusesTheOtherKindOfConnection() {
    auto ui = test::createUi();
    const auto plain = test::requireValue(ui->addTextField({.id = "plain"}));
    const auto rich = test::requireValue(ui->addTextField({.id = "rich", .multiline = true, .rich = true}));
    const auto refused = [](const Result& result, std::u16string_view message) {
        return result.status == Status::notSupported && result.message == message;
    };
    const Source<std::u16string> text{[] { return std::u16string(); }, test::ignoreNotifications};
    const Source<RichText> styled{[] { return RichText{}; }, test::ignoreNotifications};
    const auto accept = [](const auto&) { return Result{}; };
    check(refused(rich.connectSource(text), u"A rich field connects with connect_rich_source") &&
              refused(rich.connectImmediate(accept), u"A rich field connects with connect_rich_immediate") &&
              refused(rich.connectConfirmed(accept), u"A rich field connects with connect_rich_confirmed"),
          "A rich field refuses plain connections");
    check(refused(plain.connectRichSource(styled), u"Not a rich text field") &&
              refused(plain.connectRichImmediate(accept), u"Not a rich text field") &&
              refused(plain.connectRichConfirmed(accept), u"Not a rich text field"),
          "A plain field refuses rich connections");
    check(ui->diagnostics().empty() && !ui->stopReason(), "No diagnostic and no stop");
}

// A source notification starts an operation, whose semantic capture runs snapshot readers. They are application code
// and may remove the notified field; the notification then leaves it alone.
template <class Kind> void notifiedFieldRemovedDuringTheCaptureIsLeftAlone() {
    bool armed = false, removed = false;
    int readsAfterRemoval = 0;  // declared first: the field's reader counts here until the Ui ends
    Fixture<Kind> f;
    auto source = f.model.source();
    source.read = [&removed, &readsAfterRemoval, read = std::move(source.read)] {
        if (removed) ++readsAfterRemoval;
        return read();
    };
    check(bool(f.field.connectSource(std::move(source))), "The source connects");
    const auto reader = test::requireValue(f.ui->addList({.id = "reader", .label = u"Reader"}, {{{"a"}, u"A"}}));
    check(bool(reader.connectSource({[&] {
        if (std::exchange(armed, false)) removed = bool(f.field.remove());
        return std::optional<OptionValue>{{"a"}};
    }, test::ignoreNotifications})), "Connect a snapshot reader that removes the field");
    auto subscription = test::requireValue(f.ui->semantics().subscribe([](const SemanticEvent&) {}));
    armed = true;
    f.publish(Kind::second);
    check(removed && readsAfterRemoval == 0, "The notification does not read the removed field's source");
    check(!f.ui->stopReason() && f.field.describe().status == Status::notFound, "The field is gone and the UI runs");
}

// The field calls the reader it was handed, not a copy: what a stateful reader keeps lasts from one read to the next.
template <class Kind> void statefulReaderKeepsItsStateBetweenReads() {
    std::vector<int> seen;
    Fixture<Kind> f;
    auto source = f.model.source();
    source.read = [&seen, calls = 0, read = std::move(source.read)]() mutable {
        seen.push_back(++calls);
        return read();
    };
    check(bool(f.field.connectSource(std::move(source))), "The source connects");
    f.publish(Kind::second);
    f.publish(Kind::first);
    bool counted = seen.size() >= 3;
    for (std::size_t i = 0; i < seen.size(); ++i) counted = counted && seen[i] == static_cast<int>(i) + 1;
    check(counted, "Each read finds the count the read before it left");
}
// ---- A stored function that replaces itself.
// Arms one call of a source's read or of a write to replace the function that is running, then records whether what that
// function captured was still there when the replacement returned. The check is made from the running function's own
// locals, so a build without AddressSanitizer reports a freed capture too.
struct Replacing {
    bool armed = false, ran = false, survived = false;
    std::function<void()> replace;
    template <class Answer> auto answering(Answer answer) {
        return [this, token = std::make_shared<int>(0), answer](const auto&...) -> Answer {
            if (!std::exchange(armed, false)) return answer;
            Replacing& self = *this;
            const std::weak_ptr<int> capture = token;
            Answer result = answer;
            self.replace();
            self.survived = !capture.expired();
            self.ran = true;
            return result;
        };
    }
    void expectSurvived(const char* what) const {
        check(ran, what);
        check(survived, what);
    }
};
template <class T> Source<T> constantSource(T value) {
    return {[value] { return value; }, test::ignoreNotifications};
}

// A label and a progress bar read on demand, so the first description still shows what the running read answered and the
// next one shows the new source.
void labelReadReplacingItsSource() {
    for (const bool readOnly : {false, true}) {
        Replacing replacing;
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        const auto label = test::requireValue(ui.addLabel({.id = "label", .label = u"Label"}));
        // Made in place: a copy kept by the test would keep the capture alive for the reader.
        const auto read = [&] { return std::function<std::u16string()>(replacing.answering(std::u16string(u"old"))); };
        check(bool(readOnly ? label.connectSource(read())
                            : label.connectSource(Source<std::u16string>{read(), test::ignoreNotifications})), "Connect");
        replacing.replace = [&] {
            check(bool(label.connectSource(constantSource(std::u16string(u"new")))), "Reconnect inside read");
        };
        replacing.armed = true;
        check(test::requireValue(label.describe()).value == u"old", "The read in progress answers");
        replacing.expectSurvived("The label's running read outlives its replacement");
        check(test::requireValue(label.describe()).value == u"new", "The new source takes effect afterwards");
    }
}
void growDisplayFixture(Ui& ui);
void progressReadReplacingItsSource() {
    Replacing replacing;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    const auto progress = test::requireValue(ui.addProgress({.id = "progress", .label = u"Progress"}));
    check(bool(progress.connectSource({replacing.answering(10), test::ignoreNotifications})), "Connect");
    replacing.replace = [&] {
        growDisplayFixture(ui);
        check(bool(progress.connectSource(constantSource(90))), "Reconnect inside read");
    };
    replacing.armed = true;
    check(test::requireValue(progress.describe()).numericValue == 10, "The read in progress answers");
    replacing.expectSurvived("The progress bar's running read outlives its replacement");
    check(test::requireValue(progress.describe()).numericValue == 90, "The new source takes effect afterwards");
}
void growDisplayFixture(Ui& ui) {
    for (int i = 0; i != 32; ++i)
        test::requireValue(ui.addLabel({.id = "extra" + std::to_string(i)}));
}
void displayReadKeepsOriginalInstance() {
    int reads = 0, newReads = 0, cancellations = 0, repaints = 0;
    std::function<void()> obsolete;
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto original = test::requireValue(ui.addLabel({.id = "display"}));
    Result removal;
    Source<std::u16string> source{[&] {
        ++reads;
        growDisplayFixture(ui);
        removal = original.remove();
        return std::u16string(u"before");
    }, [&](std::function<void()> notify) -> std::function<void()> {
        obsolete = std::move(notify);
        return [&] { ++cancellations; };
    }};
    check(bool(original.connectSource(std::move(source))), "connect the original display");
    check(reads == 0, "connecting does not read the display");
    check(original.describe().status == Status::notFound && removal && reads == 1 &&
          cancellations == 1, "one on-demand read can grow the UI and remove its original");
    const auto replacement = test::requireValue(ui.addLabel({.id = "display"}));
    check(bool(replacement.connectSource([&] { ++newReads; return std::u16string(u"after"); })),
          "connect the display reusing the ID");
    detail::access(ui).onInvalidate([&] { ++repaints; });
    obsolete();
    check(original.describe().status == Status::notFound && newReads == 0 && repaints == 0,
          "old handles and notifications cannot reach the replacement");
    check(test::requireValue(replacement.describe()).value == u"after" && newReads == 1,
          "the fresh handle performs one read of the replacement");
    owner.reset();
    check(cancellations == 1, "the original subscription was canceled exactly once");
}
// Every path on which a list reads its source.
void listReadReplacingItsSource() {
    const std::optional<OptionValue> first{{"a"}}, second{{"b"}};
    const std::vector<OptionItem> items{{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}};
    const std::pair<const char*, std::function<void(const ListHandle&)>> paths[] = {
        {"describe", [](const ListHandle& list) {
            const auto shown = test::requireValue(list.describe()).items;
            check(shown.size() == 2 && shown[0].selected && !shown[1].selected,
                  "The current snapshot keeps the selection returned by the running reader");
        }},
        {"select different", [](const ListHandle& list) {
            check(list.select({"b"}).status == Status::busy, "A stale origin cannot start a selection write");
        }},
        {"select same", [](const ListHandle& list) {
            check(list.select({"a"}).status == Status::busy, "A stale origin cannot make selection a no-op");
        }},
        {"keep selected item", [](const ListHandle& list) {
            check(list.setItems({{{"a"}, u"Changed"}, {{"b"}, u"Beta"}}).status == Status::busy,
                  "A stale selection prevents item replacement even when it would stay offered");
        }},
        {"drop selected item", [](const ListHandle& list) {
            check(list.setItems({{{"b"}, u"Beta"}}).status == Status::busy,
                  "A stale selection cannot start a clearing write");
        }},
        {"focus", [](const ListHandle& list) { check(bool(list.focus()), "Focus"); }},
    };
    for (const auto& [name, path] : paths) {
        Replacing replacing;
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        const auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"}, items));
        int oldReads = 0, newReads = 0, readsAtReplacement = 0;
        auto read = [&, answer = replacing.answering(first)] { ++oldReads; return answer(); };
        check(bool(list.connectSource({std::move(read), test::ignoreNotifications})), "Connect");
        int writes = 0;
        std::optional<OptionValue> writtenOrigin;
        check(bool(list.connectImmediate([&](const Change<ListHandle>& change) {
            ++writes;
            writtenOrigin = change.origin;
            return Result{};
        })), "Connect a write");
        replacing.replace = [&] {
            check(bool(list.connectSource({[&] { ++newReads; return second; }, test::ignoreNotifications})),
                  "Reconnect inside read");
            readsAtReplacement = newReads;
        };
        const std::string_view operation = name;
        const bool writeOperation = operation != "describe" && operation != "focus";
        if (writeOperation)
            check(bool(list.focus(operation == "select same" ? *second : *first)), "Place the candidate before the write");
        const auto candidate = test::requireValue(list.describe()).candidate;
        const int readsBeforeOperation = oldReads;
        replacing.armed = true;
        path(list);
        replacing.expectSurvived(name);
        if (writeOperation)
            check(oldReads == readsBeforeOperation + 1 && newReads == readsAtReplacement, "The pending operation does not retry");
        const auto snapshot = test::requireValue(list.describe());
        const auto& shown = snapshot.items;
        check(writes == 0, "The operation did not invoke a writer");
        check(shown.size() == 2 && shown[0].label == u"Alpha" && !shown[0].selected && shown[1].selected,
              "The original items remain and the new source takes effect afterwards");
        if (writeOperation) {
            check(snapshot.candidate == candidate, "The aborted operation leaves the candidate in place");
            check(bool(list.select(*first)) && writes == 1 && writtenOrigin == second,
                  "An independent selection writes once with the replacement source as origin");
        }
    }
}

void listWriterReplacingItsSource() {
    for (const bool accept : {false, true}) {
        auto uiOwner = test::createUi();
        auto& ui = *uiOwner;
        const auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"},
            {{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}, {{"c"}, u"Gamma"}}));
        const std::optional<OptionValue> origin{{"a"}}, desired{{"b"}}, replacement{{"c"}};
        check(bool(list.connectSource(constantSource(origin))), "Connect the original source");
        int writes = 0;
        const Result expected = accept ? Result{} : Result{Status::invalidValue, u"Declined"};
        check(bool(list.connectImmediate([&](const Change<ListHandle>& change) {
            ++writes;
            check(change.field == list && change.origin == origin && change.value == desired, "The writer gets the live origin");
            check(bool(list.connectSource(constantSource(replacement))), "Reconnect inside the writer");
            return expected;
        })), "Connect a write");
        const auto result = ui.semantics().perform({"list", *desired}, Verb::select);
        check(result.status == expected.status && result.message == expected.message && writes == 1,
              "The semantic selection returns the result of its single write");
        const auto shown = test::requireValue(list.describe());
        check(shown.items[2].selected, "The replacement source supplies subsequent selections");
    }
}

// The typed calls that write: select(), which would move the candidate afterwards, and the clearing write of setItems().
void listTypedWritersReplacingTheirSource() {
    const std::optional<OptionValue> first{{"a"}}, second{{"b"}}, third{{"c"}};
    for (const bool clearing : {false, true}) {
        for (const bool accept : {false, true}) {
            auto uiOwner = test::createUi();
            auto& ui = *uiOwner;
            const auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"},
                {{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}, {{"c"}, u"Gamma"}}));
            check(bool(list.connectSource(constantSource(first))), "Connect the original source");
            const std::optional<OptionValue> desired = clearing ? std::nullopt : second;
            const Result expected = accept ? Result{} : Result{Status::invalidValue, u"Declined"};
            std::vector<Change<ListHandle>> written;
            check(bool(list.connectImmediate([&](const Change<ListHandle>& change) {
                written.push_back(change);
                if (written.size() != 1) return Result{};
                check(bool(list.connectSource(constantSource(third))) && bool(list.focus(*third)),
                      "Reconnect and move the candidate inside the writer");
                return expected;
            })), "Connect a write");
            check(bool(list.focus(*first)), "Place the original candidate");
            const auto result = clearing ? list.setItems({{{"b"}, u"Beta"}, {{"c"}, u"Gamma"}}) : list.select(*second);
            check(result.status == expected.status && result.message == expected.message,
                  "The typed call returns the writer's own answer");
            check(written.size() == 1 && written[0].field == list && written[0].origin == first &&
                      written[0].value == desired,
                  "The writer runs once with the origin read before it");
            const auto shown = test::requireValue(list.describe());
            // An accepted clearing write lets the item replacement finish; a declined one leaves the items alone.
            const std::size_t count = clearing && accept ? 2 : 3;
            check(shown.items.size() == count && shown.items.back().selected && shown.candidate == third,
                  "The new connection's selection and candidate remain");
            check(bool(list.select(*second)) && written.size() == 2 && written[1].origin == third,
                  "The next write starts from the new source's selection");
        }
    }
}

// The read that prepares a write fails: the reader throws, which stops the Ui. Nothing is written or read again, and
// another Ui carries on.
void listSelectionReadFailing() {
    const std::optional<OptionValue> first{{"a"}}, second{{"b"}};
    const std::vector<OptionItem> items{{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}};
    struct Path {
        std::string_view site;
        std::function<Result(const ListHandle&)> run;
        std::optional<OptionValue> written;
    };
    const Path paths[] = {
        {"ListHandle::select: read", [](const ListHandle& list) { return list.select({"b"}); }, second},
        {"ListHandle::setItems: read", [](const ListHandle& list) { return list.setItems({{{"b"}, u"Beta"}}); },
         std::nullopt},
    };
    for (const auto& path : paths) {
        auto uiOwner = test::createUi();
        auto& ui = *uiOwner;
        const auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"}, items));
        int reads = 0, writes = 0;
        bool failing = false;
        check(bool(list.connectSource({[&] {
            ++reads;
            if (failing) throw std::runtime_error("read failed");
            return first;
        }, test::ignoreNotifications})), "Connect");
        check(bool(list.connectImmediate([&](const Change<ListHandle>&) { ++writes; return Result{}; })), "Connect a write");
        const int readsBefore = reads;
        failing = true;
        const auto result = path.run(list);
        check(result.status == Status::failed && result.message.empty(), "The call reports the failure");
        const auto& stop = ui.stopReason();
        check(stop && stop->where == path.site && stop->message == "read failed", "The preparing read stops the Ui");
        check(reads == readsBefore + 1 && writes == 0, "The read is not retried and nothing is written");

        auto otherOwner = test::createUi();
        const auto other = test::requireValue(otherOwner->addList({.id = "list", .label = u"List"}, items));
        std::vector<std::optional<OptionValue>> otherWritten;
        check(bool(other.connectSource(constantSource(first))) &&
                  bool(other.connectImmediate([&](const Change<ListHandle>& change) {
                      otherWritten.push_back(change.value);
                      return Result{};
                  })),
              "Connect another list");
        check(bool(path.run(other)) && otherWritten.size() == 1 && otherWritten[0] == path.written,
              "The same operation works in another Ui");
    }
}

void semanticListSelectionKeepsNestedCandidate() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    const auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"},
        {{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}, {{"c"}, u"Gamma"}}));
    const std::optional<OptionValue> oldSelection{{"a"}}, newSelection{{"c"}};
    int beforeReplacement = 0, writes = 0;
    auto read = [&] {
        // The semantic call reads once to resolve the item before it reads the write origin.
        if (beforeReplacement > 0 && --beforeReplacement == 0) {
            check(bool(list.connectSource(constantSource(newSelection))), "Reconnect during the origin read");
            check(bool(list.focus(*newSelection)), "Move the candidate in the nested call");
        }
        return oldSelection;
    };
    check(bool(list.connectSource({read, test::ignoreNotifications})), "Connect the original source");
    check(bool(list.connectImmediate([&](const Change<ListHandle>&) { ++writes; return Result{}; })), "Connect a write");
    check(bool(list.focus(*oldSelection)), "Place the original candidate");
    beforeReplacement = 2;
    check(ui.semantics().perform({"list", OptionValue{"b"}}, Verb::select).status == Status::busy && writes == 0,
          "The semantic selection aborts before writing");
    check(test::requireValue(list.describe()).candidate == newSelection, "The nested candidate remains in effect");
}
// A field keeps what its source last answered, so the answer of a read that replaced the source must not overwrite what
// the new source has given meanwhile. The read runs for the connection and for each notification.
template <class Handle, class Value>
void fieldReadReplacingItsSource(Handle field, Value first, Value second, std::u16string firstShown, std::u16string secondShown,
                                 bool whileConnecting) {
    Replacing replacing;
    std::function<void()> changed;
    replacing.replace = [&] { check(bool(field.connectSource(constantSource(second))), "Reconnect inside read"); };
    replacing.armed = whileConnecting;
    // Named, because cl.exe 19.44 stops with an internal error when this is written inside the connectSource() call.
    const auto subscribe = [&](std::function<void()> notify) {
        changed = std::move(notify);
        return std::function<void()>([] {});
    };
    check(bool(field.connectSource({replacing.answering(first), subscribe})), "Connect");
    if (!whileConnecting) {
        check(test::requireValue(field.describe()).value == firstShown, "The first source shows");
        replacing.armed = true;
        changed();
    }
    replacing.expectSurvived("The field's running read outlives its replacement");
    check(test::requireValue(field.describe()).value == secondShown, "The new source takes effect afterwards");
}
void fieldReadsReplacingTheirSource() {
    const std::vector<OptionItem> items{{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}};
    const std::optional<OptionValue> first{{"a"}}, second{{"b"}};
    for (const bool whileConnecting : {true, false}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        fieldReadReplacingItsSource(test::requireValue(ui.addCheckbox({.id = "box", .label = u"Box"})), true, false,
                                    u"true", u"false", whileConnecting);
        fieldReadReplacingItsSource(test::requireValue(ui.addRadioGroup({.id = "radio", .label = u"Radio"}, items)), first,
                                    second, u"Alpha", u"Beta", whileConnecting);
        fieldReadReplacingItsSource(test::requireValue(ui.addDropdown({.id = "drop", .label = u"Drop"}, items)), first,
                                    second, u"Alpha", u"Beta", whileConnecting);
        fieldReadReplacingItsSource(test::requireValue(ui.addSlider({.id = "slider", .label = u"Slider"}, {0, 100, 5})), 10, 90,
                                    u"10", u"90", whileConnecting);
        fieldReadReplacingItsSource(test::requireValue(ui.addTextField({.id = "text", .label = u"Text"})),
                                    std::u16string(u"old"), std::u16string(u"new"), u"old", u"new", whileConnecting);
        const auto rich = RichTextKind::add(ui, "rich");
        fieldReadReplacingItsSource(rich, RichTextKind::first, RichTextKind::third, u"alpha", u"alpha", whileConnecting);
        check(test::requireValue(rich.draft()) == RichTextKind::third,
              "Even when the text matches, the field keeps the replacement's styles");
    }
}
// What a mutable read keeps between calls stays with it: the function is never copied for a read.
void mutableReadKeepsItsState() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    const auto label = test::requireValue(ui.addLabel({.id = "label", .label = u"Label"}));
    const auto progress = test::requireValue(ui.addProgress({.id = "progress", .label = u"Progress"}));
    const auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"}, {{{"1"}, u"One"}, {{"2"}, u"Two"}}));
    const auto box = test::requireValue(ui.addCheckbox({.id = "box", .label = u"Box"}));
    std::function<void()> changed;
    // Named, because cl.exe 19.44 stops with an internal error when these are written inside the connectSource() call.
    const auto toggle = [on = false]() mutable { return on = !on; };
    const auto subscribe = [&](std::function<void()> notify) {
        changed = std::move(notify);
        return std::function<void()>([] {});
    };
    check(bool(label.connectSource([count = 0]() mutable { return std::u16string(1, static_cast<char16_t>(u'0' + ++count)); })), "Label");
    check(bool(progress.connectSource({[count = 0]() mutable { return ++count; }, test::ignoreNotifications})), "Progress");
    check(bool(list.connectSource({[count = 0]() mutable { return std::optional<OptionValue>{{std::to_string(++count)}}; },
                                   test::ignoreNotifications})), "List");
    check(bool(box.connectSource({toggle, subscribe})), "Checkbox");
    const auto labelFirst = test::requireValue(label.describe()).value;
    const auto progressFirst = test::requireValue(progress.describe()).numericValue;
    check(test::requireValue(label.describe()).value != labelFirst, "A label's read continues from its last call");
    check(test::requireValue(progress.describe()).numericValue != progressFirst, "A progress bar's read continues");
    const auto listFirst = test::requireValue(list.describe()).value;
    check(listFirst != test::requireValue(list.describe()).value, "A list's read continues");
    const auto boxFirst = test::requireValue(box.describe()).value;
    changed();
    check(test::requireValue(box.describe()).value != boxFirst, "A field's read continues");
}

// A write that connects another write of the same timing: the running one finishes with its captures, and the next
// change goes to the new one.
template <class Handle, class ChangeType, class SourceType, class Edit>
void writeReplacingItself(const char* name, Handle field, SourceType source, bool immediate, Edit edit) {
    Replacing replacing;
    int later = 0;
    const auto connect = [&](std::function<Result(const ChangeType&)> write) {
        if constexpr (std::is_same_v<ChangeType, Change<TextFieldHandle, RichText>>)
            return immediate ? field.connectRichImmediate(std::move(write)) : field.connectRichConfirmed(std::move(write));
        else if constexpr (requires { field.connectConfirmed(write); })
            return immediate ? field.connectImmediate(std::move(write)) : field.connectConfirmed(std::move(write));
        else return field.connectImmediate(std::move(write));
    };
    if constexpr (std::is_same_v<ChangeType, Change<TextFieldHandle, RichText>>)
        check(bool(field.connectRichSource(std::move(source))), "Connect");
    else check(bool(field.connectSource(std::move(source))), "Connect");
    check(bool(connect(replacing.answering(Result{}))), "Connect a write");
    replacing.replace = [&] {
        check(bool(connect([&](const ChangeType&) { ++later; return Result{}; })), "Reconnect inside write");
    };
    replacing.armed = true;
    edit(true);
    replacing.expectSurvived(name);
    check(later == 0, "The write in progress is the old one");
    edit(false);
    check(later == 1, "The new write takes the next change");
}
void writesReplacingThemselves() {
    const std::vector<OptionItem> items{{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}};
    const std::optional<OptionValue> first{{"a"}};
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    int next = 0;
    const auto add = [&](auto make) { return test::requireValue(make("field" + std::to_string(++next))); };
    for (const bool immediate : {true, false}) {
        const auto done = [immediate](const auto& field) {
            if (!immediate) check(bool(field.confirm()), "Confirm");
        };
        const auto box = add([&](std::string id) { return ui.addCheckbox({.id = id, .label = u"Box"}); });
        writeReplacingItself<CheckboxHandle, Change<CheckboxHandle>>("checkbox write", box, constantSource(false), immediate,
            [&](bool) { check(bool(box.toggle()), "Toggle"); done(box); });
        const auto radio = add([&](std::string id) { return ui.addRadioGroup({.id = id, .label = u"Radio"}, items); });
        writeReplacingItself<RadioGroupHandle, Change<RadioGroupHandle>>("radio write", radio, constantSource(first), immediate,
            [&](bool one) { check(bool(radio.select({one ? "b" : "a"})), "Select"); done(radio); });
        const auto drop = add([&](std::string id) { return ui.addDropdown({.id = id, .label = u"Drop"}, items); });
        writeReplacingItself<DropdownHandle, Change<DropdownHandle>>("dropdown write", drop, constantSource(first), immediate,
            [&](bool one) { check(bool(drop.select({one ? "b" : "a"})), "Select"); done(drop); });
        const auto slider = add([&](std::string id) { return ui.addSlider({.id = id, .label = u"Slider"}, {0, 100, 5}); });
        writeReplacingItself<SliderHandle, Change<SliderHandle>>("slider write", slider, constantSource(10), immediate,
            [&](bool one) { check(bool(slider.setValue(one ? 20 : 30)), "Set"); done(slider); });
        const auto text = add([&](std::string id) { return ui.addTextField({.id = id, .label = u"Text"}); });
        writeReplacingItself<TextFieldHandle, Change<TextFieldHandle>>("text write", text, constantSource(std::u16string(u"old")),
            immediate, [&](bool one) { check(bool(text.setValue(one ? u"one" : u"two")), "Set"); done(text); });
        const auto rich = add([&](std::string id) {
            return ui.addTextField({.id = id, .label = u"Rich", .multiline = true, .rich = true});
        });
        writeReplacingItself<TextFieldHandle, Change<TextFieldHandle, RichText>>("rich write", rich,
            constantSource(RichText{u"old", {}}), immediate,
            [&](bool one) { check(bool(rich.setValue(one ? u"one" : u"two")), "Set"); done(rich); });
    }
    // A list only writes immediately.
    const auto list = add([&](std::string id) { return ui.addList({.id = id, .label = u"List"}, items); });
    writeReplacingItself<ListHandle, Change<ListHandle>>("list write", list, constantSource(first), true,
        [&](bool) { check(bool(list.select({"b"})), "Select"); });
}

// ---- A connection that took effect asks for a repaint, since nothing else shows its value.
template <class Kind> void connectingAsksForARepaint() {
    using Value = typename Kind::Value;
    const auto ui = test::createUi();
    const auto component = Kind::add(*ui);
    int repaints = 0;
    detail::access(*ui).onInvalidate([&] { ++repaints; });
    const auto asksOnce = [&](const Result& result, const char* what) {
        check(bool(result), what);
        check(std::exchange(repaints, 0) == 1, what);
    };
    const auto asksNothing = [&](const Result& result, Status status, const char* what) {
        check(result.status == status, what);
        check(std::exchange(repaints, 0) == 0, what);
    };
    const auto read = [](Value value) { return std::function<Value()>([value] { return value; }); };
    // A label also takes a read function alone; the forms replace each other.
    constexpr bool readAlone = requires { component.connectSource(read(Kind::first)); };
    asksOnce(component.connectSource(constantSource<Value>(Kind::first)), "Connecting a source asks for one repaint");
    asksOnce(component.connectSource(constantSource<Value>(Kind::second)), "Replacing a source asks for one repaint");
    if constexpr (readAlone) {
        asksOnce(component.connectSource(read(Kind::first)), "A read function that replaces a source asks for one repaint");
        asksOnce(component.connectSource(read(Kind::second)), "A read function that replaces another asks for one repaint");
        asksNothing(component.connectSource(std::function<Value()>{}), Status::invalidValue, "A refused read function asks for none");
    }
    asksNothing(component.connectSource(Source<Value>{}), Status::invalidValue, "A refused source asks for none");
    const Source<Value> failing{read(Kind::first), [](std::function<void()>) -> std::function<void()> {
        throw std::runtime_error("subscribe");
    }};
    asksNothing(component.connectSource(failing), Status::failed, "A failed subscription asks for none");
    check(Kind::shown(test::requireValue(component.describe())) == Kind::second, "The earlier connection still shows");
    // A cancel that throws stops the UI, which paints no more.
    for (const bool alone : {false, true}) {
        if (alone && !readAlone) continue;
        const auto stopping = test::createUi();
        const auto last = Kind::add(*stopping);
        const Source<Value> uncancellable{read(Kind::first), [](std::function<void()>) {
            return std::function<void()>([] { throw std::runtime_error("cancel"); });
        }};
        check(bool(last.connectSource(uncancellable)), "Connect a source whose cancel throws");
        detail::access(*stopping).onInvalidate([&] { ++repaints; });
        Result result;
        if constexpr (readAlone) if (alone) result = last.connectSource(read(Kind::second));
        if (!alone) result = last.connectSource(constantSource<Value>(Kind::second));
        asksNothing(result, Status::failed, "A replacement that stopped the UI asks for none");
        check(bool(stopping->stopReason()), "The throwing cancel stops the UI");
    }
}

// ---- A source connected while another one is being connected to the same component.
// A source that counts its subscriptions and runs application code from any of its functions.
template <class Value> struct NestingSource {
    Value value;
    int reads = 0, subscribed = 0, cancelled = 0;
    std::function<void()> changed{}, onSubscribe{}, onCancel{};
    std::function<void(int)> onRead{};  // told which read this is, from 1
    Source<Value> source() {
        return {[this] {
                    ++reads;
                    if (onRead) onRead(reads);
                    return value;
                },
                [this](std::function<void()> notify) {
                    if (onSubscribe) onSubscribe();
                    changed = std::move(notify);
                    ++subscribed;
                    return std::function<void()>([this] {
                        ++cancelled;
                        if (onCancel) onCancel();
                    });
                }};
    }
    int live() const { return subscribed - cancelled; }
};
template <class Kind> constexpr int readsWhileConnecting() {
    if constexpr (requires { Kind::readsWhileConnecting; }) return Kind::readsWhileConnecting;
    else return Kind::readsBeforeSubscribe + 1;
}

// Without semantic subscribers, a snapshot reads labels, progress and lists on demand. A list also
// reads on installation and notification, like the fields that keep a draft.
template <class Kind> void sourceReadsAndRepaints() {
    constexpr int onConnect = readsWhileConnecting<Kind>();
    constexpr int onDescribe = keepsDraft<Kind> ? 0 : 1;
    constexpr int onNotify = onConnect == 0 ? 0 : 1;
    NestingSource<typename Kind::Value> first{Kind::first}, second{Kind::second};
    int repaints = 0, writes = 0;
    auto ui = test::createUi();
    const auto component = Kind::add(*ui);
    detail::access(*ui).onInvalidate([&] { ++repaints; });
    const auto expectSnapshot = [&](const auto& source) {
        const int before = source.reads;
        check(Kind::shown(test::requireValue(component.describe())) == source.value, "The current value is shown");
        check(source.reads == before + onDescribe && repaints == 0, "A snapshot reads only on demand and never repaints");
    };
    check(bool(component.connectSource(first.source())), "Connect the first source");
    check(first.reads == onConnect && std::exchange(repaints, 0) == 1, "Initial reads and one repaint");
    expectSnapshot(first);
    constexpr bool writable = requires { Kind::immediateWriteSite; };
    if constexpr (writable) {
        check(bool(component.connectImmediate([&](const auto&) { ++writes; return Result{}; })), "Connect a writer");
        repaints = 0;
    }
    const int previousReads = first.reads;
    check(bool(component.connectSource(second.source())), "Replace the source");
    check(first.cancelled == 1 && second.live() == 1, "Only the replacement stays subscribed");
    check(second.reads == onConnect && std::exchange(repaints, 0) == 1, "Replacement reads and one repaint");
    expectSnapshot(second);

    const int before = second.reads;
    second.value = Kind::first;
    second.changed();
    check(second.reads == before + onNotify && std::exchange(repaints, 0) == 1, "Notification reads and one repaint");
    expectSnapshot(second);
    check(first.reads == previousReads, "Replacement and refresh leave the old reader alone");
    if constexpr (writable) {
        check(writes == 0, "Source updates never invoke the writer");
        Kind::edit(component);
        check(writes == 1, "The next edit still uses the independently connected writer");
    }
    ui.reset();
    check(first.cancelled == 1 && second.cancelled == 1, "Each subscription ends once");
}

void notificationDisplacedDuringSemanticCapture() {
    NestingSource<bool> original{false}, replacement{true};
    bool armed = false;
    Result nested;
    int repaints = 0;
    Fixture<Checkbox> f;
    check(bool(f.field.connectSource(original.source())), "Connect the original source");
    const auto reader = test::requireValue(f.ui->addLabel({.id = "reader", .label = u"Reader"}));
    check(bool(reader.connectSource([&] {
        if (std::exchange(armed, false)) nested = f.field.connectSource(replacement.source());
        return std::u16string(u"Reader");
    })), "Connect a snapshot reader that replaces the source");
    auto subscription = test::requireValue(f.ui->semantics().subscribe([](const SemanticEvent&) {}));
    detail::access(*f.ui).onInvalidate([&] { ++repaints; });
    armed = true;
    original.changed();
    check(!armed && bool(nested) && replacement.live() == 1, "Semantic capture installs the replacement");
    check(replacement.reads == 1 && repaints == 1, "Only the nested installation reads and repaints");
    check(f.shows(true), "The replacement value is shown");
}

void writerCompletesAcrossSourceReplacement() {
    for (const bool accepts : {true, false}) {
        NestingSource<bool> original{true}, replacement{true};
        Fixture<Checkbox> f;
        std::vector<Change<CheckboxHandle>> written;
        Result nested;
        check(bool(f.field.connectSource(original.source())), "Connect the original source");
        check(bool(f.field.connectImmediate([&](const Change<CheckboxHandle>& change) {
            written.push_back(change);
            if (written.size() != 1) return Result{};
            nested = f.field.connectSource(replacement.source());
            return accepts ? Result{} : Result{Status::invalidValue, u"Writer refused"};
        })), "Connect a writer that replaces its source");
        const auto result = f.field.toggle();
        check(bool(nested) && original.live() == 0 && replacement.live() == 1, "The new source stays current");
        check(result.status == (accepts ? Status::ok : Status::invalidValue) &&
              result.message == (accepts ? u"" : u"Writer refused"), "Return the original writer result");
        check(written.size() == 1 && written.front().origin && !written.front().value,
              "The original change is written once");
        check(showsError(f, u""), "The displaced write does not set a validation error");
        check(bool(f.field.toggle()) && written.size() == 2 && written.back().origin,
              "The displaced write does not replace the current origin");
    }
}

// The same for a text field, which has its own submit path. The new source holds a third value, so a result of the
// displaced write that reached the field would show.
template <class Kind> void textWriterCompletesAcrossSourceReplacement(const typename Kind::Value& third) {
    for (const bool accepts : {true, false}) {
        NestingSource<typename Kind::Value> original{Kind::first}, replacement{third};
        Fixture<Kind> f;
        std::vector<Record<Kind>> written;
        Result nested;
        check(bool(f.field.connectSource(original.source())), "Connect the original source");
        check(bool(f.field.connectImmediate([&](const Record<Kind>& change) {
            written.push_back(change);
            if (written.size() != 1) return Result{};
            nested = f.field.connectSource(replacement.source());
            check(change.value == Kind::second && change.origin == Kind::first,
                  "The running writer keeps its change record across the reconnection");
            return accepts ? Result{} : Result{Status::invalidValue, u"Writer refused"};
        })), "Connect a writer that replaces its source");
        const auto result = Kind::tryEdit(f.field);
        check(bool(nested) && original.live() == 0 && replacement.live() == 1, "The new source stays current");
        check(result.status == (accepts ? Status::ok : Status::invalidValue) &&
              result.message == (accepts ? u"" : u"Writer refused"), "Return the original writer result");
        check(written.size() == 1 && written.front().value == Kind::second && written.front().origin == Kind::first,
              "The original change is written once");
        check(showsError(f, u""), "The displaced write does not set a validation error");
        check(f.shows(Kind::second) && f.conflicted(), "The draft stays unaccepted against the new source's value");
        check(bool(f.field.useLatest()) && f.shows(third) && !f.conflicted(), "The new source supplies the latest value");
        check(bool(Kind::tryEdit(f.field)) && written.size() == 2 && written.back().origin == third,
              "The next write starts from the new source's value");
    }
}

void cancellationRemovingTheFieldSkipsRefresh() {
    NestingSource<bool> first{true}, second{false}, replacement{true};
    int repaints = 0, writes = 0, repaintsAfterRemoval = -1;
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto original = Checkbox::add(ui);
    detail::access(ui).onInvalidate([&] { ++repaints; });
    check(bool(original.connectSource(first.source())), "Connect the original source");
    first.onCancel = [&] {
        check(bool(original.remove()), "Remove the field from the displaced source's cancellation");
        repaintsAfterRemoval = repaints;
        first.changed();
        second.changed();
    };
    second.onCancel = [&] {
        check(repaints == repaintsAfterRemoval, "No source repaint intervenes before cancellation");
    };
    const auto installed = original.connectSource(second.source());
    check(bool(installed) && first.cancelled == 1 && second.cancelled == 1,
          "Replacement remains successful and both subscriptions cancel once");
    check(first.reads == 1 && second.reads == 0, "Cancellation retires the field before its post-installation read");
    const auto fresh = Checkbox::add(ui);
    check(bool(fresh.connectSource(replacement.source())), "Connect the same-identifier replacement");
    check(bool(fresh.connectImmediate([&](const auto&) { ++writes; return Result{}; })), "Connect its writer");
    const auto before = repaints;
    first.changed();
    second.changed();
    check(first.reads == 1 && second.reads == 0 && replacement.reads == 1 &&
          repaints == before && writes == 0 && test::requireValue(fresh.draft()),
          "Neither retired notification reaches the replacement");
}

void stoppedFieldConnectionEndsAtTeardown() {
    NestingSource<bool> model{true};
    int repaints = 0;
    Fixture<Checkbox> f;
    check(bool(f.field.connectSource(model.source())), "Install a field source");
    detail::access(*f.ui).onInvalidate([&] { ++repaints; });
    model.onRead = [](int) { throw std::runtime_error("field read failed"); };
    model.changed();
    check(bool(f.ui->stopReason()) && model.cancelled == 0, "A throwing field read stops the UI");
    const int reads = model.reads, beforeRepaints = repaints;
    model.changed();
    f.ui.reset();
    model.changed();
    check(model.reads == reads && repaints == beforeRepaints && model.cancelled == 1,
          "Stop and teardown suppress notifications and cancel the subscription once");
}

template <class Kind> void fieldNotificationRequiresCurrentInstallation() {
    int reads = 0;
    int repaints = 0;
    int cancellations = 0;
    int writes = 0;
    bool earlyDidWork = false, cancellationDidWork = false;
    std::vector<std::function<void()>> notifications;
    using Value = typename Kind::Value;
    Value first = Kind::first, second = Kind::second;
    const auto didWork = [&](const auto& notify) {
        const int beforeReads = reads, beforeRepaints = repaints, beforeWrites = writes;
        notify();
        return reads != beforeReads || repaints != beforeRepaints || writes != beforeWrites;
    };
    const auto source = [&](Value& value) -> Source<Value> {
        return {[&, model = &value] { ++reads; return *model; }, [&](std::function<void()> notify) {
            earlyDidWork |= didWork(notify);
            notifications.push_back(notify);
            return [&, notify] {
                ++cancellations;
                cancellationDidWork |= didWork(notify);
            };
        }};
    };
    const auto a = source(first);
    Fixture<Kind> f;
    detail::access(*f.ui).onInvalidate([&] { ++repaints; });
    check(bool(f.field.connectSource(a)), "Install A");
    check(bool(f.field.connectImmediate([&](const auto&) { ++writes; return Result{}; })), "Connect a writer");
    check(bool(f.field.connectSource(source(second))), "Install B");
    check(!earlyDidWork, "An early field notification does no work");
    check(!cancellationDidWork, "A cancellation-time field notification does no work");
    check(!didWork(notifications[0]), "A displaced notification does no work");
    check(bool(f.field.connectSource(a)), "Reinstall A");
    check(!didWork(notifications[0]), "The first installation of A stays displaced");
    check(!didWork(notifications[1]), "The installation of B stays displaced");
    check(f.shows(Kind::first), "Ignored notifications leave the installed value intact");
    first = Kind::second;
    const int beforeReads = reads, beforeRepaints = repaints;
    notifications[2]();
    check(reads == beforeReads + 1 && repaints == beforeRepaints + 1 && writes == 0,
          "A current notification reads and repaints without writing");
    check(f.shows(Kind::second), "The current notification updates the field");
    f.ui.reset();
    check(cancellations == 3 && !cancellationDidWork, "Each installation is cancelled once without notifying");
}

template <class Kind> void notificationRequiresCurrentInstallation() {
    int repaints = 0;
    int reads = 0;
    int cancellations = 0;
    int earlyRepaints = 0;
    int cancellationRepaints = 0;
    auto ui = test::createUi();
    const auto component = Kind::add(*ui);
    detail::access(*ui).onInvalidate([&] { ++repaints; });
    std::vector<std::function<void()>> notifications;
    const auto source = [&](typename Kind::Value value) -> Source<typename Kind::Value> {
        return {[&, value] { ++reads; return value; }, [&](std::function<void()> notify) {
            const int before = repaints;
            notify();
            earlyRepaints += repaints - before;
            notifications.push_back(notify);
            return [&, notify] {
                ++cancellations;
                const int beforeCancel = repaints;
                notify();
                cancellationRepaints += repaints - beforeCancel;
            };
        }};
    };
    const auto first = source(Kind::first);
    check(bool(component.connectSource(first)), "Install A");
    check(earlyRepaints == 0 && reads == 0, "A notification before installation does no work");
    check(bool(component.connectSource(source(Kind::second))), "Install B");
    check(bool(component.connectSource(first)), "Install A again");
    check(earlyRepaints == 0 && cancellationRepaints == 0, "Notifications during subscription and cancellation do no work");
    check(repaints == 3 && reads == 0 && cancellations == 2, "Only the installations ask for repaint");
    notifications[0]();
    notifications[1]();
    check(repaints == 3 && reads == 0, "Earlier installations cannot notify");
    notifications[2]();
    check(repaints == 4 && reads == 0, "The current notification requests repaint without reading");
    check(Kind::shown(test::requireValue(component.describe())) == Kind::first && reads == 1, "The latest source reads on demand");
    reads = 0;
    const auto trigger = test::requireValue(ui->addButton({.id = "remove", .label = u"Remove"}));
    check(bool(trigger.bind([&] {
        check(bool(component.remove()), "Accept component removal");
        const int before = repaints;
        notifications[2]();
        check(repaints == before && reads == 0 && cancellations == 2, "Pending removal ignores notifications before cancellation");
        return Result{};
    })), "Connect removal action");
    check(bool(trigger.invoke()), "Finish component removal");
    check(cancellations == 3, "Removal cancels the latest subscription once");
    const auto replacement = Kind::add(*ui);
    check(bool(replacement.connectSource(source(Kind::second))), "Connect the replacement component");
    const int afterRemoval = repaints;
    notifications[2]();
    check(repaints == afterRemoval && reads == 0, "A notification cannot reach a reused component ID");
    ui.reset();
    notifications[3]();
    check(cancellations == 4 && repaints == afterRemoval && reads == 0,
          "Shutdown cancels only the replacement and retires its notification");
}

void stoppedLabelConnectionEndsAtTeardown() {
    int repaints = 0;
    int cancellations = 0;
    std::function<void()> notification;
    const std::function<void()> cancel = [&] {
        ++cancellations;
        notification();
    };
    Source<std::u16string> source;
    source.read = []() -> std::u16string { throw std::runtime_error("label read failed"); };
    source.subscribe = [&](std::function<void()> changed) {
        notification = std::move(changed);
        return cancel;
    };
    auto ui = test::createUi();
    const auto label = ShownLabel::add(*ui);
    check(bool(label.connectSource(std::move(source))), "Subscribe to an on-demand reader");
    detail::access(*ui).onInvalidate([&] { ++repaints; });
    check(label.describe().status == Status::failed && ui->stopReason(), "A throwing read stops the UI");
    const int afterStop = repaints;
    notification();
    check(repaints == afterStop && cancellations == 0, "A stopped label ignores notifications");
    ui.reset();
    notification();
    check(repaints == afterStop && cancellations == 1, "Teardown cancels a stopped label's subscription once");
}

void labelSwitchesBetweenReaderAndSubscription() {
    NestingSource<std::u16string> model{u"subscribed"};
    int reads = 0, repaints = 0;
    auto ui = test::createUi();
    const auto label = ShownLabel::add(*ui);
    detail::access(*ui).onInvalidate([&] { ++repaints; });
    const auto read = [&] { ++reads; return std::u16string(u"bare"); };
    check(bool(label.connectSource(read)) && reads == 0 && std::exchange(repaints, 0) == 1,
          "A bare reader initially requests a repaint without reading");
    check(test::requireValue(label.describe()).value == u"bare" && reads == 1, "The snapshot runs the bare reader");
    check(bool(label.connectSource(model.source())) && model.reads == 0 && std::exchange(repaints, 0) == 1,
          "Switching to a subscription requests a repaint without reading");
    check(test::requireValue(label.describe()).value == u"subscribed" && model.reads == 1 && reads == 1,
          "The snapshot now reads the subscribed source alone");
    check(bool(label.connectSource(read)) && model.cancelled == 1 && reads == 1 && std::exchange(repaints, 0) == 1,
          "Switching back cancels the subscription and requests a repaint without reading");
    check(test::requireValue(label.describe()).value == u"bare" && reads == 2 && model.reads == 1,
          "Only the bare reader supplies the next answer");
    ui.reset();
    check(model.cancelled == 1, "Shutdown leaves the cancelled subscription alone");
}

void richSourceEndsAtRemoval() {
    NestingSource<RichText> old{RichTextKind::first}, current{RichTextKind::second};
    int repaints = 0;
    auto ui = test::createUi();
    const auto field = RichTextKind::add(*ui);
    const auto trigger = test::requireValue(ui->addButton({.id = "remove", .label = u"Remove"}));
    check(bool(field.connectSource(old.source())), "Connect the original rich text source");
    detail::access(*ui).onInvalidate([&] { ++repaints; });
    check(bool(trigger.bind([&] {
        const auto removed = field.remove();
        if (!removed) return removed;
        repaints = 0;
        old.changed();
        check(old.reads == 1 && repaints == 0 && old.cancelled == 0,
              "A pending removal ignores notifications before cancelling the subscription");
        return Result{};
    })), "Remove the field during an application callback");
    check(bool(trigger.invoke()) && old.cancelled == 1, "The safe point cancels the original subscription once");

    const auto replacement = RichTextKind::add(*ui);
    check(bool(replacement.connectSource(current.source())), "Connect the new field with the same ID");
    current.value = RichTextKind::third;
    repaints = 0;
    old.changed();
    check(old.reads == 1 && current.reads == 1 && repaints == 0, "The saved notification reaches neither field");
    check(test::requireValue(replacement.draft()) == RichTextKind::second, "The replacement still shows its initial value");
    current.changed();
    check(current.reads == 2 && repaints == 1 && test::requireValue(replacement.draft()) == RichTextKind::third,
          "The replacement follows its own notifications, including styles");
    ui.reset();
    check(old.cancelled == 1 && current.cancelled == 1, "Shutdown cancels only the replacement");
}

enum class NestedIn { capture, subscribe, cancel, read };
// One rule for every component: what is installed last stays. The connection in progress installs its source once its
// subscribe has returned, so it replaces one connected before that; one connected while it cancels the earlier source or
// reads its own replaces it. Both calls succeed, and only the source that stays keeps a subscription.
template <class Kind> void sourceConnectedWhileAnotherConnects(NestedIn where, int read = 0) {
    using Value = typename Kind::Value;
    NestingSource<Value> earlier{Kind::first}, outer{Kind::first}, inner{Kind::second};  // they outlive the Ui
    const std::string context = std::string("nested in ") +
        (where == NestedIn::capture ? "capture" : where == NestedIn::subscribe ? "subscribe" : where == NestedIn::cancel ? "cancel" : "read ") +
        (read ? std::to_string(read) : "");
    const auto expect = [&](bool condition, const char* what) { check(condition, (context + ": " + what).c_str()); };
    {
        bool capturing = false;
        std::function<void()> nest;
        const auto ui = test::createUi();
        const auto component = Kind::add(*ui);
        // A semantic subscriber makes each operation describe every component first, which reads this label.
        const auto label = test::requireValue(ui->addLabel({.id = "read by the capture"}));
        const auto shows = [&](const Value& value) { return Kind::shown(test::requireValue(component.describe())) == value; };
        check(bool(component.connectSource(earlier.source())), "The earlier source connects");
        int nested = 0;
        Result innerResult{Status::failed, {}};
        nest = [&] {
            if (nested++ == 0) innerResult = component.connectSource(inner.source());
        };
        std::optional<Subscription> events;
        if (where == NestedIn::capture) {
            check(bool(label.connectSource([&] {
                if (std::exchange(capturing, false)) nest();
                return std::u16string();
            })), "Connect the label");
            events = test::requireValue(ui->semantics().subscribe([](const SemanticEvent&) {}));
            capturing = true;
        }
        if (where == NestedIn::subscribe) outer.onSubscribe = nest;
        if (where == NestedIn::cancel) earlier.onCancel = nest;
        if (where == NestedIn::read) outer.onRead = [&](int index) { if (index == read) nest(); };
        const auto outerResult = component.connectSource(outer.source());
        expect(nested == 1, "the inner connection was made");
        expect(bool(innerResult), "the inner call succeeds");
        expect(bool(outerResult), "the outer call succeeds");
        const bool innerStays = where == NestedIn::cancel || where == NestedIn::read;
        auto& stays = innerStays ? inner : outer;
        auto& leaves = innerStays ? outer : inner;
        expect(shows(stays.value), innerStays ? "the inner source stays" : "the outer source stays");
        expect(stays.live() == 1 && leaves.live() == 0 && earlier.live() == 0, "only the source that stays is subscribed");
        std::swap(stays.value, leaves.value);
        if (leaves.changed) leaves.changed();
        stays.changed();
        expect(shows(stays.value), "the component follows the source that stays");
    }
    expect(earlier.live() == 0 && outer.live() == 0 && inner.live() == 0, "no subscription outlives the Ui");
    expect(earlier.cancelled <= 1 && outer.cancelled <= 1 && inner.cancelled <= 1, "no subscription is cancelled twice");
}
template <class Kind> void sourcesConnectedInsideAConnection() {
    std::string failures;  // every place is tried, so a failure shows which places differ
    const auto attempt = [&](NestedIn where, int read = 0) {
        try { sourceConnectedWhileAnotherConnects<Kind>(where, read); }
        catch (const std::exception& e) { failures += std::string(e.what()) + "; "; }
    };
    attempt(NestedIn::capture);
    attempt(NestedIn::subscribe);
    attempt(NestedIn::cancel);
    for (int read = 1; read <= readsWhileConnecting<Kind>(); ++read) attempt(NestedIn::read, read);
    check(failures.empty(), failures.c_str());
}
// A failure must preserve the connection in effect when the subscription throws, even if it changed
// since the outer call began.
template <class Kind> void oneSubscriptionFailsDuringReplacement() {
    using Value = typename Kind::Value;
    for (const bool innerFails : {false, true}) {
        NestingSource<Value> original{Kind::first}, outer{Kind::second}, inner{Kind::second};
        int repaints = 0;
        auto ui = test::createUi();
        const auto component = Kind::add(*ui);
        check(bool(component.connectSource(original.source())), "Install the original source");
        detail::access(*ui).onInvalidate([&] { ++repaints; });
        Result nested;
        inner.onSubscribe = [&] { if (innerFails) throw std::runtime_error("inner subscribe"); };
        outer.onSubscribe = [&] {
            nested = component.connectSource(inner.source());
            if (!innerFails) throw std::runtime_error("outer subscribe");
        };
        const auto result = component.connectSource(outer.source());
        check(innerFails ? nested.status == Status::failed && bool(result)
                         : bool(nested) && result.status == Status::failed,
              "Only the call whose subscription threw fails");
        auto& active = innerFails ? outer : inner;
        auto& failed = innerFails ? inner : outer;
        check(!ui->stopReason() && original.cancelled == 1 && active.live() == 1 && failed.cancelled == 0,
              "The successful installation stays connected and the UI keeps running");
        check(std::exchange(repaints, 0) == 1 && Kind::shown(test::requireValue(component.describe())) == Kind::second,
              "Only the successful installation repaints and supplies the value");
        active.value = Kind::first;
        active.changed();
        check(repaints == 1 && Kind::shown(test::requireValue(component.describe())) == Kind::first,
              "The installed source still drives updates after the failure");
        ui.reset();
        check(original.cancelled == 1 && active.cancelled == 1 && failed.cancelled == 0,
              "Only successful subscriptions need cancellation, once each");
    }
}

// A slider also refuses an initial value it cannot hold. The refusal is the outer call's own, and the source connected
// meanwhile stays; one that did not connect takes nothing from the outer call.
void sliderInitialReadConnectingAnotherSource() {
    for (const bool innerFails : {false, true}) {
        NestingSource<int> outer{innerFails ? Slider::first : 11}, inner{Slider::second};
        Fixture<Slider> f;
        inner.onSubscribe = [&] { if (innerFails) throw std::runtime_error("subscribe"); };
        Result innerResult;
        outer.onRead = [&](int index) { if (index == 1) innerResult = f.field.connectSource(inner.source()); };
        const auto diagnostics = f.ui->diagnostics().size();
        const auto outerResult = f.field.connectSource(outer.source());
        if (innerFails) {
            check(innerResult.status == Status::failed && bool(outerResult), "Only the inner connection fails");
            check(f.shows(Slider::first) && outer.live() == 1 && inner.live() == 0, "The outer source connects");
        } else {
            check(bool(innerResult) && outerResult.status == Status::invalidValue && outerResult.message == invalidSliderValue,
                  "The outer call still reports its unusable value");
            check(f.ui->diagnostics().size() == diagnostics + 1, "The usage error is reported once");
            check(f.shows(Slider::second) && outer.subscribed == 0 && inner.live() == 1, "The inner source stays");
        }
    }
}

// ---- The application overwrites or clears the stored notification while it runs.
// A field's notification runs snapshot readers before it looks the field up; a label's or a progress bar's asks for a
// repaint. Both are places where the application's code runs inside the notification.
template <class Kind, bool overwrite> void notificationDroppedWhileItRuns() {
    using Value = typename Kind::Value;
    constexpr bool shownOnly = requires { Kind::readsWhileConnecting; };
    // Longer than a string's inline buffer, so that a read of a freed id is one of freed heap memory.
    const std::string id = "a-component-with-an-id-longer-than-a-string-keeps-inline";
    // The sources outlive the Ui. The second one puts its notification where the first one's is.
    Model<Value> model{Kind::first, {}, 0};
    Value later = Kind::second;
    const Source<Value> second{[&] { return later; }, [&](std::function<void()> notify) {
        model.changed = std::move(notify);
        return std::function<void()>([] {});
    }};
    bool armed = false;
    int repaints = 0;
    Result replaced{Status::failed, {}};
    auto ui = test::createUi();
    const auto component = Kind::add(*ui, id);
    const auto shows = [&](const Value& value) { return Kind::shown(test::requireValue(component.describe())) == value; };
    const auto drop = [&] {
        if (!std::exchange(armed, false)) return;
        if constexpr (overwrite) replaced = component.connectSource(second);
        else model.changed = nullptr;
    };
    if constexpr (!shownOnly) {
        const auto reader = test::requireValue(ui->addList({.id = "reader", .label = u"Reader"}, {{{"a"}, u"A"}}));
        check(bool(reader.connectSource({[&] {
            drop();
            return std::optional<OptionValue>{{"a"}};
        }, test::ignoreNotifications})), "Connect a snapshot reader");
    }
    check(bool(component.connectSource(model.source())), "The source connects");
    detail::access(*ui).onInvalidate([&] {
        ++repaints;
        if constexpr (shownOnly) drop();
    });
    const auto subscription = test::requireValue(ui->semantics().subscribe([](const SemanticEvent&) {}));

    if constexpr (!overwrite) model.value = Kind::second;
    armed = true;
    model.changed();  // the stored function itself, not a copy that would keep what it captured
    check(!armed, "The application ran inside the notification");
    if constexpr (overwrite) check(bool(replaced), "The second source connects");
    else check(!model.changed, "The notification is cleared");
    check(!ui->stopReason() && shows(Kind::second), "The source in place is shown");

    if constexpr (overwrite) later = Kind::first;
    else {
        check(bool(component.connectSource(model.source())), "The source connects again");
        model.value = Kind::first;
    }
    repaints = 0;
    model.changed();
    check(repaints > 0 && shows(Kind::first), "A later notification is followed");

    const auto kept = model.changed;
    check(bool(component.remove()), "The component is removed");
    repaints = 0;
    kept();
    check(repaints == 0 && !ui->stopReason(), "Nothing happens for a removed component");
    ui.reset();
    kept();
}

// ---- A replacement can change the field even when it cannot supply the text.
template <class Kind, bool conflict> void replacementWithoutUsableText() {
    Model<typename Kind::Value> next{Kind::first, {}, 0};
    if constexpr (std::is_same_v<Kind, PlainText>) next.value = u"two\nlines";
    else next.value.text.clear();  // the style now extends past the text
    Fixture<Kind> f;
    check(bool(f.field.connectSource(f.model.source())), "Connect the original source");
    check(bool(f.field.connectConfirmed([](const auto&) { return Result{}; })), "Connect a write");
    Kind::edit(f.field);
    const auto cutEnabled = [&] {
        const auto menu = test::requireValue(f.ui->contextMenu());
        for (const auto& item : menu.items) if (item.id == "isoduo.cut") return item.enabled;
        throw std::runtime_error("Cut is missing");
    };
    if constexpr (conflict) {
        if constexpr (std::is_same_v<Kind, PlainText>) f.publish(u"gamma");
        else f.publish(Kind::third);
        check(f.conflicted(), "A source change marks the draft");
    } else {
        const auto field = std::get<TextFieldHandle>(ConfirmField(f.field));
        check(bool(field.select(0, 1)) && bool(f.ui->openContextMenu(field)), "Open the menu on a selection");
        check(!f.conflicted() && cutEnabled(), "Cut is available on the unmarked draft");
    }
    int repaints = 0;
    detail::access(*f.ui).onInvalidate([&] { ++repaints; });
    check(bool(f.field.connectSource(next.source())), "The replacement connects despite its unusable text");
    check(f.shows(Kind::second) && !f.conflicted(), "The draft stays without a conflict mark");
    if constexpr (!conflict) check(!cutEnabled(), "Cut is disabled in the open menu");
    check(std::exchange(repaints, 0) == 1, "The replacement asks for one repaint");
    next.changed();
    check(repaints == 0, "A later notification with unusable text asks for none");
}

}

namespace {
TEST(field_connection, groupSubmitsEveryKindAsOneBatch) { groupSubmitsEveryKindAsOneBatch(); }
TEST(field_connection, refusesWhatItCannotConnectOrWrite_Checkbox) { refusesWhatItCannotConnectOrWrite<Checkbox>(); }
TEST(field_connection, fieldWithoutDraftFollowsSource_Checkbox) { fieldWithoutDraftFollowsSource<Checkbox>(); }
TEST(field_connection, draftIsKeptAndMarked_Checkbox) { draftIsKeptAndMarked<Checkbox>(); }
TEST(field_connection, replacementStartsFromTheNewSource_Checkbox) { replacementStartsFromTheNewSource<Checkbox>(); }
TEST(field_connection, failedSubscribeLeavesTheUiRunning_Checkbox) { failedSubscribeLeavesTheUiRunning<Checkbox>(); }
TEST(field_connection, immediateWriteSucceeds_Checkbox) { immediateWriteSucceeds<Checkbox>(); }
TEST(field_connection, immediateWriteIsRefused_Checkbox) { immediateWriteIsRefused<Checkbox>(); }
TEST(field_connection, runningImmediateWriteIsNotReentered_Checkbox) { runningImmediateWriteIsNotReentered<Checkbox>(); }
TEST(field_connection, immediateWriteThrows_Checkbox) { immediateWriteThrows<Checkbox>(); }
TEST(field_connection, confirmedWriteTakesTheDraft_Checkbox) { confirmedWriteTakesTheDraft<Checkbox>(); }
TEST(field_connection, draftTheSourceDidNotFollowKeepsItsOrigin_Checkbox) { draftTheSourceDidNotFollowKeepsItsOrigin<Checkbox>(); }
TEST(field_connection, useLatestDiscardsTheDraft_Checkbox) { useLatestDiscardsTheDraft<Checkbox>(); }
TEST(field_connection, groupAcceptsTheDraft_Checkbox) { groupAcceptsTheDraft<Checkbox>(); }
TEST(field_connection, groupRefusesTheField_Checkbox) { groupRefusesTheField<Checkbox>(); }
TEST(field_connection, groupSubmitThrows_Checkbox) { groupSubmitThrows<Checkbox>(); }
TEST(field_connection, refusesWhatItCannotConnectOrWrite_PlainText) { refusesWhatItCannotConnectOrWrite<PlainText>(); }
TEST(field_connection, fieldWithoutDraftFollowsSource_PlainText) { fieldWithoutDraftFollowsSource<PlainText>(); }
TEST(field_connection, draftIsKeptAndMarked_PlainText) { draftIsKeptAndMarked<PlainText>(); }
TEST(field_connection, replacementStartsFromTheNewSource_PlainText) { replacementStartsFromTheNewSource<PlainText>(); }
TEST(field_connection, failedSubscribeLeavesTheUiRunning_PlainText) { failedSubscribeLeavesTheUiRunning<PlainText>(); }
TEST(field_connection, immediateWriteSucceeds_PlainText) { immediateWriteSucceeds<PlainText>(); }
TEST(field_connection, immediateWriteIsRefused_PlainText) { immediateWriteIsRefused<PlainText>(); }
TEST(field_connection, runningImmediateWriteIsNotReentered_PlainText) { runningImmediateWriteIsNotReentered<PlainText>(); }
TEST(field_connection, immediateWriteThrows_PlainText) { immediateWriteThrows<PlainText>(); }
TEST(field_connection, confirmedWriteTakesTheDraft_PlainText) { confirmedWriteTakesTheDraft<PlainText>(); }
TEST(field_connection, draftTheSourceDidNotFollowKeepsItsOrigin_PlainText) { draftTheSourceDidNotFollowKeepsItsOrigin<PlainText>(); }
TEST(field_connection, useLatestDiscardsTheDraft_PlainText) { useLatestDiscardsTheDraft<PlainText>(); }
TEST(field_connection, groupAcceptsTheDraft_PlainText) { groupAcceptsTheDraft<PlainText>(); }
TEST(field_connection, groupRefusesTheField_PlainText) { groupRefusesTheField<PlainText>(); }
TEST(field_connection, groupSubmitThrows_PlainText) { groupSubmitThrows<PlainText>(); }
TEST(field_connection, textFieldRefusesTheOtherKindOfConnection) { textFieldRefusesTheOtherKindOfConnection(); }
TEST(field_connection, textSourceValueTheFieldCannotHoldIsPassedOver) { textSourceValueTheFieldCannotHoldIsPassedOver(); }
TEST(field_connection, textCompositionHoldsOffTheSource) { textCompositionHoldsOffTheSource(); }
TEST(field_connection, textSourceThrowingOnReadStopsTheUi) { textSourceThrowingOnReadStopsTheUi(); }
TEST(field_connection, refusesWhatItCannotConnectOrWrite_RichTextKind) { refusesWhatItCannotConnectOrWrite<RichTextKind>(); }
TEST(field_connection, fieldWithoutDraftFollowsSource_RichTextKind) { fieldWithoutDraftFollowsSource<RichTextKind>(); }
TEST(field_connection, draftIsKeptAndMarked_RichTextKind) { draftIsKeptAndMarked<RichTextKind>(); }
TEST(field_connection, draftIsMarkedWhenTheSourceMovesToAThirdValue_RichTextKind) { draftIsMarkedWhenTheSourceMovesToAThirdValue<RichTextKind>(); }
TEST(field_connection, replacementStartsFromTheNewSource_RichTextKind) { replacementStartsFromTheNewSource<RichTextKind>(); }
TEST(field_connection, failedSubscribeLeavesTheUiRunning_RichTextKind) { failedSubscribeLeavesTheUiRunning<RichTextKind>(); }
TEST(field_connection, immediateWriteSucceeds_RichTextKind) { immediateWriteSucceeds<RichTextKind>(); }
TEST(field_connection, immediateWriteIsRefused_RichTextKind) { immediateWriteIsRefused<RichTextKind>(); }
TEST(field_connection, runningImmediateWriteIsNotReentered_RichTextKind) { runningImmediateWriteIsNotReentered<RichTextKind>(); }
TEST(field_connection, immediateWriteThrows_RichTextKind) { immediateWriteThrows<RichTextKind>(); }
TEST(field_connection, confirmedWriteTakesTheDraft_RichTextKind) { confirmedWriteTakesTheDraft<RichTextKind>(); }
TEST(field_connection, draftTheSourceDidNotFollowKeepsItsOrigin_RichTextKind) { draftTheSourceDidNotFollowKeepsItsOrigin<RichTextKind>(); }
TEST(field_connection, useLatestDiscardsTheDraft_RichTextKind) { useLatestDiscardsTheDraft<RichTextKind>(); }
TEST(field_connection, groupAcceptsTheDraft_RichTextKind) { groupAcceptsTheDraft<RichTextKind>(); }
TEST(field_connection, groupRefusesTheField_RichTextKind) { groupRefusesTheField<RichTextKind>(); }
TEST(field_connection, groupSubmitThrows_RichTextKind) { groupSubmitThrows<RichTextKind>(); }
TEST(field_connection, richSourceValueIsNormalizedOrPassedOver) { richSourceValueIsNormalizedOrPassedOver(); }
TEST(field_connection, richCompositionHoldsOffTheSource) { richCompositionHoldsOffTheSource(); }
TEST(field_connection, richSourceThrowingOnReadStopsTheUi) { richSourceThrowingOnReadStopsTheUi(); }
TEST(field_connection, refusesWhatItCannotConnectOrWrite_RadioGroup) { refusesWhatItCannotConnectOrWrite<RadioGroup>(); }
TEST(field_connection, fieldWithoutDraftFollowsSource_RadioGroup) { fieldWithoutDraftFollowsSource<RadioGroup>(); }
TEST(field_connection, draftIsKeptAndMarked_RadioGroup) { draftIsKeptAndMarked<RadioGroup>(); }
TEST(field_connection, draftIsMarkedWhenTheSourceMovesToAThirdValue_RadioGroup) { draftIsMarkedWhenTheSourceMovesToAThirdValue<RadioGroup>(); }
TEST(field_connection, replacementStartsFromTheNewSource_RadioGroup) { replacementStartsFromTheNewSource<RadioGroup>(); }
TEST(field_connection, failedSubscribeLeavesTheUiRunning_RadioGroup) { failedSubscribeLeavesTheUiRunning<RadioGroup>(); }
TEST(field_connection, immediateWriteSucceeds_RadioGroup) { immediateWriteSucceeds<RadioGroup>(); }
TEST(field_connection, immediateWriteIsRefused_RadioGroup) { immediateWriteIsRefused<RadioGroup>(); }
TEST(field_connection, runningImmediateWriteIsNotReentered_RadioGroup) { runningImmediateWriteIsNotReentered<RadioGroup>(); }
TEST(field_connection, immediateWriteThrows_RadioGroup) { immediateWriteThrows<RadioGroup>(); }
TEST(field_connection, confirmedWriteTakesTheDraft_RadioGroup) { confirmedWriteTakesTheDraft<RadioGroup>(); }
TEST(field_connection, draftTheSourceDidNotFollowKeepsItsOrigin_RadioGroup) { draftTheSourceDidNotFollowKeepsItsOrigin<RadioGroup>(); }
TEST(field_connection, useLatestDiscardsTheDraft_RadioGroup) { useLatestDiscardsTheDraft<RadioGroup>(); }
TEST(field_connection, groupAcceptsTheDraft_RadioGroup) { groupAcceptsTheDraft<RadioGroup>(); }
TEST(field_connection, groupRefusesTheField_RadioGroup) { groupRefusesTheField<RadioGroup>(); }
TEST(field_connection, groupSubmitThrows_RadioGroup) { groupSubmitThrows<RadioGroup>(); }
TEST(field_connection, refusesWhatItCannotConnectOrWrite_Slider) { refusesWhatItCannotConnectOrWrite<Slider>(); }
TEST(field_connection, fieldWithoutDraftFollowsSource_Slider) { fieldWithoutDraftFollowsSource<Slider>(); }
TEST(field_connection, draftIsKeptAndMarked_Slider) { draftIsKeptAndMarked<Slider>(); }
TEST(field_connection, replacementStartsFromTheNewSource_Slider) { replacementStartsFromTheNewSource<Slider>(); }
TEST(field_connection, failedSubscribeLeavesTheUiRunning_Slider) { failedSubscribeLeavesTheUiRunning<Slider>(); }
TEST(field_connection, immediateWriteSucceeds_Slider) { immediateWriteSucceeds<Slider>(); }
TEST(field_connection, immediateWriteIsRefused_Slider) { immediateWriteIsRefused<Slider>(); }
TEST(field_connection, runningImmediateWriteIsNotReentered_Slider) { runningImmediateWriteIsNotReentered<Slider>(); }
TEST(field_connection, immediateWriteThrows_Slider) { immediateWriteThrows<Slider>(); }
TEST(field_connection, confirmedWriteTakesTheDraft_Slider) { confirmedWriteTakesTheDraft<Slider>(); }
TEST(field_connection, draftTheSourceDidNotFollowKeepsItsOrigin_Slider) { draftTheSourceDidNotFollowKeepsItsOrigin<Slider>(); }
TEST(field_connection, useLatestDiscardsTheDraft_Slider) { useLatestDiscardsTheDraft<Slider>(); }
TEST(field_connection, groupAcceptsTheDraft_Slider) { groupAcceptsTheDraft<Slider>(); }
TEST(field_connection, groupRefusesTheField_Slider) { groupRefusesTheField<Slider>(); }
TEST(field_connection, groupSubmitThrows_Slider) { groupSubmitThrows<Slider>(); }
TEST(field_connection, sliderValidatesTheInitialValue) { sliderValidatesTheInitialValue(); }
TEST(field_connection, sliderReadsAgainAfterSubscribing) { sliderReadsAgainAfterSubscribing(); }
TEST(field_connection, sliderKeepsItsValueOnAnInvalidChange) { sliderKeepsItsValueOnAnInvalidChange(); }
TEST(field_connection, refusesWhatItCannotConnectOrWrite_Dropdown) { refusesWhatItCannotConnectOrWrite<Dropdown>(); }
TEST(field_connection, fieldWithoutDraftFollowsSource_Dropdown) { fieldWithoutDraftFollowsSource<Dropdown>(); }
TEST(field_connection, draftIsKeptAndMarked_Dropdown) { draftIsKeptAndMarked<Dropdown>(); }
TEST(field_connection, draftIsMarkedWhenTheSourceMovesToAThirdValue_Dropdown) { draftIsMarkedWhenTheSourceMovesToAThirdValue<Dropdown>(); }
TEST(field_connection, replacementStartsFromTheNewSource_Dropdown) { replacementStartsFromTheNewSource<Dropdown>(); }
TEST(field_connection, failedSubscribeLeavesTheUiRunning_Dropdown) { failedSubscribeLeavesTheUiRunning<Dropdown>(); }
TEST(field_connection, immediateWriteSucceeds_Dropdown) { immediateWriteSucceeds<Dropdown>(); }
TEST(field_connection, immediateWriteIsRefused_Dropdown) { immediateWriteIsRefused<Dropdown>(); }
TEST(field_connection, runningImmediateWriteIsNotReentered_Dropdown) { runningImmediateWriteIsNotReentered<Dropdown>(); }
TEST(field_connection, immediateWriteThrows_Dropdown) { immediateWriteThrows<Dropdown>(); }
TEST(field_connection, confirmedWriteTakesTheDraft_Dropdown) { confirmedWriteTakesTheDraft<Dropdown>(); }
TEST(field_connection, draftTheSourceDidNotFollowKeepsItsOrigin_Dropdown) { draftTheSourceDidNotFollowKeepsItsOrigin<Dropdown>(); }
TEST(field_connection, useLatestDiscardsTheDraft_Dropdown) { useLatestDiscardsTheDraft<Dropdown>(); }
TEST(field_connection, groupAcceptsTheDraft_Dropdown) { groupAcceptsTheDraft<Dropdown>(); }
TEST(field_connection, groupRefusesTheField_Dropdown) { groupRefusesTheField<Dropdown>(); }
TEST(field_connection, groupSubmitThrows_Dropdown) { groupSubmitThrows<Dropdown>(); }
TEST(field_connection, dropdownShowsNoSelectionForAValueItCannotShow) { dropdownShowsNoSelectionForAValueItCannotShow(); }
TEST(field_connection, dropdownDraftStartsFromTheValueItCannotShow) { dropdownDraftStartsFromTheValueItCannotShow(); }
TEST(field_connection, dropdownUsesALatestValueItCannotShow) { dropdownUsesALatestValueItCannotShow(); }
TEST(field_connection, dropdownKeepsNoSelectionWhenTheSourceMovesOn) { dropdownKeepsNoSelectionWhenTheSourceMovesOn(); }
TEST(field_connection, refusesWhatItCannotConnectOrWrite_List) { refusesWhatItCannotConnectOrWrite<List>(); }
TEST(field_connection, fieldWithoutDraftFollowsSource_List) { fieldWithoutDraftFollowsSource<List>(); }
TEST(field_connection, replacementStartsFromTheNewSource_List) { replacementStartsFromTheNewSource<List>(); }
TEST(field_connection, failedSubscribeLeavesTheUiRunning_List) { failedSubscribeLeavesTheUiRunning<List>(); }
TEST(field_connection, immediateWriteSucceeds_List) { immediateWriteSucceeds<List>(); }
TEST(field_connection, refusedImmediateWriteLeavesTheSourceValue_List) { refusedImmediateWriteLeavesTheSourceValue<List>(); }
TEST(field_connection, listRefusesChangesWhileItsWriteRuns) { listRefusesChangesWhileItsWriteRuns(); }
TEST(field_connection, immediateWriteThrows_List) { immediateWriteThrows<List>(); }
TEST(field_connection, statefulReaderKeepsItsStateBetweenReads_Checkbox) { statefulReaderKeepsItsStateBetweenReads<Checkbox>(); }
TEST(field_connection, statefulReaderKeepsItsStateBetweenReads_PlainText) { statefulReaderKeepsItsStateBetweenReads<PlainText>(); }
TEST(field_connection, statefulReaderKeepsItsStateBetweenReads_RichTextKind) { statefulReaderKeepsItsStateBetweenReads<RichTextKind>(); }
TEST(field_connection, statefulReaderKeepsItsStateBetweenReads_RadioGroup) { statefulReaderKeepsItsStateBetweenReads<RadioGroup>(); }
TEST(field_connection, statefulReaderKeepsItsStateBetweenReads_Slider) { statefulReaderKeepsItsStateBetweenReads<Slider>(); }
TEST(field_connection, statefulReaderKeepsItsStateBetweenReads_Dropdown) { statefulReaderKeepsItsStateBetweenReads<Dropdown>(); }
TEST(field_connection, statefulReaderKeepsItsStateBetweenReads_List) { statefulReaderKeepsItsStateBetweenReads<List>(); }
TEST(field_connection, notifiedFieldRemovedDuringTheCaptureIsLeftAlone_Checkbox) { notifiedFieldRemovedDuringTheCaptureIsLeftAlone<Checkbox>(); }
TEST(field_connection, notifiedFieldRemovedDuringTheCaptureIsLeftAlone_PlainText) { notifiedFieldRemovedDuringTheCaptureIsLeftAlone<PlainText>(); }
TEST(field_connection, notifiedFieldRemovedDuringTheCaptureIsLeftAlone_RichTextKind) { notifiedFieldRemovedDuringTheCaptureIsLeftAlone<RichTextKind>(); }
TEST(field_connection, notifiedFieldRemovedDuringTheCaptureIsLeftAlone_RadioGroup) { notifiedFieldRemovedDuringTheCaptureIsLeftAlone<RadioGroup>(); }
TEST(field_connection, notifiedFieldRemovedDuringTheCaptureIsLeftAlone_Slider) { notifiedFieldRemovedDuringTheCaptureIsLeftAlone<Slider>(); }
TEST(field_connection, notifiedFieldRemovedDuringTheCaptureIsLeftAlone_Dropdown) { notifiedFieldRemovedDuringTheCaptureIsLeftAlone<Dropdown>(); }
TEST(field_connection, notifiedFieldRemovedDuringTheCaptureIsLeftAlone_List) { notifiedFieldRemovedDuringTheCaptureIsLeftAlone<List>(); }
TEST(field_connection, displayReadKeepsOriginalInstance) { displayReadKeepsOriginalInstance(); }
TEST(field_connection, labelReadReplacingItsSource) { labelReadReplacingItsSource(); }
TEST(field_connection, progressReadReplacingItsSource) { progressReadReplacingItsSource(); }
TEST(field_connection, listReadReplacingItsSource) { listReadReplacingItsSource(); }
TEST(field_connection, listWriterReplacingItsSource) { listWriterReplacingItsSource(); }
TEST(field_connection, listTypedWritersReplacingTheirSource) { listTypedWritersReplacingTheirSource(); }
TEST(field_connection, listSelectionReadFailing) { listSelectionReadFailing(); }
TEST(field_connection, semanticListSelectionKeepsNestedCandidate) { semanticListSelectionKeepsNestedCandidate(); }
TEST(field_connection, fieldReadsReplacingTheirSource) { fieldReadsReplacingTheirSource(); }
TEST(field_connection, mutableReadKeepsItsState) { mutableReadKeepsItsState(); }
TEST(field_connection, writesReplacingThemselves) { writesReplacingThemselves(); }
TEST(field_connection, connectingAsksForARepaint_ShownLabel) { connectingAsksForARepaint<ShownLabel>(); }
TEST(field_connection, connectingAsksForARepaint_ShownProgress) { connectingAsksForARepaint<ShownProgress>(); }
TEST(field_connection, sourceReadsAndRepaints_ShownLabel) { sourceReadsAndRepaints<ShownLabel>(); }
TEST(field_connection, labelSwitchesBetweenReaderAndSubscription) { labelSwitchesBetweenReaderAndSubscription(); }
TEST(field_connection, labelNotificationRequiresCurrentInstallation) { notificationRequiresCurrentInstallation<ShownLabel>(); }
TEST(field_connection, stoppedLabelConnectionEndsAtTeardown) { stoppedLabelConnectionEndsAtTeardown(); }
TEST(field_connection, sourceReadsAndRepaints_ShownProgress) { sourceReadsAndRepaints<ShownProgress>(); }
TEST(field_connection, sourceReadsAndRepaints_Checkbox) { sourceReadsAndRepaints<Checkbox>(); }
TEST(field_connection, sourceReadsAndRepaints_PlainText) { sourceReadsAndRepaints<PlainText>(); }
TEST(field_connection, sourceReadsAndRepaints_RichTextKind) { sourceReadsAndRepaints<RichTextKind>(); }
TEST(field_connection, richSourceEndsAtRemoval) { richSourceEndsAtRemoval(); }
TEST(field_connection, sourceReadsAndRepaints_RadioGroup) { sourceReadsAndRepaints<RadioGroup>(); }
TEST(field_connection, sourceReadsAndRepaints_Slider) { sourceReadsAndRepaints<Slider>(); }
TEST(field_connection, sourceReadsAndRepaints_Dropdown) { sourceReadsAndRepaints<Dropdown>(); }
TEST(field_connection, sourceReadsAndRepaints_List) { sourceReadsAndRepaints<List>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_ShownLabel) { sourcesConnectedInsideAConnection<ShownLabel>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_ShownProgress) { sourcesConnectedInsideAConnection<ShownProgress>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_Checkbox) { sourcesConnectedInsideAConnection<Checkbox>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_PlainText) { sourcesConnectedInsideAConnection<PlainText>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_RichTextKind) { sourcesConnectedInsideAConnection<RichTextKind>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_RadioGroup) { sourcesConnectedInsideAConnection<RadioGroup>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_Dropdown) { sourcesConnectedInsideAConnection<Dropdown>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_List) { sourcesConnectedInsideAConnection<List>(); }
TEST(field_connection, sourcesConnectedInsideAConnection_Slider) { sourcesConnectedInsideAConnection<Slider>(); }
TEST(field_connection, sliderInitialReadConnectingAnotherSource) { sliderInitialReadConnectingAnotherSource(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_ShownLabel) { oneSubscriptionFailsDuringReplacement<ShownLabel>(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_ShownProgress) { oneSubscriptionFailsDuringReplacement<ShownProgress>(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_Checkbox) { oneSubscriptionFailsDuringReplacement<Checkbox>(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_PlainText) { oneSubscriptionFailsDuringReplacement<PlainText>(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_RichTextKind) { oneSubscriptionFailsDuringReplacement<RichTextKind>(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_RadioGroup) { oneSubscriptionFailsDuringReplacement<RadioGroup>(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_Slider) { oneSubscriptionFailsDuringReplacement<Slider>(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_Dropdown) { oneSubscriptionFailsDuringReplacement<Dropdown>(); }
TEST(field_connection, oneSubscriptionFailsDuringReplacement_List) { oneSubscriptionFailsDuringReplacement<List>(); }
TEST(field_connection, notificationDroppedWhileItRuns_Checkbox_true) { notificationDroppedWhileItRuns<Checkbox, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_Checkbox_false) { notificationDroppedWhileItRuns<Checkbox, false>(); }
TEST(field_connection, notificationDroppedWhileItRuns_PlainText_true) { notificationDroppedWhileItRuns<PlainText, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_PlainText_false) { notificationDroppedWhileItRuns<PlainText, false>(); }
TEST(field_connection, notificationDroppedWhileItRuns_RichTextKind_true) { notificationDroppedWhileItRuns<RichTextKind, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_RichTextKind_false) { notificationDroppedWhileItRuns<RichTextKind, false>(); }
TEST(field_connection, notificationDroppedWhileItRuns_RadioGroup_true) { notificationDroppedWhileItRuns<RadioGroup, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_RadioGroup_false) { notificationDroppedWhileItRuns<RadioGroup, false>(); }
TEST(field_connection, notificationDroppedWhileItRuns_Slider_true) { notificationDroppedWhileItRuns<Slider, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_Slider_false) { notificationDroppedWhileItRuns<Slider, false>(); }
TEST(field_connection, notificationDroppedWhileItRuns_Dropdown_true) { notificationDroppedWhileItRuns<Dropdown, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_Dropdown_false) { notificationDroppedWhileItRuns<Dropdown, false>(); }
TEST(field_connection, notificationDroppedWhileItRuns_List_true) { notificationDroppedWhileItRuns<List, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_List_false) { notificationDroppedWhileItRuns<List, false>(); }
TEST(field_connection, notificationDroppedWhileItRuns_ShownLabel_true) { notificationDroppedWhileItRuns<ShownLabel, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_ShownLabel_false) { notificationDroppedWhileItRuns<ShownLabel, false>(); }
TEST(field_connection, notificationDroppedWhileItRuns_ShownProgress_true) { notificationDroppedWhileItRuns<ShownProgress, true>(); }
TEST(field_connection, notificationDroppedWhileItRuns_ShownProgress_false) { notificationDroppedWhileItRuns<ShownProgress, false>(); }
TEST(field_connection, connectingAsksForARepaint_PlainText) { connectingAsksForARepaint<PlainText>(); }
TEST(field_connection, connectingAsksForARepaint_RichTextKind) { connectingAsksForARepaint<RichTextKind>(); }
TEST(field_connection, replacementWithoutUsableText_PlainText_true) { replacementWithoutUsableText<PlainText, true>(); }
TEST(field_connection, replacementWithoutUsableText_RichTextKind_true) { replacementWithoutUsableText<RichTextKind, true>(); }
TEST(field_connection, replacementWithoutUsableText_PlainText_false) { replacementWithoutUsableText<PlainText, false>(); }
TEST(field_connection, replacementWithoutUsableText_RichTextKind_false) { replacementWithoutUsableText<RichTextKind, false>(); }
TEST(field_connection, groupAcceptsSubmittedTextWhileNewerEditsSurvive) { groupAcceptsSubmittedTextWhileNewerEditsSurvive(); }
TEST(field_connection, notificationRequiresCurrentInstallation_ShownProgress) { notificationRequiresCurrentInstallation<ShownProgress>(); }
TEST(field_connection, notificationDisplacedDuringSemanticCapture) { notificationDisplacedDuringSemanticCapture(); }
TEST(field_connection, groupAcceptanceLeavesAReplacedMember_Checkbox) { groupAcceptanceLeavesAReplacedMember<Checkbox>(); }
TEST(field_connection, groupRejectionLeavesAReplacedMember_Checkbox) { groupRejectionLeavesAReplacedMember<Checkbox>(); }
TEST(field_connection, groupAcceptanceLeavesAReplacedMember_PlainText) { groupAcceptanceLeavesAReplacedMember<PlainText>(); }
TEST(field_connection, groupRejectionLeavesAReplacedMember_PlainText) { groupRejectionLeavesAReplacedMember<PlainText>(); }
TEST(field_connection, groupAcceptanceLeavesAReplacedMember_RichTextKind) { groupAcceptanceLeavesAReplacedMember<RichTextKind>(); }
TEST(field_connection, groupRejectionLeavesAReplacedMember_RichTextKind) { groupRejectionLeavesAReplacedMember<RichTextKind>(); }
TEST(field_connection, groupAcceptanceLeavesAReplacedMember_RadioGroup) { groupAcceptanceLeavesAReplacedMember<RadioGroup>(); }
TEST(field_connection, groupRejectionLeavesAReplacedMember_RadioGroup) { groupRejectionLeavesAReplacedMember<RadioGroup>(); }
TEST(field_connection, groupAcceptanceLeavesAReplacedMember_Slider) { groupAcceptanceLeavesAReplacedMember<Slider>(); }
TEST(field_connection, groupRejectionLeavesAReplacedMember_Slider) { groupRejectionLeavesAReplacedMember<Slider>(); }
TEST(field_connection, groupAcceptanceLeavesAReplacedMember_Dropdown) { groupAcceptanceLeavesAReplacedMember<Dropdown>(); }
TEST(field_connection, groupRejectionLeavesAReplacedMember_Dropdown) { groupRejectionLeavesAReplacedMember<Dropdown>(); }
TEST(field_connection, groupAcceptsAMemberWhoseReplacementFailed) { groupAcceptsAMemberWhoseReplacementFailed(); }
TEST(field_connection, groupAcceptanceKeepsTheErrorOfAReplacedSource) { groupAcceptanceKeepsTheErrorOfAReplacedSource(); }
TEST(field_connection, groupLeavesAReplacedMemberAsASingleConfirmDoes_RadioGroup) { groupLeavesAReplacedMemberAsASingleConfirmDoes<RadioGroup>(); }
TEST(field_connection, groupLeavesAReplacedMemberAsASingleConfirmDoes_Dropdown) { groupLeavesAReplacedMemberAsASingleConfirmDoes<Dropdown>(); }
TEST(field_connection, groupLeavesAReplacedMemberAsASingleConfirmDoes_RichTextKind) { groupLeavesAReplacedMemberAsASingleConfirmDoes<RichTextKind>(); }
TEST(field_connection, writerCompletesAcrossSourceReplacement) { writerCompletesAcrossSourceReplacement(); }
TEST(field_connection, writerCompletesAcrossSourceReplacement_PlainText) { textWriterCompletesAcrossSourceReplacement<PlainText>(u"gamma"); }
TEST(field_connection, writerCompletesAcrossSourceReplacement_RichTextKind) { textWriterCompletesAcrossSourceReplacement<RichTextKind>(RichTextKind::third); }
TEST(field_connection, cancellationRemovingTheFieldSkipsRefresh) { cancellationRemovingTheFieldSkipsRefresh(); }
TEST(field_connection, stoppedFieldConnectionEndsAtTeardown) { stoppedFieldConnectionEndsAtTeardown(); }
TEST(field_connection, fieldNotificationRequiresCurrentInstallation_Checkbox) { fieldNotificationRequiresCurrentInstallation<Checkbox>(); }
TEST(field_connection, fieldNotificationRequiresCurrentInstallation_PlainText) { fieldNotificationRequiresCurrentInstallation<PlainText>(); }
TEST(field_connection, fieldNotificationRequiresCurrentInstallation_RichTextKind) { fieldNotificationRequiresCurrentInstallation<RichTextKind>(); }
TEST(field_connection, fieldNotificationRequiresCurrentInstallation_RadioGroup) { fieldNotificationRequiresCurrentInstallation<RadioGroup>(); }
TEST(field_connection, fieldNotificationRequiresCurrentInstallation_Slider) { fieldNotificationRequiresCurrentInstallation<Slider>(); }
TEST(field_connection, fieldNotificationRequiresCurrentInstallation_Dropdown) { fieldNotificationRequiresCurrentInstallation<Dropdown>(); }
TEST(field_connection, fieldNotificationRequiresCurrentInstallation_List) { fieldNotificationRequiresCurrentInstallation<List>(); }
}
