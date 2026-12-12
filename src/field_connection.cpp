// The data connection engine (field_connection.hpp): the members of FieldConnection, which need UiState and so belong to the
// shared UI foundation (ADR 0024). They are instantiated here for every field kind, which is how the modules of those kinds
// call them without seeing the definition of UiState.
#include "field_connection.hpp"
#include "components/checkbox_state.hpp"
#include "components/dropdown_state.hpp"
#include "components/list_state.hpp"
#include "components/radio_group_state.hpp"
#include "components/slider_state.hpp"
#include "components/text_field_state.hpp"
#include "core_internal.hpp"
#include "rich_text.hpp"

namespace isoduo::detail {
// A notification fired inside the first subscribe arrives before any source is installed: nothing to read yet, and
// connect reads the new source once it is installed (replaceSource). All field kinds share this sourceChanged path.
template <class Value, class Handle, class Write>
void FieldConnection<Value, Handle, Write>::sourceChanged(ComponentWrite& component) {
    if (!source.read) return;
    UiState& ui = UiState::foundationOf(component);
    const Id id = component.id();  // the read below is application code, which may add components and move this one
    const std::weak_ptr<void> lifetime = ui.componentLifetime(id);
    std::string_view site = FieldPolicy<Handle>::readSite;
    if constexpr (std::is_same_v<Handle, TextFieldHandle>)
        if (static_cast<const TextFieldState&>(*this).rich) site = FieldPolicy<Handle>::richReadSite;
    const auto read = source.read;  // shares the reader (connect): read may connect another source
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
    if (!admits(component, *latest)) return;
    [[maybe_unused]] const bool changed = reconcile(component, std::move(*latest));
    // A value the user did not move to shows at once.
    if constexpr (std::is_same_v<Handle, SliderHandle>)
        if (changed) ui.sliderLand(id);
    if (ui.invalidate_) ui.invalidate_();
}
template <class Value, class Handle, class Write>
bool FieldConnection<Value, Handle, Write>::admits(const ComponentRead& component, Read& latest) const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        const auto& record = *UiState::foundationOf(component).find(component.id());
        if (!static_cast<const TextFieldState&>(*this).rich) return validTextValue(record, latest.text);
        auto normalized = normalizeRichValue(std::move(latest), record.maxLength);
        if (!normalized) return false;
        latest = std::move(*normalized.get());
    }
    return true;
}
template <class Value, class Handle, class Write>
bool FieldConnection<Value, Handle, Write>::clean() const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) return static_cast<const TextFieldState&>(*this).sourceMatches();
    else return this->value == sourceValue;
}
template <class Value, class Handle, class Write>
void FieldConnection<Value, Handle, Write>::follow(ComponentWrite& component) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        auto& field = static_cast<TextFieldState&>(*this);
        if (field.session.composing) return;  // text being composed is a draft too
        origin = sourceValue;
        field.originSpans = field.sourceSpans;
        const Id id = component.id();
        UiState::foundationOf(component).replaceRich(id, RichText{sourceValue, field.sourceSpans});
    } else {
        this->value = shownFor(sourceValue);
        origin = sourceValue;
    }
}
// A rich field's styles are part of the source value and of the origin.
template <class Value, class Handle, class Write>
void FieldConnection<Value, Handle, Write>::startDraft() {
    if (!this->connected || this->submitting || !clean()) return;
    origin = sourceValue;
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        auto& field = static_cast<TextFieldState&>(*this);
        field.originSpans = field.sourceSpans;
    }
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::writeDraft(ComponentWrite& component) {
    // The write-back runs application code that may add components, which moves this one: keep its own copy of the id.
    UiState& ui = UiState::foundationOf(component);
    const Id id = component.id();
    UiState::OperationScope operation(&ui);
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        if (this->immediate && !this->submitting)
            return ui.submitField(id, static_cast<TextFieldState&>(*this), this->immediate.get(), false);
    }
    return ui.notify();
}
// Without a draft the field follows the source; a draft, or a write in progress, is kept. Answers whether the value this
// connection shows changed; never for a text field, whose edit session holds it.
template <class Value, class Handle, class Write>
bool FieldConnection<Value, Handle, Write>::reconcile(ComponentWrite& component, Read latest) {
    const bool untouched = !this->connected || clean();
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        static_cast<TextFieldState&>(*this).sourceSpans = std::move(latest.spans);
        sourceValue = std::move(latest.text);
    } else sourceValue = std::move(latest);
    this->connected = true;
    bool changed = false;
    if constexpr (keepsDraft<Handle>) {
        if (!untouched || this->submitting) return false;
        if constexpr (!std::is_same_v<Handle, TextFieldHandle>) changed = this->value != shownFor(sourceValue);
        follow(component);
    }
    return changed;
}
template <class Value, class Handle, class Write>
ConfirmFieldChange FieldConnection<Value, Handle, Write>::draftChange(const Handle& handle) const {
    if constexpr (!keepsDraft<Handle>) {
        throw std::logic_error("A list keeps no draft");
    } else if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        const auto& field = static_cast<const TextFieldState&>(*this);
        if (field.rich)
            return Change<TextFieldHandle, RichText>{handle, RichText{field.session.text, field.spans},
                                                     RichText{origin, field.originSpans}};
        return Change<TextFieldHandle>{handle, field.session.text, origin};
    } else {
        return Change<Handle>{handle, this->value, origin};
    }
}
template <class Value, class Handle, class Write>
void FieldConnection<Value, Handle, Write>::acceptDraft(const ConfirmFieldChange& written) {
    if constexpr (!keepsDraft<Handle>) {
        static_cast<void>(written);
    } else {
        if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
            if (const auto* rich = std::get_if<Change<TextFieldHandle, RichText>>(&written)) {
                origin = rich->value.text;
                static_cast<TextFieldState&>(*this).originSpans = rich->value.spans;
                return;
            }
        }
        origin = std::get<Change<Handle>>(written).value;
    }
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::connect(ComponentWrite& component, Source<Read> next) {
    // The source's subscription and reads run application code that may add components, which moves this one.
    UiState& ui = UiState::foundationOf(component);
    const Id id = component.id();
    // Installed shared, so a copy taken for one read calls the same reader: its state lasts, and a read that connects
    // another source does not destroy the reader that is running.
    if (next.read) next.read = [read = std::make_shared<decltype(next.read)>(std::move(next.read))] { return (*read)(); };
    auto changed = ui.sourceNotification(ui.componentLifetime(id), id, &UiState::fieldSourceChanged<Handle>);
    if (auto result = component.replaceSource(source, this->disconnect.get(), std::move(next),
                                              [&](const auto& s) { return s.subscribe(changed); }); !result)
        return result;
    this->connected = false;
    // A list is not read once its subscribe has asked for its removal.
    if (keepsDraft<Handle> || !ui.removalPending(id)) sourceChanged(component);
    if (!ui.stopped()) return {};
    return {Status::failed, keepsDraft<Handle> ? u"Source read failed" : u""};
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::writeThrough(ComponentWrite& component, std::string_view where,
                                                            const Change<Handle>& change) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        (void)component; (void)where; (void)change;
        throw std::logic_error("A text field writes through its session");
    } else {
    UiState& ui = UiState::foundationOf(component);
    const auto result = ui.callApplication(Stop{where}, std::array{&this->submitting},
                                           [&] { return this->immediate.get()(change); });
    if (!result) return {Status::failed, u"Modification failed"};
    if (ui.stopped()) return {Status::failed, {}};
    return *result;
    }
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::edit(ComponentWrite& component, Value next) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        (void)component; (void)next;
        throw std::logic_error("A text field edits through its session");
    } else {
    UiState& ui = UiState::foundationOf(component);
    // The write-back runs application code that may add components, which moves this one: keep its own copy of the id.
    const Id id = component.id();
    // A new draft starts from the source value; an unaccepted one keeps the origin it already has.
    if (this->value == sourceValue && !this->submitting) origin = sourceValue;
    this->value = std::move(next);
    // An immediate write runs now (unless one is already running); otherwise the change is only announced.
    const Change<Handle> change{component.handle<Handle>(), this->value, origin};
    if (ui.invalidate_) ui.invalidate_();
    if (!immediate || submitting) return ui.notify();
    const auto result = ui.callApplication(Stop{"writeImmediately"}, std::array{&submitting},
                                           [&] { return immediate.get()(change); });
    if (!result) return {Status::failed, u"Modification failed"};
    if (ui.stopped()) return {Status::failed, {}};
    if (*result) { origin = change.value; ui.setError(id, u""); }
    else ui.setError(id, result->message);
    auto notification = ui.notify(); return notification ? *result : notification;
    }
}
// The handle's confirm(): hand the draft to the confirmed write; a refusal shows its message on the field and focuses it.
// A text field also waits for its composition, and its write carries its styles (submitField).
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::checkConfirm(const ComponentRead& component, const UsageError& usage) const {
    if (auto access = component.available(); !access) return access;
    if (!confirmed) return usage(u"No confirmed write is connected");
    bool composing = false;
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) composing = static_cast<const TextFieldState&>(*this).session.composing;
    if (submitting || composing || component.dispatching() || component.invoking())
        return {Status::busy, u"Operation is already executing"};
    return {};
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::confirmDraft(ComponentWrite& component) {
    UiState& ui = UiState::foundationOf(component);
    const Id id = component.id();
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        return ui.submitField(id, static_cast<TextFieldState&>(*this), confirmed.get(), true);
    } else {
        Change<Handle> change{component.handle<Handle>(), this->value, origin};
        const auto result = ui.callApplication(Stop{"confirmField: write"}, std::array{&submitting, &ui.invoking_},
                                               [&] { return confirmed.get()(change); });
        if (!result) return {Status::failed, u"Modification failed"};
        if (ui.stopped()) return {Status::failed, {}};
        if (*result) { origin = change.value; ui.setError(id, u""); }
        else { ui.setError(id, result->message); ui.focus(id); }
        auto notification = ui.notify(); return notification ? *result : notification;
    }
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::checkUseLatest(const ComponentRead& component, const UsageError& usage) const {
    constexpr bool text = std::is_same_v<Handle, TextFieldHandle>;
    if (auto access = text ? component.configurationAccess() : component.available(); !access) return access;
    if (!connected) return usage(text ? u"Text source is not connected" : u"Source is not connected");
    return {};
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::useLatest(ComponentWrite& component) {
    UiState& ui = UiState::foundationOf(component);
    const Id id = component.id();
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        auto& field = static_cast<TextFieldState&>(*this);
        auto latest = sourceValue;
        auto latestSpans = field.sourceSpans;
        const bool wasSubmitting = submitting;
        submitting = true;
        auto result = field.rich ? ui.setRichValue(id, RichText{latest, latestSpans}) : ui.setValue(id, latest);
        submitting = wasSubmitting;
        if (result) {
            origin = std::move(latest);
            field.originSpans = std::move(latestSpans);
            ui.setError(id, u"");
        }
        return result;
    } else {
        if constexpr (std::is_same_v<Handle, DropdownHandle>) {
            this->value = policy.shown(sourceValue);
            origin = sourceValue;
            if (ui.invalidate_) ui.invalidate_();
        } else {
            if constexpr (std::is_same_v<Handle, SliderHandle>)
                if (this->value != sourceValue) ui.sliderLand(id);
            this->value = origin = sourceValue;
        }
        ui.setError(id, u"");
        return ui.notify();
    }
}

template struct FieldConnection<bool, CheckboxHandle>;
template struct FieldConnection<std::optional<OptionValue>, RadioGroupHandle>;
template struct FieldConnection<std::optional<OptionValue>, DropdownHandle>;
template struct FieldConnection<std::optional<OptionValue>, ListHandle>;
template struct FieldConnection<int, SliderHandle>;
template struct FieldConnection<std::u16string, TextFieldHandle, TextFieldWrite>;
}
