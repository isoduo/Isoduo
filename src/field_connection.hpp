#pragma once
// The data connection engine (ADR 0003, ADR 0004) as a component module sees it: the state a writable field keeps, and the
// operations every field kind shares. A field kind is a checkbox, a radio group, a dropdown, a list, a slider or a text field.
//
// The engine owns the read source, its subscription, the draft triple and the write-back, including the flag that marks a
// write in progress (submitting). A kind without a draft (keepsDraft) leaves value and origin unused and has no edit, confirm
// or useLatest. A field's public connect*, confirm and useLatest only declare an operation and let the engine run it.
//
// This header reaches the shared UI foundation only through the component context (ADR 0024): every member a module calls
// takes a layer. The definitions that need UiState are field_connection.cpp's, instantiated there for each field kind, so no
// module includes the definition of UiState to use the engine.
#include "component_calls.hpp"
#include "component_context.hpp"
#include <functional>
#include <optional>
#include <stdexcept>
#include <variant>
#include <vector>

namespace isoduo::detail {
// What one field kind gives the data connection engine (FieldConnection). A source value is accepted and shown as it is
// unless the policy says otherwise:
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
    static constexpr std::string_view initialReadSite = "connectSource: slider read";  // connectSliderSource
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
// The write-back of a text field: a plain callback or, for a rich field, one that also takes the styles.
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

template <class Value, class Handle, class Write = std::function<Result(const Change<Handle>&)>>
struct FieldConnection : FieldDraft<Value, Handle> {
    // What the source reads: the field's value, except that a text field reads its text together with its styles.
    using Read = std::conditional_t<std::is_same_v<Handle, TextFieldHandle>, RichText, Value>;
    bool connected = false;            // the source has delivered a valid value
    bool submitting = false;           // a write of this field is running
    bool confirmationMember = false;   // a confirmation group's button writes it
    StoredCallback<Write> immediate, confirmed;
    StoredCallback<std::function<void()>> disconnect;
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
    InstalledSource<Read> source;
    Value sourceValue{}, origin{};  // the latest source value, the value the draft started from
    FieldPolicy<Handle> policy{};   // with what it needs of this component to judge a source value
    // While the policy refuses the source's value: the error the field showed before, to put back.
    std::optional<std::u16string> errorBeforeRefusal;
    // Replaces the source (replaceSource's rules) and reads the new one. The caller has validated it.
    Result connect(ComponentWrite& component, Source<Read> next);
    // Reads the source and reconciles, inside the caller's operation. A read that removed the component, or asked
    // to, changes nothing; a refused value changes only the field's error, which the next accepted value restores.
    void sourceChanged(ComponentWrite& component);
    // The immediate write of a kind without a draft, answering with the write's own result. The caller has admitted
    // it and says where a throwing write stops the UI.
    Result writeThrough(ComponentWrite& component, std::string_view where, const Change<Handle>& change);
    // A user edit the caller has admitted: it becomes the draft, and an immediate write runs.
    Result edit(ComponentWrite& component, Value next);
    // The two halves of a text field's edit, around the change its edit session makes to the draft: a new draft
    // starts from the source value (an unaccepted one keeps its origin), and an immediate write runs afterwards.
    void startDraft();
    Result writeDraft(ComponentWrite& component);
    // A confirmation group's two halves of a write: the change record of the draft (a rich field's carries its
    // styles), and, once the group's entry accepted the batch, that record's value as the new origin.
    ConfirmFieldChange draftChange(const Handle& handle) const;
    void acceptDraft(const ConfirmFieldChange& written);
    // The two halves of the handle's confirm(): hand the draft to the confirmed write; a refusal shows its message on the
    // field and focuses it. A text field also waits for its composition, and its write carries its styles.
    Result checkConfirm(const ComponentRead& component, const UsageError& usage) const;
    Result confirmDraft(ComponentWrite& component);
    // The two halves of the handle's useLatest(): the draft is dropped for the latest source value. A text field takes it as an
    // edit that is not written back, so history and styles follow; it may do so while only its configuration is accessible.
    Result checkUseLatest(const ComponentRead& component, const UsageError& usage) const;
    Result useLatest(ComponentWrite& component);
private:
    // The value the field shows for a source value: the value itself unless the policy has `shown`.
    Value shownFor(const Value& latest) const {
        if constexpr (requires { policy.shown(latest); }) return policy.shown(latest);
        else return latest;
    }
    // What a field kind answers for reconcile: whether it can hold a source value (a rich field puts it in its normal
    // form), whether it has no draft, and how it takes the source value over as one.
    bool admits(const ComponentRead& component, Read& latest) const;
    bool clean() const;
    void follow(ComponentWrite& component);
    // Without a draft the field follows the source; a draft, or a write in progress, is kept. Answers whether the
    // value this connection shows changed; never for a text field, whose edit session holds it.
    bool reconcile(ComponentWrite& component, Read latest);
};
using CheckboxConnection = FieldConnection<bool, CheckboxHandle>;
using RadioConnection = FieldConnection<std::optional<OptionValue>, RadioGroupHandle>;
using DropdownConnection = FieldConnection<std::optional<OptionValue>, DropdownHandle>;
// The connection's sourceValue is the selection the source last notified; reads that need the live one ask again.
using ListConnection = FieldConnection<std::optional<OptionValue>, ListHandle>;
using SliderConnection = FieldConnection<int, SliderHandle>;
// A text field's own state (components/text_field_state.hpp) is its connection.
struct TextFieldState;

// The instance state of a field type: its data connection (or a record derived from one), whose source
// subscription ends with the component.
template <class Connection> struct FieldInstance : InstanceState {
    Connection connection;
    void unsubscribe() override { if (connection.disconnect) connection.disconnect.get()(); }
};

// The connection a field kind keeps, by handle kind (the one place that pairs a kind with what its instance record keeps).
template <class Handle> struct FieldKind;
template <> struct FieldKind<CheckboxHandle> { using Connection = CheckboxConnection; };
template <> struct FieldKind<RadioGroupHandle> { using Connection = RadioConnection; };
template <> struct FieldKind<DropdownHandle> { using Connection = DropdownConnection; };
template <> struct FieldKind<ListHandle> { using Connection = ListConnection; };
template <> struct FieldKind<SliderHandle> { using Connection = SliderConnection; };
template <> struct FieldKind<TextFieldHandle> { using Connection = TextFieldState; };
template <class Handle> using ConnectionOf = typename FieldKind<Handle>::Connection;
// The connection of a component known to be a field of this kind; a missing one is an internal framework error.
template <class Handle> const ConnectionOf<Handle>& fieldAt(const ComponentRead& c) {
    if (const auto* state = c.state<FieldInstance<ConnectionOf<Handle>>>()) return state->connection;
    throw std::logic_error("Component has no field state");
}
template <class Handle> ConnectionOf<Handle>& fieldAt(ComponentWrite& c) {
    if (auto* state = c.state<FieldInstance<ConnectionOf<Handle>>>()) return state->connection;
    throw std::logic_error("Component has no field state");
}

// ---- The declarations behind the engine's operations; `name` is the public function's. Each takes the layers: a check step
// the read layer, an apply step the write layer.
// The source connection of every field kind but a text field, which declares its own for its plain and rich sources.
template <class Handle, class Value>
auto sourceOperation(Source<Value>& source) {
    return Operation{FieldPolicy<Handle>::sourceConnection,
        [&source](const ComponentRead& c, const UsageError& usage) -> Result {
            if (auto access = c.configurationAccess(); !access) return access;
            if (!source.read || !source.subscribe)
                return usage(std::u16string(FieldPolicy<Handle>::sourceRefusal));
            return {};
        },
        [&source](ComponentWrite& c) -> Result { return fieldAt<Handle>(c).connect(c, std::move(source)); }};
}
// The write paths every field that keeps a draft shares (#94).
template <class Handle, class Write>
auto fieldWriteOperation(Write write, bool immediate) {
    const bool provided = static_cast<bool>(write);
    return Operation{immediate ? "connectImmediate" : "connectConfirmed",
        [provided, immediate](const ComponentRead& c, const UsageError& usage) -> Result {
            if (auto access = c.configurationAccess(); !access) return access;
            if (!fieldAt<Handle>(c).acceptsWrite(immediate) || !provided)
                return usage(u"Provide a write callback for an ungrouped connected source");
            return {};
        },
        [immediate, write = std::move(write)](ComponentWrite& c) mutable -> Result {
            auto& field = fieldAt<Handle>(c);
            (immediate ? field.immediate : field.confirmed) = std::move(write);
            return {};
        }};
}
// The same under `name` (empty: the engine's), with a check of the kind's own that runs before the engine's.
template <class Handle, class Write, class Check>
auto checkedWriteOperation(Write write, bool immediate, std::string_view name, Check check) {
    auto shared = fieldWriteOperation<Handle>(std::move(write), immediate);
    return Operation{name.empty() ? shared.name : name,
        [check = std::move(check), validate = std::move(shared.validate)](const ComponentRead& c, const UsageError& usage) -> Result {
            if (auto result = check(c, usage); !result) return result;
            return validate(c, usage);
        },
        std::move(shared.apply)};
}
// The handle's confirm() and useLatest().
template <class Handle> auto confirmOperation(std::string_view name) {
    return Operation{name,
        [](const ComponentRead& c, const UsageError& usage) -> Result { return fieldAt<Handle>(c).checkConfirm(c, usage); },
        [](ComponentWrite& c) -> Result { return fieldAt<Handle>(c).confirmDraft(c); }};
}
template <class Handle> auto useLatestOperation(std::string_view name) {
    return Operation{name,
        [](const ComponentRead& c, const UsageError& usage) -> Result { return fieldAt<Handle>(c).checkUseLatest(c, usage); },
        [](ComponentWrite& c) -> Result { return fieldAt<Handle>(c).useLatest(c); }};
}
}
