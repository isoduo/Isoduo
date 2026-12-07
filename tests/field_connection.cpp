// The data connection rules every field shares (ADR 0004, ADR 0022), run once per field kind and observed only through
// the public handle and the semantic tree.
#include "check.hpp"
#include "isoduo/semantics.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {
using namespace isoduo;
using test::check;

// What the suite needs to know about a field kind: two values it can hold, and how a user changes one to the other.
struct Checkbox {
    using Handle = CheckboxHandle;
    using Value = bool;
    static constexpr Value first = true, second = false;  // neither connect nor a draft may rest on the unconnected false
    static Handle add(Ui& ui) { return test::requireValue(ui.addCheckbox({.id = "field", .label = u"Field"})); }
    static void edit(const Handle& field) { check(bool(field.toggle()), "The user changes the value"); }
    static std::optional<Value> shown(const CommonState& state) { return state.checked; }
};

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
    std::unique_ptr<Ui> ui = test::createUi();
    typename Kind::Handle field = Kind::add(*ui);
    Model<typename Kind::Value> model{Kind::first, {}, 0};

    bool shows(typename Kind::Value expected) {
        const auto node = test::requireValue(ui->semantics().get({"field"}));
        return test::requireValue(field.draft()) == expected &&
               Kind::shown(test::requireValue(field.describe())) == expected && Kind::shown(node) == expected;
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

template <class Kind> void replacementStartsFromTheNewSource() {
    Fixture<Kind> f;
    check(bool(f.field.connectSource(f.model.source())), "The source connects");
    check(bool(f.field.connectConfirmed([](const auto&) { return Result{}; })), "Connect a write");
    Kind::edit(f.field);
    Model<typename Kind::Value> next{Kind::first, {}, 0};
    check(bool(f.field.connectSource(next.source())), "A second source connects");
    check(f.shows(Kind::first) && !f.conflicted(), "The new source replaces the draft");
    check(f.model.cancellations == 1 && next.cancellations == 0, "Only the old subscription is cancelled");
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
    };
    return test::run("field_connection", cases);
}
