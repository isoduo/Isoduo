#include "component_type.hpp"
#include "components/module.hpp"
#include "core_internal.hpp"
#include "vertical.hpp"
#include "justify.hpp"
#include <map>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace isoduo::detail {
std::optional<OptionValue> focusOption(const ComponentSnapshot& snapshot) {
    if (snapshot.kind == ComponentKind::dropdown && !snapshot.expanded) return std::nullopt;
    auto item = std::find_if(snapshot.items.begin(), snapshot.items.end(), [&](const auto& option) {
        return option.enabled && (snapshot.kind == ComponentKind::radioGroup ? option.selected : snapshot.candidate == option.value);
    });
    if (item == snapshot.items.end() && snapshot.kind == ComponentKind::radioGroup)
        item = std::find_if(snapshot.items.begin(), snapshot.items.end(), [](const auto& option) { return option.enabled; });
    return item == snapshot.items.end() ? std::nullopt : std::optional{item->value};
}
// The per-type state and the engines a component type reaches into. UiState only declares this class, so nothing outside
// this file can use it: the maps, and the helpers of the engines the types share with the rest of the state.
struct UiState::Internals {
    template <class Map> static void retire(UiState& ui, Map& fields, const Id& id) {
        auto entry = fields.extract(id);
        if (!entry.empty() && entry.mapped().disconnect)
            ui.callApplication(Stop{"Internals::retire: unsubscribe"}, std::array<bool*, 0>{}, entry.mapped().disconnect);
    }
    template <class U> static auto& tabs(U& ui) { return ui.tabs_; }
    template <class U> static auto& numerics(U& ui) { return ui.numerics_; }
    static auto& drawings(UiState& ui) { return ui.drawings_; }
    template <class U> static auto& errors(U& ui) { return ui.errors_; }
    template <class U> static auto& providers(U& ui) { return ui.providers_; }
    template <class U> static auto& shortcuts(U& ui) { return ui.shortcuts_; }
    static double sliderDisplayRatio(const UiState& ui, std::string_view id) { return ui.sliderDisplayRatio(id); }
    static void sliderStartedMoving(UiState& ui, const Id& id, double from, int valueBefore) { ui.sliderStartedMoving(id, from, valueBefore); }
};
Palette ComponentPaint::palette() const { return ui.effectivePalette(appearance); }
ComponentPresentation ComponentPaint::presentation() const { return AppearanceCalls(appearance, ui).componentPresentation(ui.presentation().density); }
ComponentPresentation ComponentLayout::presentation() const { return AppearanceCalls(appearance, ui).componentPresentation(ui.presentation().density); }
int textRow(int lineHeight, double lineSpacing) {
    return std::max(lineHeight, static_cast<int>(std::lround(lineHeight * lineSpacing)));
}
int paragraphGap(const ComponentConfig& control, float scale) {
    return control.paragraphSpacing > 0 ? static_cast<int>(std::lround(control.paragraphSpacing * scale)) : 0;
}
bool ComponentPaint::hovered() const { return ui.hoverDrawn(placement.id, nullptr); }
bool ComponentPaint::hovered(const OptionValue& item) const { return ui.hoverDrawn(placement.id, &item); }
void ComponentPaint::hover(Rect rect, int radius) {
    auto p = palette();
    if (!p.hoverAlpha) return;
    role(PaintRole::hover);
    overlay(rect, radius, p.hover, p.hoverAlpha);
    role(PaintRole::content);
}
void ComponentPaint::overlay(Rect rect, int radius, Color color, unsigned char alpha) {
    overlayAlpha_ = alpha;
    if (radius > 0) rounded(rect, radius, color); else fill(rect, color);
    overlayAlpha_ = 255;
}

TextAlign drawnTextAlign(TextAlign align, const PresentationSettings& settings) {
    const bool stretched = align == TextAlign::justify || align == TextAlign::distribute;
    return stretched && settings.justifyAsLeft ? TextAlign::left : align;
}
TextAlign drawnTextAlign(const Component& control, const PresentationSettings& settings) { return drawnTextAlign(control.textAlign, settings); }
ComponentPaint::ComponentPaint(UiState& state, const Placement& item, const ComponentSnapshot& semantic,
                               const Appearance& look, float renderScale, bool activeWindow)
    : ui(state), placement(item), semantics(semantic), appearance(look), scale(renderScale), windowFocused(activeWindow),
      focusVisible(state.drawsFocusIndicator(semantic)) {}
using S = ComponentState;
std::vector<Line> block(LayoutMeasure& measure, std::u16string_view text, int size, int width) {
    std::vector<Line> lines;
    if (text.empty()) return lines;
    int y = 0, height = measure.lineHeight(size);
    for (auto& value : wrapStyled(measure, text, size, width, {})) {
        lines.push_back({{0, y, width, height}, std::move(value)});
        y += height;
    }
    return lines;
}
int heightOf(const std::vector<Line>& lines) {
    return lines.empty() ? 0 : lines.back().bounds.y + lines.back().bounds.h - lines.front().bounds.y;
}
// A label's text laid out with its alignment, line spacing and paragraph spacing. Lines carry the box
// the glyphs occupy: x is where the (aligned) text starts, y its top inside the row, h the font's line
// height. A left-aligned line keeps the full width as before; the others are as wide as their text.
struct Flowed { std::vector<Line> lines; int height = 0; };
Flowed flowedBlock(LayoutMeasure& measure, std::u16string_view text, int size, int width, const Component& control, float scale, TextAlign align) {
    Flowed out;
    if (text.empty()) return out;
    const int line = measure.lineHeight(size), row = textRow(line, control.lineSpacing), gap = paragraphGap(control, scale);
    int y = 0;
    const auto pieces = wrapMarked(measure, text, size, width);
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        Line placed{{0, y + (row - line) / 2, width, line}, pieces[i].text};
        if (align == TextAlign::center || align == TextAlign::right) {
            const int w = static_cast<int>(std::ceil(measure.measure(pieces[i].text, size).width));
            const int room = std::max(0, width - w);
            placed.bounds.x = align == TextAlign::center ? room / 2 : room;
            placed.bounds.w = w;
        } else if (align == TextAlign::distribute || (align == TextAlign::justify && pieces[i].soft)) {
            // Stretched to the full width, in pieces; a line with nowhere to stretch stays left-aligned.
            if (auto stretched = justifyLine(measure, pieces[i].text, size, measure.measure(pieces[i].text, size), static_cast<float>(width), control.justifyMethod))
                placed.segments = std::move(stretched->segments);
        }
        out.lines.push_back(std::move(placed));
        y += row;
        if (i + 1 < pieces.size() && !pieces[i].soft) y += gap;
    }
    out.height = y;
    return out;
}
std::u16string commandTitle(const ComponentLayout& c) {
    auto title = c.control.label;
    auto semantic = c.ui.describe(c.control.id);
    if (semantic && !semantic->enabled) title += c.presentation().disabledSuffix;
    if (semantic && semantic->executing) title += c.presentation().executingSuffix;
    return title;
}
int scaled(float scale, int value) { return std::max(1, static_cast<int>(std::lround(value * scale))); }
// A command's side padding never falls below the focus ring's thickness, so the ring cannot reach the title.
int commandPadding(const ComponentLayout& c) {
    return std::max(AppearanceCalls(c.appearance, c.ui).buttonPadding(c.scale, c.ui.presentation().density), focusRingWidth(c.ui, c.appearance, c.scale));
}
int commandWidth(const ComponentLayout& c) {
    return static_cast<int>(std::ceil(c.measure.measure(commandTitle(c), c.placement.textSize).width)) + 2 * commandPadding(c);
}
// The height of a button-like box around `content` pixels of title and indicator: the appearance's height, never
// less than the content plus a ring's thickness above and below it.
int commandHeight(const UiState& ui, const Appearance& appearance, float scale, int textHeight, int content) {
    return std::max(AppearanceCalls(appearance, ui).buttonHeight(textHeight, scale, ui.presentation().density), content + 2 * focusRingWidth(ui, appearance, scale));
}
// The box of a button-like component: the whole placement unless the component stacks error or conflict text below it.
Rect commandBox(const ComponentPaint& c, int indicator) {
    const auto& item = c.placement;
    const int lines = static_cast<int>(item.lines.size()), lineHeight = lines ? item.lines.front().bounds.h : 0;
    const int textHeight = lines * lineHeight;
    Rect box = item.bounds;
    box.h = std::min(box.h, commandHeight(c.ui, c.appearance, c.scale, textHeight, std::max(textHeight, indicator)));
    return box;
}
// The one place the lines of a message under a component are laid out: `text` wrapped to `width` pixels into `out`, the
// lines stacked from row `y` down and `inset` pixels in from the left. Returns the row below the last line.
int stackLines(ComponentLayout& c, std::vector<Line>& out, std::u16string_view text, int y, int inset, int width) {
    out = block(c.measure, text, c.placement.textSize, width);
    for (auto& line : out) { line.bounds.x += inset; line.bounds.y += y; }
    return y + heightOf(out);
}
// The source-conflict note under a component (a second line of text in the description lines), when there is a conflict.
int conflictLines(ComponentLayout& c, int y, bool conflict, int inset) {
    if (!conflict) return y;
    return stackLines(c, c.placement.descriptionLines, c.presentation().conflictSuffix, y, inset, std::max(1, c.width - 2 * inset));
}
// The error message under a component, when it is invalid. Text set in from the edges keeps at least one pixel of width;
// text across the whole width takes the width as given, even none. (A text field does not use this: its appearance decides the
// rectangle of its error text, so arrangeTextField wraps the message to that rectangle and anchors it there.)
int errorLines(ComponentLayout& c, int y, const ComponentSnapshot& semantics, int inset) {
    if (!semantics.invalid) return y;
    return stackLines(c, c.placement.errorLines, semantics.error, y, inset, inset > 0 ? std::max(1, c.width - 2 * inset) : c.width);
}
void paintErrors(ComponentPaint& c, const std::vector<Line>& lines, int pixels, Color color) {
    marked(c, PaintRole::errorText, [&] { for (const auto& line : lines) c.text(line.text, pixels, line.bounds.x, line.bounds.y, color); });
}
void paintLines(ComponentPaint& c, const std::vector<Line>& lines, int pixels, Color color) {
    for (const auto& line : lines) {
        if (line.segments.empty()) { c.text(line.text, pixels, line.bounds.x, line.bounds.y, color); continue; }
        drawSegments(line.segments, line.text, 0, static_cast<unsigned>(line.text.size()), [&](std::u16string_view piece, float x) {
            c.text(piece, pixels, line.bounds.x + static_cast<int>(std::floor(x)), line.bounds.y, color);  // a label floors, so a piece never starts past its place
        });
    }
}
bool plainKey(KeyPress key) { return !key.ctrl || !key.letter; }
bool Command::supportsState(ComponentState state) const { return supports(state, {S::normal, S::disabled}); }
ComponentHandle Command::handle(UiState& ui, const Component& c) const { return ui.typedHandle<ButtonHandle>(c); }
void Command::arrange(ComponentLayout& c) const {
    auto& p = c.placement;
    int line = c.measure.lineHeight(p.textSize);
    int w = std::min(c.width, commandWidth(c));
    int room = std::max(1, w - 2 * commandPadding(c));
    auto lines = wrapStyled(c.measure, commandTitle(c), p.textSize, room, {});
    int textHeight = static_cast<int>(lines.size()) * line;
    int h = commandHeight(c.ui, c.appearance, c.scale, textHeight, std::max(textHeight, indicatorPx(c.ui, c.appearance, c.scale)));
    p.bounds = {0, 0, w, h};
    int y = (h - textHeight) / 2;
    for (auto& text : lines) {
        int width = static_cast<int>(std::ceil(c.measure.measure(text, p.textSize).width));
        p.lines.push_back({{(w - width) / 2, y, width, line}, std::move(text)});
        y += line;
    }
}
void Command::paint(ComponentPaint& c) const {
    const auto& item = c.placement;
    auto p = c.palette();
    auto d = [&](int value) { return scaled(c.scale, value); };
    bool focused = c.focusVisible, enabled = c.semantics.enabled;
    const int radius = d(AppearanceCalls(c.appearance, c.ui).radius());
    const Color fill = enabled ? p.surface : p.background;
    const Rect box = commandBox(c, indicatorPx(c.ui, c.appearance, c.scale));
    const auto shape = focused ? c.focusRing(box, radius, fill, c.semantics.invalid)
                               : c.frame(box, radius, d(c.presentation().thin), enabled ? p.border : p.background, fill);
    if (c.hovered()) c.hover(shape.inner, shape.innerRadius);
    paintLines(c, item.lines, item.textSize, enabled ? p.text : p.muted);
}
int Command::naturalWidth(const ComponentLayout& c) const { return commandWidth(c); }
namespace {
template <class Fields> bool hasConfirmedWrite(const Fields& fields, const Component& c) {
    auto it = fields.find(c.id);
    return it != fields.end() && bool(it->second.confirmed);
}
}
// A label performs the text flow verbs it shares with text fields here, through the UiState entry points of its typed
// handle, so the same Status.
std::optional<Result> flowPerform(const PerformContext& c) {
    if (c.ref.item || !isFlowVerb(c.verb)) return std::nullopt;
    if (c.verb == Verb::setTextAlign) {
        if (auto align = std::get_if<TextAlign>(&c.argument)) return c.ui.setTextAlign(c.ref.id, *align);
    } else if (c.verb == Verb::setJustifyMethod) {
        if (auto method = std::get_if<JustifyMethod>(&c.argument)) return c.ui.setJustifyMethod(c.ref.id, *method);
    } else if (c.verb == Verb::setLineSpacing) {
        if (auto multiple = std::get_if<double>(&c.argument)) return c.ui.setLineSpacing(c.ref.id, *multiple);
    } else if (auto dip = std::get_if<int>(&c.argument)) return c.ui.setParagraphSpacing(c.ref.id, *dip);
    return c.invalidArgument();
}
namespace {
// Tabs and navigation lists share their pages: the candidate, the options with their error marks, the selected page's label.
void describePages(const UiState& ui, const Component& c, ComponentSnapshot& s) {
    auto& all = UiState::Internals::tabs(ui);
    auto it = all.find(c.id);
    if (it == all.end()) return;
    const auto& t = it->second;
    s.candidate = t.pages[t.candidate].value;
    for (std::size_t i = 0; i < t.pages.size(); ++i) {
        const auto& page = t.pages[i];
        bool invalid = false;
        for (const auto& member : page.members) {
            auto memberId = ui.layoutId(member);
            if (memberId) {
                auto& errors = UiState::Internals::errors(ui);
                auto error = errors.find(*memberId);
                if (error != errors.end() && !error->second.empty()) { invalid = true; break; }
            }
        }
        s.items.push_back({page.value, page.label, page.enabled, i == t.active, invalid});
        if (i == t.active) s.value = page.label;
    }
}
// A release over the page the press armed selects it: tabs and navigation lists share their pages.
Result pageRelease(UiState& ui, const PointerRelease& release) {
    auto& pages = UiState::Internals::tabs(ui).at(release.id).pages;
    if (!release.pressedOption || release.pressedOption != release.option || *release.option >= pages.size()) return {};
    return ui.activateTab(release.id, pages[*release.option].value);
}
class Label final : public ComponentType {
public:
    void retire(UiState& ui, const Id& id) const override { UiState::Internals::retire(ui, UiState::Internals::providers(ui), id); }
    void describe(const UiState&, const Component& c, ComponentSnapshot& s) const override {
        s.name = s.value; s.writingMode = c.writingMode; s.verticalDigits = c.verticalDigits;
    }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal}); }
    std::optional<std::u16string> displayText(const UiState& ui, const Component& c) const override {
        if (c.labelKind == LabelKind::error) {
            auto& errors = UiState::Internals::errors(ui);
            auto it = errors.find(c.target);
            return it == errors.end() ? std::u16string{} : it->second;
        }
        auto& providers = UiState::Internals::providers(ui);
        if (auto it = providers.find(c.id); it != providers.end()) return ui.readSource(it->second.read, "Label::displayText: read");
        return std::nullopt;
    }
    bool acceptsTextProvider() const override { return true; }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { out.push_back(Verb::setWritingMode); out.push_back(Verb::setVerticalDigits); }
        ComponentType::verbs(c, out);
        if (!c.item) flowVerbs(c, out);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (!c.ref.item && (c.verb == Verb::setWritingMode || c.verb == Verb::setVerticalDigits)) {
            if (auto result = c.ui.available(c.ref.id); !result) return result;  // hidden, or behind a modal dialog
            auto handle = c.ui.layoutHandle(c.ref.id);
            const auto& label = std::get<LabelHandle>(handle);
            if (c.verb == Verb::setWritingMode) {
                if (const auto* mode = std::get_if<WritingMode>(&c.argument)) return label.setWritingMode(*mode);
            } else if (const auto* digits = std::get_if<int>(&c.argument)) return label.setVerticalDigits(*digits);
            return Result{Status::invalidValue, {}};
        }
        return flowPerform(c);
    }
    std::string_view name() const override { return "label"; }
    Role role() const override { return Role::label; }
    bool supportsTextFlow() const override { return true; }
    bool admitsDistribute() const override { return true; }
    bool supportsVerticalWriting() const override { return true; }
    bool acceptsError() const override { return false; }
    bool needsName() const override { return false; }
    bool handlesKey(const UiState&, const Component&, KeyPress) const override { return false; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<LabelHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        if (c.control.writingMode == WritingMode::vertical) { arrangeVertical(c); return; }  // justify/distribute read as top there (verticalParams)
        if (c.settle) c.ui.clearVerticalScroll(c.control.id);
        auto flowed = flowedBlock(c.measure, c.ui.text(c.control.id), p.textSize, c.width, c.control, c.scale, drawnTextAlign(c.control, c.ui.presentation()));
        p.lines = std::move(flowed.lines);
        p.bounds = {0, 0, c.width, flowed.height};
    }
    // Columns of the given height from right to left; the box is as wide as its columns or the space offered,
    // and scrolls sideways (offset counted from the right edge) when the columns are wider.
    static void arrangeVertical(ComponentLayout& c) {
        auto& p = c.placement;
        p.vertical = true;
        const int em = std::max(1, p.textSize);
        const auto params = verticalParams(c.control, c.scale);
        const int pitch = std::max(1, static_cast<int>(std::lround(c.measure.lineHeight(em) * params.lineSpacing)));
        const int bar = scaled(c.scale, 10), gap = scaled(c.scale, 4);
        const auto text = c.ui.text(c.control.id);
        auto contentWidth = [&](const std::vector<VerticalColumn>& columns) {
            int width = 0;
            for (std::size_t i = 0; i < columns.size(); ++i) width += pitch + (columns[i].lastInParagraph && i + 1 < columns.size() ? params.paragraphSpacing : 0);
            return width;
        };
        auto columns = flowVertical(c.measure, text, em, c.control.verticalDigits, c.verticalHeight);
        int content = contentWidth(columns);
        const bool sideways = content > c.width;
        // A label that scrolls can take focus and is framed by the ring at the edge of its box: the columns, the bar and
        // the reading position all keep a ring's thickness from that edge (the same room is kept focused or not).
        const int ring = sideways ? focusRingWidth(c.ui, c.appearance, c.scale) : 0;
        const int barRoom = sideways ? bar + gap : 0;
        if (sideways && c.verticalHeight > 0) {  // the bar and the ring take some of the height: wrap again for the shorter columns
            columns = flowVertical(c.measure, text, em, c.control.verticalDigits, std::max(em, c.verticalHeight - barRoom - 2 * ring));
            content = contentWidth(columns);
        }
        int tallest = 0;
        for (const auto& column : columns) tallest = std::max(tallest, column.bounds.h);
        const int area = c.verticalHeight > 0 ? std::max(0, c.verticalHeight - barRoom - 2 * ring) : tallest;
        const int width = std::min(content, c.width), view = std::max(0, width - 2 * ring), maximum = std::max(0, content - view);
        auto& state = c.ui.verticalScroll(c.control.id);
        const int offset = std::clamp(state.offset, 0, maximum);
        if (c.settle) { state.offset = offset; c.ui.setVerticalScroll(c.control.id, maximum, pitch); }
        int cursor = content;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            auto& column = columns[i];
            cursor -= pitch;
            int slack = std::max(0, area - column.bounds.h);
            int top = params.align == VerticalParams::Align::center ? slack / 2 : params.align == VerticalParams::Align::bottom ? slack : 0;
            column.bounds = {cursor - (content - view) + offset + ring, top + ring, pitch, column.bounds.h};
            p.lines.push_back({column.bounds, text.substr(column.begin, column.end - column.begin)});
            if (column.lastInParagraph && i + 1 < columns.size()) cursor -= params.paragraphSpacing;
        }
        p.bounds = {0, 0, width, area + barRoom + 2 * ring};
        auto& v = p.columnLayout;
        v.em = em; v.pitch = pitch; v.extent = content; v.maximum = maximum; v.offset = offset;
        if (maximum > 0) {
            v.track = {ring, p.bounds.h - ring - bar, view, bar};
            int thumb = std::min(view, std::max(scaled(c.scale, 24), view * view / std::max(1, content)));
            v.thumb = {ring + (view - thumb) * (maximum - offset) / maximum, v.track.y, thumb, bar};
        }
        v.columns = std::move(columns);
    }
    static void paintVertical(ComponentPaint& c, Color color) {
        const auto& v = c.placement.columnLayout;
        const auto text = c.ui.text(c.placement.id);
        auto paint = [&] {
            for (const auto& column : v.columns) {
                if (column.bounds.x + column.bounds.w <= c.placement.clip.x || column.bounds.x >= c.placement.clip.x + c.placement.clip.w) continue;
                for (const auto& piece : column.pieces) {
                    Rect cell = piece.form == VerticalForm::sideways ? Rect{column.bounds.x, column.bounds.y + piece.y, v.pitch, piece.advance}
                                                                     : Rect{column.bounds.x + (v.pitch - v.em) / 2, column.bounds.y + piece.y, v.em, v.em};
                    c.verticalText(std::u16string_view(text).substr(piece.begin, piece.end - piece.begin), piece.form, v.em, cell, color);
                }
            }
        };
        if (c.semantics.labelKind == LabelKind::error) marked(c, PaintRole::errorText, paint); else paint();
    }
    void paint(ComponentPaint& c) const override {
        if (c.focusVisible) {  // a scrolling text: the ring frames its viewport, the text slides under the band, never over it
            const auto shape = c.focusRing(c.placement.clip, scaled(c.scale, AppearanceCalls(c.appearance, c.ui).radius()), c.backdrop(), c.semantics.invalid);
            c.clip(shape.inner);
        }
        if (c.placement.vertical) paintVertical(c, c.palette().text);
        else if (c.semantics.labelKind == LabelKind::error) paintErrors(c, c.placement.lines, c.placement.textSize, c.palette().text);
        else paintLines(c, c.placement.lines, c.placement.textSize, c.palette().text);
    }
    bool canFocus() const override { return false; }
    bool canTarget() const override { return true; }
    bool acceptsPointer() const override { return false; }
};
class Button final : public Command {
public:
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::executing}); }
    void describeAdmissions(const UiState&, const Component&, const ComponentSnapshot& s, std::vector<Admission>& out) const override { if (!s.executing) out.push_back(Admission::activate); }
    void describeNode(const UiState& ui, const Component& c, const ComponentSnapshot&, const NodeRef& ref, NodeSnapshot& n) const override {
        if (ref.item) return;
        for (const auto& binding : UiState::Internals::shortcuts(ui)) {
            if (binding.target != c.id) continue;
            const auto& chord = binding.chord;
            if (chord.ctrl) n.acceleratorKey += u"Ctrl+";
            if (chord.shift) n.acceleratorKey += u"Shift+";
            if (chord.letter) n.acceleratorKey += chord.letter;
            else {
                switch (chord.key) {
                case Key::enter: n.acceleratorKey += u"Enter"; break;
                case Key::space: n.acceleratorKey += u"Space"; break;
                case Key::left: n.acceleratorKey += u"Left"; break;
                case Key::right: n.acceleratorKey += u"Right"; break;
                case Key::up: n.acceleratorKey += u"Up"; break;
                case Key::down: n.acceleratorKey += u"Down"; break;
                case Key::home: n.acceleratorKey += u"Home"; break;
                case Key::end: n.acceleratorKey += u"End"; break;
                case Key::pageUp: n.acceleratorKey += u"PageUp"; break;
                case Key::pageDown: n.acceleratorKey += u"PageDown"; break;
                case Key::backspace: n.acceleratorKey += u"Backspace"; break;
                case Key::del: n.acceleratorKey += u"Delete"; break;
                default: break;
                }
            }
            break;
        }
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.ui.hasAction(c.control.id) && c.admits(Admission::activate)) out.push_back(Verb::invoke);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (c.verb == Verb::invoke) return c.ui.invoke(c.ref.id);
        return std::nullopt;
    }
    std::string_view name() const override { return "button"; }
    Role role() const override { return Role::button; }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override { return plainKey(key) && (key.key == Key::enter || key.key == Key::space); }
    Result keyDown(UiState& ui, KeyPress key) const override { return commandKeyDown(ui, key); }
    void pointerDown(UiState& ui, const Component&, std::optional<std::size_t>) const override { commandPointerDown(ui); }
};
class Slider final : public ComponentType {
public:
    void retire(UiState& ui, const Id& id) const override { UiState::Internals::retire(ui, UiState::Internals::numerics(ui), id); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::error, S::conflict}); }
    std::optional<std::u16string> displayText(const UiState& ui, const Component& c) const override {
        auto& numerics = UiState::Internals::numerics(ui);
        if (auto it = numerics.find(c.id); it != numerics.end()) return numberText(it->second.value);
        return std::nullopt;
    }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override {
        auto& numerics = UiState::Internals::numerics(ui);
        auto it = numerics.find(c.id);
        if (it == numerics.end()) return;
        s.sourceConflict = diverged(it->second.connected, it->second.origin, it->second.sourceValue, it->second.value);
        s.range = it->second.policy.range; s.numericValue = it->second.value;
    }
    void describeAdmissions(const UiState& ui, const Component& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        auto& numerics = UiState::Internals::numerics(ui);
        auto it = numerics.find(c.id);
        if (it != numerics.end() && !c.readOnly && it->second.writable()) out.push_back(Admission::edit);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.admits(Admission::edit)) out.push_back(Verb::setValue);
    }
    bool confirmPending(const UiState& ui, const Component& c) const override { return hasConfirmedWrite(UiState::Internals::numerics(ui), c); }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (c.verb == Verb::setValue) {
            if (auto value = std::get_if<int>(&c.argument)) return std::get<SliderHandle>(c.ui.layoutHandle(c.ref.id)).setValue(*value);
            return c.invalidArgument();
        }
        return std::nullopt;
    }
    std::string_view name() const override { return "slider"; }
    Role role() const override { return Role::slider; }
    bool requiresTypedCreation() const override { return true; }
    bool beginValueDrag(UiState& ui, const Placement& p, int x, float scale) const override { ui.sliderPointerDown(p.id, x, p.sliderTrack, scale); return true; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<SliderHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        auto semantics = *c.ui.describe(c.control.id);
        // The ring frames the title and the track, so both keep a ring's thickness from its edge; the track also leaves room
        // for the enlarged thumb at its ends. All of it is reserved whether or not the slider is focused.
        const int ring = focusRingWidth(c.ui, c.appearance, c.scale);
        const int thumb = scaled(c.scale, AppearanceCalls(c.appearance, c.ui).componentPresentation().bodySpacing);
        int line = c.measure.lineHeight(p.textSize), trackHeight = scaled(c.scale, c.presentation().sliderHeight);
        const int pad = std::max(scaled(c.scale, c.presentation().sliderPad), ring + (thumb + 1) / 2);
        auto title = semantics.name + u": " + semantics.value + (semantics.enabled ? u"" : c.presentation().disabledSuffix);
        if (semantics.sourceConflict) title += c.presentation().conflictSuffix;
        p.lines = block(c.measure, title, p.textSize, std::max(1, c.width - 2 * ring));
        for (auto& l : p.lines) { l.bounds.x += ring; l.bounds.y += ring; }
        int y = ring + heightOf(p.lines) + scaled(c.scale, c.presentation().gapSmall);
        p.sliderTrack = {pad, y, std::max(1, c.width - 2 * pad), trackHeight};
        y += trackHeight + ring;
        y = errorLines(c, y, semantics);
        p.bounds = {0, 0, c.width, std::max(y, line)};
    }
    void paint(ComponentPaint& c) const override {
        const auto& item = c.placement; auto palette = c.palette();
        if (c.focusVisible) {  // the ring frames the title and the track; error text stays outside it
            const int ring = focusRingWidth(c.ui, c.appearance, c.scale);
            c.focusRing({item.bounds.x, item.bounds.y, item.bounds.w, item.sliderTrack.y + item.sliderTrack.h + ring - item.bounds.y},
                         scaled(c.scale, AppearanceCalls(c.appearance, c.ui).radius()), c.backdrop(), c.semantics.invalid);
        }
        paintLines(c, item.lines, item.textSize, c.semantics.enabled ? palette.text : palette.muted);
        paintErrors(c, item.errorLines, item.textSize, palette.error);
        auto track = item.sliderTrack; int thickness = scaled(c.scale, c.presentation().focus);
        c.fill({track.x, track.y + track.h / 2 - thickness / 2, track.w, thickness}, c.semantics.enabled ? palette.outline : palette.border);
        if (c.semantics.range && c.semantics.numericValue) {
            const auto range = *c.semantics.range;
            double ratio = (static_cast<double>(*c.semantics.numericValue) - range.minimum) /
                           (static_cast<double>(range.maximum) - range.minimum);
            int x = track.x + static_cast<int>(std::lround(track.w * ratio));
            // While the pointer holds the thumb it sits under the pointer (kept on the current track);
            // the value is still the snapped one. Releasing or interrupting the drag slides it back to the
            // tick, and a value change from the user's own input slides it to the new tick (#75).
            if (const auto animated = c.ui.sliderAnimatedRatio(item.id)) x = track.x + static_cast<int>(std::lround(track.w * *animated));
            else if (const auto held = c.ui.sliderHeldX(item.id)) x = std::clamp(*held, track.x, track.x + track.w);
            int size = scaled(c.scale, c.focusVisible ? AppearanceCalls(c.appearance, c.ui).componentPresentation().bodySpacing : AppearanceCalls(c.appearance, c.ui).componentPresentation().rowPadding);
            Rect thumb{x - size / 2, track.y + (track.h - size) / 2, size, size};
            c.rounded(thumb, size / 2, c.semantics.enabled ? palette.accent : palette.muted);
            if (c.hovered()) c.hover(thumb, size / 2);  // anywhere on the slider marks the thumb
        }
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override { return plainKey(key) && arrowKey(key.key); }
    Result keyDown(UiState& ui, KeyPress key) const override {
        UiState::OperationScope operation(&ui);
        const Id id = ui.focused();
        auto& f = UiState::Internals::numerics(ui).at(id);
        const long long lo = f.policy.range.minimum, hi = f.policy.range.maximum, step = f.policy.range.step,
                        value = f.value;
        long long target = value;
        switch (key.key) {
        case Key::home: target = lo; break;
        case Key::end: target = hi; break;
        case Key::right: case Key::up:
            if (value < hi) target = std::min(hi, lo + ((value - lo) / step + 1) * step);
            break;
        case Key::left: case Key::down:
            if (value > lo) target = lo + ((value - lo - 1) / step) * step;
            break;
        default: return {};
        }
        const double from = UiState::Internals::sliderDisplayRatio(ui, id);
        auto result = ui.sliderSetValue(id, static_cast<int>(target));
        UiState::Internals::sliderStartedMoving(ui, id, from, static_cast<int>(value));
        return result;
    }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override { ui.armPointer(c.id, option); }
    Result pointerUp(UiState&, const PointerRelease&) const override { return {}; }
};
class DrawingArea final : public ComponentType {
public:
    std::string_view name() const override { return "drawingArea"; }
    Role role() const override { return Role::drawingArea; }
    bool acceptsContextMenu() const override { return false; }
    bool handlesKey(const UiState&, const Component&, KeyPress) const override { return false; }
    void describe(const UiState&, const Component&, ComponentSnapshot& snapshot) const override {
        snapshot.value.clear();
        snapshot.readOnly = false;
    }
    bool requiresTypedCreation() const override { return true; }
    bool canFocus() const override { return false; }
    bool acceptsPointer() const override { return false; }
    bool acceptsError() const override { return false; }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled}); }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<DrawingAreaHandle>(c); }
    void retire(UiState& ui, const Id& id) const override { UiState::Internals::drawings(ui).erase(id); }
    void arrange(ComponentLayout& c) const override {
        c.placement.bounds = {0, 0, c.width, c.drawingHeight};
    }
    void paint(ComponentPaint& c) const override {
        const auto& area = UiState::Internals::drawings(c.ui).at(c.placement.id);
        auto translate = [&](Rect rect) {
            rect.x += c.placement.bounds.x;
            rect.y += c.placement.bounds.y;
            return rect;
        };
        for (const auto& primitive : area.primitives) {
            const auto rect = translate(primitive.clip);
            c.clip(rect);
            if (primitive.text) {
                const auto& layout = *primitive.text;
                const double x = c.placement.bounds.x + layout.x;
                double y = c.placement.bounds.y + layout.y;
                if (x + layout.width + layout.pixels < rect.x) continue;
                for (const auto& line : layout.lines) {
                    if (y >= double(rect.y) + rect.h) break;
                    if (y + layout.lineHeight > rect.y)
                        c.drawingTextLine(line, layout.pixels, layout.face,
                            static_cast<int>(x), static_cast<int>(y), primitive.color, primitive.opacity, rect);
                    y += layout.lineHeight;
                }
            } else {
                c.overlay(translate(primitive.rect), primitive.radius, primitive.color, primitive.opacity);
            }
        }
    }
};
class Tabs final : public ComponentType {
public:
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected, S::candidate, S::error}); }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override { describePages(ui, c, s); }
    void describeAdmissions(const UiState&, const Component&, const ComponentSnapshot& s, std::vector<Admission>& out) const override { if (!s.executing) out.push_back(Admission::activate); }
    void describeNode(const UiState&, const Component&, const ComponentSnapshot&, const NodeRef&, NodeSnapshot& n) const override { n.selectionRequired = true; }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { ComponentType::verbs(c, out); return; }
        if (c.admits(Admission::focus) || c.admits(Admission::select)) out.push_back(Verb::select);
        if (c.admits(Admission::focus)) out.push_back(Verb::focus);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (c.ref.item && c.verb == Verb::select) return std::get<TabsHandle>(c.ui.layoutHandle(c.ref.id)).activate(*c.ref.item);
        if (c.ref.item && c.verb == Verb::focus) return std::get<TabsHandle>(c.ui.layoutHandle(c.ref.id)).focus(*c.ref.item);
        return std::nullopt;
    }
    std::string_view name() const override { return "tabs"; }
    Role role() const override { return Role::tabs; }
    std::optional<Role> itemRole() const override { return Role::tabItem; }
    bool requiresTypedCreation() const override { return true; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<TabsHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto semantics = *c.ui.describe(c.control.id);
        // A tab is tall enough for its ring, and its label starts a ring's thickness from the edge, focused or not.
        const int ring = focusRingWidth(c.ui, c.appearance, c.scale), textX = std::max(scaled(c.scale, c.presentation().gapSmall), ring);
        const int lineHeight = c.measure.lineHeight(c.placement.textSize);
        int height = std::max(AppearanceCalls(c.appearance, c.ui).buttonHeight(lineHeight, c.scale, c.ui.presentation().density), lineHeight + 2 * ring);
        c.placement.labelLines = block(c.measure, semantics.name, c.placement.textSize, c.width);
        int top = heightOf(c.placement.labelLines);
        if (top) top += scaled(c.scale, c.presentation().gapSmall);
        int count = static_cast<int>(semantics.items.size());
        for (int i = 0; i < count; ++i) {
            int left = c.width * i / count, right = c.width * (i + 1) / count;
            c.placement.options.push_back({left, top, right - left, height});
            const auto& option = semantics.items[static_cast<std::size_t>(i)];
            std::u16string prefix = option.invalid ? c.presentation().invalidTabMarker : u"";
            if (!option.enabled) prefix += c.presentation().disabledTabMarker;
            auto label = option.label;
            const int room = roomAfter(right - left, scaled(c.scale, c.presentation().gap), textX, scaled(c.scale, c.presentation().gapSmall));
            while (!label.empty() && c.measure.measure(prefix + label, c.placement.textSize).width > room) {
                if (label.back() >= 0xdc00 && label.back() <= 0xdfff && label.size() > 1) label.pop_back();
                label.pop_back();
            }
            label = prefix + label;
            c.placement.lines.push_back({{left + textX, top + (height - c.measure.lineHeight(c.placement.textSize)) / 2,
                                         room, height}, std::move(label)});
        }
        c.placement.bounds = {0, 0, c.width, top + height};
    }
    void paint(ComponentPaint& c) const override {
        auto palette = c.palette();
        paintLines(c, c.placement.labelLines, c.placement.textSize, palette.text);
        for (std::size_t i = 0; i < c.placement.options.size(); ++i) {
            const auto& option = c.semantics.items[i]; auto rect = c.placement.options[i];
            // The ring frames the candidate tab; the tab keeps its fill, and the selected tab its underline, inside the ring.
            const Color tabFill = option.selected ? palette.selection : palette.surface;
            ComponentPaint::RingShape shape{rect, 0, 0};
            const bool framed = c.focusVisible && c.semantics.candidate && *c.semantics.candidate == option.value;
            if (framed) shape = c.focusRing(rect, scaled(c.scale, AppearanceCalls(c.appearance, c.ui).radius()), tabFill, c.semantics.invalid);
            marked(c, option.selected ? PaintRole::selection : PaintRole::content, [&] { if (framed) c.rounded(shape.inner, shape.innerRadius, tabFill); else c.fill(rect, tabFill); });
            if (c.hovered(option.value)) c.hover(shape.inner, shape.innerRadius);
            if (option.selected) {
                const int thickness = scaled(c.scale, c.presentation().focus);
                marked(c, PaintRole::selection, [&] { c.fill({shape.inner.x, shape.inner.y + shape.inner.h - thickness, shape.inner.w, thickness}, palette.accent); });
            }
            const auto& line = c.placement.lines[i];
            marked(c, option.invalid ? PaintRole::errorText : PaintRole::content, [&] { c.text(line.text, c.placement.textSize, line.bounds.x, line.bounds.y, option.enabled ? palette.text : palette.muted); });
        }
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override {
        return plainKey(key) && (key.key == Key::enter || key.key == Key::space || key.key == Key::left || key.key == Key::right);
    }
    Result keyDown(UiState& ui, KeyPress key) const override {
        UiState::OperationScope operation(&ui);
        auto& t = UiState::Internals::tabs(ui).at(ui.focused());
        if (key.key == Key::left || key.key == Key::right) {
            int dir = key.key == Key::left ? -1 : 1;
            int i = static_cast<int>(t.candidate);
            for (std::size_t n = 0; n < t.pages.size(); ++n) {
                i = (i + dir + static_cast<int>(t.pages.size())) % static_cast<int>(t.pages.size());
                if (t.pages[static_cast<std::size_t>(i)].enabled) { t.candidate = static_cast<std::size_t>(i); break; }
            }
            ui.invalidate();
            return {};
        }
        return commandKeyDown(ui, key);
    }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override { ui.armPointer(c.id, option); }
    Result pointerUp(UiState& ui, const PointerRelease& release) const override { return pageRelease(ui, release); }
};
class NavigationList final : public ComponentType {
public:
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::selected}); }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override { describePages(ui, c, s); }
    void describeNode(const UiState&, const Component&, const ComponentSnapshot&, const NodeRef&, NodeSnapshot& n) const override { n.selectionRequired = true; }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { ComponentType::verbs(c, out); return; }
        if (c.admits(Admission::focus) || c.admits(Admission::select)) out.push_back(Verb::select);
        if (c.admits(Admission::focus)) out.push_back(Verb::focus);
        if (c.ui.hasMenu(c.control) && !c.ui.rendererFailed()) out.push_back(Verb::contextMenu);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (c.ref.item && c.verb == Verb::select) return std::get<NavigationListHandle>(c.ui.layoutHandle(c.ref.id)).select(*c.ref.item);
        if (c.ref.item && c.verb == Verb::focus) return std::get<NavigationListHandle>(c.ui.layoutHandle(c.ref.id)).focus(*c.ref.item);
        return std::nullopt;
    }
    std::string_view name() const override { return "navigation_list"; }
    Role role() const override { return Role::list; }
    std::optional<Role> itemRole() const override { return Role::listItem; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<NavigationListHandle>(c); }
    int naturalWidth(const ComponentLayout& c) const override {
        auto semantic = c.ui.describe(c.control.id);
        int width = 0;
        for (const auto& option : semantic->items) width = std::max(width, static_cast<int>(c.measure.measure(option.label, c.placement.textSize).width));
        return std::max(scaled(c.scale, 160), width + scaled(c.scale, 48));
    }
    void arrange(ComponentLayout& c) const override {
        auto semantic = *c.ui.describe(c.control.id);
        int line = c.measure.lineHeight(c.placement.textSize);
        bool material = AppearanceCalls(c.appearance, c.ui).name() == "Material-inspired";
        int padding = material ? 32 : 16;
        if (c.ui.presentation().density == Density::compact) padding /= 2;
        int height = std::max({scaled(c.scale, 24), line + scaled(c.scale, padding), line + 2 * focusRingWidth(c.ui, c.appearance, c.scale)});
        for (std::size_t i = 0; i < semantic.items.size(); ++i) {
            int y = static_cast<int>(i) * height;
            c.placement.options.push_back({0, y, c.width, height});
            auto label = semantic.items[i].label;
            if (!semantic.items[i].enabled) label += u" (disabled)";
            c.placement.lines.push_back({{scaled(c.scale, 16), y + (height-line)/2, c.width-scaled(c.scale, 32), line}, std::move(label)});
        }
        c.placement.bounds = {0, 0, c.width, height * static_cast<int>(semantic.items.size())};
    }
    void paint(ComponentPaint& c) const override {
        auto palette = c.palette();
        bool material = AppearanceCalls(c.appearance, c.ui).name() == "Material-inspired";
        c.fill(c.placement.bounds, material ? palette.surface : palette.panel);
        if (!material) c.fill({c.placement.bounds.x+c.placement.bounds.w-scaled(c.scale,1), c.placement.bounds.y, scaled(c.scale,1), c.placement.bounds.h}, palette.border);
        for (std::size_t i=0; i<c.placement.options.size(); ++i) {
            const auto& option = c.semantics.items[i]; auto rect = c.placement.options[i];
            const int radius = material ? rect.h / 2 : scaled(c.scale, 6);
            ComponentPaint::RingShape shape{rect, radius, radius};
            // Programmatic focus can frame a page without selecting it.
            if (c.focusVisible && c.semantics.candidate == option.value)
                shape = c.focusRing(rect, radius, material ? palette.surface : palette.panel, c.semantics.invalid);
            if (option.selected) {
                marked(c, PaintRole::selection, [&] {
                    c.rounded(shape.inner, shape.innerRadius, palette.selection);
                    if (!material) c.fill({shape.inner.x, shape.inner.y, scaled(c.scale, 3), shape.inner.h}, palette.accent);
                });
            }
            if (c.hovered(option.value)) c.hover(shape.inner, shape.innerRadius);
            const auto& line = c.placement.lines[i];
            c.text(line.text, c.placement.textSize, line.bounds.x, line.bounds.y, option.enabled && c.semantics.enabled ? palette.text : palette.muted);
        }
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override {
        return plainKey(key) && (key.key == Key::up || key.key == Key::down || key.key == Key::home || key.key == Key::end);
    }
    Result keyDown(UiState& ui, KeyPress key) const override {
        UiState::OperationScope operation(&ui);
        if (auto r = ui.available(ui.focused()); !r) return r;
        auto& t = UiState::Internals::tabs(ui).at(ui.focused());
        int index = static_cast<int>(t.candidate), last = static_cast<int>(t.pages.size()) - 1;
        if (key.key == Key::home) index = -1;
        else if (key.key == Key::end) index = last + 1;
        else if (key.key != Key::up && key.key != Key::down) return {};
        int direction = key.key == Key::up || key.key == Key::end ? -1 : 1;
        for (index += direction; index >= 0 && index <= last; index += direction)
            if (t.pages[static_cast<std::size_t>(index)].enabled) return ui.activateTab(ui.focused(), t.pages[static_cast<std::size_t>(index)].value);
        return {};
    }
    bool ignoresPress(const UiState& ui, const Component& c, std::optional<std::size_t> option) const override {
        if (!option) return false;
        const auto& pages = UiState::Internals::tabs(ui).at(c.id).pages;
        return *option >= pages.size() || !pages[*option].enabled;
    }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override { ui.armPointer(c.id, option); }
    Result pointerUp(UiState& ui, const PointerRelease& release) const override { return pageRelease(ui, release); }
};
NavigationList navigationList;
Tabs tabs;
DrawingArea drawingArea;
Slider slider;
Label label;
Button button;
Command command;
const std::map<ComponentKind, const ComponentType*>& types() {
    static const std::map<ComponentKind, const ComponentType*> registry{
        {ComponentKind::drawingArea, &drawingArea}, {ComponentKind::label, &label}, {ComponentKind::textField, &textFieldType()}, {ComponentKind::button, &button},
        {ComponentKind::checkbox, &checkboxType()}, {ComponentKind::radioGroup, &radioGroupType()}, {ComponentKind::slider, &slider}, {ComponentKind::dropdown, &dropdownType()}, {ComponentKind::list, &listType()}, {ComponentKind::tabs, &tabs}, {ComponentKind::progress, &progressType()}, {ComponentKind::navigationList, &navigationList}};
    return registry;
}
// Test registrations belong to the thread owning their UI. Built-in lookups remain immutable
// and can be used concurrently by independent UI environments.
std::map<ComponentKind, const ComponentType*>& testTypes() {
    thread_local std::map<ComponentKind, const ComponentType*> registry;
    return registry;
}
}
int focusRingWidth(const UiState& ui, const Appearance& appearance, float scale) {
    const auto& settings = ui.presentation();
    return scaled(scale, settings.focusRingWidth.value_or(AppearanceCalls(appearance, ui).componentPresentation(settings.density).focus));
}
int ComponentPaint::ringRadius(int own) const {
    const auto& radius = ui.presentation().focusRingRadius;
    return radius ? static_cast<int>(std::lround(*radius * scale)) : own;
}
Color ComponentPaint::backdrop() const { return placement.dialog ? palette().surface : palette().background; }
ComponentPaint::RingShape ComponentPaint::ringShape(Rect outer, int radius, int width) {
    RingShape shape;
    shape.outerRadius = std::clamp(radius, 0, std::max(0, std::min(outer.w, outer.h) / 2));  // a radius that is too large is a capsule
    shape.inner = {outer.x + width, outer.y + width, std::max(0, outer.w - 2 * width), std::max(0, outer.h - 2 * width)};
    shape.innerRadius = std::max(0, shape.outerRadius - width);
    return shape;
}
ComponentPaint::RingShape ComponentPaint::frame(Rect outer, int radius, int width, Color edge, Color fill, PaintRole frameRole) {
    const auto shape = ringShape(outer, radius, width);
    marked(*this, frameRole, [&] { rounded(outer, shape.outerRadius, edge); });
    rounded(shape.inner, shape.innerRadius, fill);
    return shape;
}
ComponentPaint::RingShape ComponentPaint::focusRing(Rect outer, int ownRadius, Color fill, bool invalid) {
    const auto shape = ringShape(outer, ringRadius(ownRadius), focusRingWidth(ui, appearance, scale));
    const auto marks = invalid ? PaintRole::focusIndicator | PaintRole::errorIndicator : PaintRole::focusIndicator;
    marked(*this, marks, [&] {
        rounded(outer, shape.outerRadius, invalid ? palette().error : palette().focusColor());
        rounded(shape.inner, shape.innerRadius, fill);
    });
    return shape;
}
Result commandKeyDown(UiState& ui, KeyPress key) {
    UiState::OperationScope operation(&ui);
    if (key.repeat) return {};
    if (key.key == Key::enter) return ui.invoke(ui.focused());
    if (key.key == Key::space) ui.armKey(ui.focused());
    return {};
}
void commandPointerDown(UiState& ui) {
    UiState::OperationScope operation(&ui);
    ui.armPointer(ui.focused());
}
bool VerbContext::admits(Admission admission) const {
    return std::find(admissions.begin(), admissions.end(), admission) != admissions.end();
}
Result ComponentType::pointerUp(UiState& ui, const PointerRelease& release) const { return ui.invoke(release.id); }
void ComponentType::verbs(const VerbContext& c, std::vector<Verb>& out) const {
    if (c.item) return;
    if (c.ui.hasMenu(c.control) && !c.ui.rendererFailed()) out.push_back(Verb::contextMenu);
    if (c.admits(Admission::focus)) out.push_back(Verb::focus);
}
const ComponentType* findComponentType(ComponentKind kind) {
    auto test = testTypes().find(kind);
    if (test != testTypes().end()) return test->second;
    auto it = types().find(kind);
    return it == types().end() ? nullptr : it->second;
}
const ComponentType& componentType(ComponentKind kind) {
    if (const auto* type = findComponentType(kind)) return *type;
    throw std::invalid_argument("Unknown component type");
}
ScopedComponentType::ScopedComponentType(ComponentKind kind, const ComponentType& type)
    : registry_(testTypes()), kind_(kind) {
    if (types().contains(kind) || !registry_.emplace(kind, &type).second)
        throw std::invalid_argument("Component type already registered");
}
ScopedComponentType::~ScopedComponentType() { registry_.erase(kind_); }
}
