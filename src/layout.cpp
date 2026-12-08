#include <limits>
#include "isoduo/layout.hpp"
#include "core_internal.hpp"
#include "rich_text.hpp"
#include "menu_ids.hpp"
#include "component_type.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>

namespace isoduo {
float TextRun::x(unsigned offset) const {
    float result = 0;
    for (const auto& [stop, position] : stops) {
        if (stop > offset) break;
        result = position;
    }
    return result;
}
unsigned TextRun::hit(float x) const {
    unsigned best = 0;
    float distance = std::numeric_limits<float>::max();
    for (const auto& [stop, position] : stops)
        if (std::abs(position - x) < distance) { distance = std::abs(position - x); best = stop; }
    return best;
}
unsigned TextRun::cell(float x) const {
    unsigned result = 0;
    for (const auto& [stop, position] : stops) {
        if (position > x) break;
        result = stop;
    }
    return result;
}
namespace {
// Measures text[begin, end) as one run (stops relative to begin).
using RangeMeasure = std::function<TextRun(unsigned begin, unsigned end)>;
// The paragraphs of text cut into display lines of at most width: [begin, end) pairs of offsets, LFs excluded.
std::vector<std::pair<unsigned, unsigned>> wrapRanges(std::u16string_view text, int width, const RangeMeasure& runOf) {
    std::vector<std::pair<unsigned, unsigned>> lines;
    std::size_t start = 0;
    while (true) {
        auto end = text.find(u'\n', start);
        const unsigned p0 = static_cast<unsigned>(start);
        const unsigned p1 = static_cast<unsigned>(end == std::u16string_view::npos ? text.size() : end);
        auto paragraph = text.substr(p0, p1 - p0);
        auto run = runOf(p0, p1);
        // A break may follow a space or touch a non-ASCII (CJK) character; Latin words stay whole
        // unless a single word is wider than the line.
        auto breakable = [&](unsigned k) {
            return paragraph[k - 1] == u' ' || paragraph[k - 1] >= 0x80 || (k < paragraph.size() && paragraph[k] >= 0x80);
        };
        unsigned lineStart = 0, previous = 0;
        float base = 0;
        for (const auto& [stop, x] : run.stops) {
            if (stop == 0) continue;
            // After a preferred break there can still be too much text before this stop.
            while (x - base > width && previous > lineStart) {
                unsigned cut = previous;  // hard cut unless a caret stop on this line may break
                for (auto it = run.stops.rbegin(); it != run.stops.rend(); ++it)
                    if (it->first > lineStart && it->first <= previous && breakable(it->first)) { cut = it->first; break; }
                lines.emplace_back(p0 + lineStart, p0 + cut);
                lineStart = cut;
                base = run.x(cut);
            }
            previous = stop;
        }
        lines.emplace_back(p0 + lineStart, p1);
        if (end == std::u16string_view::npos) break;
        start = end + 1;
    }
    return lines;
}
// text[begin, end) in runs of one style, each measured with its own face; the stops continue across runs.
TextRun styledRun(detail::LayoutMeasure& measure, std::u16string_view text, int pixels, const std::vector<StyleSpan>& spans,
                   unsigned begin, unsigned end, std::vector<TextFieldLine::Piece>* pieces) {
    TextRun out;
    out.stops.push_back({0, 0.f});
    float x = 0;
    auto emit = [&](unsigned from, unsigned to, const TextStyle& style) {
        if (to <= from) return;
        auto run = measure.measure(text.substr(from, to - from), pixels, FontStyle{style.bold, style.italic});
        for (const auto& [offset, position] : run.stops)
            if (offset > 0) out.stops.push_back({from - begin + offset, x + position});
        if (pieces) pieces->push_back({from - begin, to - begin, style, x, run.width});
        x += run.width;
    };
    unsigned cursor = begin;
    for (const auto& span : spans) {
        const unsigned from = std::max(span.start, begin), to = std::min(span.start + span.length, end);
        if (from >= to || from < cursor) continue;
        emit(cursor, from, {});
        emit(from, to, detail::styleOf(span));
        cursor = to;
    }
    emit(cursor, end, {});
    out.width = x;
    return out;
}
template<class Body, class R = std::invoke_result_t<Body&>>
R standaloneOperation(Body&& body) noexcept try {
    return body();
} catch (...) {
    R failure{};
    failure.status = Status::failed;
    return failure;
}
}

Query<TextRun> TextMeasure::measure(std::u16string_view text, int pixels) noexcept {
    return standaloneOperation([&]() -> Query<TextRun> { return {Status::ok, {}, measureText(text, pixels)}; });
}
Query<TextRun> TextMeasure::measure(std::u16string_view text, int pixels, FontStyle style) noexcept {
    return standaloneOperation([&]() -> Query<TextRun> { return {Status::ok, {}, measureStyledText(text, pixels, style)}; });
}
Query<TextRun> TextMeasure::measureApart(std::u16string_view text, int pixels, FontStyle style) noexcept {
    return standaloneOperation([&]() -> Query<TextRun> { return {Status::ok, {}, measureTextApart(text, pixels, style)}; });
}
Query<int> TextMeasure::lineHeight(int pixels) noexcept {
    return standaloneOperation([&]() -> Query<int> { return {Status::ok, {}, measureLineHeight(pixels)}; });
}
Query<std::vector<std::u16string>> wrap(TextMeasure& measure, std::u16string_view text, int pixels, int width) noexcept {
    return standaloneOperation([&]() -> Query<std::vector<std::u16string>> {
        detail::LayoutMeasure metrics(measure);
        return {Status::ok, {}, detail::wrapStyled(metrics, text, pixels, width, {})};
    });
}
Query<std::vector<WrappedLine>> wrapMarked(TextMeasure& measure, std::u16string_view text, int pixels, int width) noexcept {
    return standaloneOperation([&]() -> Query<std::vector<WrappedLine>> {
        detail::LayoutMeasure metrics(measure);
        return {Status::ok, {}, detail::wrapMarked(metrics, text, pixels, width)};
    });
}
Query<std::vector<TextFieldLine>> wrapLines(TextMeasure& measure, std::u16string_view text, int pixels, int width,
                                         const std::vector<StyleSpan>* spans) noexcept {
    return standaloneOperation([&]() -> Query<std::vector<TextFieldLine>> {
        detail::LayoutMeasure metrics(measure);
        return {Status::ok, {}, detail::wrapLines(metrics, text, pixels, width, spans)};
    });
}

std::vector<std::u16string> detail::wrapStyled(LayoutMeasure& measure, std::u16string_view text, int pixels, int width, FontStyle style) {
    std::vector<std::u16string> lines;
    for (auto [begin, end] : wrapRanges(text, width, [&](unsigned a, unsigned b) { return measure.measure(text.substr(a, b - a), pixels, style); }))
        lines.emplace_back(text.substr(begin, end - begin));
    return lines;
}
std::vector<WrappedLine> detail::wrapMarked(LayoutMeasure& measure, std::u16string_view text, int pixels, int width) {
    std::vector<WrappedLine> out;
    std::size_t pos = 0;
    for (auto& piece : wrapStyled(measure, text, pixels, width, {})) {
        WrappedLine line;
        pos += piece.size();
        line.text = std::move(piece);
        // wrap() drops the LF between paragraphs; a wrapped piece is followed by more of its own text.
        if (pos < text.size() && text[pos] == u'\n') ++pos;
        else line.soft = pos < text.size();
        out.push_back(std::move(line));
    }
    return out;
}
std::vector<TextFieldLine> detail::wrapLines(LayoutMeasure& measure, std::u16string_view text, int pixels, int width, const std::vector<StyleSpan>* spans) {
    RangeMeasure runOf = [&](unsigned a, unsigned b) {
        return spans ? styledRun(measure, text, pixels, *spans, a, b, nullptr) : measure.measure(text.substr(a, b - a), pixels);
    };
    std::vector<TextFieldLine> out;
    for (auto [begin, end] : wrapRanges(text, width, runOf)) {
        TextFieldLine line;
        line.begin = begin;
        line.end = end;
        // The LF between paragraphs is not part of a line; a wrapped piece is followed by more of its own text.
        if (end < text.size() && text[end] != u'\n') line.soft = true;
        line.run = spans ? styledRun(measure, text, pixels, *spans, begin, end, &line.pieces) : measure.measure(text.substr(begin, end - begin), pixels);
        out.push_back(std::move(line));
    }
    return out;
}
unsigned TextFieldView::lineOf(unsigned offset) const {
    if (lines.empty()) return 0;
    auto it = std::upper_bound(lines.begin(), lines.end(), offset, [](unsigned o, const TextFieldLine& line) { return o < line.begin; });
    unsigned index = it == lines.begin() ? 0 : static_cast<unsigned>(it - lines.begin()) - 1;
    if (upstream && index > 0 && lines[index - 1].soft && lines[index - 1].end == offset) --index;
    return index;
}
std::pair<unsigned, bool> TextFieldView::hitInLine(unsigned line, float x) const {
    if (lines.empty()) return {0, false};
    const auto& item = lines[std::min<std::size_t>(line, lines.size() - 1)];
    unsigned offset = item.begin + item.run.hit(x - item.shift);
    return {offset, item.soft && offset == item.end};
}
unsigned TextFieldView::cellInLine(unsigned line, float x) const {
    if (lines.empty()) return 0;
    const auto& item = lines[std::min<std::size_t>(line, lines.size() - 1)];
    unsigned offset = item.begin + item.run.cell(x - item.shift);
    if (item.soft && offset == item.end && offset > item.begin) --offset;  // right of a wrapped line: its last character
    return offset;
}
float TextFieldView::xInLine(unsigned line, unsigned offset) const {
    if (lines.empty()) return 0;
    const auto& item = lines[std::min<std::size_t>(line, lines.size() - 1)];
    return item.shift + item.run.x(std::clamp(offset, item.begin, item.end) - item.begin);
}
int TextFieldView::rowY(unsigned line, unsigned firstLine) const {
    if (lines.empty()) return text.y;
    const auto at = [&](unsigned i) { return lines[std::min<std::size_t>(i, lines.size() - 1)].top; };
    return text.y + at(line) - at(firstLine);
}
unsigned TextFieldView::lineAt(int y, unsigned firstLine) const {
    if (lines.empty()) return 0;
    const unsigned last = static_cast<unsigned>(std::min<std::size_t>(firstLine + std::max(1u, visible), lines.size())) - 1;
    unsigned found = std::min(firstLine, last);
    for (unsigned i = found + 1; i <= last && rowY(i, firstLine) <= y; ++i) found = i;
    return found;
}

namespace layout {
namespace {
Node failedNode() noexcept {
    Node node;
    node.status = Status::failed;
    return node;
}
bool failed(const Node& node) noexcept { return node.status == Status::failed; }

Node container(Node::Kind kind, std::vector<Node>&& children, int gap = 0, int padding = 0, int minColumn = 0) noexcept {
    if (std::ranges::any_of(children, failed)) return failedNode();
    Node node;
    node.kind = kind;
    node.children = std::move(children);
    node.gap = gap;
    node.padding = padding;
    node.minColumn = minColumn;
    return node;
}
Node container(Node::Kind kind, std::span<const Node> children, int gap = 0, int padding = 0, int minColumn = 0) noexcept {
    return standaloneOperation([&] {
        if (std::ranges::any_of(children, failed)) return failedNode();
        std::vector<Node> copy;
        if (!children.empty()) copy.assign(children.begin(), children.end());
        return container(kind, std::move(copy), gap, padding, minColumn);
    });
}
}
Node component(const ComponentHandle& component, int textSize) noexcept {
    return standaloneOperation([&] { return layout::component(ComponentHandle(component), textSize); });
}
Node component(ComponentHandle&& component, int textSize) noexcept {
    Node node;
    node.kind = Node::Kind::component;
    node.component = std::move(component);
    node.textSize = textSize;
    return node;
}
Node column(std::vector<Node>&& children, int gap, int padding) noexcept {
    return container(Node::Kind::column, std::move(children), gap, padding);
}
Node column(std::span<const Node> children, int gap, int padding) noexcept {
    return container(Node::Kind::column, children, gap, padding);
}
Node row(std::vector<Node>&& children, int gap) noexcept {
    return container(Node::Kind::row, std::move(children), gap);
}
Node row(std::span<const Node> children, int gap) noexcept {
    return container(Node::Kind::row, children, gap);
}
Node grid(std::vector<Node>&& children, int minColumn, int gap) noexcept {
    return container(Node::Kind::grid, std::move(children), gap, 0, minColumn);
}
Node grid(std::span<const Node> children, int minColumn, int gap) noexcept {
    return container(Node::Kind::grid, children, gap, 0, minColumn);
}
Node scroll(Node&& child) noexcept {
    return standaloneOperation([&] {
        if (failed(child)) return failedNode();
        Node node;
        node.kind = Node::Kind::scroll;
        node.children.push_back(std::move(child));
        return node;
    });
}
Node scroll(const Node& child) noexcept {
    return standaloneOperation([&] { return scroll(Node(child)); });
}
Node scroll(Node&& child, ScrollState& state, int height) noexcept {
    Node n = scroll(std::move(child));
    if (failed(n)) return n;
    n.scrollState = &state;
    n.scrollHeight = height;
    if (height <= 0) n.validationError = u"Nested scroll height must be positive";
    return n;
}
Node scroll(const Node& child, ScrollState& state, int height) noexcept {
    return standaloneOperation([&] { return scroll(Node(child), state, height); });
}
Node scrollText(const LabelHandle& label, ScrollState& state, int height) noexcept {
    Node n = scroll(component(label), state, height); n.scrollableText = true; return n;
}
Node drawingArea(const DrawingAreaHandle& area, int height) noexcept {
    Node node = component(area);
    node.drawingHeight = std::max(0, height);
    return node;
}
Node verticalText(const LabelHandle& label, int height) noexcept {
    Node n = component(label);
    n.verticalHeight = height;
    if (height < 0) n.validationError = u"Vertical text height must not be negative";
    return n;
}
Node pinned(Node&& header, Node&& content) noexcept {
    return standaloneOperation([&] {
        if (failed(header) || failed(content)) return failedNode();
        Node node;
        node.kind = Node::Kind::pinned;
        node.children.reserve(2);
        node.children.push_back(std::move(header));
        node.children.push_back(std::move(content));
        return node;
    });
}
Node pinned(const Node& header, const Node& content) noexcept {
    return standaloneOperation([&] { return pinned(Node(header), Node(content)); });
}
Node stack(std::vector<Node>&& children) noexcept {
    return container(Node::Kind::stack, std::move(children));
}
Node stack(std::span<const Node> children) noexcept {
    return container(Node::Kind::stack, children);
}
Node modal(Node&& background, std::vector<DialogLayout>&& dialogs) noexcept {
    return standaloneOperation([&] {
        if (failed(background) || std::ranges::any_of(dialogs, [](const auto& entry) { return failed(entry.content); }))
            return failedNode();
        Node node;
        node.kind = Node::Kind::modal;
        node.children.reserve(dialogs.size() + 1);
        node.dialogs.reserve(dialogs.size());
        node.children.push_back(std::move(background));
        for (auto& entry : dialogs) {
            node.dialogs.push_back(std::move(entry.dialog));
            node.children.push_back(std::move(entry.content));
        }
        return node;
    });
}
Node modal(Node&& background, std::span<const DialogLayout> dialogs) noexcept {
    return standaloneOperation([&] {
        std::vector<DialogLayout> copy;
        if (!dialogs.empty()) copy.assign(dialogs.begin(), dialogs.end());
        return modal(std::move(background), std::move(copy));
    });
}
Node modal(const Node& background, std::span<const DialogLayout> dialogs) noexcept {
    return standaloneOperation([&] { return modal(Node(background), dialogs); });
}
Node modal(Node&& background, Node&& content, const DialogHandle& dialog) noexcept {
    return standaloneOperation([&] {
        if (failed(background) || failed(content)) return failedNode();
        std::vector<DialogLayout> dialogs;
        dialogs.push_back({dialog, std::move(content)});
        return modal(std::move(background), std::move(dialogs));
    });
}
Node modal(const Node& background, const Node& content, const DialogHandle& dialog) noexcept {
    return standaloneOperation([&] { return modal(Node(background), Node(content), dialog); });
}
}

const Placement* detail::findPlacement(const Frame& frame, std::string_view id) noexcept {
    if (frame.modal) {
        auto overlay = std::find_if(frame.overlays.begin(), frame.overlays.end(), [&](const Placement& p) { return p.id == id; });
        if (overlay != frame.overlays.end()) return &*overlay;
    }
    auto it = std::find_if(frame.items.begin(), frame.items.end(), [&](const Placement& p) { return p.id == id; });
    return it == frame.items.end() ? nullptr : &*it;
}
namespace {
template<class Handle>
const Placement* findInstance(const Frame& frame, const Handle& handle, std::string_view id) noexcept {
    const auto* placement = detail::findPlacement(frame, id);
    const auto* placedHandle = placement ? std::get_if<Handle>(&placement->component) : nullptr;
    return placedHandle && *placedHandle == handle ? placement : nullptr;
}
}
const Placement* Frame::find(const TextFieldHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const ButtonHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const LabelHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const CheckboxHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const RadioGroupHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const SliderHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const DrawingAreaHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const ProgressHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const DropdownHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const TabsHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const NavigationListHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
const Placement* Frame::find(const ListHandle& handle) const noexcept {
    return handle.ui_ == ownerState_ && !handle.lifetime_.expired() ? findInstance(*this, handle, handle.id_) : nullptr;
}
std::optional<std::size_t> Frame::optionAt(const Placement& item, int x, int y) const {
    if (!item.clip.contains(x, y)) return std::nullopt;
    for (std::size_t i = 0; i < item.options.size(); ++i) if (item.options[i].contains(x, y)) return item.optionStart + i;
    return std::nullopt;
}
const Placement* Frame::menuPanel() const {
    auto it = std::find_if(overlays.begin(), overlays.end(), [](const Placement& p) { return p.menu; });
    return it == overlays.end() ? nullptr : &*it;
}
bool Frame::menuContains(int x, int y) const {
    const auto* panel = menuPanel();
    return panel && panel->bounds.contains(x, y);
}
const MenuRow* Frame::menuItemAt(int x, int y) const & noexcept {
    const auto* panel = menuPanel();
    if (!panel || !panel->menuInner.contains(x, y)) return nullptr;
    for (const auto& row : panel->menuRows) if (row.bounds.contains(x, y)) return &row;
    return nullptr;
}
namespace {
template<class Hit>
const Placement* findHit(const Frame& frame, Hit&& hit) {
    for (auto it = frame.overlays.rbegin(); it != frame.overlays.rend(); ++it)
        if (!it->tooltip && !it->menu && hit(*it)) return &*it;
    if (frame.modal) return nullptr;
    for (auto it = frame.items.rbegin(); it != frame.items.rend(); ++it)
        if (hit(*it)) return &*it;
    return nullptr;
}
detail::TextHit textHit(const Placement& p, int x, int y) noexcept {
    if (!p.multiline) return {p.run.hit(static_cast<float>(double(x) - p.bounds.x - p.textField.editor.x) - p.shift + p.offset), false};
    auto [offset, upstream] = p.view.hitInLine(p.view.lineAt(y), static_cast<float>(double(x) - p.view.text.x));
    return {offset, upstream};
}
}
const Placement* detail::hitPlacement(const Frame& frame, int x, int y) {
    return findHit(frame, [&](const Placement& p) { return componentType(p.kind).hit(p, x, y); });
}
Query<const Placement*> Frame::hit(int x, int y) const noexcept {
    auto* owner = ownerThread_ == std::this_thread::get_id() && !ownerLifetime_.expired() ? ownerState_ : nullptr;
    return detail::UiState::publicOperation(owner, [&]() -> Query<const Placement*> {
        if (!result) return {result.status, result.message, {}};
        bool invalid = false;
        const auto* placement = findHit(*this, [&](const Placement& p) {
            if (const auto* type = detail::findComponentType(p.kind)) return type->hit(p, x, y);
            return invalid = true;
        });
        if (invalid) {
            if (owner) {
                auto error = owner->rejectUsage("Frame::hit", u"Unknown component type in placement", placement->id);
                return {error.status, std::move(error.message), {}};
            }
            detail::outputStandaloneUsage("Isoduo usageError Frame::hit: Unknown component type in placement\n");
            return {Status::invalidValue, {}, {}};
        }
        if (!placement) return {Status::notFound, {}, {}};
        return {Status::ok, {}, placement};
    });
}
detail::TextHit detail::placementTextHit(const Frame& frame, std::string_view id, int x, int y) {
    const auto* p = detail::findPlacement(frame, id);
    return p && componentType(p->kind).selectsText() ? textHit(*p, x, y) : TextHit{};
}
unsigned detail::placementTextCell(const Frame& frame, std::string_view id, int x, int y) {
    const auto* p = detail::findPlacement(frame, id);
    if (!p || !componentType(p->kind).selectsText()) return 0;
    if (!p->multiline) return p->run.cell(static_cast<float>(x - p->bounds.x - p->textField.editor.x) - p->shift + p->offset);
    return p->view.cellInLine(p->view.lineAt(y), static_cast<float>(x - p->view.text.x));
}
unsigned detail::placementTextOffset(const Frame& frame, std::string_view id, int x) {
    const auto* p = detail::findPlacement(frame, id);
    if (!p || !componentType(p->kind).selectsText()) return 0;
    if (p->multiline) return placementTextHit(frame, id, x, p->view.text.y).offset;
    return p->run.hit(static_cast<float>(x - p->bounds.x - p->textField.editor.x) - p->shift + p->offset);
}
unsigned Frame::textOffset(const TextFieldHandle& handle, int x) const noexcept {
    const auto* p = find(handle);
    return p ? textHit(*p, x, p->view.text.y).offset : 0;
}
unsigned Frame::textOffset(const TextFieldHandle& handle, int x, int y) const noexcept {
    const auto* p = find(handle);
    return p ? textHit(*p, x, y).offset : 0;
}
int Placement::caretX(unsigned textOffset) const {
    if (multiline) return view.text.x + static_cast<int>(std::lround(view.xInLine(view.lineOf(textOffset), textOffset)));
    return bounds.x + textField.editor.x + static_cast<int>(std::lround(shift + run.x(textOffset) - offset));
}
Rect Placement::caretRect(unsigned textOffset) const {
    if (!multiline) return {caretX(textOffset), bounds.y + textField.editor.y, 1, textField.editor.h};
    const unsigned last = static_cast<unsigned>(std::min<std::size_t>(view.first + std::max(1u, view.visible), view.lines.size())) - 1;
    return {caretX(textOffset), view.rowY(std::clamp(view.lineOf(textOffset), std::min(view.first, last), last)), 1, view.rowHeight};
}
int Placement::caretY(unsigned textOffset) const {
    if (!multiline) return bounds.y + textField.editor.y;
    return view.rowY(view.lineOf(textOffset));
}
int ScrollRegion::offsetForThumb(int thumbPosition) const {
    const double travel = horizontal ? double(track.w) - thumb.w : double(track.h) - thumb.h;
    if (maximum <= 0 || travel <= 0) return 0;
    const double delta = double(thumbPosition) - (horizontal ? track.x : track.y);
    const int offset = static_cast<int>(std::lround(std::clamp(delta * maximum / travel, 0.0, double(maximum))));
    // Horizontal text starts at the right end.
    return horizontal ? maximum - offset : offset;
}
namespace {
template<class Apply>
Query<bool> frameInput(const Frame& frame, detail::UiState& owner, bool ownsFrame, Apply&& apply,
                       std::source_location site = std::source_location::current()) noexcept {
    return detail::UiState::publicOperation(&owner, [&]() -> Query<bool> {
        if (auto access = owner.creationAccess(); !access) return {access.status, std::move(access.message), {}};
        if (!frame.result) return {frame.result.status, frame.result.message, {}};
        if (!ownsFrame) return {Status::ok, {}, false};
        return apply();
    }, site);
}

Query<bool> scrollRegion(const Frame& frame, detail::UiState& owner, const ScrollRegion& region,
                         std::int64_t requestedOffset) {
    if (!region.state || owner.retiredComponent(region.component)) return {Status::ok, {}, false};
    if (region.maximum < 0) {
        auto error = owner.rejectUsage("Frame::scrollTo", u"Scroll maximum must be nonnegative");
        return {error.status, std::move(error.message), {}};
    }
    const auto popup = std::find_if(frame.overlays.begin(), frame.overlays.end(), [&](const Placement& p) {
        return p.dropdownPanel && p.component == region.component;
    });
    const bool popupScroll = popup != frame.overlays.end();
    if (popupScroll && !owner.popupOpen(popup->id)) return {Status::ok, {}, false};
    // An open dialog blocks the page behind it, but scrolls its own content.
    if ((frame.modal || owner.modal()) && !popupScroll && !region.modalContent) return {Status::ok, {}, false};
    auto& state = *region.state;
    const int next = static_cast<int>(std::clamp<std::int64_t>(requestedOffset, 0, region.maximum));
    if (next == state.offset) return {Status::ok, {}, false};
    detail::UiState::OperationScope operation(&owner);
    if (!region.textField.empty()) {
        // A text field's scrollbar moves by whole lines, at least one per request.
        const int step = std::max(1, region.step);
        auto lines = (std::int64_t(next) + step / 2) / step;
        if (lines == state.offset / step) lines += next > state.offset ? 1 : -1;
        const auto line = static_cast<unsigned>(std::clamp<std::int64_t>(lines, 0, region.maximum / step));
        if (!owner.scrollLinesTo(region.textField, line)) return {Status::ok, {}, false};
        owner.scrolled();
        return {Status::ok, {}, true};
    }
    state.offset = next;
    if (popupScroll) owner.popupScrolled();
    else owner.scrolled();
    return {Status::ok, {}, true};
}

Query<bool> scrollRegions(const Frame& frame, detail::UiState& owner, int x, int y, int delta, bool horizontalOnly) {
    const bool blocked = frame.modal || owner.modal();
    for (auto it = frame.regions.rbegin(); it != frame.regions.rend(); ++it) {
        if (!it->clip.contains(x, y) || (blocked && !it->modalContent) || (horizontalOnly && !it->horizontal)) continue;
        if (owner.retiredComponent(it->component)) break;
        if (!it->state) continue;
        auto moved = scrollRegion(frame, owner, *it, std::int64_t(it->state->offset) - delta);
        if (!moved || *moved.get()) return moved;
    }
    return {Status::ok, {}, false};
}
}
Query<bool> Frame::scrollTo(Ui& ui, ScrollState& state, int requestedOffset) const noexcept {
    auto region = std::find_if(regions.begin(), regions.end(), [&](const ScrollRegion& r) { return r.state == &state; });
    if (region != regions.end()) return scrollTo(ui, *region, requestedOffset);
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [] { return Query<bool>{Status::ok, {}, false}; });
}
Query<bool> Frame::scrollTo(Ui& ui, const ScrollRegion& region, int requestedOffset) const noexcept {
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [&]() -> Query<bool> {
        if (std::none_of(regions.begin(), regions.end(), [&](const ScrollRegion& r) { return &r == &region; }))
            return {Status::ok, {}, false};
        return scrollRegion(*this, owner, region, requestedOffset);
    });
}
Query<bool> Frame::wheel(Ui& ui, int x, int y, int delta, bool sidewaysOnly) const noexcept {
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [&]() -> Query<bool> {
        // An open context menu owns the wheel: it scrolls itself and never the page behind it.
        if (const auto* menu = menuPanel()) {
            if (owner.retiredComponent(menu->component)) return {Status::ok, {}, false};
            auto* state = owner.menuScroll();
            if (!state || !menu->bounds.contains(x, y)) return {Status::ok, {}, false};
            if (menu->menuMaximum < 0) {
                auto error = owner.rejectUsage("Frame::wheel", u"Menu scroll maximum must be nonnegative");
                return {error.status, std::move(error.message), {}};
            }
            const int next = static_cast<int>(std::clamp<std::int64_t>(std::int64_t(state->offset) - delta, 0, menu->menuMaximum));
            if (next == state->offset) return {Status::ok, {}, false};
            detail::UiState::OperationScope operation(&owner);
            state->offset = next;
            owner.popupScrolled();
            return {Status::ok, {}, true};
        }
        // A popup owns its own wheel input; it must not scroll the background beneath it.
        for (auto it = overlays.rbegin(); it != overlays.rend() && !sidewaysOnly; ++it) {
            if (!it->dropdownPanel || it->tooltip || !it->bounds.contains(x, y) || !it->clip.contains(x, y)) continue;
            if (owner.retiredComponent(it->component)) return {Status::ok, {}, false};
            const auto* type = detail::findComponentType(it->kind);
            if (!type) {
                auto error = owner.rejectUsage("Frame::wheel", u"Unknown component type in popup placement", it->id);
                return {error.status, std::move(error.message), {}};
            }
            if (!type->opensPopup()) return {Status::ok, {}, false};
            if (!owner.popupOpen(it->id)) continue;  // the frame can outlive a dismissed panel
            const auto& state = owner.popupAt(it->id).scroll;
            auto region = std::find_if(regions.begin(), regions.end(), [&](const ScrollRegion& r) { return r.state == &state; });
            if (region == regions.end()) return {Status::ok, {}, false};
            return scrollRegion(*this, owner, *region, std::int64_t(state.offset) - delta);
        }
        return scrollRegions(*this, owner, x, y, delta, sidewaysOnly);
    });
}
Query<bool> Frame::hwheel(Ui& ui, int x, int y, int delta) const noexcept {
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [&] {
        return scrollRegions(*this, owner, x, y, delta, true);
    });
}
Query<bool> Frame::selectTo(Ui& ui, const TextFieldHandle& handle, int x, int y) const noexcept {
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [&]() -> Query<bool> {
        const auto* p = find(handle);
        if (!p || owner.retiredComponent(p->component)) return {Status::ok, {}, false};
        auto* session = owner.edit(p->id);
        if (!session) return {Status::ok, {}, false};
        const auto before = session->selection;
        const bool upstreamBefore = session->caretUpstream;
        if (auto access = owner.available(p->id); !access) return {access.status, std::move(access.message), {}};
        if (session->composing) return {Status::busy, u"Finish or cancel text composition first", {}};
        detail::UiState::OperationScope operation(&owner);
        bool scrolled = false;
        detail::TextHit caret;
        unsigned cell;
        if (!p->multiline) {
            caret = textHit(*p, x, y);
            cell = p->run.cell(static_cast<float>(double(x) - p->bounds.x - p->textField.editor.x) - p->shift + p->offset);
        } else {
            const auto& view = p->view;
            const auto* current = owner.fieldView(p->id);  // this frame may be older than the last scroll
            const unsigned count = static_cast<unsigned>(view.lines.size());
            unsigned first = current ? current->first : view.first;
            const int top = view.text.y;
            const auto bottom = std::int64_t(top) + view.text.h;
            if (y < top && first > 0 && (scrolled = owner.scrollLinesTo(p->id, first - 1))) --first;
            else if (y >= bottom && first + view.visible < count && (scrolled = owner.scrollLinesTo(p->id, first + 1))) ++first;
            const unsigned last = count ? std::min(first + std::max(1u, view.visible), count) - 1 : 0;
            const unsigned line = y < top ? first : y >= bottom ? last : view.lineAt(y);
            const float along = static_cast<float>(double(x) - view.text.x);
            auto [offset, upstream] = view.hitInLine(line, along);
            caret = {offset, upstream};
            cell = view.cellInLine(line, along);
        }
        if (auto selected = owner.textPointerDrag(p->id, caret, cell); !selected)
            return {selected.status, std::move(selected.message), {}};
        if (scrolled) owner.scrolled();
        const auto after = session->selection;
        return {Status::ok, {}, scrolled || after.anchor != before.anchor ||
            after.caret != before.caret || session->caretUpstream != upstreamBefore};
    });
}

int Frame::offsetForThumb(int thumbTop) const {
    return ScrollRegion{nullptr, viewport, viewport, track, thumb, extent, maximum, offset}.offsetForThumb(thumbTop);
}

namespace {
using layout::Node;

std::u16string_view firstLayoutError(const Node& node, const detail::UiState& state) {
    if (!node.validationError.empty()) return node.validationError;
    if (node.kind == Node::Kind::component) {
        auto id = state.layoutId(node.component);
        if (!id || !state.find(*id)) return u"Layout component must exist in this UI";
    }
    for (const auto& child : node.children) {
        if (auto error = firstLayoutError(child, state); !error.empty()) return error;
    }
    return {};
}

bool layoutBuildFailed(const Node& node) {
    return node.status == Status::failed || std::ranges::any_of(node.children, layoutBuildFailed);
}

void translate(Placement& p, int dx, int dy) {
    auto move = [&](Rect& r) { r.x += dx; r.y += dy; };
    move(p.bounds);
    if (p.clipped) move(p.clip);
    move(p.sliderTrack);
    move(p.view.text); move(p.view.track); move(p.view.thumb);
    move(p.progressTrack); move(p.progressFill);
    for (auto& option : p.options) move(option);
    for (auto* lines : {&p.lines, &p.labelLines, &p.descriptionLines, &p.errorLines})
        for (auto& line : *lines) move(line.bounds);
    for (auto& column : p.columnLayout.columns) move(column.bounds);
    move(p.columnLayout.track); move(p.columnLayout.thumb);
}
struct Arranger {
    detail::UiState& ui;
    const Appearance& appearance;
    detail::LayoutMeasure& measure;
    float scale;
    ScrollState& scroll;
    std::string_view reveal;
    Frame frame;
    bool measuring = false;
    bool inModal = false;  // placing the open dialog's content
    int d(int v) const { return static_cast<int>(std::lround(v * scale)); }
    int pixels(int size) const { return static_cast<int>(std::lround((size ? size / 16.f : 1.f) * ui.presentation().textSize * scale)); }

    std::vector<const Node*> retainedChildren(const Node& node) const {
        std::vector<const Node*> children;
        for (const auto& child : node.children)
            if (child.kind != Node::Kind::component || !ui.retiredComponent(child.component)) children.push_back(&child);
        return children;
    }

    int componentWidth(const Node& node) {
        auto id = node.kind == Node::Kind::component ? ui.layoutId(node.component) : std::nullopt;
        auto control = id ? ui.find(*id) : nullptr;
        if (!control) return -1;
        Placement p;
        p.textSize = pixels(node.textSize);
        detail::ComponentLayout context{ui, *control, appearance, measure, p, 0, scale};
        return detail::componentType(control->kind).naturalWidth(context);
    }
    Placement build(const Node& node, int width) {
        auto id = ui.layoutId(node.component);
        const auto* control = id ? ui.find(*id) : nullptr;
        if (!control) throw std::logic_error("Validated layout component became unavailable during arrangement");
        Placement p;
        p.id = control->id; p.kind = control->kind;
        p.component = node.component;
        p.textSize = pixels(node.textSize);
        detail::ComponentLayout context{ui, *control, appearance, measure, p, width, scale, !measuring};
        context.drawingHeight = d(node.drawingHeight);
        context.verticalHeight = d(node.verticalHeight);
        detail::componentType(control->kind).arrange(context);
        return p;
    }

    int height(const Node& node, int width) {
        switch (node.kind) {
        case Node::Kind::component: {
            auto id = ui.layoutId(node.component);
            if (ui.retiredComponent(node.component)) return 0;
            if (id && ui.available(*id).status == Status::hidden) return 0;
            bool previous = measuring; measuring = true;
            int result = build(node, width).bounds.h;
            measuring = previous; return result;
        }
        case Node::Kind::scroll: return node.scrollHeight ? d(node.scrollHeight) : 0;
        default: {
            std::vector<Placement> scratch;
            bool previous = measuring; measuring = true;
            int result = place(node, {0, 0, width, 0}, scratch);
            measuring = previous; return result;
        }
        }
    }
    // Places node into r (r.h ignored except for scroll); returns the used height.
    int place(const Node& node, Rect r, std::vector<Placement>& out) {
        int pad = d(node.padding), gap = d(node.gap);
        switch (node.kind) {
        case Node::Kind::component: {
            auto id = ui.layoutId(node.component);
            if (ui.retiredComponent(node.component)) return 0;
            if (id && ui.available(*id).status == Status::hidden) return 0;
            auto p = build(node, r.w);
            translate(p, r.x, r.y);
            if (p.vertical) {
                // A vertical label never draws outside its own box; too many columns scroll sideways inside it.
                p.clip = p.bounds; p.clipped = true;
                if (!measuring && p.columnLayout.maximum > 0) {
                    ScrollRegion region; region.state = &ui.verticalScroll(p.id); region.horizontal = true;
                    region.component = p.component;
                    region.viewport = region.clip = p.bounds;
                    region.extent = p.columnLayout.extent; region.maximum = p.columnLayout.maximum; region.offset = p.columnLayout.offset;
                    region.track = p.columnLayout.track; region.thumb = p.columnLayout.thumb;
                    frame.regions.push_back(region);
                }
            }
            if (p.multiline && !measuring) frame.regions.push_back(fieldRegion(p));
            out.push_back(std::move(p));
            return out.back().bounds.h;
        }
        case Node::Kind::column: {
            int y = r.y + pad;
            bool first = true;
            for (const auto& child : node.children) {
                int used = place(child, {r.x + pad, first ? y : y + gap, r.w - 2 * pad, 0}, out);
                if (used == 0) continue;
                y += (first ? 0 : gap) + used;
                first = false;
            }
            return y - r.y + pad;
        }
        case Node::Kind::row: {
            auto children = retainedChildren(node);
            int fixed = 0, flexible = 0;
            for (const auto* entry : children) {
                const auto& child = *entry;
                if (auto width = componentWidth(child); width >= 0) fixed += width; else ++flexible;
            }
            int totalGap = gap * std::max(0, static_cast<int>(children.size()) - 1);
            int share = flexible ? std::max(0, (r.w - fixed - totalGap) / flexible) : 0;
            std::vector<int> widths, heights;
            int x = r.x, tallest = 0;
            for (const auto* entry : children) {
                const auto& child = *entry;
                auto natural = componentWidth(child);
                widths.push_back(natural >= 0 ? std::min(natural, std::max(0, r.x + r.w - x)) : share);
                heights.push_back(height(child, widths.back()));
                tallest = std::max(tallest, heights.back());
                x += widths.back() + gap;
            }
            x = r.x;
            for (std::size_t i = 0; i < children.size(); ++i) {  // centered on the cross axis
                place(*children[i], {x, r.y + (tallest - heights[i]) / 2, widths[i], 0}, out);
                x += widths[i] + gap;
            }
            return tallest;
        }
        case Node::Kind::grid: {
            auto children = retainedChildren(node);
            int min = d(node.minColumn), n = static_cast<int>(children.size());
            int columns = std::clamp((r.w + gap) / std::max(1, min + gap), 1, std::max(1, n));
            int w = (r.w - gap * (columns - 1)) / columns, y = r.y;
            for (int start = 0; start < n; start += columns) {
                int tallest = 0;
                for (int c = 0; c < columns && start + c < n; ++c)
                    tallest = std::max(tallest, place(*children[start + c], {r.x + c * (w + gap), y, w, 0}, out));
                y += tallest + (start + columns < n ? gap : 0);
            }
            return y - r.y;
        }
        case Node::Kind::scroll:
            if (node.scrollHeight) r.h = d(node.scrollHeight);
            if (measuring) return r.h;
            return placeScroll(node, r, out);
        case Node::Kind::pinned: {
            int header = place(node.children[0], {r.x, r.y, r.w, 0}, out);
            place(node.children[1], {r.x, r.y + header, r.w, std::max(0, r.h - header)}, out);
            return r.h;
        }
        case Node::Kind::stack: {
            int tallest = 0;
            for (const auto& child : node.children) tallest = std::max(tallest, place(child, r, out));
            return tallest;
        }
        case Node::Kind::modal: {
            place(node.children[0], r, out);
            std::size_t selected = node.dialogs.size();
            for (std::size_t i = 0; i < node.dialogs.size(); ++i) {
                auto open = node.dialogs[i].isOpen();
                if (open && *open.get()) { selected = i; break; }
            }
            if (selected == node.dialogs.size()) return r.h;
            const auto& content = node.children[selected + 1];
            int margin = d(20), padding = d(20);
            int w = std::max(0, std::min(d(480), r.w - 2 * margin));
            int contentWidth = std::max(0, w - 2 * padding);
            int h = std::min(std::max(0, r.h - 2 * margin), height(content, contentWidth) + 2 * padding);
            Rect panel{r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h};
            frame.modal = true; frame.modalPanel = panel;
            std::vector<Placement> modalItems;
            auto regionStart = frame.regions.size();
            inModal = true;
            place(content, {panel.x + padding, panel.y + padding, contentWidth, std::max(0, h - 2 * padding)}, modalItems);
            inModal = false;
            for (auto i = regionStart; i < frame.regions.size(); ++i) {
                frame.regions[i].modalContent = true;
                frame.regions[i].clip = intersect(frame.regions[i].clip, panel);
            }
            for (auto& p : modalItems) {
                p.popup = true; p.dialog = true;
                p.clip = p.clipped ? intersect(p.clip, panel) : panel;
                p.clipped = true;
                frame.overlays.push_back(std::move(p));
            }
            return r.h;
        }
        }
        return 0;
    }
    // A multi-line field scrolls like any viewport: wheel, track and thumb find it among the regions.
    ScrollRegion fieldRegion(const Placement& p) {
        const auto& v = p.view;
        ScrollRegion region;
        region.state = &ui.lineScroll(p.id);
        region.component = p.component;
        region.textField = p.id; region.step = v.rowHeight; region.modalContent = inModal;
        region.viewport = region.clip = {v.text.x, v.text.y, v.track.x + v.track.w - v.text.x, v.text.h};
        region.track = v.track; region.thumb = v.thumb;
        const int count = static_cast<int>(v.lines.size()), visible = static_cast<int>(v.visible);
        region.extent = count * v.rowHeight;   // scrolling is by whole lines: a uniform row stands in for the gaps
        region.maximum = std::max(0, count - visible) * v.rowHeight;
        region.offset = static_cast<int>(v.first) * v.rowHeight;
        return region;
    }
    int placeScroll(const Node& node, Rect r, std::vector<Placement>& out) {
        const auto& child = node.children.front();
        auto& state = node.scrollState ? *node.scrollState : scroll;
        int bar = d(10);
        // A scrolling text is framed by the focus ring at the edge of its viewport: it keeps a ring's thickness from the
        // sides whether or not it is focused (when it does not overflow it cannot be focused, and stays as padded).
        const int side = node.scrollableText ? detail::focusRingWidth(ui, appearance, scale) : 0;
        int content = height(child, std::max(0, r.w - 2 * side));
        int width = content > r.h ? std::max(0, r.w - bar - d(4)) : r.w;
        if (width != r.w) content = height(child, std::max(0, width - 2 * side));
        std::vector<Placement> placed;
        auto regionStart = frame.regions.size();
        place(child, {r.x + side, r.y, std::max(0, width - 2 * side), 0}, placed);
        ScrollRegion region; region.state = &state; region.viewport = region.clip = r;
        region.extent = content;
        region.maximum = std::max(0, content - r.h);
        if (child.kind == Node::Kind::component && placed.size() == 1) region.component = placed.front().component;
        if (node.scrollableText && placed.size() == 1) {  // one Up/Down step is one row, line spacing included
            const auto* label = ui.find(placed.front().id);
            ui.setScrollableText(placed.front().id, state, region.maximum,
                                   detail::textRow(measure.lineHeight(placed.front().textSize), label ? label->lineSpacing : 1.0));
        }
        int offset = std::clamp(state.offset, 0, region.maximum);
        bool sizeChanged = state.textSize != 0 && state.textSize != ui.presentation().textSize;
        auto targetId = !reveal.empty() ? reveal : (sizeChanged ? std::string_view(ui.focused()) : std::string_view{});
        const auto revealTarget = targetId.empty() ? placed.end() :
            std::find_if(placed.begin(), placed.end(), [&](const Placement& p) { return p.id == targetId; });
        if (sizeChanged && revealTarget == placed.end() && !state.anchorId.empty()) {
            auto it = std::find_if(placed.begin(), placed.end(), [&](const Placement& p) { return p.id == state.anchorId; });
            if (it != placed.end()) {
                Rect target = it->bounds;
                if (!state.anchorItem.empty()) {
                    auto semantic = ui.describe(it->id);
                    if (semantic) for (std::size_t i = 0; i < semantic->items.size() && i < it->options.size(); ++i)
                        if (semantic->items[i].value.id == state.anchorItem) { target = it->options[i]; break; }
                }
                offset = std::clamp(target.y - r.y, 0, region.maximum);
            }
        }
        if (revealTarget != placed.end()) {
            auto target = revealTarget->bounds;
            if (detail::componentType(revealTarget->kind).hasRowCursor()) {
                auto s = ui.describe(revealTarget->id);
                if (s && s->candidate) {
                    for (std::size_t i = 0; i < s->items.size() && i < revealTarget->options.size(); ++i)
                        if (s->items[i].value == *s->candidate) { target = revealTarget->options[i]; break; }
                }
            }
            int top = target.y - r.y, bottom = top + target.h;
            if (top < offset || target.h > r.h) offset = top;
            else if (bottom > offset + r.h) offset = bottom - r.h;
            offset = std::clamp(offset, 0, region.maximum);
        }
        state.textSize = ui.presentation().textSize;
        state.anchorId.clear(); state.anchorItem.clear();
        int best = std::numeric_limits<int>::max();
        for (const auto& p : placed) {
            if (detail::componentType(p.kind).hasRowCursor() && !p.options.empty()) {
                auto semantic = ui.describe(p.id);
                if (semantic) for (std::size_t i = 0; i < p.options.size() && i < semantic->items.size(); ++i) {
                    const auto& row = p.options[i];
                    if (row.y + row.h > r.y + offset && row.y < best) {
                        best = row.y; state.anchorId = p.id; state.anchorItem = semantic->items[i].value.id;
                    }
                }
            } else if (p.bounds.y + p.bounds.h > r.y + offset && p.bounds.y < best) {
                best = p.bounds.y; state.anchorId = p.id; state.anchorItem.clear();
            }
        }
        // Revealing the focused source during arrangement (resize, DPI change) is layout, not
        // scroll input: an open popup or tooltip stays and follows its anchor (B04, D01).
        state.offset = region.offset = offset;
        for (auto& p : placed) {
            translate(p, 0, -offset);
            p.clip = p.clipped ? intersect(p.clip, r) : r;
            p.clipped = true;
            out.push_back(std::move(p));
        }
        // Nested viewports move with their content and inherit every ancestor's clip.
        for (std::size_t i = regionStart; i < frame.regions.size(); ++i) {
            auto& inner = frame.regions[i];
            inner.viewport.y -= offset; inner.clip.y -= offset;
            inner.track.y -= offset; inner.thumb.y -= offset;
            inner.clip = intersect(inner.clip, r);
        }
        if (region.maximum > 0) {
            region.track = {r.x + r.w - bar, r.y, bar, r.h};
            int thumb = std::min(r.h, std::max(d(24), r.h * r.h / std::max(1, content)));
            region.thumb = {region.track.x, r.y + (r.h - thumb) * offset / region.maximum, bar, thumb};
        }
        frame.regions.insert(frame.regions.begin() + regionStart, region);
        return r.h;
    }
};
// Where a keyboard-opened menu hangs: what the component's type says (a text field's caret line, a list's current row), else the component.
Rect keyboardAnchor(detail::UiState& state, const Placement& target, const std::optional<OptionValue>& item, int rowInset) {
    if (auto anchor = detail::componentType(target.kind).keyboardAnchor(state, target, item, rowInset)) return *anchor;
    auto visible = intersect(target.bounds, target.clip);
    if (visible.w <= 0 || visible.h <= 0) visible = target.bounds;
    return {visible.x, visible.y, 0, visible.h};
}
// The open context menu is one overlay above everything: placed beside its anchor, flipped left and
// up when the window edge is in the way, scrollable when even then it does not fit.
void placeMenu(Frame& frame, detail::UiState& state, const Appearance& appearance, detail::LayoutMeasure& measure,
                int width, int height, float scale) {
    auto view = state.menuView();
    if (!view) return;
    const auto look = detail::AppearanceCalls(appearance, state).componentPresentation(state.presentation().density);
    auto d = [&](int value) { return std::max(1, static_cast<int>(std::lround(value * scale))); };
    const Placement* target = detail::findPlacement(frame, view->target);
    const int pixels = target && target->textSize ? target->textSize : static_cast<int>(std::lround(state.presentation().textSize * scale));
    const int line = measure.lineHeight(pixels);
    const int rowHeight = std::max(d(24), line + d(look.gap)), separatorHeight = d(look.gap);
    const int padX = d(look.gap) + d(look.gapSmall), padY = d(look.gapSmall), border = d(look.thin), hintGap = d(24);
    int labelWidth = 0, hintWidth = 0, rowsHeight = 0;
    for (const auto& entry : view->entries) {
        rowsHeight += entry.separator ? separatorHeight : rowHeight;
        if (entry.separator) continue;
        labelWidth = std::max(labelWidth, static_cast<int>(std::ceil(measure.measure(entry.label, pixels).width)));
        if (!entry.hint.empty()) hintWidth = std::max(hintWidth, static_cast<int>(std::ceil(measure.measure(entry.hint, pixels).width)));
    }
    const int extent = rowsHeight + 2 * padY;
    const int fullHeight = extent + 2 * border;
    const int w = std::min(width, std::max(d(96), labelWidth + (hintWidth ? hintGap + hintWidth : 0) + 2 * padX + 2 * border));
    Rect anchor{0, 0, 0, 0};
    if (view->at) anchor = {view->at->x, view->at->y, 0, 0};
    else if (target) anchor = keyboardAnchor(state, *target, view->anchorItem, d(look.gap));
    int x = anchor.x;
    if (x + w > width) x = anchor.x - w;
    x = std::clamp(x, 0, std::max(0, width - w));
    const int below = anchor.y + anchor.h, spaceBelow = height - below, spaceAbove = anchor.y;
    int h = std::min(fullHeight, height), y;
    if (fullHeight <= spaceBelow) y = below;
    else if (fullHeight <= spaceAbove) y = anchor.y - fullHeight;
    else if (spaceBelow >= h) y = below;
    else if (spaceAbove >= h) y = anchor.y - h;
    else y = std::clamp(below, 0, std::max(0, height - h));
    Placement popup;
    popup.id = detail::makeMenuNodeId(view->target); popup.kind = target ? target->kind : ComponentKind::label;
    popup.component = state.layoutHandle(view->target);
    popup.menu = popup.popup = true;
    popup.textSize = pixels; popup.menuPad = padX;
    popup.bounds = {x, y, w, h}; popup.clip = {0, 0, width, height}; popup.clipped = true;
    const Rect inner{x + border, y + border, std::max(0, w - 2 * border), std::max(0, h - 2 * border)};
    popup.menuInner = inner;
    const int maximum = std::max(0, extent - inner.h);
    popup.menuMaximum = maximum;
    auto* scroll = state.menuScroll();
    int offset = scroll ? std::clamp(scroll->offset, 0, maximum) : 0;
    if (scroll && state.menuReveal()) {
        int top = 0;
        for (const auto& entry : view->entries) {
            const int rh = entry.separator ? separatorHeight : rowHeight;
            if (!entry.separator && entry.id == view->highlighted) {
                if (top < offset) offset = top;
                else if (top + rh + 2 * padY > offset + inner.h) offset = top + rh + 2 * padY - inner.h;
                break;
            }
            top += rh;
        }
        offset = std::clamp(offset, 0, maximum);
    }
    if (scroll) scroll->offset = offset;
    const int bar = maximum ? d(6) : 0;
    int rowY = inner.y + padY - offset;
    for (const auto& entry : view->entries) {
        const int rh = entry.separator ? separatorHeight : rowHeight;
        popup.menuRows.push_back({entry.id, {inner.x, rowY, std::max(0, inner.w - bar), rh}, entry.label, entry.hint,
                                   entry.separator, entry.enabled, !entry.separator && entry.id == view->highlighted});
        rowY += rh;
    }
    if (maximum) {
        popup.menuTrack = {inner.x + inner.w - bar, inner.y, bar, inner.h};
        const int thumb = std::min(inner.h, std::max(d(24), inner.h * inner.h / std::max(1, extent)));
        popup.menuThumb = {popup.menuTrack.x, inner.y + (inner.h - thumb) * offset / maximum, bar, thumb};
    }
    frame.overlays.push_back(std::move(popup));
}
}

static Frame arrangeFrame(const layout::Node& root, Ui& ui, const Appearance& appearance, detail::LayoutMeasure& measure,
                          int width, int height, float scale, ScrollState& scroll, std::string_view reveal) {
    detail::UiState::OperationScope operation(&detail::access(ui));
    Arranger a{detail::access(ui), appearance, measure, scale, scroll, reveal, {}};
    Rect window{0, 0, width, height};
    a.frame.viewport = window;
    a.ui.bindFrameOwner(a.frame);
    std::vector<Placement> items;
    a.place(root, window, items);
    for (auto& p : items) {
        p.clip = p.clipped ? intersect(p.clip, window) : window;
    }
    a.frame.items = std::move(items);
    for (auto& region : a.frame.regions) region.clip = intersect(region.clip, window);
    // The frame-level scroll fields describe the page, never a sideways-scrolling label or a text field.
    auto pageRegion = std::find_if(a.frame.regions.begin(), a.frame.regions.end(), [](const ScrollRegion& r) { return !r.horizontal && r.textField.empty(); });
    if (pageRegion != a.frame.regions.end()) {
        const auto& outer = *pageRegion;
        a.frame.viewport = outer.viewport; a.frame.track = outer.track; a.frame.thumb = outer.thumb;
        a.frame.extent = outer.extent; a.frame.maximum = outer.maximum; a.frame.offset = outer.offset;
    }
    // Overlay placement is relative to its visible source, but clipped to the window, not its scroll region.
    auto popupSources = a.frame.modal ? a.frame.overlays : a.frame.items;
    for (const auto& source : popupSources) {
        if (!detail::componentType(source.kind).opensPopup()) continue;
        auto s = detail::access(ui).describe(source.id);
        if (!s || !s->expanded) continue;
        if (intersect(source.bounds, source.clip).h <= 0 || intersect(source.bounds, source.clip).w <= 0) {
            detail::access(ui).closePopup();
            continue;
        }
        Placement popup; popup.id = source.id; popup.kind = source.kind; popup.popup = true; popup.dropdownPanel = true;
        popup.component = source.component;
        popup.textSize = source.textSize; popup.clip = window;
        int row = std::max(static_cast<int>(std::lround(24 * scale)), measure.lineHeight(popup.textSize) + static_cast<int>(std::lround(detail::AppearanceCalls(appearance, a.ui).componentPresentation(ui.presentation().density).gap * scale)));
        int h = std::min(height, row * std::max(1, std::min(10, static_cast<int>(s->items.size()))));
        int w = std::min(width, source.bounds.w);
        int x = std::clamp(source.bounds.x, 0, std::max(0, width - w));
        int below = std::clamp(source.bounds.y + source.bounds.h, 0, height);
        int above = std::clamp(source.bounds.y, 0, height);
        int belowSpace = height - below;
        if (h > belowSpace && h > above) h = std::max(belowSpace, above);
        int y = h <= belowSpace ? below : above - h;
        popup.bounds = {x, y, w, h};
        if (s->items.empty()) popup.lines.push_back({{x + static_cast<int>(std::lround(detail::AppearanceCalls(appearance, a.ui).componentPresentation(ui.presentation().density).gap * scale)), y + (row - measure.lineHeight(popup.textSize)) / 2, w, measure.lineHeight(popup.textSize)}, detail::AppearanceCalls(appearance, a.ui).componentPresentation(ui.presentation().density).noOptions});
        const auto parts = detail::access(ui).popupAt(source.id);
        auto& state = parts.scroll;
        int extent = row * static_cast<int>(s->items.size());
        int maximum = std::max(0, extent - h);
        state.offset = std::clamp(state.offset, 0, maximum);
        if (std::exchange(parts.reveal, false) && s->candidate) {
            for (std::size_t i=0; i<s->items.size(); ++i) if (s->items[i].value == *s->candidate) {
                int top = static_cast<int>(i) * row;
                if (top < state.offset) state.offset = top;
                else if (top + row > state.offset + h) state.offset = std::min(maximum, top + row - h);
                break;
            }
        }
        int bar = maximum ? std::max(1, static_cast<int>(std::lround(8 * scale))) : 0;
        popup.clip = popup.bounds;
        std::size_t first = state.offset / row;
        if (first) --first;
        std::size_t last = std::min(s->items.size(), static_cast<std::size_t>((state.offset + h + row - 1) / row + 1));
        popup.optionStart = first;
        for (std::size_t i = first; i < last; ++i) {
            Rect r{x, y + static_cast<int>(i) * row - state.offset, w - bar, row};
            popup.options.push_back(r);
            popup.lines.push_back({{r.x + static_cast<int>(std::lround(detail::AppearanceCalls(appearance, a.ui).componentPresentation(ui.presentation().density).gap * scale)), r.y + (row - measure.lineHeight(popup.textSize)) / 2, std::max(0, r.w - static_cast<int>(std::lround(detail::AppearanceCalls(appearance, a.ui).componentPresentation(ui.presentation().density).bodySpacing * scale))), measure.lineHeight(popup.textSize)}, s->items[i].label});
        }
        if (maximum) {
            ScrollRegion region; region.state=&state; region.viewport=region.clip=popup.bounds;
            region.component = source.component;
            region.track={x+w-bar,y,bar,h}; region.extent=extent; region.maximum=maximum; region.offset=state.offset;
            int thumb=std::min(h,std::max(static_cast<int>(std::lround(24*scale)),h*h/extent));
            region.thumb={region.track.x,y+(h-thumb)*state.offset/maximum,bar,thumb};
            a.frame.regions.push_back(region);
        }
        a.frame.overlays.push_back(std::move(popup));
    }
    // Tooltip content follows its source's appearance and is transparent to hit testing.
    if (!a.frame.modal) for (const auto& source : a.frame.items) {
        const auto* text = detail::access(ui).tooltipText(source.id);
        auto visible = intersect(source.bounds, source.clip);
        if (!text || visible.w <= 0 || visible.h <= 0) continue;
        int margin = std::max(1, static_cast<int>(std::lround(8 * scale)));
        int pad = margin;
        int w = std::max(0, std::min(width - 2 * margin, static_cast<int>(std::lround(320 * scale))));
        int lineHeight = measure.lineHeight(source.textSize);
        auto lines = detail::wrapStyled(measure, *text, source.textSize, std::max(1, w - 2 * pad), {});
        int h = std::min(height, static_cast<int>(lines.size()) * lineHeight + 2 * pad);
        int x = std::clamp(visible.x, 0, std::max(0, width - w));
        int y = visible.y + visible.h + h <= height ? visible.y + visible.h : visible.y - h;
        y = std::clamp(y, 0, std::max(0, height - h));
        Placement popup; popup.id = source.id; popup.kind = source.kind; popup.popup = popup.tooltip = true;
        popup.textSize = source.textSize; popup.bounds = {x, y, w, h}; popup.clip = window;
        for (std::size_t i = 0; i < lines.size(); ++i)
            popup.lines.push_back({{x + pad, y + pad + static_cast<int>(i) * lineHeight,
                                    std::max(0, w - 2 * pad), lineHeight}, std::move(lines[i])});
        a.frame.overlays.push_back(std::move(popup));
    }
    placeMenu(a.frame, detail::access(ui), appearance, measure, width, height, scale);
    std::map<Id, bool, std::less<>> visibility;
    auto visible = [](Rect bounds, Rect clip) { auto area = intersect(bounds, clip); return area.w > 0 && area.h > 0; };
    auto record = [&](const Placement& p) {
        visibility[p.id] = visibility[p.id] || visible(p.bounds, p.clip);
        if (!detail::componentType(p.kind).labelsInPlacement()) return;
        for (const auto& control : a.ui.controls()) {
            if (control.target != p.id || a.ui.available(control.id, true).status == Status::notFound) continue;
            const std::vector<Line>* lines = nullptr;
            if (control.labelKind == LabelKind::name) lines = &p.labelLines;
            else if (control.labelKind == LabelKind::description) lines = &p.descriptionLines;
            else if (control.labelKind == LabelKind::error) lines = &p.errorLines;
            if (lines) for (const auto& line : *lines)
                visibility[control.id] = visibility[control.id] || visible(line.bounds, p.clip);
        }
    };
    for (const auto& item : a.frame.items) record(item);
    for (const auto& item : a.frame.overlays) if (!item.tooltip && !item.menu) record(item);
    a.ui.frameVisibility(std::move(visibility));
    a.ui.semanticFrame(a.frame);
    for (const auto& item : a.frame.items) a.ui.arrangeDrawing(item, appearance, scale, measure);
    for (const auto& item : a.frame.overlays) if (item.dialog) a.ui.arrangeDrawing(item, appearance, scale, measure);
    a.ui.hoverRefresh(a.frame);  // scrolling and reflow move components under a resting pointer
    a.ui.sliderTrackRefresh(a.frame);  // a held slider thumb is drawn on this frame's track
    return std::move(a.frame);
}

Frame arrange(const layout::Node& root, Ui& ui, const Appearance& appearance, TextMeasure& measure,
              int width, int height, float scale, ScrollState& scroll, std::string_view reveal) {
    auto& state = detail::access(ui);
    Frame frame;
    auto result = detail::UiState::publicOperation(&state, [&]() -> Result {
        if (state.drawing()) return {};
        if (layoutBuildFailed(root)) {
            state.stop(StopReasonKind::internalError, "layout builder", {});
            return {Status::failed, {}};
        }
        if (auto error = firstLayoutError(root, state); !error.empty())
            return state.rejectUsage("arrange", std::u16string(error));
        detail::LayoutMeasure metrics(measure, &state);
        frame = arrangeFrame(root, ui, appearance, metrics, width, height, scale, scroll, reveal);
        state.deliverDrawingUsageDiagnostics();
        return {};
    });
    if (!result) frame = {};
    frame.result = std::move(result);
    return frame;
}
}
