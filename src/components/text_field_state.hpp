#pragma once
// The text field owns its session, layout, history and source values. The text field module and the shared editing services
// request changes through its operations, which keep the related values together, and read them through its queries.
#include "../async_clipboard.hpp"
#include "../field_connection.hpp"
#include "../rich_text.hpp"
#include "../word_break.hpp"
#include <algorithm>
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
    // What a drag grows the selection by.
    enum class Unit { character, word, paragraph };
private:
    std::u16string sourceValue_, origin_;
    EditSession session_;
    std::vector<TextFieldHistoryEntry> past_, future_;  // field history; never shared between fields
    float offset_ = 0;
    int offsetTextSize_ = 0;
    unsigned offsetAnchor_ = 0;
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
    } multi_;
    WordSegmentation segmentation_ = WordSegmentation::dictionary;
    // A double or triple click arms a drag that grows by that unit while the selection stays as the click left it.
    struct UnitDrag { Unit unit = Unit::character; TextSpan origin; Selection last; } drag_;
    bool rich_ = false;                     // Component::rich
    std::vector<StyleSpan> spans_, sourceSpans_, originSpans_;  // committed styles, last source value, last written value
    std::optional<TextStyle> typing_;       // the temporary typing style, valid while the selection has not moved
    std::uint64_t typingMoves_ = 0;
    std::vector<NamedColor> colors_;

public:
    // The initial content of a component that is being created.
    void start(std::u16string text, bool rich) { session_.text = std::move(text); rich_ = rich; }

    // ---- The draft. The session is read-only here: the field owns all changes.
    const EditSession& editing() const { return session_; }
    const std::vector<StyleSpan>& styles() const { return spans_; }  // the committed styles of a rich field
    RichText draftValue() const { return {session_.text, spans_}; }
    bool holdsPlain(std::u16string_view value) const { return session_.text == value && spans_.empty(); }
    bool composing() const { return session_.composing; }
    bool isRich() const { return rich_; }
    void updateComposition(std::u16string preedit, unsigned caret) { setComposition(session_, std::move(preedit), caret); }
    void cancelComposition() { session_.cancelComposition(); }
    void select(unsigned anchor, unsigned caret) { session_.select(anchor, caret); }
    void placeCaret(unsigned caret, bool upstream) { session_.caretUpstream = upstream && session_.selection.caret == caret; }

    // ---- History. travel() is one step through it: forward redoes, backward undoes. The caller writes the draft.
    bool canTravel(bool forward) const { return !(forward ? future_ : past_).empty(); }
    void travel(bool forward);

    // ---- Words, paragraphs and the drag that grows by them.
    WordSegmentation segmentation() const { return segmentation_; }
    void setSegmentation(WordSegmentation mode) { segmentation_ = mode; endDrag(); }
    WordSegmentation segmentationInUse(const WordBreaker& dictionary) const {
        return detail::segmentationInUse(session_.text, segmentation_, dictionary);
    }
    Words words(const WordBreaker& dictionary) const { return segmentWords(session_.text, segmentation_, dictionary); }
    TextSpan wordAt(unsigned offset, const WordBreaker& dictionary) const { return wordSpan(session_.text, words(dictionary), offset); }
    TextSpan paragraphAt(unsigned offset) const { return paragraphSpan(session_.text, offset); }
    unsigned wordStop(unsigned offset, bool forward, const WordBreaker& dictionary) const {
        return nextWordStop(session_.text, words(dictionary), offset, forward);
    }
    // Selects the span of a unit; `arm`: as a double or triple click, so that a drag grows the selection by that unit.
    void selectUnit(Unit unit, TextSpan span, bool arm) {
        select(span.begin, span.end);
        endDrag();
        if (arm) drag_ = {unit, span, session_.selection};
    }
    void endDrag() { drag_ = {}; }
    bool draggingUnit() const;
    Result extendDrag(unsigned cell, const WordBreaker& dictionary);

    // ---- The clipboard and a rich field's named colors.
    ClipboardData selectionData() const;
    const std::vector<NamedColor>& colors() const { return colors_; }
    void setColors(std::vector<NamedColor> colors) { colors_ = std::move(colors); }
    std::optional<Color> namedColor(std::string_view name, bool dark) const;

    // ---- The sideways scroll of a single line.
    float textOffset() const { return offset_; }
    unsigned textAnchor(int size) const { return offsetTextSize_ && offsetTextSize_ != size ? offsetAnchor_ : 0; }
    // Keeps where the last arrange put the line, with the text size and the character at its left edge.
    void settleOffset(float offset, int textSize, unsigned anchor) {
        offset_ = std::max(0.f, offset);
        offsetTextSize_ = textSize;
        offsetAnchor_ = anchor;
    }

    // ---- The lines of a multi-line field.
    const TextFieldView* view() const { return multi_.placed ? &multi_.view : nullptr; }
    unsigned lineCount() const { return multi_.placed ? static_cast<unsigned>(multi_.view.lines.size()) : 0; }
    unsigned scrollLine() const { return multi_.pendingFirst.value_or(multi_.first); }
    // Whether `first` is a scroll position. Before the first arrange every line is: that arrange clamps it.
    bool canScrollTo(unsigned first) const { return !multi_.placed || first <= lastScrollLine(); }
    void requestScrollLine(unsigned first) { multi_.pendingFirst = first; }  // taken by the next arrange
    // Takes a new page size into lines already arranged, and answers the first line to show until the next arrange.
    std::optional<unsigned> resizeLines(unsigned visibleLines) {
        if (!multi_.placed) return std::nullopt;
        multi_.view.visible = visibleLines;
        return std::min(multi_.first, lastScrollLine());
    }
    // Writable, and the same object for as long as the field lives: layout keeps a pointer to it in the frame's scroll
    // region, and the shared scrolling writes the pixel offset through that pointer.
    ScrollState& lineScroll() { return multi_.scroll; }
    void settleLines(TextFieldView& layout, int textSize, int width, unsigned revision);
    bool scrollLinesTo(unsigned first);
    bool hasCurrentLines(unsigned revision) const;
    TextFieldView verticalView(unsigned revision, unsigned visibleLines) const;
    void moveLineEdge(const TextFieldView& layout, bool end, bool shift);
    // Returns whether the host must repaint after scrolling.
    bool moveLines(const TextFieldView& layout, int direction, unsigned count, bool shift);

    // A refresh received during a write must not change the value the application just accepted.
    void receive(RichText latest) {
        sourceValue_ = std::move(latest.text);
        sourceSpans_ = std::move(latest.spans);
    }
    RichText latestValue() const { return {sourceValue_, sourceSpans_}; }
    // The source moved away from the value the draft started from, and the draft does not match it.
    bool sourceConflict() const {
        return connected && (origin_ != sourceValue_ || originSpans_ != sourceSpans_) && !sourceMatches();
    }
    // The source value becomes the one a draft starts from, text and styles together.
    void rememberSource() { origin_ = sourceValue_; originSpans_ = sourceSpans_; }
    void acceptValue(RichText value) {
        origin_ = std::move(value.text);
        originSpans_ = std::move(value.spans);
    }
    ConfirmFieldChange changeFor(const TextFieldHandle& handle) const {
        if (rich_) return Change<TextFieldHandle, RichText>{handle, RichText{session_.text, spans_}, RichText{origin_, originSpans_}};
        return Change<TextFieldHandle>{handle, session_.text, origin_};
    }
    void acceptChange(const ConfirmFieldChange& written) {
        if (const auto* styled = std::get_if<Change<TextFieldHandle, RichText>>(&written)) acceptValue(styled->value);
        else origin_ = std::get<Change<TextFieldHandle>>(written).value;
    }

    // Prepare the change before the application call. Only an accepted write advances the origin.
    template <class Submit>
    Result submit(TextFieldHandle handle, const TextFieldWrite& write, Submit submitWrite) {
        auto change = Change<TextFieldHandle>{std::move(handle), session_.text, origin_};
        const auto* richWrite = std::get_if<RichTextWrite>(&write.callback);
        std::optional<Change<TextFieldHandle, RichText>> richChange;
        if (richWrite) {
            richChange.emplace(Change<TextFieldHandle, RichText>{
                std::move(change.field), RichText{std::move(change.value), spans_},
                RichText{std::move(change.origin), originSpans_}});
        }
        const auto* plainWrite = std::get_if<PlainTextWrite>(&write.callback);
        auto invokeWrite = [&] { return richWrite ? (*richWrite)(*richChange) : (*plainWrite)(change); };
        auto accept = [&] {
            origin_ = richWrite ? std::move(richChange->value.text) : std::move(change.value);
            originSpans_ = spans_;
        };
        return submitWrite(invokeWrite, accept);
    }

    // Following a source resets undo and redo, and reveals the caret afresh.
    void refresh(RichText&& value) {
        session_.cancelComposition();
        if (session_.text != value.text || spans_ != value.spans) ++session_.revision;
        session_.text = std::move(value.text);
        spans_ = rich_ ? std::move(value.spans) : std::vector<StyleSpan>{};
        typing_.reset();
        session_.select(session_.selection.anchor, session_.selection.caret);
        past_.clear();
        future_.clear();
        offset_ = 0; offsetTextSize_ = 0; offsetAnchor_ = 0;
        multi_.first = multi_.anchor = 0; multi_.caret = ~0u; multi_.pendingFirst.reset();
    }
    void beginEdit(std::optional<Selection> undoSelection = {}) {
        startDraft();
        past_.push_back({session_.text, undoSelection.value_or(session_.selection), spans_});
        future_.clear();
    }
    // The temporary typing style, which holds until the selection moves.
    void setTypingStyle(TextStyle style) {
        typing_ = std::move(style);
        typingMoves_ = session_.selectionChanges;
    }
    bool applyStyle(std::vector<StyleSpan>&& next) {
        if (next == spans_) return false;
        beginEdit();
        spans_ = std::move(next);
        ++session_.revision;
        return true;
    }
    // An unchanged value only moves the caret. Only a change starts a draft and needs a write.
    bool applyReplacement(unsigned first, unsigned last, unsigned length, std::u16string&& next,
                          const std::vector<StyleSpan>* insertedSpans, std::optional<Selection> undoSelection) {
        const auto caret = first + length;
        // Typed or plain-pasted text takes the typing style; inserted spans (a rich paste, a rich value) bring their own.
        std::vector<StyleSpan> nextSpans;
        if (rich_) {
            nextSpans = detail::spliceSpans(spans_, first, last - first, length,
                                           insertedSpans ? *insertedSpans : detail::uniformSpans(length, insertionStyle(first, last)));
        }
        if (next == session_.text && nextSpans == spans_) { session_.select(caret, caret); return false; }
        beginEdit(undoSelection);
        session_.text = std::move(next);
        spans_ = std::move(nextSpans);
        typing_.reset();
        ++session_.revision;
        session_.select(caret, caret);
        return true;
    }
    // The draft and its styles are what the source last delivered.
    bool sourceMatches() const { return session_.text == sourceValue_ && spans_ == sourceSpans_; }
    // The style of text inserted at [first, last): the temporary typing style while the caret has not moved, else the
    // character before (a paragraph's first character takes the one after it; an empty paragraph is plain).
    TextStyle insertionStyle(unsigned first, unsigned last) const {
        if (typing_ && typingMoves_ == session_.selectionChanges) return *typing_;
        const auto& text = session_.text;
        if (first > 0 && text[first - 1] != u'\n') return styleAt(spans_, first - 1);
        if (last < text.size() && text[last] != u'\n') return styleAt(spans_, last);
        return {};
    }
    // The spans of the visible text, which an IME composition is part of (the preedit takes the typing style); empty for a
    // plain field.
    std::vector<StyleSpan> visibleStyleSpans() const {
        if (!rich_) return {};
        if (!session_.composing) return spans_;
        return compositionSpans(spans_, session_.begin(), session_.end(), static_cast<unsigned>(session_.preedit.size()),
                                insertionStyle(session_.begin(), session_.end()));
    }
private:
    unsigned lastScrollLine() const {  // of the lines as arranged
        const auto count = static_cast<unsigned>(multi_.view.lines.size());
        return count > multi_.view.visible ? count - multi_.view.visible : 0;
    }
};

// A text field can be changed now: not read only, not composing, with a source and a write timing. The edit operations and the
// editing items of the context menu both follow this one rule.
inline bool textEditable(const ComponentRead& c, const TextFieldState& field) {
    return !c.component().readOnly && !field.composing() && field.writable(c.hasGroupWriteTiming());
}
}
