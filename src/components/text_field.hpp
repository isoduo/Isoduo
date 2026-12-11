#pragma once
// The text field's operations, which the text field module (text_field.cpp) builds the component type and the typed handle on,
// and the shared UI foundation runs for the keyboard, the context menu, the pointer and the semantic tree (text_editing.cpp).
//
// An operation here is declared once, as module.hpp says: its check step takes the read layer of the component context, its
// apply step the write layer.
#include "text_field_state.hpp"
#include "../field_connection.hpp"

namespace isoduo::detail {
template <> struct UiState::TypeModule<TextFieldHandle> {
    using State = TextFieldState::Instance;
    using Unit = TextFieldState::UnitDrag::Unit;
    // The state of a component known to be a text field; a missing one is an internal framework error.
    static const TextFieldState* state(const ComponentRead& c) {
        const auto* instance = c.state<State>();
        return instance ? &instance->connection : nullptr;
    }
    static TextFieldState& field(ComponentWrite& c) {
        if (auto* instance = c.state<State>()) return instance->connection;
        throw std::logic_error("Component has no field state");
    }
    // The name core's admission checks report a usage error under: empty, and so none, on the semantic channel.
    static std::string_view reportedAs(const UsageError& usage) {
        return usage.channel == CallChannel::typed ? usage.operation : std::string_view{};
    }
    // The text flow operations (alignment, justification and spacing), shared with labels (module.hpp).
    template <class Value> static auto flow(std::string_view name, const Id& id, Value value) { return textFlowOperation(name, id, value); }
    // ---- The basic operations: focus and owner configuration. Each declaration borrows its arguments until it has run.
    static auto focus() {
        return Operation{"TextFieldHandle::focus",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return c.focusable();
            },
            [](ComponentWrite& c) { return c.focus(); }};
    }
    static auto onBlur(std::function<void()>& callback) {
        return Operation{"TextFieldHandle::onBlur",
            [](const ComponentRead& c, const UsageError&) { return c.configurationAccess(); },
            [&callback](ComponentWrite& c) -> Result { c.setBlurCallback(std::move(callback)); return {}; }};
    }
    // An error can still be set after a renderer failure.
    static auto setError(std::u16string& message) {
        return Operation{"TextFieldHandle::setError",
            [](const ComponentRead& c, const UsageError&) { return c.configurationAccess(true); },
            [&message](ComponentWrite& c) { return c.setError(std::move(message)); }};
    }
    static auto enable(bool enabled) {
        return Operation{"TextFieldHandle::enable",
            [](const ComponentRead& c, const UsageError&) { return c.configurationAccess(); },
            [enabled](ComponentWrite& c) -> Result { c.enable(enabled); return {}; }};
    }
    static auto readOnly(bool value) {
        return Operation{"TextFieldHandle::readOnly",
            [](const ComponentRead& c, const UsageError&) { return c.configurationAccess(); },
            [value](ComponentWrite& c) -> Result { c.setReadOnly(value); return {}; }};
    }
    // ---- An edit of the whole text.
    static auto setValue(std::u16string& value) {
        return Operation{"TextFieldHandle::setValue",
            [&value](const ComponentRead& c, const UsageError& usage) -> Result {
                const TextFieldState* field = nullptr;
                if (auto access = c.writableText(field, reportedAs(usage)); !access) return access;
                if (field->session.text == value && field->spans.empty()) return {};
                return c.validateTextValue(value, reportedAs(usage));
            },
            [&value](ComponentWrite& c) -> Result {
                auto& text = field(c);
                if (text.session.text == value && text.spans.empty()) return {};
                const auto end = static_cast<unsigned>(text.session.text.size());
                // On a rich field the new text is unstyled: the inserted spans are empty, not the typing style.
                static const std::vector<StyleSpan> unstyled;
                // Undo selects the replaced value. Leave the actual selection alone until validation succeeds.
                const auto length = static_cast<unsigned>(value.size());
                return c.commitReplacement(0, end, length, std::move(value), text.rich ? &unstyled : nullptr, Selection{0, end});
            }};
    }
    // `normal` keeps the normalized value from validation to apply.
    static auto setRichValue(RichText& value, Query<RichText>& normal) {
        return Operation{"TextFieldHandle::setRichValue",
            [&value, &normal](const ComponentRead& c, const UsageError& usage) -> Result {
                const TextFieldState* field = nullptr;
                if (auto access = c.writableRichText(field, reportedAs(usage)); !access) return access;
                // The length limit belongs to the component, whose identity is checked after capture.
                if (!normal.get()) normal = normalizeRichValue(std::move(value), c.component().maxLength);
                if (!normal) return usage(normal.message);
                return {};
            },
            [&normal](ComponentWrite& c) -> Result {
                auto& text = field(c);
                const auto end = static_cast<unsigned>(text.session.text.size());
                text.session.select(0, end);
                return c.replaceRange(0, end, normal.get()->text, &normal.get()->spans);
            }};
    }
    // Drops the draft, history included, for the latest source value.
    static auto resetToSource() {
        return Operation{"TextFieldHandle::resetToSource",
            [](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                const auto* text = state(c);
                if (!text || !text->connected) return usage(u"Text source is not connected");
                return {};
            },
            [](ComponentWrite& c) -> Result {
                auto& text = field(c);
                c.replaceRich(RichText{text.sourceValue, text.sourceSpans});
                text.origin = text.sourceValue;
                text.originSpans = text.sourceSpans;
                return c.setError(u"");
            }};
    }

    // ---- Selection, history and the clipboard.
    // Selecting needs no write connection and is allowed on a read-only field.
    static auto select(unsigned anchor, unsigned caret) {
        return Operation{"TextFieldHandle::select",
            [anchor, caret](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                const auto* text = state(c);
                if (!text) return {Status::invalidValue, u"Component is not a text field"};
                if (text->session.composing) return {Status::busy, u"Finish or cancel text composition first"};
                const auto& value = text->session.text;
                auto boundary = [&](unsigned pos) {
                    return pos <= value.size() && !(pos > 0 && pos < value.size() &&
                        value[pos] >= 0xdc00 && value[pos] <= 0xdfff && value[pos - 1] >= 0xd800 && value[pos - 1] <= 0xdbff);
                };
                if (!boundary(anchor) || !boundary(caret)) return usage(u"anchor and caret must be valid UTF-16 offsets");
                return {};
            },
            [anchor, caret](ComponentWrite& c) -> Result {
                auto& text = field(c);
                text.session.select(anchor, caret);
                text.drag = {};
                return {};
            }};
    }
    // One step through the history: forward redoes, backward undoes.
    static auto travel(bool forward) {
        return Operation{forward ? "TextFieldHandle::redo" : "TextFieldHandle::undo",
            [forward](const ComponentRead& c, const UsageError& usage) -> Result {
                const TextFieldState* text = nullptr;
                if (auto access = c.writableText(text, reportedAs(usage)); !access) return access;
                if ((forward ? text->future : text->past).empty())
                    return {Status::emptyHistory, forward ? u"Nothing to redo" : u"Nothing to undo"};
                return {};
            },
            [forward](ComponentWrite& c) -> Result {
                auto& text = field(c);
                auto& from = forward ? text.future : text.past;
                auto& to = forward ? text.past : text.future;
                auto& session = text.session;
                text.startDraft();
                to.push_back({session.text, session.selection, text.spans});
                auto snapshot = std::move(from.back());
                from.pop_back();
                if (session.text != snapshot.text || text.spans != snapshot.spans) ++session.revision;
                session.text = std::move(snapshot.text);
                text.spans = std::move(snapshot.spans);
                text.typing.reset();
                session.select(snapshot.selection.anchor, snapshot.selection.caret);
                return text.writeDraft(c);
            }};
    }
    // `insertion` and `next` keep the normalized text and the resulting value from validation to apply. They start empty,
    // so nothing is allocated before the operation runs.
    static auto paste(std::u16string_view pasted, std::optional<std::u16string>& insertion, std::optional<std::u16string>& next) {
        return Operation{"TextFieldHandle::paste",
            [pasted, &insertion, &next](const ComponentRead& c, const UsageError& usage) -> Result {
                const TextFieldState* text = nullptr;
                if (auto access = c.writableText(text, reportedAs(usage)); !access) return access;
                if (!insertion) insertion = normalizePaste(pasted, c.component().multiline ? u'\n' : u' ');
                const auto& session = text->session;
                next = session.text;
                next->replace(session.begin(), session.end() - session.begin(), *insertion);
                return c.validateTextValue(*next, reportedAs(usage));
            },
            [&insertion, &next](ComponentWrite& c) -> Result {
                auto& text = field(c);
                const auto length = static_cast<unsigned>(insertion->size());
                return c.commitReplacement(text.session.begin(), text.session.end(), length, std::move(*next), nullptr);
            }};
    }
    // An empty selection leaves the clipboard and the text alone.
    static auto copy() {
        return Operation{"TextFieldHandle::copy",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                if (!state(c)) return {Status::invalidValue, u"Component is not a text field"};
                return {};
            },
            [](ComponentWrite& c) { return c.writeSelection(ClipboardAction::copy); }};
    }
    static auto cut() {
        return Operation{"TextFieldHandle::cut",
            [](const ComponentRead& c, const UsageError& usage) -> Result {
                const TextFieldState* text = nullptr;
                return c.writableText(text, reportedAs(usage));
            },
            [](ComponentWrite& c) { return c.writeSelection(ClipboardAction::cut); }};
    }

    // ---- Style and color. Only a rich text field (Component::rich) has them; the others answer notSupported.
    // What a style edit without a range of its own checks.
    static auto styleAdmission() {
        return [](const ComponentRead& c, const UsageError& usage) -> Result {
            const TextFieldState* text = nullptr;
            return c.writableRichText(text, reportedAs(usage));
        };
    }
    static Result styleRange(ComponentWrite& c, unsigned begin, unsigned end, const StyleChange& change) {
        return c.commitStyle(applyStyleChange(field(c).spans, begin, end, change));
    }
    static Result typeIn(ComponentWrite& c, TextFieldState& text, TextStyle style) {
        text.typing = std::move(style);
        text.typingMoves = text.session.selectionChanges;
        c.invalidate();
        return {};
    }
    static auto setStyle(unsigned begin, unsigned end, const StyleChange& change) {
        return Operation{"TextFieldHandle::setStyle",
            [begin, end](const ComponentRead& c, const UsageError& usage) -> Result {
                const TextFieldState* text = nullptr;
                if (auto access = c.writableRichText(text, reportedAs(usage)); !access) return access;
                const auto& value = text->session.text;
                auto boundary = [&](unsigned pos) { return pos <= value.size() && !(pos > 0 && pos < value.size() && value[pos] >= 0xdc00 && value[pos] <= 0xdfff && value[pos - 1] >= 0xd800 && value[pos - 1] <= 0xdbff); };
                if (begin > end || !boundary(begin) || !boundary(end))
                    return usage(u"begin and end must form a valid UTF-16 text range");
                return {};
            },
            [begin, end, &change](ComponentWrite& c) { return styleRange(c, begin, end, change); }};
    }
    // The selection, or without one the typing style.
    static auto applyStyle(const StyleChange& change) {
        return Operation{"TextFieldHandle::applyStyle", styleAdmission(),
            [&change](ComponentWrite& c) -> Result {
                auto& text = field(c);
                const auto first = text.session.begin(), last = text.session.end();
                if (first != last) return styleRange(c, first, last, change);
                return typeIn(c, text, changed(text.insertionStyle(first, last), change));
            }};
    }
    // Off when the whole selection, or without one the typing style, has the attribute; else on.
    static auto toggleStyle(StyleAttribute attribute) {
        return Operation{"TextFieldHandle::toggleStyle", styleAdmission(),
            [attribute](ComponentWrite& c) -> Result {
                auto& text = field(c);
                const auto first = text.session.begin(), last = text.session.end();
                auto flip = [&](bool on) { StyleChange change; (attribute == StyleAttribute::bold ? change.bold : attribute == StyleAttribute::italic ? change.italic : change.underline) = on; return change; };
                if (first != last)
                    return styleRange(c, first, last, flip(!allHave(text.spans, text.session.text, first, last, attribute)));
                const auto current = text.insertionStyle(first, last);
                const bool on = attribute == StyleAttribute::bold ? current.bold : attribute == StyleAttribute::italic ? current.italic : current.underline;
                return typeIn(c, text, changed(current, flip(!on)));
            }};
    }
    static auto setTypingStyle(TextStyle& style) {
        return Operation{"TextFieldHandle::setTypingStyle", styleAdmission(),
            [&style](ComponentWrite& c) { return typeIn(c, field(c), std::move(style)); }};
    }
    // Owner configuration.
    static auto setColors(std::vector<NamedColor>& colors) {
        return Operation{"TextFieldHandle::setColors",
            [&colors](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                const auto* text = state(c);
                if (!text || !text->rich) return {Status::notSupported, u"Not a rich text field"};
                std::set<std::string> names;
                for (const auto& color : colors)
                    if (color.name.empty() || !names.insert(color.name).second)
                        return usage(u"Color names must be nonempty and distinct");
                return {};
            },
            [&colors](ComponentWrite& c) -> Result {
                field(c).colors = std::move(colors);
                c.invalidate();
                return {};
            }};
    }

    // ---- Layout, scrolling and words: visible lines, scroll position, alignment, spacing and word segmentation. The text
    // flow operations are textFlowOperation, shared with labels (module.hpp).
    // Owner configuration: reflows at once.
    static auto setVisibleLines(unsigned lines) {
        return Operation{"setVisibleLines",
            [lines](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (!c.component().multiline) return {Status::notSupported, u"Not a multi-line field"};
                if (lines < 1 || lines > maxVisibleLines) return usage(u"visibleLines must be between 1 and 1000");
                return {};
            },
            [lines](ComponentWrite& c) -> Result {
                c.component().visibleLines = lines;
                auto& m = field(c).multi;
                if (m.placed) {  // keep the position valid for the new page size until the next arrange settles it
                    m.view.visible = lines;
                    const auto count = static_cast<unsigned>(m.view.lines.size());
                    c.scrollLinesTo(std::min(m.first, count > lines ? count - lines : 0));
                }
                c.invalidate();
                return {};
            }};
    }
    static auto setScrollLine(unsigned first) {
        return Operation{"TextFieldHandle::setScrollLine",
            [first](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                if (!c.component().multiline) return {Status::notSupported, u"Not a multi-line field"};
                const auto* text = state(c);
                if (!text) return {Status::notSupported, u"Not a text field"};
                const auto& m = text->multi;
                const auto count = static_cast<unsigned>(m.view.lines.size());
                if (!m.placed || first <= (count > m.view.visible ? count - m.view.visible : 0)) return {};
                // The semantic scroll words the refusal for its own caller.
                if (usage.channel == CallChannel::semantic) return {Status::invalidValue, u"No such scroll position"};
                return usage(u"firstVisibleLine is past the last scroll position");
            },
            [first](ComponentWrite& c) -> Result {
                auto& m = field(c).multi;
                if (!m.placed) {  // clamped by the first arrange
                    m.pendingFirst = first;
                    c.invalidate();
                    return {};
                }
                c.scrollLinesTo(first);
                return {};
            }};
    }
    static auto setWordSegmentation(WordSegmentation mode) {
        return Operation{"setWordSegmentation",
            [mode](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (mode != WordSegmentation::dictionary && mode != WordSegmentation::perCharacter &&
                    mode != WordSegmentation::scriptRun)
                    return usage(u"Unknown word segmentation");
                return {};
            },
            [mode](ComponentWrite& c) -> Result {
                auto& text = field(c);
                text.segmentation = mode;
                text.drag = {};
                return {};
            }};
    }
    // Selects the word or paragraph at the offset; `arm`: as a double or triple click, so that a drag grows it.
    static auto selectUnit(std::string_view name, unsigned offset, Unit unit, bool arm) {
        return Operation{name,
            [offset](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                const auto* text = state(c);
                if (!text) return {Status::invalidValue, u"Component is not a text field"};
                if (text->session.composing) return {Status::busy, u"Finish or cancel text composition first"};
                if (offset > text->session.text.size()) return usage(pastTheEnd);
                return {};
            },
            [offset, unit, arm](ComponentWrite& c) -> Result {
                auto& text = field(c);
                const auto& value = text.session.text;
                const TextSpan span = unit == Unit::word ? wordSpan(value, wordsOf(c, text), offset)
                                                         : paragraphSpan(value, offset);
                text.session.select(span.begin, span.end);
                text.drag = {};
                if (arm) text.drag = {unit, span, text.session.selection};
                return {};
            }};
    }
    // ---- Reading words and paragraphs: the text is not changed, and a disabled or read-only field answers.
    static constexpr const char16_t* pastTheEnd = u"Offset is past the end of the text";
    static Words wordsOf(const ComponentRead& c, const TextFieldState& text) {
        return segmentWords(text.session.text, text.segmentation, c.dictionary());
    }
    template <class Value> using Reading = Value (*)(const ComponentRead&, const TextFieldState&, unsigned offset);
    static TextSpan word(const ComponentRead& c, const TextFieldState& text, unsigned offset) {
        return wordSpan(text.session.text, wordsOf(c, text), offset);
    }
    static TextSpan paragraph(const ComponentRead&, const TextFieldState& text, unsigned offset) {
        return paragraphSpan(text.session.text, offset);
    }
    static unsigned stopAfter(const ComponentRead& c, const TextFieldState& text, unsigned offset) {
        return nextWordStop(text.session.text, wordsOf(c, text), offset, true);
    }
    static unsigned stopBefore(const ComponentRead& c, const TextFieldState& text, unsigned offset) {
        return nextWordStop(text.session.text, wordsOf(c, text), offset, false);
    }
    static Result positionAccess(const ComponentRead& c, unsigned offset, const UsageError& usage) {
        if (auto access = c.configurationAccess(true); !access) return access;
        const auto* text = state(c);
        if (!text) return {Status::notSupported, u"Not a text field"};
        if (offset > text->session.text.size()) return usage(pastTheEnd);
        return {};
    }
    // The typed reads run through the executor, whose apply step leaves the answer in `value`.
    template <class Value>
    static Query<Value> ask(const TextFieldHandle& handle, std::string_view name, unsigned offset, Reading<Value> read) {
        Value value{};
        return executeRead(handle, value, Operation{name,
            [offset](const ComponentRead& c, const UsageError& usage) { return positionAccess(c, offset, usage); },
            [&](ComponentWrite& c) -> Result { value = read(c, *state(c), offset); return {}; }});
    }

    // ---- The data connection.
    // A text field's read source: plain, or rich for a field created with Component::rich (#95: one place for both).
    // The engine reads both as RichText: a plain source's text has no styles.
    using AnySource = std::variant<Source<std::u16string>, Source<RichText>>;
    static auto connectSource(AnySource& next) {
        const bool rich = std::holds_alternative<Source<RichText>>(next);
        return Operation{
            rich ? FieldPolicy<TextFieldHandle>::richSourceConnection : FieldPolicy<TextFieldHandle>::sourceConnection,
            [&next, rich](const ComponentRead& c, const UsageError& usage) -> Result {
                const auto* text = state(c);
                const bool isRich = text && text->rich;
                // The plain connection refuses a rich field before it asks for access, the rich one after.
                if (!rich && isRich) return {Status::notSupported, u"A rich field connects with connect_rich_source"};
                if (auto access = c.configurationAccess(); !access) return access;
                if (rich && !isRich) return {Status::notSupported, u"Not a rich text field"};
                if (std::visit([](const auto& s) { return s.read && s.subscribe; }, next)) return {};
                return usage(std::u16string(rich ? FieldPolicy<TextFieldHandle>::richSourceRefusal
                                                 : FieldPolicy<TextFieldHandle>::sourceRefusal));
            },
            [&next](ComponentWrite& c) -> Result {
                auto& text = field(c);
                if (auto* plain = std::get_if<Source<std::u16string>>(&next))
                    return text.connect(c, {[read = std::move(plain->read)] { return RichText{read(), {}}; },
                                            std::move(plain->subscribe)});
                return text.connect(c, std::move(std::get<Source<RichText>>(next)));
            }};
    }
    // The engine's write connection of this field, after the checks of the field's own.
    static auto connectWrite(const TextFieldHandle& handle, PlainTextWrite write, bool immediate) {
        return checkedWriteOperation(handle, TextWrite{std::move(write)}, immediate, {},
            [immediate](const ComponentRead& c, const UsageError&) -> Result {
                const auto* text = state(c);
                if (text && text->rich)
                    return {Status::notSupported, immediate ? u"A rich field connects with connect_rich_immediate"
                                                            : u"A rich field connects with connect_rich_confirmed"};
                return {};
            });
    }
    static auto connectRichWrite(const TextFieldHandle& handle, RichTextWrite write, bool immediate) {
        const bool provided = static_cast<bool>(write);
        // A missing callback is diagnosed, and the operation named, as this function; everything else as the engine's.
        const std::string_view name = provided ? std::string_view{}
            : immediate ? "TextFieldHandle::connectRichImmediate" : "TextFieldHandle::connectRichConfirmed";
        return checkedWriteOperation(handle, TextWrite{std::move(write)}, immediate, name,
            [provided](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                const auto* text = state(c);
                if (!text || !text->rich) return {Status::notSupported, u"Not a rich text field"};
                if (!provided) return usage(u"A write callback is required");
                return {};
            });
    }
    static auto confirm(const TextFieldHandle& handle) { return confirmOperation(handle, "TextFieldHandle::confirm"); }
};
}
