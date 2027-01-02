// The data connection engine (field_connection.hpp): the members of FieldConnection, which need UiState and so belong to the
// shared UI foundation (ADR 0024). They are instantiated here for every field kind, which is how the modules of those kinds
// call them without seeing the definition of UiState.
#include "field_connection.hpp"
#include "components/checkbox_state.hpp"
#include "components/dropdown_state.hpp"
#include "components/list_state.hpp"
#include "components/radio_group_state.hpp"
#include "components/slider_state.hpp"
#include "components/text_field.hpp"
#include "core_internal.hpp"
#include "rich_text.hpp"

#include <algorithm>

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
                const auto& text = TextFieldState::at(instance);
                read = text.source.hold();
                if (text.isRich()) site = FieldPolicy<Handle>::richReadSite;
                return {};
            })) return;
        auto [latest, current] = read.read(component, site);
        if (!latest || !current) return;

        bool repaint = connecting;
        if (component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
                auto& text = TextFieldState::at(instance);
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
        using Instance = FieldInstance<FieldConnection>;
        constexpr auto site = FieldPolicy<Handle>::readSite;
        typename ReadConnection<Read>::Reader reader;
        if (!component.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool) -> Result {
                reader = instance.require<Instance>().connection.source.hold();
                return {};
            })) return;
        auto [latest, current] = reader.read(component, site);
        if (!latest || !current) return;

        if (component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
                auto& field = instance.require<Instance>().connection;
                if constexpr (requires { field.policy.refusal(*latest); }) {
                    const auto refusal = field.policy.refusal(*latest);
                    if (!refusal.empty()) {
                        if (!field.errorBeforeRefusal) {
                            const auto shown = ui.errors_.find(component.id());
                            field.errorBeforeRefusal = shown == ui.errors_.end() ? std::u16string() : shown->second;
                        }
                        ui.storeError(component.id(), std::u16string(refusal));
                        return {};
                    }
                    if (field.errorBeforeRefusal) {
                        ui.storeError(component.id(), std::move(*field.errorBeforeRefusal));
                        field.errorBeforeRefusal.reset();
                    }
                }
                [[maybe_unused]] const bool changed = field.reconcile(component, std::move(*latest));
                if constexpr (std::is_same_v<Handle, SliderHandle>)
                    if (changed) ui.sliderLand(component.id());
                return {};
            })) component.invalidate();
    }
}
template <class Value, class Handle, class Write>
bool FieldConnection<Value, Handle, Write>::admits(const ComponentRead& component, Read& latest) const {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        if (!static_cast<const TextFieldState&>(*this).isRich()) return component.acceptsTextValue(latest.text);
        auto normalized = normalizeRichValue(std::move(latest), component.maxLength());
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
        (void)component.replaceRich(field.latestValue());  // a removed field has nothing to follow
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
        auto result = ui.submitField(component, false);
        component.invalidate();  // after the write, so the repaint also finds what the application updated in it
        return result;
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
    // Subscription and cancellation can retire this field or install another source before the first read.
    UiState& ui = UiState::foundationOf(component);
    bool current = false;
    const auto changed = +[](ComponentWrite& c) {
        if constexpr (std::is_same_v<Handle, ListHandle>) refreshListSource(c);
        else sourceChanged(c);
    };
    constexpr bool finishPending = std::is_same_v<Handle, TextFieldHandle> || std::is_same_v<Handle, ListHandle>;
    constexpr auto site = FieldPolicy<Handle>::sourceConnection;
    const auto installed = ReadConnection<Read>::replaceScoped(component, std::move(next),
        finishPending ? "replaceSource: unsubscribe" : site, changed,
        [](ComponentWrite::Instance& instance) -> ReadConnection<Read>& {
            return fieldAt<Handle>(instance).source;
        }, current, finishPending);
    if (!installed) return installed;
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
                TextFieldState::at(instance).connected = false;
                return {};
            })) sourceChanged(component, true);
    } else {
        if (component.updateInstance(site, [](ComponentWrite::Instance& instance) -> Result {
                fieldAt<Handle>(instance).connected = false;
                return {};
            })) sourceChanged(component, true);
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

    const ScopeExit finish{[&] {
        // This is execution cleanup. A pending or stopped original may still carry the flag.
        ui.cleanUpInstance(component, where, [](ComponentWrite::Instance& instance) {
            if (auto* state = instance.state<ListInstance>()) state->connection.submitting = false;
        });
    }};
    auto result = ui.callApplication(Stop{where}, std::array<bool*, 0>{}, retainApplication(writer, change));
    if (!result) return {Status::failed, u"Modification failed"};
    if (ui.stopped()) return {Status::failed, {}};
    return std::move(*result);
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::edit(ComponentWrite& component, Value next) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle> || !keepsDraft<Handle>) {
        (void)component; (void)next;
        throw std::logic_error("This field edits through its own operation");
    } else {
        using Instance = FieldInstance<FieldConnection>;
        constexpr auto site = "writeImmediately";
        std::optional<Change<Handle>> change;
        if (auto access = component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
                auto& field = instance.require<Instance>().connection;
                if (field.value == field.sourceValue && !field.submitting) field.origin = field.sourceValue;
                field.value = std::move(next);
                change = Change<Handle>{component.handle<Handle>(), field.value, field.origin};
                return {};
            }); !access) return access;
        component.invalidate();
        if (auto access = component.available(); !access) return access;
        if constexpr (std::is_same_v<Handle, SliderHandle>)
            if (component.readOnly()) return {Status::readOnly, u"Component is read only"};
        if constexpr (std::is_same_v<Handle, RadioGroupHandle> || std::is_same_v<Handle, DropdownHandle>)
            // The repaint request can disable or replace the chosen option while its component stays enabled.
            if (auto access = component.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool) -> Result {
                    const auto& items = instance.require<Instance>().connection.policy.items;
                    const auto found = std::ranges::find(items, *change->value, &OptionItem::value);
                    if (found == items.end()) return {Status::invalidValue, u"Unknown option"};
                    if (!found->enabled) return {Status::disabled, u"Option is disabled"};
                    return {};
                }); !access) return access;
        return submit(component, false, std::move(change));
    }
}
// The handle's confirm(): hand the draft to the confirmed write; a refusal shows its message on the field and focuses it.
// A text field also waits for its composition, and its write carries its styles (submitField).
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::checkConfirm(const ComponentRead& component, const UsageError& usage) {
    if (auto access = component.available(); !access) return access;
    bool confirmed = false, busy = false;
    if (auto access = component.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& field = fieldAt<Handle>(instance);
            confirmed = bool(field.confirmed);
            busy = field.submitting;
            if constexpr (std::is_same_v<Handle, TextFieldHandle>) busy = busy || field.composing();
            return {};
        }); !access) return access;
    if (!confirmed) return usage(u"No confirmed write is connected");
    if (busy || component.dispatching() || component.invoking())
        return {Status::busy, u"Operation is already executing"};
    return {};
}

template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::confirmDraft(ComponentWrite& component) {
    if constexpr (std::is_same_v<Handle, TextFieldHandle>) {
        return UiState::foundationOf(component).submitField(component, true);
    } else if constexpr (!keepsDraft<Handle>) {
        throw std::logic_error("A list keeps no draft");
    } else {
        return submit(component, true);
    }
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::submit(ComponentWrite& component, bool command,
        std::optional<Change<Handle>> change)
        requires (!std::is_same_v<Handle, TextFieldHandle> && keepsDraft<Handle>) {
    using Instance = FieldInstance<FieldConnection>;
    UiState& ui = UiState::foundationOf(component);
    const std::string_view site = command ? "confirmField: write" : "writeImmediately";
    std::shared_ptr<Write> writer;
    std::shared_ptr<const void> installation;
    if (auto access = component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
            auto& field = instance.require<Instance>().connection;
            if (field.submitting) return {};
            writer = (command ? field.confirmed : field.immediate).hold();
            if (!writer) return {};
            installation = field.source.installation();
            if (!change) change = Change<Handle>{component.handle<Handle>(), field.value, field.origin};
            field.submitting = true;
            return {};
        }); !access) return access;
    if (!writer) return ui.notify();

    const auto result = [&] {
        const ScopeExit finish{[&] {
            ui.cleanUpInstance(component, site, [](ComponentWrite::Instance& instance) {
                if (auto* state = instance.state<Instance>()) state->connection.submitting = false;
            });
        }};
        return ui.callApplication(Stop{site}, std::array{command ? &ui.invoking_ : nullptr},
                                  retainApplication(writer, *change));
    }();
    if (!result) return {Status::failed, u"Modification failed"};
    if (ui.stopped()) return {Status::failed, {}};

    bool current = false;
    component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
        auto& field = instance.require<Instance>().connection;
        current = field.source.installation() == installation;
        if (current && *result) field.origin = change->value;
        return {};
    });
    if (current) {
        component.setError(*result ? std::u16string{} : result->message);
        if (!*result && command) component.focus();
    }
    auto notification = ui.notify();
    return notification ? *result : notification;
}
template <class Value, class Handle, class Write>
Result FieldConnection<Value, Handle, Write>::checkUseLatest(const ComponentRead& component, const UsageError& usage) {
    constexpr bool text = std::is_same_v<Handle, TextFieldHandle>;
    if (auto access = text ? component.configurationAccess() : component.available(); !access) return access;
    bool connected = false;
    if (auto access = component.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
            connected = fieldAt<Handle>(instance).connected;
            return {};
        }); !access) return access;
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
                auto& field = TextFieldState::at(instance);
                latest = field.latestValue();
                rich = field.isRich();
                installation = field.source.installation();
                wasSubmitting = std::exchange(field.submitting, true);
                return {};
            }); !access) return access;

        const auto result = [&] {
            const ScopeExit finish{[&] {
                ui.cleanUpInstance(component, "useLatest: finish edit", [&](ComponentWrite::Instance& instance) {
                    if (auto* field = TextFieldState::from(instance)) field->submitting = wasSubmitting;
                });
            }};
            using TextField = TypeModule<TextFieldHandle>;
            if (rich) {
                auto value = latest;
                Query<RichText> normal;
                return component.perform(TextField::setRichValue(value, normal));
            }
            auto value = latest.text;
            return component.perform(TextField::setValue(value));
        }();
        if (!result) return result;
        bool current = false;
        component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
            auto& field = TextFieldState::at(instance);
            current = field.source.installation() == installation;
            if (current) field.acceptValue(std::move(latest));
            return {};
        });
        if (current) ui.setError(id, u"");
        return result;
    } else {
        using Instance = FieldInstance<FieldConnection>;
        bool changed = false;
        if (auto access = component.updateInstance("useLatest", [&](ComponentWrite::Instance& instance) -> Result {
                auto& field = instance.require<Instance>().connection;
                if constexpr (std::is_same_v<Handle, SliderHandle>)
                    if (field.value != field.sourceValue) ui.sliderLand(id);
                auto latest = field.shownFor(field.sourceValue);
                changed = field.value != latest;
                field.value = std::move(latest);
                field.origin = field.sourceValue;
                return {};
            }); !access) return access;
        if (changed) component.invalidate();
        component.setError(u"");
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
