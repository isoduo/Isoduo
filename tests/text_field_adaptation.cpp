// Appearance adaptation of the text field (ADR 0023). An appearance decides where the label, the editor, the description and
// the error of a text field go, while editing, caret hits, selection, input-method composition and the semantic tree stay the
// type's. The test appearances exist only in this file, registered for the length of a case. `--print` writes the placements
// and paint calls of text fields under both official appearances instead of running the cases, so a change can be diffed.
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include "core_internal.hpp"
#include "component_type.hpp"
#include "appearance_adaptation.hpp"
#include "text_field_adaptation.hpp"
#include "components/module.hpp"
#include "check.hpp"
#include "fake_measure.hpp"
#include "geometry.hpp"
#include <cstring>
#include <iostream>
#include <sstream>
using namespace isoduo;
using detail::PaintRole;
using test::check;

namespace {
// The web appearance's sizes, words and colors under another identity: the only difference between it and the web
// appearance is what is registered for it. It counts the calls of the public text field hook.
struct Look : Appearance {
    const Appearance& base = webAppearance();
    ComponentPresentation presentation = test::requireValue(base.componentPresentation());
    mutable int hookCalls = 0;
    std::string_view onName() const override { return "label_beside"; }
    Palette onPalette() const override { return test::requireValue(base.palette()); }
    int onRadius() const override { return test::requireValue(base.radius()); }
    TextFieldLayout onArrangeTextField(int w, const TextFieldHeights& text, float scale) const override {
        ++hookCalls;
        return test::requireValue(base.arrangeTextField(w, text, scale));
    }
    int onButtonHeight(int line, float scale) const override { return test::requireValue(base.buttonHeight(line, scale)); }
    int onButtonPadding(float scale) const override { return test::requireValue(base.buttonPadding(scale)); }
    const ComponentPresentation* onComponentPresentation() const override { return &presentation; }
    std::optional<ComponentPresentation> onComponentPresentation(Density density) const override {
        return test::requireValue(base.componentPresentation(density));
    }
};

// What the adaptation does at the compact density. `moves` keeps the roles and narrows the label column; `dropsError`
// leaves the error without an area, which an adaptation may not do.
enum class CompactMode { same, moves, dropsError };

// The label left of the box, the description and the error under the box.
class LabelBeside : public detail::TextFieldAdaptation {
public:
    explicit LabelBeside(CompactMode compact = CompactMode::same) : compact_(compact) {}
    TextFieldLayout arrange(int width, const TextFieldHeights& text, float scale, Density density) const override {
        const int column = density == Density::compact && compact_ == CompactMode::moves ? width / 4 : width / 3;
        const int pad = detail::scaled(scale, 8);
        TextFieldLayout f;
        f.label = {0, pad, column, text.label};
        f.surface = {column, 0, width - column, text.editor + 2 * pad};
        f.editor = {column + pad, pad, width - column - 2 * pad, text.editor};
        int y = std::max(f.surface.h, text.label + 2 * pad);
        if (text.description) { f.description = {column, y, width - column, text.description}; y += text.description; }
        const bool dropped = density == Density::compact && compact_ == CompactMode::dropsError;
        if (text.error && !dropped) { f.error = {column, y, width - column, text.error}; y += text.error; }
        f.height = y;
        return f;
    }
private:
    CompactMode compact_;
};
// Draws nothing around the editor.
struct Blank final : detail::TextFieldDrawing {
    void paintSurface(detail::ComponentPaint&) const override {}
    void paintIndicator(detail::ComponentPaint&) const override {}
    void paintLabel(detail::ComponentPaint&) const override {}
    void paintMessages(detail::ComponentPaint&) const override {}
};
class BlankBeside final : public LabelBeside {
public:
    const detail::TextFieldDrawing* drawing() const override { return &blank_; }
private:
    Blank blank_;
};
// What an adaptation may not hand back.
enum class FlawKind { noLabel, shortEditor, noDescription, extraError, outsideComponent, editorOutsideBox };
class Flawed final : public LabelBeside {
public:
    explicit Flawed(FlawKind flaw) : flaw_(flaw) {}
    TextFieldLayout arrange(int width, const TextFieldHeights& text, float scale, Density density) const override {
        auto f = LabelBeside::arrange(width, text, scale, density);
        switch (flaw_) {
        case FlawKind::noLabel: f.label = {}; break;
        case FlawKind::shortEditor: f.editor.h -= 1; break;
        case FlawKind::noDescription: f.description = {}; break;
        case FlawKind::extraError: f.error = {0, 0, 1, 1}; break;
        case FlawKind::outsideComponent: f.label.w = width + 1; break;
        case FlawKind::editorOutsideBox: f.editor.x = 0; break;
        }
        return f;
    }
private:
    FlawKind flaw_;
};

// Every paint call a component makes, one line each.
struct Probe final : detail::ComponentPaint {
    using ComponentPaint::ComponentPaint;
    std::ostringstream out;
    PaintRole current = PaintRole::content;
    void role(PaintRole value) override { current = value; }
    void line(const char* kind, Rect r, Color c) {
        out << kind << ' ' << r.x << ',' << r.y << ',' << r.w << ',' << r.h << " #" << std::hex << (c.r << 16 | c.g << 8 | c.b) << std::dec
            << " role=" << static_cast<unsigned>(current);
    }
    void words(std::u16string_view value) {
        out << ' ';
        for (const char16_t ch : value) {
            if (ch >= 0x20 && ch < 0x7f) out << static_cast<char>(ch);
            else out << '\\' << std::hex << static_cast<unsigned>(ch) << std::dec;
        }
    }
    void fill(Rect r, Color c) override { line("fill", r, c); out << '\n'; }
    void rounded(Rect r, int radius, Color c) override { line("rounded", r, c); out << " radius=" << radius << '\n'; }
    void overlay(Rect r, int radius, Color c, unsigned char alpha) override {
        line("overlay", r, c); out << " radius=" << radius << " alpha=" << static_cast<int>(alpha) << '\n';
    }
    void clip(Rect r) override { out << "clip " << r.x << ',' << r.y << ',' << r.w << ',' << r.h << '\n'; }
    void text(std::u16string_view value, int pixels, int x, int y, Color c) override {
        line("text", {x, y, 0, 0}, c); out << " size=" << pixels; words(value); out << '\n';
    }
    void styledText(std::u16string_view value, int pixels, FontStyle style, int x, int y, Color c) override {
        line("styled", {x, y, 0, 0}, c); out << " size=" << pixels << " bold=" << style.bold << " italic=" << style.italic; words(value); out << '\n';
    }
};

std::string rect(Rect r) {
    return std::to_string(r.x) + "," + std::to_string(r.y) + "," + std::to_string(r.w) + "," + std::to_string(r.h);
}

// One text field named "name" with its description label, in a column of the given width.
struct Page {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    test::FakeMeasure measure;
    ScrollState scroll;
    std::u16string model = u"hello world";
    std::function<void()> changed;
    TextFieldHandle field;
    explicit Page(ComponentConfig config = {.id = "name", .label = u"Name", .value = u"hello world"}, std::u16string description = {}) {
        field = ui.addTextField(std::move(config)).value.value();
        if (!description.empty())
            check(bool(ui.addLabel({.id = "hint", .value = std::move(description), .target = "name", .labelKind = LabelKind::description})), "The description is added");
        detail::access(ui).windowActive(true);
    }
    Frame arrange(const Appearance& look, float scale = 1.f, int width = 400) {
        std::vector<layout::Node> nodes{layout::component(field)};
        return isoduo::arrange(layout::column(std::move(nodes)), ui, look, measure, width, 600, scale, scroll);
    }
    detail::UiState& state() { return detail::access(ui); }
    // A source and an immediate write, which editing needs.
    void connect() {
        check(bool(field.connectSource({[this] { return model; }, [this](std::function<void()> callback) { changed = std::move(callback); return [] {}; }})) &&
                  bool(field.connectImmediate([this](const Change<TextFieldHandle>& change) { model = change.value; return Result{}; })),
              "The text field is connected");
    }
    void connectRich() {
        check(bool(field.connectRichSource({[] { return RichText{u"first line of text\nsecond line", {}}; }, [](std::function<void()>) { return [] {}; }})) &&
                  bool(field.connectRichImmediate([](const Change<TextFieldHandle, RichText>&) { return Result{}; })),
              "The rich text field is connected");
    }
    const Placement& placed(const Frame& frame) const {
        const auto* item = detail::findPlacement(frame, "name");
        check(item != nullptr, "The text field is placed");
        return *item;
    }
    void paint(Probe& probe, const Placement& item) { detail::componentType(item.kind).paint(probe); }
    std::string draw(const Frame& frame, const Appearance& look, float scale, bool focusVisible) {
        const auto& item = placed(frame);
        auto semantics = state().describe(item.id);
        check(semantics.has_value(), "The placement describes");
        Probe probe(state(), item, *semantics, look, scale, true);
        probe.focusVisible = focusVisible;
        paint(probe, item);
        return probe.out.str();
    }
};

const detail::TextFieldAdaptation& official(const Appearance& look) {
    const auto* found = detail::appearanceAdaptation<detail::TextFieldAdaptation>(look);
    check(found != nullptr, "An official appearance brings its own text field adaptation");
    return *found;
}
void officialAppearancesArrangeTheirTextFieldsThroughTheirOwnAdaptation() {
    const TextFieldHeights one{21, 0, 0, 24};
    const auto web = official(webAppearance()).arrange(400, one, 1.f, Density::standard);
    check(web.label == Rect{0, 0, 400, 21} && web.surface == Rect{0, 27, 400, 44} && web.editor == Rect{12, 37, 376, 24} &&
              web.height == 71 && !web.underline,
          "Minimal Web: the label above an outlined box");
    const auto material = official(materialAppearance()).arrange(400, one, 1.f, Density::standard);
    check(material.label == Rect{14, 8, 372, 21} && material.surface == Rect{0, 0, 400, 67} && material.editor == Rect{14, 33, 372, 24} &&
              material.height == 67 && material.underline,
          "Material-inspired: the label inside a filled box");
    // The public query of an official appearance stays the same arrangement: an appearance wrapping it relies on that.
    for (const Appearance* look : {&webAppearance(), &materialAppearance()})
        for (const auto density : {Density::standard, Density::compact})
            for (const float scale : {1.f, 1.5f, 2.f})
                for (const int width : {0, 90, 400})
                    for (const TextFieldHeights heights : {one, TextFieldHeights{42, 21, 63, 24}}) {
                        const auto a = official(*look).arrange(width, heights, scale, density);
                        const auto b = test::requireValue(look->arrangeTextField(width, heights, scale, density));
                        check(a.label == b.label && a.surface == b.surface && a.editor == b.editor && a.description == b.description &&
                                  a.error == b.error && a.height == b.height && a.underline == b.underline,
                              "The public query answers what the adaptation arranges");
                    }
}
void officialAppearancesArrangeAtAnyWidthWithoutFailingTheChecks() {
    for (const Appearance* look : {&webAppearance(), &materialAppearance()})
        for (const float scale : {1.f, 2.f})
            for (const int width : {0, 1, 10, 23, 27, 400}) {
                Page page({.id = "name", .label = u"Name"}, u"A description");
                page.field.setError(u"An error");
                const auto frame = page.arrange(*look, scale, width);
                check(frame.result.status == Status::ok && !page.ui.stopReason(), "A narrow field still arranges");
            }
}
void aRegisteredAdaptationPlacesTheRolesInsteadOfThePublicHook() {
    Look look;
    LabelBeside beside;
    {
        detail::ScopedAppearanceAdaptation registration(look, beside);
        Page page;
        const auto frame = page.arrange(look);
        const auto& f = page.placed(frame).textField;
        check(frame.result.status == Status::ok, "The adapted field arranges");
        check(f.label == Rect{0, 8, 133, 21} && f.surface == Rect{133, 0, 267, 40} && f.editor == Rect{141, 8, 251, 24},
              "The roles are where the adaptation put them");
        check(page.placed(frame).labelLines.at(0).bounds.x == 0 && page.placed(frame).labelLines.at(0).bounds.y == 8, "The label text follows its area");
        check(look.hookCalls == 0, "The public hook is not asked");
    }
    Page page;
    check(page.arrange(look).result.status == Status::ok && look.hookCalls == 2, "Without an adaptation the public hook arranges the field");
}
// Another appearance's public hook is application code: whatever it answers is used as before, never checked.
void thePublicHookOfAnotherAppearanceIsNotChecked() {
    struct Odd final : Look {
        TextFieldLayout onArrangeTextField(int w, const TextFieldHeights& text, float) const override {
            TextFieldLayout f;
            f.editor = {0, 0, w + 40, text.editor};
            f.height = text.editor;
            return f;
        }
    } odd;
    Page page;
    const auto frame = page.arrange(odd);
    check(frame.result.status == Status::ok && !page.ui.stopReason(), "An arrangement by application code is not the framework's error");
}

// ---- The same editing under the base arrangement and under another one.

struct Outcome {
    std::vector<std::u16string> values;
    std::vector<std::pair<unsigned, unsigned>> selections;
    std::vector<NodeSnapshot> nodes;
    bool operator==(const Outcome&) const = default;
};
// The press of a host: the press on the field, then the offset and the character cell under the pointer in the arranged frame.
Result press(Page& page, const Frame& frame, int x, int y) {
    if (auto pressed = page.state().pointerDown("name"); !pressed) return pressed;
    return page.state().textPointerDown("name", detail::placementTextHit(frame, "name", x, y), detail::placementTextCell(frame, "name", x, y), x, y, false);
}
// Text is 16 pixels, so the test measure gives every ASCII character 8.
Outcome editing(const Appearance& look) {
    Page page({.id = "name", .label = u"Name", .value = u"hello world"}, u"A description");
    page.model = u"hello world";
    page.connect();
    Outcome outcome;
    auto record = [&] {
        const auto* session = page.state().edit("name");
        outcome.values.push_back(test::requireValue(session->visible()));
        outcome.selections.push_back({session->selection.anchor, session->selection.caret});
    };
    auto frame = page.arrange(look);
    const auto editor = page.placed(frame).textField.editor;
    const auto origin = page.placed(frame).bounds;
    auto x = [&](int character) { return origin.x + editor.x + 8 * character; };
    const int y = origin.y + editor.y + editor.h / 2;
    const auto* hit = test::hitAt(frame, x(3), y);
    check(hit != nullptr && hit->id == "name", "The press lands on the field");
    check(bool(press(page, frame, x(3), y)), "Press");
    record();
    check(bool(frame.selectTo(page.ui, page.field, x(8), y)), "Drag");
    record();
    check(bool(page.state().pointerUp("name")) && frame.textOffset(page.field, x(5) + 1) == 5, "A position under the pointer is the nearest character edge");
    check(bool(page.state().textInput(u"Z")), "Type over the selection");
    record();
    page.state().keyDown({.key = Key::end});
    page.state().keyDown({.key = Key::backspace});
    record();
    page.state().keyDown({.key = Key::home, .shift = true});
    record();
    page.state().keyDown({.key = Key::right});
    check(bool(page.state().compositionUpdate(u"ab", 1)), "Compose");
    frame = page.arrange(look);
    record();
    const auto& composing = page.placed(frame);
    check(composing.caretX(page.state().edit("name")->visibleCaret()) == x(7), "The composition caret is inside the editor's area");
    check(page.state().keyDown({.key = Key::backspace}).status == Status::busy, "Editing keys belong to the input method while composing");
    check(bool(page.state().compositionCommit(u"xy")), "Commit");
    record();
    check(bool(page.state().doubleClick("name", 1)), "Select a word");
    record();
    check(bool(page.state().undo("name")), "Undo");
    record();
    check(bool(page.state().redo("name")), "Redo");
    record();
    auto node = test::requireValue(page.ui.semantics().get(NodeRef{"name"}));
    node.bounds.reset();  // where the field is differs between arrangements; everything else may not
    outcome.nodes.push_back(node);
    return outcome;
}
// Two visible lines: a press on the second one lands there.
std::pair<unsigned, unsigned> secondLineHit(const Appearance& look) {
    Page page({.id = "name", .label = u"Name", .value = u"one\ntwo\nthree", .multiline = true, .visibleLines = 2});
    const auto frame = page.arrange(look);
    const auto& item = page.placed(frame);
    check(item.view.text.x == item.bounds.x + item.textField.editor.x && item.view.text.h == item.textField.editor.h, "Lines fill the editor's area");
    const int x = item.view.text.x + 8 * 2, y = item.view.text.y + item.view.rowHeight + 1;
    check(bool(press(page, frame, x, y)), "Press on the second line");
    const auto selection = page.state().edit("name")->selection;
    return {selection.anchor, selection.caret};
}
void editingCaretHitsSelectionAndCompositionAreTheSameUnderAnotherArrangement() {
    const auto base = editing(webAppearance());
    const std::vector<std::u16string> values = {u"hello world", u"hello world", u"helZrld", u"helZrl", u"helZrl",
                                                u"helZrlab", u"helZrlxy", u"helZrlxy", u"helZrl", u"helZrlxy"};
    const std::vector<std::pair<unsigned, unsigned>> selections = {{3, 3}, {3, 8}, {4, 4}, {6, 6}, {6, 0}, {6, 6}, {8, 8}, {0, 8}, {6, 6}, {0, 8}};
    check(base.values == values && base.selections == selections, "The base appearance edits as expected");
    check(secondLineHit(webAppearance()) == std::pair{6u, 6u}, "The base appearance hits the second line");
    Look look;
    LabelBeside beside;
    detail::ScopedAppearanceAdaptation registration(look, beside);
    {
        Page page;
        check(page.placed(page.arrange(look)).textField.editor.x == 141, "The other arrangement really is another one");
    }
    const auto other = editing(look);
    check(other.values == values && other.selections == selections, "Another arrangement edits exactly the same");
    check(other.nodes == base.nodes, "The semantic tree is the same under both arrangements");
    check(secondLineHit(look) == std::pair{6u, 6u}, "Another arrangement hits the second line");
}

// ---- What the framework draws whatever the adaptation draws.

void theFocusRingHoverAndEditorStayWhenAnAdaptationDrawsNothingElse() {
    Look look;
    BlankBeside blank;
    detail::ScopedAppearanceAdaptation registration(look, blank);
    Page page;
    check(bool(page.field.focus()), "Focus the field");
    const auto frame = page.arrange(look);
    const auto& item = page.placed(frame);
    page.state().pointerOver(frame, item.bounds.x + item.textField.editor.x + 1, item.bounds.y + item.textField.editor.y + 1, false);
    const auto ringed = page.draw(frame, look, 1.f, true);
    check(ringed.find("rounded 133,0,267,40 #1e4fbb role=1") == 0, "The focus ring frames the box first");
    check(ringed.find("role=64") != std::string::npos, "Hover is drawn inside the ring");
    check(ringed.find("hello world") != std::string::npos && ringed.find("role=2\n") != std::string::npos, "The editor's text and caret are the type's");
    check(ringed.find("Name") == std::string::npos, "The label is the adaptation's to draw");
    const auto plain = page.draw(frame, look, 1.f, false);
    check(plain.find("overlay 134,1,265,38") == 0, "Without a ring, hover covers what the box's edge leaves");
}

// ---- What the framework checks.

void expectInternalError(Page& page, const Frame& frame) {
    check(frame.result.status == Status::failed, "A failed check fails the arrangement");
    check(page.ui.stopReason() && page.ui.stopReason()->kind == StopReasonKind::internalError, "The failure is an internal framework error");
}
void anArrangementMissingARoleOrLeavingItsPlaceIsAnInternalError() {
    for (const FlawKind flaw : {FlawKind::noLabel, FlawKind::shortEditor, FlawKind::noDescription, FlawKind::extraError, FlawKind::outsideComponent, FlawKind::editorOutsideBox}) {
        Look look;
        Flawed flawed(flaw);
        detail::ScopedAppearanceAdaptation registration(look, flawed);
        Page page({.id = "name", .label = u"Name"}, u"A description");
        expectInternalError(page, page.arrange(look));
    }
}
void compactDensityMayMovePartsAndKeepsFocusSelectionAndComposition() {
    Look look;
    LabelBeside moving(CompactMode::moves);
    detail::ScopedAppearanceAdaptation registration(look, moving);
    Page page;
    page.connect();
    check(bool(page.field.focus()) && bool(page.field.select(2, 5)) && bool(page.state().compositionUpdate(u"ab", 2)), "Select and compose");
    const auto standard = page.arrange(look);
    const int before = page.placed(standard).textField.editor.x;
    auto settings = page.ui.presentation();
    settings.density = Density::compact;
    check(bool(page.ui.setPresentation(settings)), "Switch to the compact density");
    const auto compact = page.arrange(look);
    check(compact.result.status == Status::ok && !page.ui.stopReason(), "The arrangement still passes the framework's checks");
    check(page.placed(compact).textField.editor.x < before, "The editor moved at the compact density");
    const auto* session = page.state().edit("name");
    check(test::requireValue(page.field.describe()).focused && session->composing && session->selection.anchor == 2 && session->selection.caret == 5 &&
              test::requireValue(session->visible()) == u"heab world",
          "Focus, selection and composition stay");
}
void compactDensityMayNotDropARole() {
    Look look;
    LabelBeside dropping(CompactMode::dropsError);
    detail::ScopedAppearanceAdaptation registration(look, dropping);
    Page page;
    page.field.setError(u"An error");
    check(page.arrange(look).result.status == Status::ok, "The standard density arranges");
    auto settings = page.ui.presentation();
    settings.density = Density::compact;
    check(bool(page.ui.setPresentation(settings)), "Switch to the compact density");
    expectInternalError(page, page.arrange(look));
}

// ---- The placements and paint calls under the official appearances.

std::string describePlacement(const Placement& p) {
    std::ostringstream out;
    const auto& f = p.textField;
    out << "bounds=" << rect(p.bounds) << " label=" << rect(f.label) << " surface=" << rect(f.surface) << " editor=" << rect(f.editor)
        << " description=" << rect(f.description) << " error=" << rect(f.error) << " height=" << f.height << " underline=" << f.underline
        << " textSize=" << p.textSize << " captionSize=" << p.captionSize << " offset=" << p.offset << " shift=" << p.shift << " textTop=" << p.textTop << '\n';
    for (const auto* lines : {&p.labelLines, &p.descriptionLines, &p.errorLines})
        for (const auto& line : *lines) out << "line " << rect(line.bounds) << " chars=" << line.text.size() << '\n';
    if (p.multiline) {
        const auto& v = p.view;
        out << "view text=" << rect(v.text) << " track=" << rect(v.track) << " thumb=" << rect(v.thumb) << " first=" << v.first << " lines=" << v.lines.size() << '\n';
    }
    for (const unsigned at : {0u, 3u, 11u}) out << "caret " << rect(p.caretRect(at)) << '\n';
    return out.str();
}
void printTrace() {
    struct Subject { const char* name; const Appearance* look; };
    const char* const states[] = {"plain",    "focused",  "hovered",  "hoveredFocused", "disabled", "readOnly",  "invalid",
                                  "conflict", "selected", "composing", "described",      "long",     "multiline", "multilineSelected",
                                  "rich",     "centered", "spaced"};
    for (const Subject subject : {Subject{"web", &webAppearance()}, Subject{"material", &materialAppearance()}})
        for (const auto density : {Density::standard, Density::compact})
            for (const float scale : {1.f, 1.5f})
                for (const int width : {400, 90, 10})
                    for (const std::string state : states) {
                        ComponentConfig config{.id = "name", .label = u"Name of the account holder", .value = u"hello world"};
                        if (state == "long") config.value = u"a value that is much longer than the editor it has to live in";
                        if (state == "multiline" || state == "multilineSelected" || state == "rich") {
                            config.multiline = true;
                            config.visibleLines = 2;
                            config.value = u"first line of text\nsecond line\nthird line that wraps around the edge of the box";
                        }
                        config.rich = state == "rich";
                        config.readOnly = state == "readOnly";
                        if (state == "centered") config.textAlign = TextAlign::center;
                        if (state == "spaced") config.lineSpacing = 1.5;
                        std::u16string description;
                        if (state == "described" || state == "invalid" || state == "conflict") description = u"Shown on your invoice and receipts";
                        Page page(config, description);
                        auto settings = page.ui.presentation();
                        settings.density = density;
                        page.ui.setPresentation(settings);
                        if (state == "disabled") page.field.enable(false);
                        if (state == "invalid") page.field.setError(u"Enter a longer name than this one");
                        if (state == "conflict") {
                            page.field.connectSource({[&page] { return page.model; }, [&page](std::function<void()> callback) { page.changed = std::move(callback); return [] {}; }});
                            page.field.connectConfirmed([&page](const Change<TextFieldHandle>& change) { page.model = change.value; return Result{}; });
                            page.field.setValue(u"mine");
                            page.model = u"theirs";
                            page.changed();
                        }
                        if (state == "composing") page.connect();
                        if (state == "rich") {
                            page.connectRich();
                            check(bool(page.field.setStyle(0, 5, {.bold = true, .italic = {}, .underline = true, .color = {}})), "The style applies");
                        }
                        const bool focus = state == "focused" || state == "hoveredFocused" || state == "selected" || state == "composing" || state == "long" ||
                                           state == "multilineSelected" || state == "rich";
                        if (focus) page.field.focus();
                        if (state == "selected" || state == "multilineSelected" || state == "rich") page.field.select(2, 8);
                        if (state == "composing") {
                            page.field.select(5, 5);
                            check(bool(page.state().compositionUpdate(u"preedit", 3)), "The input method composes");
                        }
                        auto frame = page.arrange(*subject.look, scale, width);
                        if (state == "hovered" || state == "hoveredFocused") {
                            const auto& item = page.placed(frame);
                            page.state().pointerOver(frame, item.bounds.x + item.textField.editor.x + 1, item.bounds.y + item.textField.editor.y + 1, false);
                        }
                        std::cout << "== " << subject.name << ' ' << (density == Density::compact ? "compact" : "standard") << " x" << scale << " w" << width << ' '
                                  << state << " status=" << static_cast<int>(frame.result.status) << '\n'
                                  << describePlacement(page.placed(frame)) << "-- no cue\n"
                                  << page.draw(frame, *subject.look, scale, false) << "-- cue\n"
                                  << page.draw(frame, *subject.look, scale, true);
                    }
}
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--print") == 0) { printTrace(); return 0; }
    static const test::Case cases[] = {
        {"officialAppearancesArrangeTheirTextFieldsThroughTheirOwnAdaptation", officialAppearancesArrangeTheirTextFieldsThroughTheirOwnAdaptation},
        {"officialAppearancesArrangeAtAnyWidthWithoutFailingTheChecks", officialAppearancesArrangeAtAnyWidthWithoutFailingTheChecks},
        {"aRegisteredAdaptationPlacesTheRolesInsteadOfThePublicHook", aRegisteredAdaptationPlacesTheRolesInsteadOfThePublicHook},
        {"thePublicHookOfAnotherAppearanceIsNotChecked", thePublicHookOfAnotherAppearanceIsNotChecked},
        {"editingCaretHitsSelectionAndCompositionAreTheSameUnderAnotherArrangement", editingCaretHitsSelectionAndCompositionAreTheSameUnderAnotherArrangement},
        {"theFocusRingHoverAndEditorStayWhenAnAdaptationDrawsNothingElse", theFocusRingHoverAndEditorStayWhenAnAdaptationDrawsNothingElse},
        {"anArrangementMissingARoleOrLeavingItsPlaceIsAnInternalError", anArrangementMissingARoleOrLeavingItsPlaceIsAnInternalError},
        {"compactDensityMayMovePartsAndKeepsFocusSelectionAndComposition", compactDensityMayMovePartsAndKeepsFocusSelectionAndComposition},
        {"compactDensityMayNotDropARole", compactDensityMayNotDropARole},
    };
    return test::run("text_field_adaptation", cases);
}
