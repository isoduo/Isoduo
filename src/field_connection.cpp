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
namespace {
using ListInstance = FieldInstance<ListConnection>;

void refreshListSource(ComponentWrite& component) {
    ReadConnection<std::optional<OptionValue>>::Reader read;
    if (!component.inspectInstance(FieldPolicy<ListHandle>::readSite,
            [&](const ComponentRead::Instance& instance, bool) -> Result {
                const auto* field = instance.state<ListInstance>();
                if (!field) throw std::logic_error("Component has no list state");
                read = field->connection.source.hold();
                return {};
            })) return;
    auto [latest, current] = std::exchange(read, {}).read(component, FieldPolicy<ListHandle>::readSite);
    if (!latest || !current) return;
    if (component.updateInstance(FieldPolicy<ListHandle>::readSite, [&](ComponentWrite::Instance& instance) -> Result {
            auto* field = instance.state<ListInstance>();
            if (!field) throw std::logic_error("Component has no list state");
            field->connection.sourceValue = std::move(*latest);
            field->connection.connected = true;
            return {};
        })) component.invalidate();
}
}
// All field kinds refresh through this path after installation or a current notification.
template <class Value, class Handle, class Write>
void FieldConnection<Value, Handle, Write>::sourceChanged(ComponentWrite& component, bool connecting) {
    UiState& ui = UiState::foundationOf(component);
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        ReadConnection<RichText>::Reader read;
        auto site = FieldPolicy<Handle>::readSite;
        if (!component.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool) -> Result {
                const auto& text = *TextFieldState::from(instance);
                read = text.source.hold();
                if (text.isRich()) site = FieldPolicy<Handle>::richReadSite;
                return {};
            })) return;
        auto [latest, current] = read.read(component, site);
        if (!latest || !current) return;

        bool repaint = connecting;
        if (component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
                auto& text = *TextFieldState::from(instance);
                if (!read.matches(text.source) || !text.admits(component, *latest)) return {};
                const bool follow = (!text.connected || text.sourceMatches()) && !text.submitting && !text.composing();
                text.receive(std::move(*latest));
                text.connected = true;
                if (follow) {
                    text.rememberSource();
                    text.refresh(text.latestValue());
                }
                repaint = true;
                return {};
            }) && repaint) component.invalidate();
    } else {
        const Id id = component.id();  // the read below is application code, which may add components and move this one
        const auto lifetime = component.lifetime();
        if (lifetime.expired()) return;
        auto [latest, current] = source.read(component, FieldPolicy<Handle>::readSite);
        if (!current || !latest || lifetime.expired() || ui.removalPending(id)) return;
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
        if (!admits(component, *latest)) {
            // Clearing connected can remove a conflict mark or disable editing in the open menu.
            // A later notification with unusable text leaves both alone.
            if (connecting && ui.invalidate_) ui.invalidate_();
            return;
        }
        [[maybe_unused]] const bool changed = reconcile(component, std::move(*latest));
        // A value the user did not move to shows at once.
        if constexpr (std::is_same_v<Handle, SliderHandle>)
            if (changed) ui.sliderLand(id);
        if (ui.invalidate_) ui.invalidate_();
    }
}
template <class Value, class Handle, class Write>
bool FieldConnection<Value, Handle, Write>::admits(const ComponentRead& component, Read& latest) const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        const auto& record = component.component();
        if (!static_cast<const TextFieldState&>(*this).isRich()) return validTextValue(record, latest.text);
        auto normalized = normalizeRichValue(std::move(latest), record.maxLength);
        if (!normalized) return false;
        latest = std::move(*normalized.get());
    }
    return true;
}
template <class Value, class Handle, class Write>
bool FieldConnection<Value, Handle, Write>::clean() const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) return static_cast<const TextFieldState&>(*this).sourceMatches();
    else return this->value == this->sourceValue;
}
template <class Value, class Handle, class Write>
void FieldConnection<Value, Handle, Write>::follow(ComponentWrite& component) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        auto& field = static_cast<TextFieldState&>(*this);
        if (field.composing()) return;  // text being composed is a draft too
        field.rememberSource();
        component.replaceRich(field.latestValue());
    } else {
        this->value = shownFor(this->sourceValue);
        this->origin = this->sourceValue;
    }
}
// A rich field's styles are part of the source value and of the origin.
template <class Value, class Handle, class Write>
void FieldConnection<Value, Handle, Write>::startDraft() {
    if (!this->connected || this->submitting || !clean()) return;
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) static_cast<TextFieldState&>(*this).rememberSource();
    else this->origin = this->sourceValue;
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::writeDraft(ComponentWrite& component) {
    // The write-back runs application code that may add components, which moves this one: keep its own copy of the id.
    UiState& ui = UiState::foundationOf(component);
    UiState::OperationScope operation(&ui);
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        return ui.submitField(component, false);
    } else return ui.notify();
}
// Without a draft the field follows the source; a draft, or a write in progress, is kept. Answers whether the value this
// connection shows changed; never for a text field, whose edit session holds it.
template <class Value, class Handle, class Write>
bool FieldConnection<Value, Handle, Write>::reconcile(ComponentWrite& component, Read latest) {
    const bool untouched = !this->connected || clean();
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        static_cast<TextFieldState&>(*this).receive(std::move(latest));
    } else this->sourceValue = std::move(latest);
    this->connected = true;
    bool changed = false;
    if constexpr (keepsDraft<Handle>) {
        if (!untouched || this->submitting) return false;
        if constexpr (!std::is_same_v<Handle, TextFieldHandle>) changed = this->value != shownFor(this->sourceValue);
        follow(component);
    }
    return changed;
}
template <class Value, class Handle, class Write>
ConfirmFieldChange FieldConnection<Value, Handle, Write>::draftChange(const Handle& handle) const {
    if constexpr (!keepsDraft<Handle>) {
        throw std::logic_error("A list keeps no draft");
    } else if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        return static_cast<const TextFieldState&>(*this).changeFor(handle);
    } else {
        return Change<Handle>{handle, this->value, this->origin};
    }
}
template <class Value, class Handle, class Write>
void FieldConnection<Value, Handle, Write>::acceptDraft(const ConfirmFieldChange& written) {
    if constexpr (!keepsDraft<Handle>) {
        static_cast<void>(written);
    } else if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        static_cast<TextFieldState&>(*this).acceptChange(written);
    } else {
        this->origin = std::get<Change<Handle>>(written).value;
    }
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::connect(ComponentWrite& component, Source<Read> next) {
    // The source's subscription and reads run application code that may add components, which moves this one.
    UiState& ui = UiState::foundationOf(component);
    bool current = false;
    if (auto result = source.replace(component, std::move(next), "replaceSource: unsubscribe",
            [](ComponentWrite& c) {
                if constexpr (std::is_same_v<Handle, ListHandle>) refreshListSource(c);
                else fieldAt<Handle>(c).sourceChanged(c);
            }, &current); !result) return result;
    if (!current) return {};
    if constexpr (std::is_same_v<Handle, ListHandle>) {
        if (component.updateInstance(FieldPolicy<ListHandle>::sourceConnection, [](ComponentWrite::Instance& instance) -> Result {
                auto* field = instance.state<ListInstance>();
                if (!field) throw std::logic_error("Component has no list state");
                field->connection.connected = false;
                return {};
            })) refreshListSource(component);
    } else if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        if (component.updateInstance(FieldPolicy<Handle>::sourceConnection, [](ComponentWrite::Instance& instance) -> Result {
                TextFieldState::from(instance)->connected = false;
                return {};
            })) sourceChanged(component, true);
    } else {
        this->connected = false;
        sourceChanged(component, true);
    }
    if (!ui.stopped()) return {};
    return {Status::failed, keepsDraft<Handle> ? u"Source read failed" : u""};
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::writeThrough(ComponentWrite& component, std::string_view where,
        const Change<Handle>& change) requires std::is_same_v<Handle, ListHandle> {
    UiState& ui = UiState::foundationOf(component);
    std::shared_ptr<Write> writer;
    if (auto access = component.updateInstance(where, [&](ComponentWrite::Instance& instance) -> Result {
            auto* state = instance.state<ListInstance>();
            if (!state) throw std::logic_error("Component has no list state");
            writer = state->connection.immediate.hold();
            state->connection.submitting = true;
            return {};
        }); !access) return access;

    struct Finish {
        UiState& ui;
        ComponentWrite& component;
        std::string_view where;
        ~Finish() {
            // This is execution cleanup. A pending or stopped original may still carry the flag.
            if (component.lifetime().expired()) return;
            const UiState::ComponentBorrow borrow(ui, where);
            if (auto* state = component.state<ListInstance>()) state->connection.submitting = false;
        }
    } finish{ui, component, where};
    auto result = ui.callApplication(Stop{where}, std::array<bool*, 0>{}, retainApplication(writer, change));
    if (!result) return {Status::failed, u"Modification failed"};
    if (ui.stopped()) return {Status::failed, {}};
    return std::move(*result);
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
    if (this->value == this->sourceValue && !this->submitting) this->origin = this->sourceValue;
    this->value = std::move(next);
    // An immediate write runs now (unless one is already running); otherwise the change is only announced.
    const Change<Handle> change{component.handle<Handle>(), this->value, this->origin};
    if (ui.invalidate_) ui.invalidate_();
    if (!immediate || submitting) return ui.notify();
    const auto installation = source.installation();
    const auto result = ui.callApplication(Stop{"writeImmediately"}, std::array{&submitting},
                                           retainApplication(immediate.hold(), change));
    if (!result) return {Status::failed, u"Modification failed"};
    if (ui.stopped()) return {Status::failed, {}};
    if (source.installation() == installation) {
        if (*result) { this->origin = change.value; ui.setError(id, u""); }
        else ui.setError(id, result->message);
    }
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
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) composing = static_cast<const TextFieldState&>(*this).composing();
    if (submitting || composing || component.dispatching() || component.invoking())
        return {Status::busy, u"Operation is already executing"};
    return {};
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::confirmDraft(ComponentWrite& component) {
    UiState& ui = UiState::foundationOf(component);
    const Id id = component.id();
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        return ui.submitField(component, true);
    } else {
        Change<Handle> change{component.handle<Handle>(), this->value, this->origin};
        const auto installation = source.installation();
        const auto result = ui.callApplication(Stop{"confirmField: write"}, std::array{&submitting, &ui.invoking_},
                                               retainApplication(confirmed.hold(), change));
        if (!result) return {Status::failed, u"Modification failed"};
        if (ui.stopped()) return {Status::failed, {}};
        if (source.installation() == installation) {
            if (*result) { this->origin = change.value; ui.setError(id, u""); }
            else { ui.setError(id, result->message); ui.focus(id); }
        }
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
        RichText latest;
        std::shared_ptr<const void> installation;
        bool rich = false;
        bool wasSubmitting = false;
        constexpr auto site = "TextFieldHandle::useLatest";
        if (auto access = component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
                auto& field = *TextFieldState::from(instance);
                latest = field.latestValue();
                rich = field.isRich();
                installation = field.source.installation();
                wasSubmitting = std::exchange(field.submitting, true);
                return {};
            }); !access) return access;

        const auto result = [&] {
            struct Finish {
                UiState& ui;
                ComponentWrite& component;
                bool previous;
                ~Finish() {
                    if (component.lifetime().expired()) return;
                    const UiState::ComponentBorrow borrow(ui, "useLatest: finish edit");
                    if (auto* instance = component.state<TextFieldState::Instance>())
                        instance->connection.submitting = previous;
                }
            } finish{ui, component, wasSubmitting};
            return rich ? ui.setRichValue(id, latest) : ui.setValue(id, latest.text);
        }();
        if (!result) return result;
        bool current = false;
        component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
            auto& field = *TextFieldState::from(instance);
            current = field.source.installation() == installation;
            if (current) field.acceptValue(std::move(latest));
            return {};
        });
        if (current) ui.setError(id, u"");
        return result;
    } else {
        if constexpr (std::is_same_v<Handle, DropdownHandle>) {
            this->value = policy.shown(this->sourceValue);
            this->origin = this->sourceValue;
            if (ui.invalidate_) ui.invalidate_();
        } else {
            if constexpr (std::is_same_v<Handle, SliderHandle>)
                if (this->value != this->sourceValue) ui.sliderLand(id);
            this->value = this->origin = this->sourceValue;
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
