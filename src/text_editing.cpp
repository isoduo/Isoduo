// The text editing services of the shared UI foundation: what the keyboard, the context menu, the pointer, the clipboard and
// the semantic tree call on a text field. A service that changes a field runs the declaration the typed handle uses (the text
// field module's operations, components/text_field.hpp) on the semantic channel, so no usage diagnostic is reported; the
// others work on the field's state directly. The module itself reaches none of these members: it asks for them through the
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
    auto* state = instanceState<TextFieldState::Instance>(id);
    return state ? &state->connection : nullptr;
}
const TextFieldState* UiState::textState(std::string_view id) const {
    const auto* state = instanceState<TextFieldState::Instance>(id);
    return state ? &state->connection : nullptr;
}
bool UiState::textComposing(std::string_view id) const {
    const auto* field = textState(id);
    return field && field->session.composing;
}
Words UiState::wordsOf(const TextFieldState& field) const {
    return segmentWords(field.session.text, field.segmentation, dictionary());
}

// ---- Whole edits. For no typed handle (the semantic tree, useLatest): the semantic channel, so no usage diagnostic.
Result UiState::setValue(std::string_view id, std::u16string value) {
    const Id target(id);
    return detail::publicBoundary(this, [&] {
        return runOperation(target, CallChannel::semantic, TextFieldModule::setValue(value));
    }, "TextFieldHandle::setValue");
}
Result UiState::setRichValue(std::string_view id, RichText value) {
    const Id target(id);
    Query<RichText> normal;
    return detail::publicBoundary(this, [&] {
        return runOperation(target, CallChannel::semantic, TextFieldModule::setRichValue(value, normal));
    }, "TextFieldHandle::setRichValue");
}
Result UiState::submitField(std::string_view id, TextFieldState& field, const TextFieldWrite& write, bool command) {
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
void UiState::replaceRich(std::string_view id, RichText rich) {
    OperationScope operation(this);
    auto* component = find(id);
    auto* state = textState(id);
    if (!component || !state || !validTextValue(*component, rich.text)) throw std::invalid_argument("Invalid owner refresh");
    if (composing_ == component->id) compositionCancel();
    auto& field = *state;
    field.session.cancelComposition();
    if (field.session.text != rich.text || field.spans != rich.spans) ++field.session.revision;
    field.session.text = std::move(rich.text);
    field.spans = field.rich ? std::move(rich.spans) : std::vector<StyleSpan>{};
    field.typing.reset();
    field.session.select(field.session.selection.anchor, field.session.selection.caret);
    field.past.clear(); field.future.clear(); field.offset = 0; field.offsetTextSize = 0; field.offsetAnchor = 0;
    field.multi.first = field.multi.anchor = 0; field.multi.caret = ~0u; field.multi.pendingFirst.reset();  // show the caret afresh
}

// ---- The semantic tree's reads: no diagnostic, and no operation scope, so nothing is captured or committed.
template <class Value>
Query<Value> UiState::textAnswer(std::string_view id, unsigned offset, TextFieldReading<Value> read) {
    if (auto access = configurationAccess(id, true); !access) return {access.status, std::move(access.message), std::nullopt};
    const ComponentRead component(*this, *find(id));
    const UsageError usage{*this, {}, id, CallChannel::semantic};
    if (auto result = TextFieldModule::positionAccess(component, offset, usage); !result)
        return {result.status, std::move(result.message), std::nullopt};
    return {Status::ok, {}, read(component, *TextFieldModule::state(component), offset)};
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
    const Id target(id);
    return runOperation(target, CallChannel::semantic,
                        TextFieldModule::selectUnit("TextFieldHandle::doubleClick", offset, TextFieldModule::Unit::word, true));
}
Result UiState::tripleClick(std::string_view id, unsigned offset) {
    const Id target(id);
    return runOperation(target, CallChannel::semantic,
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
// the semantic channel, so no usage diagnostic. Each copies the id, which may be the focus that a callback moves.
Result UiState::select(std::string_view id, unsigned anchor, unsigned caret) {
    const Id target(id);
    return performDeclared(target, TextFieldModule::select(anchor, caret));
}
Result UiState::selectPointer(std::string_view id, unsigned anchor, unsigned caret, bool upstream) {
    OperationScope operation(this);
    if (auto result = select(id, anchor, caret); !result) return result;
    auto& session = fieldAt<TextFieldHandle>(id).session;
    session.caretUpstream = upstream && session.selection.caret == caret;
    return {};
}
Result UiState::travel(std::string_view id, bool forward) {
    const Id target(id);
    return performDeclared(target, TextFieldModule::travel(forward));
}
Result UiState::undo(std::string_view id) { return travel(id, false); }
Result UiState::redo(std::string_view id) { return travel(id, true); }
Result UiState::paste(std::string_view id, std::u16string_view text) {
    const Id target(id);
    std::optional<std::u16string> insertion, next;
    return performDeclared(target, TextFieldModule::paste(text, insertion, next));
}
Result UiState::copy(std::string_view id) {
    const Id target(id);
    return performDeclared(target, TextFieldModule::copy());
}
Result UiState::cut(std::string_view id) {
    const Id target(id);
    return performDeclared(target, TextFieldModule::cut());
}

// ---- The clipboard: the application's or the host's synchronous one, or the host's asynchronous one.
Result UiState::writeSelection(std::string_view id, TextFieldState& field, ClipboardAction action) {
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
Result UiState::pasteClipboard(std::string_view id) {
    OperationScope operation(this);
    if (!clipboard_) {
        if (!asyncClipboard_) return {Status::notSupported, u"Clipboard is unavailable"};
        TextFieldState* field = nullptr;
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
Result UiState::applyClipboard(std::string_view id, std::u16string_view text, std::string_view payload) {
    if (!payload.empty() && isRich(id)) {
        auto rich = parseRichPayload(payload);
        if (rich && rich->text == normalizePaste(text, u'\n')) {
            TextFieldState* field = nullptr;
            if (auto result = writable(id, field); !result) return result;
            return replaceRange(id, *field, field->session.begin(), field->session.end(), rich->text, &rich->spans);
        }
    }
    return paste(id, text);
}
Result UiState::beginClipboard(std::string_view id, TextFieldState& field, ClipboardAction action, ClipboardData data) {
    const auto request = ++nextClipboardRequest_;
    auto lifetime = componentLifetime(id);
    pendingClipboard_ = {request, action, Id(id), lifetime, field.session.revision, field.session.selectionChanges};
    auto result = action == ClipboardAction::paste ? asyncClipboard_->read(request, field.rich)
                                                   : asyncClipboard_->write(request, std::move(data));
    if (!result) pendingClipboard_.reset();
    return result;
}
Result UiState::completeClipboard(ClipboardDelivery delivery) {
    OperationScope operation(this);
    if (!pendingClipboard_ || pendingClipboard_->request != delivery.request)
        return {Status::notFound, u"Clipboard request has already ended"};
    auto pending = *std::exchange(pendingClipboard_, std::nullopt);
    if (!delivery.result || pending.action == ClipboardAction::copy) return delivery.result;
    if (pending.lifetime.expired()) return {Status::notFound, u"Component no longer exists"};
    TextFieldState* field = nullptr;
    if (auto result = writable(pending.target, field); !result) return result;
    if (field->session.revision != pending.revision || field->session.selectionChanges != pending.selectionChanges)
        return {Status::busy, u"Text or selection has changed"};
    if (pending.action == ClipboardAction::cut) return replaceSelection(pending.target, *field, u"");
    return applyClipboard(pending.target, delivery.data.text, delivery.data.rich);
}

// ---- Style and color. For no typed handle (the semantic tree, Ctrl+B/I/U and the context menu): the semantic channel.
Result UiState::setStyle(std::string_view id, unsigned begin, unsigned end, const StyleChange& change) {
    const Id target(id);
    return performDeclared(target, TextFieldModule::setStyle(begin, end, change));
}
Result UiState::toggleStyle(std::string_view id, StyleAttribute attribute) {
    const Id target(id);
    return performDeclared(target, TextFieldModule::toggleStyle(attribute));
}
Result UiState::setTypingStyle(std::string_view id, TextStyle style) {
    const Id target(id);
    return performDeclared(target, TextFieldModule::setTypingStyle(style));
}
Result UiState::commitStyle(std::string_view id, TextFieldState& field, std::vector<StyleSpan> spans) {
    OperationScope operation(this);
    if (spans == field.spans) return {};
    auto& session = field.session;
    field.startDraft();
    field.past.push_back({session.text, session.selection, field.spans});
    field.future.clear();
    field.spans = std::move(spans);
    ++session.revision;
    ComponentWrite write(*this, *find(id));
    return field.writeDraft(write);
}
std::optional<Color> UiState::namedColor(std::string_view id, std::string_view name) const {
    auto* state = textState(id);
    if (!state || name.empty()) return std::nullopt;
    for (const auto& color : state->colors)
        if (color.name == name) return presentation_.variant == ThemeVariant::dark() ? color.dark : color.light;
    return std::nullopt;
}
std::vector<StyleSpan> UiState::visibleStyleSpans(std::string_view id) const {
    auto* state = textState(id);
    return state ? state->visibleStyleSpans() : std::vector<StyleSpan>{};
}
}
}
