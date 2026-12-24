// Text field operations shared by the component and the editing, clipboard and layout services.
#include "text_field_state.hpp"
#include <algorithm>

namespace isoduo::detail {
void TextFieldState::settleLines(TextFieldView& layout, int textSize, int width, unsigned revision) {
    auto& m = multi_;
    auto text = detail::compositionText(session_);
    const auto count = static_cast<unsigned>(layout.lines.size());
    const unsigned most = count > layout.visible ? count - layout.visible : 0;
    auto styles = visibleStyleSpans();
    const bool relaid = m.text != text || m.size != textSize || m.width != width || m.styles != styles || m.revision != revision;
    unsigned first = m.first;
    // A new wrap (resize, text size, edit) keeps the same text on top: the anchor is a text offset.
    if (m.placed && relaid) { layout.upstream = false; first = layout.lineOf(std::min<unsigned>(m.anchor, static_cast<unsigned>(text.size()))); }
    first = std::min(first, most);
    const unsigned caret = session_.visibleCaret();
    const bool upstream = session_.caretUpstream && !session_.composing;
    layout.upstream = upstream;
    // A caret that moved since the last arrange scrolls itself into view; scrolling alone never does.
    if (caret != m.caret || upstream != m.upstream) {
        auto line = layout.lineOf(caret);
        if (line < first) first = line;
        else if (line >= first + layout.visible) first = line + 1 - layout.visible;
    }
    if (m.pendingFirst) { first = *m.pendingFirst; m.pendingFirst.reset(); }
    first = std::min(first, most);
    layout.first = first;
    m.view = layout;
    m.first = first; m.anchor = layout.lines[first].begin; m.caret = caret; m.upstream = upstream; m.placed = true;
    if (relaid) { m.text = std::move(text); m.styles = std::move(styles); m.size = textSize; m.width = width; m.revision = revision; }
    m.scroll.offset = static_cast<int>(first) * layout.rowHeight;
}
bool TextFieldState::scrollLinesTo(unsigned first) {
    if (!multi_.placed) return false;
    auto& m = multi_;
    first = std::min(first, lastScrollLine());
    if (first == m.first) return false;
    m.first = m.view.first = first;
    m.anchor = m.view.lines[first].begin;
    m.scroll.offset = static_cast<int>(first) * m.view.rowHeight;
    return true;
}

void TextFieldState::travel(bool forward) {
    auto& from = forward ? future_ : past_;
    auto& to = forward ? past_ : future_;
    startDraft();
    to.push_back({session_.text, session_.selection, spans_});
    auto snapshot = std::move(from.back());
    from.pop_back();
    if (session_.text != snapshot.text || spans_ != snapshot.spans) ++session_.revision;
    session_.text = std::move(snapshot.text);
    spans_ = std::move(snapshot.spans);
    typing_.reset();
    session_.select(snapshot.selection.anchor, snapshot.selection.caret);
}

bool TextFieldState::draggingUnit() const {
    return drag_.unit != Unit::character && drag_.last.anchor == session_.selection.anchor &&
           drag_.last.caret == session_.selection.caret;
}
Result TextFieldState::extendDrag(unsigned cell, const WordBreaker& dictionary) {
    if (session_.composing) return {Status::busy, u"Finish or cancel text composition first"};
    const auto& text = session_.text;
    cell = std::min<unsigned>(cell, static_cast<unsigned>(text.size()));
    const TextSpan span = drag_.unit == Unit::word ? wordAt(cell, dictionary) : paragraphAt(cell);
    // The unit first selected always stays inside the selection; the pointer decides which side grows.
    const bool before = span.begin < drag_.origin.begin;
    const auto kept = drag_;
    session_.select(before ? kept.origin.end : kept.origin.begin, before ? span.begin : std::max(span.end, kept.origin.end));
    drag_ = kept;
    drag_.last = session_.selection;
    return {};
}

bool TextFieldState::hasCurrentLines(unsigned revision) const {
    return multi_.placed && multi_.revision == revision && multi_.text == compositionText(session_) && multi_.styles == visibleStyleSpans();
}
TextFieldView TextFieldState::verticalView(unsigned revision, unsigned visibleLines) const {
    TextFieldView layout;
    if (hasCurrentLines(revision)) { layout = multi_.view; layout.upstream = session_.caretUpstream; return layout; }
    const auto& text = session_.text;
    for (std::size_t start = 0;;) {
        auto end = text.find(u'\n', start);
        TextFieldLine line;
        line.begin = static_cast<unsigned>(start);
        line.end = static_cast<unsigned>(end == std::u16string::npos ? text.size() : end);
        line.run.stops.push_back({0, 0.f});
        for (unsigned i = 1; i <= line.end - line.begin; ++i) line.run.stops.push_back({i, static_cast<float>(i)});
        line.run.width = static_cast<float>(line.end - line.begin);
        layout.lines.push_back(std::move(line));
        if (end == std::u16string::npos) break;
        start = end + 1;
    }
    layout.visible = visibleLines;
    layout.upstream = session_.caretUpstream;
    return layout;
}
void TextFieldState::moveLineEdge(const TextFieldView& layout, bool end, bool shift) {
    const auto& line = layout.lines[layout.lineOf(session_.selection.caret)];
    const unsigned target = end ? line.end : line.begin;
    session_.select(shift ? session_.selection.anchor : target, target);
    session_.caretUpstream = end && line.soft;  // the caret stays on the line it was moved to the end of
}
bool TextFieldState::moveLines(const TextFieldView& layout, int direction, unsigned count, bool shift) {
    const unsigned from = layout.lineOf(session_.selection.caret);
    const bool real = multi_.placed && multi_.text == detail::compositionText(session_);
    // One run of Up/Down presses keeps the column it started at.
    if (multi_.wantFrom != session_.selection.caret || !real) multi_.wantX = layout.xInLine(from, session_.selection.caret);
    const long target = std::clamp(static_cast<long>(from) + static_cast<long>(direction) * static_cast<long>(count), 0L, static_cast<long>(layout.lines.size()) - 1);
    if (target == static_cast<long>(from)) return false;
    auto [offset, upstream] = layout.hitInLine(static_cast<unsigned>(target), multi_.wantX);
    session_.select(shift ? session_.selection.anchor : offset, offset);
    session_.caretUpstream = upstream;
    multi_.wantFrom = real ? offset : ~0u;
    if (count > 1 && real) {  // a page key moves the view as far as the caret moved
        const long moved = target - static_cast<long>(from);
        return scrollLinesTo(static_cast<unsigned>(std::max(0L, static_cast<long>(multi_.first) + moved)));
    }
    return false;
}

ClipboardData TextFieldState::selectionData() const {
    // Each host translates LF to its own clipboard convention.
    ClipboardData data{session_.text.substr(session_.begin(), session_.end() - session_.begin()), {}};
    if (rich_) data.rich = serializeRichPayload({data.text, sliceSpans(spans_, session_.begin(), session_.end())});
    return data;
}
std::optional<Color> TextFieldState::namedColor(std::string_view name, bool dark) const {
    if (!name.empty())
        for (const auto& color : colors_)
            if (color.name == name) return dark ? color.dark : color.light;
    return std::nullopt;
}
}
#include "component_wall.hpp"
