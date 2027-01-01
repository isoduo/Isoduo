#include <gtest/gtest.h>
#include "core_internal.hpp"
// #81 rich text through the public core seams: the value type, typed editing, shortcuts, clipboard,
// data connections and the semantic layer. Expected values are worked out by hand in each case.
#include "check.hpp"
#include "clipboard_text.hpp"
#include "rich_text_contract.hpp"
#include "component_type.hpp"
#include "fake_measure.hpp"
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include <cmath>
using namespace isoduo;
using test::check;

namespace {
StyleSpan bold(unsigned start, unsigned length) { return {.start = start, .length = length, .bold = true}; }
StyleSpan italic(unsigned start, unsigned length) { return {.start = start, .length = length, .italic = true}; }
StyleSpan underline(unsigned start, unsigned length) { return {.start = start, .length = length, .underline = true}; }
StyleSpan colored(unsigned start, unsigned length, std::string color) { return {.start = start, .length = length, .color = std::move(color)}; }
using Spans = std::vector<StyleSpan>;

void normalizationMergesSortsAndDropsEmptySpans() {
    auto merged = normalizeRichText({u"abcdef", {bold(0, 2), bold(2, 2)}});
    check(bool(merged) && test::requireValue(merged).spans == Spans{bold(0, 4)}, "Two adjacent bold spans become one");
    auto sorted = normalizeRichText({u"abcdef", {italic(4, 2), bold(0, 2)}});
    check(bool(sorted) && test::requireValue(sorted).spans == Spans{bold(0, 2), italic(4, 2)}, "Spans are sorted by start");
    auto apart = normalizeRichText({u"abcdef", {bold(0, 2), bold(3, 2)}});
    check(bool(apart) && test::requireValue(apart).spans == Spans{bold(0, 2), bold(3, 2)}, "A gap keeps two spans");
    auto different = normalizeRichText({u"abcdef", {bold(0, 2), italic(2, 2)}});
    check(bool(different) && test::requireValue(different).spans == Spans{bold(0, 2), italic(2, 2)}, "Adjacent spans of different style stay apart");
    auto empty = normalizeRichText({u"abc", {bold(1, 0), bold(0, 0)}});
    check(bool(empty) && test::requireValue(empty).spans.empty(), "Zero-length spans are removed");
    auto plain = normalizeRichText({u"abc", {{.start = 0, .length = 3}}});
    check(bool(plain) && test::requireValue(plain).spans.empty(), "A span of plain style says nothing and is removed");
    auto colors = normalizeRichText({u"abcd", {colored(0, 2, "red"), colored(2, 2, "red")}});
    check(bool(colors) && test::requireValue(colors).spans == Spans{colored(0, 4, "red")}, "Equal color names merge");
    auto names = normalizeRichText({u"abcd", {colored(0, 2, "red"), colored(2, 2, "green")}});
    check(bool(names) && test::requireValue(names).spans.size() == 2, "Different color names do not merge");
    auto touching = normalizeRichText({u"abcd", {{.start = 0, .length = 2, .bold = true, .underline = true}, {.start = 2, .length = 2, .bold = true, .underline = true}}});
    check(bool(touching) && test::requireValue(touching).spans.size() == 1 && test::requireValue(touching).spans[0].length == 4, "Combined styles merge as one style");
    check(test::requireValue(normalizeRichText({u"abcdef", {bold(0, 2), bold(2, 2)}})).spans == test::requireValue(normalizeRichText({u"abcdef", {bold(0, 4)}})).spans,
          "The same content always reads back as the same value");
}

void normalizationRejectsOverlapAndOutOfRangeSpans() {
    check(normalizeRichText({u"abcdef", {bold(0, 3), italic(2, 2)}}).status == Status::invalidValue, "Overlapping spans are invalid");
    check(normalizeRichText({u"abcdef", {bold(0, 3), bold(2, 2)}}).status == Status::invalidValue, "Overlap is invalid even when the styles are equal");
    check(normalizeRichText({u"abc", {bold(1, 3)}}).status == Status::invalidValue, "A span past the end is invalid");
    check(normalizeRichText({u"abc", {bold(4, 0)}}).status == Status::invalidValue, "Even an empty span must start inside the text");
    check(bool(normalizeRichText({u"abc", {bold(3, 0)}})), "An empty span at the end is inside the text");
    check(normalizeRichText({u"a\U0001F600b", {bold(2, 1)}}).status == Status::invalidValue, "A span may not start inside a surrogate pair");
    check(normalizeRichText({u"a\U0001F600b", {bold(0, 2)}}).status == Status::invalidValue, "A span may not end inside a surrogate pair");
    check(bool(normalizeRichText({u"a\U0001F600b", {bold(1, 2)}})), "A span may cover a whole pair");
    check(normalizeRichText({u"a\rb", {}}).status == Status::invalidValue, "The text follows the multi-line rule (no CR)");
    check(normalizeRichText({u"abc", {}}, 2).status == Status::invalidValue, "The text respects the length limit");
    check(bool(normalizeRichText({u"a\nb", {bold(0, 3)}})), "A span may cover a line feed");
}

// A rich field with an explicit write timing, as an application would have it.
struct RichModel {
    RichText value;
    std::function<void()> notify;
    int writes = 0;
    RichText lastWritten, lastOrigin;
};
ComponentConfig richComponent(std::string id, std::u16string value = {}, unsigned lines = 3) {
    return {.id = std::move(id), .value = std::move(value), .multiline = true, .visibleLines = lines, .rich = true};
}
TextFieldHandle connectRich(Ui& ui, ComponentConfig component, std::shared_ptr<RichModel> model = {}, bool immediate = false) {
    if (!model) model = std::make_shared<RichModel>();
    model->value.text = component.value;
    auto query = ui.addTextField(std::move(component));
    check(bool(query), "Create the rich field");
    auto field = test::requireValue(query);
    const auto connected = field.connectRichSource({[model] { return model->value; }, [model](std::function<void()> cb) { model->notify = cb; return [] {}; }});
    check(bool(connected), "Connect a rich source");
    auto write = [model](const Change<TextFieldHandle, RichText>& change) { ++model->writes; model->lastWritten = change.value; model->lastOrigin = change.origin; return Result{}; };
    check(bool(immediate ? field.connectRichImmediate(write) : field.connectRichConfirmed(write)), "Connect a rich write");
    return field;
}
std::u16string valueOf(Ui& ui, std::string_view id) { return detail::access(ui).text(id); }

void aRichFieldIsAMultiLineOptionFixedAtCreation() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    check(bool(ui.addTextField(richComponent("rich"))), "A multi-line field can be rich");
    check(ui.addTextField({.id = "single", .rich = true}).status == Status::invalidValue, "A single-line field cannot be rich");
}

void richValuesAreReadAndWrittenInNormalForm() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note"));
    check(bool(field.setRichValue({u"abcd", {bold(2, 1), bold(0, 2)}})), "Write a rich value");
    auto value = field.richValue();
    check(bool(value) && test::requireValue(value).text == u"abcd" && test::requireValue(value).spans == Spans{bold(0, 3)}, "The value reads back normalized");
    check(field.draft().value.value() == u"abcd" && valueOf(ui, "note") == u"abcd", "The plain text is the draft and the semantic value");
    check(field.setRichValue({u"xyz", {bold(0, 2), italic(1, 2)}}).status == Status::invalidValue && test::requireValue(field.richValue()).text == u"abcd",
          "Overlapping spans are refused and the field is unchanged");
    check(field.setRichValue({u"xyz", {bold(2, 2)}}).status == Status::invalidValue && test::requireValue(field.richValue()).spans == Spans{bold(0, 3)},
          "Spans past the text are refused and the field is unchanged");
    check(bool(field.setValue(u"plain")) && test::requireValue(field.richValue()).text == u"plain" && test::requireValue(field.richValue()).spans.empty(),
          "set_value on a rich field replaces the text and leaves it unstyled");
    auto otherOwner = test::createUi(); auto& other = *otherOwner;
    auto plain = test::requireValue(other.addTextField({.id = "p", .multiline = true}));
    check(plain.richValue().status == Status::notSupported && plain.setRichValue({u"x", {}}).status == Status::notSupported &&
          plain.setStyle(0, 0, {.bold = true}).status == Status::notSupported && plain.typingStyle().status == Status::notSupported,
          "A field that is not rich answers not_supported");
    check(field.connectSource({[] { return std::u16string(); }, [](std::function<void()>) { return [] {}; }}).status == Status::notSupported,
          "A rich field refuses a plain source");
    check(plain.connectRichSource({[] { return RichText{}; }, [](std::function<void()>) { return [] {}; }}).status == Status::notSupported,
          "A plain field refuses a rich source");
}

void stylesApplyToARangeAndAreOneUndoEntry() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto model = std::make_shared<RichModel>();
    auto field = connectRich(ui, richComponent("note", u"重要通知內容"), model, true);
    auto spans = [&] { return test::requireValue(field.richValue()).spans; };
    check(bool(field.setStyle(0, 2, {.bold = true})) && spans() == Spans{bold(0, 2)}, "Bold the first two characters");
    check(model->writes == 1 && model->lastWritten.spans == Spans{bold(0, 2)} && model->lastOrigin.spans.empty(), "An immediate write carries the styled value and the origin");
    check(bool(field.setStyle(1, 4, {.italic = true})) && spans() == Spans{bold(0, 1), {.start = 1, .length = 1, .bold = true, .italic = true}, italic(2, 2)},
          "Italic over a bold edge combines the styles");
    check(bool(field.setStyle(0, 6, {.bold = false, .italic = false})) && spans().empty(), "Removing bold and italic from the whole text leaves no spans");
    check(bool(field.setStyle(2, 4, {.underline = true, .color = "red"})) && spans() == Spans{{.start = 2, .length = 2, .underline = true, .color = "red"}},
          "Color and underline set together");
    check(bool(field.setStyle(2, 3, {.color = ""})) && spans() == Spans{underline(2, 1), {.start = 3, .length = 1, .underline = true, .color = "red"}},
          "An empty color name returns text to the normal color");
    check(field.setStyle(3, 2, {.bold = true}).status == Status::invalidValue && field.setStyle(0, 7, {.bold = true}).status == Status::invalidValue,
          "A reversed or out-of-range span is invalid_value");
    check(bool(field.setStyle(0, 6, {.bold = true})), "Bold everything");
    auto before = spans();
    check(bool(field.undo()) && spans() != before && spans().size() == 2, "One undo reverts one style application");
    check(bool(field.redo()) && spans() == before, "Redo restores it");
    check(test::requireValue(field.richValue()).text == u"重要通知內容", "Styling never changes the text");
}

void readOnlyAndUnconnectedRichFieldsRefuseStyleEdits() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"abc"));
    field.readOnly(true);
    check(field.setStyle(0, 1, {.bold = true}).status == Status::readOnly && field.setRichValue({u"x", {}}).status == Status::readOnly,
          "A read-only field refuses style edits like any edit");
    auto bare = test::requireValue(ui.addTextField(richComponent("bare", u"abc")));
    check(bare.setStyle(0, 1, {.bold = true}).status == Status::invalidValue, "A field without a write timing refuses edits");
}

void maxLengthCountsPlainCharactersOnly() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto component = richComponent("note", u"abcd");
    component.maxLength = 4;
    auto field = connectRich(ui, component);
    check(bool(field.setStyle(0, 4, {.bold = true, .color = "a-very-long-color-name"})), "Styling a field at its limit is allowed");
    check(bool(field.setRichValue({u"wxyz", {bold(0, 4)}})), "A rich value of exactly the limit is allowed");
    check(field.setRichValue({u"vwxyz", {bold(0, 1)}}).status == Status::invalidValue, "One more character is refused, however it is styled");
}

// ---- Keyboard ------------------------------------------------------------------------------
KeyPress ctrl(char16_t letter, bool shift = false) { return {.shift = shift, .ctrl = true, .letter = letter}; }
KeyPress press(Key key, bool shift = false) { return {.key = key, .shift = shift}; }
Spans spansOf(TextFieldHandle& field) { return test::requireValue(field.richValue()).spans; }

void ctrlBTogglesTheSelectionAndAllThreeShortcutsWork() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"重要通知內容"));
    auto& host = detail::access(ui);
    host.focus("note");
    host.select("note", 0, 2);
    check(bool(host.keyDown(ctrl(u'B'))) && spansOf(field) == Spans{bold(0, 2)}, "Ctrl+B bolds the selection");
    check(bool(host.keyDown(ctrl(u'B'))) && spansOf(field).empty(), "A second Ctrl+B removes it");
    host.select("note", 0, 2);
    host.keyDown(ctrl(u'I')); host.keyDown(ctrl(u'U'));
    check(spansOf(field) == Spans{{.start = 0, .length = 2, .italic = true, .underline = true}}, "Ctrl+I and Ctrl+U apply italic and underline");
    check(test::requireValue(field.richValue()).text == u"重要通知內容" && valueOf(ui, "note") == u"重要通知內容", "Styling never inserts characters");
}

void aPartlyStyledSelectionBecomesFullyStyledFirst() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"abcdef"));
    auto& host = detail::access(ui);
    field.setStyle(0, 3, {.bold = true});
    host.focus("note");
    host.select("note", 1, 5);
    host.keyDown(ctrl(u'B'));
    check(spansOf(field) == Spans{bold(0, 5)}, "Half bold, half plain: Ctrl+B makes all of it bold");
    host.keyDown(ctrl(u'B'));
    check(spansOf(field) == Spans{bold(0, 1)}, "When all of the selection is bold, Ctrl+B removes bold from it");
    field.setValue(u"a\nb");
    field.setStyle(0, 1, {.bold = true});
    field.setStyle(2, 3, {.bold = true});
    host.select("note", 0, 3);
    host.keyDown(ctrl(u'B'));
    check(spansOf(field).empty(), "A line feed between bold lines does not count as unstyled, so Ctrl+B removes bold from both");
}

void withoutASelectionCtrlBChangesTheNextTypedTextOnly() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"ab"));
    auto& host = detail::access(ui);
    host.focus("note");
    host.select("note", 2, 2);
    host.keyDown(ctrl(u'B'));
    check(spansOf(field).empty() && field.typingStyle().value->bold, "Ctrl+B at a caret styles nothing yet but sets the typing style");
    host.textInput(u"c");
    check(spansOf(field) == Spans{bold(2, 1)}, "The next typed character is bold");
    host.textInput(u"d");
    check(spansOf(field) == Spans{bold(2, 2)}, "The following ones follow the previous character, so they stay bold");
    host.select("note", 0, 0);
    check(!field.typingStyle().value->bold, "At the start of a plain paragraph the typing style is plain");
    host.keyDown(ctrl(u'B'));
    host.select("note", 1, 1);
    host.textInput(u"x");
    check(spansOf(field) == Spans{bold(3, 2)}, "Moving the caret cancels the temporary typing style");
    host.select("note", 1, 1);
    host.keyDown(ctrl(u'B')); host.keyDown(ctrl(u'B'));
    host.textInput(u"y");
    check(spansOf(field) == Spans{bold(4, 2)}, "Pressing Ctrl+B twice leaves the style as it was");
}

void typedTextFollowsThePreviousCharacterOrTheNextAtAParagraphStart() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"ab"));
    auto& host = detail::access(ui);
    host.focus("note");
    field.setStyle(0, 1, {.bold = true});
    host.select("note", 1, 1); host.textInput(u"x");
    check(spansOf(field) == Spans{bold(0, 2)}, "After a bold character, typing is bold");
    host.select("note", 3, 3); host.textInput(u"y");
    check(spansOf(field) == Spans{bold(0, 2)}, "After a plain character, typing is plain");
    field.setRichValue({u"ab\ncd", {bold(0, 2), italic(3, 2)}});
    host.select("note", 0, 0); host.textInput(u"1");
    check(spansOf(field) == Spans{bold(0, 3), italic(4, 2)}, "At the start of a paragraph, typing follows the next character");
    field.setRichValue({u"ab\ncd", {bold(0, 2), italic(3, 2)}});
    host.select("note", 3, 3); host.textInput(u"2");
    check(spansOf(field) == Spans{bold(0, 2), italic(3, 3)}, "The second paragraph's start follows its own first character");
    field.setRichValue({u"ab\n\ncd", {bold(0, 2)}});
    host.select("note", 3, 3); host.textInput(u"3");
    check(spansOf(field) == Spans{bold(0, 2)}, "An empty paragraph has no neighbor to follow, so it types plain");
    field.setRichValue({u"abcd", {bold(0, 4)}});
    host.select("note", 1, 3); host.textInput(u"z");
    check(spansOf(field) == Spans{bold(0, 3)}, "Replacing a selection follows the character before it");
    field.setRichValue({u"abcd", {bold(1, 3)}});
    host.select("note", 0, 2); host.textInput(u"z");
    check(spansOf(field) == Spans{bold(0, 3)}, "Replacing from the paragraph start follows the first character after the selection");
}

void eachStyledInsertionIsOneUndoEntry() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"ab"));
    auto& host = detail::access(ui);
    host.focus("note");
    host.select("note", 2, 2);
    host.keyDown(ctrl(u'B'));
    host.textInput(u"c");
    check(spansOf(field) == Spans{bold(2, 1)}, "A bold character");
    host.keyDown(ctrl(u'Z'));
    check(test::requireValue(field.richValue()).text == u"ab" && spansOf(field).empty(), "One undo removes the character and its style together");
    host.keyDown(ctrl(u'Y'));
    check(test::requireValue(field.richValue()).text == u"abc" && spansOf(field) == Spans{bold(2, 1)}, "Redo restores both");
    host.select("note", 0, 1);
    host.keyDown(ctrl(u'I'));
    host.keyDown(ctrl(u'Z'));
    check(spansOf(field) == Spans{bold(2, 1)} && test::requireValue(field.richValue()).text == u"abc", "One Ctrl+I is one undo entry");
}

void theFieldTakesCtrlBBeforeAnApplicationShortcut() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto rich = connectRich(ui, richComponent("note", u"abc"));
    auto plain = test::requireValue(ui.addTextField({.id = "plain", .value = u"abc", .multiline = true}));
    auto button = test::requireValue(ui.addButton({.id = "bold", .label = u"Bold"}));
    int pressed = 0;
    button.bind([&] { ++pressed; return Result{}; });
    check(bool(ui.addShortcut({.key = Key::other, .letter = u'B', .ctrl = true}, button)), "An application shortcut on Ctrl+B");
    auto& host = detail::access(ui);
    host.focus("note"); host.select("note", 0, 3);
    host.keyDown(ctrl(u'B'));
    check(pressed == 0 && spansOf(rich) == Spans{bold(0, 3)}, "With the rich field focused, the field takes Ctrl+B");
    host.focus("plain");
    host.keyDown(ctrl(u'B'));
    check(pressed == 1, "With any other field focused, the application shortcut fires");
    host.focus("bold");
    host.keyDown(ctrl(u'B'));
    check(pressed == 2, "With the rich field not focused, the application shortcut fires");
    rich.readOnly(true);
    host.focus("note");
    check(host.keyDown(ctrl(u'B')).status == Status::readOnly && pressed == 2, "A read-only rich field refuses the style but still keeps the key");
}

// ---- Colors --------------------------------------------------------------------------------
void aColorNameResolvesPerThemeAndUnknownNamesKeepTheirName() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"abc"));
    auto& host = detail::access(ui);
    check(field.setColors({{"red", {200, 0, 0}, {255, 120, 120}}, {"", {1, 1, 1}, {2, 2, 2}}}).status == Status::invalidValue &&
          field.setColors({{"red", {200, 0, 0}, {255, 120, 120}}, {"red", {1, 1, 1}, {2, 2, 2}}}).status == Status::invalidValue,
          "An empty or repeated color name is invalid_value");
    check(test::requireValue(field.colors()).empty(), "A refused list changes nothing");
    check(bool(field.setColors({{"red", {200, 0, 0}, {255, 120, 120}}, {"green", {0, 120, 0}, {120, 255, 120}}})), "Set the color list");
    check(test::requireValue(field.colors()).size() == 2 && (test::requireValue(field.colors()))[1].name == "green", "The list reads back in order");
    field.setStyle(0, 2, {.color = "red"});
    field.setStyle(2, 3, {.color = "teal"});
    check(host.namedColor("note", "red") == Color{200, 0, 0} && host.namedColor("note", "green") == Color{0, 120, 0}, "Light theme uses the light values");
    check(!host.namedColor("note", "").has_value(), "No name means the normal text color");
    ui.setPresentation({.variant = ThemeVariant::dark()});
    check(host.namedColor("note", "red") == Color{255, 120, 120}, "Switching theme recolors by name: dark values");
    check(!host.namedColor("note", "teal").has_value(), "A name that is not in the list falls back to the normal color");
    check(test::requireValue(field.richValue()).spans == Spans{colored(0, 2, "red"), colored(2, 1, "teal")}, "The unknown name stays in the value");
    int repaints = 0;
    host.onInvalidate([&] { ++repaints; });
    field.setColors({{"teal", {0, 128, 128}, {64, 224, 208}}});
    check(repaints == 1 && host.namedColor("note", "teal") == Color{64, 224, 208} && !host.namedColor("note", "red").has_value(),
          "Replacing the list repaints at once and applies to existing text");
    auto otherOwner = test::createUi(); auto& other = *otherOwner;
    auto plain = test::requireValue(other.addTextField({.id = "p", .multiline = true}));
    check(plain.setColors({}).status == Status::notSupported && plain.colors().status == Status::notSupported, "A field that is not rich has no color list");
}

// ---- Data connections ---------------------------------------------------------------------
void externalSourceChangesAndConflictsCoverStyles() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto model = std::make_shared<RichModel>();
    auto field = connectRich(ui, richComponent("note", u"abc"), model);
    model->value = {u"xyz", {bold(0, 1)}}; model->notify();
    check(test::requireValue(field.richValue()).text == u"xyz" && spansOf(field) == Spans{bold(0, 1)}, "An external change brings its text and styles");
    check(!field.sourceConflict().value.value(), "A clean field follows the source without a conflict");
    field.setStyle(1, 3, {.italic = true});
    check(!field.sourceConflict().value.value(), "A style edit is a local edit, not a conflict");
    model->value = {u"xyz", {bold(0, 2)}}; model->notify();
    check(spansOf(field) == Spans{bold(0, 1), italic(1, 2)} && field.sourceConflict().value.value(),
          "A source that changes only styles while the field is edited is a conflict");
    check(bool(field.useLatest()) && spansOf(field) == Spans{bold(0, 2)} && !field.sourceConflict().value.value(),
          "use_latest adopts the source's styles too");
    field.setStyle(0, 1, {.bold = false});
    check(bool(field.resetToSource()) && spansOf(field) == Spans{bold(0, 2)}, "reset_to_source restores text and styles");
    model->value = {u"xyz", {bold(0, 5)}}; model->notify();
    check(spansOf(field) == Spans{bold(0, 2)}, "A source value that is not valid (span past the text) is ignored");
}

void resettingToTheSourceRestartsTheDraftFromItsStyles() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto model = std::make_shared<RichModel>();
    auto field = connectRich(ui, richComponent("note", u"abc"), model);
    field.setStyle(0, 1, {.bold = true});
    model->value = {u"xyz", {italic(1, 2)}}; model->notify();
    check(bool(field.resetToSource()) && bool(field.confirm()) && model->lastWritten == RichText{u"xyz", {italic(1, 2)}} &&
          model->lastOrigin == RichText{u"xyz", {italic(1, 2)}},
          "A write after a reset starts from the source text and styles");
}

void confirmedAndImmediateWritesCarryTheRichValue() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto model = std::make_shared<RichModel>();
    auto field = connectRich(ui, richComponent("note", u"abc"), model);
    field.setStyle(0, 1, {.bold = true});
    check(model->writes == 0, "A confirmed field writes nothing until confirmed");
    check(bool(field.confirm()) && model->writes == 1 && model->lastWritten == RichText{u"abc", {bold(0, 1)}} && model->lastOrigin == RichText{u"abc", {}},
          "Confirm writes the value with its styles and the origin before the edit");
    field.setStyle(1, 2, {.underline = true});
    field.confirm();
    check(model->lastOrigin == RichText{u"abc", {bold(0, 1)}}, "The next write's origin is the value last written, styles included");
    auto& tree = ui.semantics();
    const auto node = tree.get({"note"});  // one snapshot: iterators of two different temporaries must not be compared
    check(node && std::find(test::requireValue(node).verbs.begin(), test::requireValue(node).verbs.end(), Verb::confirm) != test::requireValue(node).verbs.end(), "The semantic layer offers confirm");
}

void aConfirmationGroupTakesARichFieldInTheMixedForm() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto noteModel = std::make_shared<RichModel>();
    auto nameValue = std::make_shared<std::u16string>(u"n");
    auto note = test::requireValue(ui.addTextField(richComponent("note", u"abc")));
    auto name = test::requireValue(ui.addTextField({.id = "name", .value = u"n"}));
    auto button = test::requireValue(ui.addButton({.id = "ok", .label = u"OK"}));
    noteModel->value.text = u"abc";
    note.connectRichSource({[noteModel] { return noteModel->value; }, [](std::function<void()>) { return [] {}; }});
    name.connectSource({[nameValue] { return *nameValue; }, [](std::function<void()>) { return [] {}; }});
    RichText got, origin; std::u16string gotName; int calls = 0;
    check(bool(ui.connectConfirmation(button, {name, note}, [&](const std::vector<ConfirmFieldChange>& changes) {
        ++calls;
        gotName = std::get<Change<TextFieldHandle>>(changes[0]).value;
        const auto& rich = std::get<Change<TextFieldHandle, RichText>>(changes[1]);
        got = rich.value; origin = rich.origin;
        return ConfirmationResult{};
    })), "A rich field joins a mixed confirmation group");
    auto& host = detail::access(ui);
    host.focus("note"); host.select("note", 0, 2);
    host.keyDown(ctrl(u'B'));
    check(bool(host.invoke("ok")) && calls == 1 && got == RichText{u"abc", {bold(0, 2)}} && origin == RichText{u"abc", {}} && gotName == u"n",
          "The group's submit sees the rich value and origin beside the plain field");
    host.select("note", 2, 3); host.keyDown(ctrl(u'I'));
    host.invoke("ok");
    check(origin == RichText{u"abc", {bold(0, 2)}} && got == RichText{u"abc", {bold(0, 2), italic(2, 1)}}, "After a successful submit the origin includes the styles that were written");
}

// ---- Clipboard -----------------------------------------------------------------------------
// Plain text and the framework's private payload, as the Windows clipboard keeps two formats: a plain
// write replaces everything, so the payload of an earlier rich copy is gone.
struct MemoryClipboard final : Clipboard {
    std::optional<std::u16string> content;
    std::optional<std::string> payload;
    bool writeText(std::u16string_view text) override { content = std::u16string(text); payload.reset(); return true; }
    bool writeRichText(std::u16string_view text, std::string_view rich) override { content = std::u16string(text); payload = std::string(rich); return true; }
    Query<std::u16string> readText() override {
        if (!content) return {Status::notSupported, u"Clipboard has no text", std::nullopt};
        return {Status::ok, {}, content};
    }
    Query<std::string> readRichText() override {
        if (!payload) return {Status::notSupported, u"Clipboard has no rich text", std::nullopt};
        return {Status::ok, {}, payload};
    }
};
struct PlainOnlyClipboard final : Clipboard {  // a host that never learned the private format
    std::optional<std::u16string> content;
    bool writeText(std::u16string_view text) override { content = std::u16string(text); return true; }
    Query<std::u16string> readText() override { return {Status::ok, {}, content}; }
};


TextFieldHandle connectPlain(Ui& ui, ComponentConfig component) {
    auto model = std::make_shared<std::u16string>(component.value);
    auto field = test::requireValue(ui.addTextField(std::move(component)));
    field.connectSource({[model] { return *model; }, [](std::function<void()>) { return [] {}; }});
    field.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    return field;
}

void cutRechecksSelectionAfterClipboardWrite() {
    struct ReentrantClipboard final : Clipboard {
        std::u16string copied;
        std::function<void()> afterWrite;
        bool writeText(std::u16string_view text) override {
            copied = text;
            afterWrite();
            return true;
        }
        Query<std::u16string> readText() override { return {Status::notSupported, {}, {}}; }
    } clipboard;
    auto ui = test::createUi();
    auto field = connectPlain(*ui, {.id = "note", .value = u"abcd"});
    detail::access(*ui).setClipboard(&clipboard);
    check(bool(field.select(0, 2)), "Select the part to cut");
    Result nested;
    clipboard.afterWrite = [&] { nested = field.select(2, 4); };

    const auto cut = field.cut();
    check(bool(nested) && clipboard.copied == u"ab", "Clipboard published the original selection");
    check(cut.status == Status::busy, "Cut refuses to delete a newer selection");
    check(test::requireValue(field.draft()) == u"abcd", "The stale cut leaves the draft intact");
    const auto node = test::requireValue(ui->semantics().get({"note"}));
    check(node.textSelection && node.textSelection->anchor == 2 && node.textSelection->caret == 4,
          "The newer selection survives");
    check(field.undo().status == Status::emptyHistory, "The stale cut creates no undo step");
}


void pasteRechecksIntentAfterClipboardReads() {
    struct ReentrantClipboard final : Clipboard {
        std::function<void()> afterRead, afterRichRead;
        unsigned richReads = 0;
        bool writeText(std::u16string_view) override { return false; }
        Query<std::u16string> readText() override {
            if (afterRead) afterRead();
            return {Status::ok, {}, u"X"};
        }
        Query<std::string> readRichText() override {
            ++richReads;
            if (afterRichRead) afterRichRead();
            return {Status::notSupported, {}, {}};
        }
    };

    for (const bool changeFocus : {false, true}) {
        ReentrantClipboard clipboard;
        auto ui = test::createUi();
        auto field = connectRich(*ui, richComponent("note", u"abcd"));
        auto other = connectPlain(*ui, {.id = "other", .value = u"wxyz"});
        auto& host = detail::access(*ui);
        host.setClipboard(&clipboard);
        check(bool(field.focus()) && bool(field.select(0, 2)) && bool(other.select(0, 2)), "Prepare both paste targets");
        Result nested;
        if (changeFocus) {
            clipboard.afterRead = [&] { nested = other.focus(); };
        } else {
            clipboard.afterRichRead = [&] {
                nested = field.select(2, 4);
                if (nested) nested = field.select(0, 2);
            };
        }

        const auto paste = host.keyDown({.ctrl = true, .letter = u'V'});
        check(bool(nested), "The clipboard callback changed editing intent");
        check(paste.status == Status::busy, "Paste refuses a stale editing intent");
        check(clipboard.richReads == (changeFocus ? 0u : 1u), "Only the current intent requests a rich payload");
        check(test::requireValue(field.draft()) == u"abcd" && test::requireValue(other.draft()) == u"wxyz",
              "Neither field receives stale clipboard data");
        check(field.undo().status == Status::emptyHistory && other.undo().status == Status::emptyHistory,
              "The stale paste creates no undo step");
    }
}


void richWriterAcceptsOnlySubmittedStyles() {
    auto ui = test::createUi();
    auto field = test::requireValue(ui->addTextField(richComponent("note", u"abcd")));
    check(bool(field.connectRichSource({[] { return RichText{u"abcd", {}}; }, test::ignoreNotifications})),
          "Connect the original rich source");
    std::vector<RichText> origins, submitted;
    int changes = 0;
    Result nested;
    check(bool(ui->onChange([&] { ++changes; })), "Observe data changes");
    check(bool(field.connectRichImmediate([&](const auto& change) {
        origins.push_back(change.origin);
        submitted.push_back(change.value);
        if (submitted.size() == 1) nested = field.setStyle(0, 2, {.italic = true});
        return Result{Status::ok, u"saved"};
    })), "Connect the immediate writer");

    const auto outer = field.setStyle(0, 2, {.bold = true});
    check(bool(outer) && outer.message == u"saved" && bool(nested), "The outer write and nested draft both complete");
    check(submitted == std::vector<RichText>{{u"abcd", {bold(0, 2)}}} && changes == 2,
          "The nested edit announces its draft without reentering the writer");
    const auto newerDraft = test::requireValue(field.richValue());
    check(newerDraft.spans.size() == 1 && newerDraft.spans.front().bold && newerDraft.spans.front().italic,
          "The nested draft retains both styles");
    check(bool(field.setStyle(2, 4, {.italic = true})), "Submit a later edit");
    check(origins.size() == 2 && origins[1] == submitted[0], "The later origin includes only the submitted styles");
    check(bool(field.undo()) && test::requireValue(field.richValue()) == newerDraft, "Undo restores the newer draft");
}


struct DeferredClipboard final : detail::AsyncClipboard {
    std::uint64_t request = 0;
    detail::ClipboardData offered;
    bool hasText() const override { return true; }
    Result read(std::uint64_t id, bool) override { request = id; return {}; }
    Result write(std::uint64_t id, detail::ClipboardData data) override {
        request = id;
        offered = std::move(data);
        return {};
    }
};

void failedClipboardStartPreservesNestedRequest() {
    struct ReentrantClipboard final : detail::AsyncClipboard {
        std::function<void()> nested;
        std::vector<std::uint64_t> requests;
        bool hasText() const override { return true; }
        Result read(std::uint64_t id, bool) override {
            requests.push_back(id);
            if (requests.size() != 1) return {};
            nested();
            return {Status::failed, u"first request failed"};
        }
        Result write(std::uint64_t, detail::ClipboardData) override { return {Status::notSupported, {}}; }
    } clipboard;
    auto ui = test::createUi();
    auto field = connectPlain(*ui, {.id = "note", .value = u"abcd"});
    auto& host = detail::access(*ui);
    host.setAsyncClipboard(&clipboard);
    check(bool(field.focus()) && bool(field.select(0, 2)), "Prepare the clipboard target");
    Result nested;
    clipboard.nested = [&] { nested = host.keyDown({.ctrl = true, .letter = u'V'}); };

    const auto first = host.keyDown({.ctrl = true, .letter = u'V'});
    check(first.status == Status::failed && first.message == u"first request failed" && bool(nested) &&
          clipboard.requests.size() == 2, "The original start fails after the nested start succeeds");
    check(host.completeClipboard({clipboard.requests[0], {}, {u"stale", {}}}).status == Status::notFound,
          "The first request no longer owns the delivery");
    const detail::ClipboardDelivery latest{clipboard.requests[1], {}, {u"X", {}}};
    check(bool(host.completeClipboard(latest)), "The nested request still owns its delivery");
    check(test::requireValue(field.draft()) == u"Xcd" && host.completeClipboard(latest).status == Status::notFound,
          "The nested request edits the original selection once");
    check(bool(field.undo()) && test::requireValue(field.draft()) == u"abcd", "The delivered edit has one undo step");
}

void cursorRelayoutPreservesNestedEditing() {
    for (const auto key : {Key::home, Key::down}) {
        auto ui = test::createUi();
        auto field = connectRich(*ui, richComponent("note", u"abcd\nefgh"));
        auto& host = detail::access(*ui);
        check(bool(field.focus()) && bool(field.select(3, 3)), "Prepare the multiline cursor");
        int calls = 0;
        Result nested;
        host.onRelayout([&] {
            ++calls;
            nested = field.setStyle(0, 2, {.bold = true});
            if (nested) nested = field.select(2, 2);
        });
        const auto move = host.keyDown({.key = key});
        check(calls == 1 && bool(nested), "Relayout changed the style and selection");
        check(move.status == Status::busy, "Cursor motion refuses to resume a stale editing intent");
        const auto node = test::requireValue(ui->semantics().get({"note"}));
        check(node.textSelection && node.textSelection->anchor == 2 && node.textSelection->caret == 2 &&
              spansOf(field) == Spans{bold(0, 2)}, "The nested cursor and styled draft survive");
    }
}


void clipboardContinuationRechecksReadOnly() {
    struct ReentrantClipboard final : Clipboard {
        std::function<void()> changeAdmission;
        unsigned calls = 0;
        bool writeText(std::u16string_view) override {
            ++calls;
            changeAdmission();
            return true;
        }
        Query<std::u16string> readText() override {
            ++calls;
            changeAdmission();
            return {Status::ok, {}, u"X"};
        }
    };
    for (const bool cut : {false, true}) {
        ReentrantClipboard clipboard;
        auto ui = test::createUi();
        auto field = connectPlain(*ui, {.id = "note", .value = u"abcd"});
        auto& host = detail::access(*ui);
        host.setClipboard(&clipboard);
        check(bool(field.focus()) && bool(field.select(0, 2)), "Prepare the clipboard target");
        unsigned changes = 0;
        check(bool(ui->onChange([&] { ++changes; })), "Observe completed edits");
        Result readOnly;
        clipboard.changeAdmission = [&] { readOnly = field.readOnly(true); };
        const auto result = cut ? ui->semantics().perform({"note"}, Verb::cut)
                                : host.keyDown({.ctrl = true, .letter = u'V'});
        check(bool(readOnly) && clipboard.calls == 1 && result.status == Status::readOnly,
              "Clipboard continuation checks the live field's read-only admission");
        check(test::requireValue(field.draft()) == u"abcd" && changes == 0, "No edit reached the read-only field");
        check(bool(field.readOnly(false)) && field.undo().status == Status::emptyHistory, "The refusal creates no undo step");
    }
}


void sourceReadKeepsNestedDraftAndLatestValue() {
    for (const bool rich : {false, true}) {
        auto ui = test::createUi();
        auto configuration = rich ? richComponent("note", u"abcd") : ComponentConfig{.id = "note", .value = u"abcd"};
        auto field = test::requireValue(ui->addTextField(std::move(configuration)));
        std::function<void()> changed;
        auto subscribe = [&](std::function<void()> callback) { changed = std::move(callback); return [] {}; };
        unsigned reads = 0;
        Result nested;
        auto read = [&]() -> std::u16string {
            if (++reads == 1) return u"abcd";
            nested = rich ? field.setStyle(0, 2, {.bold = true}) : field.setValue(u"draft");
            return u"latest";
        };
        if (rich) {
            check(bool(field.connectRichSource({[&] { return RichText{read(), {}}; }, subscribe})), "Connect the rich source");
            check(bool(field.connectRichConfirmed([](const auto&) { return Result{}; })), "Connect a confirmed rich writer");
        } else {
            check(bool(field.connectSource({read, subscribe})), "Connect the plain source");
            check(bool(field.connectConfirmed([](const auto&) { return Result{}; })), "Connect a confirmed plain writer");
        }

        changed();
        check(bool(nested) && reads == 2, "The source runs one notification read and accepts a nested edit");
        check(test::requireValue(field.draft()) == (rich ? u"abcd" : u"draft"), "The outer delivery preserves the nested draft");
        if (rich) check(spansOf(field) == Spans{bold(0, 2)}, "A style-only edit also preserves its draft");
        check(test::requireValue(field.sourceConflict()), "The delivered value is available for conflict checking");
        check(bool(field.resetToSource()) && test::requireValue(field.draft()) == u"latest" && reads == 2,
              "Reset uses the delivered value without another read");
        check(field.undo().status == Status::emptyHistory, "Reset discards the old draft history");
    }
}

void completedTextWriteSurvivesNotificationFailure() {
    auto ui = test::createUi();
    auto field = test::requireValue(ui->addTextField({.id = "note", .value = u"old"}));
    check(bool(field.connectSource({[] { return std::u16string(u"old"); }, test::ignoreNotifications})), "Connect the original source");
    std::vector<std::u16string> accepted;
    check(bool(field.connectImmediate([&](const auto& change) {
        accepted.push_back(change.value);
        return Result{};
    })), "Connect the immediate writer");
    unsigned notifications = 0;
    check(bool(ui->onChange([&] {
        ++notifications;
        throw std::runtime_error("data update failed");
    })), "Connect the failing notification");

    const auto edit = ui->semantics().perform({"note"}, Verb::setValue, std::u16string(u"new"));
    check(edit.status == Status::failed && accepted == std::vector<std::u16string>{u"new"} && notifications == 1,
          "Notification failure preserves the single completed model write");
    const auto& stop = ui->stopReason();
    check(stop && stop->kind == StopReasonKind::applicationException && stop->where == "notify: data update",
          "The notification remains the original stop reason");
    check(field.undo().status == Status::failed && accepted.size() == 1 && notifications == 1,
          "A stopped environment refuses further edits");
}


void delayedPasteRequiresOriginalSelection() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"before"));
    auto& host = detail::access(ui);
    DeferredClipboard clipboard;
    host.setAsyncClipboard(&clipboard);
    host.focus("note");
    host.select("note", 0, 6);
    check(bool(host.keyDown(ctrl(u'V'))) && test::requireValue(field.richValue()).text == u"before", "paste waits for delivery");
    const auto pending = clipboard.request;
    host.select("note", 1, 1);
    host.select("note", 0, 6);
    check(!host.completeClipboard({pending, {}, {u"stale", {}}}) && test::requireValue(field.richValue()).text == u"before",
          "moving away and restoring the selection invalidates the first paste");
    host.keyDown(ctrl(u'V'));
    check(bool(host.completeClipboard({clipboard.request, {}, {u"繁體中文", {}}})), "new request accepts the delivery");
    check(test::requireValue(field.richValue()).text == u"繁體中文" && bool(field.undo()) && test::requireValue(field.richValue()).text == u"before",
          "a valid delivery replaces the original range in one undo step");
    host.select("note", 0, 6);
    host.keyDown(ctrl(u'V'));
    check(bool(host.completeClipboard({clipboard.request, {},
          {u"舊格式\r\n測試", "LcarsUI.RichText.1\n16\n舊格式\n測試\n1\n0 3 5 4:teal\n"}})) &&
          test::requireValue(field.richValue()) == RichText{u"舊格式\n測試", {{.start = 0, .length = 3, .bold = true, .underline = true, .color = "teal"}}},
          "a delivered legacy payload preserves styles when its text matches");
}

void delayedClipboardRespectsEditingAdmission() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"before"));
    auto other = connectRich(ui, richComponent("other", u"other"));
    auto& host = detail::access(ui);
    DeferredClipboard clipboard;
    host.setAsyncClipboard(&clipboard);
    field.focus();
    field.select(0, 6);
    field.setStyle(0, 6, {.bold = true});
    const auto before = test::requireValue(field.richValue());
    check(bool(field.cut()) && clipboard.offered.text == before.text && test::requireValue(field.richValue()) == before,
          "cut offers the original text before any edit");
    check(test::canonicalRichRoundTrip(clipboard.offered.rich, before), "cut offers canonical rich data");
    check(host.completeClipboard({clipboard.request, {Status::failed, {}}, {}}).status == Status::failed &&
          test::requireValue(field.richValue()) == before, "failed supply preserves text and style");
    field.cut();
    auto cut = clipboard.request;
    check(bool(host.completeClipboard({cut, {}, {}})) && test::requireValue(field.richValue()).text.empty() &&
          bool(field.undo()) && test::requireValue(field.richValue()) == before, "confirmed supply commits one undoable cut");
    check(!host.completeClipboard({cut, {}, {}}) && test::requireValue(field.richValue()) == before, "completion is consumed once");

    for (auto change : {
        +[](TextFieldHandle f, TextFieldHandle o, detail::UiState&) { o.focus(); f.focus(); },
        +[](TextFieldHandle f, TextFieldHandle, detail::UiState&) { f.readOnly(true); f.readOnly(false); },
        +[](TextFieldHandle f, TextFieldHandle, detail::UiState&) { f.enable(false); f.enable(true); f.focus(); },
        +[](TextFieldHandle, TextFieldHandle, detail::UiState& h) { h.compositionUpdate(u"x", 1); h.compositionCancel(); },
        +[](TextFieldHandle, TextFieldHandle, detail::UiState& h) { h.cancelInput(); },
        +[](TextFieldHandle f, TextFieldHandle, detail::UiState&) { f.setValue(u"edited"); f.undo(); }}) {
        field.select(0, 6);
        check(bool(host.keyDown(ctrl(u'V'))), "paste admitted");
        change(field, other, host);
        check(!host.completeClipboard({clipboard.request, {}, {u"stale", {}}}) && test::requireValue(field.richValue()) == before,
              "intervening editing intent invalidates delivery");
    }
    field.readOnly(true);
    check(bool(field.copy()) && field.cut().status == Status::readOnly &&
          host.keyDown(ctrl(u'V')).status == Status::readOnly, "read-only admits just copy");
    field.readOnly(false);
    field.select(0, 6);
    host.keyDown(ctrl(u'V'));
    for (auto status : {Status::notSupported, Status::failed}) {
        check(host.completeClipboard({clipboard.request, {status, {}}, {}}).status == status &&
              test::requireValue(field.richValue()) == before, "absence and failure are distinct and nonmutating");
        host.keyDown(ctrl(u'V'));
    }
    field.remove();
    check(!host.completeClipboard({clipboard.request, {}, {u"stale", {}}}), "a removed component refuses delivery");

    other.focus();
    field = connectRich(ui, richComponent("note", u"before"));
    field.select(0, 6);
    field.cut();
    field.remove();
    auto replacement = connectRich(ui, richComponent("note", u"before"));
    replacement.select(0, 6);
    check(!host.completeClipboard({clipboard.request, {}, {}}) && test::requireValue(replacement.richValue()).text == u"before",
          "reusing the ID and selection of an unfocused cut target cannot admit delivery");
}

void copyAndPasteKeepStylesBetweenRichFields() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto source = connectRich(ui, richComponent("source", u"abc\ndef"));
    auto target = connectRich(ui, richComponent("target", u"XY"));
    auto& host = detail::access(ui);
    MemoryClipboard clipboard;
    host.setClipboard(&clipboard);
    source.setStyle(1, 6, {.bold = true});
    source.setStyle(4, 7, {.color = "teal"});
    host.focus("source"); host.select("source", 1, 6);
    host.keyDown(ctrl(u'C'));
    check(clipboard.content == test::copiedClipboardText(u"bc\nde", test::ClipboardSeam::core) && clipboard.payload.has_value(),
          "Copy writes the LF plain text and the private payload together");
    check(test::requireValue(source.richValue()).text == u"abc\ndef", "Copy does not change the field");
    host.focus("target"); host.select("target", 1, 1);
    host.keyDown(ctrl(u'V'));
    check(test::requireValue(target.richValue()).text == u"Xbc\ndeY", "Paste inserts the text with its line break as LF");
    check(spansOf(target) == Spans{bold(1, 3), {.start = 4, .length = 2, .bold = true, .color = "teal"}}, "Paste keeps the copied styles, color names included, relative to the insertion");
    host.keyDown(ctrl(u'Z'));
    check(test::requireValue(target.richValue()).text == u"XY" && spansOf(target).empty(), "One paste is one undo entry");
}

void aColorNameMissingFromTheTargetListSurvivesAPaste() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto source = connectRich(ui, richComponent("source", u"abc"));
    auto target = connectRich(ui, richComponent("target"));
    source.setColors({{"red", {200, 0, 0}, {255, 120, 120}}});
    source.setStyle(0, 3, {.color = "red"});
    auto& host = detail::access(ui);
    MemoryClipboard clipboard; host.setClipboard(&clipboard);
    host.focus("source"); host.select("source", 0, 3); host.keyDown(ctrl(u'C'));
    host.focus("target"); host.keyDown(ctrl(u'V'));
    check(spansOf(target) == Spans{colored(0, 3, "red")} && !host.namedColor("target", "red").has_value(),
          "The name is kept in the value; the target (which has no such color) draws it in the normal color");
}

void externalPlainTextTakesTheTypingStyle() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"ab"));
    auto& host = detail::access(ui);
    MemoryClipboard clipboard; host.setClipboard(&clipboard);
    host.focus("note");
    field.setStyle(0, 1, {.bold = true});
    clipboard.write(u"xyz");
    host.select("note", 1, 1);
    host.keyDown(ctrl(u'V'));
    check(test::requireValue(field.richValue()).text == u"axyzb" && spansOf(field) == Spans{bold(0, 4)}, "Plain text pasted after a bold character is bold");
    host.select("note", 5, 5);
    host.keyDown(ctrl(u'V'));
    check(spansOf(field) == Spans{bold(0, 4)}, "Plain text pasted after a plain character is plain");
    host.select("note", 5, 5);
    host.keyDown(ctrl(u'B'));
    host.keyDown(ctrl(u'V'));
    check(spansOf(field) == Spans{bold(0, 4), bold(5, 3)}, "A pending Ctrl+B styles the pasted text");
    clipboard.content = u"Q\r\nR"; clipboard.payload = std::string("stale payload from another time");
    host.select("note", 0, 0);
    host.keyDown(ctrl(u'V'));
    check(test::requireValue(field.richValue()).text.substr(0, 4) == u"Q\nRa" && spansOf(field)[0] == bold(0, 7),
          "A private payload that does not belong to the plain text is ignored; the text is pasted with the typing style (CRLF becomes LF)");
}

void otherFieldsAndHostsGetPlainTextOnly() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto source = connectRich(ui, richComponent("source", u"a\nb"));
    auto multi = connectPlain(ui, {.id = "multi", .multiline = true, .visibleLines = 2});
    auto single = connectPlain(ui, {.id = "single"});
    auto& host = detail::access(ui);
    MemoryClipboard clipboard; host.setClipboard(&clipboard);
    source.setStyle(0, 3, {.bold = true});
    host.focus("source"); host.select("source", 0, 3); host.keyDown(ctrl(u'C'));
    host.focus("multi"); host.keyDown(ctrl(u'V'));
    check(multi.draft().value.value() == u"a\nb", "A plain multi-line field takes the text, with its line feed");
    host.focus("single"); host.keyDown(ctrl(u'V'));
    check(single.draft().value.value() == u"a b", "A single-line field takes the text by its own rule (breaks become spaces)");
    check(!multi.richValue() && multi.richValue().status == Status::notSupported, "The plain field holds no styles");
    PlainOnlyClipboard plainHost;
    host.setClipboard(&plainHost);
    host.focus("source"); host.select("source", 0, 1);
    host.keyDown(ctrl(u'C'));
    check(plainHost.content == u"a", "A host that only knows plain text receives plain text");
    host.focus("single"); host.select("single", 0, 3);
    host.keyDown(ctrl(u'V'));
    check(single.draft().value.value() == u"a", "A plain-only clipboard still pastes into a single-line field as before");
}

void cutRemovesStyledTextAndUndoRestoresIt() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"abcd"));
    auto& host = detail::access(ui);
    MemoryClipboard clipboard; host.setClipboard(&clipboard);
    field.setStyle(0, 2, {.bold = true});
    host.focus("note"); host.select("note", 0, 2);
    host.keyDown(ctrl(u'X'));
    check(test::requireValue(field.richValue()).text == u"cd" && spansOf(field).empty() && clipboard.content == u"ab" && clipboard.payload.has_value(), "Cut removes the text and copies it with its styles");
    host.keyDown(ctrl(u'Z'));
    check(test::requireValue(field.richValue()).text == u"abcd" && spansOf(field) == Spans{bold(0, 2)}, "Undo brings the styled text back");
}

void aRichPasteOverTheLimitIsRefusedWhole() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto source = connectRich(ui, richComponent("source", u"abcdef"));
    auto limited = richComponent("target", u"XY");
    limited.maxLength = 4;
    auto target = connectRich(ui, limited);
    auto& host = detail::access(ui);
    MemoryClipboard clipboard; host.setClipboard(&clipboard);
    source.setStyle(0, 6, {.bold = true});
    host.focus("source"); host.select("source", 0, 6); host.keyDown(ctrl(u'C'));
    host.focus("target"); host.select("target", 2, 2);
    check(host.keyDown(ctrl(u'V')).status == Status::invalidValue && test::requireValue(target.richValue()).text == u"XY" && spansOf(target).empty(),
          "A paste past max_length leaves text and styles untouched");
}

// ---- Semantic layer ------------------------------------------------------------------------
void theSemanticLayerReadsAndWritesStylesLikeTheTypedCalls() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"abcdef"));
    auto& tree = ui.semantics();
    auto node = tree.get({"note"});
    check(bool(node) && test::requireValue(node).rich && test::requireValue(node).styles.empty() && test::requireValue(node).typingStyle.has_value() && test::requireValue(node).typingStyle->plain(), "A rich node reports its styles and typing style");
    auto has = [&](Verb verb) { auto n = tree.get({"note"}); return std::find(test::requireValue(n).verbs.begin(), test::requireValue(n).verbs.end(), verb) != test::requireValue(n).verbs.end(); };
    check(has(Verb::setStyle) && has(Verb::setTypingStyle) && has(Verb::setValue), "The style verbs are offered to an editable rich field");
    check(bool(tree.perform({"note"}, Verb::setStyle, StyleEdit{1, 3, {.bold = true}})) && test::requireValue(tree.get({"note"})).styles == Spans{bold(1, 2)} && spansOf(field) == Spans{bold(1, 2)},
          "set_style applies a range, as TextFieldHandle::set_style does");
    check(tree.perform({"note"}, Verb::setStyle, StyleEdit{3, 1, {.bold = true}}).status == field.setStyle(3, 1, {.bold = true}).status &&
          tree.perform({"note"}, Verb::setStyle, StyleEdit{3, 1, {.bold = true}}).status == Status::invalidValue, "An invalid range gives the typed call's status");
    check(tree.perform({"note"}, Verb::setStyle, std::u16string(u"bold")).status == Status::invalidValue, "A wrong argument is invalid_value");
    check(bool(tree.perform({"note"}, Verb::setValue, RichText{u"xy", {italic(0, 1)}})) && test::requireValue(tree.get({"note"})).value == u"xy" && test::requireValue(tree.get({"note"})).styles == Spans{italic(0, 1)},
          "set_value with a rich value replaces text and styles");
    check(tree.perform({"note"}, Verb::setValue, RichText{u"xy", {italic(0, 1), bold(0, 2)}}).status == Status::invalidValue && test::requireValue(tree.get({"note"})).styles == Spans{italic(0, 1)},
          "An overlapping value is invalid_value and changes nothing");
    check(bool(tree.perform({"note"}, Verb::setValue, std::u16string(u"plain"))) && test::requireValue(tree.get({"note"})).styles.empty(), "A plain set_value leaves the text unstyled");
    check(bool(tree.perform({"note"}, Verb::setTypingStyle, TextStyle{.bold = true})) && test::requireValue(tree.get({"note"})).typingStyle->bold && field.typingStyle().value->bold,
          "The typing style set through the tree is the one the typed call reads");
    auto& host = detail::access(ui);
    host.focus("note"); host.select("note", 5, 5);
    host.select("note", 5, 5);
    check(!test::requireValue(tree.get({"note"})).typingStyle->bold, "Moving the caret ends the temporary typing style");
    field.readOnly(true);
    check(tree.perform({"note"}, Verb::setStyle, StyleEdit{0, 1, {.bold = true}}).status == field.setStyle(0, 1, {.bold = true}).status, "A read-only field gives the same status through both doors");
    check(!has(Verb::setStyle) && !has(Verb::setTypingStyle), "A read-only field does not offer the style verbs");
    auto otherOwner = test::createUi(); auto& other = *otherOwner;
    auto plain = connectPlain(other, {.id = "p", .value = u"abc", .multiline = true});
    check(!test::requireValue(other.semantics().get({"p"})).rich && other.semantics().perform({"p"}, Verb::setStyle, StyleEdit{0, 1, {.bold = true}}).status == Status::notSupported,
          "A plain field is not rich and refuses the style verbs");
}

void styleChangesRaiseAPropertyEventAndColorsResolveForTheTheme() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ui.bindAppearance(&webAppearance());
    auto field = connectRich(ui, richComponent("note", u"abc"));
    field.setColors({{"red", {200, 0, 0}, {255, 120, 120}}});
    auto& tree = ui.semantics();
    std::vector<std::string> properties;
    auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent& e) { if (e.kind == SemanticEventKind::propertyChanged && e.ref.id == "note") properties.push_back(e.property); }));
    field.setStyle(0, 1, {.bold = true});
    tree.dispatchEvents();
    check(std::find(properties.begin(), properties.end(), "styles") != properties.end() && std::find(properties.begin(), properties.end(), "value") == properties.end(),
          "A style change raises a 'styles' property event, and no 'value' event (the text did not change)");
    check(tree.textColor({"note"}, "red").value == std::optional<Color>(Color{200, 0, 0}), "A named color resolves to its light value");
    check(tree.textColor({"note"}, "").value == std::optional<Color>(test::requireValue(webAppearance().palette()).text), "No name resolves to the theme's normal text color");
    check(tree.textColor({"note"}, "nope").value == std::optional<Color>(test::requireValue(webAppearance().palette()).text), "An unknown name resolves to the normal text color too");
    ui.setPresentation({.variant = ThemeVariant::dark()});
    check(tree.textColor({"note"}, "red").value == std::optional<Color>(Color{255, 120, 120}), "After a theme change it resolves to the dark value");
    check(tree.textColor({"note"}, "").value == std::optional<Color>(test::requireValue(webAppearance().palette(ThemeVariant::dark())).text), "...and the normal color to the dark text color");
    auto otherOwner = test::createUi(); auto& other = *otherOwner;
    check(connectPlain(other, {.id = "p", .multiline = true}).describe().value->rich == false && other.semantics().textColor({"p"}, "").status == Status::notSupported,
          "Only rich fields resolve colors");
}

// ---- Layout and painting -------------------------------------------------------------------
// FakeMeasure at 16 px: an ASCII character is 8 px, a bold one 10 px, a line is 24 px tall. A 200 px
// field has a 176 px editor, a 14 px scrollbar reserve and 2 px of caret slack: 160 px of text per line.
struct Laid {
    test::FakeMeasure measure; ScrollState scroll; Frame frame;
    const Placement* field = nullptr;
    Laid(Ui& ui, const TextFieldHandle& handle, int width = 200) {
        frame = arrange(layout::component(handle), ui, webAppearance(), measure, width, 400, 1.f, scroll);
        field = frame.find(handle);
        check(field != nullptr && field->multiline, "The field is placed as a multi-line field");
    }
};
using Lines = std::vector<std::pair<unsigned, unsigned>>;
Lines linesOf(const Placement& p) {
    Lines out;
    for (const auto& line : p.view.lines) out.push_back({line.begin, line.end});
    return out;
}

void measurementDoesNotSettleObsoleteStyledLines() {
    struct EditingMeasure final : TextMeasure {
        test::FakeMeasure fake;
        std::function<void()> changeStyle;
        TextRun measureText(std::u16string_view text, int pixels) override {
            if (text.starts_with(u"aaaa") && changeStyle) std::exchange(changeStyle, {})();
            return fake.measureText(text, pixels);
        }
        TextRun measureStyledText(std::u16string_view text, int pixels, FontStyle style) override {
            if (text.starts_with(u"aaaa") && changeStyle) std::exchange(changeStyle, {})();
            return fake.measureStyledText(text, pixels, style);
        }
        int measureLineHeight(int pixels) override { return fake.measureLineHeight(pixels); }
    } measure;

    auto ui = test::createUi();
    auto field = connectRich(*ui, richComponent("note", std::u16string(20, u'a'), 1));
    check(bool(field.focus()) && bool(field.select(19, 19)), "Prepare the caret near the wrap");
    Result nested{Status::failed, {}};
    measure.changeStyle = [&] { nested = field.setStyle(0, 10, {.bold = true}); };
    ScrollState scroll;
    const auto answer = [&] { return test::requireValue(ui->semantics().get({"note"})).scroll.value(); };
    const auto interrupted = arrange(layout::component(field), *ui, webAppearance(), measure, 200, 400, 1.f, scroll);
    check(bool(interrupted.result) && bool(nested), "Measurement changes the styles during arrangement");
    check(answer().lineCount == 0, "Geometry measured before the style edit does not settle the view");

    const Laid current(*ui, field);
    check(linesOf(*current.field) == Lines{{0, 17}, {17, 20}}, "A clean frame wraps the new styled value");
    check(answer().lineCount == 2 && answer().firstLine == 1, "The settled scroll reveals the original caret after wrapping");
}


void wrappingAndCaretStopsFollowTheWidthOfBoldText() {
    auto plainUiOwner = test::createUi(); auto& plainUi = *plainUiOwner;
    auto plain = connectRich(plainUi, richComponent("note", std::u16string(20, u'a')));
    Laid unstyled(plainUi, plain);
    check(linesOf(*unstyled.field) == Lines{{0, 20}}, "Twenty plain characters fit one 160 px line");
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", std::u16string(20, u'a')));
    field.setStyle(0, 10, {.bold = true});
    Laid laid(ui, field);
    check(linesOf(*laid.field) == Lines{{0, 17}, {17, 20}}, "Ten bold (100 px) and seven plain (56 px) characters fill a line; the rest wraps");
    check(laid.field->view.lines[0].soft, "The wrapped piece continues into the next line");
    const auto& view = laid.field->view;
    check(laid.field->caretX(5) == view.text.x + 50 && laid.field->caretX(10) == view.text.x + 100 && laid.field->caretX(12) == view.text.x + 116,
          "Caret stops add up the bold advances (10 px) and then the plain ones (8 px)");
    check(laid.frame.textOffset(field, view.text.x + 116, view.text.y + 3) == 12 && laid.frame.textOffset(field, view.text.x + 52, view.text.y + 3) == 5,
          "A click lands on the stop nearest to it");
    const auto& pieces = view.lines[0].pieces;
    check(pieces.size() == 2 && pieces[0].end == 10 && pieces[0].style.bold && pieces[0].x == 0 && pieces[0].width == 100 &&
          pieces[1].begin == 10 && pieces[1].end == 17 && !pieces[1].style.bold && pieces[1].x == 100,
          "The line is cut into a bold run and a plain run, with their left edges");
    check(laid.field->bounds.h == unstyled.field->bounds.h, "Styling never changes the field's height");
}

void aStyleChangeAloneReWrapsTheNextArrange() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", std::u16string(20, u'a')));
    Laid before(ui, field);
    field.setStyle(0, 20, {.bold = true});
    Laid after(ui, field);
    check(linesOf(*before.field) == Lines{{0, 20}} && linesOf(*after.field) == Lines{{0, 16}, {16, 20}}, "All bold: 16 characters per 160 px line");
    check(detail::access(ui).fieldView("note")->lines.size() == 2, "Core's copy of the lines (for the cursor keys) is the new wrapping");
}

// Records what a component paints, so what the host would draw can be compared with expectations.
struct Recorder final : detail::ComponentPaint {
    struct Text { std::u16string text; FontStyle style; int x, y; Color color; };
    struct Fill { Rect rect; Color color; };
    std::vector<Text> texts; std::vector<Fill> fills;
    using ComponentPaint::ComponentPaint;
    void fill(Rect rect, Color color) override { fills.push_back({rect, color}); }
    void rounded(Rect, int, Color) override {}
    void clip(Rect) override {}
    void text(std::u16string_view value, int, int x, int y, Color color) override { texts.push_back({std::u16string(value), {}, x, y, color}); }
    void styledText(std::u16string_view value, int, FontStyle style, int x, int y, Color color) override { texts.push_back({std::u16string(value), style, x, y, color}); }
};
Recorder paint(Ui& ui, const Placement& field, std::string_view id) {
    auto semantics = *detail::access(ui).describe(id);
    Recorder recorder(detail::access(ui), field, semantics, webAppearance(), 1.f, true);
    detail::componentType(ComponentKind::textField).paint(recorder);
    return recorder;
}

void eachRunIsPaintedInItsFaceColorAndUnderline() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"abcdef"));
    field.setColors({{"red", {200, 0, 0}, {255, 120, 120}}});
    field.setStyle(0, 2, {.bold = true});
    field.setStyle(2, 4, {.italic = true, .underline = true});
    field.setStyle(4, 6, {.color = "red"});
    Laid laid(ui, field);
    const auto& view = laid.field->view;
    const auto textColor = detail::access(ui).effectivePalette(webAppearance()).text;
    auto recorded = paint(ui, *laid.field, "note");
    check(recorded.texts.size() == 3, "Three runs, three draw calls");
    check(recorded.texts[0].text == u"ab" && recorded.texts[0].style == FontStyle{true, false} && recorded.texts[0].x == view.text.x && recorded.texts[0].y == view.text.y && recorded.texts[0].color == textColor,
          "The bold run, at the left edge, in the normal text color");
    check(recorded.texts[1].text == u"cd" && recorded.texts[1].style == FontStyle{false, true} && recorded.texts[1].x == view.text.x + 20 && recorded.texts[1].color == textColor,
          "The italic run starts after the 20 px of bold text");
    check(recorded.texts[2].text == u"ef" && recorded.texts[2].style == FontStyle{false, false} && recorded.texts[2].x == view.text.x + 36 && recorded.texts[2].color == Color{200, 0, 0},
          "The red run is in the light value of its name");
    auto underline = std::find_if(recorded.fills.begin(), recorded.fills.end(), [&](const auto& f) { return f.rect == Rect{view.text.x + 20, view.text.y + 20, 16, 1}; });
    check(underline != recorded.fills.end() && underline->color == textColor && std::count_if(recorded.fills.begin(), recorded.fills.end(), [&](const auto& f) { return f.rect.h == 1 && f.rect.x >= view.text.x && f.rect.y == view.text.y + 20; }) == 1,
          "Exactly one underline: 1 px thick, under the italic run only (x 20, 16 px wide, at 5/6 of the line height)");
    ui.setPresentation({.variant = ThemeVariant::dark()});
    Laid dark(ui, field);
    auto recolored = paint(ui, *dark.field, "note");
    check(recolored.texts[2].color == Color{255, 120, 120} && recolored.texts[0].color == detail::access(ui).effectivePalette(webAppearance()).text,
          "After a theme change the same name paints in its dark value and plain text in the dark text color");
}

// #80 x #81: a centered or right-aligned rich line moves its runs with it, so the caret, the selection, the
// pointer hits and the drawn text all use the same x. FakeMeasure: "ab" bold is 20 px, "cd" plain 16 px,
// so line one is 36 px wide and line two ("ef", bold) 20 px.
void alignedRichLinesMoveTheirRunsWithTheLine() {
    for (auto align : {TextAlign::left, TextAlign::center, TextAlign::right}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto field = connectRich(ui, richComponent("note", u"abcd\nef"));
        field.setStyle(0, 2, {.bold = true});
        field.setStyle(2, 4, {.underline = true});
        field.setStyle(5, 7, {.bold = true});
        check(bool(field.setTextAlign(align)) && bool(field.focus()) && bool(field.select(1, 3)), "align, focus and select inside the first line");
        Laid laid(ui, field);
        const auto& view = laid.field->view;
        auto shiftOf = [&](float width) { return align == TextAlign::left ? 0.f : align == TextAlign::center ? (view.text.w - width) / 2 : 160.f - width; };
        const float shift0 = shiftOf(36), shift1 = shiftOf(20);
        const int x0 = view.text.x + static_cast<int>(std::lround(shift0)), x1 = view.text.x + static_cast<int>(std::lround(shift1));
        auto at = [&](float shift, float inside) { return view.text.x + static_cast<int>(std::lround(shift + inside)); };
        check(view.lines.size() == 2 && view.lines[0].shift == shift0 && view.lines[1].shift == shift1, "each line is shifted by its own width");
        const auto& first = view.lines[0].pieces;
        check(first.size() == 2 && first[0].x == shift0 && first[1].x == shift0 + 20 && view.lines[1].pieces.size() == 1 && view.lines[1].pieces[0].x == shift1,
              "every run's x moved with its line");
        check(laid.field->caretX(0) == x0 && laid.field->caretX(1) == at(shift0, 10) && laid.field->caretX(2) == at(shift0, 20) &&
              laid.field->caretX(3) == at(shift0, 28) && laid.field->caretX(4) == at(shift0, 36) &&
              laid.field->caretX(5) == x1 && laid.field->caretX(7) == at(shift1, 20), "caret stops sit where the runs are");
        const int row = view.text.y + 3, second = view.rowY(1) + 3;
        check(laid.frame.textOffset(field, x0 + 11, row) == 1 && laid.frame.textOffset(field, at(shift0, 27), row) == 3 &&
              laid.frame.textOffset(field, x1 + 21, second) == 7, "a click on a drawn run lands on the stop under it");
        auto drawn = paint(ui, *laid.field, "note");
        check(drawn.texts.size() == 3 && drawn.texts[0].text == u"ab" && drawn.texts[0].x == x0 && drawn.texts[1].text == u"cd" &&
              drawn.texts[1].x == at(shift0, 20) && drawn.texts[2].text == u"ef" && drawn.texts[2].x == x1, "the runs are drawn at their moved positions");
        const int underlineWidth = at(shift0, 36) - at(shift0, 20);
        check(std::any_of(drawn.fills.begin(), drawn.fills.end(), [&](const auto& f) { return f.rect == Rect{at(shift0, 20), view.text.y + 20, underlineWidth, 1}; }),
              "the underline sits under its own run");
        const int selectionFrom = laid.field->caretX(1), selectionTo = laid.field->caretX(3);
        check(std::any_of(drawn.fills.begin(), drawn.fills.end(), [&](const auto& f) { return f.rect == Rect{selectionFrom, view.text.y, selectionTo - selectionFrom, view.rowHeight}; }),
              "the selection fill spans exactly the selected characters as drawn");
        check(bool(field.select(2, 2)), "a caret between the runs");
        Laid caret(ui, field);
        auto withCaret = paint(ui, *caret.field, "note");
        check(std::any_of(withCaret.fills.begin(), withCaret.fills.end(), [&](const auto& f) { return f.rect.x == caret.field->caretX(2) && f.rect.x == at(shift0, 20) && f.rect.h == caret.field->view.rowHeight; }),
              "the caret is drawn at the seam of the two runs");
    }
}

void unknownColorNamesAndDisabledFieldsUseThePlainColors() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"abc"));
    field.setStyle(0, 3, {.underline = true, .color = "missing"});
    Laid laid(ui, field);
    const auto palette = detail::access(ui).effectivePalette(webAppearance());
    auto recorded = paint(ui, *laid.field, "note");
    check(recorded.texts.size() == 1 && recorded.texts[0].color == palette.text && test::requireValue(field.richValue()).spans[0].color == "missing",
          "A name that is not in the list paints in the normal text color and stays in the value");
    field.setColors({{"missing", {1, 2, 3}, {4, 5, 6}}});
    check(paint(ui, *Laid(ui, field).field, "note").texts[0].color == Color{1, 2, 3}, "Adding the color to the list recolors the same value");
    field.enable(false);
    auto disabled = paint(ui, *Laid(ui, field).field, "note");
    check(disabled.texts[0].color == palette.muted, "A disabled field paints in the muted color whatever the colors say");
}

void aRichFieldWithoutStylesLaysOutLikeAPlainOne() {
    auto richUiOwner = test::createUi(); auto& richUi = *richUiOwner; auto plainUiOwner = test::createUi(); auto& plainUi = *plainUiOwner;
    auto text = std::u16string(u"hello world again and more\n中文字\n") + std::u16string(45, u'x');
    auto rich = connectRich(richUi, richComponent("note", text));
    auto plain = connectPlain(plainUi, {.id = "note", .value = text, .multiline = true});
    Laid a(richUi, rich), b(plainUi, plain);
    check(linesOf(*a.field) == linesOf(*b.field) && a.field->bounds == b.field->bounds && a.field->view.thumb == b.field->view.thumb,
          "Wrapping, height and scrollbar match a plain multi-line field");
    for (std::size_t i = 0; i < a.field->view.lines.size(); ++i)
        check(a.field->view.lines[i].run.stops == b.field->view.lines[i].run.stops, "Caret stops match too");
}

void compositionTakesTheTypingStyleAndCommitsAsOneStyledUndoEntry() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = connectRich(ui, richComponent("note", u"ab"));
    auto& host = detail::access(ui);
    host.focus("note");
    field.setStyle(0, 1, {.bold = true});
    host.select("note", 1, 1);
    check(bool(host.compositionUpdate(u"ㄅ", 1)), "Start composing after a bold character");
    check(host.visibleStyleSpans("note") == Spans{bold(0, 2)} && spansOf(field) == Spans{bold(0, 1)},
          "The preedit is shown in the style it will take; the committed styles are untouched while composing");
    Laid laid(ui, field);
    const auto& pieces = laid.field->view.lines[0].pieces;
    check(pieces.size() == 2 && pieces[0].style.bold && pieces[0].end == 2 && !pieces[1].style.bold && pieces[1].begin == 2 && laid.field->view.lines[0].end == 3,
          "The line measures the preedit as a bold run and the rest as plain");
    check(bool(host.compositionCommit(u"你")) && test::requireValue(field.richValue()).text == u"a你b" && spansOf(field) == Spans{bold(0, 2)}, "The commit is bold, like typing there");
    check(bool(field.undo()) && test::requireValue(field.richValue()).text == u"ab" && spansOf(field) == Spans{bold(0, 1)}, "One undo removes the committed text and its style");
}

}

TEST(richtext, delayed_paste_requires_original_selection) {
    delayedPasteRequiresOriginalSelection();
}

TEST(richtext, delayed_clipboard_respects_editing_admission) {
    delayedClipboardRespectsEditingAdmission();
}

TEST(richtext, cut_rechecks_selection_after_clipboard_write) {
    cutRechecksSelectionAfterClipboardWrite();
}

TEST(richtext, paste_rechecks_intent_after_clipboard_reads) {
    pasteRechecksIntentAfterClipboardReads();
}

TEST(richtext, rich_writer_accepts_only_submitted_styles) {
    richWriterAcceptsOnlySubmittedStyles();
}

TEST(richtext, failed_clipboard_start_preserves_nested_request) {
    failedClipboardStartPreservesNestedRequest();
}

TEST(richtext, cursor_relayout_preserves_nested_editing) {
    cursorRelayoutPreservesNestedEditing();
}

TEST(richtext, measurement_does_not_settle_obsolete_styled_lines) {
    measurementDoesNotSettleObsoleteStyledLines();
}

TEST(richtext, clipboard_continuation_rechecks_read_only) {
    clipboardContinuationRechecksReadOnly();
}

TEST(richtext, source_read_keeps_nested_draft_and_latest_value) {
    sourceReadKeepsNestedDraftAndLatestValue();
}

TEST(richtext, completed_text_write_survives_notification_failure) {
    completedTextWriteSurvivesNotificationFailure();
}

TEST(richtext, normalization_merges_sorts_and_drops_empty_spans) {
    normalizationMergesSortsAndDropsEmptySpans();
}

TEST(richtext, normalization_rejects_overlap_and_out_of_range_spans) {
    normalizationRejectsOverlapAndOutOfRangeSpans();
}

TEST(richtext, a_rich_field_is_a_multi_line_option_fixed_at_creation) {
    aRichFieldIsAMultiLineOptionFixedAtCreation();
}

TEST(richtext, rich_values_are_read_and_written_in_normal_form) {
    richValuesAreReadAndWrittenInNormalForm();
}

TEST(richtext, styles_apply_to_a_range_and_are_one_undo_entry) {
    stylesApplyToARangeAndAreOneUndoEntry();
}

TEST(richtext, read_only_and_unconnected_rich_fields_refuse_style_edits) {
    readOnlyAndUnconnectedRichFieldsRefuseStyleEdits();
}

TEST(richtext, max_length_counts_plain_characters_only) {
    maxLengthCountsPlainCharactersOnly();
}

TEST(richtext, ctrl_b_toggles_the_selection_and_all_three_shortcuts_work) {
    ctrlBTogglesTheSelectionAndAllThreeShortcutsWork();
}

TEST(richtext, a_partly_styled_selection_becomes_fully_styled_first) {
    aPartlyStyledSelectionBecomesFullyStyledFirst();
}

TEST(richtext, without_a_selection_ctrl_b_changes_the_next_typed_text_only) {
    withoutASelectionCtrlBChangesTheNextTypedTextOnly();
}

TEST(richtext, typed_text_follows_the_previous_character_or_the_next_at_a_paragraph_start) {
    typedTextFollowsThePreviousCharacterOrTheNextAtAParagraphStart();
}

TEST(richtext, each_styled_insertion_is_one_undo_entry) {
    eachStyledInsertionIsOneUndoEntry();
}

TEST(richtext, the_field_takes_ctrl_b_before_an_application_shortcut) {
    theFieldTakesCtrlBBeforeAnApplicationShortcut();
}

TEST(richtext, a_color_name_resolves_per_theme_and_unknown_names_keep_their_name) {
    aColorNameResolvesPerThemeAndUnknownNamesKeepTheirName();
}

TEST(richtext, external_source_changes_and_conflicts_cover_styles) {
    externalSourceChangesAndConflictsCoverStyles();
}

TEST(richtext, a_reset_restarts_the_draft_from_the_source_styles) {
    resettingToTheSourceRestartsTheDraftFromItsStyles();
}

TEST(richtext, confirmed_and_immediate_writes_carry_the_rich_value) {
    confirmedAndImmediateWritesCarryTheRichValue();
}

TEST(richtext, a_confirmation_group_takes_a_rich_field_in_the_mixed_form) {
    aConfirmationGroupTakesARichFieldInTheMixedForm();
}

TEST(richtext, copy_and_paste_keep_styles_between_rich_fields) {
    copyAndPasteKeepStylesBetweenRichFields();
}

TEST(richtext, a_color_name_missing_from_the_target_list_survives_a_paste) {
    aColorNameMissingFromTheTargetListSurvivesAPaste();
}

TEST(richtext, external_plain_text_takes_the_typing_style) {
    externalPlainTextTakesTheTypingStyle();
}

TEST(richtext, other_fields_and_hosts_get_plain_text_only) {
    otherFieldsAndHostsGetPlainTextOnly();
}

TEST(richtext, cut_removes_styled_text_and_undo_restores_it) {
    cutRemovesStyledTextAndUndoRestoresIt();
}

TEST(richtext, a_rich_paste_over_the_limit_is_refused_whole) {
    aRichPasteOverTheLimitIsRefusedWhole();
}

TEST(richtext, the_semantic_layer_reads_and_writes_styles_like_the_typed_calls) {
    theSemanticLayerReadsAndWritesStylesLikeTheTypedCalls();
}

TEST(richtext, style_changes_raise_a_property_event_and_colors_resolve_for_the_theme) {
    styleChangesRaiseAPropertyEventAndColorsResolveForTheTheme();
}

TEST(richtext, wrapping_and_caret_stops_follow_the_width_of_bold_text) {
    wrappingAndCaretStopsFollowTheWidthOfBoldText();
}

TEST(richtext, a_style_change_alone_re_wraps_the_next_arrange) {
    aStyleChangeAloneReWrapsTheNextArrange();
}

TEST(richtext, each_run_is_painted_in_its_face_color_and_underline) {
    eachRunIsPaintedInItsFaceColorAndUnderline();
}

TEST(richtext, aligned_rich_lines_move_their_runs_with_the_line) {
    alignedRichLinesMoveTheirRunsWithTheLine();
}

TEST(richtext, unknown_color_names_and_disabled_fields_use_the_plain_colors) {
    unknownColorNamesAndDisabledFieldsUseThePlainColors();
}

TEST(richtext, a_rich_field_without_styles_lays_out_like_a_plain_one) {
    aRichFieldWithoutStylesLaysOutLikeAPlainOne();
}

TEST(richtext, composition_takes_the_typing_style_and_commits_as_one_styled_undo_entry) {
    compositionTakesTheTypingStyleAndCommitsAsOneStyledUndoEntry();
}
