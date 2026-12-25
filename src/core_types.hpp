#pragma once
// The small types and lookups that readers of the UI environment need without seeing inside it. UiState is only a
// name here; core_internal.hpp defines it, and a reader that must not see its members includes this header only.
#include "isoduo/core.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace isoduo {
using Id = std::string;
namespace detail {
class UiState;
class LayoutMeasure;
struct TextHit { unsigned offset = 0; bool upstream = false; };
// A component as the framework keeps it: the application's configuration plus its component type (#96). The public
// ComponentConfig names no type; Ui::add_x sets it, and a component created as data (the UiState constructor,
// TestProbe::seedTestComponents) names it here: `{ComponentKind::label, {.id = "intro", .value = u"..."}}`.
struct Component : ComponentConfig {
    ComponentKind kind;
    Component(ComponentKind type, ComponentConfig config) : ComponentConfig(std::move(config)), kind(type) {}
};
// What one component instance keeps for its type, type-erased. The type creates it with the component
// (ComponentType::createState); it is destroyed at the component's removal safe point or with the UiState.
class InstanceState {
public:
    InstanceState() = default;
    InstanceState(const InstanceState&) = delete;
    InstanceState& operator=(const InstanceState&) = delete;
    virtual ~InstanceState() = default;
    // Ends the state's source subscriptions. Called once, before destruction.
    virtual void unsubscribe() {}
};
// A callback a component's state keeps, for an apply step, an input handler or the shared UI foundation to run. A read
// layer sees the state as const, from which it can only ask whether there is one: it can neither run it nor copy it out
// (ADR 0024).
template <class Callback> class StoredCallback {
public:
    StoredCallback() = default;
    StoredCallback(const StoredCallback&) = delete;
    StoredCallback& operator=(const StoredCallback&) = delete;
    StoredCallback& operator=(Callback callback) { callback_ = std::move(callback); return *this; }
    explicit operator bool() const { return static_cast<bool>(callback_); }
    Callback& get() noexcept { return callback_; }
private:
    Callback callback_{};
};
// A callable that application code may replace while it is running: a source's read, a field's write, a button's action or
// the Ui::onChange callback. Whoever runs it holds it first, so a replacement takes its place without destroying the
// running one. It is shared, never copied, so what it keeps between calls stays with it. An empty callable is held as null.
template <class Callback> std::shared_ptr<Callback> shareForReplacement(Callback callback) {
    return callback ? std::make_shared<Callback>(std::move(callback)) : nullptr;
}
// Such a callable as a member: a write callback a component's state keeps, or the Ui::onChange callback. As with
// StoredCallback, a read layer can only ask whether there is one.
template <class Callback> class ReplaceableCallback {
public:
    ReplaceableCallback() = default;
    ReplaceableCallback(const ReplaceableCallback&) = delete;
    ReplaceableCallback& operator=(const ReplaceableCallback&) = delete;
    ReplaceableCallback& operator=(Callback callback) { callback_ = shareForReplacement(std::move(callback)); return *this; }
    explicit operator bool() const { return static_cast<bool>(callback_); }
    std::shared_ptr<Callback> hold() noexcept { return callback_; }
private:
    std::shared_ptr<Callback> callback_;
};
// The read function a state has installed. A read layer may run it.
template <class T> class InstalledRead {
public:
    InstalledRead() = default;
    explicit InstalledRead(std::function<T()> read) : read_(shareForReplacement(std::move(read))) {}
    explicit operator bool() const { return static_cast<bool>(read_); }
    std::shared_ptr<std::function<T()>> hold() const noexcept { return read_; }
private:
    std::shared_ptr<std::function<T()>> read_;
};
// The data source a state has installed. Reading it is open to a read layer; subscribing is not: a read layer sees the
// state as const. Made from the application's Source before anything is installed, so installing it cannot fail.
template <class T> class InstalledSource {
public:
    InstalledSource() = default;
    explicit InstalledSource(Source<T> source) : read(std::move(source.read)), subscribe_(std::move(source.subscribe)) {}
    std::function<void()> subscribe(std::function<void()> changed) { return subscribe_(std::move(changed)); }
    InstalledRead<T> read;
private:
    decltype(Source<T>::subscribe) subscribe_;
};
// What the generic popup code (closing, layout, painting, semantic bounds) uses of a component whose type opens a popup
// (ComponentType::popup). It refers into the component's instance state.
struct PopupParts {
    ScrollState& scroll;
    bool& reveal;                          // the next layout scrolls the candidate into view, once
    std::optional<OptionValue>& candidate;  // dropped when the popup closes
    std::size_t items;
};
// One row of a context menu and the open menu as layout and painting see it (UiState::MenuEntry, UiState::MenuView).
struct MenuEntry { std::string id; std::u16string label, hint; bool enabled = true, separator = false; char16_t accessKey = 0; };
struct MenuView {
    Id target;
    std::optional<OptionValue> item;      // list row the menu was opened for
    std::optional<OptionValue> anchorItem;  // row a keyboard-opened menu hangs from
    std::optional<MenuPosition> at;       // none: the keyboard position of the target
    std::vector<MenuEntry> entries;
    std::string highlighted;
};
// Exclusive access to host bindings for one attachment. Moving transfers the rollback obligation.
class HostClaim {
public:
    explicit HostClaim(Ui& ui);
    HostClaim(HostClaim&& other) noexcept : state_(std::exchange(other.state_, nullptr)) {}
    ~HostClaim();
    Status status() const { return state_ ? Status::ok : Status::busy; }
    UiState& state() const { return *state_; }
    void stop(StopReasonKind kind, std::string_view where, std::exception_ptr exception) noexcept;
    void release();
private:
    UiState* state_;
};
const Placement* findPlacement(const Frame& frame, std::string_view id) noexcept;
const Placement* hitPlacement(const Frame& frame, int x, int y);
unsigned placementTextOffset(const Frame& frame, std::string_view id, int x);
// The caret position a pointer at (x, y) means; y only matters for multi-line fields.
TextHit placementTextHit(const Frame& frame, std::string_view id, int x, int y);
// The character under a pointer rather than the nearest caret stop: what a double or triple click means.
unsigned placementTextCell(const Frame& frame, std::string_view id, int x, int y);
UiState& access(Ui& ui);
const UiState& access(const Ui& ui);
}
}
