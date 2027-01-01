#include "host_session.hpp"

namespace isoduo::detail {
HostSession::PreparedFrame HostSession::prepareFrame(bool redraw, bool hidden, FrameOpportunity opportunity) {
    return preparation_.prepare(*this, redraw, hidden, opportunity);
}

void HostSession::drawPreparedFrame(const PreparedFrame& frame, const std::function<void()>& draw) {
    if (frame.disposition != FrameDisposition::draw || !frame.time) return;
    hostInput().withFrameTime(frame.time, [&](Clock::time_point) { draw(); });
}

void HostSession::setFrameHidden(bool hidden) {
    preparation_.windowHidden = hidden;
    if (hidden) {
        preparation_.discardDeferredFrame();
        preparation_.interruptedByPause = preparation_.active;
        nextFrameAt_ = {};
    }
    hostInput().setWindowHidden(hidden);
    if (!hidden && preparation_.redrawPending && claimed() && !ui_.stopReason()) window_.requestRedraw();
}

void HostSession::relayout() {
    if (arranging()) return;
    // The frame in preparation still owes a paint for the changes this layout consumes.
    if (preparation_.active && layoutNeeded()) preparation_.redrawPending = true;
    window_.arrangeFrame(*this);
}

HostSession::PreparedFrame HostSession::FramePreparation::prepare(HostSession& host, bool redraw, bool hidden, FrameOpportunity opportunity) {
    redrawPending |= redraw;
    if (active) return {FrameDisposition::busy};
    struct Scope {
        bool& active;
        ~Scope() { active = false; }
    } scope{active};
    active = true;
    interruptedByPause = false;

    const auto stopped = [&] { return !host.claimed() || bool(host.ui_.stopReason()); };
    const auto discard = [&] {
        discardDeferredFrame();
        redrawPending = false;
        transitionPending = false;
    };
    if (stopped()) {
        discard();
        return {FrameDisposition::stopped};
    }
    auto state = host.hostInput();
    const auto paused = [&] {
        const auto client = host.window_.geometry();
        const bool unavailable = opportunity != FrameOpportunity::verificationPaint &&
                                 (hidden || windowHidden || host.window_.covered());
        return unavailable || interruptedByPause || state.rendererFailed() || client.width <= 0 || client.height <= 0;
    };
    PreparedFrame result;
    const auto interrupted = [&] {
        if (stopped()) {
            result.disposition = FrameDisposition::stopped;
            discard();
            return true;
        }
        if (!paused()) return false;
        result.disposition = FrameDisposition::paused;
        discardDeferredFrame();
        return true;
    };
    if (interrupted()) return result;

    // A native repaint can be requested after page state changes outside the UI's invalidation path.
    if (redraw && opportunity == FrameOpportunity::paint) host.invalidateLayout();

    const bool resuming = deferredTime.has_value();
    auto sample = deferredTime;
    if (!resuming) {
        const auto now = host.window_.now();
        host.paceFrame(now);
        // Single-pass hosts use the installed animation clock. Native deadlines use the window clock.
        if (opportunity != FrameOpportunity::singlePass) sample = now;
    }
    state.withFrameTime(sample, [&](Clock::time_point time) {
        if (!resuming) {
            // Changes since the last layout can admit a waiting request. An animation alone moves no drawing area.
            const bool changed = host.layoutNeeded();
            // A transition that moved in the last frame still needs its endpoint drawn.
            if (transitionPending || state.animationRunning()) host.invalidateLayout();
            if (host.layoutNeeded()) {
                redrawPending = true;
                // A dispatched frame is laid out again for paint, so lay it out here only to establish visibility.
                if (opportunity != FrameOpportunity::dispatch || state.framesReady() ||
                    (changed && state.hasFrameRequests()))
                    host.arrangeIfNeeded();
            }
            if (interrupted()) return;

            const bool transitioning = state.animationRunning();
            state.dispatchFrames();
            if (interrupted()) return;
            // A callback can start a transition at the same sample as the rest of this frame.
            if (!transitioning && state.animationRunning()) host.invalidateLayout();
        }
        if (opportunity == FrameOpportunity::dispatch && (redrawPending || host.layoutNeeded())) {
            redrawPending = true;
            deferredTime = time;
            result.disposition = FrameDisposition::awaitingPaint;
            result.scheduleFrame = state.animationRunning() || state.framesReady();
            return;
        }
        if (host.layoutNeeded()) {
            redrawPending = true;
            host.arrangeIfNeeded();
        }
        if (interrupted()) return;

        transitionPending = state.animationRunning();
        result.redrawNextFrame = host.layoutNeeded();
        result.scheduleFrame = transitionPending || state.framesReady() || result.redrawNextFrame;
        result.disposition = redrawPending ? FrameDisposition::draw : FrameDisposition::complete;
        if (redrawPending) result.time = time;
        deferredTime.reset();
        redrawPending = false;
    });
    return result;
}
}
