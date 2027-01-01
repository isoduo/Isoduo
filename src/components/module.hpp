#pragma once
// A component type module lives in src/components/<type>.cpp and its headers. A field declares its connection and
// source policy in <type>_state.hpp so the shared engine can instantiate its operations. Each module owns
//   1. State: what each instance keeps. The type creates it (ComponentType::createState); the foundation ends its subscriptions
//      and destroys it at removal and destruction. A field's state is FieldInstance<its connection> (field_connection.hpp), or a
//      class derived from it when the type keeps more (dropdown.cpp, list.cpp, slider.cpp).
//      The module needs no map in UiState and no removal code; adopt() only if it refuses a component supplied as data.
//      A callback the state keeps is a StoredCallback (a ReplaceableCallback when running it may replace it) and its source
//      a ReadConnection (read_connection.hpp). A check step sees the state as const and can read the source.
//      The read connection owns subscription cancellation and notification validity.
//   2. TypeModule<XxxHandle>: the type's operations. Each operation is declared once (detail::Operation) and both channels run
//      that declaration: its check step takes the component context's read layer (const ComponentRead&), its apply step the
//      write layer (ComponentWrite&), which ADR 0022's "validate everything before changing anything" makes a type guarantee.
//   3. The XxxHandle members and Ui::addXxx. A handle operation runs through the foundation (detail::execute, handing it
//      the handle itself, *this), a creation is detail::add, which admits and makes the component and names itself with a literal.
//   4. The ComponentType class, handed to the registry by a function declared below.
// The foundation keeps only the registry of instances, lifecycle, focus and the removal safe point. checkbox.cpp is the
// reference. What two types do alike is a header beside their modules (pages.hpp: tabs and the navigation list).
//
// A module, and every header it includes, sees UiState as an incomplete type (ADR 0024): it names no UiState member, it is
// not a friend of it, and nothing it includes defines it. That is enforced three ways: the compiler (component_wall.hpp is
// compiled after each module), the include graph (CTest include_boundary) and this header, which includes none of
// core_internal.hpp.
// This header holds what modules share with each other; what it only declares is defined in component_type.cpp.
#include "../component_calls.hpp"
#include "../component_type.hpp"
#include "../layout_measure.hpp"
#include <set>
#include <algorithm>
#include <initializer_list>

namespace isoduo::detail {
// One per component type that has its own module, specialized in the module's file.
template <class Handle> struct TypeModule;

// ---- The type objects of the modules, for types() in component_type.cpp.
const ComponentType& buttonType();
const ComponentType& checkboxType();
const ComponentType& drawingAreaType();
const ComponentType& progressType();
const ComponentType& radioGroupType();
const ComponentType& dropdownType();
const ComponentType& listType();
const ComponentType& sliderType();
const ComponentType& labelType();
const ComponentType& navigationListType();
const ComponentType& tabsType();
const ComponentType& textFieldType();

// ---- The shell of a step on a type's own state; `missing` names the state when the component has none.
template <class State, class Local>
Result inspectState(const ComponentRead& c, std::string_view site, const char* missing, Local&& local) {
    return c.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool readOnly) -> Result {
        const auto& state = instance.require<State>(missing);
        if constexpr (std::is_invocable_v<Local&, const State&, bool>) return local(state, readOnly);
        else return local(state);
    });
}
template <class State, class Local>
Result updateState(ComponentWrite& c, std::string_view site, const char* missing, Local&& local) {
    return c.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
        auto& state = instance.require<State>(missing);
        if constexpr (std::is_void_v<std::invoke_result_t<Local&, State&>>) {
            local(state);
            return {};
        } else return local(state);
    });
}

// ---- The removal every handle's remove() runs. The executor hands the component to both steps, so no id is needed.
inline auto removeOperation() {
    return Operation{"removeComponent",
        [](const ComponentRead& c, const UsageError& usage) -> Result {
            if (auto r = c.configurationAccess(); !r) return r;
            if (c.referencedByDialog()) return usage(u"Dialog references must remain alive");
            return {};
        },
        [](ComponentWrite& c) -> Result {
            c.removeSelf();
            return {};
        }};
}

// ---- The text flow operations of labels and text fields, each declared once; `name` is the public setter's.
template <class Value> auto textFlowOperation(std::string_view name, Value value) {
    return Operation{name,
        [value](const ComponentRead& c, const UsageError& usage) -> Result {
            if (auto r = c.configurationAccess(); !r) return r;
            return c.checkTextFlow(value, usage);
        },
        [value](ComponentWrite& c) -> Result {
            c.storeTextFlow(value);
            return {};
        }};
}
inline bool isFlowVerb(Verb verb) { return verb == Verb::setTextAlign || verb == Verb::setJustifyMethod || verb == Verb::setLineSpacing || verb == Verb::setParagraphSpacing; }
inline void flowVerbs(const VerbContext& c, std::vector<Verb>& out) {
    if (c.read().rendererFailed()) return;
    for (auto flow : {Verb::setTextAlign, Verb::setJustifyMethod, Verb::setLineSpacing, Verb::setParagraphSpacing}) out.push_back(flow);
}

// ---- Presentation and input shared between types; defined in component_type.cpp.
inline bool supports(ComponentState state, std::initializer_list<ComponentState> states) {
    return std::find(states.begin(), states.end(), state) != states.end();
}
// A draft that the source has moved away from.
template <class T> bool diverged(bool connected, const T& origin, const T& source, const T& value) {
    return connected && origin != source && value != source;
}
bool plainKey(KeyPress key);
// The arrows, Home and End.
inline bool arrowKey(Key key) {
    return key == Key::left || key == Key::right || key == Key::up || key == Key::down || key == Key::home || key == Key::end;
}
// The width a line of text keeps when it starts at `textX` instead of at its natural `gap` (a ring pushes text inward) and `trailing`
// pixels stay free on the right.
inline int roomAfter(int width, int trailing, int textX, int gap) { return std::max(0, width - trailing - (textX - gap)); }
template <class F> void marked(ComponentPaint& c, PaintRole role, F&& paint) { c.role(role); paint(); c.role(PaintRole::content); }
int scaled(float scale, int value);
inline std::u16string numberText(int value) { auto digits = std::to_string(value); return {digits.begin(), digits.end()}; }
// Plain text wrapped to a width, one row per line, and the height of such rows.
std::vector<Line> block(LayoutMeasure& measure, std::u16string_view text, int size, int width);
int heightOf(const std::vector<Line>& lines);
// The box of a button-like component: the whole placement unless the component stacks error or conflict text below it.
Rect commandBox(const ComponentPaint& c, int indicator);
// The source-conflict note and the error message under a component; each returns the row below its last line.
int conflictLines(ComponentLayout& c, int y, bool conflict, int inset = 0);
int errorLines(ComponentLayout& c, int y, const ComponentSnapshot& semantics, int inset = 0);
void paintLines(ComponentPaint& c, const std::vector<Line>& lines, int pixels, Color color);
void paintErrors(ComponentPaint& c, const std::vector<Line>& lines, int pixels, Color color);
// A justified line is drawn piece by piece, every piece at its own x, so nothing (a ligature, kerning) spans the added width.
// Calls draw(text of the piece, x of the piece from the line's start) for each segment lying inside [from, to) of the line;
// the caller turns x into a pixel the way its component rounds it. Offsets are relative to the line text's start.
template<class Draw> void drawSegments(const std::vector<TextSegment>& segments, std::u16string_view lineText, unsigned from, unsigned to, Draw&& draw) {
    for (const auto& piece : segments)
        if (piece.begin >= from && piece.end <= to) draw(lineText.substr(piece.begin, piece.end - piece.begin), piece.x);
}
// The button presentation, which the button and the checkbox share; it has no activation behavior of its own.
class Command : public ComponentType {
public:
    bool supportsState(ComponentState state) const override;
    ComponentHandle handle(const HandleIssuer& c) const override;
    void arrange(ComponentLayout& c) const override;
    void paint(ComponentPaint& c) const override;
    // The frame, focus ring and hover around the command box: Command::paint draws them before its title, and a type
    // whose appearance adaptation arranges its parts (the checkbox) draws them before the adaptation's parts, so
    // neither can leave them out.
    void paintFrame(ComponentPaint& c) const;
    int naturalWidth(const ComponentLayout& c) const override;
protected:
    // What the box must hold besides its title: the checkbox's square.
    virtual int indicatorPx(const ComponentRead&, const Appearance&, float) const { return 0; }
};
}

namespace isoduo {
// A handle query that reads one member of the handle's own description: the description's failure, or the member.
template <class Value, class Owner> Query<Value> semanticProperty(Query<ComponentSnapshot> semantics, Value Owner::*member) {
    if (!semantics) return {semantics.status, std::move(semantics.message), std::nullopt};
    return {Status::ok, {}, std::move(*semantics.value).*member};
}
}
