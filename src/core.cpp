#include "core_internal.hpp"
#include "menu_ids.hpp"
#include "palette.hpp"
#include "component_type.hpp"
#include "utf.hpp"
#include "rich_text.hpp"
#include "isoduo/diagnostics.hpp"
#include <source_location>
#include <stdexcept>
#include <cmath>
#include <limits>
#include <cstdio>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
namespace isoduo {
namespace {
void outputDiagnostic(const std::string& message) {
#ifdef _WIN32
    auto utf16 = detail::utf16FromUtf8(message);
    std::wstring wide(utf16.begin(), utf16.end()); OutputDebugStringW(wide.c_str());
#else
    std::fputs(message.c_str(), stderr);
#endif
}
}
void detail::outputStandaloneUsage(const char* message) noexcept {
#ifdef _WIN32
    OutputDebugStringA(message);
#else
    std::fputs(message, stderr);
#endif
}
namespace {
bool validText(std::u16string_view text, std::size_t maxLength, bool allowLineFeed) {
    if (text.size() > maxLength) return false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto ch = text[i];
        if ((ch < 0x20 && !(allowLineFeed && ch == u'\n')) || ch == 0x7f) return false;
        if (ch >= 0xd800 && ch <= 0xdbff) {
            if (++i == text.size() || text[i] < 0xdc00 || text[i] > 0xdfff) return false;
        } else if (ch >= 0xdc00 && ch <= 0xdfff) return false;
    }
    return true;
}
// The value rule for one field: its kind decides whether a line feed is content.
bool validValue(const ComponentConfig& control, std::u16string_view text) { return validText(text, control.maxLength, control.multiline); }
// A multi-line box is at least one line tall; the bound only keeps layout arithmetic sane.
constexpr unsigned maxVisibleLines = 1000;
bool validVisibleLines(const ComponentConfig& control) { return !control.multiline || (control.visibleLines >= 1 && control.visibleLines <= maxVisibleLines); }
// What a type says about itself; a ComponentKind no type is registered for says nothing.
bool supportsTextFlow(ComponentKind kind) { const auto* type = detail::findComponentType(kind); return type && type->supportsTextFlow(); }
bool validTextAlign(TextAlign align) {
    return align == TextAlign::left || align == TextAlign::center || align == TextAlign::right || align == TextAlign::justify || align == TextAlign::distribute;
}
bool validJustifyMethod(JustifyMethod method) { return method == JustifyMethod::automatic || method == JustifyMethod::spaces || method == JustifyMethod::perCharacter; }
// Distributed alignment (the last line stretched too) is for labels: a field being typed in would respread its only line at every key.
bool admitsTextAlign(ComponentKind kind, TextAlign align) {
    const auto* type = detail::findComponentType(kind);
    return align != TextAlign::distribute || (type && type->admitsDistribute());
}
bool validTextFlow(const detail::Component& control) {
    if (!validTextAlign(control.textAlign) || !validJustifyMethod(control.justifyMethod) || !validLineSpacing(control.lineSpacing) || !validParagraphSpacing(control.paragraphSpacing)) return false;
    if (!admitsTextAlign(control.kind, control.textAlign)) return false;
    return supportsTextFlow(control.kind) || (control.textAlign == TextAlign::left && control.justifyMethod == JustifyMethod::automatic && control.lineSpacing == 1.0 && control.paragraphSpacing == 0);
}
// A rich field is a multi-line text field; the option exists for no other control.
bool validRichOption(const detail::Component& control) {
    const auto* type = detail::findComponentType(control.kind);
    return !control.rich || (type && type->supportsRichText() && control.multiline);
}
bool validOptionIds(const std::vector<OptionItem>& items) {
    std::set<std::string_view> ids;
    return std::all_of(items.begin(), items.end(), [&](const auto& item) {
        return !item.value.id.empty() && ids.insert(item.value.id).second;
    });
}
}
bool detail::validTextControl(const Component& control) {
    return validValue(control, control.value) && validVisibleLines(control) && validRichOption(control);
}
bool validSingleLine(std::u16string_view text, std::size_t maxLength) { return validText(text, maxLength, false); }
bool validMultiLine(std::u16string_view text, std::size_t maxLength) { return validText(text, maxLength, true); }
void EditSession::select(unsigned anchor, unsigned caret) {
    if (composing) cancelComposition();
    auto clamp = [&](unsigned pos) {
        pos = std::min(pos, static_cast<unsigned>(text.size()));
        if (pos && pos < text.size() && text[pos] >= 0xdc00 && text[pos] <= 0xdfff &&
            text[pos - 1] >= 0xd800 && text[pos - 1] <= 0xdbff) --pos;
        return pos;
    };
    selection = {clamp(anchor), clamp(caret)};
    caretUpstream = false;
    ++selectionChanges;
}
void EditSession::startComposition() {
    if (composing) return;
    composing = true; preedit.clear(); preeditCaret = 0;
}
void EditSession::cancelComposition() { composing = false; preedit.clear(); preeditCaret = 0; }
namespace {
void setComposition(EditSession& session, std::u16string value, unsigned caret) noexcept {
    session.startComposition();
    session.preedit = std::move(value);
    session.preeditCaret = std::min(caret, static_cast<unsigned>(session.preedit.size()));
}
}
std::u16string detail::compositionText(const EditSession& session) {
    auto value = session.text;
    if (session.composing) value.replace(session.begin(), session.end() - session.begin(), session.preedit);
    return value;
}
Result EditSession::updateComposition(std::u16string_view value, unsigned caret) noexcept {
    try { setComposition(*this, std::u16string(value), caret); return {}; }
    catch (...) { return {Status::failed, {}}; }
}
Query<std::u16string> EditSession::visible() const noexcept {
    return detail::UiState::publicOperation(nullptr, [&]() -> Query<std::u16string> {
        if (composing && end() > text.size()) {
            detail::outputStandaloneUsage("Isoduo usageError EditSession::visible: Selection is outside the text\n");
            return {Status::invalidValue, {}, {}};
        }
        return {Status::ok, {}, detail::compositionText(*this)};
    });
}
namespace {
// A handle query that reads one member of the handle's own description: the description's failure, or the member.
template <class Value, class Owner> Query<Value> semanticProperty(Query<ComponentSnapshot> semantics, Value Owner::*member) {
    if (!semantics) return {semantics.status, std::move(semantics.message), std::nullopt};
    return {Status::ok, {}, std::move(*semantics.value).*member};
}
}
detail::UiState::OperationScope::OperationScope(UiState* state, bool deferCapture)
    : state_(state && std::this_thread::get_id() == state->owner_ ? state : nullptr),
      uncaught_(std::uncaught_exceptions()) {
    if (state_ && !deferCapture) enter();
}
bool detail::UiState::OperationScope::willCapture() const {
    return state_->operationDepth_ == 0 && !state_->stopped() && !state_->semanticSubscribers_.empty() &&
        !state_->semanticInspecting_ && !state_->committingRemovals_;
}
bool detail::UiState::OperationScope::enter() {
    const bool capture = willCapture();
    if (capture) {
        struct Reset { bool& inspecting; ~Reset() { inspecting = false; } } reset{state_->semanticInspecting_};
        state_->semanticInspecting_ = true;
        state_->semanticBefore_ = state_->semanticSnapshot();
    }
    ++state_->operationDepth_;
    active_ = true;
    return capture;
}
detail::UiState::OperationScope::~OperationScope() noexcept(false) {
    // Do not publish changes or invoke more callbacks while a failed operation unwinds.
    if (active_ && --state_->operationDepth_ == 0 && std::uncaught_exceptions() == uncaught_ &&
        !state_->stopped() && !state_->committingRemovals_) {
        state_->commitRemovals();
        if (!state_->stopped() && !state_->semanticSubscribers_.empty() && !state_->semanticInspecting_) {
            struct Reset { bool& inspecting; ~Reset() { inspecting = false; } } reset{state_->semanticInspecting_};
            state_->semanticInspecting_ = true;
            state_->semanticDiff();
        }
    }
}
void detail::UiState::stop(std::string_view where, std::exception_ptr exception) noexcept {
    stop(StopReasonKind::applicationException, where, exception);
}


void detail::UiState::stop(StopReasonKind kind, std::string_view where, std::exception_ptr exception) noexcept try {
    if (stopped()) return;
    stopAdmission_->store(true, std::memory_order_release);
    auto reason = std::make_shared<StopReason>(StopReason{kind, std::string(where), {}});
    stopReason_ = reason;
    semanticPending_.clear();
    if (exception) {
        try {
            std::rethrow_exception(exception);
        } catch (const std::exception& error) {
            reason->message = error.what();
        } catch (...) {
            // The stop reason records the kind and call site for a non-standard exception.
            reason->message.clear();
        }
    }
    std::string diagnostic = std::string("Isoduo uiStopped [") + stopReasonCode(reason->kind) + "] " + reason->where;
    if (!reason->message.empty()) diagnostic += ": " + reason->message;
    diagnosticMessages.push_back(diagnostic);
    outputDiagnostic(diagnostic + "\n");
} catch (...) {
    // Recording the reason and emitting the diagnostic are part of stopping.
    std::terminate();
}

Result detail::UsageError::operator()(std::u16string message) const {
    if (channel == CallChannel::typed) return ui.rejectUsage(operation, std::move(message), component);
    return {Status::invalidValue, std::move(message)};
}

// The write paths every field that keeps a draft shares (#94); the text field uses connectFieldWrite too.
template <class Field, class Write>
auto detail::UiState::fieldWriteOperation(const Id& id, Field field, Write write, bool immediate) {
    const bool provided = static_cast<bool>(write);
    return Operation{immediate ? "connectImmediate" : "connectConfirmed",
        [&id, field, provided, immediate](UiState& ui, const UsageError& usage) -> Result {
            if (auto access = ui.configurationAccess(id); !access) return access;
            if (!field(ui).acceptsWrite(immediate) || !provided)
                return usage(u"Provide a write callback for an ungrouped connected source");
            return {};
        },
        [field, immediate, write = std::move(write)](UiState& ui) mutable -> Result {
            (immediate ? field(ui).immediate : field(ui).confirmed) = std::move(write);
            return {};
        }};
}
template <class Connection, class Write>
Result detail::UiState::connectFieldWrite(const Id& id, Connection& field,
        Write write, bool immediate) {
    return runOperation(id, CallChannel::typed,
        fieldWriteOperation(id, [&field](UiState&) -> Connection& { return field; }, std::move(write), immediate));
}
template <class Installed, class Subscribe>
Result detail::UiState::replaceSource(Installed& installed, std::function<void()>& disconnect, Installed source, Subscribe&& subscribe) {
    // Reserve cleanup ownership before subscribe can synchronously stop the UI.
    std::list<std::function<void()>> subscription(1);
    auto subscribed = callApplication(Contain{}, std::array<bool*, 0>{}, [&] { return subscribe(std::as_const(source)); });
    if (!subscribed) return {Status::failed, u"Subscription failed"};
    subscription.front() = std::move(*subscribed);
    if (stopped()) {
        if (subscription.front()) deferredDisconnects_.splice(deferredDisconnects_.end(), subscription);
        return {Status::failed, {}};
    }
    auto previous = std::exchange(disconnect, std::move(subscription.front()));
    installed = std::move(source);
    // The old subscription may still be live after its cancel threw: nothing guarantees valid state any more.
    if (previous && !callApplication(Stop{"replaceSource: unsubscribe"}, std::array<bool*, 0>{}, previous))
        return {Status::failed, u"Unsubscription failed"};
    return stopped() ? Result{Status::failed, {}} : Result{};
}
// A notification fired inside the first subscribe arrives before any source is installed: nothing to read yet, and
// connect reads the new source once it is installed (replaceSource). The other *_source_changed do the same.
template <class Value, class Handle, class Write>
void detail::UiState::FieldConnection<Value, Handle, Write>::sourceChanged(UiState& ui, const Id& id) {
    OperationScope operation(&ui);
    if (!source.read) return;
    const std::weak_ptr<void> lifetime = ui.componentLifetime(id);
    auto latest = ui.readSource(source.read, FieldPolicy<Handle>::readSite);
    // Checked before this record is touched again: read is application code.
    if (!latest || lifetime.expired() || ui.removalPending(id)) return;
    if constexpr (requires { policy.refusal(*latest); }) {
        if (const auto refusal = policy.refusal(*latest); !refusal.empty()) {
            if (!errorBeforeRefusal) {
                const auto shown = ui.errors_.find(id);
                errorBeforeRefusal = shown == ui.errors_.end() ? std::u16string() : shown->second;
            }
            ui.setError(id, std::u16string(refusal));
            if (ui.invalidate_) ui.invalidate_();
            return;
        }
        if (errorBeforeRefusal) {
            ui.setError(id, std::move(*errorBeforeRefusal));
            errorBeforeRefusal.reset();
        }
    }
    if (!admits(ui, id, *latest)) return;
    [[maybe_unused]] const bool changed = reconcile(ui, id, std::move(*latest));
    // A value the user did not move to shows at once.
    if constexpr (std::is_same_v<Handle, SliderHandle>)
        if (changed) ui.sliderLand(id);
    if (ui.invalidate_) ui.invalidate_();
}
template <class Value, class Handle, class Write>
bool detail::UiState::FieldConnection<Value, Handle, Write>::admits(const UiState& ui, const Id& id, const Value& latest) const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) return validValue(*ui.find(id), latest);
    else return true;
}
template <class Value, class Handle, class Write>
bool detail::UiState::FieldConnection<Value, Handle, Write>::clean(const UiState& ui) const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) return ui.sourceMatches(static_cast<const Field&>(*this));
    else return this->value == sourceValue;
}
template <class Value, class Handle, class Write>
void detail::UiState::FieldConnection<Value, Handle, Write>::follow(UiState& ui, const Id& id) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        if (static_cast<const Field&>(*this).session.composing) return;  // text being composed is a draft too
        origin = sourceValue;
        ui.replaceText(id, sourceValue);
    } else this->value = origin = sourceValue;
}
// A rich field shares these two: its styles are part of the source value and of the origin.
template <class Value, class Handle, class Write>
void detail::UiState::FieldConnection<Value, Handle, Write>::startDraft(const UiState& ui) {
    if (!this->connected || this->submitting || !clean(ui)) return;
    origin = sourceValue;
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        auto& field = static_cast<Field&>(*this);
        field.originSpans = field.sourceSpans;
    }
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::writeDraft(UiState& ui, std::string_view id) {
    OperationScope operation(&ui);
    if (this->immediate && !this->submitting)
        return ui.submitField(id, static_cast<Field&>(*this), this->immediate, false);
    return ui.notify();
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::validateInitial(UiState& ui, const Handle& handle,
        const Source<Value>& next, std::string_view operationName) {
    const auto& id = handle.id_;
    const auto initial = ui.readSource(next.read, FieldPolicy<Handle>::initialReadSite);
    if (!initial) return {Status::failed, u"Source read failed"};
    // Read is application code: it may have removed the component.
    if (handle.lifetime_.expired()) return {Status::notFound, std::u16string(componentGone)};
    if (auto access = ui.configurationAccess(id); !access) return access;
    const auto refusal = ui.fieldsOf<Handle>().at(id).policy.refusal(*initial);
    if (!refusal.empty()) return ui.rejectUsage(operationName, std::u16string(refusal), id);
    return {};
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::connect(UiState& ui, const Id& id, Source<Value> next) {
    auto changed = ui.sourceNotification(ui.componentLifetime(id), id, &UiState::fieldSourceChanged<Handle>);
    if (auto result = ui.replaceSource(source, this->disconnect, std::move(next),
                                       [&](const auto& s) { return s.subscribe(changed); }); !result)
        return result;
    this->connected = false;
    sourceChanged(ui, id);
    return ui.stopped() ? Result{Status::failed, u"Source read failed"} : Result{};
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::edit(UiState& ui, const Handle& handle, Value next) {
    // A new draft starts from the source value; an unaccepted one keeps the origin it already has.
    if (this->value == sourceValue && !this->submitting) origin = sourceValue;
    this->value = std::move(next);
    return ui.writeImmediately(handle.id_, *this, Change<Handle>{handle, this->value, origin});
}
// The handle's confirm(): hand the draft to the confirmed write; a refusal shows its message on the field and focuses it.
template <class Handle> auto detail::UiState::confirmOperation(const Handle& handle, std::string_view name) {
    return Operation{name,
        [&handle](UiState& ui, const UsageError& usage) -> Result {
            if (auto access = ui.available(handle.id_); !access) return access;
            const auto& field = ui.fieldsOf<Handle>().at(handle.id_);
            if (!field.confirmed) return usage(u"No confirmed write is connected");
            if (field.submitting || ui.dispatching_ || ui.invoking_) return {Status::busy, u"Operation is already executing"};
            return {};
        },
        [&handle](UiState& ui) -> Result {
            auto& f = ui.fieldsOf<Handle>().at(handle.id_);
            typename std::decay_t<decltype(f)>::Change change{handle, f.value, f.origin};
            const auto result = ui.callApplication(Stop{"confirmField: write"}, std::array{&f.submitting, &ui.invoking_},
                                                   [&] { return f.confirmed(change); });
            if (!result) return {Status::failed, u"Modification failed"};
            if (ui.stopped()) return {Status::failed, {}};
            if (*result) { f.origin = change.value; ui.setError(handle.id_, u""); }
            else { ui.setError(handle.id_, result->message); ui.focus(handle.id_); }
            auto notification = ui.notify(); return notification ? *result : notification;
        }};
}
template <class Handle> Result detail::UiState::confirmField(const Handle& handle, std::string_view operationName) {
    return runOperation(handle.id_, CallChannel::typed, confirmOperation(handle, operationName));
}

template <class Handle> auto detail::UiState::useLatestOperation(const Handle& handle, std::string_view name) {
    return Operation{name,
        [&handle](UiState& ui, const UsageError& usage) -> Result {
            if (auto access = ui.available(handle.id_); !access) return access;
            if (!ui.fieldsOf<Handle>().at(handle.id_).connected) return usage(u"Source is not connected");
            return {};
        },
        [&handle](UiState& ui) -> Result {
            const auto& id = handle.id_;
            auto& field = ui.fieldsOf<Handle>().at(id);
            if constexpr (std::is_same_v<Handle, DropdownHandle>) {
                const auto enabled = std::find_if(field.options.begin(), field.options.end(), [&](const auto& option) {
                    return field.sourceValue && option.enabled && option.value == *field.sourceValue;
                });
                field.value = enabled == field.options.end() ? std::nullopt : field.sourceValue;
                field.origin = field.sourceValue;
                if (ui.invalidate_) ui.invalidate_();
            } else {
                if constexpr (std::is_same_v<Handle, SliderHandle>)
                    if (field.value != field.sourceValue) ui.sliderLand(id);
                field.value = field.origin = field.sourceValue;
            }
            ui.setError(id, u"");
            return ui.notify();
        }};
}
template <class Handle>
Result detail::UiState::useLatestField(const Handle& handle, std::string_view operationName) {
    return runOperation(handle.id_, CallChannel::typed, useLatestOperation(handle, operationName));
}

auto detail::UiState::removeOperation(const Id& id) {
    return Operation{"removeComponent",
        [&id](UiState& ui, const UsageError& usage) -> Result {
            if (auto r = ui.configurationAccess(id); !r) return r;
            if (ui.dialogMember(id) || std::any_of(ui.dialogs_.begin(), ui.dialogs_.end(), [&](const auto& entry) {
                return entry.second.initial == id || entry.second.fallback == id || entry.second.nameLabel == id;
            })) return usage(u"Dialog references must remain alive");
            return {};
        },
        [&id](UiState& ui) -> Result {
            ui.pendingRemovals_.push_back(id);
            return {};
        }};
}

auto detail::UiState::checkboxToggle(const Id& id) {
    return Operation{"CheckboxHandle::toggle",
        [&id](UiState& ui, const UsageError& usage) -> Result {
            if (auto access = ui.available(id); !access) return access;
            if (!ui.bools_.at(id).writable()) return usage(u"Connect an explicit write timing before editing");
            if (ui.dispatching_) return {Status::busy, u"Operation is already executing"};
            return {};
        },
        [&id](UiState& ui) -> Result {
            auto& field = ui.bools_.at(id);
            return field.edit(ui, CheckboxHandle(&ui, ui.componentLifetime(id), id), !field.value);
        }};
}

auto detail::UiState::checkboxFocus(const Id& id) {
    return Operation{"CheckboxHandle::focus",
        [&id](UiState& ui, const UsageError&) -> Result {
            if (auto access = ui.available(id); !access) return access;
            return ui.focusable(*ui.find(id));
        },
        [&id](UiState& ui) { return ui.focus(id); }};
}
auto detail::UiState::checkboxConfirm(const CheckboxHandle& handle) {
    return confirmOperation(handle, "CheckboxHandle::confirm");
}
std::optional<Result> detail::UiState::performCheckbox(const Id& id, Verb verb) {
    const CheckboxHandle box(this, componentLifetime(id), id);
    if (verb == Verb::toggle) return performDeclared(box.id_, checkboxToggle(box.id_));
    if (verb == Verb::focus) return performDeclared(box.id_, checkboxFocus(box.id_));
    // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
    if (verb == Verb::confirm && bools_.at(box.id_).confirmed) return performDeclared(box.id_, checkboxConfirm(box));
    return std::nullopt;
}

std::function<void()> detail::UiState::sourceNotification(
    std::weak_ptr<void> lifetime, Id id, void (UiState::*changed)(const Id&)) {
    return [this, owner = owner_, lifetime = std::move(lifetime), id = std::move(id), changed] {
        if (std::this_thread::get_id() != owner || lifetime.expired() || stopped()) return;
        publicOperation(this, [&] {
            if (removalPending(id)) return;
            if (changed) (this->*changed)(id);
            else if (invalidate_) invalidate_();
        });
    };
}
// An edit of the value: an immediate write runs now (unless one is already running); otherwise the change is only announced.
template <class FieldType> Result detail::UiState::writeImmediately(const Id& id, FieldType& field, const typename FieldType::Change& change) {
    if (invalidate_) invalidate_();
    if (!field.immediate || field.submitting) return notify();
    const auto result = callApplication(Stop{"writeImmediately"}, std::array{&field.submitting},
                                        [&] { return field.immediate(change); });
    if (!result) return {Status::failed, u"Modification failed"};
    if (stopped()) return {Status::failed, {}};
    if (*result) { field.origin = change.value; setError(id, u""); }
    else setError(id, result->message);
    auto notification = notify(); return notification ? *result : notification;
}
bool detail::UiState::removalPending(std::string_view id) const {
    return retiring_ == id || std::find(pendingRemovals_.begin(), pendingRemovals_.end(), id) != pendingRemovals_.end();
}
void detail::UiState::commitRemovals() {
    if (pendingRemovals_.empty() || stopped()) return;
    committingRemovals_ = true;
    struct Reset {
        bool& committing;
        Id& retiring;
        ~Reset() { committing = false; retiring.clear(); }
    } reset{committingRemovals_, retiring_};
    while (!stopped() && !pendingRemovals_.empty()) {
        auto id = std::move(pendingRemovals_.back());
        pendingRemovals_.pop_back();
        if (!find(id)) continue;
        retiring_ = id;
        // Removal never asks the native IME to complete preedit or validates the discarded draft.
        if (composing_ == id) compositionCancel();
        blurCallbacks_.erase(id);
        if (focus_ == id) {
            moveFocus({});
            if (stopped()) return;
        }
        if (menu_ && menu_->target == id) closeMenu();
        menuAttachments_.erase(id);
        if (keyArmed_ == id) keyArmed_.clear();
        if (pointerArmed_ == id) { pointerArmed_.clear(); pointerOption_.reset(); pointerOptionValue_.reset(); sliderDrag_.reset(); }
        sliderTargets_.erase(id); animations_.cancel(sliderAnimationKey(id));
        if (tooltipHover_ == id) tooltipHover_.clear();
        for (auto& [key, dialog] : dialogs_) if (dialog.opener == id) dialog.opener.clear();
        if (auto member = pageMembers_.find(id); member != pageMembers_.end()) {
            auto& members = tabs_.at(member->second.first).pages[member->second.second].members;
            std::erase_if(members, [&](const ComponentHandle& handle) { return layoutId(handle) == id; });
            pageMembers_.erase(member);
        }
        if (auto group = confirmationMembers_.find(id); group != confirmationMembers_.end()) {
            for (const auto& field : group->second) withConnection(field, [](auto& connection) { connection.confirmationMember = false; });
            confirmationMembers_.erase(group);
        }
        for (auto group = confirmationMembers_.begin(); group != confirmationMembers_.end();) {
            std::erase(group->second, id);
            if (group->second.empty()) {
                actions_.erase(group->first);
                confirmationButtons_.erase(group->first);
                group = confirmationMembers_.erase(group);
            } else ++group;
        }
        if (auto tip = tooltipIds.find(id); tip != tooltipIds.end()) { overlayIds.erase(tip->second); tooltipIds.erase(tip); }
        actions_.erase(id); confirmationButtons_.erase(id); errors_.erase(id); tooltips_.erase(id); diagnosedNames_.erase(id);
        componentType(find(id)->kind).retire(*this, id);
        releaseInstanceState(id);
        textScrolls_.erase(id); verticalScrolls_.erase(id); visibility_.erase(id);
        semanticBounds_.erase(id); semanticOptions_.erase(id); semanticPositions_.erase(id);
        std::erase(semanticOrder_, id);
        std::erase_if(controls_, [&](const Component& control) { return control.id == id; });
        semanticInstances_.erase(id);
        instances_.erase(id);
        retiring_.clear();
    }
    committingRemovals_ = false;
    if (!stopped() && invalidate_) invalidate_();
    if (!stopped() && !pendingRemovals_.empty() && operationDepth_ == 0) commitRemovals();
}
Id detail::UiState::addInstance(Component control) {
    Id id = control.id;
    ComponentInstance instance;
    instance.state = componentType(control.kind).createState(control);
    instances_.insert_or_assign(id, std::move(instance));
    controls_.push_back(std::move(control));
    return id;
}
// The generic end of a type's state at the removal safe point: subscriptions first, then the state itself.
void detail::UiState::releaseInstanceState(const Id& id) {
    const auto entry = instances_.find(id);
    if (entry == instances_.end()) return;
    // Detached first: nothing the unsubscribe reaches can find a state that is going away.
    if (auto state = std::move(entry->second.state))
        callApplication(Stop{"releaseInstanceState: unsubscribe"}, std::array<bool*, 0>{}, [&] { state->unsubscribe(); });
}
void detail::UiState::focusCuesChanged() {
    refreshTooltips();
    if (invalidate_) invalidate_();
}
void detail::UiState::pointerPressed() {
    if (!keyboardCues_) return;
    keyboardCues_ = false;
    focusCuesChanged();
}
void detail::UiState::setSystemKeyboardCues(bool enabled) {
    if (systemCues_ == enabled) return;
    systemCues_ = enabled;
    focusCuesChanged();
}
Result detail::UiState::setPresentation(const PresentationSettings& settings) {
    if (auto access = mutationAccess(); !access) return access;
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (settings.textSize < minTextSize || settings.textSize > maxTextSize ||
        (settings.density != Density::standard && settings.density != Density::compact) ||
        (settings.hover != Hover::on && settings.hover != Hover::off) ||
        (settings.focusIndicator != FocusIndicatorMode::automatic && settings.focusIndicator != FocusIndicatorMode::always &&
         settings.focusIndicator != FocusIndicatorMode::never) ||
        (settings.focusRingWidth && (*settings.focusRingWidth < minFocusRingWidth || *settings.focusRingWidth > maxFocusRingWidth)) ||
        (settings.focusRingRadius && (*settings.focusRingRadius < minFocusRingRadius || *settings.focusRingRadius > maxFocusRingRadius)) ||
        (settings.motion != Motion::automatic && settings.motion != Motion::off))
        return rejectUsage("Ui::setPresentation", u"settings contains an invalid text size, density, hover, focus or motion value");
    if (settings.variant.name == "high-contrast") return {Status::notSupported, u"High contrast is a later phase"};
    if (settings.variant.name != "light" && settings.variant.name != "dark") return {Status::notFound, u"Unknown theme variant"};
    if (settings == presentation_) return {};
    auto reflows = presentation_;  // the focus and motion modes alone change no layout or font
    reflows.focusIndicator = settings.focusIndicator;
    reflows.motion = settings.motion;
    const bool reflow = !(reflows == settings);
    if (settings.variant != presentation_.variant || settings.density != presentation_.density ||
        settings.textSize != presentation_.textSize || settings.fontFamily != presentation_.fontFamily)
        invalidateDrawings();
    const auto previousMotion = motionPreference();
    presentation_ = settings;
    if (reflow) ++layoutRevision_;
    refreshTooltips();
    if (auto r = effectiveMotionChanged(previousMotion); !r) return r;
    if (reflow && presentationChanged_) presentationChanged_();
    if (invalidate_) invalidate_();
    return {};
}
namespace {
Palette applyOverrides(Palette palette, const std::vector<PaletteOverride>& overrides, std::string_view appearance, const ThemeVariant& variant) {
    for (const auto& entry : overrides)
        if (entry.appearance == appearance && entry.variant == variant) setPaletteValue(palette, entry.role, entry.value);
    return palette;
}
std::u16string ascii16(const std::string& text) { return std::u16string(text.begin(), text.end()); }
}
Palette detail::UiState::effectivePalette(const Appearance& appearance, const ThemeVariant& variant) const {
    const AppearanceCalls calls(appearance, *this);
    auto palette = calls.palette(variant);
    if (isBuiltinAppearance(appearance) && !paletteOverrides_.empty())
        palette = applyOverrides(palette, paletteOverrides_, calls.name(), variant);
    palette.focus = palette.focusColor();  // settled here for every appearance: the ring is the accent unless the palette or an override pinned it
    return palette;
}
Query<Palette> detail::UiState::queryPalette(const Appearance& appearance, const ThemeVariant& variant) {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, {}, {}};
    if (!AppearanceCalls(appearance, *this).supports(variant)) return {Status::invalidValue, u"Appearance does not support this theme variant", {}};
    return {Status::ok, {}, effectivePalette(appearance, variant)};
}
Result detail::UiState::setPaletteOverrides(std::vector<PaletteOverride> overrides) {
    if (auto access = mutationAccess(); !access) return access;
    if (stopped()) return {Status::failed, u"UI is stopped"};
    std::u16string problems;
    auto reject = [&](const std::string& text) { problems += (problems.empty() ? u"" : u"; ") + ascii16(text); };
    std::vector<std::pair<const Appearance*, ThemeVariant>> affected;
    for (std::size_t i = 0; i < overrides.size(); ++i) {
        const auto& entry = overrides[i];
        const auto* appearance = builtinAppearance(entry.appearance);
        if (!appearance) { reject("unknown appearance \"" + entry.appearance + "\""); continue; }
        const AppearanceCalls calls(*appearance, *this);
        if (!calls.supports(entry.variant)) { reject(entry.appearance + " does not support theme variant \"" + entry.variant.name + "\""); continue; }
        Palette scratch = calls.palette(entry.variant);
        if (!setPaletteValue(scratch, entry.role, entry.value)) { reject("invalid palette value for role \"" + entry.role + "\" of " + entry.appearance + " / " + entry.variant.name); continue; }
        bool repeated = false;
        for (std::size_t j = 0; j < i; ++j)
            repeated = repeated || (overrides[j].appearance == entry.appearance && overrides[j].variant == entry.variant && overrides[j].role == entry.role);
        if (repeated) { reject("role \"" + entry.role + "\" of " + entry.appearance + " / " + entry.variant.name + " is overridden twice"); continue; }
        if (std::none_of(affected.begin(), affected.end(), [&](const auto& pair) { return pair.first == appearance && pair.second == entry.variant; }))
            affected.emplace_back(appearance, entry.variant);
    }
    if (problems.empty()) {
        for (const auto& [appearance, variant] : affected) {
            const AppearanceCalls calls(*appearance, *this);
            const auto name = calls.name();
            auto failures = detail::paletteContrastFailures(applyOverrides(calls.palette(variant), overrides, name, variant));
            for (const auto& failure : failures) {
                char numbers[64];
                std::snprintf(numbers, sizeof numbers, "%.2f:1 (needs %.1f:1)", std::floor(failure.ratio * 100) / 100, failure.required);
                reject(std::string(name) + " / " + variant.name + ": " + failure.pair + " contrast " + numbers);
            }
        }
    }
    if (!problems.empty()) return rejectUsage("Ui::setPaletteOverrides", u"Palette overrides rejected: " + problems);
    if (paletteOverrides_ != overrides) invalidateDrawings();
    paletteOverrides_ = std::move(overrides);
    if (invalidate_) invalidate_();
    return {};
}
detail::UiState::UiState(std::vector<Component> controls) : controls_(std::move(controls)) {
    OperationScope operation(this);
    std::map<Id, bool> ids;
    for (const auto& control : controls_) {
        (void)detail::componentType(control.kind);
        if (detail::componentType(control.kind).requiresTypedCreation()) throw std::invalid_argument("Component requires typed creation");
        if (control.id.empty() || !ids.emplace(control.id, true).second)
            throw std::invalid_argument("Control IDs must be nonempty and unique");
        if (!validTextFlow(control)) throw std::invalid_argument("Invalid text alignment or spacing");
        instances_.try_emplace(control.id);
        detail::componentType(control.kind).adopt(*this, control);
    }
    for (const auto& control : controls_)
        if (!control.target.empty() && (!detail::componentType(control.kind).canTarget() || !ids.contains(control.target)))
            throw std::invalid_argument("Only labels may target, and only known controls");
    // Only after every control is accepted: a refused construction leaves no subscription behind.
    for (const auto& control : controls_)
        instances_.at(control.id).state = detail::componentType(control.kind).createState(control);
}
bool detail::UiState::drawsFocusIndicator(const ComponentSnapshot& semantics) const {
    if (presentation_.focusIndicator == FocusIndicatorMode::never) return false;
    return semantics.focused && (focusIndicatorVisible() || componentType(semantics.kind).focusAlwaysVisible(semantics));
}
detail::UiState::~UiState() {
    lifetime_.reset();
    for (auto& [id, instance] : instances_) instance.lifetime.reset();  // every handle expires before any unsubscribe
    for (auto& disconnect : deferredDisconnects_) disconnect();
    for (auto& [id, instance] : instances_) if (instance.state) instance.state->unsubscribe();
    for (auto& [id, field] : edits_) if (field.disconnect) field.disconnect();
    for (auto& [id, field] : bools_) if (field.disconnect) field.disconnect();
    for (auto& [id, field] : radios_) if (field.disconnect) field.disconnect();
    for (auto& [id, field] : dropdowns_) if (field.disconnect) field.disconnect();
    for (auto& [id, field] : lists_) if (field.disconnect) field.disconnect();
    for (auto& [id, field] : numerics_) if (field.disconnect) field.disconnect();
    for (auto& [id, field] : progresses_) if (field.disconnect) field.disconnect();
    for (auto& [id, bound] : providers_) if (bound.disconnect) bound.disconnect();
}
namespace {
bool validDrawingRect(DipRect rect) {
    return std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.w) && std::isfinite(rect.h)
        && rect.w >= 0 && rect.h >= 0;
}
detail::DrawingTextLayout layoutDrawingText(detail::LayoutMeasure& measure, int bodySize, float scale,
        std::u16string_view text, DrawingTextStyle style, std::optional<float> width) {
    detail::DrawingTextLayout layout;
    layout.pixels = style.size == DrawingTextSize::caption ? std::max(1, bodySize * 7 / 8) : bodySize;
    layout.lineHeight = measure.lineHeight(layout.pixels);
    const int limit = std::numeric_limits<int>::max();
    const int wrapWidth = width ? static_cast<int>(std::min<double>(limit, std::round(double(*width) * scale))) : limit;
    layout.face = {style.bold, style.italic};
    layout.lines = detail::wrapStyled(measure, text, layout.pixels, wrapWidth, layout.face);
    for (const auto& line : layout.lines)
        layout.width = std::max(layout.width, measure.measure(line, layout.pixels, layout.face).width);
    return layout;
}
}
Result DrawingEnvironment::access() const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Drawing requires the UI thread"};
    if (commands_.expired()) return {Status::notFound, u"Drawing has finished"};
    return {};
}
detail::UiState* DrawingEnvironment::activeState() const noexcept {
    return std::this_thread::get_id() == owner_ && !commands_.expired() ? state_ : nullptr;
}
Query<DipSize> DrawingEnvironment::measureText(std::u16string_view text, DrawingTextStyle style, std::optional<float> width) const {
    return detail::UiState::publicOperation(activeState(), [&]() -> Query<DipSize> {
        if (auto result = access(); !result) return {result.status, result.message, {}};
        if (!validMultiLine(text) || (width && (!std::isfinite(*width) || *width < 0))) {
            auto result = state_->rejectUsage("DrawingEnvironment::measureText",
                u"Measurement requires valid UTF-16 text and finite nonnegative wrap width", componentId_);
            return {result.status, std::move(result.message), {}};
        }
        auto layout = layoutDrawingText(*measure_, textSize_, scale_, text, style, width);
        return {Status::ok, {}, DipSize{layout.width / scale_, float(layout.lines.size()) * layout.lineHeight / scale_}};
    });
}
Result DrawingEnvironment::drawText(std::u16string_view text, DipRect rect, DrawingTextStyle style, Color color, unsigned char opacity) const {
    return detail::UiState::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!validMultiLine(text) || !validDrawingRect(rect))
            return state_->rejectUsage("DrawingEnvironment::drawText",
                u"Drawing text requires valid UTF-16 text and a finite rectangle with nonnegative dimensions", componentId_);
        commands->push_back({DrawingCommandKind::drawText, rect, color, opacity, 0, {}, std::u16string(text), style});
        return {};
    });
}
Result DrawingEnvironment::clip(DipRect rect, const std::function<Result(const DrawingEnvironment&)>& draw) const {
    return detail::UiState::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!validDrawingRect(rect) || !draw)
            return state_->rejectUsage("DrawingEnvironment::clip",
                u"Clipping requires a finite rectangle with nonnegative dimensions and a draw callback", componentId_);

        // All copies of the environment write to the active block, including a captured outer environment.
        DrawingCommand block{DrawingCommandKind::clip, rect, {}};
        commands->swap(block.children);
        auto result = detail::UiState::callApplication(detail::Contain{}, std::array<bool*, 0>{},
                                                       [&] { return draw(*this); });
        commands->swap(block.children);
        if (!result) {
            *callbackFailed_ = true;
            return {Status::failed, {}};
        }
        commands->push_back(std::move(block));
        return std::move(*result);
    });
}

Result DrawingEnvironment::roundedRect(DipRect rect, float radius, Color color, unsigned char opacity) const {
    return detail::UiState::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!validDrawingRect(rect) || !std::isfinite(radius) || radius < 0)
            return state_->rejectUsage("DrawingEnvironment::roundedRect",
                u"Rounded rectangles require finite coordinates and nonnegative finite dimensions and radius", componentId_);
        commands->push_back({DrawingCommandKind::roundedRect, rect, color, opacity, radius});
        return {};
    });
}

Result DrawingEnvironment::fillRect(DipRect rect, Color color, unsigned char opacity) const {
    return detail::UiState::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!validDrawingRect(rect))
            return state_->rejectUsage("DrawingEnvironment::fillRect",
                u"Drawing rectangles require finite coordinates and nonnegative finite dimensions", componentId_);
        commands->push_back({DrawingCommandKind::fillRect, rect, color, opacity});
        return {};
    });
}

void detail::UiState::invalidateDrawings() {
    for (auto& [id, area] : drawings_)
        if (area.draw) area.content.pending = true;
}

void detail::UiState::arrangeDrawing(const Placement& placement, const Appearance& appearance, float scale, LayoutMeasure& measure) {
    auto entry = drawings_.find(placement.id);
    if (entry == drawings_.end() || removalPending(placement.id)) return;
    auto& area = entry->second;
    const auto bounds = placement.bounds;
#ifndef NDEBUG
    if (bounds.h == 0 && !area.diagnosedHeight) {
        area.diagnosedHeight = true;
        auto message = placement.id + " needs layout::drawingArea with a positive height";
        diagnosticMessages.push_back(message);
        outputDiagnostic(message);
    }
#endif
    if (!area.draw || stopped() || rendererFailed_) return;
    DipSize size{bounds.w / scale, bounds.h / scale};
    if (area.scale != scale || area.content.size != size) area.content.pending = true;
    auto visible = intersect(bounds, placement.clip);
    if (windowHidden_ || !area.content.pending || visible.w <= 0 || visible.h <= 0) return;

    DrawingEnvironment env;
    env.motionPreference_ = motionPreference();
    env.measure_ = &measure;
    env.textSize_ = placement.textSize;
    env.size_ = size;
    env.scale_ = scale;
    env.palette_ = effectivePalette(appearance);
    if (stopped()) return;
    env.variant_ = presentation_.variant;
    env.enabled_ = find(placement.id)->enabled;
    auto commands = std::make_shared<std::vector<DrawingCommand>>();
    env.commands_ = commands;
    env.state_ = this;
    env.componentId_ = placement.id;
    bool callbackFailed = false;
    env.callbackFailed_ = &callbackFailed;
    Result result;
    drawing_ = true;
    struct EndDrawing {
        bool& drawing;
        ~EndDrawing() { drawing = false; }
    } endDrawing{drawing_};
    if (auto answer = callApplication(Contain{}, std::array<bool*, 0>{}, [&] { return area.draw(env); }))
        result = std::move(*answer);
    else
        result.status = Status::failed;
    if (callbackFailed || stopped()) result.status = Status::failed;
    area.scale = scale;
    area.content = {result ? DrawingStatus::drawn : DrawingStatus::failed, false, size, {}};
    area.primitives.clear();
    if (!result) {
        auto message = placement.id + " drawing failed";
        diagnosticMessages.push_back(message);
        outputDiagnostic(message);
        return;
    }
    area.content.commands = std::move(*commands);
    commands.reset();
    // Preserve the original corners when a rounded shape extends beyond the clip.
    // Leave integer headroom for edge differences and translation into client coordinates.
    auto edge = [scale](double dip) {
        constexpr double limit = std::numeric_limits<int>::max() / 4;
        return static_cast<int>(std::clamp(std::round(dip * scale), -limit, limit));
    };
    auto flatten = [&](auto& visit, const std::vector<DrawingCommand>& list, Rect clip) -> void {
        for (const auto& command : list) {
            auto r = command.rect;
            int left = edge(r.x), top = edge(r.y);
            Rect rect{left, top, edge(double(r.x) + r.w) - left, edge(double(r.y) + r.h) - top};
            auto visibleRect = intersect(rect, clip);
            if (visibleRect.w <= 0 || visibleRect.h <= 0) continue;
            if (command.kind == DrawingCommandKind::clip) {
                visit(visit, command.children, visibleRect);
            } else if (command.kind == DrawingCommandKind::drawText) {
                auto layout = layoutDrawingText(measure, placement.textSize, scale, command.text, command.style, r.w);
                layout.x = std::round(double(r.x) * scale);
                layout.y = std::round(double(r.y) * scale);
                area.primitives.push_back({rect, visibleRect, 0, command.color, command.opacity, std::move(layout)});
            } else {
                int radius = std::min({edge(command.radius), rect.w / 2, rect.h / 2});
                area.primitives.push_back({radius ? rect : visibleRect, clip, radius, command.color, command.opacity});
            }
        }
    };
    flatten(flatten, area.content.commands, {0, 0, bounds.w, bounds.h});
}

Result DrawingAreaHandle::onDraw(std::function<Result(const DrawingEnvironment&)> draw) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        auto& area = ui_->drawings_.at(id_);
        area.draw = std::move(draw);
        if (area.draw) area.content.pending = true;
        else {
            area.content = {};
            area.primitives.clear();
        }
        ui_->invalidate();
        return {};
    });
}
Result DrawingAreaHandle::onFrame(std::function<Result(const FrameInfo&)> callback) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        auto& area = ui_->drawings_.at(id_);
        area.frame = callback ? std::make_shared<decltype(callback)>(std::move(callback)) : nullptr;
        if (!area.frame) area.admitted = area.request = 0;
        if (ui_->scheduleFrames) ui_->scheduleFrames();
        return {};
    });
}
Result DrawingAreaHandle::requestFrame() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!ui_->drawings_.at(id_).frame) return ui_->rejectUsage("DrawingAreaHandle::requestFrame", u"No frame callback registered", id_);
            return {};
        }, true); !result) return result;
        auto& area = ui_->drawings_.at(id_);
        if (!area.request) {
            area.request = ++ui_->nextRequest_;
            if (ui_->scheduleFrames) ui_->scheduleFrames();
        }
        return {};
    });
}
Result DrawingAreaHandle::cancelFrame() const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_, true); !r) return r;
        auto& area = ui_->drawings_.at(id_);
        area.admitted = area.request = 0;
        if (ui_->scheduleFrames) ui_->scheduleFrames();
        return {};
    });
}
Result DrawingAreaHandle::requestRedraw() const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_, true); !r) return r;
        auto& area = ui_->drawings_.at(id_);
        if (area.draw && !area.content.pending) {
            area.content.pending = true;
            ui_->invalidate();
        }
        return {};
    });
}
Result DrawingAreaHandle::enable(bool enabled) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        if (ui_->find(id_)->enabled != enabled) {
            ui_->enable(id_, enabled);
            auto& area = ui_->drawings_.at(id_);
            area.content.pending = bool(area.draw);
            ui_->invalidate();
        }
        return {};
    });
}
Query<DrawingContent> DrawingAreaHandle::content() const {
    return detail::UiState::operate(*this, [&]() -> Query<DrawingContent> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, {}};
        return {Status::ok, {}, ui_->drawings_.at(id_).content};
    });
}

DrawingAreaHandle detail::UiState::addDrawingArea(Component control) {
    const ComponentConfig defaults{};
    if (control.id.empty() || find(control.id) || !control.value.empty() || control.readOnly || control.checked ||
        !control.target.empty() || control.labelKind != defaults.labelKind || control.maxLength != defaults.maxLength ||
        control.multiline || control.visibleLines != defaults.visibleLines || control.writingMode != defaults.writingMode ||
        control.verticalDigits != defaults.verticalDigits || control.rich)
        throw std::invalid_argument("config contains fields a drawing area does not support");
    OperationScope operation(this);
    Id id = addInstance(std::move(control));
    drawings_.try_emplace(id);
    return DrawingAreaHandle(this, componentLifetime(id), id);
}

ProgressHandle detail::UiState::addProgress(Component control) {
    if (control.id.empty() || find(control.id))
        throw std::invalid_argument("Invalid progress component");
    OperationScope operation(this);
    Id id = addInstance(std::move(control));
    progresses_.emplace(id, ProgressField{});
    return ProgressHandle(this, componentLifetime(id), id);
}
Result ProgressHandle::connectSource(Source<int> source) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!source.read || !source.subscribe)
                return ui_->rejectUsage("ProgressHandle::connectSource", u"A numeric source requires read and subscribe", id_);
            return {};
        }); !result) return result;
        auto& field = ui_->progresses_.at(id_);
        auto changed = ui_->sourceNotification(lifetime_, id_);
        if (auto r = ui_->replaceSource(field.source, field.disconnect, std::move(source), [&](const auto& s) { return s.subscribe(changed); }); !r) return r;
        if (ui_->invalidate_) ui_->invalidate_();
        return {};
    });
}
Query<ComponentSnapshot> DrawingAreaHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}

Query<ComponentSnapshot> ProgressHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
TextFieldHandle detail::UiState::addTextField(Component control) {
    if (control.id.empty() || find(control.id) || !detail::validTextControl(control))
        throw std::invalid_argument("config.value, config.visibleLines, or config.rich is invalid for the text field");
    OperationScope operation(this);
    Field field;
    field.session.text = control.value; field.rich = control.rich;
    Id id = addInstance(std::move(control));
    edits_.emplace(id, std::move(field));
    return TextFieldHandle(this, componentLifetime(id), id);
}
ButtonHandle detail::UiState::addButton(Component control) {
    if (control.id.empty() || find(control.id))
        throw std::invalid_argument("Invalid button component");
    OperationScope operation(this);
    Id id = addInstance(std::move(control));
    return ButtonHandle(this, componentLifetime(id), id);
}
LabelHandle detail::UiState::addLabel(Component control) {
    if (control.id.empty() || find(control.id))
        throw std::invalid_argument("Invalid label component");
    OperationScope operation(this);
    Id id = addInstance(std::move(control));
    return LabelHandle(this, componentLifetime(id), id);
}
CheckboxHandle detail::UiState::addCheckbox(Component control) {
    if (control.id.empty() || find(control.id))
        throw std::invalid_argument("Invalid checkbox component");
    OperationScope operation(this);
    Id id = addInstance(std::move(control));
    bools_.try_emplace(id);
    bind(id, [this, id] { return runOperation(id, CallChannel::semantic, checkboxToggle(id)); }, StopReasonKind::internalError);
    return CheckboxHandle(this, componentLifetime(id), id);
}
Result CheckboxHandle::toggle() const {
    return detail::UiState::execute(*this, detail::UiState::checkboxToggle(id_));
}
Result CheckboxHandle::useLatest() const {
    return detail::UiState::execute(*this, detail::UiState::useLatestOperation(*this, "CheckboxHandle::useLatest"));
}
Result CheckboxHandle::focus() const {
    return detail::UiState::execute(*this, detail::UiState::checkboxFocus(id_));
}
Result CheckboxHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"CheckboxHandle::enable",
        [this](detail::UiState& ui, const detail::UsageError&) { return ui.configurationAccess(id_); },
        [this, enabled](detail::UiState& ui) -> Result { ui.enable(id_, enabled); return {}; }});
}
Result CheckboxHandle::connectSource(Source<bool> source) const {
    return detail::UiState::execute(*this, detail::Operation{"CheckboxHandle::connectSource",
        [&](detail::UiState& ui, const detail::UsageError& usage) -> Result {
            if (auto r = ui.configurationAccess(id_); !r) return r;
            if (!source.read || !source.subscribe) return usage(u"A boolean source requires read and subscribe");
            return {};
        },
        [&](detail::UiState& ui) { return ui.bools_.at(id_).connect(ui, id_, std::move(source)); }});
}
Result CheckboxHandle::connectImmediate(std::function<Result(const Change<CheckboxHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.bools_.at(id_); }, std::move(write), true));
}
Result CheckboxHandle::connectConfirmed(std::function<Result(const Change<CheckboxHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.bools_.at(id_); }, std::move(write), false));
}
Result CheckboxHandle::confirm() const {
    return detail::UiState::execute(*this, detail::UiState::checkboxConfirm(*this));
}
Query<ComponentSnapshot> CheckboxHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<bool> CheckboxHandle::draft() const {
    return detail::UiState::operate(*this, [&]() -> Query<bool> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, ui_->bools_.at(id_).value};
    });
}
RadioGroupHandle detail::UiState::addRadioGroup(Component control, std::vector<OptionItem> options) {
    if (control.id.empty() || find(control.id))
        throw std::invalid_argument("Invalid radio group");
    if (!validOptionIds(options)) throw std::invalid_argument("items must have distinct nonempty IDs");
    OperationScope operation(this);
    auto id = addInstance(std::move(control));
    RadioField field; field.options = std::move(options); radios_.emplace(id, std::move(field));
    return RadioGroupHandle(this, componentLifetime(id), id);
}
ListHandle detail::UiState::addList(Component control, std::vector<OptionItem> items) {
    if (control.id.empty() || find(control.id)) throw std::invalid_argument("Invalid list");
    if (!validOptionIds(items)) throw std::invalid_argument("items must have distinct nonempty IDs");
    OperationScope operation(this);
    auto id = addInstance(std::move(control));
    ListField field; field.items = std::move(items); lists_.emplace(id, std::move(field));
    return ListHandle(this, componentLifetime(id), id);
}
Result ListHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!source.read || !source.subscribe)
                return ui_->rejectUsage("ListHandle::connectSource", u"An option source requires read and subscribe", id_);
            return {};
        }); !result) return result;
        auto& f = ui_->lists_.at(id_);
        auto changed = ui_->sourceNotification(lifetime_, id_, &detail::UiState::listSourceChanged);
        if (auto result = ui_->replaceSource(f.source, f.disconnect, std::move(source),
                                            [&](const auto& s) { return s.subscribe(changed); }); !result)
            return result;
        if (!ui_->removalPending(id_)) ui_->listSourceChanged(id_);
        return ui_->stopped() ? Result{Status::failed, {}} : Result{};
    });
}

void detail::UiState::listSourceChanged(const Id& id) {
    const std::weak_ptr<void> lifetime = componentLifetime(id);
    const auto read = lists_.at(id).source.read;
    if (!read) return;
    auto selected = readSource(read, "ListHandle::source: read");
    if (!selected || lifetime.expired() || removalPending(id)) return;
    lists_.at(id).notifiedSelection = std::move(*selected);
    if (invalidate_) invalidate_();
}
Result ListHandle::connectImmediate(std::function<Result(const Change<ListHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!ui_->lists_.at(id_).source.read || !write)
                return ui_->rejectUsage("ListHandle::connectImmediate", u"A connected source and a write callback are required", id_);
            return {};
        }); !result) return result;
        auto& f = ui_->lists_.at(id_);
        f.immediate = std::move(write); return {};
    });
}
Result ListHandle::select(OptionValue value) const {
    return detail::UiState::selectListItem(*this, std::move(value), "ListHandle::select");
}
Result detail::UiState::selectListItem(const ListHandle& handle, OptionValue value, std::string_view usageOperation) {
    return operateUnscoped(handle, [&]() -> Result {
        auto& ui = *handle.ui_;
        const auto& id = handle.id_;
        OperationScope operation(&ui, !usageOperation.empty());
        auto invalid = [&](std::u16string message) -> Result {
            if (!usageOperation.empty()) return ui.rejectUsage(usageOperation, std::move(message), id);
            return {Status::invalidValue, std::move(message)};
        };
        if (auto result = operation.beginValidated(id, [&]() -> Result {
            if (auto access = ui.availableOption(id, value); !access) return access;
            const auto& field = ui.lists_.at(id);
            const auto item = std::find_if(field.items.begin(), field.items.end(), [&](const auto& row) { return row.value == value; });
            const bool readOnly = ui.find(id)->readOnly;
            if (item == field.items.end() && !readOnly) return invalid(u"Invalid list item");
            if (item != field.items.end() && !item->enabled) return {Status::disabled, u"List item is disabled"};
            if (readOnly) return {Status::readOnly, u"List is read only"};
            if (!field.source.read || !field.immediate) return invalid(u"Connect an immediate write");
            if (ui.dispatching_ || field.writing) return {Status::busy, u"Operation is already executing"};
            return {};
        }); !result) return result;
        auto& f = ui.lists_.at(id);
        auto origin = ui.readSource(f.source.read, "ListHandle::select: read");
        if (!origin) return {Status::failed, {}};
        if (*origin == value) { f.cursor = value; if (ui.invalidate_) ui.invalidate_(); return {}; }
        Change<ListHandle> change{handle, value, std::move(*origin)};
        const auto r = ui.callApplication(Stop{"ListHandle::select: write"}, std::array{&f.writing},
                                          [&] { return f.immediate(change); });
        if (!r) return {Status::failed, u"Modification failed"};
        if (ui.stopped()) return {Status::failed, {}};
        if (*r) { f.cursor = value; if (ui.invalidate_) ui.invalidate_(); auto n = ui.notify(); if (!n) return n; } return *r;
    });
}
Result ListHandle::focus(OptionValue value) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginValidated(id_, [&]() -> Result {
            if (auto result = ui_->configurationAccess(id_, true); !result) return result;
            auto& list = ui_->lists_.at(id_);
            auto item = std::find_if(list.items.begin(), list.items.end(), [&](const auto& row) { return row.value == value; });
            if (item == list.items.end()) return ui_->rejectUsage("ListHandle::focus", u"Unknown item", id_);
            if (auto result = ui_->availableOption(id_, value); !result) return result;
            if (!item->enabled) return {Status::disabled, {}};
            return {};
        }); !result) return result;
        auto& list = ui_->lists_.at(id_);
        if (auto result = ui_->focus(id_); !result) return result;
        list.cursor = std::move(value);
        if (ui_->revealRequested_) ui_->revealRequested_(id_);
        if (ui_->invalidate_) ui_->invalidate_();
        return {};
    }, detail::UiState::goneWithoutText);
}
Result ListHandle::setItems(std::vector<OptionItem> items) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        auto exists = [&](const OptionValue& value) {
            return std::any_of(items.begin(), items.end(), [&](const auto& item) { return item.enabled && item.value == value; });
        };
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!validOptionIds(items))
                return ui_->rejectUsage("ListHandle::setItems", u"Items require distinct nonempty IDs", id_);
            const auto& field = ui_->lists_.at(id_);
            if (ui_->dispatching_ || field.writing)
                return {Status::busy, u"Operation is already executing"};
            if (!field.immediate && field.notifiedSelection && !exists(*field.notifiedSelection))
                return ui_->rejectUsage("ListHandle::setItems", u"Cannot clear selection without a write connection", id_);
            return {};
        }); !result) return result;
        auto& f = ui_->lists_.at(id_);
        std::optional<OptionValue> selected;
        if (f.immediate && f.source.read) {
            // A write still reports the live selection immediately before it runs.
            const auto read = f.source.read;
            auto result = ui_->readSource(read, "ListHandle::setItems: read");
            if (!result) return {Status::failed, {}};
            if (lifetime_.expired()) return {Status::notFound, std::u16string(detail::UiState::componentGone)};
            if (auto access = ui_->configurationAccess(id_); !access) return access;
            selected = std::move(*result);
        }
        if (selected && !exists(*selected)) {
            Change<ListHandle> change{*this, std::nullopt, selected};
            const auto result = ui_->callApplication(detail::Stop{"ListHandle::setItems: write"}, std::array{&f.writing},
                                                     [&] { return f.immediate(change); });
            if (!result) return {Status::failed, u"Modification failed"};
            if (ui_->stopped()) return {Status::failed, {}};
            if (!*result) return *result;
        }
        if (f.cursor && !exists(*f.cursor)) {
            auto old = std::find_if(f.items.begin(), f.items.end(), [&](const auto& item) { return item.value == *f.cursor; });
            std::optional<OptionValue> replacement;
            if (old != f.items.end()) {
                for (auto it = old + 1; it != f.items.end(); ++it) if (exists(it->value)) { replacement = it->value; break; }
                if (!replacement) for (auto it = old; it != f.items.begin();) { --it; if (exists(it->value)) { replacement = it->value; break; } }
            }
            f.cursor = replacement;
        }
        f.items = std::move(items); if (ui_->invalidate_) ui_->invalidate_(); return {};
    });
}
Result ListHandle::focus() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->focus(id_); });
}
Result ListHandle::enable(bool enabled) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r; ui_->enable(id_, enabled); return {};
    });
}
Query<ComponentSnapshot> ListHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Result RadioGroupHandle::useLatest() const {
    return detail::UiState::operateUnscoped(*this, [&] {
        return detail::UiState::RadioConnection::useLatest(*ui_, *this, "RadioGroupHandle::useLatest");
    });
}
Result RadioGroupHandle::focus() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->focus(id_); });
}
Result RadioGroupHandle::enable(bool enabled) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        ui_->enable(id_, enabled); return {};
    });
}
Result RadioGroupHandle::enableOption(OptionValue value, bool enabled) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        OptionItem* option = nullptr;
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            auto& options = ui_->radios_.at(id_).options;
            auto it = std::find_if(options.begin(), options.end(), [&](const auto& o) { return o.value == value; });
            if (it == options.end()) return ui_->rejectUsage("RadioGroupHandle::enableOption", u"Unknown option", id_);
            option = &*it;
            return {};
        }); !result) return result;
        option->enabled = enabled;
        if (ui_->invalidate_) ui_->invalidate_();
        return {};
    });
}
Result RadioGroupHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!source.read || !source.subscribe)
                return ui_->rejectUsage("RadioGroupHandle::connectSource", u"An option source requires read and subscribe", id_);
            return {};
        }); !result) return result;
        return ui_->radios_.at(id_).connect(*ui_, id_, std::move(source));
    });
}
Result RadioGroupHandle::connectImmediate(std::function<Result(const Change<RadioGroupHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        return ui_->radios_.at(id_).connectWrite(*ui_, id_, std::move(write), true);
    });
}
Result RadioGroupHandle::connectConfirmed(std::function<Result(const Change<RadioGroupHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        return ui_->radios_.at(id_).connectWrite(*ui_, id_, std::move(write), false);
    });
}
Result RadioGroupHandle::confirm() const {
    return detail::UiState::operateUnscoped(*this, [&] {
        return detail::UiState::RadioConnection::confirm(*ui_, *this, "RadioGroupHandle::confirm");
    });
}
Result RadioGroupHandle::select(OptionValue value) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->selectOption(id_, std::move(value), "RadioGroupHandle::select"); });
}
Result detail::UiState::selectOption(const Id& id, OptionValue value, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto r = availableOption(id, value); !r) return r;
        auto& field = radios_.at(id);
        auto it = std::find_if(field.options.begin(), field.options.end(), [&](const auto& o) { return o.value == value; });
        if (it == field.options.end())
            return usageOperation.empty() ? Result{Status::invalidValue, u"Unknown option"}
                                          : rejectUsage(usageOperation, u"Unknown option", id);
        if (!it->enabled) return {Status::disabled, u"Option is disabled"};
        if (!field.writable())
            return usageOperation.empty() ? Result{Status::invalidValue, u"Connect an explicit write timing before editing"}
                                          : rejectUsage(usageOperation, u"Connect an explicit write timing before editing", id);
        if (dispatching_) return {Status::busy, u"Operation is already executing"};
        return {};
    }); !result) return result;
    auto& field = radios_.at(id);
    if (field.value == value) return {};
    return field.edit(*this, RadioGroupHandle(this, componentLifetime(id), id), std::move(value));
}
Query<ComponentSnapshot> RadioGroupHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<std::optional<OptionValue>> RadioGroupHandle::draft() const {
    return detail::UiState::operate(*this, [&]() -> Query<std::optional<OptionValue>> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, ui_->radios_.at(id_).value};
    });
}
DropdownHandle detail::UiState::addDropdown(Component control, std::vector<OptionItem> options) {
    if (control.id.empty() || find(control.id)) throw std::invalid_argument("Invalid dropdown");
    if (!validOptionIds(options)) throw std::invalid_argument("items must have distinct nonempty IDs");
    OperationScope operation(this);
    auto id = addInstance(std::move(control));
    DropdownField field; field.options = std::move(options); dropdowns_.emplace(id, std::move(field));
    return DropdownHandle(this, componentLifetime(id), id);
}
void detail::UiState::closePopup() {
    OperationScope operation(this);
    if (popupSource_.empty()) return;
    if (auto it = dropdowns_.find(popupSource_); it != dropdowns_.end()) it->second.candidate.reset();
    popupSource_.clear();
    if (invalidate_) invalidate_();
}
Result DropdownHandle::open() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginValidated(id_, [&]() -> Result {
            if (auto access = ui_->available(id_); !access) return access;
            if (!ui_->dropdowns_.at(id_).writable())
                return ui_->rejectUsage("DropdownHandle::open", u"Connect an explicit write timing before editing", id_);
            return {};
        }); !result) return result;
        auto& f = ui_->dropdowns_.at(id_);
        if (auto r = ui_->focus(id_); !r) return r;
        ui_->closePopup(); ui_->popupSource_ = id_;
        auto current = std::find_if(f.options.begin(), f.options.end(), [&](const auto& o) { return o.enabled && f.value && o.value == *f.value; });
        if (current == f.options.end()) current = std::find_if(f.options.begin(), f.options.end(), [](const auto& o) { return o.enabled; });
        f.reveal = true; f.scroll.offset = 0;
        f.candidate = current == f.options.end() ? std::nullopt : std::optional<OptionValue>(current->value);
        if (ui_->invalidate_) ui_->invalidate_();
        return {};
    });
}
Result DropdownHandle::cancel() const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->available(id_); !r) return r;
        if (ui_->popupSource_ == id_) ui_->closePopup();
        return {};
    });
}
Result DropdownHandle::focus() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->focus(id_); });
}
Result DropdownHandle::focus(OptionValue value) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginValidated(id_, [&]() -> Result {
            if (auto r = ui_->availableOption(id_, value); !r) return r;
            auto& f = ui_->dropdowns_.at(id_);
            const auto item = std::find_if(f.options.begin(), f.options.end(), [&](const auto& option) { return option.value == value; });
            if (item == f.options.end()) return ui_->rejectUsage("DropdownHandle::focus", u"Unknown option", id_);
            if (!item->enabled) return {Status::disabled, {}};
            if (!ui_->popupOpen(id_)) return ui_->rejectUsage("DropdownHandle::focus", u"The dropdown is closed", id_);
            return {};
        }); !result) return result;
        auto& f = ui_->dropdowns_.at(id_);
        if (auto r = ui_->focus(id_); !r) return r;
        f.candidate = std::move(value); f.reveal = true;
        if (ui_->invalidate_) ui_->invalidate_();
        return {};
    });
}
Result DropdownHandle::enable(bool enabled) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        ui_->enable(id_, enabled); return {};
    });
}
Result DropdownHandle::setItems(std::vector<OptionItem> options) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (ui_->dispatching_) return {Status::busy, u"Operation is already executing"};
            if (!validOptionIds(options))
                return ui_->rejectUsage("DropdownHandle::setItems", u"Items require distinct nonempty IDs", id_);
            return {};
        }); !result) return result;
        auto& f = ui_->dropdowns_.at(id_); f.options = std::move(options);
        auto valid = [&](const std::optional<OptionValue>& value) {
            return value && std::any_of(f.options.begin(), f.options.end(), [&](const auto& o) { return o.enabled && o.value == *value; });
        };
        if (!valid(f.value)) f.value.reset();
        if (!valid(f.candidate)) f.candidate.reset();
        if (ui_->invalidate_) ui_->invalidate_();
        return ui_->notify();
    });
}
Result DropdownHandle::connectSource(Source<std::optional<OptionValue>> source) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!source.read || !source.subscribe)
                return ui_->rejectUsage("DropdownHandle::connectSource", u"An option source requires read and subscribe", id_);
            return {};
        }); !result) return result;
        auto& f = ui_->dropdowns_.at(id_);
        auto changed = ui_->sourceNotification(lifetime_, id_, &detail::UiState::dropdownSourceChanged);
        if (auto r = ui_->replaceSource(f.source, f.disconnect, std::move(source), [&](const auto& s) { return s.subscribe(changed); }); !r) return r;
        f.connected = false;
        ui_->dropdownSourceChanged(id_);
        return ui_->stopped() ? Result{Status::failed, u"Source read failed"} : Result{};
    });
}
void detail::UiState::dropdownSourceChanged(const Id& id) {
    OperationScope operation(this);
    auto& f = dropdowns_.at(id); if (!f.source.read) return;
    auto read = readSource(f.source.read, "dropdownSourceChanged: read");
    if (!read) return;
    const auto& value = *read;
    bool clean = !f.connected || f.value == f.sourceValue;
    f.sourceValue = value; f.connected = true;
    if (clean && !f.submitting) {
        auto it = std::find_if(f.options.begin(), f.options.end(), [&](const auto& o) { return value && o.enabled && o.value == *value; });
        f.value = it == f.options.end() ? std::nullopt : value; f.origin = value;
    }
    if (invalidate_) invalidate_();
}
Result DropdownHandle::connectImmediate(std::function<Result(const Change<DropdownHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        return ui_->connectFieldWrite(id_, ui_->dropdowns_.at(id_), std::move(write), true);
    });
}
Result DropdownHandle::connectConfirmed(std::function<Result(const Change<DropdownHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        return ui_->connectFieldWrite(id_, ui_->dropdowns_.at(id_), std::move(write), false);
    });
}
Result DropdownHandle::confirm() const {
    return detail::UiState::operateUnscoped(*this, [&] { return ui_->confirmField(*this, "DropdownHandle::confirm"); });
}
Result DropdownHandle::useLatest() const {
    return detail::UiState::operateUnscoped(*this, [&] { return ui_->useLatestField(*this, "DropdownHandle::useLatest"); });
}
Result DropdownHandle::select(OptionValue value) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->selectDropdown(id_, std::move(value), "DropdownHandle::select"); });
}
Result detail::UiState::selectDropdown(const Id& id, OptionValue value, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto r = availableOption(id, value); !r) return r;
        auto& f = dropdowns_.at(id);
        auto it = std::find_if(f.options.begin(), f.options.end(), [&](const auto& o) { return o.value == value; });
        if (it == f.options.end())
            return usageOperation.empty() ? Result{Status::invalidValue, u"Unknown option"}
                                          : rejectUsage(usageOperation, u"Unknown option", id);
        if (!it->enabled) return {Status::disabled, u"Option is disabled"};
        if (!f.writable())
            return usageOperation.empty() ? Result{Status::invalidValue, u"Connect an explicit write timing before editing"}
                                          : rejectUsage(usageOperation, u"Connect an explicit write timing before editing", id);
        if (dispatching_) return {Status::busy, u"Operation is already executing"};
        return {};
    }); !result) return result;
    auto& f = dropdowns_.at(id);
    if (f.value == value) return {};
    if (f.value == f.sourceValue && !f.submitting) f.origin = f.sourceValue;
    f.value = std::move(value); setError(id, u"");
    if (invalidate_) invalidate_();
    Change<DropdownHandle> change{DropdownHandle(this, componentLifetime(id), id), f.value, f.origin};
    return writeImmediately(id, f, change);
}
Query<ComponentSnapshot> DropdownHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<std::optional<OptionValue>> DropdownHandle::draft() const {
    return detail::UiState::operate(*this, [&]() -> Query<std::optional<OptionValue>> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, ui_->dropdowns_.at(id_).value};
    });
}
namespace {
int snapSlider(SliderRange range, int input) {
    const long long lo = range.minimum, hi = range.maximum, step = range.step;
    const long long value = std::clamp<long long>(input, lo, hi);
    const long long lower = lo + ((value - lo) / step) * step;
    const long long upper = std::min(hi, lower + step);
    return static_cast<int>(value - lower < upper - value ? lower : upper);
}
}
std::u16string_view detail::FieldPolicy<SliderHandle>::refusal(int value) const {
    return snapSlider(range, value) == value ? std::u16string_view() : u"Source value is outside the slider's valid values";
}
SliderHandle detail::UiState::addSlider(Component control, SliderRange range) {
    if (control.id.empty() || find(control.id) || range.minimum >= range.maximum || range.step <= 0)
        throw std::invalid_argument("Invalid slider component or range");
    OperationScope operation(this);
    auto id = addInstance(std::move(control));
    SliderConnection field{}; field.policy.range = range; field.value = field.sourceValue = field.origin = range.minimum;
    numerics_.emplace(id, std::move(field));
    return SliderHandle(this, componentLifetime(id), id);
}
Result SliderHandle::setValue(int value) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginValidated(id_, [&]() -> Result {
            if (auto result = ui_->available(id_); !result) return result;
            const auto range = ui_->numerics_.at(id_).policy.range;
            if (value < range.minimum || value > range.maximum)
                return ui_->rejectUsage("SliderHandle::setValue", u"Value is outside the slider range", id_);
            if (ui_->find(id_)->readOnly) return {Status::readOnly, u"Component is read only"};
            if (!ui_->numerics_.at(id_).writable())
                return ui_->rejectUsage("SliderHandle::setValue", u"Connect an explicit write timing before editing", id_);
            return {};
        }); !result) return result;
        return ui_->sliderSetValue(id_, value);
    });
}
Result SliderHandle::focus() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->focus(id_); });
}
Result SliderHandle::enable(bool enabled) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        ui_->enable(id_, enabled); return {};
    });
}
Result SliderHandle::useLatest() const {
    return detail::UiState::operateUnscoped(*this, [&] {
        return detail::UiState::SliderConnection::useLatest(*ui_, *this, "SliderHandle::useLatest");
    });
}
Result SliderHandle::connectSource(Source<int> source) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        if (!source.read || !source.subscribe)
            return ui_->rejectUsage("SliderHandle::connectSource", u"A numeric source requires read and subscribe", id_);
        if (auto r = detail::UiState::SliderConnection::validateInitial(*ui_, *this, source, "SliderHandle::connectSource"); !r)
            return r;
        detail::UiState::OperationScope operation(ui_, true);
        if (auto r = operation.beginValidated(id_, [&] { return ui_->configurationAccess(id_); }); !r) return r;
        return ui_->numerics_.at(id_).connect(*ui_, id_, std::move(source));
    });
}
Result SliderHandle::connectImmediate(std::function<Result(const Change<SliderHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        return ui_->numerics_.at(id_).connectWrite(*ui_, id_, std::move(write), true);
    });
}
Result SliderHandle::connectConfirmed(std::function<Result(const Change<SliderHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (auto r = ui_->configurationAccess(id_); !r) return r;
        return ui_->numerics_.at(id_).connectWrite(*ui_, id_, std::move(write), false);
    });
}
Result SliderHandle::confirm() const {
    return detail::UiState::operateUnscoped(*this, [&] {
        return detail::UiState::SliderConnection::confirm(*ui_, *this, "SliderHandle::confirm");
    });
}
Result detail::UiState::sliderSetValue(const Id& id, int value) {
    OperationScope operation(this);
    if (auto r = available(id); !r) return r;
    auto& f = numerics_.at(id);
    if (find(id)->readOnly) return {Status::readOnly, u"Component is read only"};
    if (!f.writable()) return {Status::invalidValue, u"Connect an explicit write timing before editing"};
    if (dispatching_) return {Status::busy, u"Operation is already executing"};
    value = snapSlider(f.policy.range, value);
    if (f.value == value) return {};
    sliderLand(id);  // the user's own input starts its slide afterwards (sliderStartedMoving); any other change shows at once
    return f.edit(*this, SliderHandle(this, componentLifetime(id), id), value);
}
namespace {
double sliderShare(const SliderRange& range, int value) {
    return (static_cast<double>(value) - range.minimum) / (static_cast<double>(range.maximum) - range.minimum);
}
// Pointer movement up to this many device-independent pixels from the press still counts as a click, not a drag.
constexpr double sliderDragThresholdDip = 4;
// The thumb's place on a track as a share of it: the pointer x clamped to the track's ends.
double trackShare(double x, double origin, double width) { return std::clamp((x - origin) / width, 0.0, 1.0); }
}
Result detail::UiState::sliderPointerDown(const Id& id, int x, Rect track, float scale) {
    OperationScope operation(this);
    if (pointerArmed_ != id || track.w <= 0) return {Status::invalidValue, u"No slider drag is active"};
    // With motion the thumb stays on its tick (sliding there after a value change) until the pointer
    // moves like a drag; without motion it follows the pointer from the press, as in #73.
    sliderDrag_ = SliderDrag{id, static_cast<double>(track.x), static_cast<double>(track.w), x, x, !motionEnabled(),
                              static_cast<double>(track.x), static_cast<double>(track.w), static_cast<int>(std::lround(sliderDragThresholdDip * std::max(scale, 0.f)))};
    return sliderPointer(id, x);
}
Result detail::UiState::sliderPointer(const Id& id, int x) {
    OperationScope operation(this);
    if (pointerArmed_ != id || !sliderDrag_ || sliderDrag_->id != id) return {Status::invalidValue, u"No slider drag is active"};
    sliderDrag_->x = x;
    if (!sliderDrag_->held && std::abs(x - sliderDrag_->pressX) > sliderDrag_->threshold) {
        // A real drag: the thumb follows the hand, so a running slide to a tick is dropped.
        sliderDrag_->held = true;
        sliderLand(id);
    }
    const bool held = sliderDrag_->held;
    const auto basis = *sliderDrag_;
    auto& f = numerics_.at(id);
    const double from = sliderDisplayRatio(id);
    const int before = f.value;
    double ratio = trackShare(x, basis.origin, basis.width);
    double value = static_cast<double>(f.policy.range.minimum) +
                   ratio * (static_cast<double>(f.policy.range.maximum) - f.policy.range.minimum);
    auto result = sliderSetValue(id, static_cast<int>(std::floor(value + 0.5)));
    if (!held) sliderStartedMoving(id, from, before);
    return result;
}
std::optional<int> detail::UiState::sliderDragX(std::string_view id) const {
    if (sliderDrag_ && pointerArmed_ == id && sliderDrag_->id == id) return sliderDrag_->x;
    return std::nullopt;
}
std::optional<int> detail::UiState::sliderHeldX(std::string_view id) const {
    if (sliderDrag_ && sliderDrag_->held && pointerArmed_ == id && sliderDrag_->id == id) return sliderDrag_->x;
    return std::nullopt;
}
// A thumb transition is live only while it is still heading to the slider's current value: any
// other change (application code, undo, a semantic or UIA set, the data source) leaves it stale
// and the thumb is drawn at the new value at once.
bool detail::UiState::sliderTransitionLive(std::string_view id) const {
    auto target = sliderTargets_.find(id);
    auto field = numerics_.find(id);
    return target != sliderTargets_.end() && field != numerics_.end() && field->second.value == target->second &&
           animations_.active(sliderAnimationKey(id));
}
std::optional<double> detail::UiState::sliderAnimatedRatio(std::string_view id) const {
    if (!sliderTransitionLive(id)) return std::nullopt;
    return animations_.value(sliderAnimationKey(id));
}
// Where the thumb is shown now, as a share of the track.
double detail::UiState::sliderDisplayRatio(std::string_view id) const {
    if (auto animated = sliderAnimatedRatio(id)) return *animated;
    const auto& f = numerics_.find(id)->second;
    // The held thumb is drawn at the pointer on the track of the latest frame, so its share is measured there.
    if (sliderDrag_ && sliderDrag_->held && sliderDrag_->id == id)
        return trackShare(sliderDrag_->x, sliderDrag_->seenOrigin, sliderDrag_->seenWidth);
    return sliderShare(f.policy.range, f.value);
}
// The value changed through the user's own input on this slider: slide the thumb from where it was shown.
void detail::UiState::sliderStartedMoving(const Id& id, double from, int valueBefore) {
    auto it = numerics_.find(id);
    if (it == numerics_.end() || it->second.value == valueBefore || !motionEnabled()) return;
    animations_.start(sliderAnimationKey(id), from, sliderShare(it->second.policy.range, it->second.value));
    sliderTargets_.insert_or_assign(id, it->second.value);
}
// The drag ended while holding the thumb off its tick. Letting go slides it there from the pixel it was drawn at;
// an interruption (capture loss, focus move, a new press) puts it on the tick at once.
void detail::UiState::endSliderDrag(bool slide) {
    if (!sliderDrag_) return;
    const auto drag = *sliderDrag_;
    sliderDrag_.reset();
    auto it = numerics_.find(drag.id);
    if (!slide || !drag.held || it == numerics_.end() || !motionEnabled()) return;
    const double from = trackShare(drag.x, drag.seenOrigin, drag.seenWidth);
    const double to = sliderShare(it->second.policy.range, it->second.value);
    if (std::abs(from - to) < 1e-9) return;
    animations_.start(sliderAnimationKey(drag.id), from, to);
    sliderTargets_.insert_or_assign(drag.id, it->second.value);
}
// The latest frame's track for the dragged slider: the held thumb is drawn on it, wherever layout moved it.
void detail::UiState::sliderTrackRefresh(const Frame& frame) {
    if (!sliderDrag_) return;
    if (const auto* item = findPlacement(frame, sliderDrag_->id); item && item->sliderTrack.w > 0) {
        sliderDrag_->seenOrigin = item->sliderTrack.x;
        sliderDrag_->seenWidth = item->sliderTrack.w;
    }
}
// The thumb is at its value from now on: nothing slides (any change that is not the user's own input on the slider).
void detail::UiState::sliderLand(std::string_view id) {
    sliderTargets_.erase(Id(id));
    animations_.cancel(sliderAnimationKey(id));
}
bool detail::UiState::motionEnabled() const {
    return animations_.hasTimeSource() && motionPreference() == MotionPreference::noPreference && !windowHidden_;
}
void detail::UiState::finishAnimations() {
    const bool wasRunning = animationRunning();
    animations_.finishAll(); sliderTargets_.clear();
    if (wasRunning && invalidate_) invalidate_();  // draw the landed frame
}
MotionPreference detail::UiState::motionPreference() const {
    return presentation_.motion == Motion::off ? MotionPreference::off : systemMotion_;
}
Result detail::UiState::effectiveMotionChanged(MotionPreference previous) {
    const auto current = motionPreference();
    if (previous == current) return {};
    invalidateDrawings();
    if (current != MotionPreference::noPreference) finishAnimations();
    if (auto callback = motionChanged_) {
        OperationScope scope(this);
        if (!callApplication(Stop{"effectiveMotionChanged: notify"}, std::array<bool*, 0>{},
                             [&] { (*callback)(current); }))
            return {Status::failed, u"Motion preference notification failed"};
    }
    return {};
}
Result detail::UiState::setSystemMotion(MotionPreference preference) {
    const auto previous = motionPreference();
    systemMotion_ = preference;
    if (previous == motionPreference()) return {};
    if (auto r = effectiveMotionChanged(previous); !r) return r;
    invalidate();
    return {};
}
Result detail::UiState::onMotionPreferenceChange(std::function<void(MotionPreference)> callback) {
    if (auto r = creationAccess(); !r) return r;
    motionChanged_ = callback ? std::make_shared<decltype(callback)>(std::move(callback)) : nullptr;
    return {};
}
Result detail::UiState::simulateSystemMotion(MotionPreference preference) {
    if (auto r = creationAccess(); !r) return r;
    if (hostClaimed_.test()) return {Status::notSupported, u"Desktop supplies the system motion preference"};
    if (preference != MotionPreference::noPreference && preference != MotionPreference::reduce &&
        preference != MotionPreference::off) return rejectUsage("Ui::simulateSystemMotion", u"Invalid system motion preference");
    return setSystemMotion(preference);
}
void detail::UiState::setWindowHidden(bool hidden) {
    const bool restored = windowHidden_ && !hidden;
    windowHidden_ = hidden;
    if (!motionEnabled()) finishAnimations();
    // A redraw requested before the window hid was never painted, and requestRedraw only asks once: ask again here.
    if (restored && std::any_of(drawings_.begin(), drawings_.end(),
                                [](const auto& entry) { return entry.second.draw && entry.second.content.pending; }))
        invalidate();
}
bool detail::UiState::hasFrameRequests() const {
    return std::any_of(drawings_.begin(), drawings_.end(), [](const auto& entry) { return entry.second.request != 0; });
}
bool detail::UiState::framesReady() const {
    if (stopped() || windowHidden_ || rendererFailed_) return false;
    return std::any_of(drawings_.begin(), drawings_.end(), [&](const auto& entry) {
        return (entry.second.admitted || entry.second.request) && semanticBounds_.contains(entry.first);
    });
}
Result detail::UiState::dispatchFrames() {
    if (dispatchingFrames_) return {Status::busy, u"Frame in progress"};
    if (!framesReady()) return {};
    std::vector<std::pair<std::uint64_t, Id>> batch;
    for (auto& [id, area] : drawings_) {
        if (!area.request || !semanticBounds_.contains(id)) continue;
        area.admitted = std::exchange(area.request, 0);
        batch.emplace_back(area.admitted, id);
    }
    std::sort(batch.begin(), batch.end());
    dispatchingFrames_ = true;
    for (const auto& [ticket, id] : batch) {
        auto it = drawings_.find(id);
        if (it == drawings_.end() || it->second.admitted != ticket || removalPending(id)) continue;
        if (windowHidden_ || rendererFailed_ || !semanticBounds_.contains(id)) {
            it->second.request = std::exchange(it->second.admitted, 0);
            continue;
        }
        std::weak_ptr<void> lifetime = componentLifetime(id);
        auto callback = it->second.frame;
        it->second.admitted = 0;
        Result result;
        if (auto answer = callApplication(Stop{"dispatchFrames: frame callback"}, std::array<bool*, 0>{},
                                          [&] { return (*callback)({frameTime_, motionPreference()}); }))
            result = std::move(*answer);
        if (stopped()) break;
        if (!result) {
            auto current = drawings_.find(id);
            if (current != drawings_.end() && !lifetime.expired()) current->second.request = 0;
            auto message = id + " frame callback failed";
            diagnosticMessages.push_back(message);
            outputDiagnostic(message);
        }
    }
    dispatchingFrames_ = false;
    return stopped() ? Result{Status::failed, u"Frame callback stopped UI"} : Result{};
}
Result detail::UiState::simulateFrame(FrameClock::duration advance) {
    if (auto r = mutationAccess(); !r) return r;
    if (dispatchingFrames_) return {Status::busy, u"Frame in progress"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (hostClaimed_.test()) return {Status::notSupported, u"Desktop supplies frames"};
    if (advance < FrameClock::duration::zero() || advance > FrameClock::time_point::max() - frameTime_)
        return rejectUsage("Ui::simulateFrame", u"Frame advance must be nonnegative and representable");
    frameTime_ += advance;
    animationTime([this] { return frameTime_; });
    return dispatchFrames();
}
bool detail::UiState::animationRunning() const {
    for (const auto& [id, target] : sliderTargets_) if (sliderTransitionLive(id)) return true;
    return false;
}
Query<bool> detail::UiState::animating() const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread", std::nullopt};
    if (stopped()) return {Status::failed, u"UI is stopped", std::nullopt};
    return {Status::ok, {}, animationRunning() || framesReady()};
}
Query<ComponentSnapshot> SliderHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<int> SliderHandle::draft() const {
    return detail::UiState::operate(*this, [&]() -> Query<int> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, ui_->numerics_.at(id_).value};
    });
}
ComponentHandle detail::UiState::layoutHandle(std::string_view id) {
    OperationScope operation(this);
    auto control = find(id);
    if (!control) return {};
    return componentType(control->kind).handle(*this, *control);
}

std::optional<Id> detail::UiState::layoutId(const ComponentHandle& handle) const {
    return std::visit([this](const auto& item) -> std::optional<Id> {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, std::monostate>) return std::nullopt;
        else return item.ui_ == this && !item.lifetime_.expired() ? std::optional<Id>(item.id_) : std::nullopt;
    }, handle);
}
bool detail::UiState::retiredComponent(const ComponentHandle& handle) const {
    return std::visit([this](const auto& h) {
        if constexpr (std::is_same_v<std::decay_t<decltype(h)>, std::monostate>) return false;
        else return h.ui_ == this && (h.lifetime_.expired() || removalPending(h.id_));
    }, handle);
}
TabsHandle detail::UiState::addTabs(Component control, std::vector<TabPage> pages) {
    if (control.id.empty() || find(control.id) || pages.empty() || !pages.front().enabled)
        throw std::invalid_argument("pages must start with an enabled tab");
    std::set<std::string> values;
    std::set<Id> members;
    for (const auto& page : pages) {
        if (page.value.id.empty() || !values.insert(page.value.id).second)
            throw std::invalid_argument("pages must have distinct nonempty IDs");
        for (const auto& handle : page.members) {
            auto member = layoutId(handle);
            if (!member || removalPending(*member) || pageMembers_.contains(*member) || !members.insert(*member).second)
                throw std::invalid_argument("pages must have distinct live members that belong to no page");
        }
    }
    OperationScope operation(this);
    Id id = addInstance(std::move(control));
    for (std::size_t i = 0; i < pages.size(); ++i)
        for (const auto& handle : pages[i].members) pageMembers_.emplace(*layoutId(handle), std::make_pair(id, i));
    tabs_.emplace(id, TabsState{std::move(pages), 0, 0, false, {}});
    bind(id, [this, id] { auto& t = tabs_.at(id); return activateTab(id, t.pages[t.candidate].value); },
         StopReasonKind::internalError);
    return TabsHandle(this, componentLifetime(id), id);
}
NavigationListHandle detail::UiState::addNavigationList(Component control, std::vector<NavigationPage> pages, OptionValue initial) {
    if (control.id.empty() || find(control.id) || pages.empty())
        throw std::invalid_argument("pages must contain at least one navigation page");
    auto selected = std::find_if(pages.begin(), pages.end(), [&](const auto& p) { return p.value == initial && p.enabled; });
    if (selected == pages.end()) throw std::invalid_argument("initial must identify an enabled page");
    auto index = static_cast<std::size_t>(selected - pages.begin());
    std::set<std::string> values;
    std::set<Id> members;
    for (const auto& page : pages) {
        if (page.value.id.empty() || page.value.id.find_first_not_of(" \t\r\n") == std::string::npos || !values.insert(page.value.id).second)
            throw std::invalid_argument("pages must have distinct IDs that are neither empty nor whitespace");
        for (const auto& handle : page.members) {
            auto member = layoutId(handle);
            if (!member || !find(*member) || removalPending(*member) || pageMembers_.contains(*member) ||
                dialogMember(*member) || !members.insert(*member).second)
                throw std::invalid_argument("pages must have distinct live members that belong to no page or dialog");
        }
    }
    OperationScope operation(this);
    Id id = addInstance(std::move(control));
    for (std::size_t i = 0; i < pages.size(); ++i)
        for (const auto& handle : pages[i].members) pageMembers_.emplace(*layoutId(handle), std::make_pair(id, i));
    tabs_.emplace(id, TabsState{std::move(pages), index, index, false, {}});
    return NavigationListHandle(this, componentLifetime(id), id);
}
TooltipHandle detail::UiState::addTooltip(ComponentHandle source, std::u16string text, unsigned delayMs) {
    auto id = layoutId(source);
    if (!id || !find(*id) || removalPending(*id))
        throw std::invalid_argument("source must identify a live component in this UI");
    if (text.empty()) throw std::invalid_argument("text must not be empty");
    if (tooltips_.contains(*id)) throw std::invalid_argument("source already has a tooltip");
    OperationScope operation(this);
    tooltips_.emplace(*id, TooltipState{std::move(text), delayMs});
    refreshTooltips();
    auto sourceLifetime = std::visit([](const auto& h) -> std::weak_ptr<void> {
        if constexpr (std::is_same_v<std::decay_t<decltype(h)>, std::monostate>) return {};
        else return h.lifetime_;
    }, source);
    return TooltipHandle(this, sourceLifetime, *id);
}
void detail::UiState::refreshTooltips() {
    OperationScope operation(this);
    if (rendererFailed_ || tooltipPausedAt_) return;
    if (tooltipClock_) tooltipNow_ = tooltipClock_();
    bool changed = false;
    for (auto& [id, tip] : tooltips_) {
        auto visible = visibility_.find(id);
        bool onScreen = !hasFrameVisibility_ || (visible != visibility_.end() && visible->second);
        bool eligible = onScreen && windowActive_ && !modal_ && ((focus_ == id && keyboardFocusCues()) || tooltipHover_ == id) && bool(available(id));
        if (eligible != tip.eligible) {
            tip.eligible = eligible;
            tip.visible = false;
            tip.dismissed = false;
            if (eligible) tip.deadline = tooltipNow_ + tip.delayMs;
            changed = true;
        }
        if (eligible && !tip.dismissed && !tip.visible && tooltipNow_ >= tip.deadline) {
            tip.visible = true; changed = true;
        }
    }
    if (changed && invalidate_) invalidate_();
}
detail::HostClaim::HostClaim(Ui& ui) : state_(&access(ui)) {
    if (state_->hostClaimed_.test_and_set(std::memory_order_acquire)) state_ = nullptr;
}
detail::HostClaim::~HostClaim() {
    try {
        release();
    } catch (...) {
        // A failed reset leaves the claim held and the UI unsafe to reuse.
        if (state_->stopped()) std::terminate();
        state_->stop(StopReasonKind::internalError, "host attachment rollback", std::current_exception());
        state_->hostClaimed_.clear(std::memory_order_release);
    }
}
void detail::HostClaim::release() {
    if (!state_) return;
    state_->resetHost();
    state_->hostClaimed_.clear(std::memory_order_release);
    state_ = nullptr;
}
void detail::UiState::resetHost() {
    onUsageDiagnostic({});
    drawingUsageDiagnostics_.clear();
    onInvalidate({});
    onRelayout({});
    onSemanticPending({});
    onReveal({});
    onPresentation({});
    beforeFocus({});
    setClipboard(nullptr);
    setAsyncClipboard(nullptr);
    bindAppearance(nullptr);
    scheduleFrames = {};
    animationTime({});
    tooltipClock({});
    setClickClock({});
    rendererFailed(false);
    compositionCancel();
    cancelInput();
    clickRun_ = {};
    clickSettings_ = {};
    textScrolls_.clear();
    visibility_.clear();
    hasFrameVisibility_ = false;
    tooltipNow_ = 0;
    tooltipHover_.clear();
    tooltipPausedAt_.reset();
    keyboardCues_ = false;
    hoverClear();
    windowActive(false);
    setWindowHidden(false);
    setSystemKeyboardCues(false);
    setSystemMotion(MotionPreference::noPreference);
}
void detail::UiState::rendererFailed(bool failed) {
    if (rendererFailed_ == failed) return;
    if (failed) {
        pendingClipboard_.reset();
        closeMenu();
        if (tooltipClock_ && !tooltipPausedAt_) tooltipPausedAt_ = tooltipClock_();
        rendererFailed_ = true;
        return;
    }
    rendererFailed_ = false;
    if (windowActive_) resumeTooltipClock();
}
void detail::UiState::resumeTooltipClock() {
    if (tooltipPausedAt_ && tooltipClock_) {
        auto now = tooltipClock_();
        auto elapsed = now >= *tooltipPausedAt_ ? now - *tooltipPausedAt_ : 0;
        for (auto& [id, tip] : tooltips_) if (tip.eligible && !tip.visible && !tip.dismissed) tip.deadline += elapsed;
        tooltipNow_ = now;
    }
    tooltipPausedAt_.reset();
}
void detail::UiState::frameVisibility(std::map<Id, bool, std::less<>> visibility) {
    visibility_ = std::move(visibility);
    hasFrameVisibility_ = true;
    refreshTooltips();
}
void detail::UiState::scrolled() {
    OperationScope operation(this);
    closePopup();
    closeMenu();
    if (tooltipClock_) tooltipNow_ = tooltipClock_();
    bool changed = false;
    for (auto& [id, tip] : tooltips_) {
        if (!tip.eligible || tip.dismissed) continue;
        tip.visible = false;
        tip.deadline = tooltipNow_ + tip.delayMs;
        changed = true;
    }
    if (changed && invalidate_) invalidate_();
}
std::optional<std::uint64_t> detail::UiState::tooltipDeadline() const {
    if (tooltipPausedAt_) return std::nullopt;
    std::optional<std::uint64_t> deadline;
    for (const auto& [id, tip] : tooltips_) {
        if (tip.eligible && !tip.visible && !tip.dismissed && (!deadline || tip.deadline < *deadline))
            deadline = tip.deadline;
    }
    return deadline;
}
const std::u16string* detail::UiState::tooltipText(std::string_view id) const {
    if (!windowActive_ && !rendererFailed_) return nullptr;
    auto it = tooltips_.find(id);
    return it != tooltips_.end() && it->second.visible ? &it->second.text : nullptr;
}
void detail::UiState::tooltipTime(std::uint64_t now) {
    OperationScope operation(this);
    tooltipNow_ = now;
    refreshTooltips();
}
void detail::UiState::tooltipHover(std::string_view id) {
    OperationScope operation(this);
    if (tooltipHover_ == id) return;
    tooltipHover_ = Id(id);
    if (auto it = tooltips_.find(tooltipHover_); it != tooltips_.end() && it->second.dismissed) {
        it->second.eligible = false;
        it->second.dismissed = false;
    }
    refreshTooltips();
}
void detail::UiState::windowActive(bool active) {
    OperationScope operation(this);
    if (windowActive_ == active) return;
    windowActive_ = active;
    if (active && !rendererFailed_) resumeTooltipClock();
    if (!active) { tooltipHover_.clear(); hoverClear(); closeMenu(); }  // a menu does not outlive window activation
    refreshTooltips();
}
bool detail::UiState::hoverLocked() const {
    return hoverCapture_ || (sliderDrag_ && pointerArmed_ == sliderDrag_->id);
}
bool detail::UiState::hoverAdmitted(const HoverTarget& target) const {
    if (menuOpen() || !available(target.id)) return false;  // an open context menu takes the pointer: its own row highlight is the hover
    if (!target.item) return true;
    auto semantics = describe(target.id);
    if (!semantics) return false;
    auto option = std::find_if(semantics->items.begin(), semantics->items.end(), [&](const auto& o) { return o.value == *target.item; });
    return option != semantics->items.end() && option->enabled;
}
void detail::UiState::hoverSet(std::optional<HoverTarget> target) {
    if (hover_ == target) return;
    hover_ = std::move(target);
    if (invalidate_) invalidate_();
}
void detail::UiState::hoverClear() {
    hoverSimulated_ = hoverCapture_ = false;
    hoverPosition_.reset();
    hoverSet(std::nullopt);
}
void detail::UiState::hoverFromFrame(const Frame& frame, int x, int y) {
    const auto* hit = hitPlacement(frame, x, y);
    tooltipHover(hit && !hit->popup ? std::string_view(hit->id) : std::string_view{});
    if (!windowActive_ || hoverLocked()) return;
    std::optional<HoverTarget> target;
    // Labels and progress bars ignore the pointer, so they are never hovered (the tooltip above still sees them).
    if (hit && !menuOpen() && componentType(hit->kind).acceptsPointer()) {
        target = HoverTarget{hit->id, std::nullopt};
        if (auto index = frame.optionAt(*hit, x, y)) {
            auto semantics = describe(hit->id);
            // A disabled item hovers nothing: the target keeps the component without the item.
            if (semantics && *index < semantics->items.size() && semantics->items[*index].enabled)
                target->item = semantics->items[*index].value;
        }
        if (!hoverAdmitted(*target)) target.reset();
    }
    hoverSet(std::move(target));
}
void detail::UiState::pointerOver(const Frame& frame, int x, int y, bool touch) {
    if (touch) return;
    OperationScope operation(this);
    if (windowActive_) { hoverPosition_ = {x, y}; hoverSimulated_ = false; }
    hoverFromFrame(frame, x, y);
}
void detail::UiState::pointerLeft() {
    OperationScope operation(this);
    tooltipHover({});
    hoverClear();
}
void detail::UiState::hoverCapture(std::string_view id) {
    OperationScope operation(this);
    if (!id.empty()) { hoverSimulated_ = false; hoverSet(HoverTarget{Id(id), std::nullopt}); }
    hoverCapture_ = true;
}
void detail::UiState::hoverRelease() { hoverCapture_ = false; }
void detail::UiState::hoverRefresh(const Frame& frame) {
    if (hoverSimulated_ || hoverLocked() || !hoverPosition_ || !windowActive_) return;
    OperationScope operation(this);
    hoverFromFrame(frame, hoverPosition_->first, hoverPosition_->second);
}
std::optional<HoverTarget> detail::UiState::hoverTarget() const {
    if (hover_ && hoverAdmitted(*hover_)) return hover_;
    return std::nullopt;
}
bool detail::UiState::hoverDrawn(std::string_view id, const OptionValue* item) const {
    if (presentation_.hover != Hover::on || !hover_ || hover_->id != id) return false;
    if (item ? !hover_->item || !(*hover_->item == *item) : hover_->item.has_value()) return false;
    return hoverAdmitted(*hover_);
}
Query<std::optional<HoverTarget>> detail::UiState::hoverQuery() const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread", std::nullopt};
    if (stopped()) return {Status::failed, u"UI is stopped", std::nullopt};
    return {Status::ok, {}, hoverTarget()};
}
Result detail::UiState::simulateHover(std::string_view id, const std::optional<OptionValue>& item) {
    if (auto access = mutationAccess(); !access) return access;
    OperationScope operation(this);
    if (auto result = available(id); !result) return result;
    if (menuOpen()) return {Status::blockedByModal, u"A context menu is open"};
    if (hoverLocked()) return {Status::busy, u"A pointer drag holds the hover"};
    const auto* control = find(id);
    if (item) {
        auto semantics = describe(id);
        if (!semantics) return {Status::notFound, u"Component no longer exists"};
        auto option = std::find_if(semantics->items.begin(), semantics->items.end(), [&](const auto& o) { return o.value == *item; });
        if (option == semantics->items.end()) return {Status::notFound, u"Item no longer exists"};
        if (!option->enabled) return {Status::disabled, u"Action is disabled"};
    }
    hoverSimulated_ = true;
    hoverSet(HoverTarget{control->id, item});
    // An item of an open dropdown lives in its popup, which never starts a tooltip.
    tooltipHover(item && componentType(control->kind).opensPopup() ? std::string_view{} : std::string_view(control->id));
    return {};
}
Result detail::UiState::clearSimulatedHover() {
    OperationScope operation(this);
    if (auto access = mutationAccess(); !access) return access;
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (!hoverSimulated_) return {};
    hoverSimulated_ = false;
    hoverSet(std::nullopt);
    tooltipHover({});
    return {};
}
Query<bool> TooltipHandle::visible() const {
    return detail::UiState::operate(*this, [&]() -> Query<bool> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        auto it = ui_->tooltips_.find(id_);
        if (it == ui_->tooltips_.end()) return {Status::notFound, u"Tooltip no longer exists", std::nullopt};
        return {Status::ok, {}, it->second.visible && (ui_->windowActive_ || ui_->rendererFailed_)};
    }, detail::UiState::uiGone);
}
std::optional<std::string_view> detail::UiState::dialogFor(std::string_view id) const {
    for (const auto& [key, dialog] : dialogs_)
        if (std::find(dialog.members.begin(), dialog.members.end(), id) != dialog.members.end()) return key;
    return std::nullopt;
}
bool detail::UiState::dialogMember(std::string_view id) const {
    return dialogFor(id).has_value();
}
DialogHandle detail::UiState::addDialog(std::string id, std::vector<ComponentHandle> members, ComponentHandle initial, ButtonHandle fallback, std::function<void(bool)> result, std::optional<LabelHandle> name) {
    auto first = layoutId(initial), backup = layoutId(fallback);
    if (!first || !find(*first) || removalPending(*first) || !componentType(find(*first)->kind).canFocus())
        throw std::invalid_argument("initial must identify a live focusable component in this UI");
    if (!backup || !find(*backup) || removalPending(*backup))
        throw std::invalid_argument("fallback must identify a live button in this UI");
    if (!result) throw std::invalid_argument("result callback is required");
    if (members.empty()) throw std::invalid_argument("members must contain at least one component");
    std::set<Id> unique;
    for (const auto& member : members) {
        auto item = layoutId(member);
        if (!item || !find(*item) || removalPending(*item) || pageMembers_.contains(*item) || dialogMember(*item) || !unique.insert(*item).second)
            throw std::invalid_argument("members must be distinct live components in this UI and belong to no page or dialog");
    }
    if (!unique.contains(*first)) throw std::invalid_argument("initial must be a dialog member");
    if (unique.contains(*backup)) throw std::invalid_argument("fallback must be outside the dialog members");
    auto nameId = name ? layoutId(*name) : std::optional<Id>{};
    if (name && (!nameId || !unique.contains(*nameId))) throw std::invalid_argument("name must identify a member label");
    OperationScope operation(this);
    DialogState dialog;
    dialog.members.assign(unique.begin(), unique.end());
    dialog.initial = *first; dialog.fallback = *backup; dialog.result = std::move(result); dialog.configured = true;
    if (nameId) dialog.nameLabel = *nameId;
    for (const auto& member : dialog.members) const_cast<Component*>(find(member))->page = "dialog";
    dialogs_.emplace(id, std::move(dialog));
    return DialogHandle(this, lifetime_, std::move(id));
}
Result detail::UiState::openDialog(const Id& id, const ComponentHandle* opener) {
    OperationScope operation(this);
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    auto it = dialogs_.find(id);
    if (it == dialogs_.end()) return {Status::notFound, u"Dialog not found"};
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    auto& dialog = it->second;
    if (modal_ || dialogTransitioning_) return {Status::busy, u"Dialog already open or transitioning"};
    Id source = focus_;
    if (opener) {
        auto selected = layoutId(*opener);
        if (!selected) return {Status::notFound, u"Invalid opener"};
        if (auto r = available(*selected); !r) return r;
        source = *selected;
    }
    if (source.empty()) source = dialog.fallback;
    const auto* initial = find(dialog.initial);
    if (!initial || !initial->enabled) return {Status::disabled, u"Initial focus is unavailable"};
    dialog.transitioning = true; dialogTransitioning_ = true;
    struct Guard { bool& local; bool& global; ~Guard() { local = false; global = false; } } guard{dialog.transitioning, dialogTransitioning_};
    dialog.opener = source;
    if (auto r = moveFocus(dialog.initial); !r) return r;
    activeDialog_ = id;
    modal(true);
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::settleDialog(const Id& id, bool confirmed) {
    OperationScope operation(this);
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    auto it = dialogs_.find(id);
    if (it == dialogs_.end()) return {Status::notFound, u"Dialog not found"};
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    auto& dialog = it->second;
    if (!modal_ || activeDialog_ != id) return {Status::hidden, u"Dialog is not open"};
    if (dialogTransitioning_) return {Status::busy, u"Dialog is transitioning"};
    dialog.transitioning = true; dialogTransitioning_ = true;
    struct Guard { bool& local; bool& global; ~Guard() { local = false; global = false; } } guard{dialog.transitioning, dialogTransitioning_};
    modal(false); activeDialog_.clear();
    auto source = std::exchange(dialog.opener, {});
    auto target = find(source);
    if (!target || !focusable(*target)) target = find(dialog.fallback);
    if (target && focusable(*target)) moveFocus(target->id); else moveFocus({});
    // The transition flags cover the whole operation (guard above), so the call raises none of its own.
    if (!callApplication(Stop{"settleDialog: result callback"}, std::array<bool*, 0>{}, [&] { dialog.result(confirmed); }))
        return {Status::failed, u"Dialog result failed"};
    if (invalidate_) invalidate_();
    return {};
}
Result DialogHandle::open(ComponentHandle opener) const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->openDialog(id_, &opener); }, detail::UiState::uiGone);
}
Result DialogHandle::open() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->openDialog(id_, nullptr); }, detail::UiState::uiGone);
}
Result DialogHandle::settle(bool confirmed) const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->settleDialog(id_, confirmed); }, detail::UiState::uiGone);
}
Query<bool> DialogHandle::isOpen() const {
    return detail::UiState::operate(*this, [&]() -> Query<bool> {
        auto it = ui_->dialogs_.find(id_);
        if (it == ui_->dialogs_.end()) return {Status::notFound, u"Dialog not found", std::nullopt};
        if (auto r = ui_->configurationAccess(it->second.initial, true); !r) return {r.status, r.message, std::nullopt};
        return {Status::ok, {}, ui_->modal_ && ui_->activeDialog_ == id_};
    }, detail::UiState::uiGone);
}
Result detail::UiState::activateTab(const Id& id, OptionValue page, std::string_view usageOperation) {
    std::size_t next = 0;
    OperationScope operation(this, !usageOperation.empty());
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto r = availableOption(id, page); !r) return r;
        auto& t = tabs_.at(id);
        if (t.switching) return {Status::busy, u"Page change is already in progress"};
        auto it = std::find_if(t.pages.begin(), t.pages.end(), [&](const auto& p) { return p.value == page; });
        if (it == t.pages.end())
            return usageOperation.empty() ? Result{Status::invalidValue, u"Unknown page"}
                                          : rejectUsage(usageOperation, u"Unknown page", id);
        if (!it->enabled) return {Status::disabled, u"Page is disabled"};
        next = static_cast<std::size_t>(it - t.pages.begin());
        return {};
    }); !result) return result;
    auto& t = tabs_.at(id);
    t.switching = true;
    struct SwitchingGuard { bool& flag; ~SwitchingGuard() { flag = false; } } guard{t.switching};
    if (next == t.active) { t.candidate = next; return {}; }
    // Finish an edit while its page is still admitted.
    if (auto member = pageMembers_.find(focus_); member != pageMembers_.end() && member->second.first == id && member->second.second == t.active)
        if (auto r = moveFocus(id); !r) return r;
    closePopup();
    closeMenu();
    auto old = t.pages[t.active].value;
    t.active = t.candidate = next;
    refreshTooltips();
    if (t.changed && !callApplication(Stop{"activateTab: notify"}, std::array<bool*, 0>{}, [&] { t.changed(old, page); }))
        return {Status::failed, u"Page change notification failed"};
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::focusError(const Id& id) {
    OperationScope operation(this);
    if (auto member = pageMembers_.find(id); member != pageMembers_.end()) {
        auto& tabs = tabs_.at(member->second.first);
        auto page = tabs.pages[member->second.second].value;
        if (auto result = activateTab(member->second.first, page); !result) return result;
    }
    return focus(id);
}
Result detail::UiState::focusPage(const Id& id, OptionValue page, std::string_view usageOperation) {
    std::size_t index = 0;
    OperationScope operation(usageOperation.empty() ? nullptr : this, true);
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto r = availableOption(id, page); !r) return r;
        auto& t = tabs_.at(id);
        const auto target = std::find_if(t.pages.begin(), t.pages.end(), [&](const auto& item) { return item.value == page; });
        if (target == t.pages.end())
            return usageOperation.empty() ? Result{Status::notFound, {}}
                                          : rejectUsage(usageOperation, u"Unknown page", id);
        if (!target->enabled) return {Status::disabled, {}};
        index = static_cast<std::size_t>(target - t.pages.begin());
        return {};
    }); !result) return result;
    auto& t = tabs_.at(id);
    if (auto r = focus(id); !r) return r;
    // Blur callbacks can change page admission while focus moves.
    if (auto r = availableOption(id, page); !r) return r;
    if (!t.pages[index].enabled) return {Status::disabled, {}};
    t.candidate = index;
    if (revealRequested_) revealRequested_(id);
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::addPageMember(const Id& id, OptionValue page, ComponentHandle component) {
    OperationScope operation(this, true);
    std::optional<Id> member;
    std::size_t index = 0;
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        member = layoutId(component);
        if (!member || !find(*member) || removalPending(*member) || pageMembers_.contains(*member) ||
            dialogMember(*member))
            return rejectUsage("addMember", u"The member must be live in this UI and belong to no page or dialog", id);
        const auto& pages = tabs_.at(id).pages;
        auto it = std::find_if(pages.begin(), pages.end(), [&](const auto& p) { return p.value == page; });
        if (it == pages.end()) return rejectUsage("addMember", u"Unknown page", id);
        index = static_cast<std::size_t>(it - pages.begin());
        return {};
    }); !result) return result;
    auto& t = tabs_.at(id);
    t.pages[index].members.push_back(std::move(component));
    pageMembers_.emplace(*member, std::make_pair(id, index));
    if (invalidate_) invalidate_();
    return {};
}
// Tabs and a navigation list are one component inside (#94): both handles run these operations, and differ only in the
// names of activate / select and active / selected.
Result detail::UiState::enablePage(const Id& id, const OptionValue& page, bool enabled) {
    OperationScope operation(this, true);
    std::size_t index = 0;
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        const auto& t = tabs_.at(id);
        auto it = std::find_if(t.pages.begin(), t.pages.end(), [&](const auto& p) { return p.value == page; });
        if (it == t.pages.end()) return rejectUsage("enablePage", u"Unknown page", id);
        index = static_cast<std::size_t>(it - t.pages.begin());
        if (!enabled && index == t.active) return rejectUsage("enablePage", u"Active page cannot be disabled", id);
        return {};
    }); !result) return result;
    auto& t = tabs_.at(id);
    t.pages[index].enabled = enabled;
    if (!enabled && index == t.candidate) t.candidate = t.active;
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::onPageChange(const Id& id, std::function<void(OptionValue, OptionValue)> callback) {
    if (auto r = configurationAccess(id); !r) return r;
    tabs_.at(id).changed = std::move(callback);
    return {};
}
Query<OptionValue> detail::UiState::activePage(const Id& id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    const auto& t = tabs_.at(id);
    return {Status::ok, {}, t.pages[t.active].value};
}
Result TabsHandle::activate(OptionValue page) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->activateTab(id_, std::move(page), "TabsHandle::activate"); });
}
Result TabsHandle::addMember(OptionValue page, ComponentHandle component) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->addPageMember(id_, std::move(page), std::move(component)); });
}
Result TabsHandle::focus() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->focus(id_); });
}
Result TabsHandle::focus(OptionValue page) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->focusPage(id_, std::move(page), "TabsHandle::focus"); });
}
Result TabsHandle::enablePage(OptionValue page, bool enabled) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->enablePage(id_, page, enabled); });
}
Result TabsHandle::onPageChange(std::function<void(OptionValue, OptionValue)> callback) const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->onPageChange(id_, std::move(callback)); });
}
Query<ComponentSnapshot> TabsHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<OptionValue> TabsHandle::active() const {
    return detail::UiState::operate(*this, [&]() -> Query<OptionValue> { return ui_->activePage(id_); });
}
Result NavigationListHandle::select(OptionValue page) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->activateTab(id_, std::move(page), "NavigationListHandle::select"); });
}
Result NavigationListHandle::addMember(OptionValue page, ComponentHandle component) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->addPageMember(id_, std::move(page), std::move(component)); });
}
Result NavigationListHandle::focus() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->focus(id_); });
}
Result NavigationListHandle::focus(OptionValue page) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->focusPage(id_, std::move(page), "NavigationListHandle::focus"); });
}
Result NavigationListHandle::enablePage(OptionValue page, bool enabled) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->enablePage(id_, page, enabled); });
}
Result NavigationListHandle::onPageChange(std::function<void(OptionValue, OptionValue)> callback) const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->onPageChange(id_, std::move(callback)); });
}
Query<ComponentSnapshot> NavigationListHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<OptionValue> NavigationListHandle::selected() const {
    return detail::UiState::operate(*this, [&]() -> Query<OptionValue> { return ui_->activePage(id_); });
}
Result LabelHandle::connectSource(std::function<std::u16string()> read) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!read)
                return ui_->rejectUsage("LabelHandle::connectSource", u"A label source requires a reader", id_);
            return {};
        }); !result) return result;
        return ui_->bindText(id_, std::move(read));
    });
}
Result LabelHandle::connectSource(Source<std::u16string> source) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!source.read || !source.subscribe)
                return ui_->rejectUsage("LabelHandle::connectSource", u"A label source requires read and subscribe", id_);
            return {};
        }); !result) return result;
        return ui_->bindText(id_, std::move(source.read), std::move(source.subscribe));
    });
}
Result detail::UiState::writingSupport(const Component& control) {
    if (control.verticalDigits < 0 || control.verticalDigits > maxVerticalDigits)
        return {Status::invalidValue, u"verticalDigits must be between 0 and 3"};
    if (!detail::componentType(control.kind).supportsVerticalWriting() && control.writingMode == WritingMode::vertical)
        return {Status::invalidValue, u"writingMode can be vertical only for labels"};
    return {};
}
Result LabelHandle::setWritingMode(WritingMode mode) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (mode != WritingMode::horizontal && mode != WritingMode::vertical)
                return ui_->rejectUsage("LabelHandle::setWritingMode", u"Unknown writing mode", id_);
            return {};
        }); !result) return result;
        ui_->setLabelWriting(id_, mode, std::nullopt);
        return {};
    });
}
Query<WritingMode> LabelHandle::writingMode() const {
    return detail::UiState::operate(*this, [&]() -> Query<WritingMode> {
        if (auto result = ui_->configurationAccess(id_, true); !result) return {result.status, result.message, std::nullopt};
        return {Status::ok, {}, ui_->find(id_)->writingMode};
    });
}
Result LabelHandle::setVerticalDigits(int digits) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (digits < 0 || digits > maxVerticalDigits)
                return ui_->rejectUsage("LabelHandle::setVerticalDigits", u"verticalDigits must be between 0 and 3", id_);
            return {};
        }); !result) return result;
        ui_->setLabelWriting(id_, std::nullopt, digits);
        return {};
    });
}
Query<int> LabelHandle::verticalDigits() const {
    return detail::UiState::operate(*this, [&]() -> Query<int> {
        if (auto result = ui_->configurationAccess(id_, true); !result) return {result.status, result.message, std::nullopt};
        return {Status::ok, {}, ui_->find(id_)->verticalDigits};
    });
}
void detail::UiState::setLabelWriting(std::string_view id, std::optional<WritingMode> mode, std::optional<int> digits) {
    OperationScope operation(this);
    auto* control = const_cast<Component*>(find(id));
    if (!control) return;
    bool changed = (mode && *mode != control->writingMode) || (digits && *digits != control->verticalDigits);
    if (mode) control->writingMode = *mode;
    if (digits) control->verticalDigits = *digits;
    if (changed && invalidate_) invalidate_();
}
Result ButtonHandle::focus() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->focus(id_); });
}
Result ButtonHandle::bind(std::function<Result()> action) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        detail::UiState::OperationScope operation(ui_, true);
        if (auto result = operation.beginConfigured(id_, [&]() -> Result {
            if (!action) return ui_->rejectUsage("ButtonHandle::bind", u"An action is required", id_);
            if (ui_->confirmationButtons_.contains(id_)) return ui_->rejectUsage("ButtonHandle::bind", u"Confirmation action cannot be rebound", id_);
            return {};
        }); !result) return result;
        ui_->faultPoint(detail::FaultPoint::buttonBind);
        ui_->bind(id_, std::move(action));
        return {};
    });
}
Result ButtonHandle::enable(bool enabled) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto result = ui_->configurationAccess(id_); !result) return result;
        ui_->enable(id_, enabled);
        return {};
    });
}
Result detail::UiState::removeComponent(const Id& id) {
    return runOperation(id, CallChannel::typed, removeOperation(id));
}
Result ButtonHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}
Result TextFieldHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}
Result LabelHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}
Result CheckboxHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result RadioGroupHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}
Result SliderHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}
Result DrawingAreaHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}

Result ProgressHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}
Result DropdownHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}
Result ListHandle::remove() const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->removeComponent(id_); });
}

Result TextFieldHandle::focus() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->focus(id_); });
}
Result SliderHandle::onBlur(std::function<void()> callback) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto result = ui_->configurationAccess(id_); !result) return result;
        if (callback) ui_->blurCallbacks_.insert_or_assign(id_, std::move(callback));
        else ui_->blurCallbacks_.erase(id_);
        return {};
    });
}
Result TextFieldHandle::onBlur(std::function<void()> callback) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto result = ui_->configurationAccess(id_); !result) return result;
        if (callback) ui_->blurCallbacks_.insert_or_assign(id_, std::move(callback));
        else ui_->blurCallbacks_.erase(id_);
        return {};
    });
}
Result TextFieldHandle::setError(std::u16string message) const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->setError(id_, std::move(message)); });
}
Result TextFieldHandle::enable(bool enabled) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto result = ui_->configurationAccess(id_); !result) return result;
        ui_->enable(id_, enabled);
        return {};
    });
}
Result TextFieldHandle::readOnly(bool isReadOnly) const {
    return detail::UiState::operate(*this, [&]() -> Result {
        if (auto result = ui_->configurationAccess(id_); !result) return result;
        ui_->setReadOnly(id_, isReadOnly);
        return {};
    });
}
Result TextFieldHandle::resetToSource() const {
    return detail::UiState::operateUnscoped(*this, [&] { return ui_->resetToSource(id_, "TextFieldHandle::resetToSource"); });
}
Result detail::UiState::resetToSource(const Id& id, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        const auto it = edits_.find(id);
        constexpr auto message = u"Text source is not connected";
        if (it == edits_.end() || !it->second.connected)
            return usageOperation.empty() ? Result{Status::invalidValue, message} : rejectUsage(usageOperation, message, id);
        return {};
    }); !result) return result;
    auto it = edits_.find(id);
    replaceRich(id, RichText{it->second.sourceValue, it->second.sourceSpans});
    it->second.origin = it->second.sourceValue;
    it->second.originSpans = it->second.sourceSpans;
    return setError(id, u"");
}
Result ButtonHandle::invoke() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->invoke(id_); });
}
Query<bool> ButtonHandle::executing() const { return semanticProperty(describe(), &ComponentSnapshot::executing); }
Result TextFieldHandle::paste(std::u16string_view text) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->paste(id_, text, "TextFieldHandle::paste"); });
}
Result TextFieldHandle::undo() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->undo(id_); });
}
Result TextFieldHandle::redo() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->redo(id_); });
}
Result TextFieldHandle::select(unsigned anchor, unsigned caret) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->select(id_, anchor, caret, true); });
}
Result TextFieldHandle::copy() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->copy(id_); });
}
Result TextFieldHandle::cut() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->cut(id_); });
}
Result detail::UiState::configurationAccess(std::string_view id, bool readOnly) const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (!find(id) || removalPending(id)) return {Status::notFound, u"Component no longer exists"};
    if (rendererFailed_ && !readOnly) return {Status::rendererFailed, u"Renderer failed"};
    return {};
}
// A confirmation group member's value and last written value as its change record; a rich text field's carries its styles.
template <class Handle, class FieldState>
static ConfirmFieldChange pendingChange(const Handle& handle, const FieldState& f) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        if (f.rich) return Change<TextFieldHandle, RichText>{handle, RichText{f.session.text, f.spans}, RichText{f.origin, f.originSpans}};
        return Change<TextFieldHandle>{handle, f.session.text, f.origin};
    } else return typename FieldState::Change{handle, f.value, f.origin};
}
// After the group's write succeeds: the value its change record handed over becomes the member's origin.
template <class FieldState>
static void adoptWritten(FieldState& f, const ConfirmFieldChange& written) {
    if constexpr (std::is_same_v<typename FieldState::Change, Change<TextFieldHandle>>) {
        if (const auto* rich = std::get_if<Change<TextFieldHandle, RichText>>(&written)) {
            f.origin = rich->value.text; f.originSpans = rich->value.spans; return;
        }
    }
    f.origin = std::get<typename FieldState::Change>(written).value;
}
Result detail::UiState::connectConfirmation(ButtonHandle button, std::vector<ConfirmField> fields,
        std::function<ConfirmationResult(const std::vector<ConfirmFieldChange>&)> submit) {
    if (auto access = mutationAccess(); !access) return access;
    OperationScope operation(this, true);
    std::set<Id> members;
    if (auto result = operation.beginValidated(button.id_, [&]() -> Result {
        if (button.ui_ != this || button.lifetime_.expired() || !submit || fields.empty())
            return rejectUsage("Ui::connectConfirmation", u"Provide a live button from this UI, at least one field and a submit callback");
        if (auto r = configurationAccess(button.id_); !r) return r;
        if (actions_.contains(button.id_))
            return rejectUsage("Ui::connectConfirmation", u"Confirmation button already has an action", button.id_);
        members.clear();
        for (const auto& member : fields) {
            bool valid = std::visit([&](const auto& h) {
                if (h.ui_ != this || h.lifetime_.expired() || removalPending(h.id_) || !members.insert(h.id_).second) return false;
                auto& state = fieldsOf<std::decay_t<decltype(h)>>();
                auto it = state.find(h.id_);
                return it != state.end() && it->second.joinable();
            }, member);
            if (!valid) return rejectUsage("Ui::connectConfirmation", u"Confirmation fields must be distinct, connected and ungrouped", button.id_);
        }
        return {};
    }); !result) return result;
    for (const auto& member : fields) std::visit([&](const auto& h) { fieldsOf<std::decay_t<decltype(h)>>().at(h.id_).confirmationMember = true; }, member);
    confirmationButtons_.insert(button.id_);
    confirmationMembers_[button.id_] = {members.begin(), members.end()};
    bind(button.id_, [this, fields = std::move(fields), submit = std::move(submit)] {
        // The action's handles retain identity, while membership can shrink between invocations.
        auto remaining = fields;
        std::erase_if(remaining, [&](const auto& member) {
            return std::visit([&](const auto& h) { return h.lifetime_.expired() || removalPending(h.id_); }, member);
        });
        if (remaining.empty()) return Result{};
        std::vector<ConfirmFieldChange> changes;
        std::vector<bool*> submitting;
        for (const auto& member : remaining) std::visit([&](const auto& h) {
            auto& f = fieldsOf<std::decay_t<decltype(h)>>().at(h.id_);
            changes.push_back(pendingChange(h, f));
            submitting.push_back(&f.submitting);
        }, member);
        const auto answer = callApplication(Stop{"connectConfirmation: submit"}, submitting,
                                            [&] { return submit(changes); });
        if (!answer || stopped()) return Result{Status::failed, {}};
        const ConfirmationResult& outcome = *answer;
        if (outcome.result) for (std::size_t i = 0; i < remaining.size(); ++i) std::visit([&](const auto& h) {
            adoptWritten(fieldsOf<std::decay_t<decltype(h)>>().at(h.id_), changes[i]); setError(h.id_, u"");
        }, remaining[i]);
        if (!outcome.result) {
            std::optional<std::size_t> first;
            for (const auto& error : outcome.errors) {
                auto id = std::visit([&](const auto& h) { return layoutId(ComponentHandle{h}); }, error.field);
                if (!id) continue;
                for (std::size_t i = 0; i < remaining.size(); ++i) {
                    auto fieldId = std::visit([&](const auto& h) { return h.id_; }, remaining[i]);
                    if (fieldId == *id) { setError(*id, error.message); if (!error.message.empty() && (!first || i < *first)) first = i; break; }
                }
            }
            if (first) std::visit([&](const auto& h) { focusError(h.id_); }, remaining[*first]);
        }
        auto notification = notify(); return notification ? outcome.result : notification;
    }, StopReasonKind::internalError);
    return {};
}
Result TextFieldHandle::connectImmediate(std::function<Result(const Change<TextFieldHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (ui_->isRich(id_)) return {Status::notSupported, u"A rich field connects with connect_rich_immediate"};
        return ui_->connectWrite(id_, std::move(write), true);
    });
}
Result TextFieldHandle::connectConfirmed(std::function<Result(const Change<TextFieldHandle>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (ui_->isRich(id_)) return {Status::notSupported, u"A rich field connects with connect_rich_confirmed"};
        return ui_->connectWrite(id_, std::move(write), false);
    });
}
Result TextFieldHandle::connectRichImmediate(std::function<Result(const Change<TextFieldHandle, RichText>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->connectRichWrite(id_, std::move(write), true); });
}
Result TextFieldHandle::connectRichConfirmed(std::function<Result(const Change<TextFieldHandle, RichText>&)> write) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->connectRichWrite(id_, std::move(write), false); });
}
Result detail::UiState::connectRichWrite(const Id& id, std::function<Result(const Change<TextFieldHandle, RichText>&)> write, bool immediate) {
    if (auto result = configurationAccess(id); !result) return result;
    auto it = edits_.find(id);
    if (it == edits_.end() || !it->second.rich) return {Status::notSupported, u"Not a rich text field"};
    if (!write) return rejectUsage(immediate ? "TextFieldHandle::connectRichImmediate" : "TextFieldHandle::connectRichConfirmed",
                                   u"A write callback is required", id);
    return connectFieldWrite(id, it->second, TextWrite{std::move(write)}, immediate);
}
Result detail::UiState::connectWrite(const Id& id, std::function<Result(const Change<TextFieldHandle>&)> write, bool immediate) {
    if (auto result = configurationAccess(id); !result) return result;
    auto it = edits_.find(id);
    if (it == edits_.end()) return {Status::invalidValue, u"Write needs an ungrouped connected source"};
    return it->second.connectWrite(*this, id, TextWrite{std::move(write)}, immediate);
}
Result TextFieldHandle::confirm() const {
    return detail::UiState::operateUnscoped(*this, [&] {
        return detail::UiState::TextConnection::confirm(*ui_, *this, "TextFieldHandle::confirm");
    });
}
Result detail::UiState::confirm(const Id& id, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto access = available(id); !access) return access;
        const auto it = edits_.find(id);
        constexpr auto message = u"No confirmed write is connected";
        if (it == edits_.end() || !it->second.confirmed)
            return usageOperation.empty() ? Result{Status::invalidValue, message} : rejectUsage(usageOperation, message, id);
        if (it->second.submitting || it->second.session.composing || dispatching_ || invoking_)
            return {Status::busy, u"Operation is already executing"};
        return {};
    }); !result) return result;
    auto& field = edits_.at(id);
    return submitField(id, field, field.confirmed, true);
}
Result TextFieldHandle::connectSource(Source<std::u16string> source) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (ui_->isRich(id_)) return {Status::notSupported, u"A rich field connects with connect_rich_source"};
        return ui_->connectSource(id_, std::move(source));
    });
}
Result TextFieldHandle::connectRichSource(Source<RichText> source) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        if (auto result = ui_->configurationAccess(id_); !result) return result;
        if (!ui_->isRich(id_)) return {Status::notSupported, u"Not a rich text field"};
        return ui_->connectSource(id_, std::move(source));
    });
}
Result detail::UiState::connectSource(const Id& id, TextFieldSource source) {
    OperationScope operation(this, true);
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        if (!edits_.contains(id)) return {Status::notFound, u"Component no longer exists"};
        if (std::visit([](const auto& s) { return s.read && s.subscribe; }, source)) return {};
        if (std::holds_alternative<Source<RichText>>(source))
            return rejectUsage("TextFieldHandle::connectRichSource", u"A rich text source requires read and subscribe", id);
        return rejectUsage("TextFieldHandle::connectSource", u"A text source requires read and subscribe", id);
    }); !result) return result;
    auto& field = edits_.at(id);
    if (auto* plain = std::get_if<Source<std::u16string>>(&source)) return field.connect(*this, id, std::move(*plain));
    auto changed = sourceNotification(componentLifetime(id), id, &UiState::richSourceChanged);
    if (auto r = replaceSource(field.richSource, field.disconnect, std::move(std::get<Source<RichText>>(source)),
                                [&](const auto& next) { return next.subscribe(changed); }); !r)
        return r;
    field.connected = false;
    richSourceChanged(id);
    return stopped() ? Result{Status::failed, u"Source read failed"} : Result{};
}
// Only a value in normal form (or one that normalizes) is adopted.
void detail::UiState::richSourceChanged(const Id& id) {
    OperationScope operation(this);
    auto it = edits_.find(id);
    if (it == edits_.end() || !it->second.richSource.read) return;
    auto& field = it->second;
    auto read = readSource(field.richSource.read, "sourceChanged: rich read");
    if (!read) return;
    auto normalized = normalizeRichValue(std::move(*read), find(id)->maxLength);
    if (!normalized) return;
    RichText latest = std::move(*normalized.get());
    const bool clean = !field.connected || sourceMatches(field);
    field.sourceValue = latest.text;
    field.sourceSpans = latest.spans;
    field.connected = true;
    if (clean && !field.submitting && !field.session.composing) {
        field.origin = latest.text;
        field.originSpans = latest.spans;
        replaceRich(id, std::move(latest));
    }
    if (invalidate_) invalidate_();
}
Query<bool> TextFieldHandle::sourceConflict() const { return semanticProperty(describe(), &ComponentSnapshot::sourceConflict); }
Result TextFieldHandle::useLatest() const {
    return detail::UiState::operateUnscoped(*this, [&] {
        return detail::UiState::TextConnection::useLatest(*ui_, *this, "TextFieldHandle::useLatest");
    });
}
Result detail::UiState::useLatest(const Id& id, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        const auto it = edits_.find(id);
        constexpr auto message = u"Text source is not connected";
        if (it == edits_.end() || !it->second.connected)
            return usageOperation.empty() ? Result{Status::invalidValue, message} : rejectUsage(usageOperation, message, id);
        return {};
    }); !result) return result;
    auto it = edits_.find(id);
    auto latest = it->second.sourceValue;
    auto latestSpans = it->second.sourceSpans;
    const bool wasSubmitting = it->second.submitting;
    it->second.submitting = true;
    auto result = it->second.rich ? setRichValue(id, RichText{latest, latestSpans}) : setValue(id, latest);
    it->second.submitting = wasSubmitting;
    if (result) {
        it->second.origin = std::move(latest);
        it->second.originSpans = std::move(latestSpans);
        setError(id, u"");
    }
    return result;
}
Result TextFieldHandle::setValue(std::u16string value) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        return ui_->setValue(id_, std::move(value), "TextFieldHandle::setValue");
    });
}
Result TextFieldHandle::setRichValue(RichText value) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setRichValue(id_, std::move(value)); });
}
Query<RichText> TextFieldHandle::richValue() const {
    return detail::UiState::operate(*this, [&]() -> Query<RichText> { return ui_->richValue(id_); });
}
Result TextFieldHandle::setStyle(unsigned begin, unsigned end, StyleChange change) const {
    return detail::UiState::operateUnscoped(*this, [&] { return ui_->setStyle(id_, begin, end, change, "TextFieldHandle::setStyle"); });
}
Result TextFieldHandle::toggleStyle(StyleAttribute attribute) const {
    return detail::UiState::operateUnscoped(*this, [&] { return ui_->toggleStyle(id_, attribute, "TextFieldHandle::toggleStyle"); });
}
Result TextFieldHandle::applyStyle(StyleChange change) const {
    return detail::UiState::operateUnscoped(*this, [&] { return ui_->applyStyle(id_, change, "TextFieldHandle::applyStyle"); });
}
Query<TextStyle> TextFieldHandle::typingStyle() const {
    return detail::UiState::operate(*this, [&]() -> Query<TextStyle> { return ui_->typingStyle(id_); });
}
Result TextFieldHandle::setTypingStyle(TextStyle style) const {
    return detail::UiState::operateUnscoped(*this, [&] { return ui_->setTypingStyle(id_, std::move(style), "TextFieldHandle::setTypingStyle"); });
}
Result TextFieldHandle::setColors(std::vector<NamedColor> colors) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setColors(id_, std::move(colors)); });
}
Query<std::vector<NamedColor>> TextFieldHandle::colors() const {
    return detail::UiState::operate(*this, [&]() -> Query<std::vector<NamedColor>> { return ui_->colors(id_); });
}
Query<ComponentSnapshot> TextFieldHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Result TextFieldHandle::setVisibleLines(unsigned lines) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setVisibleLines(id_, lines); });
}
Query<unsigned> TextFieldHandle::visibleLines() const {
    return detail::UiState::operate(*this, [&]() -> Query<unsigned> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        const auto* control = ui_->find(id_);
        if (!control->multiline) return {Status::notSupported, u"Not a multi-line field", std::nullopt};
        return {Status::ok, {}, control->visibleLines};
    });
}
Result TextFieldHandle::setScrollLine(unsigned firstVisibleLine) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setScrollLine(id_, firstVisibleLine, true); });
}
Query<unsigned> TextFieldHandle::scrollLine() const {
    return detail::UiState::operate(*this, [&]() -> Query<unsigned> { return ui_->scrollLine(id_); });
}
Result TextFieldHandle::setWordSegmentation(WordSegmentation mode) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setWordSegmentation(id_, mode); });
}
Query<WordSegmentation> TextFieldHandle::wordSegmentation() const {
    return detail::UiState::operate(*this, [&]() -> Query<WordSegmentation> { return ui_->wordSegmentation(id_); });
}
Query<WordSegmentation> TextFieldHandle::wordSegmentationInUse() const {
    return detail::UiState::operate(*this, [&]() -> Query<WordSegmentation> { return ui_->wordSegmentationInUse(id_); });
}
Query<TextSpan> TextFieldHandle::wordAt(unsigned offset) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Query<TextSpan> {
        return ui_->wordAt(id_, offset, "TextFieldHandle::wordAt");
    });
}
Query<TextSpan> TextFieldHandle::paragraphAt(unsigned offset) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Query<TextSpan> {
        return ui_->paragraphAt(id_, offset, "TextFieldHandle::paragraphAt");
    });
}
Query<unsigned> TextFieldHandle::nextWordStop(unsigned offset) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Query<unsigned> {
        return ui_->wordStop(id_, offset, true, "TextFieldHandle::nextWordStop");
    });
}
Query<unsigned> TextFieldHandle::previousWordStop(unsigned offset) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Query<unsigned> {
        return ui_->wordStop(id_, offset, false, "TextFieldHandle::previousWordStop");
    });
}
Result TextFieldHandle::selectWord(unsigned offset) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        return ui_->selectUnit(id_, offset, detail::UiState::Field::UnitDrag::Unit::word, false, "TextFieldHandle::selectWord");
    });
}
Result TextFieldHandle::selectParagraph(unsigned offset) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        return ui_->selectUnit(id_, offset, detail::UiState::Field::UnitDrag::Unit::paragraph, false, "TextFieldHandle::selectParagraph");
    });
}
Result TextFieldHandle::doubleClick(unsigned offset) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        return ui_->selectUnit(id_, offset, detail::UiState::Field::UnitDrag::Unit::word, true, "TextFieldHandle::doubleClick");
    });
}
Result TextFieldHandle::tripleClick(unsigned offset) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result {
        return ui_->selectUnit(id_, offset, detail::UiState::Field::UnitDrag::Unit::paragraph, true, "TextFieldHandle::tripleClick");
    });
}
Result detail::UiState::setVisibleLines(std::string_view id, unsigned lines) {
    OperationScope operation(this, true);
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        const auto* control = find(id);
        if (!control->multiline) return {Status::notSupported, u"Not a multi-line field"};
        if (lines < 1 || lines > maxVisibleLines)
            return rejectUsage("setVisibleLines", u"visibleLines must be between 1 and 1000", id);
        return {};
    }); !result) return result;
    auto* control = const_cast<Component*>(find(id));
    control->visibleLines = lines;
    auto& m = edits_.find(id)->second.multi;
    if (m.placed) {  // keep the position valid for the new page size until the next arrange settles it
        m.view.visible = lines;
        const auto count = static_cast<unsigned>(m.view.lines.size());
        scrollLinesTo(id, std::min(m.first, count > lines ? count - lines : 0));
    }
    if (invalidate_) invalidate_();
    return {};
}
// Text flow (#80): owner configuration shared by the typed handles and the semantic verbs.
Result detail::UiState::setTextAlign(std::string_view id, TextAlign align) {
    OperationScope operation(this, true);
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        const auto* control = find(id);
        if (!supportsTextFlow(control->kind)) return {Status::notSupported, u"Only labels and text fields align their text"};
        if (!validTextAlign(align)) return rejectUsage("setTextAlign", u"Unknown text alignment", id);
        if (!admitsTextAlign(control->kind, align)) return rejectUsage("setTextAlign", u"Only a label can distribute its text", id);
        return {};
    }); !result) return result;
    auto* control = const_cast<Component*>(find(id));
    control->textAlign = align;
    ++layoutRevision_;
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::setJustifyMethod(std::string_view id, JustifyMethod method) {
    OperationScope operation(this, true);
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        const auto* control = find(id);
        if (!supportsTextFlow(control->kind)) return {Status::notSupported, u"Only labels and text fields justify their text"};
        if (!validJustifyMethod(method)) return rejectUsage("setJustifyMethod", u"Unknown justification method", id);
        return {};
    }); !result) return result;
    auto* control = const_cast<Component*>(find(id));
    control->justifyMethod = method;
    ++layoutRevision_;
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::setLineSpacing(std::string_view id, double multiple) {
    OperationScope operation(this, true);
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto r = configurationAccess(id); !r) return r;
        const auto* control = find(id);
        if (!supportsTextFlow(control->kind)) return {Status::notSupported, u"Only labels and text fields have line spacing"};
        if (!validLineSpacing(multiple))
            return rejectUsage("setLineSpacing", u"Line spacing is 1.0 to 3.0 times the line height", id);
        return {};
    }); !result) return result;
    auto* control = const_cast<Component*>(find(id));
    control->lineSpacing = multiple;
    ++layoutRevision_;
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::setParagraphSpacing(std::string_view id, int dip) {
    OperationScope operation(this, true);
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        const auto* control = find(id);
        if (!supportsTextFlow(control->kind)) return {Status::notSupported, u"Only labels and text fields have paragraph spacing"};
        if (!validParagraphSpacing(dip)) return rejectUsage("setParagraphSpacing", u"Paragraph spacing is 0 to 48 DIP", id);
        return {};
    }); !result) return result;
    auto* control = const_cast<Component*>(find(id));
    control->paragraphSpacing = dip;
    ++layoutRevision_;
    if (invalidate_) invalidate_();
    return {};
}
// Text flow (#80, #84): one implementation for the text field and the label (#94). The setters run the UiState operations
// above, the getters read the handle's own description; both handles declare the same eight operations.
Result TextFieldHandle::setTextAlign(TextAlign align) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setTextAlign(id_, align); });
}
Query<TextAlign> TextFieldHandle::textAlign() const { return semanticProperty(describe(), &ComponentSnapshot::textAlign); }
Result TextFieldHandle::setJustifyMethod(JustifyMethod method) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setJustifyMethod(id_, method); });
}
Query<JustifyMethod> TextFieldHandle::justifyMethod() const { return semanticProperty(describe(), &ComponentSnapshot::justifyMethod); }
Result TextFieldHandle::setLineSpacing(double multiple) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setLineSpacing(id_, multiple); });
}
Query<double> TextFieldHandle::lineSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::lineSpacing); }
Result TextFieldHandle::setParagraphSpacing(int dip) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setParagraphSpacing(id_, dip); });
}
Query<int> TextFieldHandle::paragraphSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::paragraphSpacing); }
Result LabelHandle::setTextAlign(TextAlign align) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setTextAlign(id_, align); });
}
Query<TextAlign> LabelHandle::textAlign() const { return semanticProperty(describe(), &ComponentSnapshot::textAlign); }
Result LabelHandle::setJustifyMethod(JustifyMethod method) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setJustifyMethod(id_, method); });
}
Query<JustifyMethod> LabelHandle::justifyMethod() const { return semanticProperty(describe(), &ComponentSnapshot::justifyMethod); }
Result LabelHandle::setLineSpacing(double multiple) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setLineSpacing(id_, multiple); });
}
Query<double> LabelHandle::lineSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::lineSpacing); }
Result LabelHandle::setParagraphSpacing(int dip) const {
    return detail::UiState::operateUnscoped(*this, [&]() -> Result { return ui_->setParagraphSpacing(id_, dip); });
}
Query<int> LabelHandle::paragraphSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::paragraphSpacing); }
Result detail::UiState::setScrollLine(std::string_view id, unsigned first, bool reportUsage) {
    OperationScope operation(this, reportUsage);
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto r = available(id); !r) return r;
        if (!find(id)->multiline) return {Status::notSupported, u"Not a multi-line field"};
        const auto& m = edits_.find(id)->second.multi;
        const auto count = static_cast<unsigned>(m.view.lines.size());
        if (!m.placed || first <= (count > m.view.visible ? count - m.view.visible : 0)) return {};
        if (reportUsage) return rejectUsage("TextFieldHandle::setScrollLine", u"firstVisibleLine is past the last scroll position", id);
        return {Status::invalidValue, u"No such scroll position"};
    }); !result) return result;
    auto& m = edits_.find(id)->second.multi;
    if (!m.placed) { m.pendingFirst = first; if (invalidate_) invalidate_(); return {}; }  // clamped by the first arrange
    scrollLinesTo(id, first);
    return {};
}
Query<unsigned> detail::UiState::scrollLine(std::string_view id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    if (!find(id)->multiline) return {Status::notSupported, u"Not a multi-line field", std::nullopt};
    const auto& m = edits_.find(id)->second.multi;
    return {Status::ok, {}, m.pendingFirst.value_or(m.first)};
}
Query<std::u16string> TextFieldHandle::draft() const { return semanticProperty(describe(), &ComponentSnapshot::value); }
Query<ComponentSnapshot> ButtonHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<ComponentSnapshot> LabelHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
// What every component handle's describe() answers once its lifetime has been checked.
Query<ComponentSnapshot> detail::UiState::handleDescribe(std::string_view id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    return {Status::ok, {}, describe(id)};
}
std::optional<ComponentSnapshot> detail::UiState::describe(std::string_view id) const {
    const auto* control = find(id);
    if (!control) return std::nullopt;
    ComponentSnapshot s;
    s.id = control->id; s.kind = control->kind; s.target = control->target; s.labelKind = control->labelKind;
    s.enabled = control->enabled; s.readOnly = control->readOnly;
    // The arranged, clipped bounds include attached label lines as well as standalone components.
    // Both public snapshots use this one record; visibility_ remains the host's tooltip eligibility record.
    s.visible = semanticBounds_.contains(control->id) && available(id, true).status != Status::hidden;
    auto textScroll = textScrolls_.find(id);
    s.focusable = bool(available(id, true)) && (componentType(control->kind).canFocus() || (textScroll != textScrolls_.end() && textScroll->second.maximum > 0));
    // An open context menu owns keyboard input; focus_ only remembers its component for restoration.
    s.focused = focus_ == control->id && !menu_;
    s.executing = executing_ == control->id;
    s.name = control->label; s.value = text(id);
    s.textAlign = control->textAlign; s.justifyMethod = control->justifyMethod; s.lineSpacing = control->lineSpacing; s.paragraphSpacing = control->paragraphSpacing;
    if (auto it = errors_.find(id); it != errors_.end()) s.error = it->second;
    s.invalid = !s.error.empty();
    for (const auto& other : controls_) {
        if (other.target != id || removalPending(other.id)) continue;
        s.labels.push_back(other.id);
        if (other.labelKind == LabelKind::name) s.name = text(other.id);
        else if (other.labelKind == LabelKind::description) s.description = text(other.id);
    }
    if (auto tip = tooltips_.find(id); tip != tooltips_.end()) {
        if (!s.description.empty()) s.description += u"\n";
        s.description += tip->second.text;
    }
    componentType(control->kind).describe(*this, *control, s);
    s.verbs = snapshotVerbs(*control, s);
    return s;
}
std::vector<Verb> detail::UiState::snapshotVerbs(const Component& control, const ComponentSnapshot& s, bool item) const {
    std::vector<Verb> verbs;
    if (!s.enabled || available(control.id, true).status == Status::hidden || (modal_ && control.page != "dialog")) return verbs;
    const auto& type = componentType(control.kind);
    std::vector<Admission> admissions;
    if (s.focusable && !rendererFailed_) {
        admissions.push_back(Admission::focus);
        type.describeAdmissions(*this, control, s, admissions);
    }
    type.verbs({*this, control, s, admissions, item}, verbs);
    if (!item && type.confirmPending(*this, control) && !s.readOnly) verbs.push_back(Verb::confirm);
    return verbs;
}
std::u16string detail::UiState::text(std::string_view id) const {
    const auto* control = find(id);
    if (!control) return {};
    if (auto shown = componentType(control->kind).displayText(*this, *control)) return *shown;
    return control->value;
}
Result detail::UiState::bindText(std::string_view id, std::function<std::u16string()> provider,
                                  decltype(Source<std::u16string>::subscribe) subscribe) {
    OperationScope operation(this);
    const auto* control = find(id);
    if (!control || !componentType(control->kind).acceptsTextProvider() || !provider) throw std::invalid_argument("Text binding requires a label and a provider");
    auto [entry, added] = providers_.try_emplace(control->id);
    auto& bound = entry->second;
    if (subscribe) {
        auto changed = sourceNotification(componentLifetime(control->id), control->id);
        auto result = replaceSource(bound.read, bound.disconnect, std::move(provider), [&](const auto&) { return subscribe(changed); });
        if (added && !bound.read) providers_.erase(entry);  // a first binding whose subscribe threw leaves the label unbound
        return result;
    }
    bound.read = std::move(provider);
    if (auto disconnect = std::exchange(bound.disconnect, {});
        disconnect && !callApplication(Stop{"bindText: unsubscribe"}, std::array<bool*, 0>{}, disconnect))
        return {Status::failed, u"Unsubscription failed"};
    return {};
}
const detail::Component* detail::UiState::find(std::string_view id) const {
    auto it = std::find_if(controls_.begin(), controls_.end(), [&](const auto& control) { return control.id == id; });
    return it == controls_.end() ? nullptr : &*it;
}
EditSession* detail::UiState::edit(std::string_view id) {
    OperationScope operation(this);
    auto it = edits_.find(id); return it == edits_.end() ? nullptr : &it->second.session;
}
Result detail::UiState::available(std::string_view id, bool ignoreRendererFailure) const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    auto control = find(id);
    if (!control || removalPending(id)) return {Status::notFound, u"Component no longer exists"};
    if (rendererFailed_ && !ignoreRendererFailure) return {Status::rendererFailed, u"Renderer failed"};
    if (auto member = pageMembers_.find(id); member != pageMembers_.end() && tabs_.at(member->second.first).active != member->second.second)
        return {Status::hidden, u"Page is hidden"};
    if (control->page == "dialog" && (!modal_ || (dialogMember(id) && (activeDialog_.empty() || std::find(dialogs_.at(activeDialog_).members.begin(), dialogs_.at(activeDialog_).members.end(), id) == dialogs_.at(activeDialog_).members.end())))) return {Status::hidden, u"Dialog is closed"};
    if (!control->enabled) return {Status::disabled, u"Action is disabled"};
    if (modal_ && control->page != "dialog") return {Status::blockedByModal, u"Close the dialog first"};
    return {};
}
Result detail::UiState::availableOption(std::string_view id, const OptionValue& value) const {
    auto result = available(id);
    if (result.status == Status::blockedByModal) {
        auto snapshot = describe(id);
        if (snapshot) {
            auto option = std::find_if(snapshot->items.begin(), snapshot->items.end(), [&](const auto& o) { return o.value == value; });
            if (option != snapshot->items.end() && !option->enabled) return {Status::disabled, {}};
        }
    }
    return result;
}
Result detail::UiState::setValue(std::string_view id, std::u16string value, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    Field* field = nullptr;
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto access = writable(id, field, usageOperation); !access) return access;
        if (field->session.text == value && field->spans.empty()) return {};
        return validateTextValue(id, value, usageOperation);
    }); !result) return result;
    if (field->session.text == value && field->spans.empty()) return {};
    const auto end = static_cast<unsigned>(field->session.text.size());
    // On a rich field the new text is unstyled: the inserted spans are empty, not the typing style.
    static const std::vector<StyleSpan> unstyled;
    // Undo selects the replaced value. Leave the actual selection alone until validation succeeds.
    const auto length = static_cast<unsigned>(value.size());
    return commitReplacement(id, *field, 0, end, length, std::move(value), field->rich ? &unstyled : nullptr, Selection{0, end});
}
Result detail::UiState::writable(std::string_view id, Field*& field, std::string_view usageOperation) {
    if (auto result = available(id); !result) return result;
    auto it = edits_.find(id);
    if (it == edits_.end()) return {Status::invalidValue, u"Component is not a text field"};
    if (find(id)->readOnly) return {Status::readOnly, u"Field is read-only"};
    if (!it->second.writable()) {
        constexpr auto message = u"Connect an explicit write timing before editing";
        return usageOperation.empty() ? Result{Status::invalidValue, message} : rejectUsage(usageOperation, message, id);
    }
    if (it->second.session.composing || dispatching_) return {Status::busy, u"An operation is already in progress"};
    field = &it->second;
    return {};
}
// Every content change funnels through here so history, value mirror and notification agree.
Result detail::UiState::replaceSelection(std::string_view id, Field& field, std::u16string_view insertion) {
    OperationScope operation(this);
    return replaceRange(id, field, field.session.begin(), field.session.end(), insertion, nullptr);
}
Result detail::UiState::replaceRange(std::string_view id, Field& field, unsigned first, unsigned last, std::u16string_view insertion,
                                      const std::vector<StyleSpan>* insertedSpans) {
    OperationScope operation(this);
    auto next = field.session.text;
    next.replace(first, last - first, insertion);
    if (auto valid = validateTextValue(id, next, {}); !valid) return valid;
    return commitReplacement(id, field, first, last, static_cast<unsigned>(insertion.size()), std::move(next), insertedSpans);
}
Result detail::UiState::validateTextValue(std::string_view id, std::u16string_view value, std::string_view usageOperation) {
    const auto& control = *find(id);
    if (validValue(control, value)) return {};
    auto digits = std::to_string(control.maxLength);
    auto message = std::u16string(control.multiline ? u"Enter valid text (up to " : u"Enter valid single-line text (up to ") +
                   std::u16string(digits.begin(), digits.end()) + u" UTF-16 code units)";
    if (!usageOperation.empty()) return rejectUsage(usageOperation, std::move(message), id);
    return {Status::invalidValue, std::move(message)};
}
Result detail::UiState::commitReplacement(std::string_view id, Field& field, unsigned first, unsigned last, unsigned length,
                                          std::u16string next, const std::vector<StyleSpan>* insertedSpans,
                                          std::optional<Selection> undoSelection) {
    auto& session = field.session;
    const auto caret = first + length;
    // Typed or plain-pasted text takes the typing style; inserted spans (a rich paste, a rich value) bring their own.
    std::vector<StyleSpan> nextSpans;
    if (field.rich) {
        nextSpans = detail::spliceSpans(field.spans, first, last - first, length,
                                          insertedSpans ? *insertedSpans : detail::uniformSpans(length, insertionStyle(field, first, last)));
    }
    if (next == session.text && nextSpans == field.spans) { session.select(caret, caret); return {}; }
    field.startDraft(*this);
    field.past.push_back({session.text, undoSelection.value_or(session.selection), field.spans});
    field.future.clear();
    session.text = std::move(next);
    field.spans = std::move(nextSpans);
    field.typing.reset();
    ++session.revision;
    session.select(caret, caret);
    return field.writeDraft(*this, id);
}
// The style of text inserted at [first, last): the temporary typing style while the caret has not moved, else the
// character before (a paragraph's first character takes the one after it; an empty paragraph is plain).
TextStyle detail::UiState::insertionStyle(const Field& field, unsigned first, unsigned last) const {
    if (field.typing && field.typingMoves == field.session.selectionChanges) return *field.typing;
    const auto& text = field.session.text;
    if (first > 0 && text[first - 1] != u'\n') return detail::styleAt(field.spans, first - 1);
    if (last < text.size() && text[last] != u'\n') return detail::styleAt(field.spans, last);
    return {};
}
bool detail::UiState::isRich(std::string_view id) const {
    auto it = edits_.find(id);
    return it != edits_.end() && it->second.rich;
}
Result detail::UiState::richWritable(std::string_view id, Field*& field, std::string_view usageOperation) {
    if (auto result = available(id); !result) return result;
    if (!isRich(id)) return {Status::notSupported, u"Not a rich text field"};
    return writable(id, field, usageOperation);
}
Result detail::UiState::commitStyle(std::string_view id, Field& field, std::vector<StyleSpan> spans) {
    OperationScope operation(this);
    if (spans == field.spans) return {};
    auto& session = field.session;
    field.startDraft(*this);
    field.past.push_back({session.text, session.selection, field.spans});
    field.future.clear();
    field.spans = std::move(spans);
    ++session.revision;
    return field.writeDraft(*this, id);
}
Result detail::UiState::setRichValue(std::string_view id, RichText value) {
    OperationScope operation(this, true);
    Field* field = nullptr;
    Query<RichText> normal;
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto access = richWritable(id, field, "TextFieldHandle::setRichValue"); !access) return access;
        // The length limit belongs to the component, whose identity is checked after capture.
        if (!normal.get()) normal = normalizeRichValue(std::move(value), find(id)->maxLength);
        if (!normal) return rejectUsage("TextFieldHandle::setRichValue", std::move(normal.message), id);
        return {};
    }); !result) return result;
    field->session.select(0, static_cast<unsigned>(field->session.text.size()));
    return replaceRange(id, *field, 0, static_cast<unsigned>(field->session.text.size()), normal.get()->text, &normal.get()->spans);
}
Query<RichText> detail::UiState::richValue(std::string_view id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    auto it = edits_.find(id);
    if (it == edits_.end() || !it->second.rich) return {Status::notSupported, u"Not a rich text field", std::nullopt};
    return {Status::ok, {}, RichText{it->second.session.text, it->second.spans}};
}
Result detail::UiState::setStyle(std::string_view id, unsigned begin, unsigned end, const StyleChange& change,
                                 std::string_view usageOperation) {
    Field* field = nullptr;
    OperationScope operation(this, true);
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto result = richWritable(id, field, usageOperation); !result) return result;
        const auto& text = field->session.text;
        auto boundary = [&](unsigned pos) { return pos <= text.size() && !(pos > 0 && pos < text.size() && text[pos] >= 0xdc00 && text[pos] <= 0xdfff && text[pos - 1] >= 0xd800 && text[pos - 1] <= 0xdbff); };
        if (begin > end || !boundary(begin) || !boundary(end))
            return rejectUsage(usageOperation.empty() ? "TextFieldHandle::setStyle" : usageOperation,
                               u"begin and end must form a valid UTF-16 text range", id);
        return {};
    }); !result) return result;
    return commitStyle(id, *field, detail::applyStyleChange(field->spans, begin, end, change));
}
Query<TextStyle> detail::UiState::typingStyle(std::string_view id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    auto it = edits_.find(id);
    if (it == edits_.end() || !it->second.rich) return {Status::notSupported, u"Not a rich text field", std::nullopt};
    const auto& session = it->second.session;
    return {Status::ok, {}, insertionStyle(it->second, session.begin(), session.end())};
}
Result detail::UiState::setTypingStyle(std::string_view id, TextStyle style, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    Field* field = nullptr;
    if (auto result = operation.beginValidated(id, [&] { return richWritable(id, field, usageOperation); }); !result)
        return result;
    field->typing = std::move(style);
    field->typingMoves = field->session.selectionChanges;
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::applyStyle(std::string_view id, const StyleChange& change, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    Field* field = nullptr;
    if (auto result = operation.beginValidated(id, [&] { return richWritable(id, field, usageOperation); }); !result)
        return result;
    const auto& session = field->session;
    if (session.begin() != session.end()) return setStyle(id, session.begin(), session.end(), change, usageOperation);
    return setTypingStyle(id, detail::changed(insertionStyle(*field, session.begin(), session.end()), change), usageOperation);
}
Result detail::UiState::toggleStyle(std::string_view id, StyleAttribute attribute, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    Field* field = nullptr;
    if (auto result = operation.beginValidated(id, [&] { return richWritable(id, field, usageOperation); }); !result)
        return result;
    const auto& session = field->session;
    auto flip = [&](bool on) { StyleChange change; (attribute == StyleAttribute::bold ? change.bold : attribute == StyleAttribute::italic ? change.italic : change.underline) = on; return change; };
    if (session.begin() != session.end())
        return setStyle(id, session.begin(), session.end(),
                        flip(!detail::allHave(field->spans, session.text, session.begin(), session.end(), attribute)), usageOperation);
    auto current = insertionStyle(*field, session.begin(), session.end());
    bool on = attribute == StyleAttribute::bold ? current.bold : attribute == StyleAttribute::italic ? current.italic : current.underline;
    return setTypingStyle(id, detail::changed(current, flip(!on)), usageOperation);
}
Result detail::UiState::setColors(std::string_view id, std::vector<NamedColor> colors) {
    OperationScope operation(this, true);
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        auto it = edits_.find(id);
        if (it == edits_.end() || !it->second.rich) return {Status::notSupported, u"Not a rich text field"};
        std::set<std::string> names;
        for (const auto& color : colors)
            if (color.name.empty() || !names.insert(color.name).second)
                return rejectUsage("TextFieldHandle::setColors", u"Color names must be nonempty and distinct", id);
        return {};
    }); !result) return result;
    auto it = edits_.find(id);
    it->second.colors = std::move(colors);
    if (invalidate_) invalidate_();
    return {};
}
Query<std::vector<NamedColor>> detail::UiState::colors(std::string_view id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    auto it = edits_.find(id);
    if (it == edits_.end() || !it->second.rich) return {Status::notSupported, u"Not a rich text field", std::nullopt};
    return {Status::ok, {}, it->second.colors};
}
std::optional<Color> detail::UiState::namedColor(std::string_view id, std::string_view name) const {
    auto it = edits_.find(id);
    if (it == edits_.end() || name.empty()) return std::nullopt;
    for (const auto& color : it->second.colors)
        if (color.name == name) return presentation_.variant == ThemeVariant::dark() ? color.dark : color.light;
    return std::nullopt;
}
const std::vector<StyleSpan>* detail::UiState::styleSpans(std::string_view id) const {
    auto it = edits_.find(id);
    return it != edits_.end() && it->second.rich ? &it->second.spans : nullptr;
}
std::vector<StyleSpan> detail::UiState::visibleStyleSpans(std::string_view id) const {
    auto it = edits_.find(id);
    if (it == edits_.end() || !it->second.rich) return {};
    const auto& field = it->second;
    const auto& session = field.session;
    if (!session.composing) return field.spans;
    return detail::compositionSpans(field.spans, session.begin(), session.end(), static_cast<unsigned>(session.preedit.size()),
                                     insertionStyle(field, session.begin(), session.end()));
}
Result detail::UiState::travel(std::string_view id, bool forward) {
    OperationScope operation(this);
    Field* field = nullptr;
    if (auto result = writable(id, field); !result) return result;
    auto& from = forward ? field->future : field->past;
    auto& to = forward ? field->past : field->future;
    if (from.empty()) return {Status::emptyHistory, forward ? u"Nothing to redo" : u"Nothing to undo"};
    auto& session = field->session;
    field->startDraft(*this);
    to.push_back({session.text, session.selection, field->spans});
    auto snapshot = std::move(from.back());
    from.pop_back();
    if (session.text != snapshot.text || field->spans != snapshot.spans) ++session.revision;
    session.text = std::move(snapshot.text);
    field->spans = std::move(snapshot.spans);
    field->typing.reset();
    session.select(snapshot.selection.anchor, snapshot.selection.caret);
    return field->writeDraft(*this, id);
}
Result detail::UiState::submitField(std::string_view id, Field& field, const TextWrite& write, bool command) {
    auto change = Change<TextFieldHandle>{TextFieldHandle(this, componentLifetime(id), Id(id)), field.session.text, field.origin};
    const auto* rich = std::get_if<RichTextWrite>(&write.callback);
    std::optional<Change<TextFieldHandle, RichText>> richChange;
    if (rich) {
        richChange.emplace(Change<TextFieldHandle, RichText>{
            std::move(change.field), RichText{std::move(change.value), field.spans},
            RichText{std::move(change.origin), field.originSpans}});
    }
    const auto* plain = std::get_if<PlainTextWrite>(&write.callback);
    const auto result = callApplication(Stop{"submitField: write"},
                                        std::array{&field.submitting, command ? &invoking_ : nullptr},
                                        [&] { return rich ? (*rich)(*richChange) : (*plain)(change); });
    if (!result) return {Status::failed, u"Modification failed"};
    if (stopped()) return {Status::failed, {}};
    if (*result) {
        field.origin = rich ? std::move(richChange->value.text) : std::move(change.value);
        field.originSpans = field.spans;
        setError(id, u"");
    }
    else { setError(id, result->message); if (command) focus(id); }
    auto notification = notify();
    return notification ? *result : notification;
}
Result detail::UiState::undo(std::string_view id) {
    OperationScope operation(this); return travel(id, false); }
Result detail::UiState::redo(std::string_view id) {
    OperationScope operation(this); return travel(id, true); }
Result detail::UiState::notify() {
    if (stopped()) return {Status::failed, {}};
    OperationScope operation(this);
    if (stopped()) return {Status::failed, {}};
    if (!callApplication(Stop{"notify: data update"}, std::array{&dispatching_}, [&] { if (changed_) changed_(); }))
        return {Status::failed, u"Data update failed and the UI stopped"};
    return stopped() ? Result{Status::failed, {}} : Result{};
}
Result detail::UiState::textInput(std::u16string_view text) {
    OperationScope operation(this);
    if (menu_) return menuText(text);  // quick-key letters
    if (text.empty()) return {};
    // Keyboard commands handle Enter and Tab. A text event is one printable insertion.
    if (!validSingleLine(text, text.size())) return {Status::invalidValue, u"Invalid typed text"};
    Field* field = nullptr;
    if (auto result = writable(focus_, field); !result) return result;
    return replaceSelection(focus_, *field, text);
}
namespace {
std::u16string normalizePaste(std::u16string_view text, char16_t lineBreak) {
    std::u16string result;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == u'\r' && i + 1 < text.size() && text[i + 1] == u'\n') ++i;
        result += text[i] == u'\r' || text[i] == u'\n' ? lineBreak : text[i];
    }
    return result;
}
}
Query<std::u16string> pasteAsSingleLine(std::u16string_view text) noexcept {
    try { return {Status::ok, {}, normalizePaste(text, u' ')}; }
    catch (...) { return {Status::failed, {}, {}}; }
}
Query<std::u16string> pasteAsMultiLine(std::u16string_view text) noexcept {
    try { return {Status::ok, {}, normalizePaste(text, u'\n')}; }
    catch (...) { return {Status::failed, {}, {}}; }
}
Result detail::UiState::paste(std::string_view id, std::u16string_view text, std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    Field* field = nullptr;
    std::optional<std::u16string> insertion;
    std::u16string next;
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto access = writable(id, field, usageOperation); !access) return access;
        if (!insertion) insertion = normalizePaste(text, find(id)->multiline ? u'\n' : u' ');
        const auto& session = field->session;
        next = session.text;
        next.replace(session.begin(), session.end() - session.begin(), *insertion);
        return validateTextValue(id, next, usageOperation);
    }); !result) return result;
    const auto length = static_cast<unsigned>(insertion->size());
    return commitReplacement(id, *field, field->session.begin(), field->session.end(), length, std::move(next), nullptr);
}
bool Clipboard::write(std::u16string_view text) noexcept {
    return detail::UiState::publicOperation(nullptr, [&] { return writeText(text); });
}
bool Clipboard::writeRich(std::u16string_view text, std::string_view payload) noexcept {
    return detail::UiState::publicOperation(nullptr, [&] { return writeRichText(text, payload); });
}
Query<std::u16string> Clipboard::read() noexcept {
    return detail::UiState::publicOperation(nullptr, [&] { return readText(); });
}
Query<std::string> Clipboard::readRich() noexcept {
    return detail::UiState::publicOperation(nullptr, [&] { return readRichText(); });
}
Result detail::UiState::copy(std::string_view id) {
    OperationScope operation(this);
    if (auto result = available(id); !result) return result;
    auto it = edits_.find(id);
    if (it == edits_.end()) return {Status::invalidValue, u"Component is not a text field"};
    return writeSelection(id, it->second, ClipboardAction::copy);
}
Result detail::UiState::writeSelection(std::string_view id, Field& field, ClipboardAction action) {
    const auto& session = field.session;
    if (session.begin() == session.end()) return {};
    // Line breaks leave as LF; each host's clipboard writes them in its platform's convention.
    ClipboardData data{std::u16string(session.text, session.begin(), session.end() - session.begin()), {}};
    if (field.rich) {
        data.rich = serializeRichPayload({session.text.substr(session.begin(), session.end() - session.begin()),
                                          sliceSpans(field.spans, session.begin(), session.end())});
    }
    if (!clipboard_ && asyncClipboard_) return beginClipboard(id, field, action, std::move(data));
    const bool written = clipboard_ && (field.rich
        ? clipboardCallback("Clipboard::writeRich", [&] { return clipboard_->writeRichText(data.text, data.rich); })
        : clipboardCallback("Clipboard::write", [&] { return clipboard_->writeText(data.text); }));
    if (stopped()) return {Status::failed, {}};
    if (!written) return {Status::failed, u"Cannot write to the clipboard"};
    return action == ClipboardAction::cut ? replaceSelection(id, field, u"") : Result{};
}
Result detail::UiState::pasteClipboard(std::string_view id) {
    OperationScope operation(this);
    if (!clipboard_) {
        if (!asyncClipboard_) return {Status::notSupported, u"Clipboard is unavailable"};
        Field* field = nullptr;
        if (auto result = writable(id, field); !result) return result;
        return beginClipboard(id, *field, ClipboardAction::paste);
    }
    auto content = clipboardCallback("Clipboard::read", [&] { return clipboard_->readText(); });
    if (stopped()) return {Status::failed, {}};
    if (!content) return {content.status, std::move(content.message)};
    auto payload = isRich(id)
        ? clipboardCallback("Clipboard::readRich", [&] { return clipboard_->readRichText(); })
        : Query<std::string>{};
    if (stopped()) return {Status::failed, {}};
    return applyClipboard(id, *content.get(), payload ? std::string_view(*payload.get()) : std::string_view{});
}
// The private payload must describe the same text as its plain representation.
Result detail::UiState::applyClipboard(std::string_view id, std::u16string_view text, std::string_view payload) {
    if (!payload.empty() && isRich(id)) {
        auto rich = parseRichPayload(payload);
        if (rich && rich->text == normalizePaste(text, u'\n')) {
            Field* field = nullptr;
            if (auto result = writable(id, field); !result) return result;
            return replaceRange(id, *field, field->session.begin(), field->session.end(), rich->text, &rich->spans);
        }
    }
    return paste(id, text);
}
Result detail::UiState::cut(std::string_view id) {
    OperationScope operation(this);
    Field* field = nullptr;
    if (auto result = writable(id, field); !result) return result;
    return writeSelection(id, *field, ClipboardAction::cut);
}
Result detail::UiState::beginClipboard(std::string_view id, Field& field, ClipboardAction action, ClipboardData data) {
    const auto request = ++nextClipboardRequest_;
    auto lifetime = componentLifetime(id);
    pendingClipboard_ = {request, action, Id(id), lifetime, field.session.revision, field.session.selectionChanges};
    auto result = action == ClipboardAction::paste ? asyncClipboard_->read(request, field.rich)
                                                   : asyncClipboard_->write(request, std::move(data));
    if (!result) pendingClipboard_.reset();
    return result;
}
Result detail::UiState::completeClipboard(ClipboardDelivery delivery) {
    OperationScope operation(this);
    if (!pendingClipboard_ || pendingClipboard_->request != delivery.request)
        return {Status::notFound, u"Clipboard request has already ended"};
    auto pending = *std::exchange(pendingClipboard_, std::nullopt);
    if (!delivery.result || pending.action == ClipboardAction::copy) return delivery.result;
    if (pending.lifetime.expired()) return {Status::notFound, u"Component no longer exists"};
    Field* field = nullptr;
    if (auto result = writable(pending.target, field); !result) return result;
    if (field->session.revision != pending.revision || field->session.selectionChanges != pending.selectionChanges)
        return {Status::busy, u"Text or selection has changed"};
    if (pending.action == ClipboardAction::cut) return replaceSelection(pending.target, *field, u"");
    return applyClipboard(pending.target, delivery.data.text, delivery.data.rich);
}
float detail::UiState::textOffset(std::string_view id) const {
    auto it = edits_.find(id);
    return it == edits_.end() ? 0.f : it->second.offset;
}
void detail::UiState::setTextOffset(std::string_view id, float offset) {
    OperationScope operation(this);
    if (auto it = edits_.find(id); it != edits_.end()) it->second.offset = std::max(0.f, offset);
}
unsigned detail::UiState::textAnchor(std::string_view id, int textSize) const {
    auto it = edits_.find(id);
    return it != edits_.end() && it->second.offsetTextSize && it->second.offsetTextSize != textSize
        ? it->second.offsetAnchor : 0;
}
void detail::UiState::setTextAnchor(std::string_view id, int textSize, unsigned anchor) {
    if (auto it = edits_.find(id); it != edits_.end()) { it->second.offsetTextSize = textSize; it->second.offsetAnchor = anchor; }
}
const TextFieldView* detail::UiState::fieldView(std::string_view id) const {
    auto it = edits_.find(id);
    return it != edits_.end() && it->second.multi.placed ? &it->second.multi.view : nullptr;
}
void detail::UiState::settleLines(std::string_view id, TextFieldView& view, int textSize, int width) {
    OperationScope operation(this);
    auto it = edits_.find(id);
    if (it == edits_.end() || view.lines.empty()) return;
    auto& f = it->second;
    auto& m = f.multi;
    const auto& session = f.session;
    auto text = detail::compositionText(session);
    const auto count = static_cast<unsigned>(view.lines.size());
    const unsigned most = count > view.visible ? count - view.visible : 0;
    auto styles = visibleStyleSpans(id);
    const bool relaid = m.text != text || m.size != textSize || m.width != width || m.styles != styles || m.revision != layoutRevision_;
    unsigned first = m.first;
    // A new wrap (resize, text size, edit) keeps the same text on top: the anchor is a text offset.
    if (m.placed && relaid) { view.upstream = false; first = view.lineOf(std::min<unsigned>(m.anchor, static_cast<unsigned>(text.size()))); }
    first = std::min(first, most);
    const unsigned caret = session.visibleCaret();
    const bool upstream = session.caretUpstream && !session.composing;
    view.upstream = upstream;
    // A caret that moved since the last arrange scrolls itself into view; scrolling alone never does.
    if (caret != m.caret || upstream != m.upstream) {
        auto line = view.lineOf(caret);
        if (line < first) first = line;
        else if (line >= first + view.visible) first = line + 1 - view.visible;
    }
    if (m.pendingFirst) { first = *m.pendingFirst; m.pendingFirst.reset(); }
    first = std::min(first, most);
    view.first = first;
    m.view = view;
    m.first = first; m.anchor = view.lines[first].begin; m.caret = caret; m.upstream = upstream; m.placed = true;
    if (relaid) { m.text = std::move(text); m.styles = std::move(styles); m.size = textSize; m.width = width; m.revision = layoutRevision_; }
    m.scroll.offset = static_cast<int>(first) * view.rowHeight;
}
bool detail::UiState::scrollLinesTo(std::string_view id, unsigned first) {
    OperationScope operation(this);
    auto it = edits_.find(id);
    if (it == edits_.end() || !it->second.multi.placed) return false;
    auto& m = it->second.multi;
    const auto count = static_cast<unsigned>(m.view.lines.size());
    first = std::min(first, count > m.view.visible ? count - m.view.visible : 0);
    if (first == m.first) return false;
    m.first = m.view.first = first;
    m.anchor = m.view.lines[first].begin;
    m.scroll.offset = static_cast<int>(first) * m.view.rowHeight;
    if (invalidate_) invalidate_();
    return true;
}
Result detail::UiState::selectPointer(std::string_view id, unsigned anchor, unsigned caret, bool upstream) {
    OperationScope operation(this);
    if (auto result = select(id, anchor, caret); !result) return result;
    auto& session = edits_.find(id)->second.session;
    session.caretUpstream = upstream && session.selection.caret == caret;
    return {};
}
Result detail::UiState::select(std::string_view id, unsigned anchor, unsigned caret, bool reportUsage) {
    OperationScope operation(this, reportUsage);
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto result = available(id); !result) return result;
        auto it = edits_.find(id);
        if (it == edits_.end()) return {Status::invalidValue, u"Component is not a text field"};
        if (it->second.session.composing) return {Status::busy, u"Finish or cancel text composition first"};
        const auto& text = it->second.session.text;
        auto boundary = [&](unsigned pos) {
            return pos <= text.size() && !(pos > 0 && pos < text.size() &&
                text[pos] >= 0xdc00 && text[pos] <= 0xdfff && text[pos - 1] >= 0xd800 && text[pos - 1] <= 0xdbff);
        };
        if (!boundary(anchor) || !boundary(caret)) {
            if (reportUsage) return rejectUsage("TextFieldHandle::select", u"anchor and caret must be valid UTF-16 offsets", id);
            return {Status::invalidValue, {}};
        }
        return {};
    }); !result) return result;
    auto it = edits_.find(id);
    it->second.session.select(anchor, caret);
    it->second.drag = {};
    return {};
}
// ---- Words, paragraphs and multi-click (#83) --------------------------------------------------
Result detail::UiState::setWordSegmentation(std::string_view id, WordSegmentation mode) {
    OperationScope operation(this, true);
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        auto it = edits_.find(id);
        if (it == edits_.end()) return {Status::notSupported, u"Not a text field"};
        if (mode != WordSegmentation::dictionary && mode != WordSegmentation::perCharacter && mode != WordSegmentation::scriptRun)
            return rejectUsage("setWordSegmentation", u"Unknown word segmentation", id);
        return {};
    }); !result) return result;
    auto it = edits_.find(id);
    it->second.segmentation = mode;
    it->second.drag = {};
    return {};
}
Query<WordSegmentation> detail::UiState::wordSegmentation(std::string_view id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    auto it = edits_.find(id);
    if (it == edits_.end()) return {Status::notSupported, u"Not a text field", std::nullopt};
    return {Status::ok, {}, it->second.segmentation};
}
Query<WordSegmentation> detail::UiState::wordSegmentationInUse(std::string_view id) const {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    auto it = edits_.find(id);
    if (it == edits_.end()) return {Status::notSupported, u"Not a text field", std::nullopt};
    return {Status::ok, {}, segmentationInUse(it->second.session.text, it->second.segmentation, dictionary())};
}
Result detail::UiState::invalidTextOffset(std::string_view id, std::string_view usageOperation) {
    constexpr auto message = u"Offset is past the end of the text";
    if (!usageOperation.empty()) return rejectUsage(usageOperation, message, id);
    return {Status::invalidValue, message};
}
Result detail::UiState::textPositionAccess(std::string_view id, unsigned offset, std::string_view usageOperation) {
    if (auto r = configurationAccess(id, true); !r) return r;
    const auto it = edits_.find(id);
    if (it == edits_.end()) return {Status::notSupported, u"Not a text field"};
    if (offset > it->second.session.text.size()) return invalidTextOffset(id, usageOperation);
    return {};
}
Query<TextSpan> detail::UiState::wordAt(std::string_view id, unsigned offset, std::string_view usageOperation) {
    OperationScope operation(usageOperation.empty() ? nullptr : this, true);
    if (auto result = operation.beginValidated(id, [&] { return textPositionAccess(id, offset, usageOperation); }); !result)
        return {result.status, std::move(result.message), {}};
    const auto it = edits_.find(id);
    const auto& text = it->second.session.text;
    return {Status::ok, {}, wordSpan(text, wordsOf(it->second), offset)};
}
Query<TextSpan> detail::UiState::paragraphAt(std::string_view id, unsigned offset, std::string_view usageOperation) {
    OperationScope operation(usageOperation.empty() ? nullptr : this, true);
    if (auto result = operation.beginValidated(id, [&] { return textPositionAccess(id, offset, usageOperation); }); !result)
        return {result.status, std::move(result.message), {}};
    const auto it = edits_.find(id);
    const auto& text = it->second.session.text;
    return {Status::ok, {}, paragraphSpan(text, offset)};
}
Query<unsigned> detail::UiState::wordStop(std::string_view id, unsigned offset, bool forward, std::string_view usageOperation) {
    OperationScope operation(usageOperation.empty() ? nullptr : this, true);
    if (auto result = operation.beginValidated(id, [&] { return textPositionAccess(id, offset, usageOperation); }); !result)
        return {result.status, std::move(result.message), {}};
    const auto it = edits_.find(id);
    const auto& text = it->second.session.text;
    return {Status::ok, {}, nextWordStop(text, wordsOf(it->second), offset, forward)};
}
std::vector<unsigned> detail::UiState::wordUnitBoundaries(std::string_view id) const {
    auto it = edits_.find(id);
    if (it == edits_.end()) return {};
    return wordUnitBounds(it->second.session.text, wordsOf(it->second));
}
std::vector<unsigned> detail::UiState::paragraphBoundaries(std::string_view id) const {
    auto it = edits_.find(id);
    return it == edits_.end() ? std::vector<unsigned>{} : paragraphBounds(it->second.session.text);
}
Result detail::UiState::selectUnit(std::string_view id, unsigned offset, Field::UnitDrag::Unit unit, bool arm,
                                   std::string_view usageOperation) {
    OperationScope operation(this, !usageOperation.empty());
    if (auto result = operation.beginValidated(id, [&]() -> Result {
        if (auto result = available(id); !result) return result;
        auto it = edits_.find(id);
        if (it == edits_.end()) return {Status::invalidValue, u"Component is not a text field"};
        auto& field = it->second;
        if (field.session.composing) return {Status::busy, u"Finish or cancel text composition first"};
        const auto& text = field.session.text;
        if (offset > text.size()) return invalidTextOffset(id, usageOperation);
        return {};
    }); !result) return result;
    auto& field = edits_.find(id)->second;
    const auto& text = field.session.text;
    const bool word = unit == Field::UnitDrag::Unit::word;
    const TextSpan span = word ? wordSpan(text, wordsOf(field), offset) : paragraphSpan(text, offset);
    field.session.select(span.begin, span.end);
    field.drag = {};
    if (arm) field.drag = {unit, span, field.session.selection};
    return {};
}
Result detail::UiState::selectWord(std::string_view id, unsigned offset) { return selectUnit(id, offset, Field::UnitDrag::Unit::word, false); }
Result detail::UiState::selectParagraph(std::string_view id, unsigned offset) { return selectUnit(id, offset, Field::UnitDrag::Unit::paragraph, false); }
Result detail::UiState::doubleClick(std::string_view id, unsigned offset) { return selectUnit(id, offset, Field::UnitDrag::Unit::word, true); }
Result detail::UiState::tripleClick(std::string_view id, unsigned offset) { return selectUnit(id, offset, Field::UnitDrag::Unit::paragraph, true); }
unsigned detail::UiState::countClick(const Id& id, int x, int y) {
    if (!clickClock_) return 1;
    const std::uint64_t now = clickClock_();
    const bool continues = clickRun_.count > 0 && clickRun_.count < 3 && clickRun_.id == id && now >= clickRun_.time &&
        now - clickRun_.time <= clickSettings_.intervalMs &&
        std::abs(x - clickRun_.x) <= clickSettings_.width / 2 && std::abs(y - clickRun_.y) <= clickSettings_.height / 2;
    if (continues) { ++clickRun_.count; clickRun_.time = now; }
    else clickRun_ = {id, x, y, now, 1};
    return clickRun_.count;
}
Result detail::UiState::textPointerDown(std::string_view id, TextHit caret, unsigned cell, int x, int y, bool extend) {
    OperationScope operation(this);
    const unsigned count = countClick(Id(id), x, y);
    if (count == 2) return doubleClick(id, cell);
    if (count == 3) return tripleClick(id, cell);
    auto it = edits_.find(id);
    const unsigned anchor = extend && it != edits_.end() ? it->second.session.selection.anchor : caret.offset;
    return selectPointer(id, anchor, caret.offset, caret.upstream);
}
Result detail::UiState::textPointerDrag(std::string_view id, TextHit caret, unsigned cell) {
    OperationScope operation(this);
    auto it = edits_.find(id);
    if (it == edits_.end()) return {Status::invalidValue, u"Component is not a text field"};
    auto& field = it->second;
    auto& drag = field.drag;
    const auto& selection = field.session.selection;
    const bool armed = drag.unit != Field::UnitDrag::Unit::character && drag.last.anchor == selection.anchor && drag.last.caret == selection.caret;
    if (!armed) return selectPointer(id, selection.anchor, caret.offset, caret.upstream);
    if (auto result = available(id); !result) return result;
    if (field.session.composing) return {Status::busy, u"Finish or cancel text composition first"};
    const auto& text = field.session.text;
    cell = std::min<unsigned>(cell, static_cast<unsigned>(text.size()));
    const TextSpan span = drag.unit == Field::UnitDrag::Unit::word ? wordSpan(text, wordsOf(field), cell) : paragraphSpan(text, cell);
    // The unit first selected always stays inside the selection; the pointer decides which side grows.
    const bool before = span.begin < drag.origin.begin;
    const auto kept = drag;
    field.session.select(before ? kept.origin.end : kept.origin.begin, before ? span.begin : std::max(span.end, kept.origin.end));
    field.drag = kept;
    field.drag.last = field.session.selection;
    return {};
}
void detail::UiState::endTextDrag() {
    OperationScope operation(this);
    for (auto& [id, field] : edits_) field.drag = {};
}
Result detail::UiState::invoke(std::string_view id) {
    OperationScope operation(this);
    if (auto result = available(id); !result) return result;
    if (dispatching_ || invoking_) return {Status::busy, u"An operation is already in progress"};
    for (const auto& [key, field] : edits_)
        if (field.session.composing) return {Status::busy, u"Finish text composition first"};
    auto it = actions_.find(id);
    if (it == actions_.end()) return {Status::notSupported, u"Component does not support this action"};
    const auto kind = it->second.failureKind;
    executing_ = id;
    struct Reset {
        Id& executing;
        ~Reset() { executing.clear(); }
    } reset{executing_};
    auto result = callApplication(Stop{"invoke: action", kind}, std::array{&invoking_},
                                  [&] { return it->second.callback(); });
    if (!result) return {Status::failed, u"Action failed and the UI stopped"};
    return std::move(*result);
}
void detail::UiState::bind(Id id, Action action, StopReasonKind failureKind) {
    OperationScope operation(this);
    if (!find(id) || !action) throw std::invalid_argument("Action requires a known ID and a callback");
    actions_.insert_or_assign(std::move(id), BoundAction{std::move(action), failureKind});
}
Result detail::UiState::focusable(const Component& control) const {
    if (auto result = available(control.id); !result) return result;
    auto scroll = textScrolls_.find(control.id);
    if (!componentType(control.kind).canFocus() && (scroll == textScrolls_.end() || scroll->second.maximum <= 0)) return {Status::notSupported, u"Label cannot receive focus"};
    return {};
}
void detail::UiState::setScrollableText(std::string id, ScrollState& state, int maximum, int lineHeight) {
    textScrolls_.insert_or_assign(std::move(id), TextScroll{&state, maximum, std::max(1, lineHeight)});
}
void detail::UiState::setVerticalScroll(const Id& id, int maximum, int columnWidth) {
    textScrolls_.insert_or_assign(id, TextScroll{&verticalScrolls_[id], maximum, std::max(1, columnWidth), true});
}
void detail::UiState::clearVerticalScroll(const Id& id) {
    if (auto it = textScrolls_.find(id); it != textScrolls_.end() && it->second.horizontal) textScrolls_.erase(it);
}
std::vector<Id> detail::UiState::focusOrder() const {
    std::vector<Id> order;
    for (const auto& control : controls_)
        if (focusable(control)) order.push_back(control.id);
    return order;
}
// The new focus is readable at once; owner notifications queue behind the one being delivered
// (ADR 0003: no direct recursion into subscribers).
Result detail::UiState::moveFocus(Id next) {
    OperationScope operation(this);
    if (next == focus_) return {};
    pendingClipboard_.reset();
    if (!composing_.empty() && beforeFocus_) beforeFocus_();
    if (!popupSource_.empty() && next != popupSource_) closePopup();
    if (menu_ && next != menu_->target) closeMenu();
    keyArmed_.clear(); pointerArmed_.clear(); endSliderDrag(false);
    if (!composing_.empty()) {
        // E01 default, matching the native IME on blur: leftover preedit is committed once.
        auto preedit = edits_.at(composing_).session.preedit;
        compositionCommit(preedit);
    }
    auto previous = std::exchange(focus_, std::move(next));
    refreshTooltips();
    if (auto it = lists_.find(focus_); it != lists_.end()) {
        auto& f = it->second;
        std::optional<OptionValue> selected;
        if (f.source.read) {
            auto read = readSource(f.source.read, "moveFocus: read list selection");
            if (!read) return {Status::failed, {}};
            selected = std::move(*read);
        }
        auto valid = [&](const auto& item) { return item.enabled && selected && item.value == *selected; };
        auto target = std::find_if(f.items.begin(), f.items.end(), valid);
        if (target == f.items.end()) target = std::find_if(f.items.begin(), f.items.end(), [](const auto& item) { return item.enabled; });
        f.cursor = target == f.items.end() ? std::optional<OptionValue>{} : std::optional<OptionValue>{target->value};
    }
    if (!focusMoved_ && blurCallbacks_.empty()) return {};
    pendingFocus_.emplace_back(std::move(previous), focus_);
    if (notifyingFocus_) return {};
    notifyingFocus_ = true;
    struct Reset {
        UiState& state;
        ~Reset() { state.pendingFocus_.clear(); state.notifyingFocus_ = false; }
    } reset{*this};
    for (std::size_t i = 0; !stopped() && i < pendingFocus_.size(); ++i) {
        auto [from, to] = pendingFocus_[i];
        if (auto it = blurCallbacks_.find(from); it != blurCallbacks_.end() && !removalPending(from)) {
            auto callback = it->second;
            if (!callApplication(Stop{"moveFocus: notify"}, std::array<bool*, 0>{}, callback))
                return {Status::failed, u"Focus notification failed and the UI stopped"};
        }
        if (!stopped() && focusMoved_) publicOperation(this, [&] { focusMoved_(from, to); });
    }
    return stopped() ? Result{Status::failed, {}} : Result{};
}
Result detail::UiState::compositionUpdate(std::u16string preedit, unsigned caret) {
    OperationScope operation(this);
    if (!composing_.empty()) if (auto result = available(composing_); !result) return result;
    if (composing_.empty()) {
        Field* field = nullptr;
        if (auto result = writable(focus_, field); !result) return result;
        pendingClipboard_.reset();
        composing_ = focus_;
    }
    setComposition(edits_.at(composing_).session, std::move(preedit), caret);
    return {};
}
Result detail::UiState::compositionCommit(std::u16string_view text, unsigned before, unsigned after) {
    OperationScope operation(this);
    auto target = composing_.empty() ? focus_ : composing_;
    if (auto result = available(target); !result) return result;
    compositionCancel();
    if (!edits_.contains(target)) return {Status::invalidValue, u"No text field can receive composition"};
    Field* field = nullptr;
    if (auto result = writable(target, field); !result) return result;
    if (!validSingleLine(text, text.size())) return {Status::invalidValue, u"Invalid input method text"};
    const auto& session = field->session;
    if (before > session.begin() || after > session.text.size() - session.end())
        return {Status::invalidValue, u"Input method replacement exceeds the surrounding text"};
    if (text.empty() && !before && !after) return {};
    return replaceRange(target, *field, session.begin() - before, session.end() + after, text, nullptr);
}
Result detail::UiState::compositionCancel() {
    OperationScope operation(this);
    if (composing_.empty()) return {};
    edits_.at(composing_).session.cancelComposition();
    composing_.clear();
    return {};
}
Result detail::UiState::focus(std::string_view id) {
    OperationScope operation(this);
    const auto* control = find(id);
    if (auto result = available(id); !result) return result;
    if (auto result = focusable(*control); !result) return result;
    refreshTooltips();
    return moveFocus(control->id);
}
Result detail::UiState::addShortcut(Shortcut chord, ButtonHandle target, ComponentHandle scope) {
    if (auto access = mutationAccess(); !access) return access;
    OperationScope operation(this, true);
    Id scopeName;
    if (auto result = operation.beginValidated(target.id_, [&]() -> Result {
        auto targetId = layoutId(target);
        auto scopeId = layoutId(scope);
        if (!targetId || !find(*targetId) || (!std::holds_alternative<std::monostate>(scope) && (!scopeId || !find(*scopeId))) ||
            chord.key == Key::tab || chord.key == Key::escape || (chord.key == Key::other && !chord.letter))
            return rejectUsage("Ui::addShortcut", u"Provide a valid target, scope and key chord");
        if (auto r = configurationAccess(*targetId); !r) return r;
        if (chord.letter && !chord.ctrl) return rejectUsage("Ui::addShortcut", u"Letter shortcuts require Ctrl", *targetId);
        scopeName = scopeId.value_or(Id{});
        for (const auto& entry : shortcuts_)
            if (entry.scope == scopeName && entry.chord.key == chord.key && entry.chord.letter == chord.letter && entry.chord.ctrl == chord.ctrl && entry.chord.shift == chord.shift)
                return rejectUsage("Ui::addShortcut", u"Duplicate shortcut", *targetId);
        return {};
    }); !result) return result;
    shortcuts_.push_back({chord, target.id_, std::move(scopeName)});
    return {};
}
Result detail::UiState::keyDown(KeyPress key) {
    OperationScope operation(this);
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    // A key that uses the keyboard shows the focus indicator. A modifier on its own does not (code review 2026-11-12,
    // item 2): Ctrl chords, a lone Alt, and the F10 that only closes an open menu all leave the state alone.
    const bool modifierOnly = key.ctrl || key.key == Key::alt || (key.key == Key::f10 && menu_);
    if (!modifierOnly && !keyboardCues_) { keyboardCues_ = true; focusCuesChanged(); }
    if (!composing_.empty()) return {Status::busy, u"Composition in progress"};
    if (menu_) return menuKeyDown(key);  // an open context menu owns the keyboard
    if (key.key == Key::escape && !key.repeat) {
        for (auto& [id, tip] : tooltips_) {
            if (tip.visible) {
                tip.visible = false; tip.dismissed = true;
                if (invalidate_) invalidate_();
                return {};
            }
        }
    }
    if (key.key == Key::escape && !popupSource_.empty()) { if (!key.repeat) closePopup(); return {}; }
    if (modal_ && !activeDialog_.empty() && key.key == Key::escape) {
        if (key.repeat) return {};
        return settleDialog(activeDialog_, false);
    }
    if (key.key == Key::tab) {
        auto order = focusOrder();
        if (order.empty()) return {Status::notFound, u"No component can receive focus"};
        auto it = std::find(order.begin(), order.end(), focus_);
        auto n = static_cast<long>(order.size());
        long index = it == order.end() ? (key.shift ? 0 : -1) : static_cast<long>(it - order.begin());
        index = (index + (key.shift ? -1 : 1) + n) % n;
        return moveFocus(order[static_cast<std::size_t>(index)]);
    }
    if ((key.key == Key::menu || (key.key == Key::f10 && key.shift)) && !key.ctrl) {
        if (key.repeat || focus_.empty()) return {};
        return openMenu(focus_, std::nullopt, std::nullopt);
    }
    const auto* control = find(focus_);
    if (control) {
        if (auto result = available(focus_); !result) return result;
        if (auto it = textScrolls_.find(focus_); it != textScrolls_.end() && it->second.maximum > 0 && !key.ctrl && !key.shift) {
            auto& scroll = it->second;
            int next = scroll.state->offset;
            bool handled = true;
            // Sideways text: the offset counts from the start (right edge), so Left reads on, Right reads back.
            if (scroll.horizontal && key.key == Key::left) next += scroll.lineHeight;
            else if (scroll.horizontal && key.key == Key::right) next -= scroll.lineHeight;
            else if (scroll.horizontal && (key.key == Key::up || key.key == Key::down)) handled = false;
            else if (key.key == Key::up) next -= scroll.lineHeight;
            else if (key.key == Key::down) next += scroll.lineHeight;
            else if (key.key == Key::home) next = 0;
            else if (key.key == Key::end) next = scroll.maximum;
            else handled = false;
            if (handled) {
                scroll.state->offset = std::clamp(next, 0, scroll.maximum);
                scrolled();
                return {};
            }
        }
        const auto& type = componentType(control->kind);
        if (type.handlesKey(*this, *control, key)) return type.keyDown(*this, key);
    }
    for (int scoped = 1; scoped >= 0; --scoped) for (const auto& entry : shortcuts_) {
        if ((scoped ? entry.scope == focus_ && !entry.scope.empty() : entry.scope.empty()) && entry.chord.key == key.key && entry.chord.letter == key.letter && entry.chord.ctrl == key.ctrl && entry.chord.shift == key.shift) {
            if (key.repeat) return {};
            if (modal_) {
                const auto* target = find(entry.target);
                if (target && target->page != "dialog") return {Status::blockedByModal, u"Dialog is open"};
            }
            return invoke(entry.target);
        }
    }
    return {};
}
namespace {
// Code-point stepping is the S1 support boundary: no grapheme clusters, no RTL.
unsigned step(std::u16string_view text, unsigned pos, int direction) {
    auto low = [&](unsigned i) { return i < text.size() && text[i] >= 0xdc00 && text[i] <= 0xdfff; };
    auto high = [&](unsigned i) { return i < text.size() && text[i] >= 0xd800 && text[i] <= 0xdbff; };
    if (direction < 0) {
        if (pos == 0) return 0;
        --pos;
        return pos && low(pos) && high(pos - 1) ? pos - 1 : pos;
    }
    if (pos >= text.size()) return static_cast<unsigned>(text.size());
    return high(pos) && low(pos + 1) ? pos + 2 : pos + 1;
}
}
Result detail::UiState::editKey(KeyPress key) {
    OperationScope operation(this);
    auto& session = edits_.at(focus_).session;
    if (session.composing) return {Status::busy, u"The input method handles keystrokes during composition"};
    const auto size = static_cast<unsigned>(session.text.size());
    auto move = [&](unsigned pos) { session.select(key.shift ? session.selection.anchor : pos, pos); return Result{}; };
    const bool multi = find(focus_)->multiline;
    if (multi && key.ctrl && !key.letter && (key.key == Key::home || key.key == Key::end)) return move(key.key == Key::home ? 0 : size);
    // Ctrl+arrows and Ctrl+Backspace/Delete go by words: the stops a double click's words define (#83).
    if (key.ctrl && !key.letter && (key.key == Key::left || key.key == Key::right || key.key == Key::backspace || key.key == Key::del)) {
        const bool forward = key.key == Key::right || key.key == Key::del;
        if (key.key == Key::left || key.key == Key::right)
            return move(nextWordStop(session.text, wordsOf(edits_.at(focus_)), session.selection.caret, forward));
        Field* field = nullptr;
        if (auto result = writable(focus_, field); !result) return result;
        if (session.begin() == session.end())
            session.select(session.selection.caret, nextWordStop(session.text, wordsOf(*field), session.selection.caret, forward));
        if (session.begin() == session.end()) return {};
        return replaceSelection(focus_, *field, u"");
    }
    if (key.ctrl) {
        if (key.letter == u'Z') return travel(focus_, key.shift);
        if (key.letter == u'Y') return travel(focus_, true);
        if (key.letter == u'A') { session.select(0, size); return {}; }
        if (key.letter == u'C') return copy(focus_);
        if (key.letter == u'X') return cut(focus_);
        if (isRich(focus_) && (key.letter == u'B' || key.letter == u'I' || key.letter == u'U'))
            return toggleStyle(focus_, key.letter == u'B' ? StyleAttribute::bold : key.letter == u'I' ? StyleAttribute::italic : StyleAttribute::underline);
        if (key.letter == u'V') return pasteClipboard(focus_);
        return {};
    }
    switch (key.key) {
    case Key::left:
    case Key::right: {
        int direction = key.key == Key::left ? -1 : 1;
        if (!key.shift && session.begin() != session.end()) return move(direction < 0 ? session.begin() : session.end());
        return move(step(session.text, session.selection.caret, direction));
    }
    case Key::home: return multi ? moveLineEdge(focus_, false, key.shift) : move(0);
    case Key::end: return multi ? moveLineEdge(focus_, true, key.shift) : move(size);
    case Key::up: case Key::down:
        return multi ? moveLines(focus_, key.key == Key::up ? -1 : 1, 1, key.shift) : Result{};
    case Key::pageUp: case Key::pageDown:
        return multi ? moveLines(focus_, key.key == Key::pageUp ? -1 : 1, find(focus_)->visibleLines, key.shift) : Result{};
    case Key::enter: {
        if (!find(focus_)->multiline) return {};
        Field* field = nullptr;
        if (auto result = writable(focus_, field); !result) return result;
        return replaceSelection(focus_, *field, u"\n");
    }
    case Key::backspace:
    case Key::del: {
        Field* field = nullptr;
        if (auto result = writable(focus_, field); !result) return result;
        if (session.begin() == session.end())
            session.select(session.selection.caret, step(session.text, session.selection.caret, key.key == Key::del ? 1 : -1));
        return deleteSelection(focus_);  // the Delete menu item runs the same path
    }
    default: return {};
    }
}
// The lines cursor keys move over: the last arrange's when they still describe the text, else a fresh
// arrange from the host, else the hard lines alone (no wrapping, one pixel per column).
TextFieldView detail::UiState::verticalView(const Id& id) {
    auto& field = edits_.find(id)->second;
    auto fresh = [&] {
        return field.multi.placed && field.multi.revision == layoutRevision_ && field.multi.text == detail::compositionText(field.session) &&
               field.multi.styles == visibleStyleSpans(id);
    };
    if (!fresh() && relayout_) relayout_();
    TextFieldView view;
    if (fresh()) { view = field.multi.view; view.upstream = field.session.caretUpstream; return view; }
    const auto& text = field.session.text;
    for (std::size_t start = 0;;) {
        auto end = text.find(u'\n', start);
        TextFieldLine line;
        line.begin = static_cast<unsigned>(start);
        line.end = static_cast<unsigned>(end == std::u16string::npos ? text.size() : end);
        line.run.stops.push_back({0, 0.f});
        for (unsigned i = 1; i <= line.end - line.begin; ++i) line.run.stops.push_back({i, static_cast<float>(i)});
        line.run.width = static_cast<float>(line.end - line.begin);
        view.lines.push_back(std::move(line));
        if (end == std::u16string::npos) break;
        start = end + 1;
    }
    view.visible = find(id)->visibleLines;
    view.upstream = field.session.caretUpstream;
    return view;
}
Result detail::UiState::moveLineEdge(const Id& id, bool end, bool shift) {
    OperationScope operation(this);
    auto view = verticalView(id);
    auto& session = edits_.find(id)->second.session;
    const auto& line = view.lines[view.lineOf(session.selection.caret)];
    const unsigned target = end ? line.end : line.begin;
    session.select(shift ? session.selection.anchor : target, target);
    session.caretUpstream = end && line.soft;  // the caret stays on the line it was moved to the end of
    return {};
}
Result detail::UiState::moveLines(const Id& id, int direction, unsigned count, bool shift) {
    OperationScope operation(this);
    auto& field = edits_.find(id)->second;
    auto& session = field.session;
    auto view = verticalView(id);
    const unsigned from = view.lineOf(session.selection.caret);
    const bool real = field.multi.placed && field.multi.text == detail::compositionText(session);
    // One run of Up/Down presses keeps the column it started at.
    if (field.multi.wantFrom != session.selection.caret || !real) field.multi.wantX = view.xInLine(from, session.selection.caret);
    const long target = std::clamp(static_cast<long>(from) + static_cast<long>(direction) * static_cast<long>(count), 0L, static_cast<long>(view.lines.size()) - 1);
    if (target == static_cast<long>(from)) return {};
    auto [offset, upstream] = view.hitInLine(static_cast<unsigned>(target), field.multi.wantX);
    session.select(shift ? session.selection.anchor : offset, offset);
    session.caretUpstream = upstream;
    field.multi.wantFrom = real ? offset : ~0u;
    if (count > 1 && real) {  // a page key moves the view as far as the caret moved
        const long moved = target - static_cast<long>(from);
        scrollLinesTo(id, static_cast<unsigned>(std::max(0L, static_cast<long>(field.multi.first) + moved)));
    }
    return {};
}
Result detail::UiState::keyUp(Key key) {
    OperationScope operation(this);
    if (key != Key::space || keyArmed_.empty() || keyArmed_ != focus_) return {};
    auto target = std::exchange(keyArmed_, {});
    return invoke(target);
}
Result detail::UiState::pointerDown(std::string_view id, std::optional<std::size_t> option) {
    OperationScope operation(this);
    pointerPressed();
    if (auto result = available(id); !result) return result;
    const auto* control = find(id);
    if (auto result = focusable(*control); !result) return result;
    if (!popupSource_.empty() && popupSource_ != id) closePopup();
    if (componentType(control->kind).ignoresPress(*this, *control, option)) return {};
    endSliderDrag(false);
    const Id target = control->id;
    if (auto result = moveFocus(target); !result) return result;
    // Focus notifications can remove, disable, hide, or add controls. Revalidate and
    // reacquire the target before dispatch instead of retaining a vector pointer.
    refreshTooltips();
    if (auto result = available(target); !result) return result;
    control = find(target);
    componentType(control->kind).pointerDown(*this, *control, option);
    return {};
}
Result detail::UiState::pointerUp(std::string_view id, std::optional<std::size_t> option) {
    OperationScope operation(this);
    if (auto result = available(id); !result) return result;
    auto armed = std::exchange(pointerArmed_, {}); endSliderDrag(true);
    auto pressedOption = std::exchange(pointerOption_, std::nullopt);
    auto pressedValue = std::exchange(pointerOptionValue_, std::nullopt);
    if (armed.empty() || armed != id) return {};
    return componentType(find(armed)->kind).pointerUp(*this, {armed, pressedOption, option, pressedValue});
}
void detail::UiState::cancelInput() {
    OperationScope operation(this);
    pendingClipboard_.reset();
    keyArmed_.clear();
    cancelPointer();
}
void detail::UiState::cancelPointer() {
    OperationScope operation(this);
    endTextDrag();
    pointerArmed_.clear();
    pointerOption_.reset();
    pointerOptionValue_.reset();
    endSliderDrag(false);
    if (menu_) menu_->pressed.clear();
}
Result detail::UiState::setError(std::string_view id, std::u16string message) {
    OperationScope operation(this);
    const auto* control = find(id);
    if (!control) return {Status::notFound, u"Component no longer exists"};
    if (!componentType(control->kind).acceptsError()) return {Status::notSupported, u"Labels cannot have errors"};
    if (message.empty()) { if (auto it = errors_.find(id); it != errors_.end()) errors_.erase(it); }
    else errors_.insert_or_assign(control->id, std::move(message));
    return {};
}
void detail::UiState::enable(std::string_view id, bool enabled) {
    OperationScope operation(this);
    auto* control = const_cast<Component*>(find(id));
    if (!control) return;
    control->enabled = enabled;
    if (!enabled && pendingClipboard_ && pendingClipboard_->target == id) pendingClipboard_.reset();
    if (!enabled && menu_ && menu_->target == id) closeMenu();
    if (!enabled && popupSource_ == id) closePopup();
    if (!enabled && focus_ == control->id) moveFocus({});
    refreshTooltips();
}
void detail::UiState::setReadOnly(std::string_view id, bool readOnly) {
    OperationScope operation(this);
    if (auto* control = const_cast<Component*>(find(id))) {
        if (readOnly && pendingClipboard_ && pendingClipboard_->target == id) pendingClipboard_.reset();
        control->readOnly = readOnly;
    }
}
void detail::UiState::check(std::string_view id, bool checked) {
    OperationScope operation(this);
    if (auto* control = const_cast<Component*>(find(id))) control->checked = checked;
}
void detail::UiState::replaceText(std::string_view id, std::u16string value) {
    replaceRich(id, RichText{std::move(value), {}});
}
void detail::UiState::replaceRich(std::string_view id, RichText rich) {
    OperationScope operation(this);
    auto* control = const_cast<Component*>(find(id));
    auto it = edits_.find(id);
    if (!control || it == edits_.end() || !validValue(*control, rich.text)) throw std::invalid_argument("Invalid owner refresh");
    if (composing_ == control->id) compositionCancel();
    auto& field = it->second;
    field.session.cancelComposition();
    if (field.session.text != rich.text || field.spans != rich.spans) ++field.session.revision;
    field.session.text = std::move(rich.text);
    field.spans = field.rich ? std::move(rich.spans) : std::vector<StyleSpan>{};
    field.typing.reset();
    field.session.select(field.session.selection.anchor, field.session.selection.caret);
    field.past.clear(); field.future.clear(); field.offset = 0; field.offsetTextSize = 0; field.offsetAnchor = 0;
    field.multi.first = field.multi.anchor = 0; field.multi.caret = ~0u; field.multi.pendingFirst.reset();  // show the caret afresh
}
Ui::Ui() : state_(std::make_unique<detail::UiState>(std::vector<detail::Component>{})), semantics_(new SemanticTree(*state_)) {}

Query<std::unique_ptr<Ui>> Ui::create() noexcept try {
    return {Status::ok, {}, std::unique_ptr<Ui>(new Ui)};
} catch (...) {
    return {Status::failed, {}, {}};
}
SemanticTree& Ui::semantics() { return *semantics_; }
Ui::~Ui() = default;
Result detail::UiState::validateCreationId(std::string_view id) const {
    if (id.empty()) return {Status::invalidValue, u"id must not be empty"};
    const auto* existing = find(id);
    auto overlay = overlayIds.find(id);
    if (!existing && overlay == overlayIds.end()) return {};
    const auto* registered = existing ? findComponentType(existing->kind) : nullptr;
    const auto type = existing ? std::string_view(registered ? registered->name() : "custom") : std::string_view(overlay->second);
    // Component IDs are opaque bytes. Escape nonprinting bytes for the diagnostic.
    std::u16string displayId;
    constexpr std::u16string_view hex = u"0123456789abcdef";
    for (unsigned char byte : id) {
        if (byte >= 0x20 && byte <= 0x7e && byte != '\\' && byte != '\'') {
            displayId.push_back(byte);
        } else {
            displayId += u"\\x";
            displayId.push_back(hex[byte >> 4]);
            displayId.push_back(hex[byte & 0x0f]);
        }
    }
    return {Status::invalidValue, u"id '" + displayId + u"' is already in use; existing component type: " + utf16FromUtf8(type)};
}
Result detail::UiState::rejectUsage(std::string_view operation, std::u16string message, std::string_view component,
                                   bool writeDebugOutput) {
    RenderDiagnostic event;
    event.severity = DiagnosticSeverity::error;
    event.kind = DiagnosticKind::usageError;
    event.code = "usageError";
    event.operationId = operation;
    event.componentId = component;
    event.nativeMessage = utf8FromUtf16(message);
    auto diagnostic = "Isoduo usageError " + event.operationId + ": " + event.nativeMessage;
    diagnosticMessages.push_back(diagnostic);
    if (writeDebugOutput) outputDiagnostic(diagnostic + "\n");
    if (usageDiagnostic_) {
        // Application diagnostics can mutate the UI. Drawing keeps the area and its commands borrowed.
        if (drawing_) drawingUsageDiagnostics_.push_back(std::move(event));
        else usageDiagnostic_(std::move(event));
    }
    return {Status::invalidValue, std::move(message)};
}
void detail::UiState::deliverDrawingUsageDiagnostics() {
    auto pending = std::exchange(drawingUsageDiagnostics_, {});
    for (auto& event : pending) {
        if (stopped() || !usageDiagnostic_) break;
        usageDiagnostic_(std::move(event));
    }
}
void detail::UiState::onUsageDiagnostic(std::function<void(RenderDiagnostic)> callback) {
    usageDiagnostic_ = std::move(callback);
}
Result detail::UiState::mutationAccess() const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (drawing_) return {Status::busy, u"Drawing in progress"};
    return {};
}
Result detail::UiState::creationAccess() const {
    if (auto access = mutationAccess(); !access) return access;
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    return {};
}
const std::vector<std::string>& Ui::diagnostics() const { return state_->diagnosticMessages; }
const std::shared_ptr<const StopReason>& Ui::stopReason() const noexcept { return state_->stopReason(); }
template <class Handle>
static Query<Handle> rejectCreation(detail::UiState& state, std::string_view operation, std::string_view id, std::u16string message) {
    auto failure = state.rejectUsage(operation, std::move(message), id);
    return {failure.status, std::move(failure.message), std::nullopt};
}
// Every component creation: one component of `kind`, the same checks in the same order, then `create` (the matching
// UiState::add_x). `extra` is a check of the type's own parameters (the slider's range), made after the shared ones.
template <class Handle, class Create>
static Query<Handle> addComponent(detail::UiState& state, ComponentKind kind, ComponentConfig config, Create create,
                                  Result extra = {}, std::source_location site = std::source_location::current()) {
    detail::Component component(kind, std::move(config));
    if (auto access = state.creationAccess(); !access) return {access.status, access.message, std::nullopt};
    auto reject = [&](std::u16string message) {
        return rejectCreation<Handle>(state, site.function_name(), component.id, std::move(message));
    };
    if (auto id = state.validateCreationId(component.id); !id) return reject(std::move(id.message));
    if (!validTextFlow(component)) return reject(u"config has invalid text alignment, justification, or spacing");
    if (auto support = detail::UiState::writingSupport(component); !support) return reject(std::move(support.message));
    if (!extra) return reject(std::move(extra.message));
    const auto id = component.id;
    try { return {Status::ok, {}, create(std::move(component))}; }
    catch (const std::invalid_argument& error) {
        return rejectCreation<Handle>(state, site.function_name(), id, detail::utf16FromUtf8(error.what()));
    }
}
Query<TextFieldHandle> Ui::addTextField(ComponentConfig config) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<TextFieldHandle> {
        return addComponent<TextFieldHandle>(*state_, ComponentKind::textField, std::move(config), [&](auto c) { return state_->addTextField(std::move(c)); });
    });
}
Query<ButtonHandle> Ui::addButton(ComponentConfig config) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<ButtonHandle> {
        return addComponent<ButtonHandle>(*state_, ComponentKind::button, std::move(config), [&](auto c) { return state_->addButton(std::move(c)); });
    });
}
Query<LabelHandle> Ui::addLabel(ComponentConfig config) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<LabelHandle> {
        return addComponent<LabelHandle>(*state_, ComponentKind::label, std::move(config), [&](auto c) { return state_->addLabel(std::move(c)); });
    });
}
Query<CheckboxHandle> Ui::addCheckbox(ComponentConfig config) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<CheckboxHandle> {
        return addComponent<CheckboxHandle>(*state_, ComponentKind::checkbox, std::move(config), [&](auto c) { return state_->addCheckbox(std::move(c)); });
    });
}
Query<RadioGroupHandle> Ui::addRadioGroup(ComponentConfig config, std::vector<OptionItem> items) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<RadioGroupHandle> {
        return addComponent<RadioGroupHandle>(*state_, ComponentKind::radioGroup, std::move(config),
            [&](auto c) { return state_->addRadioGroup(std::move(c), std::move(items)); });
    });
}
Query<SliderHandle> Ui::addSlider(ComponentConfig config, SliderRange range) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<SliderHandle> {
        Result validRange = range.minimum >= range.maximum || range.step <= 0
            ? Result{Status::invalidValue, u"range needs minimum < maximum and a positive step"} : Result{};
        return addComponent<SliderHandle>(*state_, ComponentKind::slider, std::move(config),
            [&](auto c) { return state_->addSlider(std::move(c), range); }, std::move(validRange));
    });
}
Query<DrawingAreaHandle> Ui::addDrawingArea(ComponentConfig config) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<DrawingAreaHandle> {
        return addComponent<DrawingAreaHandle>(*state_, ComponentKind::drawingArea, std::move(config), [&](auto c) { return state_->addDrawingArea(std::move(c)); });
    });
}
Query<ProgressHandle> Ui::addProgress(ComponentConfig config) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<ProgressHandle> {
        return addComponent<ProgressHandle>(*state_, ComponentKind::progress, std::move(config), [&](auto c) { return state_->addProgress(std::move(c)); });
    });
}
Query<TabsHandle> Ui::addTabs(ComponentConfig config, std::vector<TabPage> pages) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<TabsHandle> {
        return addComponent<TabsHandle>(*state_, ComponentKind::tabs, std::move(config),
            [&](auto c) { return state_->addTabs(std::move(c), std::move(pages)); });
    });
}
Query<NavigationListHandle> Ui::addNavigationList(ComponentConfig config, std::vector<NavigationPage> pages, OptionValue initial) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<NavigationListHandle> {
        return addComponent<NavigationListHandle>(*state_, ComponentKind::navigationList, std::move(config),
            [&](auto c) { return state_->addNavigationList(std::move(c), std::move(pages), std::move(initial)); });
    });
}
Query<DropdownHandle> Ui::addDropdown(ComponentConfig config, std::vector<OptionItem> items) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<DropdownHandle> {
        return addComponent<DropdownHandle>(*state_, ComponentKind::dropdown, std::move(config),
            [&](auto c) { return state_->addDropdown(std::move(c), std::move(items)); });
    });
}
Query<ListHandle> Ui::addList(ComponentConfig config, std::vector<OptionItem> items) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<ListHandle> {
        return addComponent<ListHandle>(*state_, ComponentKind::list, std::move(config),
            [&](auto c) { return state_->addList(std::move(c), std::move(items)); });
    });
}
Query<TooltipHandle> Ui::addTooltip(std::string id, ComponentHandle source, std::u16string text, unsigned delayMs) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<TooltipHandle> {
        if (auto access=state_->creationAccess(); !access) return {access.status,access.message,std::nullopt};
        if (auto valid = state_->validateCreationId(id); !valid)
            return rejectCreation<TooltipHandle>(*state_, "Ui::addTooltip", id, std::move(valid.message));
        try {
            auto sourceId = state_->layoutId(source);
            auto handle = state_->addTooltip(std::move(source), std::move(text), delayMs);
            state_->tooltipIds.emplace(*sourceId, id);
            state_->overlayIds.emplace(std::move(id), "tooltip");
            return {Status::ok, {}, std::move(handle)};
        } catch (const std::invalid_argument& error) {
            return rejectCreation<TooltipHandle>(*state_, "Ui::addTooltip", id, detail::utf16FromUtf8(error.what()));
        }
    });
}
Query<DialogHandle> Ui::addDialog(std::string id, std::vector<ComponentHandle> members, ComponentHandle initial, ButtonHandle fallback, std::function<void(bool)> result, std::optional<LabelHandle> name) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<DialogHandle> {
        if (auto access=state_->creationAccess(); !access) return {access.status,access.message,std::nullopt};
        if (auto valid = state_->validateCreationId(id); !valid)
            return rejectCreation<DialogHandle>(*state_, "Ui::addDialog", id, std::move(valid.message));
        try {
            auto handle = state_->addDialog(id, std::move(members), initial, fallback, std::move(result), std::move(name));
            state_->overlayIds.emplace(std::move(id), "dialog");
            return {Status::ok, {}, std::move(handle)};
        } catch (const std::invalid_argument& error) {
            return rejectCreation<DialogHandle>(*state_, "Ui::addDialog", id, detail::utf16FromUtf8(error.what()));
        }
    });
}
Result Ui::addShortcut(Shortcut chord, ButtonHandle target, ComponentHandle scope) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        return state_->addShortcut(chord, std::move(target), std::move(scope));
    });
}
Result Ui::connectConfirmation(ButtonHandle button, std::vector<ConfirmField> fields,
        std::function<ConfirmationResult(const std::vector<ConfirmFieldChange>&)> submit) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        return state_->connectConfirmation(std::move(button), std::move(fields), std::move(submit));
    });
}
Result Ui::onChange(std::function<void()> callback) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        if (auto access = state_->mutationAccess(); !access) return access;
        state_->onChange(std::move(callback));
        return {};
    });
}
MotionPreference Ui::motionPreference() const { return state_->motionPreference(); }
Result Ui::onMotionPreferenceChange(std::function<void(MotionPreference)> callback) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        return state_->onMotionPreferenceChange(std::move(callback));
    });
}
Result Ui::simulateFrame(std::chrono::steady_clock::duration advance) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        return state_->simulateFrame(advance);
    });
}
Result Ui::simulateSystemMotion(MotionPreference preference) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        return state_->simulateSystemMotion(preference);
    });
}
Result Ui::setPresentation(const PresentationSettings& settings) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        return state_->setPresentation(settings);
    });
}
Query<bool> Ui::animating() const {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<bool> {
        return state_->animating();
    });
}
Query<std::optional<HoverTarget>> Ui::hover() const {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<std::optional<HoverTarget>> {
        return state_->hoverQuery();
    });
}
Result Ui::simulateHover(const ComponentHandle& target, std::optional<OptionValue> item) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        auto id = state_->layoutId(target);
        if (!id) return {Status::notFound, u"Component no longer exists"};
        return state_->simulateHover(*id, item);
    });
}
Result Ui::clearSimulatedHover() {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        return state_->clearSimulatedHover();
    });
}
const PresentationSettings& Ui::presentation() const { return state_->presentation(); }
Result Ui::setPaletteOverrides(std::vector<PaletteOverride> overrides) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        return state_->setPaletteOverrides(std::move(overrides));
    });
}
const std::vector<PaletteOverride>& Ui::paletteOverrides() const { return state_->paletteOverrides(); }
Query<Palette> Ui::effectivePalette(const Appearance& appearance, const ThemeVariant& variant) const {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Query<Palette> {
        return state_->queryPalette(appearance, variant);
    });
}
Result Ui::bindAppearance(const Appearance* appearance) {
    return detail::UiState::publicOperation(state_.get(), [&]() -> Result {
        if (auto access = state_->mutationAccess(); !access) return access;
        state_->bindAppearance(appearance);
        return {};
    });
}

bool Ui::focusIndicatorVisible() const { return state_->focusIndicatorVisible(); }
detail::UiState& detail::access(Ui& ui) { return *ui.state_; }
const detail::UiState& detail::access(const Ui& ui) { return *ui.state_; }

}

namespace isoduo {
void detail::UiState::semanticFrame(const Frame& frame) {
    OperationScope operation(this);
    semanticBounds_.clear(); semanticOptions_.clear(); semanticOrder_.clear(); semanticPositions_.clear();
    auto store = [&](const Placement& p) {
        auto rect = intersect(p.bounds, p.clip);
        // An open dropdown panel repeats its dropdown's id; only its option rectangles are kept.
        // Modal dialog members are popups too, but they are ordinary components with their own bounds.
        if (!p.dropdownPanel && rect.w > 0 && rect.h > 0) semanticBounds_[p.id] = rect;
        if (!p.dropdownPanel) { semanticOrder_.push_back(p.id); semanticPositions_[p.id] = p.bounds; }
        auto& options = semanticOptions_[p.id];
        if (p.dropdownPanel) {
            options.assign(dropdowns_.at(p.id).options.size(), {});
            for (std::size_t i=0; i<p.options.size(); ++i) options[p.optionStart+i] = intersect(p.options[i], p.clip);
        } else for (auto option : p.options) options.push_back(intersect(option, p.clip));
        for (const auto& control : controls_) {
            if (control.target != p.id || removalPending(control.id)) continue;
            const std::vector<Line>* lines = nullptr;
            if (control.labelKind == LabelKind::name) lines = &p.labelLines;
            else if (control.labelKind == LabelKind::description) lines = &p.descriptionLines;
            else if (control.labelKind == LabelKind::error) lines = &p.errorLines;
            if (!lines) continue;
            for (const auto& line : *lines) {
                auto r = intersect(line.bounds, p.clip);
                if (r.w <= 0 || r.h <= 0) continue;
                auto it = semanticBounds_.find(control.id);
                if (it == semanticBounds_.end()) semanticBounds_[control.id] = r;
                else {
                    auto old = it->second; int x = std::min(old.x, r.x), y = std::min(old.y, r.y);
                    it->second = {x, y, std::max(old.x + old.w, r.x + r.w) - x, std::max(old.y + old.h, r.y + r.h) - y};
                }
            }
        }
    };
    for (const auto& p : frame.items) store(p);
    for (const auto& p : frame.overlays) {
        if (p.tooltip) {
            auto id = tooltipIds.find(p.id);
            if (id != tooltipIds.end()) { auto r = intersect(p.bounds, p.clip); if (r.w > 0 && r.h > 0) semanticBounds_[id->second] = r; }
        } else if (!p.menu) store(p);
    }
    menuFrame(frame);
    if (frame.modal && !activeDialog_.empty()) semanticBounds_[activeDialog_] = frame.modalPanel;
#ifndef NDEBUG
    for (const auto& id : semanticOrder_) {
        auto c = find(id); auto s = describe(id);
        if (c && s && componentType(c->kind).needsName() && s->name.empty() && diagnosedNames_.insert(id).second)
        {
            auto message = id + " has no name";
            diagnosticMessages.push_back(message);
            outputDiagnostic(message);
        }
    }
#endif
}
std::string detail::UiState::semanticPage(std::string_view id) const {
    auto c = find(id); if (!c) return {};
    if (c->page == "dialog") return "modal";
    auto it = pageMembers_.find(id);
    if (it == pageMembers_.end()) return "shared";
    return tabs_.at(it->second.first).pages[it->second.second].value.id;
}
Query<NodeSnapshot> SemanticTree::get(const NodeRef& ref) const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<NodeSnapshot> {
        auto& u = *state_;
        if (std::this_thread::get_id() != u.owner_) return {Status::wrongThread, {}, {}};
        if (u.stopped()) return {Status::failed, {}, {}};
        if (auto menu = u.menuNode(ref)) return *menu;
        auto c = u.find(ref.id);
        if (!c) {
            auto overlay = u.overlayIds.find(ref.id);
            if (overlay == u.overlayIds.end() || ref.item) return {Status::notFound, {}, {}};
            NodeSnapshot n; n.ref = ref; n.role = overlay->second == "dialog" ? Role::dialog : Role::tooltip;
            auto [instance, inserted] = u.semanticInstances_.try_emplace(ref.id, 0);
            if (inserted) instance->second = ++u.nextSemanticInstance_;
            n.instance = instance->second;
            if (n.role == Role::dialog) {
                n.hidden = !u.modal_ || u.activeDialog_ != ref.id;
                const auto& label = u.dialogs_.at(ref.id).nameLabel;
                if (!label.empty() && u.find(label)) { n.name = u.text(label); n.labelledBy.push_back({label}); }
            }
            else for (const auto& [source, id] : u.tooltipIds) if (id == ref.id) {
                auto tip = u.tooltips_.find(source);
                if (tip != u.tooltips_.end()) { n.name = tip->second.text; n.hidden = !tip->second.visible; }
            }
            auto bounds = u.semanticBounds_.find(ref.id);
            if (!n.hidden && bounds != u.semanticBounds_.end()) { n.bounds = bounds->second; n.visible = true; }
            if (n.role == Role::dialog && !n.hidden && !u.rendererFailed_) n.verbs.push_back(Verb::cancel);
            return {Status::ok, {}, n};
        }
        if (u.removalPending(ref.id)) return {Status::notFound, {}, {}};
        return u.semanticNode(ref, *u.describe(ref.id));
    });
}
Query<NodeSnapshot> detail::UiState::semanticNode(const NodeRef& ref, const ComponentSnapshot& s) {
    auto& u = *this;
    const auto* c = find(ref.id);
    NodeSnapshot n;
    n.ref = ref; n.role = detail::componentType(c->kind).role();
    auto [instance, inserted] = u.semanticInstances_.try_emplace(ref.id, 0);
    if (inserted) instance->second = ++u.nextSemanticInstance_;
    n.instance = instance->second;
    n.hidden = u.available(ref.id, true).status == Status::hidden;
    n.blockedByModal = u.modal_ && c->page != "dialog";
    if (!ref.item) {
        // Component nodes copy the owning common part; options start from defaults below.
        static_cast<CommonState&>(n) = static_cast<const CommonState&>(s);
        if (!n.hidden) { auto bounds = u.semanticBounds_.find(ref.id); if (bounds != u.semanticBounds_.end()) n.bounds = bounds->second; }
        for (const auto& id : s.labels) { auto label = u.find(id); if (label && label->labelKind == LabelKind::name) n.labelledBy.push_back({id}); else if (label && (label->labelKind == LabelKind::description || label->labelKind == LabelKind::error)) n.describedBy.push_back({id}); }
        detail::componentType(c->kind).describeNode(u, *c, s, ref, n);
    } else {
        auto it = std::find_if(s.items.begin(), s.items.end(), [&](const auto& o) { return o.value == *ref.item; });
        if (it == s.items.end()) return {Status::notFound, {}, {}};
        if (auto itemRole = detail::componentType(c->kind).itemRole()) n.role = *itemRole;
        else return {Status::notFound, {}, {}};
        n.name = it->label; n.selected = it->selected; n.enabled = it->enabled; n.invalid = it->invalid;
        n.focusable = s.focusable && it->enabled && (!detail::componentType(c->kind).opensPopup() || s.expanded);
        n.focused = n.focusable && s.focused && detail::focusOption(s) == ref.item;
        n.bounds.reset(); auto pos = static_cast<size_t>(it - s.items.begin()); auto rects = u.semanticOptions_.find(ref.id);
        if (!n.hidden && (!detail::componentType(c->kind).opensPopup() || s.expanded) && rects != u.semanticOptions_.end() && pos < rects->second.size()) { auto r = rects->second[pos]; if (r.w > 0 && r.h > 0) n.bounds = r; }
        n.visible = n.bounds.has_value();
        n.verbs = it->enabled ? u.snapshotVerbs(*c, s, true) : std::vector<Verb>{};
    }
    return {Status::ok, {}, n};
}
NodeRef detail::UiState::semanticParent(const NodeRef& ref) const {
    if (ref.id.empty()) return {};
    if (ref.item) return NodeRef{ref.id};
    if (auto owner = detail::menuOwnerId(ref.id)) return NodeRef{std::string(*owner)};
    if (auto dialog = dialogFor(ref.id)) return NodeRef{std::string(*dialog)};
    return {};
}
Query<std::vector<NodeRef>> SemanticTree::children(const NodeRef& parent) const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<std::vector<NodeRef>> {
        auto& u = *state_;
        if (std::this_thread::get_id() != u.owner_) return {Status::wrongThread, {}, {}};
        if (u.stopped()) return {Status::failed, {}, {}};
        if (auto menu = u.menuChildren(parent)) return {Status::ok, {}, *menu};
        std::vector<NodeRef> result;
        if (parent.id.empty() && !parent.item) {
            for (const auto& c : u.controls_) if (c.page != "dialog" && !u.removalPending(c.id)) result.push_back({c.id});
            for (const auto& [id, type] : u.overlayIds) result.push_back({id});
            std::stable_sort(result.begin(), result.end(), [&](const NodeRef& a, const NodeRef& b) {
                auto ai = u.semanticPositions_.find(a.id), bi = u.semanticPositions_.find(b.id);
                if (ai == u.semanticPositions_.end()) return false;
                if (bi == u.semanticPositions_.end()) return true;
                return ai->second.y != bi->second.y ? ai->second.y < bi->second.y : ai->second.x < bi->second.x;
            });
        } else {
            auto node = get(parent); if (!node) return {node.status, node.message, {}};
            if (!parent.item && node.get()->role == Role::dialog) {
                const auto& members = u.dialogs_.at(parent.id).members;
                for (const auto& c : u.controls_)
                    if (std::find(members.begin(), members.end(), c.id) != members.end() && !u.removalPending(c.id)) result.push_back({c.id});
            } else if (!parent.item) {
                auto s = u.describe(parent.id); if (s) for (const auto& o : s->items) result.push_back({parent.id, o.value});
                if (u.menu_ && u.menu_->target == parent.id) result.push_back({detail::makeMenuNodeId(parent.id)});
            }
        }
        return {Status::ok, {}, result};
    });
}
Query<bool> SemanticTree::animating() const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<bool> {
        return state_->animating();
    });
}
Query<Palette> SemanticTree::effectivePalette() const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<Palette> {
        auto& u = *state_;
        if (std::this_thread::get_id() != u.owner_) return {Status::wrongThread, {}, {}};
        if (u.stopped()) return {Status::failed, {}, {}};
        if (!u.boundAppearance()) return {Status::notFound, u"No appearance is bound to this Ui", {}};
        return {Status::ok, {}, u.effectivePalette(*u.boundAppearance())};
    });
}
Query<std::optional<NodeRef>> SemanticTree::hover() const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<std::optional<NodeRef>> {
        auto target = state_->hoverQuery();
        if (!target) return {target.status, target.message, std::nullopt};
        if (!*target.get()) return {Status::ok, {}, std::optional<NodeRef>{}};
        return {Status::ok, {}, std::optional<NodeRef>{NodeRef{(*target.get())->id, (*target.get())->item}}};
    });
}
Result SemanticTree::clearSimulatedHover() {
    return detail::UiState::publicOperation(state_, [&]() -> Result {
        return state_->clearSimulatedHover();
    });
}
Query<Color> SemanticTree::textColor(const NodeRef& ref, std::string_view name) const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<Color> {
        auto& u = *state_;
        if (std::this_thread::get_id() != u.owner_) return {Status::wrongThread, {}, {}};
        if (u.stopped()) return {Status::failed, {}, {}};
        if (ref.item || !u.find(ref.id) || u.removalPending(ref.id)) return {Status::notFound, {}, {}};
        if (!u.isRich(ref.id)) return {Status::notSupported, u"Not a rich text field", {}};
        if (auto named = u.namedColor(ref.id, name)) return {Status::ok, {}, *named};
        if (!u.boundAppearance()) return {Status::notFound, u"No appearance is bound to this Ui", {}};
        return {Status::ok, {}, u.effectivePalette(*u.boundAppearance()).text};
    });
}
Query<TextSpan> SemanticTree::textUnit(std::string_view id, TextUnitKind unit, unsigned offset) const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<TextSpan> {
        auto n = get({std::string(id)}); if (!n) return {n.status, n.message, std::nullopt};
        if (n.get()->role != Role::textField) return {Status::notSupported, {}, std::nullopt};
        return unit == TextUnitKind::word ? state_->wordAt(id, offset) : state_->paragraphAt(id, offset);
    });
}
Query<unsigned> SemanticTree::wordStop(std::string_view id, unsigned offset, bool forward) const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<unsigned> {
        auto n = get({std::string(id)}); if (!n) return {n.status, n.message, std::nullopt};
        if (n.get()->role != Role::textField) return {Status::notSupported, {}, std::nullopt};
        return state_->wordStop(id, offset, forward);
    });
}
Query<std::u16string> SemanticTree::text(std::string_view id) const {
    return detail::UiState::publicOperation(state_, [&]() -> Query<std::u16string> {
        auto n = get({std::string(id)}); if (!n) return {n.status, n.message, {}};
        if (n.get()->role != Role::textField) return {Status::notSupported, {}, {}};
        return {Status::ok, {}, n.get()->value};
    });
}
std::vector<NodeSnapshot> detail::UiState::semanticSnapshot() {
    SemanticTree tree(*this); std::vector<NodeSnapshot> nodes;
    auto visit = [&](auto&& self, const NodeRef& parent, const ComponentSnapshot* owner) -> void {
        auto children = tree.children(parent); if (!children) return;
        for (const auto& ref : *children.get()) {
            // Options share their owner's component description for this capture. Rebuilding
            // its entire items vector per option made event capture quadratic in allocations.
            auto node = ref.item && owner ? semanticNode(ref, *owner) : tree.get(ref);
            if (!node) continue;
            nodes.push_back(*node.get());
            if (ref.item) continue;  // option and menu-item nodes are leaves
            const auto description = find(ref.id) ? describe(ref.id) : std::nullopt;
            self(self, ref, description ? &*description : nullptr);
        }
    };
    visit(visit, {}, nullptr); return nodes;
}
void detail::UiState::semanticDiff() {
    const bool wasEmpty = semanticPending_.empty();
    auto after = semanticSnapshot();
    std::vector<SemanticEvent> changes;
    auto emit = [&](SemanticEventKind kind, NodeRef ref, std::string property = {}, std::optional<bool> hidden = {},
                    std::optional<std::uint64_t> instance = {}) {
        auto same = [&](const SemanticEvent& e) { return e.kind == kind && e.ref == ref && e.property == property; };
        if (std::none_of(changes.begin(), changes.end(), same))
            changes.push_back({kind, std::move(ref), std::move(property), hidden, {}, instance});
    };
    auto find = [](const auto& nodes, const NodeRef& ref) -> const NodeSnapshot* {
        auto i = std::find_if(nodes.begin(), nodes.end(), [&](const auto& n) { return n.ref == ref; });
        return i == nodes.end() ? nullptr : &*i;
    };
    auto deepestFocus = [](const auto& nodes) -> const NodeSnapshot* {
        const NodeSnapshot* component = nullptr;
        for (const auto& node : nodes) if (node.focused) {
            if (node.ref.item) return &node;
            component = &node;
        }
        return component;
    };
    const auto previousFocus = deepestFocus(semanticBefore_);
    const auto nextFocus = deepestFocus(after);
    if (nextFocus && (!previousFocus || previousFocus->ref != nextFocus->ref || previousFocus->instance != nextFocus->instance))
        emit(SemanticEventKind::focusChanged, nextFocus->ref, {}, {}, nextFocus->instance);
    // A menu's structure changes belong to the component that owns it.
    auto ownerOf = [](const NodeRef& ref) -> NodeRef {
        if (auto target = detail::menuOwnerId(ref.id)) return NodeRef{std::string(*target)};
        return ref.item ? NodeRef{ref.id} : NodeRef{};
    };
    for (const auto& old : semanticBefore_) {
        const auto* current = find(after, old.ref);
        if (old.role == Role::menu && (!current || old.instance != current->instance))
            changes.push_back({.kind = SemanticEventKind::menuClosed, .ref = old.ref,
                               .property = {}, .hidden = {}, .instance = old.instance});
        if (!current) emit(SemanticEventKind::structureChanged, ownerOf(old.ref));
    }
    for (const auto& node : after) if (!node.ref.item) {
        std::vector<NodeRef> beforeItems, afterItems;
        for (const auto& old : semanticBefore_) if (old.ref.item && old.ref.id == node.ref.id) beforeItems.push_back(old.ref);
        for (const auto& current : after) if (current.ref.item && current.ref.id == node.ref.id) afterItems.push_back(current.ref);
        if (beforeItems != afterItems) emit(SemanticEventKind::structureChanged, node.ref);
    }
    for (const auto& node : after) {
        auto old = find(semanticBefore_, node.ref);
        const bool added = !old || node.instance != old->instance;
        if (added && node.role == Role::menu)
            changes.push_back({.kind = SemanticEventKind::menuOpened, .ref = node.ref,
                               .property = {}, .hidden = {}, .instance = node.instance});
        if (added) {
            emit(SemanticEventKind::structureChanged, node.role == Role::menu ? ownerOf(node.ref) : node.ref.item ? NodeRef{node.ref.id} : NodeRef{});
            continue;
        }
        if (node.hidden != old->hidden) {
            if (node.role == Role::dialog || node.role == Role::tooltip)
                emit(SemanticEventKind::propertyChanged, node.ref, "hidden", node.hidden, node.instance);
            emit(SemanticEventKind::structureChanged, {});
        }
        auto property = [&](bool changed, const char* name) {
            if (changed) emit(SemanticEventKind::propertyChanged, node.ref, name, {}, node.instance);
        };
        property(node.name != old->name, "name"); property(node.value != old->value, "value");
        property(node.enabled != old->enabled, "enabled"); property(node.readOnly != old->readOnly, "readOnly");
        property(node.checked != old->checked, "checked"); property(node.selected != old->selected, "selected");
        property(node.expanded != old->expanded, "expanded"); property(node.invalid != old->invalid, "invalid");
        property(node.blockedByModal != old->blockedByModal, "blockedByModal");
        property(node.numericValue != old->numericValue, "numericValue");
        property(node.textAlign != old->textAlign, "textAlign"); property(node.justifyMethod != old->justifyMethod, "justifyMethod");
        property(node.lineSpacing != old->lineSpacing, "lineSpacing");
        property(node.paragraphSpacing != old->paragraphSpacing, "paragraphSpacing");
        property(node.styles != old->styles, "styles"); property(node.typingStyle != old->typingStyle, "typingStyle");
        property(node.wordSegmentation != old->wordSegmentation, "wordSegmentation");
        if (node.scroll && old->scroll) {
            property(node.scroll->firstLine != old->scroll->firstLine, "scrollLine");
            property(node.scroll->visibleLines != old->scroll->visibleLines, "visibleLines");
        }
        property(node.writingMode != old->writingMode, "writingMode"); property(node.verticalDigits != old->verticalDigits, "verticalDigits");
        if (node.role == Role::textField && node.value != old->value)
            changes.push_back({.kind = SemanticEventKind::textChanged, .ref = node.ref,
                               .property = {}, .hidden = {}, .textChange = SemanticTextChange{old->value, node.value},
                               .instance = node.instance});
        if (node.textSelection && old->textSelection && (node.textSelection->anchor != old->textSelection->anchor || node.textSelection->caret != old->textSelection->caret))
            emit(SemanticEventKind::textSelectionChanged, node.ref, {}, {}, node.instance);
        if (node.bounds != old->bounds) emit(SemanticEventKind::layoutChanged, {});
    }
    semanticBefore_.clear();
    semanticPending_.insert(semanticPending_.end(), std::make_move_iterator(changes.begin()), std::make_move_iterator(changes.end()));
    if (wasEmpty && !semanticPending_.empty() && semanticSchedule_) semanticSchedule_();
}
Query<Subscription> SemanticTree::subscribe(std::function<void(const SemanticEvent&)> callback) {
    return detail::UiState::publicOperation(state_, [&]() -> Query<Subscription> {
        if (auto access = state_->mutationAccess(); !access)
            return {access.status, std::move(access.message), {}};
        if (!callback) {
            auto rejected = state_->rejectUsage("SemanticTree::subscribe", u"A subscriber callback is required");
            return {rejected.status, std::move(rejected.message), {}};
        }
        const auto id = state_->nextSemanticSubscriber_ + 1;
        std::weak_ptr<void> lifetime = state_->lifetime_;
        auto* state = state_;
        auto entry = std::make_shared<std::function<void(const SemanticEvent&)>>(std::move(callback));
        auto subscription = Subscription([state, lifetime, id] {
            if (!lifetime.expired()) state->semanticSubscribers_.erase(id);
        });
        state_->semanticSubscribers_.emplace(id, std::move(entry));
        state_->nextSemanticSubscriber_ = id;
        return {Status::ok, {}, std::move(subscription)};
    });
}
void SemanticTree::dispatchEvents() {
    return detail::UiState::publicOperation(state_, [&] {
        auto& u = *state_;
        if (std::this_thread::get_id() != u.owner_ || u.stopped() || u.drawing_ || u.semanticDispatching_) return;
        u.semanticDispatching_ = true;
        struct Reset { bool& dispatching; ~Reset() { dispatching = false; } } reset{u.semanticDispatching_};
        for (unsigned round = 0; round < 64 && !u.semanticPending_.empty(); ++round) {
            auto batch = std::exchange(u.semanticPending_, {});
            for (const auto& event : batch) {
                // Keep callbacks alive through unsubscription without copying their state.
                auto subscribers = u.semanticSubscribers_;
                for (const auto& [id, callback] : subscribers) if (u.semanticSubscribers_.contains(id)) {
                    u.callApplication(detail::Stop{"SemanticTree::dispatchEvents: subscriber"}, std::array<bool*, 0>{},
                                      [&] { (*callback)(event); });
                    if (u.stopped()) return;
                }
            }
            u.commitRemovals();
            if (u.stopped()) return;
        }
        u.semanticDispatching_ = false;
        if (!u.semanticPending_.empty() && u.semanticSchedule_) u.semanticSchedule_();
    });
}
namespace {
bool matchesSemanticArgument(const detail::Component& control, Verb verb, const Argument& argument) {
    const bool text = control.kind == ComponentKind::textField;
    const bool label = control.kind == ComponentKind::label;
    const auto* number = std::get_if<int>(&argument);
    switch (verb) {
    case Verb::contextMenu:
        return std::holds_alternative<std::monostate>(argument) ||
               std::holds_alternative<MenuPosition>(argument) || std::holds_alternative<OptionValue>(argument);
    case Verb::setValue:
        if (text) return std::holds_alternative<std::u16string>(argument) || std::holds_alternative<RichText>(argument);
        return control.kind != ComponentKind::slider || number;
    case Verb::select:
        if (text) return std::holds_alternative<Selection>(argument);
        return !std::holds_alternative<OptionValue>(argument) || !detail::componentType(control.kind).itemRole();
    case Verb::paste: return !text || std::holds_alternative<std::u16string>(argument);
    case Verb::setStyle: return !text || std::holds_alternative<StyleEdit>(argument);
    case Verb::setTypingStyle: return !text || std::holds_alternative<TextStyle>(argument);
    case Verb::setWordSegmentation: return !text || std::holds_alternative<WordSegmentation>(argument);
    case Verb::selectWord:
    case Verb::selectParagraph:
    case Verb::doubleClick:
    case Verb::tripleClick: return !text || (number && *number >= 0);
    case Verb::scroll: return !text || !control.multiline || (number && *number >= 0);
    case Verb::setWritingMode: return !label || std::holds_alternative<WritingMode>(argument);
    case Verb::setVerticalDigits: return !label || number;
    case Verb::setTextAlign: return !supportsTextFlow(control.kind) || std::holds_alternative<TextAlign>(argument);
    case Verb::setJustifyMethod: return !supportsTextFlow(control.kind) || std::holds_alternative<JustifyMethod>(argument);
    case Verb::setLineSpacing: return !supportsTextFlow(control.kind) || std::holds_alternative<double>(argument);
    case Verb::setParagraphSpacing: return !supportsTextFlow(control.kind) || number;
    default: return true;
    }
}
}

Result SemanticTree::perform(const NodeRef& ref, Verb verb, Argument argument) {
    return detail::UiState::publicOperation(state_, [&]() -> Result {
        if (auto access = state_->mutationAccess(); !access) return access;
        auto rejectArgument = [&](bool readOnly) -> Result {
            if (auto result = state_->available(ref.id); !result) return result;
            if ((verb == Verb::setValue || verb == Verb::paste) && readOnly) return {Status::readOnly, {}};
            if (state_->textComposing(ref.id)) return {Status::busy, {}};
            return state_->rejectUsage("SemanticTree::perform", u"The argument does not match this semantic action", ref.id);
        };
        if (!ref.item && !state_->removalPending(ref.id))
            if (const auto* control = state_->find(ref.id); control && !matchesSemanticArgument(*control, verb, argument))
                return rejectArgument(control->readOnly);
        auto node = get(ref);
        if (!node) return {node.status, node.message};
        if (state_->rendererFailed_) return {Status::rendererFailed, {}};
        if (node.get()->role == Role::menu) return verb == Verb::cancel ? state_->closeMenu() : Result{Status::notSupported, {}};
        if (node.get()->role == Role::menuSeparator) return {Status::notSupported, {}};
        if (node.get()->role == Role::menuItem) {
            if (verb == Verb::invoke) return state_->menuExecute(ref.item->id);
            if (verb == Verb::focus || verb == Verb::hover) return state_->menuHighlight(ref.item->id);  // a menu row's hover is its highlight
            return {Status::notSupported, {}};
        }
        if (verb == Verb::hover) {
            if (node.get()->role == Role::dialog || node.get()->role == Role::tooltip) return {Status::notSupported, {}};
            return state_->simulateHover(ref.id, ref.item);
        }
        auto invalidArgument = [&] { return rejectArgument(node.get()->readOnly); };
        if (verb == Verb::contextMenu) {
            std::optional<MenuPosition> at; std::optional<OptionValue> item = ref.item;
            if (auto position = std::get_if<MenuPosition>(&argument)) at = *position;
            else if (auto value = std::get_if<OptionValue>(&argument)) item = *value;
            else if (!std::holds_alternative<std::monostate>(argument)) return invalidArgument();
            return state_->openMenu(ref.id, at, std::move(item));
        }
        const auto* control = state_->find(ref.id);
        const detail::ComponentType* type = control ? &detail::componentType(control->kind) : nullptr;
        if (type && !ref.item && verb == Verb::select && std::holds_alternative<OptionValue>(argument) && type->itemRole()) return invalidArgument();
        if (node.get()->role == Role::dialog && verb == Verb::cancel) return state_->settleDialog(ref.id, false);
        if (!type) return {Status::notSupported, {}};
        if (auto result = type->perform({*state_, ref, verb, argument, *node.get(), invalidArgument})) return *result;
        // The shared focus verb, for a type that did not take it itself.
        if (!ref.item && verb == Verb::focus && (type->canFocus() || node.get()->focusable)) return state_->focus(ref.id);
        if (verb == Verb::confirm && !ref.item && type->confirmPending(*state_, *control))
            return std::visit([](const auto& handle) -> Result {
                if constexpr (requires { handle.confirm(); }) return handle.confirm();
                else return {Status::notSupported, {}};
            }, state_->layoutHandle(ref.id));
        return {Status::notSupported, {}};
    });
}
}
