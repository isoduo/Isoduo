#include <gtest/gtest.h>
#include "core_internal.hpp"
// #83 word and paragraph selection: double click, triple click, drag by unit, Ctrl+arrow and Ctrl+Backspace/Delete,
// through the public text handle, the pointer entry the host uses and the semantic layer. Expected ranges are worked
// out by hand in each case. A fake dictionary breaker with fixed rules stands in for ICU, whose real dictionary is
// exercised separately with --icu (CTest suite word_select_icu, skipped without system ICU).
#include "check.hpp"
#include "fake_measure.hpp"
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include "text_unit_expectations.hpp"
#include "word_break.hpp"
#include <cstring>
#include <iostream>
using namespace isoduo;
using test::check;

namespace {
KeyPress press(Key key, bool shift = false, bool control = false) { return {.key = key, .shift = shift, .ctrl = control}; }

// A dictionary stand-in with fixed rules: the scriptRun words, except that a run of Chinese characters
// is cut into pieces of two. 設定管理示範 -> 設定|管理|示範; the last piece may be one character.
struct PairBreaker final : detail::WordBreaker {
    bool boundaries(std::u16string_view text, std::vector<unsigned>& out) const override {
        std::vector<unsigned> runs;
        if (!detail::scriptRunBreaker().boundaries(text, runs)) return false;
        auto han = [&](unsigned i) { return text[i] >= 0x4e00 && text[i] <= 0x9fff; };
        for (std::size_t k = 0; k < runs.size(); ++k) {
            out.push_back(runs[k]);
            const unsigned from = runs[k], to = k + 1 < runs.size() ? runs[k + 1] : static_cast<unsigned>(text.size());
            if (from < to && han(from)) for (unsigned at = from + 2; at < to; at += 2) out.push_back(at);
        }
        return true;
    }
};
// A dictionary that is not there: the library could not be loaded.
struct FailingBreaker final : detail::WordBreaker {
    mutable int calls = 0;
    bool boundaries(std::u16string_view, std::vector<unsigned>&) const override { ++calls; return false; }
};

struct Field {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner; TextFieldHandle handle;
    explicit Field(std::u16string value, bool multiline = false, WordSegmentation mode = WordSegmentation::dictionary,
                   std::shared_ptr<const detail::WordBreaker> breaker = std::make_shared<PairBreaker>()) {
        ComponentConfig component{.id = "t", .value = value, .multiline = multiline, .visibleLines = 4};
        auto model = std::make_shared<std::u16string>(std::move(value));
        auto query = ui.addTextField(std::move(component));
        check(bool(query), "Create the text field");
        handle = test::requireValue(query);
        check(bool(handle.connectSource({[model] { return *model; }, test::ignoreNotifications})), "Connect a source");
        check(bool(handle.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; })), "Connect a write");
        host().setWordBreaker(std::move(breaker));
        check(bool(handle.setWordSegmentation(mode)), "Choose the segmentation");
    }
    detail::UiState& host() { return detail::access(ui); }
    Selection selection() { return host().editSnapshot("t")->selection; }
    std::u16string text() { return host().text("t"); }
    // The selected range after a double click on the character starting at `offset`.
    TextSpan doubleClicked(unsigned offset) {
        check(bool(handle.doubleClick(offset)), "Double click");
        auto s = selection();
        return {std::min(s.anchor, s.caret), std::max(s.anchor, s.caret)};
    }
};

void doubleClickSelectsTheWordAndTheSpaceAfterIt() {
    // 設定|管理| |abc|,| |12
    Field f(u"設定管理 abc, 12");
    check(f.doubleClicked(1) == TextSpan{0, 2}, "A word followed by another word takes no extra space");
    check(f.doubleClicked(2) == TextSpan{2, 5}, "管理 takes the space after it");
    check(f.doubleClicked(6) == TextSpan{5, 8}, "abc stops at the comma, which is another word");
    check(f.doubleClicked(11) == TextSpan{10, 12}, "The last word has no space to take");
}

void punctuationAndSpacesStandAloneAndTheEndSelectsTheLastWord() {
    Field f(u"abc,  def");  // abc|,|  |def
    check(f.doubleClicked(3) == TextSpan{3, 4}, "A punctuation mark is selected alone, without the spaces after it");
    check(f.doubleClicked(4) == TextSpan{4, 6} && f.doubleClicked(5) == TextSpan{4, 6}, "A run of spaces is selected as one");
    check(f.doubleClicked(9) == TextSpan{6, 9}, "Past the end of the text the last word is selected");
    Field trailing(u"abc def  ");
    check(trailing.doubleClicked(9) == TextSpan{4, 9}, "Past trailing spaces the last word is selected with them");
    Field closing(u"abc.");
    check(closing.doubleClicked(4) == TextSpan{3, 4}, "A last word that is a punctuation mark is selected alone");
    Field blank(u"   ");
    check(blank.doubleClicked(1) == TextSpan{0, 3}, "A text of spaces selects the run");
    Field empty(u"");
    check(empty.doubleClicked(0) == TextSpan{0, 0}, "An empty field selects nothing");
    check(f.handle.doubleClick(10).status == Status::invalidValue, "An offset past the end is invalid");
}

void tripleClickSelectsEverythingInASingleLineFieldAndAParagraphInAMultiLineOne() {
    Field single(u"設定管理 abc");
    check(bool(single.handle.tripleClick(1)) && single.selection().anchor == 0 && single.selection().caret == 8, "Single line: everything");
    check(bool(single.handle.tripleClick(8)) && single.selection().anchor == 0 && single.selection().caret == 8, "Single line: past the end too");
    // a0 b1 ' '2 c3 d4 LF5 e6 f7 ' '8 g9 h10 LF11 LF12 i13 j14
    Field multi(u"ab cd\nef gh\n\nij", true);
    auto triple = [&](unsigned at) {
        check(bool(multi.handle.tripleClick(at)), "Triple click");
        return TextSpan{multi.selection().anchor, multi.selection().caret};
    };
    check(triple(7) == TextSpan{6, 11}, "A paragraph does not include its line feed");
    check(triple(5) == TextSpan{0, 5}, "A click on the line feed belongs to the paragraph it ends");
    check(triple(11) == TextSpan{6, 11}, "Likewise for the second line feed");
    check(triple(12) == TextSpan{12, 12}, "An empty paragraph selects nothing but takes the caret there");
    check(triple(14) == TextSpan{13, 15} && triple(15) == TextSpan{13, 15}, "The last paragraph, and past the end of it");
    check(test::requireValue(multi.handle.paragraphAt(8)) == TextSpan{6, 11}, "paragraph_at reports the same range");
}

void doubleClickInAMultiLineFieldStaysInItsParagraph() {
    Field f(u"ab cd\nef gh\n\nij", true);
    check(f.doubleClicked(5) == TextSpan{3, 5}, "On the line feed the last word of that line is selected");
    check(f.doubleClicked(12) == TextSpan{12, 12}, "On an empty line nothing is selected");
    check(f.doubleClicked(15) == TextSpan{13, 15}, "Past the end the last word is selected");
    check(f.doubleClicked(6) == TextSpan{6, 9}, "ef takes its space but nothing from the next line");
    check(f.doubleClicked(9) == TextSpan{9, 11}, "gh is the last word of its line and takes no line feed");
}

// Isoduo 設定管理示範（第 12 版），OK。 with every index worked out:
// Isoduo 0..5, space 6, 設7 定8 管9 理10 示11 範12, （13, 第14, space 15, 1 16, 2 17, space 18, 版19, ）20, ，21, O22, K23, 。24
constexpr const char16_t* mixed = u"Isoduo 設定管理示範（第 12 版），OK。";
void theThreeSegmentationsSplitMixedTextDifferentlyAndSwitchAtOnce() {
    Field f(mixed, false, WordSegmentation::perCharacter);
    check(f.doubleClicked(2) == TextSpan{0, 7}, "Latin letters are one word and take the space");
    check(f.doubleClicked(7) == TextSpan{7, 8} && f.doubleClicked(11) == TextSpan{11, 12}, "Per character: each Chinese character is a word");
    check(f.doubleClicked(13) == TextSpan{13, 14} && f.doubleClicked(21) == TextSpan{21, 22}, "Each punctuation mark is a word");
    check(f.doubleClicked(14) == TextSpan{14, 16} && f.doubleClicked(16) == TextSpan{16, 19}, "第 and 12 each take the space after them");
    check(f.doubleClicked(22) == TextSpan{22, 24} && f.doubleClicked(6) == TextSpan{6, 7}, "OK is one word; a single space stands alone");
    check(bool(f.handle.setWordSegmentation(WordSegmentation::scriptRun)), "Switch while the field is in use");
    check(f.doubleClicked(7) == TextSpan{7, 13} && f.doubleClicked(12) == TextSpan{7, 13}, "Script run: the six characters are one word");
    check(f.doubleClicked(2) == TextSpan{0, 7}, "Latin and digits behave as before");
    check(bool(f.handle.setWordSegmentation(WordSegmentation::dictionary)), "Switch to the dictionary");
    check(f.doubleClicked(7) == TextSpan{7, 9} && f.doubleClicked(11) == TextSpan{11, 13}, "Dictionary (fixed pairs): 設定|管理|示範");
    check(test::requireValue(f.handle.wordSegmentation()) == WordSegmentation::dictionary && test::requireValue(f.handle.wordSegmentationInUse()) == WordSegmentation::dictionary,
          "The mode as set and the mode in use agree while the dictionary works");
    check(test::requireValue(f.handle.wordAt(8)) == TextSpan{7, 9}, "word_at reports what the double click selected");
}

void aFailingDictionaryFallsBackToPerCharacterWithoutInterrupting() {
    auto broken = std::make_shared<FailingBreaker>();
    Field f(mixed, false, WordSegmentation::dictionary, broken);
    check(f.doubleClicked(9) == TextSpan{9, 10}, "A failing dictionary segments per character");
    check(test::requireValue(f.handle.wordSegmentation()) == WordSegmentation::dictionary, "The mode as set stays the dictionary");
    check(test::requireValue(f.handle.wordSegmentationInUse()) == WordSegmentation::perCharacter, "The mode in use reports the fallback");
    check(bool(f.handle.setWordSegmentation(WordSegmentation::scriptRun)) && test::requireValue(f.handle.wordSegmentationInUse()) == WordSegmentation::scriptRun,
          "Another mode is not affected by the failure");
    f.handle.setWordSegmentation(WordSegmentation::perCharacter);
    const int calls = broken->calls;
    f.handle.doubleClick(3);
    check(broken->calls == calls, "The rule modes never ask the dictionary");
}

void readOnlyFieldsSelectButDisabledOnesDoNothing() {
    Field f(u"ab cd ef");
    check(bool(f.handle.readOnly(true)), "Make it read-only");
    check(f.doubleClicked(3) == TextSpan{3, 6}, "A read-only field still selects a word");
    check(bool(f.handle.tripleClick(1)) && f.selection().caret == 8, "And a paragraph");
    check(bool(f.handle.enable(false)), "Disable it");
    check(f.handle.doubleClick(3).status == Status::disabled && f.handle.selectWord(3).status == Status::disabled, "A disabled field refuses");
    check(f.handle.tripleClick(1).status == Status::disabled && f.handle.selectParagraph(1).status == Status::disabled, "Also a triple click");
}

void composingRefusesWordSelectionLikeASingleClickDoes() {
    Field f(u"abc def");
    auto& host = f.host();
    host.focus("t");
    host.select("t", 3, 3);
    check(bool(host.compositionUpdate(u"你", 1)), "Start composing");
    check(f.handle.doubleClick(5).status == Status::busy && f.handle.tripleClick(5).status == Status::busy && f.handle.selectWord(5).status == Status::busy,
          "Word and paragraph selection wait for the input method, as select() does");
    check(host.select("t", 0, 1).status == Status::busy, "The single-click path reports the same status");
    check(host.keyDown(press(Key::right, false, true)).status == Status::busy && host.keyDown(press(Key::backspace, false, true)).status == Status::busy,
          "Ctrl+arrow and Ctrl+Backspace belong to the input method");
    check(f.text() == u"abc def" && f.selection().caret == 3, "Nothing changed meanwhile");
    check(bool(f.handle.wordAt(5)) && test::requireValue(f.handle.wordAt(5)) == TextSpan{4, 7}, "Queries stay available");
    host.compositionCancel();
    check(bool(f.handle.doubleClick(5)) && f.selection().anchor == 4 && f.selection().caret == 7, "Afterwards it works again");
}

void keyboardMovesByTheSameWordStops() {
    // a0 b1 c2 ' '3 ' '4 d5 e6 f7 ,8 ' '9 設10 定11 管12 理13: stops 0 5 8 10 12 14
    Field f(u"abc  def, 設定管理");
    auto& host = f.host();
    host.focus("t");
    host.select("t", 0, 0);
    std::vector<unsigned> seen;
    for (int i = 0; i < 7; ++i) { host.keyDown(press(Key::right, false, true)); seen.push_back(f.selection().caret); }
    check(seen == std::vector<unsigned>{5, 8, 10, 12, 14, 14, 14}, "Ctrl+Right skips spaces, stops at every punctuation mark and at the end");
    seen.clear();
    for (int i = 0; i < 7; ++i) { host.keyDown(press(Key::left, false, true)); seen.push_back(f.selection().caret); }
    check(seen == std::vector<unsigned>{12, 10, 8, 5, 0, 0, 0}, "Ctrl+Left goes back to the start of each word");
    host.select("t", 6, 6);
    host.keyDown(press(Key::right, false, true));
    check(f.selection().caret == 8, "From the middle of a word Ctrl+Right goes to the next stop");
    host.select("t", 6, 6);
    host.keyDown(press(Key::left, false, true));
    check(f.selection().caret == 5, "From the middle of a word Ctrl+Left goes to its start");
    check(test::requireValue(f.handle.nextWordStop(0)) == 5 && test::requireValue(f.handle.previousWordStop(14)) == 12 && test::requireValue(f.handle.nextWordStop(14)) == 14 && test::requireValue(f.handle.previousWordStop(0)) == 0,
          "The stop queries answer the same");
    host.select("t", 0, 0);
    host.keyDown(press(Key::right, true, true));
    check(f.selection().anchor == 0 && f.selection().caret == 5, "Ctrl+Shift+Right extends");
    host.keyDown(press(Key::right, true, true));
    check(f.selection().anchor == 0 && f.selection().caret == 8, "and keeps extending");
    host.keyDown(press(Key::left, true, true));
    check(f.selection().anchor == 0 && f.selection().caret == 5, "Ctrl+Shift+Left shrinks");
    host.select("t", 3, 6);
    host.keyDown(press(Key::right, false, true));
    check(f.selection().anchor == 8 && f.selection().caret == 8, "Without Shift a selection collapses to the stop after its caret");
}

void aLineFeedIsAStopInAMultiLineField() {
    Field f(u"ab\ncd ef", true);  // ab|LF|cd| |ef : stops 0 2 3 6 8
    auto& host = f.host();
    host.focus("t");
    host.select("t", 0, 0);
    std::vector<unsigned> seen;
    for (int i = 0; i < 5; ++i) { host.keyDown(press(Key::right, false, true)); seen.push_back(f.selection().caret); }
    check(seen == std::vector<unsigned>{2, 3, 6, 8, 8}, "Ctrl+Right stops before and after each line feed");
    seen.clear();
    for (int i = 0; i < 5; ++i) { host.keyDown(press(Key::left, false, true)); seen.push_back(f.selection().caret); }
    check(seen == std::vector<unsigned>{6, 3, 2, 0, 0}, "Ctrl+Left stops the same places");
}

void ctrlBackspaceAndDeleteRemoveExactlyUpToTheStop() {
    Field f(u"abc  def, 設定管理");
    auto& host = f.host();
    host.focus("t");
    host.select("t", 14, 14);
    check(bool(host.keyDown(press(Key::backspace, false, true))) && f.text() == u"abc  def, 設定", "Ctrl+Backspace removes the word before the caret");
    host.select("t", 8, 8);
    check(test::requireValue(f.handle.previousWordStop(8)) == 5, "The stop before 8 is 5");
    host.keyDown(press(Key::backspace, false, true));
    check(f.text() == u"abc  , 設定" && f.selection().caret == 5, "It removed exactly up to that stop");
    check(test::requireValue(f.handle.nextWordStop(5)) == 7, "The stop after 5 is 7, past the comma and the space");
    host.keyDown(press(Key::del, false, true));
    check(f.text() == u"abc  設定" && f.selection().caret == 5, "Ctrl+Delete removed exactly up to that stop");
    check(bool(host.undo("t")) && f.text() == u"abc  , 設定", "One Ctrl+Delete is one undo step");
    check(bool(host.undo("t")) && f.text() == u"abc  def, 設定", "One Ctrl+Backspace is one undo step");
    host.select("t", 2, 7);
    host.keyDown(press(Key::backspace, false, true));
    check(f.text() == u"abf, 設定" && f.selection().caret == 2, "With a selection only the selection is deleted");
    host.select("t", 0, 3);
    host.keyDown(press(Key::del, false, true));
    check(f.text() == u", 設定" && f.selection().caret == 0, "Ctrl+Delete with a selection deletes just that too");
    Field g(u"abc");
    g.host().focus("t");
    g.host().select("t", 0, 0);
    check(bool(g.host().keyDown(press(Key::backspace, false, true))) && g.text() == u"abc" && g.host().undo("t").status == Status::emptyHistory,
          "Ctrl+Backspace at the start changes nothing and records nothing");
    g.host().select("t", 3, 3);
    check(bool(g.host().keyDown(press(Key::del, false, true))) && g.text() == u"abc" && g.host().undo("t").status == Status::emptyHistory,
          "Ctrl+Delete at the end changes nothing and records nothing");
}

void readOnlyAndDisabledFieldsKeepTheirTextUnderCtrlBackspace() {
    Field f(u"abc def");
    auto& host = f.host();
    host.focus("t");
    host.select("t", 7, 7);
    f.handle.readOnly(true);
    check(host.keyDown(press(Key::backspace, false, true)).status == Status::readOnly && f.text() == u"abc def", "Read-only: nothing changes and the status says so");
    check(host.keyDown(press(Key::del, false, true)).status == Status::readOnly && f.text() == u"abc def", "Also Ctrl+Delete");
    host.keyDown(press(Key::left, false, true));
    check(f.selection().caret == 4, "Read-only fields still move by words");
    host.keyDown(press(Key::left, true, true));
    check(f.selection().anchor == 4 && f.selection().caret == 0, "and extend by words");
    f.handle.enable(false);
    host.keyDown(press(Key::right, false, true));
    check(f.selection().caret == 0 && f.text() == u"abc def", "A disabled field has no focus to move");
}

constexpr int box = 200;
struct Laid {
    test::FakeMeasure measure; ScrollState scroll; Frame frame; Field& field;
    explicit Laid(Field& f, int width = box) : field(f) { relayout(width); }
    void relayout(int width = box) { frame = arrange(layout::component(field.handle), field.ui, webAppearance(), measure, width, 400, 1.f, scroll); }
    const Placement& placed() const { return *frame.find(field.handle); }
    // The pointer position in the middle of the character starting at `offset`.
    int xOf(unsigned offset) const { return (placed().caretX(offset) + placed().caretX(offset + 1)) / 2; }
    int y() const { return placed().bounds.y + placed().textField.editor.y + 2; }
};

void draggingAfterADoubleClickGrowsByWordsAndKeepsTheFirstWord() {
    Field f(u"aa bb cc dd");  // aa 0-2, space 2, bb 3-5, space 5, cc 6-8, space 8, dd 9-11
    f.host().focus("t");
    Laid laid(f);
    check(bool(f.handle.doubleClick(4)) && f.selection().anchor == 3 && f.selection().caret == 6, "bb and its space");
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(9), laid.y())) && f.selection().anchor == 3 && f.selection().caret == 11, "Dragging into dd selects through it");
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(7), laid.y())) && f.selection().anchor == 3 && f.selection().caret == 9, "Back into cc ends after cc and its space");
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(4), laid.y())) && f.selection().anchor == 3 && f.selection().caret == 6, "Back inside the first word it stays selected");
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(0), laid.y())) && f.selection().anchor == 6 && f.selection().caret == 0, "Before it, the selection starts at the new word and the first word stays");
    check(!test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(0), laid.y())), "Dragging to the same place changes nothing");
}

void draggingAfterATripleClickGrowsByParagraphs() {
    Field f(u"one two\nthree four\nfive", true);  // paragraphs 0-7, 8-18, 19-23
    f.host().focus("t");
    Laid laid(f);
    check(bool(f.handle.tripleClick(10)) && f.selection().anchor == 8 && f.selection().caret == 18, "The middle paragraph");
    const auto& p = laid.placed();
    const int lineH = p.view.lineHeight, top = p.view.text.y;
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, p.view.text.x + 8, top + 2 * lineH + 2)) && f.selection().anchor == 8 && f.selection().caret == 23, "Into the last paragraph");
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, p.view.text.x + 8, top + 2)) && f.selection().anchor == 18 && f.selection().caret == 0, "Into the first paragraph");
}

void aSelectionChangeEndsTheUnitDrag() {
    Field f(u"aa bb cc dd");
    f.host().focus("t");
    Laid laid(f);
    f.handle.doubleClick(4);
    check(bool(f.handle.select(3, 5)), "Select by program");
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(9), laid.y())) && f.selection().anchor == 3 && (f.selection().caret == 9 || f.selection().caret == 10),
          "A drag after an unrelated selection moves by character from its anchor");
    f.handle.doubleClick(4);
    f.host().endTextDrag();
    test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(9), laid.y()));
    check(f.selection().anchor == 3 && f.selection().caret != 11, "After the button is released a stray drag is by character");
}

void draggingAUnitWaitsForTheInputMethod() {
    Field f(u"aa bb cc dd");
    f.host().focus("t");
    Laid laid(f);
    check(bool(f.handle.doubleClick(4)) && bool(f.host().compositionUpdate(u"x", 1)), "Compose over the double-clicked word");
    check(laid.frame.selectTo(f.ui, f.handle, laid.xOf(9), laid.y()).status == Status::busy && f.selection().anchor == 3 && f.selection().caret == 6,
          "A drag leaves the selection alone while the input method composes");
    check(f.host().textPointerDrag("t", {9, false}, 9).status == Status::busy && f.selection().anchor == 3 && f.selection().caret == 6,
          "So does the drag the shared foundation runs");
}

void aNewSegmentationOrTheSameSelectionEndsTheUnitDrag() {
    Field f(u"aa bb cc dd");
    f.host().focus("t");
    Laid laid(f);
    f.handle.doubleClick(4);
    check(bool(f.handle.select(3, 6)), "Select the same range by program");
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(9), laid.y())) && f.selection().anchor == 3 && f.selection().caret != 11,
          "Selecting by program ends the word drag even when the selection is the same");
    f.handle.doubleClick(4);
    check(bool(f.handle.setWordSegmentation(WordSegmentation::scriptRun)), "Change the segmentation");
    check(test::requireValue(laid.frame.selectTo(f.ui, f.handle, laid.xOf(9), laid.y())) && f.selection().anchor == 3 && f.selection().caret != 11,
          "A new segmentation ends the word drag");
}

void clicksCountByTimeDistanceAndTarget() {
    Field f(u"aa bb cc");
    auto second = test::requireValue(f.ui.addTextField({.id = "u", .value = u"aa bb cc"}));
    auto model = std::make_shared<std::u16string>(u"aa bb cc");
    second.connectSource({[model] { return *model; }, [](std::function<void()>) { return [] {}; }});
    second.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    auto& host = f.host();
    std::uint64_t now = 0;
    host.setClickClock([&] { return now; });
    host.setClickSettings({500, 4, 4});
    auto pressAt = [&](std::uint64_t time, int x, int y, std::string_view id = "t") {
        now = time;
        host.textPointerDown(id, {1, false}, 4, x, y, false);
        auto s = host.editSnapshot(id)->selection;
        return TextSpan{std::min(s.anchor, s.caret), std::max(s.anchor, s.caret)};
    };
    check(pressAt(0, 10, 10) == TextSpan{1, 1}, "The first press places the caret at the nearest stop");
    check(pressAt(100, 10, 10) == TextSpan{3, 6}, "A second press in time and place selects the word under the pointer");
    check(pressAt(200, 11, 9) == TextSpan{0, 8}, "A third selects the paragraph");
    check(pressAt(300, 10, 10) == TextSpan{1, 1}, "A fourth goes back to a single click");
    check(pressAt(350, 10, 10) == TextSpan{3, 6}, "and counting starts over from it");
    check(pressAt(1000, 10, 10) == TextSpan{1, 1}, "Too long after the last press is a single click");
    check(pressAt(1100, 13, 10) == TextSpan{1, 1}, "Three pixels away leaves a four pixel wide box centered on the first press");
    check(pressAt(1200, 14, 11) == TextSpan{3, 6}, "One pixel from the new first press is inside the box");
    check(pressAt(1650, 13, 10) == TextSpan{0, 8}, "The third press is judged against the second press's time, not the first's");
    check(pressAt(1700, 13, 10) == TextSpan{1, 1}, "Four presses: back to one");
    check(pressAt(1750, 13, 13) == TextSpan{1, 1}, "Three pixels away vertically leaves the box too");
    check(pressAt(1800, 13, 12) == TextSpan{3, 6}, "One pixel vertically is inside it");
    now = 1850;
    host.textPointerDown("u", {1, false}, 4, 13, 12, false);
    check(host.editSnapshot("u")->selection.anchor == 1 && host.editSnapshot("u")->selection.caret == 1, "A press on another field starts a new run");
    // Without a clock there is no multi-click.
    Field plain(u"aa bb cc");
    plain.host().textPointerDown("t", {1, false}, 4, 10, 10, false);
    plain.host().textPointerDown("t", {1, false}, 4, 10, 10, false);
    check(plain.selection().anchor == 1 && plain.selection().caret == 1, "A host that supplies no clock never reports a double click");
    // Shift extends from the anchor on a single click.
    now = 5000; host.textPointerDown("t", {1, false}, 4, 50, 50, false);
    now = 6000; host.textPointerDown("t", {7, false}, 4, 90, 90, true);
    check(f.selection().anchor == 1 && f.selection().caret == 7, "Shift+click extends the selection");
}

// The UIA word and paragraph units are the double-click words and the triple-click paragraphs: one predicate, shared with
// the UIA seam (tests/uia_demo_client.cpp UA11) through tests/text_unit_expectations.hpp.
bool boundsStartAndEnd(const std::vector<unsigned>& bounds, std::size_t size) { return !bounds.empty() && bounds.front() == 0 && bounds.back() == size; }
void uiaUnitsAreTheDoubleClickWordsAndParagraphsInEveryMode() {
    for (auto mode : {WordSegmentation::dictionary, WordSegmentation::perCharacter, WordSegmentation::scriptRun}) {
        Field f(test::units::text, true, mode);
        const std::u16string text = test::units::text;
        auto pieces = [&](const std::vector<unsigned>& bounds) {
            std::vector<std::u16string> out;
            for (std::size_t i = 0; i + 1 < bounds.size(); ++i) out.push_back(text.substr(bounds[i], bounds[i + 1] - bounds[i]));
            return out;
        };
        check(boundsStartAndEnd(f.host().wordUnitBoundaries("t"), text.size()) && pieces(f.host().wordUnitBoundaries("t")) == test::units::words(),
              "The word units are the shared words");
        check(boundsStartAndEnd(f.host().paragraphBoundaries("t"), text.size()) && pieces(f.host().paragraphBoundaries("t")) == test::units::paragraphs(),
              "The paragraph units are the shared paragraphs");
        const auto bounds = f.host().wordUnitBoundaries("t");
        for (unsigned at = 0; at < text.size(); ++at) {
            if (text[at] == u'\n') continue;  // a click on a line feed means the last word before it, not the line feed
            const auto unit = static_cast<std::size_t>(std::upper_bound(bounds.begin(), bounds.end(), at) - bounds.begin() - 1);
            TextSpan expected{bounds[unit], bounds[unit + 1]};
            if (text[at] == u' ') {  // a click on spaces selects just the run of spaces, even where a unit lets the previous word keep them
                expected = {at, at + 1};
                while (expected.begin > 0 && text[expected.begin - 1] == u' ') --expected.begin;
                while (expected.end < text.size() && text[expected.end] == u' ') ++expected.end;
            }
            check(test::requireValue(f.handle.wordAt(at)) == expected, "A double click selects its unit, or the run of spaces when it lands on spaces");
        }
        check(f.host().wordUnitBoundaries("missing").empty(), "Nothing for an unknown field");
    }
}

// ---- The semantic layer answers like the typed handle --------------------------------------------------
bool has(const NodeSnapshot& node, Verb verb) { return std::find(node.verbs.begin(), node.verbs.end(), verb) != node.verbs.end(); }

void theSemanticLayerReadsSelectsAndQueriesLikeTheTypedHandle() {
    Field f(mixed, false, WordSegmentation::dictionary);
    auto& tree = f.ui.semantics();
    auto node = tree.get({"t"});
    check(bool(node) && test::requireValue(node).wordSegmentation == WordSegmentation::dictionary && test::requireValue(node).wordSegmentationInUse == WordSegmentation::dictionary,
          "The node carries the mode as set and the mode in use");
    for (auto verb : {Verb::setWordSegmentation, Verb::selectWord, Verb::selectParagraph, Verb::doubleClick, Verb::tripleClick})
        check(has(test::requireValue(node), verb), "A text field offers every word verb");
    check(bool(tree.perform({"t"}, Verb::selectWord, 11)) && f.selection().anchor == 11 && f.selection().caret == 13, "select_word selects 示範 (fixed pairs)");
    check(f.handle.selectWord(11) && f.selection().anchor == 11 && f.selection().caret == 13, "The typed select_word does the same");
    check(bool(tree.perform({"t"}, Verb::setWordSegmentation, WordSegmentation::scriptRun)) && test::requireValue(f.handle.wordSegmentation()) == WordSegmentation::scriptRun,
          "set_word_segmentation changes the field the handle sees");
    check(test::requireValue(tree.get({"t"})).wordSegmentation == WordSegmentation::scriptRun, "and the node");
    check(bool(tree.perform({"t"}, Verb::selectWord, 11)) && f.selection().anchor == 7 && f.selection().caret == 13, "Now the whole run");
    check(test::requireValue(tree.textUnit("t", TextUnitKind::word, 11)) == test::requireValue(f.handle.wordAt(11)) && test::requireValue(tree.textUnit("t", TextUnitKind::paragraph, 3)) == test::requireValue(f.handle.paragraphAt(3)) &&
          test::requireValue(tree.textUnit("t", TextUnitKind::paragraph, 3)) == TextSpan{0, 25}, "text_unit equals word_at and paragraph_at");
    check(test::requireValue(tree.wordStop("t", 0, true)) == test::requireValue(f.handle.nextWordStop(0)) && test::requireValue(tree.wordStop("t", 13, false)) == test::requireValue(f.handle.previousWordStop(13)), "word_stop equals the stop queries");
    check(bool(tree.perform({"t"}, Verb::doubleClick, 16)) && f.selection().anchor == 16 && f.selection().caret == 19, "double_click selects the word (12 and its space)");
    check(bool(tree.perform({"t"}, Verb::tripleClick, 16)) && f.selection().anchor == 0 && f.selection().caret == 25, "triple_click selects the paragraph");
    check(tree.perform({"t"}, Verb::selectWord, 26).status == Status::invalidValue && f.handle.selectWord(26).status == Status::invalidValue, "An offset past the end is invalid in both");
    check(tree.perform({"t"}, Verb::selectWord, -1).status == Status::invalidValue && tree.perform({"t"}, Verb::selectWord, std::u16string(u"x")).status == Status::invalidValue,
          "A wrong argument is invalid_value");
    check(tree.perform({"t"}, Verb::setWordSegmentation, 3).status == Status::invalidValue, "So is a mode that is not a WordSegmentation");
    check(tree.textUnit("t", TextUnitKind::word, 26).status == Status::invalidValue && tree.wordStop("t", 26, true).status == Status::invalidValue, "Queries agree on a bad offset");
}

void typedTextUnitSelectionDiagnosesInvalidOffsets() {
    Field f(mixed, false, WordSegmentation::dictionary);
    const auto previous = f.selection();
    const auto diagnostics = f.ui.diagnostics().size();
    check(f.handle.selectWord(26).status == Status::invalidValue &&
          f.handle.selectParagraph(26).status == Status::invalidValue &&
          f.handle.doubleClick(26).status == Status::invalidValue &&
          f.handle.tripleClick(26).status == Status::invalidValue, "Reject four invalid typed offsets");
    check(f.selection() == previous, "Keep the original selection");
    check(f.ui.semantics().perform({"t"}, Verb::tripleClick, 26).status == Status::invalidValue,
          "Semantic offset admission keeps the same status");
    check(f.ui.diagnostics().size() == diagnostics + 4, "Only the four typed requests add diagnostics");
}

void typedTextUnitQueriesDiagnoseInvalidOffsets() {
    Field f(mixed, false, WordSegmentation::dictionary);
    const auto selection = f.selection();
    const auto before = f.ui.diagnostics().size();
    check(f.handle.wordAt(26).status == Status::invalidValue &&
          f.handle.paragraphAt(26).status == Status::invalidValue &&
          f.handle.nextWordStop(26).status == Status::invalidValue &&
          f.handle.previousWordStop(26).status == Status::invalidValue, "Reject four invalid typed query offsets");
    auto& tree = f.ui.semantics();
    check(tree.textUnit("t", TextUnitKind::word, 26).status == Status::invalidValue &&
          tree.textUnit("t", TextUnitKind::paragraph, 26).status == Status::invalidValue &&
          tree.wordStop("t", 26, true).status == Status::invalidValue &&
          tree.wordStop("t", 26, false).status == Status::invalidValue, "Keep the semantic offset results");
    check(f.selection() == selection && f.ui.diagnostics().size() == before + 4,
          "Only typed queries report usage errors and the selection is preserved");
}

void theSemanticLayerReportsADictionaryFallbackAndTheSameAdmission() {
    struct FieldFailure final : detail::WordBreaker {
        bool boundaries(std::u16string_view text, std::vector<unsigned>&) const override {
            return text == u"a";
        }
    };
    auto breaker = std::make_shared<FieldFailure>();
    check(breaker->usable(), "Dictionary answers the startup probe");
    Field f(mixed, false, WordSegmentation::dictionary, breaker);
    check(test::requireValue(f.handle.wordSegmentationInUse()) == WordSegmentation::perCharacter, "The handle reports the field's fallback");
    auto& tree = f.ui.semantics();
    auto node = tree.get({"t"});
    check(test::requireValue(node).wordSegmentation == WordSegmentation::dictionary && test::requireValue(node).wordSegmentationInUse == WordSegmentation::perCharacter, "The node reports the fallback");
    check(bool(tree.perform({"t"}, Verb::selectWord, 9)) && f.selection().anchor == 9 && f.selection().caret == 10, "and operates per character");
    f.handle.readOnly(true);
    check(bool(tree.perform({"t"}, Verb::selectWord, 9)) && bool(tree.perform({"t"}, Verb::tripleClick, 9)), "A read-only field still selects through the layer");
    f.handle.enable(false);
    node = tree.get({"t"});
    check(!has(test::requireValue(node), Verb::selectWord) && !has(test::requireValue(node), Verb::doubleClick), "A disabled field offers no select verbs");
    check(tree.perform({"t"}, Verb::selectWord, 9).status == Status::disabled && f.handle.selectWord(9).status == Status::disabled, "Both refuse with the same status");
    check(tree.perform({"t"}, Verb::tripleClick, 9).status == Status::disabled && f.handle.tripleClick(9).status == Status::disabled, "Also for triple click");
    check(bool(tree.textUnit("t", TextUnitKind::word, 9)) && bool(f.handle.wordAt(9)), "Queries still work on a disabled field, as for the handle");
    auto button = test::requireValue(f.ui.addButton({.id = "b", .label = u"OK"}));
    (void)button;
    check(!has(test::requireValue(tree.get({"b"})), Verb::selectWord) && tree.textUnit("b", TextUnitKind::word, 0).status == Status::notSupported && tree.wordStop("b", 0, true).status == Status::notSupported,
          "Other components have no word verbs or queries");
}

void theSemanticLayerAnnouncesASegmentationChange() {
    Field f(u"aa bb");
    auto& tree = f.ui.semantics();
    std::vector<SemanticEvent> seen;
    auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent& e) { seen.push_back(e); }));
    f.handle.setWordSegmentation(WordSegmentation::scriptRun);
    tree.dispatchEvents();
    check(std::any_of(seen.begin(), seen.end(), [](const SemanticEvent& e) { return e.kind == SemanticEventKind::propertyChanged && e.property == "wordSegmentation"; }),
          "A property_changed event names word_segmentation");
    seen.clear();
    f.handle.doubleClick(0);
    tree.dispatchEvents();
    check(std::any_of(seen.begin(), seen.end(), [](const SemanticEvent& e) { return e.kind == SemanticEventKind::textSelectionChanged; }), "A double click raises the usual selection event");
}

// ---- Real ICU (only with --icu): rules no dictionary update can change ------------------------------
bool icuPresent() { std::vector<unsigned> probe; return detail::systemIcuBreaker().boundaries(u"a", probe); }

void theSystemDictionaryAlwaysBreaksBetweenScriptsAndAroundPunctuation() {
    // 中0 文1 a2 b3 c4 ' '5 1 6 2 7 3 8 ,9 中10
    const std::u16string text = u"中文abc 123,中";
    std::vector<unsigned> cuts;
    check(detail::systemIcuBreaker().boundaries(text, cuts), "ICU segments the text");
    auto cut = [&](unsigned at) { return std::find(cuts.begin(), cuts.end(), at) != cuts.end(); };
    check(cut(2) && cut(5) && cut(6) && cut(9) && cut(10), "Chinese/Latin, Latin/space, space/digit, digit/comma and comma/Chinese always break");
    check(!cut(3) && !cut(4) && !cut(7), "Letters and digits of one run never break");
    Field f(text, false, WordSegmentation::dictionary, nullptr);
    check(f.doubleClicked(3) == TextSpan{2, 6}, "Through a field: abc and its space");
    check(f.doubleClicked(9) == TextSpan{9, 10}, "and the comma alone");
    check(test::requireValue(f.handle.wordSegmentationInUse()) == WordSegmentation::dictionary, "The dictionary is what is in use");
    check(f.doubleClicked(0) != TextSpan{0, 0} && f.doubleClicked(0).end <= 2, "A Chinese word never reaches into the Latin letters");
}

#ifdef __linux__
void checkChineseWordContract(std::shared_ptr<const detail::WordBreaker> breaker, WordSegmentation effective) {
    // zh_TW splits 中文|設定| |test. Script run would keep all four Han characters together.
    Field f(u"中文設定 test", false, WordSegmentation::dictionary, std::move(breaker));
    const bool usesDictionary = effective == WordSegmentation::dictionary;
    const unsigned stop = usesDictionary ? 2 : 1;
    const TextSpan firstWord{0, stop};
    const auto& tree = f.ui.semantics();
    const auto node = tree.get({"t"});
    check(f.handle.wordSegmentation().value == WordSegmentation::dictionary && test::requireValue(node).wordSegmentation == WordSegmentation::dictionary &&
          f.handle.wordSegmentationInUse().value == effective && test::requireValue(node).wordSegmentationInUse == effective,
          "The handle and the semantic node report the requested and effective modes");
    check(f.doubleClicked(0) == firstWord && f.handle.wordAt(0).value == firstWord &&
          tree.textUnit("t", TextUnitKind::word, 0).value == firstWord,
          "Double click and both word queries agree on the first word");
    const TextSpan withSpace{usesDictionary ? 2u : 3u, 5};
    check(f.doubleClicked(3) == withSpace && f.handle.wordAt(3).value == withSpace &&
          tree.textUnit("t", TextUnitKind::word, 3).value == withSpace,
          "The second word keeps its trailing space");
    check(f.handle.nextWordStop(0).value == stop && tree.wordStop("t", 0, true).value == stop &&
          f.handle.previousWordStop(stop).value == 0 && tree.wordStop("t", stop, false).value == 0,
          "Both word-stop queries agree in both directions");
    check(f.handle.focus() && f.handle.select(0, 0), "Focus at the start");
    check(f.host().keyDown(press(Key::right, false, true)) && f.selection().caret == stop &&
          f.host().keyDown(press(Key::left, false, true)) && f.selection().caret == 0,
          "Ctrl+Right and Ctrl+Left follow the queried stops");
    const std::u16string_view afterDeletion = usesDictionary ? u"設定 test" : u"文設定 test";
    check(f.host().keyDown(press(Key::del, false, true)) && f.text() == afterDeletion,
          "Ctrl+Delete removes exactly through the next word stop");
    check(f.handle.undo() && f.handle.select(stop, stop), "Undo and place the caret on the next stop");
    check(f.host().keyDown(press(Key::backspace, false, true)) && f.text() == afterDeletion && f.selection().caret == 0,
          "Ctrl+Backspace removes the same word from the other side");
}

void theLinuxDictionaryDrivesSelectionAndKeyboardStops() {
    checkChineseWordContract(nullptr, WordSegmentation::dictionary);
}

void unavailableDictionarySelectionAndKeyboardUsePerCharacter() {
    checkChineseWordContract(nullptr, WordSegmentation::perCharacter);
}

void failingDictionarySelectionAndKeyboardUsePerCharacter() {
    checkChineseWordContract(std::make_shared<FailingBreaker>(), WordSegmentation::perCharacter);
}
#endif
}

// ---- #79 / #80 / #81 interaction: clicks and Ctrl+word keys go through the same line model as the caret.
struct Pt { int x, y; };
struct Pointer {
    std::uint64_t now = 0;
    // The middle of the character starting at `offset`, in frame coordinates.
    static Pt middle(const Placement& p, unsigned offset) {
        const auto rect = p.caretRect(offset);
        return {(p.caretX(offset) + p.caretX(offset + 1)) / 2, rect.y + rect.h / 2};
    }
    // Presses the primary button `count` times in quick succession there, the way the host does.
    void press(Ui& ui, const Frame& frame, std::string_view id, Pt at, int count) {
        auto& host = detail::access(ui);
        host.setClickClock([this] { return now; });
        for (int i = 0; i < count; ++i) {
            now += 50;
            host.textPointerDown(id, detail::placementTextHit(frame, id, at.x, at.y), detail::placementTextCell(frame, id, at.x, at.y), at.x, at.y, false);
        }
        host.endTextDrag();
        now += 1000;
    }
};
TextSpan selected(Ui& ui, std::string_view id) {
    auto s = detail::access(ui).editSnapshot(id)->selection;
    return {std::min(s.anchor, s.caret), std::max(s.anchor, s.caret)};
}

void doubleClickOnACenteredLineSelectsTheWordUnderThePointer() {
    // Centered (#80): every line starts at its own x, so a pointer x must be taken back through the line's shift.
    // Lines: "aa bb cc" 0-8 | "xxxxxx yyyy" 9-20 | "z" 21.
    const std::u16string text = u"aa bb cc\nxxxxxx yyyy\nz";
    for (const bool multiline : {true, false}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto model = std::make_shared<std::u16string>(multiline ? text : u"aa bb cc");
        auto handle = test::requireValue(ui.addTextField({.id = "c", .value = *model, .multiline = multiline, .visibleLines = 4, .textAlign = TextAlign::center}));
        check(bool(handle.connectSource({[model] { return *model; }, test::ignoreNotifications})) && bool(handle.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; })), "Connect the field");
        check(bool(handle.setWordSegmentation(WordSegmentation::scriptRun)), "Words without a dictionary");
        test::FakeMeasure measure; ScrollState scroll;
        auto frame = arrange(layout::component(handle), ui, webAppearance(), measure, 200, 400, 1.f, scroll);
        const auto& p = *frame.find(handle);
        if (multiline) check(p.view.lines[0].shift > 0 && p.view.lines[0].shift != p.view.lines[1].shift, "The lines of a centered field start at different x");
        else check(p.shift > 0, "A short centered single line starts right of the left edge");
        Pointer pointer;
        pointer.press(ui, frame, "c", Pointer::middle(p, 4), 2);
        check(selected(ui, "c") == TextSpan{3, 6}, "Double click on the b of bb selects bb and its space");
        pointer.press(ui, frame, "c", Pointer::middle(p, 7), 2);
        check(selected(ui, "c") == TextSpan{6, 8}, "Double click on the last c selects cc, which has no space after it");
        if (multiline) {
            pointer.press(ui, frame, "c", Pointer::middle(p, 17), 2);
            check(selected(ui, "c") == TextSpan{16, 20}, "Double click on a y in the centered second line selects yyyy");
            pointer.press(ui, frame, "c", Pointer::middle(p, 10), 2);
            check(selected(ui, "c") == TextSpan{9, 16}, "Double click in xxxxxx selects it with the space after it");
            pointer.press(ui, frame, "c", Pointer::middle(p, 10), 3);
            check(selected(ui, "c") == TextSpan{9, 20}, "Triple click selects the centered paragraph without its line feed");
        }
    }
}

TextFieldHandle richField(Ui& ui, std::shared_ptr<RichText> model, TextAlign align = TextAlign::left) {
    auto handle = test::requireValue(ui.addTextField({.id = "r", .value = model->text, .multiline = true, .visibleLines = 4, .textAlign = align, .rich = true}));
    check(bool(handle.connectRichSource({[model] { return *model; }, test::ignoreNotifications})), "Connect a rich source");
    check(bool(handle.connectRichImmediate([model](const Change<TextFieldHandle, RichText>& change) { *model = change.value; return Result{}; })), "Connect a rich write");
    check(bool(handle.setWordSegmentation(WordSegmentation::scriptRun)), "Words without a dictionary");
    return handle;
}
StyleSpan boldSpan(unsigned start, unsigned length) { return {.start = start, .length = length, .bold = true}; }
StyleSpan italicSpan(unsigned start, unsigned length) { return {.start = start, .length = length, .italic = true}; }

void richTextWordsSelectThroughTheStyledRunsAndKeepTheStyles() {
    // "alpha bravo charlie": the bold run makes bravo wider (FakeMeasure bold = 5/4), so the pointer x only
    // finds the right character when it follows the pieces. Centered too, to add the alignment shift.
    for (const auto align : {TextAlign::left, TextAlign::center}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto model = std::make_shared<RichText>(RichText{u"alpha bravo charlie", {boldSpan(6, 5)}});
        auto handle = richField(ui, model, align);
        test::FakeMeasure measure; ScrollState scroll;
        auto frame = arrange(layout::component(handle), ui, webAppearance(), measure, 200, 400, 1.f, scroll);
        const auto& p = *frame.find(handle);
        check(p.view.lines[0].pieces.size() == 3, "The line has a plain, a bold and a plain piece");
        Pointer pointer;
        pointer.press(ui, frame, "r", Pointer::middle(p, 9), 2);
        check(selected(ui, "r") == TextSpan{6, 12}, "Double click on the o of bravo selects bravo and its space");
        pointer.press(ui, frame, "r", Pointer::middle(p, 14), 2);
        check(selected(ui, "r") == TextSpan{12, 19}, "Double click right of the bold run selects charlie");
        pointer.press(ui, frame, "r", Pointer::middle(p, 1), 3);
        check(selected(ui, "r") == TextSpan{0, 19}, "Triple click selects the whole paragraph");
        check(test::requireValue(handle.richValue()).spans == std::vector<StyleSpan>{boldSpan(6, 5)} && test::requireValue(handle.richValue()).text == u"alpha bravo charlie", "Selecting by word changes neither text nor styles");
    }
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto model = std::make_shared<RichText>(RichText{u"alpha bravo charlie", {boldSpan(6, 5)}});
    auto handle = richField(ui, model);
    check(test::requireValue(handle.wordAt(8)) == TextSpan{6, 12} && test::requireValue(handle.paragraphAt(8)) == TextSpan{0, 19}, "word_at and paragraph_at work on a rich field");
    check(bool(handle.selectWord(8)) && selected(ui, "r") == TextSpan{6, 12}, "select_word selects the bold word");
}

void ctrlBackspaceOverAStyledWordKeepsTheOtherStylesAndUndoRestoresThem() {
    auto model = std::make_shared<RichText>(RichText{u"xx abcdef yy", {boldSpan(0, 6), italicSpan(10, 2)}});  // bold "xx abc", italic "yy"
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto handle = richField(ui, model);
    auto& host = detail::access(ui);
    host.focus("r");
    host.select("r", 9, 9);
    const std::vector<StyleSpan> before{boldSpan(0, 6), italicSpan(10, 2)};
    check(bool(host.keyDown(press(Key::backspace, false, true))) && test::requireValue(handle.richValue()).text == u"xx  yy", "Ctrl+Backspace removes the word abcdef, half of it bold");
    check(test::requireValue(handle.richValue()).spans == std::vector<StyleSpan>{boldSpan(0, 3), italicSpan(4, 2)}, "The bold run is cut at the deletion and the italic run moves with its text");
    check(selected(ui, "r") == TextSpan{3, 3}, "The caret sits where the word began");
    check(bool(host.undo("r")) && test::requireValue(handle.richValue()).text == u"xx abcdef yy" && test::requireValue(handle.richValue()).spans == before, "One undo restores the text and every style");
    host.select("r", 3, 3);
    check(bool(host.keyDown(press(Key::del, false, true))) && test::requireValue(handle.richValue()).text == u"xx yy" && test::requireValue(handle.richValue()).spans == std::vector<StyleSpan>{boldSpan(0, 3), italicSpan(3, 2)},
          "Ctrl+Delete over the same word keeps the styles around it");
    check(bool(host.undo("r")) && test::requireValue(handle.richValue()).spans == before, "and undo restores them");
    host.select("r", 12, 12);
    host.keyDown(press(Key::left, true, true));
    check(selected(ui, "r") == TextSpan{10, 12} && test::requireValue(handle.richValue()).spans == before, "Ctrl+Shift+Left selects the word before the caret without touching styles");
}

#ifdef __linux__
TEST(word_select_icu_unavailable, unavailable_dictionary_selection_and_keyboard_use_per_character) {
    unavailableDictionarySelectionAndKeyboardUsePerCharacter();
}
#endif

TEST(word_select_icu, the_system_dictionary_always_breaks_between_scripts_and_around_punctuation) {
    if (!icuPresent()) GTEST_SKIP() << "system ICU word breaking is unavailable";
    theSystemDictionaryAlwaysBreaksBetweenScriptsAndAroundPunctuation();
}

#ifdef __linux__
TEST(word_select_icu, the_linux_dictionary_drives_selection_and_keyboard_stops) {
    if (!icuPresent()) GTEST_SKIP() << "system ICU word breaking is unavailable";
    theLinuxDictionaryDrivesSelectionAndKeyboardStops();
}

#endif

TEST(word_select, double_click_selects_the_word_and_the_space_after_it) {
    doubleClickSelectsTheWordAndTheSpaceAfterIt();
}

TEST(word_select, punctuation_and_spaces_stand_alone_and_the_end_selects_the_last_word) {
    punctuationAndSpacesStandAloneAndTheEndSelectsTheLastWord();
}

TEST(word_select, triple_click_selects_everything_in_a_single_line_field_and_a_paragraph_in_a_multi_line_one) {
    tripleClickSelectsEverythingInASingleLineFieldAndAParagraphInAMultiLineOne();
}

TEST(word_select, double_click_in_a_multi_line_field_stays_in_its_paragraph) {
    doubleClickInAMultiLineFieldStaysInItsParagraph();
}

TEST(word_select, the_three_segmentations_split_mixed_text_differently_and_switch_at_once) {
    theThreeSegmentationsSplitMixedTextDifferentlyAndSwitchAtOnce();
}

TEST(word_select, a_failing_dictionary_falls_back_to_per_character_without_interrupting) {
    aFailingDictionaryFallsBackToPerCharacterWithoutInterrupting();
}

#ifdef __linux__
TEST(word_select, failing_dictionary_selection_and_keyboard_use_per_character) {
    failingDictionarySelectionAndKeyboardUsePerCharacter();
}

#endif
TEST(word_select, read_only_fields_select_but_disabled_ones_do_nothing) {
    readOnlyFieldsSelectButDisabledOnesDoNothing();
}

TEST(word_select, composing_refuses_word_selection_like_a_single_click_does) {
    composingRefusesWordSelectionLikeASingleClickDoes();
}

TEST(word_select, typed_text_unit_selection_diagnoses_invalid_offsets) {
    typedTextUnitSelectionDiagnosesInvalidOffsets();
}

TEST(word_select, typed_text_unit_queries_diagnose_invalid_offsets) {
    typedTextUnitQueriesDiagnoseInvalidOffsets();
}

TEST(word_select, keyboard_moves_by_the_same_word_stops) {
    keyboardMovesByTheSameWordStops();
}

TEST(word_select, a_line_feed_is_a_stop_in_a_multi_line_field) {
    aLineFeedIsAStopInAMultiLineField();
}

TEST(word_select, ctrl_backspace_and_delete_remove_exactly_up_to_the_stop) {
    ctrlBackspaceAndDeleteRemoveExactlyUpToTheStop();
}

TEST(word_select, read_only_and_disabled_fields_keep_their_text_under_ctrl_backspace) {
    readOnlyAndDisabledFieldsKeepTheirTextUnderCtrlBackspace();
}

TEST(word_select, dragging_after_a_double_click_grows_by_words_and_keeps_the_first_word) {
    draggingAfterADoubleClickGrowsByWordsAndKeepsTheFirstWord();
}

TEST(word_select, dragging_after_a_triple_click_grows_by_paragraphs) {
    draggingAfterATripleClickGrowsByParagraphs();
}

TEST(word_select, a_selection_change_ends_the_unit_drag) {
    aSelectionChangeEndsTheUnitDrag();
}

TEST(word_select, dragging_a_unit_waits_for_the_input_method) {
    draggingAUnitWaitsForTheInputMethod();
}

TEST(word_select, a_new_segmentation_or_the_same_selection_ends_the_unit_drag) {
    aNewSegmentationOrTheSameSelectionEndsTheUnitDrag();
}

TEST(word_select, clicks_count_by_time_distance_and_target) {
    clicksCountByTimeDistanceAndTarget();
}

TEST(word_select, uia_units_are_the_double_click_words_and_paragraphs_in_every_mode) {
    uiaUnitsAreTheDoubleClickWordsAndParagraphsInEveryMode();
}

TEST(word_select, the_semantic_layer_reads_selects_and_queries_like_the_typed_handle) {
    theSemanticLayerReadsSelectsAndQueriesLikeTheTypedHandle();
}

TEST(word_select, the_semantic_layer_reports_a_dictionary_fallback_and_the_same_admission) {
    theSemanticLayerReportsADictionaryFallbackAndTheSameAdmission();
}

TEST(word_select, the_semantic_layer_announces_a_segmentation_change) {
    theSemanticLayerAnnouncesASegmentationChange();
}

TEST(word_select, double_click_on_a_centered_line_selects_the_word_under_the_pointer) {
    doubleClickOnACenteredLineSelectsTheWordUnderThePointer();
}

TEST(word_select, rich_text_words_select_through_the_styled_runs_and_keep_the_styles) {
    richTextWordsSelectThroughTheStyledRunsAndKeepTheStyles();
}

TEST(word_select, ctrl_backspace_over_a_styled_word_keeps_the_other_styles_and_undo_restores_them) {
    ctrlBackspaceOverAStyledWordKeepsTheOtherStylesAndUndoRestoresThem();
}

int main(int argc, char** argv) {
    const bool requireIcu = argc > 1 && std::strcmp(argv[1], "--require-icu") == 0;
    const bool onlyIcu = requireIcu || (argc > 1 && std::strcmp(argv[1], "--icu") == 0);
#ifdef __linux__
    const bool onlyUnavailable = argc > 1 && std::strcmp(argv[1], "--icu-unavailable") == 0;
#else
    const bool onlyUnavailable = false;
#endif
    if (onlyIcu && !icuPresent()) {
        std::cout << (requireIcu ? "FAIL" : "SKIPPED") << ": system ICU word breaking is unavailable\n";
        return requireIcu ? 1 : 77;
    }
    testing::InitGoogleTest(&argc, argv);
    if (onlyIcu || onlyUnavailable) {
        auto filter = GTEST_FLAG_GET(filter);
        filter += filter.find('-') == std::string::npos ? "-" : ":";
        filter += onlyIcu ? "word_select.*:word_select_icu_unavailable.*" : "word_select.*:word_select_icu.*";
        GTEST_FLAG_SET(filter, filter);
    }
#ifdef __linux__
    // The unavailable case needs the stub library its CTest entry puts in the path: a plain run leaves it out.
    else if (GTEST_FLAG_GET(filter) == "*" && !GTEST_FLAG_GET(list_tests))
        GTEST_FLAG_SET(filter, "*-word_select_icu_unavailable.*");
#endif
    return RUN_ALL_TESTS();
}
