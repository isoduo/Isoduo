#pragma once
#include "async_clipboard.hpp"
// Internal host, layout, legacy prototype and regression driver interface.
// Applications use isoduo/core.hpp and typed handles instead.
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include "animation.hpp"
#include "appearance_calls.hpp"
#include "component_context.hpp"
#include "core_types.hpp"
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
namespace detail {
std::u16string compositionText(const EditSession& session);
inline const char* stopReasonCode(StopReasonKind kind) noexcept {
    return kind == StopReasonKind::internalError ? "internalError" : "applicationException";
}
// The places in the UI environment's own code paths where a test can make an internal step throw.
enum class FaultPoint { buttonBind };  // ButtonHandle::bind, after validation and before the action is stored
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
// How a request reached an operation. Only a typed handle call reports a usage error as a diagnostic (ADR 0022); the
// semantic tree and the host's own input actions get the same invalidValue result without one.
enum class CallChannel { typed, semantic };
// Given to an operation's validation, which answers a usage error with `return usage(u"...");`.
struct UsageError {
    UiState& ui;
    std::string_view operation, component;
    CallChannel channel;
    Result operator()(std::u16string message) const;  // defined in core.cpp
};
// One public operation, declared once: its name, a validate step and an apply step. The executor (UiState::execute,
// UiState::runOperation) is the only caller of the two steps. A step takes either the UiState (the old interface, which
// the modules not yet moved to the component context still use) or the component context (ADR 0024): validate takes
// `Result (const ComponentRead&, const UsageError&)`, so it can only look, and apply takes `Result (ComponentWrite&)`. The name is what the usage
// diagnostic and an internal stop report, so it is a literal and reads the same on every platform.
template <class Validate, class Apply> struct Operation {
    std::string_view name;
    Validate validate;  // changes nothing; it runs again after a semantic capture
    Apply apply;        // runs once, after validation succeeded
};
template <class Validate, class Apply> Operation(std::string_view, Validate, Apply) -> Operation<Validate, Apply>;
// Pasted text with every line break (CRLF, CR or LF) written as `lineBreak`. Defined in components/text_field.cpp.
std::u16string normalizePaste(std::u16string_view text, char16_t lineBreak);
// What one field kind gives the data connection engine (UiState::FieldConnection). A source value is accepted and shown
// as it is unless the policy says otherwise:
// - `shown(value)` accepts the value but answers what the field shows for it, which may be empty. The value itself stays
//   the source value and the one a draft starts from.
// - `refusal(value)` refuses the value with a non-empty answer, which is the error the field shows.
// Each policy also names its source connection and words the refusal of a source without read and subscribe.
template <class Handle> struct FieldPolicy;
// False for a kind that only writes immediately and keeps no draft: what it shows always comes from its source.
template <class Handle> inline constexpr bool keepsDraft = true;
template <> inline constexpr bool keepsDraft<ListHandle> = false;
// What the policies of the option kinds share.
inline constexpr std::u16string_view optionSourceRefusal = u"An option source requires read and subscribe";
template <> struct FieldPolicy<ListHandle> {
    static constexpr std::string_view readSite = "ListHandle::source: read";
    static constexpr std::string_view sourceConnection = "ListHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = optionSourceRefusal;
    std::vector<OptionItem> items{};  // the list's items
};
template <> struct FieldPolicy<CheckboxHandle> {
    static constexpr std::string_view readSite = "boolSourceChanged: read";  // StopReason::where when read throws
    static constexpr std::string_view sourceConnection = "CheckboxHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = u"A boolean source requires read and subscribe";
};
template <> struct FieldPolicy<RadioGroupHandle> {
    static constexpr std::string_view readSite = "optionSourceChanged: read";
    static constexpr std::string_view sourceConnection = "RadioGroupHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = optionSourceRefusal;
    std::vector<OptionItem> options{};  // the radio group's options
};
template <> struct FieldPolicy<DropdownHandle> {
    static constexpr std::string_view readSite = "dropdownSourceChanged: read";
    static constexpr std::string_view sourceConnection = "DropdownHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = optionSourceRefusal;
    std::vector<OptionItem> options{};  // the dropdown's items
    std::optional<OptionValue> shown(const std::optional<OptionValue>& value) const;  // empty unless an enabled item
};
template <> struct FieldPolicy<SliderHandle> {
    static constexpr std::string_view readSite = "numericSourceChanged: read";
    static constexpr std::string_view sourceConnection = "SliderHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = u"A numeric source requires read and subscribe";
    static constexpr std::string_view initialReadSite = "connectSource: slider read";  // FieldConnection::validateInitial
    SliderRange range{};
    std::u16string_view refusal(int value) const;  // outside the range or off its steps
};
template <> struct FieldPolicy<TextFieldHandle> {
    static constexpr std::string_view readSite = "sourceChanged: text read";
    static constexpr std::string_view richReadSite = "sourceChanged: rich read";  // a field created with Component::rich
    static constexpr std::string_view sourceConnection = "TextFieldHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = u"A text source requires read and subscribe";
    static constexpr std::string_view richSourceConnection = "TextFieldHandle::connectRichSource";
    static constexpr std::u16string_view richSourceRefusal = u"A rich text source requires read and subscribe";
};
// Whether a text field's initial value, visible lines and rich flag are admissible (the rule of Ui::addTextField and of a field supplied as data).
bool validTextField(const Component& component);
// A multi-line box is at least one line tall; the upper bound only keeps layout arithmetic sane.
inline constexpr unsigned maxVisibleLines = 1000;
// The checks every component creation makes, in order, then the type's own `extra` (the slider's range). A refusal is
// diagnosed under `operation`, except where the UI environment itself admits no creation.
Result admitCreation(UiState& state, const Component& component, std::string_view operation, Result extra = {});
// Whether a text field of this configuration can hold this text.
bool validTextValue(const ComponentConfig& component, std::u16string_view text);
// Whether items have distinct nonempty IDs, as every list of options needs.
bool validOptionIds(const std::vector<OptionItem>& items);
// UI-thread-owned controls addressed by logical IDs, never visual part paths.
class UiState {
    friend struct ApplicationCallProbe;  // tests/application_calls.cpp
    friend class HostClaim;
    friend bool ownedByCallingThread(const UiState*) noexcept;  // public_operation.hpp
    friend void stopAfterInternalError(UiState*, std::string_view, std::exception_ptr) noexcept;
    friend struct TestProbe;  // test-only entry points, defined in tests/test_probe.hpp
    friend class DesktopHost;
    friend class isoduo::Desktop;
    friend Frame isoduo::arrange(const layout::Node&, Ui&, const Appearance&, TextMeasure&,
                                 int, int, float, ScrollState&, std::string_view);
    std::atomic_flag hostClaimed_{};
    void resetHost();
    friend class SemanticPanel;  // semantic_panel.hpp
    friend class ComponentRead;   // component_context.hpp: the two layers of the component context
    friend class ComponentWrite;
public:
    using Action = std::function<Result()>;
    // One per component type that has its own module (src/components/module.hpp), specialized there. As a member of
    // UiState it reaches the lifecycle, focus and engine internals without being named here.
    template <class Handle> struct TypeModule;
    // What the two paged types' modules share (components/pages.hpp).
    struct PageModule;
    // Nest public operations and callbacks; structural changes commit after the outermost returns.
    class OperationScope {
    public:
        explicit OperationScope(UiState* state, bool deferCapture = false);
        ~OperationScope() noexcept(false);
        OperationScope(const OperationScope&) = delete;
        OperationScope& operator=(const OperationScope&) = delete;

        // Snapshot readers can reenter the UI. Check the same component and
        // its current preconditions again after an outermost capture.
        template <class Validate>
        Result beginValidated(std::string_view id, Validate&& validate) {
            auto result = validate();
            if (!result || !state_ || active_) return result;
            std::weak_ptr<void> lifetime;
            if (willCapture()) {
                const auto component = state_->instances_.find(id);
                if (component == state_->instances_.end()) return {Status::notFound, std::u16string(componentGone)};
                lifetime = component->second.lifetime;
            }
            if (!enter()) return result;
            if (state_->stopped()) return {Status::failed, u"UI is stopped"};
            const auto current = state_->instances_.find(id);
            if (current == state_->instances_.end() ||
                lifetime.owner_before(current->second.lifetime) || current->second.lifetime.owner_before(lifetime))
                return {Status::notFound, std::u16string(componentGone)};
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
        UiState* state_;
        int uncaught_;
        bool active_ = false;
    };
    // The operation of one component creation (a type module's create), with its id reserved from before the semantic
    // capture until the component exists. Snapshot readers are application code: validateCreationId refuses a creation
    // one of them makes under the reserved id, so addInstance never replaces an instance and the subscriptions it holds.
    class CreationScope {
    public:
        CreationScope(UiState& state, const Component& component) : reservation_(state, component), operation_(&state) {}
    private:
        struct Reservation {
            UiState& state;
            Reservation(UiState& owner, const Component& component) : state(owner) {
                state.creating_.emplace_back(component.id, component.kind);
            }
            Reservation(const Reservation&) = delete;
            Reservation& operator=(const Reservation&) = delete;
            ~Reservation() { state.creating_.pop_back(); }  // creations nest, so the last reserved ends first
        } reservation_;
        OperationScope operation_;
    };
    // The notFound texts of a handle whose lifetime has ended. Each operation keeps the text it has always given (#94
    // decision 7): component handles, context menus and most others say componentGone, dialogs and tooltips uiGone,
    // and ListHandle::focus(OptionValue) answers without text (goneWithoutText).
    static constexpr std::u16string_view componentGone = u"Component no longer exists";
    static constexpr std::u16string_view uiGone = u"UI no longer exists";
    static constexpr std::u16string_view goneWithoutText = u"";
    // The one liveness preamble of every typed handle operation (#94). The body runs inside this Ui's operation scope; a
    // handle whose lifetime has ended (its Ui is gone, its component removed, a tooltip's source removed) runs nothing and
    // answers notFound with `gone`. R is the operation's own return type (Result or a Query). A typed handle operation
    // is written as `return detail::UiState::operate(*this, [&]() -> Result { ... });`.
    template <class Handle, class Body, class R = std::invoke_result_t<Body&>>
    static R operate(const Handle& handle, Body&& body, std::u16string_view gone = componentGone,
                     std::source_location site = std::source_location::current()) {
        return operateHandle(handle, std::forward<Body>(body), gone, site.function_name(), true);
    }
    // The same for a module's operation whose body runs a declaration itself (it owns the operation scope and starts
    // capture after validation): a contained failure names `operation`.
    template <class Handle, class Body, class R = std::invoke_result_t<Body&>>
    static R operateNamed(const Handle& handle, std::string_view operation, Body&& body) {
        return operateHandle(handle, std::forward<Body>(body), componentGone, operation, false);
    }
    // A typed handle's declared operation: liveness, then runOperation on its component.
    // `gone` is what a handle of a removed component answers (the usual text unless the operation says otherwise).
    template <class Handle, class Validate, class Apply>
    static Result execute(const Handle& handle, Operation<Validate, Apply> operation, std::u16string_view gone = componentGone) {
        return operateHandle(handle, [&]() -> Result {
            return handle.ui_->runOperation(handle.id_, CallChannel::typed, std::move(operation));
        }, gone, operation.name, false);
    }
    // The executor for a live component: validate, semantic capture, validate again, apply.
    template <class Validate, class Apply>
    Result runOperation(const Id& id, CallChannel channel, Operation<Validate, Apply> operation) {
        OperationScope scope(this, true);
        const UsageError usage{*this, operation.name, id, channel};
        if (auto result = scope.beginValidated(id, [&] { return validateStep(id, operation.validate, usage); }); !result) return result;
        return applyStep(id, operation.apply);
    }
    // The one place a step meets its argument. The component context is made here, after the operation scope began, from the
    // component as it is now; a component that is gone answers as a removed one does.
    template <class Validate>
    Result validateStep(const Id& id, Validate& validate, const UsageError& usage) {
        if constexpr (std::is_invocable_v<Validate&, UiState&, const UsageError&>) {
            return validate(*this, usage);
        } else {
            const Component* component = find(id);
            if (!component) return {Status::notFound, std::u16string(componentGone)};
            return validate(ComponentRead(*this, *component), usage);
        }
    }
    template <class Apply>
    Result applyStep(const Id& id, Apply& apply) {
        if constexpr (std::is_invocable_v<Apply&, UiState&>) {
            return apply(*this);
        } else {
            Component* component = find(id);
            if (!component) return {Status::notFound, std::u16string(componentGone)};
            ComponentWrite write(*this, *component);
            return apply(write);
        }
    }
    // A typed handle's description, as the handle's describe() answers it; a handle's own describe() is this call.
    template <class Handle>
    static Query<ComponentSnapshot> describeOf(const Handle& handle, std::source_location site = std::source_location::current()) {
        return operate(handle, [&]() -> Query<ComponentSnapshot> { return handle.ui_->handleDescribe(handle.id_); },
                       componentGone, site);
    }
    // A typed handle's query about its component: `body` takes the read layer of the component context.
    template <class Handle, class Body, class R = std::invoke_result_t<Body&, const ComponentRead&>>
    static R inquire(const Handle& handle, Body&& body, std::u16string_view gone = componentGone,
                     std::source_location site = std::source_location::current()) {
        return operate(handle, [&]() -> R {
            const Component* component = handle.ui_->find(handle.id_);
            if (!component) throw std::logic_error("Component has no record");
            return body(ComponentRead(*handle.ui_, *component));
        }, gone, site);
    }
    // A typed handle's connectSource() for a kind whose engine validates the initial value (the slider): the engine reads and
    // validates it before the semantic capture, then runs the shared declaration.
    template <class Handle, class Value>
    static Result connectValidatedSource(const Handle& handle, Source<Value> source) {
        return operateNamed(handle, FieldPolicy<Handle>::sourceConnection, [&] {
            return FieldConnection<Value, Handle>::connectSource(*handle.ui_, handle, std::move(source));
        });
    }
    // The body of every Ui::addXxx: the checks every creation makes, then the component and its instance record, then `setup`
    // (the type's own start, such as binding the checkbox's toggle) with the component's write layer, then the typed handle.
    // `extra` answers the type's own admission rule (the slider's range, the items' IDs), which admitCreation checks after the common ones.
    template <class Handle, class Setup = void (*)(ComponentWrite&), class Extra = Result (*)()>
    static Query<Handle> add(UiState* state, ComponentKind kind, ComponentConfig config, std::string_view operation,
                             Setup setup = [](ComponentWrite&) {}, Extra extra = [] { return Result{}; }) {
        return publicBoundary(state, [&]() -> Query<Handle> {
            Component component(kind, std::move(config));
            if (auto admitted = admitCreation(*state, component, operation, extra()); !admitted)
                return {admitted.status, std::move(admitted.message), std::nullopt};
            CreationScope scope(*state, component);
            const Id id = state->addInstance(std::move(component));
            ComponentWrite write(*state, *state->find(id));
            setup(write);
            return {Status::ok, {}, state->handleFor<Handle>(id)};
        }, operation);
    }
private:
    template <class Handle, class Body, class R = std::invoke_result_t<Body&>>
    static R operateHandle(const Handle& handle, Body&& body, std::u16string_view gone,
                           std::string_view where, bool capture) {
        const bool alive = !handle.lifetime_.expired();
        auto* state = alive ? handle.ui_ : nullptr;
        return detail::publicBoundary(state, [&]() -> R {
            OperationScope operation(capture ? state : nullptr);
            if (state && std::this_thread::get_id() == state->owner_ && state->stopped()) {
                R answer{};
                answer.status = Status::failed;
                return answer;
            }
            bool pending = false;
            if constexpr (std::is_constructible_v<ComponentHandle, Handle>)
                pending = alive && std::this_thread::get_id() == state->owner_ && state->removalPending(handle.id_);
            if (!alive || pending) {
                R answer;
                answer.status = Status::notFound;
                answer.message = std::u16string(gone);
                return answer;
            }
            if constexpr (std::is_same_v<R, Result>) {
                if (auto access = state->mutationAccess(); !access) return access;
            }
            return body();
        }, where);
    }
public:
    explicit UiState(std::vector<Component> components);
    ~UiState();
    // Defined in components/drawing_area.cpp, which holds the drawing areas' state.
    void invalidateDrawings();
    void arrangeDrawing(const Placement& placement, const Appearance& appearance, float scale, LayoutMeasure& measure);
    void deliverDrawingUsageDiagnostics();
    // A registered draw callback is still waiting for an arrange to run it.
    bool drawingsPending() const;
    // Keeps the message in diagnostics() and sends it to the platform's debug output.
    void recordDiagnostic(const std::string& message);
    Query<ComponentSnapshot> handleDescribe(std::string_view id);
    Result focusError(const Id& id);
    TooltipHandle addTooltip(ComponentHandle source, std::u16string text, unsigned delayMs);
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
    // The popup of a component, if it has one; popupAt for a component known to have one.
    std::optional<PopupParts> popupParts(std::string_view id);
    PopupParts popupAt(std::string_view id);
    void popupScrolled() { if (invalidate_) invalidate_(); }
    DialogHandle addDialog(std::string id, std::vector<ComponentHandle> members, ComponentHandle initial, ButtonHandle fallback, std::function<void(bool)> result, std::optional<LabelHandle> name);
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
    bool framesReady() const;
    bool hasFrameRequests() const;
    std::function<void()> scheduleFrames;
    bool animationRunning() const;            // host: schedule the next frame only while true
    // Thumb position as a 0..1 share of the track while a transition runs; nothing otherwise.
    std::optional<double> sliderAnimatedRatio(std::string_view id) const;
    bool isRich(std::string_view id) const;
    ComponentHandle layoutHandle(std::string_view id);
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
    // The state a component's type keeps for it; null when the component has none of this class.
    template <class State> State* instanceState(std::string_view id) {
        const auto entry = instances_.find(id);
        return entry == instances_.end() ? nullptr : dynamic_cast<State*>(entry->second.state.get());
    }
    template <class State> const State* instanceState(std::string_view id) const {
        const auto entry = instances_.find(id);
        return entry == instances_.end() ? nullptr : dynamic_cast<const State*>(entry->second.state.get());
    }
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
    bool textComposing(std::string_view id) const { const auto* field = textState(id); return field && field->session.composing; }
    Result connectConfirmation(ButtonHandle button, std::vector<ConfirmField> fields,
        std::function<ConfirmationResult(const std::vector<ConfirmFieldChange>&)> submit);
    UiState(const UiState&)=delete;
    UiState& operator=(const UiState&)=delete;
    const std::vector<Component>& components() const { return components_; }
    // Internal inspection seam for reclamation regressions.
    std::array<std::size_t, 9> storageCounts() const {
        std::size_t members = 0;
        for (const auto& [id, instance] : instances_)
            if (const auto* state = dynamic_cast<const PagesState*>(instance.state.get()))
                for (const auto& page : state->pages) members += page.members.size();
        return {components_.size(), pageMembers_.size(), members, actions_.size(), errors_.size(),
                tooltips_.size(), instances_.size(),
                confirmationMembers_.size(), pendingRemovals_.size()};
    }
    Component* find(std::string_view id);
    const Component* find(std::string_view id) const;
    Result validateCreationId(std::string_view id) const;
    Result rejectUsage(std::string_view operation, std::u16string message, std::string_view component = {},
                       bool writeDebugOutput = true);
    void onUsageDiagnostic(std::function<void(RenderDiagnostic)> callback);
    std::map<Id, std::string, std::less<>> overlayIds;
    std::map<Id, Id, std::less<>> tooltipIds;
    std::vector<std::string> diagnosticMessages;
    std::optional<ComponentSnapshot> describe(std::string_view id);
    std::vector<Verb> snapshotVerbs(const Component&, const ComponentSnapshot&, bool item = false);
    void semanticFrame(const Frame& frame);
    std::string semanticPage(std::string_view id) const;
    bool confirmationGroupContains(std::string_view button, std::string_view field) const {
        auto group = confirmationMembers_.find(button);
        return group != confirmationMembers_.end() &&
            std::find(group->second.begin(), group->second.end(), field) != group->second.end();
    }
    void frameVisibility(std::map<Id, bool, std::less<>> visibility);
    // Current display text: field content, or label text (bound provider wins over static value).
    std::u16string text(std::string_view id);
    EditSession* edit(std::string_view id);
    Result setValue(std::string_view id, std::u16string value);  // an edit of a text field, for no typed handle
    // Whether invoke would run the component's action now; invoke asks the same.
    Result invocable(std::string_view id) const;
    Result invoke(std::string_view id);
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
    void onRelayout(std::function<void()> callback) { relayout_ = std::move(callback); }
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
    // Focus. Declaration order is the Tab order; labels and unavailable controls are skipped.
    const Id& focused() const { return focus_; }
    Result focus(std::string_view id);
    std::vector<Id> focusOrder() const;
    // Input routed to the focused control. Hosts call these after translating native messages.
    // Buttons: Enter activates on press, Space on release, pointer on release over the pressed
    // control. A press belongs to the control that received it and dies with focus moves.
    Result addShortcut(Shortcut chord, ButtonHandle target, ComponentHandle scope);
    Result keyDown(KeyPress key);
    Result keyUp(Key key);
    // The host hit-tests and passes the control under the pointer (empty when none).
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
    void setClipboard(Clipboard* clipboard) { pendingClipboard_.reset(); clipboard_ = clipboard; }
    void setAsyncClipboard(AsyncClipboard* clipboard) { pendingClipboard_.reset(); asyncClipboard_ = clipboard; }
    Result completeClipboard(ClipboardDelivery delivery);
    // IME composition targets the field focused when it starts. Preedit stays separate from
    // committed text; one commit is one undo entry; editing keys and commands wait while composing.
    // E01 default: focus leaving commits leftover preedit once, as Microsoft Bopomofo does on blur.
    // Hosts finalize with the IME first, so the IME and core never both commit.
    Result compositionUpdate(std::u16string preedit, unsigned caret);
    Result compositionCommit(std::u16string_view text, unsigned before = 0, unsigned after = 0);
    Result compositionCancel();
    // Horizontal display offset of a field in DIP. View state owned here so owner resets clear it.
    float textOffset(std::string_view id) const;
    void setTextOffset(std::string_view id, float offset);
    unsigned textAnchor(std::string_view id, int textSize) const;
    void setTextAnchor(std::string_view id, int textSize, unsigned anchor);
    // Multi-line view state. arrange hands over the lines it measured and gets the settled first
    // visible line back (view.first): layout is the only place that knows where lines break.
    void settleLines(std::string_view id, TextFieldView& view, int textSize, int width);
    const TextFieldView* fieldView(std::string_view id) const;  // lines as last arranged; null for other kinds
    ScrollState& lineScroll(const Id& id);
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
    void endTextDrag();
    // Owner (application) configuration. These are not user operations and skip admission checks.
    Result setError(std::string_view id, std::u16string message);  // empty clears
    void enable(std::string_view id, bool enabled);  // disabling the focused control releases focus
    void setReadOnly(std::string_view id, bool readOnly);
    void check(std::string_view id, bool checked);
    // Whether the component's type can hold its vertical writing properties.
    static Result writingSupport(const Component& control);
    // Owner replaces a field's content: composition, history and display offset start over.
    void modal(bool active) { modal_ = active; if (active) { closePopup(); closeMenu(); } hoverClear(); refreshTooltips(); }
    void replaceRich(std::string_view id, RichText value);  // owner refresh of a text field: text and a rich field's spans
    // Rich text (Component::rich fields; others answer notSupported). These edits are for no typed handle (the semantic
    // layer, Ctrl+B/I/U and any menu) and run the typed handle's declarations (components/text_field.cpp).
    Result setRichValue(std::string_view id, RichText value);
    Result setStyle(std::string_view id, unsigned begin, unsigned end, const StyleChange& change);
    Result toggleStyle(std::string_view id, StyleAttribute attribute);
    Result setTypingStyle(std::string_view id, TextStyle style);
    // The committed spans of a rich field (null for others) and the spans of the visible text, which an
    // IME composition is part of (the preedit takes the typing style), for layout and painting.
    const std::vector<StyleSpan>* styleSpans(std::string_view id) const;
    std::vector<StyleSpan> visibleStyleSpans(std::string_view id) const;
    // The color of a name for the current theme variant, nullopt for an empty or unknown name.
    std::optional<Color> namedColor(std::string_view id, std::string_view name) const;
    bool modal() const { return modal_; }
    bool stopped() const noexcept { return bool(stopReason_); }
    std::shared_ptr<const std::atomic<bool>> stopAdmission() const noexcept { return stopAdmission_; }
    const std::shared_ptr<const StopReason>& stopReason() const noexcept { return stopReason_; }
    // Not const: a read that throws stops the UI environment (ADR 0022).
    template <class T>
    std::optional<T> readSource(const std::function<T()>& read, std::string_view where) {
        if (stopped()) return std::nullopt;
        auto value = callApplication(Stop{where}, std::array<bool*, 0>{}, read);
        if (stopped()) return std::nullopt;
        return value;
    }
    // The boundary around a framework call into application code. Every such call goes through here and says what an
    // exception does. The flags (null entries are skipped) are true for the duration of the call and false afterwards,
    // however it ends. No value means the call threw; a call without a result answers std::monostate when it returns.
    template <class Call>
    using Answered = std::optional<std::conditional_t<std::is_void_v<std::invoke_result_t<Call&>>, std::monostate,
                                                      std::invoke_result_t<Call&>>>;
    // Contain touches no UI environment, so code that has none (the diagnostic receiver) calls it too.
    template <class Flags, class Call>
    static Answered<Call> callApplication(Contain, const Flags& flags, Call&& call) {
        return applicationBoundary(flags, call, [] {});
    }
    template <class Flags, class Call>
    Answered<Call> callApplication(Stop onThrow, const Flags& flags, Call&& call) {
        return applicationBoundary(flags, call,
                                   [&] { stop(onThrow.kind, onThrow.where, std::current_exception()); });
    }
    template <class Flags, class Call>
    Answered<Call> callApplication(StopAndRethrow onThrow, const Flags& flags, Call&& call) {
        return applicationBoundary(flags, call, [&] {
            if (std::this_thread::get_id() == owner_) stop(onThrow.where, std::current_exception());
            throw;
        });
    }
private:
    // The one handler of application exceptions; onThrow runs while the exception is being handled.
    template <class Flags, class Call, class OnThrow>
    static Answered<Call> applicationBoundary(const Flags& flags, Call& call, OnThrow&& onThrow) {
        struct Lower {
            const Flags& flags;
            ~Lower() { for (bool* flag : flags) if (flag) *flag = false; }
        } lower{flags};
        for (bool* flag : flags) if (flag) *flag = true;
        try {
            if constexpr (std::is_void_v<std::invoke_result_t<Call&>>) {
                call();
                return std::monostate{};
            } else {
                return call();
            }
        } catch (...) {
            onThrow();
            return std::nullopt;
        }
    }
public:
    Result mutationAccess() const;
    bool drawing() const { return drawing_; }
    Result creationAccess() const;
    void bindFrameOwner(Frame& frame) noexcept {
        frame.ownerState_ = this;
        frame.ownerLifetime_ = lifetime_;
        frame.ownerThread_ = owner_;
    }
    void rendererFailed(bool failed);
    // ---- Context menu (src/context_menu.cpp). One menu is open per window; it never changes focus_.
    using MenuEntry = detail::MenuEntry;
    using MenuView = detail::MenuView;
    bool hasMenu(const Component& control) const;
    bool menuOpen() const { return menu_.has_value(); }
    Query<bool> menuOpenQuery() const;
    Query<MenuSnapshot> menuInfo();
    Query<ContextMenuHandle> attachMenu(const Id& target, std::vector<MenuItem> items, MenuMode mode);
    std::optional<MenuView> menuView();
    ScrollState* menuScroll() { return menu_ ? &menu_->scroll : nullptr; }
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
    std::optional<std::vector<NodeRef>> menuChildren(const NodeRef& parent) const;
private:
    template<class Body, class R = std::invoke_result_t<Body&>>
    R clipboardCallback(std::string_view where, Body&& body) {
        if (clipboard_->framework_) return body();
        if (auto answer = callApplication(Stop{where}, std::array<bool*, 0>{}, body)) return std::move(*answer);
        if constexpr (std::is_same_v<R, bool>) return false;
        else return {Status::failed, {}, {}};
    }
    friend class ::isoduo::ContextMenuHandle;
    friend class ::isoduo::TabsHandle;
    friend class ::isoduo::NavigationListHandle;
    friend class ::isoduo::TextFieldHandle;
    friend class ::isoduo::ButtonHandle;
    friend class ::isoduo::DrawingAreaHandle;
    friend class ::isoduo::LabelHandle;
    friend class ::isoduo::CheckboxHandle;
    friend class ::isoduo::RadioGroupHandle;
    friend class ::isoduo::SliderHandle;
    friend class ::isoduo::ProgressHandle;
    friend class ::isoduo::DropdownHandle;
    friend class ::isoduo::ListHandle;
    friend class ::isoduo::DialogHandle;
    friend class ::isoduo::TooltipHandle;
    // The bodies of the public simulation operations; only Ui and SemanticPanel reach them.
    friend class ::isoduo::Ui;
    Result simulateHover(std::string_view id, const std::optional<OptionValue>& item);
    Result clearSimulatedHover();
    Result simulateFrame(std::chrono::steady_clock::duration advance);
    Result simulateSystemMotion(MotionPreference preference);
    std::function<void(RenderDiagnostic)> usageDiagnostic_;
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
    std::vector<Component> components_;
    std::map<Id, std::uint64_t, std::less<>> semanticInstances_;
    std::uint64_t nextSemanticInstance_ = 0;
    struct Snapshot { std::u16string text; Selection selection; std::vector<StyleSpan> spans; };
    using PlainTextWrite = std::function<Result(const Change<TextFieldHandle>&)>;
    using RichTextWrite = std::function<Result(const Change<TextFieldHandle, RichText>&)>;
    struct TextWrite {
        std::variant<PlainTextWrite, RichTextWrite> callback;
        explicit operator bool() const {
            return std::visit([](const auto& write) { return bool(write); }, callback);
        }
    };
    // Where a connection keeps its draft: in itself, except for a text field, whose edit session holds it.
    template <class Value, class Handle> struct FieldDraft { Value value{}; };
    template <class Value> struct FieldDraft<Value, TextFieldHandle> {};
    // The data connection engine (ADR 0003, ADR 0004). It owns the read source, its subscription, the draft triple and
    // the write-back, including the flag that marks a write in progress (submitting). A kind without a draft
    // (keepsDraft) leaves value and origin unused and has no edit, confirm or useLatest. A field's public connect*,
    // confirm and useLatest only call the engine.
    template <class Value, class Handle, class Write = std::function<Result(const Change<Handle>&)>>
    struct FieldConnection : FieldDraft<Value, Handle> {
        // What the source reads: the field's value, except that a text field reads its text together with its styles.
        using Read = std::conditional_t<std::is_same_v<Handle, TextFieldHandle>, RichText, Value>;
        bool connected = false;            // the source has delivered a valid value
        bool submitting = false;           // a write of this field is running
        bool confirmationMember = false;   // a confirmation group's button writes it
        Write immediate{}, confirmed{};
        std::function<void()> disconnect;
        // How the value gets written: an immediate or a confirmed write, or a confirmation group.
        bool hasWriteTiming() const { return confirmationMember || immediate || confirmed; }
        // What every change of the value needs (the "can be written" rule): a source and a write timing.
        bool writable() const { return connected && hasWriteTiming(); }
        // Whether a write of this timing may be connected: a source, no group, and not the other timing.
        bool acceptsWrite(bool immediateTiming) const {
            return connected && !confirmationMember && !(immediateTiming ? bool(confirmed) : bool(immediate));
        }
        // Whether the field may join a confirmation group: a source and no write timing yet.
        bool joinable() const { return connected && !hasWriteTiming(); }
        Source<Read> source;
        Value sourceValue{}, origin{};  // the latest source value, the value the draft started from
        FieldPolicy<Handle> policy{};   // with what it needs of this component to judge a source value
        // While the policy refuses the source's value: the error the field showed before, to put back.
        std::optional<std::u16string> errorBeforeRefusal;
        // For a field that validates its initial value when connecting: reads `next` once, before the caller's semantic
        // capture and before anything changes, and reports a refused value as a usage error. connect() reads again.
        static Result validateInitial(UiState& ui, const Handle& handle, const Source<Value>& next,
                                      std::string_view operationName);
        // Replaces the source (replaceSource's rules) and reads the new one. The caller has validated it.
        Result connect(UiState& ui, const Id& id, Source<Read> next);
        // Reads the source and reconciles, inside the caller's operation. A read that removed the component, or asked
        // to, changes nothing; a refused value changes only the field's error, which the next accepted value restores.
        void sourceChanged(UiState& ui, const Id& id);
        // The handle's connectSource(): admits the source, validates the initial value where the policy refuses
        // values, and connects. A text field declares its own (components/text_field.cpp).
        static Result connectSource(UiState& ui, const Handle& handle, Source<Value> next);
        // The handle's connectImmediate() and connectConfirmed().
        static Result connectWrite(UiState& ui, const Handle& handle,
                                   std::function<Result(const Change<Handle>&)> write, bool immediate);
        // The immediate write of a kind without a draft, answering with the write's own result. The caller has admitted
        // it and says where a throwing write stops the UI.
        Result writeThrough(UiState& ui, std::string_view where, const Change<Handle>& change);
        // The same for the component this connection belongs to, through its component context.
        Result writeThrough(ComponentWrite& component, std::string_view where, const Change<Handle>& change);
        // A user edit the caller has admitted: it becomes the draft, and an immediate write runs.
        Result edit(UiState& ui, const Handle& handle, Value next);
        // The same for the component this connection belongs to, through its component context.
        Result edit(ComponentWrite& component, Value next);
        // The two halves of a text field's edit, around the change its edit session makes to the draft: a new draft
        // starts from the source value (an unaccepted one keeps its origin), and an immediate write runs afterwards.
        void startDraft(const UiState& ui);
        Result writeDraft(UiState& ui, std::string_view id);
        // A confirmation group's two halves of a write: the change record of the draft (a rich field's carries its
        // styles), and, once the group's entry accepted the batch, that record's value as the new origin.
        ConfirmFieldChange draftChange(const Handle& handle) const;
        void acceptDraft(const ConfirmFieldChange& written);
        // The handle's confirm() and useLatest(). Static: the field is looked up only after the semantic capture, which
        // runs application code that may remove it.
        static Result confirm(UiState& ui, const Handle& handle, std::string_view operationName);
        static Result useLatest(UiState& ui, const Handle& handle, std::string_view operationName);
    private:
        // The value the field shows for a source value: the value itself unless the policy has `shown`.
        Value shownFor(const Value& latest) const {
            if constexpr (requires { policy.shown(latest); }) return policy.shown(latest);
            else return latest;
        }
        // What a field kind answers for reconcile: whether it can hold a source value (a rich field puts it in its normal
        // form), whether it has no draft, and how it takes the source value over as one.
        bool admits(const UiState& ui, const Id& id, Read& latest) const;
        bool clean(const UiState& ui) const;
        void follow(UiState& ui, const Id& id);
        // Without a draft the field follows the source; a draft, or a write in progress, is kept. Answers whether the
        // value this connection shows changed; never for a text field, whose edit session holds it.
        bool reconcile(UiState& ui, const Id& id, Read latest) {
            const bool untouched = !this->connected || clean(ui);
            if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
                static_cast<Field&>(*this).sourceSpans = std::move(latest.spans);
                sourceValue = std::move(latest.text);
            } else sourceValue = std::move(latest);
            this->connected = true;
            bool changed = false;
            if constexpr (keepsDraft<Handle>) {
                if (!untouched || this->submitting) return false;
                if constexpr (!std::is_same_v<Handle, TextFieldHandle>) changed = this->value != shownFor(sourceValue);
                follow(ui, id);
            }
            return changed;
        }
    };
    using CheckboxConnection = FieldConnection<bool, CheckboxHandle>;
    using TextConnection = FieldConnection<std::u16string, TextFieldHandle, TextWrite>;
    // The instance state of a field type: its data connection (or a record derived from one), whose source
    // subscription ends with the component.
    template <class Connection> struct FieldInstance : InstanceState {
        Connection connection;
        void unsubscribe() override { if (connection.disconnect) connection.disconnect(); }
    };
    // The source notification of a field the engine connects. The field is looked up only after the operation's
    // semantic capture, whose snapshot readers are application code that may remove it.
    template <class Handle> void fieldSourceChanged(const Id& id) {
        const std::weak_ptr<void> lifetime = componentLifetime(id);
        OperationScope operation(this);
        if (!lifetime.expired() && !removalPending(id)) fieldAt<Handle>(id).sourceChanged(*this, id);
    }
    // The draft is the edit session's text. A rich field adds its styles.
    struct Field : TextConnection {
        EditSession session;
        std::vector<Snapshot> past, future;  // field history; never shared between fields
        float offset = 0;
        int offsetTextSize = 0;
        unsigned offsetAnchor = 0;
        struct MultiView {
            TextFieldView view;               // lines as last arranged (geometry rectangles are unused here)
            std::u16string text;          // the visible text those lines were laid out from
            std::vector<StyleSpan> styles; // and its styled runs (rich fields): a style change can re-wrap too
            int size = 0, width = 0;      // text size and wrap width they were laid out at
            unsigned revision = 0;        // layoutRevision_ they were laid out at: a property change makes them stale
            unsigned first = 0;           // first visible line
            unsigned anchor = 0;          // visible-text offset where that line starts: survives a re-wrap
            unsigned caret = 0;           // caret seen by the last arrange: a different one reveals itself
            bool upstream = false, placed = false;
            std::optional<unsigned> pendingFirst;  // set before the first arrange
            float wantX = 0;             // the column an Up/Down run keeps, in pixels from the line start
            unsigned wantFrom = ~0u;     // the caret that run last left it at: any other caret starts a new run
            ScrollState scroll;           // pixel offset = first * line height, for the field's scrollbar region
        } multi;
        WordSegmentation segmentation = WordSegmentation::dictionary;
        // A double or triple click arms a drag that grows by that unit while the selection stays as the click left it.
        struct UnitDrag { enum class Unit { character, word, paragraph } unit = Unit::character; TextSpan origin; Selection last; } drag;
        bool rich = false;                     // Component::rich
        std::vector<StyleSpan> spans, sourceSpans, originSpans;  // committed styles, last source value, last written value
        std::optional<TextStyle> typing;       // the temporary typing style, valid while the selection has not moved
        std::uint64_t typingMoves = 0;
        std::vector<NamedColor> colors;
    };
    // The state of a text field, in its instance record until the removal safe point; null for any other component.
    Field* textState(std::string_view id) {
        auto* state = instanceState<FieldInstance<Field>>(id);
        return state ? &state->connection : nullptr;
    }
    const Field* textState(std::string_view id) const {
        const auto* state = instanceState<FieldInstance<Field>>(id);
        return state ? &state->connection : nullptr;
    }
    using RadioConnection = FieldConnection<std::optional<OptionValue>, RadioGroupHandle>;
    using DropdownConnection = FieldConnection<std::optional<OptionValue>, DropdownHandle>;
    // The instance state of tabs and of a navigation list (components/pages.hpp).
    struct PagesState final : InstanceState {
        std::vector<TabPage> pages;
        std::size_t active = 0, candidate = 0;
        bool switching = false;
        std::function<void(OptionValue, OptionValue)> changed;
    };
    // The pages of a component known to have them; a missing state is an internal framework error.
    PagesState& pagesAt(std::string_view id) {
        auto* state = instanceState<PagesState>(id);
        if (!state) throw std::logic_error("Component has no pages");
        return *state;
    }
    const PagesState& pagesAt(std::string_view id) const {
        const auto* state = instanceState<PagesState>(id);
        if (!state) throw std::logic_error("Component has no pages");
        return *state;
    }
    std::map<Id, std::pair<Id, std::size_t>, std::less<>> pageMembers_;
    // The connection's sourceValue is the selection the source last notified; reads that need the live one ask again.
    using ListConnection = FieldConnection<std::optional<OptionValue>, ListHandle>;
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
    std::map<std::string, Rect, std::less<>> semanticMenuRows_;
    std::vector<MenuEntry> menuEntries(const Id& target) const;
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
    bool hoverAdmitted(const HoverTarget& target);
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
        std::function<void(bool)> result;
        bool configured = false, transitioning = false;
    };
    std::map<Id, DialogState, std::less<>> dialogs_;
    Id activeDialog_;
    bool dialogTransitioning_ = false;
    bool dialogMember(std::string_view id) const;
    using SliderConnection = FieldConnection<int, SliderHandle>;
    // The field state behind a field's handle, by handle kind (the one place that pairs a kind with what its instance
    // record keeps). Null when the component has none.
    template <class Handle> auto* fieldOf(std::string_view id) {
        if constexpr (std::is_same_v<Handle, CheckboxHandle>) {
            auto* state = instanceState<FieldInstance<CheckboxConnection>>(id);
            return state ? &state->connection : nullptr;
        }
        else if constexpr (std::is_same_v<Handle, TextFieldHandle>) return textState(id);
        else if constexpr (std::is_same_v<Handle, RadioGroupHandle>) {
            auto* state = instanceState<FieldInstance<RadioConnection>>(id);
            return state ? &state->connection : nullptr;
        }
        else if constexpr (std::is_same_v<Handle, DropdownHandle>) {
            auto* state = instanceState<FieldInstance<DropdownConnection>>(id);
            return state ? &state->connection : nullptr;
        }
        else if constexpr (std::is_same_v<Handle, ListHandle>) {
            auto* state = instanceState<FieldInstance<ListConnection>>(id);
            return state ? &state->connection : nullptr;
        }
        else {
            static_assert(std::is_same_v<Handle, SliderHandle>);
            auto* state = instanceState<FieldInstance<SliderConnection>>(id);
            return state ? &state->connection : nullptr;
        }
    }
    // The same for a component known to have it; a missing one is an internal framework error.
    template <class Handle> auto& fieldAt(std::string_view id) {
        auto* field = fieldOf<Handle>(id);
        if (!field) throw std::logic_error("Component has no field state");
        return *field;
    }
    // Runs f on the connection of the field with this id, whichever confirmable kind (a ConfirmField alternative) it is.
    template <class F> void withConnection(std::string_view id, F&& f) {
        [&]<class... Handle>(std::variant<Handle...>*) {
            auto visit = [&]<class One>() { if (auto* field = fieldOf<One>(id)) f(*field); };
            (visit.template operator()<Handle>(), ...);
        }(static_cast<ConfirmField*>(nullptr));
    }
    // The declarations behind the engine's operations and removal. Defined in field_connection.hpp and
    // components/module.hpp. `field` returns the connection and is called only for a component that is still alive;
    // `id`, `handle` and `source` outlive the operation.
    template <class Handle, class Value> static auto sourceOperation(const Handle& handle, Source<Value>& source);
    template <class FieldAccess, class Write> static auto fieldWriteOperation(const Id& id, FieldAccess field, Write write, bool immediate);
    // The same through the handle, for a handle method that holds no UiState: the connection is looked up in the executor.
    template <class Handle, class Write> static auto fieldWriteOperation(const Handle& handle, Write write, bool immediate);
    template <class Handle> static auto confirmOperation(const Handle& handle, std::string_view name);
    template <class Handle> static auto useLatestOperation(const Handle& handle, std::string_view name);
    static auto removeOperation(const Id& id);
    template <class Value> static auto textFlowOperation(std::string_view name, const Id& id, Value value);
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
    Result performDeclared(const Id& id, Operation<Validate, Apply> operation) {
        const auto name = operation.name;
        return detail::publicBoundary(this, [&] { return runOperation(id, CallChannel::semantic, std::move(operation)); }, name);
    }
    // The connection swap of every connectSource that subscribes to the application's source (ADR 0003). The new
    // source's subscribe runs first, before anything changes: if it throws, `installed` and `disconnect` keep the old
    // source and its live subscription and the call fails without stopping the Ui. Only then is the old subscription
    // cancelled and the new source installed. A notification the subscribe fires before returning sees the old source.
    template <class Installed, class Subscribe>
    Result replaceSource(Installed& installed, std::function<void()>& disconnect, Installed source, Subscribe&& subscribe);
    std::list<std::function<void()>> deferredDisconnects_;
    std::function<void()> sourceNotification(std::weak_ptr<void> lifetime, Id id,
                                             void (UiState::*changed)(const Id&) = nullptr);
    std::uint64_t nextRequest_ = 0;
    FrameClock::time_point frameTime_{};
    bool dispatchingFrames_ = false;
    struct BoundAction { Action callback; StopReasonKind failureKind; };
    std::map<Id, BoundAction, std::less<>> actions_;
    // One record per component, from its creation to its removal safe point: the token its handles watch and
    // the state its type keeps for it.
    struct ComponentInstance {
        std::shared_ptr<void> lifetime = std::make_shared<int>(0);
        std::unique_ptr<InstanceState> state;
    };
    std::map<Id, ComponentInstance, std::less<>> instances_;
    std::vector<std::pair<Id, ComponentKind>> creating_;  // the ids CreationScope reserves, innermost last
    const std::shared_ptr<void>& componentLifetime(std::string_view id) const {
        const auto entry = instances_.find(id);
        if (entry == instances_.end()) throw std::logic_error("Component has no instance record");
        return entry->second.lifetime;
    }
    // The one registration of a component created at run time: its record, with the state its type keeps, and
    // its place among the components. Returns the component's id.
    Id addInstance(Component component);
    void releaseInstanceState(const Id& id);
    std::map<Id, std::vector<Id>, std::less<>> confirmationMembers_;
    std::vector<Id> pendingRemovals_;
    Id retiring_;
    bool removalPending(std::string_view id) const;
    unsigned operationDepth_ = 0;
    std::map<std::size_t, std::shared_ptr<std::function<void(const SemanticEvent&)>>> semanticSubscribers_;
    std::size_t nextSemanticSubscriber_ = 0;
    std::vector<SemanticEvent> semanticPending_;
    std::vector<NodeSnapshot> semanticBefore_;
    bool semanticDispatching_ = false;
    bool semanticInspecting_ = false;
    std::function<void()> semanticSchedule_;
    std::function<void(const Id&)> revealRequested_;
    // The bodies of the public SemanticTree operations that read the semantic bookkeeping above; SemanticTree calls them
    // inside its operation boundary (semantic_tree.cpp).
    Query<NodeSnapshot> semanticGet(const NodeRef& ref);
    Query<std::vector<NodeRef>> semanticChildren(const NodeRef& parent);
    Query<Palette> semanticPalette();
    Query<Color> semanticTextColor(const NodeRef& ref, std::string_view name);
    Query<Subscription> subscribeSemantics(std::function<void(const SemanticEvent&)> callback);
    void dispatchSemanticEvents();
    Query<NodeSnapshot> semanticNode(const NodeRef&, const ComponentSnapshot&);
    std::vector<NodeSnapshot> semanticSnapshot();
    void semanticDiff();
    bool committingRemovals_ = false;
    void commitRemovals();
    std::map<Id, std::u16string, std::less<>> errors_;  // the one source for field errors and error labels
    struct ShortcutBinding { Shortcut chord; Id target, scope; };
    std::vector<ShortcutBinding> shortcuts_;
    Id focus_, keyArmed_, pointerArmed_, composing_, executing_;
    std::optional<ValueDrag> sliderDrag_;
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
    enum class ClipboardAction { copy, cut, paste };
    struct PendingClipboard {
        std::uint64_t request;
        ClipboardAction action;
        Id target;
        std::weak_ptr<void> lifetime;
        std::uint64_t revision, selectionChanges;
    };
    std::optional<PendingClipboard> pendingClipboard_;
    std::uint64_t nextClipboardRequest_ = 0;
    Result beginClipboard(std::string_view id, Field& field, ClipboardAction action, ClipboardData data = {});
    Result writeSelection(std::string_view id, Field& field, ClipboardAction action);
    Result applyClipboard(std::string_view id, std::u16string_view text, std::string_view payload);
    std::shared_ptr<const WordBreaker> wordBreaker_;
    const WordBreaker& dictionary() const { return wordBreaker_ ? *wordBreaker_ : systemIcuBreaker(); }
    Words wordsOf(const Field& field) const { return segmentWords(field.session.text, field.segmentation, dictionary()); }
    ClickSettings clickSettings_;
    std::function<std::uint64_t()> clickClock_;
    struct ClickRun { Id id; int x = 0, y = 0; std::uint64_t time = 0; unsigned count = 0; } clickRun_;
    unsigned countClick(const Id& id, int x, int y);
    Result focusable(const Component& control) const;
    Result moveFocus(Id next);
    std::vector<std::pair<Id, Id>> pendingFocus_;  // focus notifications queued behind the current one
    bool notifyingFocus_ = false;
    Result writable(std::string_view id, Field*& field, std::string_view usageOperation = {});
    Result richWritable(std::string_view id, Field*& field, std::string_view usageOperation = {});
    Result replaceSelection(std::string_view id, Field& field, std::u16string_view insertion);
    // Replaces [first, last) of the text; insertedSpans (relative to the insertion) override the typing style.
    Result replaceRange(std::string_view id, Field& field, unsigned first, unsigned last, std::u16string_view insertion,
                        const std::vector<StyleSpan>* insertedSpans);
    Result validateTextValue(std::string_view id, std::u16string_view value, std::string_view usageOperation);
    Result commitReplacement(std::string_view id, Field& field, unsigned first, unsigned last, unsigned length,
                             std::u16string next, const std::vector<StyleSpan>* insertedSpans,
                             std::optional<Selection> undoSelection = {});
    Result commitStyle(std::string_view id, Field& field, std::vector<StyleSpan> spans);
    TextStyle insertionStyle(const Field& field, unsigned first, unsigned last) const;
    bool sourceMatches(const Field& field) const { return field.session.text == field.sourceValue && field.spans == field.sourceSpans; }
    Result submitField(std::string_view id, Field& field, const TextWrite& write, bool command);
    Result travel(std::string_view id, bool forward);
    Result editKey(KeyPress key);  // the keys a text field takes
    // Multi-line cursor movement over the lines the last arrange settled. A host that can lay out
    // again on demand registers onRelayout so keys typed faster than frames never see stale lines.
    TextFieldView verticalView(const Id& id);
    // Bumped by every property that changes how text lines up (alignment, justification, spacing, the
    // justify-as-left setting): the lines cursor keys use are stale until an arrange sees the new value.
    unsigned layoutRevision_ = 0;
    Result moveLines(const Id& id, int direction, unsigned count, bool shift);
    Result moveLineEdge(const Id& id, bool end, bool shift);
    Result notify();
    std::function<void()> changed_, invalidate_, relayout_;
    struct TextScroll { ScrollState* state; int maximum, lineHeight; bool horizontal = false; };
    std::map<std::string, TextScroll, std::less<>> textScrolls_;
    std::function<void(const Id&, const Id&)> focusMoved_;
    std::function<void()> beforeFocus_;
    void stop(std::string_view where, std::exception_ptr exception) noexcept;
    void stop(StopReasonKind kind, std::string_view where, std::exception_ptr exception) noexcept;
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
template<class Body> std::invoke_result_t<Body&> LayoutMeasure::invoke(const char* where, Body&& body) {
    if (!ui_ || measure_.framework_) return body();
    return *ui_->callApplication(StopAndRethrow{where}, std::array<bool*, 0>{}, body);
}
template<class Body> std::invoke_result_t<Body&> AppearanceCalls::call(const char* where, Body&& body) const {
    if (isBuiltinAppearance(appearance_)) return body();
    return *ui_.callApplication(StopAndRethrow{where}, std::array<bool*, 0>{}, body);
}
// The component context's member templates (component_context.hpp), which need UiState to be complete.
template <class T> std::optional<T> ComponentRead::readSource(const std::function<T()>& read, std::string_view where) const {
    return ui_.readSource(read, where);
}
template <class Handle> Handle ComponentRead::handle() const { return ui_.handleFor<Handle>(id_); }
template <class Make> void ComponentWrite::bindOperation(StopReasonKind failureKind, Make make) {
    ui_.bind(id(), [&ui = ui_, id = id(), make = std::move(make)] {
        return ui.runOperation(id, CallChannel::semantic, make());
    }, failureKind);
}
template <class Validate, class Apply> Result ComponentWrite::perform(Operation<Validate, Apply> operation) {
    const Id self = id();  // the steps may run application code that adds components, which moves this one
    return ui_.performDeclared(self, std::move(operation));
}
template <class Validate, class Apply> Result ComponentWrite::runInput(Operation<Validate, Apply> operation) {
    const Id self = id();
    return ui_.runOperation(self, CallChannel::semantic, std::move(operation));
}
template <class Body> auto ComponentWrite::scoped(Body&& body) {
    UiState::OperationScope scope(&ui_);
    return std::forward<Body>(body)();
}
template <class Installed, class Subscribe>
Result ComponentWrite::replaceSource(Installed& installed, std::function<void()>& disconnect, Installed source, Subscribe&& subscribe) {
    return ui_.replaceSource(installed, disconnect, std::move(source), std::forward<Subscribe>(subscribe));
}
void outputStandaloneUsage(const char* message) noexcept;
}
}
