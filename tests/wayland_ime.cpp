#include <gtest/gtest.h>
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
// The input method moves to a field and the compositor gets as far as that field's enable.
void giveInputTo(test::FakeTextInput& input, std::uint64_t target, std::u16string_view text = u"") {
    input.ime().update(stateFor(target, text), caretRect, true);
    input.acknowledge();
}
// The framework takes the input method from the first field, which composes "ni", and gives it to a second one. The
// compositor has not got to the second field's enable yet.
void retargetWithResidualPreedit(test::FakeTextInput& input, std::u16string_view secondText = u"") {
    giveInputTo(input, 1);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    input.ime().update(stateFor(2, secondText), caretRect, true);
}

// A composition the input method keeps for the focused field, then a commit, both reach it.
void normalCompositionIsDelivered() {
    test::FakeTextInput input;
    input.enter();
    giveInputTo(input, 1);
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
    giveInputTo(input, 1, u"ab");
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

// The reported order: the compositor commits the composition while it handles the disable, but sends the `done` only
// after it has both commits, so the batch carries the serial of the new field's enable.
void lateCommitAtTheEnableSerialIsDropped() {
    test::FakeTextInput input;
    input.enter();
    retargetWithResidualPreedit(input);
    sendCommit(input, "ni", input.commits());
    check(input.take().empty(), "The first field's late commit is not delivered to the second field");
}

// The same late batch when the old field is replaced directly, with no stop in between.
void lateCommitAfterDirectRetargetIsDropped() {
    test::FakeTextInput input;
    input.enter();
    giveInputTo(input, 1);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(stateFor(2), caretRect, true);
    sendCommit(input, "ni", input.commits());
    check(input.take().empty(), "A direct retarget drops the old composition's late commit too");
}

// The late commit need not repeat the preedit: what the input method turns it into is the old field's as well.
void lateCommitOfAnotherTextIsDropped() {
    test::FakeTextInput input;
    input.enter();
    retargetWithResidualPreedit(input);
    sendCommit(input, "\xE4\xBD\xA0", input.commits());
    check(input.take().empty(), "A late conversion of the old composition is not delivered");
}

// The late batch also clears the old preedit; that clear alone has nothing to do in the new field either.
void lateBatchWithPreeditClearIsDropped() {
    test::FakeTextInput input;
    input.enter();
    retargetWithResidualPreedit(input);
    input.preedit("", 0, 0);
    input.commit("ni");
    input.done(input.commits());
    check(input.take().empty(), "A late commit with a preedit clear delivers nothing");
}

// A preedit clear that arrives in a batch of its own does not use up the late commit's turn.
void preeditClearBeforeTheLateCommitDoesNotLetItThrough() {
    test::FakeTextInput input;
    input.enter();
    retargetWithResidualPreedit(input);
    input.preedit(nullptr, 0, 0);
    input.done(input.commits());
    input.take();
    sendCommit(input, "ni", input.commits());
    check(input.take().empty(), "The commit after a separate clear is still the old field's");
}

// A late batch can carry a delete, meant for the text around the old field's caret.
void lateBatchWithDeleteSurroundingIsDropped() {
    test::FakeTextInput input;
    input.enter();
    retargetWithResidualPreedit(input, u"ab");
    input.preedit(nullptr, 0, 0);
    input.deleteSurrounding(1, 0);
    input.commit("ni");
    input.done(input.commits());
    check(input.take().empty(), "Nothing of the old field's batch reaches the new field");
}

// The compositor answers several commits with one `done`, so the old field's events and the new field's can share a
// batch. Only what arrived after the compositor got to the new field's enable is the new field's.
void sharedDoneDeliversOnlyTheNewFieldsInput() {
    test::FakeTextInput input;
    input.enter();
    retargetWithResidualPreedit(input, u"ab");
    input.deleteSurrounding(1, 0);
    input.commit("ni");
    input.acknowledge();
    input.preedit("x", 1, 1);
    input.done(input.commits());
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].preedit == u"x" && edits[0].commit.empty() &&
              edits[0].deleteBefore == 0 && edits[0].deleteAfter == 0,
          "Only the new field's preedit is delivered");
}

// What the user types in the new field arrives as usual, also when it spells the same text.
void newFieldInputIsDeliveredAfterTheLateCommit() {
    test::FakeTextInput input;
    input.enter();
    retargetWithResidualPreedit(input);
    sendCommit(input, "ni", input.commits());
    input.take();
    input.acknowledge();

    sendPreedit(input, "ni");
    auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].preedit == u"ni", "The new composition is delivered");
    sendCommit(input, "ni", input.commits());
    edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].commit == u"ni",
          "Its commit is delivered, though it equals the old field's text");
}

// When the input method sent nothing late, the first thing typed in the new field is not mistaken for it, even when it
// is a commit with no preedit before it and spells the old field's preedit.
void firstDirectCommitInTheNewFieldIsDeliveredWithoutALateCommit() {
    test::FakeTextInput input;
    input.enter();
    retargetWithResidualPreedit(input);
    input.acknowledge();
    input.done(input.commits()); // the compositor's bare acknowledgement
    check(input.take().empty(), "A bare done delivers nothing");
    input.commit("ni");
    input.done(input.commits());
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].commit == u"ni",
          "The new field's direct commit is delivered");
}

// A commit the input method sends in response to a field that composed nothing is real input.
void commitIsDeliveredWhenTheOldFieldComposedNothing() {
    test::FakeTextInput input;
    input.enter();
    giveInputTo(input, 1);
    input.ime().update(std::nullopt, {}, false);
    giveInputTo(input, 2);
    sendCommit(input, "ni", input.commits());
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].commit == u"ni",
          "Without a residual composition nothing is held back");
}

// A leave ends the old field's turn: what comes after a new enter is new.
void commitAfterReenterIsDelivered() {
    test::FakeTextInput input;
    input.enter();
    giveInputTo(input, 1);
    sendPreedit(input, "ni");
    input.take();
    input.ime().update(std::nullopt, {}, false);
    input.leave();
    input.enter();
    giveInputTo(input, 2);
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
    // Focus a field and let the compositor get as far as its enable. A test that needs the time before that calls
    // ImeHostWorld::focusEnd.
    void focusEnd(TextFieldHandle& field) {
        ImeHostWorld::focusEnd(field);
        input.acknowledge();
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
    world.input.acknowledge();

    sendPreedit(world.input, "x");
    sendCommit(world.input, "x", world.input.commits());
    world.drain();
    check(world.text("second") == u"x" && world.text("first") == u"abni",
          "What the user types in the second field lands there");
}

// The new field's first input is a commit that spells what the old field composed, and nothing was late.
void theNextFieldShowsADirectCommitThatSpellsTheOldPreedit() {
    WaylandWorld world;
    world.focusEnd(world.first);
    sendPreedit(world.input, "ni");
    world.drain();
    world.focusEnd(world.second);
    world.input.commit("ni");
    world.input.done(world.input.commits());
    world.drain();
    check(world.text("first") == u"abni" && world.text("second") == u"ni", "The second field shows what was typed");
}

// The late batch deletes around a caret: the field that now has the input method keeps its text.
void lateDeleteDoesNotTouchTheNextField() {
    WaylandWorld world;
    world.focusEnd(world.second);
    sendPreedit(world.input, "ni");
    world.drain();
    world.ImeHostWorld::focusEnd(world.first);
    world.input.preedit(nullptr, 0, 0);
    world.input.deleteSurrounding(1, 0);
    world.input.commit("ni");
    world.input.done(world.input.commits());
    world.drain();
    check(world.text("first") == u"ab" && world.text("second") == u"ni",
          "The late batch changes neither field");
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
    giveInputTo(input, 1);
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
    giveInputTo(input, 1);
    sendPreedit(input, "ni");
    input.take();
    input.leave();
    sendCommit(input, "ni", input.commits());
    check(input.take().empty(), "Nothing is delivered after the leave");
    input.enter();
    giveInputTo(input, 1);
    sendPreedit(input, "x");
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 1 && edits[0].preedit == u"x",
          "The field composes again after the surface is entered");
}
}

// Legacy case: normal_composition_is_delivered
TEST(WaylandIme, normalCompositionIsDelivered) {
    normalCompositionIsDelivered();
}

// Legacy case: same_field_keeps_delivering
TEST(WaylandIme, sameFieldKeepsDelivering) {
    sameFieldKeepsDelivering();
}

// Legacy case: batch_from_before_enable_is_dropped
TEST(WaylandIme, batchFromBeforeEnableIsDropped) {
    batchFromBeforeEnableIsDropped();
}

// Legacy case: late_commit_at_the_enable_serial_is_dropped
TEST(WaylandIme, lateCommitAtTheEnableSerialIsDropped) {
    lateCommitAtTheEnableSerialIsDropped();
}

// Legacy case: late_commit_after_direct_retarget_is_dropped
TEST(WaylandIme, lateCommitAfterDirectRetargetIsDropped) {
    lateCommitAfterDirectRetargetIsDropped();
}

// Legacy case: late_commit_of_another_text_is_dropped
TEST(WaylandIme, lateCommitOfAnotherTextIsDropped) {
    lateCommitOfAnotherTextIsDropped();
}

// Legacy case: late_batch_with_preedit_clear_is_dropped
TEST(WaylandIme, lateBatchWithPreeditClearIsDropped) {
    lateBatchWithPreeditClearIsDropped();
}

// Legacy case: preedit_clear_before_the_late_commit_does_not_let_it_through
TEST(WaylandIme, preeditClearBeforeTheLateCommitDoesNotLetItThrough) {
    preeditClearBeforeTheLateCommitDoesNotLetItThrough();
}

// Legacy case: late_batch_with_delete_surrounding_is_dropped
TEST(WaylandIme, lateBatchWithDeleteSurroundingIsDropped) {
    lateBatchWithDeleteSurroundingIsDropped();
}

// Legacy case: shared_done_delivers_only_the_new_fields_input
TEST(WaylandIme, sharedDoneDeliversOnlyTheNewFieldsInput) {
    sharedDoneDeliversOnlyTheNewFieldsInput();
}

// Legacy case: new_field_input_is_delivered_after_the_late_commit
TEST(WaylandIme, newFieldInputIsDeliveredAfterTheLateCommit) {
    newFieldInputIsDeliveredAfterTheLateCommit();
}

// Legacy case: first_direct_commit_in_the_new_field_is_delivered_without_a_late_commit
TEST(WaylandIme, firstDirectCommitInTheNewFieldIsDeliveredWithoutALateCommit) {
    firstDirectCommitInTheNewFieldIsDeliveredWithoutALateCommit();
}

// Legacy case: commit_is_delivered_when_the_old_field_composed_nothing
TEST(WaylandIme, commitIsDeliveredWhenTheOldFieldComposedNothing) {
    commitIsDeliveredWhenTheOldFieldComposedNothing();
}

// Legacy case: commit_after_reenter_is_delivered
TEST(WaylandIme, commitAfterReenterIsDelivered) {
    commitAfterReenterIsDelivered();
}

// Legacy case: late_commit_does_not_write_into_the_next_field
TEST(WaylandIme, lateCommitDoesNotWriteIntoTheNextField) {
    lateCommitDoesNotWriteIntoTheNextField();
}

// Legacy case: the_next_field_shows_a_direct_commit_that_spells_the_old_preedit
TEST(WaylandIme, theNextFieldShowsADirectCommitThatSpellsTheOldPreedit) {
    theNextFieldShowsADirectCommitThatSpellsTheOldPreedit();
}

// Legacy case: late_delete_does_not_touch_the_next_field
TEST(WaylandIme, lateDeleteDoesNotTouchTheNextField) {
    lateDeleteDoesNotTouchTheNextField();
}

// Legacy case: commit_without_focus_move_writes_once
TEST(WaylandIme, commitWithoutFocusMoveWritesOnce) {
    commitWithoutFocusMoveWritesOnce();
}

// Legacy case: composition_starts_updates_and_commits
TEST(WaylandIme, compositionStartsUpdatesAndCommits) {
    compositionStartsUpdatesAndCommits();
}

// Legacy case: emptied_preedit_cancels
TEST(WaylandIme, emptiedPreeditCancels) {
    emptiedPreeditCancels();
}

// Legacy case: preedit_caret_is_converted_to_utf16
TEST(WaylandIme, preeditCaretIsConvertedToUtf16) {
    preeditCaretIsConvertedToUtf16();
}

// Legacy case: surrounding_text_is_deleted_with_the_commit
TEST(WaylandIme, surroundingTextIsDeletedWithTheCommit) {
    surroundingTextIsDeletedWithTheCommit();
}

// Legacy case: batch_after_leave_is_dropped
TEST(WaylandIme, batchAfterLeaveIsDropped) {
    batchAfterLeaveIsDropped();
}
