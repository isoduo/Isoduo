#pragma once
// The member definitions of the data connection engine (UiState::FieldConnection) and the operations every field
// kind shares. Included by core.cpp and by the module of each field type (src/components/).
#include "core_internal.hpp"
#include "rich_text.hpp"

namespace isoduo {
// The write paths every field that keeps a draft shares (#94); the text field uses connectFieldWrite too.
template <class FieldAccess, class Write>
auto detail::UiState::fieldWriteOperation(const Id& id, FieldAccess field, Write write, bool immediate) {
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
    std::string_view site = FieldPolicy<Handle>::readSite;
    if constexpr (std::is_same_v<Handle, TextFieldHandle>)
        if (static_cast<const Field&>(*this).rich) site = FieldPolicy<Handle>::richReadSite;
    const auto read = source.read;  // a copy: read may connect another source
    auto latest = ui.readSource(read, site);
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
bool detail::UiState::FieldConnection<Value, Handle, Write>::admits(const UiState& ui, const Id& id, Read& latest) const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        const auto& control = *ui.find(id);
        if (!static_cast<const Field&>(*this).rich) return validTextValue(control, latest.text);
        auto normalized = normalizeRichValue(std::move(latest), control.maxLength);
        if (!normalized) return false;
        latest = std::move(*normalized.get());
    }
    return true;
}
template <class Value, class Handle, class Write>
bool detail::UiState::FieldConnection<Value, Handle, Write>::clean(const UiState& ui) const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) return ui.sourceMatches(static_cast<const Field&>(*this));
    else return this->value == sourceValue;
}
template <class Value, class Handle, class Write>
void detail::UiState::FieldConnection<Value, Handle, Write>::follow(UiState& ui, const Id& id) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        auto& field = static_cast<Field&>(*this);
        if (field.session.composing) return;  // text being composed is a draft too
        origin = sourceValue;
        field.originSpans = field.sourceSpans;
        ui.replaceRich(id, RichText{sourceValue, field.sourceSpans});
    } else {
        this->value = shownFor(sourceValue);
        origin = sourceValue;
    }
}
// A rich field's styles are part of the source value and of the origin.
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
ConfirmFieldChange detail::UiState::FieldConnection<Value, Handle, Write>::draftChange(const Handle& handle) const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        const auto& field = static_cast<const Field&>(*this);
        if (field.rich)
            return Change<TextFieldHandle, RichText>{handle, RichText{field.session.text, field.spans},
                                                     RichText{origin, field.originSpans}};
        return Change<TextFieldHandle>{handle, field.session.text, origin};
    } else return Change<Handle>{handle, this->value, origin};
}
template <class Value, class Handle, class Write>
void detail::UiState::FieldConnection<Value, Handle, Write>::acceptDraft(const ConfirmFieldChange& written) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        if (const auto* rich = std::get_if<Change<TextFieldHandle, RichText>>(&written)) {
            origin = rich->value.text;
            static_cast<Field&>(*this).originSpans = rich->value.spans;
            return;
        }
    }
    origin = std::get<Change<Handle>>(written).value;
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
    const auto refusal = ui.fieldAt<Handle>(id).policy.refusal(*initial);
    if (!refusal.empty()) return ui.rejectUsage(operationName, std::u16string(refusal), id);
    return {};
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::connect(UiState& ui, const Id& id, Source<Read> next) {
    auto changed = ui.sourceNotification(ui.componentLifetime(id), id, &UiState::fieldSourceChanged<Handle>);
    if (auto result = ui.replaceSource(source, this->disconnect, std::move(next),
                                       [&](const auto& s) { return s.subscribe(changed); }); !result)
        return result;
    this->connected = false;
    // A list is not read once its subscribe has asked for its removal.
    if (keepsDraft<Handle> || !ui.removalPending(id)) sourceChanged(ui, id);
    if (!ui.stopped()) return {};
    return {Status::failed, keepsDraft<Handle> ? u"Source read failed" : u""};
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::connectImmediateOnly(
        UiState& ui, const Id& id, Write write) {
    OperationScope operation(&ui, true);
    if (auto result = operation.beginConfigured(id, [&]() -> Result {
        // An installed source is enough: it need not have delivered a value yet.
        if (!ui.fieldAt<Handle>(id).source.read || !write)
            return ui.rejectUsage(FieldPolicy<Handle>::writeConnection, std::u16string(FieldPolicy<Handle>::writeRefusal), id);
        return {};
    }); !result) return result;
    ui.fieldAt<Handle>(id).immediate = std::move(write);
    return {};
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::writeThrough(
        UiState& ui, std::string_view where, const Change<Handle>& change) {
    const auto result = ui.callApplication(Stop{where}, std::array{&this->submitting},
                                           [&] { return this->immediate(change); });
    if (!result) return {Status::failed, u"Modification failed"};
    if (ui.stopped()) return {Status::failed, {}};
    return *result;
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
            const auto& field = ui.fieldAt<Handle>(handle.id_);
            if (!field.confirmed) return usage(u"No confirmed write is connected");
            if (field.submitting || ui.dispatching_ || ui.invoking_) return {Status::busy, u"Operation is already executing"};
            return {};
        },
        [&handle](UiState& ui) -> Result {
            auto& f = ui.fieldAt<Handle>(handle.id_);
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
            if (!ui.fieldAt<Handle>(handle.id_).connected) return usage(u"Source is not connected");
            return {};
        },
        [&handle](UiState& ui) -> Result {
            const auto& id = handle.id_;
            auto& field = ui.fieldAt<Handle>(id);
            if constexpr (std::is_same_v<Handle, DropdownHandle>) {
                field.value = field.policy.shown(field.sourceValue);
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
}
