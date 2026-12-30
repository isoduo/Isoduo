#include "isoduo/core.hpp"
#include "isoduo/semantics.hpp"
#include "core_internal.hpp"
#include "check.hpp"
using namespace isoduo;
using test::check;
void exercise() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto nav = ui.addNavigationList({.id="nav"},
        {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}, {{"three"}, u"Three", false, {}}}, {"one"});
    check(bool(nav), "navigation list is created");
    auto semantic = ui.semantics().get({"nav"});
    auto option = ui.semantics().get({"nav", OptionValue{"one"}});
    check(semantic && test::requireValue(semantic).role == Role::list && test::requireValue(semantic).selectionRequired && option && test::requireValue(option).role == Role::listItem && test::requireValue(option).selected,
          "navigation list exposes list and list-item semantics");
    check(option && std::find(test::requireValue(option).verbs.begin(), test::requireValue(option).verbs.end(), Verb::select) != test::requireValue(option).verbs.end(), "navigation item advertises select");
    auto field = ui.addTextField({.id="field", .value=u"draft"}).value.value();
    check(bool(test::requireValue(nav).addMember({"one"}, field)), "attach member");
    check(test::requireValue(test::requireValue(nav).selected()).id == "one", "initial page is selected");
    check(bool(ui.semantics().perform({"nav", OptionValue{"two"}}, Verb::select)) && test::requireValue(test::requireValue(nav).selected()).id == "two", "semantic navigation selects page");
    check(bool(ui.semantics().perform({"nav", OptionValue{"one"}}, Verb::select)), "semantic navigation restores page");
    int invalidations = 0; detail::access(ui).onInvalidate([&] { ++invalidations; });
    int changes = 0; test::requireValue(nav).onPageChange([&](auto, auto) { ++changes; });
    check(bool(test::requireValue(nav).select({"one"})) && changes == 0 && invalidations == 0, "reselect does not notify or redraw");
    check(bool(test::requireValue(nav).focus()), "focus navigation");
    check(bool(detail::access(ui).keyDown({.key=Key::down})) && test::requireValue(test::requireValue(nav).selected()).id == "two", "down selects next page");
    check(field.setValue(u"other").status == Status::hidden, "inactive page refuses edits");
    detail::access(ui).keyDown({.key=Key::down});
    check(test::requireValue(test::requireValue(nav).selected()).id == "two", "disabled page skipped at end");
    detail::access(ui).keyDown({.key=Key::home});
    check(test::requireValue(test::requireValue(nav).selected()).id == "one", "home selects first page");
    check(test::requireValue(nav).enablePage({"one"}, false).status == Status::invalidValue, "cannot disable selected page");
    check(ui.addNavigationList({.id="bad"}, {}, {"one"}).status == Status::invalidValue, "empty rejected");
    check(ui.addNavigationList({.id="bad"}, {{{"x"},u"X",true,{}},{{"x"},u"Y",true,{}}}, {"x"}).status == Status::invalidValue, "duplicate rejected");
    check(ui.addNavigationList({.id="bad"}, {{{"x"},u"X",false,{}}}, {"x"}).status == Status::invalidValue, "disabled initial rejected");
    auto lockedList = ui.addList({.id="locked", .readOnly=true}, {{{"x"}, u"X", false}}).value.value();
    check(!test::requireValue(ui.semantics().get({"locked"})).selectionRequired, "ordinary list permits no selection");
    check(lockedList.select({"x"}).status == Status::disabled &&
          ui.semantics().perform({"locked", OptionValue{"x"}}, Verb::select).status == Status::disabled,
          "disabled item precedes read-only list");
    detail::access(ui).rendererFailed(true);
    const auto diagnostics = ui.diagnostics().size();
    check(lockedList.focus({"missing"}).status == Status::invalidValue && ui.diagnostics().size() == diagnostics + 1,
          "A typed focus request reports an unknown item before renderer failure");
    check(ui.semantics().perform({"locked", OptionValue{"missing"}}, Verb::focus).status == Status::notFound &&
          ui.diagnostics().size() == diagnostics + 1,
          "A missing semantic item precedes renderer failure and does not report usage");
    detail::access(ui).rendererFailed(false);
    check(bool(field.focus()), "focus page member");
    bool blurred = false;
    field.onBlur([&] { blurred = true; });
    check(bool(test::requireValue(nav).select({"two"})) && blurred && detail::access(ui).focused() == "nav", "switching a focused member blurs and focuses navigation");
    check(bool(test::requireValue(nav).select({"one"})) && bool(field.focus()), "return to page member");
    detail::access(ui).pointerDown("nav", 2);
    detail::access(ui).pointerUp("nav", 2);
    check(detail::access(ui).focused() == "field" && test::requireValue(test::requireValue(nav).selected()).id == "one", "disabled pointer row does nothing");
    check(ui.addNavigationList({.id="bad"}, {{{"   "},u"X",true,{}}}, {"   "}).status == Status::invalidValue, "blank page identity rejected");
    detail::access(ui).pointerDown("nav", 1);
    detail::access(ui).pointerUp("nav", 1);
    check(test::requireValue(test::requireValue(nav).selected()).id == "two" && detail::access(ui).focused() == "nav", "enabled pointer row selects and focuses navigation");
    detail::access(ui).keyDown({.key=Key::end});
    check(test::requireValue(test::requireValue(nav).selected()).id == "two", "end selects last enabled page");
    for (Key key : {Key::left, Key::right, Key::space, Key::enter}) {
        detail::access(ui).keyDown({.key=key});
        detail::access(ui).keyUp(key);
        check(test::requireValue(test::requireValue(nav).selected()).id == "two", "non-navigation key does not select a different page");
    }
    detail::access(ui).keyDown({.key=Key::up});
    check(test::requireValue(test::requireValue(nav).selected()).id == "one", "up selects preceding page");
    std::u16string value; std::function<void()> notify;
    auto shortcutsOwner = test::createUi(); auto& shortcuts = *shortcutsOwner;
    auto text = shortcuts.addTextField({.id="text"}).value.value();
    auto save = shortcuts.addButton({.id="save"}).value.value();
    int saves = 0;
    save.bind([&] { ++saves; return Result{}; });
    check(bool(shortcuts.addShortcut({.letter=u'S',.ctrl=true}, save)), "register shortcut");
    check(test::requireValue(shortcuts.semantics().get({"save"})).acceleratorKey == u"Ctrl+S", "semantic shortcut for Save");
    check(bool(text.focus()), "focus text for shortcut");
    check(bool(detail::access(shortcuts).keyDown({.ctrl=true,.letter=u'S'})) && saves == 1, "unhandled text chord reaches shortcut");
    detail::access(shortcuts).keyDown({.ctrl=true,.repeat=true,.letter=u'S'});
    check(saves == 1, "shortcut does not repeat");
    check(shortcuts.addShortcut({.key=Key::tab}, save).status == Status::invalidValue, "Tab cannot be registered");
    check(shortcuts.addShortcut({.key=Key::escape}, save).status == Status::invalidValue, "Escape cannot be registered");
    check(shortcuts.addShortcut({}, save).status == Status::invalidValue, "empty chord cannot be registered");
    check(shortcuts.addShortcut({.letter=u'S',.ctrl=true}, save).status == Status::invalidValue, "duplicate chord rejected");
    auto list = shortcuts.addList({.id="list"}, {}).value.value();
    auto scoped = shortcuts.addButton({.id="scoped"}).value.value();
    int edits = 0; scoped.bind([&] { ++edits; return Result{}; });
    check(bool(shortcuts.addShortcut({.key=Key::del}, scoped, list)), "register scoped Delete");
    check(test::requireValue(shortcuts.semantics().get({"scoped"})).acceleratorKey == u"Delete", "semantic scoped shortcut");
    list.focus(); detail::access(shortcuts).keyDown({.key=Key::del});
    check(edits==1, "focused list routes Delete to scoped target");
    text.focus(); detail::access(shortcuts).keyDown({.key=Key::del});
    check(edits==1, "text field retains Delete");
    save.enable(false);
    check(detail::access(shortcuts).keyDown({.ctrl=true,.letter=u'S'}).status == Status::disabled && saves==1, "disabled shortcut target rejected");
    save.enable(true);
    text.connectSource({[&] { return value; }, [&](auto callback) { notify=std::move(callback); return [&] { notify={}; }; }});
    text.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    check(bool(detail::access(shortcuts).compositionUpdate(u"x",1)), "composition starts");
    detail::access(shortcuts).keyDown({.ctrl=true,.letter=u'S'});
    check(saves==1, "composition blocks shortcuts");
    detail::access(shortcuts).compositionCancel();
    auto dialogUiOwner = test::createUi(); auto& dialogUi = *dialogUiOwner;
    auto opener = dialogUi.addButton({.id="opener"}).value.value();
    auto backup = dialogUi.addButton({.id="backup"}).value.value();
    auto input = dialogUi.addTextField({.id="input"}).value.value();
    auto cancel = dialogUi.addButton({.id="cancel"}).value.value();
    auto textDialog = dialogUi.addDialog("text-dialog", {input,cancel}, input, backup, [](bool) {}).value.value();
    for (int i=0; i<4; ++i) {
        auto id="other"+std::to_string(i);
        auto button=dialogUi.addButton({.id=id}).value.value();
        check(bool(dialogUi.addDialog("dialog"+std::to_string(i), {button}, button, backup, [](bool) {})), "five dialogs register");
    }
    opener.focus();
    check(bool(textDialog.open()) && detail::access(dialogUi).focused()=="input", "dialog opens with text initial focus");
    detail::access(dialogUi).keyDown({.key=Key::tab});
    check(detail::access(dialogUi).focused()=="cancel", "Tab remains in dialog");
    detail::access(dialogUi).keyDown({.key=Key::tab,.shift=true});
    check(detail::access(dialogUi).focused()=="input", "Shift-Tab remains in dialog");
    check(bool(opener.remove()), "remove original opener");
    check(bool(textDialog.settle(false)) && detail::access(dialogUi).focused()=="backup", "removed opener returns focus to fallback");
    auto pages = dialogUi.addNavigationList({.id="pages"}, {{{"a"},u"A",true,{}}}, {"a"}).value.value();
    check(pages.addMember({"a"},input).status == Status::invalidValue, "dialog member cannot also belong to page");
    auto reentryOwner = test::createUi(); auto& reentry = *reentryOwner;
    auto source = reentry.addTextField({.id="source"}).value.value();
    auto fallback2 = reentry.addButton({.id="backup"}).value.value();
    auto a = reentry.addButton({.id="a"}).value.value();
    auto b = reentry.addButton({.id="b"}).value.value();
    auto firstDialog = reentry.addDialog("a-dialog", {a}, a, fallback2, [](bool) {}).value.value();
    auto secondDialog = reentry.addDialog("b-dialog", {b}, b, fallback2, [](bool) {}).value.value();
    Result nested, hiddenDuringTransition;
    source.onBlur([&] { nested=secondDialog.open(); hiddenDuringTransition=secondDialog.settle(false); });
    source.focus();
    check(bool(firstDialog.open()) && nested.status==Status::busy && !test::requireValue(secondDialog.isOpen()), "opening cannot reenter another dialog during blur");
    check(hiddenDuringTransition.status==Status::hidden, "hidden dialog takes precedence over transition busy");
    auto rapidUiOwner = test::createUi(); auto& rapidUi = *rapidUiOwner;
    auto rapidBackground = rapidUi.addButton({.id="background"}).value.value();
    auto rapidButton = rapidUi.addButton({.id="member"}).value.value();
    auto rapidDialog = rapidUi.addDialog("rapid", {rapidButton}, rapidButton, rapidBackground, [](bool) {}).value.value();
    std::vector<bool> visibilityChanges;
    auto observer = test::requireValue(rapidUi.semantics().subscribe([&](const SemanticEvent& event) {
        if (event.ref.id == "rapid" && event.property == "hidden" && event.hidden) visibilityChanges.push_back(*event.hidden);
    }));
    check(bool(rapidDialog.open()) && bool(rapidDialog.settle(false)), "rapid dialog transitions succeed");
    rapidUi.semantics().dispatchEvents();
    check(visibilityChanges == std::vector<bool>{false, true}, "queued dialog events retain each visibility transition");
    auto modalUiOwner = test::createUi(); auto& modalUi = *modalUiOwner;
    auto first = modalUi.addButton({.id="first"}).value.value();
    auto fallback = modalUi.addButton({.id="fallback"}).value.value();
    auto dialog = modalUi.addDialog("dialog", {first}, first, fallback, [](bool) {}).value.value();
    auto nav2 = modalUi.addNavigationList({.id="nav2"}, {{{"a"},u"A",true,{}},{{"b"},u"B",true,{}}}, {"a"}).value.value();
    auto second = modalUi.addButton({.id="second"}).value.value();
    auto dialog2 = modalUi.addDialog("dialog2", {second}, second, fallback, [](bool) {});
    check(bool(dialog2), "multiple dialogs can be registered");
    auto firstChildren = modalUi.semantics().children({"dialog"});
    auto secondChildren = modalUi.semantics().children({"dialog2"});
    check(firstChildren && test::requireValue(firstChildren).size() == 1 && (test::requireValue(firstChildren))[0].id == "first" &&
          secondChildren && test::requireValue(secondChildren).size() == 1 && (test::requireValue(secondChildren))[0].id == "second",
          "each semantic dialog owns only its own members");
    check(bool(dialog.open(fallback)), "open modal");
    check(test::requireValue(dialog2).open(fallback).status == Status::busy, "second dialog cannot open concurrently");
    check(!test::requireValue(modalUi.semantics().get({"dialog"})).hidden && test::requireValue(modalUi.semantics().get({"dialog2"})).hidden &&
          !test::requireValue(modalUi.semantics().get({"first"})).hidden && test::requireValue(modalUi.semantics().get({"second"})).hidden,
          "only the active semantic dialog and its members are visible");
    check(bool(dialog.settle(false)) && bool(test::requireValue(dialog2).open()), "second dialog opens after first settles");
    check(test::requireValue(test::requireValue(dialog2).isOpen()) && !test::requireValue(dialog.isOpen()), "only active dialog reports open");
    check(test::requireValue(modalUi.semantics().get({"dialog"})).hidden && !test::requireValue(modalUi.semantics().get({"dialog2"})).hidden &&
          test::requireValue(modalUi.semantics().get({"first"})).hidden && !test::requireValue(modalUi.semantics().get({"second"})).hidden,
          "semantic dialog visibility follows the active dialog");
    check(bool(test::requireValue(dialog2).settle(false)) && bool(dialog.open(fallback)), "first dialog can reopen");
    check(nav2.select({"b"}).status == Status::blockedByModal && test::requireValue(nav2.selected()).id == "a", "modal blocks navigation selection");
    check(modalUi.addNavigationList({.id="nav"}, {{{"x"},u"X",true,{first}}}, {"x"}).status == Status::invalidValue, "dialog member rejected");
}

void blurDisablesDestination() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto field = test::requireValue(ui.addTextField({.id="field"}));
    const auto nav = test::requireValue(ui.addNavigationList({.id="nav"},
        {{{"one"}, u"One", true, {field}}, {{"two"}, u"Two", true, {}}}, {"one"}));
    int changes = 0;
    Result disabled;
    check(bool(nav.onPageChange([&](auto, auto) { ++changes; })), "observe page changes");
    check(bool(field.onBlur([&] { disabled = nav.enablePage({"two"}, false); })), "install blur");
    check(bool(field.focus()), "focus the member of the active page");
    const auto result = nav.select({"two"});
    check(bool(disabled), "blur disabled the destination");
    check(result.status == Status::disabled && test::requireValue(nav.selected()).id == "one" &&
          changes == 0, "activation abandons the destination disabled by blur");
}
void pageCallbackReplacesItself() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto nav = test::requireValue(ui.addNavigationList({.id="nav"},
        {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}}, {"one"}));
    std::vector<std::pair<std::string, std::string>> deliveries;
    Result nested, replacement;
    bool sawCommit = false;
    check(bool(nav.onPageChange([&](OptionValue old, OptionValue next) {
        deliveries.emplace_back(old.id, next.id);
        sawCommit = test::requireValue(nav.selected()) == next;
        nested = nav.select(old);
        replacement = nav.onPageChange([&](OptionValue from, OptionValue to) {
            deliveries.emplace_back(from.id, to.id);
        });
    })), "install the original callback");
    check(bool(nav.focus()) && bool(nav.select({"two"})) && sawCommit &&
          nested.status == Status::busy && replacement, "page state is committed before callback reentry");
    check(bool(nav.select({"one"})) && deliveries == std::vector<std::pair<std::string, std::string>>{
          {"one", "two"}, {"two", "one"}}, "each activation delivers once to its own callback");
    check(detail::access(ui).focused() == "nav" && test::requireValue(nav.selected()).id == "one",
          "focus and active page remain consistent");
}

void dialogBlurDisablesInitialFocus() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto opener = test::requireValue(ui.addTextField({.id="opener"}));
    const auto initial = test::requireValue(ui.addButton({.id="initial"}));
    const auto fallback = test::requireValue(ui.addButton({.id="fallback"}));
    int settlements = 0;
    bool closedDuringSettlement = false;
    DialogHandle dialog;
    dialog = test::requireValue(ui.addDialog("dialog", {initial}, initial, fallback,
        [&, count = 0](bool) mutable {
            settlements = ++count;
            closedDuringSettlement = !test::requireValue(dialog.isOpen());
        }));
    Result disabled;
    check(bool(opener.focus()) && bool(opener.onBlur([&] { disabled = initial.enable(false); })),
          "start with a focused opener that disables the dialog initial component");
    const auto result = dialog.open(opener);
    check(disabled && result.status == Status::disabled && !test::requireValue(dialog.isOpen()) && settlements == 0,
          "blur that disables initial focus leaves the dialog closed");
    check(bool(opener.onBlur({})) && bool(initial.enable(true)), "restore initial focus eligibility");
    check(bool(dialog.open()) && bool(dialog.settle(false)) && closedDuringSettlement && settlements == 1 &&
          bool(dialog.open()) && bool(dialog.settle(false)) && settlements == 2,
          "settlement sees the closed dialog and retains callback state across openings");
}


void stopDuringDialogSettlementSuppressesResult() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const auto initial = test::requireValue(ui.addTextField({.id="initial"}));
    const auto fallback = test::requireValue(ui.addButton({.id="fallback"}));
    int deliveries = 0;
    const auto dialog = test::requireValue(ui.addDialog("dialog", {initial}, initial, fallback,
        [&](bool) { ++deliveries; }));
    check(bool(initial.onBlur([] { throw std::runtime_error("dialog blur stopped the UI"); })) &&
          bool(dialog.open()) && test::requireValue(dialog.isOpen()), "open the dialog before stopping on blur");
    const auto result = dialog.settle(false);
    check(ui.stopReason() && ui.stopReason()->message == "dialog blur stopped the UI", "retain the first stop reason");
    check(result.status == Status::failed && deliveries == 0, "stopping during focus restoration suppresses the result callback");
}

int main() {
    const test::Case cases[] = {
        {"navigation", exercise},
        {"blur disables the destination", blurDisablesDestination},
        {"page callback replaces itself", pageCallbackReplacesItself},
        {"dialog blur disables initial focus", dialogBlurDisablesInitialFocus},
        {"stop during dialog settlement suppresses result", stopDuringDialogSettlementSuppressesResult},
    };
    return test::run("navigation", cases);
}
