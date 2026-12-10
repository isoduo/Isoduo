#include "renderer_recovery.hpp"
#include "core_internal.hpp"
#include "diagnostic_queue.hpp"
#include "host_session.hpp"

namespace isoduo::detail {
void RendererRecovery::initialize() {
    renderer_ = host_.createRenderer();
    capabilities_ = renderer_->capabilities();
}

void RendererRecovery::prepareTeardown() {
    if (renderer_) renderer_->prepareTeardown();
}

bool RendererRecovery::prepareTeardownOrStop() {
    try {
        prepareTeardown();
        return true;
    } catch (...) {
        auto& state = claim_.state();
        if (state.stopped()) std::terminate();
        claim_.stop(StopReasonKind::internalError, "renderer teardown", std::current_exception());
        return false;
    }
}

void RendererRecovery::releaseRenderer() {
    renderer_.reset();
}

Result RendererRecovery::rebuild(bool painting) {
    auto& state = claim_.state();
    if (painting) return {Status::busy, u"Painting in progress"};
    if (!failure_) return state.rejectUsage("Desktop::rebuildRenderer", u"Renderer is not failed");
    if (hooks_) ++hooks_->rebuildAttempts;
    prepareTeardown();
    releaseRenderer();
    try {
        RendererTestHooks::injectInternalError(hooks_, RendererTestHooks::InternalErrorSite::rebuildRenderer);
        renderer_ = host_.createRenderer();
        if (state.stopped()) return {Status::failed, u"UI is stopped"};
        renderer_->restoreAtlas(host_.rendererAtlasPages());
        if (state.stopped()) return {Status::failed, u"UI is stopped"};
        capabilities_ = renderer_->capabilities();
    } catch (StartupError& error) {
        prepareTeardown();
        releaseRenderer();
        return {Status::failed, std::move(error.failure.message)};
    }
    notificationPending_ = false;
    failure_.reset();
    state.rendererFailed(false);
    host_.resumeAfterRendererRebuild();
    return {};
}

void RendererRecovery::fail(const FrameError& error) {
    if (failure_) return;
    failure_ = error.failure;
    claim_.state().rendererFailed(true);
    session_.rendererFailed();
    for (auto code : error.codes) diagnostics_.push(frameDiagnostic(code));
    notificationPending_ = true;
}

void RendererRecovery::notifyAfterPaint(bool painting) {
    if (painting || !notificationPending_ || claim_.state().stopped()) return;
    notificationPending_ = false;
    if (!callback_) {
        host_.closeAfterRendererFailure();
        return;
    }
    // An inline rebuild clears the stored failure while the handler is using it.
    const auto failure = *failure_;
    claim_.state().callApplication(Stop{"onRendererFailed"}, std::array<bool*, 0>{}, [&] { callback_(failure); });
}
}
