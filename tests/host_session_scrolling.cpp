#include <gtest/gtest.h>
// Layout and scrolling as every desktop host gets them: a HostSession on a fake window. The real-window tests keep
// only the translation of native messages into these calls.
#include "check.hpp"
#include "core_internal.hpp"
#include "desktop_paint.hpp"
#include "drawing_frame_checks.hpp"
#include "fake_measure.hpp"
#include "fake_window.hpp"
#include "geometry.hpp"
#include "isoduo/appearance.hpp"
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

    void send(PointerAction action, int x, int y) { session.pointer({action, x, y, false, 0}); }
    void click(int x, int y) {
        send(PointerAction::press, x, y);
        send(PointerAction::release, x, y);
    }
    void clickCenter(Rect area) { click(area.x + area.w / 2, area.y + area.h / 2); }
    // A wheel step at a point, then the layout the host paints before the next event.
    void wheel(int x, int y, int amount, bool shift = false, bool horizontal = false) {
        session.wheel({.x = x, .y = y, .amount = amount, .horizontal = horizontal, .shift = shift});
        session.arrange();
    }
    // Presses a thumb at its middle, drags it to a point, releases there, then lays the page out.
    void dragThumbTo(Rect thumb, int x, int y) {
        send(PointerAction::press, thumb.x + thumb.w / 2, thumb.y + thumb.h / 2);
        send(PointerAction::move, x, y);
        send(PointerAction::release, x, y);
        session.arrange();
    }
    // A key press the way a host delivers it.
    void key(Key code) {
        const auto before = claim.state().focused();
        claim.state().keyDown({.key = code});
        session.revealRowCursor(code);
        session.afterInput(before);
        session.arrange();
    }
};

template <class Handle> const Placement& placed(const World& world, const Handle& handle) {
    const auto* item = world.session.frame().find(handle);
    check(item != nullptr, "The component is placed");
    static const Placement none;
    return item ? *item : none;
}
std::vector<OptionItem> numberedItems(int count) {
    std::vector<OptionItem> items;
    for (int i = 0; i < count; ++i) items.push_back({{std::to_string(i)}, u"Item"});
    return items;
}
std::u16string numberedLines(int count) {
    std::u16string text;
    for (int i = 1; i <= count; ++i) text += (i > 1 ? u"\n" : u"") + std::u16string(1, static_cast<char16_t>(u'a' + i % 26));
    return text;
}
std::vector<ButtonHandle> addButtons(World& world, int count) {
    std::vector<ButtonHandle> buttons;
    for (int i = 0; i < count; ++i)
        buttons.push_back(test::requireValue(world.ui.addButton({.id = "button" + std::to_string(i), .label = u"Go"})));
    return buttons;
}
std::vector<layout::Node> nodesOf(const std::vector<ButtonHandle>& buttons) {
    std::vector<layout::Node> nodes;
    for (const auto& button : buttons) nodes.push_back(layout::component(button));
    return nodes;
}

void rejectedFirstLayoutLeavesNothingToHit() {
    World world;
    auto buttons = addButtons(world, 2);
    int runs = 0;
    check(bool(buttons[1].bind([&] { ++runs; return Result{}; })), "Connect the command");
    world.page = [&] { return layout::column(nodesOf(buttons)); };
    check(bool(buttons[0].remove()), "Remove a button before the first layout");
    world.session.arrange();
    check(world.session.frame().items.empty() && world.session.frame().overlays.empty(), "The first frame is blank");
    world.click(40, 20);
    world.click(40, 60);
    check(runs == 0 && !world.ui.stopReason(), "A blank frame has nothing to click, and the UI keeps running");
}

void retainedLayoutStaysClickableUntilThePageIsCorrected() {
    World world;
    auto removed = test::requireValue(world.ui.addButton({.id = "removed", .label = u"Removed"}));
    auto original = test::requireValue(world.ui.addButton({.id = "original", .label = u"Original"}));
    auto replacement = test::requireValue(world.ui.addButton({.id = "replacement", .label = u"Replacement"}));
    const OptionItem first{.value = {"first"}, .label = u"First"}, second{.value = {"second"}, .label = u"Second"};
    auto list = test::requireValue(world.ui.addList({.id = "list", .label = u"List"}, {first, second}));
    std::optional<OptionValue> selected;
    check(bool(list.connectSource({[&] { return selected; }, test::ignoreNotifications})) &&
          bool(list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; })),
          "Connect the list");
    int originalRuns = 0, replacementRuns = 0;
    check(bool(original.bind([&] { ++originalRuns; return Result{}; })) &&
          bool(replacement.bind([&] { ++replacementRuns; return Result{}; })), "Connect the buttons");
    bool corrected = false;
    const auto originalPage = layout::column({layout::component(removed), layout::component(original), layout::component(list)});
    world.page = [&] { return corrected ? layout::component(replacement) : originalPage; };
    world.session.arrange();
    const auto button = placed(world, original).bounds;
    const auto firstRow = placed(world, list).options.front();

    check(bool(removed.remove()) && bool(list.setItems({second})), "Invalidate the page and drop the first item");
    world.session.invalidate();
    world.session.arrange();
    check(placed(world, original).bounds == button, "The rejected layout keeps the button where it was");
    world.clickCenter(button);
    check(originalRuns == 1, "The retained button still runs");
    world.clickCenter(firstRow);
    check(selected == second.value, "The surviving item is clickable in the retained row bounds");

    corrected = true;
    world.session.invalidate();
    world.session.arrange();
    check(world.session.frame().find(replacement) && !world.session.frame().find(original), "The corrected page replaces the frame");
    world.clickCenter(placed(world, replacement).bounds);
    check(replacementRuns == 1 && originalRuns == 1, "Clicks follow the corrected layout");
}

void resizeAfterADeepScrollSettlesInTheFirstFrame() {
    World world;
    auto buttons = addButtons(world, 40);
    world.page = [&] { return layout::scroll(layout::column(nodesOf(buttons), 0, 0)); };
    world.session.arrange();
    world.wheel(10, 10, -100000);
    const int deep = world.scroll.offset;
    check(deep > 0 && deep == world.session.frame().maximum, "The wheel stops at the end of the page");

    world.window.client = {700, 600, 1.f};
    world.session.arrange();
    const Frame first = world.session.frame();
    world.session.arrange();
    const Frame& second = world.session.frame();
    check(first.offset == first.maximum && first.offset == deep - 200 && world.scroll.offset == first.offset,
          "A window 200 pixels taller clamps the offset by 200 in its first frame");
    check(first.offset == second.offset && first.maximum == second.maximum && first.viewport == second.viewport &&
          first.items.size() == second.items.size(), "The next frame has the same scroll and the same items");
    for (std::size_t i = 0; i < std::min(first.items.size(), second.items.size()); ++i)
        check(first.items[i].bounds == second.items[i].bounds && first.items[i].clip == second.items[i].clip,
              "Every component is where the first frame put it");
    const auto last = placed(world, buttons.back()).bounds;
    check(test::inside(last, {0, 0, 700, 600}), "The last button is inside the new window");
}

void dropdownPanelScrollsByWheelAndThumb() {
    World world;
    std::optional<OptionValue> value = OptionValue{"0"};
    auto dropdown = test::requireValue(world.ui.addDropdown({.id = "dropdown", .label = u"Font"}, numberedItems(150)));
    check(bool(dropdown.connectSource({[&] { return value; }, test::ignoreNotifications})) &&
          bool(dropdown.connectImmediate([&](const Change<DropdownHandle>& change) { value = change.value; return Result{}; })),
          "Connect the dropdown");
    auto below = addButtons(world, 20);
    world.page = [&] {
        auto nodes = nodesOf(below);
        nodes.insert(nodes.begin(), layout::component(dropdown));
        return layout::scroll(layout::column(std::move(nodes), 0, 0));
    };
    world.session.arrange();
    check(world.session.frame().maximum > 0, "The page under the panel can scroll");
    check(bool(dropdown.open()), "Open the dropdown");
    world.session.arrange();
    auto region = world.session.frame().regions.back();
    world.wheel(region.viewport.x + 4, region.viewport.y + 4, -48);
    check(world.session.frame().regions.back().offset == 48 && world.scroll.offset == 0,
          "The wheel over the panel scrolls the options, not the page");
    check(test::requireValue(dropdown.describe()).expanded && value == OptionValue{"0"},
          "Scrolling keeps the dropdown open and its value");

    region = world.session.frame().regions.back();
    world.dragThumbTo(region.thumb, region.thumb.x + region.thumb.w / 2, region.track.y + region.track.h + 100);
    region = world.session.frame().regions.back();
    check(region.offset == region.maximum && test::requireValue(dropdown.describe()).expanded,
          "Dragging the thumb to the end shows the last options");
    world.wheel(region.viewport.x + 4, region.viewport.y + 4, -48);
    check(world.scroll.offset == 0 && test::requireValue(dropdown.describe()).expanded,
          "At the end of the options the wheel over the panel still leaves the page alone");
    const auto lastRow = world.session.frame().overlays.back().options.back();
    check(test::inside(lastRow, region.viewport), "The last option is inside the panel");
    world.clickCenter(lastRow);
    check(value == OptionValue{"149"}, "The scrolled row under the pointer is the one chosen");
}

// A list of `rows` in its own 220 DIP scroll box, on a scrolling page with `above` buttons over it and 20 under it.
struct ListPage {
    World world;
    std::optional<OptionValue> selected;
    ListHandle list;
    ScrollState inner;
    std::vector<ButtonHandle> buttons;
    ListPage(int rows, int above) {
        list = test::requireValue(world.ui.addList({.id = "list", .label = u"List"}, numberedItems(rows)));
        check(bool(list.connectSource({[this] { return selected; }, test::ignoreNotifications})) &&
              bool(list.connectImmediate([this](const Change<ListHandle>& change) { selected = change.value; return Result{}; })),
              "Connect the list");
        buttons = addButtons(world, above + 20);
        world.page = [this, above] {
            auto nodes = nodesOf(buttons);
            nodes.insert(nodes.begin() + above, layout::scroll(layout::component(list), inner, 220));
            return layout::scroll(layout::column(std::move(nodes), 0, 0));
        };
        world.session.arrange();
    }
    const ScrollRegion& region() { return world.session.frame().regions.back(); }
};

void listScrollsByWheelAndThumbAndClampsWhenItShrinks() {
    ListPage page(100, 0);
    auto& world = page.world;
    const auto clip = page.region().clip;
    world.wheel(clip.x + 10, clip.y + 10, -48);
    check(page.inner.offset == 48 && world.scroll.offset == 0, "The wheel scrolls the list, not the page");
    const auto region = page.region();
    world.dragThumbTo(region.thumb, region.thumb.x + region.thumb.w / 2, region.track.y + region.track.h + 100);
    check(page.inner.offset == page.region().maximum, "Dragging the thumb reaches the end of the list");
    const auto last = placed(world, page.list).options.back();
    check(test::inside(last, page.region().clip), "The last row is inside the list's box");
    world.clickCenter(last);
    check(page.selected == OptionValue{"99"}, "A click selects the row the list scrolled to");

    check(bool(page.list.setItems(numberedItems(1))), "Shrink the list to one item");
    world.session.invalidate();
    world.session.arrange();
    check(page.inner.offset == 0, "A list that no longer overflows is back at its start");
}

void endRevealsItsRowThroughBothViewportsAndTheWheelMovesOn() {
    ListPage page(100, 12);
    auto& world = page.world;
    check(bool(page.list.focus({"0"})), "Focus the list");
    world.session.arrange();
    world.key(Key::end);
    check(page.selected == OptionValue{"99"}, "End selects the last item");
    const auto row = placed(world, page.list).options.back();
    check(page.inner.offset > 0 && world.scroll.offset > 0 && test::inside(row, placed(world, page.list).clip),
          "Both the list and the page scroll until the whole row is visible");

    const int inner = page.inner.offset;
    world.scroll.offset = world.session.frame().maximum / 2;
    world.session.arrange();
    const auto clip = page.region().clip;
    check(clip.h > 0, "The list is still in view");
    const int outer = world.scroll.offset;
    world.wheel(clip.x + 5, clip.y + clip.h / 2, -48);
    check(page.inner.offset == inner && world.scroll.offset == outer + 48, "At the list's end the wheel moves the page");
}

void sidewaysLabelStartsAtTheTextStartAndFollowsWheelsAndThumb() {
    World world;
    // 300 characters in columns of 200 DIP need far more width than the window has.
    auto note = test::requireValue(world.ui.addLabel({.id = "note", .value = std::u16string(300, u'字'),
                                                      .writingMode = WritingMode::vertical}));
    auto below = addButtons(world, 20);
    world.page = [&] {
        auto nodes = nodesOf(below);
        nodes.insert(nodes.begin(), layout::verticalText(note, 200));
        return layout::scroll(layout::column(std::move(nodes), 0, 0));
    };
    world.window.client = {200, 300, 1.f};
    world.session.arrange();
    auto region = [&] { return world.session.frame().regions.back(); };
    check(region().horizontal && region().offset == 0 && region().maximum > 0, "The label scrolls sideways from its start");
    const auto& label = placed(world, note);
    const auto& column = label.columnLayout.columns.front();
    const int ring = label.columnLayout.track.x;
    check(column.bounds.x + column.bounds.w == label.bounds.x + label.bounds.w - ring,
          "The first column is at the right edge, inside the focus ring");

    const int x = label.bounds.x + label.bounds.w / 2, y = label.bounds.y + 40;
    world.wheel(x, y, -48);
    check(region().offset == 48, "A wheel step down reads on");
    world.wheel(x, y, -48, true);
    check(region().offset == 96, "So does Shift with the wheel");
    world.wheel(x, y, 48, false, true);
    check(region().offset == 48 && world.scroll.offset == 0, "The horizontal wheel to the right goes back, and the page stays");

    const auto bar = region();
    const int grabY = bar.thumb.y + bar.thumb.h / 2;
    world.dragThumbTo(bar.thumb, bar.track.x - 40, grabY);
    check(region().offset == region().maximum, "Dragging the thumb to the left end shows the last column");
    world.send(PointerAction::move, bar.thumb.x + bar.thumb.w / 2, grabY);
    world.session.arrange();
    check(region().offset == region().maximum, "A move after the release leaves the label");
}

void multilineFieldFollowsTypingWheelAndThumb() {
    World world;
    auto model = std::make_shared<std::u16string>(numberedLines(6));
    auto note = test::requireValue(world.ui.addTextField({.id = "note", .label = u"Note", .multiline = true, .visibleLines = 3}));
    check(bool(note.connectSource({[model] { return *model; }, test::ignoreNotifications})) &&
          bool(note.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; })), "Connect the field");
    world.page = [&] { return layout::column({layout::component(note)}, 12, 12); };
    world.session.arrange();
    auto line = [&] { return test::requireValue(note.scrollLine()); };
    auto caret = [&] { return world.claim.state().editSnapshot("note")->selection.caret; };
    check(line() == 0, "The field starts at its first line");

    const auto view = placed(world, note).view;
    const int x = view.text.x + 20, y = view.text.y + 10;
    world.wheel(x, y, -48);
    check(line() == 2 && caret() == 0, "One notch scrolls two lines and leaves the caret");
    world.wheel(x, y, -48);
    world.wheel(x, y, -48);
    check(line() == 3 && caret() == 0, "The wheel stops at the last page");

    const auto scrolled = placed(world, note).view;
    world.dragThumbTo(scrolled.thumb, scrolled.thumb.x + scrolled.thumb.w / 2, scrolled.track.y - 30);
    check(line() == 0, "Dragging the field's thumb to the top shows the first line");

    check(bool(note.focus()), "Focus the field");
    world.session.arrange();
    for (int i = 0; i < 5; ++i) world.key(Key::down);
    check(line() == 3, "A caret that moves to line six scrolls the field after it");
}

void menuFlipsAtTheCornerAndScrollsInASmallWindow() {
    World world;
    auto button = addButtons(world, 1).front();
    std::vector<MenuItem> items;
    for (int i = 0; i < 12; ++i) {
        MenuItem item;
        item.id = "item" + std::to_string(i);
        item.label = u"Item";
        items.push_back(std::move(item));
    }
    check(bool(world.ui.addContextMenu(button, items)), "Attach a menu");
    world.page = [&] { return layout::column({layout::component(button)}, 0, 0); };
    world.window.client = {600, 600, 1.f};
    world.session.arrange();

    check(bool(world.ui.openContextMenu(button, MenuPosition{597, 597})), "Open the menu at the bottom right corner");
    world.session.arrange();
    const auto* panel = world.session.frame().menuPanel();
    check(panel && panel->bounds.x + panel->bounds.w == 597 && panel->bounds.y + panel->bounds.h == 597,
          "The menu opens up and to the left of the point");
    check(bool(world.ui.closeContextMenu()), "Close it");

    world.window.client = {300, 140, 1.f};
    world.session.arrange();
    check(bool(world.ui.openContextMenu(button, MenuPosition{20, 20})), "Open the menu in a small window");
    world.session.arrange();
    panel = world.session.frame().menuPanel();
    check(panel && test::inside(panel->bounds, {0, 0, 300, 140}) && panel->menuMaximum > 0, "The menu scrolls inside the window");
    if (!panel) return;
    const int firstRow = panel->menuRows.front().bounds.y;
    const int x = panel->bounds.x + 4, y = panel->bounds.y + 4;
    world.wheel(x, y, -40);
    check(world.session.frame().menuPanel()->menuRows.front().bounds.y == firstRow - 40, "The wheel moves the menu's rows");
}

// A dropdown over a page long enough to scroll.
struct DropdownPage {
    World world;
    DropdownHandle dropdown;
    std::vector<ButtonHandle> below;
    DropdownPage() {
        dropdown = test::requireValue(world.ui.addDropdown({.id = "dropdown", .label = u"Region"}, numberedItems(2)));
        check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{OptionValue{"0"}}; }, test::ignoreNotifications})) &&
              bool(dropdown.connectImmediate([](const Change<DropdownHandle>&) { return Result{}; })), "Connect the dropdown");
        below = addButtons(world, 30);
        world.page = [this] {
            auto nodes = nodesOf(below);
            nodes.insert(nodes.begin(), layout::component(dropdown));
            return layout::scroll(layout::column(std::move(nodes), 0, 0));
        };
        world.session.arrange();
        check(bool(dropdown.focus()) && bool(dropdown.open()), "Open the dropdown");
        world.session.arrange();
    }
    bool expanded() { return test::requireValue(dropdown.describe()).expanded; }
};

void scrollingThePageClosesAnOpenDropdown() {
    DropdownPage wheel;
    wheel.world.wheel(wheel.world.window.client.width - 40, 300, -48);
    check(wheel.world.scroll.offset == 48 && !wheel.expanded(), "A wheel outside the panel scrolls and closes the dropdown");
    check(test::requireValue(wheel.dropdown.describe()).focused, "The dropdown keeps focus");

    DropdownPage thumb;
    const auto region = thumb.world.session.frame().regions.front();
    thumb.world.dragThumbTo(region.thumb, region.thumb.x + region.thumb.w / 2, region.track.y + region.track.h + 100);
    check(thumb.world.scroll.offset == region.maximum && !thumb.expanded(), "So does dragging the page's thumb");
}

void openDialogKeepsThePageStill() {
    World world;
    auto background = addButtons(world, 40);
    auto restore = test::requireValue(world.ui.addButton({.id = "restore", .label = u"Restore"}));
    auto cancel = test::requireValue(world.ui.addButton({.id = "cancel", .label = u"Cancel"}));
    auto dialog = test::requireValue(world.ui.addDialog("dialog", {cancel}, cancel, restore, [](bool) {}));
    world.page = [&] {
        return layout::modal(layout::scroll(layout::column(nodesOf(background), 0, 0)),
                             layout::column({layout::component(cancel)}), dialog);
    };
    world.session.arrange();
    check(bool(dialog.open()), "Open the dialog");
    world.session.arrange();
    check(world.session.frame().modal && world.session.frame().maximum > 0, "The page behind the dialog overflows");
    world.wheel(5, 5, -48);
    check(world.scroll.offset == 0 && test::requireValue(dialog.isOpen()), "The wheel does not move the page behind a dialog");
}

// A dialog of `rowCount` buttons with an OK button below them, in a window too short to show it all. The dialog has no
// scroll node of its own: the framework has to make the content reachable.
struct TallDialog {
    World world;
    std::vector<ButtonHandle> rows;
    ButtonHandle ok, opener;
    DialogHandle dialog;
    int okRuns = 0;
    explicit TallDialog(int rowCount, int initialRow = 0) {
        std::vector<ComponentHandle> members;
        for (int i = 0; i < rowCount; ++i) {
            rows.push_back(test::requireValue(world.ui.addButton({.id = "row" + std::to_string(i), .label = u"Row"})));
            members.push_back(rows.back());
        }
        ok = test::requireValue(world.ui.addButton({.id = "ok", .label = u"OK"}));
        opener = test::requireValue(world.ui.addButton({.id = "opener", .label = u"Open"}));
        members.push_back(ok);
        check(bool(ok.bind([this] { ++okRuns; return Result{}; })), "Connect the OK button");
        dialog = test::requireValue(world.ui.addDialog("dialog", members, rows[initialRow], opener, [](bool) {}));
        world.page = [this] {
            std::vector<layout::Node> nodes;
            for (const auto& row : rows) nodes.push_back(layout::component(row));
            nodes.push_back(layout::component(ok));
            return layout::modal(layout::component(opener), layout::column(std::move(nodes)), dialog);
        };
        world.window.client = {600, 300, 1.f};
        world.session.arrange();
        openDialog();
    }
    // Opens the way an application does: the host notices the focus the dialog took and follows it.
    void openDialog() {
        check(bool(dialog.open(opener)), "Open the dialog");
        world.session.followFocus();
        world.session.arrange();
    }
    const Frame& frame() { return world.session.frame(); }
    // The one scroll region that belongs to the dialog's content.
    const ScrollRegion* contentRegion() {
        const ScrollRegion* found = nullptr;
        for (const auto& region : frame().regions)
            if (region.modalContent && !region.horizontal && region.textField.empty()) found = &region;
        return found;
    }
    bool shown(const ButtonHandle& button) { return test::requireValue(button.describe()).visible; }
};

void tabScrollsTheBottomButtonIntoAShortDialogAndEnterPressesIt() {
    TallDialog page(8);
    auto& world = page.world;
    check(page.frame().modal && !page.shown(page.ok), "The short window leaves the OK button outside the dialog");
    for (int i = 0; i < 20 && test::requireValue(page.ok.describe()).focused == false; ++i) world.key(Key::tab);
    check(test::requireValue(page.ok.describe()).focused, "Tab reaches the OK button");
    const auto panel = page.frame().modalPanel;
    check(page.shown(page.ok) && test::inside(placed(world, page.ok).bounds, panel), "The OK button is scrolled inside the panel");
    world.key(Key::enter);
    check(page.okRuns == 1, "Enter presses it");
}

void wheelScrollsADialogToItsEndWhereAClickPressesTheBottomButton() {
    TallDialog page(8);
    auto& world = page.world;
    const auto* region = page.contentRegion();
    check(region && region->maximum > 0 && region->offset == 0, "The dialog content scrolls and starts at its top");
    if (!region) return;
    const auto panel = page.frame().modalPanel;
    world.wheel(panel.x + panel.w / 2, panel.y + panel.h / 2, -100000);
    region = page.contentRegion();
    check(region && region->offset == region->maximum, "The wheel reaches the end of the content");
    check(test::inside(placed(world, page.ok).bounds, panel), "The OK button is inside the panel");
    world.clickCenter(placed(world, page.ok).bounds);
    check(page.okRuns == 1, "A click presses it");
}

void dialogScrollbarIsDrawnOnThePanelItBelongsTo() {
    TallDialog page(8);
    const auto* region = page.contentRegion();
    check(region && region->thumb.h > 0, "The dialog content has a scrollbar");
    if (!region) return;
    detail::Text text;
    detail::ShapedMeasure shaped(text);
    detail::RecordingCanvas canvas(600, 300, {0, 0, 0});
    detail::paintDesktop(canvas, page.frame(), 1.f, true, page.world.ui, webAppearance(), text, shaped);
    const auto drawnAt = [&](Rect rect) {
        const auto& commands = canvas.list.commands;
        const auto it = std::find_if(commands.begin(), commands.end(), [&](const detail::DrawCommand& command) {
            return command.type == detail::DrawCommand::Type::rounded && command.rect == rect;
        });
        return it == commands.end() ? -1 : static_cast<int>(it - commands.begin());
    };
    const int panel = drawnAt(page.frame().modalPanel), thumb = drawnAt(region->thumb);
    check(panel >= 0 && thumb > panel, "The scrollbar is drawn after the panel, not under it");
}

void largerTextKeepsTheFocusedDialogButtonInView() {
    TallDialog page(8);
    auto& world = page.world;
    for (int i = 0; i < 20 && !test::requireValue(page.ok.describe()).focused; ++i) world.key(Key::tab);
    check(page.shown(page.ok), "The OK button is in view");
    auto settings = world.ui.presentation();
    settings.textSize += 8;
    check(bool(world.ui.setPresentation(settings)), "Enlarge the text");
    world.session.arrange();
    check(page.shown(page.ok) && test::inside(placed(world, page.ok).bounds, page.frame().modalPanel),
          "The focused button stays inside the panel");
}

void reopeningADialogStartsAtItsTop() {
    TallDialog page(8, 1);
    auto& world = page.world;
    const auto panel = page.frame().modalPanel;
    world.wheel(panel.x + panel.w / 2, panel.y + panel.h / 2, -100000);
    check(page.contentRegion() && page.contentRegion()->offset > 0, "The first opening is scrolled down");
    check(bool(page.dialog.settle(false)), "Close the dialog");
    world.session.arrange();
    page.openDialog();
    check(page.contentRegion() && page.contentRegion()->offset == 0, "The second opening starts at the top");
}

void scrollingHidesTheTooltipAndRestartsItsDelay() {
    World world;
    auto buttons = addButtons(world, 30);
    auto tip = test::requireValue(world.ui.addTooltip("tip", buttons[1], u"Help", 500));
    world.page = [&] { return layout::scroll(layout::column(nodesOf(buttons), 0, 0)); };
    world.session.startClocks();
    world.claim.state().windowActive(true);
    world.claim.state().setSystemKeyboardCues(true); // a focus tooltip needs the focus indicator
    world.session.arrange();
    auto visible = [&] { return test::requireValue(tip.visible()); };
    check(bool(buttons[1].focus()), "Focus the tooltip's source");
    world.window.time += std::chrono::milliseconds(500);
    world.session.runDueTimers();
    check(visible(), "The tooltip shows after its delay");

    world.wheel(10, 10, -10);
    check(world.scroll.offset == 10 && !visible(), "Scrolling the page hides it");
    const auto next = world.session.nextDeadline(false);
    check(next && *next - world.window.time == std::chrono::milliseconds(500), "Its whole delay starts again");
    world.window.time += std::chrono::milliseconds(500);
    world.session.runDueTimers();
    check(visible(), "The tooltip returns after the new delay");
}

void scrolledOutDrawingAreaWaitsForItsFrame() {
    World world;
    auto area = test::requireValue(world.ui.addDrawingArea({.id = "indicator", .label = u"Indicator"}));
    auto spacer = test::requireValue(world.ui.addDrawingArea({.id = "spacer", .label = u"Spacer"}));
    int calls = 0;
    check(bool(area.onFrame([&](const FrameInfo&) { ++calls; return Result{}; })), "Connect the frame callback");
    world.page = [&] {
        return layout::scroll(layout::column({layout::drawingArea(area, 20), layout::drawingArea(spacer, 1600)}, 0, 0));
    };
    world.session.startClocks();
    world.session.arrange();
    world.wheel(10, 10, -100);
    check(bool(area.requestFrame()), "Ask for a frame while the area is scrolled out");
    check(test::drawingFramesPaused(world.ui) && !world.session.animationDue() && !world.session.nextDeadline(false),
          "A scrolled-out area asks the host for no frame");
    world.wheel(10, 10, 100);
    check(!test::drawingFramesPaused(world.ui) && world.session.animationDue() && world.session.nextDeadline(false),
          "Scrolled back into view, the pending request is due");
    check(calls == 0, "The session itself runs no frame callback");
}

enum class ClippedRequest { reveal, cancel, remove };

void prepareClippedDrawingArea(ClippedRequest action) {
    using Disposition = detail::HostSession::FrameDisposition;
    World world;
    auto area = test::requireValue(world.ui.addDrawingArea({.id = "indicator", .label = u"Indicator"}));
    auto other = test::requireValue(world.ui.addDrawingArea({.id = "tall", .label = u"Tall"}));
    int areaCalls = 0, otherCalls = 0;
    bool removed = false;
    world.page = [&] {
        std::vector<layout::Node> items;
        if (!removed) items.push_back(layout::drawingArea(area, 20));
        items.push_back(layout::drawingArea(other, 1600));
        return layout::scroll(layout::column(std::move(items), 0, 0));
    };
    check(bool(area.onFrame([&](const FrameInfo&) { ++areaCalls; return Result{}; })) &&
          bool(other.onFrame([&](const FrameInfo&) {
              ++otherCalls;
              return other.requestRedraw();
          })) && bool(other.onDraw([](const DrawingEnvironment&) { return Result{}; })),
          "Install callbacks for the two drawing areas");
    world.session.startClocks();
    world.session.arrange();
    world.claim.state().onInvalidate([&] { world.session.invalidate(); });
    const auto visible = [&](const DrawingAreaHandle& handle) {
        const auto* placement = world.session.frame().find(handle);
        if (!placement) return false;
        const auto shown = intersect(placement->clip, placement->bounds);
        return shown.w > 0 && shown.h > 0;
    };
    check(world.session.frame().result && visible(area) && visible(other), "Both areas start visible");
    check(bool(area.requestFrame()) && bool(other.requestFrame()), "Queue work for both areas before scrolling");
    world.wheel(10, 10, -100);
    check(world.session.frame().result && world.scroll.offset == 100 && !visible(area) && visible(other),
          "Scroll only the short area out of view");
    const auto clipped = world.session.prepareFrame();
    check(clipped.disposition == Disposition::draw && !clipped.scheduleFrame &&
          areaCalls == 0 && otherCalls == 1, "The visible area draws while the clipped request waits");

    check(bool(other.requestFrame()), "Queue the visible area's next request before changing the clipped area");
    if (action == ClippedRequest::cancel) check(bool(area.cancelFrame()), "Cancel the clipped request");
    if (action == ClippedRequest::remove) {
        check(bool(area.remove()), "Remove the area while its request is clipped");
        removed = true;
    }
    world.wheel(10, 10, 100);
    check(world.session.frame().result && world.scroll.offset == 0 && visible(other) &&
          visible(area) == !removed, "Reveal the top of the page again");
    const auto revealed = world.session.prepareFrame();
    check(revealed.disposition == Disposition::draw && !revealed.scheduleFrame &&
          otherCalls == 2 && areaCalls == (action == ClippedRequest::reveal ? 1 : 0),
          "Only the remaining requests run when the top is visible again");
    const auto idle = world.session.prepareFrame();
    check(idle.disposition == Disposition::complete && !idle.scheduleFrame,
          "No request remains after the revealed frame");
}

void clippingDefersARequest() { prepareClippedDrawingArea(ClippedRequest::reveal); }
void cancelingAClippedRequestPreventsDispatch() { prepareClippedDrawingArea(ClippedRequest::cancel); }
void removingAClippedAreaPreventsDispatch() { prepareClippedDrawingArea(ClippedRequest::remove); }
}

// Legacy case: rejected_first_layout_leaves_nothing_to_hit
TEST(HostSessionScrolling, rejectedFirstLayoutLeavesNothingToHit) {
    rejectedFirstLayoutLeavesNothingToHit();
}

// Legacy case: retained_layout_stays_clickable_until_the_page_is_corrected
TEST(HostSessionScrolling, retainedLayoutStaysClickableUntilThePageIsCorrected) {
    retainedLayoutStaysClickableUntilThePageIsCorrected();
}

// Legacy case: resize_after_a_deep_scroll_settles_in_the_first_frame
TEST(HostSessionScrolling, resizeAfterADeepScrollSettlesInTheFirstFrame) {
    resizeAfterADeepScrollSettlesInTheFirstFrame();
}

// Legacy case: dropdown_panel_scrolls_by_wheel_and_thumb
TEST(HostSessionScrolling, dropdownPanelScrollsByWheelAndThumb) {
    dropdownPanelScrollsByWheelAndThumb();
}

// Legacy case: list_scrolls_by_wheel_and_thumb_and_clamps_when_it_shrinks
TEST(HostSessionScrolling, listScrollsByWheelAndThumbAndClampsWhenItShrinks) {
    listScrollsByWheelAndThumbAndClampsWhenItShrinks();
}

// Legacy case: end_reveals_its_row_through_both_viewports_and_the_wheel_moves_on
TEST(HostSessionScrolling, endRevealsItsRowThroughBothViewportsAndTheWheelMovesOn) {
    endRevealsItsRowThroughBothViewportsAndTheWheelMovesOn();
}

// Legacy case: sideways_label_starts_at_the_text_start_and_follows_wheels_and_thumb
TEST(HostSessionScrolling, sidewaysLabelStartsAtTheTextStartAndFollowsWheelsAndThumb) {
    sidewaysLabelStartsAtTheTextStartAndFollowsWheelsAndThumb();
}

// Legacy case: multiline_field_follows_typing_wheel_and_thumb
TEST(HostSessionScrolling, multilineFieldFollowsTypingWheelAndThumb) {
    multilineFieldFollowsTypingWheelAndThumb();
}

// Legacy case: menu_flips_at_the_corner_and_scrolls_in_a_small_window
TEST(HostSessionScrolling, menuFlipsAtTheCornerAndScrollsInASmallWindow) {
    menuFlipsAtTheCornerAndScrollsInASmallWindow();
}

// Legacy case: tab_scrolls_the_bottom_button_into_a_short_dialog_and_enter_presses_it
TEST(HostSessionScrolling, tabScrollsTheBottomButtonIntoAShortDialogAndEnterPressesIt) {
    tabScrollsTheBottomButtonIntoAShortDialogAndEnterPressesIt();
}

// Legacy case: wheel_scrolls_a_dialog_to_its_end_where_a_click_presses_the_bottom_button
TEST(HostSessionScrolling, wheelScrollsADialogToItsEndWhereAClickPressesTheBottomButton) {
    wheelScrollsADialogToItsEndWhereAClickPressesTheBottomButton();
}

// Legacy case: dialog_scrollbar_is_drawn_on_the_panel_it_belongs_to
TEST(HostSessionScrolling, dialogScrollbarIsDrawnOnThePanelItBelongsTo) {
    dialogScrollbarIsDrawnOnThePanelItBelongsTo();
}

// Legacy case: larger_text_keeps_the_focused_dialog_button_in_view
TEST(HostSessionScrolling, largerTextKeepsTheFocusedDialogButtonInView) {
    largerTextKeepsTheFocusedDialogButtonInView();
}

// Legacy case: reopening_a_dialog_starts_at_its_top
TEST(HostSessionScrolling, reopeningADialogStartsAtItsTop) {
    reopeningADialogStartsAtItsTop();
}

// Legacy case: scrolling_the_page_closes_an_open_dropdown
TEST(HostSessionScrolling, scrollingThePageClosesAnOpenDropdown) {
    scrollingThePageClosesAnOpenDropdown();
}

// Legacy case: open_dialog_keeps_the_page_still
TEST(HostSessionScrolling, openDialogKeepsThePageStill) {
    openDialogKeepsThePageStill();
}

// Legacy case: scrolling_hides_the_tooltip_and_restarts_its_delay
TEST(HostSessionScrolling, scrollingHidesTheTooltipAndRestartsItsDelay) {
    scrollingHidesTheTooltipAndRestartsItsDelay();
}

// Legacy case: scrolled_out_drawing_area_waits_for_its_frame
TEST(HostSessionScrolling, scrolledOutDrawingAreaWaitsForItsFrame) {
    scrolledOutDrawingAreaWaitsForItsFrame();
}

// Legacy case: clipping_defers_a_request
TEST(HostSessionScrolling, clippingDefersARequest) {
    clippingDefersARequest();
}

// Legacy case: canceling_a_clipped_request_prevents_dispatch
TEST(HostSessionScrolling, cancelingAClippedRequestPreventsDispatch) {
    cancelingAClippedRequestPreventsDispatch();
}

// Legacy case: removing_a_clipped_area_prevents_dispatch
TEST(HostSessionScrolling, removingAClippedAreaPreventsDispatch) {
    removingAClippedAreaPreventsDispatch();
}
