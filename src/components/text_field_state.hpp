#pragma once
// The text field owns the edit history. Shared editing services (keyboard, clipboard, composition and the semantic
// tree) use the same session and ask the field to record or discard edits.
#include "../field_connection.hpp"
#include "../rich_text.hpp"
#include "../word_break.hpp"
#include <variant>

namespace isoduo::detail {
template <> struct FieldPolicy<TextFieldHandle> {
    static constexpr std::string_view readSite = "sourceChanged: text read";
    static constexpr std::string_view richReadSite = "sourceChanged: rich read";  // a field created with Component::rich
    static constexpr std::string_view sourceConnection = "TextFieldHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = u"A text source requires read and subscribe";
    static constexpr std::string_view richSourceConnection = "TextFieldHandle::connectRichSource";
    static constexpr std::u16string_view richSourceRefusal = u"A rich text source requires read and subscribe";
};
template <class Value> struct FieldDraft<Value, TextFieldHandle> { using Read = RichText; };
template <> struct FieldKind<TextFieldHandle> { using Connection = TextFieldState; };

// The write-back of a text field: a plain callback or, for a rich field, one that also takes the styles.
using PlainTextWrite = std::function<Result(const Change<TextFieldHandle>&)>;
using RichTextWrite = std::function<Result(const Change<TextFieldHandle, RichText>&)>;
struct TextFieldWrite {
    std::variant<PlainTextWrite, RichTextWrite> callback;
    explicit operator bool() const {
        return std::visit([](const auto& write) { return bool(write); }, callback);
    }
};

// One step of a field's history: the text, the selection to restore and the styles.
struct TextFieldHistoryEntry { std::u16string text; Selection selection; std::vector<StyleSpan> spans; };
// The state of a text field, in its instance record until the removal safe point. The data connection holds the source and
// the write timing; the draft is the edit session's text, and a rich field adds its styles.
struct TextFieldState : FieldConnection<std::u16string, TextFieldHandle, TextFieldWrite> {
    using Instance = FieldInstance<TextFieldState>;
    static TextFieldState* from(ComponentWrite::Instance c) {
        auto* instance = c.state<Instance>();
        return instance ? &instance->connection : nullptr;
    }
    static const TextFieldState* from(ComponentRead::Instance c) {
        const auto* instance = c.state<Instance>();
        return instance ? &instance->connection : nullptr;
    }
    EditSession session;
    std::vector<TextFieldHistoryEntry> past, future;  // field history; never shared between fields
    float offset = 0;
    int offsetTextSize = 0;
    unsigned offsetAnchor = 0;
    struct MultiView {
        TextFieldView view;               // lines as last arranged (geometry rectangles are unused here)
        std::u16string text;          // the visible text those lines were laid out from
        std::vector<StyleSpan> styles; // and its styled runs (rich fields): a style change can re-wrap too
        int size = 0, width = 0;      // text size and wrap width they were laid out at
        unsigned revision = 0;        // layoutRevision_ they were laid out at: a property change makes them stale
        unsigned first = 0;           // first visible line
        unsigned anchor = 0;          // visible-text offset where that line starts: survives a re-wrap
        unsigned caret = 0;           // caret seen by the last arrange: a different one reveals itself
        bool upstream = false, placed = false;
        std::optional<unsigned> pendingFirst;  // set before the first arrange
        float wantX = 0;             // the column an Up/Down run keeps, in pixels from the line start
        unsigned wantFrom = ~0u;     // the caret that run last left it at: any other caret starts a new run
        ScrollState scroll;           // pixel offset = first * line height, for the field's scrollbar region
    } multi;
    WordSegmentation segmentation = WordSegmentation::dictionary;
    // A double or triple click arms a drag that grows by that unit while the selection stays as the click left it.
    struct UnitDrag { enum class Unit { character, word, paragraph } unit = Unit::character; TextSpan origin; Selection last; } drag;
    bool rich = false;                     // Component::rich
    std::vector<StyleSpan> spans, sourceSpans, originSpans;  // committed styles, last source value, last written value
    std::optional<TextStyle> typing;       // the temporary typing style, valid while the selection has not moved
    std::uint64_t typingMoves = 0;
    std::vector<NamedColor> colors;

    // Prepare the change before the application call. Only an accepted write advances the origin.
    template <class Submit>
    Result submit(TextFieldHandle handle, const TextFieldWrite& write, Submit submitWrite) {
        auto change = Change<TextFieldHandle>{std::move(handle), session.text, origin};
        const auto* richWrite = std::get_if<RichTextWrite>(&write.callback);
        std::optional<Change<TextFieldHandle, RichText>> richChange;
        if (richWrite) {
            richChange.emplace(Change<TextFieldHandle, RichText>{
                std::move(change.field), RichText{std::move(change.value), spans},
                RichText{std::move(change.origin), originSpans}});
        }
        const auto* plainWrite = std::get_if<PlainTextWrite>(&write.callback);
        auto invokeWrite = [&] { return richWrite ? (*richWrite)(*richChange) : (*plainWrite)(change); };
        auto accept = [&] {
            origin = richWrite ? std::move(richChange->value.text) : std::move(change.value);
            originSpans = spans;
        };
        return submitWrite(invokeWrite, accept);
    }

    // Following a source resets undo and redo, and reveals the caret afresh.
    void refresh(RichText&& value) {
        session.cancelComposition();
        if (session.text != value.text || spans != value.spans) ++session.revision;
        session.text = std::move(value.text);
        spans = rich ? std::move(value.spans) : std::vector<StyleSpan>{};
        typing.reset();
        session.select(session.selection.anchor, session.selection.caret);
        past.clear();
        future.clear();
        offset = 0; offsetTextSize = 0; offsetAnchor = 0;
        multi.first = multi.anchor = 0; multi.caret = ~0u; multi.pendingFirst.reset();
    }
    void beginEdit(std::optional<Selection> undoSelection = {}) {
        startDraft();
        past.push_back({session.text, undoSelection.value_or(session.selection), spans});
        future.clear();
    }
    bool applyStyle(std::vector<StyleSpan>&& next) {
        if (next == spans) return false;
        beginEdit();
        spans = std::move(next);
        ++session.revision;
        return true;
    }
    // An unchanged value only moves the caret. Only a change starts a draft and needs a write.
    bool applyReplacement(unsigned first, unsigned last, unsigned length, std::u16string&& next,
                          const std::vector<StyleSpan>* insertedSpans, std::optional<Selection> undoSelection) {
        const auto caret = first + length;
        // Typed or plain-pasted text takes the typing style; inserted spans (a rich paste, a rich value) bring their own.
        std::vector<StyleSpan> nextSpans;
        if (rich) {
            nextSpans = detail::spliceSpans(spans, first, last - first, length,
                                           insertedSpans ? *insertedSpans : detail::uniformSpans(length, insertionStyle(first, last)));
        }
        if (next == session.text && nextSpans == spans) { session.select(caret, caret); return false; }
        beginEdit(undoSelection);
        session.text = std::move(next);
        spans = std::move(nextSpans);
        typing.reset();
        ++session.revision;
        session.select(caret, caret);
        return true;
    }
    // The draft and its styles are what the source last delivered.
    bool sourceMatches() const { return session.text == sourceValue && spans == sourceSpans; }
    // The style of text inserted at [first, last): the temporary typing style while the caret has not moved, else the
    // character before (a paragraph's first character takes the one after it; an empty paragraph is plain).
    TextStyle insertionStyle(unsigned first, unsigned last) const {
        if (typing && typingMoves == session.selectionChanges) return *typing;
        const auto& text = session.text;
        if (first > 0 && text[first - 1] != u'\n') return styleAt(spans, first - 1);
        if (last < text.size() && text[last] != u'\n') return styleAt(spans, last);
        return {};
    }
    // The spans of the visible text, which an IME composition is part of (the preedit takes the typing style); empty for a
    // plain field.
    std::vector<StyleSpan> visibleStyleSpans() const {
        if (!rich) return {};
        if (!session.composing) return spans;
        return compositionSpans(spans, session.begin(), session.end(), static_cast<unsigned>(session.preedit.size()),
                                insertionStyle(session.begin(), session.end()));
    }
};

// A text field can be changed now: not read only, not composing, with a source and a write timing. The edit operations and the
// editing items of the context menu both follow this one rule.
inline bool textEditable(const Component& component, const TextFieldState& field) {
    return !component.readOnly && !field.session.composing && field.writable();
}
}
