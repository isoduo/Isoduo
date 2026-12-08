#pragma once
// The member definitions of the data connection engine (UiState::FieldConnection) and the operations every field
// kind shares. Included by core.cpp and by the module of each field type (src/components/).
#include "core_internal.hpp"
#include "rich_text.hpp"

namespace isoduo {
// The source connection of every field kind but a text field, whose plain and rich sources share connectText.
template <class Handle, class Value>
auto detail::UiState::sourceOperation(const Handle& handle, Source<Value>& source) {
    return Operation{FieldPolicy<Handle>::sourceConnection,
        [&handle, &source](UiState& ui, const UsageError& usage) -> Result {
            if (auto access = ui.configurationAccess(handle.id_); !access) return access;
            if (!source.read || !source.subscribe)
                return usage(std::u16string(FieldPolicy<Handle>::sourceRefusal));
            return {};
        },
        [&handle, &source](UiState& ui) {
            return ui.fieldAt<Handle>(handle.id_).connect(ui, handle.id_, std::move(source));
        }};
}
// The write paths every field that keeps a draft shares (#94).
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
Result detail::UiState::FieldConnection<Value, Handle, Write>::connectSource(
        UiState& ui, const Handle& handle, Source<Value> next) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        if (ui.isRich(handle.id_)) return {Status::notSupported, u"A rich field connects with connect_rich_source"};
        return connectText(ui, handle.id_, std::move(next));
    } else {
        // The initial value is read before the semantic capture, and only for a source that is otherwise admitted.
        if constexpr (requires(FieldPolicy<Handle> judge, const Value& value) { judge.refusal(value); }) {
            if (auto access = ui.configurationAccess(handle.id_); !access) return access;
            if (next.read && next.subscribe)
                if (auto result = validateInitial(ui, handle, next, FieldPolicy<Handle>::sourceConnection); !result)
                    return result;
        }
        return ui.runOperation(handle.id_, CallChannel::typed, sourceOperation(handle, next));
    }
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::connectRichSource(
        UiState& ui, const Handle& handle, Source<RichText> next) {
    static_assert(std::is_same_v<Handle, TextFieldHandle>);
    if (auto result = ui.configurationAccess(handle.id_); !result) return result;
    if (!ui.isRich(handle.id_)) return {Status::notSupported, u"Not a rich text field"};
    return connectText(ui, handle.id_, std::move(next));
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::connectText(
        UiState& ui, const Id& id, TextFieldSource next) {
    const bool rich = std::holds_alternative<Source<RichText>>(next);
    return ui.runOperation(id, CallChannel::typed, Operation{
        rich ? FieldPolicy<Handle>::richSourceConnection : FieldPolicy<Handle>::sourceConnection,
        [&id, &next, rich](UiState& state, const UsageError& usage) -> Result {
            if (auto access = state.configurationAccess(id); !access) return access;
            if (!state.fieldOf<Handle>(id)) return {Status::notFound, std::u16string(componentGone)};
            if (std::visit([](const auto& s) { return s.read && s.subscribe; }, next)) return {};
            return usage(std::u16string(rich ? FieldPolicy<Handle>::richSourceRefusal : FieldPolicy<Handle>::sourceRefusal));
        },
        [&id, &next](UiState& state) -> Result {
            auto& field = state.fieldAt<Handle>(id);
            if (auto* plain = std::get_if<Source<std::u16string>>(&next))
                return field.connect(state, id, {[read = std::move(plain->read)] { return RichText{read(), {}}; },
                                                 std::move(plain->subscribe)});
            return field.connect(state, id, std::move(std::get<Source<RichText>>(next)));
        }});
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::connectWrite(UiState& ui, const Handle& handle,
        std::function<Result(const Change<Handle>&)> write, bool immediate) {
    const auto& id = handle.id_;
    if constexpr (std::is_same_v<Handle, TextFieldHandle>)
        if (ui.isRich(id))
            return {Status::notSupported, immediate ? u"A rich field connects with connect_rich_immediate"
                                                    : u"A rich field connects with connect_rich_confirmed"};
    return ui.runOperation(id, CallChannel::typed, fieldWriteOperation(id,
        [&id](UiState& state) -> auto& { return state.fieldAt<Handle>(id); }, Write{std::move(write)}, immediate));
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::connectRichWrite(
        UiState& ui, const Handle& handle, RichTextWrite write, bool immediate) {
    static_assert(std::is_same_v<Handle, TextFieldHandle>);
    const auto& id = handle.id_;
    if (auto result = ui.configurationAccess(id); !result) return result;
    if (!ui.isRich(id)) return {Status::notSupported, u"Not a rich text field"};
    if (!write) return ui.rejectUsage(immediate ? "TextFieldHandle::connectRichImmediate" : "TextFieldHandle::connectRichConfirmed",
                                      u"A write callback is required", id);
    return ui.runOperation(id, CallChannel::typed, fieldWriteOperation(id,
        [&id](UiState& state) -> auto& { return state.fieldAt<Handle>(id); }, Write{std::move(write)}, immediate));
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::confirm(
        UiState& ui, const Handle& handle, std::string_view operationName) {
    return ui.runOperation(handle.id_, CallChannel::typed, confirmOperation(handle, operationName));
}
template <class Value, class Handle, class Write>
Result detail::UiState::FieldConnection<Value, Handle, Write>::useLatest(
        UiState& ui, const Handle& handle, std::string_view operationName) {
    return ui.runOperation(handle.id_, CallChannel::typed, useLatestOperation(handle, operationName));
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
    // An immediate write runs now (unless one is already running); otherwise the change is only announced.
    const Change<Handle> change{handle, this->value, origin};
    if (ui.invalidate_) ui.invalidate_();
    if (!immediate || submitting) return ui.notify();
    const auto result = ui.callApplication(Stop{"writeImmediately"}, std::array{&submitting},
                                           [&] { return immediate(change); });
    if (!result) return {Status::failed, u"Modification failed"};
    if (ui.stopped()) return {Status::failed, {}};
    if (*result) { origin = change.value; ui.setError(handle.id_, u""); }
    else ui.setError(handle.id_, result->message);
    auto notification = ui.notify(); return notification ? *result : notification;
}
// The handle's confirm(): hand the draft to the confirmed write; a refusal shows its message on the field and focuses it.
// A text field also waits for its composition, and its write carries its styles (submitField).
template <class Handle> auto detail::UiState::confirmOperation(const Handle& handle, std::string_view name) {
    return Operation{name,
        [&handle](UiState& ui, const UsageError& usage) -> Result {
            if (auto access = ui.available(handle.id_); !access) return access;
            const auto& field = ui.fieldAt<Handle>(handle.id_);
            if (!field.confirmed) return usage(u"No confirmed write is connected");
            bool composing = false;
            if constexpr (std::is_same_v<Handle, TextFieldHandle>) composing = field.session.composing;
            if (field.submitting || composing || ui.dispatching_ || ui.invoking_)
                return {Status::busy, u"Operation is already executing"};
            return {};
        },
        [&handle](UiState& ui) -> Result {
            auto& f = ui.fieldAt<Handle>(handle.id_);
            if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
                return ui.submitField(handle.id_, f, f.confirmed, true);
            } else {
                Change<Handle> change{handle, f.value, f.origin};
                const auto result = ui.callApplication(Stop{"confirmField: write"},
                                                       std::array{&f.submitting, &ui.invoking_},
                                                       [&] { return f.confirmed(change); });
                if (!result) return {Status::failed, u"Modification failed"};
                if (ui.stopped()) return {Status::failed, {}};
                if (*result) { f.origin = change.value; ui.setError(handle.id_, u""); }
                else { ui.setError(handle.id_, result->message); ui.focus(handle.id_); }
                auto notification = ui.notify(); return notification ? *result : notification;
            }
        }};
}

// A text field takes the latest value as an edit that is not written back, so history and styles follow; it may do so
// while only its configuration is accessible.
template <class Handle> auto detail::UiState::useLatestOperation(const Handle& handle, std::string_view name) {
    return Operation{name,
        [&handle](UiState& ui, const UsageError& usage) -> Result {
            constexpr bool text = std::is_same_v<Handle, TextFieldHandle>;
            if (auto access = text ? ui.configurationAccess(handle.id_) : ui.available(handle.id_); !access) return access;
            if (!ui.fieldAt<Handle>(handle.id_).connected)
                return usage(text ? u"Text source is not connected" : u"Source is not connected");
            return {};
        },
        [&handle](UiState& ui) -> Result {
            const auto& id = handle.id_;
            auto& field = ui.fieldAt<Handle>(id);
            if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
                auto latest = field.sourceValue;
                auto latestSpans = field.sourceSpans;
                const bool wasSubmitting = field.submitting;
                field.submitting = true;
                auto result = field.rich ? ui.setRichValue(id, RichText{latest, latestSpans}) : ui.setValue(id, latest);
                field.submitting = wasSubmitting;
                if (result) {
                    field.origin = std::move(latest);
                    field.originSpans = std::move(latestSpans);
                    ui.setError(id, u"");
                }
                return result;
            } else {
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
            }
        }};
}
}
