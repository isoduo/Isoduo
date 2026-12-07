#include "check.hpp"
#include "fake_measure.hpp"
#include "fake_window.hpp"
#include "isoduo/appearance.hpp"

using namespace isoduo;
using test::check;

namespace {
// A HostSession on a fake window. The page is a column with no padding of `buttons`.
struct World {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    detail::HostClaim claim{ui};
    test::FakeMeasure measure;
    test::FakeWindow window;
    ScrollState scroll;
    std::vector<ButtonHandle> buttons;
    bool pageThrows = false;
    detail::HostSession session{window, claim, ui, webAppearance(), measure, [this] {
        if (pageThrows) throw std::runtime_error("page");
        std::vector<layout::Node> nodes;
        for (const auto& button : buttons) nodes.push_back(layout::component(button));
        return layout::column(std::move(nodes), 0, 0);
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
    std::optional<milliseconds> wait(bool hidden = false) const {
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
    check(timed.session.beginAnimationFrame(), "The frame advances the transition");
    check(timed.session.layoutNeeded(), "A transition frame needs a new layout");
    const double start = timed.thumb();
    check(timed.wait() == milliseconds(16), "The session reports when the next frame is due");
    timed.advance(15);
    check(!timed.session.animationDue(), "The next frame is not due yet");
    timed.advance(1);
    check(timed.session.animationDue(), "The next frame is due at the reported time");
    check(timed.session.beginAnimationFrame(), "The second frame advances the transition");
    check(timed.thumb() > start, "The thumb moved with the fake time");
    timed.advance(200);
    timed.session.arrange();
    check(!timed.claim.state().animationRunning() && timed.session.animationDue(), "The landed position is still undrawn");
    check(timed.session.beginAnimationFrame(), "One more frame draws the landed position");
    check(!timed.session.animationDue() && !timed.wait(), "A finished transition schedules nothing");
    timed.session.arrange();
    check(!timed.session.beginAnimationFrame() && !timed.session.layoutNeeded(), "A still frame keeps its layout");
}

void pacedWindowGetsNoFrameTime() {
    Timed timed;
    timed.window.paced = true;
    timed.step();
    check(timed.session.beginAnimationFrame(), "The frame advances the transition");
    check(timed.session.animationDue(), "The window system decides when the next frame is drawn");
    check(!timed.wait(), "The session reports no frame time to a paced window");
}

void applicationFrameRequestIsScheduled() {
    Timed timed;
    check(!timed.session.animationDue() && !timed.wait(), "No frame is wanted yet");
    check(bool(timed.area.requestFrame()), "Request a frame");
    check(timed.session.animationDue() && timed.wait() == milliseconds(0), "The requested frame is due");
    check(!timed.session.beginAnimationFrame(), "A frame request alone is no transition");
    check(timed.wait() == milliseconds(16), "An unanswered request is retried after one frame interval");
}

void stoppedAnimationsScheduleNothing() {
    Timed timed;
    timed.step();
    check(timed.session.beginAnimationFrame(), "The transition runs");
    timed.session.stopAnimations();
    check(!test::requireValue(timed.ui.animating()), "The transition lands at once");
    check(!timed.session.animationDue() && !timed.wait(), "Nothing is left to schedule");
}
}

int main() {
    const test::Case cases[] = {
        {"arrange_updates_the_frame", arrangeUpdatesTheFrame},
        {"rejected_layout_keeps_the_frame", rejectedLayoutKeepsTheFrame},
        {"throwing_page_stops_the_ui", throwingPageStopsTheUi},
        {"layout_is_needed_after_a_change", layoutIsNeededAfterAChange},
        {"arrange_page_leaves_the_frame", arrangePageLeavesTheFrame},
        {"tooltip_appears_at_the_reported_time", tooltipAppearsAtTheReportedTime},
        {"hidden_window_keeps_tooltip_times_only", hiddenWindowKeepsTooltipTimesOnly},
        {"transition_advances_frame_by_frame", transitionAdvancesFrameByFrame},
        {"paced_window_gets_no_frame_time", pacedWindowGetsNoFrameTime},
        {"application_frame_request_is_scheduled", applicationFrameRequestIsScheduled},
        {"stopped_animations_schedule_nothing", stoppedAnimationsScheduleNothing},
    };
    return test::run("host_session", cases);
}
