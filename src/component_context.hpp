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
// anything changes; the apply step receives the write layer (see Operation below).
//
// Only the shared UI foundation makes these. This header names UiState and never defines it, and neither does any header a
// module includes. Each module includes component_wall.hpp to check that UiState is incomplete. The include_boundary
// test checks the include graph and requires that header (ADR 0024). Everything that needs UiState is defined in
// component_context.cpp and component_calls.cpp; what a layer does with application code, an operation or a source is
// type-erased here, so the templates a module instantiates never need UiState.
#include "appearance_calls.hpp"
#include "core_types.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

namespace isoduo::detail {
class ComponentType;
class WordBreaker;       // word_break.hpp
struct TextFieldState;  // components/text_field_state.hpp
// The places in the UI environment's own code paths where a test can make an internal step throw.
enum class FaultPoint { buttonBind };  // ButtonHandle::bind, after validation and before the action is stored
// What the clipboard does with a text field's selection (the state the pending request keeps, too).
enum class ClipboardAction { copy, cut, paste };
// How a request reached an operation. Only a typed handle call reports a usage error as a diagnostic (ADR 0022); the
// semantic tree and the host's own input actions get the same invalidValue result without one.
enum class CallChannel { typed, semantic };
// Given to an operation's validation, which answers a usage error with `return usage(u"...");`. It reports to its UI
// environment and does not show it: validation can look, never change.
struct UsageError {
    std::string_view operation, component;
    CallChannel channel;
    Result operator()(std::u16string message) const;  // defined in core.cpp
private:
    friend class UiState;
    UsageError(UiState& ui, std::string_view operationName, std::string_view componentId, CallChannel callChannel)
        : operation(operationName), component(componentId), channel(callChannel), ui_(ui) {}
    UiState& ui_;
};
class ComponentRead;
class ComponentWrite;
template <class T> class ReadConnection;
// A fresh lookup may find a replacement. Resuming work needs an identity
// issued from the original installed record.
struct ComponentLookup {
    std::string_view id;
};
class ComponentIdentity {
    friend class UiState;
    friend class ComponentRead;
    friend class ComponentWrite;
    friend struct ComponentCalls;
    ComponentIdentity(Id id, std::weak_ptr<void> lifetime)
        : id_(std::move(id)), lifetime_(std::move(lifetime)) {}
    Id id_;
    std::weak_ptr<void> lifetime_;
};
// One public operation, declared once: its name, a validate step and an apply step. The executor (runOperation in
// core_internal.hpp) is the only caller of the two steps. Validate takes
// `Result (const ComponentRead&, const UsageError&)`, so it can only look, and apply takes `Result (ComponentWrite&)` (ADR
// 0024). The name is what the usage diagnostic and an internal stop report, so it is a literal and reads the same on every
// platform.
template <class Validate, class Apply> struct Operation {
    std::string_view name;
    Validate validate;  // changes nothing; it runs again after a semantic capture
    Apply apply;        // runs once, after validation succeeded
};
template <class Validate, class Apply> Operation(std::string_view, Validate, Apply) -> Operation<Validate, Apply>;
// A borrowed callable of signature R(Args...): two pointers, so making one allocates nothing and cannot fail. Whoever holds it
// must not outlive what it was made from.
template <class Signature> class StepRef;
template <class R, class... Args> class StepRef<R(Args...)> {
public:
    template <class F> requires (!std::is_same_v<std::remove_cvref_t<F>, StepRef>)
    StepRef(F&& step) noexcept  // NOLINT(google-explicit-constructor)
        // object_ is a void* so one member holds any callable, const or not. The const_cast only drops const for storage:
        // call_ casts back to F's own type, so a const callable is still called as const.
        : object_(const_cast<void*>(static_cast<const void*>(&step))),
          call_([](void* object, Args... args) -> R { return (*static_cast<std::remove_reference_t<F>*>(object))(std::forward<Args>(args)...); }) {}
    R operator()(Args... args) const { return call_(object_, std::forward<Args>(args)...); }
private:
    void* object_;
    R (*call_)(void*, Args...);
};
// An Operation with its two steps type-erased and borrowed: what a module hands the shared UI foundation, which runs it
// without the module naming UiState. Making one allocates nothing (an allocation failure belongs to the foundation's boundary,
// not to the module's call), so it borrows the Operation it was made from, which must live until the call returns.
struct ErasedOperation {
    using Validate = StepRef<Result(const ComponentRead&, const UsageError&)>;
    using Apply = StepRef<Result(ComponentWrite&)>;
    std::string_view name;
    Validate validate;
    Apply apply;
    template <class V, class A>
    ErasedOperation(Operation<V, A>&& operation) noexcept  // NOLINT(google-explicit-constructor): every declaration converts
        : name(operation.name), validate(operation.validate), apply(operation.apply) {}
    template <class V, class A>
    ErasedOperation(Operation<V, A>& operation) noexcept  // NOLINT(google-explicit-constructor)
        : name(operation.name), validate(operation.validate), apply(operation.apply) {}
};
// The same with owned steps, for an operation that is kept and run later (a button's press).
struct OwnedOperation {
    using Validate = std::function<Result(const ComponentRead&, const UsageError&)>;
    using Apply = std::function<Result(ComponentWrite&)>;
    std::string_view name;
    Validate validate;
    Apply apply;
    template <class V, class A>
    OwnedOperation(Operation<V, A> operation)  // NOLINT(google-explicit-constructor)
        : name(operation.name), validate(std::move(operation.validate)), apply(std::move(operation.apply)) {}
};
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
    std::uint64_t sequence = 0;
};

class ComponentRead {
public:
    ComponentRead(UiState& ui, const Component& component, const Placement* painted = nullptr);
    // A component that is being created: the framework holds no record of it yet, so the layer reads the caller's.
    struct Unadded {};
    ComponentRead(UiState& ui, const Component& component, Unadded)
        : ui_(ui), unadded_(&component), kind_(component.kind) {}
    // ---- The component itself.
    // Copy configuration from the original instance. A removed component reads as disabled and read-only.
    std::u16string label() const { return configuration().label; }
    bool enabled() const { return configuration().enabled; }
    bool readOnly() const { return configuration().readOnly; }
    bool multiline() const { return configuration().multiline; }
    bool rich() const { return configuration().rich; }
    std::size_t maxLength() const { return configuration().maxLength; }
    unsigned visibleLines() const { return configuration().visibleLines; }
    WritingMode writingMode() const { return configuration().writingMode; }
    int verticalDigits() const { return configuration().verticalDigits; }
    bool acceptsTextValue(std::u16string_view value) const;
    const Id& id() const noexcept { return unadded_ ? unadded_->id : identity_->id_; }
    // The component's description now; nullopt when it no longer exists.
    std::optional<ComponentSnapshot> describe() const;
    // ---- What an operation may check before it changes anything. Each answers the Result the executor reports.
    Result available(bool ignoreRendererFailure = false) const;
    Result configurationAccess(bool readOnly = false) const;
    Result focusable() const;
    // ---- Facts about the component's place in the UI.
    bool hasAction() const;
    bool inConfirmationGroup() const;   // this button owns a confirmation group
    bool hasGroupWriteTiming() const;  // a confirmation group writes this field
    bool referencedByDialog() const;    // a dialog is made of it or names it
    bool dispatching() const;           // an operation is running now
    bool invoking() const;              // a press is running the component's action now
    std::optional<Shortcut> shortcut() const;   // the first shortcut bound to this component
    bool hasMenu() const;               // a context menu can open on this component
    bool rendererFailed() const;
    // Ends when the component is removed; an operation that runs application code takes it first and asks after.
    std::weak_ptr<void> lifetime() const;
    // Whether an operation on one of the component's options may run now (a modal's block spares a disabled option's answer).
    Result availableOption(const OptionValue& value) const;
    // A paged component validates a prospective member by handle. Only an eligible handle yields an ID.
    std::optional<Id> eligiblePageMember(const ComponentHandle& handle) const;
    bool hasError() const;                      // this component shows an error
    bool pageHasError(std::size_t page) const;  // an error on a member of this component's page
    // The focus rests on a component this one holds in `page`.
    bool focusInPage(std::size_t page) const;
    // ---- What the component shows and where the user is.
    std::u16string text() const;                        // the text it shows now: its reader's, its draft or its own value
    std::optional<std::u16string> labelTargetError() const;  // present for an error label, even if its target has no error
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
    Result writableText(std::string_view usageOperation = {}) const;
    Result writableRichText(std::string_view usageOperation = {}) const;  // and rich
    Result validateTextValue(std::u16string_view value, std::string_view usageOperation) const;  // within the field's limits
    std::optional<Color> namedColor(std::string_view name) const;   // a rich field's color name in the theme now
    bool popupOpen() const;             // this component's popup is open
    bool armed() const;                 // a pointer press armed this component for its release
    bool motionEnabled() const;         // animations may play now (presentation motion, system preference, a visible window)
    // The value drag this component holds, empty when it holds none.
    std::optional<ValueDrag> valueDrag() const;
    // Where the component's own animation is now, as a share of what it moves; nothing while it is not live (see
    // ComponentType::transitionLive).
    std::optional<double> animatedRatio() const;
    // ---- Appearance and presentation settings.
    const PresentationSettings& settings() const;
    AppearanceCalls appearanceCalls(const Appearance& appearance) const;
    // The focus ring's thickness in physical pixels (layout reserves at least this much around whatever a ring frames).
    int focusRingWidth(const Appearance& appearance, float scale) const;
    // The state-only part of each layer can also be borrowed during a registry visit. It needs no copy of the id,
    // cannot call application code and, on the read side, needs no writable UI environment.
    class Instance {
    public:
        explicit Instance(const InstanceState* state) : state_(state) {}
        template <class State> const State* state() const { return dynamic_cast<const State*>(state_); }
        // The state a component of this type is known to have; a missing one is an internal framework error.
        template <class State> const State& require(const char* missing = "Component has no field state") const {
            if (const auto* found = state<State>()) return *found;
            throw std::logic_error(missing);
        }
    private:
        const InstanceState* state_;
    };
    // Read local state of the original instance. Internal snapshots may still inspect a pending instance.
    Result inspectInstance(std::string_view site, const std::function<Result(const Instance&, bool readOnly)>& inspect) const;
    // ---- The application's data source. A read that throws stops the UI environment (ADR 0022): nullopt then.
    // `read` may connect another source: the running function is held here, so the replacement does not destroy it.
    template <class T> std::optional<T> readSource(const InstalledRead<T>& read, std::string_view where) const {
        std::optional<T> value;
        const auto running = retainApplication(read.hold());
        // `read` may remove the component: the state lasts until the read returns, for what the caller holds in it.
        const auto held = sharedState();
        if (!readApplication(where, [&] { value.emplace(running()); })) return std::nullopt;
        return value;
    }
    // The UI environment has stopped (ADR 0022).
    bool stopped() const;
protected:
    // Calls application code that stops the UI environment when it throws; false when it did, or the environment had stopped
    // before or stopped during the call.
    bool readApplication(std::string_view where, const std::function<void()>& call) const;
private:
    // Private even to a derived class, which a module could make from a copy of the layer it was given.
    friend class UiState;
    friend class ComponentWrite;
    InstanceState* instance() const;
    std::shared_ptr<const InstanceState> sharedState() const;
    bool hasInstance() const;
    const Component& configuration() const { return unadded_ ? *unadded_ : record(); }
    Component& record() const;  // a stand-in once the component is gone
    UiState& ui_;
    const Component* unadded_ = nullptr;
    const Placement* painted_ = nullptr;
    std::optional<ComponentIdentity> identity_;
    ComponentKind kind_;
    mutable std::optional<bool> sourceStoppedUi_;
    mutable std::shared_ptr<Component> removed_;  // the stand-in, made when first asked for
};

class ComponentWrite : public ComponentRead {
public:
    using Action = std::function<Result()>;
    ComponentWrite(UiState& ui, const Component& component) : ComponentRead(ui, component) {}
    // ---- Change the component.
    class Instance {
    public:
        explicit Instance(InstanceState* state) : state_(state) {}
        template <class State> State* state() { return dynamic_cast<State*>(state_); }
        template <class State> State& require(const char* missing = "Component has no field state") {
            if (auto* found = state<State>()) return *found;
            throw std::logic_error(missing);
        }
    private:
        InstanceState* state_;
    };
    // Mutate only an admitted instance. The callback must finish before any application call.
    Result updateInstance(std::string_view site, const std::function<Result(Instance&)>& update);
    // The typed handle of the component, which every handle of that type compares equal to. Its operations change the
    // component, so the read layer makes none.
    template <class Handle> Handle handle();
    void enable(bool enabled);   // disabling the focused component releases the focus
    // ---- Owner configuration the shared services keep for the component.
    Result setError(std::u16string message);     // empty clears; the type must accept errors
    void setReadOnly(bool readOnly);
    void setVisibleLines(unsigned lines);
    void setWritingMode(WritingMode mode);
    void setVerticalDigits(int digits);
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
    Result replaceRich(RichText value);                  // the owner's refresh: text and a rich field's styles, history dropped
    bool scrollLinesTo(unsigned first);                  // clamps; true when the position changed
    void settleLines(TextFieldView& view, int textSize, int width);  // arrange hands over its lines, gets view.first back
    void setBlurCallback(std::function<void()> callback);  // empty removes it
    // ---- A text that scrolls sideways (vertical writing): `state` belongs to the component and lives until its removal.
    void setVerticalScroll(ScrollState& state, int maximum, int columnWidth);
    void clearVerticalScroll();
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
    Id holdPageMember(const ComponentHandle& member, std::size_t page);
    // Runs application code on the component's behalf. True when it returned; a throw stops the UI environment (ADR 0022)
    // naming `where`, and the answer is false.
    template <class Call> bool callApplication(std::string_view where, Call&& call) {
        return runApplication(where, [&] { static_cast<void>(call()); });
    }
    Result notify();             // tell the application what changed
    Result openPopup();          // the component's popup opens (any other closes)
    void closePopup();           // the component's popup closes when it is the open one
    void animate(double from, double to);   // the component's own animation runs from where it is shown to where it goes
    void cancelAnimation();      // it is at its value now: nothing slides
    // A pointer press on the component starts a value drag over `track` (the foundation keeps the drag record; the type is told
    // of each move). The component must be the one the press armed.
    Result startValueDrag(int x, Rect track, float scale);
    // The application's callback for when the component loses the focus; empty clears it.
    void onBlur(std::function<void()> callback);
    // Runs `body` as part of one operation: what it changes (a removal) commits after it returns.
    template <class Body> auto scoped(Body&& body) {
        OperationHold hold(*this);
        return std::forward<Body>(body)();
    }
    // Binds the component's action. `failureKind` says what a throwing action means.
    void bind(Action action, StopReasonKind failureKind = StopReasonKind::applicationException);
    // Binds an action that runs the declared operation `make()` returns, as a semantic request does.
    void bindOperation(StopReasonKind failureKind, std::function<OwnedOperation()> make);
    // Runs the operation as the host's own input does (a key, a click, going to an error): the semantic channel, so a use
    // error is the same invalidValue result with no diagnostic. perform() is the public entry; this is for input already inside.
    Result runAsInput(ErasedOperation operation);
    // Runs the operation as a semantic request for this component (ADR 0022: check, then apply).
    Result perform(ErasedOperation operation);
    // ---- Test fault injection (UiState::injectedFault_): the named step throws once when armed.
    void faultPoint(FaultPoint point);
private:
    template <class T> friend class ReadConnection;
    // Runs application code that stops the UI environment when it throws; false when it did.
    bool runApplication(std::string_view where, const std::function<void()>& call);
    // ReadConnection supplies the installation check for every notification.
    std::function<void()> sourceNotification(std::function<bool()> current, void (*changed)(ComponentWrite&));
    // A throwing cancel stops the UI environment (ADR 0022) and returns failed.
    Result unsubscribe(std::function<void()> disconnect, std::string_view where);
    // A successful subscription finishes on its original instance even if it is pending removal.
    Result completeSourceInstallation(std::string_view site, const std::function<Result(Instance&)>& publish);
    // Subscribe at the containing application boundary, then install before cancelling the displaced subscription.
    using PublishSubscription = std::function<Result(std::function<void()>&, std::function<void()>&)>;
    Result replaceSubscription(const std::function<std::function<void()>()>& subscribe,
                               const PublishSubscription& publish);
    // Keeps one operation scope open while it lives: what the component changes (a removal) commits after the outermost
    // returns.
    class OperationHold {
    public:
        explicit OperationHold(ComponentWrite& component);
        ~OperationHold() noexcept(false);
        OperationHold(const OperationHold&) = delete;
        OperationHold& operator=(const OperationHold&) = delete;
    private:
        struct Scope;
        Scope* scope_;
    };
    friend class UiState;
    friend Result commandKeyDown(ComponentWrite& component, KeyPress key);
    friend void commandPointerDown(ComponentWrite& component);
};
// What the type dispatch gives a type to make its component's typed handle (ComponentType::handle), since the read layer
// makes none. Only the foundation makes one, so a module cannot ask a type for a handle; it lasts for that one call.
class HandleIssuer {
public:
    HandleIssuer(const HandleIssuer&) = delete;
    HandleIssuer& operator=(const HandleIssuer&) = delete;
    template <class Handle> Handle handle() const;
private:
    friend class UiState;
    HandleIssuer(UiState& ui, std::string_view id) : ui_(ui), id_(id) {}
    UiState& ui_;
    std::string_view id_;
};
// The read layer of the component with this id, nullopt when there is none: for code that holds a UiState it cannot see
// inside (layout.cpp) and so cannot make the layer itself. Defined in component_context.cpp.
std::optional<ComponentRead> readOf(UiState& ui, ComponentLookup lookup);
}
