#pragma once
#include "isoduo/core.hpp"
#include "isoduo/appearance.hpp"
#include <source_location>

namespace isoduo {
struct NodeRef { std::string id; std::optional<OptionValue> item = {}; bool operator==(const NodeRef&) const = default; };
enum class Role { textField, button, label, checkbox, radioGroup, radioOption, slider, dropdown, dropdownOption, list, listItem, tabs, tabItem, progress, dialog, tooltip, menu, menuItem, menuSeparator, drawingArea };
// The text units a semantic query can ask for: what a double click selects and what a triple click selects.
enum class TextUnitKind { word, paragraph };
// Rich text fields: apply a style change to the range [begin, end) of the committed text (Verb::setStyle).
struct StyleEdit { unsigned begin = 0, end = 0; StyleChange change; };
// Rich text fields also take a RichText for setValue, a StyleEdit for setStyle and a TextStyle for setTypingStyle.
using Argument = std::variant<std::monostate, std::u16string, int, Selection, OptionValue, TextAlign, double, MenuPosition, WritingMode, RichText, StyleEdit, TextStyle, WordSegmentation, JustifyMethod>;
enum class SemanticEventKind { focusChanged, propertyChanged, structureChanged, textChanged, textSelectionChanged, layoutChanged, menuOpened, menuClosed };
// An open menu is a child node of its component with this id; its items are {menu id, item id}.
[[nodiscard]] Query<std::string> menuNodeId(std::string_view target) noexcept;
// Returns notFound for a node ID without a nonempty menu owner.
[[nodiscard]] Query<std::string> menuTargetId(std::string_view node) noexcept;
struct SemanticTextChange {
    std::u16string before, after;
    bool operator==(const SemanticTextChange&) const = default;
};
struct SemanticEvent {
    SemanticEventKind kind; NodeRef ref; std::string property;
    // Overlay visibility is captured at the transition, not at delivery time.
    std::optional<bool> hidden;
    // Text edits retain their before and after values until dispatch.
    std::optional<SemanticTextChange> textChange = {};
    // The originating node for queued events. Structure and layout changes
    // instead ask listeners to refresh the current tree.
    std::optional<std::uint64_t> instance = {};
};
// A throw from the disconnection function during destruction or move assignment is a usage
// error and calls std::terminate. Explicit reset reports a disconnection exception as failed.
class Subscription {
public:
    explicit Subscription(std::function<void()> disconnect = {}) : disconnect_(std::move(disconnect)) {}
    Subscription(const Subscription&) = delete;
    Subscription& operator=(const Subscription&) = delete;
    Subscription(Subscription&& other) noexcept : disconnect_(std::exchange(other.disconnect_, {})) {}
    Subscription& operator=(Subscription&& other) noexcept { if (this != &other) { disconnect(); disconnect_ = std::exchange(other.disconnect_, {}); } return *this; }
    ~Subscription() { disconnect(); }
    // Consumes the disconnection function even if it throws. Resetting an empty subscription succeeds.
    [[nodiscard]] Result reset() noexcept {
        try { disconnect(); return {}; }
        catch (...) { return {Status::failed, {}}; }
    }
private:
    void disconnect() { if (auto f = std::exchange(disconnect_, {})) f(); }
    std::function<void()> disconnect_;
};
// Option nodes describe only the option itself; properties it does not have keep their default values.
struct NodeSnapshot : CommonState {
    NodeRef ref; Role role = Role::label;
    std::uint64_t instance = 0; // Changes when an identifier is removed and reused.
    std::u16string acceleratorKey, accessKey;
    bool selected = false;
    // Options share their component's hidden state. A collapsed dropdown's options are not hidden;
    // they have visible == false and no bounds instead.
    bool hidden = false;
    // Options share their component's modal blocking state.
    bool blockedByModal = false;
    bool selectionRequired = false;
    std::optional<Rect> bounds;
    std::vector<NodeRef> labelledBy, describedBy;
    std::optional<Selection> textSelection;
    std::vector<StyleSpan> styles;     // rich text fields: the styled runs of value, in normal form
    std::optional<TextStyle> typingStyle;  // rich text fields: the style the next typed text takes
    std::optional<WordSegmentation> wordSegmentation, wordSegmentationInUse;  // text fields: as set, and what works now
    std::uint64_t textRevision = 0; // changes when committed text changes
    bool operator==(const NodeSnapshot&) const = default;
};
// UI-thread-only live queries; the tree does not own its Ui.
class SemanticTree {
public:
    Query<NodeSnapshot> get(const NodeRef& ref) const;
    Query<std::vector<NodeRef>> children(const NodeRef& parent) const;
    Query<std::u16string> text(std::string_view id) const;
    // Reports running transitions and runnable frame requests, with the same admission as Ui::animating.
    Query<bool> animating() const;
    // Text fields: the range of the word or paragraph holding the character at a UTF-16 offset, and the next or
    // previous word stop (where Ctrl+Right / Ctrl+Left go). The same answers as the typed TextFieldHandle.
    Query<TextSpan> textUnit(std::string_view id, TextUnitKind unit, unsigned offset) const;
    Query<unsigned> wordStop(std::string_view id, unsigned offset, bool forward) const;
    // Read-only: the colors currently painted for the bound appearance and the current theme variant,
    // overrides applied. notFound until an appearance is bound (see Ui::bindAppearance).
    Query<Palette> effectivePalette() const;
    // The node (and item) the pointer hovers, from the real mouse or from Verb::hover; empty when none.
    // Same answer as Ui::hover. UIA never reports hover, so neither node properties nor events change with it.
    Query<std::optional<NodeRef>> hover() const;
    Result clearSimulatedHover();
    // Rich text fields: the color a color name is painted in right now: the text field's color for the current theme
    // variant, or the theme's normal text color for an empty or unknown name (which needs a bound appearance).
    Query<Color> textColor(const NodeRef& ref, std::string_view name) const;
    Result perform(const NodeRef& ref, Verb verb, Argument argument = {});
    // Callbacks run on the UI thread. The desktop host dispatches queued notifications;
    // core-only hosts call dispatchEvents() at their own safe event-loop boundary.
    // Failed registration has no subscription. An empty callback is a usage error.
    Query<Subscription> subscribe(std::function<void(const SemanticEvent&)> callback);
    void dispatchEvents();
private:
    friend class Ui;
    friend class TestingSession;
    friend class detail::UiState;
    Result performImpl(const NodeRef& ref, Verb verb, Argument argument,
                       std::optional<std::uint64_t> instance, std::source_location where);
    explicit SemanticTree(detail::UiState& state) : state_(&state) {}
    detail::UiState* state_;
};
}
