// The label component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../field_connection.hpp"
#include "../justify.hpp"
#include "../vertical.hpp"
#include <cmath>
#include <stdexcept>

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<LabelHandle> {
    // ---- State: a bound label's read, and the cancellation of its source subscription (empty for a read function
    // alone). The label reads owner data on demand, so it never holds a copy of the text. And the sideways reading
    // position of vertical writing, which layout regions point to.
    struct State final : InstanceState {
        std::function<std::u16string()> read;
        std::function<void()> disconnect;
        ScrollState scroll;
        void unsubscribe() override { if (disconnect) disconnect(); }
    };
    // The text the label shows instead of its own value; nullopt: the value.
    static std::optional<std::u16string> shownText(const UiState& ui, const Component& c) {
        if (c.labelKind == LabelKind::error) {
            const auto it = ui.errors_.find(c.target);
            return it == ui.errors_.end() ? std::u16string{} : it->second;
        }
        const auto* state = ui.instanceState<State>(c.id);
        if (state && state->read) return ui.readSource(state->read, "Label::displayText: read");
        return std::nullopt;
    }
    // ---- Operations. Each declaration borrows its id and arguments until it has run. All are owner configuration. The
    // text flow ones are shared with text fields (UiState::textFlowOperation).
    // With `subscribe`, the owner's notifications ask for a repaint until the Ui ends or the label is bound again;
    // binding again cancels the previous subscription once the new one exists (replaceSource: a throwing subscribe keeps
    // the old binding).
    static Result bind(UiState& ui, const Id& id, std::function<std::u16string()> read,
                       decltype(Source<std::u16string>::subscribe) subscribe) {
        auto* state = ui.instanceState<State>(id);
        if (!state) throw std::logic_error("Component has no label state");
        if (subscribe) {
            auto changed = ui.sourceNotification(ui.componentLifetime(id), id);
            return ui.replaceSource(state->read, state->disconnect, std::move(read),
                                    [&](const auto&) { return subscribe(changed); });
        }
        state->read = std::move(read);
        if (auto disconnect = std::exchange(state->disconnect, {});
            disconnect && !ui.callApplication(Stop{"bindText: unsubscribe"}, std::array<bool*, 0>{}, disconnect))
            return {Status::failed, u"Unsubscription failed"};
        return {};
    }
    static auto connectReader(const Id& id, std::function<std::u16string()>& read) {
        return Operation{"LabelHandle::connectSource",
            [&id, &read](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (!read) return usage(u"A label source requires a reader");
                return {};
            },
            [&id, &read](UiState& ui) { return bind(ui, id, std::move(read), {}); }};
    }
    static auto connectSource(const Id& id, Source<std::u16string>& source) {
        return Operation{"LabelHandle::connectSource",
            [&id, &source](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (!source.read || !source.subscribe) return usage(u"A label source requires read and subscribe");
                return {};
            },
            [&id, &source](UiState& ui) {
                return bind(ui, id, std::move(source.read), std::move(source.subscribe));
            }};
    }
    // A changed writing property asks the host for a new frame.
    template <class Value> static void write(UiState& ui, const Id& id, Value ComponentConfig::*property, Value value) {
        auto* component = const_cast<Component*>(ui.find(id));
        if (component->*property == value) return;
        component->*property = value;
        ui.invalidate();
    }
    static auto setWritingMode(const Id& id, WritingMode mode) {
        return Operation{"LabelHandle::setWritingMode",
            [&id, mode](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (mode != WritingMode::horizontal && mode != WritingMode::vertical)
                    return usage(u"Unknown writing mode");
                return {};
            },
            [&id, mode](UiState& ui) -> Result { write(ui, id, &ComponentConfig::writingMode, mode); return {}; }};
    }
    static auto setVerticalDigits(const Id& id, int digits) {
        return Operation{"LabelHandle::setVerticalDigits",
            [&id, digits](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (digits < 0 || digits > maxVerticalDigits)
                    return usage(u"verticalDigits must be between 0 and 3");
                return {};
            },
            [&id, digits](UiState& ui) -> Result { write(ui, id, &ComponentConfig::verticalDigits, digits); return {}; }};
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: not a label's verb.
    static std::optional<Result> perform(const PerformContext& c) {
        if (c.ref.item) return std::nullopt;
        UiState& ui = c.ui;
        const Id id = c.ref.id;  // a callback may change the caller's reference
        if (c.verb == Verb::setWritingMode || c.verb == Verb::setVerticalDigits) {
            // These act for a user: not on a hidden label, nor behind a modal dialog.
            if (auto access = ui.available(id); !access) return access;
            if (c.verb == Verb::setWritingMode) {
                if (const auto* mode = std::get_if<WritingMode>(&c.argument))
                    return ui.performDeclared(id, setWritingMode(id, *mode));
            } else if (const auto* digits = std::get_if<int>(&c.argument))
                return ui.performDeclared(id, setVerticalDigits(id, *digits));
            return Result{Status::invalidValue, {}};
        }
        if (!isFlowVerb(c.verb)) return std::nullopt;
        const auto flow = [&](std::string_view name, const auto* value) -> Result {
            if (!value) return c.invalidArgument();
            return ui.performDeclared(id, textFlowOperation(name, id, *value));
        };
        if (c.verb == Verb::setTextAlign) return flow("setTextAlign", std::get_if<TextAlign>(&c.argument));
        if (c.verb == Verb::setJustifyMethod) return flow("setJustifyMethod", std::get_if<JustifyMethod>(&c.argument));
        if (c.verb == Verb::setLineSpacing) return flow("setLineSpacing", std::get_if<double>(&c.argument));
        return flow("setParagraphSpacing", std::get_if<int>(&c.argument));
    }
    static LabelHandle create(UiState& ui, Component component) {
        CreationScope scope(ui, component);
        const Id id = ui.addInstance(std::move(component));
        return LabelHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<LabelHandle>;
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
    auto* instance = c.ui.instanceState<Module::State>(c.component.id);
    if (!instance) throw std::logic_error("Component has no label state");
    auto& p = c.placement;
    p.vertical = true;
    const int em = std::max(1, p.textSize);
    const auto params = verticalParams(c.component, c.scale);
    const int pitch = std::max(1, static_cast<int>(std::lround(c.measure.lineHeight(em) * params.lineSpacing)));
    const int bar = scaled(c.scale, 10), gap = scaled(c.scale, 4);
    const auto text = c.ui.text(c.component.id);
    auto contentWidth = [&](const std::vector<VerticalColumn>& columns) {
        int width = 0;
        for (std::size_t i = 0; i < columns.size(); ++i) width += pitch + (columns[i].lastInParagraph && i + 1 < columns.size() ? params.paragraphSpacing : 0);
        return width;
    };
    auto columns = flowVertical(c.measure, text, em, c.component.verticalDigits, c.verticalHeight);
    int content = contentWidth(columns);
    const bool sideways = content > c.width;
    // A label that scrolls can take focus and is framed by the ring at the edge of its box: the columns, the bar and
    // the reading position all keep a ring's thickness from that edge (the same room is kept focused or not).
    const int ring = sideways ? focusRingWidth(c.ui, c.appearance, c.scale) : 0;
    const int barRoom = sideways ? bar + gap : 0;
    if (sideways && c.verticalHeight > 0) {  // the bar and the ring take some of the height: wrap again for the shorter columns
        columns = flowVertical(c.measure, text, em, c.component.verticalDigits, std::max(em, c.verticalHeight - barRoom - 2 * ring));
        content = contentWidth(columns);
    }
    int tallest = 0;
    for (const auto& column : columns) tallest = std::max(tallest, column.bounds.h);
    const int area = c.verticalHeight > 0 ? std::max(0, c.verticalHeight - barRoom - 2 * ring) : tallest;
    const int width = std::min(content, c.width), view = std::max(0, width - 2 * ring), maximum = std::max(0, content - view);
    auto& state = instance->scroll;
    const int offset = std::clamp(state.offset, 0, maximum);
    if (c.settle) { state.offset = offset; c.ui.setVerticalScroll(c.component.id, state, maximum, pitch); }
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
    const auto text = c.ui.text(c.placement.id);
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
    void describe(const UiState&, const Component& c, ComponentSnapshot& s) const override {
        s.name = s.value; s.writingMode = c.writingMode; s.verticalDigits = c.verticalDigits;
    }
    bool supportsState(ComponentState state) const override { return supports(state, {ComponentState::normal}); }
    std::optional<std::u16string> displayText(const UiState& ui, const Component& c) const override { return Module::shownText(ui, c); }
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
    bool handlesKey(const UiState&, const Component&, KeyPress) const override { return false; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<LabelHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        if (c.component.writingMode == WritingMode::vertical) { arrangeVertical(c); return; }  // justify/distribute read as top there (verticalParams)
        if (c.settle) c.ui.clearVerticalScroll(c.component.id);
        auto flowed = flowedBlock(c.measure, c.ui.text(c.component.id), p.textSize, c.width, c.component, c.scale, drawnTextAlign(c.component, c.ui.presentation()));
        p.lines = std::move(flowed.lines);
        p.bounds = {0, 0, c.width, flowed.height};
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
}
const ComponentType& labelType() {
    static const Label type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using LabelModule = detail::UiState::TypeModule<LabelHandle>;
Query<LabelHandle> Ui::addLabel(ComponentConfig config) {
    constexpr std::string_view operation = "Ui::addLabel";
    return detail::publicBoundary(state_.get(), [&]() -> Query<LabelHandle> {
        detail::Component component(ComponentKind::label, std::move(config));
        if (auto admitted = detail::admitCreation(*state_, component, operation); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, LabelModule::create(*state_, std::move(component))};
    }, operation);
}
Result LabelHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result LabelHandle::connectSource(std::function<std::u16string()> read) const {
    return detail::UiState::execute(*this, LabelModule::connectReader(id_, read));
}
Result LabelHandle::connectSource(Source<std::u16string> source) const {
    return detail::UiState::execute(*this, LabelModule::connectSource(id_, source));
}
Result LabelHandle::setWritingMode(WritingMode mode) const {
    return detail::UiState::execute(*this, LabelModule::setWritingMode(id_, mode));
}
Query<WritingMode> LabelHandle::writingMode() const {
    return detail::UiState::operate(*this, [&]() -> Query<WritingMode> {
        if (auto result = ui_->configurationAccess(id_, true); !result) return {result.status, result.message, std::nullopt};
        return {Status::ok, {}, ui_->find(id_)->writingMode};
    });
}
Result LabelHandle::setVerticalDigits(int digits) const {
    return detail::UiState::execute(*this, LabelModule::setVerticalDigits(id_, digits));
}
Query<int> LabelHandle::verticalDigits() const {
    return detail::UiState::operate(*this, [&]() -> Query<int> {
        if (auto result = ui_->configurationAccess(id_, true); !result) return {result.status, result.message, std::nullopt};
        return {Status::ok, {}, ui_->find(id_)->verticalDigits};
    });
}
Result LabelHandle::setTextAlign(TextAlign align) const {
    return detail::UiState::execute(*this, detail::UiState::textFlowOperation("setTextAlign", id_, align));
}
Query<TextAlign> LabelHandle::textAlign() const { return semanticProperty(describe(), &ComponentSnapshot::textAlign); }
Result LabelHandle::setJustifyMethod(JustifyMethod method) const {
    return detail::UiState::execute(*this, detail::UiState::textFlowOperation("setJustifyMethod", id_, method));
}
Query<JustifyMethod> LabelHandle::justifyMethod() const { return semanticProperty(describe(), &ComponentSnapshot::justifyMethod); }
Result LabelHandle::setLineSpacing(double multiple) const {
    return detail::UiState::execute(*this, detail::UiState::textFlowOperation("setLineSpacing", id_, multiple));
}
Query<double> LabelHandle::lineSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::lineSpacing); }
Result LabelHandle::setParagraphSpacing(int dip) const {
    return detail::UiState::execute(*this, detail::UiState::textFlowOperation("setParagraphSpacing", id_, dip));
}
Query<int> LabelHandle::paragraphSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::paragraphSpacing); }
Query<ComponentSnapshot> LabelHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
}
