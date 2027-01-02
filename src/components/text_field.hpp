#pragma once
// The text field's operations, which the text field module (text_field.cpp) builds the component type and the typed handle on,
// and the shared UI foundation runs for the keyboard, the context menu, the pointer and the semantic tree (text_editing.cpp).
//
// An operation here is declared once, as module.hpp says: its check step takes the read layer of the component context, its
// apply step the write layer.
#include "module.hpp"
#include "text_field_state.hpp"
#include "../field_connection.hpp"

namespace isoduo::detail {
template <> struct TypeModule<TextFieldHandle> {
    using State = TextFieldState::Instance;
    using Unit = TextFieldState::Unit;
    // Whether `pos` is an offset of `value` that does not split a surrogate pair.
    static bool codePointBoundary(std::u16string_view value, unsigned pos) {
        return pos <= value.size() && !(pos > 0 && pos < value.size() &&
            value[pos] >= 0xdc00 && value[pos] <= 0xdfff && value[pos - 1] >= 0xd800 && value[pos - 1] <= 0xdbff);
    }
    // `read` takes a pointer (null for another type, which the semantic channel can reach) or, after that was ruled out,
    // a reference.
    template<class Read>
    static Result inspectText(const ComponentRead& c, std::string_view site, Read read) {
        return c.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool) -> Result {
            if constexpr (std::is_invocable_v<Read&, const TextFieldState*>) return read(TextFieldState::from(instance));
            else return read(TextFieldState::at(instance));
        });
    }
    template<class Write>
    static Result updateText(ComponentWrite& c, std::string_view site, Write write) {
        return c.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
            write(TextFieldState::at(instance));
            return {};
        });
    }
    // A selection that moved is drawn again; one that stayed asks for nothing.
    template<class Select>
    static Result updateSelection(ComponentWrite& c, std::string_view site, Select select) {
        bool moved = false;
        if (auto access = updateText(c, site, [&](TextFieldState& text) {
                const auto before = text.editing().selection;
                select(text);
                moved = text.editing().selection != before;
            }); !access) return access;
        if (moved) c.invalidate();
        return {};
    }
    // The name core's admission checks report a usage error under: empty, and so none, on the semantic channel.
    static std::string_view reportedAs(const UsageError& usage) {
        return usage.channel == CallChannel::typed ? usage.operation : std::string_view{};
    }
    // The text flow operations (alignment, justification and spacing), shared with labels (module.hpp).
    template <class Value> static auto flow(std::string_view name, Value value) { return textFlowOperation(name, value); }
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
                if (auto access = c.writableText(reportedAs(usage)); !access) return access;
                bool unchanged = false;
                if (auto access = c.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
                        unchanged = TextFieldState::at(instance).holdsPlain(value);
                        return {};
                    }); !access || unchanged) return access;
                return c.validateTextValue(value, reportedAs(usage));
            },
            [&value](ComponentWrite& c) -> Result {
                bool unchanged = false;
                unsigned end = 0;
                bool rich = false;
                if (auto access = c.inspectInstance("TextFieldHandle::setValue", [&](const ComponentRead::Instance& instance, bool) -> Result {
                        const auto& text = TextFieldState::at(instance);
                        unchanged = text.holdsPlain(value);
                        end = static_cast<unsigned>(text.editing().text.size());
                        rich = text.isRich();
                        return {};
                    }); !access || unchanged) return access;
                // On a rich field the new text is unstyled: the inserted spans are empty, not the typing style.
                static const std::vector<StyleSpan> unstyled;
                // Undo selects the replaced value. Leave the actual selection alone until validation succeeds.
                const auto length = static_cast<unsigned>(value.size());
                return c.commitReplacement(0, end, length, std::move(value), rich ? &unstyled : nullptr, Selection{0, end});
            }};
    }
    // `normal` keeps the normalized value from validation to apply.
    static auto setRichValue(RichText& value, Query<RichText>& normal) {
        return Operation{"TextFieldHandle::setRichValue",
            [&value, &normal](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.writableRichText(reportedAs(usage)); !access) return access;
                // The length limit belongs to the component, whose identity is checked after capture.
                if (!normal.get()) normal = normalizeRichValue(std::move(value), c.maxLength());
                if (!normal) return usage(normal.message);
                return {};
            },
            [&normal](ComponentWrite& c) -> Result {
                unsigned end = 0;
                if (auto access = c.updateInstance("TextFieldHandle::setRichValue", [&](ComponentWrite::Instance& instance) -> Result {
                        auto& text = TextFieldState::at(instance);
                        end = static_cast<unsigned>(text.editing().text.size());
                        text.select(0, end);
                        return {};
                    }); !access) return access;
                return c.replaceRange(0, end, normal.get()->text, &normal.get()->spans);
            }};
    }
    // Drops the draft, history included, for the latest source value.
    static auto resetToSource() {
        return Operation{"TextFieldHandle::resetToSource",
            [](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                bool connected = false;
                if (auto access = inspectText(c, usage.operation, [&](const TextFieldState* text) -> Result {
                        connected = text && text->connected;
                        return {};
                    }); !access) return access;
                return connected ? Result{} : usage(u"Text source is not connected");
            },
            [](ComponentWrite& c) -> Result {
                RichText latest;
                bool changes = c.hasError();
                if (auto access = inspectText(c, "TextFieldHandle::resetToSource", [&](const TextFieldState& text) -> Result {
                        latest = text.latestValue();
                        changes = changes || text.composing() || !text.sourceMatches();
                        return {};
                    }); !access) return access;
                if (auto access = c.replaceRich(std::move(latest)); !access) return access;
                if (auto access = updateText(c, "TextFieldHandle::resetToSource", [](TextFieldState& text) {
                        text.rememberSource();
                    }); !access) return access;
                auto cleared = c.setError(u"");
                if (changes) c.invalidate();
                return cleared;
            }};
    }

    // ---- Selection, history and the clipboard.
    // Selecting needs no write connection and is allowed on a read-only field.
    static auto select(unsigned anchor, unsigned caret) {
        return Operation{"TextFieldHandle::select",
            [anchor, caret](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                bool valid = false;
                if (auto access = c.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
                        const auto* text = TextFieldState::from(instance);
                        if (!text) return {Status::invalidValue, u"Component is not a text field"};
                        if (text->composing()) return {Status::busy, u"Finish or cancel text composition first"};
                        const auto& value = text->editing().text;
                        valid = codePointBoundary(value, anchor) && codePointBoundary(value, caret);
                        return {};
                    }); !access) return access;
                return valid ? Result{} : usage(u"anchor and caret must be valid UTF-16 offsets");
            },
            [anchor, caret](ComponentWrite& c) -> Result {
                return updateSelection(c, "TextFieldHandle::select", [anchor, caret](TextFieldState& text) {
                    text.select(anchor, caret);
                    text.endDrag();
                });
            }};
    }
    // One step through the history: forward redoes, backward undoes.
    static auto travel(bool forward) {
        return Operation{forward ? "TextFieldHandle::redo" : "TextFieldHandle::undo",
            [forward](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.writableText(reportedAs(usage)); !access) return access;
                return c.inspectInstance(usage.operation, [forward](const ComponentRead::Instance& instance, bool) -> Result {
                    if (!TextFieldState::at(instance).canTravel(forward))
                        return {Status::emptyHistory, forward ? u"Nothing to redo" : u"Nothing to undo"};
                    return {};
                });
            },
            [forward](ComponentWrite& c) -> Result {
                if (auto access = c.updateInstance("TextFieldHandle: travel", [forward](ComponentWrite::Instance& instance) -> Result {
                        TextFieldState::at(instance).travel(forward);
                        return {};
                    }); !access) return access;
                return TextFieldState::writeDraft(c);
            }};
    }
    // `insertion` and `next` keep the normalized text and the resulting value from validation to apply. They start empty,
    // so nothing is allocated before the operation runs.
    static auto paste(std::u16string_view pasted, std::optional<std::u16string>& insertion, std::optional<std::u16string>& next) {
        return Operation{"TextFieldHandle::paste",
            [pasted, &insertion, &next](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.writableText(reportedAs(usage)); !access) return access;
                if (!insertion) insertion = normalizePaste(pasted, c.multiline() ? u'\n' : u' ');
                if (auto access = c.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
                        const auto& session = TextFieldState::at(instance).editing();
                        next = session.text;
                        next->replace(session.begin(), session.end() - session.begin(), *insertion);
                        return {};
                    }); !access) return access;
                return c.validateTextValue(*next, reportedAs(usage));
            },
            [&insertion, &next](ComponentWrite& c) -> Result {
                unsigned begin = 0;
                unsigned end = 0;
                if (auto access = c.inspectInstance("TextFieldHandle::paste", [&](const ComponentRead::Instance& instance, bool) -> Result {
                        const auto& session = TextFieldState::at(instance).editing();
                        begin = session.begin();
                        end = session.end();
                        return {};
                    }); !access) return access;
                const auto length = static_cast<unsigned>(insertion->size());
                return c.commitReplacement(begin, end, length, std::move(*next), nullptr);
            }};
    }
    // An empty selection leaves the clipboard and the text alone.
    static auto copy() {
        return Operation{"TextFieldHandle::copy",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return inspectText(c, "TextFieldHandle::copy", [](const TextFieldState* text) -> Result {
                    if (!text) return {Status::invalidValue, u"Component is not a text field"};
                    return {};
                });
            },
            [](ComponentWrite& c) { return c.writeSelection(ClipboardAction::copy); }};
    }
    static auto cut() {
        return Operation{"TextFieldHandle::cut",
            [](const ComponentRead& c, const UsageError& usage) -> Result {
                return c.writableText(reportedAs(usage));
            },
            [](ComponentWrite& c) { return c.writeSelection(ClipboardAction::cut); }};
    }

    // ---- Style and color. Only a rich text field (Component::rich) has them; the others answer notSupported.
    // What a style edit without a range of its own checks.
    static auto styleAdmission() {
        return [](const ComponentRead& c, const UsageError& usage) -> Result {
            return c.writableRichText(reportedAs(usage));
        };
    }
    static Result styleRange(ComponentWrite& c, unsigned begin, unsigned end, const StyleChange& change) {
        std::vector<StyleSpan> spans;
        if (auto access = inspectText(c, "TextFieldHandle::setStyle", [&](const TextFieldState& field) -> Result {
                spans = applyStyleChange(field.styles(), begin, end, change);
                return {};
            }); !access) return access;
        return c.commitStyle(std::move(spans));
    }
    static Result typeIn(ComponentWrite& c, TextStyle style) {
        if (auto access = updateText(c, "TextFieldHandle::setTypingStyle", [&](TextFieldState& text) {
                text.setTypingStyle(std::move(style));
            }); !access) return access;
        c.invalidate();
        return {};
    }
    static auto setStyle(unsigned begin, unsigned end, const StyleChange& change) {
        return Operation{"TextFieldHandle::setStyle",
            [begin, end](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.writableRichText(reportedAs(usage)); !access) return access;
                bool valid = false;
                if (auto access = c.inspectInstance(usage.operation, [&](const ComponentRead::Instance& instance, bool) -> Result {
                        const auto& value = TextFieldState::at(instance).editing().text;
                        valid = begin <= end && codePointBoundary(value, begin) && codePointBoundary(value, end);
                        return {};
                    }); !access) return access;
                if (!valid) return usage(u"begin and end must form a valid UTF-16 text range");
                return {};
            },
            [begin, end, &change](ComponentWrite& c) { return styleRange(c, begin, end, change); }};
    }
    // The selection, or without one the typing style.
    static auto applyStyle(const StyleChange& change) {
        return Operation{"TextFieldHandle::applyStyle", styleAdmission(),
            [&change](ComponentWrite& c) -> Result {
                return styleSelection(c, [&](const TextFieldState&, unsigned, unsigned) { return change; });
            }};
    }
    template<class ChangeFor>
    static Result styleSelection(ComponentWrite& c, ChangeFor changeFor) {
        std::optional<std::vector<StyleSpan>> spans;
        TextStyle typing;
        if (auto access = inspectText(c, "TextFieldHandle: style selection", [&](const TextFieldState& field) -> Result {
                const auto first = field.editing().begin(), last = field.editing().end();
                const auto change = changeFor(field, first, last);
                if (first != last) spans = applyStyleChange(field.styles(), first, last, change);
                else typing = changed(field.insertionStyle(first, last), change);
                return {};
            }); !access) return access;
        if (spans) return c.commitStyle(std::move(*spans));
        return typeIn(c, std::move(typing));
    }
    // Off when the whole selection, or without one the typing style, has the attribute; else on.
    static auto toggleStyle(StyleAttribute attribute) {
        return Operation{"TextFieldHandle::toggleStyle", styleAdmission(),
            [attribute](ComponentWrite& c) -> Result {
                return styleSelection(c, [attribute](const TextFieldState& text, unsigned first, unsigned last) {
                    bool on = false;
                    if (first != last) {
                        on = allHave(text.styles(), text.editing().text, first, last, attribute);
                    } else {
                        const auto current = text.insertionStyle(first, last);
                        on = attribute == StyleAttribute::bold ? current.bold
                            : attribute == StyleAttribute::italic ? current.italic : current.underline;
                    }
                    StyleChange change;
                    (attribute == StyleAttribute::bold ? change.bold
                        : attribute == StyleAttribute::italic ? change.italic : change.underline) = !on;
                    return change;
                });
            }};
    }
    static auto setTypingStyle(TextStyle& style) {
        return Operation{"TextFieldHandle::setTypingStyle", styleAdmission(),
            [&style](ComponentWrite& c) { return typeIn(c, std::move(style)); }};
    }
    // Owner configuration.
    static auto setColors(std::vector<NamedColor>& colors) {
        return Operation{"TextFieldHandle::setColors",
            [&colors](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (auto access = inspectText(c, usage.operation, [](const TextFieldState* text) -> Result {
                        if (!text || !text->isRich()) return {Status::notSupported, u"Not a rich text field"};
                        return {};
                    }); !access) return access;
                std::set<std::string> names;
                for (const auto& color : colors)
                    if (color.name.empty() || !names.insert(color.name).second)
                        return usage(u"Color names must be nonempty and distinct");
                return {};
            },
            [&colors](ComponentWrite& c) -> Result {
                if (auto access = updateText(c, "TextFieldHandle::setColors", [&](TextFieldState& text) {
                        text.setColors(std::move(colors));
                    }); !access) return access;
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
                if (!c.multiline()) return {Status::notSupported, u"Not a multi-line field"};
                if (lines < 1 || lines > maxVisibleLines) return usage(u"visibleLines must be between 1 and 1000");
                return {};
            },
            [lines](ComponentWrite& c) -> Result {
                c.setVisibleLines(lines);
                // Keeps the position valid for the new page size until the next arrange settles it.
                std::optional<unsigned> first;
                if (auto access = updateText(c, "setVisibleLines", [&](TextFieldState& text) {
                        first = text.resizeLines(lines);
                    }); !access) return access;
                if (first) c.scrollLinesTo(*first);
                c.invalidate();
                return {};
            }};
    }
    static auto setScrollLine(unsigned first) {
        return Operation{"TextFieldHandle::setScrollLine",
            [first](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                if (!c.multiline()) return {Status::notSupported, u"Not a multi-line field"};
                bool canScroll = false;
                if (auto access = inspectText(c, usage.operation, [&](const TextFieldState* text) -> Result {
                        if (!text) return {Status::notSupported, u"Not a text field"};
                        canScroll = text->canScrollTo(first);
                        return {};
                    }); !access || canScroll) return access;
                // The semantic scroll words the refusal for its own caller.
                if (usage.channel == CallChannel::semantic) return {Status::invalidValue, u"No such scroll position"};
                return usage(u"firstVisibleLine is past the last scroll position");
            },
            [first](ComponentWrite& c) -> Result {
                bool placed = false;
                if (auto access = updateText(c, "TextFieldHandle::setScrollLine", [&](TextFieldState& text) {
                        placed = text.view() != nullptr;
                        if (!placed) text.requestScrollLine(first);
                    }); !access) return access;
                if (placed) c.scrollLinesTo(first);
                else c.invalidate();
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
                return updateText(c, "setWordSegmentation", [mode](TextFieldState& text) {
                    text.setSegmentation(mode);
                });
            }};
    }
    // Selects the word or paragraph at the offset; `arm`: as a double or triple click, so that a drag grows it.
    static auto selectUnit(std::string_view name, unsigned offset, Unit unit, bool arm) {
        return Operation{name,
            [offset](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                bool valid = false;
                if (auto access = inspectText(c, usage.operation, [&](const TextFieldState* text) -> Result {
                        if (!text) return {Status::invalidValue, u"Component is not a text field"};
                        if (text->composing()) return {Status::busy, u"Finish or cancel text composition first"};
                        valid = offset <= text->editing().text.size();
                        return {};
                    }); !access) return access;
                return valid ? Result{} : usage(pastTheEnd);
            },
            [name, offset, unit, arm](ComponentWrite& c) -> Result {
                return updateSelection(c, name, [&](TextFieldState& text) {
                    const TextSpan span = unit == Unit::word ? text.wordAt(offset, c.dictionary()) : text.paragraphAt(offset);
                    text.selectUnit(unit, span, arm);
                });
            }};
    }
    // ---- Reading words and paragraphs: the text is not changed, and a disabled or read-only field answers.
    static constexpr const char16_t* pastTheEnd = u"Offset is past the end of the text";
    template <class Value> using Reading = Value (*)(const ComponentRead&, const TextFieldState&, unsigned offset);
    static TextSpan word(const ComponentRead& c, const TextFieldState& text, unsigned offset) {
        return text.wordAt(offset, c.dictionary());
    }
    static TextSpan paragraph(const ComponentRead&, const TextFieldState& text, unsigned offset) {
        return text.paragraphAt(offset);
    }
    static unsigned stopAfter(const ComponentRead& c, const TextFieldState& text, unsigned offset) {
        return text.wordStop(offset, true, c.dictionary());
    }
    static unsigned stopBefore(const ComponentRead& c, const TextFieldState& text, unsigned offset) {
        return text.wordStop(offset, false, c.dictionary());
    }
    static Result positionAccess(const ComponentRead& c, unsigned offset, const UsageError& usage) {
        if (auto access = c.configurationAccess(true); !access) return access;
        bool valid = false;
        if (auto access = inspectText(c, usage.operation, [&](const TextFieldState* text) -> Result {
                if (!text) return {Status::notSupported, u"Not a text field"};
                valid = offset <= text->editing().text.size();
                return {};
            }); !access) return access;
        return valid ? Result{} : usage(pastTheEnd);
    }
    // The typed reads run through the executor, whose apply step leaves the answer in `value`.
    template <class Value>
    static Query<Value> ask(const HandleRef& handle, std::string_view name, unsigned offset, Reading<Value> read) {
        Value value{};
        return executeRead(handle, value, Operation{name,
            [offset](const ComponentRead& c, const UsageError& usage) { return positionAccess(c, offset, usage); },
            [&](ComponentWrite& c) {
                return inspectText(c, name, [&](const TextFieldState& text) -> Result {
                    value = read(c, text, offset);
                    return {};
                });
            }});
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
                bool isRich = false;
                if (auto access = inspectText(c, usage.operation, [&](const TextFieldState* text) -> Result {
                        isRich = text && text->isRich();
                        return {};
                    }); !access) return access;
                // The plain connection refuses a rich field before it asks for access, the rich one after.
                if (!rich && isRich) return {Status::notSupported, u"A rich field connects with connect_rich_source"};
                if (auto access = c.configurationAccess(); !access) return access;
                if (rich && !isRich) return {Status::notSupported, u"Not a rich text field"};
                if (std::visit([](const auto& s) { return s.read && s.subscribe; }, next)) return {};
                return usage(std::u16string(rich ? FieldPolicy<TextFieldHandle>::richSourceRefusal
                                                 : FieldPolicy<TextFieldHandle>::sourceRefusal));
            },
            [&next](ComponentWrite& c) -> Result {
                // The shared field engine still owns source installation and callback lifetime.
                if (auto* plain = std::get_if<Source<std::u16string>>(&next))
                    return TextFieldState::connect(c, {[read = std::move(plain->read)] { return RichText{read(), {}}; },
                                            std::move(plain->subscribe)});
                return TextFieldState::connect(c, std::move(std::get<Source<RichText>>(next)));
            }};
    }
    // The engine's write connection of this field, after the checks of the field's own.
    static auto connectWrite(PlainTextWrite write, bool immediate) {
        return checkedWriteOperation<TextFieldHandle>(TextFieldWrite{std::move(write)}, immediate, {},
            [immediate](const ComponentRead& c, const UsageError& usage) {
                return inspectText(c, usage.operation, [immediate](const TextFieldState* text) -> Result {
                    if (text && text->isRich())
                        return {Status::notSupported, immediate ? u"A rich field connects with connect_rich_immediate"
                                                                : u"A rich field connects with connect_rich_confirmed"};
                    return {};
                });
            });
    }
    static auto connectRichWrite(RichTextWrite write, bool immediate) {
        const bool provided = static_cast<bool>(write);
        // A missing callback is diagnosed, and the operation named, as this function; everything else as the engine's.
        const std::string_view name = provided ? std::string_view{}
            : immediate ? "TextFieldHandle::connectRichImmediate" : "TextFieldHandle::connectRichConfirmed";
        return checkedWriteOperation<TextFieldHandle>(TextFieldWrite{std::move(write)}, immediate, name,
            [provided](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (auto access = inspectText(c, usage.operation, [](const TextFieldState* text) -> Result {
                        if (!text || !text->isRich()) return {Status::notSupported, u"Not a rich text field"};
                        return {};
                    }); !access) return access;
                if (!provided) return usage(u"A write callback is required");
                return {};
            });
    }
    static auto confirm() { return confirmOperation<TextFieldHandle>("TextFieldHandle::confirm"); }
};
}
