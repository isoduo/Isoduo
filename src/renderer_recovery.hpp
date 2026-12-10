#pragma once
#include "renderer.hpp"

namespace isoduo::detail {
class DiagnosticQueue;
class HostClaim;
class HostSession;

class RendererRecovery {
public:
    class Host {
    public:
        virtual ~Host() = default;
        virtual std::unique_ptr<Renderer> createRenderer() = 0;
        virtual std::vector<const AtlasPage*> rendererAtlasPages() const = 0;
        virtual void closeAfterRendererFailure() = 0;
        virtual void resumeAfterRendererRebuild() = 0;
    };

    RendererRecovery(Host& host, HostSession& session, HostClaim& claim, DiagnosticQueue& diagnostics,
                     RendererTestHooks* hooks)
        : host_(host), session_(session), claim_(claim), diagnostics_(diagnostics), hooks_(hooks) {}

    void initialize();
    Result rebuild(bool painting);
    void fail(const FrameError&);
    void notifyAfterPaint(bool painting);

    Renderer* renderer() const { return renderer_.get(); }
    const RendererCapabilities& capabilities() const noexcept { return capabilities_; }
    const std::optional<RendererFailure>& failure() const { return failure_; }
    bool failed() const { return failure_.has_value(); }
    void onFailure(std::function<void(const RendererFailure&)> callback) { callback_ = std::move(callback); }
    bool hasFailureHandler() const { return bool(callback_); }
    void prepareTeardown();
    // prepareTeardown, with its failure recorded as an internal error that stops the UI environment. False means that
    // happened, and the caller reports the stop and releases. A failure after a stop has been recorded ends the program.
    bool prepareTeardownOrStop();
    void releaseRenderer();

private:
    Host& host_;
    HostSession& session_; // drops what was in flight when the renderer fails
    HostClaim& claim_;
    DiagnosticQueue& diagnostics_;
    RendererTestHooks* hooks_;
    std::unique_ptr<Renderer> renderer_;
    RendererCapabilities capabilities_;
    std::optional<RendererFailure> failure_;
    bool notificationPending_ = false;
    std::function<void(const RendererFailure&)> callback_;
};
}
