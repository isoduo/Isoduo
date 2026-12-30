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
Result PerformContext::invokeButton() const {
    return UiState::foundationOf(*this).invokeSemanticButton(node);
}
bool ComponentPaint::admitted() const {
    const auto& state = UiState::foundationOf(*this);
    return !state.stopped() && !state.retiredComponent(placement.component);
}
Palette ComponentPaint::palette() const {
    return admitted() ? UiState::foundationOf(*this).effectivePalette(appearance) : Palette{};
}
ComponentRead ComponentPaint::read() const {
    UiState& state = UiState::foundationOf(*this);
    const auto id = state.layoutId(placement.component);
    const Component* component = id && *id == placement.id ? state.find(*id) : nullptr;
    if (!component) throw std::logic_error("Painted component has no record");
    return ComponentRead(state, *component, &placement);
}
LayoutRecord::LayoutRecord(UiState& state, const Component& placed)
    : ui_(state), identity_(state.layoutIdentity(placed)) {}
const Component& LayoutRecord::resolve() const {
    if (ui_.stopped()) throw std::logic_error("Arrangement on a stopped UI");
    const Component* current = ui_.layoutRecord(identity_);
    if (!current) throw std::logic_error("Arranged component has no record");
    return *current;
}
// Only the configuration part of the record is wanted.
ComponentConfig LayoutRecord::configuration() const { return static_cast<const ComponentConfig&>(resolve()); }
double LayoutRecord::lineSpacing() const { return resolve().lineSpacing; }
int LayoutRecord::paragraphSpacing() const { return resolve().paragraphSpacing; }
std::u16string LayoutRecord::label() const { return resolve().label; }
std::u16string LayoutRecord::value() const { return resolve().value; }
JustifyMethod LayoutRecord::justifyMethod() const { return resolve().justifyMethod; }
WritingMode LayoutRecord::writingMode() const { return resolve().writingMode; }
int LayoutRecord::verticalDigits() const { return resolve().verticalDigits; }
bool LayoutRecord::readOnly() const { return resolve().readOnly; }
bool LayoutRecord::enabled() const { return resolve().enabled; }
bool LayoutRecord::multiline() const { return resolve().multiline; }
bool LayoutRecord::rich() const { return resolve().rich; }
unsigned LayoutRecord::visibleLines() const { return resolve().visibleLines; }
TextAlign LayoutRecord::textAlign() const { return resolve().textAlign; }
ComponentRead ComponentLayout::read() const { return ComponentRead(UiState::foundationOf(*this), component.resolve()); }
ComponentSnapshot ComponentLayout::describe() const {
    auto snapshot = read().describe();
    if (!snapshot || UiState::foundationOf(*this).stopped())
        throw std::logic_error("Arrangement lost its component description");
    return std::move(*snapshot);
}
ComponentWrite ComponentLayout::write() const {
    return ComponentWrite(UiState::foundationOf(*this), component.resolve());
}
ComponentRead VerbContext::read() const {
    UiState& state = UiState::foundationOf(*this);
    const Component* record = state.layoutRecord(identity_);
    if (!record) throw std::logic_error("Described component has no record");
    return ComponentRead(state, *record);
}
ComponentWrite PerformContext::write() const {
    UiState& state = UiState::foundationOf(*this);
    const Component* found = state.layoutRecord(identity_);
    if (!found) throw std::logic_error("Performing component has no record");
    return ComponentWrite(state, *found);
}
ComponentPresentation ComponentPaint::presentation() const {
    UiState& state = UiState::foundationOf(*this);
    return AppearanceCalls(appearance, state, &placement).componentPresentation(state.presentation().density);
}
ComponentPresentation ComponentLayout::presentation() const {
    UiState& state = UiState::foundationOf(*this);
    auto presentation = AppearanceCalls(appearance, state).componentPresentation(state.presentation().density);
    if (state.stopped()) throw std::logic_error("UI stopped during arrangement");
    return presentation;
}
Density ComponentLayout::density() const { return UiState::foundationOf(*this).presentation().density; }
int textRow(int lineHeight, double lineSpacing) {
    return std::max(lineHeight, static_cast<int>(std::lround(lineHeight * lineSpacing)));
}
int paragraphGap(const ComponentConfig& component, float scale) {
    return paragraphGap(component.paragraphSpacing, scale);
}
int paragraphGap(int spacing, float scale) {
    return spacing > 0 ? static_cast<int>(std::lround(spacing * scale)) : 0;
}
bool ComponentPaint::hovered() const { return UiState::foundationOf(*this).hoverDrawn(placement.id, nullptr); }
bool ComponentPaint::hovered(const OptionValue& item) const { return UiState::foundationOf(*this).hoverDrawn(placement.id, &item); }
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
TextAlign drawnTextAlign(const ComponentConfig& component, const PresentationSettings& settings) { return drawnTextAlign(component.textAlign, settings); }
ComponentPaint::ComponentPaint(UiState& state, const Placement& item, const ComponentSnapshot& semantic,
                               const Appearance& look, float renderScale, bool activeWindow)
    : placement(item), semantics(semantic), appearance(look), scale(renderScale), windowFocused(activeWindow),
      focusVisible(state.drawsFocusIndicator(semantic)), ui_(state) {}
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
std::u16string commandTitle(const ComponentLayout& c) {
    auto title = c.component.label();
    const auto semantic = c.describe();
    if (!semantic.enabled) title += c.presentation().disabledSuffix;
    if (semantic.executing) title += c.presentation().executingSuffix;
    return title;
}
int scaled(float scale, int value) { return std::max(1, static_cast<int>(std::lround(value * scale))); }
// A command's side padding never falls below the focus ring's thickness, so the ring cannot reach the title.
int commandPadding(const ComponentLayout& c) {
    return std::max(AppearanceCalls(c.appearance, UiState::foundationOf(c)).buttonPadding(c.scale, UiState::foundationOf(c).presentation().density), focusRingWidth(UiState::foundationOf(c), c.appearance, c.scale));
}
int commandWidth(const ComponentLayout& c) {
    return static_cast<int>(std::ceil(c.measure.measure(commandTitle(c), c.placement.textSize).width)) + 2 * commandPadding(c);
}
// The height of a button-like box around `content` pixels of title and indicator: the appearance's height, never
// less than the content plus a ring's thickness above and below it.
int commandHeight(UiState& ui, const Appearance& appearance, float scale, int textHeight, int content,
                  const Placement* painted = nullptr) {
    return std::max(AppearanceCalls(appearance, ui, painted).buttonHeight(textHeight, scale, ui.presentation().density), content + 2 * focusRingWidth(ui, appearance, scale, painted));
}
// The box of a button-like component: the whole placement unless the component stacks error or conflict text below it.
Rect commandBox(const ComponentPaint& c, int indicator) {
    const auto& item = c.placement;
    const int lines = static_cast<int>(item.lines.size()), lineHeight = lines ? item.lines.front().bounds.h : 0;
    const int textHeight = lines * lineHeight;
    Rect box = item.bounds;
    box.h = std::min(box.h, commandHeight(UiState::foundationOf(c), c.appearance, c.scale, textHeight, std::max(textHeight, indicator), &item));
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
ComponentHandle Command::handle(const HandleIssuer& c) const { return c.handle<ButtonHandle>(); }
void Command::arrange(ComponentLayout& c) const {
    auto& p = c.placement;
    int line = c.measure.lineHeight(p.textSize);
    int w = std::min(c.width, commandWidth(c));
    int room = std::max(1, w - 2 * commandPadding(c));
    auto lines = wrapStyled(c.measure, commandTitle(c), p.textSize, room, {});
    int textHeight = static_cast<int>(lines.size()) * line;
    int h = commandHeight(UiState::foundationOf(c), c.appearance, c.scale, textHeight, std::max(textHeight, indicatorPx(c.read(), c.appearance, c.scale)));
    p.bounds = {0, 0, w, h};
    int y = (h - textHeight) / 2;
    for (auto& text : lines) {
        int width = static_cast<int>(std::ceil(c.measure.measure(text, p.textSize).width));
        p.lines.push_back({{(w - width) / 2, y, width, line}, std::move(text)});
        y += line;
    }
}
void Command::paintFrame(ComponentPaint& c) const {
    auto p = c.palette();
    if (!c.admitted()) return;
    auto d = [&](int value) { return scaled(c.scale, value); };
    bool focused = c.focusVisible, enabled = c.semantics.enabled;
    const int radius = d(c.read().appearanceCalls(c.appearance).radius());
    const Color fill = enabled ? p.surface : p.background;
    const Rect box = commandBox(c, indicatorPx(c.read(), c.appearance, c.scale));
    const auto shape = focused ? c.focusRing(box, radius, fill, c.semantics.invalid)
                               : c.frame(box, radius, d(c.presentation().thin), enabled ? p.border : p.background, fill);
    if (c.hovered()) c.hover(shape.inner, shape.innerRadius);
}
void Command::paint(ComponentPaint& c) const {
    paintFrame(c);
    paintLines(c, c.placement.lines, c.placement.textSize, c.semantics.enabled ? c.palette().text : c.palette().muted);
}
int Command::naturalWidth(const ComponentLayout& c) const { return commandWidth(c); }
namespace {
const std::map<ComponentKind, const ComponentType*>& types() {
    static const std::map<ComponentKind, const ComponentType*> registry{
        {ComponentKind::drawingArea, &drawingAreaType()}, {ComponentKind::label, &labelType()}, {ComponentKind::textField, &textFieldType()}, {ComponentKind::button, &buttonType()},
        {ComponentKind::checkbox, &checkboxType()}, {ComponentKind::radioGroup, &radioGroupType()}, {ComponentKind::slider, &sliderType()}, {ComponentKind::dropdown, &dropdownType()}, {ComponentKind::list, &listType()}, {ComponentKind::tabs, &tabsType()}, {ComponentKind::progress, &progressType()}, {ComponentKind::navigationList, &navigationListType()}};
    return registry;
}
// Test registrations belong to the thread owning their UI. Built-in lookups remain immutable
// and can be used concurrently by independent UI environments.
std::map<ComponentKind, const ComponentType*>& testTypes() {
    thread_local std::map<ComponentKind, const ComponentType*> registry;
    return registry;
}
}
int focusRingWidth(UiState& ui, const Appearance& appearance, float scale, const Placement* painted) {
    const auto& settings = ui.presentation();
    return scaled(scale, settings.focusRingWidth.value_or(AppearanceCalls(appearance, ui, painted).componentPresentation(settings.density).focus));
}
int ComponentPaint::ringRadius(int own) const {
    const auto& radius = UiState::foundationOf(*this).presentation().focusRingRadius;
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
    const auto shape = ringShape(outer, ringRadius(ownRadius), focusRingWidth(UiState::foundationOf(*this), appearance, scale, &placement));
    const auto marks = invalid ? PaintRole::focusIndicator | PaintRole::errorIndicator : PaintRole::focusIndicator;
    marked(*this, marks, [&] {
        rounded(outer, shape.outerRadius, invalid ? palette().error : palette().focusColor());
        rounded(shape.inner, shape.innerRadius, fill);
    });
    return shape;
}
Result commandKeyDown(ComponentWrite& component, KeyPress key) {
    auto& ui = UiState::foundationOf(component);
    if (component.lifetime().expired()) return {Status::notFound, std::u16string(componentGone)};
    UiState::OperationScope operation(&ui);
    if (component.lifetime().expired()) return {Status::notFound, std::u16string(componentGone)};
    if (key.repeat) return {};
    if (key.key == Key::enter) return ui.invoke(ui.focused());
    if (key.key == Key::space) ui.armKey(ui.focused());
    return {};
}
void commandPointerDown(ComponentWrite& component) {
    auto& ui = UiState::foundationOf(component);
    if (component.lifetime().expired()) return;
    UiState::OperationScope operation(&ui);
    // A blur callback may have redirected focus since the press was targeted.
    if (!component.lifetime().expired()) ui.armPointer(ui.focused());
}
bool VerbContext::admits(Admission admission) const {
    return std::find(admissions.begin(), admissions.end(), admission) != admissions.end();
}
// The defaults of the type's questions that are not one line in the class.
ComponentHandle ComponentType::handle(const HandleIssuer&) const { throw std::logic_error("Component type has no handle"); }
Result ComponentType::pointerUp(ComponentWrite& c, const PointerRelease&) const { return c.invoke(); }
std::optional<Rect> keyboardAnchorOf(UiState& state, const Placement& target, const std::optional<OptionValue>& item, int rowInset) {
    const Component* component = state.find(target.id);
    if (!component) return std::nullopt;
    return componentType(target.kind).keyboardAnchor(ComponentRead(state, *component), target, item, rowInset);
}
void ComponentType::verbs(const VerbContext& c, std::vector<Verb>& out) const {
    if (c.item) return;
    if (c.read().hasMenu() && !c.read().rendererFailed()) out.push_back(Verb::contextMenu);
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
