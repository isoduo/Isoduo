// WaylandIme against text-input-v3 events a test sends by hand (no compositor), and the same events behind a
// HostSession. The fixtures are tests/wayland_text_input_fixture.hpp and tests/ime_host_fixture.hpp.
#include "check.hpp"
#include "ime_host_fixture.hpp"
#include "wayland_text_input_fixture.hpp"

using namespace isoduo;
using detail::ImeEdit;
using detail::ImeState;
using test::check;

namespace {
constexpr Rect caretRect{10, 20, 1, 16};

ImeState stateFor(std::uint64_t target, std::u16string_view text = u"") {
    return {target, caretRect, text, static_cast<unsigned>(text.size()), static_cast<unsigned>(text.size()), false};
}

// The compositor's batch for a composition in progress, then for the commit of its text.
void sendPreedit(test::FakeTextInput& input, const char* text) {
    input.preedit(text, static_cast<std::int32_t>(std::char_traits<char>::length(text)),
                  static_cast<std::int32_t>(std::char_traits<char>::length(text)));
    input.done(input.commits());
}
void sendCommit(test::FakeTextInput& input, const char* text, std::uint32_t serial) {
    input.preedit(nullptr, 0, 0);
    input.commit(text);
    input.done(serial);
}

// A composition the input method keeps for the focused field, then a commit, both reach it.
void normalCompositionIsDelivered() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 1 && edits[0].replacePreedit && edits[0].preedit == u"ni",
          "The preedit reaches the focused field's target");
    sendCommit(input, "ni", input.commits());
    edits = input.take();
    check(edits.size() == 1 && edits[0].target == 1 && edits[0].commit == u"ni", "The commit reaches the same target");
}

// Moving the caret or the text in the same field does not make an older batch late.
void sameFieldKeepsDelivering() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1, u"ab"), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(stateFor(1, u"ab"), {30, 20, 1, 16}, false);
    sendCommit(input, "ni", input.commits());
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 1 && edits[0].commit == u"ni",
          "A commit after the caret moved still lands");
}

// A batch the compositor answered before it received the new field's enable is old by serial.
void batchFromBeforeEnableIsDropped() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    const auto disabled = input.commits();
    input.ime().update(stateFor(2), caretRect, true);
    check(input.enabledAt() > disabled, "The second field enables after the first one was disabled");
    sendCommit(input, "ni", disabled);
    check(input.take().empty(), "A commit answered at the disable's serial is not delivered");
}

// The reported order: the input method answers the disable only after the compositor has both commits, so its
// batch carries the serial of the new field's enable.
void lateCommitAtTheEnableSerialIsDropped() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    input.ime().update(stateFor(2), caretRect, true);
    sendCommit(input, "ni", input.commits());
    check(input.take().empty(), "The first field's late commit is not delivered to the second field");
}

// The same late batch when the old field is replaced directly, with no stop in between.
void lateCommitAfterDirectRetargetIsDropped() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(stateFor(2), caretRect, true);
    sendCommit(input, "ni", input.commits());
    check(input.take().empty(), "A direct retarget drops the old composition's late commit too");
}

// The late batch also clears the old preedit; that clear alone has nothing to do in the new field either.
void lateBatchWithPreeditClearIsDropped() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    input.ime().update(stateFor(2), caretRect, true);
    input.preedit("", 0, 0);
    input.commit("ni");
    input.done(input.commits());
    check(input.take().empty(), "A late commit with a preedit clear delivers nothing");
}

// A preedit clear that arrives in a batch of its own does not use up the late commit's turn.
void preeditClearBeforeTheLateCommitDoesNotLetItThrough() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    input.ime().update(stateFor(2), caretRect, true);
    input.preedit(nullptr, 0, 0);
    input.done(input.commits());
    input.take();
    sendCommit(input, "ni", input.commits());
    check(input.take().empty(), "The commit after a separate clear is still the old field's");
}

// What the user types in the new field arrives as usual, also when it spells the same text.
void newFieldInputIsDeliveredAfterTheLateCommit() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    input.ime().update(stateFor(2), caretRect, true);
    sendCommit(input, "ni", input.commits());
    input.take();

    sendPreedit(input, "ni");
    auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].preedit == u"ni", "The new composition is delivered");
    sendCommit(input, "ni", input.commits());
    edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].commit == u"ni",
          "Its commit is delivered, though it equals the old field's text");
}

// When the input method sent nothing late, the first thing typed in the new field is not mistaken for it.
void firstCompositionInTheNewFieldIsDeliveredWithoutALateCommit() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    input.ime().update(stateFor(2), caretRect, true);
    input.done(input.commits()); // the compositor's bare acknowledgement
    check(input.take().empty(), "A bare done delivers nothing");
    sendPreedit(input, "ni");
    sendCommit(input, "ni", input.commits());
    const auto edits = input.take();
    check(edits.size() == 2 && edits[0].target == 2 && edits[1].target == 2 && edits[1].commit == u"ni",
          "Typing the same text in the new field is delivered");
}

// A commit the input method sends in response to a field that composed nothing is real input.
void commitIsDeliveredWhenTheOldFieldComposedNothing() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    input.ime().update(std::nullopt, {}, false);
    input.ime().update(stateFor(2), caretRect, true);
    sendCommit(input, "ni", input.commits());
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].commit == u"ni",
          "Without a residual composition nothing is held back");
}

// A leave ends the old field's turn: what comes after a new enter is new.
void commitAfterReenterIsDelivered() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    input.leave();
    input.enter();
    input.ime().update(stateFor(2), caretRect, true);
    sendCommit(input, "ni", input.commits());
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].commit == u"ni",
          "A commit after the surface was left and entered again is delivered");
}

// The same events behind a HostSession, with the framework's own move of focus in between.
struct WaylandWorld : test::ImeHostWorld {
    test::FakeTextInput input;

    WaylandWorld() {
        window.inputMethod = [this](const std::optional<ImeState>& state, bool externalChange) {
            input.ime().update(state, state ? state->caret : Rect{}, externalChange);
        };
        input.enter();
    }
    void drain() { ImeHostWorld::drain(input.take()); }
};

void lateCommitDoesNotWriteIntoTheNextField() {
    WaylandWorld world;
    world.focusEnd(world.first);
    sendPreedit(world.input, "ni");
    world.drain();
    check(world.session.composing(), "The first field composes");

    check(bool(world.second.focus()), "The application moves the focus");
    world.sync();
    check(world.text("first") == u"abni", "The framework writes the residual composition into the first field once");
    sendCommit(world.input, "ni", world.input.commits());
    world.drain();
    check(world.text("first") == u"abni" && world.text("second").empty(),
          "The late commit reaches neither field");

    sendPreedit(world.input, "x");
    sendCommit(world.input, "x", world.input.commits());
    world.drain();
    check(world.text("second") == u"x" && world.text("first") == u"abni",
          "What the user types in the second field lands there");
}

// The focus did not move: the composition and its commit are the field's own.
void commitWithoutFocusMoveWritesOnce() {
    WaylandWorld world;
    world.focusEnd(world.first);
    sendPreedit(world.input, "ni");
    world.drain();
    sendCommit(world.input, "ni", world.input.commits());
    world.drain();
    check(world.text("first") == u"abni" && world.text("second").empty(), "The commit is written once");
}

// A composition from its first preedit to the commit, as the field sees it.
void compositionStartsUpdatesAndCommits() {
    WaylandWorld world;
    world.focusEnd(world.first);
    sendPreedit(world.input, "n");
    world.drain();
    check(world.session.composing() && world.preedit("first") == u"n", "The first preedit starts a composition");
    sendPreedit(world.input, "ni");
    world.drain();
    check(world.preedit("first") == u"ni" && world.text("first") == u"ab",
          "A later preedit replaces it and the committed text is unchanged");
    sendCommit(world.input, "\xE4\xBD\xA0", world.input.commits());
    world.drain();
    check(!world.session.composing() && world.preedit("first").empty() && world.text("first") == u"ab\u4F60",
          "The commit replaces the composition");
}

// The input method cancels with a preedit that is null or empty.
void emptiedPreeditCancels() {
    for (const char* empty : {static_cast<const char*>(nullptr), ""}) {
        WaylandWorld world;
        world.focusEnd(world.first);
        sendPreedit(world.input, "ni");
        world.drain();
        world.input.preedit(empty, 0, 0);
        world.input.done(world.input.commits());
        world.drain();
        check(!world.session.composing() && world.preedit("first").empty() && world.text("first") == u"ab",
              "The composition is canceled and the committed text is unchanged");
    }
}

// The protocol counts the preedit caret in UTF-8 bytes; the framework counts UTF-16 units.
void preeditCaretIsConvertedToUtf16() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    const char* text = "\xF0\xA0\xAE\xB7\xE4\xBD\xA0"; // a supplementary character, then a BMP one
    const auto caretAt = [&](std::int32_t begin, std::int32_t end) {
        input.preedit(text, begin, end);
        input.done(input.commits());
        const auto edits = input.take();
        check(edits.size() == 1 && edits[0].preedit == u"\U00020BB7\u4F60", "The preedit is converted to UTF-16");
        return edits.empty() ? 0u : edits[0].cursor;
    };
    check(caretAt(4, 4) == 2, "The caret after the first character is past its surrogate pair");
    check(caretAt(0, 7) == 3, "The end of a highlighted range is the caret");
    check(caretAt(5, 5) == 2, "A caret inside a character moves back to its start");
    check(caretAt(-1, -1) == 3, "A hidden caret is kept at the end of the preedit");
}

void surroundingTextIsDeletedWithTheCommit() {
    WaylandWorld world;
    world.focusEnd(world.first);
    world.input.deleteSurrounding(1, 0);
    world.input.commit("c");
    world.input.done(world.input.commits());
    world.drain();
    check(world.text("first") == u"ac", "The byte before the caret is replaced by the commit");
}

// The surface lost the input method's focus: what still arrives belongs to no field until it enters again.
void batchAfterLeaveIsDropped() {
    test::FakeTextInput input;
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "ni");
    input.take();
    input.leave();
    sendCommit(input, "ni", input.commits());
    check(input.take().empty(), "Nothing is delivered after the leave");
    input.enter();
    input.ime().update(stateFor(1), caretRect, true);
    sendPreedit(input, "x");
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 1 && edits[0].preedit == u"x",
          "The field composes again after the surface is entered");
}
}

int main() {
    const test::Case cases[] = {
        {"normal_composition_is_delivered", normalCompositionIsDelivered},
        {"same_field_keeps_delivering", sameFieldKeepsDelivering},
        {"batch_from_before_enable_is_dropped", batchFromBeforeEnableIsDropped},
        {"late_commit_at_the_enable_serial_is_dropped", lateCommitAtTheEnableSerialIsDropped},
        {"late_commit_after_direct_retarget_is_dropped", lateCommitAfterDirectRetargetIsDropped},
        {"late_batch_with_preedit_clear_is_dropped", lateBatchWithPreeditClearIsDropped},
        {"preedit_clear_before_the_late_commit_does_not_let_it_through",
         preeditClearBeforeTheLateCommitDoesNotLetItThrough},
        {"new_field_input_is_delivered_after_the_late_commit", newFieldInputIsDeliveredAfterTheLateCommit},
        {"first_composition_in_the_new_field_is_delivered_without_a_late_commit",
         firstCompositionInTheNewFieldIsDeliveredWithoutALateCommit},
        {"commit_is_delivered_when_the_old_field_composed_nothing", commitIsDeliveredWhenTheOldFieldComposedNothing},
        {"commit_after_reenter_is_delivered", commitAfterReenterIsDelivered},
        {"late_commit_does_not_write_into_the_next_field", lateCommitDoesNotWriteIntoTheNextField},
        {"commit_without_focus_move_writes_once", commitWithoutFocusMoveWritesOnce},
        {"composition_starts_updates_and_commits", compositionStartsUpdatesAndCommits},
        {"emptied_preedit_cancels", emptiedPreeditCancels},
        {"preedit_caret_is_converted_to_utf16", preeditCaretIsConvertedToUtf16},
        {"surrounding_text_is_deleted_with_the_commit", surroundingTextIsDeletedWithTheCommit},
        {"batch_after_leave_is_dropped", batchAfterLeaveIsDropped},
    };
    return test::run("wayland_ime", cases);
}
