// The text field component type module (module.hpp says what a module holds). The editing and clipboard operations, the
// style and color operations, and the layout, scroll and word operations are in their own sections at the end.
#include "module.hpp"
#include "../field_connection.hpp"
#include "../justify.hpp"
#include "../menu_ids.hpp"
#include "../rich_text.hpp"
#include "../word_break.hpp"
#include <cmath>
#include <stdexcept>

namespace isoduo {
namespace detail {
// The layout, scroll and word section's semantic verbs; nullopt: not one of them.
std::optional<Result> performTextView(const PerformContext& c);
template <> struct UiState::TypeModule<TextFieldHandle> {
    // ---- State: UiState::Field, the data connection with the edit session, its history, the styles and the view
    // position. The draft is the edit session's text. The class is declared in core_internal.hpp because core.cpp and the
    // shared engine work on it.
    using State = FieldInstance<Field>;
    static const Field* state(const UiState& ui, std::string_view id) { return ui.textState(id); }
    // What the type class asks of the engines in UiState.
    static bool sourceMatches(const UiState& ui, const Field& field) { return ui.sourceMatches(field); }
    static TextStyle insertionStyle(const UiState& ui, const Field& field, unsigned first, unsigned last) {
        return ui.insertionStyle(field, first, last);
    }
    static const WordBreaker& dictionary(const UiState& ui) { return ui.dictionary(); }
    static Result editKey(UiState& ui, KeyPress key) { return ui.editKey(key); }
    static Result deleteSelection(UiState& ui, std::string_view id) { return ui.deleteSelection(id); }
    // The text field's operations are in parts, each defined further down this file: the layout, scroll and word view, the
    // selection and clipboard editing, and the style and color operations.
    struct View;
    struct Editing;
    struct Style;

    // ---- Operations. Each declaration borrows its id, arguments or handle until it has run.
    // The basic ones: owner configuration, and focus.
    static auto focus(const Id& id) {
        return Operation{"TextFieldHandle::focus",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                return ui.focusable(*ui.find(id));
            },
            [&id](UiState& ui) { return ui.focus(id); }};
    }
    static auto onBlur(const Id& id, std::function<void()>& callback) {
        return Operation{"TextFieldHandle::onBlur",
            [&id](UiState& ui, const UsageError&) { return ui.configurationAccess(id); },
            [&id, &callback](UiState& ui) -> Result {
                if (callback) ui.blurCallbacks_.insert_or_assign(id, std::move(callback));
                else ui.blurCallbacks_.erase(id);
                return {};
            }};
    }
    // An error can still be set after a renderer failure.
    static auto setError(const Id& id, std::u16string& message) {
        return Operation{"TextFieldHandle::setError",
            [&id](UiState& ui, const UsageError&) { return ui.configurationAccess(id, true); },
            [&id, &message](UiState& ui) { return ui.setError(id, std::move(message)); }};
    }
    static auto enable(const Id& id, bool enabled) {
        return Operation{"TextFieldHandle::enable",
            [&id](UiState& ui, const UsageError&) { return ui.configurationAccess(id); },
            [&id, enabled](UiState& ui) -> Result { ui.enable(id, enabled); return {}; }};
    }
    static auto readOnly(const Id& id, bool value) {
        return Operation{"TextFieldHandle::readOnly",
            [&id](UiState& ui, const UsageError&) { return ui.configurationAccess(id); },
            [&id, value](UiState& ui) -> Result { ui.setReadOnly(id, value); return {}; }};
    }
    // The name core's admission checks report a usage error under: empty, and so none, on the semantic channel.
    static std::string_view reportedAs(const UsageError& usage) {
        return usage.channel == CallChannel::typed ? usage.operation : std::string_view{};
    }
    // An edit of the whole text.
    static auto setValue(const Id& id, std::u16string& value) {
        return Operation{"TextFieldHandle::setValue",
            [&id, &value](UiState& ui, const UsageError& usage) -> Result {
                Field* field = nullptr;
                if (auto access = ui.writable(id, field, reportedAs(usage)); !access) return access;
                if (field->session.text == value && field->spans.empty()) return {};
                return ui.validateTextValue(id, value, reportedAs(usage));
            },
            [&id, &value](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                if (field.session.text == value && field.spans.empty()) return {};
                const auto end = static_cast<unsigned>(field.session.text.size());
                // On a rich field the new text is unstyled: the inserted spans are empty, not the typing style.
                static const std::vector<StyleSpan> unstyled;
                // Undo selects the replaced value. Leave the actual selection alone until validation succeeds.
                const auto length = static_cast<unsigned>(value.size());
                return ui.commitReplacement(id, field, 0, end, length, std::move(value), field.rich ? &unstyled : nullptr,
                                            Selection{0, end});
            }};
    }
    // `normal` keeps the normalized value from validation to apply.
    static auto setRichValue(const Id& id, RichText& value, Query<RichText>& normal) {
        return Operation{"TextFieldHandle::setRichValue",
            [&id, &value, &normal](UiState& ui, const UsageError& usage) -> Result {
                Field* field = nullptr;
                if (auto access = ui.richWritable(id, field, reportedAs(usage)); !access) return access;
                // The length limit belongs to the component, whose identity is checked after capture.
                if (!normal.get()) normal = normalizeRichValue(std::move(value), ui.find(id)->maxLength);
                if (!normal) return usage(normal.message);
                return {};
            },
            [&id, &normal](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                const auto end = static_cast<unsigned>(field.session.text.size());
                field.session.select(0, end);
                return ui.replaceRange(id, field, 0, end, normal.get()->text, &normal.get()->spans);
            }};
    }
    // ---- The data connection.
    // A text field's read source: plain, or rich for a field created with Component::rich (#95: one place for both).
    // The engine reads both as RichText: a plain source's text has no styles.
    using AnySource = std::variant<Source<std::u16string>, Source<RichText>>;
    static auto connectSource(const Id& id, AnySource& next) {
        const bool rich = std::holds_alternative<Source<RichText>>(next);
        return Operation{
            rich ? FieldPolicy<TextFieldHandle>::richSourceConnection : FieldPolicy<TextFieldHandle>::sourceConnection,
            [&id, &next, rich](UiState& ui, const UsageError& usage) -> Result {
                // The plain connection refuses a rich field before it asks for access, the rich one after.
                if (!rich && ui.isRich(id)) return {Status::notSupported, u"A rich field connects with connect_rich_source"};
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (rich && !ui.isRich(id)) return {Status::notSupported, u"Not a rich text field"};
                if (std::visit([](const auto& s) { return s.read && s.subscribe; }, next)) return {};
                return usage(std::u16string(rich ? FieldPolicy<TextFieldHandle>::richSourceRefusal
                                                 : FieldPolicy<TextFieldHandle>::sourceRefusal));
            },
            [&id, &next](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                if (auto* plain = std::get_if<Source<std::u16string>>(&next))
                    return field.connect(ui, id, {[read = std::move(plain->read)] { return RichText{read(), {}}; },
                                                  std::move(plain->subscribe)});
                return field.connect(ui, id, std::move(std::get<Source<RichText>>(next)));
            }};
    }
    // The engine's write connection of this field.
    static auto sharedWrite(const Id& id, TextWrite write, bool immediate) {
        return fieldWriteOperation(id, [&id](UiState& ui) -> auto& { return ui.fieldAt<TextFieldHandle>(id); },
                                   std::move(write), immediate);
    }
    static auto connectWrite(const Id& id, PlainTextWrite write, bool immediate) {
        auto shared = sharedWrite(id, TextWrite{std::move(write)}, immediate);
        return Operation{shared.name,
            [&id, immediate, validate = std::move(shared.validate)](UiState& ui, const UsageError& usage) -> Result {
                if (ui.isRich(id))
                    return {Status::notSupported, immediate ? u"A rich field connects with connect_rich_immediate"
                                                            : u"A rich field connects with connect_rich_confirmed"};
                return validate(ui, usage);
            },
            std::move(shared.apply)};
    }
    static auto connectRichWrite(const Id& id, RichTextWrite write, bool immediate) {
        const bool provided = static_cast<bool>(write);
        auto shared = sharedWrite(id, TextWrite{std::move(write)}, immediate);
        // A missing callback is diagnosed, and the operation named, as this function; everything else as the engine's.
        const std::string_view name = provided ? std::string_view(shared.name)
            : immediate ? "TextFieldHandle::connectRichImmediate" : "TextFieldHandle::connectRichConfirmed";
        return Operation{name,
            [&id, provided, validate = std::move(shared.validate)](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (!ui.isRich(id)) return {Status::notSupported, u"Not a rich text field"};
                if (!provided) return usage(u"A write callback is required");
                return validate(ui, usage);
            },
            std::move(shared.apply)};
    }
    // Drops the draft, history included, for the latest source value.
    static auto resetToSource(const Id& id) {
        return Operation{"TextFieldHandle::resetToSource",
            [&id](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (!ui.fieldAt<TextFieldHandle>(id).connected) return usage(u"Text source is not connected");
                return {};
            },
            [&id](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                ui.replaceRich(id, RichText{field.sourceValue, field.sourceSpans});
                field.origin = field.sourceValue;
                field.originSpans = field.sourceSpans;
                return ui.setError(id, u"");
            }};
    }
    static auto confirm(const TextFieldHandle& handle) { return confirmOperation(handle, "TextFieldHandle::confirm"); }

    // A semantic verb, run from the declaration the typed handle uses; nullopt: not one of this file's verbs.
    static std::optional<Result> perform(const PerformContext& c) {
        if (c.ref.item) return std::nullopt;
        UiState& ui = c.ui;
        const TextFieldHandle text(&ui, ui.componentLifetime(c.ref.id), c.ref.id);
        const Id& id = text.id_;
        if (c.verb == Verb::focus) return ui.performDeclared(id, focus(id));
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (c.verb == Verb::confirm && ui.fieldAt<TextFieldHandle>(id).confirmed)
            return ui.performDeclared(id, confirm(text));
        if (c.verb != Verb::setValue) return std::nullopt;
        if (const auto* value = std::get_if<std::u16string>(&c.argument)) return ui.setValue(id, *value);
        if (const auto* value = std::get_if<RichText>(&c.argument)) return ui.setRichValue(id, *value);
        return c.invalidArgument();
    }
    static TextFieldHandle create(UiState& ui, Component component) {
        CreationScope scope(ui, component);
        const Id id = ui.addInstance(std::move(component));
        return TextFieldHandle(&ui, ui.componentLifetime(id), id);
    }
};

// ---- Members of UiState that only a text field has.
// An edit for no typed handle (the semantic tree, useLatest): the semantic channel, so no usage diagnostic.
Result UiState::setValue(std::string_view id, std::u16string value) {
    const Id target(id);
    return detail::publicBoundary(this, [&] {
        return runOperation(target, CallChannel::semantic, TypeModule<TextFieldHandle>::setValue(target, value));
    }, "TextFieldHandle::setValue");
}
Result UiState::setRichValue(std::string_view id, RichText value) {
    const Id target(id);
    Query<RichText> normal;
    return detail::publicBoundary(this, [&] {
        return runOperation(target, CallChannel::semantic,
                            TypeModule<TextFieldHandle>::setRichValue(target, value, normal));
    }, "TextFieldHandle::setRichValue");
}
Result UiState::submitField(std::string_view id, Field& field, const TextWrite& write, bool command) {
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
    auto* component = const_cast<Component*>(find(id));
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

using TextFieldModule = UiState::TypeModule<TextFieldHandle>;
namespace {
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
// A text field the user can change now: not read only, not composing, with a source and a write timing. The edit operations
// and the editing items of the context menu both follow this one rule.
template <class Field> bool textEditable(const Component& component, const Field& field) {
    return !component.readOnly && !field.session.composing && field.writable();
}
class TextField final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component& c) const override {
        auto state = std::make_unique<TextFieldModule::State>();
        state->connection.session.text = c.value; state->connection.rich = c.rich;
        return state;
    }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::readOnly, S::error, S::conflict}); }
    void adopt(UiState&, const Component& c) const override {
        if (!validTextField(c)) throw std::invalid_argument("Invalid initial text");
    }
    bool focusAlwaysVisible(const ComponentSnapshot& s) const override { return !s.readOnly && s.enabled; }
    bool labelsInPlacement() const override { return true; }
    // The caret's own line, also in a multi-line field.
    std::optional<Rect> keyboardAnchor(UiState& state, const Placement& target, const std::optional<OptionValue>&, int) const override {
        if (const auto* session = state.edit(target.id)) {
            const auto caret = target.caretRect(session->visibleCaret());
            return Rect{caret.x, caret.y, 0, caret.h};
        }
        return Rect{target.bounds.x, target.bounds.y + target.textField.editor.y, 0, target.textField.editor.h};
    }
    bool hasBuiltinMenu() const override { return true; }
    void builtinMenuEntries(const UiState& ui, const Component& c, bool clipboardText, std::vector<UiState::MenuEntry>& raw) const override {
        const auto* state = TextFieldModule::state(ui, c.id);
        if (!state) throw std::logic_error("Component has no field state");
        const auto& field = *state;
        const bool editable = textEditable(c, field);
        const bool selected = field.session.begin() != field.session.end();
        auto separator = [&] { UiState::MenuEntry entry; entry.separator = true; raw.push_back(std::move(entry)); };
        auto add = [&](const char* id, std::u16string label, char16_t key, std::u16string hint, bool enabled) {
            raw.push_back({id, std::move(label), std::move(hint), enabled, false, key});
        };
        add(menuUndo, u"Undo", u'U', u"Ctrl+Z", editable && !field.past.empty());
        add(menuRedo, u"Redo", u'R', u"Ctrl+Y", editable && !field.future.empty());
        separator();
        add(menuCut, u"Cut", u'T', u"Ctrl+X", editable && selected);
        add(menuCopy, u"Copy", u'C', u"Ctrl+C", selected);
        add(menuPaste, u"Paste", u'P', u"Ctrl+V", editable && clipboardText);
        add(menuDelete, u"Delete", u'D', u"Del", editable && selected);
        separator();
        add(menuSelectAll, u"Select All", u'A', u"Ctrl+A", true);
        if (field.rich) {  // Windows rich-edit style: the character styles follow the editing items. U is shared with Undo.
            separator();
            add(menuBold, u"Bold", u'B', u"Ctrl+B", editable);
            add(menuItalic, u"Italic", u'I', u"Ctrl+I", editable);
            add(menuUnderline, u"Underline", u'U', u"Ctrl+U", editable);
        }
    }
    Result runBuiltinMenu(UiState& ui, const std::string& target, std::string_view command) const override {
        if (command == menuUndo) return ui.undo(target);
        if (command == menuRedo) return ui.redo(target);
        if (command == menuCut) return ui.cut(target);
        if (command == menuCopy) return ui.copy(target);
        if (command == menuPaste) return ui.pasteClipboard(target);
        if (command == menuDelete) return TextFieldModule::deleteSelection(ui, target);
        if (command == menuBold) return ui.toggleStyle(target, StyleAttribute::bold);
        if (command == menuItalic) return ui.toggleStyle(target, StyleAttribute::italic);
        if (command == menuUnderline) return ui.toggleStyle(target, StyleAttribute::underline);
        if (command == menuSelectAll) {
            const auto* field = TextFieldModule::state(ui, target);
            if (!field) return {Status::invalidValue, u"Component is not a text field"};
            return ui.select(target, 0, static_cast<unsigned>(field->session.text.size()));
        }
        return {Status::notFound, u"Menu item not found"};
    }
    std::optional<std::u16string> displayText(const UiState& ui, const Component& c) const override {
        if (const auto* field = TextFieldModule::state(ui, c.id)) return field->session.text;
        return std::nullopt;
    }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override {
        s.multiline = c.multiline;
        const auto* state = TextFieldModule::state(ui, c.id);
        if (!state) return;
        const auto& field = *state;
        if (c.multiline) {
            const auto& m = field.multi;
            s.scroll = TextFieldScroll{m.pendingFirst.value_or(m.first), c.visibleLines,
                                  m.placed ? static_cast<unsigned>(m.view.lines.size()) : 0};
        }
        s.sourceConflict = field.connected && (field.origin != field.sourceValue || field.originSpans != field.sourceSpans) && !TextFieldModule::sourceMatches(ui, field);
        s.rich = field.rich;
    }
    void describeAdmissions(const UiState& ui, const Component& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const auto* state = TextFieldModule::state(ui, c.id);
        if (!state) return;
        if (c.multiline) out.push_back(Admission::scroll);
        out.insert(out.end(), {Admission::select, Admission::copy});
        const auto& field = *state;
        if (textEditable(c, field)) {
            out.insert(out.end(), {Admission::edit, Admission::cut, Admission::paste});
            if (field.rich) out.push_back(Admission::style);
            if (!field.past.empty()) out.push_back(Admission::undo);
            if (!field.future.empty()) out.push_back(Admission::redo);
        }
    }
    void describeNode(const UiState& ui, const Component& c, const ComponentSnapshot&, const NodeRef& ref, NodeSnapshot& n) const override {
        const auto* state = TextFieldModule::state(ui, c.id);
        if (!state) return;
        const auto& field = *state;
        n.textSelection = field.session.selection; n.textRevision = field.session.revision;
        if (field.rich) {
            n.styles = field.spans;
            n.typingStyle = TextFieldModule::insertionStyle(ui, field, field.session.begin(), field.session.end());
        }
        if (!ref.item) {
            n.wordSegmentation = field.segmentation;
            n.wordSegmentationInUse = segmentationInUse(field.session.text, field.segmentation, TextFieldModule::dictionary(ui));
        }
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
    bool confirmPending(const UiState& ui, const Component& c) const override {
        const auto* field = TextFieldModule::state(ui, c.id);
        return field && bool(field->confirmed);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        auto& ui = c.ui;
        if (auto result = performTextView(c)) return result;
        if (auto result = TextFieldModule::perform(c)) return result;
        if (c.verb == Verb::setStyle) {
            if (auto edit = std::get_if<StyleEdit>(&c.argument)) return ui.setStyle(c.ref.id, edit->begin, edit->end, edit->change);
            return c.invalidArgument();
        }
        if (c.verb == Verb::setTypingStyle) {
            if (auto style = std::get_if<TextStyle>(&c.argument)) return ui.setTypingStyle(c.ref.id, *style);
            return c.invalidArgument();
        }
        if (c.verb == Verb::select) {
            if (auto selection = std::get_if<Selection>(&c.argument)) return ui.select(c.ref.id, selection->anchor, selection->caret);
            return c.invalidArgument();
        }
        if (c.verb == Verb::undo) return ui.undo(c.ref.id);
        if (c.verb == Verb::redo) return ui.redo(c.ref.id);
        if (c.verb == Verb::copy) return ui.copy(c.ref.id);
        if (c.verb == Verb::cut) return ui.cut(c.ref.id);
        if (c.verb == Verb::paste) {
            if (auto value = std::get_if<std::u16string>(&c.argument)) return ui.paste(c.ref.id, *value);
            return c.invalidArgument();
        }
        return std::nullopt;
    }
    std::string_view name() const override { return "text"; }
    Role role() const override { return Role::textField; }
    bool supportsTextFlow() const override { return true; }
    bool supportsRichText() const override { return true; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<TextFieldHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        const auto& component = c.component;
        int line = c.measure.lineHeight(p.textSize);
        auto semantics = *c.ui.describe(component.id);
        auto name = semantics.name;
        if (component.readOnly) name += c.presentation().readOnlySuffix;
        if (!component.enabled) name += c.presentation().disabledSuffix;
        int caption = p.captionSize = std::max(1, p.textSize * 7 / 8);
        const int ring = focusRingWidth(c.ui, c.appearance, c.scale);
        auto probe = AppearanceCalls(c.appearance, c.ui).arrangeTextField(c.width, {line, line, line, line}, c.scale, c.ui.presentation().density);
        keepRingRoom(probe, ring);
        auto label = block(c.measure, name, caption, probe.label.w);
        auto descriptionText = semantics.description;
        if (semantics.sourceConflict) {
            if (!descriptionText.empty()) descriptionText += u"\n";
            descriptionText += c.presentation().conflictSuffix;
        }
        auto description = block(c.measure, descriptionText, caption, probe.description.w);
        auto error = block(c.measure, semantics.error, caption, probe.error.w);
        const int row = textRow(line, component.lineSpacing);
        // A fixed number of lines: every row, plus room for a paragraph gap between each pair of them.
        const int editorHeight = component.multiline ? row * static_cast<int>(component.visibleLines) + paragraphGap(component, c.scale) * static_cast<int>(component.visibleLines - 1) : row;
        p.textField = AppearanceCalls(c.appearance, c.ui).arrangeTextField(c.width, {heightOf(label), heightOf(description), heightOf(error), editorHeight}, c.scale, c.ui.presentation().density);
        keepRingRoom(p.textField, ring);
        auto anchor = [](std::vector<Line>& lines, Rect at) { for (auto& l : lines) { l.bounds.x += at.x; l.bounds.y += at.y; } };
        anchor(label, p.textField.label); anchor(description, p.textField.description); anchor(error, p.textField.error);
        p.labelLines = std::move(label); p.descriptionLines = std::move(description); p.errorLines = std::move(error);
        p.bounds = {0, 0, c.width, p.textField.height};
        const auto* session = c.ui.edit(component.id);
        if (component.multiline) { arrangeLines(c, line, row); return; }
        p.run = c.measure.measure(compositionText(*session), p.textSize);
        p.textTop = (row - line) / 2;
        float offset = c.ui.textOffset(component.id) * c.scale;
        if (c.ui.focused() != component.id) {
            auto textAnchor = c.ui.textAnchor(component.id, p.textSize);
            if (textAnchor) offset = p.run.x(textAnchor);
        }
        float room = static_cast<float>(p.textField.editor.w - static_cast<int>(std::lround(c.presentation().inset * c.scale)));
        if (c.ui.focused() == component.id) {
            float caret = p.run.x(session->visibleCaret());
            if (caret - offset > room) offset = caret - room;
            if (caret < offset) offset = caret;
        }
        offset = std::clamp(offset, 0.f, std::max(0.f, p.run.width - room));
        if (c.settle) {
            c.ui.setTextOffset(component.id, offset / c.scale);
            auto stop = std::find_if(p.run.stops.begin(), p.run.stops.end(), [offset](const auto& item) { return item.second >= offset - 0.01f; });
            c.ui.setTextAnchor(component.id, p.textSize, stop == p.run.stops.end() ? 0 : stop->first);
        }
        p.offset = offset;
        // Text that fits is placed by its alignment; text that does not fit scrolls from its start as before.
        // A single line is the last line of its paragraph, so justify leaves it left-aligned (#84).
        const auto align = drawnTextAlign(component, c.ui.presentation());
        if (p.run.width <= room && (align == TextAlign::center || align == TextAlign::right))
            p.shift = align == TextAlign::center ? std::max(0.f, (static_cast<float>(p.textField.editor.w) - p.run.width) / 2) : room - p.run.width;
    }
    // Multi-line: wrap at the edge, reserve the scrollbar's width whether or not it shows, and let
    // core decide the first visible line (scroll position, caret reveal, font-size anchor).
    static void arrangeLines(ComponentLayout& c, int line, int row) {
        auto& p = c.placement;
        auto& view = p.view;
        p.multiline = true;
        view.visible = c.component.visibleLines; view.lineHeight = line; view.rowHeight = row;
        const int bar = scaled(c.scale, 10), gap = scaled(c.scale, 4);
        const Rect editor = p.textField.editor;
        view.text = {editor.x, editor.y, std::max(0, editor.w - bar - gap), editor.h};
        view.track = {editor.x + editor.w - bar, editor.y, bar, editor.h};
        if (!c.settle) return;  // a measurement probe only needs the fixed height
        const int slack = scaled(c.scale, c.presentation().inset);  // room for a caret at a line end
        const int wrapWidth = std::max(1, view.text.w - slack);
        const auto visibleText = compositionText(*c.ui.edit(c.component.id));
        if (c.component.rich) {  // wrap and measure every run in its own face
            const auto styles = c.ui.visibleStyleSpans(c.component.id);
            view.lines = wrapLines(c.measure, visibleText, p.textSize, wrapWidth, &styles);
        } else view.lines = wrapLines(c.measure, visibleText, p.textSize, wrapWidth);
        const auto align = drawnTextAlign(c.component, c.ui.presentation());
        // Rows: one per line, a paragraph gap after each hard line. Alignment: centered in the text area,
        // right-aligned to the wrap edge (which keeps the caret's slack free at the right).
        const int paragraph = paragraphGap(c.component, c.scale);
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
                                                  static_cast<float>(wrapWidth), c.component.justifyMethod, item.pieces.empty() ? nullptr : &item.pieces)) {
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
        c.ui.settleLines(c.component.id, view, p.textSize, wrapWidth);
        const int count = static_cast<int>(view.lines.size()), visible = static_cast<int>(view.visible);
        if (count > visible) {
            const int extent = count * row, maximum = (count - visible) * row;
            const int thumb = std::min(view.track.h, std::max(scaled(c.scale, 24), view.track.h * view.track.h / std::max(1, extent)));
            view.thumb = {view.track.x, view.track.y + (view.track.h - thumb) * static_cast<int>(view.first) * row / maximum, view.track.w, thumb};
        }
    }
    static void paintLinesOf(ComponentPaint& c) {
        const auto& item = c.placement;
        const auto& view = item.view;
        const auto p = c.palette();
        const auto* session = c.ui.edit(item.id);
        const bool focused = c.semantics.focused, enabled = c.semantics.enabled;
        auto d = [&](int value) { return scaled(c.scale, value); };
        const int inset = d(c.presentation().inset);
        if (view.thumb.h) {
            c.rounded(view.track, view.track.w / 2, p.panel);
            c.rounded(view.thumb, view.thumb.w / 2, enabled ? p.outline : p.border);  // a component edge: outline when usable
        }
        c.clip(view.text);
        const auto text = compositionText(*session);
        const unsigned first = session->begin();
        const unsigned last = session->composing ? first + static_cast<unsigned>(session->preedit.size()) : session->end();
        const unsigned endLine = static_cast<unsigned>(std::min<std::size_t>(view.first + view.visible, view.lines.size()));
        for (unsigned i = view.first; i < endLine; ++i) {
            const auto& line = view.lines[i];
            const int y = view.rowY(i), row = view.rowHeight, dy = (row - view.lineHeight) / 2;  // the row; the glyphs sit in its middle
            auto xAt = [&](unsigned offset) { return view.text.x + static_cast<int>(std::lround(view.xInLine(i, offset))); };
            if (focused && last > first) {
                const unsigned a = std::max(first, line.begin), b = std::min(last, line.end);
                const bool coversBreak = !session->composing && !line.soft && line.end < text.size() && first <= line.end && last > line.end;
                const int extra = coversBreak ? d(6) : 0;  // a selected line break shows as a short block
                if (a < b || coversBreak) {
                    const int from = xAt(std::min(a, line.end)), to = xAt(std::max(a, b)) + extra;
                    if (session->composing) marked(c, PaintRole::composition, [&] { c.fill({from, y + row - dy - inset, to - from, inset}, p.accent); });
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
                    if (auto named = c.ui.namedColor(item.id, piece.style.color)) color = *named;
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
            const unsigned caretLine = view.lineOf(session->visibleCaret());
            if (caretLine >= view.first && caretLine < endLine)
                marked(c, PaintRole::caret, [&] { c.fill({item.caretX(session->visibleCaret()), item.caretY(session->visibleCaret()), d(c.presentation().thin) + 1, view.rowHeight}, p.accent); });
        }
    }
    void paint(ComponentPaint& c) const override {
        const auto& item = c.placement;
        const auto& semantics = c.semantics;
        const auto& f = item.textField;
        auto p = c.palette();
        auto d = [&](int value) { return scaled(c.scale, value); };
        auto surface = offset(f.surface, item.bounds), editor = offset(f.editor, item.bounds);
        bool focused = semantics.focused, enabled = semantics.enabled, cue = c.focusVisible;
        const int radius = d(AppearanceCalls(c.appearance, c.ui).radius()), thin = d(c.presentation().thin);
        const Color fill = enabled ? p.surface : p.background;
        // The edge identifies the field: outline when usable, the light divider color when disabled, error when invalid.
        const Color edge = semantics.invalid ? p.error : enabled ? p.outline : p.border;
        const PaintRole error = semantics.invalid ? PaintRole::errorIndicator : PaintRole::content;
        if (cue) {  // the focus ring replaces the edge, or the underline of the underline style
            const auto shape = c.focusRing(surface, radius, fill, semantics.invalid);
            if (c.hovered()) c.hover(shape.inner, shape.innerRadius);
        } else if (!f.underline) {
            const auto shape = c.frame(surface, radius, thin, edge, fill, error);
            if (c.hovered()) c.hover(shape.inner, shape.innerRadius);
        } else {
            c.rounded(surface, radius, fill);
            if (c.hovered()) c.hover(surface, radius);
            marked(c, error, [&] { c.fill({surface.x, surface.y + surface.h - 2 * thin, surface.w, 2 * thin}, edge); });
        }
        paintLines(c, item.labelLines, item.captionSize, semantics.invalid ? p.error : p.muted);
        paintLines(c, item.descriptionLines, item.captionSize, p.muted);
        paintErrors(c, item.errorLines, item.captionSize, p.error);
        if (item.multiline) { paintLinesOf(c); return; }
        const auto* session = c.ui.edit(item.id);
        c.clip(editor);
        auto at = [&](unsigned position) { return item.caretX(position); };
        if (focused) {
            unsigned first = session->begin();
            unsigned last = session->composing ? first + static_cast<unsigned>(session->preedit.size()) : session->end();
            if (last > first) {
                if (session->composing) marked(c, PaintRole::composition, [&] { c.fill({at(first), editor.y + editor.h - item.textTop - d(c.presentation().inset), at(last) - at(first), d(c.presentation().inset)}, p.accent); });
                else marked(c, PaintRole::selection, [&] { c.fill({at(first), editor.y, at(last) - at(first), editor.h}, p.selection); });
            }
        }
        c.text(compositionText(*session), item.textSize, item.caretX(0), editor.y + item.textTop, enabled ? p.text : p.muted);
        if (focused && c.windowFocused && enabled) marked(c, PaintRole::caret, [&] { c.fill({at(session->visibleCaret()), editor.y, d(c.presentation().thin) + 1, editor.h}, p.accent); });
    }
    bool selectsText() const override { return true; }
    bool handlesKey(const UiState&, const Component& c, KeyPress key) const override {
        // Multi-line fields also take Enter and the vertical keys; Ctrl+Enter is left to shortcuts.
        const bool multi = c.multiline;
        // A rich field also takes Ctrl+B / I / U before any application shortcut on them.
        const bool styleKey = c.rich && (key.letter == u'B' || key.letter == u'I' || key.letter == u'U');
        return key.ctrl ? (key.letter == u'A' || key.letter == u'C' || key.letter == u'X' || key.letter == u'V' || key.letter == u'Z' || key.letter == u'Y' || styleKey ||
                           (!key.letter && (key.key == Key::left || key.key == Key::right || key.key == Key::backspace || key.key == Key::del)) ||
                           (multi && !key.letter && (key.key == Key::home || key.key == Key::end))) :
            (key.key == Key::left || key.key == Key::right || key.key == Key::home || key.key == Key::end || key.key == Key::backspace || key.key == Key::del ||
             (multi && (key.key == Key::enter || key.key == Key::up || key.key == Key::down || key.key == Key::pageUp || key.key == Key::pageDown)));
    }
    Result keyDown(UiState& ui, KeyPress key) const override { return TextFieldModule::editKey(ui, key); }
};
}
const ComponentType& textFieldType() {
    static const TextField type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using detail::TextFieldModule;
Query<TextFieldHandle> Ui::addTextField(ComponentConfig config) {
    constexpr std::string_view operation = "Ui::addTextField";
    return detail::publicBoundary(state_.get(), [&]() -> Query<TextFieldHandle> {
        detail::Component component(ComponentKind::textField, std::move(config));
        const Result validComponent = detail::validTextField(component)
            ? Result{} : Result{Status::invalidValue, u"config.value, config.visibleLines, or config.rich is invalid for the text field"};
        if (auto admitted = detail::admitCreation(*state_, component, operation, validComponent); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, TextFieldModule::create(*state_, std::move(component))};
    }, operation);
}
Result TextFieldHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result TextFieldHandle::focus() const {
    return detail::UiState::execute(*this, TextFieldModule::focus(id_));
}
Result TextFieldHandle::onBlur(std::function<void()> callback) const {
    return detail::UiState::execute(*this, TextFieldModule::onBlur(id_, callback));
}
Result TextFieldHandle::setError(std::u16string message) const {
    return detail::UiState::execute(*this, TextFieldModule::setError(id_, message));
}
Result TextFieldHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, TextFieldModule::enable(id_, enabled));
}
Result TextFieldHandle::readOnly(bool isReadOnly) const {
    return detail::UiState::execute(*this, TextFieldModule::readOnly(id_, isReadOnly));
}
Result TextFieldHandle::setValue(std::u16string value) const {
    return detail::UiState::execute(*this, TextFieldModule::setValue(id_, value));
}
Result TextFieldHandle::setRichValue(RichText value) const {
    Query<RichText> normal;
    return detail::UiState::execute(*this, TextFieldModule::setRichValue(id_, value, normal));
}
Query<RichText> TextFieldHandle::richValue() const {
    return detail::UiState::operate(*this, [&]() -> Query<RichText> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        const auto& field = ui_->fieldAt<TextFieldHandle>(id_);
        if (!field.rich) return {Status::notSupported, u"Not a rich text field", std::nullopt};
        return {Status::ok, {}, RichText{field.session.text, field.spans}};
    });
}
Result TextFieldHandle::resetToSource() const {
    return detail::UiState::execute(*this, TextFieldModule::resetToSource(id_));
}
Result TextFieldHandle::connectSource(Source<std::u16string> source) const {
    TextFieldModule::AnySource next(std::move(source));
    return detail::UiState::execute(*this, TextFieldModule::connectSource(id_, next));
}
Result TextFieldHandle::connectRichSource(Source<RichText> source) const {
    TextFieldModule::AnySource next(std::move(source));
    return detail::UiState::execute(*this, TextFieldModule::connectSource(id_, next));
}
Result TextFieldHandle::connectImmediate(std::function<Result(const Change<TextFieldHandle>&)> write) const {
    return detail::UiState::execute(*this, TextFieldModule::connectWrite(id_, std::move(write), true));
}
Result TextFieldHandle::connectConfirmed(std::function<Result(const Change<TextFieldHandle>&)> write) const {
    return detail::UiState::execute(*this, TextFieldModule::connectWrite(id_, std::move(write), false));
}
Result TextFieldHandle::connectRichImmediate(std::function<Result(const Change<TextFieldHandle, RichText>&)> write) const {
    return detail::UiState::execute(*this, TextFieldModule::connectRichWrite(id_, std::move(write), true));
}
Result TextFieldHandle::connectRichConfirmed(std::function<Result(const Change<TextFieldHandle, RichText>&)> write) const {
    return detail::UiState::execute(*this, TextFieldModule::connectRichWrite(id_, std::move(write), false));
}
Result TextFieldHandle::confirm() const {
    return detail::UiState::execute(*this, TextFieldModule::confirm(*this));
}
Result TextFieldHandle::useLatest() const {
    return detail::UiState::execute(*this, detail::UiState::useLatestOperation(*this, "TextFieldHandle::useLatest"));
}
Query<bool> TextFieldHandle::sourceConflict() const { return semanticProperty(describe(), &ComponentSnapshot::sourceConflict); }
Query<ComponentSnapshot> TextFieldHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<std::u16string> TextFieldHandle::draft() const { return semanticProperty(describe(), &ComponentSnapshot::value); }

// ==== Layout, scrolling and words: visible lines, scroll position, alignment, spacing and word segmentation. ==========
namespace detail {
struct UiState::TypeModule<TextFieldHandle>::View {
    using Unit = Field::UnitDrag::Unit;
    // ---- Operations. Each declaration borrows its id and result until it has run. The text flow ones are
    // textFlowOperation, shared with labels (module.hpp).
    // Owner configuration: reflows at once.
    static auto setVisibleLines(const Id& id, unsigned lines) {
        return Operation{"setVisibleLines",
            [&id, lines](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (!ui.find(id)->multiline) return {Status::notSupported, u"Not a multi-line field"};
                if (lines < 1 || lines > maxVisibleLines) return usage(u"visibleLines must be between 1 and 1000");
                return {};
            },
            [&id, lines](UiState& ui) -> Result {
                const_cast<Component*>(ui.find(id))->visibleLines = lines;
                auto& m = ui.fieldAt<TextFieldHandle>(id).multi;
                if (m.placed) {  // keep the position valid for the new page size until the next arrange settles it
                    m.view.visible = lines;
                    const auto count = static_cast<unsigned>(m.view.lines.size());
                    ui.scrollLinesTo(id, std::min(m.first, count > lines ? count - lines : 0));
                }
                if (ui.invalidate_) ui.invalidate_();
                return {};
            }};
    }
    static auto setScrollLine(const Id& id, unsigned first) {
        return Operation{"TextFieldHandle::setScrollLine",
            [&id, first](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.available(id); !access) return access;
                if (!ui.find(id)->multiline) return {Status::notSupported, u"Not a multi-line field"};
                const auto& m = ui.fieldAt<TextFieldHandle>(id).multi;
                const auto count = static_cast<unsigned>(m.view.lines.size());
                if (!m.placed || first <= (count > m.view.visible ? count - m.view.visible : 0)) return {};
                // The semantic scroll words the refusal for its own caller.
                if (usage.channel == CallChannel::semantic) return {Status::invalidValue, u"No such scroll position"};
                return usage(u"firstVisibleLine is past the last scroll position");
            },
            [&id, first](UiState& ui) -> Result {
                auto& m = ui.fieldAt<TextFieldHandle>(id).multi;
                if (!m.placed) {  // clamped by the first arrange
                    m.pendingFirst = first;
                    if (ui.invalidate_) ui.invalidate_();
                    return {};
                }
                ui.scrollLinesTo(id, first);
                return {};
            }};
    }
    static auto setWordSegmentation(const Id& id, WordSegmentation mode) {
        return Operation{"setWordSegmentation",
            [&id, mode](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (mode != WordSegmentation::dictionary && mode != WordSegmentation::perCharacter &&
                    mode != WordSegmentation::scriptRun)
                    return usage(u"Unknown word segmentation");
                return {};
            },
            [&id, mode](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                field.segmentation = mode;
                field.drag = {};
                return {};
            }};
    }
    // Selects the word or paragraph at the offset; `arm`: as a double or triple click, so that a drag grows it.
    static auto selectUnit(std::string_view name, const Id& id, unsigned offset, Unit unit, bool arm) {
        return Operation{name,
            [&id, offset](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.available(id); !access) return access;
                const auto* field = ui.textState(id);
                if (!field) return {Status::invalidValue, u"Component is not a text field"};
                if (field->session.composing) return {Status::busy, u"Finish or cancel text composition first"};
                if (offset > field->session.text.size()) return usage(pastTheEnd);
                return {};
            },
            [&id, offset, unit, arm](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                const auto& text = field.session.text;
                const TextSpan span = unit == Unit::word ? wordSpan(text, ui.wordsOf(field), offset)
                                                         : paragraphSpan(text, offset);
                field.session.select(span.begin, span.end);
                field.drag = {};
                if (arm) field.drag = {unit, span, field.session.selection};
                return {};
            }};
    }
    // ---- Reading words and paragraphs: the text is not changed, and a disabled or read-only field answers.
    static constexpr const char16_t* pastTheEnd = u"Offset is past the end of the text";
    template <class Value> using Read = Value (*)(const UiState&, const Field&, unsigned offset);
    static TextSpan word(const UiState& ui, const Field& field, unsigned offset) {
        return wordSpan(field.session.text, ui.wordsOf(field), offset);
    }
    static TextSpan paragraph(const UiState&, const Field& field, unsigned offset) {
        return paragraphSpan(field.session.text, offset);
    }
    static unsigned stopAfter(const UiState& ui, const Field& field, unsigned offset) {
        return nextWordStop(field.session.text, ui.wordsOf(field), offset, true);
    }
    static unsigned stopBefore(const UiState& ui, const Field& field, unsigned offset) {
        return nextWordStop(field.session.text, ui.wordsOf(field), offset, false);
    }
    static Result positionAccess(const UiState& ui, std::string_view id, unsigned offset, const UsageError& usage) {
        if (auto access = ui.configurationAccess(id, true); !access) return access;
        const auto* field = ui.textState(id);
        if (!field) return {Status::notSupported, u"Not a text field"};
        if (offset > field->session.text.size()) return usage(pastTheEnd);
        return {};
    }
    // The typed reads run through the executor, whose apply step leaves the answer in `value`.
    template <class Value>
    static Query<Value> ask(const TextFieldHandle& handle, std::string_view name, unsigned offset, Read<Value> read) {
        return operateHandle(handle, [&]() -> Query<Value> {
            UiState& state = *handle.ui_;
            const Id& id = handle.id_;
            Value value{};
            auto result = state.runOperation(id, CallChannel::typed, Operation{name,
                [&](UiState& ui, const UsageError& usage) { return positionAccess(ui, id, offset, usage); },
                [&](UiState& ui) -> Result { value = read(ui, *ui.textState(id), offset); return {}; }});
            if (!result) return {result.status, std::move(result.message), std::nullopt};
            return {Status::ok, {}, value};
        }, componentGone, name, false);
    }
    // The semantic tree's reads: no diagnostic, and no operation scope, so nothing is captured or committed.
    template <class Value>
    static Query<Value> answer(UiState& ui, std::string_view id, unsigned offset, Read<Value> read) {
        const UsageError usage{ui, {}, id, CallChannel::semantic};
        if (auto result = positionAccess(ui, id, offset, usage); !result)
            return {result.status, std::move(result.message), std::nullopt};
        return {Status::ok, {}, read(ui, *ui.textState(id), offset)};
    }
    // ---- A semantic verb, run from the declaration the typed handle uses; nullopt: not one of this section's.
    static std::optional<Result> perform(const PerformContext& c) {
        UiState& ui = c.ui;
        const Id id = c.ref.id;  // a callback may change the caller's reference
        if (!c.ref.item && isFlowVerb(c.verb)) {
            const auto flow = [&](std::string_view name, const auto* value) -> Result {
                if (!value) return c.invalidArgument();
                return ui.performDeclared(id, textFlowOperation(name, id, *value));
            };
            if (c.verb == Verb::setTextAlign) return flow("setTextAlign", std::get_if<TextAlign>(&c.argument));
            if (c.verb == Verb::setJustifyMethod)
                return flow("setJustifyMethod", std::get_if<JustifyMethod>(&c.argument));
            if (c.verb == Verb::setLineSpacing) return flow("setLineSpacing", std::get_if<double>(&c.argument));
            return flow("setParagraphSpacing", std::get_if<int>(&c.argument));
        }
        const auto* number = std::get_if<int>(&c.argument);
        const bool offset = number && *number >= 0;
        const auto at = offset ? static_cast<unsigned>(*number) : 0u;
        if (c.verb == Verb::scroll) {
            if (!ui.find(id)->multiline) return Result{Status::notSupported, {}};
            if (!offset) return c.invalidArgument();
            return ui.performDeclared(id, setScrollLine(id, at));
        }
        if (c.verb == Verb::setWordSegmentation) {
            if (const auto* mode = std::get_if<WordSegmentation>(&c.argument))
                return ui.performDeclared(id, setWordSegmentation(id, *mode));
            return c.invalidArgument();
        }
        const auto select = [&](std::string_view name, Unit unit, bool arm) -> Result {
            if (!offset) return c.invalidArgument();
            return ui.performDeclared(id, selectUnit(name, id, at, unit, arm));
        };
        if (c.verb == Verb::selectWord) return select("TextFieldHandle::selectWord", Unit::word, false);
        if (c.verb == Verb::selectParagraph) return select("TextFieldHandle::selectParagraph", Unit::paragraph, false);
        if (c.verb == Verb::doubleClick) return select("TextFieldHandle::doubleClick", Unit::word, true);
        if (c.verb == Verb::tripleClick) return select("TextFieldHandle::tripleClick", Unit::paragraph, true);
        return std::nullopt;
    }
};
std::optional<Result> performTextView(const PerformContext& c) { return UiState::TypeModule<TextFieldHandle>::View::perform(c); }

// ---- Members of UiState that only a text field has: the semantic tree's reads and the pointer's multi-click.
Query<TextSpan> UiState::wordAt(std::string_view id, unsigned offset) {
    return TypeModule<TextFieldHandle>::View::answer<TextSpan>(*this, id, offset, TypeModule<TextFieldHandle>::View::word);
}
Query<TextSpan> UiState::paragraphAt(std::string_view id, unsigned offset) {
    return TypeModule<TextFieldHandle>::View::answer<TextSpan>(*this, id, offset, TypeModule<TextFieldHandle>::View::paragraph);
}
Query<unsigned> UiState::wordStop(std::string_view id, unsigned offset, bool forward) {
    using View = TypeModule<TextFieldHandle>::View;
    return View::answer<unsigned>(*this, id, offset, forward ? View::stopAfter : View::stopBefore);
}
Result UiState::doubleClick(std::string_view id, unsigned offset) {
    const Id target(id);
    return runOperation(target, CallChannel::semantic, TypeModule<TextFieldHandle>::View::selectUnit(
        "TextFieldHandle::doubleClick", target, offset, TypeModule<TextFieldHandle>::View::Unit::word, true));
}
Result UiState::tripleClick(std::string_view id, unsigned offset) {
    const Id target(id);
    return runOperation(target, CallChannel::semantic, TypeModule<TextFieldHandle>::View::selectUnit(
        "TextFieldHandle::tripleClick", target, offset, TypeModule<TextFieldHandle>::View::Unit::paragraph, true));
}
}

// ---- The typed handle's layout, scroll and word members.
using TextViewModule = detail::UiState::TypeModule<TextFieldHandle>::View;
Result TextFieldHandle::setVisibleLines(unsigned lines) const {
    return detail::UiState::execute(*this, TextViewModule::setVisibleLines(id_, lines));
}
Query<unsigned> TextFieldHandle::visibleLines() const {
    return detail::UiState::operate(*this, [&]() -> Query<unsigned> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        const auto* component = ui_->find(id_);
        if (!component->multiline) return {Status::notSupported, u"Not a multi-line field", std::nullopt};
        return {Status::ok, {}, component->visibleLines};
    });
}
Result TextFieldHandle::setScrollLine(unsigned firstVisibleLine) const {
    return detail::UiState::execute(*this, TextViewModule::setScrollLine(id_, firstVisibleLine));
}
Query<unsigned> TextFieldHandle::scrollLine() const {
    return detail::UiState::operate(*this, [&]() -> Query<unsigned> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        if (!ui_->find(id_)->multiline) return {Status::notSupported, u"Not a multi-line field", std::nullopt};
        const auto& m = ui_->fieldAt<TextFieldHandle>(id_).multi;
        return {Status::ok, {}, m.pendingFirst.value_or(m.first)};
    });
}
Result TextFieldHandle::setTextAlign(TextAlign align) const {
    return detail::UiState::execute(*this, detail::UiState::textFlowOperation("setTextAlign", id_, align));
}
Query<TextAlign> TextFieldHandle::textAlign() const { return semanticProperty(describe(), &ComponentSnapshot::textAlign); }
Result TextFieldHandle::setJustifyMethod(JustifyMethod method) const {
    return detail::UiState::execute(*this, detail::UiState::textFlowOperation("setJustifyMethod", id_, method));
}
Query<JustifyMethod> TextFieldHandle::justifyMethod() const { return semanticProperty(describe(), &ComponentSnapshot::justifyMethod); }
Result TextFieldHandle::setLineSpacing(double multiple) const {
    return detail::UiState::execute(*this, detail::UiState::textFlowOperation("setLineSpacing", id_, multiple));
}
Query<double> TextFieldHandle::lineSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::lineSpacing); }
Result TextFieldHandle::setParagraphSpacing(int dip) const {
    return detail::UiState::execute(*this, detail::UiState::textFlowOperation("setParagraphSpacing", id_, dip));
}
Query<int> TextFieldHandle::paragraphSpacing() const { return semanticProperty(describe(), &ComponentSnapshot::paragraphSpacing); }
Result TextFieldHandle::setWordSegmentation(WordSegmentation mode) const {
    return detail::UiState::execute(*this, TextViewModule::setWordSegmentation(id_, mode));
}
Query<WordSegmentation> TextFieldHandle::wordSegmentation() const {
    return detail::UiState::operate(*this, [&]() -> Query<WordSegmentation> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        return {Status::ok, {}, ui_->fieldAt<TextFieldHandle>(id_).segmentation};
    });
}
Query<WordSegmentation> TextFieldHandle::wordSegmentationInUse() const {
    return detail::UiState::operate(*this, [&]() -> Query<WordSegmentation> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        const auto& field = ui_->fieldAt<TextFieldHandle>(id_);
        return {Status::ok, {}, detail::segmentationInUse(field.session.text, field.segmentation, ui_->dictionary())};
    });
}
Query<TextSpan> TextFieldHandle::wordAt(unsigned offset) const {
    return TextViewModule::ask<TextSpan>(*this, "TextFieldHandle::wordAt", offset, TextViewModule::word);
}
Query<TextSpan> TextFieldHandle::paragraphAt(unsigned offset) const {
    return TextViewModule::ask<TextSpan>(*this, "TextFieldHandle::paragraphAt", offset, TextViewModule::paragraph);
}
Query<unsigned> TextFieldHandle::nextWordStop(unsigned offset) const {
    return TextViewModule::ask<unsigned>(*this, "TextFieldHandle::nextWordStop", offset, TextViewModule::stopAfter);
}
Query<unsigned> TextFieldHandle::previousWordStop(unsigned offset) const {
    return TextViewModule::ask<unsigned>(*this, "TextFieldHandle::previousWordStop", offset, TextViewModule::stopBefore);
}
Result TextFieldHandle::selectWord(unsigned offset) const {
    return detail::UiState::execute(*this, TextViewModule::selectUnit(
        "TextFieldHandle::selectWord", id_, offset, TextViewModule::Unit::word, false));
}
Result TextFieldHandle::selectParagraph(unsigned offset) const {
    return detail::UiState::execute(*this, TextViewModule::selectUnit(
        "TextFieldHandle::selectParagraph", id_, offset, TextViewModule::Unit::paragraph, false));
}
Result TextFieldHandle::doubleClick(unsigned offset) const {
    return detail::UiState::execute(*this, TextViewModule::selectUnit(
        "TextFieldHandle::doubleClick", id_, offset, TextViewModule::Unit::word, true));
}
Result TextFieldHandle::tripleClick(unsigned offset) const {
    return detail::UiState::execute(*this, TextViewModule::selectUnit(
        "TextFieldHandle::tripleClick", id_, offset, TextViewModule::Unit::paragraph, true));
}
}

// ======== Editing and clipboard: select, undo, redo, paste, copy and cut ========
namespace isoduo {
namespace detail {
struct UiState::TypeModule<TextFieldHandle>::Editing {
    // Selecting needs no write connection and is allowed on a read-only field.
    static auto select(const Id& id, unsigned anchor, unsigned caret) {
        return Operation{"TextFieldHandle::select",
            [&id, anchor, caret](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.available(id); !access) return access;
                const auto* state = ui.textState(id);
                if (!state) return {Status::invalidValue, u"Component is not a text field"};
                if (state->session.composing) return {Status::busy, u"Finish or cancel text composition first"};
                const auto& text = state->session.text;
                auto boundary = [&](unsigned pos) {
                    return pos <= text.size() && !(pos > 0 && pos < text.size() &&
                        text[pos] >= 0xdc00 && text[pos] <= 0xdfff && text[pos - 1] >= 0xd800 && text[pos - 1] <= 0xdbff);
                };
                if (!boundary(anchor) || !boundary(caret)) return usage(u"anchor and caret must be valid UTF-16 offsets");
                return {};
            },
            [&id, anchor, caret](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                field.session.select(anchor, caret);
                field.drag = {};
                return {};
            }};
    }
    // One step through the history: forward redoes, backward undoes.
    static auto travel(const Id& id, bool forward) {
        return Operation{forward ? "TextFieldHandle::redo" : "TextFieldHandle::undo",
            [&id, forward](UiState& ui, const UsageError& usage) -> Result {
                Field* field = nullptr;
                if (auto access = ui.writable(id, field, reportedAs(usage)); !access) return access;
                if ((forward ? field->future : field->past).empty())
                    return {Status::emptyHistory, forward ? u"Nothing to redo" : u"Nothing to undo"};
                return {};
            },
            [&id, forward](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                auto& from = forward ? field.future : field.past;
                auto& to = forward ? field.past : field.future;
                auto& session = field.session;
                field.startDraft(ui);
                to.push_back({session.text, session.selection, field.spans});
                auto snapshot = std::move(from.back());
                from.pop_back();
                if (session.text != snapshot.text || field.spans != snapshot.spans) ++session.revision;
                session.text = std::move(snapshot.text);
                field.spans = std::move(snapshot.spans);
                field.typing.reset();
                session.select(snapshot.selection.anchor, snapshot.selection.caret);
                return field.writeDraft(ui, id);
            }};
    }
    // `insertion` and `next` keep the normalized text and the resulting value from validation to apply. They start empty,
    // so nothing is allocated before the operation runs.
    static auto paste(const Id& id, std::u16string_view text, std::optional<std::u16string>& insertion,
                      std::optional<std::u16string>& next) {
        return Operation{"TextFieldHandle::paste",
            [&id, text, &insertion, &next](UiState& ui, const UsageError& usage) -> Result {
                Field* field = nullptr;
                if (auto access = ui.writable(id, field, reportedAs(usage)); !access) return access;
                if (!insertion) insertion = normalizePaste(text, ui.find(id)->multiline ? u'\n' : u' ');
                const auto& session = field->session;
                next = session.text;
                next->replace(session.begin(), session.end() - session.begin(), *insertion);
                return ui.validateTextValue(id, *next, reportedAs(usage));
            },
            [&id, &insertion, &next](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                const auto length = static_cast<unsigned>(insertion->size());
                return ui.commitReplacement(id, field, field.session.begin(), field.session.end(), length,
                                            std::move(*next), nullptr);
            }};
    }
    // An empty selection leaves the clipboard and the text alone.
    static auto copy(const Id& id) {
        return Operation{"TextFieldHandle::copy",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                if (!ui.textState(id)) return {Status::invalidValue, u"Component is not a text field"};
                return {};
            },
            [&id](UiState& ui) {
                return ui.writeSelection(id, ui.fieldAt<TextFieldHandle>(id), ClipboardAction::copy);
            }};
    }
    static auto cut(const Id& id) {
        return Operation{"TextFieldHandle::cut",
            [&id](UiState& ui, const UsageError& usage) -> Result {
                Field* field = nullptr;
                return ui.writable(id, field, reportedAs(usage));
            },
            [&id](UiState& ui) {
                return ui.writeSelection(id, ui.fieldAt<TextFieldHandle>(id), ClipboardAction::cut);
            }};
    }
};
using TextEditingModule = UiState::TypeModule<TextFieldHandle>::Editing;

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
    return performDeclared(target, TextEditingModule::select(target, anchor, caret));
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
    return performDeclared(target, TextEditingModule::travel(target, forward));
}
Result UiState::undo(std::string_view id) { return travel(id, false); }
Result UiState::redo(std::string_view id) { return travel(id, true); }
Result UiState::paste(std::string_view id, std::u16string_view text) {
    const Id target(id);
    std::optional<std::u16string> insertion, next;
    return performDeclared(target, TextEditingModule::paste(target, text, insertion, next));
}
Result UiState::copy(std::string_view id) {
    const Id target(id);
    return performDeclared(target, TextEditingModule::copy(target));
}
Result UiState::cut(std::string_view id) {
    const Id target(id);
    return performDeclared(target, TextEditingModule::cut(target));
}

// ---- The clipboard: the application's or the host's synchronous one, or the host's asynchronous one.
Result UiState::writeSelection(std::string_view id, Field& field, ClipboardAction action) {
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
        Field* field = nullptr;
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
            Field* field = nullptr;
            if (auto result = writable(id, field); !result) return result;
            return replaceRange(id, *field, field->session.begin(), field->session.end(), rich->text, &rich->spans);
        }
    }
    return paste(id, text);
}
Result UiState::beginClipboard(std::string_view id, Field& field, ClipboardAction action, ClipboardData data) {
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
    Field* field = nullptr;
    if (auto result = writable(pending.target, field); !result) return result;
    if (field->session.revision != pending.revision || field->session.selectionChanges != pending.selectionChanges)
        return {Status::busy, u"Text or selection has changed"};
    if (pending.action == ClipboardAction::cut) return replaceSelection(pending.target, *field, u"");
    return applyClipboard(pending.target, delivery.data.text, delivery.data.rich);
}
}

// ---- The typed handle's editing and clipboard operations.
Result TextFieldHandle::select(unsigned anchor, unsigned caret) const {
    return detail::UiState::execute(*this, detail::TextEditingModule::select(id_, anchor, caret));
}
Result TextFieldHandle::undo() const {
    return detail::UiState::execute(*this, detail::TextEditingModule::travel(id_, false));
}
Result TextFieldHandle::redo() const {
    return detail::UiState::execute(*this, detail::TextEditingModule::travel(id_, true));
}
Result TextFieldHandle::paste(std::u16string_view text) const {
    std::optional<std::u16string> insertion, next;
    return detail::UiState::execute(*this, detail::TextEditingModule::paste(id_, text, insertion, next));
}
Result TextFieldHandle::copy() const {
    return detail::UiState::execute(*this, detail::TextEditingModule::copy(id_));
}
Result TextFieldHandle::cut() const {
    return detail::UiState::execute(*this, detail::TextEditingModule::cut(id_));
}
}

// ---- Style and color. Only a rich text field (Component::rich) has them; the others answer notSupported.
namespace isoduo {
namespace detail {
// The operations. Each declaration borrows its id and arguments until it has run.
struct UiState::TypeModule<TextFieldHandle>::Style {
private:
    // What a style edit without a range of its own checks.
    static auto styleAdmission(const Id& id) {
        return [&id](UiState& ui, const UsageError& usage) -> Result {
            Field* field = nullptr;
            return ui.richWritable(id, field, reportedAs(usage));
        };
    }
    static Result styleRange(UiState& ui, const Id& id, unsigned begin, unsigned end, const StyleChange& change) {
        auto& field = ui.fieldAt<TextFieldHandle>(id);
        return ui.commitStyle(id, field, applyStyleChange(field.spans, begin, end, change));
    }
    static Result typeIn(UiState& ui, Field& field, TextStyle style) {
        field.typing = std::move(style);
        field.typingMoves = field.session.selectionChanges;
        if (ui.invalidate_) ui.invalidate_();
        return {};
    }

public:
    static auto setStyle(const Id& id, unsigned begin, unsigned end, const StyleChange& change) {
        return Operation{"TextFieldHandle::setStyle",
            [&id, begin, end](UiState& ui, const UsageError& usage) -> Result {
                Field* field = nullptr;
                if (auto access = ui.richWritable(id, field, reportedAs(usage)); !access) return access;
                const auto& text = field->session.text;
                auto boundary = [&](unsigned pos) { return pos <= text.size() && !(pos > 0 && pos < text.size() && text[pos] >= 0xdc00 && text[pos] <= 0xdfff && text[pos - 1] >= 0xd800 && text[pos - 1] <= 0xdbff); };
                if (begin > end || !boundary(begin) || !boundary(end))
                    return usage(u"begin and end must form a valid UTF-16 text range");
                return {};
            },
            [&id, begin, end, &change](UiState& ui) { return styleRange(ui, id, begin, end, change); }};
    }
    // The selection, or without one the typing style.
    static auto applyStyle(const Id& id, const StyleChange& change) {
        return Operation{"TextFieldHandle::applyStyle", styleAdmission(id),
            [&id, &change](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                const auto first = field.session.begin(), last = field.session.end();
                if (first != last) return styleRange(ui, id, first, last, change);
                return typeIn(ui, field, changed(ui.insertionStyle(field, first, last), change));
            }};
    }
    // Off when the whole selection, or without one the typing style, has the attribute; else on.
    static auto toggleStyle(const Id& id, StyleAttribute attribute) {
        return Operation{"TextFieldHandle::toggleStyle", styleAdmission(id),
            [&id, attribute](UiState& ui) -> Result {
                auto& field = ui.fieldAt<TextFieldHandle>(id);
                const auto first = field.session.begin(), last = field.session.end();
                auto flip = [&](bool on) { StyleChange change; (attribute == StyleAttribute::bold ? change.bold : attribute == StyleAttribute::italic ? change.italic : change.underline) = on; return change; };
                if (first != last)
                    return styleRange(ui, id, first, last, flip(!allHave(field.spans, field.session.text, first, last, attribute)));
                const auto current = ui.insertionStyle(field, first, last);
                const bool on = attribute == StyleAttribute::bold ? current.bold : attribute == StyleAttribute::italic ? current.italic : current.underline;
                return typeIn(ui, field, changed(current, flip(!on)));
            }};
    }
    static auto setTypingStyle(const Id& id, TextStyle& style) {
        return Operation{"TextFieldHandle::setTypingStyle", styleAdmission(id),
            [&id, &style](UiState& ui) { return typeIn(ui, ui.fieldAt<TextFieldHandle>(id), std::move(style)); }};
    }
    // Owner configuration.
    static auto setColors(const Id& id, std::vector<NamedColor>& colors) {
        return Operation{"TextFieldHandle::setColors",
            [&id, &colors](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (!ui.isRich(id)) return {Status::notSupported, u"Not a rich text field"};
                std::set<std::string> names;
                for (const auto& color : colors)
                    if (color.name.empty() || !names.insert(color.name).second)
                        return usage(u"Color names must be nonempty and distinct");
                return {};
            },
            [&id, &colors](UiState& ui) -> Result {
                ui.fieldAt<TextFieldHandle>(id).colors = std::move(colors);
                if (ui.invalidate_) ui.invalidate_();
                return {};
            }};
    }
};

// For no typed handle (the semantic tree, Ctrl+B/I/U and the context menu): the semantic channel, so no usage diagnostic.
Result UiState::setStyle(std::string_view id, unsigned begin, unsigned end, const StyleChange& change) {
    const Id target(id);
    return performDeclared(target, TypeModule<TextFieldHandle>::Style::setStyle(target, begin, end, change));
}
Result UiState::toggleStyle(std::string_view id, StyleAttribute attribute) {
    const Id target(id);
    return performDeclared(target, TypeModule<TextFieldHandle>::Style::toggleStyle(target, attribute));
}
Result UiState::setTypingStyle(std::string_view id, TextStyle style) {
    const Id target(id);
    return performDeclared(target, TypeModule<TextFieldHandle>::Style::setTypingStyle(target, style));
}

// The style of text inserted at [first, last): the temporary typing style while the caret has not moved, else the
// character before (a paragraph's first character takes the one after it; an empty paragraph is plain).
TextStyle UiState::insertionStyle(const Field& field, unsigned first, unsigned last) const {
    if (field.typing && field.typingMoves == field.session.selectionChanges) return *field.typing;
    const auto& text = field.session.text;
    if (first > 0 && text[first - 1] != u'\n') return styleAt(field.spans, first - 1);
    if (last < text.size() && text[last] != u'\n') return styleAt(field.spans, last);
    return {};
}
Result UiState::commitStyle(std::string_view id, Field& field, std::vector<StyleSpan> spans) {
    OperationScope operation(this);
    if (spans == field.spans) return {};
    auto& session = field.session;
    field.startDraft(*this);
    field.past.push_back({session.text, session.selection, field.spans});
    field.future.clear();
    field.spans = std::move(spans);
    ++session.revision;
    return field.writeDraft(*this, id);
}
std::optional<Color> UiState::namedColor(std::string_view id, std::string_view name) const {
    auto* state = textState(id);
    if (!state || name.empty()) return std::nullopt;
    for (const auto& color : state->colors)
        if (color.name == name) return presentation_.variant == ThemeVariant::dark() ? color.dark : color.light;
    return std::nullopt;
}
const std::vector<StyleSpan>* UiState::styleSpans(std::string_view id) const {
    auto* state = textState(id);
    return state && state->rich ? &state->spans : nullptr;
}
std::vector<StyleSpan> UiState::visibleStyleSpans(std::string_view id) const {
    auto* state = textState(id);
    if (!state || !state->rich) return {};
    const auto& field = *state;
    const auto& session = field.session;
    if (!session.composing) return field.spans;
    return compositionSpans(field.spans, session.begin(), session.end(), static_cast<unsigned>(session.preedit.size()),
                                     insertionStyle(field, session.begin(), session.end()));
}
}

// The typed handle.
Result TextFieldHandle::setStyle(unsigned begin, unsigned end, StyleChange change) const {
    return detail::UiState::execute(*this, TextFieldModule::Style::setStyle(id_, begin, end, change));
}
Result TextFieldHandle::toggleStyle(StyleAttribute attribute) const {
    return detail::UiState::execute(*this, TextFieldModule::Style::toggleStyle(id_, attribute));
}
Result TextFieldHandle::applyStyle(StyleChange change) const {
    return detail::UiState::execute(*this, TextFieldModule::Style::applyStyle(id_, change));
}
Query<TextStyle> TextFieldHandle::typingStyle() const {
    return detail::UiState::operate(*this, [&]() -> Query<TextStyle> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        const auto& field = ui_->fieldAt<TextFieldHandle>(id_);
        if (!field.rich) return {Status::notSupported, u"Not a rich text field", std::nullopt};
        return {Status::ok, {}, TextFieldModule::insertionStyle(*ui_, field, field.session.begin(), field.session.end())};
    });
}
Result TextFieldHandle::setTypingStyle(TextStyle style) const {
    return detail::UiState::execute(*this, TextFieldModule::Style::setTypingStyle(id_, style));
}
Result TextFieldHandle::setColors(std::vector<NamedColor> colors) const {
    return detail::UiState::execute(*this, TextFieldModule::Style::setColors(id_, colors));
}
Query<std::vector<NamedColor>> TextFieldHandle::colors() const {
    return detail::UiState::operate(*this, [&]() -> Query<std::vector<NamedColor>> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        const auto& field = ui_->fieldAt<TextFieldHandle>(id_);
        if (!field.rich) return {Status::notSupported, u"Not a rich text field", std::nullopt};
        return {Status::ok, {}, field.colors};
    });
}
}
