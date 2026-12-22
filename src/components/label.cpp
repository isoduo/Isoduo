// The label component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../field_connection.hpp"
#include "../justify.hpp"
#include "../vertical.hpp"
#include <cmath>
#include <stdexcept>

namespace isoduo {
namespace detail {
// A bound label's read, and the cancellation of its source subscription (empty for a read function alone). The label reads
// owner data on demand, so it never holds a copy of the text. And the sideways reading position of vertical writing, which
// layout regions point to.
struct LabelState final : InstanceState {
    std::function<std::u16string()> read;
    StoredCallback<std::function<void()>> disconnect;
    ScrollState scroll;
    void unsubscribe() override { if (disconnect) disconnect.get()(); }
};
template <> struct TypeModule<LabelHandle> {
    using State = LabelState;
    // The text the label shows instead of its own value; nullopt: the value.
    static std::optional<std::u16string> shownText(const ComponentRead& c) {
        if (c.component().labelKind == LabelKind::error) return c.labelTargetError();
        const auto* state = c.state<State>();
        if (state && state->read) return c.readSource(state->read, "Label::displayText: read");
        return std::nullopt;
    }
    // ---- Operations. Each declaration borrows its arguments until it has run. All are owner configuration. The text flow
    // ones are shared with text fields (detail::textFlowOperation, components/module.hpp).
    // With `subscribe`, the owner's notifications ask for a repaint until the Ui ends or the label is bound again;
    // binding again cancels the previous subscription once the new one exists (replaceSource: a throwing subscribe keeps
    // the old binding).
    static Result bind(ComponentWrite& c, std::function<std::u16string()> read,
                       decltype(Source<std::u16string>::subscribe) subscribe) {
        auto* state = c.state<State>();
        if (!state) throw std::logic_error("Component has no label state");
        if (subscribe) {
            auto changed = c.sourceNotification();
            return c.replaceSource(state->read, state->disconnect.get(), std::move(read),
                                   [&](const auto&) { return subscribe(changed); });
        }
        state->read = std::move(read);
        return c.unsubscribe(std::exchange(state->disconnect.get(), {}), "bindText: unsubscribe");
    }
    static auto connectReader(std::function<std::u16string()>& read) {
        return Operation{"LabelHandle::connectSource",
            [&read](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (!read) return usage(u"A label source requires a reader");
                return {};
            },
            [&read](ComponentWrite& c) { return bind(c, std::move(read), {}); }};
    }
    static auto connectSource(Source<std::u16string>& source) {
        return Operation{"LabelHandle::connectSource",
            [&source](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (!source.read || !source.subscribe) return usage(u"A label source requires read and subscribe");
                return {};
            },
            [&source](ComponentWrite& c) {
                return bind(c, std::move(source.read), std::move(source.subscribe));
            }};
    }
    // A changed writing property asks the host for a new frame.
    template <class Value> static void write(ComponentWrite& c, Value ComponentConfig::*property, Value value) {
        auto& component = c.component();
        if (component.*property == value) return;
        component.*property = value;
        c.invalidate();
    }
    static auto setWritingMode(WritingMode mode) {
        return Operation{"LabelHandle::setWritingMode",
            [mode](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (mode != WritingMode::horizontal && mode != WritingMode::vertical)
                    return usage(u"Unknown writing mode");
                return {};
            },
            [mode](ComponentWrite& c) -> Result { write(c, &ComponentConfig::writingMode, mode); return {}; }};
    }
    static auto setVerticalDigits(int digits) {
        return Operation{"LabelHandle::setVerticalDigits",
            [digits](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (digits < 0 || digits > maxVerticalDigits)
                    return usage(u"verticalDigits must be between 0 and 3");
                return {};
            },
            [digits](ComponentWrite& c) -> Result { write(c, &ComponentConfig::verticalDigits, digits); return {}; }};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: not a label's verb.
    static std::optional<Result> perform(const PerformContext& context) {
        if (context.ref.item) return std::nullopt;
        auto c = context.write();
        const Id id = context.ref.id;  // a callback may change the caller's reference
        if (context.verb == Verb::setWritingMode || context.verb == Verb::setVerticalDigits) {
            // These act for a user: not on a hidden label, nor behind a modal dialog.
            if (auto access = c.available(); !access) return access;
            if (context.verb == Verb::setWritingMode) {
                if (const auto* mode = std::get_if<WritingMode>(&context.argument))
                    return c.perform(setWritingMode(*mode));
            } else if (const auto* digits = std::get_if<int>(&context.argument))
                return c.perform(setVerticalDigits(*digits));
            return Result{Status::invalidValue, {}};
        }
        if (!isFlowVerb(context.verb)) return std::nullopt;
        const auto flow = [&](std::string_view name, const auto* value) -> Result {
            if (!value) return context.invalidArgument();
            return c.perform(textFlowOperation(name, *value));
        };
        if (context.verb == Verb::setTextAlign) return flow("setTextAlign", std::get_if<TextAlign>(&context.argument));
        if (context.verb == Verb::setJustifyMethod) return flow("setJustifyMethod", std::get_if<JustifyMethod>(&context.argument));
        if (context.verb == Verb::setLineSpacing) return flow("setLineSpacing", std::get_if<double>(&context.argument));
        return flow("setParagraphSpacing", std::get_if<int>(&context.argument));
    }
};

namespace {
using Module = TypeModule<LabelHandle>;
// A label's text laid out with its alignment, line spacing and paragraph spacing. Lines carry the box
// the glyphs occupy: x is where the (aligned) text starts, y its top inside the row, h the font's line
// height. A left-aligned line keeps the full width as before; the others are as wide as their text.
struct Flowed { std::vector<Line> lines; int height = 0; };
Flowed flowedBlock(LayoutMeasure& measure, std::u16string_view text, int size, int width, const Component& component, float scale, TextAlign align) {
    Flowed out;
    if (text.empty()) return out;
    const int line = measure.lineHeight(size), row = textRow(line, component.lineSpacing), gap = paragraphGap(component, scale);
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
            if (auto stretched = justifyLine(measure, pieces[i].text, size, measure.measure(pieces[i].text, size), static_cast<float>(width), component.justifyMethod))
                placed.segments = std::move(stretched->segments);
        }
        out.lines.push_back(std::move(placed));
        y += row;
        if (i + 1 < pieces.size() && !pieces[i].soft) y += gap;
    }
    out.height = y;
    return out;
}
// Columns of the given height from right to left; the box is as wide as its columns or the space offered,
// and scrolls sideways (offset counted from the right edge) when the columns are wider.
void arrangeVertical(ComponentLayout& c) {
    auto write = c.write();
    auto* instance = write.state<Module::State>();
    if (!instance) throw std::logic_error("Component has no label state");
    auto& p = c.placement;
    p.vertical = true;
    const int em = std::max(1, p.textSize);
    const auto params = verticalParams(c.component, c.scale);
    const int pitch = std::max(1, static_cast<int>(std::lround(c.measure.lineHeight(em) * params.lineSpacing)));
    const int bar = scaled(c.scale, 10), gap = scaled(c.scale, 4);
    // The label's source may add components, which moves the record c.component names: from here the record is the one
    // the read layer finds again.
    const auto read = c.read();
    const auto text = read.text();
    const auto& component = read.component();
    auto contentWidth = [&](const std::vector<VerticalColumn>& columns) {
        int width = 0;
        for (std::size_t i = 0; i < columns.size(); ++i) width += pitch + (columns[i].lastInParagraph && i + 1 < columns.size() ? params.paragraphSpacing : 0);
        return width;
    };
    auto columns = flowVertical(c.measure, text, em, component.verticalDigits, c.verticalHeight);
    int content = contentWidth(columns);
    const bool sideways = content > c.width;
    // A label that scrolls can take focus and is framed by the ring at the edge of its box: the columns, the bar and
    // the reading position all keep a ring's thickness from that edge (the same room is kept focused or not).
    const int ring = sideways ? read.focusRingWidth(c.appearance, c.scale) : 0;
    const int barRoom = sideways ? bar + gap : 0;
    if (sideways && c.verticalHeight > 0) {  // the bar and the ring take some of the height: wrap again for the shorter columns
        columns = flowVertical(c.measure, text, em, component.verticalDigits, std::max(em, c.verticalHeight - barRoom - 2 * ring));
        content = contentWidth(columns);
    }
    int tallest = 0;
    for (const auto& column : columns) tallest = std::max(tallest, column.bounds.h);
    const int area = c.verticalHeight > 0 ? std::max(0, c.verticalHeight - barRoom - 2 * ring) : tallest;
    const int width = std::min(content, c.width), view = std::max(0, width - 2 * ring), maximum = std::max(0, content - view);
    auto& state = instance->scroll;
    const int offset = std::clamp(state.offset, 0, maximum);
    if (c.settle) { state.offset = offset; write.setVerticalScroll(state, maximum, pitch); }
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
void paintVertical(ComponentPaint& c, Color color) {
    const auto& v = c.placement.columnLayout;
    const auto text = c.read().text();
    const bool error = c.semantics.labelKind == LabelKind::error;
    if (error) c.role(PaintRole::errorText);
    for (const auto& column : v.columns) {
        if (column.bounds.x + column.bounds.w <= c.placement.clip.x || column.bounds.x >= c.placement.clip.x + c.placement.clip.w) continue;
        for (const auto& piece : column.pieces) {
            Rect cell = piece.form == VerticalForm::sideways ? Rect{column.bounds.x, column.bounds.y + piece.y, v.pitch, piece.advance}
                                                             : Rect{column.bounds.x + (v.pitch - v.em) / 2, column.bounds.y + piece.y, v.em, v.em};
            c.verticalText(std::u16string_view(text).substr(piece.begin, piece.end - piece.begin), piece.form, v.em, cell, color);
        }
    }
    if (error) c.role(PaintRole::content);
}
class Label final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        s.name = s.value; s.writingMode = c.component().writingMode; s.verticalDigits = c.component().verticalDigits;
    }
    bool supportsState(ComponentState state) const override { return supports(state, {ComponentState::normal}); }
    std::optional<std::u16string> displayText(const ComponentRead& c) const override { return Module::shownText(c); }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        if (!c.item) { out.push_back(Verb::setWritingMode); out.push_back(Verb::setVerticalDigits); }
        ComponentType::verbs(c, out);
        if (!c.item) flowVerbs(c, out);
    }
    std::optional<Result> perform(const PerformContext& c) const override { return Module::perform(c); }
    std::string_view name() const override { return "label"; }
    Role role() const override { return Role::label; }
    bool supportsTextFlow() const override { return true; }
    bool admitsDistribute() const override { return true; }
    bool supportsVerticalWriting() const override { return true; }
    bool acceptsError() const override { return false; }
    bool needsName() const override { return false; }
    bool handlesKey(const ComponentRead&, KeyPress) const override { return false; }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<LabelHandle>(); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        if (c.component.writingMode == WritingMode::vertical) { arrangeVertical(c); return; }  // justify/distribute read as top there (verticalParams)
        if (c.settle) c.write().clearVerticalScroll();
        // As in arrangeVertical: the source may add components, so the record is found again after it.
        const auto read = c.read();
        const auto text = read.text();
        const auto& component = read.component();
        auto flowed = flowedBlock(c.measure, text, p.textSize, c.width, component, c.scale, drawnTextAlign(component, read.settings()));
        p.lines = std::move(flowed.lines);
        p.bounds = {0, 0, c.width, flowed.height};
    }
    void paint(ComponentPaint& c) const override {
        if (c.focusVisible) {  // a scrolling text: the ring frames its viewport, the text slides under the band, never over it
            const auto shape = c.focusRing(c.placement.clip, scaled(c.scale, c.read().appearanceCalls(c.appearance).radius()), c.backdrop(), c.semantics.invalid);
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
}
const ComponentType& labelType() {
    static const Label type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using LabelModule = detail::TypeModule<LabelHandle>;
Query<LabelHandle> Ui::addLabel(ComponentConfig config) {
    return detail::add<LabelHandle>(state_.get(), ComponentKind::label, std::move(config), "Ui::addLabel");
}
Result LabelHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result LabelHandle::connectSource(std::function<std::u16string()> read) const {
    return detail::execute(*this, LabelModule::connectReader(read));
}
Result LabelHandle::connectSource(Source<std::u16string> source) const {
    return detail::execute(*this, LabelModule::connectSource(source));
}
Result LabelHandle::setWritingMode(WritingMode mode) const {
    return detail::execute(*this, LabelModule::setWritingMode(mode));
}
Query<WritingMode> LabelHandle::writingMode() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<WritingMode> {
        if (auto result = c.configurationAccess(true); !result) return {result.status, result.message, std::nullopt};
        return {Status::ok, {}, c.component().writingMode};
    });
}
Result LabelHandle::setVerticalDigits(int digits) const {
    return detail::execute(*this, LabelModule::setVerticalDigits(digits));
}
Query<int> LabelHandle::verticalDigits() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<int> {
        if (auto result = c.configurationAccess(true); !result) return {result.status, result.message, std::nullopt};
        return {Status::ok, {}, c.component().verticalDigits};
    });
}
Result LabelHandle::setTextAlign(TextAlign align) const {
    return detail::execute(*this, detail::textFlowOperation("setTextAlign", align));
}
Query<TextAlign> LabelHandle::textAlign() const { return semanticProperty(describe(), &ComponentSnapshot::textAlign); }
Result LabelHandle::setJustifyMethod(JustifyMethod method) const {
    return detail::execute(*this, detail::textFlowOperation("setJustifyMethod", method));
}
Query<JustifyMethod> LabelHandle::justifyMethod() const { return semanticProperty(describe(), &ComponentSnapshot::justifyMethod); }
Result LabelHandle::setLineSpacing(double multiple) const {
    return detail::execute(*this, detail::textFlowOperation("setLineSpacing", multiple));
}
Query<double> LabelHandle::lineSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::lineSpacing); }
Result LabelHandle::setParagraphSpacing(int dip) const {
    return detail::execute(*this, detail::textFlowOperation("setParagraphSpacing", dip));
}
Query<int> LabelHandle::paragraphSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::paragraphSpacing); }
Query<ComponentSnapshot> LabelHandle::describe() const {
    return detail::describeOf(*this);
}
}
#include "component_wall.hpp"
