#pragma once
#include "async_clipboard.hpp"
// Internal host, layout, legacy prototype and regression driver interface.
// Applications use isoduo/core.hpp and typed handles instead.
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include "animation.hpp"
#include "appearance_calls.hpp"
#include "component_calls.hpp"
#include "component_context.hpp"
#include "component_store.hpp"
#include "operation_coordinator.hpp"
#include "core_types.hpp"
#include "confirmation_groups.hpp"
#include "field_connection.hpp"
#include "layout_measure.hpp"
#include "public_operation.hpp"
#include "word_break.hpp"
#include <array>
#include <atomic>
#include <concepts>
#include <exception>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <source_location>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>

namespace isoduo {
class Desktop;
struct RenderDiagnostic;
class TestingSession;
namespace detail {
struct TextFieldWrite;
// What callApplication does when application code throws (ADR 0022); every call site names one.
struct Contain {};  // the UI environment keeps running; the caller answers with its own failed result
struct Stop {       // the UI environment stops, recording the reason, `where` and the exception's message
    explicit Stop(std::string_view site, StopReasonKind reason = StopReasonKind::applicationException)
        : where(site), kind(reason) {}
    std::string_view where;
    StopReasonKind kind;
};
// For application code the framework cannot continue without an answer from (a custom TextMeasure or Appearance):
// stops as Stop does when on the UI thread, then lets the application's exception reach the public function boundary.
struct StopAndRethrow {
    explicit StopAndRethrow(std::string_view site) : where(site) {}
    std::string_view where;
};
// The checks every component creation makes, in order, then the type's own `extra` (the slider's range). A refusal is
// diagnosed under `operation`, except where the UI environment itself admits no creation.
// `recheck`: the second validation of a creation (UiState::createValidated), which leaves out the id its own reservation holds.
Result admitCreation(UiState& state, const Component& component, std::string_view operation, Result extra = {},
                     bool recheck = false);
// The type a creation's id is in use by while the creation is in progress: the component type's name, or "custom".
std::string_view creationTypeName(ComponentKind kind);
// Runs `run` when the scope ends, however it ends. It runs in a destructor, so it must not throw.
template <class Run> struct ScopeExit {
    Run run;
    ~ScopeExit() { run(); }
};

// UI-thread-owned components addressed by logical IDs, never visual part paths.
class UiState {
    friend class isoduo::TestingSession;
    friend struct ApplicationCallProbe;  // tests/application_calls.cpp
    friend class HostClaim;
    friend bool ownedByCallingThread(const UiState*) noexcept;  // public_operation.hpp
    friend void stopAfterInternalError(UiState*, std::string_view, std::exception_ptr) noexcept;
    friend struct TestProbe;  // test-only entry points, defined in tests/test_probe.hpp
    friend Frame isoduo::arrange(const layout::Node&, Ui&, const Appearance&, TextMeasure&,
                                 int, int, float, ScrollState&, std::string_view);
    std::atomic_flag hostClaimed_{};
    void resetHost();
    friend class SemanticPanel;  // semantic_panel.hpp
    friend class ComponentRead;   // component_context.hpp: the two layers of the component context
    friend class ComponentWrite;
    // The shared UI foundation's own code, which reaches the state through the layers: the data connection engine
    // (field_connection.cpp) and the calls a module's handle makes (component_calls.cpp).
    template <class Value, class Handle, class Write> friend struct FieldConnection;
    friend struct ComponentCalls;
public:
    using Action = std::function<Result()>;
    // Nest public operations and callbacks; structural changes commit after the outermost returns.
    class OperationScope {
    public:
        explicit OperationScope(UiState* state, bool deferCapture = false);
        ~OperationScope() noexcept(false);
        OperationScope(const OperationScope&) = delete;
        OperationScope& operator=(const OperationScope&) = delete;
        Result beginForComponent(std::string_view id);

        // Snapshot readers can reenter the UI. Check the same component and
        // its current preconditions again after an outermost capture.
        template <class Validate>
        Result beginValidated(std::string_view id, Validate&& validate) {
            auto result = validate();
            if (!result || !state_ || scope_.active()) return result;
            auto admission = enterForComponent(id);
            if (!admission) return result;
            if (!*admission) return std::move(*admission);
            return validate();
        }

        // Recheck only after a capture. The validator can already hold a component identity, or validate a creation
        // that has no component to find again.
        template <class Validate>
        Result beginRechecked(Validate&& validate) {
            if (!state_ || !enter()) return {};
            return validate();
        }

        template <class Validate>
        Result beginConfigured(std::string_view id, Validate&& validate, bool readOnly = false) {
            if (!state_) return {Status::wrongThread, u"Operation requires the UI thread"};
            return beginValidated(id, [&] {
                if (auto access = state_->configurationAccess(id, readOnly); !access) return access;
                return validate();
            });
        }
    private:
        bool willCapture() const;
        bool enter();
        std::optional<Result> enterForComponent(std::string_view id);
        UiState* state_;
        OperationCoordinator::Scope scope_;
    };
    // The operation of one creation (a component, a dialog or a tooltip), with its id reserved from before the semantic
    // capture until the creation ends. Snapshot readers are application code: validateCreationId refuses a creation
    // one of them makes under the reserved id, so addInstance never replaces an instance and the subscriptions it holds.
    // They can also remove what the creation was about to use, so the creation validates again after the capture
    // (createValidated, the one way to make one).
    class CreationScope {
    public:
        CreationScope(UiState& state, const Id& id, std::string_view type) : reservation_(state, id, type), operation_(&state, true) {}
        template <class Validate>
        Result capture(Validate&& validate) { return operation_.beginRechecked(std::forward<Validate>(validate)); }
    private:
        struct Reservation {
            UiState& state;
            Reservation(UiState& owner, const Id& id, std::string_view type) : state(owner) {
                state.creating_.emplace_back(id, type);
            }
            Reservation(const Reservation&) = delete;
            Reservation& operator=(const Reservation&) = delete;
            ~Reservation() { state.creating_.pop_back(); }  // creations nest, so the last reserved ends first
        } reservation_;
        OperationScope operation_;
    };
    // The one order of every creation (#311), as OperationScope::beginValidated is of an operation on a component: validate,
    // reserve the id, capture, validate again, then create. `validate(recheck)` answers why the arguments are refused
    // (and has diagnosed it); the recheck, after the snapshot readers ran, leaves out the id the reservation holds.
    // `create` runs inside the operation and cannot be refused.
    template <class Validate, class Create>
    Result createValidated(const Id& id, std::string_view type, Validate&& validate, Create&& create) {
        if (auto result = validate(false); !result) return result;
        CreationScope scope(*this, id, type);
        if (auto result = scope.capture([&] { return validate(true); }); !result) return result;
        create();
        return {};
    }
    // The notFound texts of a handle whose lifetime has ended. Each operation keeps the text it has always given (#94
    // decision 7): component handles, context menus and most others say componentGone, dialogs and tooltips uiGone,
    // and ListHandle::focus(OptionValue) answers without text (goneWithoutText).
    static constexpr std::u16string_view componentGone = detail::componentGone;
    static constexpr std::u16string_view uiGone = u"UI no longer exists";
    static constexpr std::u16string_view goneWithoutText = detail::goneWithoutText;
    // The one liveness preamble of every typed handle operation (#94). The body runs inside this Ui's operation scope; a
    // handle whose lifetime has ended (its Ui is gone, its component removed, a tooltip's source removed) runs nothing and
    // answers notFound with `gone`. R is the operation's own return type (Result or a Query). A typed handle operation
    // is written as `return detail::UiState::operate(*this, [&]() -> Result { ... });`.
    template <class Handle, class Body, class R = std::invoke_result_t<Body&>>
    static R operate(const Handle& handle, Body&& body, std::u16string_view gone = componentGone,
                     std::source_location site = std::source_location::current()) {
        return operateHandle(handle, std::forward<Body>(body), gone, site.function_name(), true);
    }
    // The same for a body that runs a declaration itself (it owns the operation scope and starts capture after validation): a
    // contained failure names `operation`.
    template <class Handle, class Body, class R = std::invoke_result_t<Body&>>
    static R operateNamed(const Handle& handle, std::string_view operation, Body&& body) {
        return operateHandle(handle, std::forward<Body>(body), componentGone, operation, false);
    }
    // A typed handle's declared operation, for a handle the foundation owns or a test holds: liveness, then runOperation on its
    // component. A component module's handle makes the same call through detail::execute (component_calls.hpp).
    // `gone` is what a handle of a removed component answers (the usual text unless the operation says otherwise).
    template <class Handle, class Validate, class Apply>
    static Result execute(const Handle& handle, Operation<Validate, Apply> operation, std::u16string_view gone = componentGone) {
        return operateHandle(handle, [&]() -> Result {
            auto& ui = *handle.ui_;
            if constexpr (std::is_constructible_v<ComponentHandle, Handle>) {
                const ComponentIdentity identity(handle.id_, handle.lifetime_);
                return ui.runOperation(identity, CallChannel::typed, std::move(operation));
            } else {
                const auto* target = ui.find(handle.id_);
                if (!target) return {Status::notFound, std::u16string(componentGone)};
                return ui.runOperation(ui.identityOf(*target), CallChannel::typed, std::move(operation));
            }
        }, gone, operation.name, false);
    }
    // The executor for a live component: validate, semantic capture, validate again, apply.
    template <class Validate, class Apply>
    Result runOperation(const ComponentIdentity& identity, CallChannel channel, Operation<Validate, Apply> operation) {
        const auto& id = identity.id_;
        OperationScope scope(this, true);
        const UsageError usage{*this, operation.name, id, channel};
        const auto validate = [&] { return validateStep(identity, operation.validate, usage); };
        if (auto result = validate(); !result) return result;
        if (auto result = scope.beginRechecked(validate); !result) return result;
        return applyStep(identity, operation.apply);
    }
    // The one place a step meets its argument. The component context is made here, after the operation scope began, from the
    // component as it is now; a component that is gone answers as a removed one does.
    template <class Validate>
    Result validateStep(const ComponentIdentity& identity, Validate& validate, const UsageError& usage) {
        if (auto access = componentAdmission(identity); !access) return access;
        // Foundation steps can enter a scoped capability. Legacy component steps take the read context.
        if constexpr (std::is_invocable_v<Validate&, UiState&, const UsageError&>) return validate(*this, usage);
        else return validate(ComponentRead(*this, *find(identity.id_)), usage);
    }
    template <class Apply>
    Result applyStep(const ComponentIdentity& identity, Apply& apply) {
        if (auto access = componentAdmission(identity); !access) return access;
        if constexpr (std::is_invocable_v<Apply&, UiState&>) return apply(*this);
        else {
            ComponentWrite write(*this, *find(identity.id_));
            return apply(write);
        }
    }
    // The parts of a typed handle, borrowed from it: each kind befriends UiState, so they are read here and nowhere else.
    template <class Handle>
    static HandleRef partsOf(const Handle& handle) { return {handle.ui_, handle.lifetime_, handle.id_}; }
    // The liveness preamble of every typed handle operation, for the parts of a handle (detail::HandleRef). `component`: the
    // handle is a component's, whose removal pending at the safe point it answers as gone. `mutating`: the operation changes
    // something, so it needs the UI to accept changes (R is a Result).
    template <class Body, class R = std::invoke_result_t<Body&>>
    static R operateRef(const HandleRef& handle, bool component, bool mutating, Body&& body, std::u16string_view gone,
                        std::string_view where, bool capture) {
        const auto lifetime = handle.lifetime_;
        const bool alive = !lifetime.expired();
        auto* state = alive ? handle.ui_ : nullptr;
        return detail::publicBoundary(state, [&]() -> R {
            OperationScope operation(capture ? state : nullptr);
            // A read can look up its component to construct the context before its own access check.
            const bool owner = ownedByCallingThread(state);
            if (alive && component && !owner) {
                R answer{};
                answer.status = Status::wrongThread;
                answer.message = u"Operation requires the UI thread";
                return answer;
            }
            if (owner && state->stopped()) {
                R answer{};
                answer.status = Status::failed;
                return answer;
            }
            if (!alive || lifetime.expired() ||
                (component && state->operations_.admission(handle.id_, false, lifetime) != Status::ok)) {
                R answer;
                answer.status = Status::notFound;
                answer.message = std::u16string(gone);
                return answer;
            }
            if constexpr (std::is_same_v<R, Result>) {
                if (mutating)
                    if (auto access = state->mutationAccess(); !access) return access;
            }
            return body();
        }, where);
    }
private:
    template <class Handle, class Body, class R = std::invoke_result_t<Body&>>
    static R operateHandle(const Handle& handle, Body&& body, std::u16string_view gone,
                           std::string_view where, bool capture) {
        return operateRef(partsOf(handle), std::is_constructible_v<ComponentHandle, Handle>,
                          std::is_same_v<R, Result>, std::forward<Body>(body), gone, where, capture);
    }
public:
    explicit UiState(std::vector<Component> components);
    ~UiState();
    // Defined in drawing.cpp, which visits the state of every drawing area (components/drawing_area.hpp).
    void invalidateDrawings();
    void arrangeDrawing(const Placement& placement, const Appearance& appearance, float scale, LayoutMeasure& measure);
    void deliverDrawingUsageDiagnostics();
    // A registered draw callback is still waiting for an arrange to run it.
    bool drawingsPending() const;
    // Whether any drawing area, in id order, answers true, and each of them in turn (drawing.cpp).
    template <class Predicate> bool anyDrawing(Predicate predicate) const;
    template <class Visit> void eachDrawing(Visit visit);
    // Keeps the message in diagnostics() and sends it to the platform's debug output.
    void recordDiagnostic(const std::string& message);
    Query<ComponentSnapshot> handleDescribe(std::string_view id);
    Result focusError(const ComponentIdentity& identity);
    // Whether `source` can take a tooltip with `text`, and the id of the source. A creation's validation (createValidated).
    Result planTooltip(const ComponentHandle& source, const std::u16string& text, Id& sourceId) const;
    TooltipHandle addTooltip(const ComponentHandle& source, std::u16string text, unsigned delayMs, const Id& sourceId);
    void tooltipTime(std::uint64_t now);
    void tooltipClock(std::function<std::uint64_t()> clock) { tooltipClock_ = std::move(clock); }
    std::optional<std::uint64_t> tooltipDeadline() const;
    void tooltipHover(std::string_view id);
    const std::u16string* tooltipText(std::string_view id) const;
    void windowActive(bool active);
    // Pointer hover. The host (or a test) reports the real mouse in window coordinates; touch and pen
    // messages (touch = true) are ignored. One call moves both the hover target and the tooltip dwell.
    void pointerOver(const Frame& frame, int x, int y, bool touch = false);
    void pointerLeft();  // the pointer left the client area
    // A drag that must keep the hover where it started (text selection, scrollbar thumb). An id first
    // makes that component the target; an empty id freezes the current one. A slider drag holds it by itself.
    void hoverCapture(std::string_view id);
    void hoverRelease();
    // Re-evaluates the real pointer at its last position; arrange calls it after every layout.
    void hoverRefresh(const Frame& frame);
    // The admitted target (see Ui::hover) and whether the overlay is drawn for it.
    std::optional<HoverTarget> hoverTarget();
    bool hoverDrawn(std::string_view id, const OptionValue* item);
    Query<std::optional<HoverTarget>> hoverQuery();
    void refreshTooltips();
    void scrolled(); // input moved a viewport outside popup content
    // Owned popup snapshots and layout operations for an admitted opening.
    std::optional<PopupParts> popupParts(std::string_view id);
    std::optional<PopupParts> popupParts(const Placement& source);
    bool settlePopup(const Placement& source, std::uint64_t revision, const PopupParts& expected,
                     int offset, ScrollRegion* region);
    bool ownsPopupScroll(const Placement& source, const ScrollRegion& region);
    std::uint64_t popupRevision() const { return popupRevision_; }
    void popupScrolled() { if (invalidate_) invalidate_(); }
    // The components a dialog was asked to hold, by id.
    struct DialogPlan {
        Id initial, fallback;
        std::vector<Id> members;  // distinct, in order
        std::optional<Id> nameLabel;
    };
    // Whether these make a dialog, and what they are. A creation's validation (createValidated).
    Result planDialog(const std::vector<ComponentHandle>& members, const ComponentHandle& initial, const ButtonHandle& fallback,
                      const std::function<void(bool)>& result, const std::optional<LabelHandle>& name, DialogPlan& plan) const;
    DialogHandle addDialog(std::string id, DialogPlan plan, std::function<void(bool)> result);
    NodeRef semanticParent(const NodeRef& ref) const;
    std::optional<std::string_view> dialogFor(std::string_view id) const;
    Result openDialog(const Id& id, const ComponentHandle* opener);
    Result settleDialog(const Id& id, bool confirmed);
    void closePopup();
    // A pointer drag converts the mouse x to a value against the track captured at press, so a layout
    // that moves under the pointer cannot change the value. The thumb is drawn at the pointer, not the value.
    // These entry points are the shared foundation's (src/value_drag.cpp): it keeps the capture and asks the component's type
    // what a move or the end of the drag does to the component (ComponentType::valueDragMoved, valueDragEnded).
    bool beginValueDrag(const Placement& placement, int x, float scale);  // a press on a component whose type drags a value
    Result sliderPointerDown(const Id& id, int x, Rect track, float scale = 1.f);
    Result sliderPointer(const Id& id, int x);
    void sliderTrackRefresh(const Frame& frame);  // end of every arrange: where the held thumb is drawn now
    std::optional<int> sliderDragX(std::string_view id) const;
    // #75 shared animation clock. The host (or a test) supplies the steady time source; with
    // none installed every change is instant. Motion plays only when the source exists, presentation
    // motion is automatic, the system animation preference is on and the window is visible.
    void animationTime(std::function<std::chrono::steady_clock::time_point()> source) { animations_.timeSource(std::move(source)); }
    MotionPreference motionPreference() const;
    Result onMotionPreferenceChange(std::function<void(MotionPreference)> callback);
    Result setSystemMotion(MotionPreference preference);
    void setWindowHidden(bool hidden);       // minimized / fully covered; true ends running ones
    bool motionEnabled() const;
    void finishAnimations();                  // every running animation jumps to its end
    // The one query behind Ui::animating and SemanticTree::animating (same admission and statuses).
    Query<bool> animating() const;
    using FrameClock = std::chrono::steady_clock;
private:
    // A frame's time and callback progress belong to HostSession, which reaches them through HostInput. No desktop
    // host is a friend here (tests/frame_ownership.cmake).
    friend class HostInput;
    class HostFrame {
    public:
        explicit HostFrame(UiState& state, std::optional<FrameClock::time_point> time = {}) : state_(state) {
            state_.frameTime_ = std::max(state_.frameTime_, time ? *time : state_.animations_.now());
            state_.animations_.sample(state_.frameTime_);
        }
        ~HostFrame() { state_.animations_.sample({}); }
        FrameClock::time_point time() const { return state_.frameTime_; }
        HostFrame(const HostFrame&) = delete;
        HostFrame& operator=(const HostFrame&) = delete;
    private:
        UiState& state_;
    };
    Result dispatchFrames();
    Result advanceFrameTime(FrameClock::duration advance, bool testingTimers = false,
                            const HostClaim* testingHost = nullptr);
    bool framesReady() const;
public:
    bool hasFrameRequests() const;
    void discardFrameRequests() noexcept;
    std::function<void()> scheduleFrames;
    bool animationRunning() const;            // host: schedule the next frame only while true
    // Thumb position as a 0..1 share of the track while a transition runs; nothing otherwise.
    std::optional<double> sliderAnimatedRatio(std::string_view id) const;
    bool isRich(std::string_view id) const;
    ComponentHandle layoutHandle(std::string_view id);
    // The component's typed handle, as its type makes it (ComponentType::handle).
    ComponentHandle typedHandle(const Component& component);
    // The UiState behind a layer or a context the foundation handed out. Each befriends UiState alone, so a module, to which
    // UiState is incomplete, has no way to ask.
    template <class Context> static UiState& foundationOf(const Context& context) { return context.ui_; }
    std::optional<Id> layoutId(const ComponentHandle& handle) const;
    bool retiredComponent(const ComponentHandle& handle) const;
    // What registered component types (src/components/) use to act on the state around them.
    // The typed handle of a component of the given handle type; a type's own handle() returns it.
    template <class Handle> ComponentHandle typedHandle(const Component& component) {
        OperationScope operation(this);
        return handleFor<Handle>(component.id);
    }
    // The typed handle of the component with this id, which must exist.
    template <class Handle> Handle handleFor(std::string_view id) { return Handle(this, componentLifetime(id), std::string(id)); }
    // A pointer press arms its component with the row under the press (and that row's value); the release over the
    // same component then reaches pointerUp of its type. A key press arms the component for the release of Space.
    void armPointer(const Id& id, std::optional<std::size_t> option = std::nullopt, std::optional<OptionValue> value = std::nullopt) {
        pointerArmed_ = id; pointerOption_ = option; pointerOptionValue_ = std::move(value);
    }
    void armKey(const Id& id) { keyArmed_ = id; }
    bool popupOpen(std::string_view id) const { return popupSource_ == id; }
    void invalidate() { if (invalidate_) invalidate_(); }
    bool rendererFailed() const { return rendererFailed_; }
    bool hasAction(std::string_view id) const { return actions_.contains(id); }
    bool textComposing(std::string_view id) const;
    Result connectConfirmation(ButtonHandle button, std::vector<ConfirmField> fields,
        std::function<ConfirmationResult(const std::vector<ConfirmFieldChange>&)> submit);
    UiState(const UiState&)=delete;
    UiState& operator=(const UiState&)=delete;
    template<class Read> void readComponentsInOrder(Read read) const { components_.readInOrder(read); }
    ComponentIdentity layoutIdentity(const Component& component) const { return identityOf(component); }
    const Component* layoutRecord(const ComponentIdentity& identity) const {
        return sameInstance(identity) ? find(identity.id_) : nullptr;
    }
    // Internal inspection seam for reclamation regressions.
    std::array<std::size_t, 9> storageCounts() const;
    Component* find(std::string_view id);
    const Component* find(std::string_view id) const;
    // `ownReservation`: the id is the innermost creation's own, which holds the reservation being checked.
    Result validateCreationId(std::string_view id, bool ownReservation = false) const;
    Result rejectUsage(std::string_view operation, std::u16string message, std::string_view component = {},
                       bool writeDebugOutput = true);
    void onUsageDiagnostic(std::function<void(RenderDiagnostic)> callback);
    std::map<Id, std::string, std::less<>> overlayIds;
    std::map<Id, Id, std::less<>> tooltipIds;
    std::vector<std::string> diagnosticMessages;
    std::optional<ComponentSnapshot> describe(std::string_view id, bool requireLive = false);
    std::vector<Verb> snapshotVerbs(const Component&, const ComponentSnapshot&, bool item = false);
    void semanticFrame(const Frame& frame);
    std::string semanticPage(std::string_view id) const;
    bool confirmationGroupContains(std::string_view button, std::string_view field) const {
        return confirmationGroups_.contains(button, field);
    }
    void frameVisibility(std::map<Id, bool, std::less<>> visibility);
    // Current display text: field content, or label text (bound provider wins over static value).
    std::u16string text(std::string_view id);
    std::optional<EditSession> editSnapshot(std::string_view id);
    std::optional<EditSession> hostEdit(std::string_view id);
    Result setValue(std::string_view id, std::u16string value);  // an edit of a text field, for no typed handle
    // Whether invoke would run the component's action now; invoke asks the same.
    Result invocable(std::string_view id) const;
    Result invoke(std::string_view id);
    Result invokeSemanticButton(const NodeSnapshot& snapshot);
    Result available(std::string_view id, bool ignoreRendererFailure = false) const;
    Result availableOption(std::string_view id, const OptionValue& value);

    void bind(Id id, Action action, StopReasonKind failureKind = StopReasonKind::applicationException);
    void onChange(std::function<void()> callback) { changed_ = std::move(callback); }
    // Host requests a new frame when a source notification changes the view.
    Result setPresentation(const PresentationSettings& settings);
    const PresentationSettings& presentation() const { return presentation_; }
    // Focus indicator display state. Only real input moves it: keyDown and the host's pointer press.
    // Programmatic focus, semantic operations and UIA never change it.
    // `never` is checked first and wins over everything, the system's "always show keyboard cues" setting included.
    bool focusIndicatorVisible() const { return presentation_.focusIndicator != FocusIndicatorMode::never && keyboardFocusCues(); }
    // Whether the user is working with the keyboard (or the application forces the display on). Drawing is decided by
    // focusIndicatorVisible(); this one also drives what is not drawing, such as the tooltip that follows keyboard focus.
    bool keyboardFocusCues() const { return keyboardCues_ || systemCues_ || presentation_.focusIndicator == FocusIndicatorMode::always; }
    // The per-component answer the paint code uses: focused, and either shown or an editable text field.
    bool drawsFocusIndicator(const ComponentSnapshot& semantics) const;
    // Stops the UI environment after an error outside application code. Desktop hosts report theirs here.
    void stop(StopReasonKind kind, std::string_view where, std::exception_ptr exception) noexcept;
    // A pointer press anywhere in the client area, including empty space and inert components.
    void pointerPressed();
    // The host mirrors Windows SPI_GETKEYBOARDCUES here (at startup and on WM_SETTINGCHANGE).
    void setSystemKeyboardCues(bool enabled);
    void onPresentation(std::function<void()> callback) { presentationChanged_ = std::move(callback); }
    Result setPaletteOverrides(std::vector<PaletteOverride> overrides);
    const std::vector<PaletteOverride>& paletteOverrides() const { return paletteOverrides_; }
    // The single color entry for painting: built-in palette of this appearance for the current
    // theme variant (or an explicit one), with the override list applied.
    Palette effectivePalette(const Appearance& appearance, const ThemeVariant& variant);
    Query<Palette> queryPalette(const Appearance& appearance, const ThemeVariant& variant);
    Palette effectivePalette(const Appearance& appearance) { return effectivePalette(appearance, presentation_.variant); }
    void bindAppearance(const Appearance* appearance) { boundAppearance_ = appearance; }
    const Appearance* boundAppearance() const { return boundAppearance_; }
    void onInvalidate(std::function<void()> callback) { invalidate_ = std::move(callback); }
    void onRelayout(std::function<void()> callback) { relayout_ = shareForReplacement(std::move(callback)); }
    void setScrollableText(std::string id, ScrollState& state, int maximum, int lineHeight);
    // Sideways scrolling of vertical writing. `state` belongs to the component and lives until its removal; the offset
    // counts pixels from the start of the text (right edge). A label that does not scroll is not focusable.
    void setVerticalScroll(const Id& id, ScrollState& state, int maximum, int columnWidth);
    void clearVerticalScroll(const Id& id);
    // The state registered for sideways scrolling, null when there is none.
    ScrollState* sidewaysScroll(std::string_view id) {
        const auto entry = textScrolls_.find(id);
        return entry != textScrolls_.end() && entry->second.horizontal ? entry->second.state : nullptr;
    }
    void onSemanticPending(std::function<void()> callback) {
        semanticSchedule_ = std::move(callback);
        if (semanticSchedule_ && !semanticPending_.empty()) semanticSchedule_();
    }
    void onReveal(std::function<void(const Id&)> callback) { revealRequested_ = std::move(callback); }
    // Called after each focus move with the previous and new focus (either may be empty).
    void onFocus(std::function<void(const Id& from, const Id& to)> callback) { focusMoved_ = std::move(callback); }
    // Native input methods must finalize before core changes the focused editing target.
    void beforeFocus(std::function<void()> callback) { beforeFocus_ = std::move(callback); }
    // Focus. Declaration order is the Tab order; labels and unavailable components are skipped.
    const Id& focused() const { return focus_; }
    std::uint64_t focusRevision() const { return focusRevision_; }
    std::uint64_t textSession() const { return textSession_; }
    Result focus(std::string_view id);
    std::vector<Id> focusOrder() const;
    // Input routed to the focused component. Hosts call these after translating native messages.
    // Buttons: Enter activates on press, Space on release, pointer on release over the pressed
    // component. A press belongs to the component that received it and dies with focus moves.
    Result addShortcut(Shortcut chord, ButtonHandle target, ComponentHandle scope);
    Result keyDown(KeyPress key);
    Result keyUp(Key key);
    // The host hit-tests and passes the component under the pointer (empty when none).
    Result pointerDown(std::string_view id, std::optional<std::size_t> option = std::nullopt);
    Result pointerUp(std::string_view id, std::optional<std::size_t> option = std::nullopt);
    // Native capture loss or window deactivation: drop every pending press.
    void cancelInput();
    void cancelPointer();
    // C03 text field operations. Keyboard, pointer and these semantic calls share admission rules.
    // Offsets are UTF-16 and never split a surrogate pair. Each successful edit is one undo entry.
    Result textInput(std::u16string_view text);  // committed characters for the focused field
    Result select(std::string_view id, unsigned anchor, unsigned caret);
    Result undo(std::string_view id);
    Result redo(std::string_view id);
    Result paste(std::string_view id, std::u16string_view text);
    Result pasteClipboard(std::string_view id);  // Ctrl+V: styles come along when the clipboard holds a matching payload
    Result copy(std::string_view id);  // writes the selection to the clipboard
    Result cut(std::string_view id);
    Clipboard* clipboard() const { return clipboard_; }
    void setClipboard(Clipboard* clipboard) { pendingClipboard_.reset(); ++clipboardGeneration_; clipboard_ = clipboard; }
    void setAsyncClipboard(AsyncClipboard* clipboard) { pendingClipboard_.reset(); ++clipboardGeneration_; asyncClipboard_ = clipboard; }
    Result completeClipboard(ClipboardDelivery delivery);
    // IME composition targets the field focused when it starts. Preedit stays separate from
    // committed text; one commit is one undo entry; editing keys and commands wait while composing.
    // E01 default: focus leaving commits leftover preedit once, as Microsoft Bopomofo does on blur.
    // Hosts finalize with the IME first, so the IME and core never both commit.
    Result compositionUpdate(std::u16string preedit, unsigned caret);
    Result compositionCommit(std::u16string_view text, unsigned before = 0, unsigned after = 0);
    Result compositionCancel();
    // Horizontal display offset of a field in DIP; 0 for anything but a text field.
    float textOffset(std::string_view id) const;
    // Multi-line view state. arrange hands over the lines it measured and gets the settled first
    // visible line back (view.first): layout is the only place that knows where lines break.
    void settleLines(std::string_view id, TextFieldView& view, int textSize, int width);
    std::optional<TextFieldView> fieldView(std::string_view id) const;
    std::optional<unsigned> arrangedFirstLine(std::string_view id) const;
    ScrollState& lineScroll(const Id& id);  // writable for the shared scrolling (TextFieldState::lineScroll says why)
    bool scrollLinesTo(std::string_view id, unsigned first);  // clamps; true when the position changed
    // A pointer click or drag: like select, but may place the caret at the end of a wrapped line.
    Result selectPointer(std::string_view id, unsigned anchor, unsigned caret, bool upstream);
    // Words, paragraphs and multi-click (#83). Queries and selections share select()'s admission rules.
    void setWordBreaker(std::shared_ptr<const WordBreaker> breaker) { wordBreaker_ = std::move(breaker); }  // null: the system ICU
    // The word and paragraph reads of the semantic tree: no usage diagnostic (components/text_field.cpp).
    Query<TextSpan> wordAt(std::string_view id, unsigned offset);
    Query<TextSpan> paragraphAt(std::string_view id, unsigned offset);
    Query<unsigned> wordStop(std::string_view id, unsigned offset, bool forward);
    // The UIA word and paragraph unit boundaries of a field's committed text (empty for anything that is not a text field).
    std::vector<unsigned> wordUnitBoundaries(std::string_view id) const;
    std::vector<unsigned> paragraphBoundaries(std::string_view id) const;
    // The second and third click of a pointer press (components/text_field.cpp).
    Result doubleClick(std::string_view id, unsigned offset);
    Result tripleClick(std::string_view id, unsigned offset);
    // The host reads the system double-click settings and a clock and lets core count the clicks, so tests
    // can inject both. Without a clock every press counts as a single click.
    struct ClickSettings { std::uint64_t intervalMs = 500; int width = 4, height = 4; };
    void setClickSettings(ClickSettings settings) { clickSettings_ = settings; }
    void setClickClock(std::function<std::uint64_t()> clock) { clickClock_ = std::move(clock); }
    // A primary-button press on a text field: `caret` is the nearest caret position (single click), `cell` the
    // character under the pointer (double and triple click), x/y the press position in the click's coordinates.
    Result textPointerDown(std::string_view id, TextHit caret, unsigned cell, int x, int y, bool extend);
    // A drag with the button held: extends by the unit the press started with (character, word or paragraph).
    Result textPointerDrag(std::string_view id, TextHit caret, unsigned cell);
    struct PointerSelection {
        Selection selection;
        bool upstream = false;
        bool composing = false;
    };
    Query<PointerSelection> pointerSelection(const ComponentIdentity& identity) const;
    void endTextDrag();
    // Owner (application) configuration. These are not user operations and skip admission checks.
    Result setError(std::string_view id, std::u16string message);  // empty clears
    bool storeError(const Id& id, std::u16string message);  // setError without its repaint; answers whether the error changed
    void enable(std::string_view id, bool enabled);  // disabling the focused component releases focus
    void setReadOnly(std::string_view id, bool readOnly);
    void check(std::string_view id, bool checked);
    // Whether the component's type can hold its vertical writing properties.
    static Result writingSupport(const Component& component);
    // Owner replaces a field's content: composition, history and display offset start over.
    void modal(bool active) { modal_ = active; if (active) { closePopup(); closeMenu(); } hoverClear(); refreshTooltips(); }
    Result replaceRich(const ComponentIdentity& identity, RichText value);  // owner refresh of a text field: text and a rich field's spans
    // Rich text (Component::rich fields; others answer notSupported). These edits are for no typed handle (the semantic
    // layer, Ctrl+B/I/U and any menu) and run the typed handle's declarations (components/text_field.cpp).
    Result setRichValue(std::string_view id, RichText value);
    Result setStyle(std::string_view id, unsigned begin, unsigned end, const StyleChange& change);
    Result toggleStyle(std::string_view id, StyleAttribute attribute);
    Result setTypingStyle(std::string_view id, TextStyle style);
    // The committed spans of a rich field (null for others) and the spans of the visible text, which an
    // IME composition is part of (the preedit takes the typing style), for layout and painting.
    std::vector<StyleSpan> visibleStyleSpans(std::string_view id) const;
    // The color of a name for the current theme variant, nullopt for an empty or unknown name.
    std::optional<Color> namedColor(std::string_view id, std::string_view name) const;
    bool modal() const { return modal_; }
    bool stopped() const noexcept { return bool(stopReason_); }
    std::shared_ptr<const std::atomic<bool>> stopAdmission() const noexcept { return stopAdmission_; }
    const std::shared_ptr<const StopReason>& stopReason() const noexcept { return stopReason_; }
    // A read that throws stops the UI environment (ADR 0022).
    template <class Read>
    Answered<Read> readSource(Read&& read, std::string_view where) {
        if (stopped()) return std::nullopt;
        auto value = callApplication(Stop{where}, std::array<bool*, 0>{}, read);
        if (stopped()) return std::nullopt;
        return value;
    }
    // Keep the existing call sites while handing execution to the shared boundary.
    template <class Flags, class Call>
    Answered<Call> callApplication(Contain, const Flags& flags, Call&& call,
                                   std::source_location site = std::source_location::current()) {
        if (rejectApplicationDuringBorrow(site.function_name())) return std::nullopt;
        return executeApplication(flags, call);
    }
    template <class Flags, class Call>
    Answered<Call> callApplication(Stop onThrow, const Flags& flags, Call&& call, bool* causedStop = nullptr) {
        if (rejectApplicationDuringBorrow(onThrow.where)) return std::nullopt;
        return executeApplication(flags, call, [&] {
            if (causedStop) *causedStop = !stopped();
            stop(onThrow.kind, onThrow.where, std::current_exception());
        });
    }
    template <class Flags, class Call>
    Answered<Call> callApplication(StopAndRethrow onThrow, const Flags& flags, Call&& call) {
        if (rejectApplicationDuringBorrow(onThrow.where)) throw std::logic_error("Application call during component borrow");
        return executeApplication(flags, call, [&] {
            if (std::this_thread::get_id() == owner_) stop(onThrow.where, std::current_exception());
            throw;
        });
    }
private:
    OperationCoordinator::Borrow borrowComponent(std::string_view site) const { return {operations_, site}; }
    template <class Read>
    Result inspectOriginalInstance(const ComponentIdentity& identity, std::string_view site, Read&& read) const {
        static_assert(std::is_same_v<std::invoke_result_t<Read&, const ComponentRead::Instance&, bool>, Result>);
        if (!sameInstance(identity)) return {Status::notFound, std::u16string(componentGone)};
        const auto borrow = borrowComponent(site);
        const auto* record = components_.find(identity.id_);
        const ComponentRead::Instance instance(record->state.get());
        return read(instance, record->readOnly);
    }
    template <class Read, class Field = TextFieldState>
    Result inspectTextField(std::string_view id, std::string_view site, Read&& read) const {
        const auto* component = find(id);
        if (!component) return {Status::notFound, std::u16string(componentGone)};
        return inspectOriginalInstance(identityOf(*component), site, [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto* field = Field::from(instance);
            if (!field) return {Status::invalidValue, u"Component is not a text field"};
            return read(*field);
        });
    }
    template <class Cleanup>
    void cleanUpInstance(const ComponentIdentity& identity, std::string_view site, Cleanup&& cleanup) {
        static_assert(std::is_same_v<std::invoke_result_t<Cleanup&, ComponentWrite::Instance&>, void>);
        if (!sameInstance(identity)) return;
        const auto borrow = borrowComponent(site);
        ComponentWrite::Instance instance(components_.find(identity.id_)->state.get());
        cleanup(instance);
    }
    template <class Cleanup>
    void cleanUpInstance(const ComponentWrite& component, std::string_view site, Cleanup&& cleanup) {
        if (component.identity_) cleanUpInstance(*component.identity_, site, std::forward<Cleanup>(cleanup));
    }
    // Only foundation-local steps receive a record. Results carry owned status and text.
    template <class Read>
    Result withComponentRead(const ComponentIdentity& identity, std::string_view site, Read&& read) {
        static_assert(std::is_same_v<std::invoke_result_t<Read&, const Component&>, Result>);
        if (auto access = componentAdmission(identity); !access) return access;
        const auto borrow = borrowComponent(site);
        return read(std::as_const(*find(identity.id_)));
    }
    template <class Write>
    Result withComponentWrite(const ComponentIdentity& identity, std::string_view site, Write&& write) {
        static_assert(std::is_same_v<std::invoke_result_t<Write&, ComponentStore::Record&>, Result>);
        if (auto access = componentAdmission(identity); !access) return access;
        const auto borrow = borrowComponent(site);
        return write(*components_.find(identity.id_));
    }
    bool rejectApplicationDuringBorrow(std::string_view callbackSite) {
        if (!ownedByCallingThread(this)) return false;
        const auto borrowSite = operations_.borrowSite();
        if (borrowSite.empty()) return false;
#ifndef NDEBUG
        const auto site = std::string(callbackSite) + " during component borrow at " + std::string(borrowSite);
        stop(StopReasonKind::internalError, site, {});
#else
        stop(StopReasonKind::internalError, callbackSite, {});
#endif
        return true;
    }
public:
    Result mutationAccess() const;
    bool drawing() const { return drawing_; }
    Result creationAccess() const;
    static UiState* frameOwner(const Frame& frame) noexcept {
        return frame.ownerThread_ == std::this_thread::get_id() && !frame.ownerLifetime_.expired()
            ? frame.ownerState_ : nullptr;
    }
    void bindFrameOwner(Frame& frame) noexcept {
        frame.ownerState_ = this;
        frame.ownerLifetime_ = lifetime_;
        frame.ownerThread_ = owner_;
    }
    void rendererFailed(bool failed);
    // ---- Context menu (src/context_menu.cpp). One menu is open per window; it never changes focus_.
    using MenuEntry = detail::MenuEntry;
    using MenuView = detail::MenuView;
    bool hasMenu(const Component& component) const;
    bool menuOpen() const { return menu_.has_value(); }
    Query<bool> menuOpenQuery() const;
    Query<MenuSnapshot> menuInfo();
    Query<ContextMenuHandle> attachMenu(const Id& target, std::vector<MenuItem> items, MenuMode mode);
    std::optional<MenuView> menuView();
    ScrollState* menuScroll() { return menu_ ? &menu_->scroll : nullptr; }
    std::uint64_t menuRevision() const { return menuRevision_; }
    std::uint64_t dialogRevision() const { return dialogRevision_; }
    // The open dialog's content scroll, which the framework owns; null while no dialog is open.
    ScrollState* dialogScroll() {
        auto it = dialogs_.find(activeDialog_);
        return it == dialogs_.end() ? nullptr : &it->second.scroll;
    }
    bool menuReveal() { return menu_ && std::exchange(menu_->reveal, false); }
    // at: where to open (window pixels); none for the keyboard position. textOffset: the pointer's caret offset.
    Result openMenu(std::string_view id, std::optional<MenuPosition> at, std::optional<OptionValue> item,
                     std::optional<unsigned> textOffset = std::nullopt);
    // Right-button release over a component: option is the pointer's row (lists).
    Result menuPointerOpen(std::string_view id, std::optional<std::size_t> option, std::optional<unsigned> textOffset, MenuPosition at);
    Result closeMenu();
    Result menuExecute(std::string_view itemId);
    Result menuHighlight(std::string_view itemId);
    Result menuPointerDown(std::string_view itemId);
    Result menuPointerUp(std::string_view itemId);
    Result menuKeyDown(KeyPress key);
    Result menuText(std::u16string_view text);
    void menuFrame(const Frame& frame);
    std::optional<Query<NodeSnapshot>> menuNode(const NodeRef& ref);
    std::optional<std::vector<NodeRef>> menuChildren(const NodeRef& parent);
private:
    template<class Body, class R = std::invoke_result_t<Body&>>
    R clipboardCallback(std::string_view where, Body&& body) {
        if (clipboard_->framework_) return body();
        if (auto answer = callApplication(Stop{where}, std::array<bool*, 0>{}, body)) return std::move(*answer);
        if constexpr (std::is_same_v<R, bool>) return false;
        else return {Status::failed, {}, {}};
    }
    friend class ::isoduo::ContextMenuHandle;
    friend class ::isoduo::DialogHandle;
    friend class ::isoduo::TooltipHandle;
    // The bodies of the public simulation operations; only Ui and SemanticPanel reach them.
    friend class ::isoduo::Ui;
    Result simulateHover(std::string_view id, const std::optional<OptionValue>& item);
    Result clearSimulatedHover();
    Result simulateFrame(std::chrono::steady_clock::duration advance);
    Result simulateSystemMotion(MotionPreference preference);
    ReplaceableCallback<std::function<void(RenderDiagnostic)>> usageDiagnostic_;
    std::vector<RenderDiagnostic> drawingUsageDiagnostics_;
    std::map<Id, std::function<void()>, std::less<>> blurCallbacks_;
    Result configurationAccess(std::string_view id, bool readOnly = false) const;
    std::shared_ptr<void> lifetime_ = std::make_shared<int>(0);
    PresentationSettings presentation_;
    std::function<void()> presentationChanged_;
    std::vector<PaletteOverride> paletteOverrides_;
    const Appearance* boundAppearance_ = nullptr;
    bool drawing_ = false;
    std::thread::id owner_ = std::this_thread::get_id();
    ComponentStore components_;
    OperationCoordinator operations_{components_};
    std::map<Id, std::uint64_t, std::less<>> semanticInstances_;
    std::uint64_t nextSemanticInstance_ = 0;
    // The source notification of a field the engine connects. The field is looked up only after the operation's
    // semantic capture, whose snapshot readers are application code that may remove it.
    // The state of a text field, in its instance record until the removal safe point; null for any other component.
    // Defined in core.cpp, where the state is complete.
    // Which page of which paged component (tabs, a navigation list) holds a component: the owner's id and the page's index.
    // The pages themselves are the owner's instance state (components/pages.hpp); the foundation keeps only this membership.
    std::map<Id, std::pair<Id, std::size_t>, std::less<>> pageMembers_;
    struct TooltipState {
        std::u16string text;
        unsigned delayMs = 500;
        std::uint64_t deadline = 0;
        bool eligible = false, visible = false, dismissed = false;
    };
    struct MenuAttachment { MenuMode mode = MenuMode::append; std::vector<MenuItem> items; };
    std::map<Id, MenuAttachment, std::less<>> menuAttachments_;
    // The opening every ContextMenuHandle operation shares: the configuration check (readOnly for a query), then the
    // attachment on this target, notFound "Menu no longer exists" without one. On ok, `attachment` points at it.
    Result menuAttachment(std::string_view target, MenuAttachment*& attachment, bool readOnly = false);
    struct OpenMenu {
        Id target;
        std::optional<OptionValue> item;
        std::optional<MenuPosition> at;
        std::string highlighted, pressed;
        ScrollState scroll;
        bool reveal = false, clipboardText = false;
    };
    std::optional<OpenMenu> menu_;
    std::uint64_t menuRevision_ = 0;  // distinguishes each popup across application calls
    std::map<std::string, Rect, std::less<>> semanticMenuRows_;
    std::vector<MenuEntry> menuEntries(const Id& target);
    Result menuRunBuiltin(const Id& target, std::string_view command);
    Result validateMenuItems(const std::vector<MenuItem>& items) const;
    void menuItemsChanged(const Id& target);
    Result deleteSelection(std::string_view id);  // Delete and the Delete menu item share it
    std::map<Id, TooltipState, std::less<>> tooltips_;
    Id tooltipHover_;
    // Pointer hover. hover_ is the raw target; hoverTarget() filters it against the live state.
    std::optional<HoverTarget> hover_;
    bool hoverSimulated_ = false, hoverCapture_ = false;
    std::optional<std::pair<int, int>> hoverPosition_;  // last real pointer position
    bool hoverLocked() const;
    bool hoverReachable(const HoverTarget& target) const;  // what can be told without reading a source
    // Takes its own copy: describing an item's component reads sources, which may change or clear hover_.
    bool hoverAdmitted(HoverTarget target);
    bool hoverFollowsPointer() const;  // the real pointer decides the hover, not a simulation or a drag
    void hoverSet(std::optional<HoverTarget> target);
    void hoverFromFrame(const Frame& frame, int x, int y);
    void hoverClear();
    std::uint64_t tooltipNow_ = 0;
    void resumeTooltipClock();
    std::optional<std::uint64_t> tooltipPausedAt_;
    std::function<std::uint64_t()> tooltipClock_;
    bool windowActive_ = false, keyboardCues_ = false, systemCues_ = false;
    void focusCuesChanged();
    Id popupSource_;
    std::uint64_t popupRevision_ = 0;
    std::map<Id, bool, std::less<>> visibility_;
    bool hasFrameVisibility_ = false;
    std::map<Id, Rect, std::less<>> semanticBounds_;
    std::map<Id, std::vector<Rect>, std::less<>> semanticOptions_;
    std::vector<Id> semanticOrder_;
    std::map<Id, Rect, std::less<>> semanticPositions_;
    std::set<Id, std::less<>> diagnosedNames_;
    struct DialogState {
        std::vector<Id> members;
        Id initial, fallback, opener, nameLabel;
        std::shared_ptr<std::function<void(bool)>> result;
        ScrollState scroll;  // where the content is scrolled while it is taller than the panel; layout keeps it, opening resets it
    };
    std::map<Id, DialogState, std::less<>> dialogs_;
    Id activeDialog_;
    std::uint64_t dialogRevision_ = 0;  // distinguishes each opening across application calls
    bool dialogTransitioning_ = false;
    bool dialogMember(std::string_view id) const;
    // What textFlowOperation asks and does, by property: alignment, justification, line and paragraph spacing.
    Result checkTextFlow(std::string_view id, TextAlign align, const UsageError& usage) const;
    Result checkTextFlow(std::string_view id, JustifyMethod method, const UsageError& usage) const;
    Result checkTextFlow(std::string_view id, double multiple, const UsageError& usage) const;
    Result checkTextFlow(std::string_view id, int dip, const UsageError& usage) const;
    void storeTextFlow(std::string_view id, TextAlign align);
    void storeTextFlow(std::string_view id, JustifyMethod method);
    void storeTextFlow(std::string_view id, double multiple);
    void storeTextFlow(std::string_view id, int dip);
    template <class Value> void storeTextFlowValue(std::string_view id, Value ComponentConfig::*property, Value value);
    // runOperation for a semantic request. As with a typed handle call, an internal stop names the declared operation.
    template <class Validate, class Apply>
    Result performDeclared(const ComponentIdentity& identity, Operation<Validate, Apply> operation) {
        const auto name = operation.name;
        return detail::publicBoundary(this, [&] { return runOperation(identity, CallChannel::semantic, std::move(operation)); }, name);
    }
    std::list<std::function<void()>> deferredDisconnects_;
    std::function<void()> sourceNotification(std::weak_ptr<void> lifetime, Id id,
                                             std::function<bool()> current,
                                             void (*changed)(ComponentWrite&));
    std::uint64_t nextRequest_ = 0;
    FrameClock::time_point frameTime_{};
    bool dispatchingFrames_ = false;
    struct BoundAction { std::shared_ptr<Action> callback; StopReasonKind failureKind; };  // shared: a running action may bind another
    std::map<Id, BoundAction, std::less<>> actions_;
    Result runButtonInvocation(const ComponentIdentity& identity, CallChannel channel);
    Result executeBoundAction(BoundAction action);
    std::vector<std::pair<Id, std::string_view>> creating_;  // the ids CreationScope reserves with the type creating them, innermost last
    const std::shared_ptr<void>& componentLifetime(std::string_view id) const {
        const auto entry = components_.find(id);
        if (!entry) throw std::logic_error("Component has no instance record");
        return entry->lifetime;
    }
    ComponentIdentity identityOf(const Component& component) const {
        return ComponentIdentity(component.id, componentLifetime(component.id));
    }
    bool sameInstance(const ComponentIdentity& identity) const {
        return components_.matches(identity.id_, identity.lifetime_);
    }
    // The one registration of a component created at run time: its record, with the state its type keeps, and
    // its place among the components. Returns the component's id.
    Id addInstance(Component component);
    void releaseInstanceState(const Id& id);
    ConfirmationGroups confirmationGroups_;
    bool removalPending(std::string_view id) const { return operations_.pending(id); }
    Result componentAdmission(std::string_view id, const std::weak_ptr<void>* lifetime = nullptr) const;
    Result componentAdmission(const ComponentIdentity& identity) const {
        return componentAdmission(identity.id_, &identity.lifetime_);
    }
    std::map<std::size_t, std::shared_ptr<std::function<void(const SemanticEvent&)>>> semanticSubscribers_;
    std::size_t nextSemanticSubscriber_ = 0;
    std::vector<SemanticEvent> semanticPending_;
    std::map<std::uint64_t, std::uint64_t> closedMenuOwners_;
    std::vector<NodeSnapshot> semanticBefore_;
    bool semanticDispatching_ = false;
    bool semanticInspecting_ = false;
    std::function<void()> semanticSchedule_;
    std::function<void(const Id&)> revealRequested_;
    // The bodies of the public SemanticTree operations that read the semantic bookkeeping above; SemanticTree calls them
    // inside its operation boundary (semantic_tree.cpp).
    Query<NodeSnapshot> semanticGet(const NodeRef& ref, std::optional<std::uint64_t> expected = {});
    Query<std::vector<NodeRef>> semanticChildren(const NodeRef& parent);
    Result performSemanticExisting(const NodeRef& ref, std::uint64_t instance, Verb verb, Argument argument) {
        return SemanticTree(*this).performImpl(ref, verb, std::move(argument), instance, std::source_location::current());
    }
    Query<Palette> semanticPalette();
    Query<Color> semanticTextColor(const NodeRef& ref, std::string_view name);
    Query<Subscription> subscribeSemantics(std::function<void(const SemanticEvent&)> callback);
    void dispatchSemanticEvents();
    Query<NodeSnapshot> semanticNode(const NodeRef&, const ComponentIdentity&, const ComponentSnapshot&);
    std::vector<NodeRef> semanticChildRefs(const NodeRef&, const NodeSnapshot*, const ComponentSnapshot*);
    std::vector<NodeSnapshot> semanticSnapshot();
    void semanticDiff();
    void commitRemovals();
    bool retireComponent(const Id& id);
    std::map<Id, std::u16string, std::less<>> errors_;  // the one source for field errors and error labels
    struct ShortcutBinding { Shortcut chord; Id target, scope; };
    std::vector<ShortcutBinding> shortcuts_;
    Id focus_, keyArmed_, pointerArmed_, composing_, executing_;
    std::uint64_t focusRevision_ = 0;
    std::uint64_t keyRevision_ = 0;
    std::uint64_t pointerRevision_ = 0;
    std::optional<ValueDrag> sliderDrag_;
    std::uint64_t sliderDragSequence_ = 0;
    AnimationClock animations_;
    Result effectiveMotionChanged(MotionPreference previous);
    MotionPreference systemMotion_ = MotionPreference::noPreference;
    std::shared_ptr<std::function<void(MotionPreference)>> motionChanged_;
    bool windowHidden_ = false;
    bool sliderTransitionLive(std::string_view id) const;
    void endSliderDrag(bool slide);  // slide: the release of a drag eases to the tick; an interruption lands at once
    void sliderLand(std::string_view id);  // drop a running thumb transition: the thumb is at its value now
    std::optional<std::size_t> pointerOption_;
    std::optional<OptionValue> pointerOptionValue_;
    Clipboard* clipboard_ = nullptr;
    AsyncClipboard* asyncClipboard_ = nullptr;
    struct TextIntent {
        ComponentIdentity identity;
        std::uint64_t revision = 0, selectionChanges = 0, session = 0;
    };
    void captureTextIntent(TextIntent& intent, const TextFieldState& field) const;
    Result continueTextIntent(const TextIntent& intent, bool editing);
    std::uint64_t textSession_ = 0;
    std::uint64_t clipboardGeneration_ = 0;
    struct PendingClipboard {
        std::uint64_t request;
        ClipboardAction action;
        Id target;
        TextIntent intent;
    };
    std::optional<PendingClipboard> pendingClipboard_;
    std::uint64_t nextClipboardRequest_ = 0;
    Result beginClipboard(TextIntent intent, ClipboardAction action, bool rich, ClipboardData data = {});
    Result writeSelection(const ComponentIdentity& identity, ClipboardAction action);
    Result applyClipboard(const ComponentIdentity& identity, std::u16string_view text, std::string_view payload);
    std::shared_ptr<const WordBreaker> wordBreaker_;
    const WordBreaker& dictionary() const { return wordBreaker_ ? *wordBreaker_ : systemIcuBreaker(); }
    // The semantic tree's reads of a text field's words and paragraphs (text_editing.cpp): no diagnostic, no operation scope.
    template <class Value> using TextFieldReading = Value (*)(const ComponentRead&, const TextFieldState&, unsigned offset);
    template <class Value> Query<Value> textAnswer(std::string_view id, unsigned offset, TextFieldReading<Value> read);
    ClickSettings clickSettings_;
    std::function<std::uint64_t()> clickClock_;
    struct ClickRun { Id id; int x = 0, y = 0; std::uint64_t time = 0; unsigned count = 0; } clickRun_;
    unsigned countClick(const Id& id, int x, int y);
    Result focusable(const Component& component) const;
    Result moveFocus(Id next, bool openingDialog = false);
    struct FocusMove { Id from, to; std::weak_ptr<void> previous; };
    std::vector<FocusMove> pendingFocus_;  // focus notifications queued behind the current one
    bool notifyingFocus_ = false;
    Result writable(std::string_view id, std::string_view usageOperation = {});
    Result richWritable(std::string_view id, std::string_view usageOperation = {});
    Result replaceSelection(const ComponentIdentity& identity, std::u16string_view insertion);
    // Replaces [first, last) of the text; insertedSpans (relative to the insertion) override the typing style.
    Result replaceRange(const ComponentIdentity& identity, unsigned first, unsigned last, std::u16string_view insertion,
                        const std::vector<StyleSpan>* insertedSpans);
    Result validateTextValue(std::string_view id, std::u16string_view value, std::string_view usageOperation);
    Result commitReplacement(const ComponentIdentity& identity, unsigned first, unsigned last, unsigned length,
                             std::u16string next, const std::vector<StyleSpan>* insertedSpans,
                             std::optional<Selection> undoSelection = {});
    Result commitStyle(const ComponentIdentity& identity, std::vector<StyleSpan> spans);
    Result submitField(ComponentWrite& component, bool command);
    Result travel(std::string_view id, bool forward);
    Result editKey(KeyPress key);  // the keys a text field takes
    Result beginHostInput(OperationScope& operation);  // text and keys from the host: see its definition
    // Multi-line cursor movement over the lines the last arrange settled. A host that can lay out
    // again on demand registers onRelayout so keys typed faster than frames never see stale lines.
    Result moveCursor(const Id& id, const std::function<bool(TextFieldState&, const TextFieldView&)>& move);
    // Bumped by every property that changes how text lines up (alignment, justification, spacing, the
    // justify-as-left setting): the lines cursor keys use are stale until an arrange sees the new value.
    unsigned layoutRevision_ = 0;
    Result moveLines(const Id& id, int direction, unsigned count, bool shift);
    Result moveLineEdge(const Id& id, bool end, bool shift);
    Result notify();
    ReplaceableCallback<std::function<void()>> changed_;  // a running callback may replace or clear itself
    std::function<void()> invalidate_;
    std::shared_ptr<std::function<void()>> relayout_;
    struct TextScroll { ScrollState* state; int maximum, lineHeight; bool horizontal = false; };
    std::map<std::string, TextScroll, std::less<>> textScrolls_;
    ReplaceableCallback<std::function<void(const Id&, const Id&)>> focusMoved_;
    ReplaceableCallback<std::function<void()>> beforeFocus_;
    void stop(std::string_view where, std::exception_ptr exception) noexcept;
    // Desktop::post may read this gate from any thread. The reason belongs to the UI thread.
    std::shared_ptr<std::atomic<bool>> stopAdmission_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<const StopReason> stopReason_;
    // The one fault injection member. Only TestProbe::injectFault arms it; the named point runs it once.
    struct InjectedFault { FaultPoint point; void (*raise)(); };
    std::optional<InjectedFault> injectedFault_;
    void faultPoint(FaultPoint point) {
        if (injectedFault_ && injectedFault_->point == point) std::exchange(injectedFault_, std::nullopt)->raise();
    }
    bool modal_ = false, dispatching_ = false, invoking_ = false, rendererFailed_ = false;
};
void outputStandaloneUsage(const char* message) noexcept;
}
}
