#include <gtest/gtest.h>
#include "core_internal.hpp"
#include "test_component.hpp"
#include "test_probe.hpp"
// B01-B03 arrangement through the public layout seam with a deterministic fake text backend.
#include "check.hpp"
#include "fake_measure.hpp"
#include "geometry.hpp"
#include <limits>
using namespace isoduo;
using test::check;
using test::inside;
using test::FakeMeasure;

namespace {
layout::Node hostComponent(Ui& ui, std::string_view id, int textSize = 0) {
    return layout::component(detail::access(ui).layoutHandle(id), textSize);
}
struct AlternatePresentation final : Appearance {
    const Appearance& base = webAppearance();
    std::string_view onName() const override { return "alternate"; }
    Palette onPalette() const override { return test::requireValue(base.palette()); }
    int onRadius() const override { return test::requireValue(base.radius()); }
    TextFieldLayout onArrangeTextField(int w, const TextFieldHeights& text, float scale) const override { return test::requireValue(base.arrangeTextField(w, text, scale)); }
    int onButtonHeight(int line, float scale) const override { return test::requireValue(base.buttonHeight(line, scale)); }
    int onButtonPadding(float scale) const override { return test::requireValue(base.buttonPadding(scale)); }
    ComponentPresentation presentation = [] {
        ComponentPresentation value;
        value.disabledSuffix = u" [off]";
        value.radioLabelOffset = 42;
        return value;
    }();
    const ComponentPresentation* onComponentPresentation() const override { return &presentation; }
};
void appearanceControlsComponentWordsAndGeometry() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto radio = ui.addRadioGroup({.id = "radio", .label = u"Mode"},
                                  {{{"a"}, u"Alpha", false}}).value.value();
    FakeMeasure measure; ScrollState scroll;
    AlternatePresentation alternate;
    auto frame = arrange(layout::component(radio), ui, alternate, measure, 300, 200, 1.f, scroll);
    auto* placed = frame.find(radio);
    check(placed && placed->lines.size() == 2 && placed->lines[1].text == u"Alpha [off]" &&
          placed->lines[1].bounds.x == 42, "Appearance controls disabled wording and option geometry");
}

void measureCanGrowStorageAndRemoveAnEarlierComponent() {
    auto ui = test::createUi();
    const auto earlier = test::requireValue(ui->addButton({.id = "z-earlier", .label = u"Earlier"}));
    const auto survivor = test::requireValue(ui->addButton({.id = "a-survivor", .label = u"Survivor"}));
    test::CallingMeasure measure;
    bool firstMeasure = true;
    measure.call = [&] {
        if (!std::exchange(firstMeasure, false)) return;
        check(bool(earlier.remove()), "Measurement can retire a previous component");
        for (int i = 0; i < 64; ++i)
            test::requireValue(ui->addButton({.id = "added-" + std::to_string(i)}));
    };
    ScrollState scroll;
    const auto node = layout::component(survivor);
    const auto frame = arrange(node, *ui, webAppearance(), measure, 300, 200, 1.f, scroll);
    const auto* placed = frame.find(survivor);
    check(!firstMeasure && frame.result && placed && !placed->lines.empty() &&
          placed->lines.front().text == u"Survivor", "Arrangement keeps the original component across measurement");
    const auto children = test::requireValue(ui->semantics().children({}));
    check(children.size() == 65 && children.front() == NodeRef{"a-survivor"} &&
          children[1] == NodeRef{"added-0"} && children.back() == NodeRef{"added-63"},
          "Retirement and growth preserve the order of surviving declarations");
}

void measurementDoesNotPublishAReopenedDropdown() {
    auto ui = test::createUi();
    const auto dropdown = test::requireValue(ui->addDropdown({.id = "choice"}, {{{"a"}, u"Alpha"}}));
    check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{{"a"}}; }, [](auto) { return [] {}; }})),
          "Connect the dropdown read source");
    check(bool(dropdown.connectImmediate([](const Change<DropdownHandle>&) { return Result{}; })),
          "Connect the dropdown writer");
    const auto node = layout::component(dropdown);
    test::CallingMeasure measure;
    ScrollState scroll;
    int closedMeasurements = 0;
    measure.call = [&] { ++closedMeasurements; };
    check(bool(arrange(node, *ui, webAppearance(), measure, 320, 240, 1.f, scroll).result),
          "Measure the closed dropdown");

    check(bool(dropdown.open()), "Open dropdown before layout");
    int measurements = 0;
    bool reopened = false;
    measure.call = [&] {
        // The popup adds a line-height measurement before measuring its first option.
        if (++measurements != closedMeasurements + 2) return;
        reopened = bool(dropdown.open());
    };
    const auto interrupted = arrange(node, *ui, webAppearance(), measure, 320, 240, 1.f, scroll);
    const auto hasPanel = [](const Frame& frame) {
        return std::ranges::any_of(frame.overlays, [](const Placement& item) { return item.dropdownPanel; });
    };
    check(reopened && interrupted.result && test::requireValue(dropdown.describe()).expanded,
          "The measurement callback reopened the same dropdown");
    check(!hasPanel(interrupted), "Layout does not publish the interrupted opening");

    measure.call = [] {};
    const auto fresh = arrange(node, *ui, webAppearance(), measure, 320, 240, 1.f, scroll);
    check(fresh.result && hasPanel(fresh), "A fresh layout publishes the new opening");
}

void registeredComponentReachesLayoutHitAndInput() {
    constexpr auto testKind = static_cast<ComponentKind>(100);
    TestComponent component;
    detail::ScopedComponentType registration(testKind, component);
    for (const auto* appearance : {&webAppearance(), &materialAppearance()}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; detail::TestProbe::seedTestComponents(detail::access(ui), {{testKind, {.id = "probe", .value = u"Test component"}}});
        auto& host = detail::access(ui);
        int activations = 0;
        host.bind("probe", [&] { ++activations; return Result{}; });
        FakeMeasure measure; ScrollState scroll;
        auto frame = arrange(hostComponent(ui, "probe"), ui, *appearance, measure, 200, 100, 1.f, scroll);
        const auto* hit = test::hitAt(frame, 4, 4);
        check(hit && hit->id == "probe" && hit->lines[0].text == u"Test component", "Registered component is arranged and hit");
        check(hit->bounds.w == 80 && hit->bounds.h == 30 && !test::hitAt(frame, 60, 4), "Registered geometry and hit policy are honored");
        check(static_cast<bool>(host.pointerDown(hit->id)) && static_cast<bool>(host.pointerUp(hit->id)), "Pointer reaches registered behavior");
        check(static_cast<bool>(host.keyDown({.key = Key::enter})), "Keyboard reaches registered behavior");
        check(activations == 2, "Pointer and keyboard each activate once");
    }
}
void checkRejectedLayout(const Ui& ui, const Frame& frame, std::size_t before, std::u16string_view message) {
    check(frame.items.empty() && frame.regions.empty() && frame.overlays.empty() && frame.viewport == Rect{} &&
          frame.hit(0, 0).status == Status::invalidValue, "Invalid layout returns an empty frame");
    check(frame.result.status == Status::invalidValue && frame.result.message == message,
          "The result identifies the first layout error");
    const auto& diagnostics = ui.diagnostics();
    check(diagnostics.size() == before + 1 && diagnostics.back().starts_with("Isoduo usageError arrange:"),
          "Invalid layout produces one usage diagnostic");
    check(!ui.stopReason(), "Invalid layout leaves the UI running");
}

void frameInputDistinguishesMissUsageAndInternalFailure() {
    auto ui = test::createUi();
    auto area = test::requireValue(ui->addDrawingArea({.id = "chart"}));
    FakeMeasure measure;
    ScrollState scroll;
    auto frame = arrange(layout::scroll(layout::drawingArea(area, 200)), *ui, webAppearance(),
                         measure, 100, 80, 1.f, scroll);
    check(frame.hit(-10, -10).status == Status::notFound, "An ordinary hit miss returns notFound");
    const auto idle = frame.wheel(*ui, -10, -10, -10);
    check(idle && !*idle.get(), "An ordinary input no-op carries a successful false value");
    auto invalid = frame;
    invalid.items.front().kind = static_cast<ComponentKind>(999);
    const auto before = ui->diagnostics().size();
    const auto hit = invalid.hit(5, 5);
    check(hit.status == Status::invalidValue && !hit.get(), "A fabricated component kind reports invalidValue");
    check(ui->diagnostics().size() == before + 1 && !ui->stopReason(), "Bad placement is diagnosed without stopping the UI");
    detail::access(*ui).tooltipClock([]() -> std::uint64_t { throw std::bad_alloc{}; });
    const auto failed = frame.wheel(*ui, 5, 5, -10);
    check(failed.status == Status::failed && !failed.get(), "Framework failure is distinguishable from no movement");
    check(ui->stopReason() && ui->stopReason()->kind == StopReasonKind::internalError,
          "Failed frame input stops the owning environment");
    check(frame.hit(5, 5).status == Status::failed &&
          frame.scrollTo(*ui, scroll, 0).status == Status::failed &&
          frame.hwheel(*ui, 5, 5, 1).status == Status::failed &&
          frame.selectTo(*ui, {}, 5, 5).status == Status::failed, "Frame operations report an existing UI stop");
}

void thumbPositionRoundsAndClamps() {
    ScrollRegion region;
    region.track = {5, 5, 20, 20};
    region.thumb = {5, 5, 10, 10};
    region.maximum = 45;
    check(region.offsetForThumb(12) == 32, "A vertical thumb rounds half of a unit up");
    check(region.offsetForThumb(std::numeric_limits<int>::min()) == 0, "Vertical thumb clamps a distant position");
    region.horizontal = true;
    check(region.offsetForThumb(12) == 13, "A horizontal thumb uses the same rounding in the opposite direction");
    check(region.offsetForThumb(std::numeric_limits<int>::max()) == 0, "Horizontal thumb clamps a distant position");
}

void layoutRejectsInvalidScrollHeight() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto label = test::requireValue(ui.addLabel({.id = "label", .value = u"Label"}));
    FakeMeasure measure;
    ScrollState page, nested;
    ScrollState untouched;
    untouched.offset = 100;
    auto root = layout::column({layout::scroll(layout::column({}), untouched, 20),
                                layout::scroll(layout::verticalText(label, -1), nested, 0)});
    const auto before = ui.diagnostics().size();
    auto frame = arrange(root, ui, webAppearance(), measure, 200, 100, 1.f, page);
    checkRejectedLayout(ui, frame, before, u"Nested scroll height must be positive");
    check(untouched.offset == 100, "Validation runs before arrangement can change scroll state");
    auto repaired = arrange(layout::component(label), ui, webAppearance(), measure, 200, 100, 1.f, page);
    check(repaired.result.status == Status::ok && repaired.find(label), "A corrected tree is usable on the next arrange");
}

void layoutRejectsForeignOrExpiredHandles() {
    auto firstOwner = test::createUi(); auto& first = *firstOwner; auto secondOwner = test::createUi(); auto& second = *secondOwner;
    auto firstButton = first.addButton({.id = "same"}).value.value();
    auto secondButton = second.addButton({.id = "same"}).value.value();
    FakeMeasure measure; ScrollState scroll;
    auto frame = arrange(layout::component(firstButton), first, webAppearance(), measure, 200, 100, 1.f, scroll);
    check(frame.result.status == Status::ok && frame.find(firstButton) && !frame.find(secondButton),
          "Placement uses component identity, not its string ID");
    auto before = first.diagnostics().size();
    frame = arrange(layout::component(secondButton), first, webAppearance(), measure, 200, 100, 1.f, scroll);
    checkRejectedLayout(first, frame, before, u"Layout component must exist in this UI");
    layout::Node expired;
    { auto temporaryOwner = test::createUi(); auto& temporary = *temporaryOwner; expired = layout::component(temporary.addButton({.id = "gone"}).value.value()); }
    before = first.diagnostics().size();
    frame = arrange(expired, first, webAppearance(), measure, 200, 100, 1.f, scroll);
    checkRejectedLayout(first, frame, before, u"Layout component must exist in this UI");
}
bool overlap(Rect a, Rect b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

void layoutRejectsInvalidVerticalHeight() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto label = test::requireValue(ui.addLabel({.id = "label", .value = u"Label"}));
    FakeMeasure measure;
    ScrollState page;
    auto root = layout::verticalText(label, -1);
    const auto before = ui.diagnostics().size();
    auto frame = arrange(root, ui, webAppearance(), measure, 200, 100, 1.f, page);
    checkRejectedLayout(ui, frame, before, u"Vertical text height must not be negative");
}

void layoutRejectsRemovedComponent() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto label = test::requireValue(ui.addLabel({.id = "label", .value = u"Label"}));
    check(bool(label.remove()), "The component has been removed");
    FakeMeasure measure;
    ScrollState page;
    const auto before = ui.diagnostics().size();
    auto frame = arrange(layout::component(label), ui, webAppearance(), measure, 200, 100, 1.f, page);
    checkRejectedLayout(ui, frame, before, u"Layout component must exist in this UI");
}

void arrangeReportsInternalFailure() {
    struct FailingComponent final : detail::ComponentType {
        ComponentHandle handle(const detail::HandleIssuer& c) const override { return c.handle<ButtonHandle>(); }
        void arrange(detail::ComponentLayout&) const override { throw std::runtime_error("Arrange failed"); }
        void paint(detail::ComponentPaint&) const override {}
    } component;
    constexpr auto kind = static_cast<ComponentKind>(100);
    detail::ScopedComponentType registration(kind, component);
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    detail::TestProbe::seedTestComponents(detail::access(ui), {{kind, {.id = "failing"}}});
    FakeMeasure measure;
    ScrollState page;
    auto frame = arrange(hostComponent(ui, "failing"), ui, webAppearance(), measure, 200, 100, 1.f, page);
    check(frame.result.status == Status::failed && frame.items.empty(), "An internal error returns an empty failed frame");
    const auto& stop = ui.stopReason();
    check(stop && stop->kind == StopReasonKind::internalError && stop->message == "Arrange failed",
          "The UI stops with the original internal error");
}

void longLabelWrapsAndPushesFollowingComponentsDown() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; detail::TestProbe::seedTestComponents(detail::access(ui), {{ComponentKind::label, {.id = "intro", .value = u"這是一段很長的說明文字會自動換行\n第二段"}},
           {ComponentKind::button, {.id = "apply", .label = u"套用"}}});
    auto page = layout::column({hostComponent(ui, "intro"), hostComponent(ui, "apply")}, 12);
    FakeMeasure measure;
    ScrollState scroll;
    auto frame = arrange(page, ui, webAppearance(), measure, 200, 600, 1.f, scroll);
    auto intro = detail::findPlacement(frame, "intro");
    auto apply = detail::findPlacement(frame, "apply");
    check(intro && apply, "Both components are placed");
    check(intro->lines.size() == 3 && intro->lines[0].text == u"這是一段很長的說明文字會" && intro->lines[2].text == u"第二段",
          "16 px CJK wraps at 12 characters per 200 px line and at the explicit break");
    check(intro->bounds.h == 3 * 24, "Label height follows its wrapped line count");
    check(apply->bounds.y == intro->bounds.y + intro->bounds.h + 12, "Next component starts one gap below the label");
    check(!overlap(intro->bounds, apply->bounds), "Wrapped label never covers its neighbour");
}

void latinWordsWrapAtSpaces() {
    FakeMeasure measure;
    // 16 px ASCII is 8 px per character: 80 px holds 10 characters.
    auto lines = test::requireValue(wrap(measure, u"Ctrl+Z and Ctrl+Shift+Z", 16, 80));
    check((lines == std::vector<std::u16string>{u"Ctrl+Z ", u"and ", u"Ctrl+Shift", u"+Z"}),
          "Break after spaces; only a word longer than the line is cut");
    lines = test::requireValue(wrap(measure, u"中文Ctrl說明", 16, 72));
    check((lines == std::vector<std::u16string>{u"中文Ctrl", u"說明"}), "CJK characters remain break opportunities");
}

void disabledButtonCueFitsNarrowBounds() {
    for (const auto* look : {&webAppearance(), &materialAppearance()}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto button = ui.addButton({.id = "button", .label = u"A long component name", .enabled = false}).value.value();
        auto next = ui.addLabel({.id = "next", .value = u"Next"}).value.value();
        FakeMeasure measure; ScrollState scroll;
        auto frame = arrange(layout::column({layout::component(button), layout::component(next)}, 8), ui, *look, measure, 120, 400, 1.f, scroll);
        auto* item = frame.find(button); auto* following = frame.find(next);
        check(item && following && item->lines.size() > 1, "Narrow disabled button wraps its text");
        std::u16string text;
        for (const auto& line : item->lines) {
            text += line.text;
            check(intersect(line.bounds, item->bounds) == line.bounds, "Each disabled button line stays inside its bounds");
        }
        check(text.find(u"A long component name") != std::u16string::npos &&
              text.find(test::requireValue(look->componentPresentation()).disabledSuffix) != std::u16string::npos &&
              following->bounds.y >= item->bounds.y + item->bounds.h + 8,
              "Name and disabled cue fit without covering the following component");
    }
}

void commandKindsArePlacedLikeButtons() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; detail::TestProbe::seedTestComponents(detail::access(ui), {{ComponentKind::button, {.id = "tips", .label = u"啟用提示"}}, {ComponentKind::button, {.id = "next", .label = u"下一頁"}}});
    FakeMeasure measure;
    ScrollState scroll;
    auto frame = arrange(layout::column({hostComponent(ui, "tips"), hostComponent(ui, "next")}), ui, webAppearance(), measure, 400, 300, 1.f, scroll);
    auto tips = detail::findPlacement(frame, "tips"), next = detail::findPlacement(frame, "next");
    check(tips && next && tips->lines.size() == 1 && tips->lines[0].text == u"啟用提示" && next->lines[0].text == u"下一頁",
          "Toggle and navigation carry their titles instead of being treated as text fields");
}

std::vector<detail::Component> fieldComponents() {
    return {{ComponentKind::label, {.id = "name.label", .value = u"顯示名稱", .target = "name", .labelKind = LabelKind::name}},
            {ComponentKind::textField, {.id = "name", .value = u"測試使用者"}},
            {ComponentKind::label, {.id = "name.error", .target = "name", .labelKind = LabelKind::error}},
            {ComponentKind::button, {.id = "apply", .label = u"套用"}}};
}
const Appearance* appearances[] = {&webAppearance(), &materialAppearance()};

void fieldRolesStayWithTheirFieldInBothAppearances() {
    for (const auto* appearance : appearances) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; detail::TestProbe::seedTestComponents(detail::access(ui), fieldComponents());
        auto page = layout::column({hostComponent(ui, "name"), hostComponent(ui, "apply")}, 12);
        FakeMeasure measure;
        ScrollState scroll;
        auto before = arrange(page, ui, *appearance, measure, 240, 600, 1.f, scroll);
        detail::access(ui).setError("name", u"名稱不能空白，也不能只有空格或全形空白字元");
        auto after = arrange(page, ui, *appearance, measure, 240, 600, 1.f, scroll);
        auto field = detail::findPlacement(after, "name");
        auto apply = detail::findPlacement(after, "apply");
        check(field->labelLines.size() == 1 && field->labelLines[0].text == u"顯示名稱", "Name label is carried by its field");
        check(detail::findPlacement(before, "name")->errorLines.empty() && field->errorLines.size() >= 2, "Error appears and wraps over lines");
        for (const auto& line : field->errorLines)
            check(inside(line.bounds, field->bounds), "Every error line stays inside its field");
        check(apply->bounds.y >= field->bounds.y + field->bounds.h && apply->bounds.y > detail::findPlacement(before, "apply")->bounds.y,
              "Re-measured error pushes the next component down");
        check(!detail::findPlacement(after, "name.error") && !detail::findPlacement(after, "name.label"), "Role labels are not placed twice");
    }
}

std::vector<detail::Component> pageComponents() {
    auto components = fieldComponents();
    components.push_back({ComponentKind::label, {.id = "long", .value = std::u16string(400, u'長')}});
    components.push_back({ComponentKind::label, {.id = "result", .value = u"上次套用結果：測試使用者"}});
    components.push_back({ComponentKind::button, {.id = "reset", .label = u"重設"}});
    return components;
}
layout::Node pageLayout(Ui& ui) {
    using namespace layout;
    return scroll(column({hostComponent(ui, "long"),
                          grid({column({hostComponent(ui, "name"), hostComponent(ui, "apply")}), hostComponent(ui, "result")}, 380, 20),
                          hostComponent(ui, "reset")},
                         12, 24));
}

void narrowWindowMovesResultsBelow() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; detail::TestProbe::seedTestComponents(detail::access(ui), pageComponents());
    FakeMeasure measure;
    for (const auto* appearance : appearances)
    for (float scale : {1.f, 1.5f}) {
        ScrollState scroll;
        auto d = [&](int v) { return static_cast<int>(v * scale); };
        auto wide = arrange(pageLayout(ui), ui, *appearance, measure, d(960), d(720), scale, scroll);
        auto narrow = arrange(pageLayout(ui), ui, *appearance, measure, d(640), d(480), scale, scroll);
        auto beside = detail::findPlacement(wide, "result")->bounds, below = detail::findPlacement(narrow, "result")->bounds;
        check(beside.x > detail::findPlacement(wide, "name")->bounds.x && beside.y == detail::findPlacement(wide, "name")->bounds.y, "960 DIP: results sit beside the form");
        check(below.x == detail::findPlacement(narrow, "name")->bounds.x && below.y > detail::findPlacement(narrow, "apply")->bounds.y, "640 DIP: results move below the form");
    }
}

void scrollingRevealsFocusAndClipsHits() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; detail::TestProbe::seedTestComponents(detail::access(ui), pageComponents());
    FakeMeasure measure;
    ScrollState scroll;
    auto frame = arrange(pageLayout(ui), ui, webAppearance(), measure, 640, 480, 1.f, scroll);
    check(frame.maximum > 0 && frame.thumb.h > 0, "Overflowing content gets a scroll range and a thumb");
    auto hidden = detail::findPlacement(frame, "reset")->bounds;
    check(hidden.y >= frame.viewport.y + frame.viewport.h, "Reset starts outside the viewport");
    check(test::hitAt(frame, hidden.x + 2, hidden.y + 2) == nullptr, "Nothing outside the viewport can be hit");
    frame = arrange(pageLayout(ui), ui, webAppearance(), measure, 640, 480, 1.f, scroll, "reset");
    auto shown = detail::findPlacement(frame, "reset")->bounds;
    check(shown.y >= 0 && shown.y + shown.h == 480 && frame.offset > 0, "Revealing reset scrolls just enough to show all of it");
    auto hit = test::hitAt(frame, shown.x + 2, shown.y + 2);
    check(hit && hit->id == "reset", "Hit testing uses the scrolled positions");
    scroll.offset = 1 << 20;
    frame = arrange(pageLayout(ui), ui, webAppearance(), measure, 640, 480, 1.f, scroll);
    check(frame.offset == frame.maximum && scroll.offset == frame.maximum, "Wheel overshoot is clamped before placement");
    check(frame.offsetForThumb(frame.track.y) == 0 && frame.offsetForThumb(frame.track.y + frame.track.h) == frame.maximum,
          "The scrollbar thumb maps onto the whole range");
}

void resizeAfterDeepScrollSettlesInTheFirstFrame() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; detail::TestProbe::seedTestComponents(detail::access(ui), pageComponents());
    FakeMeasure measure;
    ScrollState scroll;
    arrange(pageLayout(ui), ui, webAppearance(), measure, 640, 480, 1.f, scroll);
    scroll.offset = 1 << 20;
    arrange(pageLayout(ui), ui, webAppearance(), measure, 640, 480, 1.f, scroll);
    auto first = arrange(pageLayout(ui), ui, webAppearance(), measure, 960, 900, 1.f, scroll);
    auto second = arrange(pageLayout(ui), ui, webAppearance(), measure, 960, 900, 1.f, scroll);
    check(first.offset == second.offset && first.offset <= first.maximum, "Scroll offset is settled before the first frame");
    check(first.items.size() == second.items.size(), "Same items in both frames");
    for (std::size_t i = 0; i < first.items.size(); ++i)
        check(first.items[i].bounds == second.items[i].bounds, "Every component sits where the next frame puts it");
    auto name = detail::findPlacement(first, "name")->bounds;
    auto hit = test::hitAt(second, name.x + 4, name.y + name.h - 4);
    check(name.y >= 0 && name.y + name.h <= 900 && hit && hit->id == "name", "Name is visible and hit where the first frame painted it");
}

void pointerHitsMapToThePaintedCaretPositions() {
    for (float scale : {1.f, 1.5f}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; detail::TestProbe::seedTestComponents(detail::access(ui), {{ComponentKind::textField, {.id = "name", .value = u"Ab中\U00020000文"}}});
        FakeMeasure measure;
        ScrollState scroll;
        auto frame = arrange(layout::column({hostComponent(ui, "name")}), ui, materialAppearance(), measure, 400, 200, scale, scroll);
        auto field = detail::findPlacement(frame, "name");
        int origin = field->bounds.x + field->textField.editor.x;
        for (auto [offset, x] : field->run.stops) {
            int painted = origin + static_cast<int>(x - field->offset);
            check(detail::placementTextOffset(frame, "name", painted) == offset, "Pointer at a painted caret returns that caret");
        }
        check(detail::placementTextOffset(frame, "name", origin + static_cast<int>(field->run.x(3) + field->textSize * 0.4f)) == 3,
              "A pointer inside the left part of the surrogate pair snaps to its start");
        check(field->textSize == static_cast<int>(16 * scale + 0.5f), "Text size follows the render scale");
    }
}

void longTextKeepsCaretVisibleAndResetClearsOffset() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto nameField = ui.addTextField({.id = "name", .value = std::u16string(60, u'A')}).value.value();
    auto& state = detail::access(ui);
    const auto nameIdentity = state.layoutIdentity(*state.find("name"));
    (void)ui.addButton({.id = "apply"}).value.value();
    nameField.connectSource({[] { return std::u16string(60, u'A'); }, [](std::function<void()>) { return [] {}; }});
    nameField.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    FakeMeasure measure;
    ScrollState scroll;
    auto page = layout::column({hostComponent(ui, "name"), hostComponent(ui, "apply")});
    detail::access(ui).focus("name");
    detail::access(ui).select("name", 60, 60);
    detail::access(ui).textInput(u"Z");
    auto frame = arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll);
    auto field = detail::findPlacement(frame, "name");
    float caret = field->run.x(61) - field->offset;
    check(field->offset > 0 && caret >= 0 && caret <= field->textField.editor.w, "Caret at the end stays inside the editor");
    detail::access(ui).focus("apply");
    arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll);
    check(detail::access(ui).textOffset("name") > 0, "Leaving the field keeps its display offset");
    state.replaceRich(nameIdentity, {u"測試使用者", {}});
    check(detail::access(ui).textOffset("name") == 0 && detail::access(ui).undo("name").status == Status::emptyHistory, "Owner reset clears offset and history");
}
}

// An unfocused field keeps the same text at its left edge when the text size changes.
void anUnfocusedFieldKeepsItsFirstTextAcrossATextSizeChange() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto nameField = ui.addTextField({.id = "name", .value = std::u16string(60, u'A')}).value.value();
    (void)ui.addButton({.id = "apply"}).value.value();
    nameField.connectSource({[] { return std::u16string(60, u'A'); }, [](std::function<void()>) { return [] {}; }});
    nameField.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    FakeMeasure measure;
    ScrollState scroll;
    auto page = layout::column({hostComponent(ui, "name"), hostComponent(ui, "apply")});
    detail::access(ui).focus("name");
    detail::access(ui).select("name", 60, 60);
    arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll);
    detail::access(ui).focus("apply");
    auto frame = arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll);
    auto field = detail::findPlacement(frame, "name");
    const auto first = std::find_if(field->run.stops.begin(), field->run.stops.end(),
                                    [&](const auto& stop) { return stop.second >= field->offset - 0.01f; })->first;
    check(first > 0, "The field is scrolled");
    auto settings = ui.presentation(); settings.textSize = 28;
    check(bool(ui.setPresentation(settings)), "Larger text");
    frame = arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll);
    field = detail::findPlacement(frame, "name");
    check(field->offset == field->run.x(first), "The same character stays at the left edge");
}

// The offsets of a 300 x 200 window over `page` before and after the text grows to 28 and shrinks back.
std::vector<int> offsetsAcrossTextSizes(Ui& ui, const layout::Node& page, int offset) {
    FakeMeasure measure;
    ScrollState scroll;
    arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll);
    scroll.offset = offset;
    std::vector<int> offsets{arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll).offset};
    const auto normal = ui.presentation().textSize;
    for (const int size : {28, normal}) {
        auto settings = ui.presentation();
        settings.textSize = size;
        check(bool(ui.setPresentation(settings)), "Change the text size");
        const auto frame = arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll);
        check(frame.maximum > 60, "The content is taller than the window");
        offsets.push_back(frame.offset);
    }
    return offsets;
}

void aPageAtItsTopStaysThereAcrossATextSizeChange() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    std::vector<layout::Node> buttons;
    for (int i = 0; i < 12; ++i)
        buttons.push_back(layout::component(test::requireValue(ui.addButton({.id = "b" + std::to_string(i), .label = u"Button"}))));
    const auto page = layout::scroll(layout::column(std::move(buttons), 12, 40));
    check(offsetsAcrossTextSizes(ui, page, 0) == std::vector<int>{0, 0, 0}, "The padding above the first button stays in view");

    // Further down, the first visible button keeps its place at the top of the window.
    FakeMeasure measure;
    ScrollState scroll;
    const auto arranged = [&] { return arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll); };
    scroll.offset = detail::findPlacement(arranged(), "b3")->bounds.y;
    check(detail::findPlacement(arranged(), "b3")->bounds.y == 0, "The fourth button is at the top");
    for (const int size : {28, 16}) {
        auto settings = ui.presentation();
        settings.textSize = size;
        check(bool(ui.setPresentation(settings)), "Change the text size");
        check(detail::findPlacement(arranged(), "b3")->bounds.y == 0, "The same button is still at the top");
    }

    // The focused component is revealed, also from the top of the page.
    scroll.offset = 0;
    check(bool(detail::access(ui).focus("b11")), "Focus the last button");
    check(arranged().offset == 0, "Focus alone does not scroll this arrangement");
    auto settings = ui.presentation();
    settings.textSize = 28;
    check(bool(ui.setPresentation(settings)), "Larger text");
    const auto last = detail::findPlacement(arranged(), "b11")->bounds;
    check(last.y >= 0 && last.y + last.h <= 200, "The focused button is in view");
}

void aListAtItsTopKeepsItsCaptionAcrossATextSizeChange() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    std::vector<OptionItem> items;
    for (int i = 0; i < 20; ++i) items.push_back({{"row" + std::to_string(i)}, u"Row"});
    const auto list = test::requireValue(ui.addList({.id = "list", .label = u"Caption"}, items));
    const auto page = layout::scroll(layout::component(list));
    check(offsetsAcrossTextSizes(ui, page, 0) == std::vector<int>{0, 0, 0}, "The caption stays in view");

    FakeMeasure measure;
    ScrollState scroll;
    const auto row = [&] {
        const auto frame = arrange(page, ui, webAppearance(), measure, 300, 200, 1.f, scroll);
        return frame.find(list)->options[5].y;
    };
    scroll.offset = row();
    check(scroll.offset > 0 && row() == 0, "The sixth row is at the top");
    for (const int size : {28, 16}) {
        auto settings = ui.presentation();
        settings.textSize = size;
        check(bool(ui.setPresentation(settings)), "Change the text size");
        check(row() == 0, "The same row is still at the top");
    }
}

void radioOptionsShareGeometryWithPointerInput() {
    for (auto* look : {&webAppearance(), &materialAppearance()}) {
        std::optional<OptionValue> model;
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto group = ui.addRadioGroup({.id = "mode", .label = u"Mode"},
            {{{"normal"}, u"Normal"}, {{"focus"}, u"Focus"}, {{"offline"}, u"Offline", false}}).value.value();
        group.connectSource({[&] { return model; }, [](std::function<void()>) { return [] {}; }});
        group.connectImmediate([&](const Change<RadioGroupHandle>& c) { model = c.value; return Result{}; });
        FakeMeasure measure; ScrollState scroll;
        auto frame = arrange(layout::component(group), ui, *look, measure, 320, 240, 1.f, scroll);
        auto item = frame.find(group);
        check(item && item->options.size() == 3, "All options have independently placed hit targets");
        auto rect = item->options[1];
        auto& host = detail::access(ui);
        host.pointerDown(item->id, frame.optionAt(*item, rect.x + 2, rect.y + 2));
        host.pointerUp(item->id, frame.optionAt(*item, rect.x + 2, rect.y + 2));
        check(model == OptionValue{"focus"}, "Clicking the second painted option selects it");
        rect = item->options[2];
        host.pointerDown(item->id, frame.optionAt(*item, rect.x + 2, rect.y + 2));
        host.pointerUp(item->id, frame.optionAt(*item, rect.x + 2, rect.y + 2));
        check(model == OptionValue{"focus"}, "Clicking a disabled option leaves the selection unchanged");
    }
}

void sliderTrackAndDragShareGeometry() {
    for (const auto* appearance : {&webAppearance(), &materialAppearance()}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto slider = ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 5}).value.value();
        slider.connectSource({[] { return 40; }, [](std::function<void()>) { return [] {}; }});
        slider.connectConfirmed([](const Change<SliderHandle>&) { return Result{}; });
        test::FakeMeasure measure; ScrollState scroll;
        auto frame = arrange(layout::component(slider), ui, *appearance, measure, 400, 200, 1.f, scroll);
        const auto* item = frame.find(slider);
        check(item && item->sliderTrack.w > 0 && test::hitAt(frame, item->sliderTrack.x, item->sliderTrack.y)->id == "volume", "The drawn track is a pointer target");
        detail::access(ui).pointerDown(item->id);
        detail::access(ui).sliderPointerDown(item->id, item->sliderTrack.x, item->sliderTrack);
        check(test::requireValue(slider.draft()) == 0, "Track start reaches minimum");
        detail::access(ui).sliderPointer(item->id, item->sliderTrack.x + item->sliderTrack.w);
        check(test::requireValue(slider.draft()) == 100, "Dragging to the track end reaches maximum");
    }
}

void dropdownPopupOverlapsAndUsesTopmostHit() {
    for (const auto* look : {&webAppearance(), &materialAppearance()}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto field = ui.addDropdown({.id = "region", .label = u"Region"},
            {{{"north"}, u"North"}, {{"south"}, u"South"}}).value.value();
        auto behind = ui.addButton({.id = "behind", .label = u"Behind"}).value.value();
        field.connectSource({[] { return std::optional<OptionValue>{OptionValue{"north"}}; }, [](std::function<void()>) { return [] {}; }});
        field.connectConfirmed([](const Change<DropdownHandle>&) { return Result{}; });
        field.open();
        FakeMeasure measure; ScrollState scroll;
        auto page = layout::column({layout::component(field), layout::component(behind)}, 0);
        auto frame = arrange(page, ui, *look, measure, 240, 160, 1.f, scroll);
        check(frame.overlays.size() == 1 && frame.overlays[0].options.size() == 2, "Popup has two shared overlay targets");
        auto row = frame.overlays[0].options[0];
        auto hit = test::hitAt(frame, row.x + 2, row.y + 2);
        check(hit && hit->popup && hit->id == "region" && frame.optionAt(*hit, row.x + 2, row.y + 2) == 0,
              "Popup is hit above the underlying component");
        check(row.x >= 0 && row.y >= 0 && row.x + row.w <= 240 && row.y + row.h <= 160, "Popup fits the window");
    }
}

void dropdownStatesAreReadableWithoutColor() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addDropdown({.id = "region", .label = u"Region"}, {}).value.value();
    field.connectSource({[] { return std::optional<OptionValue>{}; }, [](std::function<void()>) { return [] {}; }});
    field.connectConfirmed([](const Change<DropdownHandle>&) { return Result{}; });
    FakeMeasure measure; ScrollState scroll;
    field.open();
    auto frame = arrange(layout::component(field), ui, webAppearance(), measure, 200, 160, 1.f, scroll);
    check(frame.find(field) && frame.find(field)->lines.size() >= 2 && !frame.overlays.empty() && !frame.overlays[0].lines.empty() &&
          frame.find(field)->lines[1].text == u"No selection" && frame.overlays[0].lines[0].text == u"No options available", "Empty dropdown explains its state in text");
    field.enable(false);
    frame = arrange(layout::component(field), ui, webAppearance(), measure, 200, 160, 1.f, scroll);
    check(frame.find(field)->lines[0].text.find(u"(disabled)") != std::u16string::npos, "Disabled dropdown is labeled in text");
}

void stackAndPopupEdgesFollowPaintOrder() {
    for (auto* look : {&webAppearance(), &materialAppearance()}) {
        for (float scale : {1.f, 1.5f}) {
            auto uiOwner = test::createUi(); auto& ui = *uiOwner;
            auto lower = ui.addButton({.id = "lower", .label = u"Lower"}).value.value();
            auto upper = ui.addButton({.id = "upper", .label = u"Upper"}).value.value();
            FakeMeasure measure; ScrollState scroll;
            auto stacked = arrange(layout::stack({layout::component(lower), layout::component(upper)}), ui, *look, measure, 200, 180, scale, scroll);
            auto p = stacked.find(upper);
            check(p && test::hitAt(stacked, p->bounds.x + 2, p->bounds.y + 2)->id == "upper", "Later stack child wins overlapping hits");
            auto otherOwner = test::createUi(); auto& other = *otherOwner;
            auto filler = other.addLabel({.id = "filler", .value = u"One\nTwo\nThree\nFour"}).value.value();
            auto dropdown = other.addDropdown({.id = "region", .label = u"Region"},
                {{{"north"}, u"North"}, {{"central"}, u"Central"}, {{"south"}, u"South"}}).value.value();
            dropdown.connectSource({[] { return std::optional<OptionValue>{OptionValue{"north"}}; }, [](std::function<void()>) { return [] {}; }});
            dropdown.connectConfirmed([](const Change<DropdownHandle>&) { return Result{}; });
            dropdown.open();
            auto page = layout::scroll(layout::column({layout::component(filler), layout::component(dropdown)}, 0));
            auto frame = arrange(page, other, *look, measure, static_cast<int>(240 * scale), static_cast<int>(180 * scale), scale, scroll, "region");
            check(frame.overlays.size() == 1 && frame.overlays[0].bounds.y < frame.find(dropdown)->bounds.y &&
                  inside(frame.overlays[0].bounds, {0, 0, static_cast<int>(240 * scale), static_cast<int>(180 * scale)}),
                  "Popup flips above a bottom-edge anchor and stays in the window");
        }
    }
}

void crossPageErrorIsRevealedInFirstFrame() {
    for (const auto* look : {&webAppearance(), &materialAppearance()}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto current = ui.addTextField({.id = "current"}).value.value();
        auto remote = ui.addTextField({.id = "remote"}).value.value();
        auto filler = ui.addLabel({.id = "filler", .value = u"1\n2\n3\n4\n5\n6\n7\n8\n9\n10"}).value.value();
        auto submit = ui.addButton({.id = "apply"}).value.value();
        auto source = Source<std::u16string>{[] { return std::u16string(u"value"); }, [](std::function<void()>) { return [] {}; }};
        current.connectSource(source); remote.connectSource(source);
        auto tabs = ui.addTabs({.id = "tabs"}, {
            {{"one"}, u"One", true, {current, submit}}, {{"two"}, u"Two", true, {filler, remote}}}).value.value();
        ui.connectConfirmation(submit, {remote, current}, [=](const auto&) {
            return ConfirmationResult{{Status::invalidValue, u"Invalid"}, {{current, u"Current error"}, {remote, u"Remote error"}}};
        });
        auto root = layout::pinned(layout::component(tabs), layout::scroll(layout::column({layout::component(current), layout::component(submit), layout::component(filler), layout::component(remote)})));
        submit.invoke();
        FakeMeasure measure; ScrollState scroll;
        auto frame = arrange(root, ui, *look, measure, 400, 200, 1.f, scroll, detail::access(ui).focused());
        auto field = frame.find(remote);
        check(test::requireValue(tabs.active()) == OptionValue{"two"} && field && field->bounds.y >= frame.viewport.y &&
              field->bounds.y + field->bounds.h <= frame.viewport.y + frame.viewport.h && scroll.offset > 0,
              "The first invalid field's page is selected and revealed before the first frame");
        check(frame.find(tabs)->lines[0].text.find(u"!") != std::u16string::npos, "Other page error is visible on its tab");
    }
}

void inactivePageMembersDoNotPaintOrHit() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto first = ui.addButton({.id = "one", .label = u"One"}).value.value();
    auto second = ui.addButton({.id = "two", .label = u"Two"}).value.value();
    auto tabs = ui.addTabs({.id = "tabs"}, {{{"one"}, u"One", true, {first}}, {{"two"}, u"Two", true, {second}}}).value.value();
    auto root = layout::column({layout::component(tabs), layout::component(first), layout::component(second)});
    for (const auto* look : {&webAppearance(), &materialAppearance()}) {
        FakeMeasure measure; ScrollState scroll;
        second.enable(false);
        auto frame = arrange(root, ui, *look, measure, 400, 300, 1.f, scroll);
        check(frame.find(first) && !frame.find(second), "Disabled components on hidden pages are not laid out");
        second.enable(true);
        tabs.activate({"two"});
        frame = arrange(root, ui, *look, measure, 400, 300, 1.f, scroll);
        check(!frame.find(first) && frame.find(second), "Switch replaces the visible page");
        tabs.activate({"one"});
    }
}

void listRevealsTheKeyboardRowAndClipsHits() {
    for (const auto* look : appearances) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner; std::vector<OptionItem> items;
        for (int i = 1; i <= 100; ++i) items.push_back({{std::to_string(i)}, u"Row"});
        auto list = ui.addList({.id = "list"}, std::move(items)).value.value();
        std::optional<OptionValue> selected;
        list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
        list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; });
        list.focus(); detail::access(ui).keyDown({.key = Key::end});
        FakeMeasure measure; ScrollState scroll;
        auto page = layout::scroll(layout::component(list));
        auto frame = arrange(page, ui, *look, measure, 640, 480, 1.f, scroll, "list");
        auto item = frame.find(list);
        check(item && item->options.size() == 100 && inside(item->options.back(), frame.viewport), "End reveals the whole last row");
        check(!frame.optionAt(*item, item->options.front().x + 2, item->options.front().y + 2), "Clipped rows cannot be hit");
    }
}
void nestedScrollRevealsTheListTarget() {
    for (const auto* look : appearances) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto filler = ui.addLabel({.id = "filler", .value = u"1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12"}).value.value();
        std::vector<OptionItem> options;
        for (int i = 1; i <= 100; ++i) options.push_back({{std::to_string(i)}, u"Row"});
        auto list = ui.addList({.id = "list"}, std::move(options)).value.value();
        std::optional<OptionValue> selected;
        list.connectSource({[&] { return selected; }, [](std::function<void()>) { return [] {}; }});
        list.connectImmediate([&](const Change<ListHandle>& change) { selected = change.value; return Result{}; });
        list.focus(); detail::access(ui).keyDown({.key = Key::end});
        ScrollState outer, inner; FakeMeasure measure;
        auto page = layout::scroll(layout::column({layout::component(filler), layout::scroll(layout::component(list), inner, 140)}));
        auto frame = arrange(page, ui, *look, measure, 360, 200, 1.f, outer, "list");
        auto item = frame.find(list);
        check(item && item->options.size() == 100 && inside(item->options.back(), item->clip) &&
              outer.offset > 0 && inner.offset > 0 && selected == OptionValue{"100"},
              "End reveals the whole last row through inner and outer viewports on the first frame");
        check(item && !frame.optionAt(*item, item->options.front().x + 2, item->options.front().y + 2),
              "Rows outside the combined clip cannot be hit");
    }
}
void assembledLayoutHandlesLongTextAndLargerType() {
    for (const auto* look : appearances) for (int font : {16, 24}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        auto left = ui.addLabel({.id = "left", .value = u"很長的說明文字會在狹窄空間中重新換行並保留間距"}).value.value();
        auto right = ui.addLabel({.id = "right", .value = u"右側標籤"}).value.value();
        auto below = ui.addLabel({.id = "below", .value = u"下方結果"}).value.value();
        auto page = layout::column({layout::row({layout::component(left, font), layout::component(right, font)}, 12),
                                    layout::grid({layout::component(below, font)}, 160)}, 14, 8);
        FakeMeasure measure; ScrollState scroll;
        auto frame = arrange(page, ui, *look, measure, 240, 600, 1.f, scroll);
        auto a = frame.find(left)->bounds, b = frame.find(right)->bounds, c = frame.find(below)->bounds;
        check(a.x + a.w + 12 <= b.x && c.y >= std::max(a.y + a.h, b.y + b.h) + 14 && c.x >= 8 && c.x + c.w <= 232,
              "Row, column and grid retain their gaps and bounds at a narrow width and larger type");
    }
}

void multipleDialogLayout() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto background = ui.addButton({.id="background"}).value.value();
    auto one = ui.addButton({.id="one"}).value.value();
    auto two = ui.addButton({.id="two"}).value.value();
    auto first = ui.addDialog("first", {one}, one, background, [](bool) {}).value.value();
    auto second = ui.addDialog("second", {two}, two, background, [](bool) {}).value.value();
    std::vector<DialogLayout> dialogs{{first, layout::component(one)}, {second, layout::component(two)}};
    auto root = layout::modal(layout::component(background), std::move(dialogs));
    FakeMeasure measure; ScrollState scroll;
    auto frame = arrange(root, ui, *appearances[0], measure, 640, 480, 1, scroll);
    check(!frame.modal && frame.overlays.empty(), "closed dialogs leave background alone");
    check(bool(second.open(background)), "second opens");
    frame = arrange(root, ui, *appearances[0], measure, 640, 480, 1, scroll);
    check(frame.modal && frame.find(two) && !frame.find(one), "only active dialog is arranged");
}

// A dialog of `count` buttons ("row0" ...) with an "ok" button last, and an opener outside it.
struct ButtonDialog {
    std::unique_ptr<Ui> owner = test::createUi();
    Ui& ui = *owner;
    std::vector<ButtonHandle> rows;
    ButtonHandle ok, opener;
    DialogHandle dialog;
    explicit ButtonDialog(int count) {
        std::vector<ComponentHandle> members;
        for (int i = 0; i < count; ++i) {
            rows.push_back(ui.addButton({.id = "row" + std::to_string(i), .label = u"Row"}).value.value());
            members.push_back(rows.back());
        }
        ok = ui.addButton({.id = "ok", .label = u"OK"}).value.value();
        opener = ui.addButton({.id = "opener", .label = u"Open"}).value.value();
        members.push_back(ok);
        dialog = ui.addDialog("dialog", members, rows.front(), opener, [](bool) {}).value.value();
    }
    std::vector<layout::Node> nodes() const {
        std::vector<layout::Node> result;
        for (const auto& row : rows) result.push_back(layout::component(row));
        result.push_back(layout::component(ok));
        return result;
    }
    bool shown(const ButtonHandle& button) const { return test::requireValue(button.describe()).visible; }
};
std::size_t verticalScrollRegions(const Frame& frame) {
    return static_cast<std::size_t>(std::count_if(frame.regions.begin(), frame.regions.end(), [](const ScrollRegion& region) {
        return !region.horizontal && region.textField.empty();
    }));
}

void dialogThatFitsHasNoScrollRegionAndKeepsItsPlacement() {
    ButtonDialog page(2);
    auto root = layout::modal(layout::component(page.opener), layout::column(page.nodes()), page.dialog);
    check(bool(page.dialog.open(page.opener)), "Open the dialog");
    FakeMeasure measure; ScrollState scroll;
    auto frame = arrange(root, page.ui, webAppearance(), measure, 640, 480, 1, scroll);
    const auto first = frame.find(page.rows.front())->bounds, last = frame.find(page.ok)->bounds;
    const auto panel = frame.modalPanel;
    check(frame.modal && verticalScrollRegions(frame) == 0, "A dialog that fits gets no scroll region");
    check(panel.w == 480 && panel.x == 80 && panel.y == (480 - panel.h) / 2, "The panel is 480 wide and centered");
    check(first.x == panel.x + 20 && first.y == panel.y + 20, "The content starts one padding inside the panel");
    check(last.y + last.h + 20 == panel.y + panel.h, "The panel ends one padding below the last button");
    check(page.shown(page.rows.front()) && page.shown(page.ok), "Every button is visible");
}

void dialogContentTallerThanTheWindowScrollsInsideThePanel() {
    ButtonDialog page(8);
    auto root = layout::modal(layout::component(page.opener), layout::column(page.nodes()), page.dialog);
    check(bool(page.dialog.open(page.opener)), "Open the dialog");
    FakeMeasure measure; ScrollState scroll;
    auto frame = arrange(root, page.ui, webAppearance(), measure, 600, 300, 1, scroll);
    const auto panel = frame.modalPanel;
    check(panel.y == 20 && panel.h == 300 - 2 * 20, "The panel takes the window height less the margins");
    check(verticalScrollRegions(frame) == 1, "The dialog's content has one scroll region");
    check(page.shown(page.rows.front()) && !page.shown(page.ok), "At the top the first button is visible and the OK button is not");
    auto& region = frame.regions.front();
    check(region.modalContent && region.maximum > 0 && region.thumb.h > 0, "The region takes input while the dialog is open and has a scrollbar");
    check(test::requireValue(frame.wheel(page.ui, panel.x + panel.w / 2, panel.y + panel.h / 2, -100000)), "The wheel scrolls it");
    frame = arrange(root, page.ui, webAppearance(), measure, 600, 300, 1, scroll);
    check(page.shown(page.ok) && !page.shown(page.rows.front()), "At the end the OK button is visible and the first button is scrolled out");
    check(test::requireValue(frame.wheel(page.ui, panel.x + 4, panel.y + 4, 100000)), "The wheel over the panel's padding scrolls it too");
    frame = arrange(root, page.ui, webAppearance(), measure, 600, 300, 1, scroll);
    check(page.shown(page.rows.front()) && !page.shown(page.ok), "Back at the top the first button is visible again");
    check(scroll.offset == 0 && frame.maximum == 0 && frame.thumb.h == 0, "The page's own scroll state and fields stay the page's");
}

// A source may fail at any read of the arrangement, also once the dialog's content is being placed in its viewport.
void dialogContentWhoseSourceFailsEndsTheArrangement() {
    int failures = 0;
    for (int failing = 1;; ++failing) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        std::vector<OptionItem> items;
        for (int i = 0; i < 30; ++i) items.push_back({{std::to_string(i)}, u"Row"});
        const auto background = test::requireValue(ui.addButton({.id = "background"}));
        const auto list = test::requireValue(ui.addList({.id = "list"}, items));
        int remaining = 0;
        check(bool(list.connectSource({[&]() -> std::optional<OptionValue> {
            if (remaining > 0 && --remaining == 0) throw std::runtime_error("Read failed");
            return OptionValue{"0"};
        }, test::ignoreNotifications})), "Connect the list");
        const auto dialog = test::requireValue(ui.addDialog("dialog", {list}, list, background, [](bool) {}));
        check(bool(dialog.open()), "Open the dialog");
        const auto root = layout::modal(layout::component(background), layout::component(list), dialog);
        FakeMeasure measure; ScrollState scroll;
        remaining = failing;
        const auto frame = arrange(root, ui, webAppearance(), measure, 600, 300, 1, scroll);
        if (remaining > 0) {
            check(frame.result && frame.modal && verticalScrollRegions(frame) == 1, "The dialog's content scrolls inside the panel");
            break;
        }
        ++failures;
        check(frame.result.status == Status::failed && frame.items.empty() && frame.regions.empty() && ui.stopReason(),
              "A failed read ends the arrangement with an empty failed frame");
    }
    check(failures > 0, "The arrangement reads the list");
}

void dialogContentThatScrollsItselfGetsNoSecondScrollRegion() {
    ButtonDialog page(8);
    ScrollState own;
    auto root = layout::modal(layout::component(page.opener), layout::scroll(layout::column(page.nodes()), own, 200), page.dialog);
    check(bool(page.dialog.open(page.opener)), "Open the dialog");
    FakeMeasure measure; ScrollState scroll;
    auto frame = arrange(root, page.ui, webAppearance(), measure, 600, 300, 1, scroll);
    check(verticalScrollRegions(frame) == 1 && frame.regions.front().state == &own,
          "An application's own scroll node is the only scroll region");
}

void modalLongDropdown() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner; auto background=ui.addButton({.id="background"}).value.value();
    std::vector<OptionItem> choices;
    for (int i=0; i<150; ++i) choices.push_back({{std::to_string(i)}, u"item"});
    auto dropdown=ui.addDropdown({.id="modal.dropdown"},choices).value.value();
    dropdown.connectSource({[] { return std::optional<OptionValue>{{"0"}}; }, [](auto) { return [] {}; }});
    dropdown.connectImmediate([](const Change<DropdownHandle>&) { return Result{}; });
    auto dialog=ui.addDialog("dialog",{dropdown},dropdown,background,[](bool) {}).value.value();
    auto root=layout::modal(layout::component(background),layout::component(dropdown),dialog);
    dialog.open(); dropdown.open(); test::FakeMeasure measure; ScrollState scroll;
    auto frame=arrange(root,ui,webAppearance(),measure,640,480,1,scroll);
    auto popup=std::find_if(frame.overlays.begin(),frame.overlays.end(),[](const auto& p) { return p.dropdownPanel; });
    test::check(popup!=frame.overlays.end(), "dialog dropdown has panel");
    test::check(test::requireValue(frame.wheel(ui,popup->bounds.x+2,popup->bounds.y+2,-80)), "dialog panel scrolls");
    detail::access(ui).keyDown({.key=Key::escape});
    test::check(test::requireValue(dialog.isOpen()) && !test::requireValue(dropdown.describe()).expanded, "Escape closes panel before dialog");
}
void longDropdownViewport() {
    for (const auto* look : {&webAppearance(), &materialAppearance()}) for (int size : {16, 28}) {
        auto uiOwner = test::createUi(); auto& ui = *uiOwner;
        if (size == 28) { PresentationSettings settings; settings.textSize=28; settings.density=Density::compact; ui.setPresentation(settings); }
        std::vector<OptionItem> choices;
        for (int i=0; i<150; ++i) { auto value=std::to_string(i); choices.push_back({{value}, std::u16string(value.begin(),value.end())}); }
        auto dropdown=ui.addDropdown({.id="long"}, choices).value.value();
        dropdown.connectSource({[] { return std::optional<OptionValue>{{"149"}}; }, [](auto) { return [] {}; }});
        dropdown.connectImmediate([](const Change<DropdownHandle>&) { return Result{}; });
        dropdown.open(); test::FakeMeasure measure; ScrollState scroll;
        auto frame=arrange(layout::component(dropdown),ui,*look,measure,640,480,1,scroll);
        test::check(frame.overlays.size()==1 && frame.overlays[0].options.size()<=12, "long popup lays out only visible rows");
        auto& state=detail::access(ui);
        auto nodes=ui.semantics().children({"long"});
        test::check(nodes && test::requireValue(nodes).size()==150, "all options remain in semantic tree");
        for (const auto& ref : test::requireValue(nodes)) test::check(bool(ui.semantics().get(ref)), "each logical option remains queryable");
        auto last=ui.semantics().get({"long", OptionValue{"149"}});
        test::check(last && test::requireValue(last).visible, "initial selection is visible");
        test::check(bool(state.keyDown({.key=Key::home})), "Home moves candidate");
        frame=arrange(layout::component(dropdown),ui,*look,measure,640,480,1,scroll);
        auto first=ui.semantics().get({"long", OptionValue{"0"}});
        last=ui.semantics().get({"long", OptionValue{"149"}});
        test::check(first && test::requireValue(first).visible && last && !test::requireValue(last).visible, "Home reveals first, last is offscreen");
        test::check(bool(state.keyDown({.key=Key::end})), "End moves candidate");
        frame=arrange(layout::component(dropdown),ui,*look,measure,640,480,1,scroll);
        last=ui.semantics().get({"long", OptionValue{"149"}});
        test::check(last && test::requireValue(last).visible && test::requireValue(dropdown.describe()).candidate->id=="149", "End reveals last candidate");
        state.keyDown({.key=Key::home});
        frame=arrange(layout::component(dropdown),ui,*look,measure,640,480,1,scroll);
        for (int i=1; i<150; ++i) {
            state.keyDown({.key=Key::down, .repeat=true});
            frame=arrange(layout::component(dropdown),ui,*look,measure,640,480,1,scroll);
            auto candidate=ui.semantics().get({"long",OptionValue{std::to_string(i)}});
            test::check(candidate && test::requireValue(candidate).visible && test::requireValue(candidate).bounds && test::requireValue(candidate).bounds->h==frame.overlays[0].options.back().h, "repeated Down keeps candidate fully visible");
        }
        state.keyDown({.key=Key::home});
        frame=arrange(layout::component(dropdown),ui,*look,measure,640,480,1,scroll);
        auto popup=frame.overlays[0];
        for (std::size_t i=0; i<popup.options.size(); ++i) {
            const auto& row=popup.options[i];
            if (i) test::check(popup.options[i-1].y+popup.options[i-1].h<=row.y, "dropdown rows do not overlap");
            int x=row.x+2, y=row.y+row.h/2;
            if (!popup.clip.contains(x,y)) continue;
            auto logical=frame.optionAt(popup,x,y);
            auto semantic=logical ? ui.semantics().get({"long",OptionValue{std::to_string(*logical)}}) : Query<NodeSnapshot>{};
            test::check(semantic && test::requireValue(semantic).name==popup.lines[i].text, "each visible row hit matches its painted label");
        }
        test::check(test::requireValue(frame.wheel(ui,popup.bounds.x+2,popup.bounds.y+2,-100)), "wheel scrolls popup");
        frame=arrange(layout::component(dropdown),ui,*look,measure,640,480,1,scroll);
        test::check(test::requireValue(dropdown.describe()).expanded && test::requireValue(dropdown.draft()).value().id=="149", "wheel preserves popup and value");
        auto region=frame.regions.back();
        test::check(test::requireValue(frame.scrollTo(ui,*region.state,region.offsetForThumb(region.track.y+region.track.h-region.thumb.h))), "drag scrollbar to end");
        frame=arrange(layout::component(dropdown),ui,*look,measure,640,480,1,scroll);
        test::check(test::requireValue(ui.semantics().get({"long",OptionValue{"149"}})).visible && test::requireValue(dropdown.describe()).expanded, "drag reveals last without closing");
        auto row=frame.overlays[0].options[2];
        auto paintedLabel=frame.overlays[0].lines[2].text;
        int x=row.x+2,y=row.y+row.h/2;
        auto index=frame.optionAt(frame.overlays[0],x,y);
        test::check(index && *index>0, "scrolled hit uses logical option index");
        test::check(bool(state.pointerDown("long",index)) && bool(state.pointerUp("long",index)), "select scrolled option");
        auto selected=test::requireValue(dropdown.draft()).value().id;
        test::check(std::u16string(selected.begin(),selected.end())==paintedLabel, "selected option matches the painted row label");
        auto closedOption = ui.semantics().get({"long", OptionValue{selected}});
        test::check(closedOption && !test::requireValue(closedOption).visible && !test::requireValue(closedOption).bounds, "collapsed option is offscreen before the next layout");
    }
}
void insideRequiresTheWholeRectToLieWithinTheOuterOne() {
    const Rect outer{0, 0, 10, 10};
    test::check(test::inside({2, 3, 4, 5}, outer) && test::inside(outer, outer), "A rect within the outer one is inside");
    test::check(test::inside({10, 0, 0, 5}, outer) && test::inside({0, 10, 5, 0}, outer), "A zero-area rect on the edge is inside");
    test::check(!test::inside({15, 0, 0, 5}, outer) && !test::inside({0, 15, 5, 0}, outer), "A zero-area rect beyond the outer one is outside");
    test::check(!test::inside({-1, 0, 4, 4}, outer) && !test::inside({0, -1, 4, 4}, outer) && !test::inside({8, 0, 4, 4}, outer) && !test::inside({0, 8, 4, 4}, outer), "A rect crossing any edge is outside");
}
TEST(layout, test_inside_rejects_a_zero_area_rect_beyond_the_outer_one) {
    insideRequiresTheWholeRectToLieWithinTheOuterOne();
}

TEST(layout, frame_input_failure_contracts) {
    frameInputDistinguishesMissUsageAndInternalFailure();
}

TEST(layout, thumb_position_rounding) {
    thumbPositionRoundsAndClamps();
}

TEST(layout, measurement_does_not_publish_reopened_dropdown) {
    measurementDoesNotPublishAReopenedDropdown();
}

TEST(layout, modal_long_dropdown) {
    modalLongDropdown();
}

TEST(layout, long_dropdown_viewport) {
    longDropdownViewport();
}

TEST(layout, multiple_dialog_layout) {
    multipleDialogLayout();
}

TEST(layout, 307_dialog_that_fits_has_no_scroll_region_and_keeps_its_placement) {
    dialogThatFitsHasNoScrollRegionAndKeepsItsPlacement();
}

TEST(layout, 307_dialog_taller_than_the_window_scrolls_inside_the_panel) {
    dialogContentTallerThanTheWindowScrollsInsideThePanel();
    dialogContentWhoseSourceFailsEndsTheArrangement();
}

TEST(layout, 307_dialog_content_with_its_own_scroll_gets_no_second_region) {
    dialogContentThatScrollsItselfGetsNoSecondScrollRegion();
}

TEST(layout, Appearance_controls_component_words_and_geometry) {
    appearanceControlsComponentWordsAndGeometry();
}

TEST(layout, G11_reveal_cross_page_error) {
    crossPageErrorIsRevealedInFirstFrame();
}

TEST(layout, C09_only_active_page_is_drawn) {
    inactivePageMembersDoNotPaintOrHit();
}

TEST(layout, B03_nested_reveal) {
    nestedScrollRevealsTheListTarget();
}

TEST(layout, R02_list_keyboard_row_reveal_and_clipped_hit) {
    listRevealsTheKeyboardRowAndClipsHits();
}

TEST(layout, N06_assembled_layout_with_long_text_and_type_size) {
    assembledLayoutHandlesLongTextAndLargerType();
}

TEST(layout, B04_popup_topmost_hit_and_placement) {
    dropdownPopupOverlapsAndUsesTopmostHit();
}

TEST(layout, R05_dropdown_states_are_readable) {
    dropdownStatesAreReadableWithoutColor();
}

TEST(layout, B04_stack_and_popup_edge_placement) {
    stackAndPopupEdgesFollowPaintOrder();
}

TEST(layout, C07_slider_track_and_drag) {
    sliderTrackAndDragShareGeometry();
}

TEST(layout, C05_radio_pointer_geometry) {
    radioOptionsShareGeometryWithPointerInput();
}

TEST(layout, Measurement_can_grow_storage_and_retire_an_earlier_component) {
    measureCanGrowStorageAndRemoveAnEarlierComponent();
}

TEST(layout, Registered_component_reaches_layout_hit_and_input) {
    registeredComponentReachesLayoutHitAndInput();
}

TEST(layout, 206_1_4_invalid_nested_scroll_height) {
    layoutRejectsInvalidScrollHeight();
}

TEST(layout, 206_1_4_invalid_vertical_text_height) {
    layoutRejectsInvalidVerticalHeight();
}

TEST(layout, 206_1_5_removed_component_reference) {
    layoutRejectsRemovedComponent();
}

TEST(layout, Arrange_reports_an_internal_failure) {
    arrangeReportsInternalFailure();
}

TEST(layout, Layout_rejects_foreign_and_expired_handles) {
    layoutRejectsForeignOrExpiredHandles();
}

TEST(layout, AC05_long_label_wraps_and_pushes_following_components_down) {
    longLabelWrapsAndPushesFollowingComponentsDown();
}

TEST(layout, AC05_Latin_words_wrap_at_spaces) {
    latinWordsWrapAtSpaces();
}

TEST(layout, Disabled_button_cue_fits_narrow_bounds) {
    disabledButtonCueFitsNarrowBounds();
}

TEST(layout, B01_command_kinds_are_placed_like_buttons) {
    commandKindsArePlacedLikeButtons();
}

TEST(layout, AC12_field_roles_stay_with_their_field_in_both_appearances) {
    fieldRolesStayWithTheirFieldInBothAppearances();
}

TEST(layout, AC13_narrow_window_moves_results_below) {
    narrowWindowMovesResultsBelow();
}

TEST(layout, AC13_scrolling_reveals_focus_and_clips_hits) {
    scrollingRevealsFocusAndClipsHits();
}

TEST(layout, R06_resize_after_deep_scroll_settles_in_the_first_frame) {
    resizeAfterDeepScrollSettlesInTheFirstFrame();
}

TEST(layout, AC08_pointer_hits_map_to_the_painted_caret_positions) {
    pointerHitsMapToThePaintedCaretPositions();
}

TEST(layout, an_unfocused_field_keeps_its_first_text_across_a_text_size_change) {
    anUnfocusedFieldKeepsItsFirstTextAcrossATextSizeChange();
}

TEST(layout, a_page_at_its_top_stays_there_across_a_text_size_change) {
    aPageAtItsTopStaysThereAcrossATextSizeChange();
}

TEST(layout, a_list_at_its_top_keeps_its_caption_across_a_text_size_change) {
    aListAtItsTopKeepsItsCaptionAcrossATextSizeChange();
}

TEST(layout, AC04_long_text_keeps_caret_visible_and_reset_clears_offset) {
    longTextKeepsCaretVisibleAndResetClearsOffset();
}
