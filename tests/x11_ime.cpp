#include <gtest/gtest.h>
// X11Ime against XIM callbacks a test calls by hand (no X server, no input method framework), and the same calls behind
// a HostSession. The fixtures are tests/x11_input_method_fixture.hpp and tests/ime_host_fixture.hpp.
#include "check.hpp"
#include "ime_host_fixture.hpp"
#include "x11_input_method_fixture.hpp"

using namespace isoduo;
using detail::ImeState;
using test::check;
using test::xim;

namespace {
constexpr Rect caretRect{10, 20, 1, 16};
ImeState stateFor(std::uint64_t target, Rect caret = caretRect) { return {target, caret, u"", 0, 0, false}; }

void compositionStartsAndUpdates() {
    test::FakeInputContext input;
    input.ime().update(stateFor(1));
    check(xim.alive() == 1, "The focused field has an input context");
    input.start();
    input.draw(1, 0, 0, "n");
    auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 1 && edits[0].replacePreedit && edits[0].preedit == u"n" &&
              edits[0].cursor == 1,
          "The first draw is the preedit of the focused field");
    input.draw(2, 1, 0, "i");
    edits = input.take();
    check(edits.size() == 1 && edits[0].preedit == u"ni" && edits[0].cursor == 2, "An insertion extends the preedit");
    input.drawWide(1, 0, 2, L"你好");
    edits = input.take();
    check(edits.size() == 1 && edits[0].preedit == u"你好" && edits[0].cursor == 1,
          "Wide characters replace a range");
}

// XIM counts characters; the framework counts UTF-16 units.
void positionsAreConvertedToUtf16() {
    test::FakeInputContext input;
    input.ime().update(stateFor(1));
    input.draw(1, 0, 0, "\xF0\xA0\xAE\xB7\xE4\xBD\xA0"); // a supplementary character, then a BMP one
    auto edits = input.take();
    check(edits.size() == 1 && edits[0].preedit == u"\U00020BB7你" && edits[0].cursor == 2,
          "The caret after the first character is past its surrogate pair");
    check(input.moveCaret(2) == 2, "The client answers its caret in characters");
    edits = input.take();
    check(edits.size() == 1 && edits[0].cursor == 3, "A caret move publishes the new position");
    check(input.moveCaret(0, XIMForwardChar) == 2 && input.take().empty(),
          "A relative move is answered with the caret kept, and publishes nothing");
}

void compositionCommits() {
    test::FakeInputContext input;
    input.ime().update(stateFor(1));
    input.start();
    input.draw(2, 0, 0, "ni");
    input.take();
    input.draw(0, 0, 2, nullptr);
    input.done();
    input.take();
    input.commit("\xE4\xBD\xA0");
    auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 1 && edits[0].commit == u"你" && !edits[0].replacePreedit,
          "The commit event's string is delivered to the composing field");
    input.commit(std::string(70, 'a'));
    edits = input.take();
    check(edits.size() == 1 && edits[0].commit == std::u16string(70, u'a'), "A long commit is delivered whole");
}

// Only committed text is taken from the key handling; a key the application may use goes on to it.
void ordinaryKeysPassThrough() {
    test::FakeInputContext input;
    input.ime().update(stateFor(1));
    std::u16string text;
    check(!input.key(38, 0, "a", XLookupBoth, text) && text == u"a", "A key with a symbol is dispatched with its text");
    text.clear();
    check(!input.key(38, ControlMask, "\x01", XLookupChars, text), "A Ctrl chord stays a shortcut");
    check(input.take().empty(), "Neither key is delivered as input method text");
    text.clear();
    check(input.key(38, 0, "\xE4\xBD\xA0", XLookupChars, text), "Text without a symbol is the input method's");
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].commit == u"你", "It is delivered as a commit");
}

void compositionCancels() {
    test::FakeInputContext input;
    input.ime().update(stateFor(1));
    input.start();
    input.draw(2, 0, 0, "ni");
    input.take();
    input.draw(0, 0, 2, nullptr);
    auto edits = input.take();
    check(edits.size() == 1 && edits[0].replacePreedit && edits[0].preedit.empty() && edits[0].commit.empty(),
          "Deleting the whole preedit cancels it");
    input.draw(1, 0, 0, "x");
    input.take();
    input.done();
    edits = input.take();
    check(edits.size() == 1 && edits[0].replacePreedit && edits[0].preedit.empty(),
          "The end of the preedit discards what is left of it");
}

void focusSwitchReplacesTheContext() {
    test::FakeInputContext input;
    input.ime().update(stateFor(1));
    input.draw(2, 0, 0, "ni");
    input.take();
    input.ime().update(stateFor(2));
    check(xim.destroyed == 1 && xim.alive() == 1, "The new field gets its own input context");
    input.draw(1, 0, 0, "x");
    auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 2 && edits[0].preedit == u"x",
          "It composes from an empty preedit for the new target");
    input.ime().update(std::nullopt);
    check(xim.alive() == 0, "Leaving text input destroys the context");
    std::u16string text;
    check(!input.key(38, 0, "", XLookupKeySym, text) && input.take().empty(), "A key then is an ordinary key");
}

void caretFollowsTheField() {
    test::FakeInputContext input;
    input.ime().update(stateFor(1));
    check(xim.spot.x == 10 && xim.spot.y == 36, "The candidate window is placed under the caret");
    input.ime().update(stateFor(1, {30, 50, 1, 16}));
    check(xim.spot.x == 30 && xim.spot.y == 66 && xim.created == 1, "It follows the caret of the same field");
}

void disconnectedInputMethodCancels() {
    test::FakeInputContext input;
    input.ime().update(stateFor(1));
    input.draw(2, 0, 0, "ni");
    input.take();
    input.disconnect();
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].replacePreedit && edits[0].preedit.empty() && !input.ime().open(),
          "The composition is discarded and the input method is closed");
    input.ime().update(stateFor(2));
    check(xim.created == 1, "No context is created without an input method");
}

// An input method that draws its own preedit sends only commits.
void inputMethodWithoutPreeditCallbacksStillCommits() {
    test::FakeInputContext input(XIMPreeditNothing | XIMStatusNothing);
    input.ime().update(stateFor(1));
    input.commit("\xE4\xBD\xA0");
    const auto edits = input.take();
    check(edits.size() == 1 && edits[0].target == 1 && edits[0].commit == u"你" && !xim.draw.callback,
          "The commit arrives with no preedit callback registered");
}

// The same calls behind a HostSession.
struct X11World : test::ImeHostWorld {
    test::FakeInputContext input;
    X11World() {
        window.inputMethod = [this](const std::optional<ImeState>& state, bool) { input.ime().update(state); };
    }
    void drain() { ImeHostWorld::drain(input.take()); }
};

void fieldFollowsAComposition() {
    X11World world;
    world.focusEnd(world.first);
    world.input.start();
    world.input.draw(1, 0, 0, "n");
    world.drain();
    check(world.session.composing() && world.preedit("first") == u"n", "The first draw starts a composition");
    world.input.draw(2, 1, 0, "i");
    world.drain();
    check(world.preedit("first") == u"ni" && world.text("first") == u"ab",
          "A later draw updates it and the committed text is unchanged");
    world.input.draw(0, 0, 2, nullptr);
    world.input.done();
    world.input.commit("\xE4\xBD\xA0");
    world.drain();
    check(!world.session.composing() && world.preedit("first").empty() && world.text("first") == u"ab你",
          "The commit is written once");
}

void fieldKeepsItsTextWhenTheCompositionIsCanceled() {
    X11World world;
    world.focusEnd(world.first);
    world.input.draw(2, 0, 0, "ni");
    world.drain();
    world.input.draw(0, 0, 2, nullptr);
    world.input.done();
    world.drain();
    check(!world.session.composing() && world.preedit("first").empty() && world.text("first") == u"ab",
          "The composition is gone and the text is unchanged");
}

void focusSwitchKeepsTheCompositionInItsField() {
    X11World world;
    world.focusEnd(world.first);
    world.input.draw(2, 0, 0, "ni");
    world.drain();
    check(bool(world.second.focus()), "The application moves the focus");
    world.sync();
    check(world.text("first") == u"abni", "The residual composition is written into the field it was typed in");
    world.input.draw(1, 0, 0, "x");
    world.drain();
    check(world.preedit("second") == u"x" && world.text("first") == u"abni", "The second field composes its own");
    world.input.commit("x");
    world.drain();
    check(world.text("second") == u"x" && world.text("first") == u"abni", "And receives its commit");
}
}

// Legacy case: composition_starts_and_updates
TEST(X11Ime, compositionStartsAndUpdates) {
    compositionStartsAndUpdates();
}

// Legacy case: positions_are_converted_to_utf16
TEST(X11Ime, positionsAreConvertedToUtf16) {
    positionsAreConvertedToUtf16();
}

// Legacy case: composition_commits
TEST(X11Ime, compositionCommits) {
    compositionCommits();
}

// Legacy case: ordinary_keys_pass_through
TEST(X11Ime, ordinaryKeysPassThrough) {
    ordinaryKeysPassThrough();
}

// Legacy case: composition_cancels
TEST(X11Ime, compositionCancels) {
    compositionCancels();
}

// Legacy case: focus_switch_replaces_the_context
TEST(X11Ime, focusSwitchReplacesTheContext) {
    focusSwitchReplacesTheContext();
}

// Legacy case: caret_follows_the_field
TEST(X11Ime, caretFollowsTheField) {
    caretFollowsTheField();
}

// Legacy case: disconnected_input_method_cancels
TEST(X11Ime, disconnectedInputMethodCancels) {
    disconnectedInputMethodCancels();
}

// Legacy case: input_method_without_preedit_callbacks_still_commits
TEST(X11Ime, inputMethodWithoutPreeditCallbacksStillCommits) {
    inputMethodWithoutPreeditCallbacksStillCommits();
}

// Legacy case: field_follows_a_composition
TEST(X11Ime, fieldFollowsAComposition) {
    fieldFollowsAComposition();
}

// Legacy case: field_keeps_its_text_when_the_composition_is_canceled
TEST(X11Ime, fieldKeepsItsTextWhenTheCompositionIsCanceled) {
    fieldKeepsItsTextWhenTheCompositionIsCanceled();
}

// Legacy case: focus_switch_keeps_the_composition_in_its_field
TEST(X11Ime, focusSwitchKeepsTheCompositionInItsField) {
    focusSwitchKeepsTheCompositionInItsField();
}
