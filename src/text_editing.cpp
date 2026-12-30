// The text editing services of the shared UI foundation: what the keyboard, the context menu, the pointer, the clipboard and
// the semantic tree call on a text field. A service that changes a field runs the declaration the typed handle uses (the text
// field module's operations, components/text_field.hpp) on the semantic channel, so no usage diagnostic is reported; the
// others use the field's editing operations. The module itself reaches none of these members: it asks for them through the
// component context.
#include "components/text_field.hpp"
#include "core_internal.hpp"
#include "field_connection.hpp"
#include "rich_text.hpp"
#include <array>
#include <stdexcept>

namespace isoduo {
namespace detail {
using TextFieldModule = TypeModule<TextFieldHandle>;

TextFieldState* UiState::textState(std::string_view id) {
    return TextFieldState::from(writeInstance(id));
}
const TextFieldState* UiState::textState(std::string_view id) const {
    return TextFieldState::from(readInstance(id));
}
bool UiState::textComposing(std::string_view id) const {
    bool composing = false;
    if (const auto* component = find(id))
        inspectOriginalInstance(identityOf(*component), "textComposing", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto* field = TextFieldState::from(instance);
            composing = field && field->composing();
            return {};
        });
    return composing;
}

// ---- Whole edits. For no typed handle (the semantic tree, useLatest): the semantic channel, so no usage diagnostic.
Result UiState::setValue(std::string_view id, std::u16string value) {
    return detail::publicBoundary(this, [&]() -> Result {
        const auto* component = find(id);
        if (!component) return {Status::notFound, std::u16string(componentGone)};
        return runOperation(identityOf(*component), CallChannel::semantic, TextFieldModule::setValue(value));
    }, "TextFieldHandle::setValue");
}
Result UiState::setRichValue(std::string_view id, RichText value) {
    Query<RichText> normal;
    return detail::publicBoundary(this, [&]() -> Result {
        const auto* component = find(id);
        if (!component) return {Status::notFound, std::u16string(componentGone)};
        return runOperation(identityOf(*component), CallChannel::semantic, TextFieldModule::setRichValue(value, normal));
    }, "TextFieldHandle::setRichValue");
}
Result UiState::submitField(ComponentWrite& component, bool command) {
    const auto identity = *component.identity_;
    const auto& id = identity.id_;
    std::shared_ptr<TextFieldWrite> writer;
    std::shared_ptr<const void> installation;
    std::optional<ConfirmFieldChange> change;
    constexpr auto site = "submitField: write";
    if (auto access = component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
            auto& field = *TextFieldState::from(instance);
            if (field.submitting) return {};
            writer = command ? field.confirmed.hold() : field.immediate.hold();
            if (!writer) return {};
            installation = field.source.installation();
            change = field.changeFor(handleFor<TextFieldHandle>(id));
            field.submitting = true;
            return {};
        }); !access) return access;
    if (!writer) return notify();

    const auto result = [&] {
        struct Finish {
            UiState& ui;
            const ComponentIdentity& identity;
            ~Finish() {
                // Execution cleanup is required even when the original is pending or the UI stopped.
                ui.cleanUpInstance(identity, "submitField: finish write", [](ComponentWrite::Instance& instance) {
                    TextFieldState::from(instance)->submitting = false;
                });
            }
        } finish{*this, identity};
        return callApplication(Stop{site}, std::array{command ? &invoking_ : nullptr}, [&] {
            if (const auto* rich = std::get_if<RichTextWrite>(&writer->callback))
                return (*rich)(std::get<Change<TextFieldHandle, RichText>>(*change));
            return std::get<PlainTextWrite>(writer->callback)(std::get<Change<TextFieldHandle>>(*change));
        });
    }();
    if (!result) return {Status::failed, u"Modification failed"};
    if (stopped()) return {Status::failed, {}};
    bool current = false;
    component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
        auto& field = *TextFieldState::from(instance);
        current = field.source.installation() == installation;
        if (current && *result) {
            if (auto* rich = std::get_if<Change<TextFieldHandle, RichText>>(&*change))
                field.acceptValue(std::move(rich->value));
            else field.acceptValue({std::move(std::get<Change<TextFieldHandle>>(*change).value), {}});
        }
        return {};
    });
    if (current) {
        setError(id, *result ? std::u16string{} : result->message);
        if (!*result && command) focus(id);
    }
    auto notification = notify();
    return notification ? *result : notification;
}
void UiState::replaceRich(const ComponentIdentity& identity, RichText rich) {
    OperationScope operation(this);
    if (!inspectOriginalInstance(identity, "replaceRich: validate", [&](const ComponentRead::Instance& instance, bool) -> Result {
            if (!TextFieldState::from(instance) || !validTextValue(*find(identity.id_), rich.text))
                return {Status::invalidValue, u"Invalid owner refresh"};
            return {};
        })) throw std::invalid_argument("Invalid owner refresh");
    if (composing_ == identity.id_) compositionCancel();
    cleanUpInstance(identity, "replaceRich: refresh", [&](ComponentWrite::Instance& instance) {
        TextFieldState::from(instance)->refresh(std::move(rich));
    });
}

// ---- The semantic tree's reads: no diagnostic, and no operation scope, so nothing is captured or committed.
template <class Value>
Query<Value> UiState::textAnswer(std::string_view id, unsigned offset, TextFieldReading<Value> read) {
    if (auto access = configurationAccess(id, true); !access) return {access.status, std::move(access.message), std::nullopt};
    const ComponentRead component(*this, *find(id));
    const UsageError usage{*this, {}, id, CallChannel::semantic};
    if (auto result = TextFieldModule::positionAccess(component, offset, usage); !result)
        return {result.status, std::move(result.message), std::nullopt};
    Value value{};
    if (auto access = TextFieldModule::inspectText(component, "textAnswer", [&](const TextFieldState* field) -> Result {
            value = read(component, *field, offset);
            return {};
        }); !access) return {access.status, std::move(access.message), std::nullopt};
    return {Status::ok, {}, std::move(value)};
}
Query<TextSpan> UiState::wordAt(std::string_view id, unsigned offset) {
    return textAnswer<TextSpan>(id, offset, TextFieldModule::word);
}
Query<TextSpan> UiState::paragraphAt(std::string_view id, unsigned offset) {
    return textAnswer<TextSpan>(id, offset, TextFieldModule::paragraph);
}
Query<unsigned> UiState::wordStop(std::string_view id, unsigned offset, bool forward) {
    return textAnswer<unsigned>(id, offset, forward ? TextFieldModule::stopAfter : TextFieldModule::stopBefore);
}
// The pointer's multi-click.
Result UiState::doubleClick(std::string_view id, unsigned offset) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return runOperation(identityOf(*component), CallChannel::semantic,
                        TextFieldModule::selectUnit("TextFieldHandle::doubleClick", offset, TextFieldModule::Unit::word, true));
}
Result UiState::tripleClick(std::string_view id, unsigned offset) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return runOperation(identityOf(*component), CallChannel::semantic,
                        TextFieldModule::selectUnit("TextFieldHandle::tripleClick", offset, TextFieldModule::Unit::paragraph, true));
}

// ---- Editing and clipboard: select, undo, redo, paste, copy and cut.
std::u16string normalizePaste(std::u16string_view text, char16_t lineBreak) {
    std::u16string result;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == u'\r' && i + 1 < text.size() && text[i + 1] == u'\n') ++i;
        result += text[i] == u'\r' || text[i] == u'\n' ? lineBreak : text[i];
    }
    return result;
}

// What the keyboard, the context menu, the pointer and the semantic tree call: the declarations of the typed handle on
// the semantic channel, so no usage diagnostic. Each resolves the target before application code can move the focus.
Result UiState::select(std::string_view id, unsigned anchor, unsigned caret) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return performDeclared(identityOf(*component), TextFieldModule::select(anchor, caret));
}
Result UiState::selectPointer(std::string_view id, unsigned anchor, unsigned caret, bool upstream) {
    const Id target(id);
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(target); !access) return access;
    if (auto access = available(target); !access) return access;
    const auto identity = identityOf(*find(target));
    if (auto result = performDeclared(identity, TextFieldModule::select(anchor, caret)); !result) return result;
    if (auto access = componentAdmission(identity.id_, &identity.lifetime_); !access) return access;
    ComponentWrite write(*this, *find(target));
    return write.updateInstance("selectPointer: affinity", [&](ComponentWrite::Instance& instance) -> Result {
        TextFieldState::from(instance)->placeCaret(caret, upstream);
        return {};
    });
}
Result UiState::travel(std::string_view id, bool forward) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return performDeclared(identityOf(*component), TextFieldModule::travel(forward));
}
Result UiState::undo(std::string_view id) { return travel(id, false); }
Result UiState::redo(std::string_view id) { return travel(id, true); }
Result UiState::paste(std::string_view id, std::u16string_view text) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    std::optional<std::u16string> insertion, next;
    return performDeclared(identityOf(*component), TextFieldModule::paste(text, insertion, next));
}
Result UiState::copy(std::string_view id) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return performDeclared(identityOf(*component), TextFieldModule::copy());
}
Result UiState::cut(std::string_view id) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return performDeclared(identityOf(*component), TextFieldModule::cut());
}

// ---- The clipboard: the application's or the host's synchronous one, or the host's asynchronous one.
void UiState::captureTextIntent(TextIntent& intent, const TextFieldState& field) const {
    intent.revision = field.editing().revision;
    intent.selectionChanges = field.editing().selectionChanges;
    intent.session = textSession_;
}

Result UiState::continueTextIntent(const TextIntent& intent, bool editing) {
    const auto& id = intent.identity.id_;
    return withComponentRead(intent.identity, "continueTextIntent", [&](const Component& component) -> Result {
        if (editing) {
            if (auto access = ComponentRead(*this, component).writableText(); !access) return access;
        } else if (auto access = available(id); !access) return access;
        const auto& field = *TextFieldState::from(readInstance(id));
        if (field.composing() || textSession_ != intent.session || field.editing().revision != intent.revision ||
            field.editing().selectionChanges != intent.selectionChanges)
            return {Status::busy, u"Text or selection has changed"};
        return {};
    });
}

Result UiState::writeSelection(const ComponentIdentity& identity, ClipboardAction action) {
    const auto& target = identity.id_;
    TextIntent intent{identity};
    std::optional<ClipboardData> data;
    bool rich = false;
    if (auto access = withComponentRead(identity, "writeSelection: capture", [&](const Component&) -> Result {
            const auto& field = *TextFieldState::from(readInstance(target));
            if (field.editing().begin() == field.editing().end()) return {};
            data = field.selectionData();
            rich = field.isRich();
            captureTextIntent(intent, field);
            return {};
        }); !access) return access;
    if (!data) return {};
    if (!clipboard_ && asyncClipboard_) return beginClipboard(intent, action, rich, std::move(*data));

    const auto generation = clipboardGeneration_;
    auto* const clipboard = clipboard_;
    const bool written = clipboard && (rich
        ? clipboardCallback("Clipboard::writeRich", [&] { return clipboard->writeRichText(data->text, data->rich); })
        : clipboardCallback("Clipboard::write", [&] { return clipboard->writeText(data->text); }));
    if (stopped()) return {Status::failed, {}};
    if (!written) return {Status::failed, u"Cannot write to the clipboard"};
    if (action != ClipboardAction::cut) return {};
    if (auto access = continueTextIntent(intent, true); !access) return access;
    if (generation != clipboardGeneration_) return {Status::busy, u"Clipboard has changed"};
    return replaceSelection(intent.identity, u"");
}
Result UiState::pasteClipboard(std::string_view id) {
    const Id target(id);
    OperationScope operation(this);
    if (!clipboard_ && !asyncClipboard_) return {Status::notSupported, u"Clipboard is unavailable"};
    if (auto access = available(target); !access) return access;
    const auto identity = identityOf(*find(target));
    TextIntent intent{identity};
    bool rich = false;
    if (auto access = withComponentRead(identity, "pasteClipboard: capture", [&](const Component& component) -> Result {
            if (auto access = ComponentRead(*this, component).writableText(); !access) return access;
            const auto* field = TextFieldState::from(readInstance(target));
            captureTextIntent(intent, *field);
            rich = field->isRich();
            return {};
        }); !access) return access;
    if (!clipboard_) return beginClipboard(intent, ClipboardAction::paste, rich);

    auto* const clipboard = clipboard_;
    const auto generation = clipboardGeneration_;
    const auto revalidate = [&]() -> Result {
        if (auto access = continueTextIntent(intent, true); !access) return access;
        if (generation != clipboardGeneration_) return {Status::busy, u"Clipboard has changed"};
        return {};
    };
    auto content = clipboardCallback("Clipboard::read", [&] { return clipboard->readText(); });
    if (stopped()) return {Status::failed, {}};
    if (!content) return {content.status, std::move(content.message)};
    if (auto access = revalidate(); !access) return access;
    Query<std::string> payload;
    if (rich) {
        payload = clipboardCallback("Clipboard::readRich", [&] { return clipboard->readRichText(); });
        if (stopped()) return {Status::failed, {}};
        if (auto access = revalidate(); !access) return access;
    }
    return applyClipboard(intent.identity, *content.get(), payload ? std::string_view(*payload.get()) : std::string_view{});
}
// The private payload must describe the same text as its plain representation.
Result UiState::applyClipboard(const ComponentIdentity& identity, std::u16string_view text, std::string_view payload) {
    if (auto access = componentAdmission(identity.id_, &identity.lifetime_); !access) return access;
    if (!payload.empty() && isRich(identity.id_)) {
        auto rich = parseRichPayload(payload);
        if (rich && rich->text == normalizePaste(text, u'\n')) {
            if (auto result = writable(identity.id_); !result) return result;
            unsigned first = 0, last = 0;
            if (auto access = inspectOriginalInstance(identity, "applyClipboard", [&](const ComponentRead::Instance& instance, bool) -> Result {
                    const auto& session = TextFieldState::from(instance)->editing();
                    first = session.begin();
                    last = session.end();
                    return {};
                }); !access) return access;
            return replaceRange(identity, first, last, rich->text, &rich->spans);
        }
    }
    std::optional<std::u16string> insertion, next;
    return performDeclared(identity, TextFieldModule::paste(text, insertion, next));
}
Result UiState::beginClipboard(TextIntent intent, ClipboardAction action, bool rich, ClipboardData data) {
    const auto request = ++nextClipboardRequest_;
    pendingClipboard_ = {request, action, intent.identity.id_, std::move(intent)};
    auto* const clipboard = asyncClipboard_;
    auto result = action == ClipboardAction::paste ? clipboard->read(request, rich)
                                                   : clipboard->write(request, std::move(data));
    if (!result && pendingClipboard_ && pendingClipboard_->request == request) pendingClipboard_.reset();
    return result;
}
Result UiState::completeClipboard(ClipboardDelivery delivery) {
    OperationScope operation(this);
    if (!pendingClipboard_ || pendingClipboard_->request != delivery.request)
        return {Status::notFound, u"Clipboard request has already ended"};
    auto pending = *std::exchange(pendingClipboard_, std::nullopt);
    if (!delivery.result || pending.action == ClipboardAction::copy) return delivery.result;
    if (auto access = continueTextIntent(pending.intent, true); !access) return access;
    if (pending.action == ClipboardAction::cut) return replaceSelection(pending.intent.identity, u"");
    return applyClipboard(pending.intent.identity, delivery.data.text, delivery.data.rich);
}

// ---- Style and color. For no typed handle (the semantic tree, Ctrl+B/I/U and the context menu): the semantic channel.
Result UiState::setStyle(std::string_view id, unsigned begin, unsigned end, const StyleChange& change) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return performDeclared(identityOf(*component), TextFieldModule::setStyle(begin, end, change));
}
Result UiState::toggleStyle(std::string_view id, StyleAttribute attribute) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return performDeclared(identityOf(*component), TextFieldModule::toggleStyle(attribute));
}
Result UiState::setTypingStyle(std::string_view id, TextStyle style) {
    const auto* component = find(id);
    if (!component) return {Status::notFound, std::u16string(componentGone)};
    return performDeclared(identityOf(*component), TextFieldModule::setTypingStyle(style));
}
Result UiState::commitStyle(const ComponentIdentity& identity, std::vector<StyleSpan> spans) {
    if (auto access = componentAdmission(identity.id_, &identity.lifetime_); !access) return access;
    ComponentWrite write(*this, *find(identity.id_));
    bool changed = false;
    if (auto access = write.updateInstance("commitStyle", [&](ComponentWrite::Instance& instance) -> Result {
            changed = TextFieldState::from(instance)->applyStyle(std::move(spans));
            return {};
        }); !access) return access;
    return changed ? TextFieldState::writeDraft(write) : Result{};
}
std::optional<Color> UiState::namedColor(std::string_view id, std::string_view name) const {
    std::optional<Color> color;
    if (const auto* component = find(id))
        inspectOriginalInstance(identityOf(*component), "namedColor", [&](const ComponentRead::Instance& instance, bool) -> Result {
            if (const auto* field = TextFieldState::from(instance))
                color = field->namedColor(name, presentation_.variant == ThemeVariant::dark());
            return {};
        });
    return color;
}
std::vector<StyleSpan> UiState::visibleStyleSpans(std::string_view id) const {
    std::vector<StyleSpan> spans;
    if (const auto* component = find(id))
        inspectOriginalInstance(identityOf(*component), "visibleStyleSpans", [&](const ComponentRead::Instance& instance, bool) -> Result {
            if (const auto* field = TextFieldState::from(instance)) spans = field->visibleStyleSpans();
            return {};
        });
    return spans;
}
}
}
