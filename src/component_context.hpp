#pragma once
// The component context (ADR 0024): the one window through which a component module reaches the shared UI foundation.
// It comes in two layers, by capability:
//
//   ComponentRead   what a component may ask about itself: its configuration, its description, its instance state, the
//                   appearance and presentation settings, and the application's data source. It can neither change the
//                   component nor ask for a shared service.
//   ComponentWrite  adds what only the apply step of an operation or an input handler may do: change the component and
//                   ask the shared services, always about the component itself (focus, redraw, subscribe, removal).
//
// "Read-only" is about capability, not C++ const. Reading a data source calls application code, whose exception can stop
// the UI environment (ADR 0022), so the read layer keeps a writable UiState reference inside; what limits it is the set
// of methods it offers. The check step of an operation receives only the read layer, so a use error is found before
// anything changes; the apply step receives the write layer (see Operation in core_internal.hpp).
//
// Only the shared UI foundation makes these. This header names UiState and never defines it, so a reader that must not
// see inside it (layout.cpp, semantic_tree.cpp) can include it. The members that need UiState are defined in
// component_context.cpp; the member templates are defined at the end of core_internal.hpp, which the foundation and the
// modules that have not yet moved to the context include.
#include "appearance_calls.hpp"
#include "core_types.hpp"
#include <functional>
#include <optional>
#include <string_view>

namespace isoduo::detail {
class ComponentType;
enum class FaultPoint;
template <class Validate, class Apply> struct Operation;
struct UsageError;
class WordBreaker;       // word_break.hpp
struct TextFieldState;  // components/text_field.hpp
// What the clipboard does with a text field's selection (the state the pending request keeps, too).
enum class ClipboardAction { copy, cut, paste };
class ComponentWrite;
// The press protocol of a command-like type (component_type.hpp); the layer lets these two reach UiState.
Result commandKeyDown(ComponentWrite& component, KeyPress key);
void commandPointerDown(ComponentWrite& component);

// The pointer capture of a value drag (a slider): the shared UI foundation keeps it from the press to the release and tells the
// type of each move (ComponentType::valueDragMoved). origin/width: the track captured at press (the value basis). seen*: the
// track the latest frame drew the thumb on.
struct ValueDrag {
    Id id;
    double origin = 0, width = 1;
    int x = 0, pressX = 0;
    bool held = false;
    double seenOrigin = 0, seenWidth = 1;
    int threshold = 4;
};

class ComponentRead {
public:
    ComponentRead(UiState& ui, const Component& component) : ui_(ui), component_(component), id_(component.id) {}
    // ---- The component itself.
    // The component's record is the framework's and moves when application code adds a component: use it before running any,
    // and ask the layer (which keeps the component's id) for what is needed after.
    const Component& component() const noexcept { return component_; }
    const Id& id() const noexcept { return id_; }
    // The component's description now; nullopt when it no longer exists.
    std::optional<ComponentSnapshot> describe() const;
    // ---- What an operation may check before it changes anything. Each answers the Result the executor reports.
    Result available(bool ignoreRendererFailure = false) const;
    Result configurationAccess(bool readOnly = false) const;
    Result focusable() const;
    Result invocable() const;
    // ---- Facts about the component's place in the UI.
    bool hasAction() const;
    bool inConfirmationGroup() const;   // a confirmation group's button writes this component
    bool referencedByDialog() const;    // a dialog is made of it or names it
    bool dispatching() const;           // an operation is running now
    std::optional<Shortcut> shortcut() const;   // the first shortcut bound to this component
    bool hasMenu() const;               // a context menu can open on this component
    bool rendererFailed() const;
    // Whether an operation on one of the component's options may run now (a modal's block spares a disabled option's answer).
    Result availableOption(const OptionValue& value) const;
    // A container component (pages, a dialog's members) asks about the components it would hold, which are not itself.
    std::optional<Id> idOf(const ComponentHandle& handle) const;   // nullopt: not a component of this UI
    bool exists(const Id& id) const;
    bool removalPending(const Id& id) const;
    bool inPage(const Id& id) const;            // a page of a paged component holds it
    bool inDialog(const Id& id) const;
    bool hasError(const Id& id) const;          // it shows an error message
    // The focus rests on a component this one holds in `page`.
    bool focusInPage(std::size_t page) const;
    // ---- What the component shows and where the user is.
    std::u16string text() const;                        // the text it shows now: its reader's, its draft or its own value
    std::u16string errorOf(std::string_view id) const;  // the error message component `id` shows; empty without one
    bool focused() const;                               // this component has the focus
    // ---- Text flow (labels and text fields): whether the component may take the value. A refusal is the Result the
    // executor reports; `usage` words a use error as the declared operation's own.
    Result checkTextFlow(TextAlign align, const UsageError& usage) const;
    Result checkTextFlow(JustifyMethod method, const UsageError& usage) const;
    Result checkTextFlow(double multiple, const UsageError& usage) const;
    Result checkTextFlow(int dip, const UsageError& usage) const;
    // ---- A text field's editing rules. A refusal is the Result the executor reports; `usageOperation` names the declared
    // operation a use error is reported under (empty on the semantic channel, which reports none).
    const WordBreaker& dictionary() const;      // the word breaker the field's word segmentation consults
    // The field can be edited now: not read only, not composing, with a source and a write timing, and no operation running.
    Result writableText(const TextFieldState*& field, std::string_view usageOperation = {}) const;
    Result writableRichText(const TextFieldState*& field, std::string_view usageOperation = {}) const;  // and rich
    Result validateTextValue(std::u16string_view value, std::string_view usageOperation) const;  // within the field's limits
    std::optional<Color> namedColor(std::string_view name) const;   // a rich field's color name in the theme now
    bool popupOpen() const;             // this component's popup is open
    bool armed() const;                 // a pointer press armed this component for its release
    bool motionEnabled() const;         // animations may play now (presentation motion, system preference, a visible window)
    // The value drag this component holds, null when it holds none.
    const ValueDrag* valueDrag() const;
    // Where the component's own animation is now, as a share of what it moves; nothing while it is not live (see
    // ComponentType::transitionLive).
    std::optional<double> animatedRatio() const;
    // ---- Appearance and presentation settings.
    const PresentationSettings& settings() const;
    AppearanceCalls appearanceCalls(const Appearance& appearance) const;
    // The focus ring's thickness in physical pixels (layout reserves at least this much around whatever a ring frames).
    int focusRingWidth(const Appearance& appearance, float scale) const;
    // ---- The state the component's type keeps for it; null when it has none of this class.
    template <class State> const State* state() const { return dynamic_cast<const State*>(instance()); }
    // ---- The application's data source. A read that throws stops the UI environment (ADR 0022): nullopt then.
    template <class T> std::optional<T> readSource(const std::function<T()>& read, std::string_view where) const;
    // ---- The typed handle of the component, which every handle of that type compares equal to.
    template <class Handle> Handle handle() const;
protected:
    InstanceState* instance() const;
    UiState& ui_;
    const Component& component_;
    Id id_;
private:
    friend class UiState;
    friend class ComponentType;
};

class ComponentWrite : public ComponentRead {
public:
    using Action = std::function<Result()>;
    ComponentWrite(UiState& ui, Component& component) : ComponentRead(ui, component), writable_(component) {}
    using ComponentRead::component;
    using ComponentRead::state;
    // ---- Change the component.
    Component& component() noexcept { return writable_; }
    template <class State> State* state() { return dynamic_cast<State*>(instance()); }
    void enable(bool enabled);   // disabling the focused component releases the focus
    // ---- Owner configuration the shared services keep for the component.
    Result setError(std::u16string message);     // empty clears; the type must accept errors
    void setReadOnly(bool readOnly);
    // Keeps the text flow property a check accepted, and asks the layout and the host to flow the text again.
    void storeTextFlow(TextAlign align);
    void storeTextFlow(JustifyMethod method);
    void storeTextFlow(double multiple);
    void storeTextFlow(int dip);
    // ---- A text field's content and view. Each runs the field's own editing path (history, the write-back, notification).
    // Replaces [first, last) with `next`'s insertion of `length` code units; `inserted` styles (relative to the insertion)
    // replace the typing style; `undoSelection` is the selection undo restores.
    Result commitReplacement(unsigned first, unsigned last, unsigned length, std::u16string next,
                             const std::vector<StyleSpan>* inserted, std::optional<Selection> undoSelection = std::nullopt);
    Result replaceRange(unsigned first, unsigned last, std::u16string_view insertion, const std::vector<StyleSpan>* inserted);
    Result commitStyle(std::vector<StyleSpan> spans);   // the styles after a style edit, as one history entry
    Result writeSelection(ClipboardAction action);       // copy or cut the selection
    Result pasteClipboard();                             // paste what the clipboard holds
    Result deleteSelection();                            // Delete: the selection, nothing when there is none
    Result editKey(KeyPress key);                        // the keys a text field takes
    void replaceRich(RichText value);                    // the owner's refresh: text and a rich field's styles, history dropped
    bool scrollLinesTo(unsigned first);                  // clamps; true when the position changed
    void settleLines(TextFieldView& view, int textSize, int width);  // arrange hands over its lines, gets view.first back
    void setBlurCallback(std::function<void()> callback);  // empty removes it
    // ---- A text that scrolls sideways (vertical writing): `state` belongs to the component and lives until its removal.
    void setVerticalScroll(ScrollState& state, int maximum, int columnWidth);
    void clearVerticalScroll();
    // Ends a source subscription; a throwing cancel stops the UI environment (ADR 0022) and answers failed.
    Result unsubscribe(std::function<void()> disconnect, std::string_view where);
    // ---- Frames: the host asks for the next frame while a drawing area wants one.
    void scheduleFrames();                       // tells the host the frame requests changed (nothing without a host)
    std::uint64_t nextFrameRequest();            // the ticket of a frame asked for now
    // ---- Ask the shared services for itself.
    Result focus();
    Result invoke();             // run the component's action now, as a press would
    void invalidate();           // the component needs to be drawn again
    void removeSelf();           // remove the component at the next safe point
    // The component takes the focus from wherever it rests, which finishes an edit there (unlike focus(), no check first).
    Result pullFocus();
    void closeOverlays();        // the open popup and the context menu close
    void refreshTooltips();
    void requestReveal();        // ask the host to bring the component into view
    // A pointer press arms the component with the row under it; the release over the same component reaches its type.
    void armPointer(std::optional<std::size_t> option = std::nullopt, std::optional<OptionValue> value = std::nullopt);
    // The component holds `member` in its page `page` (a paged component's membership, kept by the foundation).
    void holdPageMember(const Id& member, std::size_t page);
    // Runs application code on the component's behalf. True when it returned; a throw stops the UI environment (ADR 0022)
    // naming `where`, and the answer is false.
    template <class Call> bool callApplication(std::string_view where, Call&& call);
    Result notify();             // tell the application what changed
    void openPopup();            // the component's popup opens (any other closes)
    void closePopup();           // the component's popup closes when it is the open one
    void animate(double from, double to);   // the component's own animation runs from where it is shown to where it goes
    void cancelAnimation();      // it is at its value now: nothing slides
    // A pointer press on the component starts a value drag over `track` (the foundation keeps the drag record; the type is told
    // of each move). The component must be the one the press armed.
    Result startValueDrag(int x, Rect track, float scale);
    // The application's callback for when the component loses the focus; empty clears it.
    void onBlur(std::function<void()> callback);
    // Runs `body` as part of one operation: what it changes (a removal) commits after it returns.
    template <class Body> auto scoped(Body&& body);
    // error is not a diagnostic, as with a semantic request (ADR 0022).
    // Binds the component's action. `failureKind` says what a throwing action means.
    void bind(Action action, StopReasonKind failureKind = StopReasonKind::applicationException);
    // Binds an action that runs the declared operation `make()` returns, as a semantic request does.
    template <class Make> void bindOperation(StopReasonKind failureKind, Make make);
    // Runs the operation as the host's own input does (a key, a click, going to an error): the semantic channel, so a use
    // error is the same invalidValue result with no diagnostic. perform() is the public entry; this is for input already inside.
    template <class Validate, class Apply> Result runAsInput(Operation<Validate, Apply> operation);
    // Runs the operation as a semantic request for this component (ADR 0022: check, then apply).
    template <class Validate, class Apply> Result perform(Operation<Validate, Apply> operation);
    // ---- The application's source: how an incoming value is subscribed and installed.
    // What a source calls when its value changed; it reads the value again through the component's own handling.
    std::function<void()> sourceNotification();
    // Subscribes `source` first and installs it, with its disconnect, only if that worked (see UiState::replaceSource).
    template <class Installed, class Subscribe>
    Result replaceSource(Installed& installed, std::function<void()>& disconnect, Installed source, Subscribe&& subscribe);
    // ---- Test fault injection (UiState::injectedFault_): the named step throws once when armed.
    void faultPoint(FaultPoint point);
private:
    friend class UiState;
    friend class ComponentType;
    friend Result commandKeyDown(ComponentWrite& component, KeyPress key);
    friend void commandPointerDown(ComponentWrite& component);
    Component& writable_;
};
// The read layer of the component with this id, nullopt when there is none: for code that holds a UiState it cannot see
// inside (layout.cpp) and so cannot make the layer itself. Defined in component_context.cpp.
std::optional<ComponentRead> readOf(UiState& ui, std::string_view id);
}
