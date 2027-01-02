#include <gtest/gtest.h>
#include "core_internal.hpp"
#include "component_type.hpp"
// C01-C03 behavior through the public core interface only; no window, GPU or font backend.
#include "check.hpp"
#include "isoduo/core.hpp"
#include <array>
#include <thread>
using namespace isoduo;
using test::check;

namespace {
// Application-owned source fixtures give legacy host input tests explicit write timing.
void populate(Ui& ui, std::vector<detail::Component> components) {
    for (auto& component : components) {
        if (component.kind == ComponentKind::textField) {
            auto model = std::make_shared<std::u16string>(component.value);
            auto field = ui.addTextField(std::move(component)).value.value();
            check(bool(field.connectSource({[model] { return *model; }, test::ignoreNotifications})), "Connect fixture source");
            check(bool(field.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; })), "Connect fixture write");
        } else if (component.kind == ComponentKind::button) (void)ui.addButton(std::move(component)).value.value();
        else (void)ui.addLabel(std::move(component)).value.value();
    }
}
std::vector<detail::Component> nameForm() {
    return {
        {ComponentKind::label, {.id = "name.label", .value = u"顯示名稱", .target = "name", .labelKind = LabelKind::name}},
        {ComponentKind::textField, {.id = "name", .value = u"測試使用者"}},
        {ComponentKind::label, {.id = "name.help", .value = u"單行文字", .target = "name", .labelKind = LabelKind::description}},
        {ComponentKind::label, {.id = "name.error", .target = "name", .labelKind = LabelKind::error}},
        {ComponentKind::label, {.id = "note", .value = u"第一行\n第二行"}},
    };
}

void labelsAssociateByTargetId() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, nameForm());
    auto field = detail::access(ui).describe("name");
    check(field && field->name == u"顯示名稱", "Field name comes from its name label");
    check(field->description == u"單行文字", "Description label is queryable from the field");
    check(field->labels == std::vector<Id>{"name.label", "name.help", "name.error"}, "Field lists every associated label");
    check(!field->invalid && field->error.empty(), "No error initially");
    auto error = detail::access(ui).describe("name.error");
    check(error && error->target == "name" && error->labelKind == LabelKind::error, "Error label points at its field");
    check(detail::access(ui).describe("note")->value == u"第一行\n第二行", "Plain labels keep multi-line display text");
}

void fieldErrorHasOneSource() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, nameForm());
    check(bool(detail::access(ui).setError("name", u"請填寫顯示名稱")), "Owner sets a field error");
    auto field = detail::access(ui).describe("name");
    check(field->invalid && field->error == u"請填寫顯示名稱", "Field reports invalid with its message");
    check(detail::access(ui).text("name.error") == u"請填寫顯示名稱", "Error label displays the field error");
    check(detail::access(ui).setError("note", u"x").status == Status::notSupported, "Labels cannot carry errors");
    check(detail::access(ui).setError("missing", u"x").status == Status::notFound, "Unknown target is reported");
    check(bool(detail::access(ui).setError("name", u"")) && !detail::access(ui).describe("name").value().invalid && detail::access(ui).text("name.error").empty(),
          "Empty message clears the error and its label");
}

std::vector<detail::Component> formWithButtons() {
    auto components = nameForm();
    components.push_back({ComponentKind::button, {.id = "apply", .label = u"套用"}});
    components.push_back({ComponentKind::button, {.id = "reset", .label = u"重設"}});
    return components;
}
KeyPress press(Key key, bool shift = false) { return {.key = key, .shift = shift}; }

void tabOrderSkipsLabelsAndDisabled() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, formWithButtons());
    check(detail::access(ui).focused().empty(), "Nothing focused initially");
    std::vector<Id> forward;
    for (int i = 0; i < 4; ++i) { detail::access(ui).keyDown(press(Key::tab)); forward.push_back(detail::access(ui).focused()); }
    check(forward == std::vector<Id>{"name", "apply", "reset", "name"}, "Tab walks fields and buttons, wraps, skips labels");
    detail::access(ui).keyDown(press(Key::tab, true));
    check(detail::access(ui).focused() == "reset", "Shift+Tab walks backwards and wraps");
    check(detail::access(ui).describe("reset")->focused && !detail::access(ui).describe("name").value().focused, "Focus is queryable");
    detail::access(ui).enable("apply", false);
    detail::access(ui).focus("name");
    detail::access(ui).keyDown(press(Key::tab));
    check(detail::access(ui).focused() == "reset", "Disabled button leaves the Tab order");
    check(detail::access(ui).focus("apply").status == Status::disabled && detail::access(ui).focused() == "reset", "Disabled component refuses focus");
    check(detail::access(ui).focus("note").status == Status::notSupported, "Labels never take focus");
    check(detail::access(ui).focus("missing").status == Status::notFound, "Unknown focus target is reported");
}

KeyPress ctrl(char16_t letter, bool shift = false) { return {.shift = shift, .ctrl = true, .letter = letter}; }
std::vector<detail::Component> twoFields() {
    auto components = formWithButtons();
    components.push_back({ComponentKind::textField, {.id = "alias", .value = u"別名"}});
    return components;
}

void typingRecordsOneHistoryEntryPerInput() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, twoFields());
    detail::access(ui).focus("name");
    detail::access(ui).select("name", 5, 5);
    for (auto ch : std::u16string(u"AB")) detail::access(ui).textInput(std::u16string(1, ch));
    detail::access(ui).textInput(u"\r");
    check(detail::access(ui).text("name") == u"測試使用者AB", "Committed characters insert at the caret; control characters are ignored");
    detail::access(ui).focus("alias");
    detail::access(ui).textInput(u"X");
    detail::access(ui).focus("name");
    detail::access(ui).keyDown(ctrl(u'Z'));
    check(detail::access(ui).text("name") == u"測試使用者A" && detail::access(ui).text("alias") == u"X別名", "Ctrl+Z undoes one input of the focused field only");
    detail::access(ui).keyDown(ctrl(u'Z', true));
    check(detail::access(ui).text("name") == u"測試使用者AB", "Ctrl+Shift+Z redoes");
    detail::access(ui).keyDown(ctrl(u'Z'));
    detail::access(ui).keyDown(ctrl(u'Z'));
    detail::access(ui).keyDown(ctrl(u'Y'));
    check(detail::access(ui).text("name") == u"測試使用者A", "Ctrl+Y redoes");
    detail::access(ui).textInput(u"C");
    check(detail::access(ui).redo("name").status == Status::emptyHistory && detail::access(ui).text("name") == u"測試使用者AC", "A new edit clears the field's redo");
    check(detail::access(ui).undo("alias") && detail::access(ui).text("alias") == u"別名", "Each field keeps its own history");
}

Selection selection(Ui& ui, std::string_view id) { return detail::access(ui).editSnapshot(id)->selection; }
bool at(Ui& ui, unsigned anchor, unsigned caret) {
    auto s = selection(ui, detail::access(ui).focused());
    return s.anchor == anchor && s.caret == caret;
}

void caretMovesByCodePointAndExtendsWithShift() {
    // "A", U+20000 (two UTF-16 units), "B", "中": UTF-16 length 5.
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, {{ComponentKind::textField, {.id = "t", .value = u"A\U00020000B中"}}});
    detail::access(ui).focus("t");
    detail::access(ui).keyDown(press(Key::home));
    check(at(ui, 0, 0), "Home puts the caret at the start");
    detail::access(ui).keyDown(press(Key::right));
    detail::access(ui).keyDown(press(Key::right));
    check(at(ui, 3, 3), "Right steps over a surrogate pair as one character");
    detail::access(ui).keyDown(press(Key::right, true));
    detail::access(ui).keyDown(press(Key::end, true));
    check(at(ui, 3, 5), "Shift extends from the anchor; Shift+End reaches the end");
    detail::access(ui).keyDown(press(Key::left));
    check(at(ui, 3, 3), "Left without Shift collapses to the selection start");
    detail::access(ui).keyDown(press(Key::backspace));
    check(detail::access(ui).text("t") == u"AB中" && at(ui, 1, 1), "Backspace removes the whole surrogate pair");
    detail::access(ui).keyDown(press(Key::del));
    check(detail::access(ui).text("t") == u"A中", "Delete removes the next character");
    detail::access(ui).keyDown(ctrl(u'A'));
    check(at(ui, 0, 2), "Ctrl+A selects all");
    detail::access(ui).keyDown(press(Key::backspace));
    check(detail::access(ui).text("t").empty(), "Backspace removes a selection");
    detail::access(ui).undo("t"); detail::access(ui).undo("t"); detail::access(ui).undo("t");
    check(detail::access(ui).text("t") == u"A\U00020000B中", "Each deletion was one undo entry");
    check(detail::access(ui).select("t", 2, 2).status == Status::invalidValue, "Selection inside a surrogate pair is rejected");
}

struct MemoryClipboard final : Clipboard {
    std::optional<std::u16string> content;
    bool failRead = false;
    bool writeText(std::u16string_view text) override { content = std::u16string(text); return true; }
    Query<std::u16string> readText() override {
        if (failRead) return {Status::failed, u"Clipboard unavailable", std::nullopt};
        if (!content) return {Status::notSupported, u"Clipboard has no text", std::nullopt};
        return {Status::ok, {}, content};
    }
};

void clipboardCallbackExceptionStopsOnlyItsUi() {
    struct ThrowingClipboard final : Clipboard {
        bool writeText(std::u16string_view text) override {
            check(text == u"keep", "The default rich write hands the application the selected plain text");
            throw std::runtime_error("custom clipboard write");
        }
        Query<std::u16string> readText() override { return {Status::ok, {}, u"new text"}; }
        Query<std::string> readRichText() override { throw 42; }
    };
    for (bool cut : {true, false}) {
        ThrowingClipboard clipboard;
        auto ui = test::createUi();
        auto field = test::requireValue(ui->addTextField({.id = "source", .multiline = true, .rich = true}));
        const RichText model{u"keep", {}};
        int writes = 0;
        check(field.connectRichSource({[&] { return model; }, test::ignoreNotifications}) &&
              field.connectRichImmediate([&](const Change<TextFieldHandle, RichText>&) { ++writes; return Result{}; }),
              "Connect text for an editable rich field");
        detail::access(*ui).setClipboard(&clipboard);
        check(field.focus() && field.select(0, 4), "Prepare a rich text field and selection");
        const auto result = cut ? field.cut() : detail::access(*ui).keyDown(ctrl(u'V'));
        check(result.status == Status::failed, "The operation reports the clipboard exception");
        const auto& stop = ui->stopReason();
        check(stop && stop->kind == StopReasonKind::applicationException &&
              stop->where == (cut ? "Clipboard::writeRich" : "Clipboard::readRich") &&
              stop->message == (cut ? "custom clipboard write" : ""),
              "The UI attributes the stop to the application callback");
        check(field.draft().status == Status::failed, "The stopped UI rejects later public queries");
        check(writes == 0, "A thrown clipboard operation never writes a change to the model");
        check(bool(test::createUi()->addButton({.id = "independent"})), "The exception leaves other UI environments usable");
    }
}

void clipboardReportsUnavailableSeparatelyFromEmpty() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, nameForm());
    MemoryClipboard clipboard;
    auto& host = detail::access(ui);
    host.setClipboard(&clipboard); host.focus("name");
    check(host.keyDown(ctrl(u'V')).status == Status::notSupported, "An open clipboard with no text is reported as empty");
    clipboard.failRead = true;
    check(host.keyDown(ctrl(u'V')).status == Status::failed && host.text("name") == u"\u6e2c\u8a66\u4f7f\u7528\u8005",
          "A clipboard that cannot be opened reports failure without editing the draft");
}

void pasteTurnsEachLineBreakIntoOneSpace() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, nameForm());
    MemoryClipboard clipboard;
    detail::access(ui).setClipboard(&clipboard);
    detail::access(ui).focus("name");
    clipboard.content = u"Alpha\r\nBeta";
    detail::access(ui).keyDown(ctrl(u'A'));
    detail::access(ui).keyDown(ctrl(u'V'));
    check(detail::access(ui).text("name") == u"Alpha Beta", "CRLF pastes as one space");
    detail::access(ui).keyDown(ctrl(u'Z'));
    check(detail::access(ui).text("name") == u"測試使用者", "Select-all plus paste is one undo entry");
    detail::access(ui).keyDown(ctrl(u'Y'));
    check(detail::access(ui).text("name") == u"Alpha Beta", "Redo restores the paste");
    check(detail::access(ui).paste("name", u"a\rb\nc\r\n\nd") && detail::access(ui).text("name") == u"Alpha Betaa b c  d",
          "Lone CR and LF each become one space; semantic paste inserts at the caret");
    detail::access(ui).select("name", 0, 5);
    detail::access(ui).keyDown(ctrl(u'C'));
    check(clipboard.content == u"Alpha" && detail::access(ui).text("name") == u"Alpha Betaa b c  d", "Copy writes the selection only");
    detail::access(ui).keyDown(ctrl(u'X'));
    check(clipboard.content == u"Alpha" && detail::access(ui).text("name") == u" Betaa b c  d", "Cut writes then removes the selection");
    detail::access(ui).undo("name");
    check(detail::access(ui).text("name") == u"Alpha Betaa b c  d", "Cut is one undo entry");
    check(detail::access(ui).paste("name", u"x\ty").status == Status::invalidValue && detail::access(ui).text("name") == u"Alpha Betaa b c  d",
          "Other control characters reject the whole paste and keep the text");
}

void readOnlyAllowsViewingAndCopyingOnly() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, formWithButtons());
    MemoryClipboard clipboard;
    detail::access(ui).setClipboard(&clipboard);
    detail::access(ui).focus("name");
    detail::access(ui).textInput(u"!");
    detail::access(ui).setReadOnly("name", true);
    check(detail::access(ui).describe("name")->readOnly && detail::access(ui).focus("name"), "Read-only field stays focusable and reports its state");
    detail::access(ui).keyDown(ctrl(u'A'));
    detail::access(ui).keyDown(ctrl(u'C'));
    check(clipboard.content == u"!測試使用者", "Read-only text can be selected and copied");
    clipboard.content = u"貼上";
    std::vector<Status> refused;
    refused.push_back(detail::access(ui).textInput(u"Y").status);
    refused.push_back(detail::access(ui).keyDown(ctrl(u'X')).status);
    refused.push_back(detail::access(ui).keyDown(ctrl(u'V')).status);
    refused.push_back(detail::access(ui).keyDown(press(Key::backspace)).status);
    refused.push_back(detail::access(ui).keyDown(ctrl(u'Z')).status);
    refused.push_back(detail::access(ui).setValue("name", u"semantic").status);
    check(refused == std::vector<Status>(6, Status::readOnly), "Every modifying path reports read_only");
    check(detail::access(ui).text("name") == u"!測試使用者" && clipboard.content == u"貼上", "Text and clipboard are untouched");
    detail::access(ui).setReadOnly("name", false);
    check(detail::access(ui).undo("name") && detail::access(ui).text("name") == u"測試使用者", "History position survived the read-only period");
}

void disabledFieldRefusesEveryEntryAndKeepsData() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, formWithButtons());
    int applies = 0;
    detail::access(ui).bind("apply", [&] { ++applies; return Result{}; });
    detail::access(ui).focus("name");
    detail::access(ui).textInput(u"!");
    detail::access(ui).enable("name", false);
    detail::access(ui).enable("apply", false);
    check(detail::access(ui).focused().empty(), "Disabling the focused component releases focus");
    std::vector<Status> refused{
        detail::access(ui).focus("name").status, detail::access(ui).pointerDown("name").status, detail::access(ui).select("name", 0, 1).status,
        detail::access(ui).copy("name").status, detail::access(ui).paste("name", u"x").status, detail::access(ui).undo("name").status,
        detail::access(ui).setValue("name", u"x").status, detail::access(ui).invoke("apply").status, detail::access(ui).pointerDown("apply").status};
    check(refused == std::vector<Status>(refused.size(), Status::disabled), "Pointer, keyboard and semantic entries all refuse");
    check(detail::access(ui).focusOrder() == std::vector<Id>{"reset"}, "Only the recovery entry stays in the Tab order");
    detail::access(ui).enable("name", true);
    detail::access(ui).enable("apply", true);
    check(detail::access(ui).text("name") == u"!測試使用者" && applies == 0 && detail::access(ui).undo("name"), "Re-enabling keeps text and history");
}

void compositionCommitsOnceAndNeverApplies() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, formWithButtons());
    int applies = 0;
    detail::access(ui).bind("apply", [&] { ++applies; return Result{}; });
    detail::access(ui).focus("name");
    detail::access(ui).select("name", 5, 5);
    detail::access(ui).compositionUpdate(u"ㄨㄛˇ", 3);
    check(test::requireValue(detail::access(ui).editSnapshot("name")->visible()) == u"測試使用者ㄨㄛˇ" && detail::access(ui).text("name") == u"測試使用者",
          "Preedit is shown but not committed");
    check(detail::access(ui).keyDown(ctrl(u'Z')).status == Status::busy && detail::access(ui).keyDown(press(Key::backspace)).status == Status::busy,
          "Editing keys belong to the IME while composing");
    check(detail::access(ui).invoke("apply").status == Status::busy && applies == 0, "No command runs while composing");
    int commandCalls = 0;
    const auto command = test::requireValue(ui.addButton({.id = "command"}));
    check(bool(command.bind([&] { ++commandCalls; return Result{}; })), "Bind the command button");
    check(command.invoke().status == Status::busy &&
              ui.semantics().perform({"command"}, Verb::invoke).status == Status::busy && commandCalls == 0,
          "Typed and semantic commands are both blocked during composition");
    check(detail::access(ui).select("name", 0, 0).status == Status::busy && detail::access(ui).editSnapshot("name")->composing,
          "Moving the selection cannot silently drop a composition the IME still holds");
    detail::access(ui).compositionUpdate(u"我", 1);
    detail::access(ui).compositionCommit(u"我");
    detail::access(ui).keyDown(press(Key::enter));
    check(detail::access(ui).text("name") == u"測試使用者我" && !detail::access(ui).editSnapshot("name").value().composing && applies == 0,
          "Commit inserts once; neither commit nor a later Enter applies");
    check(bool(command.invoke()) && bool(ui.semantics().perform({"command"}, Verb::invoke)) && commandCalls == 2,
          "Typed and semantic commands are both admitted once composition ends");
    detail::access(ui).undo("name");
    check(detail::access(ui).text("name") == u"測試使用者", "One commit is one undo entry");
    detail::access(ui).select("name", 0, 2);
    detail::access(ui).compositionUpdate(u"工作", 2);
    detail::access(ui).compositionCommit(u"工作");
    check(detail::access(ui).text("name") == u"工作使用者", "Commit replaces the selection");
    detail::access(ui).undo("name");
    detail::access(ui).compositionUpdate(u"ㄅ", 1);
    detail::access(ui).compositionCancel();
    check(detail::access(ui).text("name") == u"測試使用者" && detail::access(ui).redo("name") && detail::access(ui).text("name") == u"工作使用者",
          "Cancel keeps committed text and history, including redo");
    detail::access(ui).select("name", 5, 5);
    detail::access(ui).compositionUpdate(u"我", 1);
    detail::access(ui).focus("apply");
    check(detail::access(ui).text("name") == u"工作使用者我" && !detail::access(ui).editSnapshot("name").value().composing && applies == 0,
          "E01: focus leaving commits the preedit once, the same default the native IME showed");
    detail::access(ui).focus("name");
    detail::access(ui).undo("name");
    check(detail::access(ui).text("name") == u"工作使用者", "The blur commit is one undo entry");
    detail::access(ui).focus("apply");
    check(detail::access(ui).compositionCommit(u"遲到").status == Status::invalidValue && detail::access(ui).text("name") == u"工作使用者",
          "A commit with no composition and no focused field lands nowhere");
}

void compositionPageSwitchPointer() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, formWithButtons());
    auto tabs = ui.addTabs({.id = "tabs"}, {
        {{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}}).value.value();
    auto& host = detail::access(ui);
    host.focus("name"); host.select("name", 5, 5);
    host.compositionUpdate(u"\u6211", 1);
    check(bool(host.pointerDown("tabs", 1)) && bool(host.pointerUp("tabs", 1)), "Tab pointer press succeeds during composition");
    check(test::requireValue(tabs.active()) == OptionValue{"two"} && test::requireValue(tabs.describe()).focused &&
          host.text("name") == u"\u6e2c\u8a66\u4f7f\u7528\u8005\u6211" && !host.editSnapshot("name").value().composing,
          "Tab click commits composition once and switches page");
    host.focus("name"); host.undo("name");
    check(host.text("name") == u"\u6e2c\u8a66\u4f7f\u7528\u8005", "Composition is one undo entry");
}

void focusNotificationsQueueInsteadOfRecursing() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, formWithButtons());
    std::vector<std::pair<Id, Id>> heard;
    int depth = 0, deepest = 0;
    detail::access(ui).onFocus([&](const Id& from, const Id& to) {
        deepest = std::max(deepest, ++depth);
        heard.emplace_back(from, to);
        if (to == "apply") check(bool(detail::access(ui).focus("reset")) && detail::access(ui).focused() == "reset", "A write inside the callback is readable at once");
        --depth;
    });
    detail::access(ui).focus("apply");
    check(deepest == 1, "The focus callback is never re-entered");
    check((heard == std::vector<std::pair<Id, Id>>{{"", "apply"}, {"apply", "reset"}}) && detail::access(ui).focused() == "reset",
          "The nested move is delivered after the current notification, in order");
    detail::access(ui).onFocus([](const Id&, const Id&) { throw std::runtime_error("owner bug"); });
    check(detail::access(ui).focus("name").status == Status::failed && detail::access(ui).stopped(), "A throwing focus callback is reported, not hidden");
    check(ui.stopReason()->kind == StopReasonKind::internalError, "The framework focus observer failure is internal");
}

void keyboardEditingObeysTheSameAdmission() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, formWithButtons());
    detail::access(ui).focus("name");
    detail::access(ui).select("name", 2, 2);
    detail::access(ui).modal(true);
    check(detail::access(ui).keyDown(press(Key::right)).status == Status::blockedByModal && at(ui, 2, 2), "Caret keys respect the modal block");
    check(detail::access(ui).keyDown(ctrl(u'A')).status == Status::blockedByModal && at(ui, 2, 2), "Select-all respects the modal block");
    detail::access(ui).modal(false);
    MemoryClipboard clipboard;
    detail::access(ui).setClipboard(&clipboard);
    detail::access(ui).textInput(u"!");
    detail::access(ui).undo("name");
    detail::access(ui).setReadOnly("name", true);
    clipboard.content = u"x";
    std::vector<Status> refused{detail::access(ui).keyDown(ctrl(u'Y')).status, detail::access(ui).keyDown(press(Key::del)).status,
                                detail::access(ui).paste("name", u"x").status, detail::access(ui).cut("name").status, detail::access(ui).undo("name").status, detail::access(ui).redo("name").status};
    check(refused == std::vector<Status>(refused.size(), Status::readOnly), "Read-only refuses redo, Delete and semantic edits alike");
    detail::access(ui).setReadOnly("name", false);
    check(detail::access(ui).redo("name") && detail::access(ui).text("name") == u"測試!使用者", "The redo position survived");
}

void overLimitEditIsRejectedWhole() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, {{ComponentKind::textField, {.id = "code", .value = u"AB", .maxLength = 4}}});
    check(ComponentConfig{.id = "x"}.maxLength == defaultMaxTextLength && defaultMaxTextLength == 4096,
          "The default limit is public");
    detail::access(ui).focus("code");
    detail::access(ui).select("code", 2, 2);
    detail::access(ui).textInput(u"CD");
    check(detail::access(ui).textInput(u"E").status == Status::invalidValue, "Typing past the limit is rejected");
    check(detail::access(ui).paste("code", u"XYZ").status == Status::invalidValue, "Pasting past the limit is rejected");
    check(detail::access(ui).setValue("code", u"12345").status == Status::invalidValue, "Semantic writes obey the same limit");
    check(detail::access(ui).text("code") == u"ABCD" && detail::access(ui).undo("code") && detail::access(ui).text("code") == u"AB" && !detail::access(ui).undo("code"),
          "Rejected edits keep text and history");
    bool refused = false;
    refused = ui.addTextField({.id = "x", .value = u"toolong", .maxLength = 3}).status == Status::invalidValue;
    check(refused, "Initial text must respect the field limit");
}

void invalidTextInputPreservesTheSelectionAndRedo() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    populate(ui, {{ComponentKind::textField, {.id = "code", .value = u"A\U0001f600B"}}});
    auto& input = detail::access(ui);
    check(input.focus("code") && input.select("code", 3, 1) && input.textInput(u"x") && input.undo("code"),
          "Undo a replacement of a reverse selection across a surrogate pair");
    const std::u16string badUtf16{static_cast<char16_t>(0xd800), u'y'};
    check(input.textInput(u"x\ty").status == Status::invalidValue &&
          input.textInput(badUtf16).status == Status::invalidValue,
          "Each invalid input is rejected in full");
    const auto node = ui.semantics().get({"code"});
    check(node && test::requireValue(node).value == u"A\U0001f600B" && test::requireValue(node).textSelection == Selection{3, 1},
          "The draft and reverse selection are unchanged");
    check(input.redo("code") && input.text("code") == u"AxB", "The same replacement can still be redone");
}

void invalidTypedTextEditsPreserveSelectionAndRedo() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto field = test::requireValue(ui.addTextField({.id = "code", .value = u"A\U0001f600B", .maxLength = 4}));
    check(bool(field.connectSource({[] { return std::u16string(u"A\U0001f600B"); }, test::ignoreNotifications})),
          "Connect the initial value");
    int writes = 0;
    check(bool(field.connectConfirmed([&](const auto&) { ++writes; return Result{}; })), "Observe write callbacks");
    check(field.select(3, 1) && field.paste(u"x") && field.undo(), "Undo a replacement of a reverse selection");
    int changes = 0;
    check(bool(ui.onChange([&] { ++changes; })), "Observe UI changes");

    const auto before = ui.diagnostics().size();
    auto& tree = ui.semantics();
    auto unchanged = [&] {
        const auto node = test::requireValue(tree.get({"code"}));
        return node.value == u"A\U0001f600B" && node.textSelection == Selection{3, 1} && writes == 0 && changes == 0;
    };
    const std::u16string malformed{static_cast<char16_t>(0xd800)};
    check(field.setValue(malformed).status == Status::invalidValue && unchanged(), "Malformed replacement keeps edit state");
    check(field.setValue(u"12345").status == Status::invalidValue && unchanged(), "Over-limit replacement keeps edit state");
    check(field.paste(malformed).status == Status::invalidValue && unchanged(), "Malformed paste keeps edit state");
    check(field.paste(u"\r\nxyz").status == Status::invalidValue && unchanged(), "Over-limit normalized paste keeps edit state");
    check(tree.perform({"code"}, Verb::setValue, std::u16string(u"12345")).status == Status::invalidValue && unchanged(),
          "Invalid semantic input keeps edit state");
    check(ui.diagnostics().size() == before + 4 &&
          ui.diagnostics()[before].find("TextFieldHandle::setValue") != std::string::npos &&
          ui.diagnostics()[before + 1].find("TextFieldHandle::setValue") != std::string::npos &&
          ui.diagnostics()[before + 2].find("TextFieldHandle::paste") != std::string::npos &&
          ui.diagnostics()[before + 3].find("TextFieldHandle::paste") != std::string::npos,
          "Only typed invalid text edits add usage diagnostics");
    check(field.redo() && test::requireValue(field.draft()) == u"AxB", "The same replacement can still be redone");
    check(field.setValue(u"new") && field.undo(), "A valid full replacement can still be undone");
    const auto undone = test::requireValue(tree.get({"code"}));
    check(undone.value == u"AxB" && undone.textSelection == Selection{0, 3}, "Undo selects the replaced text");
}

void standaloneEditSessionPreeditReplacesAReverseSelection() {
    EditSession session;
    session.text = u"A\U0001f600BC";
    session.select(4, 2);
    check(session.selection == Selection{4, 1} && session.begin() == 1 && session.end() == 4,
          "Reverse selection snaps to the start of the surrogate pair and sorts its endpoints");
    check(bool(session.updateComposition(u"中\U0001f600", 3)), "Preedit update succeeds");
    check(test::requireValue(session.visible()) == u"A中\U0001f600C" && session.visibleCaret() == 4 && session.text == u"A\U0001f600BC",
          "Preedit replaces only the visible selection and positions its caret in UTF-16 units");
    session.cancelComposition();
    check(test::requireValue(session.visible()) == u"A\U0001f600BC" && session.visibleCaret() == 1 &&
          session.selection == Selection{4, 1}, "Cancel restores both the committed text and the reverse selection");
}

void publicValidationAndPasteNormalizationAgree() {
    const auto plain = test::requireValue(pasteAsSingleLine(u"a\r\n\U0001f600\rb\n"));
    const auto multiline = test::requireValue(pasteAsMultiLine(u"a\r\n\U0001f600\rb\n"));
    check(plain == u"a \U0001f600 b " && multiline == u"a\n\U0001f600\nb\n",
          "CRLF, CR, and LF each contribute one separator");
    check(validSingleLine(plain, 7) && !validSingleLine(plain, 6) &&
          validMultiLine(multiline, 7) && !validSingleLine(multiline) && !validMultiLine(u"a\r\nb"),
          "The validators count UTF-16 units and only the multiline validator accepts LF");
    const std::u16string invalid{static_cast<char16_t>(0xdc00)};
    check(!validSingleLine(test::requireValue(pasteAsSingleLine(invalid))) && !validMultiLine(test::requireValue(pasteAsMultiLine(invalid))),
          "Line-break normalization does not make malformed text valid");
    check(normalizeRichText({multiline, {{.start = 3, .length = 1, .bold = true, .color = {}}}}).status == Status::invalidValue,
          "A rich span cannot start between the halves of the surrogate pair");
}

bool has(const std::vector<Verb>& actions, Verb operation) {
    return std::find(actions.begin(), actions.end(), operation) != actions.end();
}

void ownerHearsFocusMovesAndSemanticsListActions() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; populate(ui, formWithButtons());
    std::vector<std::pair<Id, Id>> moves;
    detail::access(ui).onFocus([&](const Id& from, const Id& to) {
        moves.emplace_back(from, to);
        if (from == "name") detail::access(ui).setError("name", detail::access(ui).text("name").empty() ? u"必填" : u"");
    });
    detail::access(ui).focus("name");
    detail::access(ui).keyDown(ctrl(u'A'));
    detail::access(ui).keyDown(press(Key::backspace));
    detail::access(ui).keyDown(press(Key::tab));
    check((moves == std::vector<std::pair<Id, Id>>{{"", "name"}, {"name", "apply"}}), "Owner hears each focus move once");
    check(detail::access(ui).describe("name")->error == u"必填", "Owner can validate on blur");
    auto field = detail::access(ui).describe("name")->verbs;
    check(has(field, Verb::focus) && has(field, Verb::setValue) && has(field, Verb::paste) && has(field, Verb::undo) &&
          !has(field, Verb::redo) && !has(field, Verb::invoke), "Editable field lists what it can do now");
    detail::access(ui).setReadOnly("name", true);
    field = detail::access(ui).describe("name")->verbs;
    check(has(field, Verb::select) && has(field, Verb::copy) && !has(field, Verb::setValue) && !has(field, Verb::undo),
          "Read-only field lists only viewing actions");
    check((detail::access(ui).describe("apply")->verbs == std::vector<Verb>{Verb::focus}), "An unbound button only offers focus");
    std::get<ButtonHandle>(detail::access(ui).layoutHandle("apply")).bind([] { return Result{}; });
    check(has(detail::access(ui).describe("apply")->verbs, Verb::invoke), "A bound button offers invoke");
    detail::access(ui).enable("apply", false);
    check(detail::access(ui).describe("apply").value().verbs.empty() &&
          has(detail::access(ui).describe("note")->verbs, Verb::setTextAlign), "Disabled buttons offer nothing; labels offer their configuration verbs");
    int count = 0;
    std::get<LabelHandle>(detail::access(ui).layoutHandle("note")).connectSource([&] { return u"套用 " + std::u16string(1, char16_t(u'0' + count)) + u" 次"; });
    count = 2;
    check(detail::access(ui).text("note") == u"套用 2 次" && detail::access(ui).describe("note")->value == u"套用 2 次", "Bound label reads the owner's data on demand");
}
}

void confirmedFieldRespectsSharedCommandGuard() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "guard.field"}).value.value();
    auto button = ui.addButton({.id = "guard.button"}).value.value();
    field.connectSource({[] { return std::u16string(u"source"); }, [](std::function<void()>) { return [] {}; }});
    int writes = 0;
    Status nested = Status::ok;
    field.connectConfirmed([&](const Change<TextFieldHandle>&) { ++writes; nested = button.invoke().status; return Result{}; });
    field.setValue(u"draft");
    int commands = 0;
    button.bind([&] { ++commands; return field.confirm(); });
    check(button.invoke().status == Status::busy && writes == 0 && commands == 1, "A command cannot nest a standalone confirmation");
    check(bool(field.confirm()) && writes == 1 && nested == Status::busy && commands == 1,
          "Standalone confirmation works and blocks nested commands");
}

void publicTextOperationsObeyRestrictions() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; MemoryClipboard clipboard; detail::access(ui).setClipboard(&clipboard);
    auto field = ui.addTextField({.id = "public.text"}).value.value();
    field.connectSource({[] { return std::u16string(u"alpha"); }, [](std::function<void()>) { return [] {}; }});
    field.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    check(bool(field.select(0, 5)) && bool(field.copy()) && clipboard.content == u"alpha", "Public selection and copy");
    check(bool(field.cut()) && test::requireValue(field.describe()).value.empty(), "Public cut");
    check(bool(field.undo()) && bool(field.redo()) && test::requireValue(field.describe()).value.empty(), "Public undo and redo");
    field.readOnly(true);
    check(field.cut().status == Status::readOnly && field.redo().status == Status::readOnly && bool(field.copy()),
          "Read-only public operations share admission rules");
}

void handleQueriesReportExpiry() {
    TextFieldHandle field; ButtonHandle button; LabelHandle label;
    {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        field = ui.addTextField({.id = "query.field"}).value.value();
        button = ui.addButton({.id = "query.button"}).value.value();
        label = ui.addLabel({.id = "query.label"}).value.value();
        check(test::requireValue(button.describe()).kind == ComponentKind::button && test::requireValue(label.describe()).kind == ComponentKind::label,
              "Button and label expose semantic snapshots");
    }
    check(field.describe().status == Status::notFound && field.sourceConflict().status == Status::notFound &&
          button.describe().status == Status::notFound && button.executing().status == Status::notFound &&
          label.describe().status == Status::notFound, "Expired queries return an explicit error");
}

void workerReadsAreRejectedBeforeComponentLookup() {
    auto ui = test::createUi();
    auto field = test::requireValue(ui->addTextField({.id = "field", .value = u"hello"}));
    auto label = test::requireValue(ui->addLabel({.id = "label"}));
    auto& host = detail::access(*ui);
    // Keep both handles live, but make a premature lookup miss deterministically. The owner
    // leaves the records untouched from thread creation until join.
    auto& fieldId = host.find("field")->id;
    auto& labelId = host.find("label")->id;
    fieldId.clear();
    labelId.clear();
    Status mode{}, word{}, snapshot{};
    std::thread worker([&] {
        mode = label.writingMode().status;
        word = field.wordAt(0).status;
        snapshot = label.describe().status;
    });
    worker.join();
    fieldId = "field";
    labelId = "label";
    check(mode == Status::wrongThread, "Inquiry rejects the worker before looking up the label");
    check(word == Status::wrongThread, "Declared read rejects the worker before looking up the field");
    check(snapshot == Status::wrongThread, "Description rejects the worker before looking up the label");
}

void configurationRequiresUiThread() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "thread.field"}).value.value();
    auto label = ui.addLabel({.id = "thread.label"}).value.value();
    field.connectSource({[] { return std::u16string(u"source"); }, [](std::function<void()>) { return [] {}; }});
    Status reset = Status::ok, connect = Status::ok;
    std::thread worker([&] {
        reset = field.resetToSource().status;
        connect = label.connectSource([] { return std::u16string(u"wrong"); }).status;
    });
    worker.join();
    check(reset == Status::wrongThread && connect == Status::wrongThread &&
          test::requireValue(field.describe()).value == u"source" && test::requireValue(label.describe()).value.empty(),
          "Configuration rejects another thread without changing displayed values");
    auto fault = ui.addButton({.id = "thread.fault"}).value.value();
    fault.bind([]() -> Result { throw std::runtime_error("failure"); });
    check(fault.invoke().status == Status::failed && field.resetToSource().status == Status::failed &&
          label.connectSource([] { return std::u16string(u"late"); }).status == Status::failed,
          "Stopped UI rejects both configuration paths");
}

void groupActionCannotBeReplaced() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "group.field"}).value.value();
    auto button = ui.addButton({.id = "group.button"}).value.value();
    field.connectSource({[] { return std::u16string(u"source"); }, [](std::function<void()>) { return [] {}; }});
    int submitted = 0, replacement = 0;
    check(bool(ui.connectConfirmation(button, {field}, [&](const auto&) { ++submitted; return ConfirmationResult{}; })), "Group connects");
    auto rebind = button.bind([&] { ++replacement; return Result{}; });
    check(rebind.status == Status::invalidValue, "Rebinding a confirmation button returns an error");
    check(bool(button.invoke()) && submitted == 1 && replacement == 0, "The original confirmation still runs");
}

void unconnectedTextRejectsEdits() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "unconnected", .value = u"initial"}).value.value();
    auto snapshot = field.describe();
    check(field.setValue(u"changed").status == Status::invalidValue && test::requireValue(snapshot).value == u"initial" &&
          !has(test::requireValue(snapshot).verbs, Verb::setValue), "An unconnected field rejects edits and does not advertise editing");
}

void handlesExpireWithTheirComponentTree() {
    TextFieldHandle field;
    {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        field = ui.addTextField({.id = "handle.field", .value = u"initial"}).value.value();
        field.connectSource({[] { return std::u16string(u"initial"); }, [](std::function<void()>) { return [] {}; }});
        field.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
        check(bool(field.setValue(u"edited")) && test::requireValue(field.describe()).value == u"edited",
              "Typed handle edits and describes its field");
    }
    check(field.setValue(u"late").status == Status::notFound && field.describe().status == Status::notFound,
          "A retained handle cannot keep the component tree alive or operate after its end");
    check(field.enable(false).status == Status::notFound && field.readOnly(true).status == Status::notFound,
          "Configuration operations also report an expired component");
}

void sourceUpdatesFollowTheComponentLifetime() {
    std::u16string model = u"first";
    std::function<void()> changed;
    TextFieldHandle field;
    {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        field = ui.addTextField({.id = "source.field"}).value.value();
        field.connectSource({[&] { return model; }, [&](std::function<void()> callback) {
            changed = std::move(callback);
            return [&] { changed = {}; };
        }});
        check(test::requireValue(field.describe()).value == u"first", "A field reads its initial value from the app model");
        model = u"second";
        changed();
        check(test::requireValue(field.describe()).value == u"second", "A source notification refreshes an unedited field");
    }
    check(!changed, "Ending the component tree disconnects its source subscription");
}

void sourceConflictKeepsDraftUntilCancelled() {
    std::u16string model = u"original";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "conflict.field"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> callback) {
        changed = std::move(callback); return [&] { changed = {}; };
    }});
    auto confirm = ui.addButton({.id = "conflict.apply"}).value.value();
    std::optional<Change<TextFieldHandle>> submitted;
    ui.connectConfirmation(confirm, {field}, [&](const std::vector<ConfirmFieldChange>& changes) {
        submitted = std::get<Change<TextFieldHandle>>(changes.at(0));
        return ConfirmationResult{{Status::invalidValue, u"Conflict"}, {{field, u"Conflict"}}};
    });
    field.setValue(u"draft");
    model = u"newest";
    changed();
    check(test::requireValue(field.describe()).value == u"draft" && test::requireValue(field.describe()).sourceConflict && field.sourceConflict().value.value_or(false),
          "A different source value preserves the draft and signals the conflict");
    field.enable(false);
    check(test::requireValue(field.describe()).sourceConflict, "Conflict remains visible in disabled semantics");
    field.enable(true);
    check(confirm.invoke().status == Status::invalidValue && submitted && submitted->field == field &&
          submitted->value == u"draft" && submitted->origin == u"original",
          "A conflicted submission retains the draft and its original starting value");
    check(bool(field.useLatest()) && test::requireValue(field.describe()).value == u"newest" && !test::requireValue(field.sourceConflict()),
          "Choosing the latest value discards the draft and clears the conflict");
    check(bool(field.setValue(u"second draft")), "edit again from the latest value");
    model = u"another source value";
    changed();
    check(test::requireValue(field.describe()).sourceConflict && bool(field.resetToSource()) &&
          test::requireValue(field.describe()).value == u"another source value" && !test::requireValue(field.describe()).sourceConflict,
          "Reset also returns a conflicted field to its current source");
}

// After a reset the source value is also the value the next write starts from.
void resettingToTheSourceRestartsTheDraftFromIt() {
    std::u16string model = u"original";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "reset.field"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> callback) {
        changed = std::move(callback); return [&] { changed = {}; };
    }});
    std::optional<Change<TextFieldHandle>> written;
    field.connectConfirmed([&](const Change<TextFieldHandle>& change) { written = change; return Result{}; });
    field.setValue(u"draft");
    model = u"newest";
    changed();
    check(bool(field.resetToSource()) && bool(field.confirm()) && written && written->value == u"newest" && written->origin == u"newest",
          "A write after a reset starts from the source value");
}

void confirmationSubmitsDraftAndOriginAndKeepsHistory() {
    std::u16string model = u"before";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "confirm.field"}).value.value();
    auto apply = ui.addButton({.id = "confirm.apply"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> callback) {
        changed = std::move(callback); return [&] { changed = {}; };
    }});
    std::u16string receivedOrigin;
    ui.connectConfirmation(apply, {field}, [&](const std::vector<ConfirmFieldChange>& changes) {
        receivedOrigin = std::get<Change<TextFieldHandle>>(changes.at(0)).origin;
        model = std::get<Change<TextFieldHandle>>(changes.at(0)).value;
        changed();
        return ConfirmationResult{};
    });
    field.setValue(u"draft");
    check(bool(apply.invoke()) && model == u"draft" && receivedOrigin == u"before",
          "One application entry receives the draft and its origin");
    check(bool(field.undo()) && test::requireValue(field.describe()).value == u"before" && model == u"draft",
          "Undo after apply creates a draft without undoing the model change");
}

void rejectedGroupKeepsDraftsAndFocusesFirstError() {
    std::u16string a = u"one", b = u"two";
    std::function<void()> changedA, changedB;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto first = ui.addTextField({.id = "reject.first"}).value.value();
    auto second = ui.addTextField({.id = "reject.second"}).value.value();
    auto apply = ui.addButton({.id = "reject.apply"}).value.value();
    first.connectSource({[&] { return a; }, [&](std::function<void()> f) { changedA = std::move(f); return [&] { changedA = {}; }; }});
    second.connectSource({[&] { return b; }, [&](std::function<void()> f) { changedB = std::move(f); return [&] { changedB = {}; }; }});
    ui.connectConfirmation(apply, {first, second}, [&](const std::vector<ConfirmFieldChange>& changes) {
        check(changes.size() == 2 && std::get<Change<TextFieldHandle>>(changes[0]).value == u"bad one" && std::get<Change<TextFieldHandle>>(changes[1]).value == u"bad two",
              "Both drafts arrive together");
        return ConfirmationResult{{Status::invalidValue, u"Invalid"}, {{second, u"second problem"}, {first, u"first problem"}}};
    });
    first.setValue(u"bad one");
    second.setValue(u"bad two");
    check(apply.invoke().status == Status::invalidValue && test::requireValue(first.describe()).value == u"bad one" && test::requireValue(second.describe()).value == u"bad two",
          "Rejection keeps all drafts");
    check(test::requireValue(first.describe()).error == u"first problem" && test::requireValue(second.describe()).error == u"second problem" && test::requireValue(first.describe()).focused,
          "Rejection labels each field and focuses the first field in group order");
}

void confirmationBlocksReentryButPreservesNewEdits() {
    std::u16string model = u"start";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "busy.field"}).value.value();
    auto apply = ui.addButton({.id = "busy.apply"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> f) { changed = std::move(f); return [&] { changed = {}; }; }});
    int calls = 0;
    std::u16string secondOrigin;
    ui.connectConfirmation(apply, {field}, [&](const std::vector<ConfirmFieldChange>& changes) {
        ++calls;
        if (calls == 1) {
            check(apply.executing().value.value_or(false) && apply.invoke().status == Status::busy, "An executing confirmation cannot re-trigger");
            check(bool(field.setValue(u"newer")), "The field remains editable while the action executes");
        } else secondOrigin = std::get<Change<TextFieldHandle>>(changes[0]).origin;
        model = std::get<Change<TextFieldHandle>>(changes[0]).value;
        changed();
        return ConfirmationResult{};
    });
    field.setValue(u"sent");
    auto accepted = apply.invoke();
    check(bool(accepted), "The first confirmation succeeds");
    check(!test::requireValue(apply.executing()) && calls == 1, "Execution state resets and callback runs once");
    check(model == u"sent", "The submitted value reaches the model");
    check(test::requireValue(field.describe()).value == u"newer", "Edits during execution stay in the field");
    check(bool(apply.invoke()) && model == u"newer" && secondOrigin == u"sent",
          "The new draft starts from the submitted value");
}

void connectedTextRequiresExplicitWriteTiming() {
    std::u16string model = u"source";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "timing.field"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> f) { changed = std::move(f); return [&] { changed = {}; }; }});
    check(field.setValue(u"draft").status == Status::invalidValue && test::requireValue(field.describe()).value == u"source",
          "A connected editable field without explicit write timing rejects editing");
}

void sourceUpdateDuringCompositionKeepsPreedit() {
    std::u16string model = u"one";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "ime.source"}).value.value();
    auto apply = ui.addButton({.id = "ime.apply"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> f) { changed = std::move(f); return [&] { changed = {}; }; }});
    ui.connectConfirmation(apply, {field}, [](const std::vector<ConfirmFieldChange>&) { return ConfirmationResult{}; });
    field.focus();
    detail::access(ui).compositionUpdate(u"preedit", 7);
    model = u"external";
    changed();
    check(detail::access(ui).editSnapshot("ime.source")->composing && detail::access(ui).editSnapshot("ime.source")->preedit == u"preedit",
          "Source updates never discard an active composition");
    detail::access(ui).compositionCommit(u"text");
    check(test::requireValue(field.describe()).value == u"textone" && field.sourceConflict().value.value_or(false),
          "The committed composition remains a conflicting draft");
}

void editingAgainAfterMatchingTheSourceUsesTheNewOrigin() {
    std::u16string model = u"old";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "origin.field"}).value.value();
    auto apply = ui.addButton({.id = "origin.apply"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> f) { changed = std::move(f); return [&] { changed = {}; }; }});
    std::u16string sentOrigin;
    ui.connectConfirmation(apply, {field}, [&](const std::vector<ConfirmFieldChange>& changes) {
        sentOrigin = std::get<Change<TextFieldHandle>>(changes[0]).origin;
        return ConfirmationResult{};
    });
    field.setValue(u"draft");
    model = u"latest"; changed();
    field.setValue(u"latest");
    field.setValue(u"another draft");
    apply.invoke();
    check(sentOrigin == u"latest", "A fresh draft starts from the current source, not an older conflict origin");
}

void explicitImmediateWriteKeepsARejectedDraft() {
    std::u16string model = u"initial";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "immediate.field"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> f) { changed = std::move(f); return [&] { changed = {}; }; }});
    field.connectImmediate([&](const Change<TextFieldHandle>& change) {
        if (change.value == u"bad") return Result{Status::invalidValue, u"Rejected"};
        model = change.value;
        changed();
        return Result{};
    });
    check(bool(field.setValue(u"accepted")) && model == u"accepted", "Immediate writes reach the app modification entry");
    const auto before = ui.diagnostics().size();
    check(field.setValue(u"bad").status == Status::invalidValue && test::requireValue(field.describe()).value == u"bad" &&
          test::requireValue(field.describe()).error == u"Rejected" && model == u"accepted" &&
          ui.diagnostics().size() == before,
          "A rejected immediate write keeps the draft and its reason without a usage diagnostic");
}

void cancellingARejectedDraftClearsItsErrorWithoutWriting() {
    std::u16string model = u"saved";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "cancel.field"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> f) { changed = std::move(f); return [&] { changed = {}; }; }});
    int writes = 0;
    field.connectImmediate([&](const Change<TextFieldHandle>&) { ++writes; return Result{Status::invalidValue, u"Rejected"}; });
    field.setValue(u"bad");
    check(bool(field.useLatest()) && test::requireValue(field.describe()).value == u"saved" && !test::requireValue(field.describe()).invalid && writes == 1,
          "Cancelling restores the source, clears its rejection, and makes no new write");
}

void sourceNotificationsRequestARepaint() {
    std::u16string model = u"before";
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "paint.field"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> f) { changed = std::move(f); return [&] { changed = {}; }; }});
    int invalidations = 0;
    detail::access(ui).onInvalidate([&] { ++invalidations; });
    model = u"after";
    changed();
    check(invalidations == 1 && test::requireValue(field.describe()).value == u"after",
          "An external model update makes the new value visible to the host");
}

// The host repaints only when asked. Each change that shows asks by itself, through the typed handle or the semantic
// tree; one that is refused or shows nothing new asks for nothing.
void programmaticTextEditsRequestAFrame() {
    for (const bool rich : {false, true}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        const auto field = test::requireValue(ui.addTextField({.id = "field", .multiline = true, .rich = rich}));
        if (rich) {
            check(bool(field.connectRichSource({[] { return RichText{u"first line", {}}; }, test::ignoreNotifications})) &&
                      bool(field.connectRichConfirmed([](const auto&) { return Result{}; })), "Connect the rich field");
        } else {
            check(bool(field.connectSource({[] { return std::u16string(u"first line"); }, test::ignoreNotifications})) &&
                      bool(field.connectConfirmed([](const auto&) { return Result{}; })), "Connect the field");
        }
        int frames = 0;
        detail::access(ui).onInvalidate([&] { ++frames; });
        const auto asked = [&](const Result& result) { return std::pair{result.status, std::exchange(frames, 0) > 0}; };
        const std::pair shows{Status::ok, true}, showsNothingNew{Status::ok, false};

        check(asked(field.setValue(u"one two")) == shows, "setValue");
        check(asked(field.setValue(u"one two")) == showsNothingNew, "setValue with the same text");
        check(asked(field.undo()) == shows && asked(field.redo()) == shows, "undo and redo");
        check(asked(field.redo()) == std::pair{Status::emptyHistory, false}, "redo without a later change");
        check(asked(field.select(0, 3)) == shows, "select");
        check(asked(field.select(0, 3)) == showsNothingNew, "select the same range");
        check(asked(field.select(0, 99)) == std::pair{Status::invalidValue, false}, "select past the end");
        check(asked(field.selectWord(5)) == shows && asked(field.selectWord(5)) == showsNothingNew, "selectWord");
        check(asked(field.selectParagraph(0)) == shows, "selectParagraph");
        check(asked(ui.semantics().perform({"field"}, Verb::setValue, std::u16string(u"three"))) == shows, "Verb::setValue");
        check(asked(ui.semantics().perform({"field"}, Verb::setValue, std::u16string(u"three"))) == showsNothingNew,
              "Verb::setValue with the same text");
        check(asked(field.resetToSource()) == shows, "resetToSource");
        check(asked(field.resetToSource()) == showsNothingNew, "resetToSource without a draft");
        check(bool(field.setError(u"Refused")), "Show an error without a draft");
        frames = 0;
        check(asked(field.resetToSource()) == shows && test::requireValue(field.describe()).error.empty(),
              "resetToSource with only an error to clear");
        if (!rich) continue;
        const RichText styled{u"styled", {{.start = 0, .length = 6, .bold = true, .color = {}}}};
        StyleChange italic;
        italic.italic = true;
        TextStyle bold;
        bold.bold = true;
        check(asked(field.setRichValue(styled)) == shows, "setRichValue");
        check(asked(field.setRichValue(styled)) == showsNothingNew, "setRichValue with the same value");
        check(asked(field.setStyle(0, 3, italic)) == shows, "setStyle");
        check(asked(field.setStyle(0, 3, italic)) == showsNothingNew, "setStyle with the same style");
        check(asked(field.select(0, 0)) == shows, "select the start");
        check(asked(field.setTypingStyle(bold)) == shows, "setTypingStyle");
    }
}

void textEditRequestsItsFrameAfterTheWrite() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    const auto field = test::requireValue(ui.addTextField({.id = "field"}));
    std::u16string model = u"old", atFrame;
    Result answer;
    check(bool(field.connectSource({[&] { return model; }, test::ignoreNotifications})) &&
              bool(field.connectImmediate([&](const Change<TextFieldHandle>& change) {
                  if (answer) model = change.value;
                  return answer;
              })), "Connect an immediate write");
    int frames = 0;
    detail::access(ui).onInvalidate([&] { ++frames; atFrame = model; });
    check(bool(field.setValue(u"new")) && frames > 0 && atFrame == u"new", "The requested frame finds the written value");
    frames = 0;
    answer = {Status::invalidValue, u"Refused"};
    check(!field.setValue(u"bad") && frames > 0 && test::requireValue(field.describe()).error == u"Refused",
          "A refused write keeps the draft and its error, which a frame shows");
}

// The same for what a component shows besides its text: its error, whether it is enabled or read-only, the focus, a
// draft that is dropped, and the component itself.
void stateChangesRequestAFrame() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    const OptionValue one{"one"}, two{"two"};
    const std::vector<OptionItem> items{{one, u"One"}, {two, u"Two"}};
    const auto text = test::requireValue(ui.addTextField({.id = "text"}));
    const auto checkbox = test::requireValue(ui.addCheckbox({.id = "checkbox"}));
    const auto radio = test::requireValue(ui.addRadioGroup({.id = "radio"}, items));
    const auto slider = test::requireValue(ui.addSlider({.id = "slider"}, {0, 10, 1}));
    const auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown"}, items));
    const auto list = test::requireValue(ui.addList({.id = "list"}, items));
    const auto button = test::requireValue(ui.addButton({.id = "button"}));
    const auto area = test::requireValue(ui.addDrawingArea({.id = "area"}));
    const auto tabs = test::requireValue(ui.addTabs({.id = "tabs"}, {{one, u"One", true, {}}, {two, u"Two", true, {}}}));
    const auto navigation = test::requireValue(ui.addNavigationList({.id = "navigation"}, {{one, u"One", true, {}}, {two, u"Two", true, {}}}, one));
    const std::optional<OptionValue> selected = one;
    const auto accept = [](const auto&) { return Result{}; };
    check(bool(checkbox.connectSource({[] { return false; }, test::ignoreNotifications})) && bool(checkbox.connectConfirmed(accept)) &&
              bool(radio.connectSource({[&] { return selected; }, test::ignoreNotifications})) && bool(radio.connectConfirmed(accept)) &&
              bool(slider.connectSource({[] { return 1; }, test::ignoreNotifications})) && bool(slider.connectConfirmed(accept)) &&
              bool(dropdown.connectSource({[&] { return selected; }, test::ignoreNotifications})) && bool(dropdown.connectConfirmed(accept)),
          "Connect the fields that keep a draft");
    int frames = 0;
    detail::access(ui).onInvalidate([&] { ++frames; });
    // Runs the change twice: the first shows, and the second finds nothing left to change.
    const auto asksOnce = [&](const std::string& name, const auto& change) {
        frames = 0;
        check(bool(change()) && frames > 0, (name + " requests a frame").c_str());
        frames = 0;
        check(bool(change()) && frames == 0, (name + " again requests none").c_str());
    };
    asksOnce("setError", [&] { return text.setError(u"Refused"); });
    asksOnce("setError with another message", [&] { return text.setError(u"Refused again"); });
    asksOnce("Clearing the error", [&] { return text.setError(u""); });
    asksOnce("readOnly", [&] { return text.readOnly(true); });
    asksOnce("Ending readOnly", [&] { return text.readOnly(false); });

    const auto focuses = [&](const std::string& name, const auto& component) {
        asksOnce("Focusing the " + name, [&] { return component.focus(); });
    };
    focuses("text field", text); focuses("checkbox", checkbox); focuses("radio group", radio); focuses("slider", slider);
    focuses("dropdown", dropdown); focuses("list", list); focuses("button", button); focuses("tabs", tabs); focuses("navigation list", navigation);
    asksOnce("Verb::focus", [&] { return ui.semantics().perform({"text"}, Verb::focus); });

    const auto drops = [&](const std::string& name, const auto& field, const auto& edit) {
        check(bool(edit()), ("Make a draft in the " + name).c_str());
        asksOnce("useLatest of the " + name, [&] { return field.useLatest(); });
    };
    drops("checkbox", checkbox, [&] { return checkbox.toggle(); });
    drops("radio group", radio, [&] { return radio.select(two); });
    drops("slider", slider, [&] { return slider.setValue(7); });
    drops("dropdown", dropdown, [&] { return dropdown.select(two); });

    const auto switches = [&](const std::string& name, const auto& component) {
        asksOnce("Disabling the " + name, [&] { return component.enable(false); });
        asksOnce("Enabling the " + name, [&] { return component.enable(true); });
    };
    switches("text field", text); switches("checkbox", checkbox); switches("radio group", radio); switches("slider", slider);
    switches("dropdown", dropdown); switches("list", list); switches("button", button); switches("drawing area", area);

    check(bool(button.enable(false)), "Disable the button");
    frames = 0;
    check(button.focus().status == Status::disabled && frames == 0, "A refused focus requests no frame");
    check(!ui.addButton({.id = "button"}) && frames == 0, "A refused creation requests no frame");
    check(bool(ui.addButton({.id = "new"})) && frames > 0, "A new component requests a frame");
    check(bool(button.remove()), "Remove the button");
    frames = 0;
    check(!button.enable(true) && frames == 0, "A removed component requests no frame");
}

void ungroupedConfirmedConnectionWritesOnlyOnConfirm() {
    std::u16string model = u"before", origin;
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "single.field"}).value.value();
    field.connectSource({[&] { return model; }, [&](std::function<void()> f) { changed = std::move(f); return [&] { changed = {}; }; }});
    field.connectConfirmed([&](const Change<TextFieldHandle>& change) {
        origin = change.origin;
        model = change.value;
        changed();
        return Result{};
    });
    check(bool(field.setValue(u"draft")) && model == u"before", "Confirmed mode retains the draft without an immediate write");
    check(bool(ui.semantics().perform({"single.field"}, Verb::confirm)) && model == u"draft" && origin == u"before", "Semantic confirm submits the draft and its origin");
}

void checkboxTogglesAConnectedBoolean() {
    bool model = true;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto box = ui.addCheckbox({.id = "notice", .label = u"Notices"}).value.value();
    box.connectSource({[&] { return model; }, [](std::function<void()>) { return [] {}; }});
    box.connectImmediate([&](const Change<CheckboxHandle>& change) { model = change.value; return Result{}; });
    check(bool(box.toggle()) && !model && !test::requireValue(box.draft()) && test::requireValue(box.describe()).value == u"false",
          "Toggling changes the connected boolean and its semantic value exactly once");
}

void checkboxInputAndDisabledStateAgree() {
    bool model = false;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto box = ui.addCheckbox({.id = "notice", .label = u"Notices"}).value.value();
    box.connectSource({[&] { return model; }, [](std::function<void()>) { return [] {}; }});
    box.connectImmediate([&](const Change<CheckboxHandle>& change) { model = change.value; return Result{}; });
    auto& host = detail::access(ui);
    box.focus(); host.keyDown({.key = Key::space}); host.keyDown({.key = Key::space, .repeat = true}); host.keyUp(Key::space);
    check(model && test::requireValue(box.describe()).checked == true, "Space changes the value and check mark once");
    box.enable(false);
    check(box.toggle().status == Status::disabled && model && test::requireValue(box.describe()).checked == true,
          "A disabled checkbox keeps its value and check mark");
}

// The user's own input is not a typed handle call: a refused press is the application's silent no-op (ADR 0022).
void keyPressOnAnUnwiredCheckboxReportsNoUsageError() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto box = ui.addCheckbox({.id = "notice", .label = u"Notices"}).value.value();
    auto& host = detail::access(ui);
    check(bool(box.focus()), "Focus the unwired checkbox");
    host.keyDown({.key = Key::space});
    check(host.keyUp(Key::space).status == Status::invalidValue && ui.diagnostics().empty(),
          "The refused press reports no usage diagnostic");
    check(box.toggle().status == Status::invalidValue && ui.diagnostics().size() == 1,
          "The same refusal through the handle reports one");
}

void radioCanStartEmptyAndSkipDisabledOptions() {
    std::optional<OptionValue> model;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto group = ui.addRadioGroup({.id = "mode", .label = u"Mode"},
        {{{"normal"}, u"Normal", false}, {{"focus"}, u"Focus", true}, {{"offline"}, u"Offline", false}}).value.value();
    group.connectSource({[&] { return model; }, [](std::function<void()>) { return [] {}; }});
    group.connectImmediate([&](const Change<RadioGroupHandle>& change) { model = change.value; return Result{}; });
    check(!test::requireValue(group.draft()).has_value(), "A radio group can initially have no selection");
    check(group.select({"normal"}).status == Status::disabled && !model, "Disabled options cannot be selected");
    group.focus();
    detail::access(ui).keyDown({.key = Key::right});
    check(model == OptionValue{"focus"} && test::requireValue(group.draft()) == model, "Direction selects the first enabled option");
    detail::access(ui).keyDown({.key = Key::right});
    check(model == OptionValue{"focus"}, "At the end navigation does not wrap");
}

void mixedConfirmationSubmitsOneBatch() {
    std::u16string name = u"before";
    bool enabled = true;
    std::optional<OptionValue> mode = OptionValue{"normal"};
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto text = ui.addTextField({.id = "name"}).value.value();
    auto box = ui.addCheckbox({.id = "enabled"}).value.value();
    auto radio = ui.addRadioGroup({.id = "mode"}, {{{"normal"}, u"Normal"}, {{"focus"}, u"Focus"}}).value.value();
    auto apply = ui.addButton({.id = "apply"}).value.value();
    text.connectSource({[&] { return name; }, [](std::function<void()>) { return [] {}; }});
    box.connectSource({[&] { return enabled; }, [](std::function<void()>) { return [] {}; }});
    radio.connectSource({[&] { return mode; }, [](std::function<void()>) { return [] {}; }});
    int calls = 0;
    ui.connectConfirmation(apply, {text, box, radio}, [&](const std::vector<ConfirmFieldChange>& changes) {
        ++calls;
        name = std::get<Change<TextFieldHandle>>(changes[0]).value;
        enabled = std::get<Change<CheckboxHandle>>(changes[1]).value;
        mode = std::get<Change<RadioGroupHandle>>(changes[2]).value;
        return ConfirmationResult{};
    });
    text.setValue(u"after"); box.toggle(); radio.select({"focus"});
    check(name == u"before" && enabled && mode == OptionValue{"normal"}, "All three edits stay drafts before apply");
    check(bool(apply.invoke()) && calls == 1 && name == u"after" && !enabled && mode == OptionValue{"focus"},
          "Apply submits one batch containing all three value types");
}

void mixedRejectionMarksEachFieldAndFocusesFirst() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto text = ui.addTextField({.id = "text"}).value.value();
    auto box = ui.addCheckbox({.id = "box"}).value.value();
    auto radio = ui.addRadioGroup({.id = "radio"}, {{{"a"}, u"A"}}).value.value();
    auto apply = ui.addButton({.id = "apply"}).value.value();
    text.connectSource({[] { return std::u16string(u"old"); }, [](std::function<void()>) { return [] {}; }});
    box.connectSource({[] { return false; }, [](std::function<void()>) { return [] {}; }});
    radio.connectSource({[] { return std::optional<OptionValue>{}; }, [](std::function<void()>) { return [] {}; }});
    ui.connectConfirmation(apply, {text, box, radio}, [&](const auto&) {
        return ConfirmationResult{{Status::invalidValue, u"Rejected"}, {{radio, u"Radio error"}, {box, u"Box error"}, {text, u"Text error"}}};
    });
    text.setValue(u"draft"); box.toggle(); radio.select({"a"});
    check(apply.invoke().status == Status::invalidValue && test::requireValue(text.describe()).focused,
          "Rejection focuses the first field in the group, regardless of error ordering");
    check(test::requireValue(text.describe()).error == u"Text error" && test::requireValue(box.describe()).error == u"Box error" && test::requireValue(radio.describe()).error == u"Radio error",
          "Each field exposes its own rejection reason");
    check(test::requireValue(text.draft()) == u"draft" && test::requireValue(box.draft()) && test::requireValue(radio.draft()) == OptionValue{"a"}, "Rejected drafts are retained");
}

void radioAllDisabledRemainsEmptyAndTabCanLeave() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto radio = ui.addRadioGroup({.id = "radio"},
        {{{"a"}, u"A", false}, {{"b"}, u"B", false}}).value.value();
    auto next = ui.addButton({.id = "next"}).value.value();
    radio.connectSource({[] { return std::optional<OptionValue>{}; }, [](std::function<void()>) { return [] {}; }});
    radio.connectImmediate([](const Change<RadioGroupHandle>&) { return Result{}; });
    radio.focus();
    detail::access(ui).keyDown({.key = Key::right});
    detail::access(ui).keyDown({.key = Key::left});
    check(!test::requireValue(radio.draft()).has_value(), "No direction selects a disabled option");
    detail::access(ui).keyDown({.key = Key::tab});
    check(test::requireValue(next.describe()).focused, "Tab leaves an all-disabled group");
}

void radioSourceConflictCanBeResolved() {
    std::optional<OptionValue> model = OptionValue{"a"};
    std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto group = ui.addRadioGroup({.id = "radio"}, {{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C"}}).value.value();
    auto apply = ui.addButton({.id = "apply"}).value.value();
    group.connectSource({[&] { return model; }, [&](std::function<void()> cb) { changed = std::move(cb); return [&] { changed = {}; }; }});
    ui.connectConfirmation(apply, {group}, [](const auto&) { return ConfirmationResult{}; });
    group.select({"b"}); model = OptionValue{"c"}; changed();
    check(test::requireValue(group.draft()) == OptionValue{"b"} && test::requireValue(group.describe()).sourceConflict, "A new source does not overwrite the draft and is reported");
    check(bool(group.useLatest()) && test::requireValue(group.draft()) == OptionValue{"c"} && !test::requireValue(group.describe()).sourceConflict,
          "The latest source can replace the draft explicitly");
}

void standaloneBooleanAndOptionConfirmation() {
    bool enabled = false;
    std::optional<OptionValue> mode = OptionValue{"a"};
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto box = ui.addCheckbox({.id = "box"}).value.value();
    auto radio = ui.addRadioGroup({.id = "radio"}, {{{"a"}, u"A"}, {{"b"}, u"B"}}).value.value();
    box.connectSource({[&] { return enabled; }, [](std::function<void()>) { return [] {}; }});
    radio.connectSource({[&] { return mode; }, [](std::function<void()>) { return [] {}; }});
    box.connectConfirmed([&](const Change<CheckboxHandle>& c) { enabled = c.value; return Result{}; });
    radio.connectConfirmed([&](const Change<RadioGroupHandle>& c) { mode = c.value; return Result{}; });
    box.toggle(); radio.select({"b"});
    check(!enabled && mode == OptionValue{"a"}, "Standalone confirmed connections keep drafts until confirmed");
    check(bool(box.confirm()) && bool(radio.confirm()) && enabled && mode == OptionValue{"b"}, "Each explicit confirm writes its typed draft");
}

void unconnectedSelectionComponentsDoNotAdvertiseWrites() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto box = ui.addCheckbox({.id = "box"}).value.value();
    auto radio = ui.addRadioGroup({.id = "radio"}, {{{"a"}, u"A"}}).value.value();
    auto has = [](const ComponentSnapshot& s, Verb op) { return std::find(s.verbs.begin(), s.verbs.end(), op) != s.verbs.end(); };
    check(!has(test::requireValue(box.describe()), Verb::toggle) && test::requireValue(ui.semantics().get({"radio", OptionValue{"a"}})).verbs.empty(),
          "Unconnected components do not advertise unavailable modifications");
    box.connectSource({[] { return false; }, [](std::function<void()>) { return [] {}; }});
    radio.connectSource({[] { return std::optional<OptionValue>{}; }, [](std::function<void()>) { return [] {}; }});
    box.connectImmediate([](const Change<CheckboxHandle>&) { return Result{}; });
    radio.connectImmediate([](const Change<RadioGroupHandle>&) { return Result{}; });
    check(has(test::requireValue(box.describe()), Verb::toggle) &&
          test::requireValue(ui.semantics().get({"radio", OptionValue{"a"}})).verbs == std::vector<Verb>{Verb::select},
          "Connected editable components advertise their available modifications");
}

void semanticFieldWritesRequestAFrameWithoutSourceNotifications() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    bool checked = false;
    int volume = 2;
    auto box = ui.addCheckbox({.id = "box"}).value.value();
    auto slider = ui.addSlider({.id = "volume"}, {0, 10, 2}).value.value();
    const auto subscribe = [](std::function<void()>) { return [] {}; };
    box.connectSource({[&] { return checked; }, subscribe});
    box.connectImmediate([&](const Change<CheckboxHandle>& change) { checked = change.value; return Result{}; });
    slider.connectSource({[&] { return volume; }, subscribe});
    slider.connectImmediate([&](const Change<SliderHandle>& change) { volume = change.value; return Result{}; });

    bool frameRequested = false;
    detail::access(ui).onInvalidate([&] { frameRequested = true; });
    auto& tree = ui.semantics();
    check(bool(tree.perform({"box"}, Verb::toggle)) && checked && frameRequested,
          "An external checkbox action changes the model and requests a frame");
    frameRequested = false;
    check(bool(tree.perform({"volume"}, Verb::setValue, 6)) && volume == 6 && frameRequested,
          "An external slider action changes the model and requests a frame");
}

void sliderConnectedDraftIsConfirmedAsANumber() {
    int model = 40;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto slider = ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 5}).value.value();
    auto apply = ui.addButton({.id = "apply.slider"}).value.value();
    slider.connectSource({[&] { return model; }, [](std::function<void()>) { return [] {}; }});
    ui.connectConfirmation(apply, {slider}, [&](const std::vector<ConfirmFieldChange>& changes) {
        model = std::get<Change<SliderHandle>>(changes[0]).value;
        return ConfirmationResult{};
    });
    check(bool(slider.setValue(55)) && test::requireValue(slider.draft()) == 55 && model == 40 && test::requireValue(slider.describe()).value == u"55",
          "The numeric edit and semantic value are drafts until apply");
    check(bool(apply.invoke()) && model == 55, "Apply submits the numeric draft through the application callback");
}

void sliderNonDivisibleRangeAndKeyboard() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto slider = ui.addSlider({.id = "level"}, {-3, 8, 4}).value.value();
    slider.connectSource({[] { return -3; }, [](std::function<void()>) { return [] {}; }});
    slider.connectConfirmed([](const Change<SliderHandle>&) { return Result{}; });
    check(slider.setValue(-4).status == Status::invalidValue && test::requireValue(slider.draft()) == -3 &&
          slider.setValue(9).status == Status::invalidValue && test::requireValue(slider.draft()) == -3,
          "Programmatic values outside the range are rejected without changing the draft");
    slider.setValue(3);
    check(test::requireValue(slider.draft()) == 5, "A midpoint snaps to the higher step");
    slider.setValue(7);
    check(test::requireValue(slider.draft()) == 8, "The shorter final interval snaps to the maximum");
    slider.focus();
    detail::access(ui).keyDown({.key = Key::left});
    check(test::requireValue(slider.draft()) == 5, "Left from the maximum reaches the last regular step");
    detail::access(ui).keyDown({.key = Key::right});
    detail::access(ui).keyDown({.key = Key::right});
    check(test::requireValue(slider.draft()) == 8, "Right reaches and stops at the maximum");
    detail::access(ui).keyDown({.key = Key::home});
    check(test::requireValue(slider.draft()) == -3, "Home reaches the minimum");
    detail::access(ui).keyDown({.key = Key::end});
    check(test::requireValue(slider.draft()) == 8, "End reaches the non-divisible maximum");
    slider.enable(false);
    check(slider.setValue(1).status == Status::disabled && test::requireValue(slider.draft()) == 8, "Disabled edits are rejected");
}

void sliderRejectsInvalidRanges() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; int rejected = 0;
    for (auto range : {SliderRange{1, 1, 1}, SliderRange{2, 1, 1}, SliderRange{0, 1, 0}, SliderRange{0, 1, -1}}) {
        if (ui.addSlider({.id = "invalid"}, range).status == Status::invalidValue) ++rejected;
    }
    check(rejected == 4, "Empty or reversed ranges and non-positive steps are rejected");
    bool missingRange = false;
    missingRange = ui.addSlider({.id = "missing"}, {0, 0, 1}).status == Status::invalidValue;
    check(missingRange, "A slider without a range cannot be created through the untyped constructor");
}

void sliderSourceConnectionPreconditionsPreserveTheExistingConnection() {
    int model = 4;
    int disconnects = 0;
    std::function<void()> refresh;
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto slider = test::requireValue(ui.addSlider({.id = "level"}, {0, 10, 2}));
    auto disconnect = [&] { ++disconnects; refresh = {}; };
    Source<int> workingSource{
        [&] { return model; },
        [&](std::function<void()> callback) -> std::function<void()> {
            refresh = std::move(callback);
            return disconnect;
        },
    };
    check(bool(slider.connectSource(std::move(workingSource))), "Connect a working source");

    int writes = 0;
    int changes = 0;
    check(bool(slider.connectImmediate([&](const auto&) { ++writes; return Result{}; })), "Observe writes");
    check(bool(ui.onChange([&] { ++changes; })), "Observe UI changes");
    int reads = 0;
    int subscriptions = 0;
    auto read = [&] { ++reads; return 3; };
    auto subscribe = [&](std::function<void()>) { ++subscriptions; return [] {}; };
    bool reported = true;
    auto reject = [&](Source<int> source, int expectedReads, std::string_view detail) {
        const auto before = ui.diagnostics().size();
        check(slider.connectSource(std::move(source)).status == Status::invalidValue, "Reject a malformed slider source");
        check(reads == expectedReads && subscriptions == 0 && disconnects == 0 && writes == 0 && changes == 0 &&
              test::requireValue(slider.draft()) == 4 && !ui.stopReason(),
              "Keep the accepted value and connection without operation notifications");
        reported &= ui.diagnostics().size() == before + 1 &&
                    ui.diagnostics().back().find("SliderHandle::connectSource") != std::string::npos &&
                    ui.diagnostics().back().find(detail) != std::string::npos;
    };
    reject({{}, subscribe}, 0, "read and subscribe");
    reject({read, {}}, 0, "read and subscribe");
    reject({read, subscribe}, 1, "valid values");

    model = 6;
    check(bool(refresh), "The old source still has its subscriber");
    refresh();
    check(test::requireValue(slider.draft()) == 6, "A notification still reads the old source");
    check(reported, "Report each malformed callback shape or invalid initial value once");
}

void sliderRequestAndApplicationRejectionHaveDistinctDiagnostics() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto slider = test::requireValue(ui.addSlider({.id = "level"}, {0, 10, 1}));
    check(bool(slider.connectSource({[] { return 5; }, test::ignoreNotifications})), "Connect a slider at 5");
    int writes = 0;
    int changes = 0;
    check(bool(slider.connectImmediate([&](const Change<SliderHandle>&) {
        ++writes;
        return Result{Status::invalidValue, u"Application rejected the value"};
    })), "Connect an application write that rejects the edit");
    check(bool(ui.onChange([&] { ++changes; })), "Observe UI changes");
    const auto before = ui.diagnostics().size();
    check(slider.setValue(11).status == Status::invalidValue, "Reject a value outside the configured range");
    check(test::requireValue(slider.draft()) == 5 && writes == 0 && changes == 0, "Keep the value without writing or notifying");
    check(ui.diagnostics().size() == before + 1 &&
          ui.diagnostics().back().find("usageError SliderHandle::setValue") != std::string::npos,
          "Record one usage diagnostic for the slider request");
    const auto application = slider.setValue(6);
    check(application.status == Status::invalidValue && application.message == u"Application rejected the value" && writes == 1,
          "Preserve the application's own validation result");
    check(ui.diagnostics().size() == before + 1, "The application rejection adds no usage diagnostic");
}

void progressSourceIsReadOnlyAndDisconnects() {
    int source = -10;
    std::function<void()> changed;
    ProgressHandle saved;
    {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        saved = ui.addProgress({.id = "progress", .label = u"Progress"}).value.value();
        check(saved.connectSource({{}, {}}).status == Status::invalidValue, "Incomplete sources are rejected");
        const auto connected = saved.connectSource({[&] { return source; }, [&](std::function<void()> cb) {
            changed = std::move(cb); return [&] { changed = {}; };
        }});
        check(bool(connected), "Progress accepts a read-only numeric source");
        auto s = saved.describe();
        check(test::requireValue(s).readOnly && !test::requireValue(s).focusable && test::requireValue(s).verbs.empty() && test::requireValue(s).value == u"0%" && source == -10,
              "Progress semantics are read-only and do not alter the out-of-range source");
        source = 110; changed();
        check(test::requireValue(saved.describe()).value == u"100%" && source == 110, "A notified value updates the display without a write");
    }
    check(!changed && saved.describe().status == Status::notFound, "Destroying the tree disconnects and expires the handle");
}

void sliderSourceConflictAndInvalidUpdates() {
    int model = 40; std::function<void()> changed; int origin = -1;
    SliderHandle saved;
    {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        saved = ui.addSlider({.id = "volume"}, {0, 100, 5}).value.value();
        auto apply = ui.addButton({.id = "send"}).value.value();
        saved.connectSource({[&] { return model; }, [&](std::function<void()> cb) { changed = std::move(cb); return [&] { changed = {}; }; }});
        ui.connectConfirmation(apply, {saved}, [&](const auto& changes) {
            origin = std::get<Change<SliderHandle>>(changes[0]).origin;
            return ConfirmationResult{{Status::invalidValue, u"No"}, {{saved, u"Volume rejected"}}};
        });
        saved.setValue(55); model = 70; changed();
        check(test::requireValue(saved.draft()) == 55 && test::requireValue(saved.describe()).sourceConflict, "External updates retain a conflicting numeric draft");
        check(apply.invoke().status == Status::invalidValue && origin == 40 && test::requireValue(saved.describe()).error == u"Volume rejected" && test::requireValue(saved.draft()) == 55,
              "A rejected group retains the draft, origin, field error and focus");
        check(bool(saved.useLatest()) && test::requireValue(saved.draft()) == 70 && !test::requireValue(saved.describe()).sourceConflict, "Use latest restores the numeric source");
        model = 72; changed();
        check(test::requireValue(saved.draft()) == 70 && test::requireValue(saved.describe()).invalid, "An invalid notified source value cannot escape the range contract");
        model = 75; changed();
        check(test::requireValue(saved.draft()) == 75 && !test::requireValue(saved.describe()).invalid, "A valid source update clears its earlier source error");
    }
    check(!changed && saved.draft().status == Status::notFound, "Destroying the tree disconnects the numeric source and expires the handle");
}

void sliderGroupPreservesEditsDuringSubmission() {
    int model = 40, submittedOrigin = -1; std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto slider = ui.addSlider({.id = "volume"}, {0, 100, 5}).value.value();
    auto apply = ui.addButton({.id = "apply"}).value.value();
    slider.connectSource({[&] { return model; }, [&](std::function<void()> cb) { changed = std::move(cb); return [&] { changed = {}; }; }});
    int calls = 0;
    ui.connectConfirmation(apply, {slider}, [&](const std::vector<ConfirmFieldChange>& changes) {
        const auto change = std::get<Change<SliderHandle>>(changes[0]);
        ++calls; submittedOrigin = change.origin;
        if (calls == 1) {
            check(apply.invoke().status == Status::busy, "A running confirmation cannot be reentered");
            slider.setValue(65);
        }
        model = change.value; changed();
        return ConfirmationResult{};
    });
    slider.setValue(55); apply.invoke();
    check(model == 55 && test::requireValue(slider.draft()) == 65, "An edit during submission survives as a new draft");
    apply.invoke();
    check(model == 65 && submittedOrigin == 55, "The next submission starts from the accepted value");
}

void dropdownCandidateIsNotADraftUntilConfirmed() {
    std::optional<OptionValue> model = OptionValue{"north"};
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto region = ui.addDropdown({.id = "region"},
        {{{"north"}, u"North"}, {{"south"}, u"South"}}).value.value();
    check(bool(region.connectSource({[&] { return model; }, test::ignoreNotifications})), "Connect region source");
    check(bool(region.connectConfirmed([](const Change<DropdownHandle>&) { return Result{}; })), "Connect confirmed write");
    check(bool(region.focus()) && bool(region.open()), "Open the dropdown");
    detail::access(ui).keyDown({.key = Key::down});
    check(test::requireValue(region.draft()) == OptionValue{"north"} && test::requireValue(region.describe()).candidate == OptionValue{"south"},
          "Arrow changes the candidate only");
    detail::access(ui).keyDown({.key = Key::escape});
    check(test::requireValue(region.draft()) == OptionValue{"north"} && !test::requireValue(region.describe()).expanded, "Escape cancels the candidate");
    region.open(); detail::access(ui).keyDown({.key = Key::down}); detail::access(ui).keyDown({.key = Key::enter});
    check(test::requireValue(region.draft()) == OptionValue{"south"} && model == OptionValue{"north"}, "Enter confirms only the draft");
}

void dropdownLeavingAndReplacedOptionsAreSafe() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto dropdown = ui.addDropdown({.id = "region"},
        {{{"north"}, u"North"}, {{"south"}, u"South"}}).value.value();
    auto next = ui.addButton({.id = "next"}).value.value();
    int clicks = 0; next.bind([&] { ++clicks; return Result{}; });
    dropdown.connectSource({[] { return std::optional<OptionValue>{OptionValue{"north"}}; }, [](std::function<void()>) { return [] {}; }});
    dropdown.connectConfirmed([](const Change<DropdownHandle>&) { return Result{}; });
    auto& host = detail::access(ui);
    dropdown.open(); host.keyDown({.key = Key::down}); host.keyDown({.key = Key::tab});
    check(!test::requireValue(dropdown.describe()).expanded && test::requireValue(dropdown.draft()) == OptionValue{"north"} && test::requireValue(next.describe()).focused, "Tab cancels and advances");
    dropdown.open(); host.keyDown({.key = Key::down}); host.pointerDown("next"); host.pointerUp("next");
    check(!test::requireValue(dropdown.describe()).expanded && test::requireValue(dropdown.draft()) == OptionValue{"north"} && clicks == 1 && test::requireValue(next.describe()).focused, "Outside click cancels and preserves the clicked action");
    dropdown.open(); host.pointerDown("region", 1);
    dropdown.setItems({{{"south"}, u"South"}, {{"north"}, u"North"}});
    host.pointerUp("region", 1);
    check(test::requireValue(dropdown.draft()) == OptionValue{"north"}, "Reordered options cannot turn a press into a different selection");
    dropdown.setItems({});
    check(!test::requireValue(dropdown.draft()) && !test::requireValue(dropdown.describe()).candidate, "Empty options clear value and candidate");
    dropdown.setItems({{{"north"}, u"North"}, {{"south"}, u"South"}});
    check(!test::requireValue(dropdown.draft()) && !test::requireValue(dropdown.describe()).candidate, "Restoring options does not restore an invalidated value or candidate");
    dropdown.enable(false);
    check(dropdown.open().status == Status::disabled && dropdown.select({"north"}).status == Status::disabled, "Disabled dropdown refuses opening and selection");
    dropdown.enable(true); host.modal(true);
    check(dropdown.open().status == Status::blockedByModal && dropdown.select({"north"}).status == Status::blockedByModal, "Modal state blocks opening and selection");
}

void dropdownOptionChangesDoNotRecurseIntoNotifications() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addDropdown({.id = "region"}, {{{"north"}, u"North"}}).value.value();
    field.connectSource({[] { return std::optional<OptionValue>{OptionValue{"north"}}; }, [](std::function<void()>) { return [] {}; }});
    field.connectConfirmed([](const Change<DropdownHandle>&) { return Result{}; });
    int calls = 0; Status nested = Status::ok;
    ui.onChange([&] { if (++calls == 1) nested = field.setItems({}).status; });
    const auto result = field.setItems({{{"north"}, u"North"}, {{"south"}, u"South"}});
    const auto snapshot = field.describe();
    check(result && calls == 1 && nested == Status::busy && snapshot && test::requireValue(snapshot).items.size() == 2 &&
          test::requireValue(snapshot).items[0].value == OptionValue{"north"} && test::requireValue(snapshot).items[1].value == OptionValue{"south"},
          "An option update during a notification is refused without recursion or mutation");
}

void dropdownProgrammaticEditsRequestAFrame() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addDropdown({.id = "region"}, {{{"north"}, u"North"}, {{"south"}, u"South"}}).value.value();
    field.connectSource({[] { return std::optional<OptionValue>{OptionValue{"north"}}; }, [](std::function<void()>) { return [] {}; }});
    field.connectConfirmed([](const Change<DropdownHandle>&) { return Result{}; });
    int frames = 0; detail::access(ui).onInvalidate([&] { ++frames; });
    field.select({"south"});
    check(frames > 0, "A public selection requests repaint");
    frames = 0; field.useLatest();
    check(frames > 0, "Restoring the source requests repaint");
}

void listMembersObeyPageScope() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    std::optional<OptionValue> selected;
    auto list = ui.addList({.id = "list-scope"}, {{{"T006"}, u"Shared"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; });
    auto tabs = ui.addTabs({.id = "scope-tabs"}, {
        {{"v01"}, u"One", true, {}}, {{"v02"}, u"Two", true, {list}}}).value.value();
    check(list.select({"T006"}).status == Status::hidden && !selected, "A hidden list refuses selection");
    tabs.activate({"v02"});
    check(bool(list.select({"T006"})) && selected == OptionValue{"T006"}, "The visible list accepts selection");
    tabs.activate({"v01"});
    check(list.focus().status == Status::hidden && selected == OptionValue{"T006"}, "Leaving the list retains its selection and blocks focus");
}

void tabsRequireExplicitActivationAndGuardHiddenPages() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto first = ui.addButton({.id = "first"}).value.value();
    auto second = ui.addButton({.id = "second"}).value.value();
    int clicks = 0;
    second.bind([&] { ++clicks; return Result{}; });
    auto tabs = ui.addTabs({.id = "tabs"}, {
        {{"one"}, u"One", true, {first}}, {{"blocked"}, u"Blocked", false, {}},
        {{"two"}, u"Two", true, {second}}}).value.value();
    auto& host = detail::access(ui);
    check(second.invoke().status == Status::hidden, "Hidden page refuses public activation");
    check(tabs.activate({"blocked"}).status == Status::disabled, "Disabled tab refuses activation");
    tabs.focus(); host.keyDown({.key = Key::right});
    check(test::requireValue(tabs.active()) == OptionValue{"one"} && test::requireValue(tabs.describe()).candidate == OptionValue{"two"}, "Arrow skips disabled tab without activating");
    host.keyDown({.key = Key::enter});
    check(test::requireValue(tabs.active()) == OptionValue{"two"} && bool(second.invoke()) && clicks == 1, "Enter activates the focused page");
    check(first.invoke().status == Status::hidden, "Previous page is hidden");
}

void tabChangeNotificationsDoNotRecurse() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto tabs = ui.addTabs({.id = "tabs"}, {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}}).value.value();
    int calls = 0; Status nested = Status::ok;
    tabs.onPageChange([&](OptionValue, OptionValue) { if (++calls == 1) nested = tabs.activate({"one"}).status; });
    check(bool(tabs.activate({"two"})) && nested == Status::busy && calls == 1 && test::requireValue(tabs.active()) == OptionValue{"two"},
          "A nested page switch is rejected while the change is being delivered");
}

// The counters below live outside the page change callback, so the sentinel destructor can record whether the
// last copy carrying it died while the callback was running without reading the callback's captures.
bool pageChangeCallbackRunning = false;
int pageChangeSentinelsAlive = 0;
bool pageChangeSentinelDiedWhileRunning = false;
Status pageChangeReplacementStatus = Status::failed;
struct PageChangeSentinel {
    PageChangeSentinel() { ++pageChangeSentinelsAlive; }
    PageChangeSentinel(const PageChangeSentinel&) { ++pageChangeSentinelsAlive; }
    PageChangeSentinel(PageChangeSentinel&&) { ++pageChangeSentinelsAlive; }
    PageChangeSentinel& operator=(const PageChangeSentinel&) = default;
    PageChangeSentinel& operator=(PageChangeSentinel&&) = default;
    ~PageChangeSentinel() {
        if (--pageChangeSentinelsAlive == 0 && pageChangeCallbackRunning) pageChangeSentinelDiedWhileRunning = true;
    }
};
void resetPageChangeSentinel() {
    pageChangeCallbackRunning = false;
    pageChangeSentinelsAlive = 0;
    pageChangeSentinelDiedWhileRunning = false;
    pageChangeReplacementStatus = Status::failed;
}

void pageChangeCallbackReplacingItself() {
    {
        resetPageChangeSentinel();
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto tabs = ui.addTabs({.id = "self-replace-tabs"}, {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}, {{"three"}, u"Three", true, {}}}).value.value();
        int oldCalls = 0, newCalls = 0;
        check(bool(tabs.onPageChange([sentinel = PageChangeSentinel{}, &tabs, &oldCalls, &newCalls](OptionValue, OptionValue) mutable {
            (void)sentinel;
            ++oldCalls;
            pageChangeCallbackRunning = true;
            // The last statement that reads a capture: replacing the callback may destroy this closure.
            pageChangeReplacementStatus = tabs.onPageChange([&newCalls](OptionValue, OptionValue) { ++newCalls; }).status;
            pageChangeCallbackRunning = false;
        })), "Install the tabs callback that replaces itself");
        check(bool(tabs.activate({"two"})), "Activate the second tab");
        check(pageChangeReplacementStatus == Status::ok && oldCalls == 1 && newCalls == 0 && !pageChangeSentinelDiedWhileRunning,
              "Tabs: replacing the callback during its own notification keeps it alive until the notification ends");
        check(bool(tabs.activate({"three"})) && oldCalls == 1 && newCalls == 1,
              "Tabs: the replacement serves the next page change");
    }
    {
        resetPageChangeSentinel();
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto navigation = ui.addNavigationList({.id = "self-replace-navigation"},
            {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}, {{"three"}, u"Three", true, {}}}, {"one"}).value.value();
        int oldCalls = 0, newCalls = 0;
        check(bool(navigation.onPageChange([sentinel = PageChangeSentinel{}, &navigation, &oldCalls, &newCalls](OptionValue, OptionValue) mutable {
            (void)sentinel;
            ++oldCalls;
            pageChangeCallbackRunning = true;
            pageChangeReplacementStatus = navigation.onPageChange([&newCalls](OptionValue, OptionValue) { ++newCalls; }).status;
            pageChangeCallbackRunning = false;
        })), "Install the navigation callback that replaces itself");
        check(bool(navigation.select({"two"})), "Select the second navigation page");
        check(pageChangeReplacementStatus == Status::ok && oldCalls == 1 && newCalls == 0 && !pageChangeSentinelDiedWhileRunning,
              "Navigation list: replacing the callback during its own notification keeps it alive until the notification ends");
        check(bool(navigation.select({"three"})) && oldCalls == 1 && newCalls == 1,
              "Navigation list: the replacement serves the next page change");
    }
}

void pageChangeCallbackClearingItself() {
    {
        resetPageChangeSentinel();
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto tabs = ui.addTabs({.id = "self-clear-tabs"}, {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}, {{"three"}, u"Three", true, {}}}).value.value();
        int oldCalls = 0;
        check(bool(tabs.onPageChange([sentinel = PageChangeSentinel{}, &tabs, &oldCalls](OptionValue, OptionValue) mutable {
            (void)sentinel;
            ++oldCalls;
            pageChangeCallbackRunning = true;
            pageChangeReplacementStatus = tabs.onPageChange(std::function<void(OptionValue, OptionValue)>{}).status;
            pageChangeCallbackRunning = false;
        })), "Install the tabs callback that clears itself");
        check(bool(tabs.activate({"two"})), "Activate the second tab");
        check(pageChangeReplacementStatus == Status::ok && oldCalls == 1 && !pageChangeSentinelDiedWhileRunning,
              "Tabs: clearing the callback during its own notification keeps it alive until the notification ends");
        check(bool(tabs.activate({"three"})) && oldCalls == 1,
              "Tabs: no callback serves the next page change after clearing");
    }
    {
        resetPageChangeSentinel();
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto navigation = ui.addNavigationList({.id = "self-clear-navigation"},
            {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}, {{"three"}, u"Three", true, {}}}, {"one"}).value.value();
        int oldCalls = 0;
        check(bool(navigation.onPageChange([sentinel = PageChangeSentinel{}, &navigation, &oldCalls](OptionValue, OptionValue) mutable {
            (void)sentinel;
            ++oldCalls;
            pageChangeCallbackRunning = true;
            pageChangeReplacementStatus = navigation.onPageChange(std::function<void(OptionValue, OptionValue)>{}).status;
            pageChangeCallbackRunning = false;
        })), "Install the navigation callback that clears itself");
        check(bool(navigation.select({"two"})), "Select the second navigation page");
        check(pageChangeReplacementStatus == Status::ok && oldCalls == 1 && !pageChangeSentinelDiedWhileRunning,
              "Navigation list: clearing the callback during its own notification keeps it alive until the notification ends");
        check(bool(navigation.select({"three"})) && oldCalls == 1,
              "Navigation list: no callback serves the next page change after clearing");
    }
}

// ---- A stored callback that replaces or clears itself while it runs.
// old() is the callback to install first. It runs `replace` and then looks at what it captured: the weak pointer is the
// running call's own, so a build without AddressSanitizer reports a destroyed callback too. The captures are too large to be
// kept inside a std::function, so AddressSanitizer sees the read of a destroyed one.
struct SelfReplacement {
    std::function<void()> replace;
    bool survived = false;
    int oldCalls = 0, newCalls = 0;
    auto old() {
        return [this, token = std::make_shared<int>(0), held = std::array<char, 256>{'k'}] {
            SelfReplacement& self = *this;
            const std::weak_ptr<int> capture = token;
            ++self.oldCalls;
            self.replace();
            self.survived = !capture.expired();
            if (held.front() != 'k') self.survived = false;
        };
    }
};
void buttonActionReplacingItself() {
    SelfReplacement seen;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    const auto button = test::requireValue(ui.addButton({.id = "button", .label = u"Button"}));
    seen.replace = [&] {
        check(bool(button.bind([&seen] { ++seen.newCalls; return Result{Status::ok, u"new"}; })), "Bind again inside the action");
    };
    check(bool(button.bind([run = seen.old()] { run(); return Result{Status::ok, u"old"}; })), "Bind the action that replaces itself");
    check(button.invoke().message == u"old", "The action in progress gives the answer");
    check(seen.survived, "The running action outlives its replacement");
    check(seen.oldCalls == 1 && seen.newCalls == 0, "The replacement does not run in the invocation that installed it");
    check(button.invoke().message == u"new" && seen.oldCalls == 1 && seen.newCalls == 1, "The next invocation runs the replacement only");
}

// setItems notifies the application each time.
void changeCallbackReplacingItself() {
    SelfReplacement seen;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    const auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown", .label = u"Dropdown"}, {{{"a"}, u"A"}}));
    const auto change = [&] { check(bool(dropdown.setItems({{{"b"}, u"B"}})), "Change the items"); };
    seen.replace = [&] { check(bool(ui.onChange([&seen] { ++seen.newCalls; })), "Register again inside the callback"); };
    check(bool(ui.onChange(seen.old())), "Register the callback that replaces itself");
    change();
    check(seen.survived, "The running change callback outlives its replacement");
    check(seen.oldCalls == 1 && seen.newCalls == 0, "The replacement does not hear the change that installed it");
    change();
    check(seen.oldCalls == 1 && seen.newCalls == 1, "The next change reaches the replacement only");
}
void changeCallbackClearingItself() {
    SelfReplacement seen;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    const auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown", .label = u"Dropdown"}, {{{"a"}, u"A"}}));
    const auto change = [&] { check(bool(dropdown.setItems({{{"b"}, u"B"}})), "Change the items"); };
    seen.replace = [&] { check(bool(ui.onChange({})), "Clear inside the callback"); };
    check(bool(ui.onChange(seen.old())), "Register the callback that clears itself");
    change();
    check(seen.survived, "The running change callback outlives being cleared");
    change();
    check(seen.oldCalls == 1, "No callback hears the next change");
}
// The action and the change callback run as installed, not as copies.
void actionAndChangeCallbackKeepTheirState() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    const auto button = test::requireValue(ui.addButton({.id = "button", .label = u"Button"}));
    const auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown", .label = u"Dropdown"}, {{{"a"}, u"A"}}));
    std::vector<int> actions, changes;
    check(bool(button.bind([&actions, count = 0]() mutable { actions.push_back(++count); return Result{}; })), "Bind a counting action");
    check(bool(ui.onChange([&changes, count = 0]() mutable { changes.push_back(++count); })), "Register a counting callback");
    for (int i = 0; i < 2; ++i) {
        check(bool(button.invoke()), "Invoke");
        check(bool(dropdown.setItems({{{"b"}, u"B"}})), "Change the items");
    }
    check(actions == std::vector<int>{1, 2}, "Each action finds the count the one before it left");
    check(changes == std::vector<int>{1, 2}, "Each change callback finds the count the one before it left");
}

void tabsRespectModalAndDisabledPointerTargets() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto page = ui.addButton({.id = "page"}).value.value();
    auto tabs = ui.addTabs({.id = "tabs"}, {
        {{"one"}, u"One", true, {page}}, {{"disabled"}, u"Disabled", false, {}}, {{"two"}, u"Two", true, {}}}).value.value();
    auto& host = detail::access(ui);
    host.pointerDown("tabs", 1);
    check(host.pointerUp("tabs", 1).status == Status::disabled && test::requireValue(tabs.active()) == OptionValue{"one"}, "Disabled pointer target cannot activate");
    tabs.focus(); host.keyDown({.key = Key::right}); host.keyDown({.key = Key::space});
    check(test::requireValue(tabs.active()) == OptionValue{"one"}, "Space waits for release");
    host.keyUp(Key::space);
    check(test::requireValue(tabs.active()) == OptionValue{"two"}, "Space release activates candidate");
    host.modal(true);
    check(tabs.activate({"one"}).status == Status::blockedByModal && page.invoke().status != Status::ok,
          "Modal blocks background navigation and operations");
    host.modal(false);
    check(tabs.enablePage({"two"}, false).status == Status::invalidValue, "The active page cannot be disabled");
}

void crossPageConfirmationRevealsFirstErrorAndMarksOtherPages() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto first = ui.addTextField({.id = "first-field"}).value.value();
    auto second = ui.addTextField({.id = "second-field"}).value.value();
    auto submit = ui.addButton({.id = "submit"}).value.value();
    auto source = Source<std::u16string>{[] { return std::u16string(u"value"); }, [](std::function<void()>) { return [] {}; }};
    first.connectSource(source); second.connectSource(source);
    auto tabs = ui.addTabs({.id = "pages"}, {
        {{"one"}, u"One", true, {first, submit}}, {{"two"}, u"Two", true, {second}}}).value.value();
    ui.connectConfirmation(submit, {second, first}, [=](const auto&) {
        return ConfirmationResult{{Status::invalidValue, u"Invalid"}, {{first, u"First error"}, {second, u"Second error"}}};
    });
    check(submit.invoke().status == Status::invalidValue, "Application rejects the batch");
    check(test::requireValue(tabs.active()) == OptionValue{"two"} && test::requireValue(second.describe()).focused, "First invalid field's page opens and receives focus");
    check(test::requireValue(tabs.describe()).items[0].invalid && test::requireValue(first.describe()).invalid && test::requireValue(second.describe()).invalid,
          "Errors on the other page remain discoverable from its tab");
}

// A, B and C in group order, each on a page of its own; the button is on none of them. The submission removes the
// fields in `removed` and refuses the batch, naming C, B and A in that order.
struct RejectedPages {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    std::vector<TextFieldHandle> fields;
    std::vector<std::size_t> removed;
    std::vector<OptionValue> opened;
    TabsHandle tabs;
    ButtonHandle apply = test::requireValue(ui.addButton({.id = "apply"}));
    int notifications = 0;

    RejectedPages() {
        std::vector<TabPage> pages{{{"home"}, u"Home", true, {}}};
        for (const char* id : {"a", "b", "c"}) {
            fields.push_back(test::requireValue(ui.addTextField({.id = id})));
            check(bool(fields.back().connectSource({[] { return std::u16string(u"old"); }, test::ignoreNotifications})),
                  "Connect a source");
            pages.push_back({{id}, u"Page", true, {fields.back()}});
        }
        check(bool(ui.connectConfirmation(apply, {fields[0], fields[1], fields[2]}, [this](const auto&) {
            for (const auto index : removed) check(bool(fields[index].remove()), "Remove a field during the submission");
            return ConfirmationResult{{Status::invalidValue, u"Rejected"},
                                      {{fields[2], u"C error"}, {fields[1], u"B error"}, {fields[0], u"A error"}}};
        })), "Connect the group");
        // A field on a closed page takes no edit, so the drafts come before the pages.
        for (const auto& field : fields) check(bool(field.setValue(u"draft")), "Every field takes a draft");
        tabs = test::requireValue(ui.addTabs({.id = "tabs"}, pages));
        check(bool(tabs.onPageChange([this](OptionValue, OptionValue next) { opened.push_back(next); })) &&
                  bool(ui.onChange([this] { ++notifications; })) && bool(apply.focus()),
              "Observe the pages and the notifications, with the focus on the button");
    }
    void submit() {
        const auto refused = apply.invoke();
        check(refused.status == Status::invalidValue && refused.message == u"Rejected", "The button answers with the refusal");
        check(notifications == 1, "The refusal notifies once");
    }
    ComponentSnapshot shown(std::size_t index) const { return test::requireValue(fields[index].describe()); }
};

void rejectionFocusesTheNextFieldWhenTheFirstWasRemoved() {
    RejectedPages page;
    page.removed = {0};
    page.submit();
    check(page.fields[0].describe().status == Status::notFound, "The first field is gone");
    check(page.shown(1).focused && page.opened == std::vector<OptionValue>{{"b"}},
          "The next field in group order takes the focus, and only its page opens");
    check(page.shown(1).error == u"B error" && page.shown(2).error == u"C error", "The remaining fields show their own messages");
    check(page.shown(1).value == u"draft" && page.shown(2).value == u"draft", "The remaining fields keep their drafts");

    RejectedPages two;
    two.removed = {1, 0};
    two.submit();
    check(two.shown(2).focused && two.opened == std::vector<OptionValue>{{"c"}}, "Every removed field is passed over");

    RejectedPages live;
    live.submit();
    check(live.shown(0).focused && live.opened == std::vector<OptionValue>{{"a"}} && live.shown(0).error == u"A error",
          "With every field present, the first one in group order takes the focus");
}

void rejectionOfOnlyRemovedFieldsMovesNothing() {
    RejectedPages page;
    page.removed = {0, 1, 2};
    page.submit();
    check(page.opened.empty() && test::requireValue(page.tabs.active()) == OptionValue{"home"} &&
              test::requireValue(page.apply.describe()).focused,
          "No page opens and the focus stays");
    const auto replacement = test::requireValue(page.ui.addTextField({.id = "a"}));
    const auto shown = test::requireValue(replacement.describe());
    check(shown.error.empty() && !shown.focused, "A new field with the same identifier takes neither the error nor the focus");
}

void listSelectionUsesStableIdentity() {
    std::optional<OptionValue> selected;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"},
        {{{"T005"}, u"Shared"}, {{"T006"}, u"Shared"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; });
    check(bool(list.select({"T006"})) && selected == OptionValue{"T006"}, "Select the second item with a shared name");
    list.setItems({{{"T006"}, u"Shared"}, {{"T005"}, u"Shared"}});
    check(test::requireValue(list.describe()).items[0].selected && selected == OptionValue{"T006"}, "Reordering preserves the selected identity");
}

void listFocusAndKeyboardUseEnabledItems() {
    std::optional<OptionValue> selected;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"},
        {{{"T007"}, u"Seven"}, {{"T008"}, u"Eight", false}, {{"T009"}, u"Nine"}}).value.value();
    auto next = ui.addButton({.id = "next"}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; });
    list.focus();
    check(test::requireValue(list.describe()).candidate == OptionValue{"T007"} && !selected, "Entry focuses the first enabled item without selecting");
    detail::access(ui).keyDown({.key = Key::down, .shift = true, .ctrl = true});
    check(selected == OptionValue{"T009"} && test::requireValue(list.describe()).candidate == selected, "Down skips disabled rows and modifiers do not add selections");
    check(list.select({"T008"}).status == Status::disabled && selected == OptionValue{"T009"}, "Disabled rows reject public selection");
    detail::access(ui).keyDown({.key = Key::tab});
    check(test::requireValue(next.describe()).focused, "Tab exits the list");
}

void listRecoversCursorWhenDataChanges() {
    std::optional<OptionValue> selected;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"},
        {{{"T008"}, u"Eight"}, {{"T009"}, u"Nine"}, {{"T010"}, u"Ten"}, {{"T018"}, u"Eighteen"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; });
    list.focus(); list.select({"T009"});
    list.setItems({{{"T010"}, u"Ten"}, {{"T018"}, u"Eighteen"}});
    check(!selected && test::requireValue(list.describe()).candidate == OptionValue{"T010"}, "Filtering clears selection and chooses the surviving next neighbor from the old order");
}
void listWriteCannotReenterItself() {
    std::optional<OptionValue> selected; Status nested = Status::ok;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"}, {{{"a"}, u"A"}, {{"b"}, u"B"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) {
        if (!selected) { selected = change.value; nested = list.select({"b"}).status; }
        return Result{};
    });
    check(bool(list.select({"a"})) && nested == Status::busy && selected == OptionValue{"a"}, "Reentrant selection is rejected without changing the accepted identity");
}

// #99: a list's write hands a change record; its origin is the selection the source held just before the write. The one
// predicate every seam asserts: `count` writes so far, the last handing this list, the new item and that origin.
bool lastListChangeIs(const std::vector<Change<ListHandle>>& changes, std::size_t count, const ListHandle& list,
                         const std::optional<OptionValue>& value, const std::optional<OptionValue>& origin) {
    return count > 0 && changes.size() == count && changes.back().field == list && changes.back().value == value &&
           changes.back().origin == origin;
}
void listUserSelectionHandsAChangeRecord() {
    std::optional<OptionValue> selected{OptionValue{"a"}}; std::vector<Change<ListHandle>> changes;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"}, {{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) { changes.push_back(change); selected = change.value; return Result{}; });
    list.focus(); detail::access(ui).keyDown({.key = Key::down});
    check(lastListChangeIs(changes, 1, list, OptionValue{"b"}, OptionValue{"a"}),
          "A keyboard selection hands the list, the new item and the item selected before");
    auto& host = detail::access(ui);
    host.pointerDown("list", 2); host.pointerUp("list", 2);
    check(lastListChangeIs(changes, 2, list, OptionValue{"c"}, OptionValue{"b"}),
          "A pointer selection's origin is the selection the source held just before");
    selected.reset();
    check(bool(list.select({"a"})) && lastListChangeIs(changes, 3, list, OptionValue{"a"}, std::nullopt),
          "Selecting with nothing selected hands an empty origin");
}
void listItemsThatDropTheSelectionHandAnEmptyChange() {
    std::optional<OptionValue> selected{OptionValue{"b"}}; std::vector<Change<ListHandle>> changes;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"}, {{{"a"}, u"A"}, {{"b"}, u"B"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) { changes.push_back(change); selected = change.value; return Result{}; });
    check(bool(list.setItems({{{"a"}, u"A"}, {{"b"}, u"B"}, {{"d"}, u"D"}})) && changes.empty(), "Items that keep the selection write nothing");
    check(bool(list.setItems({{{"a"}, u"A"}})) && lastListChangeIs(changes, 1, list, std::nullopt, OptionValue{"b"}) && !selected,
          "Items without the selected one hand no selection, with the item that disappeared as origin");
}
// #99 Q1, kept as it was: a selected item that stays listed but disabled counts as dropped, so the write hands no
// selection with that still-listed item as origin.
void listItemsThatDisableTheSelectionHandAnEmptyChange() {
    std::optional<OptionValue> selected{OptionValue{"b"}}; std::vector<Change<ListHandle>> changes;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"}, {{{"a"}, u"A"}, {{"b"}, u"B"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) { changes.push_back(change); selected = change.value; return Result{}; });
    check(bool(list.setItems({{{"a"}, u"A"}, {{"b"}, u"B", false}})) &&
          lastListChangeIs(changes, 1, list, std::nullopt, OptionValue{"b"}) && !selected,
          "Disabling the selected item hands no selection, with that item as origin");
    auto s = list.describe();
    check(test::requireValue(s).items.size() == 2 && test::requireValue(s).items[1].value == OptionValue{"b"} && !test::requireValue(s).items[1].enabled && !test::requireValue(s).items[1].selected,
          "The disabled item stays listed, unselected");
}
// #99 keeps these list behaviors as they were.
void listSelectingTheSelectedItemWritesNothing() {
    std::optional<OptionValue> selected{OptionValue{"a"}}; int writes = 0;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"}, {{{"a"}, u"A"}, {{"b"}, u"B"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>& change) { ++writes; selected = change.value; return Result{}; });
    check(bool(list.select({"a"})) && writes == 0 && selected == OptionValue{"a"}, "Selecting the selected item writes nothing");
    list.focus(); detail::access(ui).keyDown({.key = Key::space});
    check(writes == 0, "Space on the selected row writes nothing either");
}
void listRejectedWriteKeepsTheSelection() {
    std::optional<OptionValue> selected{OptionValue{"a"}}; int writes = 0;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"}, {{{"a"}, u"A"}, {{"b"}, u"B"}}).value.value();
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    list.connectImmediate([&](const Change<ListHandle>&) { ++writes; return Result{Status::invalidValue, u"Not now"}; });
    auto result = list.select({"b"});
    check(writes == 1 && result.status == Status::invalidValue && result.message == u"Not now",
          "A rejected write returns the application's result as is");
    auto s = list.describe();
    check(selected == OptionValue{"a"} && test::requireValue(s).items[0].selected && !test::requireValue(s).items[1].selected, "A rejected write leaves the selection unchanged");
}
void listWriteRequiresASourceFirst() {
    std::optional<OptionValue> selected; int writes = 0;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto list = ui.addList({.id = "list"}, {{{"a"}, u"A"}}).value.value();
    check(list.connectImmediate([&](const Change<ListHandle>&) { ++writes; return Result{}; }).status == Status::invalidValue,
          "A list without a read source refuses a write connection");
    list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
    check(list.select({"a"}).status == Status::invalidValue && writes == 0, "The refused write was not kept");
}
// #99: a label also takes a full read source; a notification asks for a repaint and the text is read again when drawn.
void labelSourceNotificationRepaintsTheNewText() {
    std::u16string clock = u"10:00"; std::function<void()> changed;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto label = ui.addLabel({.id = "clock"}).value.value();
    int frames = 0; detail::access(ui).onInvalidate([&] { ++frames; });
    const auto connected = label.connectSource({[&] { return clock; }, [&](std::function<void()> callback) {
        changed = std::move(callback); return [&] { changed = {}; };
    }});
    check(bool(connected) && test::requireValue(label.describe()).value == u"10:00", "A label reads its text from the source");
    clock = u"10:01"; frames = 0; changed();
    check(frames == 1 && test::requireValue(label.describe()).value == u"10:01", "A notification asks for a repaint that shows the new text");
}
void labelSourceIsReplacedAndRejectsIncompleteSources() {
    std::function<void()> first, second;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto label = ui.addLabel({.id = "status"}).value.value();
    auto subscribeTo = [](std::function<void()>& slot) {
        return [&slot](std::function<void()> callback) { slot = std::move(callback); return [&slot] { slot = {}; }; };
    };
    label.connectSource({[] { return std::u16string(u"one"); }, subscribeTo(first)});
    check(bool(label.connectSource({[] { return std::u16string(u"two"); }, subscribeTo(second)})) && !first && second &&
          test::requireValue(label.describe()).value == u"two", "Connecting again replaces the source and cancels the old subscription");
    check(bool(label.connectSource([] { return std::u16string(u"three"); })) && !second && test::requireValue(label.describe()).value == u"three",
          "The short form also cancels the subscription it replaces");
    label.connectSource({[] { return std::u16string(u"four"); }, subscribeTo(first)});
    std::function<std::u16string()> read = [] { return std::u16string(u"five"); };
    check(label.connectSource({{}, {}}).status == Status::invalidValue && label.connectSource({read, {}}).status == Status::invalidValue &&
          label.connectSource({{}, subscribeTo(second)}).status == Status::invalidValue,
          "A source without read or subscribe is refused");
    check(first && !second && test::requireValue(label.describe()).value == u"four", "A refused source keeps the current connection");
}
void labelSourceNotificationsEndWithTheUi() {
    std::function<void()> changed, kept; int frames = 0;
    LabelHandle label;
    {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        label = ui.addLabel({.id = "progress-text"}).value.value();
        detail::access(ui).onInvalidate([&] { ++frames; });
        label.connectSource({[] { return std::u16string(u"busy"); }, [&](std::function<void()> callback) {
            changed = callback; kept = std::move(callback); return [&] { changed = {}; };
        }});
    }
    check(!changed, "Ending the Ui cancels the label's subscription");
    frames = 0; kept();
    check(frames == 0 && label.describe().status == Status::notFound, "A notification after the Ui is gone is ignored");
}
// #99 keeps the label's short form (a read function only) as it was.
void labelReadFunctionIsReadOnDemandAndReplaced() {
    std::u16string first = u"first", second = u"second";
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto label = ui.addLabel({.id = "label"}).value.value();
    check(bool(label.connectSource([&] { return first; })) && test::requireValue(label.describe()).value == u"first", "A label reads its text from the function");
    first = u"changed";
    check(test::requireValue(label.describe()).value == u"changed", "The function is read again on every read");
    check(bool(label.connectSource([&] { return second; })) && test::requireValue(label.describe()).value == u"second", "Connecting again replaces the function");
    check(label.connectSource(std::function<std::u16string()>{}).status == Status::invalidValue, "An empty function is refused");
}

// After the renderer failed, an application can still show an error on a text field and read it; every other basic and
// data connection operation is refused.
void textFieldOperationsAfterARendererFailure() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = test::requireValue(ui.addTextField({.id = "field"}));
    check(bool(field.connectSource({[] { return std::u16string(u"Old"); }, [](auto) { return [] {}; }})), "Connect first");
    detail::access(ui).rendererFailed(true);
    check(bool(field.setError(u"Wrong")) && test::requireValue(field.describe()).error == u"Wrong", "The error is shown");
    const Result refused[] = {
        field.remove(), field.focus(), field.enable(false), field.readOnly(true), field.onBlur([] {}),
        field.setValue(u"New"), field.resetToSource(), field.useLatest(), field.confirm(),
        field.paste(u"New"), field.undo(), field.redo(), field.select(0, 1), field.copy(), field.cut(),
        field.connectSource({[] { return std::u16string(); }, [](auto) { return [] {}; }}),
        field.connectImmediate([](const auto&) { return Result{}; }),
    };
    for (const auto& result : refused) check(result.status == Status::rendererFailed, "A change is refused");
    const auto after = test::requireValue(field.describe());
    check(after.value == u"Old" && after.enabled && !after.readOnly, "Refused changes leave the field alone");
}

void pointerDispatchRechecksARemovedFocusTarget() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto button = ui.addButton({.id = "button"}).value.value();
    auto& host = detail::access(ui);
    host.onFocus([&](const auto&, const auto& to) { if (to == "button") button.remove(); });
    check(host.pointerDown("button").status == Status::notFound, "A target removed by focus notification is rejected before pointer dispatch");
    check(button.describe().status == Status::notFound, "The accepted removal commits after pointer handling");
}

void removingConfirmationButtonReleasesItsFields() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "field"}).value.value();
    field.connectSource({[] { return std::u16string(u"value"); }, [](std::function<void()>) { return [] {}; }});
    auto owner = ui.addButton({.id = "owner"}).value.value();
    auto capture = std::make_shared<int>(42);
    std::weak_ptr<int> released = capture;
    check(bool(ui.connectConfirmation(owner, {field}, [capture](const auto&) { return ConfirmationResult{}; })), "Connect first group");
    capture.reset();
    check(bool(owner.remove()) && released.expired(), "Removing owner releases confirmation callback");
    auto next = ui.addButton({.id = "next"}).value.value();
    check(bool(ui.connectConfirmation(next, {field}, [](const auto&) { return ConfirmationResult{}; })),
          "Removed group releases the field for another connection");
}

void confirmationMembershipControlsTextEditing() {
    auto owner = test::createUi();
    auto& ui = *owner;
    auto field = test::requireValue(ui.addTextField({.id = "field"}));
    auto button = test::requireValue(ui.addButton({.id = "apply"}));
    auto next = test::requireValue(ui.addButton({.id = "next"}));
    std::u16string source = u"original";
    std::function<void()> notify;
    const std::function<void()> cancel = [] {};
    Source<std::u16string> fieldSource;
    fieldSource.read = [&] { return source; };
    fieldSource.subscribe = [&](std::function<void()> changed) {
        notify = std::move(changed);
        return cancel;
    };
    check(bool(field.connectSource(std::move(fieldSource))), "Connect the field source");
    auto tree = ui.semantics();
    const auto editOff = [&] {
        return !has(test::requireValue(field.describe()).verbs, Verb::setValue) &&
            field.setValue(u"blocked").status == Status::invalidValue &&
            !tree.perform({"field"}, Verb::setValue, std::u16string(u"blocked"));
    };
    const auto submit = [](const auto&) { return ConfirmationResult{}; };
    const auto write = [](const auto&) { return Result{}; };
    check(editOff(), "A read connection alone offers neither edit path");
    check(bool(ui.connectConfirmation(button, {field}, submit)), "Connect the confirmation group");
    check(has(test::requireValue(field.describe()).verbs, Verb::setValue) &&
          bool(field.setValue(u"typed")) &&
          bool(tree.perform({"field"}, Verb::setValue, std::u16string(u"semantic"))),
          "Group timing enables typed and semantic edits");
    check(ui.connectConfirmation(next, {field}, submit).status == Status::invalidValue &&
          field.connectImmediate(write).status == Status::invalidValue &&
          field.connectConfirmed(write).status == Status::invalidValue,
          "A grouped field rejects all conflicting timings");
    check(bool(button.remove()) && editOff(), "Dissolution withdraws both edit paths");
    source = u"latest";
    notify();
    check(test::requireValue(field.draft()) == u"semantic" &&
          test::requireValue(field.describe()).sourceConflict, "Dissolution preserves the draft and live source");
    check(bool(ui.connectConfirmation(next, {field}, [&](const auto& changes) {
        const auto& change = std::get<Change<TextFieldHandle>>(changes.at(0));
        check(change.value == u"semantic" && change.origin == u"original", "Regrouping preserves the draft origin");
        return ConfirmationResult{};
    })) && bool(next.invoke()), "Submit the preserved draft after regrouping");
    check(bool(field.remove()), "Remove the grouped field");
    field = test::requireValue(ui.addTextField({.id = "field"}));
    check(bool(field.connectSource({[&] { return source; }, test::ignoreNotifications})) && editOff(),
          "The replacement field inherits no write timing");
    check(bool(field.connectImmediate(write)) && bool(field.setValue(u"standalone")),
          "The replacement accepts standalone timing");
}

void confirmationTextEditingParity(bool rich) {
    auto owner = test::createUi();
    auto& ui = *owner;
    auto field = test::requireValue(ui.addTextField({.id = "field", .multiline = rich, .rich = rich}));
    auto button = test::requireValue(ui.addButton({.id = "apply"}));
    if (rich) {
        Source<RichText> source;
        source.read = [] { return RichText{u"original", {}}; };
        source.subscribe = test::ignoreNotifications;
        check(field.connectRichSource(std::move(source)).status == Status::ok, "Connect rich source");
    } else {
        Source<std::u16string> source;
        source.read = [] { return std::u16string(u"original"); };
        source.subscribe = test::ignoreNotifications;
        check(field.connectSource(std::move(source)).status == Status::ok, "Connect plain source");
    }
    auto tree = ui.semantics();
    const auto verify = [&](bool grouped, std::u16string_view startingDraft) {
        const auto expectedStatus = grouped ? Status::ok : Status::invalidValue;
        check(has(test::requireValue(field.describe()).verbs, Verb::setValue) == grouped, "Typed edit verb follows membership");
        check(has(test::requireValue(tree.get({"field"})).verbs, Verb::setValue) == grouped, "Semantic edit verb follows membership");
        const auto typed = rich ? field.setRichValue(RichText{u"typed", {}}) : field.setValue(u"typed");
        check(typed.status == expectedStatus, "Typed edit admission follows membership");
        check(test::requireValue(field.draft()) == (grouped ? u"typed" : startingDraft), "Typed edit draft");
        const auto argument = rich ? Argument(RichText{u"semantic", {}}) : Argument(std::u16string(u"semantic"));
        check(tree.perform({"field"}, Verb::setValue, argument).status == expectedStatus, "Semantic edit admission follows membership");
        check(test::requireValue(field.draft()) == (grouped ? u"semantic" : startingDraft), "Semantic edit draft");
    };
    verify(false, u"original");
    check(ui.connectConfirmation(button, {field}, [](const auto&) { return ConfirmationResult{}; }).status == Status::ok,
          "Connect confirmation group");
    verify(true, u"original");
    check(button.remove().status == Status::ok, "Dissolve confirmation group");
    verify(false, u"semantic");
}

// One UI with a clean Apply and an eligible field, and everything a registration can be refused for.
struct RegistrationFixture {
    std::unique_ptr<Ui> owner = test::createUi();
    std::unique_ptr<Ui> other = test::createUi();
    TextFieldHandle good = connected(*owner, "good"), bad = connected(*owner, "bad");
    ButtonHandle apply = test::requireValue(owner->addButton({.id = "apply"}));
    ButtonHandle spare = test::requireValue(owner->addButton({.id = "spare"}));
    int submissions = 0;
    static TextFieldHandle connected(Ui& ui, std::string id) {
        auto field = test::requireValue(ui.addTextField({.id = std::move(id)}));
        check(bool(field.connectSource({[] { return std::u16string(u"source"); }, test::ignoreNotifications})),
              "Connect a fixture source");
        return field;
    }
    std::function<ConfirmationResult(const std::vector<ConfirmFieldChange>&)> submit() {
        return [this](const auto& changes) {
            ++submissions;
            check(changes.size() == 1 && std::get<Change<TextFieldHandle>>(changes.front()).field == good,
                  "The later group holds only its own member");
            return ConfirmationResult{};
        };
    }
    // A refused registration left no button action and no write timing, and a correct one still works.
    void verifyNothingBound() {
        check(apply.invoke().status == Status::notSupported, "The refused registration bound no action");
        check(good.setValue(u"unwired").status == Status::invalidValue, "The refused registration gave no write timing");
        check(bool(owner->connectConfirmation(apply, {good}, submit())), "A correct registration follows");
        check(bool(good.setValue(u"draft")) && bool(apply.invoke()) && submissions == 1, "The correct group submits");
    }
};

void confirmationRegistrationRefusesEachPrecondition() {
    constexpr const char* arguments = "Provide a live button from this UI, at least one field and a submit callback";
    constexpr const char* members = "Confirmation fields must be distinct, connected and ungrouped";
    constexpr const char* bound = "Confirmation button already has an action";
    struct Row {
        const char* what;
        const char* diagnostic;  // nullptr: the refusal is a lifetime answer without a diagnostic
        Result (*request)(RegistrationFixture&);
        Status status = Status::invalidValue;
    };
    const Row rows[] = {
        {"missing callback", arguments, [](RegistrationFixture& f) { return f.owner->connectConfirmation(f.apply, {f.good}, {}); }},
        {"empty group", arguments, [](RegistrationFixture& f) { return f.owner->connectConfirmation(f.apply, {}, f.submit()); }},
        {"duplicate field", members,
         [](RegistrationFixture& f) { return f.owner->connectConfirmation(f.apply, {f.good, f.good}, f.submit()); }},
        {"expired field", members, [](RegistrationFixture& f) {
             check(bool(f.bad.remove()), "Expire the field");
             return f.owner->connectConfirmation(f.apply, {f.good, f.bad}, f.submit());
         }},
        {"field with a standalone write", members, [](RegistrationFixture& f) {
             check(bool(f.bad.connectImmediate([](const auto&) { return Result{}; })), "Connect a standalone write");
             return f.owner->connectConfirmation(f.apply, {f.good, f.bad}, f.submit());
         }},
        {"field pending removal", members, [](RegistrationFixture& f) {
             std::optional<Result> answer;
             check(bool(f.spare.bind([&] {
                 check(bool(f.bad.remove()), "Removal is accepted inside the action");
                 answer = f.owner->connectConfirmation(f.apply, {f.good, f.bad}, f.submit());
                 return Result{};
             })) && bool(f.spare.invoke()) && answer, "Register while the removal is pending");
             return *answer;
         }},
        {"unconnected field", members, [](RegistrationFixture& f) {
             const auto unconnected = test::requireValue(f.owner->addTextField({.id = "unconnected"}));
             return f.owner->connectConfirmation(f.apply, {f.good, unconnected}, f.submit());
         }},
        {"field of another UI", members, [](RegistrationFixture& f) {
             const auto foreign = RegistrationFixture::connected(*f.other, "bad");
             return f.owner->connectConfirmation(f.apply, {f.good, foreign}, f.submit());
         }},
        {"removed button", arguments, [](RegistrationFixture& f) {
             check(bool(f.spare.remove()), "Expire the button");
             return f.owner->connectConfirmation(f.spare, {f.good}, f.submit());
         }},
        {"button of another UI", arguments, [](RegistrationFixture& f) {
             const auto foreign = test::requireValue(f.other->addButton({.id = "apply"}));
             const auto result = f.owner->connectConfirmation(foreign, {f.good}, f.submit());
             check(foreign.invoke().status == Status::notSupported, "The foreign button stays unbound");
             return result;
         }},
        {"button with an action", bound, [](RegistrationFixture& f) {
             int calls = 0;
             check(bool(f.spare.bind([&] { ++calls; return Result{}; })), "Bind the button");
             const auto result = f.owner->connectConfirmation(f.spare, {f.good}, f.submit());
             check(bool(f.spare.invoke()) && calls == 1 && f.submissions == 0, "The bound action stays");
             return result;
         }},
        {"button of another group", bound, [](RegistrationFixture& f) {
             int first = 0;
             check(bool(f.owner->connectConfirmation(f.spare, {f.bad}, [&](const auto&) {
                 ++first;
                 return ConfirmationResult{};
             })), "Bind the button to a first group");
             const auto result = f.owner->connectConfirmation(f.spare, {f.good}, f.submit());
             check(bool(f.spare.invoke()) && first == 1 && f.submissions == 0, "The first group stays");
             return result;
         }},
    };
    for (const auto& row : rows) {
        SCOPED_TRACE(row.what);
        RegistrationFixture f;
        const auto before = f.owner->diagnostics().size();
        check(row.request(f).status == row.status, "The registration is refused");
        const auto diagnostics = f.owner->diagnostics();
        check(diagnostics.size() == before + 1 &&
              diagnostics.back() == std::string("Isoduo usageError Ui::connectConfirmation: ") + row.diagnostic,
              "The refusal reports its existing diagnostic");
        f.verifyNothingBound();
    }
}

// The semantic capture runs application reads between the first check of a registration and the change.
void confirmationRegistrationRechecksAfterTheCapture() {
    struct Row {
        const char* what;
        Status status;
        void (*change)(RegistrationFixture&);
    };
    const Row rows[] = {
        {"a member is removed", Status::invalidValue,
         [](RegistrationFixture& f) { check(bool(f.bad.remove()), "Remove the member during the capture"); }},
        {"a member gains a standalone write", Status::invalidValue, [](RegistrationFixture& f) {
             check(bool(f.bad.connectImmediate([](const auto&) { return Result{}; })), "Connect during the capture");
         }},
        {"the button gains an action", Status::invalidValue,
         [](RegistrationFixture& f) { check(bool(f.apply.bind([] { return Result{}; })), "Bind during the capture"); }},
        {"the button is removed", Status::notFound,
         [](RegistrationFixture& f) { check(bool(f.apply.remove()), "Remove the button during the capture"); }},
    };
    for (const auto& row : rows) {
        SCOPED_TRACE(row.what);
        RegistrationFixture f;
        const auto reader = test::requireValue(f.owner->addLabel({.id = "reader"}));
        bool armed = false;
        check(bool(reader.connectSource([&] {
            if (std::exchange(armed, false)) row.change(f);
            return std::u16string(u"read");
        })), "Connect the reader");
        auto subscription = test::requireValue(f.owner->semantics().subscribe([](const SemanticEvent&) {}));
        armed = true;
        check(f.owner->connectConfirmation(f.apply, {f.good, f.bad}, f.submit()).status == row.status && !armed,
              "The registration is checked again after the capture");
        check(f.good.setValue(u"unwired").status == Status::invalidValue, "The refused registration gave no write timing");
        if (row.what == std::string_view("the button gains an action"))
            check(bool(f.apply.invoke()) && f.submissions == 0, "Only the action the reader bound runs");
        if (!f.apply.describe() || f.apply.invoke().status == Status::ok)
            f.apply = test::requireValue(f.owner->addButton({.id = "next"}));
        f.verifyNothingBound();
    }
}

// What one field kind offers through its handle and through the semantic tree. `first` and `second` edit to different
// values; `value` reads the draft as a number.
struct ParityField {
    Verb verb;
    NodeRef node;
    std::function<std::vector<Verb>()> typedVerbs;
    std::function<Result()> typed;
    std::function<Result(SemanticTree&)> semantic;
    std::function<int()> value;
};

void confirmationEditingParity(Ui& ui, const ConfirmField& member, const ParityField& field, int initial, int typed,
                               int semantic) {
    auto button = test::requireValue(ui.addButton({.id = "apply"}));
    auto tree = ui.semantics();
    int draft = initial;
    const auto verify = [&](bool grouped) {
        const auto expected = grouped ? Status::ok : Status::invalidValue;
        const auto typedVerbs = field.typedVerbs();
        const auto node = test::requireValue(tree.get(field.node));
        check((std::ranges::find(typedVerbs, field.verb) != typedVerbs.end()) == grouped, "Typed availability follows membership");
        check(has(node.verbs, field.verb) == grouped, "Semantic availability follows membership");
        check(field.typed().status == expected, "Typed admission follows membership");
        if (grouped) draft = typed;
        check(field.value() == draft, "Typed edit draft");
        check(field.semantic(tree).status == expected, "Semantic admission follows membership");
        if (grouped) draft = semantic;
        check(field.value() == draft, "Semantic edit draft");
    };
    verify(false);
    check(bool(ui.connectConfirmation(button, {member}, [](const auto&) { return ConfirmationResult{}; })),
          "Connect the confirmation group");
    verify(true);
    check(bool(button.remove()), "Dissolve the confirmation group");
    verify(false);
}

const std::vector<OptionItem> parityOptions{{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C"}};
int optionNumber(const std::optional<OptionValue>& value) { return value ? value->id.at(0) - 'a' : -1; }
std::optional<OptionValue> firstOption() { return OptionValue{"a"}; }

void confirmationParityForEveryOtherFieldKind() {
    {
        SCOPED_TRACE("checkbox");
        auto ui = test::createUi();
        const auto field = test::requireValue(ui->addCheckbox({.id = "field"}));
        check(bool(field.connectSource({[] { return false; }, test::ignoreNotifications})), "Connect checkbox");
        confirmationEditingParity(*ui, field, {Verb::toggle, {"field"},
            [&] { return test::requireValue(field.describe()).verbs; },
            [&] { return field.toggle(); },
            [](SemanticTree& tree) { return tree.perform({"field"}, Verb::toggle); },
            [&] { return int(test::requireValue(field.draft())); }}, 0, 1, 0);
    }
    {
        SCOPED_TRACE("radio group");
        auto ui = test::createUi();
        const auto field = test::requireValue(ui->addRadioGroup({.id = "field"}, parityOptions));
        check(bool(field.connectSource({firstOption, test::ignoreNotifications})), "Connect radio group");
        // Selection is a verb of an option, which the typed snapshot lists only as an item of the group.
        const auto optionVerbs = [&] {
            check(test::requireValue(field.describe()).items.size() == 3, "The typed snapshot lists the options");
            return test::requireValue(ui->semantics().get({"field", OptionValue{"b"}})).verbs;
        };
        confirmationEditingParity(*ui, field, {Verb::select, {"field", OptionValue{"c"}}, optionVerbs,
            [&] { return field.select({"b"}); },
            [](SemanticTree& tree) { return tree.perform({"field", OptionValue{"c"}}, Verb::select); },
            [&] { return optionNumber(test::requireValue(field.draft())); }}, 0, 1, 2);
    }
    {
        SCOPED_TRACE("slider");
        auto ui = test::createUi();
        const auto field = test::requireValue(ui->addSlider({.id = "field"}, {0, 10, 1}));
        check(bool(field.connectSource({[] { return 1; }, test::ignoreNotifications})), "Connect slider");
        confirmationEditingParity(*ui, field, {Verb::setValue, {"field"},
            [&] { return test::requireValue(field.describe()).verbs; },
            [&] { return field.setValue(3); },
            [](SemanticTree& tree) { return tree.perform({"field"}, Verb::setValue, 7); },
            [&] { return test::requireValue(field.draft()); }}, 1, 3, 7);
    }
    for (const bool popup : {false, true}) {
        SCOPED_TRACE(popup ? "dropdown popup" : "dropdown selection");
        auto ui = test::createUi();
        const auto field = test::requireValue(ui->addDropdown({.id = "field"}, parityOptions));
        check(bool(field.connectSource({firstOption, test::ignoreNotifications})), "Connect dropdown");
        const auto verbs = [&] { return test::requireValue(field.describe()).verbs; };
        const auto value = [&] { return optionNumber(test::requireValue(field.draft())); };
        if (!popup) {
            // As with the radio group, selection is listed on the option's node; the group node offers open.
            confirmationEditingParity(*ui, field, {Verb::select, {"field", OptionValue{"c"}},
                [&] { return test::requireValue(ui->semantics().get({"field", OptionValue{"b"}})).verbs; },
                [&] { return field.select({"b"}); },
                [](SemanticTree& tree) { return tree.perform({"field", OptionValue{"c"}}, Verb::select); },
                value}, 0, 1, 2);
        } else {
            const auto closing = [&](Result opened) {
                if (opened) check(bool(field.cancel()), "Close the popup again");
                return opened;
            };
            confirmationEditingParity(*ui, field, {Verb::open, {"field"}, verbs,
                [&] { return closing(field.open()); },
                [&](SemanticTree& tree) { return closing(tree.perform({"field"}, Verb::open)); },
                value}, 0, 0, 0);
        }
    }
}

// Tab from `order.front()` visits `order` and wraps; Shift+Tab visits it backwards.
void checkTabOrder(Ui& ui, const std::vector<Id>& order) {
    auto& host = detail::access(ui);
    check(bool(host.focus(order.front())), "Focus the first component");
    for (std::size_t i = 1; i <= order.size(); ++i) {
        check(bool(host.keyDown(press(Key::tab))), "Tab moves");
        check(host.focused() == order[i % order.size()], "Tab follows declaration order over visible components");
    }
    for (std::size_t i = order.size(); i-- > 0;) {
        check(bool(host.keyDown(press(Key::tab, true))), "Shift+Tab moves");
        check(host.focused() == order[i], "Shift+Tab walks the same order backwards");
    }
}

void tabOrderAndLabelsFollowInsertionAndRemoval() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto checkChildren = [&](const std::vector<NodeRef>& children) {
        check(test::requireValue(ui.semantics().children({})) == children, "Semantic children follow declaration order");
    };
    // Declaration order differs from identifier order.
    const auto first = test::requireValue(ui.addButton({.id = "d"}));
    test::requireValue(ui.addLabel({.id = "b.label", .value = u"Name", .target = "b", .labelKind = LabelKind::name}));
    auto box = test::requireValue(ui.addCheckbox({.id = "b", .label = u"Fallback"}));
    const auto last = test::requireValue(ui.addButton({.id = "a"}));
    const auto described = [&] { return test::requireValue(box.describe()); };
    checkTabOrder(ui, {"d", "b", "a"});
    checkChildren({{"d"}, {"b.label"}, {"b"}, {"a"}});

    test::requireValue(ui.addLabel({.id = "b.help", .value = u"Help", .target = "b", .labelKind = LabelKind::description}));
    check(described().labels == std::vector<Id>{"b.label", "b.help"} && described().name == u"Name" &&
          described().description == u"Help", "An inserted label joins after the earlier one");
    test::requireValue(ui.addButton({.id = "c"}));
    checkTabOrder(ui, {"d", "b", "a", "c"});
    checkChildren({{"d"}, {"b.label"}, {"b"}, {"a"}, {"b.help"}, {"c"}});

    check(bool(first.bind([&] {
        const auto removed = box.remove();
        // The component is still stored until the action ends.
        checkChildren({{"d"}, {"b.label"}, {"a"}, {"b.help"}, {"c"}});
        return removed;
    })) && bool(first.invoke()), "Remove from the middle of the order during an action");
    checkTabOrder(ui, {"d", "a", "c"});
    checkChildren({{"d"}, {"b.label"}, {"a"}, {"b.help"}, {"c"}});
    box = test::requireValue(ui.addCheckbox({.id = "b", .label = u"Fallback"}));
    checkTabOrder(ui, {"d", "a", "c", "b"});
    checkChildren({{"d"}, {"b.label"}, {"a"}, {"b.help"}, {"c"}, {"b"}});
    check(described().labels == std::vector<Id>{"b.label", "b.help"} && described().name == u"Name",
          "A component inserted again takes its labels in their order");

    check(detail::access(ui).focus("b.label").status == Status::notSupported, "A label takes no focus");
    const auto tabs = test::requireValue(ui.addTabs({.id = "tabs"},
        {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}}));
    const auto paged = test::requireValue(ui.addButton({.id = "paged"}));
    const auto after = test::requireValue(ui.addButton({.id = "after"}));
    check(bool(tabs.addMember({"two"}, paged)), "Put a button on the hidden page");
    checkTabOrder(ui, {"d", "a", "c", "b", "tabs", "after"});
    check(bool(tabs.activate({"two"})), "Show the page");
    checkTabOrder(ui, {"d", "a", "c", "b", "tabs", "paged", "after"});
    check(bool(first.remove()) && bool(last.enable(false)), "Remove the first and disable another");
    checkTabOrder(ui, {"c", "b", "tabs", "paged", "after"});
}

void removingNameLabelFallsBack() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto name = test::requireValue(ui.addLabel({.id = "z", .value = u"Name", .target = "box", .labelKind = LabelKind::name}));
    const auto box = test::requireValue(ui.addCheckbox({.id = "box", .label = u"Fallback"}));
    test::requireValue(ui.addLabel({.id = "y", .value = u"Help", .target = "box", .labelKind = LabelKind::description}));
    check(bool(name.remove()), "Remove the name label");
    auto described = test::requireValue(box.describe());
    check(described.labels == std::vector<Id>{"y"} && described.name == u"Fallback", "The fallback name returns");
    test::requireValue(ui.addLabel({.id = "x", .value = u"New", .target = "box", .labelKind = LabelKind::name}));
    described = test::requireValue(box.describe());
    check(described.labels == std::vector<Id>{"y", "x"} && described.name == u"New", "A later label is listed last");
}

void repeatedRemovalReclaimsComponentStorage() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto tabs = ui.addTabs({.id = "tabs"}, {{{"page"}, u"Page", true, {}}}).value.value();
    auto& host = detail::access(ui);
    const auto baseline = host.storageCounts();
    ButtonHandle stale;
    TooltipHandle oldTip;
    for (int i = 0; i < 1000; ++i) {
        auto button = ui.addButton({.id = "temporary"}).value.value();
        check(bool(tabs.addMember({"page"}, button)), "Attach replacement");
        auto tip = ui.addTooltip("form.title.pages.v03.half.tip", button, u"Tip").value.value();
        auto capture = std::make_shared<int>(42);
        std::weak_ptr<int> released = capture;
        button.bind([capture] { return Result{}; });
        capture.reset();
        host.setError("temporary", u"error");
        if (i == 0) { stale = button; oldTip = tip; }
        check(bool(button.remove()), "Remove replacement");
        check(host.storageCounts() == baseline && released.expired(), "All structural entries and action captures are reclaimed");
        check(stale.describe().status == Status::notFound && oldTip.visible().status == Status::notFound,
              "Old button and tooltip remain invalid after ID reuse");
    }
}

void pageAcceptsNewMembersOfDifferentTypes() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto otherOwner = test::createUi(); auto& other = *otherOwner;
    auto tabs = ui.addTabs({.id = "tabs"}, {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}}).value.value();
    auto label = ui.addLabel({.id = "label", .value = u"Label"}).value.value();
    auto button = ui.addButton({.id = "button"}).value.value();
    auto foreign = other.addButton({.id = "foreign"}).value.value();
    check(bool(tabs.addMember({"two"}, label)) && bool(tabs.addMember({"two"}, button)), "A page accepts a label and a button");
    check(detail::access(ui).available("button").status == Status::hidden, "New members obey page visibility");
    check(tabs.addMember({"one"}, button).status == Status::invalidValue &&
          tabs.addMember({"one"}, foreign).status == Status::invalidValue, "Duplicate and foreign members are rejected");
    check(bool(tabs.activate({"two"})) && bool(detail::access(ui).available("button")), "New members follow activation");
}

void removalWaitsForActionAndStaleHandleStaysInvalid() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto button = ui.addButton({.id = "temporary"}).value.value();
    auto& host = detail::access(ui);
    bool aliveInCallback = false, deniedInCallback = false;
    Status requested = Status::failed;
    button.bind([&] {
        requested = button.remove().status;
        aliveInCallback = host.find("temporary") != nullptr;
        deniedInCallback = button.invoke().status == Status::notFound;
        return Result{};
    });
    check(bool(button.invoke()), "The action finishes normally");
    check(requested == Status::ok && aliveInCallback && deniedInCallback, "Removal is accepted, dispatch is denied, and storage survives the callback");
    check(!host.find("temporary") && button.invoke().status == Status::notFound, "Removal commits after dispatch");
    auto replacement = ui.addButton({.id = "temporary"}).value.value();
    check(bool(replacement.describe()) && button.describe().status == Status::notFound,
          "A stale handle cannot address a replacement with the same ID");
}

// Applicability belongs to the registered type, independently of a snapshot's current state.
void componentTypeReportsStateApplicability() {
    using S = detail::ComponentState;
    struct Row { ComponentKind kind; std::vector<S> states; };
    const Row rows[] = {
        {ComponentKind::label, {S::normal}},
        {ComponentKind::button, {S::normal, S::disabled, S::executing}},
        {ComponentKind::textField, {S::normal, S::disabled, S::readOnly, S::error, S::conflict}},
        {ComponentKind::checkbox, {S::normal, S::disabled, S::selected, S::error, S::conflict}},
        {ComponentKind::radioGroup, {S::normal, S::disabled, S::selected, S::error, S::conflict}},
        {ComponentKind::dropdown, {S::normal, S::disabled, S::candidate, S::error, S::conflict}},
        {ComponentKind::slider, {S::normal, S::disabled, S::error, S::conflict}},
        {ComponentKind::list, {S::normal, S::disabled, S::selected, S::candidate}},
        {ComponentKind::tabs, {S::normal, S::disabled, S::selected, S::candidate, S::error}},
        {ComponentKind::progress, {S::normal}},

    };
    constexpr S all[] = {S::normal, S::disabled, S::readOnly, S::selected, S::candidate, S::error, S::conflict, S::executing};
    for (const auto& row : rows) for (auto state : all) {
        bool expected = std::find(row.states.begin(), row.states.end(), state) != row.states.end();
        check(detail::componentType(row.kind).supportsState(state) == expected,
              "The registered component type reports its applicable states");
    }
}

// ADR 0003, PR #103 review item 8: every component kind whose connectSource subscribes to the application's source, driven
// generically. A probe connects a source that reads one of the kind's three values (A1, A2, B) and shows what the
// component holds through its description.
using Subscribe = std::function<std::function<void()>(std::function<void()>)>;
struct SourceProbe {
    std::function<Result(std::function<int()> pick, Subscribe subscribe)> connect;
    std::function<std::u16string()> shown;
};
std::u16string shownBy(const Query<ComponentSnapshot>& s) {
    if (!s) return u"<" + s.message + u">";
    std::u16string shown = test::requireValue(s).value + u"|";
    if (test::requireValue(s).numericValue) for (char c : std::to_string(*test::requireValue(s).numericValue)) shown += char16_t(c);
    if (test::requireValue(s).checked) shown += *test::requireValue(s).checked ? u"|checked" : u"|unchecked";
    for (const auto& item : test::requireValue(s).items) if (item.selected) shown += u"|" + item.label;
    return shown;
}
template <class T, class Handle, class Connect> SourceProbe probeOf(Handle handle, std::array<T, 3> values, Connect connect) {
    return {[handle, values, connect](std::function<int()> pick, Subscribe subscribe) {
                return connect(handle, Source<T>{[values, pick] { return values[pick()]; }, std::move(subscribe)});
            },
            [handle] { return shownBy(handle.describe()); }};
}
template <class T, class Handle> SourceProbe probeOf(Handle handle, std::array<T, 3> values) {
    return probeOf(handle, values, [](const Handle& h, Source<T> source) { return h.connectSource(std::move(source)); });
}
// A source may first be read when shown, before replacing the previous source, or after replacing it.
enum class FirstRead { whenShown, beforeReplacing, afterReplacing };
struct SourceKind {
    const char* name; FirstRead firstRead; SourceProbe (*build)(Ui&);
    SourceProbe make(Ui& ui) const {
        try { return build(ui); } catch (const std::exception& e) { throw std::runtime_error(std::string(name) + ": cannot add the component: " + e.what()); }
    }
};
const std::vector<OptionItem> compass{{{"north"}, u"North"}, {{"south"}, u"South"}, {{"east"}, u"East"}};
using Pick = std::optional<OptionValue>;
const SourceKind sourceKinds[] = {
    {"progress", FirstRead::whenShown, [](Ui& ui) { return probeOf<int>(ui.addProgress({.id = "probe"}).value.value(), {10, 40, 90}); }},
    // A boolean has two values: B only has to differ from A1, the value it must not replace.
    {"checkbox", FirstRead::afterReplacing, [](Ui& ui) { return probeOf<bool>(ui.addCheckbox({.id = "probe"}).value.value(), {false, true, true}); }},
    {"list", FirstRead::whenShown, [](Ui& ui) { return probeOf<Pick>(ui.addList({.id = "probe"}, compass).value.value(), {Pick{{"north"}}, Pick{{"south"}}, Pick{{"east"}}}); }},
    {"radio group", FirstRead::afterReplacing, [](Ui& ui) { return probeOf<Pick>(ui.addRadioGroup({.id = "probe"}, compass).value.value(), {Pick{{"north"}}, Pick{{"south"}}, Pick{{"east"}}}); }},
    {"dropdown", FirstRead::afterReplacing, [](Ui& ui) { return probeOf<Pick>(ui.addDropdown({.id = "probe"}, compass).value.value(), {Pick{{"north"}}, Pick{{"south"}}, Pick{{"east"}}}); }},
    {"slider", FirstRead::beforeReplacing, [](Ui& ui) { return probeOf<int>(ui.addSlider({.id = "probe"}, {0, 100, 5}).value.value(), {10, 40, 90}); }},
    {"text", FirstRead::afterReplacing, [](Ui& ui) { return probeOf<std::u16string>(ui.addTextField({.id = "probe"}).value.value(), {u"alpha", u"beta", u"gamma"}); }},
    {"rich text", FirstRead::afterReplacing, [](Ui& ui) {
        return probeOf<RichText>(ui.addTextField({.id = "probe", .multiline = true, .rich = true}).value.value(), {RichText{u"alpha"}, RichText{u"beta"}, RichText{u"gamma"}},
                                  [](const TextFieldHandle& h, Source<RichText> source) { return h.connectRichSource(std::move(source)); });
    }},
    {"label", FirstRead::whenShown, [](Ui& ui) { return probeOf<std::u16string>(ui.addLabel({.id = "probe"}).value.value(), {u"alpha", u"beta", u"gamma"}); }},
};
// A subscription the test can see: `slot` holds the framework's callback while the subscription is live. The slot
// must outlive the Ui, whose end cancels the subscription it still holds.
Subscribe subscribedInto(std::function<void()>& slot) {
    return [&slot](std::function<void()> callback) { slot = std::move(callback); return [&slot] { slot = {}; }; };
}
void throwingSubscribeKeepsThePreviousConnection() {
    for (const auto& kind : sourceKinds) {
        const std::string name = kind.name;
        auto expect = [&](bool condition, const char* what) { check(condition, (name + ": " + what).c_str()); };
        int aValue = 0; std::function<void()> notifyA;
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto probe = kind.make(ui);
        auto throwing = [](std::function<void()>) -> std::function<void()> { throw std::runtime_error("subscribe failed"); };
        const auto showsUnconnected = probe.shown();
        Result first; bool firstEscaped = false;
        try { first = probe.connect([] { return 2; }, throwing); } catch (...) { firstEscaped = true; }
        expect(!firstEscaped && first.status == Status::failed && !detail::access(ui).stopped(),
               "A throwing first subscribe fails the call without escaping or stopping the Ui");
        expect(probe.shown() == showsUnconnected, "A component whose first subscribe threw stays unconnected");
        expect(bool(probe.connect([&] { return aValue; }, subscribedInto(notifyA))) && notifyA, "Source A connects");
        const auto showsA1 = probe.shown();
        Result result; bool escaped = false;
        try {
            result = probe.connect([] { return 2; }, throwing);
        } catch (...) { escaped = true; }
        expect(!escaped, "A throwing subscribe does not escape connect_source");
        expect(result.status == Status::failed && !result.message.empty(), "A throwing subscribe fails the call with a message");
        expect(!detail::access(ui).stopped(), "The Ui keeps running: the component stayed valid");
        expect(bool(notifyA) && probe.shown() == showsA1, "The component keeps source A, its value and its live subscription");
        aValue = 1; notifyA();
        const auto showsA2 = probe.shown();
        expect(showsA2 != showsA1, "Notifying source A still updates the component");
        expect(bool(probe.connect([] { return 2; }, test::ignoreNotifications))  && !notifyA,
               "A later source still replaces A and cancels its subscription");
        expect(probe.shown() != showsA1, "Source B's value was never shown before (it differs from A1)");
    }
}
// A subscribe that notifies before it returns: the first connection and a replacing one both end on the new value.
void synchronousNotificationDuringSubscribeIsSafe() {
    for (const auto& kind : sourceKinds) {
        const std::string name = kind.name;
        auto expect = [&](bool condition, const char* what) { check(condition, (name + ": " + what).c_str()); };
        auto notifying = [](std::function<void()>& slot) -> Subscribe {
            return [&slot](std::function<void()> callback) { callback(); slot = std::move(callback); return [&slot] { slot = {}; }; };
        };
        std::function<void()> first, second, quiet;
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto referenceOwner = test::createUi(); auto& reference = *referenceOwner;
        auto probe = kind.make(ui), expected = kind.make(reference);
        expect(bool(probe.connect([] { return 0; }, notifying(first))) && first && !detail::access(ui).stopped(),
               "A first source that notifies inside subscribe connects");
        expected.connect([] { return 0; }, subscribedInto(quiet));
        expect(probe.shown() == expected.shown(), "The first source's value is shown");
        expect(bool(probe.connect([] { return 1; }, notifying(second))) && second && !first && !detail::access(ui).stopped(),
               "A replacing source that notifies inside subscribe connects and cancels the old one");
        expected.connect([] { return 1; }, subscribedInto(quiet));
        expect(probe.shown() == expected.shown(), "The replacing source's value is shown");
    }
}
// A throwing read during connection stops the Ui. When the initial read precedes replacement, the previous
// subscription is still live until the Ui releases it.
void throwingReadWhileConnecting() {
    for (const auto& kind : sourceKinds) {
        if (kind.firstRead == FirstRead::whenShown) continue;  // connectSource reads nothing; drawing failures are out of scope
        const std::string name = kind.name;
        auto expect = [&](bool condition, const char* what) { check(condition, (name + ": " + what).c_str()); };
        std::function<void()> notifyA;
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto probe = kind.make(ui);
        auto throwingRead = []() -> int { throw std::runtime_error("read failed"); };
        auto noUpdates = [](std::function<void()>) { return [] {}; };
        {
            auto freshOwner = test::createUi(); auto& fresh = *freshOwner;
            auto first = kind.make(fresh).connect(throwingRead, noUpdates);
            expect(first.status == Status::failed && !first.message.empty(), "A throwing first read fails the connection");
            const auto& reason = fresh.stopReason();
            expect(reason && reason->kind == StopReasonKind::applicationException && reason->message == "read failed",
                   "A throwing first read stops the Ui with the source exception");
        }
        probe.connect([] { return 0; }, subscribedInto(notifyA));
        Result result; bool escaped = false;
        try {
            result = probe.connect(throwingRead, noUpdates);
        } catch (...) { escaped = true; }
        expect(!escaped && result.status == Status::failed && !result.message.empty(), "A throwing read fails the call and does not escape");
        const auto& reason = ui.stopReason();
        expect(reason && reason->kind == StopReasonKind::applicationException && reason->message == "read failed",
               "A throwing read during replacement stops the Ui with the source exception");
        if (kind.firstRead == FirstRead::beforeReplacing)
            expect(bool(notifyA), "The old subscription remains live when the initial read fails before replacement");
    }
}
namespace {
TEST(components, clipboardCallbackExceptionStopsOnlyItsUi) { clipboardCallbackExceptionStopsOnlyItsUi(); }
TEST(components, throwingReadWhileConnecting) { throwingReadWhileConnecting(); }
TEST(components, throwingSubscribeKeepsThePreviousConnection) { throwingSubscribeKeepsThePreviousConnection(); }
TEST(components, synchronousNotificationDuringSubscribeIsSafe) { synchronousNotificationDuringSubscribeIsSafe(); }
TEST(components, componentTypeReportsStateApplicability) { componentTypeReportsStateApplicability(); }
TEST(components, textFieldOperationsAfterARendererFailure) { textFieldOperationsAfterARendererFailure(); }
TEST(components, pointerDispatchRechecksARemovedFocusTarget) { pointerDispatchRechecksARemovedFocusTarget(); }
TEST(components, removingConfirmationButtonReleasesItsFields) { removingConfirmationButtonReleasesItsFields(); }
TEST(components, repeatedRemovalReclaimsComponentStorage) { repeatedRemovalReclaimsComponentStorage(); }
TEST(components, pageAcceptsNewMembersOfDifferentTypes) { pageAcceptsNewMembersOfDifferentTypes(); }
TEST(components, removalWaitsForActionAndStaleHandleStaysInvalid) { removalWaitsForActionAndStaleHandleStaysInvalid(); }
TEST(components, listMembersObeyPageScope) { listMembersObeyPageScope(); }
TEST(components, tabChangeNotificationsDoNotRecurse) { tabChangeNotificationsDoNotRecurse(); }
TEST(components, pageChangeCallbackReplacingItself) { pageChangeCallbackReplacingItself(); }
TEST(components, pageChangeCallbackClearingItself) { pageChangeCallbackClearingItself(); }
TEST(components, buttonActionReplacingItself) { buttonActionReplacingItself(); }
TEST(components, changeCallbackReplacingItself) { changeCallbackReplacingItself(); }
TEST(components, changeCallbackClearingItself) { changeCallbackClearingItself(); }
TEST(components, actionAndChangeCallbackKeepTheirState) { actionAndChangeCallbackKeepTheirState(); }
TEST(components, tabsRespectModalAndDisabledPointerTargets) { tabsRespectModalAndDisabledPointerTargets(); }
TEST(components, crossPageConfirmationRevealsFirstErrorAndMarksOtherPages) { crossPageConfirmationRevealsFirstErrorAndMarksOtherPages(); }
TEST(components, rejectionFocusesTheNextFieldWhenTheFirstWasRemoved) { rejectionFocusesTheNextFieldWhenTheFirstWasRemoved(); }
TEST(components, rejectionOfOnlyRemovedFieldsMovesNothing) { rejectionOfOnlyRemovedFieldsMovesNothing(); }
TEST(components, tabsRequireExplicitActivationAndGuardHiddenPages) { tabsRequireExplicitActivationAndGuardHiddenPages(); }
TEST(components, listSelectionUsesStableIdentity) { listSelectionUsesStableIdentity(); }
TEST(components, listFocusAndKeyboardUseEnabledItems) { listFocusAndKeyboardUseEnabledItems(); }
TEST(components, listRecoversCursorWhenDataChanges) { listRecoversCursorWhenDataChanges(); }
TEST(components, listWriteCannotReenterItself) { listWriteCannotReenterItself(); }
TEST(components, listUserSelectionHandsAChangeRecord) { listUserSelectionHandsAChangeRecord(); }
TEST(components, listItemsThatDropTheSelectionHandAnEmptyChange) { listItemsThatDropTheSelectionHandAnEmptyChange(); }
TEST(components, listItemsThatDisableTheSelectionHandAnEmptyChange) { listItemsThatDisableTheSelectionHandAnEmptyChange(); }
TEST(components, listSelectingTheSelectedItemWritesNothing) { listSelectingTheSelectedItemWritesNothing(); }
TEST(components, listRejectedWriteKeepsTheSelection) { listRejectedWriteKeepsTheSelection(); }
TEST(components, listWriteRequiresASourceFirst) { listWriteRequiresASourceFirst(); }
TEST(components, labelSourceNotificationRepaintsTheNewText) { labelSourceNotificationRepaintsTheNewText(); }
TEST(components, labelSourceIsReplacedAndRejectsIncompleteSources) { labelSourceIsReplacedAndRejectsIncompleteSources(); }
TEST(components, labelSourceNotificationsEndWithTheUi) { labelSourceNotificationsEndWithTheUi(); }
TEST(components, labelReadFunctionIsReadOnDemandAndReplaced) { labelReadFunctionIsReadOnDemandAndReplaced(); }
TEST(components, dropdownCandidateIsNotADraftUntilConfirmed) { dropdownCandidateIsNotADraftUntilConfirmed(); }
TEST(components, dropdownLeavingAndReplacedOptionsAreSafe) { dropdownLeavingAndReplacedOptionsAreSafe(); }
TEST(components, dropdownOptionChangesDoNotRecurseIntoNotifications) { dropdownOptionChangesDoNotRecurseIntoNotifications(); }
TEST(components, dropdownProgrammaticEditsRequestAFrame) { dropdownProgrammaticEditsRequestAFrame(); }
TEST(components, sliderGroupPreservesEditsDuringSubmission) { sliderGroupPreservesEditsDuringSubmission(); }
TEST(components, progressSourceIsReadOnlyAndDisconnects) { progressSourceIsReadOnlyAndDisconnects(); }
TEST(components, sliderSourceConflictAndInvalidUpdates) { sliderSourceConflictAndInvalidUpdates(); }
TEST(components, sliderNonDivisibleRangeAndKeyboard) { sliderNonDivisibleRangeAndKeyboard(); }
TEST(components, sliderRejectsInvalidRanges) { sliderRejectsInvalidRanges(); }
TEST(components, sliderSourceConnectionPreconditionsPreserveTheExistingConnection) { sliderSourceConnectionPreconditionsPreserveTheExistingConnection(); }
TEST(components, sliderRequestAndApplicationRejectionHaveDistinctDiagnostics) { sliderRequestAndApplicationRejectionHaveDistinctDiagnostics(); }
TEST(components, sliderConnectedDraftIsConfirmedAsANumber) { sliderConnectedDraftIsConfirmedAsANumber(); }
TEST(components, semanticFieldWritesRequestAFrameWithoutSourceNotifications) { semanticFieldWritesRequestAFrameWithoutSourceNotifications(); }
TEST(components, unconnectedSelectionComponentsDoNotAdvertiseWrites) { unconnectedSelectionComponentsDoNotAdvertiseWrites(); }
TEST(components, standaloneBooleanAndOptionConfirmation) { standaloneBooleanAndOptionConfirmation(); }
TEST(components, radioSourceConflictCanBeResolved) { radioSourceConflictCanBeResolved(); }
TEST(components, mixedRejectionMarksEachFieldAndFocusesFirst) { mixedRejectionMarksEachFieldAndFocusesFirst(); }
TEST(components, radioAllDisabledRemainsEmptyAndTabCanLeave) { radioAllDisabledRemainsEmptyAndTabCanLeave(); }
TEST(components, mixedConfirmationSubmitsOneBatch) { mixedConfirmationSubmitsOneBatch(); }
TEST(components, radioCanStartEmptyAndSkipDisabledOptions) { radioCanStartEmptyAndSkipDisabledOptions(); }
TEST(components, checkboxInputAndDisabledStateAgree) { checkboxInputAndDisabledStateAgree(); }
TEST(components, keyPressOnAnUnwiredCheckboxReportsNoUsageError) { keyPressOnAnUnwiredCheckboxReportsNoUsageError(); }
TEST(components, checkboxTogglesAConnectedBoolean) { checkboxTogglesAConnectedBoolean(); }
TEST(components, confirmedFieldRespectsSharedCommandGuard) { confirmedFieldRespectsSharedCommandGuard(); }
TEST(components, publicTextOperationsObeyRestrictions) { publicTextOperationsObeyRestrictions(); }
TEST(components, handleQueriesReportExpiry) { handleQueriesReportExpiry(); }
TEST(components, configurationRequiresUiThread) { configurationRequiresUiThread(); }
TEST(components, workerReadsAreRejectedBeforeComponentLookup) { workerReadsAreRejectedBeforeComponentLookup(); }
TEST(components, groupActionCannotBeReplaced) { groupActionCannotBeReplaced(); }
TEST(components, unconnectedTextRejectsEdits) { unconnectedTextRejectsEdits(); }
TEST(components, ungroupedConfirmedConnectionWritesOnlyOnConfirm) { ungroupedConfirmedConnectionWritesOnlyOnConfirm(); }
TEST(components, programmaticTextEditsRequestAFrame) { programmaticTextEditsRequestAFrame(); }
TEST(components, textEditRequestsItsFrameAfterTheWrite) { textEditRequestsItsFrameAfterTheWrite(); }
TEST(components, stateChangesRequestAFrame) { stateChangesRequestAFrame(); }
TEST(components, sourceNotificationsRequestARepaint) { sourceNotificationsRequestARepaint(); }
TEST(components, cancellingARejectedDraftClearsItsErrorWithoutWriting) { cancellingARejectedDraftClearsItsErrorWithoutWriting(); }
TEST(components, explicitImmediateWriteKeepsARejectedDraft) { explicitImmediateWriteKeepsARejectedDraft(); }
TEST(components, editingAgainAfterMatchingTheSourceUsesTheNewOrigin) { editingAgainAfterMatchingTheSourceUsesTheNewOrigin(); }
TEST(components, sourceUpdateDuringCompositionKeepsPreedit) { sourceUpdateDuringCompositionKeepsPreedit(); }
TEST(components, connectedTextRequiresExplicitWriteTiming) { connectedTextRequiresExplicitWriteTiming(); }
TEST(components, confirmationBlocksReentryButPreservesNewEdits) { confirmationBlocksReentryButPreservesNewEdits(); }
TEST(components, rejectedGroupKeepsDraftsAndFocusesFirstError) { rejectedGroupKeepsDraftsAndFocusesFirstError(); }
TEST(components, confirmationSubmitsDraftAndOriginAndKeepsHistory) { confirmationSubmitsDraftAndOriginAndKeepsHistory(); }
TEST(components, resettingToTheSourceRestartsTheDraftFromIt) { resettingToTheSourceRestartsTheDraftFromIt(); }
TEST(components, sourceConflictKeepsDraftUntilCancelled) { sourceConflictKeepsDraftUntilCancelled(); }
TEST(components, sourceUpdatesFollowTheComponentLifetime) { sourceUpdatesFollowTheComponentLifetime(); }
TEST(components, handlesExpireWithTheirComponentTree) { handlesExpireWithTheirComponentTree(); }
TEST(components, labelsAssociateByTargetId) { labelsAssociateByTargetId(); }
TEST(components, fieldErrorHasOneSource) { fieldErrorHasOneSource(); }
TEST(components, tabOrderSkipsLabelsAndDisabled) { tabOrderSkipsLabelsAndDisabled(); }
TEST(components, typingRecordsOneHistoryEntryPerInput) { typingRecordsOneHistoryEntryPerInput(); }
TEST(components, caretMovesByCodePointAndExtendsWithShift) { caretMovesByCodePointAndExtendsWithShift(); }
TEST(components, clipboardReportsUnavailableSeparatelyFromEmpty) { clipboardReportsUnavailableSeparatelyFromEmpty(); }
TEST(components, pasteTurnsEachLineBreakIntoOneSpace) { pasteTurnsEachLineBreakIntoOneSpace(); }
TEST(components, readOnlyAllowsViewingAndCopyingOnly) { readOnlyAllowsViewingAndCopyingOnly(); }
TEST(components, disabledFieldRefusesEveryEntryAndKeepsData) { disabledFieldRefusesEveryEntryAndKeepsData(); }
TEST(components, compositionCommitsOnceAndNeverApplies) { compositionCommitsOnceAndNeverApplies(); }
TEST(components, compositionPageSwitchPointer) { compositionPageSwitchPointer(); }
TEST(components, focusNotificationsQueueInsteadOfRecursing) { focusNotificationsQueueInsteadOfRecursing(); }
TEST(components, keyboardEditingObeysTheSameAdmission) { keyboardEditingObeysTheSameAdmission(); }
TEST(components, overLimitEditIsRejectedWhole) { overLimitEditIsRejectedWhole(); }
TEST(components, invalidTextInputPreservesTheSelectionAndRedo) { invalidTextInputPreservesTheSelectionAndRedo(); }
TEST(components, invalidTypedTextEditsPreserveSelectionAndRedo) { invalidTypedTextEditsPreserveSelectionAndRedo(); }
TEST(components, standaloneEditSessionPreeditReplacesAReverseSelection) { standaloneEditSessionPreeditReplacesAReverseSelection(); }
TEST(components, publicValidationAndPasteNormalizationAgree) { publicValidationAndPasteNormalizationAgree(); }
TEST(components, ownerHearsFocusMovesAndSemanticsListActions) { ownerHearsFocusMovesAndSemanticsListActions(); }
TEST(components, confirmationMembershipControlsTextEditing) { confirmationMembershipControlsTextEditing(); }
TEST(components, confirmationRegistrationRefusesEachPrecondition) { confirmationRegistrationRefusesEachPrecondition(); }
TEST(components, confirmationRegistrationRechecksAfterTheCapture) { confirmationRegistrationRechecksAfterTheCapture(); }
TEST(components, confirmationParityForEveryOtherFieldKind) { confirmationParityForEveryOtherFieldKind(); }
TEST(components, tabOrderAndLabelsFollowInsertionAndRemoval) {
    tabOrderAndLabelsFollowInsertionAndRemoval();
    removingNameLabelFallsBack();
}
TEST(components, plainConfirmationTextEditingParity) { confirmationTextEditingParity(false); }
TEST(components, richConfirmationTextEditingParity) { confirmationTextEditingParity(true); }
}
