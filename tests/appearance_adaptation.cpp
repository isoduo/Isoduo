// Appearance adaptation of the radio group (ADR 0023, #312) and the checkbox (#313). An appearance can arrange the parts of
// a radio group (here: the indicator on the right of the option text) or of a checkbox (here: the box on the right of the
// label text) while selection, keys, focus, hover and the semantic tree stay the type's. The test appearances exist only
// in this file, registered for the length of a case. `--print` writes the paint calls of the group and the checkbox under
// both official appearances instead of running the cases, so a change to a base appearance can be diffed.
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include "core_internal.hpp"
#include "component_type.hpp"
#include "appearance_adaptation.hpp"
#include "components/module.hpp"
#include "check.hpp"
#include "fake_measure.hpp"
#include "geometry.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <sstream>
using namespace isoduo;
using detail::PaintRole;
using test::check;

namespace {
// The web appearance's sizes, words and colors under another identity: the only difference between it and the web
// appearance is the adaptation registered for it.
struct Look final : Appearance {
    const Appearance& base = webAppearance();
    ComponentPresentation presentation = test::requireValue(base.componentPresentation());
    std::string_view onName() const override { return "indicator_right"; }
    Palette onPalette() const override { return test::requireValue(base.palette()); }
    int onRadius() const override { return test::requireValue(base.radius()); }
    TextFieldLayout onArrangeTextField(int w, const TextFieldHeights& text, float scale) const override { return test::requireValue(base.arrangeTextField(w, text, scale)); }
    int onButtonHeight(int line, float scale) const override { return test::requireValue(base.buttonHeight(line, scale)); }
    int onButtonPadding(float scale) const override { return test::requireValue(base.buttonPadding(scale)); }
    const ComponentPresentation* onComponentPresentation() const override { return &presentation; }
    std::optional<ComponentPresentation> onComponentPresentation(Density density) const override {
        return test::requireValue(base.componentPresentation(density));
    }
};

// What the adaptation does at the compact density. `moves` keeps the parts and shifts the option text; `dropsText` leaves
// the last option without text, which an adaptation may not do.
enum class CompactMode { same, moves, dropsText };
constexpr int compactShift = 6;

// The indicator on the right edge of the option, the text on its left. Option areas are the rows, as in the base appearance.
class IndicatorRight : public detail::RadioGroupAdaptation {
public:
    explicit IndicatorRight(CompactMode compact = CompactMode::same) : compact_(compact) {}
    void arrange(detail::ComponentLayout& c, const ComponentSnapshot& semantics) const override {
        auto& p = c.placement;
        const auto look = c.presentation();
        const int ring = c.read().focusRingWidth(c.appearance, c.scale), size = detail::scaled(c.scale, look.indicator);
        const int line = c.measure.lineHeight(p.textSize);
        const int row = std::max({detail::scaled(c.scale, 24), line + detail::scaled(c.scale, look.gap), line + 2 * ring, size + 2 * ring});
        const int pad = std::max(detail::scaled(c.scale, look.gapSmall), ring);
        const int shift = c.density() == Density::compact && compact_ == CompactMode::moves ? compactShift : 0;
        p.lines.push_back({{0, 0, c.width, line}, semantics.name + (semantics.enabled ? u"" : look.disabledSuffix)});
        int y = line + detail::scaled(c.scale, look.gapSmall);
        for (std::size_t i = 0; i < semantics.items.size(); ++i) {
            const auto& option = semantics.items[i];
            p.options.push_back({0, y, c.width, row});
            const bool dropped = c.density() == Density::compact && compact_ == CompactMode::dropsText && i + 1 == semantics.items.size();
            if (!dropped)
                p.lines.push_back({{pad + shift, y + (row - line) / 2, std::max(0, c.width - 2 * pad - size - look.gap - shift), line},
                                   option.label + (option.enabled ? u"" : look.disabledSuffix)});
            y += row;
        }
        y = detail::conflictLines(c, y, semantics.sourceConflict);
        y = detail::errorLines(c, y, semantics);
        p.bounds = {0, 0, c.width, y};
    }
    void paintLabel(detail::ComponentPaint& c) const override {
        const auto p = c.palette();
        const auto& line = c.placement.lines[0];
        c.text(line.text, c.placement.textSize, line.bounds.x, line.bounds.y, c.semantics.enabled ? p.text : p.muted);
    }
    void paintOption(detail::ComponentPaint& c, std::size_t i) const override {
        const auto p = c.palette();
        const auto& option = c.semantics.items[i];
        const auto& row = c.placement.options[i];
        const int size = detail::scaled(c.scale, c.presentation().indicator), inset = detail::scaled(c.scale, c.presentation().focus);
        const int pad = std::max(detail::scaled(c.scale, c.presentation().gapSmall), c.read().focusRingWidth(c.appearance, c.scale));
        const int x = row.x + row.w - pad - size, y = row.y + (row.h - size) / 2;
        c.rounded({x, y, size, size}, size / 2, option.enabled && c.semantics.enabled ? p.outline : p.border);
        c.rounded({x + inset, y + inset, size - 2 * inset, size - 2 * inset}, size / 2, option.selected ? p.accent : p.surface);
        if (i + 1 < c.placement.lines.size()) {
            const auto& label = c.placement.lines[i + 1];
            c.text(label.text, c.placement.textSize, label.bounds.x, label.bounds.y, option.enabled && c.semantics.enabled ? p.text : p.muted);
        }
    }
    void paintMessages(detail::ComponentPaint& c) const override {
        const auto p = c.palette();
        detail::paintLines(c, c.placement.descriptionLines, c.placement.textSize, p.muted);
        detail::paintErrors(c, c.placement.errorLines, c.placement.textSize, p.error);
    }
private:
    CompactMode compact_;
};
// Draws nothing for an option: the focus ring and the hover overlay are the framework's.
class BareOptions final : public IndicatorRight {
public:
    void paintOption(detail::ComponentPaint&, std::size_t) const override {}
};
// What an adaptation may not hand back.
enum class FlawKind { missingOptionBounds, optionOutsideComponent };
class Flawed final : public IndicatorRight {
public:
    explicit Flawed(FlawKind flaw) : flaw_(flaw) {}
    void arrange(detail::ComponentLayout& c, const ComponentSnapshot& semantics) const override {
        IndicatorRight::arrange(c, semantics);
        if (flaw_ == FlawKind::missingOptionBounds) c.placement.options.pop_back();
        else c.placement.options.back().w += 50;
    }
private:
    FlawKind flaw_;
};

struct Op {
    enum class Kind { fill, rounded, overlay, text } kind;
    Rect rect;
    Color color;
    std::u16string text;
    PaintRole role;
};
struct Probe final : detail::ComponentPaint {
    using ComponentPaint::ComponentPaint;
    std::vector<Op> ops;
    PaintRole current = PaintRole::content;
    void role(PaintRole value) override { current = value; }
    void fill(Rect r, Color c) override { ops.push_back({Op::Kind::fill, r, c, {}, current}); }
    void rounded(Rect r, int, Color c) override { ops.push_back({Op::Kind::rounded, r, c, {}, current}); }
    void overlay(Rect r, int, Color c, unsigned char) override { ops.push_back({Op::Kind::overlay, r, c, {}, current}); }
    void clip(Rect) override {}
    void text(std::u16string_view value, int, int x, int y, Color c) override {
        ops.push_back({Op::Kind::text, {x, y, 0, 0}, c, std::u16string(value), current});
    }
};
bool has(PaintRole all, PaintRole one) { return (static_cast<unsigned>(all) & static_cast<unsigned>(one)) != 0; }

struct Page {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    test::FakeMeasure measure;
    ScrollState scroll;
    std::optional<OptionValue> model;
    std::function<void()> changed;
    RadioGroupHandle radio;
    explicit Page(bool confirmed = false) {
        radio = ui.addRadioGroup({.id = "mode", .label = u"Mode"}, {{{"a"}, u"Alpha"}, {{"b"}, u"Beta", false}, {{"c"}, u"Gamma"}}).value.value();
        radio.connectSource({[this] { return model; }, [this](std::function<void()> callback) { changed = std::move(callback); return [] {}; }});
        auto write = [this](const Change<RadioGroupHandle>& change) { model = change.value; return Result{}; };
        if (confirmed) radio.connectConfirmed(write); else radio.connectImmediate(write);
        detail::access(ui).windowActive(true);
    }
    Frame arrange(const Appearance& look, float scale = 1.f) {
        return isoduo::arrange(layout::column({layout::component(radio)}), ui, look, measure, 400, 400, scale, scroll);
    }
    detail::UiState& state() { return detail::access(ui); }
    const Placement& placed(const Frame& frame) const {
        const auto* item = detail::findPlacement(frame, "mode");
        check(item != nullptr, "The radio group is placed");
        return *item;
    }
    Probe paint(const Frame& frame, const Appearance& look, float scale = 1.f, bool focusVisible = false) {
        const auto& item = placed(frame);
        auto semantics = state().describe(item.id);
        check(semantics.has_value(), "The placement describes");
        Probe probe(state(), item, *semantics, look, scale, true);
        probe.focusVisible = focusVisible;
        detail::componentType(item.kind).paint(probe);
        return probe;
    }
    Result click(const Frame& frame, int x, int y) {
        const auto* hit = test::hitAt(frame, x, y);
        check(hit != nullptr && hit->id == "mode", "The click lands on the group");
        const auto option = frame.optionAt(*hit, x, y);
        state().pointerDown(hit->id, option);
        return state().pointerUp(hit->id, option);
    }
};
std::pair<int, int> middle(Rect r) { return {r.x + r.w / 2, r.y + r.h / 2}; }
// The outer circle of each option, in the order they are drawn: the rounded squares of exactly the indicator's size (the
// inner circle is smaller, and the focus ring is as large as an option).
std::vector<Rect> circles(const Probe& probe, int size) {
    std::vector<Rect> found;
    for (const auto& op : probe.ops)
        if (op.kind == Op::Kind::rounded && op.rect.w == size && op.rect.h == size) found.push_back(op.rect);
    return found;
}
int indicatorSize(const Appearance& look) { return test::requireValue(look.componentPresentation()).indicator; }

// ---- A checkbox under the base appearance (the subject of #313, below the radio cases).

struct CheckboxPage {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    test::FakeMeasure measure;
    ScrollState scroll;
    bool model = false;
    std::function<void()> changed;
    CheckboxHandle box;
    // `rejectAsConflict` makes the confirmed write reject while the source moves under the draft, the one way a
    // boolean draft can conflict with its source (tests/edit_form.cpp, checkboxConflictIsVisibleAndCanUseLatest).
    explicit CheckboxPage(bool confirmed = false, bool rejectAsConflict = false) {
        box = ui.addCheckbox({.id = "notice", .label = u"Notices"}).value.value();
        box.connectSource({[this] { return model; }, [this](std::function<void()> callback) { changed = std::move(callback); return [] {}; }});
        auto write = [this, rejectAsConflict](const Change<CheckboxHandle>& change) {
            if (rejectAsConflict) {
                box.toggle();
                model = false;
                if (changed) changed();
                return Result{Status::invalidValue, u"Rejected"};
            }
            model = change.value;
            return Result{};
        };
        if (confirmed) box.connectConfirmed(write); else box.connectImmediate(write);
        detail::access(ui).windowActive(true);
    }
    Frame arrange(const Appearance& look, float scale = 1.f) {
        return isoduo::arrange(layout::column({layout::component(box)}), ui, look, measure, 400, 400, scale, scroll);
    }
    detail::UiState& state() { return detail::access(ui); }
    const Placement& placed(const Frame& frame) const {
        const auto* item = detail::findPlacement(frame, "notice");
        check(item != nullptr, "The checkbox is placed");
        return *item;
    }
    Probe paint(const Frame& frame, const Appearance& look, float scale = 1.f, bool focusVisible = false) {
        const auto& item = placed(frame);
        auto semantics = state().describe(item.id);
        check(semantics.has_value(), "The placement describes");
        Probe probe(state(), item, *semantics, look, scale, true);
        probe.focusVisible = focusVisible;
        detail::componentType(item.kind).paint(probe);
        return probe;
    }
    Result click(const Frame& frame, int x, int y) {
        const auto* hit = test::hitAt(frame, x, y);
        check(hit != nullptr && hit->id == "notice", "The click lands on the checkbox");
        const auto option = frame.optionAt(*hit, x, y);
        state().pointerDown(hit->id, option);
        return state().pointerUp(hit->id, option);
    }
};
// The box's squares, in the order they are drawn: filled squares of exactly the indicator's size (the frame and the
// focus ring are rounded). The first is the outer square, the last, when checked, holds the accent.
std::vector<Rect> boxSquares(const Probe& probe, int size) {
    std::vector<Rect> found;
    for (const auto& op : probe.ops)
        if (op.kind == Op::Kind::fill && op.rect.w == size && op.rect.h == size) found.push_back(op.rect);
    return found;
}

// The command box with the label centered, as the base lays it out before it shifts the label right for its box: a
// Command carrying the checkbox's indicator, the way the checkbox type does.
class CheckboxBasis final : public detail::Command {
protected:
    int indicatorPx(const detail::ComponentRead& c, const Appearance& appearance, float scale) const override {
        return detail::scaled(scale, c.appearanceCalls(appearance).componentPresentation(c.settings().density).indicator);
    }
};

// What the adaptation does at the compact density. `moves` keeps the label and shifts it; `dropsLabel` leaves the
// checkbox without its label text, which an adaptation may not do.
enum class BoxCompactMode { same, moves, dropsLabel };
constexpr int boxCompactShift = 6;

// The box at the right edge of the checkable area, the label where the command box centers it. The area itself is
// the base's: its width grows by the same extra the base shifts its label by, so the box fits at the right edge.
class BoxRight : public detail::CheckboxAdaptation {
public:
    explicit BoxRight(BoxCompactMode compact = BoxCompactMode::same) : compact_(compact) {}
    void arrange(detail::ComponentLayout& c, const ComponentSnapshot& semantics) const override {
        CheckboxBasis basis;
        basis.arrange(c);
        c.placement.bounds.w = std::min(c.width, c.placement.bounds.w + detail::scaled(c.scale, c.presentation().checkboxExtra));
        if (c.density() == Density::compact && compact_ == BoxCompactMode::dropsLabel) c.placement.lines.clear();
        if (c.density() == Density::compact && compact_ == BoxCompactMode::moves)
            for (auto& line : c.placement.lines) line.bounds.x += boxCompactShift;
        int y = detail::conflictLines(c, c.placement.bounds.h, semantics.sourceConflict);
        c.placement.bounds.h = detail::errorLines(c, y, semantics);
    }
    void paintLabel(detail::ComponentPaint& c) const override {
        detail::paintLines(c, c.placement.lines, c.placement.textSize, c.semantics.enabled ? c.palette().text : c.palette().muted);
    }
    void paintMessages(detail::ComponentPaint& c) const override {
        const auto p = c.palette();
        detail::paintLines(c, c.placement.descriptionLines, c.placement.textSize, p.muted);
        detail::paintErrors(c, c.placement.errorLines, c.placement.textSize, p.error);
    }
    void paintBox(detail::ComponentPaint& c) const override {
        const auto p = c.palette();
        const int size = detail::scaled(c.scale, c.presentation().indicator), inset = detail::scaled(c.scale, c.presentation().inset);
        const int pad = std::max(detail::scaled(c.scale, c.presentation().gap), c.read().focusRingWidth(c.appearance, c.scale));
        const int x = c.placement.bounds.x + c.placement.bounds.w - pad - size;
        const int y = c.placement.bounds.y + (detail::commandBox(c, size).h - size) / 2;
        c.fill({x, y, size, size}, c.semantics.enabled ? p.outline : p.border);
        c.fill({x + inset, y + inset, size - 2 * inset, size - 2 * inset}, p.surface);
        if (c.semantics.checked.value_or(false)) c.fill({x + 2 * inset, y + 2 * inset, size - 4 * inset, size - 4 * inset}, p.accent);
    }
private:
    BoxCompactMode compact_;
};
// Draws nothing: the frame, the focus ring and the hover overlay are the framework's.
class BareCheckbox final : public BoxRight {
public:
    void paintLabel(detail::ComponentPaint&) const override {}
    void paintMessages(detail::ComponentPaint&) const override {}
    void paintBox(detail::ComponentPaint&) const override {}
};
// What an adaptation may not hand back.
enum class CheckboxFlawKind { missingLabel, missingError, labelOutside };
class FlawedCheckbox final : public BoxRight {
public:
    explicit FlawedCheckbox(CheckboxFlawKind flaw) : flaw_(flaw) {}
    void arrange(detail::ComponentLayout& c, const ComponentSnapshot& semantics) const override {
        BoxRight::arrange(c, semantics);
        if (flaw_ == CheckboxFlawKind::missingLabel) c.placement.lines.clear();
        else if (flaw_ == CheckboxFlawKind::missingError) c.placement.errorLines.clear();
        else c.placement.lines.front().bounds.y += c.placement.bounds.h + 10;
    }
private:
    CheckboxFlawKind flaw_;
};

// ---- The same behavior under the base appearance and under an appearance that arranges the group differently.

struct Outcome {
    std::vector<std::optional<OptionValue>> models;
    std::vector<NodeSnapshot> nodes;
    bool operator==(const Outcome&) const = default;
};
Outcome scenario(const Appearance& look) {
    Page page;
    Outcome outcome;
    auto record = [&] { outcome.models.push_back(page.model); };
    auto frame = page.arrange(look);
    record();
    const auto& group = page.placed(frame);
    check(page.click(frame, middle(group.lines[3].bounds).first, middle(group.lines[3].bounds).second).status == Status::ok, "A click on option text selects the option");
    record();
    const auto drawn = circles(page.paint(frame, look), indicatorSize(look));
    check(drawn.size() == 3, "Each option draws one indicator");
    check(page.click(frame, middle(drawn[0]).first, middle(drawn[0]).second).status == Status::ok, "A click on the indicator selects the option");
    record();
    page.click(frame, middle(group.lines[2].bounds).first, middle(group.lines[2].bounds).second);
    page.click(frame, middle(drawn[1]).first, middle(drawn[1]).second);
    record();
    check(bool(page.radio.focus()), "The group takes focus");
    page.state().keyDown({.key = Key::right});
    record();
    page.state().keyDown({.key = Key::left});
    record();
    for (const auto& ref : {NodeRef{"mode"}, NodeRef{"mode", OptionValue{"a"}}, NodeRef{"mode", OptionValue{"b"}}, NodeRef{"mode", OptionValue{"c"}}})
        outcome.nodes.push_back(test::requireValue(page.ui.semantics().get(ref)));
    return outcome;
}
void selectionKeysClicksAndSemanticsAreTheSameUnderAnotherArrangement() {
    const auto base = scenario(webAppearance());
    const std::vector<std::optional<OptionValue>> expected = {std::nullopt, OptionValue{"c"}, OptionValue{"a"}, OptionValue{"a"}, OptionValue{"c"}, OptionValue{"a"}};
    check(base.models == expected, "The base appearance selects by text, indicator, key and refuses the disabled option");
    check(base.nodes.size() == 4 && base.nodes[0].role == Role::radioGroup && base.nodes[1].role == Role::radioOption && base.nodes[1].selected && base.nodes[1].bounds,
          "The semantic tree has the group and its options with bounds");
    Look look;
    IndicatorRight right;
    detail::ScopedAppearanceAdaptation registration(look, right);
    const auto other = scenario(look);
    check(other.models == expected, "The indicator on the right selects exactly as the base appearance does");
    check(other.nodes == base.nodes, "The semantic tree is the same under both appearances");
}

// ---- Where the indicator is drawn.

struct Sides { std::vector<Rect> circles; std::vector<Rect> texts; std::vector<float> widths; };
Sides sidesOf(Page& page, const Appearance& look) {
    auto frame = page.arrange(look);
    const auto probe = page.paint(frame, look);
    Sides sides{circles(probe, indicatorSize(look)), {}, {}};
    for (const auto& op : probe.ops)
        if (op.kind == Op::Kind::text && op.text != u"Mode") {
            sides.texts.push_back(op.rect);
            sides.widths.push_back(page.measure.measureText(op.text, page.placed(frame).textSize).width);
        }
    check(frame.result.status == Status::ok && sides.circles.size() == 3 && sides.texts.size() == 3, "Three options are drawn");
    return sides;
}
void indicatorIsDrawnOnTheSideTheAppearanceChooses() {
    Look look;
    {
        Page page;
        const auto sides = sidesOf(page, look);
        for (std::size_t i = 0; i < 3; ++i)
            check(sides.circles[i].x + sides.circles[i].w <= sides.texts[i].x, "Without an adaptation the indicator is left of the text");
    }
    IndicatorRight right;
    detail::ScopedAppearanceAdaptation registration(look, right);
    Page page;
    const auto sides = sidesOf(page, look);
    for (std::size_t i = 0; i < 3; ++i) {
        check(sides.circles[i].x >= sides.texts[i].x + static_cast<int>(sides.widths[i]), "With the adaptation the indicator is right of the text");
        check(sides.circles[i].x == sides.circles[0].x, "The indicators stay in one column");
    }
}
void officialAppearancesKeepTheBaseArrangementWhileAnotherOneIsAdapted() {
    Look look;
    IndicatorRight right;
    for (int pass = 0; pass < 2; ++pass) {
        // Pass 0: the adaptation is registered for `look`. Pass 1: it is gone again.
        std::optional<detail::ScopedAppearanceAdaptation> registration;
        if (pass == 0) registration.emplace(look, right);
        for (const Appearance* official : {&webAppearance(), &materialAppearance()}) {
            Page page;
            const auto sides = sidesOf(page, *official);
            for (std::size_t i = 0; i < 3; ++i)
                check(sides.circles[i].x + sides.circles[i].w <= sides.texts[i].x, "An official appearance keeps its indicator left of the text");
        }
        Page page;
        const auto sides = sidesOf(page, look);
        const bool onRight = sides.circles[0].x >= sides.texts[0].x;
        check(onRight == (pass == 0), "The registration applies while it lives and not after");
    }
}

// ---- What the framework draws for the options, whatever the adaptation draws.

void focusRingAndHoverFollowTheOptionAreaEvenWhenNothingElseIsDrawn() {
    Look look;
    BareOptions bare;
    IndicatorRight right;
    const detail::RadioGroupAdaptation* const adaptations[] = {&right, &bare};
    for (const auto* adaptation : adaptations) {
        detail::ScopedAppearanceAdaptation registration(look, *adaptation);
        Page page;
        check(bool(page.radio.select({"a"})), "Select the first option");
        auto frame = page.arrange(look);
        const auto& group = page.placed(frame);
        const auto target = middle(group.options[2]);
        page.state().pointerOver(frame, target.first, target.second, false);
        const auto probe = page.paint(frame, look, 1.f, true);
        std::vector<Rect> rings, hovers;
        for (const auto& op : probe.ops) {
            if (has(op.role, PaintRole::focusIndicator) && op.kind == Op::Kind::rounded) rings.push_back(op.rect);
            if (has(op.role, PaintRole::hover)) hovers.push_back(op.rect);
        }
        check(circles(probe, indicatorSize(look)).size() == (adaptation == &bare ? 0u : 3u), "The adaptation drew the indicators, or none");
        check(!rings.empty() && rings.front() == group.options[0], "The focus ring frames the focused option's area");
        check(hovers.size() == 1 && test::inside(hovers[0], group.options[2]) && hovers[0].w > 0, "The hover overlay lies within the hovered option's area");
    }
}

// ---- What the framework checks.

void expectInternalError(Page& page, const Frame& frame) {
    check(frame.result.status == Status::failed, "A failed check fails the arrangement");
    check(page.ui.stopReason() && page.ui.stopReason()->kind == StopReasonKind::internalError, "The failure is an internal framework error");
}
void anOptionWithoutAreaIsAnInternalError() {
    Look look;
    Flawed flawed(FlawKind::missingOptionBounds);
    detail::ScopedAppearanceAdaptation registration(look, flawed);
    Page page;
    expectInternalError(page, page.arrange(look));
}
void anOptionOutsideTheComponentIsAnInternalError() {
    Look look;
    Flawed flawed(FlawKind::optionOutsideComponent);
    detail::ScopedAppearanceAdaptation registration(look, flawed);
    Page page;
    expectInternalError(page, page.arrange(look));
}

// ---- Live density switching.

void compactDensityMayMovePartsAndKeepsFocusAndSelection() {
    Look look;
    IndicatorRight moving(CompactMode::moves);
    detail::ScopedAppearanceAdaptation registration(look, moving);
    Page page;
    check(bool(page.radio.select({"c"})) && bool(page.radio.focus()), "Select and focus an option");
    const auto standard = page.arrange(look);
    const int before = page.placed(standard).lines[1].bounds.x;
    auto settings = page.ui.presentation();
    settings.density = Density::compact;
    check(bool(page.ui.setPresentation(settings)), "Switch to the compact density");
    const auto compact = page.arrange(look);
    check(compact.result.status == Status::ok && !page.ui.stopReason(), "The arrangement still passes the framework's checks");
    const auto& group = page.placed(compact);
    check(group.options.size() == 3 && group.lines.size() == 4, "The same parts exist at both densities");
    check(group.lines[1].bounds.x > before, "The option text moved right at the compact density");
    const auto described = test::requireValue(page.radio.describe());
    check(described.focused && test::requireValue(page.radio.draft()) == OptionValue{"c"}, "Focus and selection stay");
    check(page.model == OptionValue{"c"}, "The application's value stays");
}
void compactDensityMayNotChangeWhichPartsExist() {
    Look look;
    IndicatorRight dropping(CompactMode::dropsText);
    detail::ScopedAppearanceAdaptation registration(look, dropping);
    Page page;
    check(page.arrange(look).result.status == Status::ok, "The standard density arranges");
    auto settings = page.ui.presentation();
    settings.density = Density::compact;
    check(bool(page.ui.setPresentation(settings)), "Switch to the compact density");
    expectInternalError(page, page.arrange(look));
}

// ---- The same checkbox behavior under the base appearance and under an appearance that arranges it differently.

struct CheckboxOutcome {
    std::vector<bool> models;
    NodeSnapshot node;
    bool operator==(const CheckboxOutcome&) const = default;
};
CheckboxOutcome checkboxScenario(const Appearance& look) {
    CheckboxPage page;
    CheckboxOutcome outcome{{}, {}};
    auto record = [&] { outcome.models.push_back(page.model); };
    auto frame = page.arrange(look);
    record();
    const auto& placed = page.placed(frame);
    const auto labelMiddle = middle(placed.lines.front().bounds);
    check(page.click(frame, labelMiddle.first, labelMiddle.second).status == Status::ok, "A click on the label text checks the box");
    record();
    const auto drawn = boxSquares(page.paint(frame, look), indicatorSize(look));
    check(drawn.size() == 1, "The box draws its outer square");
    const auto boxMiddle = middle(drawn.front());
    check(page.click(frame, boxMiddle.first, boxMiddle.second).status == Status::ok, "A click on the box unchecks it");
    record();
    check(bool(page.box.focus()), "The checkbox takes focus");
    page.state().keyDown({.key = Key::space});
    page.state().keyUp(Key::space);
    record();
    check(page.ui.semantics().perform(NodeRef{"notice"}, Verb::toggle).status == Status::ok, "The semantic toggle unchecks the box");
    record();
    check(bool(page.box.enable(false)), "Disable the checkbox");
    page.click(frame, labelMiddle.first, labelMiddle.second);
    record();
    outcome.node = test::requireValue(page.ui.semantics().get(NodeRef{"notice"}));
    return outcome;
}
void togglingKeysAndSemanticsAreTheSameUnderAnotherArrangement() {
    const auto base = checkboxScenario(webAppearance());
    const std::vector<bool> expected = {false, true, false, true, false, false};
    check(base.models == expected, "The base appearance toggles by text, box, space, verb and refuses a disabled press");
    check(base.node.role == Role::checkbox && base.node.checked == false && base.node.bounds, "The semantic node is the checkbox, unchecked, with bounds");
    Look look;
    BoxRight right;
    detail::ScopedAppearanceAdaptation registration(look, right);
    const auto other = checkboxScenario(look);
    check(other.models == expected, "The box on the right toggles exactly as the base appearance does");
    check(other.node == base.node, "The semantic node is the same under both appearances");
}

// ---- Where the box is drawn.

struct BoxSides { Rect square; int textX; float textWidth; };
BoxSides boxSidesOf(CheckboxPage& page, const Appearance& look) {
    auto frame = page.arrange(look);
    const auto probe = page.paint(frame, look);
    const auto squares = boxSquares(probe, indicatorSize(look));
    check(frame.result.status == Status::ok && squares.size() == 1, "The box is drawn");
    BoxSides sides{squares.front(), 0, 0};
    for (const auto& op : probe.ops)
        if (op.kind == Op::Kind::text && op.text == u"Notices") {
            sides.textX = op.rect.x;
            sides.textWidth = page.measure.measureText(op.text, page.placed(frame).textSize).width;
        }
    check(sides.textWidth > 0, "The label is drawn");
    return sides;
}
void boxIsDrawnOnTheSideTheAppearanceChooses() {
    Look look;
    {
        CheckboxPage page;
        const auto sides = boxSidesOf(page, look);
        check(sides.square.x + sides.square.w <= sides.textX, "Without an adaptation the box is left of the text");
    }
    BoxRight right;
    detail::ScopedAppearanceAdaptation registration(look, right);
    CheckboxPage page;
    const auto sides = boxSidesOf(page, look);
    check(sides.square.x >= sides.textX + static_cast<int>(sides.textWidth), "With the adaptation the box is right of the text");
}
void officialAppearancesKeepTheBaseBoxWhileAnotherOneIsAdapted() {
    Look look;
    BoxRight right;
    for (int pass = 0; pass < 2; ++pass) {
        // Pass 0: the adaptation is registered for `look`. Pass 1: it is gone again.
        std::optional<detail::ScopedAppearanceAdaptation> registration;
        if (pass == 0) registration.emplace(look, right);
        for (const Appearance* official : {&webAppearance(), &materialAppearance()}) {
            CheckboxPage page;
            const auto sides = boxSidesOf(page, *official);
            check(sides.square.x + sides.square.w <= sides.textX, "An official appearance keeps its box left of the text");
        }
        CheckboxPage page;
        const auto sides = boxSidesOf(page, look);
        const bool onRight = sides.square.x >= sides.textX;
        check(onRight == (pass == 0), "The registration applies while it lives and not after");
    }
}

// ---- What the framework draws for the checkbox, whatever the adaptation draws.

void frameFocusRingAndHoverFollowTheCheckableAreaEvenWhenNothingElseIsDrawn() {
    Look look;
    BareCheckbox bare;
    BoxRight right;
    const detail::CheckboxAdaptation* const adaptations[] = {&right, &bare};
    for (const auto* adaptation : adaptations) {
        detail::ScopedAppearanceAdaptation registration(look, *adaptation);
        CheckboxPage page;
        check(bool(page.box.toggle()), "Check the box");
        page.changed();  // settle the source the write updated, as its notification would
        check(bool(page.box.focus()), "Focus the checkbox");
        auto frame = page.arrange(look);
        const auto& placed = page.placed(frame);
        const auto target = middle(placed.bounds);
        page.state().pointerOver(frame, target.first, target.second, false);
        const auto probe = page.paint(frame, look, 1.f, true);
        std::vector<Rect> rings, hovers;
        for (const auto& op : probe.ops) {
            if (has(op.role, PaintRole::focusIndicator) && op.kind == Op::Kind::rounded) rings.push_back(op.rect);
            if (has(op.role, PaintRole::hover)) hovers.push_back(op.rect);
        }
        check(boxSquares(probe, indicatorSize(look)).size() == (adaptation == &bare ? 0u : 1u), "The adaptation drew the box, or none");
        check(!rings.empty() && rings.front() == placed.bounds, "The focus ring frames the checkable area");
        check(hovers.size() == 1 && test::inside(hovers.front(), placed.bounds) && hovers.front().w > 0, "The hover overlay lies within the checkable area");
    }
}

// ---- What the framework checks for the checkbox.

void expectCheckboxInternalError(CheckboxPage& page, const Frame& frame) {
    check(frame.result.status == Status::failed, "A failed check fails the arrangement");
    check(page.ui.stopReason() && page.ui.stopReason()->kind == StopReasonKind::internalError, "The failure is an internal framework error");
}
void aCheckboxWithoutItsLabelIsAnInternalError() {
    Look look;
    FlawedCheckbox flawed(CheckboxFlawKind::missingLabel);
    detail::ScopedAppearanceAdaptation registration(look, flawed);
    CheckboxPage page;
    expectCheckboxInternalError(page, page.arrange(look));
}
void aCheckboxWithoutItsErrorIsAnInternalError() {
    Look look;
    FlawedCheckbox flawed(CheckboxFlawKind::missingError);
    detail::ScopedAppearanceAdaptation registration(look, flawed);
    CheckboxPage page;
    page.state().setError("notice", u"Check one");
    expectCheckboxInternalError(page, page.arrange(look));
}
void aCheckboxWithItsLabelOutsideTheComponentIsAnInternalError() {
    Look look;
    FlawedCheckbox flawed(CheckboxFlawKind::labelOutside);
    detail::ScopedAppearanceAdaptation registration(look, flawed);
    CheckboxPage page;
    expectCheckboxInternalError(page, page.arrange(look));
}

// ---- Live density switching for the checkbox.

void compactDensityMayMoveTheCheckboxPartsAndKeepsFocusAndChecked() {
    Look look;
    BoxRight moving(BoxCompactMode::moves);
    detail::ScopedAppearanceAdaptation registration(look, moving);
    CheckboxPage page;
    check(bool(page.box.toggle()), "Check the box");
    check(bool(page.box.focus()), "Focus the checkbox");
    const auto standard = page.arrange(look);
    const int before = page.placed(standard).lines.front().bounds.x;
    auto settings = page.ui.presentation();
    settings.density = Density::compact;
    check(bool(page.ui.setPresentation(settings)), "Switch to the compact density");
    const auto compact = page.arrange(look);
    check(compact.result.status == Status::ok && !page.ui.stopReason(), "The arrangement still passes the framework's checks");
    const auto& placed = page.placed(compact);
    check(placed.lines.size() == 1, "The label exists at both densities");
    check(placed.lines.front().bounds.x > before, "The label text moved right at the compact density");
    const auto described = test::requireValue(page.box.describe());
    check(described.focused && described.checked.value_or(false) && test::requireValue(page.box.draft()), "Focus and checked stay");
    check(page.model, "The application's value stays");
}
void compactDensityMayNotDropTheCheckboxLabel() {
    Look look;
    BoxRight dropping(BoxCompactMode::dropsLabel);
    detail::ScopedAppearanceAdaptation registration(look, dropping);
    CheckboxPage page;
    check(page.arrange(look).result.status == Status::ok, "The standard density arranges");
    auto settings = page.ui.presentation();
    settings.density = Density::compact;
    check(bool(page.ui.setPresentation(settings)), "Switch to the compact density");
    expectCheckboxInternalError(page, page.arrange(look));
}

// ---- The paint calls of the group under the official appearances.

std::string describeOps(const Probe& probe) {
    std::ostringstream out;
    static const char* const kinds[] = {"fill", "rounded", "overlay", "text"};
    for (const auto& op : probe.ops) {
        out << kinds[static_cast<int>(op.kind)] << ' ' << op.rect.x << ',' << op.rect.y << ',' << op.rect.w << ',' << op.rect.h
            << " #" << std::hex << (op.color.r << 16 | op.color.g << 8 | op.color.b) << std::dec << " role=" << static_cast<unsigned>(op.role);
        for (char16_t ch : op.text) out << (ch < 0x80 ? static_cast<char>(ch) : '?');
        out << '\n';
    }
    return out.str();
}
void printCheckboxTrace() {
    struct Subject { const char* name; const Appearance* look; };
    for (const Subject subject : {Subject{"web", &webAppearance()}, Subject{"material", &materialAppearance()}})
        for (const auto density : {Density::standard, Density::compact})
            for (const float scale : {1.f, 1.5f})
                for (const char* state : {"plain", "checked", "focused", "hovered", "disabledGroup", "invalid", "conflict"}) {
                    CheckboxPage page(std::strcmp(state, "conflict") == 0, std::strcmp(state, "conflict") == 0);
                    auto settings = page.ui.presentation();
                    settings.density = density;
                    page.ui.setPresentation(settings);
                    if (std::strcmp(state, "checked") == 0 || std::strcmp(state, "focused") == 0) page.model = true;
                    if (std::strcmp(state, "disabledGroup") == 0) { page.model = true; page.box.enable(false); }
                    if (std::strcmp(state, "invalid") == 0) page.state().setError("notice", u"Check one");
                    if (std::strcmp(state, "conflict") == 0) { page.model = true; page.box.toggle(); page.box.confirm(); }
                    if (std::strcmp(state, "focused") == 0) page.box.focus();
                    auto frame = page.arrange(*subject.look, scale);
                    if (std::strcmp(state, "hovered") == 0) {
                        const auto at = middle(page.placed(frame).bounds);
                        page.state().pointerOver(frame, at.first, at.second, false);
                    }
                    const auto probe = page.paint(frame, *subject.look, scale, std::strcmp(state, "focused") == 0);
                    std::cout << "== checkbox " << subject.name << ' ' << (density == Density::compact ? "compact" : "standard") << " x" << scale << ' ' << state
                              << " bounds=" << page.placed(frame).bounds.w << 'x' << page.placed(frame).bounds.h << " status=" << static_cast<int>(frame.result.status) << '\n'
                              << describeOps(probe);
                }
}
void printTrace() {
    struct Subject { const char* name; const Appearance* look; };
    for (const Subject subject : {Subject{"web", &webAppearance()}, Subject{"material", &materialAppearance()}})
        for (const auto density : {Density::standard, Density::compact})
            for (const float scale : {1.f, 1.5f})
                for (const char* state : {"plain", "focused", "hovered", "disabledGroup", "invalid", "conflict"}) {
                    Page page(std::strcmp(state, "conflict") == 0);
                    auto settings = page.ui.presentation();
                    settings.density = density;
                    page.ui.setPresentation(settings);
                    if (std::strcmp(state, "disabledGroup") == 0) page.radio.enable(false);
                    if (std::strcmp(state, "invalid") == 0) page.state().setError("mode", u"Pick one");
                    if (std::strcmp(state, "conflict") == 0) { page.radio.select({"c"}); page.model = OptionValue{"a"}; page.changed(); }
                    if (std::strcmp(state, "focused") == 0) { page.radio.select({"a"}); page.radio.focus(); }
                    auto frame = page.arrange(*subject.look, scale);
                    if (std::strcmp(state, "hovered") == 0) {
                        const auto at = middle(page.placed(frame).options[2]);
                        page.state().pointerOver(frame, at.first, at.second, false);
                    }
                    const auto probe = page.paint(frame, *subject.look, scale, std::strcmp(state, "focused") == 0);
                    std::cout << "== " << subject.name << ' ' << (density == Density::compact ? "compact" : "standard") << " x" << scale << ' ' << state
                              << " bounds=" << page.placed(frame).bounds.w << 'x' << page.placed(frame).bounds.h << " status=" << static_cast<int>(frame.result.status) << '\n'
                              << describeOps(probe);
                }
    printCheckboxTrace();
}
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--print") == 0) { printTrace(); return 0; }
    static const test::Case cases[] = {
        {"selectionKeysClicksAndSemanticsAreTheSameUnderAnotherArrangement", selectionKeysClicksAndSemanticsAreTheSameUnderAnotherArrangement},
        {"indicatorIsDrawnOnTheSideTheAppearanceChooses", indicatorIsDrawnOnTheSideTheAppearanceChooses},
        {"officialAppearancesKeepTheBaseArrangementWhileAnotherOneIsAdapted", officialAppearancesKeepTheBaseArrangementWhileAnotherOneIsAdapted},
        {"focusRingAndHoverFollowTheOptionAreaEvenWhenNothingElseIsDrawn", focusRingAndHoverFollowTheOptionAreaEvenWhenNothingElseIsDrawn},
        {"anOptionWithoutAreaIsAnInternalError", anOptionWithoutAreaIsAnInternalError},
        {"anOptionOutsideTheComponentIsAnInternalError", anOptionOutsideTheComponentIsAnInternalError},
        {"compactDensityMayMovePartsAndKeepsFocusAndSelection", compactDensityMayMovePartsAndKeepsFocusAndSelection},
        {"compactDensityMayNotChangeWhichPartsExist", compactDensityMayNotChangeWhichPartsExist},
        {"togglingKeysAndSemanticsAreTheSameUnderAnotherArrangement", togglingKeysAndSemanticsAreTheSameUnderAnotherArrangement},
        {"boxIsDrawnOnTheSideTheAppearanceChooses", boxIsDrawnOnTheSideTheAppearanceChooses},
        {"officialAppearancesKeepTheBaseBoxWhileAnotherOneIsAdapted", officialAppearancesKeepTheBaseBoxWhileAnotherOneIsAdapted},
        {"frameFocusRingAndHoverFollowTheCheckableAreaEvenWhenNothingElseIsDrawn", frameFocusRingAndHoverFollowTheCheckableAreaEvenWhenNothingElseIsDrawn},
        {"aCheckboxWithoutItsLabelIsAnInternalError", aCheckboxWithoutItsLabelIsAnInternalError},
        {"aCheckboxWithoutItsErrorIsAnInternalError", aCheckboxWithoutItsErrorIsAnInternalError},
        {"aCheckboxWithItsLabelOutsideTheComponentIsAnInternalError", aCheckboxWithItsLabelOutsideTheComponentIsAnInternalError},
        {"compactDensityMayMoveTheCheckboxPartsAndKeepsFocusAndChecked", compactDensityMayMoveTheCheckboxPartsAndKeepsFocusAndChecked},
        {"compactDensityMayNotDropTheCheckboxLabel", compactDensityMayNotDropTheCheckboxLabel},
    };
    return test::run("appearance_adaptation", cases);
}
