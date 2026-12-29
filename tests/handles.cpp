// What every typed handle kind promises alike (#94), checked through the public API by one list of all handle kinds
// (`kinds` below) and generic drivers over it:
//   - lifetime: once the Ui is gone, every operation of every handle answers notFound with that operation's text of
//     today; a removed button's handle does the same while the Ui lives on.
//   - equality: two handles are equal when they control the same thing now. Two default (empty) handles are equal and
//     differ from every real one; a recreated button differs from the removed one; the same id in another Ui differs.
//     Handles of different kinds do not compare at all (a compile error, checked with static_assert).
// A new handle kind is one more World member, one more entry in `kinds` (with every public operation it has) and one
// more type in handleKinds::All (examples/consumer/handle_kinds.hpp, shared with the consumer example).
#include "isoduo/core.hpp"
#include "isoduo/semantics.hpp"
#include "check.hpp"
#include "component_store.hpp"
#include "utf.hpp"
#include "../examples/consumer/handle_kinds.hpp"
#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
using namespace isoduo;
using test::check;

// Every handle kind, for the compile-time checks: the one list the consumer example asserts too.
using HandleTypes = handleKinds::All;
template <class T, class... H> constexpr bool listed(std::tuple<H...>*) { return (std::is_same_v<T, H> || ...); }
template <class... A> constexpr bool everyAlternativeListed(std::variant<std::monostate, A...>*) {
    return (listed<A>(static_cast<HandleTypes*>(nullptr)) && ...);
}
// What a handle holds stays private: neither its user nor a class derived from it reaches the Ui, lifetime or id.
template <class H> struct Derived : H {
    static constexpr bool seesState() {
        return requires(const Derived& d) { d.ui_; } || requires(const Derived& d) { d.lifetime_; } || requires(const Derived& d) { d.id_; };
    }
};
template <class H> concept ExposesState = requires(const H& h) { h.ui_; } || requires(const H& h) { h.lifetime_; } || requires(const H& h) { h.id_; };
template <class... H> constexpr bool statePrivate(std::tuple<H...>*) { return ((!ExposesState<H> && !Derived<H>::seesState()) && ...); }

static_assert(std::tuple_size_v<HandleTypes> == 15);
static_assert(everyAlternativeListed(static_cast<ComponentHandle*>(nullptr)));
static_assert(handleKinds::equalityHolds, "decisions 2 and 4: every handle kind has operator==, and different kinds never compare");
// The shared predicate does fail a list with a kind that compares across kinds, or one without ==, so it is not vacuous.
struct WithoutEquality {};
static_assert(!handleKinds::compareWithinTheirKindOnly(static_cast<std::tuple<int, long>*>(nullptr)) &&
              !handleKinds::compareWithinTheirKindOnly(static_cast<std::tuple<TextFieldHandle, WithoutEquality>*>(nullptr)));
static_assert(handleKinds::constructionHolds, "a user makes only empty handles");
struct OpenConstruction { OpenConstruction() = default; OpenConstruction(detail::UiState*, std::weak_ptr<void>, std::string) {} };
static_assert(!handleKinds::madeOnlyByTheFramework(static_cast<std::tuple<OpenConstruction>*>(nullptr)));
static_assert(!std::equality_comparable_with<TextFieldHandle, CheckboxHandle>);
static_assert(!std::equality_comparable_with<TabsHandle, NavigationListHandle>);  // one implementation inside, still two kinds
static_assert(!std::equality_comparable_with<TextFieldHandle, LabelHandle>);
static_assert(std::equality_comparable<ComponentHandle> && std::equality_comparable<ConfirmField>);
static_assert(statePrivate(static_cast<HandleTypes*>(nullptr)));
// The two probes do see state that is reachable, so the check above is not vacuous.
// NOLINTNEXTLINE(readability-identifier-naming) -- Deliberately exposes the exact member being probed.
struct OpenState { void* ui_ = nullptr; };
class InheritedState { protected: int id_ = 0; };
static_assert(ExposesState<OpenState> && Derived<InheritedState>::seesState());

namespace {
std::function<std::function<void()>(std::function<void()>)> noUpdates() {
    return [](std::function<void()>) { return std::function<void()>([] {}); };
}
std::vector<OptionItem> twoOptions() { return {{{"a"}, u"Alpha", true}, {{"b"}, u"Beta", true}}; }
std::vector<TabPage> twoPages() { return {{{"a"}, u"Alpha", true, {}}, {{"b"}, u"Beta", true, {}}}; }
MenuItem command(std::string id, std::u16string label) { MenuItem item; item.id = std::move(id); item.label = std::move(label); return item; }
StyleChange bold() { StyleChange change; change.bold = true; return change; }

// One handle of every kind, all in one Ui. Every component exists and is wired as far as its kind allows, so an
// operation that answers notFound does so because the component (or the Ui) is gone, not for want of a source.
struct World {
    std::unique_ptr<Ui> ui = test::createUi();
    TextFieldHandle text;
    ButtonHandle button;
    LabelHandle label;
    CheckboxHandle checkbox;
    RadioGroupHandle radio;
    SliderHandle slider;
    DrawingAreaHandle drawingArea;
    ProgressHandle progress;
    DropdownHandle dropdown;
    TabsHandle tabs;
    NavigationListHandle navigation;
    ListHandle list;
    DialogHandle dialog;
    TooltipHandle tooltip;
    ContextMenuHandle menu;
    World() {
        auto accept = [](const auto&) { return Result{}; };
        text = made(ui->addTextField({.id = "text", .label = u"Text"}), "add_text_field");
        wired(text.connectSource({[] { return std::u16string(u"x"); }, noUpdates()}), "text.connect_source");
        wired(text.connectImmediate(accept), "text.connect_immediate");
        button = made(ui->addButton({.id = "button", .label = u"Button"}), "add_button");
        wired(button.bind([] { return Result{}; }), "button.bind");
        label = made(ui->addLabel({.id = "label", .value = u"Label"}), "add_label");
        checkbox = made(ui->addCheckbox({.id = "checkbox", .label = u"Check"}), "add_checkbox");
        wired(checkbox.connectSource({[] { return false; }, noUpdates()}), "checkbox.connect_source");
        wired(checkbox.connectImmediate(accept), "checkbox.connect_immediate");
        radio = made(ui->addRadioGroup({.id = "radio", .label = u"Radio"}, twoOptions()), "add_radio_group");
        wired(radio.connectSource({[] { return std::optional<OptionValue>{OptionValue{"a"}}; }, noUpdates()}), "radio.connect_source");
        wired(radio.connectImmediate(accept), "radio.connect_immediate");
        slider = made(ui->addSlider({.id = "slider", .label = u"Slider"}, {0, 100, 10}), "add_slider");
        wired(slider.connectSource({[] { return 20; }, noUpdates()}), "slider.connect_source");
        wired(slider.connectImmediate(accept), "slider.connect_immediate");
        drawingArea = made(ui->addDrawingArea({.id = "drawing"}), "add drawing area");
        progress = made(ui->addProgress({.id = "progress", .label = u"Progress"}), "add_progress");
        wired(progress.connectSource({[] { return 20; }, noUpdates()}), "progress.connect_source");
        dropdown = made(ui->addDropdown({.id = "dropdown", .label = u"Drop"}, twoOptions()), "add_dropdown");
        wired(dropdown.connectSource({[] { return std::optional<OptionValue>{OptionValue{"a"}}; }, noUpdates()}), "dropdown.connect_source");
        wired(dropdown.connectImmediate(accept), "dropdown.connect_immediate");
        tabs = made(ui->addTabs({.id = "tabs", .label = u"Tabs"}, twoPages()), "add_tabs");
        navigation = made(ui->addNavigationList({.id = "navigation", .label = u"Nav"}, twoPages(), {"a"}),
                          "add_navigation_list");
        list = made(ui->addList({.id = "list", .label = u"List"}, twoOptions()), "add_list");
        wired(list.connectSource({[] { return std::optional<OptionValue>{OptionValue{"a"}}; }, noUpdates()}), "list.connect_source");
        wired(list.connectImmediate([](const Change<ListHandle>&) { return Result{}; }), "list.connect_immediate");
        // The dialog has its own member and fallback, so the world's button stays free to be removed.
        auto inside = made(ui->addButton({.id = "dialog.ok", .label = u"OK"}), "add_button dialog.ok");
        auto fallback = made(ui->addButton({.id = "dialog.fallback", .label = u"Back"}), "add_button dialog.fallback");
        dialog = made(ui->addDialog("dialog", {inside}, inside, fallback, [](bool) {}), "add_dialog");
        tooltip = made(ui->addTooltip("tooltip", label, u"Tip"), "add_tooltip");
        menu = made(ui->addContextMenu(text, {command("app.one", u"One")}), "add_context_menu");
    }
private:
    // Every wiring step must succeed, so an operation that later answers notFound does so because its component or
    // the Ui is gone, not because the world was built short.
    static void wired(const Result& result, const char* step) { check(result.status == Status::ok, (std::string("World: ") + step).c_str()); }
    template <class H> static H made(const Query<H>& created, const char* step) {
        check(created.status == Status::ok && created.value.has_value(), (std::string("World: ") + step).c_str());
        return *created.value;
    }
};

using Answer = std::pair<Status, std::u16string>;
template <class R> Answer answer(const R& r) { return {r.status, r.message}; }
// One public operation of a handle, called with harmless arguments. `gone` overrides the kind's notFound text for
// the operations whose text differs today (decision 7: the texts stay exactly as they are).
struct Op {
    std::string name;
    std::function<Answer()> run;
    const char16_t* gone = nullptr;
};
#define ISODUO_OP(handle, call, description) Op{description, [handle] { return answer(handle.call); }}

std::vector<Op> textOps(const World& w) {
    auto h = w.text;
    return {ISODUO_OP(h, setValue(u"y"), "set_value(u\"y\")"), ISODUO_OP(h, undo(), "undo()"), ISODUO_OP(h, redo(), "redo()"), ISODUO_OP(h, select(0, 1), "select(0, 1)"), ISODUO_OP(h, copy(), "copy()"),
            ISODUO_OP(h, cut(), "cut()"), ISODUO_OP(h, paste(u"p"), "paste(u\"p\")"), ISODUO_OP(h, focus(), "focus()"), ISODUO_OP(h, onBlur([] {}), "on_blur([] {})"), ISODUO_OP(h, setError(u"e"), "set_error(u\"e\")"),
            ISODUO_OP(h, resetToSource(), "reset_to_source()"), ISODUO_OP(h, enable(true), "enable(true)"), ISODUO_OP(h, readOnly(false), "read_only(false)"),
            ISODUO_OP(h, setVisibleLines(2), "set_visible_lines(2)"), ISODUO_OP(h, visibleLines(), "visible_lines()"), ISODUO_OP(h, setScrollLine(0), "set_scroll_line(0)"), ISODUO_OP(h, scrollLine(), "scroll_line()"),
            ISODUO_OP(h, setTextAlign(TextAlign::center), "set_text_align(TextAlign::center)"), ISODUO_OP(h, textAlign(), "text_align()"),
            ISODUO_OP(h, setJustifyMethod(JustifyMethod::spaces), "set_justify_method(JustifyMethod::spaces)"), ISODUO_OP(h, justifyMethod(), "justify_method()"),
            ISODUO_OP(h, setLineSpacing(1.5), "set_line_spacing(1.5)"), ISODUO_OP(h, lineSpacing(), "line_spacing()"), ISODUO_OP(h, setParagraphSpacing(4), "set_paragraph_spacing(4)"), ISODUO_OP(h, paragraphSpacing(), "paragraph_spacing()"),
            ISODUO_OP(h, setWordSegmentation(WordSegmentation::scriptRun), "set_word_segmentation(WordSegmentation::script_run)"), ISODUO_OP(h, wordSegmentation(), "word_segmentation()"),
            ISODUO_OP(h, wordSegmentationInUse(), "word_segmentation_in_use()"), ISODUO_OP(h, wordAt(0), "word_at(0)"), ISODUO_OP(h, paragraphAt(0), "paragraph_at(0)"),
            ISODUO_OP(h, nextWordStop(0), "next_word_stop(0)"), ISODUO_OP(h, previousWordStop(0), "previous_word_stop(0)"), ISODUO_OP(h, selectWord(0), "select_word(0)"), ISODUO_OP(h, selectParagraph(0), "select_paragraph(0)"),
            ISODUO_OP(h, doubleClick(0), "double_click(0)"), ISODUO_OP(h, tripleClick(0), "triple_click(0)"),
            ISODUO_OP(h, connectSource({[] { return std::u16string(); }, noUpdates()}), "connect_source({[] { return std::u16string(); }, no_updates()})"),
            ISODUO_OP(h, connectImmediate([](const Change<TextFieldHandle>&) { return Result{}; }), "connect_immediate([](const Change<TextFieldHandle>&) { return Result{}; })"),
            ISODUO_OP(h, connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; }), "connect_confirmed([](const Change<TextFieldHandle>&) { return Result{}; })"),
            ISODUO_OP(h, connectRichSource({[] { return RichText{}; }, noUpdates()}), "connect_rich_source({[] { return RichText{}; }, no_updates()})"),
            ISODUO_OP(h, connectRichImmediate([](const Change<TextFieldHandle, RichText>&) { return Result{}; }), "connect_rich_immediate([](const Change<TextFieldHandle, RichText>&) { return Result{}; })"),
            ISODUO_OP(h, connectRichConfirmed([](const Change<TextFieldHandle, RichText>&) { return Result{}; }), "connect_rich_confirmed([](const Change<TextFieldHandle, RichText>&) { return Result{}; })"),
            ISODUO_OP(h, setRichValue(RichText{u"r", {}}), "set_rich_value(RichText{u\"r\", {}})"), ISODUO_OP(h, richValue(), "rich_value()"), ISODUO_OP(h, setStyle(0, 1, bold()), "set_style(0, 1, bold())"),
            ISODUO_OP(h, toggleStyle(StyleAttribute::bold), "toggle_style(StyleAttribute::bold)"), ISODUO_OP(h, applyStyle(bold()), "apply_style(bold())"),
            ISODUO_OP(h, typingStyle(), "typing_style()"), ISODUO_OP(h, setTypingStyle(TextStyle{}), "set_typing_style(TextStyle{})"), ISODUO_OP(h, setColors({}), "set_colors({})"), ISODUO_OP(h, colors(), "colors()"),
            ISODUO_OP(h, confirm(), "confirm()"), ISODUO_OP(h, sourceConflict(), "source_conflict()"), ISODUO_OP(h, useLatest(), "use_latest()"), ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, describe(), "describe()"), ISODUO_OP(h, draft(), "draft()")};
}
std::vector<Op> buttonOps(const World& w) {
    auto h = w.button;
    return {ISODUO_OP(h, invoke(), "invoke()"), ISODUO_OP(h, focus(), "focus()"), ISODUO_OP(h, bind([] { return Result{}; }), "bind([] { return Result{}; })"), ISODUO_OP(h, enable(true), "enable(true)"),
            ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, executing(), "executing()"), ISODUO_OP(h, describe(), "describe()")};
}
std::vector<Op> labelOps(const World& w) {
    auto h = w.label;
    return {ISODUO_OP(h, connectSource([] { return std::u16string(u"l"); }), "connect_source([] { return std::u16string(u\"l\"); })"),
            ISODUO_OP(h, setTextAlign(TextAlign::distribute), "set_text_align(TextAlign::distribute)"), ISODUO_OP(h, textAlign(), "text_align()"),
            ISODUO_OP(h, setJustifyMethod(JustifyMethod::perCharacter), "set_justify_method(JustifyMethod::per_character)"), ISODUO_OP(h, justifyMethod(), "justify_method()"),
            ISODUO_OP(h, setLineSpacing(2.0), "set_line_spacing(2.0)"), ISODUO_OP(h, lineSpacing(), "line_spacing()"), ISODUO_OP(h, setParagraphSpacing(8), "set_paragraph_spacing(8)"), ISODUO_OP(h, paragraphSpacing(), "paragraph_spacing()"),
            ISODUO_OP(h, setWritingMode(WritingMode::vertical), "set_writing_mode(WritingMode::vertical)"), ISODUO_OP(h, writingMode(), "writing_mode()"),
            ISODUO_OP(h, setVerticalDigits(2), "set_vertical_digits(2)"), ISODUO_OP(h, verticalDigits(), "vertical_digits()"), ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, describe(), "describe()")};
}
std::vector<Op> checkboxOps(const World& w) {
    auto h = w.checkbox;
    return {ISODUO_OP(h, toggle(), "toggle()"), ISODUO_OP(h, useLatest(), "use_latest()"), ISODUO_OP(h, focus(), "focus()"), ISODUO_OP(h, enable(true), "enable(true)"),
            ISODUO_OP(h, connectSource({[] { return true; }, noUpdates()}), "connect_source({[] { return true; }, no_updates()})"),
            ISODUO_OP(h, connectImmediate([](const Change<CheckboxHandle>&) { return Result{}; }), "connect_immediate([](const Change<CheckboxHandle>&) { return Result{}; })"),
            ISODUO_OP(h, connectConfirmed([](const Change<CheckboxHandle>&) { return Result{}; }), "connect_confirmed([](const Change<CheckboxHandle>&) { return Result{}; })"),
            ISODUO_OP(h, confirm(), "confirm()"), ISODUO_OP(h, draft(), "draft()"), ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, describe(), "describe()")};
}
std::vector<Op> radioOps(const World& w) {
    auto h = w.radio;
    return {ISODUO_OP(h, select({"b"}), "select({\"b\"})"), ISODUO_OP(h, useLatest(), "use_latest()"), ISODUO_OP(h, focus(), "focus()"), ISODUO_OP(h, enable(true), "enable(true)"),
            ISODUO_OP(h, enableOption({"b"}, false), "enable_option({\"b\"}, false)"),
            ISODUO_OP(h, connectSource({[] { return std::optional<OptionValue>{}; }, noUpdates()}), "connect_source({[] { return std::optional<OptionValue>{}; }, no_updates()})"),
            ISODUO_OP(h, connectImmediate([](const Change<RadioGroupHandle>&) { return Result{}; }), "connect_immediate([](const Change<RadioGroupHandle>&) { return Result{}; })"),
            ISODUO_OP(h, connectConfirmed([](const Change<RadioGroupHandle>&) { return Result{}; }), "connect_confirmed([](const Change<RadioGroupHandle>&) { return Result{}; })"),
            ISODUO_OP(h, confirm(), "confirm()"), ISODUO_OP(h, draft(), "draft()"), ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, describe(), "describe()")};
}
std::vector<Op> sliderOps(const World& w) {
    auto h = w.slider;
    return {ISODUO_OP(h, onBlur([] {}), "on_blur([] {})"), ISODUO_OP(h, setValue(30), "set_value(30)"), ISODUO_OP(h, useLatest(), "use_latest()"), ISODUO_OP(h, focus(), "focus()"), ISODUO_OP(h, enable(true), "enable(true)"),
            ISODUO_OP(h, connectSource({[] { return 40; }, noUpdates()}), "connect_source({[] { return 40; }, no_updates()})"),
            ISODUO_OP(h, connectImmediate([](const Change<SliderHandle>&) { return Result{}; }), "connect_immediate([](const Change<SliderHandle>&) { return Result{}; })"),
            ISODUO_OP(h, connectConfirmed([](const Change<SliderHandle>&) { return Result{}; }), "connect_confirmed([](const Change<SliderHandle>&) { return Result{}; })"),
            ISODUO_OP(h, confirm(), "confirm()"), ISODUO_OP(h, draft(), "draft()"), ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, describe(), "describe()")};
}
std::vector<Op> drawingAreaOps(const World& w) {
    auto h = w.drawingArea;
    return std::vector<Op>{ISODUO_OP(h, remove(), "remove"), ISODUO_OP(h, enable(true), "enable"),
        ISODUO_OP(h, content(), "content"), ISODUO_OP(h, describe(), "describe"),
        ISODUO_OP(h, requestRedraw(), "requestRedraw"), ISODUO_OP(h, onDraw({}), "onDraw")};
}
std::vector<Op> progressOps(const World& w) {
    auto h = w.progress;
    return {ISODUO_OP(h, connectSource({[] { return 50; }, noUpdates()}), "connect_source({[] { return 50; }, no_updates()})"), ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, describe(), "describe()")};
}
std::vector<Op> dropdownOps(const World& w) {
    auto h = w.dropdown;
    return {ISODUO_OP(h, open(), "open()"), ISODUO_OP(h, cancel(), "cancel()"), ISODUO_OP(h, select({"b"}), "select({\"b\"})"), ISODUO_OP(h, setItems(twoOptions()), "set_items(two_options())"),
            ISODUO_OP(h, useLatest(), "use_latest()"), ISODUO_OP(h, focus(), "focus()"), ISODUO_OP(h, enable(true), "enable(true)"),
            ISODUO_OP(h, connectSource({[] { return std::optional<OptionValue>{}; }, noUpdates()}), "connect_source({[] { return std::optional<OptionValue>{}; }, no_updates()})"),
            ISODUO_OP(h, connectImmediate([](const Change<DropdownHandle>&) { return Result{}; }), "connect_immediate([](const Change<DropdownHandle>&) { return Result{}; })"),
            ISODUO_OP(h, connectConfirmed([](const Change<DropdownHandle>&) { return Result{}; }), "connect_confirmed([](const Change<DropdownHandle>&) { return Result{}; })"),
            ISODUO_OP(h, confirm(), "confirm()"), ISODUO_OP(h, draft(), "draft()"), ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, describe(), "describe()")};
}
std::vector<Op> tabsOps(const World& w) {
    auto h = w.tabs;
    return {ISODUO_OP(h, activate({"b"}), "activate({\"b\"})"), ISODUO_OP(h, enablePage({"b"}, false), "enable_page({\"b\"}, false)"), ISODUO_OP(h, addMember({"a"}, ComponentHandle{}), "add_member({\"a\"}, ComponentHandle{})"),
            ISODUO_OP(h, focus(), "focus()"), ISODUO_OP(h, active(), "active()"), ISODUO_OP(h, describe(), "describe()"), ISODUO_OP(h, onPageChange([](OptionValue, OptionValue) {}), "on_page_change([](OptionValue, OptionValue) {})")};
}
std::vector<Op> navigationOps(const World& w) {
    auto h = w.navigation;
    return {ISODUO_OP(h, select({"b"}), "select({\"b\"})"), ISODUO_OP(h, enablePage({"b"}, false), "enable_page({\"b\"}, false)"), ISODUO_OP(h, addMember({"a"}, ComponentHandle{}), "add_member({\"a\"}, ComponentHandle{})"),
            ISODUO_OP(h, focus(), "focus()"), ISODUO_OP(h, selected(), "selected()"), ISODUO_OP(h, describe(), "describe()"), ISODUO_OP(h, onPageChange([](OptionValue, OptionValue) {}), "on_page_change([](OptionValue, OptionValue) {})")};
}
std::vector<Op> listOps(const World& w) {
    auto h = w.list;
    auto focusRow = ISODUO_OP(h, focus(OptionValue{"a"}), "focus(OptionValue{\"a\"})");
    focusRow.gone = u"";  // this one operation of today answers notFound without text
    return {ISODUO_OP(h, select({"b"}), "select({\"b\"})"), ISODUO_OP(h, setItems(twoOptions()), "set_items(two_options())"), ISODUO_OP(h, focus(), "focus()"), std::move(focusRow),
            ISODUO_OP(h, enable(true), "enable(true)"), ISODUO_OP(h, connectSource({[] { return std::optional<OptionValue>{}; }, noUpdates()}), "connect_source({[] { return std::optional<OptionValue>{}; }, no_updates()})"),
            ISODUO_OP(h, connectImmediate([](const Change<ListHandle>&) { return Result{}; }), "connect_immediate([](const Change<ListHandle>&) { return Result{}; })"), ISODUO_OP(h, remove(), "remove()"), ISODUO_OP(h, describe(), "describe()")};
}
std::vector<Op> dialogOps(const World& w) {
    auto h = w.dialog;
    const ComponentHandle opener{w.text};  // a real opener, so the live call is not refused for want of one
    return {Op{"open(opener)", [h, opener] { return answer(h.open(opener)); }}, ISODUO_OP(h, open(), "open()"), ISODUO_OP(h, settle(true), "settle(true)"), ISODUO_OP(h, isOpen(), "is_open()")};
}
std::vector<Op> tooltipOps(const World& w) {
    auto h = w.tooltip;
    return {ISODUO_OP(h, visible(), "visible()")};
}
std::vector<Op> menuOps(const World& w) {
    auto h = w.menu;
    return {ISODUO_OP(h, setMode(MenuMode::replace), "set_mode(MenuMode::replace)"), ISODUO_OP(h, setItems({}), "set_items({})"), ISODUO_OP(h, addItem(command("app.two", u"Two")), "add_item(command(\"app.two\", u\"Two\"))"),
            ISODUO_OP(h, removeItem("app.one"), "remove_item(\"app.one\")"), ISODUO_OP(h, updateItem(command("app.one", u"Uno")), "update_item(command(\"app.one\", u\"Uno\"))"),
            ISODUO_OP(h, enableItem("app.one", false), "enable_item(\"app.one\", false)"), ISODUO_OP(h, items(), "items()")};
}
#undef ISODUO_OP

// The one list of handle kinds. `gone` is the notFound text the kind's operations give today once the Ui is gone.
// The comparisons are filled in from the World member, so a kind is listed once and every driver sees it.
struct HandleKind {
    const char* name;
    const char16_t* gone;
    Result (*remove)(World&); // null for handle kinds outside owner removal
    std::vector<Op> (*operations)(const World&);
    bool (*equal)(const World&, const World&);  // the kind's handle in one world == the one in the other
    bool (*copiesEqual)(const World&);         // a copy-constructed and a copy-assigned handle == the world's
    bool (*emptyEquals)(const World&);         // a default handle of the kind == the world's
    bool (*emptiesEqual)();                    // two default handles of the kind are equal
};
template <auto member> HandleKind kind(const char* name, const char16_t* gone, std::vector<Op> (*operations)(const World&)) {
    using H = std::remove_cvref_t<decltype(std::declval<World&>().*member)>;
    Result (*remove)(World&) = nullptr;
    if constexpr (requires(H h) { h.remove(); }) remove = [](World& w) { return (w.*member).remove(); };
    return {name, gone, remove, operations,
            [](const World& a, const World& b) { return a.*member == b.*member; },
            [](const World& w) {
                const H constructed(w.*member);
                H assigned;
                assigned = w.*member;
                return constructed == w.*member && w.*member == constructed && assigned == w.*member && assigned == constructed;
            },
            [](const World& w) { return H{} == w.*member; },
            [] { return H{} == H{}; }};
}
const std::vector<HandleKind>& kinds() {
    static const std::vector<HandleKind> list{
        kind<&World::text>("TextFieldHandle", u"Component no longer exists", textOps),
        kind<&World::button>("ButtonHandle", u"Component no longer exists", buttonOps),
        kind<&World::label>("LabelHandle", u"Component no longer exists", labelOps),
        kind<&World::checkbox>("CheckboxHandle", u"Component no longer exists", checkboxOps),
        kind<&World::radio>("RadioGroupHandle", u"Component no longer exists", radioOps),
        kind<&World::slider>("SliderHandle", u"Component no longer exists", sliderOps),
        kind<&World::drawingArea>("DrawingAreaHandle", u"Component no longer exists", drawingAreaOps),
        kind<&World::progress>("ProgressHandle", u"Component no longer exists", progressOps),
        kind<&World::dropdown>("DropdownHandle", u"Component no longer exists", dropdownOps),
        kind<&World::tabs>("TabsHandle", u"Component no longer exists", tabsOps),
        kind<&World::navigation>("NavigationListHandle", u"Component no longer exists", navigationOps),
        kind<&World::list>("ListHandle", u"Component no longer exists", listOps),
        kind<&World::dialog>("DialogHandle", u"UI no longer exists", dialogOps),
        kind<&World::tooltip>("TooltipHandle", u"UI no longer exists", tooltipOps),
        kind<&World::menu>("ContextMenuHandle", u"Component no longer exists", menuOps),
    };
    return list;
}
// The generic lifetime driver: each operation answers notFound with its text of today.
void expectGone(const HandleKind& kind, const std::vector<Op>& operations) {
    for (const auto& op : operations) {
        const auto [status, message] = op.run();
        const std::u16string want = op.gone ? op.gone : kind.gone;
        const auto what = std::string(kind.name) + "::" + op.name + " answers not_found \"" + isoduo::detail::utf8FromUtf16(want) + "\", got status " +
                          std::to_string(static_cast<int>(status)) + " \"" + isoduo::detail::utf8FromUtf16(message) + "\"";
        check(status == Status::notFound && message == want, what.c_str());
    }
}

// The live baseline the lifetime drivers stand on: while the component and its Ui exist, no listed operation answers
// notFound, so a handle that always answered notFound fails here. Each operation runs in a World of its own, as some
// change what follows them (a button's remove, a menu's setItems).
void expectLive(const HandleKind& kind) {
    const auto count = kind.operations(World{}).size();
    for (std::size_t i = 0; i < count; ++i) {
        World world;
        const auto op = kind.operations(world)[i];
        const auto [status, message] = op.run();
        const auto what = std::string(kind.name) + "::" + op.name + " works while its component lives, got status " +
                          std::to_string(static_cast<int>(status)) + " \"" + isoduo::detail::utf8FromUtf16(message) + "\"";
        check(status != Status::notFound, what.c_str());
    }
}

void listCoversEveryKind() {
    check(kinds().size() == std::tuple_size_v<HandleTypes>, "the list names all handle kinds");
    // Every component handle alternative is in the list (the remaining three are DialogHandle, TooltipHandle, ContextMenuHandle).
    check(std::variant_size_v<ComponentHandle> - 1 + 3 == kinds().size(), "component handles plus dialog, tooltip and menu");
    for (const auto& kind : kinds()) {
        World world;
        check(!kind.operations(world).empty(), "every kind lists its operations");
    }
}

void everyOperationAfterTheUiEndsIsNotFound() {
    for (const auto& kind : kinds()) expectLive(kind);
    World world;
    std::vector<std::vector<Op>> operations;
    for (const auto& kind : kinds()) operations.push_back(kind.operations(world));
    world.ui.reset();
    for (std::size_t i = 0; i < kinds().size(); ++i) expectGone(kinds()[i], operations[i]);
}

void everyOperationOfARemovedComponentIsNotFound() {
    for (const auto& kind : kinds()) {
        if (!kind.remove) continue;
        expectLive(kind);
        World world;
        auto operations = kind.operations(world);
        auto trigger = world.ui->addButton({.id = "remove.trigger", .label = u"Remove"}).value.value();
        trigger.bind([&] {
            check(kind.remove(world).status == Status::ok, "Removal is accepted");
            expectGone(kind, operations);
            return Result{};
        });
        check(bool(trigger.invoke()), "Every operation refuses a pending component inside the current callback");
        expectGone(kind, operations);
    }
}

void expect(bool condition, const HandleKind& kind, const char* expectation) {
    const auto text = std::string(kind.name) + ": " + expectation;
    check(condition, text.c_str());
}

void emptyHandlesEqualEachOtherAndNoRealOne() {
    World world;
    for (const auto& kind : kinds()) {
        expect(kind.emptiesEqual(), kind, "two default handles are equal");
        expect(!kind.emptyEquals(world), kind, "a default handle differs from a real one");
    }
}

void aHandleEqualsItsCopy() {
    World world;
    for (const auto& kind : kinds()) expect(kind.copiesEqual(world), kind, "a handle equals its copies");
}

void theSameIdInAnotherUiDiffers() {
    World one, other;
    for (const auto& kind : kinds()) expect(!kind.equal(one, other), kind, "the same id in another Ui is another handle");
}

void aHandleTheFrameworkHandsBackEqualsTheOneFromCreation() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto checkbox = ui.addCheckbox({.id = "check", .label = u"Check"}).value.value();
    checkbox.connectSource({[] { return false; }, noUpdates()});
    std::optional<CheckboxHandle> written;
    checkbox.connectImmediate([&](const Change<CheckboxHandle>& change) { written = change.field; return Result{}; });
    check(checkbox.toggle().status == Status::ok && written, "the write ran");
    check(*written == checkbox, "the change names the same checkbox");
    check(ComponentHandle{*written} == ComponentHandle{checkbox}, "and so does a component handle of it");
    check(ConfirmField{*written} == ConfirmField{checkbox}, "and a confirmation field of it");
    check(!(ComponentHandle{checkbox} == ComponentHandle{}), "an empty component handle is no checkbox");
}

void aRecreatedButtonIsAnotherHandle() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto otherUi = test::createUi();
    auto other = test::requireValue(otherUi->addButton({.id = "save", .label = u"Other save"}));
    auto old = ui.addButton({.id = "save", .label = u"Save"}).value.value();
    check(old.remove().status == Status::ok, "the button is removed");
    auto recreated = ui.addButton({.id = "save", .label = u"New save"}).value.value();
    check(!(old == recreated) && old != recreated, "the recreated button is not the removed one");
    int replacementCalls = 0, otherCalls = 0;
    check(bool(recreated.bind([&] { ++replacementCalls; return Result{}; })) &&
          bool(other.bind([&] { ++otherCalls; return Result{}; })), "Bind both live buttons");
    check(old.invoke().status == Status::notFound, "the old handle still controls nothing");
    check(replacementCalls == 0 && otherCalls == 0, "The retired handle invokes neither live button");
    check(bool(recreated.invoke()) && replacementCalls == 1 && otherCalls == 0,
          "The replacement invokes only the command in its own UI");
    check(bool(other.invoke()) && replacementCalls == 1 && otherCalls == 1,
          "The other UI still invokes its own command");
    check(test::requireValue(ui.semantics().get({"save"})).name == u"New save" &&
          test::requireValue(otherUi->semantics().get({"save"})).name == u"Other save",
          "Fresh identifier queries resolve independently in each UI");
    check(recreated.focus().status == Status::ok, "the new one controls the new button");
    check(ComponentHandle{old} != ComponentHandle{recreated}, "as component handles too");
}

void componentStoreKeepsSurvivorAddresses() {
    using detail::Component;
    detail::ComponentStore store({Component{ComponentKind::label, {.id = "first"}},
                                  Component{ComponentKind::label, {.id = "survivor"}}});
    const auto address = reinterpret_cast<std::uintptr_t>(store.find("survivor"));
    for (int index = 0; index < 128; ++index)
        store.insert(Component{ComponentKind::label, {.id = std::to_string(index)}});
    test::check(reinterpret_cast<std::uintptr_t>(store.find("survivor")) == address,
                "Growing the store preserves a surviving record's address");
    store.retire("first");
    test::check(reinterpret_cast<std::uintptr_t>(store.find("survivor")) == address,
                "Removing an earlier declaration preserves a surviving record's address");

    for (int index = 0; index < 3; ++index) {
        store.retire("0");
        test::check(store.find("0") == nullptr, "Retirement removes the record from lookup");
        store.insert(Component{ComponentKind::label, {.id = "0"}});
        std::vector<Id> ids;
        store.readInOrder([&](const Component& component) { ids.push_back(component.id); });
        test::check(ids.size() == store.size() && ids.front() == "survivor" && ids.back() == "0" &&
                        std::count(ids.begin(), ids.end(), "0") == 1,
                    "Reusing an ID adds exactly one order entry at the end");
    }
}

void sourceReadGrowthKeepsHandlesAndDeclarationOrder() {
    auto owner = test::createUi(); auto& ui = *owner;
    const auto field = test::requireValue(ui.addTextField({.id = "target", .label = u"Fallback"}));
    const auto name = test::requireValue(ui.addLabel(
        {.id = "z-name", .value = u"Name", .target = "target", .labelKind = LabelKind::name}));
    const auto first = test::requireValue(ui.addLabel(
        {.id = "z-description", .value = u"First", .target = "target", .labelKind = LabelKind::description}));
    const auto second = test::requireValue(ui.addLabel(
        {.id = "a-description", .value = u"Second", .target = "target", .labelKind = LabelKind::description}));
    bool grow = false;
    std::vector<NodeRef> children{{"target"}, {"z-name"}, {"z-description"}, {"a-description"}};
    check(bool(name.connectSource([&] {
        if (std::exchange(grow, false)) {
            for (int index = 0; index < 64; ++index) {
                auto id = "added-" + std::to_string(64 - index);
                if (index == 0)
                    test::requireValue(ui.addLabel(
                        {.id = id, .value = u"Added", .target = "target", .labelKind = LabelKind::description}));
                else
                    test::requireValue(ui.addButton({.id = id}));
                children.push_back({std::move(id)});
            }
        }
        return std::u16string(u"Name from source");
    })), "Connect the name label source");

    const auto target = test::requireValue(ui.semantics().get({"target"}));
    grow = true;
    const auto after = test::requireValue(ui.semantics().get({"target"}));
    check(children.size() == 68 && after.name == u"Name from source" && after.instance == target.instance,
          "Reading the name grows the UI and still describes the original target");
    check(after.labelledBy == std::vector<NodeRef>{{"z-name"}} &&
          after.describedBy == std::vector<NodeRef>{{"z-description"}, {"a-description"}},
          "Labels retain their original traversal membership and declaration order");
    check(test::requireValue(ui.semantics().get({"target"})).describedBy ==
              std::vector<NodeRef>{{"z-description"}, {"a-description"}, {"added-64"}},
          "The next traversal includes the label added during the previous read");
    check(test::requireValue(ui.semantics().children({})) == children, "Root children retain declaration order");
    check(test::requireValue(field.describe()).name == u"Name from source" &&
          test::requireValue(first.describe()).value == u"First" &&
          test::requireValue(second.describe()).value == u"Second",
          "Surviving handles still address their original instances");
}

// A context menu handle names its target (same Ui, same id): a menu attached again to a recreated target is the same
// menu handle, as the old handle controls the new attachment today.
void aMenuAttachedAgainIsTheSameHandle() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto target = ui.addButton({.id = "target", .label = u"Target"}).value.value();
    auto old = ui.addContextMenu(target, {command("app.one", u"One")}).value.value();
    check(target.remove().status == Status::ok, "the target is removed");
    check(old.items().status == Status::notFound, "the old menu is gone with it");
    auto recreated = ui.addButton({.id = "target", .label = u"Target"}).value.value();
    auto again = ui.addContextMenu(recreated, {command("app.two", u"Two")}).value.value();
    check(old == again, "the menu attached again to the same id is the same handle");
    auto items = old.items();
    check(items && test::requireValue(items).size() == 1 && test::requireValue(items).front().id == "app.two", "and the old handle controls the new attachment");
}

// A tooltip handle lives as long as its source component: a tooltip on a recreated button is not reached through the
// old handle (it answers notFound today), so the two handles do not control the same thing and are not equal.
void aTooltipOnARecreatedButtonIsAnotherHandle() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto source = ui.addButton({.id = "source", .label = u"Source"}).value.value();
    auto old = ui.addTooltip("tip", source, u"Tip").value.value();
    check(source.remove().status == Status::ok, "the source is removed");
    auto recreated = ui.addButton({.id = "source", .label = u"Source"}).value.value();
    auto again = ui.addTooltip("tip", recreated, u"Tip").value.value();
    auto stale = old.visible();
    check(stale.status == Status::notFound && stale.message == u"UI no longer exists", "the old handle controls nothing");
    check(again.visible().status == Status::ok, "the new one controls the new tooltip");
    check(!(old == again), "so they are different handles");
}
}

int main() {
    static constexpr test::Case cases[]{
        {"the list covers every handle kind", listCoversEveryKind},
        {"every operation of every handle answers not_found after the Ui ends", everyOperationAfterTheUiEndsIsNotFound},
        {"every operation of a removed component's handle answers not_found", everyOperationOfARemovedComponentIsNotFound},
        {"default handles equal each other and no real handle", emptyHandlesEqualEachOtherAndNoRealOne},
        {"a handle equals its copy", aHandleEqualsItsCopy},
        {"the same id in another Ui is another handle", theSameIdInAnotherUiDiffers},
        {"a handle handed back by the framework equals the one from creation", aHandleTheFrameworkHandsBackEqualsTheOneFromCreation},
        {"a recreated button is another handle", aRecreatedButtonIsAnotherHandle},
        {"source read growth keeps handles and declaration order", sourceReadGrowthKeepsHandlesAndDeclarationOrder},
        {"component store keeps survivor addresses", componentStoreKeepsSurvivorAddresses},
        {"a menu attached again to the same target is the same handle", aMenuAttachedAgainIsTheSameHandle},
        {"a tooltip on a recreated button is another handle", aTooltipOnARecreatedButtonIsAnotherHandle},
    };
    return test::run("handles", cases);
}
