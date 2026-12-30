#include <gtest/gtest.h>
// Pointer and drag behavior as every desktop host gets it: a HostSession on a fake window. The real-window tests keep
// only the translation of native messages into these calls. The cases on the edit form also carry the keys that go with
// its pointer cases: opening a dropdown, toggling a checkbox, choosing a radio option.
#include "check.hpp"
#include "core_internal.hpp"
#include "edit_form.hpp"
#include "fake_measure.hpp"
#include "fake_window.hpp"
#include "isoduo/appearance.hpp"
#include "menu_ids.hpp"
#include <algorithm>
#include <memory>

using namespace isoduo;
using test::check;
using detail::PointerAction;

namespace {
// A HostSession on a fake window; each case supplies its page.
struct World {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    detail::HostClaim claim{ui};
    test::FakeMeasure measure;
    test::FakeWindow window;
    ScrollState scroll;
    std::function<layout::Node()> page;
    detail::HostSession session{window, claim, ui, webAppearance(), measure, [this] { return page(); }, scroll};

    // One native event, then the layout the host paints before the next one.
    void send(PointerAction action, int x, int y, std::uint64_t now = 0) {
        session.pointer({action, x, y, false, now});
        session.arrange();
    }
    void click(int x, int y) {
        send(PointerAction::press, x, y);
        send(PointerAction::release, x, y);
    }
    void rightClick(int x, int y) {
        send(PointerAction::rightPress, x, y);
        send(PointerAction::rightRelease, x, y);
    }
    Selection selection(std::string_view id) { return claim.state().editSnapshot(id)->selection; }
};

template <class Handle> const Placement& placed(const auto& world, const Handle& handle) {
    const auto* item = world.session.frame().find(handle);
    check(item != nullptr, "The component is placed");
    static const Placement none;
    return item ? *item : none;
}
std::pair<int, int> center(Rect area) { return {area.x + area.w / 2, area.y + area.h / 2}; }

// The edit form of the real-window checks on a fake window, tall enough to show all of it.
struct FormWorld {
    editForm::Form form;
    detail::HostClaim claim{form.ui};
    test::FakeMeasure measure;
    test::FakeWindow window;
    detail::HostSession session{window, claim, form.ui, webAppearance(), measure, [this] { return form.page(); }, form.scroll};

    FormWorld() {
        window.client = {900, 1600, 1.f};
        session.arrange();
    }
    // One native event, then the layout the host paints before the next one.
    void send(PointerAction action, int x, int y) {
        session.pointer({action, x, y, false, 0});
        session.arrange();
    }
    void click(int x, int y) {
        send(PointerAction::press, x, y);
        send(PointerAction::release, x, y);
    }
    void clickCenter(Rect area) {
        const auto [x, y] = center(area);
        click(x, y);
    }
    template <class Handle> void clickOn(const Handle& handle) { clickCenter(placed(*this, handle).bounds); }
    // A key press and release the way a host delivers them: Space acts on the release.
    void tap(Key code) {
        auto before = claim.state().focused();
        check(bool(claim.state().keyDown({.key = code})), "The key is accepted");
        session.revealRowCursor(code);
        session.afterInput(before);
        before = claim.state().focused();
        claim.state().keyUp(code);
        session.afterInput(before);
        session.arrange();
    }
    // Committed characters, the way a host delivers them after the key.
    void type(std::u16string_view text) {
        const auto before = claim.state().focused();
        claim.state().textInput(text);
        session.afterInput(before);
        session.arrange();
    }
};

// A text field backed by a model.
TextFieldHandle addField(World& world, ComponentConfig config) {
    auto model = std::make_shared<std::u16string>(config.value);
    auto field = test::requireValue(world.ui.addTextField(std::move(config)));
    check(bool(field.connectSource({[model] { return *model; }, test::ignoreNotifications})) &&
          bool(field.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; })), "Connect the field");
    return field;
}

void outsideClickClosesTheDropdownAndReachesWhatIsUnderIt() {
    World world;
    std::optional<OptionValue> value = OptionValue{"0"};
    auto dropdown = test::requireValue(world.ui.addDropdown({.id = "dropdown", .label = u"Font"},
                                                            {{{"0"}, u"Zero"}, {{"1"}, u"One"}}));
    check(bool(dropdown.connectSource({[&] { return value; }, test::ignoreNotifications})) &&
          bool(dropdown.connectImmediate([&](const Change<DropdownHandle>& change) { value = change.value; return Result{}; })),
          "Connect the dropdown");
    auto other = test::requireValue(world.ui.addButton({.id = "other", .label = u"Other"}));
    int runs = 0;
    check(bool(other.bind([&] { ++runs; return Result{}; })), "Connect the command");
    world.page = [&] { return layout::row({layout::component(dropdown), layout::component(other)}, 8); };
    world.session.arrange();
    check(bool(dropdown.open()), "Open the dropdown");
    world.session.arrange();

    const auto [x, y] = center(placed(world, other).bounds);
    world.click(x, y);
    check(!test::requireValue(dropdown.describe()).expanded && value == OptionValue{"0"},
          "A click outside the panel closes it and chooses nothing");
    check(runs == 1, "The same click runs the button under it");
}

void disabledComponentsTakeNoClick() {
    World world;
    auto button = test::requireValue(world.ui.addButton({.id = "button", .label = u"Go"}));
    int runs = 0;
    check(bool(button.bind([&] { ++runs; return Result{}; })) && bool(button.enable(false)), "A disabled button");
    auto field = addField(world, {.id = "name", .label = u"Name", .value = u"hello"});
    check(bool(field.enable(false)), "A disabled field");
    std::optional<OptionValue> selected;
    auto list = test::requireValue(world.ui.addList({.id = "list", .label = u"List"},
                                                    {{{"a"}, u"A"}, {{"b"}, u"B", false}}));
    check(bool(list.connectSource({[&] { return selected; }, test::ignoreNotifications})) &&
          bool(list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; })),
          "Connect the list");
    world.page = [&] {
        return layout::column({layout::component(button), layout::component(field), layout::component(list)}, 0, 0);
    };
    world.session.arrange();

    const auto [buttonX, buttonY] = center(placed(world, button).bounds);
    world.click(buttonX, buttonY);
    check(runs == 0, "A click runs no disabled button");
    const auto [fieldX, fieldY] = center(placed(world, field).bounds);
    world.click(fieldX, fieldY);
    check(world.claim.state().focused() != "name", "A click does not focus a disabled field");
    const auto [rowX, rowY] = center(placed(world, list).options[0]);
    world.click(rowX, rowY);
    check(selected == OptionValue{"a"}, "A click selects an enabled row");
    const auto [offX, offY] = center(placed(world, list).options[1]);
    world.click(offX, offY);
    check(selected == OptionValue{"a"}, "A click on a disabled row selects nothing");
}

void dragKeepsItsHoverUntilTheRelease() {
    World world;
    world.claim.state().windowActive(true);
    auto field = addField(world, {.id = "name", .label = u"Name", .value = u"hello"});
    int volume = 50;
    auto slider = test::requireValue(world.ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 1}));
    check(bool(slider.connectSource({[&] { return volume; }, test::ignoreNotifications})) &&
          bool(slider.connectImmediate([&](const Change<SliderHandle>& change) { volume = change.value; return Result{}; })),
          "Connect the slider");
    auto other = test::requireValue(world.ui.addButton({.id = "other", .label = u"Other"}));
    world.page = [&] {
        return layout::column({layout::component(field), layout::component(slider), layout::component(other)}, 0, 0);
    };
    world.session.arrange();
    const auto hovered = [&](std::string_view id) {
        const auto target = world.claim.state().hoverTarget();
        return target && target->id == id;
    };
    const auto [toX, toY] = center(placed(world, other).bounds);
    for (const auto& [id, from] : {std::pair<std::string, Rect>{"name", placed(world, field).textField.editor},
                                   std::pair<std::string, Rect>{"volume", placed(world, slider).sliderTrack}}) {
        const auto [x, y] = center(from);
        world.send(PointerAction::move, x, y);
        world.send(PointerAction::press, x, y);
        world.send(PointerAction::move, toX, toY);
        check(hovered(id), "A drag keeps the hover on the component it started on");
        world.send(PointerAction::release, toX, toY);
        check(hovered("other"), "The release hands the hover to what is under the pointer");
    }
}

// A field with its default menu, in a window tall enough for the whole menu below the field.
struct MenuField {
    World world;
    TextFieldHandle field;
    int y = 0;
    MenuField() {
        field = addField(world, {.id = "name", .label = u"Name", .value = u"Alpha beta"});
        world.page = [this] { return layout::column({layout::component(field)}, 0, 0); };
        world.window.client = {600, 600, 1.f};
        world.session.arrange();
        y = center(placed(world, field).textField.editor).second;
    }
    int xOf(unsigned offset) { return placed(world, field).caretX(offset); }
    bool open() { return test::requireValue(world.ui.contextMenuOpen()); }
};

void rightReleaseOpensTheMenuAtThePointer() {
    MenuField menu;
    auto& world = menu.world;
    const int x = menu.xOf(5);
    world.send(PointerAction::rightPress, x, menu.y);
    check(!menu.open(), "The press opens nothing");
    world.send(PointerAction::rightRelease, x, menu.y);
    const auto* panel = world.session.frame().menuPanel();
    check(menu.open() && panel && panel->bounds.x == x && panel->bounds.y == menu.y, "The release opens the menu at the pointer");
    check(world.claim.state().focused() == "name" && world.selection("name").anchor == 5 && world.selection("name").caret == 5,
          "The field takes focus with its caret under the pointer");
}

void rightClickKeepsASelectionItLandsIn() {
    MenuField menu;
    auto& world = menu.world;
    check(bool(menu.field.focus()), "Focus the field");
    check(bool(world.claim.state().select("name", 1, 4)), "Select part of the text");
    world.session.arrange();
    world.rightClick(menu.xOf(2), menu.y);
    check(menu.open() && world.selection("name").anchor == 1 && world.selection("name").caret == 4,
          "A right click inside the selection keeps it");
    check(bool(world.ui.closeContextMenu()), "Close the menu");
    world.session.arrange();
    world.rightClick(menu.xOf(7), menu.y);
    check(world.selection("name").anchor == 7 && world.selection("name").caret == 7, "One outside it moves the caret there");
}

void disabledMenuRowsAndSeparatorsKeepTheMenuOpen() {
    MenuField menu;
    auto& world = menu.world;
    world.rightClick(menu.xOf(5), menu.y);
    const auto row = [&](std::string_view id) {
        const auto* panel = world.session.frame().menuPanel();
        if (panel) for (const auto& item : panel->menuRows) if (item.id == id) return center(item.bounds);
        check(false, "The menu row is placed");
        return std::pair<int, int>{-1, -1};
    };
    const auto item = [&](std::string_view id) {
        for (const auto& entry : test::requireValue(world.ui.contextMenu()).items)
            if (entry.id == id) return entry;
        check(false, "The menu has the item");
        return MenuItemSnapshot{};
    };
    const auto [cutX, cutY] = row(menuCut);
    world.send(PointerAction::move, cutX, cutY);
    check(item(menuCut).highlighted && !item(menuCut).enabled, "A move highlights the row under it, here a disabled one");
    world.click(cutX, cutY);
    check(menu.open(), "A click on a disabled row keeps the menu open");
    const auto [lineX, lineY] = row("separator:2");
    world.click(lineX, lineY);
    check(menu.open(), "So does a click on a separator");
}

void menuClicksLeaveFocusWhereItBelongs() {
    MenuField menu;
    auto& world = menu.world;
    auto button = test::requireValue(world.ui.addButton({.id = "button", .label = u"Go"}));
    int runs = 0;
    check(bool(button.bind([&] { ++runs; return Result{}; })), "Connect the command");
    world.page = [&] { return layout::column({layout::component(menu.field), layout::component(button)}, 0, 0); };
    world.session.arrange();

    world.rightClick(menu.xOf(5), menu.y);
    const auto* panel = world.session.frame().menuPanel();
    check(panel != nullptr, "The menu is placed");
    if (!panel) return;
    for (const auto& row : panel->menuRows)
        if (row.id == menuSelectAll) {
            const auto [x, y] = center(row.bounds);
            world.click(x, y);
            break;
        }
    check(!menu.open() && world.selection("name").anchor == 0 && world.selection("name").caret == 10 &&
          world.claim.state().focused() == "name", "A click on a row runs it and focus stays on the field");

    world.rightClick(menu.xOf(5), menu.y);
    const auto under = placed(world, button).bounds;
    const int x = under.x + under.w - 3, y = center(under).second; // on the button, clear of the menu
    panel = world.session.frame().menuPanel();
    check(panel && !panel->bounds.contains(x, y), "The point is outside the menu");
    world.click(x, y);
    check(!menu.open() && world.claim.state().focused() == "name" && runs == 0,
          "The click that closes the menu neither focuses nor runs the button under it");
    world.click(x, y);
    check(world.claim.state().focused() == "button" && runs == 1, "The next click does both");
}

// A three line view of six lines.
struct Lines {
    World world;
    TextFieldHandle note;
    Lines() {
        note = addField(world, {.id = "note", .label = u"Note", .value = u"1\n2\n3\n4\n5\n6", .multiline = true,
                                .visibleLines = 3});
        world.page = [this] { return layout::column({layout::component(note)}, 12, 12); };
        world.session.arrange();
    }
    std::pair<int, int> row(unsigned index) {
        const auto& view = placed(world, note).view;
        return {view.text.x + 2, view.rowY(index) + view.rowHeight / 2};
    }
    unsigned line() { return test::requireValue(note.scrollLine()); }
};

void clickAndDragWorkAcrossLines() {
    Lines lines;
    auto& world = lines.world;
    const auto [secondX, secondY] = lines.row(1);
    world.click(secondX, secondY);
    check(world.selection("note").anchor == 2 && world.selection("note").caret == 2, "A click puts the caret on its line");
    const auto [firstX, firstY] = lines.row(0);
    const auto [thirdX, thirdY] = lines.row(2);
    world.send(PointerAction::press, firstX, firstY);
    world.send(PointerAction::move, thirdX, thirdY);
    check(world.selection("note").anchor == 0 && world.selection("note").caret == 4, "A drag selects across lines");
    const auto view = placed(world, lines.note).view;
    world.send(PointerAction::move, thirdX, view.text.y + view.text.h + 8);
    check(lines.line() >= 1, "Dragging below the field scrolls it");
}

void heldSecondPressDragsByWords() {
    World world;
    auto field = addField(world, {.id = "name", .label = u"Name", .value = u"alpha beta,gamma"});
    check(bool(field.setWordSegmentation(WordSegmentation::perCharacter)), "Words without a system dictionary");
    world.page = [&] { return layout::column({layout::component(field)}, 12, 12); };
    world.claim.state().setClickClock([] { return std::uint64_t{1000}; }); // the second press follows at once
    world.session.arrange();
    // The middle of the character that starts at `offset`.
    const auto atChar = [&](unsigned offset) {
        const auto& item = placed(world, field);
        return std::pair{(item.caretX(offset) + item.caretX(offset + 1)) / 2, center(item.textField.editor).second};
    };
    const auto selected = [&](unsigned begin, unsigned end) {
        const auto s = world.selection("name");
        return std::min(s.anchor, s.caret) == begin && std::max(s.anchor, s.caret) == end;
    };
    const auto [x, y] = atChar(2);
    const auto [farX, farY] = atChar(12);
    world.click(x, y);
    world.send(PointerAction::press, x, y);
    check(selected(0, 6), "The second press selects the word");
    world.send(PointerAction::move, farX, farY);
    check(selected(0, 16), "Dragging grows the selection by words");
    world.send(PointerAction::move, x, y);
    check(selected(0, 6), "Dragging back keeps the first word");
}

void canceledTextDragStopsRepeatingAndSelecting() {
    Lines lines;
    auto& world = lines.world;
    const auto [x, y] = lines.row(0);
    const auto view = placed(world, lines.note).view;
    const int below = view.text.y + view.text.h + 4;
    world.send(PointerAction::press, x, y, 1000);
    world.send(PointerAction::move, x, below, 1000);
    check(world.session.dragDeadline().has_value() && world.window.captured, "The held drag repeats");
    const auto before = world.selection("note");
    world.session.cancelPointer(); // focus or capture is lost
    check(!world.session.dragDeadline() && !world.window.captured, "Cancel ends the repeat and frees the pointer");
    world.session.continueDrag(2000);
    world.send(PointerAction::move, x, below, 2000);
    check(world.selection("note").caret == before.caret && !world.session.dragDeadline(),
          "Neither the old deadline nor a later move extends the selection");
}

void canceledThumbDragLeavesTheScroll() {
    World world;
    std::vector<ButtonHandle> buttons;
    for (int i = 0; i < 40; ++i)
        buttons.push_back(test::requireValue(world.ui.addButton({.id = "row" + std::to_string(i), .label = u"Go"})));
    world.page = [&] {
        std::vector<layout::Node> nodes;
        for (const auto& button : buttons) nodes.push_back(layout::component(button));
        return layout::scroll(layout::column(std::move(nodes), 0, 0));
    };
    world.session.arrange();
    const auto region = world.session.frame().regions.front();
    const auto [x, y] = center(region.thumb);
    world.send(PointerAction::press, x, y);
    world.session.cancelPointer();
    world.send(PointerAction::move, x, region.track.y + region.track.h + 100);
    check(world.scroll.offset == 0 && !world.window.captured, "A canceled thumb drag no longer scrolls the page");
}

void pressHitsTheFrameItsHoverLeaves() {
    World world;
    world.claim.state().windowActive(true);
    // Like the Win32 host, which arranges as soon as the presentation changes.
    world.claim.state().onPresentation([&] { world.session.arrange(); });
    std::optional<OptionValue> selected;
    bool grow = false;
    auto list = test::requireValue(world.ui.addList({.id = "list", .label = u"List"},
                                                    {{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C"}}));
    check(bool(list.connectSource({[&] {
              // Hovering a row reads the source; this read makes the text larger.
              if (std::exchange(grow, false)) {
                  auto settings = world.ui.presentation();
                  settings.textSize = maxTextSize;
                  check(bool(world.ui.setPresentation(settings)), "Make the text larger");
              }
              return selected;
          }, test::ignoreNotifications})) &&
          bool(list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; })),
          "Connect the list");
    world.page = [&] { return layout::column({layout::component(list)}, 0, 0); };
    world.session.arrange();

    const auto [x, y] = center(placed(world, list).options[2]);
    grow = true;
    world.click(x, y);
    check(!grow && world.ui.presentation().textSize == maxTextSize, "The press's hover made the text larger");
    const auto& rows = placed(world, list).options;
    const auto under = std::find_if(rows.begin(), rows.end(), [&](const Rect& row) {
        return x >= row.x && x < row.x + row.w && y >= row.y && y < row.y + row.h;
    });
    check(under != rows.end(), "A row of the larger list is under the pointer");
    const std::string values[] = {"a", "b", "c"};
    check(under != rows.end() && selected == OptionValue{values[under - rows.begin()]},
          "The click selects the row under the pointer in the frame drawn after the hover");
}

// A dropdown whose panel is open, so that a press anywhere else closes it. While a semantic subscriber listens, closing
// it captures the semantic tree, which reads every source.
struct OpenPopup {
    DropdownHandle dropdown;
    Subscription subscription;
    // True once the press has closed the panel: a source read then belongs to the capture that closing runs.
    bool closed() const { return !test::requireValue(dropdown.describe()).expanded; }
};
OpenPopup addOpenPopup(World& world) {
    auto dropdown = test::requireValue(world.ui.addDropdown({.id = "dropdown", .label = u"Font"},
                                                            {{{"0"}, u"Zero"}, {{"1"}, u"One"}}));
    check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{OptionValue{"0"}}; },
                                       test::ignoreNotifications})) &&
          bool(dropdown.connectImmediate([](const Change<DropdownHandle>&) { return Result{}; })),
          "Connect the dropdown");
    return {dropdown, test::requireValue(world.ui.semantics().subscribe([](const SemanticEvent&) {}))};
}

void pressHitsTheFrameItsPopupCloseLeaves() {
    World world;
    world.claim.state().windowActive(true);
    // Like the Win32 host, which arranges as soon as the presentation changes.
    world.claim.state().onPresentation([&] { world.session.arrange(); });
    std::optional<OptionValue> selected;
    bool grow = false;
    auto popup = addOpenPopup(world);
    auto list = test::requireValue(world.ui.addList({.id = "list", .label = u"List"},
                                                    {{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C"}}));
    check(bool(list.connectSource({[&] {
              // Closing the panel reads the source; this read makes the text larger.
              if (grow && popup.closed()) {
                  grow = false;
                  auto settings = world.ui.presentation();
                  settings.textSize = maxTextSize;
                  check(bool(world.ui.setPresentation(settings)), "Make the text larger");
              }
              return selected;
          }, test::ignoreNotifications})) &&
          bool(list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; })),
          "Connect the list");
    world.page = [&] { return layout::column({layout::component(list), layout::component(popup.dropdown)}, 0, 0); };
    world.session.arrange();
    check(bool(popup.dropdown.open()), "Open the dropdown");
    world.session.arrange();

    const auto [x, y] = center(placed(world, list).options[2]);
    check(!popup.closed(), "The panel is open before the click");
    grow = true;
    world.click(x, y);
    check(!grow && world.ui.presentation().textSize == maxTextSize, "Closing the panel made the text larger");
    const auto& rows = placed(world, list).options;
    const auto under = std::find_if(rows.begin(), rows.end(), [&](const Rect& row) {
        return x >= row.x && x < row.x + row.w && y >= row.y && y < row.y + row.h;
    });
    check(under != rows.end(), "A row of the larger list is under the pointer");
    const std::string values[] = {"a", "b", "c"};
    check(under != rows.end() && selected == OptionValue{values[under - rows.begin()]},
          "The click selects the row under the pointer in the frame drawn after the panel closed");
}

void popupCloseThatClosesTheHostEndsThePress() {
    // Like the Win32 host, which closes during a nested message loop when the renderer fails unhandled.
    World world;
    bool close = false;
    auto popup = addOpenPopup(world);
    auto list = test::requireValue(world.ui.addList({.id = "list", .label = u"List"}, {{{"a"}, u"A"}}));
    check(bool(list.connectSource({[&] {
              // Closing the panel reads the source; this read closes the host.
              if (close && popup.closed()) {
                  close = false;
                  world.claim.release();
              }
              return std::optional<OptionValue>{};
          }, test::ignoreNotifications})) &&
          bool(list.connectImmediate([](const Change<ListHandle>&) { return Result{}; })), "Connect the list");
    std::vector<ButtonHandle> buttons;
    for (int i = 0; i < 40; ++i)
        buttons.push_back(test::requireValue(world.ui.addButton({.id = "row" + std::to_string(i), .label = u"Go"})));
    world.page = [&] {
        std::vector<layout::Node> nodes{layout::component(popup.dropdown), layout::component(list)};
        for (const auto& button : buttons) nodes.push_back(layout::component(button));
        return layout::scroll(layout::column(std::move(nodes), 0, 0));
    };
    world.session.arrange();
    check(bool(popup.dropdown.open()), "Open the dropdown");
    world.session.arrange();

    // A press on the page's scrollbar thumb, which would start a drag.
    const auto [x, y] = center(world.session.frame().regions.front().thumb);
    check(!popup.closed(), "The panel is open before the press");
    close = true;
    world.session.pointer({PointerAction::press, x, y});
    check(!close && world.claim.status() == Status::busy, "Closing the panel closed the host");
    check(!world.window.captured, "The closed host does not hold the pointer");
}

void pressCanceledWhileFocusMovesEndsWithoutActing() {
    World world;
    auto field = addField(world, {.id = "name", .label = u"Name", .value = u"hello"});
    auto button = test::requireValue(world.ui.addButton({.id = "go", .label = u"Go"}));
    int runs = 0;
    check(bool(button.bind([&] { ++runs; return Result{}; })), "Connect the command");
    // Like a modal window opened on blur: the Win32 host gets WM_CANCELMODE before the press returns.
    check(bool(field.onBlur([&] { world.session.cancelPointer(); })), "Cancel the press on blur");
    world.page = [&] { return layout::column({layout::component(field), layout::component(button)}, 0, 0); };
    world.session.arrange();
    check(bool(field.focus()), "Focus the field");

    const auto [x, y] = center(placed(world, button).bounds);
    world.click(x, y);
    check(!world.window.captured, "The canceled press does not hold the pointer");
    check(runs == 0, "The canceled press runs nothing");
    // A later release over the button belongs to a press that armed nothing.
    const auto& area = placed(world, button).bounds;
    world.send(PointerAction::press, area.x + area.w / 2, area.y + area.h + 40);
    world.send(PointerAction::release, x, y);
    check(runs == 0 && !world.window.captured, "The canceled press leaves the button disarmed");
}

void actionThatClosesTheHostEndsThePointerEvent() {
    // Like the Win32 host, which closes during a nested message loop when the renderer fails unhandled.
    for (const bool onPress : {false, true}) {
        World world;
        auto field = addField(world, {.id = "name", .label = u"Name", .value = u"hello"});
        auto button = test::requireValue(world.ui.addButton({.id = "go", .label = u"Go"}));
        check(bool(button.bind([&] { world.claim.release(); return Result{}; })), "Close the host on click");
        if (onPress) check(bool(field.onBlur([&] { world.claim.release(); })), "Close the host on blur");
        world.page = [&] { return layout::column({layout::component(field), layout::component(button)}, 0, 0); };
        world.session.arrange();
        check(bool(field.focus()), "Focus the field");
        const auto [x, y] = center(placed(world, button).bounds);
        // No arrange between the events: the session has nothing to lay out once the host is closed.
        world.session.pointer({PointerAction::press, x, y});
        if (!onPress) world.session.pointer({PointerAction::release, x, y});
        check(world.claim.status() == Status::busy, onPress ? "The blur closed the host" : "The click closed the host");
        check(!world.window.captured, "The closed host does not hold the pointer");
    }
}

// A press that starts a drag runs application code twice more: the semantic capture of the text field's press, and the
// immediate write of a slider's. That code can cancel the press or close the host, and then no drag is held (#311).
// A page with the three kinds of press: a text field, a slider and a button, and a list whose read runs `onCapture` once
// from the first capture after the pointer is held.
struct DragPage {
    World world;
    TextFieldHandle field;
    SliderHandle slider;
    ButtonHandle button;
    ListHandle reader;
    std::function<void()> onCapture, onWrite;
    Subscription subscription;
    int volume = 50, runs = 0;
    DragPage() {
        field = addField(world, {.id = "name", .label = u"Name", .value = u"hello world, and more text"});
        slider = test::requireValue(world.ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 1}));
        check(bool(slider.connectSource({[this] { return volume; }, test::ignoreNotifications})) &&
              bool(slider.connectImmediate([this](const Change<SliderHandle>& change) {
                  volume = change.value;
                  if (auto run = std::exchange(onWrite, {})) run();
                  return Result{};
              })), "Connect the slider");
        button = test::requireValue(world.ui.addButton({.id = "go", .label = u"Go"}));
        check(bool(button.bind([this] { ++runs; return Result{}; })), "Connect the command");
        reader = test::requireValue(world.ui.addList({.id = "reader", .label = u"Reader"}, {{{"a"}, u"A"}}));
        check(bool(reader.connectSource({[this] {
                  if (world.window.captured) if (auto run = std::exchange(onCapture, {})) run();
                  return std::optional<OptionValue>{};
              }, test::ignoreNotifications})), "Connect a reader that runs an action while the pointer is held");
        subscription = test::requireValue(world.ui.semantics().subscribe([](const SemanticEvent&) {}));
        world.page = [this] {
            return layout::column({layout::component(field), layout::component(slider), layout::component(button),
                                   layout::component(reader)}, 0, 0);
        };
        world.session.arrange();
    }
    std::pair<int, int> inField(unsigned offset) {
        const auto& item = placed(world, field);
        return {item.caretX(offset), center(item.textField.editor).second};
    }
    // Far from the thumb: pressing there writes the value at once.
    std::pair<int, int> onTrack() {
        const auto& track = placed(world, slider).sliderTrack;
        return {track.x + track.w / 10, center(track).second};
    }
};

void textPressCanceledDuringItsCaptureStartsNoDrag() {
    DragPage page;
    auto& world = page.world;
    page.onCapture = [&] { world.session.cancelPointer(); };  // like a modal window opened by the application
    const auto [x, y] = page.inField(2);
    const auto [farX, farY] = page.inField(20);
    world.send(PointerAction::press, x, y);
    check(!page.onCapture && !world.window.captured, "The application canceled the press");
    const auto before = world.selection("name");
    world.send(PointerAction::move, farX, farY);
    check(world.selection("name").anchor == before.anchor && world.selection("name").caret == before.caret,
          "No later move drags a selection");
}

void sliderPressCanceledByItsWriteStartsNoDrag() {
    DragPage page;
    auto& world = page.world;
    page.onWrite = [&] { world.session.cancelPointer(); };
    const auto [x, y] = page.onTrack();
    world.send(PointerAction::press, x, y);
    check(!page.onWrite && page.volume != 50 && !world.window.captured, "The write canceled the press");
    // The next press belongs to the button: a stale drag would take its release.
    const auto [buttonX, buttonY] = center(placed(world, page.button).bounds);
    world.click(buttonX, buttonY);
    check(page.runs == 1, "The slider is no longer dragged, so the button's release reaches it");
}
void nestedPressReplacesSliderPress() {
    DragPage page;
    auto& world = page.world;
    const auto [buttonX, buttonY] = center(placed(world, page.button).bounds);
    int writes = 0;
    page.onWrite = [&] {
        ++writes;
        world.session.cancelPointer();
        world.send(PointerAction::press, buttonX, buttonY);
    };
    const auto [x, y] = page.onTrack();
    world.send(PointerAction::press, x, y);
    check(writes == 1 && page.volume != 50 && world.window.captured, "The slider write completes and the nested press captures");
    world.send(PointerAction::release, buttonX, buttonY);
    check(page.runs == 1 && !world.window.captured, "The release belongs to the nested button press");
}

void closingDuringTheCaptureOfATextPressLetsGoOfThePointer() {
    DragPage page;
    auto& world = page.world;
    page.onCapture = [&] { world.claim.release(); };
    const auto [x, y] = page.inField(2);
    world.session.pointer({PointerAction::press, x, y});
    check(world.claim.status() == Status::busy, "The application closed the host");
    check(!world.window.captured, "The closed host lets go of the pointer");
}

void closingDuringTheWriteOfASliderPressLetsGoOfThePointer() {
    DragPage page;
    auto& world = page.world;
    page.onWrite = [&] { world.claim.release(); };
    const auto [x, y] = page.onTrack();
    world.session.pointer({PointerAction::press, x, y});
    check(world.claim.status() == Status::busy, "The application closed the host");
    check(!world.window.captured, "The closed host lets go of the pointer");
}

// A dropdown's keys and clicks leave their choice in the draft. The page decides when it is applied.
void dropdownKeysAndClicksChooseOnlyTheDraft() {
    FormWorld world;
    auto& handles = world.form.handles;
    auto& region = handles.region;
    const auto opened = [&] { return test::requireValue(region.describe()).expanded; };
    check(bool(region.focus()), "Focus the dropdown");
    world.tap(Key::enter);
    world.tap(Key::down);
    world.tap(Key::down);
    check(opened() && test::requireValue(region.describe()).candidate == OptionValue{"south"} &&
          test::requireValue(region.draft()) == OptionValue{"north"},
          "The arrow keys move the candidate and leave the draft");
    world.tap(Key::escape);
    check(!opened() && test::requireValue(region.describe()).focused && test::requireValue(region.draft()) == OptionValue{"north"},
          "Escape closes the panel, keeps the focus and chooses nothing");

    world.tap(Key::enter);
    world.tap(Key::down);
    world.tap(Key::down);
    world.tap(Key::tab);
    check(!opened() && test::requireValue(handles.volume.describe()).focused &&
          test::requireValue(region.draft()) == OptionValue{"north"},
          "Tab closes the panel without choosing and moves on");

    check(bool(region.focus()), "Focus the dropdown again");
    world.tap(Key::enter);
    world.tap(Key::down);
    world.tap(Key::down);
    const auto introBefore = test::requireValue(handles.intro.describe()).value;
    world.clickOn(handles.longText);
    check(!opened() && test::requireValue(region.draft()) == OptionValue{"north"},
          "A click outside closes the panel and chooses nothing");
    check(test::requireValue(handles.longText.describe()).focused && test::requireValue(handles.intro.describe()).value != introBefore,
          "The same click focuses and runs the button under it");

    check(bool(region.focus()), "Focus the dropdown once more");
    world.tap(Key::enter);
    check(opened() && !world.session.frame().overlays.empty() && world.session.frame().overlays[0].options.size() == 3,
          "The open panel lists the three regions");
    world.clickCenter(world.session.frame().overlays[0].options[2]);
    check(test::requireValue(region.draft()) == OptionValue{"south"} && !opened() &&
          world.form.regionApplied() == OptionValue{"north"},
          "A click on an option of the panel chooses the draft only");
}

// A checkbox and a radio group take the keys and clicks that change their draft; a disabled option takes none.
void checkboxAndRadioGroupTakeKeysAndClicks() {
    FormWorld world;
    auto& handles = world.form.handles;
    check(bool(handles.notices.focus()), "Focus the checkbox");
    world.tap(Key::space);
    check(!test::requireValue(handles.notices.draft()), "Space toggles the checkbox");
    world.clickOn(handles.notices);
    check(test::requireValue(handles.notices.draft()), "A click on the box toggles it back");
    world.clickOn(handles.notices);
    check(!test::requireValue(handles.notices.draft()), "And once more");

    check(bool(handles.mode.focus()), "Focus the radio group");
    world.tap(Key::right);
    check(test::requireValue(handles.mode.draft()) == OptionValue{"focus"}, "The right arrow chooses the next option");
    check(bool(handles.offlineDisabled.invoke()), "Disable the third option");
    world.session.arrange();
    check(placed(world, handles.mode).options.size() == 3, "The group still shows three options");
    world.clickCenter(placed(world, handles.mode).options[2]);
    check(test::requireValue(handles.mode.draft()) == OptionValue{"focus"}, "A click on the disabled option chooses nothing");
    check(bool(handles.mode.enableOption({"offline"}, true)), "Enable it again");
    world.session.arrange();
    world.clickCenter(placed(world, handles.mode).options[2]);
    check(test::requireValue(handles.mode.draft()) == OptionValue{"offline"}, "A click on the enabled option chooses it");

    check(bool(handles.apply.invoke()) && !world.form.noticesApplied() && world.form.modeApplied() == OptionValue{"offline"},
          "Applying writes both drafts");
}

// With the data area disabled, no click or typed character reaches the name; recovering gives both back.
void disabledNameTakesNeitherClickNorText() {
    FormWorld world;
    auto& handles = world.form.handles;
    check(bool(handles.normal.focus()), "Focus a component that stays enabled");
    check(bool(handles.disabled.invoke()), "Disable the data area");
    world.session.arrange();
    const auto before = test::requireValue(handles.name.describe()).value;
    world.clickOn(handles.name);
    world.type(u"X");
    check(world.claim.state().focused() != world.form.ids().name && test::requireValue(handles.name.describe()).value == before,
          "A click on the disabled name does not focus it and typing leaves its text alone");

    check(bool(handles.normal.invoke()), "Recover the data area");
    world.session.arrange();
    world.clickOn(handles.name);
    world.type(u"X");
    check(world.claim.state().focused() == world.form.ids().name &&
          test::requireValue(handles.name.describe()).value.find(u'X') != std::u16string::npos,
          "Once enabled the same click focuses it and typing changes its text");
}

// Three quick presses on a row of a multi-line field select that row's paragraph, without its line feed.
void tripleClickSelectsTheParagraphUnderThePointer() {
    World world;
    auto note = addField(world, {.id = "note", .label = u"Note", .value = u"one two\nthree four\nfive", .multiline = true,
                                 .visibleLines = 4});
    check(bool(note.setWordSegmentation(WordSegmentation::perCharacter)), "Words without a system dictionary");
    world.page = [&] { return layout::column({layout::component(note)}, 12, 12); };
    world.claim.state().setClickClock([] { return std::uint64_t{1000}; }); // every press follows at once
    world.claim.state().setClickSettings({500, 4, 4});
    world.session.arrange();
    const auto& view = placed(world, note).view;
    const int x = view.text.x + 10, y = view.text.y + view.lineHeight + view.lineHeight / 2; // the middle row
    const auto range = [&] {
        const auto s = world.selection("note");
        return std::pair{std::min(s.anchor, s.caret), std::max(s.anchor, s.caret)};
    };
    world.click(x, y);
    check(world.selection("note").anchor == world.selection("note").caret, "One press places a caret");
    world.click(x, y);
    const auto word = range();
    check(word.second > word.first && word.second - word.first < 10, "Two presses select a word");
    world.click(x, y);
    check(range() == std::pair<unsigned, unsigned>{8, 18},
          "Three presses select the middle paragraph without its line feed");
    world.click(x, y);
    check(world.selection("note").anchor == world.selection("note").caret, "A fourth press starts over with a caret");
}
}

// Legacy case: outside_click_closes_the_dropdown_and_reaches_what_is_under_it
TEST(HostSessionPointer, outsideClickClosesTheDropdownAndReachesWhatIsUnderIt) {
    outsideClickClosesTheDropdownAndReachesWhatIsUnderIt();
}

// Legacy case: disabled_components_take_no_click
TEST(HostSessionPointer, disabledComponentsTakeNoClick) {
    disabledComponentsTakeNoClick();
}

// Legacy case: drag_keeps_its_hover_until_the_release
TEST(HostSessionPointer, dragKeepsItsHoverUntilTheRelease) {
    dragKeepsItsHoverUntilTheRelease();
}

// Legacy case: right_release_opens_the_menu_at_the_pointer
TEST(HostSessionPointer, rightReleaseOpensTheMenuAtThePointer) {
    rightReleaseOpensTheMenuAtThePointer();
}

// Legacy case: right_click_keeps_a_selection_it_lands_in
TEST(HostSessionPointer, rightClickKeepsASelectionItLandsIn) {
    rightClickKeepsASelectionItLandsIn();
}

// Legacy case: disabled_menu_rows_and_separators_keep_the_menu_open
TEST(HostSessionPointer, disabledMenuRowsAndSeparatorsKeepTheMenuOpen) {
    disabledMenuRowsAndSeparatorsKeepTheMenuOpen();
}

// Legacy case: menu_clicks_leave_focus_where_it_belongs
TEST(HostSessionPointer, menuClicksLeaveFocusWhereItBelongs) {
    menuClicksLeaveFocusWhereItBelongs();
}

// Legacy case: click_and_drag_work_across_lines
TEST(HostSessionPointer, clickAndDragWorkAcrossLines) {
    clickAndDragWorkAcrossLines();
}

// Legacy case: held_second_press_drags_by_words
TEST(HostSessionPointer, heldSecondPressDragsByWords) {
    heldSecondPressDragsByWords();
}

// Legacy case: canceled_text_drag_stops_repeating_and_selecting
TEST(HostSessionPointer, canceledTextDragStopsRepeatingAndSelecting) {
    canceledTextDragStopsRepeatingAndSelecting();
}

// Legacy case: canceled_thumb_drag_leaves_the_scroll
TEST(HostSessionPointer, canceledThumbDragLeavesTheScroll) {
    canceledThumbDragLeavesTheScroll();
}

// Legacy case: press_hits_the_frame_its_hover_leaves
TEST(HostSessionPointer, pressHitsTheFrameItsHoverLeaves) {
    pressHitsTheFrameItsHoverLeaves();
}

// Legacy case: press_hits_the_frame_its_popup_close_leaves
TEST(HostSessionPointer, pressHitsTheFrameItsPopupCloseLeaves) {
    pressHitsTheFrameItsPopupCloseLeaves();
}

// Legacy case: popup_close_that_closes_the_host_ends_the_press
TEST(HostSessionPointer, popupCloseThatClosesTheHostEndsThePress) {
    popupCloseThatClosesTheHostEndsThePress();
}

// Legacy case: press_canceled_while_focus_moves_ends_without_acting
TEST(HostSessionPointer, pressCanceledWhileFocusMovesEndsWithoutActing) {
    pressCanceledWhileFocusMovesEndsWithoutActing();
}

// Legacy case: action_that_closes_the_host_ends_the_pointer_event
TEST(HostSessionPointer, actionThatClosesTheHostEndsThePointerEvent) {
    actionThatClosesTheHostEndsThePointerEvent();
}

// Legacy case: text_press_canceled_during_its_capture_starts_no_drag
TEST(HostSessionPointer, textPressCanceledDuringItsCaptureStartsNoDrag) {
    textPressCanceledDuringItsCaptureStartsNoDrag();
}

// Legacy case: slider_press_canceled_by_its_write_starts_no_drag
TEST(HostSessionPointer, sliderPressCanceledByItsWriteStartsNoDrag) {
    sliderPressCanceledByItsWriteStartsNoDrag();
}

// Legacy case: closing_during_the_capture_of_a_text_press_lets_go_of_the_pointer
TEST(HostSessionPointer, closingDuringTheCaptureOfATextPressLetsGoOfThePointer) {
    closingDuringTheCaptureOfATextPressLetsGoOfThePointer();
}

// Legacy case: closing_during_the_write_of_a_slider_press_lets_go_of_the_pointer
TEST(HostSessionPointer, closingDuringTheWriteOfASliderPressLetsGoOfThePointer) {
    closingDuringTheWriteOfASliderPressLetsGoOfThePointer();
}

// Legacy case: dropdown_keys_and_clicks_choose_only_the_draft
TEST(HostSessionPointer, dropdownKeysAndClicksChooseOnlyTheDraft) {
    dropdownKeysAndClicksChooseOnlyTheDraft();
}

// Legacy case: checkbox_and_radio_group_take_keys_and_clicks
TEST(HostSessionPointer, checkboxAndRadioGroupTakeKeysAndClicks) {
    checkboxAndRadioGroupTakeKeysAndClicks();
}

// Legacy case: disabled_name_takes_neither_click_nor_text
TEST(HostSessionPointer, disabledNameTakesNeitherClickNorText) {
    disabledNameTakesNeitherClickNorText();
}

TEST(HostSessionPointer, nestedPressReplacesSliderPress) {
    nestedPressReplacesSliderPress();
}

// Legacy case: triple_click_selects_the_paragraph_under_the_pointer
TEST(HostSessionPointer, tripleClickSelectsTheParagraphUnderThePointer) {
    tripleClickSelectsTheParagraphUnderThePointer();
}
