#include <gtest/gtest.h>
// Component types are told apart only by what the registry says about them (#93). This suite pins what a built-in
// type does today (key policy, semantic roles, verbs, debug names) through public seams, and runs a
// registered test-only type through the same dispatch points. `--print` writes the observed tables instead of checking them.
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include "core_internal.hpp"
#include "component_type.hpp"
#include "components/checkbox_state.hpp"
#include "components/drawing_area.hpp"
#include "components/pages.hpp"
#include "components/text_field_state.hpp"
#include "test_probe.hpp"
#include "fake_measure.hpp"
#include "check.hpp"
#include <algorithm>
#include <concepts>
#include <cstring>
#include <iterator>
#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <sstream>
using namespace isoduo;
using test::check;
using test::CallingMeasure;

namespace {
bool printing = false;

Source<std::u16string> textSource(std::shared_ptr<std::u16string> value) {
    return {[value] { return *value; }, [](std::function<void()>) { return std::function<void()>([] {}); }};
}
Source<bool> boolSource() {
    return {[] { return false; }, [](std::function<void()>) { return std::function<void()>([] {}); }};
}
Source<int> numericSource() {
    return {[] { return 20; }, [](std::function<void()>) { return std::function<void()>([] {}); }};
}
Source<std::optional<OptionValue>> optionSource() {
    return {[] { return std::optional<OptionValue>{OptionValue{"a"}}; }, [](std::function<void()>) { return std::function<void()>([] {}); }};
}
std::vector<OptionItem> twoOptions() { return {{{"a"}, u"Alpha", true}, {{"b"}, u"Beta", true}}; }
std::vector<TabPage> twoPages() { return {{{"a"}, u"Alpha", true, {}}, {{"b"}, u"Beta", true, {}}}; }

// One component of every built-in type, wired as far as its type allows (a source and an immediate write).
struct Everything {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    std::shared_ptr<std::u16string> text = std::make_shared<std::u16string>(u"x");
    std::vector<std::pair<const char*, ComponentHandle>> components;
    explicit Everything(bool confirmed) {
        auto accepted = [](const auto&) { return Result{}; };
        auto textField = ui.addTextField({.id = "text", .label = u"Text"}).value.value();
        textField.connectSource(textSource(text));
        if (confirmed) textField.connectConfirmed(accepted); else textField.connectImmediate(accepted);
        components.push_back({"text", textField});
        auto button = ui.addButton({.id = "button", .label = u"Button"}).value.value();
        button.bind([] { return Result{}; });
        components.push_back({"button", button});
        components.push_back({"label", ui.addLabel({.id = "label", .value = u"Label"}).value.value()});
        auto checkbox = ui.addCheckbox({.id = "checkbox", .label = u"Check"}).value.value();
        checkbox.connectSource(boolSource());
        if (confirmed) checkbox.connectConfirmed(accepted); else checkbox.connectImmediate(accepted);
        components.push_back({"checkbox", checkbox});
        auto radio = ui.addRadioGroup({.id = "radio", .label = u"Radio"}, twoOptions()).value.value();
        radio.connectSource(optionSource());
        if (confirmed) radio.connectConfirmed(accepted); else radio.connectImmediate(accepted);
        components.push_back({"radio", radio});
        auto slider = ui.addSlider({.id = "slider", .label = u"Slider"}, {0, 100, 10}).value.value();
        slider.connectSource(numericSource());
        if (confirmed) slider.connectConfirmed(accepted); else slider.connectImmediate(accepted);
        components.push_back({"slider", slider});
        auto dropdown = ui.addDropdown({.id = "dropdown", .label = u"Drop"}, twoOptions()).value.value();
        dropdown.connectSource(optionSource());
        if (confirmed) dropdown.connectConfirmed(accepted); else dropdown.connectImmediate(accepted);
        components.push_back({"dropdown", dropdown});
        auto list = ui.addList({.id = "list", .label = u"List"}, twoOptions()).value.value();
        list.connectSource(optionSource());
        list.connectImmediate([](const Change<ListHandle>&) { return Result{}; });
        components.push_back({"list", list});
        components.push_back({"tabs", ui.addTabs({.id = "tabs", .label = u"Tabs"}, twoPages()).value.value()});
        auto progress = ui.addProgress({.id = "progress", .label = u"Progress"}).value.value();
        progress.connectSource(numericSource());
        components.push_back({"progress", progress});
        components.push_back({"navigation_list", ui.addNavigationList({.id = "navigation_list", .label = u"Nav"}, twoPages(), {"a"}).value.value()});
    }
};

// Each enumerator is named explicitly, so inserting a value into an enumeration cannot silently mislabel the tables.
template <class E> struct Named { E value; const char* name; };
template <class E, std::size_t N> std::string nameIn(const Named<E> (&names)[N], E value) {
    for (const auto& entry : names) if (entry.value == value) return entry.name;
    throw std::runtime_error("an enumerator has no name in the registry tables");
}
std::string nameOf(Role role) {
    static const Named<Role> names[] = {
        {Role::textField, "text"}, {Role::button, "button"}, {Role::label, "label"}, {Role::checkbox, "checkbox"}, {Role::radioGroup, "radio_group"},
        {Role::radioOption, "radio_option"}, {Role::slider, "slider"}, {Role::dropdown, "dropdown"}, {Role::dropdownOption, "dropdown_option"},
        {Role::list, "list"}, {Role::listItem, "list_item"}, {Role::tabs, "tabs"}, {Role::tabItem, "tab_item"}, {Role::progress, "progress"},
        {Role::dialog, "dialog"}, {Role::tooltip, "tooltip"}, {Role::menu, "menu"}, {Role::menuItem, "menu_item"}, {Role::menuSeparator, "menu_separator"}};
    return nameIn(names, role);
}
std::string nameOf(Verb verb) {
    static const Named<Verb> names[] = {
        {Verb::invoke, "invoke"}, {Verb::toggle, "toggle"}, {Verb::setValue, "set_value"}, {Verb::select, "select"}, {Verb::open, "open"},
        {Verb::cancel, "cancel"}, {Verb::focus, "focus"}, {Verb::undo, "undo"}, {Verb::redo, "redo"}, {Verb::copy, "copy"}, {Verb::cut, "cut"},
        {Verb::paste, "paste"}, {Verb::confirm, "confirm"}, {Verb::scroll, "scroll"}, {Verb::setTextAlign, "set_text_align"},
        {Verb::setLineSpacing, "set_line_spacing"}, {Verb::setParagraphSpacing, "set_paragraph_spacing"}, {Verb::contextMenu, "context_menu"},
        {Verb::setWritingMode, "set_writing_mode"}, {Verb::setVerticalDigits, "set_vertical_digits"}, {Verb::hover, "hover"},
        {Verb::setStyle, "set_style"}, {Verb::setTypingStyle, "set_typing_style"}, {Verb::setWordSegmentation, "set_word_segmentation"},
        {Verb::selectWord, "select_word"}, {Verb::selectParagraph, "select_paragraph"}, {Verb::doubleClick, "double_click"},
        {Verb::tripleClick, "triple_click"}, {Verb::setJustifyMethod, "set_justify_method"}};
    return nameIn(names, verb);
}
std::string describeNode(const NodeSnapshot& node) {
    std::ostringstream out;
    out << nameOf(node.role) << (node.selectionRequired ? " selection_required" : "") << " verbs=";
    for (auto verb : node.verbs) out << nameOf(verb) << ',';
    return out.str();
}

// The semantic layer of every built-in type: role, verbs, for the container and its first item.
std::vector<std::string> semanticTable(bool confirmed) {
    Everything all(confirmed);
    std::vector<std::string> lines;
    for (const auto& [name, handle] : all.components) {
        auto node = all.ui.semantics().get({name});
        auto semantics = detail::access(all.ui).describe(name);
        lines.push_back(std::string(name) + ": " + (node ? describeNode(test::requireValue(node)) : "none"));
        if (semantics && !semantics->items.empty()) {
            auto item = all.ui.semantics().get({name, semantics->items[0].value});
            lines.push_back(std::string(name) + "[0]: " + (item ? describeNode(test::requireValue(item)) : "none"));
        }
    }
    return lines;
}

// Which keys a focused component takes for itself: a scoped shortcut on the key fires only when the component declines it,
// so the keys listed are the ones that did not fire it. Labels and progress bars cannot hold focus, so they take every key here.
std::vector<std::string> keyTable() {
    struct Press { const char* name; KeyPress key; };
    const Press presses[] = {{"enter", {.key = Key::enter}}, {"space", {.key = Key::space}}, {"left", {.key = Key::left}}, {"right", {.key = Key::right}},
        {"up", {.key = Key::up}}, {"down", {.key = Key::down}}, {"home", {.key = Key::home}}, {"end", {.key = Key::end}},
        {"page_down", {.key = Key::pageDown}}, {"backspace", {.key = Key::backspace}}, {"ctrl+a", {.ctrl = true, .letter = u'A'}},
        {"ctrl+left", {.key = Key::left, .ctrl = true}}};
    std::vector<std::string> lines;
    Everything names(false);
    std::vector<std::pair<std::string, bool>> rows;  // a dropdown also takes the arrows while its list is open
    for (const auto& [name, unused] : names.components) rows.push_back({name, false});
    rows.push_back({"dropdown", true});
    for (const auto& [name, popup] : rows) {
        std::string line = name + (popup ? "(open):" : ":");
        for (const auto& press : presses) {
            Everything all(false);
            ComponentHandle subject;
            for (const auto& [candidate, handle] : all.components) if (name == candidate) subject = handle;
            auto sink = all.ui.addButton({.id = "sink", .label = u"Sink"}).value.value();
            int fired = 0;
            sink.bind([&] { ++fired; return Result{}; });
            Shortcut chord{.key = press.key.key, .letter = press.key.letter, .ctrl = press.key.ctrl};
            if (!all.ui.addShortcut(chord, sink, subject)) throw std::runtime_error("shortcut was not registered");
            detail::access(all.ui).focus(name);
            if (popup) std::get<DropdownHandle>(subject).open();
            detail::access(all.ui).keyDown(press.key);
            if (!fired) line += std::string(" ") + press.name;
        }
        lines.push_back(line);
    }
    return lines;
}

const std::vector<std::string> goldenKeys = {
    "text: left right home end backspace ctrl+a ctrl+left",
    "button: enter space",
    "label: enter space left right up down home end page_down backspace ctrl+a ctrl+left",
    "checkbox: enter space",
    "radio: left right up down home end ctrl+left",
    "slider: left right up down home end ctrl+left",
    "dropdown: enter space",
    "list: space left right up down home end ctrl+left",
    "tabs: enter space left right ctrl+left",
    "progress: enter space left right up down home end page_down backspace ctrl+a ctrl+left",
    "navigation_list: up down home end",
    "dropdown(open): enter space left right up down home end ctrl+left"};
const std::vector<std::string> goldenSemantics = {
    "text: text verbs=context_menu,focus,set_value,select,copy,cut,paste,set_text_align,set_justify_method,set_line_spacing,set_paragraph_spacing,set_word_segmentation,select_word,select_paragraph,double_click,triple_click,",
    "button: button verbs=focus,invoke,",
    "label: label verbs=set_writing_mode,set_vertical_digits,set_text_align,set_justify_method,set_line_spacing,set_paragraph_spacing,",
    "checkbox: checkbox verbs=focus,toggle,",
    "radio: radio_group verbs=focus,",
    "radio[0]: radio_option verbs=select,",
    "slider: slider verbs=focus,set_value,",
    "dropdown: dropdown verbs=focus,open,cancel,",
    "dropdown[0]: dropdown_option verbs=select,",
    "list: list verbs=focus,",
    "list[0]: list_item verbs=select,focus,",
    "tabs: tabs selection_required verbs=focus,",
    "tabs[0]: tab_item verbs=select,focus,",
    "progress: progress verbs=",
    "navigation_list: list selection_required verbs=focus,",
    "navigation_list[0]: list_item verbs=select,focus,"};
// With a confirmed write instead of an immediate one, the five types that take a write timing also list the confirm verb (after
// their other verbs); every other row is what the immediate table says.
std::vector<std::string> confirmedFrom(const std::vector<std::string>& immediate) {
    static const char* const confirming[] = {"text", "checkbox", "radio", "slider", "dropdown"};
    std::vector<std::string> rows;
    for (auto row : immediate) {
        for (const char* name : confirming)
            if (row.starts_with(std::string(name) + ": ")) { row.insert(row.size(), "confirm,"); break; }
        rows.push_back(std::move(row));
    }
    return rows;
}

void compare(const std::vector<std::string>& observed, const std::vector<std::string>& expected, const char* what) {
    if (printing) { std::cout << "== " << what << '\n'; for (const auto& line : observed) std::cout << line << '\n'; return; }
    check(observed.size() == expected.size(), what);
    for (std::size_t i = 0; i < expected.size() && i < observed.size(); ++i) {
        if (observed[i] != expected[i]) throw std::runtime_error(std::string(what) + ": expected [" + expected[i] + "] observed [" + observed[i] + "]");
    }
}

void keyPolicyOfEveryBuiltInType() { compare(keyTable(), goldenKeys, "keys taken by each type (its scoped shortcut stays silent)"); }
void semanticsOfEveryBuiltInType() { compare(semanticTable(false), goldenSemantics, "semantic nodes, immediate writes"); }
void confirmVerbOfEveryBuiltInType() { compare(semanticTable(true), confirmedFrom(goldenSemantics), "semantic nodes, confirmed writes"); }


// A component type that exists only in a test. Everything it does comes from its own code and its registration: the
// press and release, the keys it takes, its place in the semantic tree and the verbs it answers.
class Stepper final : public detail::ComponentType {
public:
    mutable int value = 7, keyPresses = 0, presses = 0, releases = 0;
    mutable Key lastKey = Key::other;
    mutable std::optional<std::size_t> pressedOption, releasedPressedOption, releasedOption;
    std::string_view name() const override { return "stepper"; }
    Role role() const override { return Role::slider; }
    ComponentHandle handle(const detail::HandleIssuer& c) const override { return c.handle<ButtonHandle>(); }
    void arrange(detail::ComponentLayout& layout) const override { layout.placement.bounds = {0, 0, 80, 30}; }
    void paint(detail::ComponentPaint& paint) const override { paint.fill(paint.placement.bounds, {17, 91, 173}); }
    bool handlesKey(const detail::ComponentRead&, KeyPress key) const override { return key.key == Key::up || key.key == Key::down; }
    Result keyDown(detail::ComponentWrite&, KeyPress key) const override { ++keyPresses; lastKey = key.key; return {}; }
    bool ignoresPress(const detail::ComponentRead&, std::optional<std::size_t> option) const override { return option == 5u; }
    void pointerDown(detail::ComponentWrite& c, std::optional<std::size_t> option) const override {
        ++presses; pressedOption = option; c.armPointer(option);
    }
    Result pointerUp(detail::ComponentWrite&, const detail::PointerRelease& release) const override {
        ++releases; releasedPressedOption = release.pressedOption; releasedOption = release.option; return {};
    }
    void describe(const detail::ComponentRead&, ComponentSnapshot& s) const override { s.numericValue = value; s.range = SliderRange{0, 10, 1}; }
    void verbs(const detail::VerbContext& context, std::vector<Verb>& out) const override {
        ComponentType::verbs(context, out);
        if (!context.item) out.push_back(Verb::setValue);
    }
    std::optional<Result> perform(const detail::PerformContext& context) const override {
        if (context.verb != Verb::setValue) return std::nullopt;
        if (const auto* number = std::get_if<int>(&context.argument)) { value = *number; return Result{}; }
        return context.invalidArgument();
    }
};
constexpr auto stepperKind = static_cast<ComponentKind>(101);

void aRegisteredTypeTakesPartInKeysPointerAndSemantics() {
    Stepper stepper;
    detail::ScopedComponentType registration(stepperKind, stepper);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{stepperKind, {.id = "stepper", .label = u"Stepper"}}});
    check(detail::componentType(stepperKind).name() == "stepper", "the type names itself");
    // ComponentSnapshot: its role, its description, the verbs it offers.
    auto node = ui.semantics().get({"stepper"});
    check(node && test::requireValue(node).role == Role::slider && test::requireValue(node).numericValue == 7 && test::requireValue(node).range && test::requireValue(node).range->maximum == 10, "role and description come from the type");
    check(node && std::find(test::requireValue(node).verbs.begin(), test::requireValue(node).verbs.end(), Verb::setValue) != test::requireValue(node).verbs.end(), "the type's verb is offered");
    // The type extends the shared focus verb with its own setValue verb.
    const auto described = host.describe("stepper");
    check(described && described->verbs == std::vector<Verb>{Verb::focus, Verb::setValue}, "the verbs come from the type");
    check(bool(ui.semantics().perform({"stepper"}, Verb::setValue, 9)) && stepper.value == 9 && test::requireValue(ui.semantics().get({"stepper"})).numericValue == 9, "the type performs its verb");
    check(ui.semantics().perform({"stepper"}, Verb::setValue, std::u16string(u"nine")).status == Status::invalidValue, "a wrong argument is the common answer");
    // Keys: it takes Up and Down, and leaves Left to the application's shortcut.
    int fired = 0;
    auto sink = ui.addButton({.id = "sink", .label = u"Sink"}).value.value();
    sink.bind([&] { ++fired; return Result{}; });
    check(bool(ui.addShortcut({.key = Key::left}, sink, host.layoutHandle("stepper"))), "shortcut registered");
    check(bool(host.focus("stepper")), "the type can be focused");
    host.keyDown({.key = Key::up});
    check(stepper.keyPresses == 1 && stepper.lastKey == Key::up, "a key the type takes reaches it");
    host.keyDown({.key = Key::left});
    check(stepper.keyPresses == 1 && fired == 1, "a key the type leaves goes to the shortcut");
    // Pointer: press and release reach the type with the rows; a press it ignores changes nothing.
    check(bool(host.pointerDown("stepper", 2u)) && stepper.presses == 1 && stepper.pressedOption == 2u, "the press reaches the type");
    check(bool(host.pointerUp("stepper", 2u)) && stepper.releases == 1 && stepper.releasedPressedOption == 2u && stepper.releasedOption == 2u, "the release reaches the type");
    check(bool(host.focus("sink")) && host.focused() == "sink", "focus moved away");
    host.pointerDown("stepper", 5u);
    host.pointerUp("stepper", 5u);
    check(stepper.presses == 1 && stepper.releases == 1 && host.focused() == "sink", "an ignored press neither focuses nor arms");
}

// A component type written only against the component context (ADR 0024): every question reaches it through the read layer
// and every change through the write layer, so it never sees a UiState. Its state is defined here, not by the framework.
// The two layers differ by capability, and the compiler keeps them apart: the read layer cannot change the component or
// ask for a shared service, the write layer is a read layer that can.
template <class Layer> concept Looks = requires(Layer& c) { c.describe(); c.available(); c.hasAction(); c.shortcut(); };
template <class Layer> concept Focuses = requires(Layer& c) { c.focus(); };
template <class Layer> concept Invokes = requires(Layer& c) { c.invoke(); };
template <class Layer> concept Enables = requires(Layer& c) { c.enable(true); };
template <class Layer> concept Invalidates = requires(Layer& c) { c.invalidate(); };
template <class Layer> concept Removes = requires(Layer& c) { c.removeSelf(); };
template <class Layer> concept ExposesRecord = requires(Layer& c) { c.component(); };
template <class Layer> concept ExposesState = requires(Layer& c) { c.template state<detail::InstanceState>(); };
template <class Layer> concept ExposesField = requires(Layer& c) { fieldAt<CheckboxHandle>(c); };
template <class Layer> concept ExposesPopupCleanup = requires(Layer& c) {
    c.clearPopupInstanceCandidate([](detail::ComponentWrite::Instance&) {});
};
template <class Record> concept ExposesLayoutPointer = requires(const Record& record) { record.operator->(); };
template <class Record> concept ExposesLayoutReference = requires(const Record& record) {
    requires std::is_reference_v<decltype(*record)>;
};
static_assert(!ExposesState<const detail::ComponentRead> && !ExposesState<detail::ComponentWrite>);
static_assert(!ExposesField<const detail::ComponentRead> && !ExposesField<detail::ComponentWrite>);
static_assert(!ExposesPopupCleanup<detail::ComponentWrite>);
static_assert(!ExposesLayoutPointer<detail::LayoutRecord> && !ExposesLayoutReference<detail::LayoutRecord>);
static_assert(std::same_as<decltype(std::declval<const detail::ComponentRead::Instance&>().state<detail::InstanceState>()),
                           const detail::InstanceState*>);
static_assert(std::same_as<decltype(std::declval<detail::ComponentWrite::Instance&>().state<detail::InstanceState>()),
                           detail::InstanceState*>);
static_assert(std::is_base_of_v<detail::ComponentRead, detail::ComponentWrite>);
static_assert(!std::is_convertible_v<detail::ComponentRead, detail::ComponentWrite>);
static_assert(Looks<const detail::ComponentRead> && Looks<detail::ComponentWrite>);
static_assert(!Focuses<const detail::ComponentRead> && !Invokes<const detail::ComponentRead> && !Enables<const detail::ComponentRead>);
static_assert(!Invalidates<const detail::ComponentRead> && !Removes<const detail::ComponentRead>);
static_assert(!ExposesRecord<detail::ComponentRead> && !ExposesRecord<detail::ComponentWrite>);
static_assert(Focuses<detail::ComponentWrite> && Invokes<detail::ComponentWrite> && Enables<detail::ComponentWrite>);
static_assert(Invalidates<detail::ComponentWrite> && Removes<detail::ComponentWrite>);
// Neither layer hands a module the way past it (ADR 0024). The read layer makes no typed handle, whose operations change the
// component, not even through the type's own dispatch; only the write layer does. No context or usage error shows the
// UI environment behind it, and deriving from a layer reaches neither that nor the component's mutable state.
template <class Layer> concept MakesHandles = requires(Layer& c) { c.template handle<ButtonHandle>(); };
template <class Layer> concept DispatchesHandles = requires(const detail::ComponentType& type, Layer& c) { type.handle(c); };
template <class Context> concept ExposesUi = requires(Context& c) { c.ui; };
template <class Context> concept OpensFoundation = requires(Context& c) { foundationOf(c); };
template <class Layer> struct Derived : Layer {
    template <class Self> static constexpr bool reachesUi = requires(Self& self) { self.ui_; };
    template <class Self> static constexpr bool reachesInstance = requires(Self& self) { self.instance(); };
};
using DerivedRead = Derived<detail::ComponentRead>;
static_assert(!MakesHandles<const detail::ComponentRead> && !MakesHandles<detail::ComponentRead>);
static_assert(MakesHandles<detail::ComponentWrite> && !MakesHandles<const detail::ComponentWrite>);
static_assert(!DispatchesHandles<const detail::ComponentRead> && !DispatchesHandles<detail::ComponentWrite>);
static_assert(!ExposesUi<const detail::ComponentLayout> && !ExposesUi<detail::ComponentPaint>);
static_assert(!ExposesUi<const detail::VerbContext> && !ExposesUi<const detail::PerformContext>);
static_assert(!ExposesUi<const detail::UsageError>);
static_assert(!OpensFoundation<const detail::ComponentRead> && !OpensFoundation<detail::ComponentWrite>);
static_assert(!OpensFoundation<const detail::ComponentLayout> && !OpensFoundation<detail::ComponentPaint>);
static_assert(!OpensFoundation<const detail::VerbContext> && !OpensFoundation<const detail::PerformContext>);
static_assert(!DerivedRead::reachesUi<DerivedRead> && !DerivedRead::reachesInstance<DerivedRead>);
// A read can ask about its own relationships, never look up an arbitrary component by ID.
template <class Layer> concept ReadsOtherComponents =
    requires(Layer& c, const Id& id) { c.errorOf(id); } ||
    requires(Layer& c, const Id& id) { c.hasError(id); } ||
    requires(Layer& c, const Id& id) { c.exists(id); } ||
    requires(Layer& c, const Id& id) { c.removalPending(id); } ||
    requires(Layer& c, const Id& id) { c.inPage(id); } ||
    requires(Layer& c, const Id& id) { c.inDialog(id); } ||
    requires(Layer& c, const ComponentHandle& handle) { c.idOf(handle); };
static_assert(!ReadsOtherComponents<const detail::ComponentRead> && !ReadsOtherComponents<detail::ComponentWrite>);

// Editing services may use the field's operations, but cannot reach through to its representation.
template <class Field> concept ExposesEditingState =
    requires(Field& f) { f.session; } || requires(Field& f) { f.spans; } ||
    requires(Field& f) { f.sourceValue; } || requires(Field& f) { f.origin; } ||
    requires(Field& f) { f.sourceSpans; } || requires(Field& f) { f.originSpans; } ||
    requires(Field& f) { f.multi; } || requires(Field& f) { f.drag; } ||
    requires(Field& f) { f.past; } || requires(Field& f) { f.future; } ||
    requires(Field& f) { f.session_; } || requires(Field& f) { f.spans_; } ||
    requires(Field& f) { f.sourceValue_; } || requires(Field& f) { f.origin_; } ||
    requires(Field& f) { f.sourceSpans_; } || requires(Field& f) { f.originSpans_; } ||
    requires(Field& f) { f.multi_; } || requires(Field& f) { f.drag_; } ||
    requires(Field& f) { f.past_; } || requires(Field& f) { f.future_; };
static_assert(!ExposesEditingState<detail::TextFieldState>);
static_assert(std::is_same_v<decltype(std::declval<detail::TextFieldState&>().editing()), const EditSession&>);
template <class State> concept ExposesEditPointer = requires(State& ui) {
    requires std::is_pointer_v<decltype(ui.edit("field"))>;
};
static_assert(!ExposesEditPointer<detail::UiState>);
static_assert(std::is_same_v<decltype(std::declval<detail::UiState&>().editSnapshot("field")),
                             std::optional<EditSession>>);

using IdentityOperation = detail::Operation<Result(*)(const detail::ComponentRead&, const detail::UsageError&),
                                            Result(*)(detail::ComponentWrite&)>;
template <class State, class Key> concept RunsOperation = requires(State& ui, const Key& key, IdentityOperation op) {
    ui.runOperation(key, detail::CallChannel::typed, op);
};
template <class State, class Key> concept PerformsDeclaration = requires(State& ui, const Key& key, IdentityOperation op) {
    ui.performDeclared(key, op);
};
static_assert(RunsOperation<detail::UiState, detail::ComponentIdentity>);
// The semantic channel exercises declared operations through ComponentWrite::perform.
static_assert(!PerformsDeclaration<detail::UiState, detail::ComponentIdentity>);
static_assert(!RunsOperation<detail::UiState, Id> && !RunsOperation<detail::UiState, detail::ComponentLookup>);
static_assert(!PerformsDeclaration<detail::UiState, Id> && !PerformsDeclaration<detail::UiState, detail::ComponentLookup>);
static_assert(!std::is_constructible_v<detail::ComponentIdentity, Id, std::weak_ptr<void>>);
static_assert(!std::is_constructible_v<detail::ComponentWrite, detail::ComponentRead>);
template <class Coordinator> concept AdmitsWithoutLifetime = requires(Coordinator& coordinator, const Id& id) {
    coordinator.admission(id, false);
};
static_assert(!AdmitsWithoutLifetime<detail::OperationCoordinator>);
template <class State> concept ExposesInstanceLookup = requires(State& ui, const Id& id) {
    ui.readInstance(id);
} || requires(State& ui, const Id& id) {
    ui.writeInstance(id);
} || requires(State& ui, const Id& id) {
    ui.template instanceState<detail::InstanceState>(id);
};
static_assert(!ExposesInstanceLookup<detail::UiState>);
static_assert(std::is_same_v<decltype(std::declval<const detail::ComponentRead&>().valueDrag()),
                             std::optional<detail::ValueDrag>>);

template <class Layer> concept ReadsPages = requires(Layer& c, const ComponentHandle& handle) {
    c.eligiblePageMember(handle); c.pageHasError(0); c.focusInPage(0);
};
template <class Layer> concept HoldsMembers = requires(Layer& c, const ComponentHandle& member) { c.holdPageMember(member, 0); };
template <class Layer> concept PullsFocus = requires(Layer& c) { c.pullFocus(); };
template <class Layer> concept ClosesOverlays = requires(Layer& c) { c.closeOverlays(); c.refreshTooltips(); };
template <class Layer> concept RequestsReveal = requires(Layer& c) { c.requestReveal(); };
template <class Layer> concept ArmsPointer = requires(Layer& c) { c.armPointer(std::optional<std::size_t>{}); };
template <class Layer> concept CallsApplication = requires(Layer& c) { c.callApplication("where", [] {}); };
static_assert(ReadsPages<const detail::ComponentRead> && ReadsPages<detail::ComponentWrite>);
static_assert(!HoldsMembers<const detail::ComponentRead> && !PullsFocus<const detail::ComponentRead> && !ClosesOverlays<const detail::ComponentRead>);
static_assert(!RequestsReveal<const detail::ComponentRead> && !ArmsPointer<const detail::ComponentRead> && !CallsApplication<const detail::ComponentRead>);
static_assert(HoldsMembers<detail::ComponentWrite> && PullsFocus<detail::ComponentWrite> && ClosesOverlays<detail::ComponentWrite>);
static_assert(RequestsReveal<detail::ComponentWrite> && ArmsPointer<detail::ComponentWrite> && CallsApplication<detail::ComponentWrite>);
// The read layer also sees the pages' state, so that state keeps each member's ID and no handle: a handle changes the
// component it names.
using PageMember = decltype(detail::PagesState::pages)::value_type;
static_assert(std::is_same_v<decltype(PageMember::members), std::vector<Id>>, "The page state holds member handles, which change components");
// The same state holds the callbacks that write or notify. A check step sees a state as const and must neither run one nor
// take it out to run later; it may ask whether there is one, and read the data source.
static_assert(std::is_same_v<decltype(std::declval<const detail::ComponentRead::Instance&>().state<detail::PagesState>()),
                             const detail::PagesState*>);
// Whether what was found in a state gives the callback itself: as it is, or through get() or hold().
template <class Found, class Callback> concept Gives =
    std::is_constructible_v<Callback, Found> || requires(Found found) { found.get(); } || requires(Found found) { found.hold(); };
#define ISODUO_FOUND(State, member) decltype((std::declval<State&>().member))
#define ISODUO_KEPT(State, member, Callback)                                                                               \
    static_assert(!Gives<ISODUO_FOUND(const State, member), Callback>, #State "::" #member " is reachable from a check step"); \
    static_assert(Gives<ISODUO_FOUND(State, member), Callback>);                                                          \
    static_assert(std::is_constructible_v<bool, ISODUO_FOUND(const State, member)>)
using PageChange = std::function<void(OptionValue, OptionValue)>;
using Draw = std::function<Result(const DrawingEnvironment&)>;
using FrameCallback = std::shared_ptr<std::function<Result(const FrameInfo&)>>;
using CheckboxWrite = std::function<Result(const Change<CheckboxHandle>&)>;
ISODUO_KEPT(detail::PagesState, changed, PageChange);
ISODUO_KEPT(detail::DrawingAreaState, draw, Draw);
ISODUO_KEPT(detail::DrawingAreaState, frame, FrameCallback);
ISODUO_KEPT(detail::CheckboxConnection, immediate, CheckboxWrite);
ISODUO_KEPT(detail::CheckboxConnection, confirmed, CheckboxWrite);
ISODUO_KEPT(detail::TextFieldState, immediate, detail::TextFieldWrite);
ISODUO_KEPT(detail::TextFieldState, confirmed, detail::TextFieldWrite);
#undef ISODUO_KEPT
#undef ISODUO_FOUND
// A copy of a connection would be one a check step may change, so there is none.
static_assert(!std::is_copy_constructible_v<detail::CheckboxConnection> && !std::is_copy_constructible_v<detail::TextFieldState>);
// A check step can read the installed source. Replacement and cleanup require mutable state.
template <class State, class Value> concept ReadsSource =
    requires(State& field, const detail::ComponentRead& component, std::string_view site) {
        { field.source.read(component, site) } -> std::same_as<typename detail::ReadConnection<Value>::ReadResult>;
    };
template <class State, class Value> concept ReplacesSource =
    requires(State& field, detail::ComponentWrite& component, Source<Value> source, std::string_view site) {
        field.source.replace(component, std::move(source), site);
    };
template <class State> concept UnsubscribesSource = requires(State& field) { field.source.unsubscribe(); };
template <class State, class Value> constexpr bool checksReadConnection() {
    using Connection = detail::ReadConnection<Value>;
    static_assert(std::same_as<decltype((std::declval<State&>().source)), Connection&>);
    static_assert(std::same_as<decltype((std::declval<const State&>().source)), const Connection&>);
    static_assert(ReadsSource<State, Value> && ReadsSource<const State, Value>);
    static_assert(!ReplacesSource<State, Value> && !ReplacesSource<const State, Value>);
    static_assert(UnsubscribesSource<State> && !UnsubscribesSource<const State>);
    static_assert(!std::is_copy_constructible_v<Connection>);
    static_assert(!std::is_constructible_v<Source<Value>, const Connection&>);
    return true;
}
static_assert(checksReadConnection<detail::CheckboxConnection, bool>());
static_assert(checksReadConnection<detail::TextFieldState, RichText>());
struct LayeredState final : detail::InstanceState {
    int stored = 3;
    detail::InstalledRead<int> source;
};
class Layered final : public detail::ComponentType {
public:
    mutable int keyPresses = 0, presses = 0, applied = 0;
    mutable bool pending = false;
    mutable std::string pressedId;
    mutable std::vector<std::string> handlesKeyAsked;
    std::string_view name() const override { return "layered"; }
    Role role() const override { return Role::slider; }
    std::unique_ptr<detail::InstanceState> createState(const detail::Component&) const override { return std::make_unique<LayeredState>(); }
    ComponentHandle handle(const detail::HandleIssuer& c) const override { return c.handle<ButtonHandle>(); }
    void arrange(detail::ComponentLayout& layout) const override { layout.placement.bounds = {0, 0, 80, 30}; }
    void paint(detail::ComponentPaint& paint) const override { paint.fill(paint.placement.bounds, {17, 91, 173}); }
    bool handlesKey(const detail::ComponentRead& c, KeyPress key) const override {
        handlesKeyAsked.push_back(c.id());
        return key.key == Key::up;
    }
    Result keyDown(detail::ComponentWrite& c, KeyPress) const override {
        ++keyPresses;
        if (auto access = c.updateInstance("Layered::keyDown", [](detail::ComponentWrite::Instance& instance) -> Result {
                ++instance.state<LayeredState>()->stored;
                return {};
            }); !access) return access;
        c.invalidate();
        return {};
    }
    void pointerDown(detail::ComponentWrite& c, std::optional<std::size_t>) const override { ++presses; pressedId = c.id(); }
    void describe(const detail::ComponentRead& c, ComponentSnapshot& s) const override {
        detail::InstalledRead<int> source;
        if (!c.inspectInstance("Layered::describe", [&](const detail::ComponentRead::Instance& instance, bool) -> Result {
                const auto& state = *instance.state<LayeredState>();
                s.numericValue = state.stored;
                source = state.source;
                return {};
            })) return;
        s.range = SliderRange{0, 10, 1};
        if (source) {
            const auto read = c.readSource(source, "Layered::describe: read");
            if (read) s.numericValue = *read;
        }
    }
    void describeAdmissions(const detail::ComponentRead& c, const ComponentSnapshot&, std::vector<detail::Admission>& out) const override {
        if (c.hasAction()) out.push_back(detail::Admission::activate);
    }
    std::optional<std::u16string> displayText(const detail::ComponentRead& c) const override { return c.label() + u"!"; }
    void describeNode(const detail::ComponentRead& c, const ComponentSnapshot&, const NodeRef& ref, NodeSnapshot& n) const override {
        if (ref.item) return;
        if (const auto chord = c.shortcut()) n.acceleratorKey = std::u16string(1, chord->letter) + (chord->ctrl ? u" with Ctrl" : u"");
    }
    bool confirmPending(const detail::ComponentRead&) const override { return pending; }
    void verbs(const detail::VerbContext& context, std::vector<Verb>& out) const override {
        ComponentType::verbs(context, out);
        if (context.item) return;
        if (context.read().hasAction() && context.admits(detail::Admission::activate)) out.push_back(Verb::invoke);
        out.push_back(Verb::setValue);
    }
    // The check step sees the read layer and can refuse; the apply step sees the write layer and changes the component.
    auto setValue(int number) const {
        return detail::Operation{"Layered::setValue",
            [number](const detail::ComponentRead& c, const detail::UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                if (number < 0 || number > 10) return usage(u"The value is outside the range");
                return {};
            },
            [this, number](detail::ComponentWrite& c) -> Result {
                ++applied;
                if (auto access = c.updateInstance("Layered::setValue", [number](detail::ComponentWrite::Instance& instance) -> Result {
                        instance.state<LayeredState>()->stored = number;
                        return {};
                    }); !access) return access;
                c.invalidate();
                return {};
            }};
    }
    std::optional<Result> perform(const detail::PerformContext& context) const override {
        if (context.verb != Verb::setValue || context.ref.item) return std::nullopt;
        const auto* number = std::get_if<int>(&context.argument);
        if (!number) return context.invalidArgument();
        auto write = context.write();
        return write.perform(setValue(*number));
    }
};
constexpr auto layeredKind = static_cast<ComponentKind>(102);

void aTypeWrittenAgainstTheComponentContextTakesPartInKeysPointerAndSemantics() {
    Layered layered;
    detail::ScopedComponentType registration(layeredKind, layered);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{layeredKind, {.id = "layered", .label = u"Layered"}}});
    // The framework asks the context forms of the type: handle, description, display text.
    check(std::holds_alternative<ButtonHandle>(host.layoutHandle("layered")), "the handle comes from the context");
    auto node = ui.semantics().get({"layered"});
    check(node && test::requireValue(node).numericValue == 3 && test::requireValue(node).range, "the description reads the state the type defined");
    check(host.text("layered") == u"Layered!", "the display text comes from the context");
    // Keys: the type reads its component to decide, then changes it through the write layer.
    check(bool(host.focus("layered")), "the type can be focused");
    host.keyDown({.key = Key::up});
    check(layered.keyPresses == 1 && layered.handlesKeyAsked == std::vector<std::string>{"layered"}, "the key reaches the type with its component");
    check(test::requireValue(ui.semantics().get({"layered"})).numericValue == 4, "the write layer changed the state the type holds");
    host.keyDown({.key = Key::down});
    check(layered.keyPresses == 1, "a key the type leaves is not delivered");
    // Pointer.
    check(bool(host.pointerDown("layered")) && layered.presses == 1 && layered.pressedId == "layered", "the press reaches the type with its component");
    // Verbs and node properties that depend on facts only the read layer reports.
    const auto offers = [&](Verb verb) {
        const auto verbs = test::requireValue(ui.semantics().get({"layered"})).verbs;
        return std::find(verbs.begin(), verbs.end(), verb) != verbs.end();
    };
    check(!offers(Verb::invoke), "without an action the type offers no invoke verb");
    auto button = std::get<ButtonHandle>(host.layoutHandle("layered"));
    check(bool(button.bind([] { return Result{}; })), "an action is bound");
    check(offers(Verb::invoke), "with an action it does");
    check(bool(ui.addShortcut({.letter = u'K', .ctrl = true}, button, host.layoutHandle("layered"))), "shortcut registered");
    check(test::requireValue(ui.semantics().get({"layered"})).acceleratorKey == u"K with Ctrl", "the node reads the shortcut through the context");
    check(!offers(Verb::confirm), "nothing waits for confirmation");
    layered.pending = true;
    check(offers(Verb::confirm), "a pending confirmation is asked of the type through the context");
}

void anOperationChecksOnTheReadLayerBeforeItAppliesOnTheWriteLayer() {
    Layered layered;
    detail::ScopedComponentType registration(layeredKind, layered);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{layeredKind, {.id = "layered", .label = u"Layered"}}});
    // Through the semantic channel: a refused value changes nothing and runs no apply step, with no diagnostic.
    const auto diagnostics = ui.diagnostics().size();
    check(ui.semantics().perform({"layered"}, Verb::setValue, 99).status == Status::invalidValue && layered.applied == 0, "the check step refuses before anything changes");
    check(ui.diagnostics().size() == diagnostics, "a semantic request reports no usage diagnostic");
    check(bool(ui.semantics().perform({"layered"}, Verb::setValue, 9)) && layered.applied == 1, "an accepted value is applied once");
    check(test::requireValue(ui.semantics().get({"layered"})).numericValue == 9, "the apply step changed the state");
    // Through a typed handle: the same two steps, and a use error is a diagnostic.
    auto button = std::get<ButtonHandle>(host.layoutHandle("layered"));
    const auto refused = detail::UiState::execute(button, layered.setValue(-1));
    check(refused.status == Status::invalidValue && layered.applied == 1, "a refused typed call applies nothing");
    check(ui.diagnostics().size() == diagnostics + 1, "a typed call reports the use error");
    check(bool(detail::UiState::execute(button, layered.setValue(2))) && layered.applied == 2, "an accepted typed call applies");
    check(test::requireValue(ui.semantics().get({"layered"})).numericValue == 2, "and the state changed");
    // A removed component is answered by the executor before either step runs.
    check(bool(button.remove()), "the component is removed");
    const auto gone = detail::UiState::execute(button, layered.setValue(3));
    check(gone.status == Status::notFound && layered.applied == 2, "a handle of a removed component runs neither step");
}

void theReadLayerKeepsTheSameFieldWhenASourceAddsComponents() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto field = test::requireValue(ui.addTextField({.id = "original", .value = u"hello"}));
    check(bool(field.focus()), "the field starts focused");
    auto read = detail::readOf(detail::access(ui), {"original"});
    check(read && read->focused() && read->text() == u"hello", "the context starts on the original field");
    check(read->focusable() && read->hasMenu(), "the field accepts focus and has a built-in menu");
    check(bool(ui.addContextMenu(field, {}, MenuMode::off)), "disable just the original field's menu");

    const std::function<bool()> addButtons = [&] {
        for (int i = 0; i < 64; ++i)
            if (!ui.addButton({.id = "button" + std::to_string(i)})) return false;
        return true;
    };
    check(read->readSource(detail::InstalledRead<bool>(addButtons), "add buttons") == true, "the source added all buttons");
    check(read->focused(), "the original field is still focused after the source ran");
    check(read->text() == u"hello", "the context still reads the original field's text");
    check(!read->hasMenu(), "the original field's menu stays disabled");
    check(bool(read->focusable()), "the original field still accepts focus");
}

// Application code (a source read or a text measure) that acts once: at the first call it gets while armed, after letting
// `skip` calls through. It runs `first` and then adds 64 buttons, which moves every component record: what a describe() that
// keeps a record, or an iterator over the components, across the call then touches.
struct ButtonAdder {
    Ui& ui;
    bool armed = false;
    int added = 0;
    int skip = 0;
    std::function<void()> first{};
    bool adds = true;
    void operator()() {
        if (!armed || skip-- > 0) return;
        armed = false;
        if (first) first();
        if (!adds) return;
        for (int i = 0; i < 64; ++i)
            if (ui.addButton({.id = "added" + std::to_string(i)})) ++added;
    }
};

// The contexts retain the original identity while application code adds other components.
void theLayerFindsItsRecordAgainAfterASourceAddsComponents() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto& host = detail::access(ui);
    test::requireValue(ui.addTextField({.id = "original", .label = u"A label long enough to live on the heap"}));
    test::requireValue(ui.addTextField({.id = "written", .label = u"Another label long enough for the heap"}));
    const auto read = detail::readOf(host, {"original"});
    detail::ComponentWrite write(host, *host.find("written"));
    ButtonAdder adder{ui};
    adder.armed = true;
    check(read && read->readSource(detail::InstalledRead<int>([&] { adder(); return 1; }), "add buttons") == 1,
          "the source ran");
    check(adder.added == 64, "the source added every button");
    check(read->id() == "original", "the read layer still identifies the original");
    check(read->label() == u"A label long enough to live on the heap", "the read layer reads the same field");
    check(write.id() == "written" && write.label() == u"Another label long enough for the heap",
          "the write layer still identifies its original field");
}

// A type whose describe() reads a source and then asks the same layer about its record.
class AsksAfterItsRead final : public detail::ComponentType {
public:
    detail::InstalledRead<int> source;
    std::string_view name() const override { return "asks_after_its_read"; }
    Role role() const override { return Role::slider; }
    ComponentHandle handle(const detail::HandleIssuer& c) const override { return c.handle<ButtonHandle>(); }
    void arrange(detail::ComponentLayout& layout) const override { layout.placement.bounds = {0, 0, 80, 30}; }
    void paint(detail::ComponentPaint&) const override {}
    void describe(const detail::ComponentRead& c, ComponentSnapshot& s) const override {
        if (!source) return;
        const auto read = c.readSource(source, "AsksAfterItsRead::describe: read");
        if (!read) return;
        s.numericValue = *read;
        s.name = c.label();
    }
};
constexpr auto asksAfterItsReadKind = static_cast<ComponentKind>(104);

void aTypeAsksAboutItsRecordAfterReadingItsSource() {
    AsksAfterItsRead type;
    detail::ScopedComponentType registration(asksAfterItsReadKind, type);
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{asksAfterItsReadKind, {.id = "asks", .label = u"A label long enough to live on the heap"}}});
    ButtonAdder adder{ui};
    type.source = detail::InstalledRead<int>([&] { adder(); return 5; });
    adder.armed = true;
    const auto snapshot = host.describe("asks");
    check(adder.added == 64, "the source added every button while the component was described");
    check(snapshot && snapshot->numericValue == 5 && snapshot->name == u"A label long enough to live on the heap",
          "the type reads its own record after the source");
}

// A label arranged while its source adds components: what it places must be what the same label places without the
// additions. The arrange keeps a record across the source read only if it was bound before it.
Placement arrangedLabel(const ComponentConfig& config, bool adds) {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto label = test::requireValue(ui.addLabel(config));
    ButtonAdder adder{ui};
    check(bool(label.connectSource([&] { adder(); return std::u16string(u"12\nbb"); })), "connect the label's source");
    adder.armed = adds;
    test::FakeMeasure measure;
    ScrollState scroll;
    const auto frame = arrange(layout::component(label), ui, webAppearance(), measure, 300, 400, 1.f, scroll);
    check(adder.added == (adds ? 64 : 0), "the source added its buttons while the label was arranged");
    const auto* placed = frame.find(label);
    check(placed != nullptr, "the label was placed");
    return *placed;
}

void aHorizontalLabelKeepsItsLayoutSettingsWhenItsSourceAddsComponents() {
    const auto placed = arrangedLabel({.id = "label", .textAlign = TextAlign::center, .lineSpacing = 2.0,
                                       .paragraphSpacing = 10}, true);
    // 16 px text in the fake measure: a line is 24 px, a character 8 px. Line spacing 2 makes a 48 px row, and the
    // second paragraph starts 10 px below the first; both lines are centred in the 300 px offered.
    check(placed.lines.size() == 2 && placed.lines[0].text == u"12" && placed.lines[1].text == u"bb",
          "the label shows its source's two paragraphs");
    check(placed.lines[1].bounds.y - placed.lines[0].bounds.y == 58, "line and paragraph spacing are the label's");
    check(placed.lines[0].bounds.x - placed.bounds.x == 142 && placed.lines[0].bounds.w == 16,
          "the alignment is the label's");
    check(placed.bounds.h == 106, "the height follows the label's spacing");
}

void aVerticalLabelKeepsItsLayoutSettingsWhenItsSourceAddsComponents() {
    const ComponentConfig config{.id = "label", .lineSpacing = 2.0, .paragraphSpacing = 10,
                                 .writingMode = WritingMode::vertical, .verticalDigits = 2};
    const auto expected = arrangedLabel(config, false);
    const auto placed = arrangedLabel(config, true);
    check(placed.columnLayout.columns.size() == 2 && expected.columnLayout.columns.size() == 2, "one column a paragraph");
    check(placed.columnLayout.columns[0].pieces.size() == 1, "the two digits stand together, as the label asks");
    check(placed.bounds.w == expected.bounds.w && placed.bounds.h == expected.bounds.h &&
              placed.columnLayout.pitch == expected.columnLayout.pitch &&
              placed.columnLayout.columns[0].bounds.x == expected.columnLayout.columns[0].bounds.x &&
              placed.columnLayout.columns[1].bounds.x == expected.columnLayout.columns[1].bounds.x,
          "the columns are placed by the label's settings");
}

// text() chooses between what the type shows and the component's own value; a source that fails after it added
// components leaves the value of the same component.
void theTextFallsBackToTheSameComponentsValueWhenItsSourceFails() {
    for (const auto& shown : {std::optional<std::u16string>(u"Shown"), std::optional<std::u16string>(u""),
                              std::optional<std::u16string>()}) {
        auto uiOwner = test::createUi();
        auto& ui = *uiOwner;
        auto label = test::requireValue(ui.addLabel({.id = "label", .value = u"A value long enough to live on the heap"}));
        ButtonAdder adder{ui};
        int reads = 0;
        check(bool(label.connectSource([&] {
                  ++reads;
                  adder();
                  if (!shown) throw std::runtime_error("source failed");
                  return *shown;
              })), "connect the label's source");
        adder.armed = true;
        const auto text = detail::access(ui).text("label");
        check(adder.added == 64, "the source added every button");
        check(text == (shown ? *shown : std::u16string(u"A value long enough to live on the heap")),
              "the source's text, else the label's own value");
        check(reads == 1, "the text lookup reads its source once");
        if (!shown) {
            const auto reason = ui.stopReason();
            check(reason && reason->kind == StopReasonKind::applicationException &&
                      reason->where == "Label::displayText: read" && reason->message == "source failed",
                  "the throwing label source records the stop reason");
            check(detail::access(ui).text("label").empty() && reads == 1 && ui.stopReason() == reason,
                  "a subsequent lookup leaves the stopped environment alone");
        }
    }
    for (const bool throwsAfterLookup : {false, true}) {
        auto uiOwner = test::createUi();
        auto& ui = *uiOwner;
        auto outer = test::requireValue(ui.addLabel({.id = "outer", .value = u"Outer stored"}));
        auto inner = test::requireValue(ui.addLabel({.id = "inner", .value = u"Inner stored"}));
        int outerReads = 0;
        int innerReads = 0;
        bool innerLookupFailed = false;
        check(bool(inner.connectSource([&]() -> std::u16string {
                  ++innerReads;
                  throw std::runtime_error("inner source failed");
              })), "connect the nested label's source");
        check(bool(outer.connectSource([&]() -> std::u16string {
                  ++outerReads;
                  innerLookupFailed = !ui.semantics().get({"inner"});
                  if (throwsAfterLookup) throw std::runtime_error("outer source failed");
                  return u"Outer source";
              })), "connect the outer label's source");
        check(detail::access(ui).text("outer").empty(), "a nested label's stop prevents the outer text lookup");
        check(innerLookupFailed && innerReads == 1 && outerReads == 1, "each admitted lookup reads its source once");
        const auto reason = ui.stopReason();
        check(reason && reason->kind == StopReasonKind::applicationException &&
                  reason->where == "Label::displayText: read" && reason->message == "inner source failed",
              "the nested label's exception remains the first stop reason");
        check(detail::access(ui).text("outer").empty() && outerReads == 1 && innerReads == 1 && ui.stopReason() == reason,
              "a subsequent lookup runs neither source");
    }
}

// The questions that say which verbs a node offers read no built-in type's source, so the record they are handed
// stays where it is.
void theVerbsOfABuiltInTypeAreAskedWithoutReadingItsSource() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto& host = detail::access(ui);
    int reads = 0;
    ButtonAdder adder{ui};
    const auto source = [&]<class T>(T value) {
        return Source<T>{[&, value] { ++reads; adder(); return value; },
                         [](std::function<void()>) { return std::function<void()>([] {}); }};
    };
    const auto accepted = [](const auto&) { return Result{}; };
    auto field = test::requireValue(ui.addTextField({.id = "text", .label = u"Text"}));
    check(bool(field.connectSource(source(std::u16string(u"x")))) && bool(field.connectConfirmed(accepted)), "text field");
    auto checkbox = test::requireValue(ui.addCheckbox({.id = "checkbox", .label = u"Check"}));
    check(bool(checkbox.connectSource(source(false))) && bool(checkbox.connectConfirmed(accepted)), "checkbox");
    auto radio = test::requireValue(ui.addRadioGroup({.id = "radio", .label = u"Radio"}, twoOptions()));
    check(bool(radio.connectSource(source(std::optional<OptionValue>(OptionValue{"a"})))) &&
              bool(radio.connectConfirmed(accepted)), "radio group");
    auto slider = test::requireValue(ui.addSlider({.id = "slider", .label = u"Slider"}, {0, 100, 10}));
    check(bool(slider.connectSource(source(20))) && bool(slider.connectConfirmed(accepted)), "slider");
    auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown", .label = u"Drop"}, twoOptions()));
    check(bool(dropdown.connectSource(source(std::optional<OptionValue>(OptionValue{"a"})))) &&
              bool(dropdown.connectConfirmed(accepted)), "dropdown");
    auto list = test::requireValue(ui.addList({.id = "list", .label = u"List"}, twoOptions()));
    check(bool(list.connectSource(source(std::optional<OptionValue>(OptionValue{"a"})))) &&
              bool(list.connectImmediate([](const Change<ListHandle>&) { return Result{}; })), "list");
    auto progress = test::requireValue(ui.addProgress({.id = "progress", .label = u"Progress"}));
    check(bool(progress.connectSource(source(20))), "progress");
    auto label = test::requireValue(ui.addLabel({.id = "label"}));
    check(bool(label.connectSource(source(std::u16string(u"Label")))), "label");
    auto button = test::requireValue(ui.addButton({.id = "button", .label = u"Button"}));
    button.bind([] { return Result{}; });
    test::requireValue(ui.addTabs({.id = "tabs", .label = u"Tabs"}, twoPages()));
    test::requireValue(ui.addNavigationList({.id = "navigation_list", .label = u"Nav"}, twoPages(), {"a"}));
    for (const std::string id : {"text", "checkbox", "radio", "slider", "dropdown", "list", "progress", "label",
                                 "button", "tabs", "navigation_list"}) {
        const auto snapshot = host.describe(id);
        check(snapshot.has_value(), "describe");
        for (bool item : {false, true}) {
            const auto before = host.snapshotVerbs(*host.find(id), *snapshot, item);
            reads = 0;
            adder.armed = true;
            const auto verbs = host.snapshotVerbs(*host.find(id), *snapshot, item);
            check(reads == 0 && adder.added == 0, "no source is read while the verbs are asked");
            check(verbs == before && (item || verbs == snapshot->verbs), "the verbs are the component's");
            adder.armed = false;
        }
    }
}

// The debug build's missing-name check asks each placed component for its description after it is arranged.
void aPlacedTypeThatReadsItsSourceWhenDescribedSurvivesTheNameCheck() {
    AsksAfterItsRead type;
    detail::ScopedComponentType registration(asksAfterItsReadKind, type);
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{asksAfterItsReadKind, {.id = "asks", .label = u"A label long enough to live on the heap"}}});
    ButtonAdder adder{ui};
    type.source = detail::InstalledRead<int>([&] { adder(); return 5; });
    adder.armed = true;
    test::FakeMeasure measure;
    ScrollState scroll;
    const auto handle = host.handleFor<ButtonHandle>("asks");
    const auto frame = arrange(layout::component(handle), ui, webAppearance(), measure, 300, 400, 1.f, scroll);
    check(bool(frame.result) && frame.find(handle), "the type is placed");
#ifndef NDEBUG
    check(adder.added == 64, "the name check read the source, which added every button");
#else
    // The check is left out of this build, so arranging this type runs no source.
    check(adder.armed && adder.added == 0, "arranging the type reads no source");
#endif
}

// A source may remove the component it is read for. The layer then answers for a component that takes no input.
void theLayerAnswersForARecordItsSourceRemoved() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto field = test::requireValue(ui.addTextField({.id = "original", .label = u"A label long enough to live on the heap"}));
    test::requireValue(ui.addButton({.id = "stays", .label = u"Stays"}));
    const auto read = detail::readOf(detail::access(ui), {"original"});
    check(read && read->readSource(detail::InstalledRead<bool>([&] { return bool(field.remove()); }), "remove") == true,
          "the source removed the component");
    check(!detail::access(ui).find("original"), "the record is gone");
    check(read->id() == "original" && read->label().empty() && !read->enabled() && read->readOnly(),
          "a removed component reads as a disabled, read-only one without content");
}

void aLabelDescribesItselfWhenItsSourceAddsComponents() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    test::requireValue(ui.addTextField({.id = "field", .value = u"hello"}));
    auto shown = test::requireValue(ui.addLabel({.id = "shown"}));
    ButtonAdder adder{ui};
    check(bool(shown.connectSource(std::function<std::u16string()>([&] { adder(); return std::u16string(u"shown text"); }))), "the label's source is connected");
    adder.armed = true;
    const auto snapshot = test::requireValue(shown.describe());
    check(adder.added == 64, "the source added every button while the label was described");
    check(snapshot.id == "shown" && snapshot.kind == ComponentKind::label, "the snapshot names the label");
    check(snapshot.value == u"shown text", "the snapshot holds the text the source returned");
    check(snapshot.name == snapshot.value, "a label is named by its own text");
    check(snapshot.labels.empty() && snapshot.verbs == test::requireValue(ui.semantics().get({"shown"})).verbs, "the verbs match a later read");
}

void aTextFieldDescribesItselfWhenItsNameLabelSourceAddsComponents() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto field = test::requireValue(ui.addTextField({.id = "field", .value = u"hello"}));
    auto name = test::requireValue(ui.addLabel({.id = "name", .target = "field", .labelKind = LabelKind::name}));
    // A component after the name label: the walk over the components has another one to visit once the source returned.
    test::requireValue(ui.addButton({.id = "after"}));
    ButtonAdder adder{ui};
    check(bool(name.connectSource(std::function<std::u16string()>([&] { adder(); return std::u16string(u"field name"); }))), "the name label's source is connected");
    adder.armed = true;
    const auto snapshot = test::requireValue(field.describe());
    check(adder.added == 64, "the source added every button while the field was described");
    check(snapshot.value == u"hello", "the snapshot holds the field's value");
    check(snapshot.name == u"field name", "the snapshot is named by the name label");
    check(snapshot.labels == std::vector<std::string>{"name"}, "the snapshot lists only the name label");
}

void aProgressBarDescribesItselfWhenItsSourceAddsComponents() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto progress = test::requireValue(ui.addProgress({.id = "progress", .label = u"Progress"}));
    ButtonAdder adder{ui};
    Source<int> source;
    source.read = [&] { adder(); return 40; };
    source.subscribe = [](std::function<void()>) { return std::function<void()>([] {}); };
    check(bool(progress.connectSource(std::move(source))), "the progress source is connected");
    adder.armed = true;
    const auto snapshot = test::requireValue(progress.describe());
    check(adder.added == 64, "the source added every button while the progress bar was described");
    check(snapshot.id == "progress" && snapshot.numericValue == 40 && snapshot.value == u"40%", "the snapshot holds the value the source returned");
    check(snapshot.verbs == test::requireValue(ui.semantics().get({"progress"})).verbs, "the verbs match a later read");
}

// Layout runs application code whenever it reads a source (the component's own, or that of a label naming it) and
// whenever it measures text. The code may add components, which moves every record, or remove the component being
// arranged. Every built-in type is arranged
// directly (placing), in a scroll viewport (a measuring pass first) and in a row (naturalWidth, measuring and placing),
// with the application code acting at each of its calls in turn; the frame must be the one undisturbed code gives.
struct Subject {
    const char* name;
    ComponentHandle (*make)(Ui&, const std::function<void()>& onRead);
    bool readsSource = true; // the type's own arranging does; a drawing area is read by the debug name check alone
    bool removable = true; // tabs and navigation lists have no remove()
    bool measures = true; // a drawing area places no text, so arranging it never calls the text measure
};
template <class Handle> ComponentHandle namedBySource(Ui& ui, Handle handle, const std::function<void()>& onRead) {
    auto name = test::requireValue(ui.addLabel({.id = "name", .target = "subject", .labelKind = LabelKind::name}));
    check(bool(name.connectSource(std::function<std::u16string()>([onRead] { onRead(); return std::u16string(u"Name from the source"); }))),
          "connect the name label's source");
    return handle;
}
const char16_t* const longLabel = u"A label long enough to live on the heap";
ComponentConfig subjectConfig() { return {.id = "subject", .label = longLabel, .enabled = false}; }
const Subject subjects[] = {
    {"label", [](Ui& ui, const std::function<void()>& onRead) -> ComponentHandle {
         auto label = test::requireValue(ui.addLabel({.id = "subject", .textAlign = TextAlign::center, .lineSpacing = 2.0}));
         check(bool(label.connectSource(std::function<std::u16string()>([onRead] { onRead(); return std::u16string(u"12\nbb"); }))), "label source");
         return label;
     }},
    {"justified label", [](Ui& ui, const std::function<void()>& onRead) -> ComponentHandle {
         auto label = test::requireValue(ui.addLabel({.id = "subject", .textAlign = TextAlign::distribute,
                                                      .justifyMethod = JustifyMethod::perCharacter}));
         check(bool(label.connectSource(std::function<std::u16string()>([onRead] { onRead(); return std::u16string(u"ab cd\nef"); }))), "label source");
         return label;
     }},
    {"vertical label", [](Ui& ui, const std::function<void()>& onRead) -> ComponentHandle {
         auto label = test::requireValue(ui.addLabel({.id = "subject", .writingMode = WritingMode::vertical, .verticalDigits = 2}));
         check(bool(label.connectSource(std::function<std::u16string()>([onRead] {
                   onRead();
                   return std::u16string(u"12\n12\n12\n12\n12\n12\n12\n12\n12\n12\n12\n12\n12\n12\n12\n12");
               }))), "label source");
         return label;
     }},
    {"text field", [](Ui& ui, const std::function<void()>& onRead) {
         auto config = subjectConfig();
         config.value = u"A value long enough to live on the heap";
         config.readOnly = true;
         return namedBySource(ui, test::requireValue(ui.addTextField(config)), onRead);
     }},
    {"multi-line text field", [](Ui& ui, const std::function<void()>& onRead) {
         auto config = subjectConfig();
         config.value = u"first paragraph\nsecond paragraph";
         config.multiline = true;
         config.textAlign = TextAlign::center;
         config.lineSpacing = 2.0;
         config.paragraphSpacing = 10;
         return namedBySource(ui, test::requireValue(ui.addTextField(config)), onRead);
     }},
    {"button", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addButton(subjectConfig())), onRead);
     }},
    {"checkbox", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addCheckbox(subjectConfig())), onRead);
     }},
    {"radio group", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addRadioGroup(subjectConfig(), twoOptions())), onRead);
     }},
    {"slider", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addSlider(subjectConfig(), {0, 100, 10})), onRead);
     }},
    {"dropdown", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addDropdown(subjectConfig(), twoOptions())), onRead);
     }},
    {"list", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addList(subjectConfig(), twoOptions())), onRead);
     }},
    {"tabs", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addTabs(subjectConfig(), twoPages())), onRead);
     }, true, false},
    {"navigation list", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addNavigationList(subjectConfig(), twoPages(), {"a"})), onRead);
     }, true, false},
    {"progress", [](Ui& ui, const std::function<void()>& onRead) {
         auto progress = test::requireValue(ui.addProgress(subjectConfig()));
         Source<int> source;
         source.read = [onRead] { onRead(); return 40; };
         source.subscribe = [](std::function<void()>) { return std::function<void()>([] {}); };
         check(bool(progress.connectSource(std::move(source))), "progress source");
         return namedBySource(ui, progress, onRead);
     }},
    {"drawing area", [](Ui& ui, const std::function<void()>& onRead) {
         return namedBySource(ui, test::requireValue(ui.addDrawingArea(subjectConfig())), onRead);
     }, false, true, false},
};
enum class Arrangement { direct, scrolled, inRow };
// removesEarlier: a component whose record is ahead of the subject's is removed, and semantic events dispatched, while
// the subject is arranged.
enum class Interference { none, adds, removes, removesAndAdds, removesEarlier };
enum class Caller { source, measure };

// Every placed number and string of the frame's items.
std::string placed(const Frame& frame) {
    std::ostringstream out;
    const auto rect = [&](const Rect& r) { out << r.x << ',' << r.y << ',' << r.w << ',' << r.h << ' '; };
    const auto text = [&](std::u16string_view value) { for (const char16_t unit : value) out << static_cast<int>(unit) << '.'; };
    const auto segments = [&](const std::vector<TextSegment>& all) {
        for (const auto& part : all) out << part.begin << '-' << part.end << '@' << part.x << '+' << part.width << ' ';
    };
    const auto lines = [&](const std::vector<Line>& all) {
        out << '[';
        for (const auto& line : all) {
            rect(line.bounds); text(line.text); segments(line.segments); out << ' ';
        }
        out << ']';
    };
    for (const auto& p : frame.items) {
        out << p.id << ':' << p.textSize << ' ' << p.captionSize << ' ';
        rect(p.bounds);
        lines(p.lines); lines(p.labelLines); lines(p.descriptionLines); lines(p.errorLines);
        for (const auto& option : p.options) rect(option);
        rect(p.sliderTrack); rect(p.progressTrack); rect(p.progressFill);
        rect(p.textField.editor); rect(p.view.text); rect(p.view.track);
        for (const auto& line : p.view.lines) {
            out << line.begin << '-' << line.end << '@' << line.top << '+' << line.shift << ' ';
            segments(line.segments);
        }
        out << p.run.width << ' ' << p.offset << ' ' << p.shift << ' ' << p.textTop << ';';
    }
    return out.str();
}
struct Arranged { std::string frame; bool acted = false, kept = false; int added = 0; };
Arranged arrangeSubject(const Subject& subject, Arrangement arrangement, Interference interference, int skip,
                        Caller caller = Caller::source) {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ButtonAdder act{ui};
    Arranged result;
    ComponentHandle handle;
    act.skip = skip;
    act.adds = interference == Interference::adds || interference == Interference::removesAndAdds ||
               interference == Interference::removesEarlier;
    std::optional<ButtonHandle> earlier;
    Subscription subscription;
    if (interference == Interference::removesEarlier) earlier = test::requireValue(ui.addButton({.id = "earlier"}));
    act.first = [&] {
        if (interference == Interference::removes || interference == Interference::removesAndAdds)
            check(std::visit([](const auto& target) {
                      if constexpr (requires { target.remove(); }) return bool(target.remove());
                      else return false;
                  }, handle), "the source removed the component");
        if (earlier) {
            // The pass holds the record until it ends. A snapshot reads sources in no operation, as the capture ahead of
            // the pass does, so there remove() itself commits.
            const bool outsideOperations = detail::TestProbe::readingSnapshot(detail::access(ui));
            check(bool(earlier->remove()), "the earlier component is removed");
            const bool pending = detail::access(ui).find("earlier") != nullptr;
            check(pending || outsideOperations, "a removal made during the pass is left pending");
            ui.semantics().dispatchEvents();
            check((detail::access(ui).find("earlier") != nullptr) == pending, "dispatching commits no pending removal");
        }
    };
    handle = subject.make(ui, [&] { if (caller == Caller::source) act(); });
    if (earlier) {
        // The record that takes the subject's old place, and an undelivered event for dispatchEvents() to send.
        subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
        check(bool(ui.addButton({.id = "later", .label = u"Another component"})), "the later component is added");
    }
    auto node = std::visit([&](const auto& target) -> layout::Node {
        if constexpr (std::is_same_v<std::decay_t<decltype(target)>, std::monostate>) return {};
        else if constexpr (std::is_same_v<std::decay_t<decltype(target)>, LabelHandle>) {
            // The shorter height a sideways-scrolling vertical label wraps for.
            return std::string_view(subject.name) == "vertical label" ? layout::verticalText(target, 90) : layout::component(target);
        }
        else if constexpr (std::is_same_v<std::decay_t<decltype(target)>, DrawingAreaHandle>) return layout::drawingArea(target, 40);
        else return layout::component(target);
    }, handle);
    ScrollState scroll;
    if (arrangement == Arrangement::scrolled) node = layout::scroll(std::move(node));
    if (arrangement == Arrangement::inRow) node = layout::row({std::move(node)});
    CallingMeasure measure;
    measure.call = [&] { if (caller == Caller::measure) act(); };
    const bool disturbs = interference != Interference::none;
    act.armed = disturbs;
    const auto frame = arrange(node, ui, webAppearance(), measure, 300, 400, 1.f, scroll);
    check(bool(frame.result), "the page is arranged");
    result.frame = placed(frame);
    if (earlier && !act.armed && disturbs) {
        check(!detail::access(ui).find("earlier"), "the earlier component is removed after the pass");
        // Its record is gone, so every later one has moved.
        check(placed(arrange(node, ui, webAppearance(), measure, 300, 400, 1.f, scroll)) == result.frame,
              "the page is arranged the same after the records moved");
    }
    result.kept = detail::access(ui).find("subject") != nullptr;
    result.acted = disturbs && !act.armed;
    result.added = act.added;
    return result;
}
void layoutSurvivesApplicationCode(Interference interference, Interference baseline, Caller caller) {
    const bool removesSubject = interference == Interference::removes || interference == Interference::removesAndAdds;
    for (const auto& subject : subjects)
        if (subject.removable || !removesSubject)
        for (const auto arrangement : {Arrangement::direct, Arrangement::scrolled, Arrangement::inRow}) {
            const auto context = std::string(subject.name) + ", arrangement " + std::to_string(static_cast<int>(arrangement));
            int reads = 0;
            for (;; ++reads) {
                const auto disturbed = arrangeSubject(subject, arrangement, interference, reads, caller);
                if (!disturbed.acted) break;
                const auto expected = arrangeSubject(subject, arrangement, baseline, reads, caller);
                const auto at = context + ", call " + std::to_string(reads + 1);
                if (interference != Interference::removes) check(disturbed.added == 64, (at + ": every button was added").c_str());
                check(disturbed.kept == !removesSubject, (at + ": the component is kept unless removed").c_str());
                check(disturbed.frame == expected.frame, (at + ": the frame is the component's own").c_str());
            }
            if (caller == Caller::measure)
                check((reads > 0) == subject.measures, (context + ": arranging calls the text measure or not, as named").c_str());
            else if (subject.readsSource)
                check(reads > 0, (context + ": arranging reads the source").c_str());
        }
}
void everyTypeKeepsItsLayoutWhenASourceAddsComponents() {
    layoutSurvivesApplicationCode(Interference::adds, Interference::none, Caller::source);
}
void everyTypeKeepsItsLayoutWhenItsTextMeasureAddsComponents() {
    layoutSurvivesApplicationCode(Interference::adds, Interference::none, Caller::measure);
}
// A removal made while arranging is committed after the pass. So what the pass places here does not depend on whether
// the same code also added components.
void everyTypeKeepsItsLayoutWhenASourceRemovesItAndAddsComponents() {
    layoutSurvivesApplicationCode(Interference::removesAndAdds, Interference::removes, Caller::source);
}
// Semantic events dispatched while arranging leave a removal pending, also of a component ahead of this one. Every
// later access still reads the component's record, which the added buttons move during the pass and the committed
// removal moves after it.
void everyTypeKeepsItsLayoutWhenASourceRemovesAnEarlierComponent() {
    layoutSurvivesApplicationCode(Interference::removesEarlier, Interference::none, Caller::source);
}
void everyTypeKeepsItsLayoutWhenItsTextMeasureRemovesAnEarlierComponent() {
    layoutSurvivesApplicationCode(Interference::removesEarlier, Interference::none, Caller::measure);
}
// What a removal alone does: placed directly, the pass still places the component it started on. In a viewport or a
// row, a pass ahead of the placement sees the removal and the component is left out.
void aSourceThatRemovesTheArrangedComponentEndsItAfterThePass() {
    for (const auto& subject : subjects) {
        if (!subject.readsSource || !subject.removable) continue;
        for (const auto arrangement : {Arrangement::direct, Arrangement::scrolled, Arrangement::inRow}) {
            const auto context = std::string(subject.name) + ", arrangement " + std::to_string(static_cast<int>(arrangement));
            const auto whole = arrangeSubject(subject, arrangement, Interference::none, 0);
            const auto removed = arrangeSubject(subject, arrangement, Interference::removes, 0);
            check(removed.acted && !removed.kept, (context + ": the component is gone after the pass").c_str());
            check(removed.frame == (arrangement == Arrangement::direct ? whole.frame : std::string()),
                  (context + ": placed, or left out, as the pass saw the removal").c_str());
        }
    }
}

// A scrolling text's viewport asks the measure for a line height and the label for its line spacing to set the step of
// one arrow key.
void aScrollingLabelKeepsItsRowWhenItsTextMeasureAddsComponents() {
    int calls = 0;
    for (int skip = 0;; ++skip, ++calls) {
        auto uiOwner = test::createUi();
        auto& ui = *uiOwner;
        auto label = test::requireValue(ui.addLabel({.id = "subject", .value = u"1\n2\n3\n4\n5\n6\n7\n8", .lineSpacing = 2.0}));
        ButtonAdder adder{ui};
        adder.skip = skip;
        adder.armed = true;
        CallingMeasure measure;
        measure.call = [&] { adder(); };
        ScrollState page, inner;
        const auto frame = arrange(layout::scrollText(label, inner, 100), ui, webAppearance(), measure, 300, 400, 1.f, page);
        check(bool(frame.result), "the page is arranged");
        if (!adder.added) break;
        auto& host = detail::access(ui);
        check(adder.added == 64 && bool(host.focus("subject")) && bool(host.keyDown({.key = Key::down})),
              "the overflowing label takes the key");
        check(inner.offset == 48, ("call " + std::to_string(skip + 1) + ": one step is the label's own row").c_str());
    }
    check(calls > 0, "arranging the scrolling label calls the text measure");
}

// What arranging takes from the record after application code ran is what that code left there: a change a source or a
// text measure makes to the component being arranged is laid out by the same pass.
struct Change {
    const char* name;
    ComponentHandle (*make)(Ui&, const std::function<void()>& onRead);
    Result (*apply)(const ComponentHandle&);
    bool byMeasure = true; // false: the value is taken before the first text measure of the pass
};
const char16_t* const wrappingText = u"aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll mmmm\nnn";
ComponentHandle flowLabel(Ui& ui, const std::function<void()>& onRead) {
    auto label = test::requireValue(ui.addLabel({.id = "subject", .textAlign = TextAlign::justify}));
    check(bool(label.connectSource(std::function<std::u16string()>([onRead] { onRead(); return std::u16string(wrappingText); }))),
          "label source");
    return label;
}
ComponentHandle columnLabel(Ui& ui, const std::function<void()>& onRead) {
    auto label = test::requireValue(ui.addLabel({.id = "subject", .writingMode = WritingMode::vertical}));
    check(bool(label.connectSource(std::function<std::u16string()>([onRead] { onRead(); return std::u16string(u"123\n45"); }))),
          "label source");
    return label;
}
ComponentHandle singleLineField(Ui& ui, const std::function<void()>& onRead) {
    return namedBySource(ui, test::requireValue(ui.addTextField({.id = "subject", .value = u"ab"})), onRead);
}
ComponentHandle multiLineField(Ui& ui, const std::function<void()>& onRead) {
    return namedBySource(ui, test::requireValue(ui.addTextField({.id = "subject", .value = wrappingText, .multiline = true,
                                                                 .textAlign = TextAlign::justify})), onRead);
}
template <class Handle> const Handle& as(const ComponentHandle& handle) { return std::get<Handle>(handle); }
const Change changes[] = {
    {"label alignment", flowLabel, [](const ComponentHandle& h) { return as<LabelHandle>(h).setTextAlign(TextAlign::right); }, false},
    {"label justify method", flowLabel, [](const ComponentHandle& h) { return as<LabelHandle>(h).setJustifyMethod(JustifyMethod::perCharacter); }},
    {"label line spacing", flowLabel, [](const ComponentHandle& h) { return as<LabelHandle>(h).setLineSpacing(2.0); }},
    {"label paragraph spacing", flowLabel, [](const ComponentHandle& h) { return as<LabelHandle>(h).setParagraphSpacing(10); }},
    {"label vertical digits", columnLabel, [](const ComponentHandle& h) { return as<LabelHandle>(h).setVerticalDigits(0); }},
    {"text field enabled", singleLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).enable(false); }},
    {"text field read-only", singleLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).readOnly(true); }},
    {"text field alignment", singleLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).setTextAlign(TextAlign::right); }},
    {"text field line spacing", singleLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).setLineSpacing(2.0); }},
    {"multi-line enabled", multiLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).enable(false); }},
    {"multi-line read-only", multiLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).readOnly(true); }},
    {"multi-line alignment", multiLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).setTextAlign(TextAlign::right); }},
    {"multi-line justify method", multiLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).setJustifyMethod(JustifyMethod::perCharacter); }},
    {"multi-line line spacing", multiLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).setLineSpacing(2.0); }},
    {"multi-line paragraph spacing", multiLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).setParagraphSpacing(10); }},
    {"multi-line visible lines", multiLineField, [](const ComponentHandle& h) { return as<TextFieldHandle>(h).setVisibleLines(7); }},
};
enum class ChangeAt { never, before, sourceRead, measure };
std::string arrangeChanged(const Change& change, ChangeAt at) {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ComponentHandle handle;
    ButtonAdder act{ui};
    act.adds = false; // nothing moves: only the change itself is at stake
    act.first = [&] { check(bool(change.apply(handle)), (std::string(change.name) + ": the change is accepted").c_str()); };
    handle = change.make(ui, [&] { if (at == ChangeAt::sourceRead) act(); });
    if (at == ChangeAt::before) check(bool(change.apply(handle)), "the change is accepted");
    const auto node = std::visit([](const auto& target) -> layout::Node {
        if constexpr (std::is_same_v<std::decay_t<decltype(target)>, std::monostate>) return {};
        else return layout::component(target);
    }, handle);
    CallingMeasure measure;
    measure.call = [&] { if (at == ChangeAt::measure) act(); };
    act.armed = at == ChangeAt::sourceRead || at == ChangeAt::measure;
    ScrollState scroll;
    const auto frame = arrange(node, ui, webAppearance(), measure, 300, 400, 1.f, scroll);
    check(bool(frame.result), "the page is arranged");
    check(!act.armed, (std::string(change.name) + ": the application code ran").c_str());
    return placed(frame);
}
void aChangeMadeWhileArrangingIsLaidOutByTheSamePass() {
    std::string stale;
    for (const auto& change : changes) {
        const auto unchanged = arrangeChanged(change, ChangeAt::never);
        const auto changed = arrangeChanged(change, ChangeAt::before);
        check(unchanged != changed, (std::string(change.name) + ": the change shows in the layout").c_str());
        if (arrangeChanged(change, ChangeAt::sourceRead) != changed) stale += std::string(change.name) + " (source); ";
        if (change.byMeasure && arrangeChanged(change, ChangeAt::measure) != changed) stale += std::string(change.name) + " (measure); ";
    }
    check(stale.empty(), ("laid out without the change: " + stale).c_str());
}

// The step of a scrolling text's arrow key follows the line spacing its text measure left, at whichever call it changed it.
void aScrollingLabelStepsByTheSpacingItsTextMeasureLeft() {
    std::string stale;
    int calls = 0;
    for (int skip = 0;; ++skip, ++calls) {
        auto uiOwner = test::createUi();
        auto& ui = *uiOwner;
        auto label = test::requireValue(ui.addLabel({.id = "subject", .value = u"1\n2\n3\n4\n5\n6\n7\n8"}));
        ButtonAdder act{ui};
        act.adds = false;
        act.skip = skip;
        act.first = [&] { check(bool(label.setLineSpacing(2.0)), "the change is accepted"); };
        act.armed = true;
        CallingMeasure measure;
        measure.call = [&] { act(); };
        ScrollState page, inner;
        const auto frame = arrange(layout::scrollText(label, inner, 100), ui, webAppearance(), measure, 300, 400, 1.f, page);
        check(bool(frame.result), "the page is arranged");
        if (act.armed) break;
        auto& host = detail::access(ui);
        check(bool(host.focus("subject")) && bool(host.keyDown({.key = Key::down})), "the overflowing label takes the key");
        if (inner.offset != 48) stale += "call " + std::to_string(skip + 1) + " stepped " + std::to_string(inner.offset) + "; ";
    }
    check(calls > 0, "arranging the scrolling label calls the text measure");
    check(stale.empty(), stale.c_str());
}

void theReadLayerReadsTheSourceAsApplicationCode() {
    Layered layered;
    detail::ScopedComponentType registration(layeredKind, layered);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{layeredKind, {.id = "layered", .label = u"Layered"}}});
    detail::ComponentWrite context(host, *host.find("layered"));
    const auto install = [&](detail::InstalledRead<int> source) {
        check(bool(context.updateInstance("Install layered test source", [&](detail::ComponentWrite::Instance& instance) -> Result {
            auto* state = instance.state<LayeredState>();
            check(state != nullptr, "the framework keeps the state the type created");
            state->source = std::move(source);
            return {};
        })), "the layered source was installed");
    };
    install(detail::InstalledRead<int>([] { return 8; }));
    check(test::requireValue(ui.semantics().get({"layered"})).numericValue == 8, "the source is read through the read layer");
    install(detail::InstalledRead<int>([]() -> int { throw std::runtime_error("source failed"); }));
    check(!ui.semantics().get({"layered"}) && host.stopped(), "a source that throws stops the UI environment (ADR 0022), though the layer is read-only");
}

// What the selection types (radio group, dropdown, list, slider) ask of the shared UI foundation, through the same two layers
// (ADR 0024): the options they may offer, the popup, the row the pointer armed, the menu rows, the value drag and the
// animation of their own thumb. The read layer only asks; the write layer also changes.
template <class Layer> concept AsksOptions = requires(Layer& c) {
    c.availableOption(OptionValue{}); c.popupOpen(); c.armed(); c.motionEnabled(); c.valueDrag(); c.animatedRatio();
};
template <class Layer> concept ArmsThePointer = requires(Layer& c) { c.armPointer(); };
template <class Layer> concept SetsError = requires(Layer& c) { c.setError(std::u16string()); };
template <class Layer> concept Notifies = requires(Layer& c) { c.notify(); };
template <class Layer> concept ControlsItsPopup = requires(Layer& c) { c.openPopup(); c.closePopup(); };
template <class Layer> concept Animates = requires(Layer& c) { c.animate(0.0, 1.0); c.cancelAnimation(); };
template <class Layer> concept RevealsItself = requires(Layer& c) { c.requestReveal(); };
template <class Layer> concept ObservesBlur = requires(Layer& c) { c.onBlur(std::function<void()>{}); };
template <class Layer> concept RunsInput = requires(Layer& c) { c.scoped([] { return 1; }); };
static_assert(AsksOptions<const detail::ComponentRead> && AsksOptions<detail::ComponentWrite>);
static_assert(!ArmsThePointer<const detail::ComponentRead> && !SetsError<const detail::ComponentRead> && !Notifies<const detail::ComponentRead>);
static_assert(!ControlsItsPopup<const detail::ComponentRead> && !Animates<const detail::ComponentRead> && !RevealsItself<const detail::ComponentRead>);
static_assert(!ObservesBlur<const detail::ComponentRead> && !RunsInput<const detail::ComponentRead>);
static_assert(ArmsThePointer<detail::ComponentWrite> && SetsError<detail::ComponentWrite> && Notifies<detail::ComponentWrite>);
static_assert(ControlsItsPopup<detail::ComponentWrite> && Animates<detail::ComponentWrite> && RevealsItself<detail::ComponentWrite>);
static_assert(ObservesBlur<detail::ComponentWrite> && RunsInput<detail::ComponentWrite>);

struct ChoosingState final : detail::InstanceState {
    ScrollState scroll;
    bool reveal = false;
    std::optional<OptionValue> candidate;
    mutable std::vector<std::string> events;
};
class Choosing final : public detail::ComponentType {
public:
    mutable bool live = true;
    mutable std::vector<int> dragXs;
    std::string_view name() const override { return "choosing"; }
    Role role() const override { return Role::dropdown; }
    bool opensPopup() const override { return true; }
    bool hasRowCursor() const override { return true; }
    std::unique_ptr<detail::InstanceState> createState(const detail::Component&) const override { return std::make_unique<ChoosingState>(); }
    ComponentHandle handle(const detail::HandleIssuer& c) const override { return c.handle<ButtonHandle>(); }
    void arrange(detail::ComponentLayout& layout) const override { layout.placement.bounds = {0, 0, 80, 30}; }
    void paint(detail::ComponentPaint& paint) const override { paint.fill(paint.placement.bounds, {17, 91, 173}); }
    std::optional<detail::PopupParts> popup(const detail::ComponentRead& c) const override {
        std::optional<detail::PopupParts> parts;
        c.inspectInstance("Choosing: popup snapshot", [&](const detail::ComponentRead::Instance& instance, bool) -> Result {
            const auto* state = instance.state<ChoosingState>();
            state->events.push_back("popup");
            parts = detail::PopupParts{state->scroll.offset, state->reveal, state->candidate, 2};
            return {};
        });
        return parts;
    }
    Result focusArrived(detail::ComponentWrite& c) const override { return record(c, "focus"); }
    bool handlesKey(const detail::ComponentRead&, KeyPress) const override { return true; }
    Result keyDown(detail::ComponentWrite& c, KeyPress key) const override {
        if (key.key == Key::enter) c.openPopup();
        if (key.key == Key::down) c.closePopup();
        if (key.key == Key::space) { c.setError(u"wrong"); c.requestReveal(); (void)c.notify(); c.invalidate(); }
        return {};
    }
    void pointerDown(detail::ComponentWrite& c, std::optional<std::size_t> option) const override {
        c.armPointer(option, option ? std::optional<OptionValue>(OptionValue{"row" + std::to_string(*option)}) : std::nullopt);
    }
    Result pointerUp(detail::ComponentWrite& c, const detail::PointerRelease& release) const override {
        return record(c, "up:" + release.pressedValue.value_or(OptionValue{"none"}).id);
    }
    std::optional<OptionValue> menuCursor(const detail::ComponentRead&) const override { return OptionValue{"cursor"}; }
    Result checkMenuItem(const detail::ComponentRead& c, const OptionValue& item) const override {
        return record(c, "check:" + item.id);
    }
    void menuRowChosen(detail::ComponentWrite& c, const OptionValue& item) const override {
        record(c, "chosen:" + item.id);
    }
    std::optional<Query<OptionValue>> menuRow(const detail::ComponentRead&, std::size_t option) const override {
        return Query<OptionValue>{Status::ok, {}, OptionValue{"row" + std::to_string(option)}};
    }
    bool beginValueDrag(detail::ComponentWrite& c, const Placement&, int, float) const override {
        return bool(record(c, "begin"));
    }
    Result valueDragMoved(detail::ComponentWrite& c) const override {
        dragXs.push_back(c.valueDrag()->x);
        return {};
    }
    void valueDragEnded(detail::ComponentWrite& c, const detail::ValueDrag& drag, bool release) const override {
        record(c, release ? "released" : "interrupted");
        if (release && drag.held) c.animate(0.25, 0.75);
    }
    bool transitionLive(const detail::InstanceState*) const override { return live; }
private:
    static Result record(const detail::ComponentRead& c, std::string event) {
        return c.inspectInstance("Choosing: record test event", [&](const detail::ComponentRead::Instance& instance, bool) -> Result {
            instance.state<ChoosingState>()->events.push_back(std::move(event));
            return {};
        });
    }
};
constexpr auto choosingKind = static_cast<ComponentKind>(103);

void aTypeWrittenAgainstTheComponentContextTakesPartInPopupsRowsMenusAndValueDrags() {
    Choosing choosing;
    detail::ScopedComponentType registration(choosingKind, choosing);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{choosingKind, {.id = "choosing", .label = u"Choosing"}}});
    const auto events = [&] {
        const auto context = detail::readOf(host, {"choosing"});
        std::vector<std::string> result;
        context->inspectInstance("Read choosing test events", [&](const detail::ComponentRead::Instance& instance, bool) -> Result {
            result = instance.state<ChoosingState>()->events;
            return {};
        });
        return result;
    };
    const auto has = [&](const std::string& event) {
        const auto all = events(); return std::find(all.begin(), all.end(), event) != all.end();
    };
    // The focus arrives at the type through the write layer.
    check(bool(host.focus("choosing")) && has("focus"), "the type is told the focus arrived");
    // A key reaches the type's write layer, which opens and closes the popup and answers the shared services for itself.
    check(bool(host.keyDown({.key = Key::enter})) && host.popupOpen("choosing"), "the type opens its own popup");
    check(host.popupParts("choosing").has_value() && has("popup"), "the popup parts come from the type");
    check(bool(host.keyDown({.key = Key::down})) && !host.popupOpen("choosing"), "the type closes its own popup");
    check(bool(host.keyDown({.key = Key::space})), "the type sets its error, asks for a reveal and notifies");
    // A press arms the row and its value; the release comes back to the type with them.
    check(bool(host.pointerDown("choosing", 1u)) && bool(host.pointerUp("choosing", 1u)) && has("up:row1"), "the release carries the armed row's value");
    // The context menu asks the type for its cursor row, checks a row and hands it a chosen row.
    MenuItem mine;
    mine.id = "mine";
    mine.label = u"Mine";
    check(bool(ui.addContextMenu(host.layoutHandle("choosing"), {mine}, MenuMode::replace)), "a menu is attached");
    check(bool(host.openMenu("choosing", std::nullopt, OptionValue{"picked"})) && has("check:picked") && has("chosen:picked"), "the menu checks a row and the type is handed the chosen one");
    host.closeMenu();
    check(bool(host.menuPointerOpen("choosing", 3u, std::nullopt, MenuPosition{1, 1})), "the menu opens for the pointer's row");
    check(has("check:row3") && has("chosen:row3"), "the pointer's row came from the type");
    host.closeMenu();
    // A value drag: the type begins it, the foundation keeps its record and the type is told each move and the end.
    Placement pressed;
    pressed.id = "choosing";
    check(host.beginValueDrag(pressed, 10, 1.f), "the type begins a value drag");
    check(bool(host.pointerDown("choosing")), "the press arms the component");
    check(bool(host.sliderPointerDown("choosing", 40, {20, 0, 100, 10})) && !choosing.dragXs.empty() && choosing.dragXs.back() == 40, "the first move reaches the type with the drag record");
    check(bool(host.sliderPointer("choosing", 90)) && choosing.dragXs.back() == 90, "a later move does too");
    host.animationTime([] { return std::chrono::steady_clock::time_point{}; });
    check(bool(host.pointerUp("choosing")) && has("released"), "the release ends the drag");
    check(host.sliderAnimatedRatio("choosing").has_value() && host.animationRunning(), "the type's own animation runs while its transition is live");
    choosing.live = false;
    check(!host.sliderAnimatedRatio("choosing") && !host.animationRunning(), "a transition the type calls stale is not live");
}

// A type written against the component context that checks its own relationships, takes a press apart in both layers and
// asks the foundation for a reveal. Everything it learns it records, so the test reads what the context answered.
class Asker final : public detail::ComponentType {
public:
    ComponentHandle member;
    mutable std::vector<std::string> log;
    mutable std::optional<std::size_t> releasedRow;
    mutable bool applicationRan = false, applicationReturned = false;
    mutable std::function<void()> application;
    std::string_view name() const override { return "asker"; }
    Role role() const override { return Role::label; }
    ComponentHandle handle(const detail::HandleIssuer& c) const override { return c.handle<ButtonHandle>(); }
    void arrange(detail::ComponentLayout& layout) const override { layout.placement.bounds = {0, 0, 80, 30}; }
    void paint(detail::ComponentPaint& paint) const override { paint.fill(paint.placement.bounds, {17, 91, 173}); }
    bool ignoresPress(const detail::ComponentRead& c, std::optional<std::size_t> option) const override {
        log.push_back("ignores " + c.id());
        return option == std::optional<std::size_t>{1};
    }
    void pointerDown(detail::ComponentWrite& c, std::optional<std::size_t> option) const override { c.armPointer(option); }
    Result pointerUp(detail::ComponentWrite& c, const detail::PointerRelease& release) const override {
        log.push_back("up " + c.id() + " " + release.id);
        releasedRow = release.option;
        c.invalidate();
        return {};
    }
    Result keyDown(detail::ComponentWrite& c, KeyPress key) const override {
        if (key.key == Key::right) { c.requestReveal(); return {}; }
        if (key.key == Key::left) { applicationReturned = c.callApplication("Asker::keyDown: application", application); return {}; }
        const auto ask = [&](const char* what, bool answer) { log.push_back(std::string(what) + (answer ? " yes" : " no")); };
        ask("page member", c.eligiblePageMember(member).has_value());
        ask("page error", c.pageHasError(0));
        const auto error = c.labelTargetError();
        ask("label error", error && !error->empty());
        ask("focusInPage", c.focusInPage(0));
        ask("menu", c.hasMenu());
        ask("rendererFailed", c.rendererFailed());
        log.push_back(std::string("option ") + std::to_string(int(c.availableOption({"x"}).status)));
        return {};
    }
};
constexpr auto askerKind = static_cast<ComponentKind>(103);

void readsStayWithinTheComponentsRelationships() {
    Asker asker;
    detail::ScopedComponentType registration(askerKind, asker);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{askerKind, {.id = "asker", .target = "field", .labelKind = LabelKind::error}}});
    auto field = test::requireValue(ui.addTextField({.id = "field"}));
    auto error = test::requireValue(ui.addLabel({.id = "error", .target = "field", .labelKind = LabelKind::error}));
    auto tabs = test::requireValue(ui.addTabs({.id = "tabs"}, {{{"a"}, u"A", true, {field}}, {{"b"}, u"B", true, {}}}));
    auto loose = test::requireValue(ui.addButton({.id = "loose"}));
    check(bool(host.setError("field", u"Wrong")), "the member has an error");
    const auto items = test::requireValue(tabs.describe()).items;
    check(items.size() == 2 && items[0].invalid && !items[1].invalid, "only the page owning the field reports its error");
    check(test::requireValue(error.describe()).value == u"Wrong", "an error label sees its own target's error");
    check(bool(host.focus("asker")), "the unrelated type takes the focus");
    asker.member = loose;
    host.keyDown({.key = Key::up});
    check(asker.log == std::vector<std::string>({"page member no", "page error no", "label error no",
                                                "focusInPage no", "menu no", "rendererFailed no", "option 0"}),
          "a non-container cannot inspect a page member or another page, and a non-label cannot read an error");
    auto elsewhere = test::createUi();
    auto foreign = test::requireValue(elsewhere->addButton({.id = "loose"}));
    check(tabs.addMember({"b"}, foreign).status == Status::invalidValue && bool(tabs.addMember({"b"}, loose)),
          "only the local handle is eligible, even for identical IDs");
}
void aTypeTakesAPressThroughTheContextForms() {
    Asker asker;
    detail::ScopedComponentType registration(askerKind, asker);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{askerKind, {.id = "asker", .label = u"Asker"}}});
    auto sink = ui.addButton({.id = "sink"}).value.value();
    check(bool(sink.focus()), "the focus starts elsewhere");
    check(bool(host.pointerDown("asker", 1)) && host.focused() == "sink", "a press the type ignores neither focuses nor arms");
    check(asker.log == std::vector<std::string>({"ignores asker"}), "the type was asked through the read layer");
    check(bool(host.pointerDown("asker", 2)) && host.focused() == "asker", "a press it takes focuses it");
    check(bool(host.pointerUp("asker", 3)) && asker.releasedRow == std::optional<std::size_t>{3}, "the release reaches the type with the write layer");
    check(asker.log.back() == "up asker asker", "naming the component armed by the press");
}
void aTypeAsksTheFoundationForRevealAndRunsApplicationCode() {
    Asker asker;
    detail::ScopedComponentType registration(askerKind, asker);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    detail::TestProbe::seedTestComponents(host, {{askerKind, {.id = "asker", .label = u"Asker"}}});
    std::vector<std::string> revealed;
    host.onReveal([&](const std::string& id) { revealed.push_back(id); });
    check(bool(host.focus("asker")), "the asker takes the focus");
    host.keyDown({.key = Key::right});
    check(revealed == std::vector<std::string>({"asker"}), "the write layer asks the host to reveal the component itself");
    asker.application = [&] { asker.applicationRan = true; };
    host.keyDown({.key = Key::left});
    check(asker.applicationRan && asker.applicationReturned && !host.stopped(), "application code runs and its return is reported");
    asker.application = []() { throw std::runtime_error("application failed"); };
    host.keyDown({.key = Key::left});
    check(!asker.applicationReturned && host.stopped(), "application code that throws stops the UI environment (ADR 0022)");
}

// What the two paged types (tabs and the navigation list) ask of the shared UI foundation, pinned through public and host
// seams: the membership of components in pages, the focus and the overlays around a page change, and the press on a row.
void activatingAPageFinishesTheEditAndClosesTheMenu() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    auto field = ui.addTextField({.id = "edit"}).value.value();
    auto tabs = ui.addTabs({.id = "tabs"}, {{{"a"}, u"A", true, {field}}, {{"b"}, u"B", true, {}}}).value.value();
    check(bool(host.focus("edit")) && host.focused() == "edit", "the member of the active page holds the focus");
    check(bool(host.openMenu("edit", MenuPosition{5, 5}, std::nullopt)) && host.menuOpen(), "its menu is open");
    check(bool(tabs.activate({"b"})) && host.focused() == "tabs", "a page change takes the focus from a member of the page it leaves");
    check(!host.menuOpen(), "and closes the open menu");
    check(field.focus().status == Status::hidden, "the member is hidden with its page");
}
void focusingAPageAsksTheHostToRevealIt() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    auto tabs = ui.addTabs({.id = "tabs"}, {{{"a"}, u"A", true, {}}, {{"b"}, u"B", true, {}}}).value.value();
    auto nav = ui.addNavigationList({.id = "nav"}, {{{"a"}, u"A", true, {}}, {{"b"}, u"B", true, {}}}, {"a"}).value.value();
    std::vector<std::string> revealed;
    host.onReveal([&](const std::string& id) { revealed.push_back(id); });
    check(bool(tabs.focus({"b"})) && test::requireValue(tabs.describe()).candidate == OptionValue{"b"}, "a page takes the candidate");
    check(bool(nav.focus({"b"})) && test::requireValue(nav.describe()).candidate == OptionValue{"b"}, "so does a row");
    check(revealed == std::vector<std::string>({"tabs", "nav"}), "each asks the host to reveal its component");
    check(tabs.focus({"missing"}).status == Status::invalidValue && revealed.size() == 2, "an unknown page reveals nothing");
}
void aRemovedMemberLeavesItsPage() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    auto kept = ui.addButton({.id = "kept"}).value.value();
    auto leaving = ui.addButton({.id = "leaving"}).value.value();
    auto tabs = ui.addTabs({.id = "tabs"}, {{{"a"}, u"A", true, {kept, leaving}}, {{"b"}, u"B", true, {}}}).value.value();
    const auto before = host.storageCounts();
    check(bool(leaving.remove()), "the member is removed");
    const auto after = host.storageCounts();
    check(after[1] + 1 == before[1] && after[2] + 1 == before[2], "its page keeps neither the membership nor the handle");
    check(kept.invoke().status != Status::hidden, "the other member stays on the active page");
    auto other = ui.addButton({.id = "other"}).value.value();
    check(bool(tabs.addMember({"b"}, other)) && other.invoke().status == Status::hidden, "a new member joins a page that is not active");
    check(tabs.addMember({"b"}, kept).status == Status::invalidValue, "a member of a page cannot join another");
}
void aNavigationListIgnoresAPressOnADisabledRow() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    auto button = ui.addButton({.id = "button"}).value.value();
    auto nav = ui.addNavigationList({.id = "nav"}, {{{"a"}, u"A", true, {}}, {{"b"}, u"B", false, {}}, {{"c"}, u"C", true, {}}}, {"a"}).value.value();
    check(bool(button.focus()), "the focus starts on the button");
    check(bool(host.pointerDown("nav", 1)) && host.focused() == "button", "a press on a disabled row neither focuses nor arms");
    check(bool(host.pointerDown("nav", 2)) && host.focused() == "nav", "a press on an enabled row focuses the list");
    check(bool(host.pointerUp("nav", 2)) && test::requireValue(nav.selected()) == OptionValue{"c"}, "its release selects the row");
    host.keyDown({.key = Key::home});
    check(test::requireValue(nav.selected()) == OptionValue{"a"}, "Home selects the first enabled row");
}

// What the text and drawing modules need of the context, in the same two layers: they read what they show and who has the
// focus, and only the write layer keeps a configuration, takes a scroll position or asks the host for frames.
template <class Layer> concept Shows = requires(Layer& c) { c.text(); c.focused(); c.rendererFailed(); c.labelTargetError(); };
template <class Layer> concept KeepsConfiguration = requires(Layer& c) { c.setError(u""); c.setReadOnly(true); c.storeTextFlow(1); };
template <class Layer> concept TakesScroll = requires(Layer& c) { c.clearVerticalScroll(); };
template <class Layer> concept CancelsSubscription = requires(Layer& c) { c.unsubscribe({}, ""); };
template <class Layer> concept CreatesSourceNotification = requires(Layer& c) { c.sourceNotification([] { return true; }); };
static_assert(!CancelsSubscription<detail::ComponentWrite>, "Subscription cancellation belongs to ReadConnection");
static_assert(!CreatesSourceNotification<detail::ComponentWrite>, "Only ReadConnection supplies notification validity");
static_assert(!std::is_copy_constructible_v<detail::ReadConnection<bool>>);
static_assert(!std::is_copy_assignable_v<detail::ReadConnection<bool>>);
template <class Layer> concept AsksForFrames = requires(Layer& c) { c.scheduleFrames(); c.nextFrameRequest(); };
static_assert(Shows<const detail::ComponentRead> && Shows<detail::ComponentWrite>);
static_assert(!KeepsConfiguration<const detail::ComponentRead> && !TakesScroll<const detail::ComponentRead> && !AsksForFrames<const detail::ComponentRead>);
static_assert(KeepsConfiguration<detail::ComponentWrite> && TakesScroll<detail::ComponentWrite> && AsksForFrames<detail::ComponentWrite>);
// A text field's editing rules are what the read layer checks; changing its content, view and clipboard is the write layer's.
template <class Layer> concept ChecksText = requires(Layer& c) {
    c.dictionary(); c.writableText(""); c.writableRichText(""); c.validateTextValue(u"", ""); c.namedColor("red");
};
template <class Layer> concept ExposesWritableText = requires(Layer& c, const detail::TextFieldState*& field) {
    c.writableText(field);
} || requires(Layer& c, const detail::TextFieldState*& field) {
    c.writableRichText(field);
};
static_assert(!ExposesWritableText<const detail::ComponentRead> && !ExposesWritableText<detail::ComponentWrite>);
template <class Layer> concept EditsText = requires(Layer& c, TextFieldView& view) {
    c.commitReplacement(0, 0, 0, std::u16string{}, nullptr); c.replaceRange(0, 0, u"", nullptr); c.commitStyle({});
    c.writeSelection(detail::ClipboardAction::copy); c.pasteClipboard(); c.deleteSelection(); c.editKey(KeyPress{});
    c.replaceRich(RichText{}); c.scrollLinesTo(0); c.settleLines(view, 0, 0); c.setBlurCallback({});
};
static_assert(ChecksText<const detail::ComponentRead> && ChecksText<detail::ComponentWrite>);
static_assert(!EditsText<const detail::ComponentRead> && EditsText<detail::ComponentWrite>);
// A type with a built-in context menu, a keyboard anchor and a refusal of data it cannot hold, written against the context.
class Menued final : public detail::ComponentType {
public:
    mutable std::vector<std::string> asked, ran;
    mutable bool clipboardAsked = false;
    std::string_view name() const override { return "menued"; }
    Role role() const override { return Role::slider; }
    ComponentHandle handle(const detail::HandleIssuer& c) const override { return c.handle<ButtonHandle>(); }
    void adopt(const detail::Component& c) const override {
        if (c.label == u"refused") throw std::invalid_argument("The menued type refuses this label");
    }
    bool hasBuiltinMenu() const override { return true; }
    void builtinMenuEntries(const detail::ComponentRead& c, bool clipboardText, std::vector<detail::MenuEntry>& out) const override {
        asked.push_back(c.id());
        clipboardAsked = clipboardText;
        out.push_back({"isoduo.menued", c.label(), u"Ctrl+G", true, false, u'G'});
    }
    Result runBuiltinMenu(detail::ComponentWrite& c, std::string_view command) const override {
        ran.push_back(c.id() + ":" + std::string(command));
        c.invalidate();
        return {};
    }
    std::optional<Rect> keyboardAnchor(const detail::ComponentRead& c, const Placement&, const std::optional<OptionValue>&, int rowInset) const override {
        return Rect{static_cast<int>(c.label().size()), rowInset, 0, 4};
    }
    void arrange(detail::ComponentLayout& layout) const override { layout.placement.bounds = {0, 0, 80, 30}; }
    void paint(detail::ComponentPaint& paint) const override { paint.fill(paint.placement.bounds, {17, 91, 173}); }
};
constexpr auto menuedKind = static_cast<ComponentKind>(103);

void aTypeWrittenAgainstTheComponentContextSuppliesItsMenuAnchorAndRefusals() {
    Menued menued;
    detail::ScopedComponentType registration(menuedKind, menued);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto& host = detail::access(ui);
    bool refused = false;
    try { detail::TestProbe::seedTestComponents(host, {{menuedKind, {.id = "bad", .label = u"refused"}}}); }
    catch (const std::invalid_argument&) { refused = true; }
    check(refused, "the type refuses data it cannot hold, without a UiState");
    detail::TestProbe::seedTestComponents(host, {{menuedKind, {.id = "menued", .label = u"Menued"}}});
    const auto target = std::get<ButtonHandle>(host.layoutHandle("menued"));
    check(bool(ui.openContextMenu(target)), "a type with a built-in menu opens it");
    const auto menu = ui.contextMenu();
    check(menu && test::requireValue(menu).items.size() == 1 && test::requireValue(menu).items[0].id == "isoduo.menued" &&
          test::requireValue(menu).items[0].label == u"Menued" && test::requireValue(menu).items[0].accessKey == u'G',
          "the entries come from the type, which asked through the read layer");
    check(menued.asked.size() >= 1 && menued.asked.front() == "menued", "the type was asked about its own component");
    check(bool(ui.invokeMenuItem("isoduo.menued")), "an item of the built-in menu runs");
    check(menued.ran == std::vector<std::string>{"menued:isoduo.menued"}, "the command reaches the type with the component the menu opened on");
    Placement placed;
    placed.id = "menued"; placed.kind = menuedKind;
    const auto anchor = detail::keyboardAnchorOf(host, placed, std::nullopt, 6);
    check(anchor && anchor->x == 6 && anchor->y == 6 && anchor->h == 4, "the keyboard anchor comes from the type through the read layer");
    Placement gone;
    gone.id = "gone"; gone.kind = menuedKind;
    check(!detail::keyboardAnchorOf(host, gone, std::nullopt, 0), "a component that is gone has no anchor");
}

// The one expectation of what each built-in type calls itself: the id of its component in Everything, its ComponentKind and its name. The
// registry table and the diagnostics (which name the type of an ID that is taken again) are both checked against it.
struct BuiltIn { const char* component; ComponentKind kind; const char* name; };
const BuiltIn builtInTypes[] = {
    {"text", ComponentKind::textField, "text"}, {"button", ComponentKind::button, "button"}, {"label", ComponentKind::label, "label"}, {"checkbox", ComponentKind::checkbox, "checkbox"},
    {"radio", ComponentKind::radioGroup, "radio_group"}, {"slider", ComponentKind::slider, "slider"}, {"dropdown", ComponentKind::dropdown, "dropdown"}, {"list", ComponentKind::list, "list"},
    {"tabs", ComponentKind::tabs, "tabs"}, {"progress", ComponentKind::progress, "progress"}, {"navigation_list", ComponentKind::navigationList, "navigation_list"}};

// Debug names come from the registry, not from the order of the ComponentKind enumeration: each built-in type names itself.
void builtInTypesNameThemselves() {
    for (const auto& item : builtInTypes) check(detail::componentType(item.kind).name() == item.name, item.name);
    check(detail::findComponentType(static_cast<ComponentKind>(99)) == nullptr, "a Kind without a type is not invented");
}

#ifndef NDEBUG
// The diagnostic that names an existing component's type when its ID is taken again.
void debugNamesInDiagnostics() {
    Everything all(false);
    check(all.components.size() == std::size(builtInTypes), "every built-in type has a component here");
    for (const auto& [name, unused] : all.components) {
        const auto expected = std::find_if(std::begin(builtInTypes), std::end(builtInTypes), [&](const BuiltIn& item) { return std::string_view(name) == item.component; });
        check(expected != std::end(builtInTypes), name);
        if (expected == std::end(builtInTypes)) continue;
        const auto before = all.ui.diagnostics().size();
        check(all.ui.addLabel({.id = name}).status == Status::invalidValue, "duplicate id is refused");
        check(all.ui.diagnostics().size() == before + 1, "refusal is diagnosed");
        const auto& message = all.ui.diagnostics().back();
        check(message.ends_with(std::string("existing component type: ") + expected->name), "diagnostic names the type");
    }
}
#endif
}

namespace {
TEST(component_registry, keyPolicyOfEveryBuiltInType) { keyPolicyOfEveryBuiltInType(); }
TEST(component_registry, semanticsOfEveryBuiltInType) { semanticsOfEveryBuiltInType(); }
TEST(component_registry, confirmVerbOfEveryBuiltInType) { confirmVerbOfEveryBuiltInType(); }
TEST(component_registry, builtInTypesNameThemselves) { builtInTypesNameThemselves(); }
TEST(component_registry, aRegisteredTypeTakesPartInKeysPointerAndSemantics) { aRegisteredTypeTakesPartInKeysPointerAndSemantics(); }
TEST(component_registry, aTypeWrittenAgainstTheComponentContextTakesPartInKeysPointerAndSemantics) { aTypeWrittenAgainstTheComponentContextTakesPartInKeysPointerAndSemantics(); }
TEST(component_registry, anOperationChecksOnTheReadLayerBeforeItAppliesOnTheWriteLayer) { anOperationChecksOnTheReadLayerBeforeItAppliesOnTheWriteLayer(); }
TEST(component_registry, theReadLayerKeepsTheSameFieldWhenASourceAddsComponents) { theReadLayerKeepsTheSameFieldWhenASourceAddsComponents(); }
TEST(component_registry, theLayerFindsItsRecordAgainAfterASourceAddsComponents) { theLayerFindsItsRecordAgainAfterASourceAddsComponents(); }
TEST(component_registry, aTypeAsksAboutItsRecordAfterReadingItsSource) { aTypeAsksAboutItsRecordAfterReadingItsSource(); }
TEST(component_registry, aHorizontalLabelKeepsItsLayoutSettingsWhenItsSourceAddsComponents) { aHorizontalLabelKeepsItsLayoutSettingsWhenItsSourceAddsComponents(); }
TEST(component_registry, aVerticalLabelKeepsItsLayoutSettingsWhenItsSourceAddsComponents) { aVerticalLabelKeepsItsLayoutSettingsWhenItsSourceAddsComponents(); }
TEST(component_registry, theTextFallsBackToTheSameComponentsValueWhenItsSourceFails) { theTextFallsBackToTheSameComponentsValueWhenItsSourceFails(); }
TEST(component_registry, theVerbsOfABuiltInTypeAreAskedWithoutReadingItsSource) { theVerbsOfABuiltInTypeAreAskedWithoutReadingItsSource(); }
TEST(component_registry, aPlacedTypeThatReadsItsSourceWhenDescribedSurvivesTheNameCheck) { aPlacedTypeThatReadsItsSourceWhenDescribedSurvivesTheNameCheck(); }
TEST(component_registry, theLayerAnswersForARecordItsSourceRemoved) { theLayerAnswersForARecordItsSourceRemoved(); }
TEST(component_registry, aLabelDescribesItselfWhenItsSourceAddsComponents) { aLabelDescribesItselfWhenItsSourceAddsComponents(); }
TEST(component_registry, aTextFieldDescribesItselfWhenItsNameLabelSourceAddsComponents) { aTextFieldDescribesItselfWhenItsNameLabelSourceAddsComponents(); }
TEST(component_registry, aProgressBarDescribesItselfWhenItsSourceAddsComponents) { aProgressBarDescribesItselfWhenItsSourceAddsComponents(); }
TEST(component_registry, aSourceThatRemovesTheArrangedComponentEndsItAfterThePass) { aSourceThatRemovesTheArrangedComponentEndsItAfterThePass(); }
TEST(component_registry, everyTypeKeepsItsLayoutWhenASourceAddsComponents) { everyTypeKeepsItsLayoutWhenASourceAddsComponents(); }
TEST(component_registry, everyTypeKeepsItsLayoutWhenASourceRemovesItAndAddsComponents) { everyTypeKeepsItsLayoutWhenASourceRemovesItAndAddsComponents(); }
TEST(component_registry, everyTypeKeepsItsLayoutWhenItsTextMeasureAddsComponents) { everyTypeKeepsItsLayoutWhenItsTextMeasureAddsComponents(); }
TEST(component_registry, everyTypeKeepsItsLayoutWhenASourceRemovesAnEarlierComponent) { everyTypeKeepsItsLayoutWhenASourceRemovesAnEarlierComponent(); }
TEST(component_registry, everyTypeKeepsItsLayoutWhenItsTextMeasureRemovesAnEarlierComponent) { everyTypeKeepsItsLayoutWhenItsTextMeasureRemovesAnEarlierComponent(); }
TEST(component_registry, aScrollingLabelKeepsItsRowWhenItsTextMeasureAddsComponents) { aScrollingLabelKeepsItsRowWhenItsTextMeasureAddsComponents(); }
TEST(component_registry, aChangeMadeWhileArrangingIsLaidOutByTheSamePass) { aChangeMadeWhileArrangingIsLaidOutByTheSamePass(); }
TEST(component_registry, aScrollingLabelStepsByTheSpacingItsTextMeasureLeft) { aScrollingLabelStepsByTheSpacingItsTextMeasureLeft(); }
TEST(component_registry, theReadLayerReadsTheSourceAsApplicationCode) { theReadLayerReadsTheSourceAsApplicationCode(); }
TEST(component_registry, aTypeWrittenAgainstTheComponentContextTakesPartInPopupsRowsMenusAndValueDrags) { aTypeWrittenAgainstTheComponentContextTakesPartInPopupsRowsMenusAndValueDrags(); }
TEST(component_registry, readsStayWithinTheComponentsRelationships) { readsStayWithinTheComponentsRelationships(); }
TEST(component_registry, aTypeTakesAPressThroughTheContextForms) { aTypeTakesAPressThroughTheContextForms(); }
TEST(component_registry, aTypeAsksTheFoundationForRevealAndRunsApplicationCode) { aTypeAsksTheFoundationForRevealAndRunsApplicationCode(); }
TEST(component_registry, activatingAPageFinishesTheEditAndClosesTheMenu) { activatingAPageFinishesTheEditAndClosesTheMenu(); }
TEST(component_registry, focusingAPageAsksTheHostToRevealIt) { focusingAPageAsksTheHostToRevealIt(); }
TEST(component_registry, aRemovedMemberLeavesItsPage) { aRemovedMemberLeavesItsPage(); }
TEST(component_registry, aNavigationListIgnoresAPressOnADisabledRow) { aNavigationListIgnoresAPressOnADisabledRow(); }
TEST(component_registry, aTypeWrittenAgainstTheComponentContextSuppliesItsMenuAnchorAndRefusals) { aTypeWrittenAgainstTheComponentContextSuppliesItsMenuAnchorAndRefusals(); }
#ifndef NDEBUG
TEST(component_registry, debugNamesInDiagnostics) { debugNamesInDiagnostics(); }
#endif
}

int main(int argc, char** argv) {
    printing = argc > 1 && std::strcmp(argv[1], "--print") == 0;
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
