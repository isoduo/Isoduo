#include "check.hpp"
#include "fake_measure.hpp"
#include "fake_window.hpp"
#include "isoduo/appearance.hpp"

using namespace isoduo;
using test::check;

namespace {
// A HostSession on a fake window. The page is a column with no padding of `buttons`, scrolled when `scrolls`.
struct World {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    detail::HostClaim claim{ui};
    test::FakeMeasure measure;
    test::FakeWindow window;
    ScrollState scroll;
    std::vector<ButtonHandle> buttons;
    bool pageThrows = false;
    bool scrolls = false;
    detail::HostSession session{window, claim, ui, webAppearance(), measure, [this] {
        if (pageThrows) throw std::runtime_error("page");
        std::vector<layout::Node> nodes;
        for (const auto& button : buttons) nodes.push_back(layout::component(button));
        auto column = layout::column(std::move(nodes), 0, 0);
        return scrolls ? layout::scroll(std::move(column)) : column;
    }, scroll};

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
    world.scrolls = true;
    for (int i = 0; i < 20; ++i) world.add("button" + std::to_string(i));
    ScrollState other;
    const auto frame = world.session.arrangePage({600, 100, 1.f}, other, "button19");
    check(frame.find(world.buttons.back()), "The page is arranged");
    check(other.offset > 0, "Revealing the last button scrolls the given state");
    check(world.scroll.offset == 0, "The session's own scroll state stays where it was");
}
}

int main() {
    const test::Case cases[] = {
        {"arrange_updates_the_frame", arrangeUpdatesTheFrame},
        {"rejected_layout_keeps_the_frame", rejectedLayoutKeepsTheFrame},
        {"throwing_page_stops_the_ui", throwingPageStopsTheUi},
        {"layout_is_needed_after_a_change", layoutIsNeededAfterAChange},
        {"arrange_page_leaves_the_frame", arrangePageLeavesTheFrame},
        {"arrange_page_takes_another_scroll_state", arrangePageTakesAnotherScrollState},
    };
    return test::run("host_session", cases);
}
