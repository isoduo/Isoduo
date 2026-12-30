// The text field component type module (module.hpp says what a module holds). The operations are in text_field.hpp, which the
// shared UI foundation runs for the keyboard, the context menu, the pointer and the semantic tree too; this file holds the
// component type (layout, painting, the semantic description and the keys) and the typed handle.
#include "text_field.hpp"
#include "module.hpp"
#include "../appearance_adaptation.hpp"
#include "../justify.hpp"
#include "../menu_ids.hpp"
#include "../rich_text.hpp"
#include "../text_field_adaptation.hpp"
#include "../word_break.hpp"
#include <cmath>
#include <stdexcept>

namespace isoduo {
namespace detail {
namespace {
using Module = TypeModule<TextFieldHandle>;
using S = ComponentState;
Rect offset(Rect rect, Rect origin) { return {rect.x + origin.x, rect.y + origin.y, rect.w, rect.h}; }
// The focus ring of a text field is drawn at the edge of its surface, so whatever the surface holds (the editor and, in an
// appearance that puts it inside, the label) keeps a ring's thickness of room from every edge. Missing room is added: the
// content moves in from the sides, and the surface grows at the top and bottom, pushing what follows it down. It does this
// whether or not the field is focused, so focus never moves anything.
void keepRingRoom(TextFieldLayout& f, int ring) {
    const Rect surface = f.surface;
    if (surface.w <= 0 || surface.h <= 0) return;
    auto held = [&](const Rect& r) {
        return r.w > 0 && r.h > 0 && r.x >= surface.x && r.y >= surface.y && r.x + r.w <= surface.x + surface.w && r.y + r.h <= surface.y + surface.h;
    };
    Rect* contents[] = {&f.label, &f.editor};
    int left = ring, right = ring, top = ring, bottom = ring;  // the room each side already has, capped at what is needed
    for (const Rect* r : contents) {
        if (!held(*r)) continue;
        left = std::min(left, r->x - surface.x);
        right = std::min(right, surface.x + surface.w - (r->x + r->w));
        top = std::min(top, r->y - surface.y);
        bottom = std::min(bottom, surface.y + surface.h - (r->y + r->h));
    }
    const int addLeft = ring - left, addRight = ring - right, addTop = ring - top, addBottom = ring - bottom;
    if (!addLeft && !addRight && !addTop && !addBottom) return;
    const int grow = addTop + addBottom, below = surface.y + surface.h;
    for (Rect* r : contents)
        if (held(*r)) { r->x += addLeft; r->w = std::max(0, r->w - addLeft - addRight); r->y += addTop; }
    for (Rect* r : {&f.description, &f.error}) if (r->h > 0 && r->y >= below) r->y += grow;
    f.surface.h += grow;
    f.height += grow;
}
// The text field's base appearance draws around the editor: an outlined box, or a filled one with a line at its bottom
// when the arrangement says underline, then the label and the messages under it. Both official appearances use it.
class BaseTextFieldDrawing final : public TextFieldDrawing {
public:
    void paintSurface(ComponentPaint& c) const override {
        const auto box = boxOf(c);
        if (c.placement.textField.underline) c.rounded(box.surface, box.radius, box.fill);
        else c.frame(box.surface, box.radius, box.thin, box.edge, box.fill, box.mark);
    }
    void paintIndicator(ComponentPaint& c) const override {
        if (!c.placement.textField.underline) return;
        const auto box = boxOf(c);
        marked(c, box.mark, [&] { c.fill({box.surface.x, box.surface.y + box.surface.h - 2 * box.thin, box.surface.w, 2 * box.thin}, box.edge); });
    }
    void paintLabel(ComponentPaint& c) const override {
        const auto p = c.palette();
        paintLines(c, c.placement.labelLines, c.placement.captionSize, c.semantics.invalid ? p.error : p.muted);
    }
    void paintMessages(ComponentPaint& c) const override {
        const auto p = c.palette();
        paintLines(c, c.placement.descriptionLines, c.placement.captionSize, p.muted);
        paintErrors(c, c.placement.errorLines, c.placement.captionSize, p.error);
    }
private:
    struct Box { Rect surface; int radius, thin; Color fill, edge; PaintRole mark; };
    static Box boxOf(ComponentPaint& c) {
        const auto p = c.palette();
        const bool enabled = c.semantics.enabled, invalid = c.semantics.invalid;
        // The edge identifies the field: outline when usable, the light divider color when disabled, error when invalid.
        return {offset(c.placement.textField.surface, c.placement.bounds), scaled(c.scale, c.read().appearanceCalls(c.appearance).radius()),
                scaled(c.scale, c.presentation().thin), enabled ? p.surface : p.background,
                invalid ? p.error : enabled ? p.outline : p.border, invalid ? PaintRole::errorIndicator : PaintRole::content};
    }
};
}
class TextField final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component& c) const override {
        auto state = std::make_unique<Module::State>();
        state->connection.start(c.value, c.rich);
        return state;
    }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::readOnly, S::error, S::conflict}); }
    void adopt(const Component& c) const override {
        if (!validTextField(c)) throw std::invalid_argument("Invalid initial text");
    }
    bool focusAlwaysVisible(const ComponentSnapshot& s) const override { return !s.readOnly && s.enabled; }
    bool labelsInPlacement() const override { return true; }
    // The caret's own line, also in a multi-line field.
    std::optional<Rect> keyboardAnchor(const ComponentRead& c, const Placement& target, const std::optional<OptionValue>&, int) const override {
        Rect anchor{target.bounds.x, target.bounds.y + target.textField.editor.y, 0, target.textField.editor.h};
        Module::inspectText(c, "keyboardAnchor", [&](const TextFieldState* field) -> Result {
            if (field) {
                const auto caret = target.caretRect(field->editing().visibleCaret());
                anchor = {caret.x, caret.y, 0, caret.h};
            }
            return {};
        });
        return anchor;
    }
    bool hasBuiltinMenu() const override { return true; }
    void builtinMenuEntries(const ComponentRead& c, bool clipboardText, std::vector<MenuEntry>& raw) const override {
        Module::inspectText(c, "builtinMenuEntries", [&](const TextFieldState* state) -> Result {
            if (!state) throw std::logic_error("Component has no field state");
            const auto& field = *state;
            const bool editable = textEditable(c, field);
            const bool selected = field.editing().begin() != field.editing().end();
            auto separator = [&] { MenuEntry entry; entry.separator = true; raw.push_back(std::move(entry)); };
            auto add = [&](const char* id, std::u16string label, char16_t key, std::u16string hint, bool enabled) {
                raw.push_back({id, std::move(label), std::move(hint), enabled, false, key});
            };
            add(menuUndo, u"Undo", u'U', u"Ctrl+Z", editable && field.canTravel(false));
            add(menuRedo, u"Redo", u'R', u"Ctrl+Y", editable && field.canTravel(true));
            separator();
            add(menuCut, u"Cut", u'T', u"Ctrl+X", editable && selected);
            add(menuCopy, u"Copy", u'C', u"Ctrl+C", selected);
            add(menuPaste, u"Paste", u'P', u"Ctrl+V", editable && clipboardText);
            add(menuDelete, u"Delete", u'D', u"Del", editable && selected);
            separator();
            add(menuSelectAll, u"Select All", u'A', u"Ctrl+A", true);
            if (field.isRich()) {  // Windows rich-edit style: the character styles follow the editing items. U is shared with Undo.
                separator();
                add(menuBold, u"Bold", u'B', u"Ctrl+B", editable);
                add(menuItalic, u"Italic", u'I', u"Ctrl+I", editable);
                add(menuUnderline, u"Underline", u'U', u"Ctrl+U", editable);
            }
            return {};
        });
    }
    Result runBuiltinMenu(ComponentWrite& c, std::string_view command) const override {
        if (command == menuUndo) return c.perform(Module::travel(false));
        if (command == menuRedo) return c.perform(Module::travel(true));
        if (command == menuCut) return c.perform(Module::cut());
        if (command == menuCopy) return c.perform(Module::copy());
        if (command == menuPaste) return c.pasteClipboard();
        if (command == menuDelete) return c.deleteSelection();
        if (command == menuBold) return c.perform(Module::toggleStyle(StyleAttribute::bold));
        if (command == menuItalic) return c.perform(Module::toggleStyle(StyleAttribute::italic));
        if (command == menuUnderline) return c.perform(Module::toggleStyle(StyleAttribute::underline));
        if (command == menuSelectAll) {
            unsigned end = 0;
            if (auto access = Module::inspectText(c, "Select All", [&](const TextFieldState* field) -> Result {
                    if (!field) return {Status::invalidValue, u"Component is not a text field"};
                    end = static_cast<unsigned>(field->editing().text.size());
                    return {};
                }); !access) return access;
            return c.perform(Module::select(0, end));
        }
        return {Status::notFound, u"Menu item not found"};
    }
    std::optional<std::u16string> displayText(const ComponentRead& c) const override {
        std::optional<std::u16string> text;
        Module::inspectText(c, "displayText", [&](const TextFieldState* field) -> Result {
            if (field) text = field->editing().text;
            return {};
        });
        return text;
    }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        s.multiline = c.multiline();
        Module::inspectText(c, "describe", [&](const TextFieldState* state) -> Result {
            if (!state) return {};
            const auto& field = *state;
            if (s.multiline) s.scroll = TextFieldScroll{field.scrollLine(), c.visibleLines(), field.lineCount()};
            s.sourceConflict = field.sourceConflict();
            s.rich = field.isRich();
            return {};
        });
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        Module::inspectText(c, "describeAdmissions", [&](const TextFieldState* state) -> Result {
            if (!state) return {};
            if (c.multiline()) out.push_back(Admission::scroll);
            out.insert(out.end(), {Admission::select, Admission::copy});
            const auto& field = *state;
            if (textEditable(c, field)) {
                out.insert(out.end(), {Admission::edit, Admission::cut, Admission::paste});
                if (field.isRich()) out.push_back(Admission::style);
                if (field.canTravel(false)) out.push_back(Admission::undo);
                if (field.canTravel(true)) out.push_back(Admission::redo);
            }
            return {};
        });
    }
    void describeNode(const ComponentRead& c, const ComponentSnapshot&, const NodeRef& ref, NodeSnapshot& n) const override {
        Module::inspectText(c, "describeNode", [&](const TextFieldState* state) -> Result {
            if (!state) return {};
            const auto& field = *state;
            n.textSelection = field.editing().selection; n.textRevision = field.editing().revision;
            if (field.isRich()) {
                n.styles = field.styles();
                n.typingStyle = field.insertionStyle(field.editing().begin(), field.editing().end());
            }
            if (!ref.item) {
                n.wordSegmentation = field.segmentation();
                n.wordSegmentationInUse = field.segmentationInUse(c.dictionary());
            }
            return {};
        });
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (c.item) return;
        auto add = [&](Verb verb, bool condition) { if (condition) out.push_back(verb); };
        add(Verb::setValue, c.admits(Admission::edit));
        add(Verb::select, c.admits(Admission::select));
        add(Verb::undo, c.admits(Admission::undo));
        add(Verb::redo, c.admits(Admission::redo));
        add(Verb::copy, c.admits(Admission::copy));
        add(Verb::cut, c.admits(Admission::cut));
        add(Verb::paste, c.admits(Admission::paste));
        add(Verb::scroll, c.semantics.multiline && c.admits(Admission::scroll));
        flowVerbs(c, out);
        add(Verb::setStyle, c.admits(Admission::style));
        add(Verb::setTypingStyle, c.admits(Admission::style));
        for (auto wordVerb : {Verb::setWordSegmentation, Verb::selectWord, Verb::selectParagraph, Verb::doubleClick, Verb::tripleClick})
            add(wordVerb, c.admits(Admission::select));
    }
    bool confirmPending(const ComponentRead& c) const override {
        bool pending = false;
        Module::inspectText(c, "confirmPending", [&](const TextFieldState* field) -> Result {
            pending = field && bool(field->confirmed);
            return {};
        });
        return pending;
    }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: not this type's verb.
    std::optional<Result> perform(const PerformContext& context) const override {
        auto c = context.write();
        const Id id = context.ref.id;  // a callback may change the caller's reference
        // The layout, scroll and word verbs.
        if (!context.ref.item && isFlowVerb(context.verb)) {
            const auto flow = [&](std::string_view name, const auto* value) -> Result {
                if (!value) return context.invalidArgument();
                return c.perform(Module::flow(name, *value));
            };
            if (context.verb == Verb::setTextAlign) return flow("setTextAlign", std::get_if<TextAlign>(&context.argument));
            if (context.verb == Verb::setJustifyMethod)
                return flow("setJustifyMethod", std::get_if<JustifyMethod>(&context.argument));
            if (context.verb == Verb::setLineSpacing) return flow("setLineSpacing", std::get_if<double>(&context.argument));
            return flow("setParagraphSpacing", std::get_if<int>(&context.argument));
        }
        const auto* number = std::get_if<int>(&context.argument);
        const bool placed = number && *number >= 0;
        const auto at = placed ? static_cast<unsigned>(*number) : 0u;
        if (context.verb == Verb::scroll) {
            if (!c.multiline()) return Result{Status::notSupported, {}};
            if (!placed) return context.invalidArgument();
            return c.perform(Module::setScrollLine(at));
        }
        if (context.verb == Verb::setWordSegmentation) {
            if (const auto* mode = std::get_if<WordSegmentation>(&context.argument))
                return c.perform(Module::setWordSegmentation(*mode));
            return context.invalidArgument();
        }
        using Unit = Module::Unit;
        const auto select = [&](std::string_view name, Unit unit, bool arm) -> Result {
            if (!placed) return context.invalidArgument();
            return c.perform(Module::selectUnit(name, at, unit, arm));
        };
        if (context.verb == Verb::selectWord) return select("TextFieldHandle::selectWord", Unit::word, false);
        if (context.verb == Verb::selectParagraph) return select("TextFieldHandle::selectParagraph", Unit::paragraph, false);
        if (context.verb == Verb::doubleClick) return select("TextFieldHandle::doubleClick", Unit::word, true);
        if (context.verb == Verb::tripleClick) return select("TextFieldHandle::tripleClick", Unit::paragraph, true);
        // The basic verbs: focus, confirm and the whole value.
        if (!context.ref.item) {
            if (context.verb == Verb::focus) return c.perform(Module::focus());
            // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
            if (context.verb == Verb::confirm && confirmPending(c)) {
                return c.perform(Module::confirm());
            }
            if (context.verb == Verb::setValue) {
                // An edit for no typed handle: the declaration takes its own copy of the value.
                if (const auto* value = std::get_if<std::u16string>(&context.argument)) {
                    std::u16string copy = *value;
                    return c.perform(Module::setValue(copy));
                }
                if (const auto* value = std::get_if<RichText>(&context.argument)) {
                    RichText copy = *value;
                    Query<RichText> normal;
                    return c.perform(Module::setRichValue(copy, normal));
                }
                return context.invalidArgument();
            }
        }
        if (context.verb == Verb::setStyle) {
            if (auto edit = std::get_if<StyleEdit>(&context.argument)) return c.perform(Module::setStyle(edit->begin, edit->end, edit->change));
            return context.invalidArgument();
        }
        if (context.verb == Verb::setTypingStyle) {
            if (auto style = std::get_if<TextStyle>(&context.argument)) {
                TextStyle copy = *style;
                return c.perform(Module::setTypingStyle(copy));
            }
            return context.invalidArgument();
        }
        if (context.verb == Verb::select) {
            if (auto selection = std::get_if<Selection>(&context.argument)) return c.perform(Module::select(selection->anchor, selection->caret));
            return context.invalidArgument();
        }
        if (context.verb == Verb::undo) return c.perform(Module::travel(false));
        if (context.verb == Verb::redo) return c.perform(Module::travel(true));
        if (context.verb == Verb::copy) return c.perform(Module::copy());
        if (context.verb == Verb::cut) return c.perform(Module::cut());
        if (context.verb == Verb::paste) {
            if (auto value = std::get_if<std::u16string>(&context.argument)) {
                std::optional<std::u16string> insertion, next;
                return c.perform(Module::paste(*value, insertion, next));
            }
            return context.invalidArgument();
        }
        return std::nullopt;
    }
    std::string_view name() const override { return "text"; }
    Role role() const override { return Role::textField; }
    bool supportsTextFlow() const override { return true; }
    bool supportsRichText() const override { return true; }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<TextFieldHandle>(); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        const auto& component = c.component;
        const auto read = c.read();
        const auto& settings = read.settings();
        int line = c.measure.lineHeight(p.textSize);
        auto semantics = c.describe();
        auto name = semantics.name;
        if (component.readOnly()) name += c.presentation().readOnlySuffix;
        if (!component.enabled()) name += c.presentation().disabledSuffix;
        int caption = p.captionSize = std::max(1, p.textSize * 7 / 8);
        const int ring = read.focusRingWidth(c.appearance, c.scale);
        // The areas of the roles come from the appearance's adaptation of the text field, or from its public hook when it has
        // none (text_field_adaptation.hpp). What the framework owns stays here: it checks an adaptation's answer, keeps the
        // focus ring's room and lays the text out inside the areas.
        const auto* adapted = appearanceAdaptation<TextFieldAdaptation>(c.appearance);
        const auto areas = [&](const TextFieldHeights& heights) {
            return adapted ? adapted->arrange(c.width, heights, c.scale, settings.density)
                           : read.appearanceCalls(c.appearance).arrangeTextField(c.width, heights, c.scale, settings.density);
        };
        auto probe = areas({line, line, line, line});
        keepRingRoom(probe, ring);
        auto label = block(c.measure, name, caption, probe.label.w);
        auto descriptionText = semantics.description;
        if (semantics.sourceConflict) {
            if (!descriptionText.empty()) descriptionText += u"\n";
            descriptionText += c.presentation().conflictSuffix;
        }
        auto description = block(c.measure, descriptionText, caption, probe.description.w);
        auto error = block(c.measure, semantics.error, caption, probe.error.w);
        const int row = textRow(line, component.lineSpacing());
        // A fixed number of lines: every row, plus room for a paragraph gap between each pair of them.
        const int editorHeight = component.multiline() ? row * static_cast<int>(component.visibleLines()) + paragraphGap(component.paragraphSpacing(), c.scale) * static_cast<int>(component.visibleLines() - 1) : row;
        const TextFieldHeights heights{heightOf(label), heightOf(description), heightOf(error), editorHeight};
        p.textField = areas(heights);
        if (adapted) checkAreas(p.textField, heights, c.width);
        keepRingRoom(p.textField, ring);
        auto anchor = [](std::vector<Line>& lines, Rect at) { for (auto& l : lines) { l.bounds.x += at.x; l.bounds.y += at.y; } };
        anchor(label, p.textField.label); anchor(description, p.textField.description); anchor(error, p.textField.error);
        p.labelLines = std::move(label); p.descriptionLines = std::move(description); p.errorLines = std::move(error);
        p.bounds = {0, 0, c.width, p.textField.height};
        if (component.multiline()) { arrangeLines(c, line, row); return; }
        std::u16string visibleText;
        std::uint64_t revision = 0, selectionChanges = 0;
        unsigned visibleCaret = 0, textAnchor = 0;
        float offset = 0.f;
        const bool focused = read.focused();
        if (!read.inspectInstance("arrangeTextField: capture", [&](const ComponentRead::Instance& instance, bool) -> Result {
                const auto& field = *TextFieldState::from(instance);
                const auto& session = field.editing();
                visibleText = compositionText(session);
                revision = session.revision;
                selectionChanges = session.selectionChanges;
                visibleCaret = session.visibleCaret();
                textAnchor = field.textAnchor(p.textSize);
                offset = field.textOffset() * c.scale;
                return {};
            })) return;
        p.run = c.measure.measure(visibleText, p.textSize);
        p.textTop = (row - line) / 2;
        // The anchor of the size the offset was set at: a different text size keeps the same text on screen.
        if (!focused && textAnchor) offset = p.run.x(textAnchor);
        float room = static_cast<float>(p.textField.editor.w - static_cast<int>(std::lround(c.presentation().inset * c.scale)));
        if (focused) {
            float caret = p.run.x(visibleCaret);
            if (caret - offset > room) offset = caret - room;
            if (caret < offset) offset = caret;
        }
        offset = std::clamp(offset, 0.f, std::max(0.f, p.run.width - room));
        if (c.settle && focused == read.focused()) {
            const auto stop = std::find_if(p.run.stops.begin(), p.run.stops.end(), [offset](const auto& item) { return item.second >= offset - 0.01f; });
            c.write().updateInstance("arrangeTextField: settle", [&](ComponentWrite::Instance& instance) -> Result {
                auto& field = *TextFieldState::from(instance);
                const auto& session = field.editing();
                if (revision == session.revision && selectionChanges == session.selectionChanges &&
                    visibleCaret == session.visibleCaret() && visibleText == compositionText(session))
                    field.settleOffset(offset / c.scale, p.textSize, stop == p.run.stops.end() ? 0 : stop->first);
                return {};
            });
        }
        p.offset = offset;
        // Text that fits is placed by its alignment; text that does not fit scrolls from its start as before.
        // A single line is the last line of its paragraph, so justify leaves it left-aligned (#84).
        const auto align = drawnTextAlign(component.textAlign(), settings);
        if (p.run.width <= room && (align == TextAlign::center || align == TextAlign::right))
            p.shift = align == TextAlign::center ? std::max(0.f, (static_cast<float>(p.textField.editor.w) - p.run.width) / 2) : room - p.run.width;
    }
    // Multi-line: wrap at the edge, reserve the scrollbar's width whether or not it shows, and let
    // core decide the first visible line (scroll position, caret reveal, font-size anchor).
    static void arrangeLines(ComponentLayout& c, int line, int row) {
        auto& p = c.placement;
        const auto read = c.read();
        auto& view = p.view;
        p.multiline = true;
        view.visible = c.component.visibleLines(); view.lineHeight = line; view.rowHeight = row;
        const int bar = scaled(c.scale, 10), gap = scaled(c.scale, 4);
        const Rect editor = p.textField.editor;
        view.text = {editor.x, editor.y, std::max(0, editor.w - bar - gap), editor.h};
        view.track = {editor.x + editor.w - bar, editor.y, bar, editor.h};
        if (!c.settle) return;  // a measurement probe only needs the fixed height
        const int slack = scaled(c.scale, c.presentation().inset);  // room for a caret at a line end
        const int wrapWidth = std::max(1, view.text.w - slack);
        std::u16string visibleText;
        std::vector<StyleSpan> styles;
        std::uint64_t revision = 0;
        if (!read.inspectInstance("arrangeLines: capture", [&](const ComponentRead::Instance& instance, bool) -> Result {
                const auto& field = *TextFieldState::from(instance);
                visibleText = compositionText(field.editing());
                revision = field.editing().revision;
                styles = field.visibleStyleSpans();
                return {};
            })) return;
        // Wrap and measure each rich run in its own face.
        view.lines = wrapLines(c.measure, visibleText, p.textSize, wrapWidth, c.component.rich() ? &styles : nullptr);
        const auto align = drawnTextAlign(c.component.textAlign(), read.settings());
        // Rows: one per line, a paragraph gap after each hard line. Alignment: centered in the text area,
        // right-aligned to the wrap edge (which keeps the caret's slack free at the right).
        const int paragraph = paragraphGap(c.component.paragraphSpacing(), c.scale);
        int top = 0;
        for (std::size_t i = 0; i < view.lines.size(); ++i) {
            auto& item = view.lines[i];
            item.top = top;
            top += row + (item.soft ? 0 : paragraph);
            if (align == TextAlign::center) item.shift = std::max(0.f, (static_cast<float>(view.text.w) - item.run.width) / 2);
            else if (align == TextAlign::right) item.shift = std::max(0.f, static_cast<float>(wrapWidth) - item.run.width);
            else if (align == TextAlign::justify && item.soft) {
                // Every wrapped piece but the paragraph's last is stretched to the wrap edge; its stops carry the
                // added width, so the caret, hits, selection and the input method follow the drawn pieces. A rich
                // line is also cut at every style boundary (no extra there), so each piece lies inside one style run.
                if (auto stretched = justifyLine(c.measure, std::u16string_view(visibleText).substr(item.begin, item.end - item.begin), p.textSize, item.run,
                                                  static_cast<float>(wrapWidth), c.component.justifyMethod(), item.pieces.empty() ? nullptr : &item.pieces)) {
                    item.run = std::move(stretched->run);
                    item.segments = std::move(stretched->segments);
                    for (auto& piece : item.pieces) {  // a style run is drawn where its first piece starts and reaches the end of its last one
                        const TextSegment* first = nullptr; const TextSegment* last = nullptr;
                        for (const auto& segment : item.segments)
                            if (segment.begin >= piece.begin && segment.end <= piece.end) { if (!first) first = &segment; last = &segment; }
                        if (first) { piece.x = first->x; piece.width = last->x + last->width - first->x; }
                    }
                }
            }
            for (auto& piece : item.pieces) piece.x += item.shift;  // rich runs are drawn where the aligned line is (a justified line has no shift)
        }
        bool current = false;
        if (!read.inspectInstance("arrangeLines: verify", [&](const ComponentRead::Instance& instance, bool) -> Result {
                const auto& field = *TextFieldState::from(instance);
                current = revision == field.editing().revision && visibleText == compositionText(field.editing()) &&
                          styles == field.visibleStyleSpans();
                return {};
            })) return;
        if (current) c.write().settleLines(view, p.textSize, wrapWidth);
        const int count = static_cast<int>(view.lines.size()), visible = static_cast<int>(view.visible);
        if (count > visible) {
            const int extent = count * row, maximum = (count - visible) * row;
            const int thumb = std::min(view.track.h, std::max(scaled(c.scale, 24), view.track.h * view.track.h / std::max(1, extent)));
            view.thumb = {view.track.x, view.track.y + (view.track.h - thumb) * static_cast<int>(view.first) * row / maximum, view.track.w, thumb};
        }
    }
    struct PaintText {
        std::u16string text;
        unsigned first = 0, last = 0, caret = 0;
        bool composing = false;
    };
    static std::optional<PaintText> textForPaint(const ComponentPaint& c) {
        if (!c.admitted()) return std::nullopt;
        PaintText text;
        if (!c.read().inspectInstance("paintTextField: capture", [&](const ComponentRead::Instance& instance, bool) -> Result {
                const auto& session = TextFieldState::from(instance)->editing();
                text.text = compositionText(session);
                text.first = session.begin();
                text.last = session.composing ? text.first + static_cast<unsigned>(session.preedit.size()) : session.end();
                text.caret = session.visibleCaret();
                text.composing = session.composing;
                return {};
            })) return std::nullopt;
        return text;
    }
    static void paintLinesOf(ComponentPaint& c) {
        const auto& item = c.placement;
        const auto& view = item.view;
        const auto p = c.palette();
        const bool focused = c.semantics.focused, enabled = c.semantics.enabled;
        auto d = [&](int value) { return scaled(c.scale, value); };
        const int inset = d(c.presentation().inset);
        const auto captured = textForPaint(c);
        if (!captured) return;
        const auto& [text, first, last, caret, composing] = *captured;
        if (view.thumb.h) {
            c.rounded(view.track, view.track.w / 2, p.panel);
            c.rounded(view.thumb, view.thumb.w / 2, enabled ? p.outline : p.border);  // a component edge: outline when usable
        }
        c.clip(view.text);
        const unsigned endLine = static_cast<unsigned>(std::min<std::size_t>(view.first + view.visible, view.lines.size()));
        for (unsigned i = view.first; i < endLine; ++i) {
            const auto& line = view.lines[i];
            const int y = view.rowY(i), row = view.rowHeight, dy = (row - view.lineHeight) / 2;  // the row; the glyphs sit in its middle
            auto xAt = [&](unsigned offset) { return view.text.x + static_cast<int>(std::lround(view.xInLine(i, offset))); };
            if (focused && last > first) {
                const unsigned a = std::max(first, line.begin), b = std::min(last, line.end);
                const bool coversBreak = !composing && !line.soft && line.end < text.size() && first <= line.end && last > line.end;
                const int extra = coversBreak ? d(6) : 0;  // a selected line break shows as a short block
                if (a < b || coversBreak) {
                    const int from = xAt(std::min(a, line.end)), to = xAt(std::max(a, b)) + extra;
                    if (composing) marked(c, PaintRole::composition, [&] { c.fill({from, y + row - dy - inset, to - from, inset}, p.accent); });
                    else marked(c, PaintRole::selection, [&] { c.fill({from, y, to - from, row}, p.selection); });
                }
            }
            const Color base = enabled ? p.text : p.muted;
            if (line.end > line.begin && line.pieces.empty()) {
                if (line.segments.empty()) c.text(std::u16string_view(text).substr(line.begin, line.end - line.begin), item.textSize, xAt(line.begin), y + dy, base);
                else drawSegments(line.segments, std::u16string_view(text).substr(line.begin, line.end - line.begin), 0, line.end - line.begin,  // a justified line, piece by piece (#84)
                                   [&](std::u16string_view piece, float x) { c.text(piece, item.textSize, view.text.x + static_cast<int>(std::lround(line.shift + x)), y + dy, base); });
            }
            // A rich line is drawn run by run: its face, its color (by name, for the theme of the moment) and its underline.
            // piece.x already includes the line's alignment shift; a justified line is drawn segment by segment (#84),
            // every segment inside one style run, and the run's underline spans the added gaps.
            for (const auto& piece : line.pieces) {
                const int left = view.text.x + static_cast<int>(std::lround(piece.x));
                Color color = base;  // a disabled field is muted whatever the colors say
                if (enabled)
                    if (auto named = c.read().namedColor(piece.style.color)) color = *named;
                const FontStyle face{piece.style.bold, piece.style.italic};
                if (line.segments.empty())
                    c.styledText(std::u16string_view(text).substr(line.begin + piece.begin, piece.end - piece.begin), item.textSize, face, left, y + dy, color);
                else drawSegments(line.segments, std::u16string_view(text).substr(line.begin, line.end - line.begin), piece.begin, piece.end,
                                   [&](std::u16string_view part, float x) { c.styledText(part, item.textSize, face, view.text.x + static_cast<int>(std::lround(line.shift + x)), y + dy, color); });
                if (piece.style.underline) {
                    const int width = static_cast<int>(std::lround(piece.x + piece.width)) - static_cast<int>(std::lround(piece.x));
                    c.fill({left, y + dy + view.lineHeight * 5 / 6, width, std::max(1, item.textSize / 14)}, color);
                }
            }
        }
        if (focused && c.windowFocused && enabled) {
            const unsigned caretLine = view.lineOf(caret);
            if (caretLine >= view.first && caretLine < endLine)
                marked(c, PaintRole::caret, [&] { c.fill({item.caretX(caret), item.caretY(caret), d(c.presentation().thin) + 1, view.rowHeight}, p.accent); });
        }
    }
    void paint(ComponentPaint& c) const override {
        const auto& item = c.placement;
        const auto& semantics = c.semantics;
        const auto& f = item.textField;
        auto p = c.palette();
        auto d = [&](int value) { return scaled(c.scale, value); };
        auto surface = offset(f.surface, item.bounds), editor = offset(f.editor, item.bounds);
        bool focused = semantics.focused, enabled = semantics.enabled;
        const auto* adapted = appearanceAdaptation<TextFieldAdaptation>(c.appearance);
        static const BaseTextFieldDrawing base;
        const auto* own = adapted ? adapted->drawing() : nullptr;
        const TextFieldDrawing& drawing = own ? *own : base;
        const int radius = d(c.read().appearanceCalls(c.appearance).radius()), thin = d(c.presentation().thin);
        // The focus ring and the hover overlay follow the box of the field; an adaptation cannot leave them out.
        if (c.focusVisible) {  // the focus ring replaces the edge, or the underline of the underline style
            const auto shape = c.focusRing(surface, radius, enabled ? p.surface : p.background, semantics.invalid);
            if (c.hovered()) c.hover(shape.inner, shape.innerRadius);
        } else {
            drawing.paintSurface(c);
            if (c.hovered()) {  // what hover covers: the box inside its edge, or all of an underlined box
                const auto shape = f.underline ? ComponentPaint::RingShape{surface, radius, radius} : ComponentPaint::ringShape(surface, radius, thin);
                c.hover(shape.inner, shape.innerRadius);
            }
            drawing.paintIndicator(c);
        }
        drawing.paintLabel(c);
        drawing.paintMessages(c);
        if (item.multiline) { paintLinesOf(c); return; }
        const auto captured = textForPaint(c);
        if (!captured) return;
        const auto& [visibleText, first, last, caret, composing] = *captured;
        c.clip(editor);
        auto at = [&](unsigned position) { return item.caretX(position); };
        if (focused) {
            if (last > first) {
                if (composing) marked(c, PaintRole::composition, [&] { c.fill({at(first), editor.y + editor.h - item.textTop - d(c.presentation().inset), at(last) - at(first), d(c.presentation().inset)}, p.accent); });
                else marked(c, PaintRole::selection, [&] { c.fill({at(first), editor.y, at(last) - at(first), editor.h}, p.selection); });
            }
        }
        c.text(visibleText, item.textSize, item.caretX(0), editor.y + item.textTop, enabled ? p.text : p.muted);
        if (focused && c.windowFocused && enabled) marked(c, PaintRole::caret, [&] { c.fill({at(caret), editor.y, d(c.presentation().thin) + 1, editor.h}, p.accent); });
    }
    bool selectsText() const override { return true; }
private:
    // The framework's check of an adaptation's arrangement. The roles a text field has follow from its content alone: a
    // label, the editor, and a description and an error while there is text for them. An adaptation may place them
    // differently at each density but cannot add or drop one. An internal framework error (ADR 0022), since only the
    // framework's own adaptations exist. The public hook of another appearance is application code and is not checked.
    static void checkAreas(const TextFieldLayout& f, const TextFieldHeights& text, int width) {
        auto fail = [](std::string_view what) { failAdaptation("the text field", what); };
        if ((f.label.h > 0) != (text.label > 0)) fail("the label's area is missing or extra");
        if (f.editor.h < text.editor) fail("the editor's area is missing or shorter than its text");
        if ((f.description.h > 0) != (text.description > 0)) fail("the description's area is missing or extra");
        if ((f.error.h > 0) != (text.error > 0)) fail("the error's area is missing or extra");
        for (const Rect& area : {f.label, f.surface, f.editor, f.description, f.error})
            if (!containsRect({0, 0, width, f.height}, area)) fail("an area lies outside the component");
        // The focus ring frames the box, so the box holds the editor.
        if (!containsRect(f.surface, f.editor)) fail("the editor lies outside the box of the field");
    }
public:
    bool handlesKey(const ComponentRead& c, KeyPress key) const override {
        // Multi-line fields also take Enter and the vertical keys; Ctrl+Enter is left to shortcuts.
        const bool multi = c.multiline();
        // A rich field also takes Ctrl+B / I / U before any application shortcut on them.
        const bool styleKey = c.rich() && (key.letter == u'B' || key.letter == u'I' || key.letter == u'U');
        return key.ctrl ? (key.letter == u'A' || key.letter == u'C' || key.letter == u'X' || key.letter == u'V' || key.letter == u'Z' || key.letter == u'Y' || styleKey ||
                           (!key.letter && (key.key == Key::left || key.key == Key::right || key.key == Key::backspace || key.key == Key::del)) ||
                           (multi && !key.letter && (key.key == Key::home || key.key == Key::end))) :
            (key.key == Key::left || key.key == Key::right || key.key == Key::home || key.key == Key::end || key.key == Key::backspace || key.key == Key::del ||
             (multi && (key.key == Key::enter || key.key == Key::up || key.key == Key::down || key.key == Key::pageUp || key.key == Key::pageDown)));
    }
    Result keyDown(ComponentWrite& c, KeyPress key) const override { return c.editKey(key); }
};
// The state of a component known to be a text field; a missing one is an internal framework error.
template<class Value, class Read>
Query<Value> queryText(const ComponentRead& c, std::string_view site, Read read) {
    Query<Value> value;
    if (auto access = c.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto* field = TextFieldState::from(instance);
            if (!field) throw std::logic_error("Component has no field state");
            value = read(*field);
            return {};
        }); !access) return {access.status, std::move(access.message), std::nullopt};
    return value;
}
const ComponentType& textFieldType() {
    static const TextField type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using TextFieldModule = detail::TypeModule<TextFieldHandle>;
Query<TextFieldHandle> Ui::addTextField(ComponentConfig config) {
    return detail::addChecked<TextFieldHandle>(state_.get(), ComponentKind::textField, std::move(config), "Ui::addTextField",
        [](const detail::Component& component) {
            return detail::validTextField(component)
                ? Result{} : Result{Status::invalidValue, u"config.value, config.visibleLines, or config.rich is invalid for the text field"};
        });
}
Result TextFieldHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result TextFieldHandle::focus() const {
    return detail::execute(*this, TextFieldModule::focus());
}
Result TextFieldHandle::onBlur(std::function<void()> callback) const {
    return detail::execute(*this, TextFieldModule::onBlur(callback));
}
Result TextFieldHandle::setError(std::u16string message) const {
    return detail::execute(*this, TextFieldModule::setError(message));
}
Result TextFieldHandle::enable(bool enabled) const {
    return detail::execute(*this, TextFieldModule::enable(enabled));
}
Result TextFieldHandle::readOnly(bool isReadOnly) const {
    return detail::execute(*this, TextFieldModule::readOnly(isReadOnly));
}
Result TextFieldHandle::setValue(std::u16string value) const {
    return detail::execute(*this, TextFieldModule::setValue(value));
}
Result TextFieldHandle::setRichValue(RichText value) const {
    Query<RichText> normal;
    return detail::execute(*this, TextFieldModule::setRichValue(value, normal));
}
Query<RichText> TextFieldHandle::richValue() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<RichText> {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        return detail::queryText<RichText>(c, "TextFieldHandle::richValue", [](const detail::TextFieldState& field) -> Query<RichText> {
            if (!field.isRich()) return {Status::notSupported, u"Not a rich text field", std::nullopt};
            return {Status::ok, {}, field.draftValue()};
        });
    });
}
Result TextFieldHandle::resetToSource() const {
    return detail::execute(*this, TextFieldModule::resetToSource());
}
Result TextFieldHandle::connectSource(Source<std::u16string> source) const {
    TextFieldModule::AnySource next(std::move(source));
    return detail::execute(*this, TextFieldModule::connectSource(next));
}
Result TextFieldHandle::connectRichSource(Source<RichText> source) const {
    TextFieldModule::AnySource next(std::move(source));
    return detail::execute(*this, TextFieldModule::connectSource(next));
}
Result TextFieldHandle::connectImmediate(std::function<Result(const Change<TextFieldHandle>&)> write) const {
    return detail::execute(*this, TextFieldModule::connectWrite(std::move(write), true));
}
Result TextFieldHandle::connectConfirmed(std::function<Result(const Change<TextFieldHandle>&)> write) const {
    return detail::execute(*this, TextFieldModule::connectWrite(std::move(write), false));
}
Result TextFieldHandle::connectRichImmediate(std::function<Result(const Change<TextFieldHandle, RichText>&)> write) const {
    return detail::execute(*this, TextFieldModule::connectRichWrite(std::move(write), true));
}
Result TextFieldHandle::connectRichConfirmed(std::function<Result(const Change<TextFieldHandle, RichText>&)> write) const {
    return detail::execute(*this, TextFieldModule::connectRichWrite(std::move(write), false));
}
Result TextFieldHandle::confirm() const {
    return detail::execute(*this, TextFieldModule::confirm());
}
Result TextFieldHandle::useLatest() const {
    return detail::execute(*this, detail::useLatestOperation<TextFieldHandle>("TextFieldHandle::useLatest"));
}
Query<bool> TextFieldHandle::sourceConflict() const { return semanticProperty(describe(), &ComponentSnapshot::sourceConflict); }
Query<ComponentSnapshot> TextFieldHandle::describe() const {
    return detail::describeOf(*this);
}
Query<std::u16string> TextFieldHandle::draft() const { return semanticProperty(describe(), &ComponentSnapshot::value); }

// ---- The typed handle's layout, scroll and word members.
Result TextFieldHandle::setVisibleLines(unsigned lines) const {
    return detail::execute(*this, TextFieldModule::setVisibleLines(lines));
}
Query<unsigned> TextFieldHandle::visibleLines() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<unsigned> {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        if (!c.multiline()) return {Status::notSupported, u"Not a multi-line field", std::nullopt};
        return {Status::ok, {}, c.visibleLines()};
    });
}
Result TextFieldHandle::setScrollLine(unsigned firstVisibleLine) const {
    return detail::execute(*this, TextFieldModule::setScrollLine(firstVisibleLine));
}
Query<unsigned> TextFieldHandle::scrollLine() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<unsigned> {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        if (!c.multiline()) return {Status::notSupported, u"Not a multi-line field", std::nullopt};
        return detail::queryText<unsigned>(c, "TextFieldHandle::scrollLine", [&](const detail::TextFieldState& field) -> Query<unsigned> {
            return {Status::ok, {}, field.scrollLine()};
        });
    });
}
Result TextFieldHandle::setTextAlign(TextAlign align) const {
    return detail::execute(*this, detail::textFlowOperation("setTextAlign", align));
}
Query<TextAlign> TextFieldHandle::textAlign() const { return semanticProperty(describe(), &ComponentSnapshot::textAlign); }
Result TextFieldHandle::setJustifyMethod(JustifyMethod method) const {
    return detail::execute(*this, detail::textFlowOperation("setJustifyMethod", method));
}
Query<JustifyMethod> TextFieldHandle::justifyMethod() const { return semanticProperty(describe(), &ComponentSnapshot::justifyMethod); }
Result TextFieldHandle::setLineSpacing(double multiple) const {
    return detail::execute(*this, detail::textFlowOperation("setLineSpacing", multiple));
}
Query<double> TextFieldHandle::lineSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::lineSpacing); }
Result TextFieldHandle::setParagraphSpacing(int dip) const {
    return detail::execute(*this, detail::textFlowOperation("setParagraphSpacing", dip));
}
Query<int> TextFieldHandle::paragraphSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::paragraphSpacing); }
Result TextFieldHandle::setWordSegmentation(WordSegmentation mode) const {
    return detail::execute(*this, TextFieldModule::setWordSegmentation(mode));
}
Query<WordSegmentation> TextFieldHandle::wordSegmentation() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<WordSegmentation> {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        return detail::queryText<WordSegmentation>(c, "TextFieldHandle::wordSegmentation", [&](const detail::TextFieldState& field) -> Query<WordSegmentation> {
            return {Status::ok, {}, field.segmentation()};
        });
    });
}
Query<WordSegmentation> TextFieldHandle::wordSegmentationInUse() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<WordSegmentation> {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        return detail::queryText<WordSegmentation>(c, "TextFieldHandle::wordSegmentationInUse", [&](const detail::TextFieldState& field) -> Query<WordSegmentation> {
            return {Status::ok, {}, field.segmentationInUse(c.dictionary())};
        });
    });
}
Query<TextSpan> TextFieldHandle::wordAt(unsigned offset) const {
    return TextFieldModule::ask<TextSpan>(*this, "TextFieldHandle::wordAt", offset, TextFieldModule::word);
}
Query<TextSpan> TextFieldHandle::paragraphAt(unsigned offset) const {
    return TextFieldModule::ask<TextSpan>(*this, "TextFieldHandle::paragraphAt", offset, TextFieldModule::paragraph);
}
Query<unsigned> TextFieldHandle::nextWordStop(unsigned offset) const {
    return TextFieldModule::ask<unsigned>(*this, "TextFieldHandle::nextWordStop", offset, TextFieldModule::stopAfter);
}
Query<unsigned> TextFieldHandle::previousWordStop(unsigned offset) const {
    return TextFieldModule::ask<unsigned>(*this, "TextFieldHandle::previousWordStop", offset, TextFieldModule::stopBefore);
}
Result TextFieldHandle::selectWord(unsigned offset) const {
    return detail::execute(*this, TextFieldModule::selectUnit(
        "TextFieldHandle::selectWord", offset, TextFieldModule::Unit::word, false));
}
Result TextFieldHandle::selectParagraph(unsigned offset) const {
    return detail::execute(*this, TextFieldModule::selectUnit(
        "TextFieldHandle::selectParagraph", offset, TextFieldModule::Unit::paragraph, false));
}
Result TextFieldHandle::doubleClick(unsigned offset) const {
    return detail::execute(*this, TextFieldModule::selectUnit(
        "TextFieldHandle::doubleClick", offset, TextFieldModule::Unit::word, true));
}
Result TextFieldHandle::tripleClick(unsigned offset) const {
    return detail::execute(*this, TextFieldModule::selectUnit(
        "TextFieldHandle::tripleClick", offset, TextFieldModule::Unit::paragraph, true));
}

// ---- The typed handle's editing and clipboard operations.
Result TextFieldHandle::select(unsigned anchor, unsigned caret) const {
    return detail::execute(*this, TextFieldModule::select(anchor, caret));
}
Result TextFieldHandle::undo() const {
    return detail::execute(*this, TextFieldModule::travel(false));
}
Result TextFieldHandle::redo() const {
    return detail::execute(*this, TextFieldModule::travel(true));
}
Result TextFieldHandle::paste(std::u16string_view text) const {
    std::optional<std::u16string> insertion, next;
    return detail::execute(*this, TextFieldModule::paste(text, insertion, next));
}
Result TextFieldHandle::copy() const {
    return detail::execute(*this, TextFieldModule::copy());
}
Result TextFieldHandle::cut() const {
    return detail::execute(*this, TextFieldModule::cut());
}

// ---- Style and color. Only a rich text field (Component::rich) has them; the others answer notSupported.
Result TextFieldHandle::setStyle(unsigned begin, unsigned end, StyleChange change) const {
    return detail::execute(*this, TextFieldModule::setStyle(begin, end, change));
}
Result TextFieldHandle::toggleStyle(StyleAttribute attribute) const {
    return detail::execute(*this, TextFieldModule::toggleStyle(attribute));
}
Result TextFieldHandle::applyStyle(StyleChange change) const {
    return detail::execute(*this, TextFieldModule::applyStyle(change));
}
Query<TextStyle> TextFieldHandle::typingStyle() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<TextStyle> {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        return detail::queryText<TextStyle>(c, "TextFieldHandle::typingStyle", [](const detail::TextFieldState& field) -> Query<TextStyle> {
            if (!field.isRich()) return {Status::notSupported, u"Not a rich text field", std::nullopt};
            return {Status::ok, {}, field.insertionStyle(field.editing().begin(), field.editing().end())};
        });
    });
}
Result TextFieldHandle::setTypingStyle(TextStyle style) const {
    return detail::execute(*this, TextFieldModule::setTypingStyle(style));
}
Result TextFieldHandle::setColors(std::vector<NamedColor> colors) const {
    return detail::execute(*this, TextFieldModule::setColors(colors));
}
Query<std::vector<NamedColor>> TextFieldHandle::colors() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<std::vector<NamedColor>> {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, std::nullopt};
        return detail::queryText<std::vector<NamedColor>>(c, "TextFieldHandle::colors", [](const detail::TextFieldState& field) -> Query<std::vector<NamedColor>> {
            if (!field.isRich()) return {Status::notSupported, u"Not a rich text field", std::nullopt};
            return {Status::ok, {}, field.colors()};
        });
    });
}
}
#include "component_wall.hpp"
