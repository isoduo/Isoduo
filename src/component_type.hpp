#pragma once
// Internal dispatch for the component types implemented by this slice. Applications continue
// to use the typed handles in the public headers; this is not a public plug-in API.
//
// Everything that differs between component types is asked of the type here, never decided from ComponentKind elsewhere:
// ComponentKind is the key of the registry (and public data), nothing more. The type's own behavior is one class,
// registered in types() (component_type.cpp), that overrides what it needs: arrange and paint; name and role; the keys it
// takes (handlesKey, keyDown) and its press and release (pointerDown, pointerUp); its part of the semantic tree
// (describe, describeAdmissions, describeNode, verbs, perform); and the host, layout and menu questions at the end of
// ComponentType. The defaults describe a type with nothing special. ScopedComponentType registers a test-only type the
// same way. The type receives each component as a detail::Component: the application's ComponentConfig plus its
// ComponentKind.
//
// A type that applications configure from code has its own module, one file holding its state, its handle operations,
// Ui::addX and its type class: see components/module.hpp (components/checkbox.cpp is the reference). Besides that file it
// needs only (names follow CODING_STANDARDS.md, "public names": one word for the enumerator, the addX suffix and the
// handle prefix):
//   - its ComponentKind enumerator, and its typed XxxHandle class and the ComponentHandle variant, in include/isoduo/core.hpp;
//   - its line in types();
//   - for a writable field, its line in UiState::fieldOf (core_internal.hpp), through which the shared engine finds it;
//   - a Role in include/isoduo/semantics.hpp and its UIA mapping, only if no existing Role fits.
// The types still in component_type.cpp keep their state in a map in UiState, with an accessor in UiState::Internals, a
// retire() override and a line in the UiState destructor, until each moves to its module.
// A type that is created as data (UiState constructor, TestProbe::seedTestControls) needs none of this but its ComponentKind
// value (a test type takes one no built-in has), named in each detail::Component it is given: the class and its
// registration are enough. createState() makes the state the component's instance record keeps (the type object is
// shared by every UI and holds none itself); adopt() fills the map entry of a type that has not moved yet,
// or refuses data its type cannot hold.
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include "core_internal.hpp"
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace isoduo::detail {
class UiState;
struct ComponentLayout {
    UiState& ui;
    const Component& control;
    const Appearance& appearance;
    LayoutMeasure& measure;
    Placement& placement;
    int width;
    float scale;
    bool settle = true; // measurement probes must not change persistent view state
    int drawingHeight = 0;
    int verticalHeight = 0; // physical pixels given by layout::verticalText; 0 = columns never wrap
    // The appearance's sizes and texts for the density in force now.
    ComponentPresentation presentation() const;
};
enum class PaintRole : unsigned { content = 0, focusIndicator = 1, caret = 2, selection = 4, composition = 8, errorText = 16, errorIndicator = 32, hover = 64 };
constexpr PaintRole operator|(PaintRole a, PaintRole b) {
    return static_cast<PaintRole>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
}
class ComponentPaint {
public:
    ComponentPaint(UiState& state, const Placement& item, const ComponentSnapshot& semantic,
                   const Appearance& look, float renderScale, bool activeWindow);
    virtual ~ComponentPaint() = default;
    UiState& ui;
    const Placement& placement;
    const ComponentSnapshot& semantics;
    const Appearance& appearance;
    float scale;
    bool windowFocused;
    // The appearance's sizes and texts for the density in force now.
    ComponentPresentation presentation() const;
    // The only source of paint colors: the appearance's palette for the current theme variant,
    // with the Ui's palette overrides applied.
    Palette palette() const;
    // Pointer hover: the overlay is drawn for the hovered component (hovered()) or for one of its items
    // (hovered(item)); both are false when the presentation switch is off or the target is not admitted.
    bool hovered() const;
    bool hovered(const OptionValue& item) const;
    // Lays the palette's hover color over rect under PaintRole::hover (nothing when its alpha is 0).
    void hover(Rect rect, int radius = 0);

    // Whether this component draws its focus indicator now. Built-in components draw the indicator
    // from this value alone, never from semantics.focused.
    bool focusVisible;

    // Rounded frames, thin or the focus ring (#90). All sizes are physical pixels. A frame is two rounded fills, the
    // `edge` color over the whole outer rect and the `fill` color over what is left after the band, so it is closed
    // on every side; a radius larger than half the shorter side becomes a capsule.
    struct RingShape { Rect inner; int outerRadius = 0, innerRadius = 0; };
    static RingShape ringShape(Rect outer, int radius, int width);
    // The focus ring's radius now: the presentation setting, else `own`, the component's own corner radius.
    int ringRadius(int own) const;
    // What lies behind a component that paints no background of its own: the page, or the open dialog's panel.
    Color backdrop() const;
    // A thin frame: `edge` under `role`, then `fill`. Returns the shape inside the band for hover and content.
    RingShape frame(Rect outer, int radius, int width, Color edge, Color fill, PaintRole role = PaintRole::content);
    // The focus ring around `outer`, drawn from the ring thickness and radius: the focus color (the error color
    // when `invalid`) over the band and `fill` inside, both marked focusIndicator. Draw it before the content it frames.
    RingShape focusRing(Rect outer, int ownRadius, Color fill, bool invalid = false);
    virtual void role(PaintRole) {}
    // Translucent fill: the color at alpha (0-255) over what is already drawn. Hosts blend it. The default
    // draws the shape through fill()/rounded() (a Color has no alpha) and, for exactly that call, reports the
    // alpha through overlayAlpha(), so a canvas that overrides only those two still sees a translucent fill.
    virtual void overlay(Rect rect, int radius, Color color, unsigned char alpha);
    // 255 except inside the default overlay(): the alpha of the translucent fill being drawn.
    unsigned char overlayAlpha() const { return overlayAlpha_; }
    virtual void fill(Rect rect, Color color) = 0;
    virtual void rounded(Rect rect, int radius, Color color) = 0;
    // Set the active clip within the original placement clip.
    virtual void clip(Rect rect) = 0;
    // The y coordinate is the top of the line box, not its baseline.
    virtual void text(std::u16string_view value, int pixels, int x, int y, Color color) = 0;
    virtual void drawingTextLine(std::u16string_view value, int pixels, FontStyle style, int x, int y,
                                 Color color, unsigned char opacity, Rect bounds) {
        (void)opacity;
        (void)bounds;
        styledText(value, pixels, style, x, y, color);
    }
    // One piece of vertical text in its cell (see VerticalForm). The default draws it as horizontal text at the
    // cell's corner; backends that can rotate and center glyphs override it.
    virtual void verticalText(std::u16string_view value, VerticalForm, int pixels, Rect cell, Color color) { text(value, pixels, cell.x, cell.y, color); }
    // The same in a bold and/or italic face. A painter that has no such faces draws the text plain.
    virtual void styledText(std::u16string_view value, int pixels, FontStyle style, int x, int y, Color color) { (void)style; text(value, pixels, x, y, color); }
private:
    unsigned char overlayAlpha_ = 255;
};
// Type-level applicability, independent of any instance's current semantic state.
// Modal and tooltip content are declared by page membership, not by component kind.
enum class ComponentState { normal, disabled, readOnly, selected, candidate, error, conflict, executing };
// What a pointer press armed, handed back to the type when the button is released over the same component.
struct PointerRelease {
    std::string id;                                        // the armed and released component
    std::optional<std::size_t> pressedOption, option;     // the row under the press and under the release
    std::optional<OptionValue> pressedValue;              // the row's value when the press recorded one
};
enum class Admission { focus, activate, select, copy, edit, cut, paste, undo, redo, scroll, style };
// Internal admission categories never cross the public snapshot boundary.
// What a type needs to say which verbs one semantic node offers; the component and item are enabled, not hidden and not behind a modal.
struct VerbContext {
    const UiState& ui;
    const Component& control;
    const ComponentSnapshot& semantics;
    const std::vector<Admission>& admissions;
    bool item;                                             // the node is one item of the control
    bool admits(Admission admission) const;
};
// One semantic verb arriving at a type. invalidArgument() is the common answer for a verb whose argument does not fit.
struct PerformContext {
    UiState& ui;
    const NodeRef& ref;
    Verb verb;
    const Argument& argument;
    const NodeSnapshot& node;
    std::function<Result()> invalidArgument;
};
class ComponentType {
public:
    virtual ~ComponentType() = default;
    virtual bool supportsState(ComponentState state) const { return state == ComponentState::normal; }
    virtual ComponentHandle handle(UiState&, const Component&) const = 0;
    // ---- Identity and creation rules. The defaults are what a type with nothing special says.
    // The name diagnostics use ("custom" for a type that does not name itself).
    virtual std::string_view name() const { return "custom"; }
    // The role of the node, and of its items when it has items.
    virtual Role role() const { return Role::label; }
    virtual std::optional<Role> itemRole() const { return std::nullopt; }
    // A control of this type cannot be supplied as data: it is created through its typed handle.
    virtual bool requiresTypedCreation() const { return false; }
    // Alignment, justification and spacing; distribute is for labels only (a field respread at every key would be unusable).
    virtual bool supportsTextFlow() const { return false; }
    virtual bool admitsDistribute() const { return false; }
    // Component::rich is for multi-line fields of such a type, Component::writingMode vertical for labels.
    virtual bool supportsRichText() const { return false; }
    virtual bool supportsVerticalWriting() const { return false; }
    // Ui::setError is refused for a type that reports no errors of its own; a focusable control of such a type needs a name.
    virtual bool acceptsError() const { return true; }
    // Ui::bindText is for a type whose text the application can supply on demand.
    virtual bool acceptsTextProvider() const { return false; }
    virtual bool needsName() const { return true; }
    // ---- Input.
    // Whether the focused control takes this key itself (keyDown runs) or leaves it to the application's shortcuts.
    virtual bool handlesKey(const UiState&, const Component&, KeyPress key) const { return !key.ctrl || !key.letter; }
    virtual Result keyDown(UiState&, KeyPress) const { return {}; }
    // A press on this row of the control is ignored altogether (no focus change either).
    virtual bool ignoresPress(const UiState&, const Component&, std::optional<std::size_t> /*option*/) const { return false; }
    virtual void pointerDown(UiState&, const Component&, std::optional<std::size_t> /*option*/) const {}
    // The release over the armed component; the default invokes the component's action.
    virtual Result pointerUp(UiState&, const PointerRelease&) const;
    // ---- ComponentSnapshot.
    // Fills the type's part of the control's description (values, options, conflicts) and, afterwards, its internal admission categories.
    virtual void describe(const UiState&, const Component&, ComponentSnapshot&) const {}
    virtual void describeAdmissions(const UiState&, const Component&, const ComponentSnapshot&, std::vector<Admission>&) const {}
    // The text the control shows when it is not the control's own value (nullopt: control.value).
    virtual std::optional<std::u16string> displayText(const UiState&, const Component&) const { return std::nullopt; }
    // The type's own node properties (accelerators, selection, writing mode, text selection...).
    virtual void describeNode(const UiState&, const Component&, const ComponentSnapshot&, const NodeRef&, NodeSnapshot&) const {}
    // The verbs of the node, in order. The default offers focus and the context menu where the control admits them.
    virtual void verbs(const VerbContext&, std::vector<Verb>&) const;
    // A verb arriving at the control or one of its items; nullopt: not this type's verb.
    virtual std::optional<Result> perform(const PerformContext&) const { return std::nullopt; }
    // The control has a confirmed write waiting for its confirm verb: the node lists Verb::confirm and performs it through the
    // typed handle's confirm(). A type whose operations run on the executor performs the verb itself, on the semantic channel.
    virtual bool confirmPending(const UiState&, const Component&) const { return false; }
    // ---- What the layout, the host and the context menu ask a type.
    // A control supplied as data (the UiState constructor, the test seam) gets the map entry that goes with it, or is
    // refused (it throws).
    virtual void adopt(UiState&, const Component&) const {}
    // The state a new component of this type keeps in its instance record (null: none). Called once per component at
    // creation; UiState::instanceState<State>(id) reads it back. At the removal safe point UiState ends its subscriptions
    // (InstanceState::unsubscribe) and destroys it, and does the same for every component left when it is destroyed.
    virtual std::unique_ptr<InstanceState> createState(const Component&) const { return nullptr; }
    // At the removal safe point, release this type's per-instance state and source subscription.
    virtual void retire(UiState&, const Id&) const {}
    // The type opens a popup that holds its items (a dropdown): the popup owns the wheel and a press outside it closes it, its
    // items show no bounds while it is closed and start no tooltip.
    virtual bool opensPopup() const { return false; }
    // The parts of that popup for one component; nullopt: the component has none.
    virtual std::optional<PopupParts> popup(UiState&, std::string_view /*id*/) const { return std::nullopt; }
    // The type's rows have an entry cursor (a list): layout keeps the cursor row visible and anchors the scroll to a row, a
    // press does not move the row under the pointer, and the keyboard menu hangs from the current row.
    virtual bool hasRowCursor() const { return false; }
    // The control has just taken the focus, before anything is told about it (a list places its entry cursor). A failed
    // result is the answer of the focus move.
    virtual Result focusArrived(UiState&, const Id&) const { return {}; }
    // Associated labels (name, description, error) are drawn inside the placement and share its semantic bounds.
    virtual bool labelsInPlacement() const { return false; }
    // The type's focus indicator shows while the control is focused even without keyboard cues (an editable text field).
    virtual bool focusAlwaysVisible(const ComponentSnapshot&) const { return false; }
    // Where a keyboard-opened context menu hangs; nullopt: from the component's visible box.
    virtual std::optional<Rect> keyboardAnchor(UiState&, const Placement&, const std::optional<OptionValue>&, int /*rowInset*/) const { return std::nullopt; }
    // A pointer press starts a value drag (a slider); true when it did.
    virtual bool beginValueDrag(UiState&, const Placement&, int /*x*/, float /*scale*/) const { return false; }
    // Context menu: a built-in menu (the editing commands of a text field) and the rows a menu can be opened for.
    virtual bool acceptsContextMenu() const { return true; }
    virtual bool hasBuiltinMenu() const { return false; }
    virtual void builtinMenuEntries(const UiState&, const Component&, bool /*clipboardText*/, std::vector<UiState::MenuEntry>&) const {}
    virtual Result runBuiltinMenu(UiState&, const std::string&, std::string_view) const { return {Status::notFound, u"Menu item not found"}; }
    virtual std::optional<OptionValue> menuCursor(const UiState&, const Component&) const { return std::nullopt; }
    virtual Result checkMenuItem(const UiState&, const Component&, const OptionValue&) const { return {Status::invalidValue, u"Only lists support specifying an item"}; }
    virtual void menuRowChosen(UiState&, const std::string&, const OptionValue&) const {}
    virtual std::optional<Query<OptionValue>> menuRow(const UiState&, const Component&, std::size_t /*option*/) const { return std::nullopt; }
    virtual void arrange(ComponentLayout&) const = 0;
    virtual void paint(ComponentPaint&) const = 0;
    // A negative width means the component shares its row's remaining space.
    virtual int naturalWidth(const ComponentLayout&) const { return -1; }
    virtual bool hit(const Placement& p, int x, int y) const {
        return p.bounds.contains(x, y) && p.clip.contains(x, y);
    }
    virtual bool canFocus() const { return true; }
    virtual bool canTarget() const { return false; }
    virtual bool acceptsPointer() const { return true; }
    virtual bool selectsText() const { return false; }
};
// The press protocol of a command-like type (a button): Enter runs the component's action, Space arms it for the key
// release, a pointer press arms it for the release over the same component. The release itself is ComponentType::pointerUp's
// default, which invokes the action.
Result commandKeyDown(UiState& ui, KeyPress key);
void commandPointerDown(UiState& ui);
const ComponentType& componentType(ComponentKind kind);
inline bool revealsRowCursor(ComponentKind kind, Key key) {
    switch (key) {
    case Key::up: case Key::down: case Key::left: case Key::right: case Key::home: case Key::end:
        return componentType(kind).hasRowCursor();
    default:
        return false;
    }
}
// The enabled option keyboard input acts on inside a component, whether or not it currently has focus.
std::optional<OptionValue> focusOption(const ComponentSnapshot& snapshot);
// The same, or null for a ComponentKind no type is registered for (the one place a stray ComponentKind value is tolerated).
const ComponentType* findComponentType(ComponentKind kind);
// The focus ring's thickness in physical pixels for these settings. Layout reserves at least this much room
// around whatever a ring frames, whether or not the component is focused, so focus never moves anything.
int focusRingWidth(const UiState& ui, const Appearance& appearance, float scale);
// Text flow (#80), in physical pixels. A row is what one display line occupies: the font's line height
// times the line spacing (never less than the line height). The paragraph gap is the extra space after
// a paragraph ended by an LF, scaled from DIP, never rounded up to a pixel when it is 0.
int textRow(int lineHeight, double lineSpacing);
int paragraphGap(const ComponentConfig& control, float scale);
// The alignment to draw now (#84): the control's own, except that the user's "justified text as left"
// setting turns justify and distribute into left. Reads of the property itself stay unchanged.
TextAlign drawnTextAlign(const Component& control, const PresentationSettings& settings);
// The same rule for an alignment value alone (what UIA reports from a semantic node): the one place that knows it.
TextAlign drawnTextAlign(TextAlign align, const PresentationSettings& settings);

// Temporary internal registration supports extension tests without changing any dispatch point.
// Its lifetime must encompass every UI using the registered type, on the UI thread.
class ScopedComponentType {
public:
    ScopedComponentType(ComponentKind kind, const ComponentType& type);
    ~ScopedComponentType();
    ScopedComponentType(const ScopedComponentType&) = delete;
    ScopedComponentType& operator=(const ScopedComponentType&) = delete;
private:
    std::map<ComponentKind, const ComponentType*>& registry_;
    ComponentKind kind_;
};
}
