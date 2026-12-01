#pragma once
// B01-B03 minimal layout: column/row, grid and nested scroll regions, measured through a host
// text backend. The same inputs give the same frame, which the host both draws and hit-tests,
// so measurement, painting and pointer targets cannot disagree. arrange settles view state as it
// goes: it clamps the scroll offset and each text field's display offset before placing anything.
#include "isoduo/appearance.hpp"
#include "isoduo/core.hpp"
#include <initializer_list>
#include <thread>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace isoduo {
// Caret stops for one shaped line, in physical pixels. Drawing and hit-testing share it.
struct TextRun {
    std::vector<std::pair<unsigned, float>> stops;  // UTF-16 offset -> x, ascending, starts {0, 0}
    float width = 0;
    float x(unsigned offset) const;    // x of the last stop at or before offset
    unsigned hit(float x) const;       // nearest stop
    unsigned cell(float x) const;      // the last stop at or before x: the character whose cell holds x
};
// The weight and slant of a run of text; they change advances (a bold face is wider). Color and underline never do.
struct FontStyle {
    bool bold = false, italic = false;
    bool operator==(const FontStyle&) const = default;
};
namespace detail { class LayoutMeasure; class ShapedMeasure; }
class TextMeasure {
public:
    virtual ~TextMeasure() = default;
    // Direct calls return failed if measurement throws. During arrange, a custom measurement
    // exception returns an empty failed frame and stops the affected UI.
    [[nodiscard]] Query<TextRun> measure(std::u16string_view text, int pixels) noexcept;
    [[nodiscard]] Query<TextRun> measure(std::u16string_view text, int pixels, FontStyle style) noexcept;
    [[nodiscard]] Query<TextRun> measureApart(std::u16string_view text, int pixels, FontStyle style) noexcept;
    [[nodiscard]] Query<int> lineHeight(int pixels) noexcept;
protected:
    TextMeasure() = default;
    virtual TextRun measureText(std::u16string_view text, int pixels) = 0;
    // A backend that cannot tell the styles apart keeps the default.
    virtual TextRun measureStyledText(std::u16string_view text, int pixels, FontStyle) { return measureText(text, pixels); }
    // The same line shaped for letters that will be drawn apart (per-character justification): optional ligatures
    // (liga, clig) are off so every character is its own cluster, kerning and the font's spacing stay on. A backend
    // without ligatures keeps the default.
    virtual TextRun measureTextApart(std::u16string_view text, int pixels, FontStyle style) { return measureStyledText(text, pixels, style); }
    virtual int measureLineHeight(int pixels) = 0;
private:
    friend class detail::LayoutMeasure;
    friend class detail::ShapedMeasure;
    explicit TextMeasure(bool framework) noexcept : framework_(framework) {}
    bool framework_ = false;
};
// Breaks at '\n' and before the first character that would overflow width (CJK-friendly).
// Standalone wrapping returns failed without partial lines if allocation or measurement fails.
[[nodiscard]] Query<std::vector<std::u16string>> wrap(TextMeasure& measure, std::u16string_view text, int pixels, int width) noexcept;

// A wrapped piece of text; soft means the next piece continues the same paragraph (no LF between them).
struct WrappedLine { std::u16string text; bool soft = false; };
[[nodiscard]] Query<std::vector<WrappedLine>> wrapMarked(TextMeasure& measure, std::u16string_view text, int pixels, int width) noexcept;

// A justified or distributed line is drawn in pieces, each at its own x: offsets are UTF-16 offsets
// relative to the start of the line, x is physical pixels from the line's start (the start the line's
// alignment gives it: the left edge of the box or text area). A line drawn as one piece has none (#84).
struct TextSegment { unsigned begin = 0, end = 0; float x = 0, width = 0; };  // width: the piece's own advance (no added gap)
// One display line of a multi-line text field: a hard line (it ends at an LF) or one wrapped piece of it.
// Offsets are UTF-16 offsets into the visible text (an IME composition included).
struct TextFieldLine {
    unsigned begin = 0, end = 0;  // end excludes the LF that ends a hard line
    bool soft = false;            // wrapped: the next line continues it, and next.begin == end
    TextRun run;                  // caret stops for this line alone; x is 0 at the text's own left edge. A justified line's stops include the added width
    std::vector<TextSegment> segments;  // #84: a justified line's pieces (x from the shift); empty = draw the whole line in one go
    float shift = 0;             // where the text starts, from the text area's left edge: its alignment (#80)
    int top = 0;                  // top of the line's row from the first line's, physical pixels (#80)
    // Rich text fields: the line cut into runs of one style, in order and covering [0, end - begin). Offsets are
    // relative to begin; x is each run's left edge from the TEXT AREA's left edge, the line's alignment shift
    // included (where the run is drawn); the run's stops continue across runs.
    struct Piece { unsigned begin = 0, end = 0; TextStyle style; float x = 0, width = 0; };
    std::vector<Piece> pieces;
};
// The settled multi-line geometry of one text field. Core keeps a copy for the cursor keys, so drawing,
// hit testing, navigation and the IME all read the same lines.
struct TextFieldView {
    std::vector<TextFieldLine> lines;  // every display line, never empty once laid out
    unsigned first = 0;            // index of the first visible line: the scroll position
    unsigned visible = 0;          // configured height in lines
    int lineHeight = 0;           // physical pixels: the font's line height, what a glyph run occupies
    int rowHeight = 0;            // physical pixels: one line's row, lineHeight times the line spacing (#80)
    bool upstream = false;         // a caret on a wrap point is drawn at the end of the line above
    Rect text, track, thumb;       // frame coordinates; thumb is empty while everything fits
    // The line holding a caret offset; a wrap point belongs to the next line unless upstream.
    unsigned lineOf(unsigned offset) const;
    // Nearest caret stop in a line for an x relative to the line start. The flag reports an offset
    // that is the end of a wrapped line, which must be drawn upstream to stay on that line.
    std::pair<unsigned, bool> hitInLine(unsigned line, float x) const;
    // x relative to the text area's left edge, alignment shift included (hitInLine takes the same).
    float xInLine(unsigned line, unsigned offset) const;
    // The character whose cell holds an x relative to the text area's left edge (alignment shift included, like
    // hitInLine): what a double or triple click selects. Right of a wrapped line it is that line's last character.
    unsigned cellInLine(unsigned line, float x) const;
    // Frame y of the top of a line's row. A line outside the visible window is placed as if the lines
    // were laid out continuously (it is not drawn there).
    int rowY(unsigned line) const { return rowY(line, first); }
    int rowY(unsigned line, unsigned firstLine) const;  // as if firstLine were the first visible one
    // The visible line a frame y falls in: the last one whose row starts at or above y (the space after a
    // paragraph belongs to the row above); above the window it is the first, below it the last visible one.
    unsigned lineAt(int y) const { return lineAt(y, first); }
    unsigned lineAt(int y, unsigned firstLine) const;
};
// Wraps like wrap() and measures each resulting line, keeping UTF-16 offsets.
// With spans (a rich text field's styled runs, offsets into text) every run is measured in its own style, so
// wrapping and caret stops follow the real widths of bold and italic text.
[[nodiscard]] Query<std::vector<TextFieldLine>> wrapLines(TextMeasure& measure, std::u16string_view text, int pixels, int width,
                                                         const std::vector<StyleSpan>* spans = nullptr) noexcept;

struct ScrollState {
    int offset = 0; // physical pixels, clamped by every arrange
    int textSize = 0;
    std::string anchorId;
    std::string anchorItem;
};

namespace layout {
struct Node {
    enum class Kind { component, column, row, grid, scroll, stack, pinned, modal } kind = Kind::column;
    ComponentHandle component;   // component: non-owning typed reference
    DialogHandle dialog;
    std::vector<DialogHandle> dialogs;
    int textSize = 0;   // component: label size override in DIP, 0 = appearance default
    int gap = 0;         // DIP between children
    int padding = 0;     // DIP around children
    int minColumn = 0;  // grid: as many columns as fit at this width, at least one
    ScrollState* scrollState = nullptr; // bounded nested viewport: caller keeps this state alive
    int scrollHeight = 0; // viewport height in DIP; 0 fills the available space
    bool scrollableText = false; // a single label may receive focus when it overflows
    int drawingHeight = 0;
    int verticalHeight = 0;      // component: height in DIP of a vertical-writing label; 0 = columns never wrap
    std::vector<Node> children;
    std::u16string_view validationError = {}; // diagnostic text for an invalid argument to a layout builder
    Status status = Status::ok;  // failed if building this subtree could not complete
};
// Builder allocation failure is recorded in Node::status and propagates through composition.
// Passing a failed tree to arrange() returns an empty failed Frame and stops that Ui.
Node component(const ComponentHandle& component, int textSize = 0) noexcept;
Node component(ComponentHandle&& component, int textSize = 0) noexcept;
template<class Handle> requires std::is_constructible_v<ComponentHandle, const Handle&>
Node component(const Handle& handle, int textSize = 0) noexcept try {
    return component(ComponentHandle{handle}, textSize);
} catch (...) {
    Node failure;
    failure.status = Status::failed;
    return failure;
}
Node column(std::vector<Node>&& children, int gap = 12, int padding = 0) noexcept;
Node column(std::span<const Node> children, int gap = 12, int padding = 0) noexcept;
inline Node column(std::initializer_list<Node> children, int gap = 12, int padding = 0) noexcept {
    return column(std::span<const Node>(children.begin(), children.size()), gap, padding);
}
// Buttons keep natural width, others share the rest.
Node row(std::vector<Node>&& children, int gap = 12) noexcept;
Node row(std::span<const Node> children, int gap = 12) noexcept;
inline Node row(std::initializer_list<Node> children, int gap = 12) noexcept {
    return row(std::span<const Node>(children.begin(), children.size()), gap);
}
Node grid(std::vector<Node>&& children, int minColumn, int gap = 16) noexcept;
Node grid(std::span<const Node> children, int minColumn, int gap = 16) noexcept;
inline Node grid(std::initializer_list<Node> children, int minColumn, int gap = 16) noexcept {
    return grid(std::span<const Node>(children.begin(), children.size()), minColumn, gap);
}
// Fills available space, using arrange's scroll state.
Node scroll(Node&& child) noexcept;
Node scroll(const Node& child) noexcept;
// A bounded viewport requires a positive height in DIP. These builders record invalid heights for arrange().
Node scroll(Node&& child, ScrollState& state, int height) noexcept;
Node scroll(const Node& child, ScrollState& state, int height) noexcept;
Node scrollText(const LabelHandle& label, ScrollState& state, int height) noexcept;
Node drawingArea(const DrawingAreaHandle& area, int height) noexcept;
// A label whose height the application gives (DIP). While the label is in vertical writing mode its text
// fills columns of that height from right to left, and its width follows from the number of columns; when
// the columns are wider than the space offered, the label scrolls sideways by itself (initially showing
// the right end, where the text starts). In horizontal writing mode it lays out as an ordinary label.
// A negative height is recorded as an error for arrange().
Node verticalText(const LabelHandle& label, int height) noexcept;
// Fixed header above a scroll region.
Node pinned(Node&& header, Node&& content) noexcept;
Node pinned(const Node& header, const Node& content) noexcept;
// Later children are painted and hit above earlier children.
Node stack(std::vector<Node>&& children) noexcept;
Node stack(std::span<const Node> children) noexcept;
inline Node stack(std::initializer_list<Node> children) noexcept {
    return stack(std::span<const Node>(children.begin(), children.size()));
}
struct DialogLayout { DialogHandle dialog; Node content; };
Node modal(Node&& background, std::vector<DialogLayout>&& dialogs) noexcept;
Node modal(Node&& background, std::span<const DialogLayout> dialogs) noexcept;
Node modal(const Node& background, std::span<const DialogLayout> dialogs) noexcept;
inline Node modal(Node&& background, std::initializer_list<DialogLayout> dialogs) noexcept {
    return modal(std::move(background), std::span<const DialogLayout>(dialogs.begin(), dialogs.size()));
}
inline Node modal(const Node& background, std::initializer_list<DialogLayout> dialogs) noexcept {
    return modal(background, std::span<const DialogLayout>(dialogs.begin(), dialogs.size()));
}
Node modal(Node&& background, Node&& content, const DialogHandle& dialog) noexcept;
Node modal(const Node& background, const Node& content, const DialogHandle& dialog) noexcept;
}
using DialogLayout = layout::DialogLayout;

// bounds.x is where the (aligned) text starts. A justified or distributed label line spans the whole width and
// lists its pieces in segments (#84); every other line leaves segments empty.
struct Line { Rect bounds; std::u16string text; std::vector<TextSegment> segments = {}; };
// One row of the open context menu, positioned after scrolling; rows outside Placement::menuInner are clipped.
struct MenuRow { std::string id; Rect bounds; std::u16string label, hint; bool separator = false, enabled = true, highlighted = false; };
// Vertical (top-to-bottom, columns right-to-left) text, shared by layout and painting. A piece is one
// unit placed on a column: a single character cell, a combined digit group, or a sideways word.
enum class VerticalForm {
    upright,      // CJK, full-width and emoji: one em cell, glyph stays upright
    sideways,     // Latin words, long digit runs: rotated 90 degrees clockwise, advance is the text width
    combined,     // 2-3 half-width digits side by side in one cell, squeezed to the cell width
    point,        // full-width comma, period, enumeration comma, semicolon, colon, ! and ?: centered, never the font's vertical alternate
    bracket,      // quotes and brackets: the font's vertical alternate, else rotated 90 degrees
    line,         // dashes and ellipses: rotated, centered in the cell on both axes
    middleDot,   // middle dots: upright, centered in the cell
};
struct VerticalPiece { unsigned begin = 0, end = 0; VerticalForm form = VerticalForm::upright; int y = 0, advance = 0; };
struct VerticalColumn {
    Rect bounds;                      // the whole column, width = pitch
    unsigned begin = 0, end = 0;      // UTF-16 range of the display text on this column
    bool lastInParagraph = false;   // the paragraph (text up to a line break) ends on this column
    std::vector<VerticalPiece> pieces;  // y is relative to bounds.y
};
struct VerticalLayout {
    std::vector<VerticalColumn> columns;  // reading order: the first column is the rightmost
    int em = 0, pitch = 0;                // text pixels and column width, including line spacing
    int extent = 0, maximum = 0, offset = 0;  // content width, scrollable distance, distance scrolled from the start (right)
    Rect track, thumb;                    // horizontal scrollbar when the content is wider than the label
};
struct Placement {
    std::string id;
    ComponentKind kind = ComponentKind::label;
    Rect bounds, clip;            // physical pixels after scrolling; hits need bounds and clip
    bool clipped = false;         // clip has been assigned, including an empty intersection
    bool popup = false;           // an overlay belongs to its source, outside normal layout flow
    bool dropdownPanel = false; // actual dropdown panel, distinct from modal content
    bool tooltip = false;         // explanatory overlay: never receives pointer input
    bool dialog = false;          // content of the open dialog: it sits on the dialog's panel, not on the page, so what a focus ring's inside is filled with (ComponentPaint::backdrop) is the panel color
    int textSize = 0;            // physical pixels
    int captionSize = 0;         // text fields: label, description and error text size
    std::vector<Line> lines;      // labels and command titles; vertical labels: one line per column
    bool vertical = false;        // labels in vertical writing mode: see `columnLayout`
    VerticalLayout columnLayout;
    std::vector<Rect> options;   // hit and paint bounds of each placed option of a radio group, a list or an open dropdown's panel (tabs and navigation lists: of each page)
    std::size_t optionStart = 0; // logical index of the first placed option
    Rect sliderTrack;           // slider track in frame coordinates
    Rect progressTrack, progressFill; // progress display in frame coordinates
    TextFieldLayout textField;   // text fields, translated to frame coordinates
    bool multiline = false;       // text fields: lines, caret and hits come from view, not run
    TextFieldView view;            // multi-line text fields
    std::vector<Line> labelLines, descriptionLines, errorLines;
    TextRun run;                  // text fields: visible text (composition included)
    float offset = 0;             // text fields: horizontal display offset in pixels
    float shift = 0;              // single-line text fields: where text shorter than the room starts, by its alignment (#80)
    int textTop = 0;             // single-line text fields: top of the glyphs inside the editor row (line spacing)
    int caretX(unsigned textOffset) const;  // text fields: frame x of a caret, as painted and hit
    // The open context menu, an overlay painted and hit above every other; id is menuNodeId(target).
    bool menu = false;
    Rect menuInner;              // rows' viewport inside the border
    std::vector<MenuRow> menuRows;
    int menuMaximum = 0;         // scroll range in pixels; 0 when every row fits
    Rect menuTrack, menuThumb;  // scrollbar, empty when nothing scrolls
    int menuPad = 0;             // horizontal text inset inside a row
    int caretY(unsigned textOffset) const;  // multi-line text fields: frame y of the top of the caret's line
    // Frame rectangle of the caret: one line tall, one pixel wide. In a multi-line text field a caret scrolled
    // out of view is held on the nearest visible row, which is where an input method anchors its window.
    Rect caretRect(unsigned textOffset) const;
    ComponentHandle component; // source instance; also retained by dropdown and context-menu overlays
};
struct ScrollRegion {
    ScrollState* state = nullptr;
    Rect viewport, clip, track, thumb;
    int extent = 0, maximum = 0, offset = 0;
    std::string textField;      // a multi-line text field's own scrollbar; it moves by whole lines
    int step = 0;                // physical pixels per line when textField is set
    bool modalContent = false;  // inside the open dialog, so it still takes wheel and drag input
    // A horizontal region is a vertical-writing label: its offset counts pixels scrolled from the start of
    // the text (the right edge), the bar lies along the bottom, and the thumb starts at the right end.
    bool horizontal = false;
    // The offset for a dragged thumb: its top (vertical regions) or its left edge (horizontal regions).
    int offsetForThumb(int thumbPosition) const;
    ComponentHandle component; // empty for application-owned page/container scrolling
};
struct Frame {
    std::vector<Placement> items;
    std::vector<ScrollRegion> regions; // outermost first, innermost last
    std::vector<Placement> overlays; // painted and hit above normal content and scrollbars
    bool modal = false;
    Rect modalPanel;
    Rect viewport, track, thumb;  // scroll region and its bar; thumb empty when nothing scrolls
    int extent = 0, maximum = 0, offset = 0;
    const Placement* find(const TextFieldHandle& handle) const noexcept;
    const Placement* find(const ButtonHandle& handle) const noexcept;
    const Placement* find(const LabelHandle& handle) const noexcept;
    const Placement* find(const CheckboxHandle& handle) const noexcept;
    const Placement* find(const RadioGroupHandle& handle) const noexcept;
    const Placement* find(const SliderHandle& handle) const noexcept;
    const Placement* find(const DrawingAreaHandle& handle) const noexcept;
    const Placement* find(const ProgressHandle& handle) const noexcept;
    const Placement* find(const DropdownHandle& handle) const noexcept;
    const Placement* find(const TabsHandle& handle) const noexcept;
    const Placement* find(const NavigationListHandle& handle) const noexcept;
    const Placement* find(const ListHandle& handle) const noexcept;
    std::optional<std::size_t> optionAt(const Placement& item, int x, int y) const;
    // Topmost item under the point, excluding context menus. A miss returns notFound.
    [[nodiscard]] Query<const Placement*> hit(int x, int y) const noexcept;
    const Placement* menuPanel() const;             // the open context menu's overlay
    bool menuContains(int x, int y) const;          // inside the open menu's panel
    // The row under the point, including separators. The pointer is valid while this frame's
    // overlay storage remains intact. A point outside the rows returns nullptr.
    const MenuRow* menuItemAt(int x, int y) const & noexcept;
    const MenuRow* menuItemAt(int x, int y) const && = delete;
    // Apply input to this frame. The query value is true when the input changed the UI and false
    // when it was a no-op. Check the query status for rejected or failed input.
    [[nodiscard]] Query<bool> scrollTo(Ui& ui, ScrollState& state, int requestedOffset) const noexcept;
    // Use a region from this frame without dereferencing its possibly retired component's state.
    [[nodiscard]] Query<bool> scrollTo(Ui& ui, const ScrollRegion& region, int requestedOffset) const noexcept;
    // Route a wheel step at window coordinates; delta is in physical pixels, positive upwards.
    // With sidewaysOnly (Shift held), only sideways-scrolling labels take the step; a vertical wheel step down
    // on a vertical-writing label moves toward the end of the text.
    [[nodiscard]] Query<bool> wheel(Ui& ui, int x, int y, int delta, bool sidewaysOnly = false) const noexcept;
    // Route a horizontal wheel step (delta in physical pixels, positive to the right) to a sideways-scrolling label.
    [[nodiscard]] Query<bool> hwheel(Ui& ui, int x, int y, int delta) const noexcept;
    unsigned textOffset(const TextFieldHandle& handle, int x) const noexcept;  // text field caret offset for a pointer x
    // Multi-line text fields: caret offset for a pointer position. Above or below the lines it clamps to
    // the first or last visible line.
    unsigned textOffset(const TextFieldHandle& handle, int x, int y) const noexcept;
    // Extend the text field's selection to the pointer, as a drag does. Outside the top or bottom edge the
    // text field also scrolls one line toward the pointer; hosts repeat this on a timer. True if anything changed.
    [[nodiscard]] Query<bool> selectTo(Ui& ui, const TextFieldHandle& handle, int x, int y) const noexcept;
    int offsetForThumb(int thumbTop) const;       // scroll offset when the thumb top is dragged here
    Result result = {};
private:
    friend class detail::UiState;
    detail::UiState* ownerState_ = nullptr;
    std::weak_ptr<void> ownerLifetime_;
    std::thread::id ownerThread_;
};
// reveal: when not empty, scroll so that the component with this id is fully visible (top-aligned if taller).
// Updates each focused text field's display offset in ui so its caret stays visible.
// Before layout, checks the tree in child order. For the first invalid node or missing component,
// returns an empty Frame with an invalidValue result and reports one usage diagnostic. A successful
// frame has an ok result. An internal framework error stops the UI and returns an empty failed frame.
Frame arrange(const layout::Node& root, Ui& ui, const Appearance& appearance, TextMeasure& measure,
              int width, int height, float scale, ScrollState& scroll, std::string_view reveal = {});
}
