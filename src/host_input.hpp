#pragma once
// The host input interface: what HostSession and pointer routing may ask of the UI environment. It is a panel over a
// UiState that holds nothing else and forwards each call once (host_input.cpp), so code that includes only this header
// reaches no other member. Each function is documented where UiState declares it (core_internal.hpp).
#include "core_types.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace isoduo::detail {
class HostInput {
public:
    HostInput(UiState& ui) : ui_(ui) {}

    // Press, release and drag.
    Result pointerDown(std::string_view id, std::optional<std::size_t> option = std::nullopt);
    Result pointerUp(std::string_view id, std::optional<std::size_t> option = std::nullopt);
    void pointerPressed();
    void cancelPointer();
    Result sliderPointer(const Id& id, int x);
    bool beginValueDrag(const Placement& placement, int x, float scale);
    Result textPointerDown(std::string_view id, TextHit caret, unsigned cell, int x, int y, bool extend);

    // Hover.
    void pointerOver(const Frame& frame, int x, int y, bool touch = false);
    void pointerLeft();
    void hoverCapture(std::string_view id);
    void hoverRelease();

    // Context menu and popup.
    bool menuOpen() const;
    Result closeMenu();
    Result menuHighlight(std::string_view itemId);
    Result menuPointerDown(std::string_view itemId);
    Result menuPointerUp(std::string_view itemId);
    Result menuPointerOpen(std::string_view id, std::optional<std::size_t> option, std::optional<unsigned> textOffset,
                           MenuPosition at);
    void closePopup();

    // Input method.
    std::optional<EditSession> edit(std::string_view id) const;
    Result compositionUpdate(std::u16string preedit, unsigned caret);
    Result compositionCommit(std::u16string_view text, unsigned before = 0, unsigned after = 0);
    Result compositionCancel();

    // Focus and component lookups.
    const Id& focused() const;
    std::uint64_t focusRevision() const;
    std::uint64_t textSession() const;
    const Component* find(std::string_view id) const;
    ComponentHandle layoutHandle(std::string_view id);
    bool retiredComponent(const ComponentHandle& handle) const;

    // Time, tooltips and animation.
    void animationTime(std::function<std::chrono::steady_clock::time_point()> source);
    void tooltipClock(std::function<std::uint64_t()> clock);
    std::optional<std::uint64_t> tooltipDeadline() const;
    void refreshTooltips();
    bool animationRunning() const;
    void setWindowHidden(bool hidden);
    bool rendererFailed() const;
    bool hasFrameRequests() const;
    void finishAnimations();

    // Calls the application's page function. Empty when it threw, which stops the UI environment.
    std::optional<layout::Node> callPage(const std::function<layout::Node()>& page);

private:
    friend class HostSession;
    void withFrameTime(std::optional<std::chrono::steady_clock::time_point> time,
                       const std::function<void(std::chrono::steady_clock::time_point)>& prepare);
    void dispatchFrames();
    bool framesReady() const;

    UiState& ui_;
};
}
