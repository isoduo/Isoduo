#include <gtest/gtest.h>
#include "check.hpp"
#include "adaptation_fixture.hpp"
#include "core_internal.hpp"
#include "desktop_paint.hpp"
#include "fake_measure.hpp"
#include "fake_renderer_failure.hpp"
#include "fake_window.hpp"
#include "geometry.hpp"
#include "isoduo/appearance.hpp"
#include <algorithm>

using namespace isoduo;
using test::check;
using test::failRenderer;

namespace {
// A HostSession on a fake window. The page is a column with no padding of `buttons`, then `more`, scrolled when
// `scrollingPage`.
struct World {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    detail::HostClaim claim{ui};
    test::FakeMeasure measure;
    test::FakeWindow window;
    ScrollState scroll;
    std::vector<ButtonHandle> buttons;
    std::vector<std::function<layout::Node()>> more;
    bool pageThrows = false;
    std::function<void()> duringPage; // runs inside the page function
    bool scrollingPage = false;
    detail::HostSession session{window, claim, ui, webAppearance(), measure, [this] {
        if (pageThrows) throw std::runtime_error("page");
        if (duringPage) duringPage();
        std::vector<layout::Node> nodes;
        for (const auto& button : buttons) nodes.push_back(layout::component(button));
        for (const auto& node : more) nodes.push_back(node());
        auto column = layout::column(std::move(nodes), 0, 0);
        return scrollingPage ? layout::scroll(std::move(column)) : std::move(column);
    }, scroll};

    // A text field backed by a model, placed after the buttons.
    TextFieldHandle addField(ComponentConfig config) {
        auto model = std::make_shared<std::u16string>(config.value);
        auto field = ui.addTextField(std::move(config)).value.value();
        check(bool(field.connectSource({[model] { return *model; }, test::ignoreNotifications})), "Connect the field's source");
        check(bool(field.connectImmediate([model](const Change<TextFieldHandle>& change) {
            *model = change.value;
            return Result{};
        })), "Connect the field's write");
        more.push_back([field] { return layout::component(field); });
        return field;
    }

    // A 0..100 slider that writes `value` immediately.
    SliderHandle addSlider(std::string id, std::shared_ptr<int> value) {
        auto slider = ui.addSlider({.id = std::move(id), .label = u"Level"}, {0, 100, 1}).value.value();
        check(bool(slider.connectSource({[value] { return *value; }, test::ignoreNotifications})), "Connect the slider's source");
        check(bool(slider.connectImmediate([value](const Change<SliderHandle>& change) {
            *value = change.value;
            return Result{};
        })), "Connect the slider's write");
        more.push_back([slider] { return layout::component(slider); });
        return slider;
    }

    ButtonHandle add(std::string id) {
        buttons.push_back(ui.addButton({.id = std::move(id), .label = u"Go"}).value.value());
        return buttons.back();
    }
};

void arrangeUpdatesTheFrame() {
    World world;
    const auto first = world.add("first");
    world.session.arrange();
    check(bool(world.session.frame().result), "The layout is accepted");
    check(world.session.frame().find(first), "The frame places the page's button");
    check(world.session.geometry() == detail::ClientGeometry{600, 400, 1.f}, "The frame is for the window's geometry");

    const auto second = world.add("second");
    world.session.arrange();
    check(world.session.frame().find(second), "The next layout replaces the frame");
}

void rejectedLayoutKeepsTheFrame() {
    World world;
    const auto kept = world.add("kept");
    auto removed = world.add("removed");
    world.session.arrange();
    const auto before = *world.session.frame().find(kept);
    check(world.session.frame().find(removed), "Both buttons are placed first");

    // The page still names a removed component, so layout rejects it.
    check(bool(removed.remove()), "Remove a button the page still names");
    world.window.client.width = 400;
    world.session.arrange();
    const auto* after = world.session.frame().find(kept);
    check(after && after->bounds.w == before.bounds.w && after->bounds.y == before.bounds.y,
          "The rejected layout keeps the previous placement");
    check(world.session.frame().items.size() == 1, "The removed component leaves the kept frame");
}

void throwingPageStopsTheUi() {
    World world;
    const auto button = world.add("button");
    world.session.arrange();
    world.pageThrows = true;
    bool escaped = false;
    try { world.session.arrange(); }
    catch (const std::exception&) { escaped = true; }
    check(!escaped, "The page's exception stays inside the session");
    check(world.ui.stopReason() && world.ui.stopReason()->kind == StopReasonKind::applicationException,
          "A throwing page stops the UI as an application exception");
    check(world.session.frame().find(button), "The stopped UI keeps its last frame");
}

void layoutIsNeededAfterAChange() {
    World world;
    world.add("button");
    check(world.session.layoutNeeded(), "Nothing is arranged yet");
    world.session.arrange();
    check(!world.session.layoutNeeded(), "The frame is current");
    world.session.invalidateLayout();
    check(world.session.layoutNeeded(), "An invalidated frame needs layout");
    world.session.arrange();
    world.window.client.scale = 2.f;
    check(world.session.layoutNeeded(), "A new window geometry needs layout");
    world.session.arrange();
    check(!world.session.layoutNeeded(), "The frame follows the window's geometry");
}

void arrangePageLeavesTheFrame() {
    World world;
    const auto button = world.add("button");
    const auto other = world.session.arrangePage({300, 200, 1.f}, {});
    check(other.find(button), "The other geometry is arranged");
    check(world.session.frame().items.empty() && world.session.layoutNeeded(), "The current frame is untouched");
}

void arrangePageTakesAnotherScrollState() {
    World world;
    world.scrollingPage = true;
    for (int i = 0; i < 20; ++i) world.add("button" + std::to_string(i));
    ScrollState other;
    const auto frame = world.session.arrangePage({600, 100, 1.f}, other, "button19");
    check(frame.find(world.buttons.back()), "The page is arranged");
    check(other.offset > 0, "Revealing the last button scrolls the given state");
    check(world.scroll.offset == 0, "The session's own scroll state stays where it was");
}
}

template <class Handle> Rect placementOf(World& world, const Handle& handle) {
    const auto* placed = world.session.frame().find(handle);
    check(placed != nullptr, "The component is placed");
    return placed ? placed->bounds : Rect{};
}
void send(World& world, detail::PointerAction action, int x, int y, std::uint64_t now = 0) {
    world.session.pointer({action, x, y, false, now});
}
void click(World& world, int x, int y) {
    send(world, detail::PointerAction::press, x, y);
    send(world, detail::PointerAction::release, x, y);
}

void clickRunsTheButton() {
    World world;
    auto button = world.add("button");
    int runs = 0;
    check(bool(button.bind([&] { ++runs; return Result{}; })), "Connect the command");
    world.session.arrange();
    const auto bounds = placementOf(world, button);
    const int x = bounds.x + bounds.w / 2, y = bounds.y + bounds.h / 2;
    click(world, x, y);
    check(runs == 1, "A press and release on the button runs it");
    send(world, detail::PointerAction::release, x, y);
    check(runs == 1, "A release without a press runs nothing");
    send(world, detail::PointerAction::press, x, y);
    send(world, detail::PointerAction::release, x, bounds.y + bounds.h + 50);
    check(runs == 1, "A release away from the pressed button runs nothing");
}

Selection selectionOf(World& world, std::string_view id) { return world.claim.state().editSnapshot(id)->selection; }

void textDragSelects() {
    World world;
    const auto field = world.addField({.id = "name", .label = u"Name", .value = u"hello world"});
    world.session.arrange();
    const auto editor = world.session.frame().find(field)->textField.editor;
    const int y = editor.y + editor.h / 2, end = editor.x + editor.w - 1;
    send(world, detail::PointerAction::press, editor.x, y);
    send(world, detail::PointerAction::move, end, y);
    check(selectionOf(world, "name").anchor == 0 && selectionOf(world, "name").caret == 11,
          "Dragging to the end selects from the pressed position");
    check(!world.session.dragDeadline(), "A single-line drag has nothing to repeat");
    send(world, detail::PointerAction::release, end, y);
    send(world, detail::PointerAction::move, editor.x, y);
    check(selectionOf(world, "name").caret == 11, "A move after the release changes nothing");
}

void textDragScrollsOnTheHostsClock() {
    World world;
    const auto field = world.addField({.id = "lines", .label = u"Lines", .value = u"a\nb\nc\nd\ne\nf\ng\nh",
                                       .multiline = true, .visibleLines = 3});
    world.session.arrange();
    const auto view = world.session.frame().find(field)->view;
    const int below = view.text.y + view.text.h + 4;
    send(world, detail::PointerAction::press, view.text.x, view.text.y + view.rowHeight / 2, 1000);
    send(world, detail::PointerAction::move, view.text.x, below, 1000);
    const unsigned first = selectionOf(world, "lines").caret;
    check(world.session.dragDeadline() == 1060u, "A drag below the field repeats 60 ms later");
    world.session.continueDrag(1059);
    check(selectionOf(world, "lines").caret == first, "Nothing happens before the deadline");
    world.session.continueDrag(1060);
    const unsigned second = selectionOf(world, "lines").caret;
    check(second > first && world.session.dragDeadline() == 1120u, "At the deadline the selection grows by a line");
    world.session.stopDragScroll();
    world.session.continueDrag(2000);
    check(!world.session.dragDeadline() && selectionOf(world, "lines").caret == second, "A stopped repeat stays stopped");
    send(world, detail::PointerAction::move, view.text.x, below, 3000);
    check(world.session.dragDeadline() == 3060u, "The next move starts it again");
    send(world, detail::PointerAction::release, view.text.x, below, 3000);
    check(!world.session.dragDeadline(), "The release ends the repeat");
}

void sliderDragFollowsThePointer() {
    World world;
    const auto value = std::make_shared<int>(50);
    const auto slider = world.addSlider("level", value);
    world.session.arrange();
    const auto track = world.session.frame().find(slider)->sliderTrack;
    const int y = track.y + track.h / 2;
    send(world, detail::PointerAction::press, track.x + track.w / 2, y);
    send(world, detail::PointerAction::move, track.x - 40, y);
    check(*value == 0, "Dragging past the start writes the minimum");
    send(world, detail::PointerAction::release, track.x + track.w + 40, y);
    check(*value == 100, "The release writes the position it happens at");
    send(world, detail::PointerAction::move, track.x - 40, y);
    check(*value == 100, "A move after the release changes nothing");
}

void sliderReleaseTargetsTheSliderThatStartedTheDrag() {
    World world;
    const auto name = world.addField({.id = "name", .label = u"Name"});
    const auto held = std::make_shared<int>(50), other = std::make_shared<int>(50);
    const auto first = world.addSlider("first", held);
    const auto second = world.addSlider("second", other);
    // Leaving the field moves focus on to the second slider, while the press that left it holds the first.
    check(bool(name.onBlur([&] { check(bool(second.focus()), "Focus the second slider"); })), "Connect the blur");
    check(bool(name.focus()), "The field has focus before the press");
    world.session.arrange();
    const auto track = world.session.frame().find(first)->sliderTrack;
    const int y = track.y + track.h / 2;
    send(world, detail::PointerAction::press, track.x + track.w / 2, y);
    check(world.claim.state().focused() == "second", "Focus is elsewhere during the drag");
    send(world, detail::PointerAction::move, track.x - 40, y);
    check(*held == 0, "The drag moves the pressed slider");
    send(world, detail::PointerAction::release, track.x + track.w + 40, y);
    check(*held == 100, "The release acts on the slider that started the drag");
    check(*other == 50, "The focused slider keeps its value");
    check(!world.claim.state().sliderDragX("first"), "The drag is over");
}

// Buttons enough that the page scrolls in the 400 pixel window.
void fillPage(World& world) {
    world.scrollingPage = true;
    for (int i = 0; i < 40; ++i) world.add("row" + std::to_string(i));
    world.session.arrange();
}

void scrollbarDragScrollsThePage() {
    World world;
    fillPage(world);
    check(world.session.frame().regions.size() == 1, "The page has its scrollbar");
    const auto region = world.session.frame().regions.front();
    const int x = region.thumb.x + region.thumb.w / 2;
    const int redraws = world.window.redraws;
    send(world, detail::PointerAction::press, x, region.thumb.y + 2);
    check(world.scroll.offset == 0, "A press on the thumb grabs it where it is");
    send(world, detail::PointerAction::move, x, region.track.y + region.track.h + 100);
    check(world.scroll.offset == region.maximum, "Dragging the thumb scrolls the page");
    check(world.window.redraws > redraws, "The scrolled page is drawn again");
    send(world, detail::PointerAction::release, x, region.track.y + region.track.h + 100);
    send(world, detail::PointerAction::move, x, region.track.y);
    check(world.scroll.offset == region.maximum, "A move after the release leaves the page");
}

void wheelScrollsThePage() {
    World world;
    fillPage(world);
    world.session.wheel({.x = 100, .y = 100, .amount = -48});
    check(world.scroll.offset == 48 && world.session.layoutNeeded(), "The wheel scrolls the page and asks for a frame");
}

Rect menuRow(World& world, std::string_view id) {
    const auto* menu = world.session.frame().menuPanel();
    check(menu != nullptr, "The menu is placed");
    if (menu) for (const auto& row : menu->menuRows) if (row.id == id) return row.bounds;
    return {};
}
bool menuIsOpen(World& world) { return test::requireValue(world.ui.contextMenuOpen()); }
// A right click at a point, then the layout the host paints before the next event.
void rightClick(World& world, int x, int y) {
    send(world, detail::PointerAction::rightPress, x, y);
    send(world, detail::PointerAction::rightRelease, x, y);
    world.session.arrange();
}

void rightClickAndClickRunAMenuRow() {
    World world;
    const auto field = world.addField({.id = "name", .label = u"Name", .value = u"hello world"});
    world.session.arrange();
    const auto editor = world.session.frame().find(field)->textField.editor;
    const int x = editor.x + 1, y = editor.y + editor.h / 2;
    rightClick(world, x, y);
    check(menuIsOpen(world), "A right click opens the field's menu");
    const auto all = menuRow(world, menuSelectAll);
    send(world, detail::PointerAction::press, all.x + 2, all.y + 2);
    check(menuIsOpen(world), "A press on a row keeps the menu open");
    send(world, detail::PointerAction::release, all.x + 2, all.y + 2);
    check(!menuIsOpen(world) && selectionOf(world, "name").anchor == 0 && selectionOf(world, "name").caret == 11,
          "The release runs the row");
}

void pressOutsideTheMenuOnlyClosesIt() {
    World world;
    auto button = world.add("button");
    int runs = 0;
    check(bool(button.bind([&] { ++runs; return Result{}; })), "Connect the command");
    MenuItem item;
    item.id = "item";
    item.label = u"Item";
    check(bool(world.ui.addContextMenu(button, {item})), "Attach a menu");
    world.session.arrange();
    const auto bounds = placementOf(world, button);
    const int x = bounds.x + 2, y = bounds.y + 2;
    for (const auto action : {detail::PointerAction::press, detail::PointerAction::rightPress}) {
        // The menu opens at the click point, so a point left of it and on the button is outside the menu.
        rightClick(world, bounds.x + bounds.w - 3, y);
        check(menuIsOpen(world), "The menu opens");
        send(world, action, x, y);
        check(!menuIsOpen(world), "A press outside closes the menu");
        send(world, action == detail::PointerAction::press ? detail::PointerAction::release
                                                           : detail::PointerAction::rightRelease, x, y);
        check(runs == 0 && !menuIsOpen(world), "Its release reaches nothing underneath");
        world.session.arrange();
    }
    click(world, x, y);
    check(runs == 1, "The next click reaches the button");
}

void touchNeitherHoversNorHighlights() {
    World world;
    world.claim.state().windowActive(true);
    const auto value = std::make_shared<int>(50);
    const auto field = world.addField({.id = "name", .label = u"Name", .value = u"hello"});
    const auto slider = world.addSlider("level", value);
    world.session.arrange();
    const auto track = world.session.frame().find(slider)->sliderTrack;
    const int x = track.x + track.w / 2, y = track.y + track.h / 2;
    const auto touch = [&](detail::PointerAction action, int atX, int atY) {
        world.session.pointer({action, atX, atY, false, 0, true});
    };
    const auto editor = world.session.frame().find(field)->textField.editor;
    touch(detail::PointerAction::move, x, y);
    touch(detail::PointerAction::press, editor.x + 2, editor.y + editor.h / 2);
    check(!world.claim.state().hoverTarget(), "A touch move and a touch press on text hover nothing");
    touch(detail::PointerAction::release, editor.x + 2, editor.y + editor.h / 2);
    check(!world.claim.state().hoverTarget(), "A touch release hovers nothing");
    touch(detail::PointerAction::press, x, y);
    touch(detail::PointerAction::move, track.x - 40, y);
    check(*value == 0, "A touch still drags");
    touch(detail::PointerAction::release, track.x - 40, y);

    world.session.arrange();
    const auto again = world.session.frame().find(field)->textField.editor;
    send(world, detail::PointerAction::rightPress, again.x + 2, again.y + again.h / 2);
    send(world, detail::PointerAction::rightRelease, again.x + 2, again.y + again.h / 2);
    check(menuIsOpen(world), "The field's context menu opens");
    world.session.arrange();
    const auto row = menuRow(world, menuSelectAll);
    const auto highlighted = [&] {
        for (const auto& item : test::requireValue(world.ui.contextMenu()).items)
            if (item.id == menuSelectAll) return item.highlighted;
        return false;
    };
    touch(detail::PointerAction::move, row.x + row.w / 2, row.y + row.h / 2);
    check(!highlighted(), "A touch move highlights no menu row");
    send(world, detail::PointerAction::move, row.x + row.w / 2, row.y + row.h / 2);
    check(highlighted(), "A mouse move does");
}

void moveWithTheButtonUpDragsNothing() {
    World world;
    const auto value = std::make_shared<int>(50);
    const auto slider = world.addSlider("level", value);
    world.session.arrange();
    const auto track = world.session.frame().find(slider)->sliderTrack;
    const int y = track.y + track.h / 2;
    send(world, detail::PointerAction::press, track.x + track.w / 2, y);
    const int pressed = *value;
    world.session.pointer({detail::PointerAction::move, track.x - 40, y, false, 0, false, true});
    check(*value == pressed, "A move without the button leaves the value");
    send(world, detail::PointerAction::move, track.x - 40, y);
    check(*value == 0, "The drag follows again while the button is down");
}

void cancelPointerAbandonsThePress() {
    World world;
    auto button = world.add("button");
    int runs = 0;
    check(bool(button.bind([&] { ++runs; return Result{}; })), "Connect the command");
    const auto value = std::make_shared<int>(50);
    const auto slider = world.addSlider("level", value);
    world.session.arrange();
    const auto bounds = placementOf(world, button);
    send(world, detail::PointerAction::press, bounds.x + 2, bounds.y + 2);
    world.session.cancelPointer();
    send(world, detail::PointerAction::release, bounds.x + 2, bounds.y + 2);
    check(runs == 0, "A canceled press runs nothing on release");

    const auto track = world.session.frame().find(slider)->sliderTrack;
    const int y = track.y + track.h / 2;
    send(world, detail::PointerAction::press, track.x + track.w / 2, y);
    const int pressed = *value;
    world.session.cancelPointer();
    send(world, detail::PointerAction::move, track.x - 40, y);
    check(*value == pressed, "A canceled drag no longer follows the pointer");
}

void leaveKeepsHoverOnlyDuringADrag() {
    World world;
    world.claim.state().windowActive(true);
    const auto value = std::make_shared<int>(50);
    const auto slider = world.addSlider("level", value);
    world.session.arrange();
    const auto track = world.session.frame().find(slider)->sliderTrack;
    const int x = track.x + track.w / 2, y = track.y + track.h / 2;
    send(world, detail::PointerAction::move, x, y);
    check(world.claim.state().hoverTarget().has_value(), "A move hovers what is under the pointer");
    world.session.pointerLeft();
    check(!world.claim.state().hoverTarget(), "Leaving the window ends the hover");
    send(world, detail::PointerAction::press, x, y);
    world.session.pointerLeft();
    check(world.claim.state().hoverTarget().has_value(), "A held drag keeps its hover when the pointer leaves");
}

void heldPressesCaptureThePointer() {
    World world;
    world.scrollingPage = true;
    auto button = world.add("button");
    for (int i = 0; i < 40; ++i) world.add("row" + std::to_string(i));
    world.session.arrange();
    const auto bounds = placementOf(world, button);
    send(world, detail::PointerAction::press, bounds.x + 2, bounds.y + 2);
    check(world.window.captured, "A press on a component captures the pointer");
    send(world, detail::PointerAction::release, bounds.x + 2, bounds.y + 2);
    check(!world.window.captured, "The release frees it");
    const auto thumb = world.session.frame().regions.front().thumb;
    send(world, detail::PointerAction::press, thumb.x + thumb.w / 2, thumb.y + 2);
    check(world.window.captured, "A held scrollbar thumb captures the pointer");
    world.session.cancelPointer();
    check(!world.window.captured, "Cancel frees it");
}

// True when the whole component is inside the window.
bool visible(World& world, const ButtonHandle& button) {
    const auto bounds = placementOf(world, button);
    return bounds.y >= 0 && bounds.y + bounds.h <= world.window.client.height;
}

void revealScrollsTheTargetIntoViewOnce() {
    World world;
    fillPage(world);
    const auto last = world.buttons.back();
    check(!visible(world, last), "The last button starts below the window");
    const int redraws = world.window.redraws;
    world.session.reveal("row39");
    check(world.session.layoutNeeded() && world.window.redraws > redraws, "A reveal asks for a frame");
    world.session.arrange();
    check(visible(world, last), "The target is scrolled into view");
    check(world.session.revealTarget().empty(), "The target is used up");
    world.scroll.offset = 0;
    world.session.arrange();
    check(world.scroll.offset == 0, "The next layout leaves the page where it is scrolled");
}

void revealAskedForDuringLayoutWaitsForTheNextOne() {
    World world;
    fillPage(world);
    world.session.reveal("row39");
    world.duringPage = [&] {
        world.duringPage = {};
        world.session.reveal("row0");
    };
    world.session.arrange();
    check(visible(world, world.buttons.back()), "The layout under way keeps its target");
    check(world.session.revealTarget() == "row0", "The later request is still pending");
    world.session.arrange();
    check(visible(world, world.buttons.front()), "The next layout honors it");
}

void layoutKeepsItsOwnCopyOfTheTarget() {
    World world;
    fillPage(world);
    std::string target = "row39";
    world.duringPage = [&] { target = "row0"; };
    world.session.arrange(target);
    check(visible(world, world.buttons.back()), "Page code that changes the caller's string leaves the target");
}

void focusMovedByInputIsScrolledIntoView() {
    World world;
    fillPage(world);
    auto first = world.buttons.front(), last = world.buttons.back();
    check(bool(first.focus()), "The first button has focus");
    const auto before = world.claim.state().focused();
    check(bool(last.focus()), "Input moves focus off screen");
    world.session.afterInput(before);
    world.session.arrange();
    check(visible(world, last), "The newly focused button is scrolled into view");
}

// Starts with the page unscrolled, the last button focused and a text field placed below it, off screen.
void tabToAnOffScreenFieldScrollsItIntoView() {
    World world;
    fillPage(world);
    const auto field = world.addField({.id = "name", .label = u"Name"});
    check(bool(world.buttons.back().focus()), "The last button has focus");
    world.session.arrange();
    const auto fieldBounds = [&] { return placementOf(world, field); };
    check(world.scroll.offset == 0, "The page starts unscrolled");
    check(fieldBounds().y >= world.window.client.height, "The field starts below the window");
    const auto before = world.claim.state().focused();
    check(bool(world.claim.state().keyDown({.key = Key::tab})), "Tab moves focus on");
    check(world.claim.state().focused() == "name", "Tab reaches the field");
    world.session.afterInput(before);
    world.session.arrange();
    check(world.scroll.offset > 0, "The page scrolled");
    check(fieldBounds().y >= 0 && fieldBounds().y + fieldBounds().h <= world.window.client.height,
          "The field Tab focused is scrolled into view");
}

void inputThatKeepsFocusKeepsTheScroll() {
    World world;
    fillPage(world);
    auto first = world.buttons.front();
    check(bool(first.focus()), "The first button has focus");
    world.session.wheel({.x = 100, .y = 100, .amount = -480});
    const int scrolled = world.scroll.offset;
    check(scrolled > 0, "The wheel scrolls the focused button away");
    world.session.arrange();
    world.session.afterInput(world.claim.state().focused());
    world.session.arrange();
    check(world.scroll.offset == scrolled, "Input that keeps focus leaves the scroll");
}

// Puts the bottom edge of the window across the button, so only its top is on screen.
Rect cutAcross(World& world, const ButtonHandle& button) {
    world.session.arrange();
    world.window.client.height = placementOf(world, button).y + 4;
    world.session.arrange();
    return placementOf(world, button);
}

void pressScrollsThePressedComponentIntoView() {
    World world;
    fillPage(world);
    const auto button = world.buttons[5];
    const auto bounds = cutAcross(world, button);
    check(!visible(world, button), "The button starts cut off by the window's edge");
    send(world, detail::PointerAction::press, bounds.x + 2, bounds.y + 2);
    check(world.session.revealTarget() == "row5", "The press asks to see what it focused");
    world.session.arrange();
    check(visible(world, button), "The pressed button is scrolled into view");
}

void focusMovedByAClickHandlerIsScrolledIntoView() {
    World world;
    fillPage(world);
    auto first = world.buttons.front(), last = world.buttons.back();
    check(bool(first.bind([&]() -> Result { return last.focus(); })), "Connect the button");
    world.session.arrange();
    const auto bounds = placementOf(world, first);
    click(world, bounds.x + 2, bounds.y + 2);
    world.session.arrange();
    check(visible(world, last), "The button the click moved focus to is scrolled into view");
}

void focusMovedByCodeIsScrolledIntoViewOnce() {
    World world;
    fillPage(world);
    auto last = world.buttons.back();
    world.session.arrange();
    check(bool(last.focus()), "The application moves focus off screen");
    check(world.session.followFocus(), "The session notices the new focus");
    world.session.arrange();
    check(visible(world, last), "The focused button is scrolled into view");
    world.scroll.offset = 0;
    check(!world.session.followFocus(), "Focus that stayed is not followed again");
    world.session.arrange();
    check(world.scroll.offset == 0, "The page stays where the user scrolled it");
}

void focusRevealedByInputIsNotFollowedAgain() {
    World world;
    fillPage(world);
    const auto button = world.buttons[5];
    const auto bounds = cutAcross(world, button);
    send(world, detail::PointerAction::press, bounds.x + 2, bounds.y + 2);
    send(world, detail::PointerAction::release, bounds.x + 2, bounds.y + 2);
    world.session.arrange();
    world.scroll.offset = 0;
    check(!world.session.followFocus(), "The press already revealed its button");
}

ListHandle addList(World& world, int rows) {
    std::vector<OptionItem> items;
    for (int i = 0; i < rows; ++i) items.push_back({{"item" + std::to_string(i)}, u"Item"});
    auto list = world.ui.addList({.id = "list", .label = u"List"}, std::move(items)).value.value();
    check(bool(list.connectSource({[] { return std::optional<OptionValue>{}; }, test::ignoreNotifications})),
          "Connect the list's source");
    check(bool(list.connectImmediate([](const Change<ListHandle>&) { return Result{}; })), "Connect the list's write");
    world.more.push_back([list] { return layout::component(list); });
    return list;
}

void rowCursorKeyScrollsItsRowIntoView() {
    World world;
    world.scrollingPage = true;
    const auto list = addList(world, 40);
    world.session.arrange();
    check(bool(list.focus({"item0"})), "The list has focus");
    world.session.arrange();
    auto& state = world.claim.state();
    state.keyDown({Key::end, false, false, false, 0});
    world.session.revealRowCursor(Key::other);
    check(world.session.revealTarget().empty(), "A key that moves no row cursor reveals nothing");
    world.session.revealRowCursor(Key::end);
    world.session.arrange();
    const auto row = world.session.frame().find(list)->options.back();
    check(row.y >= 0 && row.y + row.h <= world.window.client.height, "The row the cursor moved to is scrolled into view");
}

// The keyboard twin of action_that_closes_the_host_ends_the_pointer_event in host_session_pointer.cpp.
void keyThatClosesTheHostEndsTheKeyEvent() {
    // Like the Win32 host, which closes during a nested message loop when the renderer fails unhandled.
    for (const Key key : {Key::enter, Key::tab}) {
        World world;
        const auto field = world.addField({.id = "name", .label = u"Name"});
        auto button = world.add("go");
        check(bool(button.bind([&] { world.claim.release(); return Result{}; })), "Close the host on Enter");
        check(bool(field.onBlur([&] { world.claim.release(); })), "Close the host on blur");
        world.session.arrange();
        check(key == Key::enter ? bool(button.focus()) : bool(field.focus()), "Focus what the key acts on");
        // Taken first: the closed host no longer holds the UI.
        auto& state = world.claim.state();
        const auto before = state.focused();
        // What the Win32 host does with a key press.
        state.keyDown({.key = key});
        world.session.revealRowCursor(key);
        world.session.afterInput(before);
        check(world.claim.status() == Status::busy, key == Key::enter ? "Enter closed the host" : "Tab closed the host");
        check(world.session.revealTarget().empty(), "The closed host reveals nothing");
    }
}

// The wheel and a held text drag lay the page out first when it is out of date. Like the Win32 host, which closes
// during a nested message loop when the renderer fails unhandled, the page can close the host.
void pageThatClosesTheHostEndsTheWheelAndTheDrag() {
    {
        World world;
        world.add("go");
        world.session.arrange();
        world.duringPage = [&] { world.claim.release(); };
        world.session.invalidateLayout();
        world.session.wheel({.x = 10, .y = 10, .amount = -48, .horizontal = true});
        check(world.claim.status() == Status::busy, "The page closed the host before the wheel turned");
    }
    {
        World world;
        const auto field = world.addField({.id = "lines", .label = u"Lines", .value = u"a\nb\nc\nd\ne\nf\ng\nh",
                                           .multiline = true, .visibleLines = 3});
        world.session.arrange();
        const auto view = world.session.frame().find(field)->view;
        send(world, detail::PointerAction::press, view.text.x, view.text.y + view.rowHeight / 2, 1000);
        send(world, detail::PointerAction::move, view.text.x, view.text.y + view.text.h + 4, 1000);
        const auto deadline = world.session.dragDeadline();
        check(deadline.has_value(), "A drag below the field repeats");
        world.duringPage = [&] { world.claim.release(); };
        world.session.invalidateLayout();
        world.session.continueDrag(deadline.value_or(0));
        check(world.claim.status() == Status::busy, "The page closed the host before the drag scrolled");
    }
}

void pressOnAListRowDropsThePendingReveal() {
    World world;
    const auto name = world.addField({.id = "name", .label = u"Name"});
    auto button = world.add("button");
    const auto list = addList(world, 2);
    MenuItem item;
    item.id = "item";
    item.label = u"Item";
    check(bool(world.ui.addContextMenu(list, {item})), "Attach a menu to the list");
    // Leaving the field asks for a reveal while the press is still being handled.
    check(bool(name.onBlur([&] { world.session.reveal("name"); })), "Connect the blur");
    world.session.arrange();
    check(bool(name.focus()), "The field has focus");
    const auto bounds = placementOf(world, button);
    send(world, detail::PointerAction::press, bounds.x + 2, bounds.y + 2);
    check(world.session.revealTarget() == "button", "A press that moves focus reveals what it focused");
    send(world, detail::PointerAction::release, bounds.x + 2, bounds.y + 2);

    check(bool(name.focus()), "The field has focus again");
    world.session.arrange();
    const auto row = world.session.frame().find(list)->options.front();
    send(world, detail::PointerAction::press, row.x + 2, row.y + 2);
    check(world.session.revealTarget().empty(), "The pressed row is already visible");
    check(!world.session.followFocus(), "Nor does the list count as newly focused");
    send(world, detail::PointerAction::release, row.x + 2, row.y + 2);

    check(bool(name.focus()), "The field has focus once more");
    world.session.arrange();
    const auto second = world.session.frame().find(list)->options.back();
    send(world, detail::PointerAction::rightPress, second.x + 2, second.y + 2);
    send(world, detail::PointerAction::rightRelease, second.x + 2, second.y + 2);
    check(menuIsOpen(world), "The row's menu opens");
    check(world.session.revealTarget().empty(), "A right click's row is already visible too");
}

// A page that scrolls, with the component placed after one button.
template <class Handle> void placeAfterAButton(World& world, const Handle& handle) {
    world.scrollingPage = true;
    world.add("button");
    world.more.push_back([handle] { return layout::component(handle); });
}

// Puts the bottom edge of the window just below the component's third option: the fourth is cut off, so the component
// still fits the window once it is scrolled into view.
// Returns the first option.
template <class Handle> Rect cutBelowThirdOption(World& world, const Handle& handle) {
    world.session.arrange();
    const auto& third = world.session.frame().find(handle)->options[2];
    world.window.client.height = third.y + third.h + 2;
    world.session.arrange();
    const auto* placed = world.session.frame().find(handle);
    check(placed->bounds.y + placed->bounds.h > world.window.client.height, "The window's edge cuts the component off");
    return placed->options.front();
}

RadioGroupHandle addRadioGroup(World& world, std::shared_ptr<std::optional<OptionValue>> model) {
    auto group = world.ui.addRadioGroup({.id = "group", .label = u"Group"},
        {{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C"}, {{"d"}, u"D"}}).value.value();
    check(bool(group.connectSource({[model] { return *model; }, test::ignoreNotifications})), "Connect the group's source");
    check(bool(group.connectImmediate([model](const Change<RadioGroupHandle>& change) {
        *model = change.value;
        return Result{};
    })), "Connect the group's write");
    placeAfterAButton(world, group);
    return group;
}

void pressOnAnOptionOfACutOffRadioGroupSelectsIt() {
    World world;
    const auto model = std::make_shared<std::optional<OptionValue>>();
    const auto group = addRadioGroup(world, model);
    const auto first = cutBelowThirdOption(world, group);
    const int x = first.x + 2, y = first.y + first.h / 2;
    send(world, detail::PointerAction::press, x, y);
    check(world.claim.state().focused() == "group", "The press focuses the group");
    check(world.session.revealTarget().empty(), "The pressed option is already visible");
    // The page is laid out again between the press and the release.
    world.session.arrange();
    check(world.scroll.offset == 0, "The press does not scroll the page");
    send(world, detail::PointerAction::release, x, y);
    check(*model == OptionValue{"a"}, "Releasing on the pressed option selects it");
}

void pressOnACutOffGroupsLabelStillRevealsIt() {
    World world;
    const auto group = addRadioGroup(world, std::make_shared<std::optional<OptionValue>>());
    cutBelowThirdOption(world, group);
    const auto bounds = placementOf(world, group);
    send(world, detail::PointerAction::press, bounds.x + 2, bounds.y + 1);
    check(world.claim.state().focused() == "group", "The press focuses the group");
    check(world.session.revealTarget() == "group", "A press between options still reveals the group");
    world.session.arrange();
    check(world.scroll.offset > 0, "The group is scrolled into view");
}

void tabToACutOffRadioGroupScrollsItIntoView() {
    World world;
    const auto group = addRadioGroup(world, std::make_shared<std::optional<OptionValue>>());
    cutBelowThirdOption(world, group);
    check(bool(world.buttons.front().focus()), "The button has focus");
    const auto before = world.claim.state().focused();
    check(bool(world.claim.state().keyDown({.key = Key::tab})), "Tab moves focus on");
    check(world.claim.state().focused() == "group", "Tab reaches the group");
    world.session.afterInput(before);
    check(world.session.revealTarget() == "group", "Keyboard focus still asks to see the group");
    world.session.arrange();
    const auto* placed = world.session.frame().find(group);
    check(placed->bounds.y >= 0 && placed->bounds.y + placed->bounds.h <= world.window.client.height,
          "The group Tab focused is scrolled into view");
}

void rightClickOnAnOptionOfACutOffRadioGroupDropsTheReveal() {
    World world;
    const auto group = addRadioGroup(world, std::make_shared<std::optional<OptionValue>>());
    MenuItem item;
    item.id = "item";
    item.label = u"Item";
    check(bool(world.ui.addContextMenu(group, {item})), "Attach a menu to the group");
    const auto first = cutBelowThirdOption(world, group);
    const int x = first.x + 2, y = first.y + first.h / 2;
    send(world, detail::PointerAction::rightPress, x, y);
    send(world, detail::PointerAction::rightRelease, x, y);
    check(menuIsOpen(world), "The option's menu opens");
    check(world.claim.state().focused() == "group", "The right click focuses the group");
    check(world.session.revealTarget().empty(), "The option the menu opened on is already visible");
    world.session.arrange();
    check(world.scroll.offset == 0, "The right click does not scroll the page");
}

void pressOnAnOptionOfACutOffNavigationListSelectsIt() {
    World world;
    auto nav = world.ui.addNavigationList({.id = "nav", .label = u"Nav"},
        {{{"a"}, u"A", true, {}}, {{"b"}, u"B", true, {}}, {{"c"}, u"C", true, {}}, {{"d"}, u"D", true, {}}},
        {"d"}).value.value();
    placeAfterAButton(world, nav);
    const auto first = cutBelowThirdOption(world, nav);
    check(test::requireValue(nav.selected()) == OptionValue{"d"}, "The last page starts active");
    const int x = first.x + 2, y = first.y + first.h / 2;
    send(world, detail::PointerAction::press, x, y);
    check(world.session.revealTarget().empty(), "The pressed page is already visible");
    world.session.arrange();
    check(world.scroll.offset == 0, "The press does not scroll the page");
    send(world, detail::PointerAction::release, x, y);
    check(test::requireValue(nav.selected()) == OptionValue{"a"}, "Releasing on the pressed page activates it");
}

// The tabs' title sits above their row, so a page scrolled down by the reveal would put the title under the pointer.
void pressOnATabBelowATitleSelectsIt() {
    World world;
    world.scrollingPage = true;
    auto tabs = world.ui.addTabs({.id = "tabs", .label = u"Tabs"},
        {{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}}).value.value();
    world.more.push_back([tabs] { return layout::component(tabs); });
    for (int i = 0; i < 20; ++i) {
        auto below = world.ui.addButton({.id = "below" + std::to_string(i), .label = u"Go"}).value.value();
        world.more.push_back([below] { return layout::component(below); });
    }
    world.session.arrange();
    const auto row = world.session.frame().find(tabs)->options.back();
    check(row.y > 0, "The tabs have a title above their row");
    // Four pixels of the row are left under the window's top edge.
    world.scroll.offset = row.y + row.h - 4;
    world.session.arrange();
    const int offset = world.scroll.offset;
    const auto* placed = world.session.frame().find(tabs);
    check(offset == row.y + row.h - 4 && placed->bounds.y < 0, "The window's top edge cuts the tabs off");
    const auto cut = placed->options.back();
    check(cut.y + cut.h == 4, "Only the bottom of the row is visible");
    const int x = cut.x + cut.w / 2;
    send(world, detail::PointerAction::press, x, 1);
    check(world.claim.state().focused() == "tabs", "The press focuses the tabs");
    check(world.session.revealTarget().empty(), "The pressed tab is already visible");
    world.session.arrange();
    check(world.scroll.offset == offset, "The press does not scroll the page");
    send(world, detail::PointerAction::release, x, 1);
    check(test::requireValue(tabs.active()) == OptionValue{"two"}, "Releasing on the pressed tab selects it");
}

// The caret of a press is read from the frame it lands on and the drag keeps it as a text position, so the page
// scrolling under the pointer does not move where the selection starts.
void textDragStartSurvivesTheRevealOfAMultilineField() {
    World world;
    world.scrollingPage = true;
    world.add("button");
    const auto field = world.addField({.id = "lines", .label = u"Lines", .value = u"a\nb\nc\nd\ne\nf\ng\nh",
                                       .multiline = true, .visibleLines = 3});
    world.session.arrange();
    const auto& view = world.session.frame().find(field)->view;
    world.window.client.height = view.text.y + view.rowHeight * 2;
    world.session.arrange();
    const auto cut = world.session.frame().find(field)->view;
    const int x = cut.text.x, y = cut.text.y + cut.rowHeight * 3 / 2;
    check(placementOf(world, field).y + placementOf(world, field).h > world.window.client.height, "The window's edge cuts the field off");
    send(world, detail::PointerAction::press, x, y, 1000);
    check(selectionOf(world, "lines").caret == 2, "The press puts the caret at the start of the second line");
    check(world.session.revealTarget() == "lines", "A press on a field with no options still reveals it");
    world.session.arrange();
    check(world.scroll.offset > 0, "The page scrolls under the pointer");
    const auto moved = world.session.frame().find(field)->view;
    send(world, detail::PointerAction::move, x, moved.text.y + moved.text.h - 1, 1000);
    check(selectionOf(world, "lines").anchor == 2 && selectionOf(world, "lines").caret > 2,
          "The drag still starts where the press landed");
}

void pointerActsOnACurrentFrame() {
    World world;
    const auto first = world.add("first");
    world.session.arrange();
    const auto bounds = placementOf(world, first);
    auto second = world.add("second");
    int runs = 0;
    check(bool(second.bind([&] { ++runs; return Result{}; })), "Connect the command");
    world.session.invalidate();
    // The second button sits right below the first, in a frame nobody has arranged yet.
    click(world, bounds.x + 2, bounds.y + bounds.h + 2);
    check(runs == 1, "The session lays the page out before it routes the pointer");
}

namespace {
using std::chrono::milliseconds;

// A HostSession on a fake window whose time only the test moves. The page holds a button with a 500 ms tooltip,
// a slider and a drawing area.
struct Timed {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    detail::HostClaim claim{ui};
    test::FakeMeasure measure;
    test::FakeWindow window;
    ScrollState scroll;
    int volume = 45;
    ButtonHandle button = test::requireValue(ui.addButton({.id = "button", .label = u"Go"}));
    TooltipHandle tip = test::requireValue(ui.addTooltip("button.tip", button, u"Help", 500));
    SliderHandle slider = test::requireValue(ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 5}));
    DrawingAreaHandle area = test::requireValue(ui.addDrawingArea({.id = "area", .label = u"Area"}));
    detail::HostSession session{window, claim, ui, webAppearance(), measure, [this] {
        return layout::column({layout::component(button), layout::component(slider),
                               layout::drawingArea(area, 20)}, 0, 0);
    }, scroll};

    Timed() {
        check(bool(slider.connectSource({[this] { return volume; }, test::ignoreNotifications})) &&
              bool(slider.connectImmediate([this](const Change<SliderHandle>& change) {
                  volume = change.value;
                  return Result{};
              })) && bool(area.onFrame([](const FrameInfo&) { return Result{}; })), "Connect the page's components");
        session.startClocks();
        claim.state().windowActive(true);
        claim.state().setSystemKeyboardCues(true);  // a focus tooltip needs the focus indicator
        session.arrange();
    }
    // The wait the session asks the host for, from the fake window's current time.
    std::optional<milliseconds> wait(bool hidden = false) {
        const auto next = session.nextDeadline(hidden);
        if (!next) return std::nullopt;
        return std::chrono::duration_cast<milliseconds>(*next - window.time);
    }
    void advance(int ms) { window.time += milliseconds(ms); }
    bool tipVisible() const { return test::requireValue(tip.visible()); }
    // One arrow key press on the slider, which starts the thumb transition.
    void step() {
        check(bool(slider.focus()) && bool(claim.state().keyDown({.key = Key::right})), "Step the slider");
        check(claim.state().animationRunning(), "The step starts a transition");
    }
    double thumb() {
        const auto ratio = claim.state().sliderAnimatedRatio("volume");
        check(ratio.has_value(), "The thumb is between its two positions");
        return *ratio;
    }
};

void tooltipAppearsAtTheReportedTime() {
    Timed timed;
    check(!timed.wait(), "Nothing is scheduled while nothing waits");
    check(bool(timed.button.focus()), "Focus the tooltip's source");
    check(timed.wait() == milliseconds(500), "The session reports when the tooltip is due");
    timed.advance(499);
    timed.session.runDueTimers();
    check(!timed.tipVisible() && timed.wait() == milliseconds(1), "The tooltip is not due yet");
    timed.advance(1);
    check(!timed.tipVisible(), "Time alone changes nothing: the host has to call back");
    timed.session.runDueTimers();
    check(timed.tipVisible(), "The tooltip appears at the reported time");
    check(!timed.wait(), "Nothing is left to schedule");
}

void hiddenWindowKeepsTooltipTimesOnly() {
    Timed timed;
    check(bool(timed.button.focus()) && bool(timed.area.requestFrame()), "Wait for a tooltip and a frame");
    check(timed.wait(false) == milliseconds(0), "A visible window is due for the requested frame");
    check(timed.wait(true) == milliseconds(500), "A hidden window waits for the tooltip only");
}

void transitionAdvancesFrameByFrame() {
    Timed timed;
    timed.step();
    check(timed.session.animationDue(), "The first frame of a transition is due at once");
    timed.session.arrange();
    const auto first = timed.session.prepareFrame();
    check(first.disposition == detail::HostSession::FrameDisposition::draw, "The frame advances the transition");
    check(!timed.session.layoutNeeded(), "A transition frame hands off current layout");
    const double start = timed.thumb();
    check(timed.wait() == milliseconds(16), "The session reports when the next frame is due");
    timed.advance(15);
    check(!timed.session.animationDue(), "The next frame is not due yet");
    timed.advance(1);
    check(timed.session.animationDue(), "The next frame is due at the reported time");
    check(timed.session.prepareFrame().disposition == detail::HostSession::FrameDisposition::draw,
          "The second frame advances the transition");
    check(timed.thumb() > start, "The thumb moved with the fake time");
    timed.advance(200);
    timed.session.arrange();
    check(!timed.claim.state().animationRunning() && timed.session.animationDue(), "The landed position is still undrawn");
    check(timed.session.prepareFrame().disposition == detail::HostSession::FrameDisposition::draw,
          "One more frame draws the landed position");
    check(!timed.session.animationDue() && !timed.wait(), "A finished transition schedules nothing");
    timed.session.arrange();
    check(timed.session.prepareFrame().disposition == detail::HostSession::FrameDisposition::complete &&
          !timed.session.layoutNeeded(), "A still frame keeps its layout");
}

void pacedWindowGetsNoFrameTime() {
    Timed timed;
    timed.window.paced = true;
    timed.step();
    check(timed.session.prepareFrame().disposition == detail::HostSession::FrameDisposition::draw,
          "The frame advances the transition");
    check(timed.session.animationDue(), "The window system decides when the next frame is drawn");
    check(!timed.wait(), "The session reports no frame time to a paced window");
}

void applicationFrameRequestIsScheduled() {
    Timed timed;
    check(!timed.session.animationDue() && !timed.wait(), "No frame is wanted yet");
    check(bool(timed.area.onFrame([&](const FrameInfo&) { return timed.area.requestFrame(); })),
          "Continue the callback without changing the layout");
    check(bool(timed.area.requestFrame()), "Request a frame");
    check(timed.session.animationDue() && timed.wait() == milliseconds(0), "The requested frame is due");
    const auto frame = timed.session.prepareFrame();
    check(frame.disposition == detail::HostSession::FrameDisposition::complete && frame.scheduleFrame,
          "A callback can continue without drawing");
    check(timed.wait() == milliseconds(16), "The continuation is due after one frame interval");
}

void stoppedAnimationsScheduleNothing() {
    Timed timed;
    timed.step();
    check(timed.session.prepareFrame().scheduleFrame, "The transition runs");
    timed.session.stopAnimations();
    check(!test::requireValue(timed.ui.animating()), "The transition lands at once");
    check(!timed.session.animationDue() && !timed.wait(), "Nothing is left to schedule");
}

void coveredWindowIsLookedAtAgain() {
    Timed timed;
    timed.window.obscured = true;
    check(!timed.wait(true), "A covered window with nothing requested schedules nothing");
    check(bool(timed.area.requestFrame()), "Request a frame");
    check(timed.wait(true) == milliseconds(250), "The session reports when to look at the window again");
    timed.advance(100);
    check(timed.wait(true) == milliseconds(150), "Asking again does not postpone the look");
    timed.advance(150);
    timed.session.runDueTimers();
    check(timed.wait(true) == milliseconds(250), "A window that is still covered is looked at once more");
    check(bool(timed.area.cancelFrame()) && !timed.wait(true), "Nothing is looked for without a request");
    timed.advance(40);
    check(bool(timed.area.requestFrame()) && timed.wait(true) == milliseconds(250), "A new request starts a new wait");

    check(bool(timed.area.cancelFrame()) && !timed.wait(true), "The covered host is idle again");
    using Session = detail::HostSession;
    timed.session.setFrameHidden(true);
    const int redraws = timed.window.redraws;
    check(timed.session.prepareFrame(true, true, Session::FrameOpportunity::paint).disposition ==
              Session::FrameDisposition::paused,
          "A native paint received while already covered leaves a pending redraw");
    check(timed.wait(true) == milliseconds(250), "A redraw alone schedules a coverage recheck");
    timed.advance(250);
    timed.session.runDueTimers();
    check(timed.window.redraws == redraws && timed.wait(true) == milliseconds(250),
          "A recheck while still covered waits again without invalidating");

    timed.window.obscured = false;
    check(!timed.wait(true), "A hidden window with a pending redraw needs no coverage recheck");
    timed.advance(250);
    timed.session.runDueTimers();
    timed.session.setFrameHidden(false);
    check(timed.window.redraws == redraws + 1, "Uncovering requests one replacement paint");
    const auto paint = timed.session.prepareFrame(false, false, Session::FrameOpportunity::paint);
    check(paint.disposition == Session::FrameDisposition::draw && paint.time == timed.window.time,
          "The replacement paint hands off the pending redraw at the current time");
    check(timed.window.redraws == redraws + 1 && !timed.wait(), "The replacement paint returns the host to idle");
}

void firedTimerCountsAsReached() {
    Timed timed;
    timed.step();
    check(timed.session.prepareFrame().scheduleFrame, "The transition runs");
    const auto next = timed.session.nextDeadline(false);
    check(next.has_value(), "The next frame has a time");
    timed.advance(10);  // a native timer may fire before the window's clock gets there
    check(!timed.session.animationDue(), "By the window's clock the frame is not due");
    check(timed.session.animationDue(*next), "The reached deadline makes the frame due");
    timed.window.obscured = true;
    check(bool(timed.area.requestFrame()), "Request a frame");
    const auto look = timed.session.nextDeadline(true);
    check(look.has_value(), "The covered window has a time");
    timed.session.runDueTimers(*look);
    check(timed.wait(true) == milliseconds(250), "The reached deadline starts the next wait");
}

void transitionFramesAreToldApartFromRequests() {
    using Disposition = detail::HostSession::FrameDisposition;
    Timed timed;
    check(bool(timed.area.requestFrame()), "Queue one callback");
    check(timed.session.prepareFrame().disposition == Disposition::complete, "A request alone draws nothing");
    timed.step();
    const auto running = timed.session.prepareFrame();
    check(running.disposition == Disposition::draw, "A running transition has to be drawn");
    check(running.scheduleFrame, "The transition runs");
    timed.advance(200);
    timed.session.arrange();
    const auto endpoint = timed.session.prepareFrame();
    check(endpoint.disposition == Disposition::draw, "The landed position still has to be drawn");
    check(!endpoint.scheduleFrame, "Then nothing is left to draw");
}
}

void imeTargetFollowsFocus() {
    World world;
    const auto first = world.addField({.id = "first", .label = u"First", .value = u"one"});
    const auto second = world.addField({.id = "second", .label = u"Second", .value = u"two\nlines",
                                        .multiline = true});
    auto button = world.add("button");
    world.session.arrange();
    world.session.syncIme(true);
    check(!world.window.ime, "No field has focus, so there is no target");

    check(bool(first.focus()), "Focus the first field");
    world.session.syncIme(true);
    check(world.window.ime.has_value(), "The focused field becomes the target");
    const auto onFirst = *world.window.ime;
    check(onFirst.text == u"one" && !onFirst.multiline, "The target carries the field's text");
    check(test::inside(onFirst.caret, placementOf(world, first)), "The caret is in the field");
    world.session.syncIme(true);
    check(world.window.ime->target == onFirst.target, "The same field keeps its target");

    check(bool(second.focus()), "Focus the second field");
    world.session.syncIme(true);
    check(world.window.ime && world.window.ime->target != onFirst.target, "The next field is a new target");
    check(world.window.ime->text == u"two\nlines" && world.window.ime->multiline, "It carries that field's text");
    check(test::inside(world.window.ime->caret, placementOf(world, second)), "The caret moved with the focus");

    check(bool(button.focus()), "Focus the button");
    world.session.syncIme(true);
    check(!world.window.ime, "A button is not an input method target");
}

// A world with one focused field that the input method targets.
struct Typing {
    World world;
    TextFieldHandle field;
    explicit Typing(std::u16string value = {}) {
        field = world.addField({.id = "name", .label = u"Name", .value = std::move(value)});
        world.session.arrange();
        check(bool(field.focus()), "Focus the field");
        check(bool(world.claim.state().keyDown({Key::end})), "Put the caret at the end");
        sync();
    }
    // The layout and sync a host does after each event.
    void sync(bool externalChange = true) {
        if (world.session.layoutNeeded()) world.session.arrange();
        world.session.syncIme(true, externalChange);
    }
    std::uint64_t target() { return world.window.ime ? world.window.ime->target : 0; }
    void preedit(std::u16string text) {
        const auto cursor = static_cast<unsigned>(text.size());
        world.session.editIme({.target = target(), .preedit = std::move(text), .cursor = cursor, .replacePreedit = true});
        sync(false);
    }
    EditSession edit() { return world.claim.state().editSnapshot("name").value(); }
};

void imeEditsReachTheTarget() {
    Typing typing(u"ab");
    const auto target = typing.target();
    const int redraws = typing.world.window.redraws;
    typing.preedit(u"ni");
    check(typing.world.session.composing() && typing.edit().preedit == u"ni" && typing.edit().text == u"ab",
          "Preedit stays apart from the field's text");
    check(typing.world.window.redraws > redraws, "The preedit is drawn");
    check(typing.target() == target && !typing.world.window.ime->externalChange,
          "Composing keeps the target and is the input method's own change");

    typing.world.session.editIme({.target = target, .commit = u"X", .replacePreedit = true});
    typing.sync(false);
    check(!typing.world.session.composing() && typing.edit().text == u"abX", "The commit lands in the field");
    check(typing.target() == target, "Its own commit keeps the target");
}

void imeEditForAnEarlierTargetIsDropped() {
    Typing typing(u"one");
    const auto stale = typing.target();
    const auto other = typing.world.addField({.id = "other", .label = u"Other"});
    typing.world.session.arrange();
    check(bool(other.focus()), "Focus the other field");
    typing.sync();
    typing.world.session.editIme({.target = stale, .commit = u"late"});
    check(typing.world.claim.state().editSnapshot("other").value().text.empty() && typing.edit().text == u"one",
          "Neither field takes the old target's text");
}
void imeEditCannotReachAReusedIdentifier() {
    Typing typing(u"one");
    const auto stale = typing.target();
    check(bool(typing.field.remove()), "Remove the original IME target");
    typing.world.more.clear();
    const auto replacement = typing.world.addField({.id = "name", .label = u"Replacement", .value = u"two"});
    check(bool(replacement.focus()), "Focus the replacement before the host synchronizes the IME");
    typing.world.session.editIme({.target = stale, .commit = u"late"});
    check(typing.edit().text == u"two", "The previous IME target cannot edit a same-ID replacement");
    typing.world.session.arrange();
    check(bool(typing.world.session.frame().result), "Arrange the replacement field");
    typing.sync();
    check(typing.target() != 0 && typing.target() != stale, "The replacement gets its own native target");
    typing.world.session.editIme({.target = typing.target(), .commit = u"new"});
    check(typing.edit().text == u"newtwo", "The new native target can edit the replacement");
}

void imeDeletesAroundTheSelectionInUtf8Bytes() {
    Typing typing(u"aé");
    typing.world.session.editIme({.target = typing.target(), .commit = u"e", .deleteBefore = 1});
    check(typing.edit().text == u"aé", "A delete that splits a character is rejected");
    typing.world.session.editIme({.target = typing.target(), .commit = u"e", .deleteBefore = 2});
    check(typing.edit().text == u"ae", "Two bytes are the one character before the caret");
}

void finishingCommitsTheComposition() {
    Typing typing(u"ab");
    const auto target = typing.target();
    typing.preedit(u"ni");
    typing.world.session.finishComposition();
    check(!typing.world.session.composing() && typing.edit().text == u"abni", "The preedit is committed as it stands");
    check(!typing.world.window.ime, "The input method is taken off before it can commit the same text");
    typing.sync();
    check(typing.target() != 0 && typing.target() != target, "The field becomes a new target");

    const int updates = typing.world.window.imeUpdates;
    typing.world.session.finishComposition();
    check(typing.world.window.imeUpdates == updates && typing.edit().text == u"abni",
          "Without a composition there is nothing to finish");
}

void cancelingDiscardsTheComposition() {
    Typing typing(u"ab");
    check(!typing.world.session.composing() && !typing.world.session.cancelComposition(),
          "There is no composition to cancel yet");
    typing.preedit(u"ni");
    check(typing.world.session.cancelComposition(), "The composition is canceled");
    check(!typing.world.session.composing() && typing.edit().text == u"ab", "The preedit is discarded");
    check(!typing.world.window.ime, "The input method is taken off the target");
}

void pressFinishesTheComposition() {
    for (const auto action : {detail::PointerAction::press, detail::PointerAction::rightPress}) {
        Typing typing(u"ab");
        typing.preedit(u"ni");
        send(typing.world, action, 590, 390);
        check(!typing.world.session.composing() && typing.edit().text == u"abni",
              "A press commits the preedit, also away from every component");
        check(!typing.world.window.ime, "The input method is taken off the target");
    }
    Typing typing(u"ab");
    typing.preedit(u"ni");
    send(typing.world, detail::PointerAction::move, 590, 390);
    check(typing.world.session.composing(), "A move leaves the composition");
}

void losingTheTargetCancelsTheComposition() {
    Typing typing(u"ab");
    typing.preedit(u"ni");
    check(bool(typing.field.readOnly(true)), "Make the field read-only");
    typing.sync();
    check(!typing.world.window.ime && typing.edit().text == u"ab", "A read-only field has no target");
    check(!typing.world.session.composing(), "Its composition is canceled");
}

// Core-seam twin of IMT01 in tests/host_verify.cpp.
void menuOrMissingPlacementLeavesNoTarget() {
    Typing typing(u"ab");
    check(bool(typing.world.claim.state().keyDown({Key::menu})) && typing.world.claim.state().menuOpen(),
          "Open the field's menu");
    typing.sync();
    check(!typing.world.window.ime, "A field under an open menu is not a target");
    check(bool(typing.world.claim.state().keyDown({Key::escape})), "Close the menu");
    typing.sync();
    check(typing.world.window.ime.has_value(), "Closing the menu brings the target back");

    typing.preedit(u"ni");
    typing.world.more.pop_back(); // the page no longer lays the field out
    typing.world.session.invalidateLayout();
    typing.sync();
    check(!typing.world.window.ime, "A field outside the frame is not a target");
    check(!typing.world.session.composing() && typing.edit().text == u"ab", "Its composition is canceled");
}

void inactiveWindowHasNoTarget() {
    Typing typing(u"ab");
    const auto target = typing.target();
    typing.preedit(u"ni");
    typing.world.session.syncIme(false);
    check(!typing.world.window.ime, "A window that takes no text input has no target");
    check(typing.world.session.composing(), "The composition is the host's to finish or keep");
    typing.sync();
    check(typing.target() != 0 && typing.target() != target, "The input method starts over on return");
}

void compositionDroppedByTheUiStartsANewTarget() {
    Typing typing(u"ab");
    const auto target = typing.target();
    typing.preedit(u"ni");
    check(bool(typing.world.claim.state().compositionCancel()), "The UI drops the composition");
    typing.world.session.editIme({.target = target, .commit = u"late"});
    check(typing.edit().text == u"ab", "Text for the dropped composition is ignored");
    typing.sync();
    check(typing.target() != target, "The input method starts over");
}

void rendererFailureCancelsTheComposition() {
    Typing typing(u"ab");
    typing.preedit(u"ni");
    failRenderer(typing.world.claim, typing.world.session);
    check(!typing.world.session.composing() && typing.edit().text == u"ab", "The preedit is discarded");
    check(!typing.world.window.ime, "The input method is taken off the target");
}

void rendererFailureLeavesAnIdleInputMethodAlone() {
    Typing typing(u"ab");
    const auto target = typing.target();
    const int updates = typing.world.window.imeUpdates;
    failRenderer(typing.world.claim, typing.world.session);
    check(typing.world.window.imeUpdates == updates && typing.target() == target,
          "Without a composition the input method is not touched");
}

void rendererFailureAbandonsTheDrag() {
    World world;
    const auto value = std::make_shared<int>(50);
    const auto slider = world.addSlider("level", value);
    world.session.arrange();
    const auto track = world.session.frame().find(slider)->sliderTrack;
    const int y = track.y + track.h / 2;
    send(world, detail::PointerAction::press, track.x + track.w / 2, y);
    const int pressed = *value;
    failRenderer(world.claim, world.session);
    check(!world.window.captured, "The pointer is freed");
    world.claim.state().rendererFailed(false); // rebuilt
    send(world, detail::PointerAction::move, track.x - 40, y);
    check(*value == pressed, "The drag does not survive the failure");
}

void rendererFailureLandsAnimations() {
    Timed timed;
    timed.step();
    check(timed.session.prepareFrame().scheduleFrame, "The transition runs");
    failRenderer(timed.claim, timed.session);
    check(!test::requireValue(timed.ui.animating()), "The transition lands at once");
    check(!timed.session.animationDue() && !timed.wait(), "Nothing is left to schedule");
}

void rendererFailureStopsTimersAndDropsTheFrame() {
    World world;
    const auto field = world.addField({.id = "lines", .label = u"Lines", .value = u"a\nb\nc\nd\ne\nf\ng\nh",
                                       .multiline = true, .visibleLines = 3});
    world.session.arrange();
    const auto view = world.session.frame().find(field)->view;
    send(world, detail::PointerAction::press, view.text.x, view.text.y + view.rowHeight / 2, 1000);
    send(world, detail::PointerAction::move, view.text.x, view.text.y + view.text.h + 4, 1000);
    check(world.session.dragDeadline().has_value(), "The held drag repeats");
    failRenderer(world.claim, world.session);
    check(!world.session.dragDeadline(), "The repeat is canceled");
    check(world.window.timerStops == 1, "The window stops its own timers");
    check(world.window.discardedFrames == 1, "The window drops the failed frame");
}

// What a removed field may leave behind in a frame arranged while it was still there.
enum class Shown { field, scrollbar, menu, tooltip };
// Whose read removes the field: the field's name label, which arranging and painting read, or a component that is on no
// page, which only the semantic captures of a subscriber read.
enum class Remover { nameSource, captureReader };

// A source removes the field at each read in turn of one host frame (arrange, then paint). Returns the number of reads.
int removeAtEachReadOfAHostFrame(Shown shown, Remover remover) {
    for (int point = 0;; ++point) {
        World world;
        auto& state = world.claim.state();
        state.onInvalidate([&] { world.session.invalidate(); });
        std::uint64_t now = 100;
        state.tooltipClock([&] { return now; });
        state.windowActive(true);
        ComponentConfig config{.id = "field", .label = u"Field", .value = u"one"};
        if (shown == Shown::scrollbar) { config.multiline = true; config.visibleLines = 2; config.value = u"a\nb\nc\nd"; }
        const auto field = test::requireValue(world.ui.addTextField(std::move(config)));
        bool armed = false, acted = false;
        int skip = point;
        const auto act = [&] {
            if (!armed || skip-- > 0) return;
            armed = false;
            acted = true;
            check(bool(field.remove()), "The source removes the field");
        };
        if (remover == Remover::nameSource) {
            const auto name = test::requireValue(
                world.ui.addLabel({.id = "name", .target = "field", .labelKind = LabelKind::name}));
            check(bool(name.connectSource(Source<std::u16string>{[&] { act(); return std::u16string(u"Name"); },
                                                                 test::ignoreNotifications})), "Connect the name source");
        } else {
            const auto reader = test::requireValue(world.ui.addList({.id = "reader", .label = u"Reader"}, {{{"a"}, u"A"}}));
            check(bool(reader.connectSource({[&] { act(); return std::optional<OptionValue>{{"a"}}; },
                                             test::ignoreNotifications})), "Connect the reader's source");
        }
        world.more.push_back([&] { return state.find("field") ? layout::component(field) : layout::column({}); });
        world.more.push_back([button = test::requireValue(world.ui.addButton({.id = "keep", .label = u"Keep"}))] {
            return layout::component(button);
        });
        if (shown == Shown::menu) {
            check(bool(world.ui.addContextMenu(field, {{.id = "app.item", .label = u"Item"}})) &&
                  bool(world.ui.openContextMenu(field, MenuPosition{5, 5})), "Open the field's menu");
        }
        if (shown == Shown::tooltip) {
            check(bool(world.ui.addTooltip("tip", field, u"Help", 1)), "Add a tooltip");
            check(bool(world.ui.simulateHover(field)), "Hover the field");
            now += 100;
            state.tooltipTime(now);
        }
        detail::Text text;
        detail::ShapedMeasure shaped(text);
        const auto paint = [&] {
            detail::RecordingCanvas canvas(600, 400, {0, 0, 0});
            detail::paintDesktop(canvas, world.session.frame(), 1.f, true, world.ui, webAppearance(), text, shaped);
            return canvas;
        };
        const auto drawsKeep = [](const detail::RecordingCanvas& canvas) {
            return std::any_of(canvas.list.commands.begin(), canvas.list.commands.end(), [](const auto& command) {
                return command.type == detail::DrawCommand::Type::beginGroup && command.owner == "keep";
            });
        };
        const auto drawsOthersOnly = [](const detail::RecordingCanvas& canvas) {
            return std::all_of(canvas.list.commands.begin(), canvas.list.commands.end(), [](const auto& command) {
                return command.type != detail::DrawCommand::Type::beginGroup || command.owner == "keep";
            });
        };
        world.session.arrange();
        const auto& frame = world.session.frame();
        const auto scrollbar = shown == Shown::scrollbar && !frame.regions.empty() ? frame.regions.front().thumb : Rect{};
        check(shown != Shown::scrollbar || scrollbar.h > 0, "The field has a scrollbar");
        check(shown != Shown::menu || frame.menuPanel(), "The menu is in the frame");
        check(shown != Shown::tooltip || std::any_of(frame.overlays.begin(), frame.overlays.end(),
                  [](const Placement& p) { return p.tooltip; }), "The tooltip is in the frame");
        Subscription subscription;
        if (remover == Remover::captureReader)
            subscription = test::requireValue(world.ui.semantics().subscribe([](const SemanticEvent&) {}));
        armed = true;
        world.session.arrange();
        const bool goneBeforePaint = acted;
        const auto first = paint();
        armed = false;
        if (!acted) return point;
        check(!world.ui.stopReason(), "The host keeps going");
        check(!goneBeforePaint || drawsOthersOnly(first), "Nothing of a removed field is drawn");
        check(!goneBeforePaint || std::none_of(first.list.commands.begin(), first.list.commands.end(),
                  [&](const auto& command) { return scrollbar.h && command.rect == scrollbar; }), "Nor its scrollbar");
        check(drawsKeep(first), "The other component is still drawn");
        check(!state.find("field"), "The field is removed");
        check(world.session.layoutNeeded(), "The removal asks for another frame");
        world.session.arrange();
        const auto next = paint();
        check(!world.ui.stopReason() && drawsOthersOnly(next) && drawsKeep(next), "The next frame goes on without it");
    }
}

void staleFrameDoesNotReadAReplacement() {
    World world;
    const auto original = test::requireValue(world.ui.addLabel({.id = "reused", .value = u"Original"}));
    world.more.push_back([original] { return layout::component(original); });
    world.session.arrange();
    const Frame retained = world.session.frame();
    check(retained.find(original), "The retained frame contains the original label");
    check(bool(original.remove()), "Retire the original label");
    const auto replacement = test::requireValue(world.ui.addLabel({.id = "reused", .value = u"Replacement"}));
    int reads = 0;
    check(bool(replacement.connectSource({[&] { ++reads; return std::u16string(u"Replacement"); },
                                         test::ignoreNotifications})), "Connect the replacement source");
    reads = 0;
    detail::Text text;
    detail::ShapedMeasure shaped(text);
    detail::RecordingCanvas canvas(600, 400, {0, 0, 0});
    detail::paintDesktop(canvas, retained, 1.f, true, world.ui, webAppearance(), text, shaped);
    check(reads == 0, "A stale placement never reads the replacement source");
    check(std::none_of(canvas.list.commands.begin(), canvas.list.commands.end(), [](const auto& command) {
        return command.type == detail::DrawCommand::Type::beginGroup && command.owner == "reused";
    }), "A stale placement contributes no paint group");
}

void staleFrameDoesNotHitAReplacement() {
    World world;
    const auto original = test::requireValue(world.ui.addButton({.id = "reused", .label = u"Original"}));
    world.buttons.push_back(original);
    world.session.arrange();
    const Frame retained = world.session.frame();
    const auto* item = retained.find(original);
    check(item, "The original button was arranged");
    const int x = item->bounds.x + 1, y = item->bounds.y + 1;
    check(test::hitAt(retained, x, y) == item, "The original geometry can be hit while live");
    check(bool(original.remove()), "Retire the original button");
    const auto replacement = test::requireValue(world.ui.addButton({.id = "reused", .label = u"Replacement"}));
    check(retained.hit(x, y).status == Status::notFound, "Old geometry cannot be hit after identifier reuse");
    world.buttons = {replacement};
    world.session.arrange();
    const auto& fresh = world.session.frame();
    check(fresh.find(replacement) && test::hitAt(fresh, x, y) == fresh.find(replacement),
          "A fresh arrangement can hit the replacement");
}

void appearanceRetirementSkipsPaintAndKeepsOrder() {
    World world;
    for (const auto* id : {"earlier", "current", "after", "last"}) {
        const auto label = test::requireValue(world.ui.addLabel({.id = id, .value = u"Label"}));
        world.more.push_back([label] { return layout::component(label); });
    }
    world.session.arrange();
    const Frame retained = world.session.frame();
    struct ReentrantLook : test::Look {
        ReentrantLook() : Look("Reentrant paint") {}
        mutable int palettes = 0;
        std::function<void()> change;
        Palette onPalette() const override {
            if (++palettes == 3) change();
            return Look::onPalette();
        }
    } look;
    look.change = [&] {
        check(bool(std::get<LabelHandle>(retained.items[0].component).remove()), "Retire the earlier label");
        check(bool(std::get<LabelHandle>(retained.items[1].component).remove()), "Retire the current label");
        for (int i = 0; i < 64; ++i)
            test::requireValue(world.ui.addLabel({.id = "new" + std::to_string(i), .label = u"New"}));
    };
    detail::Text text;
    detail::ShapedMeasure shaped(text);
    detail::RecordingCanvas canvas(600, 400, {0, 0, 0});
    detail::paintDesktop(canvas, retained, 1.f, true, world.ui, look, text, shaped);
    check(look.palettes == 5 && !world.ui.stopReason(), "Painting continues through the surviving placements");
    std::vector<Id> painted;
    for (const auto& command : canvas.list.commands)
        if (command.type == detail::DrawCommand::Type::beginGroup) painted.push_back(command.owner);
    check(painted == std::vector<Id>{"earlier", "after", "last"}, "The current label contributes no paint and the order is retained");
}

void appearanceMutationKeepsSurvivingArrangement() {
    auto ui = test::createUi();
    const auto earlier = test::requireValue(ui->addButton({.id = "earlier", .label = u"Earlier"}));
    const auto current = test::requireValue(ui->addButton({.id = "current", .label = u"Current"}));
    const auto after = test::requireValue(ui->addButton({.id = "after", .label = u"After"}));
    const auto last = test::requireValue(ui->addButton({.id = "last", .label = u"Last"}));
    const auto root = layout::column({layout::component(earlier), layout::component(current),
                                      layout::component(after), layout::component(last)}, 0, 0);
    struct ReentrantLook : test::Look {
        ReentrantLook() : Look("Reentrant arrangement") {}
        mutable int heights = 0;
        std::function<void()> change;
        int onButtonHeight(int line, float scale) const override {
            if (++heights == 2 && change) change();
            return Look::onButtonHeight(line, scale);
        }
    } look;
    test::FakeMeasure measure;
    ScrollState scroll;
    const auto control = arrange(root, *ui, look, measure, 600, 400, 1.f, scroll);
    check(control.result && control.items.size() == 4, "The control arranges four buttons");
    look.heights = 0;
    look.change = [&] {
        check(bool(earlier.remove()) && bool(current.remove()), "Retire the earlier and current buttons");
        for (int i = 0; i < 64; ++i)
            test::requireValue(ui->addButton({.id = "new" + std::to_string(i), .label = u"New"}));
    };
    const auto frame = arrange(root, *ui, look, measure, 600, 400, 1.f, scroll);
    check(frame.result && look.heights == 4 && frame.items.size() == 4, "Pending removal allows safe completion");
    for (std::size_t i = 2; i < frame.items.size(); ++i) {
        check(frame.items[i].id == control.items[i].id && frame.items[i].bounds == control.items[i].bounds,
              "Survivors retain their order and geometry");
    }
}

void measurementStopEndsArrangement() {
    auto ui = test::createUi();
    const auto label = test::requireValue(ui->addLabel({.id = "label", .value = u"Label"}));
    const auto reader = test::requireValue(ui->addLabel({.id = "reader", .label = u"Reader"}));
    check(bool(reader.connectSource({[]() -> std::u16string { throw std::runtime_error("Read failed"); },
                                    test::ignoreNotifications})), "Connect the on-demand reader");
    test::CallingMeasure measure;
    int calls = 0;
    measure.call = [&] { if (++calls == 1) (void)reader.describe(); };
    ScrollState scroll;
    const auto frame = arrange(layout::component(label), *ui, webAppearance(), measure, 600, 400, 1.f, scroll);
    check(frame.result.status == Status::failed && ui->stopReason(), "The failed source stops the arrangement");
    check(calls == 1, "Measurement stops calling application code after the environment stops");
}

constexpr Shown everyShown[] = {Shown::field, Shown::scrollbar, Shown::menu, Shown::tooltip};

// A frame may list a component that a source read has removed since.
void sourceRemovingAComponentWhileArrangingOrPaintingKeepsTheHostGoing() {
    for (const auto shown : everyShown)
        check(removeAtEachReadOfAHostFrame(shown, Remover::nameSource) > 0, "Arranging and painting read the source");
}

// Before and after each of the two passes, a subscriber has every source read.
void sourceRemovingAComponentDuringASemanticCaptureKeepsTheHostGoing() {
    for (const auto shown : everyShown)
        check(removeAtEachReadOfAHostFrame(shown, Remover::captureReader) >= 4, "Each capture reads the source");
}

// Legacy case: arrange_updates_the_frame
TEST(HostSession, arrangeUpdatesTheFrame) {
    arrangeUpdatesTheFrame();
}

// Legacy case: rejected_layout_keeps_the_frame
TEST(HostSession, rejectedLayoutKeepsTheFrame) {
    rejectedLayoutKeepsTheFrame();
}

// Legacy case: throwing_page_stops_the_ui
TEST(HostSession, throwingPageStopsTheUi) {
    throwingPageStopsTheUi();
}

// Legacy case: layout_is_needed_after_a_change
TEST(HostSession, layoutIsNeededAfterAChange) {
    layoutIsNeededAfterAChange();
}

// Legacy case: arrange_page_leaves_the_frame
TEST(HostSession, arrangePageLeavesTheFrame) {
    arrangePageLeavesTheFrame();
}

// Legacy case: arrange_page_takes_another_scroll_state
TEST(HostSession, arrangePageTakesAnotherScrollState) {
    arrangePageTakesAnotherScrollState();
}

// Legacy case: click_runs_the_button
TEST(HostSession, clickRunsTheButton) {
    clickRunsTheButton();
}

// Legacy case: text_drag_selects
TEST(HostSession, textDragSelects) {
    textDragSelects();
}

// Legacy case: text_drag_scrolls_on_the_hosts_clock
TEST(HostSession, textDragScrollsOnTheHostsClock) {
    textDragScrollsOnTheHostsClock();
}

// Legacy case: slider_drag_follows_the_pointer
TEST(HostSession, sliderDragFollowsThePointer) {
    sliderDragFollowsThePointer();
}

// Legacy case: slider_release_targets_the_slider_that_started_the_drag
TEST(HostSession, sliderReleaseTargetsTheSliderThatStartedTheDrag) {
    sliderReleaseTargetsTheSliderThatStartedTheDrag();
}

// Legacy case: touch_neither_hovers_nor_highlights
TEST(HostSession, touchNeitherHoversNorHighlights) {
    touchNeitherHoversNorHighlights();
}

// Legacy case: move_with_the_button_up_drags_nothing
TEST(HostSession, moveWithTheButtonUpDragsNothing) {
    moveWithTheButtonUpDragsNothing();
}

// Legacy case: scrollbar_drag_scrolls_the_page
TEST(HostSession, scrollbarDragScrollsThePage) {
    scrollbarDragScrollsThePage();
}

// Legacy case: wheel_scrolls_the_page
TEST(HostSession, wheelScrollsThePage) {
    wheelScrollsThePage();
}

// Legacy case: right_click_and_click_run_a_menu_row
TEST(HostSession, rightClickAndClickRunAMenuRow) {
    rightClickAndClickRunAMenuRow();
}

// Legacy case: press_outside_the_menu_only_closes_it
TEST(HostSession, pressOutsideTheMenuOnlyClosesIt) {
    pressOutsideTheMenuOnlyClosesIt();
}

// Legacy case: cancel_pointer_abandons_the_press
TEST(HostSession, cancelPointerAbandonsThePress) {
    cancelPointerAbandonsThePress();
}

// Legacy case: leave_keeps_hover_only_during_a_drag
TEST(HostSession, leaveKeepsHoverOnlyDuringADrag) {
    leaveKeepsHoverOnlyDuringADrag();
}

// Legacy case: held_presses_capture_the_pointer
TEST(HostSession, heldPressesCaptureThePointer) {
    heldPressesCaptureThePointer();
}

// Legacy case: press_on_a_list_row_drops_the_pending_reveal
TEST(HostSession, pressOnAListRowDropsThePendingReveal) {
    pressOnAListRowDropsThePendingReveal();
}

// Legacy case: press_on_an_option_of_a_cut_off_radio_group_selects_it
TEST(HostSession, pressOnAnOptionOfACutOffRadioGroupSelectsIt) {
    pressOnAnOptionOfACutOffRadioGroupSelectsIt();
}

// Legacy case: press_on_a_cut_off_groups_label_still_reveals_it
TEST(HostSession, pressOnACutOffGroupsLabelStillRevealsIt) {
    pressOnACutOffGroupsLabelStillRevealsIt();
}

// Legacy case: tab_to_a_cut_off_radio_group_scrolls_it_into_view
TEST(HostSession, tabToACutOffRadioGroupScrollsItIntoView) {
    tabToACutOffRadioGroupScrollsItIntoView();
}

// Legacy case: right_click_on_an_option_of_a_cut_off_radio_group_drops_the_reveal
TEST(HostSession, rightClickOnAnOptionOfACutOffRadioGroupDropsTheReveal) {
    rightClickOnAnOptionOfACutOffRadioGroupDropsTheReveal();
}

// Legacy case: press_on_an_option_of_a_cut_off_navigation_list_selects_it
TEST(HostSession, pressOnAnOptionOfACutOffNavigationListSelectsIt) {
    pressOnAnOptionOfACutOffNavigationListSelectsIt();
}

// Legacy case: press_on_a_tab_below_a_title_selects_it
TEST(HostSession, pressOnATabBelowATitleSelectsIt) {
    pressOnATabBelowATitleSelectsIt();
}

// Legacy case: text_drag_start_survives_the_reveal_of_a_multiline_field
TEST(HostSession, textDragStartSurvivesTheRevealOfAMultilineField) {
    textDragStartSurvivesTheRevealOfAMultilineField();
}

// Legacy case: reveal_scrolls_the_target_into_view_once
TEST(HostSession, revealScrollsTheTargetIntoViewOnce) {
    revealScrollsTheTargetIntoViewOnce();
}

// Legacy case: reveal_asked_for_during_layout_waits_for_the_next_one
TEST(HostSession, revealAskedForDuringLayoutWaitsForTheNextOne) {
    revealAskedForDuringLayoutWaitsForTheNextOne();
}

// Legacy case: layout_keeps_its_own_copy_of_the_target
TEST(HostSession, layoutKeepsItsOwnCopyOfTheTarget) {
    layoutKeepsItsOwnCopyOfTheTarget();
}

// Legacy case: focus_moved_by_input_is_scrolled_into_view
TEST(HostSession, focusMovedByInputIsScrolledIntoView) {
    focusMovedByInputIsScrolledIntoView();
}

// Legacy case: tab_to_an_off_screen_field_scrolls_it_into_view
TEST(HostSession, tabToAnOffScreenFieldScrollsItIntoView) {
    tabToAnOffScreenFieldScrollsItIntoView();
}

// Legacy case: input_that_keeps_focus_keeps_the_scroll
TEST(HostSession, inputThatKeepsFocusKeepsTheScroll) {
    inputThatKeepsFocusKeepsTheScroll();
}

// Legacy case: row_cursor_key_scrolls_its_row_into_view
TEST(HostSession, rowCursorKeyScrollsItsRowIntoView) {
    rowCursorKeyScrollsItsRowIntoView();
}

// Legacy case: key_that_closes_the_host_ends_the_key_event
TEST(HostSession, keyThatClosesTheHostEndsTheKeyEvent) {
    keyThatClosesTheHostEndsTheKeyEvent();
}

// Legacy case: page_that_closes_the_host_ends_the_wheel_and_the_drag
TEST(HostSession, pageThatClosesTheHostEndsTheWheelAndTheDrag) {
    pageThatClosesTheHostEndsTheWheelAndTheDrag();
}

// Legacy case: press_scrolls_the_pressed_component_into_view
TEST(HostSession, pressScrollsThePressedComponentIntoView) {
    pressScrollsThePressedComponentIntoView();
}

// Legacy case: focus_moved_by_a_click_handler_is_scrolled_into_view
TEST(HostSession, focusMovedByAClickHandlerIsScrolledIntoView) {
    focusMovedByAClickHandlerIsScrolledIntoView();
}

// Legacy case: focus_moved_by_code_is_scrolled_into_view_once
TEST(HostSession, focusMovedByCodeIsScrolledIntoViewOnce) {
    focusMovedByCodeIsScrolledIntoViewOnce();
}

// Legacy case: focus_revealed_by_input_is_not_followed_again
TEST(HostSession, focusRevealedByInputIsNotFollowedAgain) {
    focusRevealedByInputIsNotFollowedAgain();
}

// Legacy case: pointer_acts_on_a_current_frame
TEST(HostSession, pointerActsOnACurrentFrame) {
    pointerActsOnACurrentFrame();
}

// Legacy case: tooltip_appears_at_the_reported_time
TEST(HostSession, tooltipAppearsAtTheReportedTime) {
    tooltipAppearsAtTheReportedTime();
}

// Legacy case: hidden_window_keeps_tooltip_times_only
TEST(HostSession, hiddenWindowKeepsTooltipTimesOnly) {
    hiddenWindowKeepsTooltipTimesOnly();
}

// Legacy case: transition_advances_frame_by_frame
TEST(HostSession, transitionAdvancesFrameByFrame) {
    transitionAdvancesFrameByFrame();
}

// Legacy case: paced_window_gets_no_frame_time
TEST(HostSession, pacedWindowGetsNoFrameTime) {
    pacedWindowGetsNoFrameTime();
}

// Legacy case: application_frame_request_is_scheduled
TEST(HostSession, applicationFrameRequestIsScheduled) {
    applicationFrameRequestIsScheduled();
}

// Legacy case: stopped_animations_schedule_nothing
TEST(HostSession, stoppedAnimationsScheduleNothing) {
    stoppedAnimationsScheduleNothing();
}

// Legacy case: ime_target_follows_focus
TEST(HostSession, imeTargetFollowsFocus) {
    imeTargetFollowsFocus();
}

// Legacy case: ime_edits_reach_the_target
TEST(HostSession, imeEditsReachTheTarget) {
    imeEditsReachTheTarget();
}

// Legacy case: ime_edit_for_an_earlier_target_is_dropped
TEST(HostSession, imeEditForAnEarlierTargetIsDropped) {
    imeEditForAnEarlierTargetIsDropped();
}

TEST(HostSession, imeEditCannotReachAReusedIdentifier) {
    imeEditCannotReachAReusedIdentifier();
}

// Legacy case: ime_deletes_around_the_selection_in_utf8_bytes
TEST(HostSession, imeDeletesAroundTheSelectionInUtf8Bytes) {
    imeDeletesAroundTheSelectionInUtf8Bytes();
}

// Legacy case: finishing_commits_the_composition
TEST(HostSession, finishingCommitsTheComposition) {
    finishingCommitsTheComposition();
}

// Legacy case: canceling_discards_the_composition
TEST(HostSession, cancelingDiscardsTheComposition) {
    cancelingDiscardsTheComposition();
}

// Legacy case: press_finishes_the_composition
TEST(HostSession, pressFinishesTheComposition) {
    pressFinishesTheComposition();
}

// Legacy case: losing_the_target_cancels_the_composition
TEST(HostSession, losingTheTargetCancelsTheComposition) {
    losingTheTargetCancelsTheComposition();
}

// Legacy case: menu_or_missing_placement_leaves_no_target
TEST(HostSession, menuOrMissingPlacementLeavesNoTarget) {
    menuOrMissingPlacementLeavesNoTarget();
}

// Legacy case: inactive_window_has_no_target
TEST(HostSession, inactiveWindowHasNoTarget) {
    inactiveWindowHasNoTarget();
}

// Legacy case: composition_dropped_by_the_ui_starts_a_new_target
TEST(HostSession, compositionDroppedByTheUiStartsANewTarget) {
    compositionDroppedByTheUiStartsANewTarget();
}

// Legacy case: covered_window_is_looked_at_again
TEST(HostSession, coveredWindowIsLookedAtAgain) {
    coveredWindowIsLookedAtAgain();
}

// Legacy case: fired_timer_counts_as_reached
TEST(HostSession, firedTimerCountsAsReached) {
    firedTimerCountsAsReached();
}

// Legacy case: transition_frames_are_told_apart_from_requests
TEST(HostSession, transitionFramesAreToldApartFromRequests) {
    transitionFramesAreToldApartFromRequests();
}

// Legacy case: renderer_failure_cancels_the_composition
TEST(HostSession, rendererFailureCancelsTheComposition) {
    rendererFailureCancelsTheComposition();
}

// Legacy case: renderer_failure_leaves_an_idle_input_method_alone
TEST(HostSession, rendererFailureLeavesAnIdleInputMethodAlone) {
    rendererFailureLeavesAnIdleInputMethodAlone();
}

// Legacy case: renderer_failure_abandons_the_drag
TEST(HostSession, rendererFailureAbandonsTheDrag) {
    rendererFailureAbandonsTheDrag();
}

// Legacy case: renderer_failure_lands_animations
TEST(HostSession, rendererFailureLandsAnimations) {
    rendererFailureLandsAnimations();
}

// Legacy case: renderer_failure_stops_timers_and_drops_the_frame
TEST(HostSession, rendererFailureStopsTimersAndDropsTheFrame) {
    rendererFailureStopsTimersAndDropsTheFrame();
}

// Legacy case: A stale frame does not read a replacement
TEST(HostSession, staleFrameDoesNotReadAReplacement) {
    staleFrameDoesNotReadAReplacement();
}

// Legacy case: A stale frame does not hit a replacement
TEST(HostSession, staleFrameDoesNotHitAReplacement) {
    staleFrameDoesNotHitAReplacement();
}

// Legacy case: Appearance retirement skips paint and keeps order
TEST(HostSession, appearanceRetirementSkipsPaintAndKeepsOrder) {
    appearanceRetirementSkipsPaintAndKeepsOrder();
}

// Legacy case: Appearance mutation keeps surviving arrangement
TEST(HostSession, appearanceMutationKeepsSurvivingArrangement) {
    appearanceMutationKeepsSurvivingArrangement();
}

// Legacy case: Measurement stop ends arrangement
TEST(HostSession, measurementStopEndsArrangement) {
    measurementStopEndsArrangement();
}

// Legacy case: #337 a source removes a component while arranging or painting
TEST(HostSession, sourceRemovingAComponentWhileArrangingOrPaintingKeepsTheHostGoing) {
    sourceRemovingAComponentWhileArrangingOrPaintingKeepsTheHostGoing();
}

// Legacy case: #337 a source removes a component during a semantic capture
TEST(HostSession, sourceRemovingAComponentDuringASemanticCaptureKeepsTheHostGoing) {
    sourceRemovingAComponentDuringASemanticCaptureKeepsTheHostGoing();
}

int main(int argc, char** argv) {
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
