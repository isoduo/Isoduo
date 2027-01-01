#include "host_input.hpp"
#include "core_internal.hpp"
#include <array>

namespace isoduo::detail {
Result HostInput::pointerDown(std::string_view id, std::optional<std::size_t> option) { return ui_.pointerDown(id, option); }
Result HostInput::pointerUp(std::string_view id, std::optional<std::size_t> option) { return ui_.pointerUp(id, option); }
void HostInput::pointerPressed() { ui_.pointerPressed(); }
void HostInput::cancelPointer() { ui_.cancelPointer(); }
Result HostInput::sliderPointer(const Id& id, int x) { return ui_.sliderPointer(id, x); }
bool HostInput::beginValueDrag(const Placement& placement, int x, float scale) { return ui_.beginValueDrag(placement, x, scale); }
Result HostInput::textPointerDown(std::string_view id, TextHit caret, unsigned cell, int x, int y, bool extend) {
    return ui_.textPointerDown(id, caret, cell, x, y, extend);
}

void HostInput::pointerOver(const Frame& frame, int x, int y, bool touch) { ui_.pointerOver(frame, x, y, touch); }
void HostInput::pointerLeft() { ui_.pointerLeft(); }
void HostInput::hoverCapture(std::string_view id) { ui_.hoverCapture(id); }
void HostInput::hoverRelease() { ui_.hoverRelease(); }

bool HostInput::menuOpen() const { return ui_.menuOpen(); }
Result HostInput::closeMenu() { return ui_.closeMenu(); }
Result HostInput::menuHighlight(std::string_view itemId) { return ui_.menuHighlight(itemId); }
Result HostInput::menuPointerDown(std::string_view itemId) { return ui_.menuPointerDown(itemId); }
Result HostInput::menuPointerUp(std::string_view itemId) { return ui_.menuPointerUp(itemId); }
Result HostInput::menuPointerOpen(std::string_view id, std::optional<std::size_t> option,
                                  std::optional<unsigned> textOffset, MenuPosition at) {
    return ui_.menuPointerOpen(id, option, textOffset, at);
}
void HostInput::closePopup() { ui_.closePopup(); }

std::optional<EditSession> HostInput::edit(std::string_view id) const { return ui_.hostEdit(id); }
Result HostInput::compositionUpdate(std::u16string preedit, unsigned caret) {
    return ui_.compositionUpdate(std::move(preedit), caret);
}
Result HostInput::compositionCommit(std::u16string_view text, unsigned before, unsigned after) {
    return ui_.compositionCommit(text, before, after);
}
Result HostInput::compositionCancel() { return ui_.compositionCancel(); }

const Id& HostInput::focused() const { return ui_.focused(); }
std::uint64_t HostInput::focusRevision() const { return ui_.focusRevision(); }
std::uint64_t HostInput::textSession() const { return ui_.textSession(); }
const Component* HostInput::find(std::string_view id) const { return ui_.find(id); }
ComponentHandle HostInput::layoutHandle(std::string_view id) { return ui_.layoutHandle(id); }
bool HostInput::retiredComponent(const ComponentHandle& handle) const { return ui_.retiredComponent(handle); }

void HostInput::animationTime(std::function<std::chrono::steady_clock::time_point()> source) {
    ui_.animationTime(std::move(source));
}
void HostInput::tooltipClock(std::function<std::uint64_t()> clock) { ui_.tooltipClock(std::move(clock)); }
std::optional<std::uint64_t> HostInput::tooltipDeadline() const { return ui_.tooltipDeadline(); }
void HostInput::refreshTooltips() { ui_.refreshTooltips(); }
bool HostInput::animationRunning() const { return ui_.animationRunning(); }
void HostInput::setWindowHidden(bool hidden) { ui_.setWindowHidden(hidden); }
void HostInput::withFrameTime(std::optional<std::chrono::steady_clock::time_point> time,
                              const std::function<void(std::chrono::steady_clock::time_point)>& prepare) {
    const UiState::HostFrame sample(ui_, time);
    prepare(sample.time());
}
void HostInput::dispatchFrames() { ui_.dispatchFrames(); }
bool HostInput::rendererFailed() const { return ui_.rendererFailed(); }
bool HostInput::framesReady() const { return ui_.framesReady(); }
bool HostInput::hasFrameRequests() const { return ui_.hasFrameRequests(); }
void HostInput::finishAnimations() { ui_.finishAnimations(); }

std::optional<layout::Node> HostInput::callPage(const std::function<layout::Node()>& page) {
    return ui_.callApplication(Stop{"page"}, std::array<bool*, 0>{}, [&] { return page(); });
}
}
