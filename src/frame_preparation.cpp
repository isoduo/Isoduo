#include "host_session.hpp"

namespace isoduo::detail {
HostSession::PreparedFrame HostSession::prepareFrame(bool redraw, bool hidden) {
    return preparation_.prepare(*this, redraw, hidden);
}

HostSession::PreparedFrame HostSession::FramePreparation::prepare(HostSession& host, bool redraw, bool hidden) {
    redrawPending |= redraw;
    if (active) return {FrameDisposition::busy};
    struct Scope {
        bool& active;
        ~Scope() { active = false; }
    } scope{active};
    active = true;

    const auto stopped = [&] { return !host.claimed() || bool(host.ui_.stopReason()); };
    if (stopped()) return {FrameDisposition::stopped};
    auto state = host.hostInput();
    const auto paused = [&] {
        const auto client = host.window_.geometry();
        return hidden || host.window_.covered() || state.rendererFailed() ||
               client.width <= 0 || client.height <= 0;
    };
    PreparedFrame result;
    const auto interrupted = [&] {
        if (stopped()) result.disposition = FrameDisposition::stopped;
        else if (paused()) result.disposition = FrameDisposition::paused;
        else return false;
        return true;
    };
    if (interrupted()) return result;

    state.withFrameTime(host.window_.now(), [&](Clock::time_point time) {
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
        if (host.layoutNeeded()) {
            redrawPending = true;
            host.arrangeIfNeeded();
        }
        if (interrupted()) return;

        transitionPending = state.animationRunning();
        result.scheduleFrame = transitionPending || state.framesReady() || host.layoutNeeded();
        result.disposition = redrawPending ? FrameDisposition::draw : FrameDisposition::complete;
        if (redrawPending) result.time = time;
        redrawPending = false;
    });
    return result;
}
}
