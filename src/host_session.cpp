#include "host_session.hpp"
#include "component_type.hpp"
#include "utf.hpp"
#include <algorithm>
#include <vector>

namespace isoduo::detail {
namespace {
struct ArrangingScope {
    bool& flag;
    explicit ArrangingScope(bool& active) : flag(active) { flag = true; }
    ~ArrangingScope() { flag = false; }
};
constexpr auto frameInterval = std::chrono::milliseconds(16);
constexpr auto coveredInterval = std::chrono::milliseconds(250);
// Tooltip delays count whole milliseconds, so every reported time falls on one.
std::chrono::milliseconds wholeMilliseconds(HostSession::Clock::time_point time) {
    return std::chrono::floor<std::chrono::milliseconds>(time.time_since_epoch());
}
}

void HostSession::arrange(std::string_view reveal) {
    if (ui_.stopReason()) return;
    const ArrangingScope scope(arranging_);
    layoutDirty_ = false;
    geometry_ = window_.geometry();
    // Taken before the page runs: a reveal it asks for belongs to the next layout.
    const Id pending = std::exchange(reveal_, {});
    auto next = buildFrame(geometry_, scroll_, reveal.empty() ? std::string_view(pending) : reveal);
    if (ui_.stopReason() || !claimed()) return;
    if (next.result) {
        frame_ = std::move(next);
    } else if (next.result.status == Status::invalidValue) {
        // Keep the previous geometry. Retired instances can no longer be painted or hit.
        const auto retired = [this](const auto& entry) { return hostInput().retiredComponent(entry.component); };
        std::erase_if(frame_.items, retired);
        std::erase_if(frame_.overlays, retired);
        std::erase_if(frame_.regions, retired);
    }
}

Frame HostSession::arrangePage(const ClientGeometry& geometry, std::string_view reveal) {
    return arrangePage(geometry, scroll_, reveal);
}

Frame HostSession::arrangePage(const ClientGeometry& geometry, ScrollState& scroll, std::string_view reveal) {
    const ArrangingScope scope(arranging_);
    return buildFrame(geometry, scroll, reveal);
}

Frame HostSession::buildFrame(const ClientGeometry& geometry, ScrollState& scroll, std::string_view reveal) {
    if (ui_.stopReason() || !claimed()) return {};
    const Id target(reveal); // page code may change the string the caller's view points into
    auto root = hostInput().callPage(page_);
    if (!root || ui_.stopReason() || !claimed()) return {};
    return isoduo::arrange(*root, ui_, appearance_, measure_, geometry.width, geometry.height, geometry.scale,
                           scroll, target);
}

bool HostSession::layoutNeeded() const { return layoutDirty_ || geometry_ != window_.geometry(); }

void HostSession::invalidate() {
    invalidateLayout();
    window_.requestRedraw();
}

void HostSession::reveal(Id target) {
    reveal_ = std::move(target);
    invalidate();
}

void HostSession::revealRowCursor(Key key) {
    // The key may have run a command that closed the host.
    if (ui_.stopReason() || !claimed()) return;
    const auto state = hostInput();
    if (const auto* focused = state.find(state.focused()); focused && revealsRowCursor(focused->kind, key))
        reveal(focused->id);
}

bool HostSession::afterInput(std::string_view focusBefore) {
    if (ui_.stopReason() || !claimed()) return false;
    const auto& focused = hostInput().focused();
    if (focused == focusBefore) return false;
    followedFocus_ = focused;
    reveal(focused);
    return true;
}

void HostSession::arrangeIfNeeded() {
    if (layoutNeeded()) window_.arrangeFrame(*this);
}

void HostSession::clearDrag() {
    textDrag_.reset();
    textScrollDeadline_.reset();
    sliderDrag_.reset();
    thumbDrag_.reset();
    // Cleared first: releasing can report a lost capture back to the session at once.
    if (std::exchange(captured_, false)) window_.releasePointer();
}

void HostSession::capture() {
    captured_ = true;
    window_.capturePointer();
}

void HostSession::cancelPointer() {
    const auto revision = ++pointerRevision_;
    leftPressed_ = rightPressed_ = false;
    if (claimed()) hostInput().cancelPointer();
    if (revision != pointerRevision_) return;
    clearDrag();
    if (revision == pointerRevision_ && claimed() && !ui_.stopReason()) hostInput().pointerLeft();
}

void HostSession::pointerLeft() {
    if (claimed() && !ui_.stopReason() && !textDrag_ && !thumbDrag_ && !sliderDrag_) hostInput().pointerLeft();
}

bool HostSession::beginThumbDrag(const Placement* hit, int x, int y, bool touch) {
    const auto revision = pointerRevision_;
    auto grab = pressThumb(ui_, frame_, hit, x, y);
    if (!grab) return false;
    if (revision != pointerRevision_ || !claimed() || ui_.stopReason()) return true;
    thumbDrag_ = std::move(grab);
    if (!touch) hostInput().hoverCapture({}); // the thumb is not a component: keep what is hovered
    if (revision != pointerRevision_ || !claimed() || ui_.stopReason()) return true;
    capture();
    invalidate();
    return true;
}

void HostSession::wheel(const WheelInput& input) {
    arrangeIfNeeded();
    // The page may have closed the host.
    if (ui_.stopReason() || !claimed()) return;
    if (input.horizontal && hostInput().menuOpen()) return;
    const auto scrolled = input.horizontal ? frame_.hwheel(ui_, input.x, input.y, input.amount)
                                           : frame_.wheel(ui_, input.x, input.y, input.amount, input.shift);
    if (scrolled && *scrolled.get()) invalidate();
}

void HostSession::dragText(int x, int y, std::uint64_t now) {
    const auto revision = pointerRevision_;
    textDragPoint_ = {x, y};
    arrangeIfNeeded();
    // The page may have closed the host.
    if (ui_.stopReason() || !claimed() || revision != pointerRevision_) return;
    const auto* field = textDrag_ ? frame_.find(*textDrag_) : nullptr;
    if (!field || hostInput().focused() != field->id) { textScrollDeadline_.reset(); return; }
    const auto& view = field->view;
    const bool scrollAbove = y < view.text.y && view.first > 0;
    const bool scrollBelow = y >= view.text.y + view.text.h && view.first + view.visible < view.lines.size();
    if (field->multiline && (scrollAbove || scrollBelow)) textScrollDeadline_ = now + 60;
    else textScrollDeadline_.reset();
    const auto handle = *textDrag_;
    const auto selected = frame_.selectTo(ui_, handle, x, y);
    if (selected && *selected.get()) invalidate();
}

void HostSession::continueDrag(std::uint64_t now) {
    if (!ui_.stopReason() && textScrollDeadline_ && *textScrollDeadline_ <= now)
        dragText(textDragPoint_.first, textDragPoint_.second, now);
}

void HostSession::stopIme() {
    if (imeField_.empty()) return;
    imeField_.clear();
    imeComposing_ = false;
    window_.updateIme(std::nullopt, false);
}

void HostSession::syncIme(bool active, bool externalChange) {
    if (!active) { stopIme(); return; }
    if (ui_.stopReason() || !claimed()) return;
    auto state = hostInput();
    const Id id = state.focused();
    const auto revision = state.focusRevision();
    const auto textSession = state.textSession();
    const auto target = imeTarget_;
    const auto session = state.edit(id);
    const auto current = [&] {
        return claimed() && !ui_.stopReason() && state.focusRevision() == revision &&
               state.textSession() == textSession && imeTarget_ == target;
    };
    if (!current()) return;
    const auto* field = state.find(id);
    const auto* placement = findPlacement(frame_, id);
    if (!field || !field->enabled || field->readOnly || !session || !placement ||
        state.retiredComponent(placement->component) || state.menuOpen()) {
        cancelComposition();
        if (current()) stopIme();
        return;
    }
    ImeState next{target, placement->caretRect(session->visibleCaret()), session->text,
                  session->selection.anchor, session->selection.caret, field->multiline};
    if (imeField_ != id || imeFocusRevision_ != revision || (imeComposing_ && !session->composing)) {
        stopIme();
        if (!current()) return;
        imeField_ = id;
        imeFocusRevision_ = revision;
        next.target = ++imeTarget_;
    }
    imeComposing_ = session->composing;
    window_.updateIme(next, externalChange);
}

bool HostSession::composing() const {
    if (ui_.stopReason() || !claimed()) return false;
    const auto state = hostInput();
    const auto revision = state.focusRevision();
    const auto session = state.edit(state.focused());
    return claimed() && !ui_.stopReason() && revision == state.focusRevision() && session && session->composing;
}
void HostSession::finishComposition() {
    if (ui_.stopReason() || !claimed()) return;
    auto state = hostInput();
    const auto revision = state.textSession();
    const auto session = state.edit(state.focused());
    if (!claimed() || ui_.stopReason() || revision != state.textSession() || !session || !session->composing) return;
    stopIme(); // first, so the input method cannot commit the same text
    if (!claimed() || ui_.stopReason() || revision != state.textSession()) return;
    state.compositionCommit(session->preedit);
    if (claimed() && !ui_.stopReason()) invalidate();
}

bool HostSession::cancelComposition() {
    if (ui_.stopReason() || !claimed()) return false;
    auto state = hostInput();
    const auto revision = state.textSession();
    if (!composing()) return false;
    stopIme();
    if (!claimed() || ui_.stopReason() || revision != state.textSession()) return false;
    state.compositionCancel();
    if (claimed() && !ui_.stopReason()) invalidate();
    return true;
}

void HostSession::editIme(ImeEdit edit) {
    if (ui_.stopReason() || !claimed()) return;
    auto state = hostInput();
    const auto current = [&] {
        return claimed() && !ui_.stopReason() && edit.target == imeTarget_ &&
               !imeField_.empty() && imeFocusRevision_ == state.focusRevision();
    };
    if (!current()) return;
    const auto textSession = state.textSession();
    auto session = state.edit(imeField_);
    if (!current() || textSession != state.textSession() || !session || (imeComposing_ && !session->composing)) return;
    if (!edit.commit.empty() || edit.deleteBefore || edit.deleteAfter) {
        unsigned before = 0, after = 0;
        if (edit.deleteBefore || edit.deleteAfter) {
            const std::u16string_view text = session->text;
            const auto left = utf8FromUtf16(text.substr(0, session->begin()));
            const auto right = utf8FromUtf16(text.substr(session->end()));
            if (edit.deleteBefore > left.size() || edit.deleteAfter > right.size()) return;
            const auto start = left.size() - edit.deleteBefore;
            const auto boundary = [](char byte) { return (static_cast<unsigned char>(byte) & 0xc0) != 0x80; };
            if (!boundary(left[start]) || !boundary(right[edit.deleteAfter])) return;
            before = static_cast<unsigned>(utf16FromUtf8(std::string_view(left).substr(start)).size());
            after = static_cast<unsigned>(utf16FromUtf8(std::string_view(right).substr(0, edit.deleteAfter)).size());
        }
        state.compositionCommit(edit.commit, before, after);
    }
    if (!current() || textSession != state.textSession()) return;
    if (edit.replacePreedit) {
        if (edit.preedit.empty()) state.compositionCancel();
        else state.compositionUpdate(std::move(edit.preedit), edit.cursor);
    }
    // A native cancel or commit is already reflected by the input method.
    session = state.edit(imeField_);
    if (!current()) return;
    imeComposing_ = session && session->composing;
    invalidate();
}

void HostSession::pointer(const PointerInput& input, const PointerFilter* filter) {
    if (!claimed() || ui_.stopReason()) return;
    if (input.action != PointerAction::move) ++pointerRevision_;
    const auto revision = pointerRevision_;
    if (input.action == PointerAction::press || input.action == PointerAction::rightPress) finishComposition();
    // The commit writes the field, which is application code: it can close the host.
    if (!claimed() || ui_.stopReason() || revision != pointerRevision_) return;
    const Id focusBefore = hostInput().focused();
    const bool needsNoReveal = routePointer(input, revision, filter);
    if (revision != pointerRevision_) return;
    afterInput(focusBefore);
    // Revealing the pressed component would move its option before the release and redirect the click.
    if (needsNoReveal) dropReveal();
}

bool HostSession::routePointer(const PointerInput& input, std::uint64_t revision, const PointerFilter* filter) {
    auto state = hostInput();
    const auto goesOn = [&] {
        if (revision != pointerRevision_) return false;
        if (!claimed() || ui_.stopReason()) {
            clearDrag();
            return false;
        }
        return true;
    };
    arrangeIfNeeded();
    if (!goesOn()) return false;
    if (input.action == PointerAction::rightPress) {
        state.pointerPressed();
        // A press outside the open menu only closes it; its release is swallowed with it.
        if (!goesOn()) return false;
        const bool swallowed = state.menuOpen() && routeMenuPointer(state, frame_, input.action, input.x, input.y);
        if (goesOn()) rightPressed_ = !swallowed;
        return false;
    }
    if (input.action == PointerAction::rightRelease && !std::exchange(rightPressed_, false)) return false;
    if (input.action == PointerAction::press) {
        leftPressed_ = true;
        state.pointerPressed();
        if (!goesOn()) return false;
    }
    if (input.action == PointerAction::release && !std::exchange(leftPressed_, false)) return false;
    if (state.menuOpen()) {
        if (filter) { cancelPointer(); return false; }
        if (input.touch && input.action == PointerAction::move) return false;
        if (routeMenuPointer(state, frame_, input.action, input.x, input.y) && goesOn()) leftPressed_ = false;
        return false;
    }
    // Hovering reads application sources, which can arrange a new frame: the hit test comes after it.
    if (input.action == PointerAction::move || input.action == PointerAction::press)
        state.pointerOver(frame_, input.x, input.y, input.touch);
    if (!goesOn()) return false;
    const Placement* hit = nullptr;
    std::optional<std::size_t> option;
    Id id;
    bool selectsText = false;
    const auto hitTest = [&] {
        hit = hitPlacement(frame_, input.x, input.y);
        if (hit && state.retiredComponent(hit->component)) hit = nullptr;
        option = hit ? frame_.optionAt(*hit, input.x, input.y) : std::nullopt;
        id = hit ? hit->id : Id{};
        selectsText = hit && componentType(hit->kind).selectsText();
    };
    hitTest();
    if (input.action == PointerAction::rightRelease) {
        if (const auto target = pointerMenuTarget(state, frame_, input.x, input.y)) {
            if (!goesOn()) return false;
            const bool needsNoReveal = pressNeedsNoReveal(target->kind, target->option); // read before the frame can change
            openPointerMenu(state, frame_, *target, input.x, input.y);
            return needsNoReveal;
        }
    } else if (input.action == PointerAction::move) {
        if (input.leftUp) return false;
        if (textDrag_) dragText(input.x, input.y, input.now);
        // A copy: writing the value runs application code, which can end the drag.
        else if (sliderDrag_) {
            if (!state.retiredComponent(sliderDrag_->component)) state.sliderPointer(Id(sliderDrag_->id), input.x);
        } else if (thumbDrag_) {
            const auto grab = *thumbDrag_;
            if (dragThumb(ui_, frame_, grab, input.x, input.y) && goesOn()) invalidate();
        }
    } else if (input.action == PointerAction::press) {
        if (!hit || !hit->dropdownPanel) {
            // Closing captures the semantic tree for its subscribers. The frame it leaves is the one to hit.
            state.closePopup();
            if (!goesOn()) return false;
            hitTest();
        }
        if (filter && !(*filter)(hit, option)) { cancelPointer(); return false; }
        if (beginThumbDrag(hit, input.x, input.y, input.touch) || !goesOn() || !hit) return false;
        const auto& type = componentType(hit->kind);
        const auto component = hit->component;
        const bool pressNoReveal = pressNeedsNoReveal(hit->kind, option);
        if (!type.acceptsPointer()) return false;
        const auto pressed = state.pointerDown(id, option);
        if (!goesOn() || !pressed || state.retiredComponent(component)) return false;
        // The press may have arranged the frame again, which replaces what hit points into.
        capture();
        if (!goesOn()) return false;
        const auto* placed = findPlacement(frame_, id);
        if (!placed || placed->component != component || state.retiredComponent(component)) return pressNoReveal;
        if (selectsText) {
            const auto* field = std::get_if<TextFieldHandle>(&component);
            const auto caret = placementTextHit(frame_, id, input.x, input.y);
            const auto cell = placementTextCell(frame_, id, input.x, input.y);
            const auto selected = field && state.textPointerDown(id, caret, cell, input.x, input.y, input.shift);
            if (!goesOn()) return false;
            if (selected && !state.retiredComponent(component)) {
                textDrag_ = *field;
                if (!input.touch) state.hoverCapture(id);
            }
        } else {
            const bool started = state.beginValueDrag(*placed, input.x, geometry_.scale);
            if (!goesOn()) return false;
            if (started && !state.retiredComponent(component)) sliderDrag_ = SliderGrab{id, component};
        }
        return pressNoReveal;
    } else if (input.action == PointerAction::release) {
        if (filter && !(*filter)(hit, option)) { cancelPointer(); return false; }
        // A slider's release belongs to the slider that started the drag, wherever the pointer or focus is.
        if (const auto held = sliderDrag_) {
            if (!state.retiredComponent(held->component)) {
                state.sliderPointer(held->id, input.x);
                if (goesOn() && !state.retiredComponent(held->component)) state.pointerUp(held->id);
            }
        } else if (!textDrag_ && !thumbDrag_ && !id.empty()) {
            state.pointerUp(id, option);
        }
        // An action that closed the host still lets go of the pointer.
        if (!goesOn()) return false;
        state.cancelPointer();
        if (!goesOn()) return false;
        clearDrag();
        if (!goesOn()) return false;
        state.hoverRelease();
        state.pointerOver(frame_, input.x, input.y, input.touch); // the pointer may have left the dragged component
    }
    return false;
}

void HostSession::startClocks() {
    auto state = hostInput();
    // The clocks hold the window, which outlives the claim that removes them.
    state.animationTime([&window = window_] { return window.now(); });
    state.tooltipClock([&window = window_] { return static_cast<std::uint64_t>(wholeMilliseconds(window.now()).count()); });
}

std::optional<HostSession::Clock::time_point> HostSession::nextDeadline(bool hidden, Clock::time_point now) {
    if (ui_.stopReason() || !claimed()) return std::nullopt;
    std::optional<Clock::time_point> next;
    const auto earlier = [&next](Clock::time_point due) { if (!next || due < *next) next = due; };
    const Clock::time_point current{wholeMilliseconds(now)};
    // An overdue frame is due at the current time.
    if (!hidden && !window_.pacesFrames() && wantsFrame()) earlier(std::max(nextFrameAt_, current));
    // The time of the next look is kept, so asking again does not postpone it.
    if (window_.covered() && hostInput().hasFrameRequests()) {
        if (!nextLookAt_) nextLookAt_ = current + coveredInterval;
        earlier(*nextLookAt_);
    } else {
        nextLookAt_.reset();
    }
    if (const auto tooltip = hostInput().tooltipDeadline())
        earlier(Clock::time_point(std::chrono::milliseconds(*tooltip)));
    return next;
}

void HostSession::runDueTimers(Clock::time_point reached) {
    if (ui_.stopReason() || !claimed()) return;
    // The host looks at the window when this time arrives; the next look gets a new time.
    if (nextLookAt_ && *nextLookAt_ <= reached) nextLookAt_.reset();
    // Tooltips compare their delays with their own reading of the clock, so one that is early stays hidden.
    auto state = hostInput();
    const auto tooltip = state.tooltipDeadline();
    if (tooltip && *tooltip <= static_cast<std::uint64_t>(wholeMilliseconds(reached).count())) state.refreshTooltips();
}

bool HostSession::wantsFrame() const {
    if (ui_.stopReason() || !claimed()) return false;
    const auto state = hostInput();
    return transitionPending_ || preparation_.transitionPending || state.animationRunning() || state.framesReady();
}

bool HostSession::animationDue(Clock::time_point reached) const {
    return wantsFrame() && (window_.pacesFrames() || reached >= nextFrameAt_);
}

bool HostSession::transitionFramePending() const { return transitionPending_ || hostInput().animationRunning(); }

void HostSession::paceFrame(Clock::time_point now) {
    nextFrameAt_ = Clock::time_point(wholeMilliseconds(now)) + frameInterval;
}

bool HostSession::beginAnimationFrame() {
    const bool running = hostInput().animationRunning();
    const bool transition = transitionPending_ || running;
    transitionPending_ = running;
    paceFrame(window_.now());
    if (transition) invalidateLayout();
    return transition;
}

void HostSession::stopAnimations() {
    transitionPending_ = false;
    nextFrameAt_ = {};
    nextLookAt_.reset();
    hostInput().finishAnimations();
}

void HostSession::rendererFailed() {
    preparation_.discardDeferredFrame();
    preparation_.interruptedByPause = preparation_.active;
    cancelComposition(); // an input method that is not composing is left alone
    stopAnimations();
    stopDragScroll();
    window_.stopTimers();
    cancelPointer();
    window_.discardFrame();
}
}
