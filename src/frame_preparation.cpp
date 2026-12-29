#include "host_session.hpp"

namespace isoduo::detail {
HostSession::PreparedFrame HostSession::prepareFrame(bool redraw, bool hidden, FrameOpportunity opportunity) {
    return preparation_.prepare(*this, redraw, hidden, opportunity);
}

HostSession::PreparedFrame HostSession::FramePreparation::prepare(HostSession& host, bool redraw, bool hidden, FrameOpportunity opportunity) {
    redrawPending |= redraw;
    if (active) return {FrameDisposition::busy};
    struct Scope {
        bool& active;
        ~Scope() { active = false; }
    } scope{active};
    active = true;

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
        return hidden || host.window_.covered() || state.rendererFailed() ||
               client.width <= 0 || client.height <= 0;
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

    const bool resuming = deferredTime.has_value();
    const auto sample = resuming ? *deferredTime : host.window_.now();
    state.withFrameTime(sample, [&](Clock::time_point time) {
        if (!resuming) {
            // A transition that moved in the last frame still needs its endpoint drawn.
            if (transitionPending || state.animationRunning()) host.invalidateLayout();
            if (host.layoutNeeded()) {
                redrawPending = true;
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
        result.scheduleFrame = transitionPending || state.framesReady() || host.layoutNeeded();
        result.disposition = redrawPending ? FrameDisposition::draw : FrameDisposition::complete;
        if (redrawPending) result.time = time;
        deferredTime.reset();
        redrawPending = false;
    });
    return result;
}
}
