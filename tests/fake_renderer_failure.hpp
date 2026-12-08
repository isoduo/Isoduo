#pragma once
#include "diagnostic_queue.hpp"
#include "host_session.hpp"
#include "renderer_recovery.hpp"
namespace test {
// The host's side of renderer recovery. A frame failure asks nothing of it: the session does the cleanup.
struct IdleRendererHost final : isoduo::detail::RendererRecovery::Host {
    std::unique_ptr<isoduo::detail::Renderer> createRenderer() override { return {}; }
    std::vector<const isoduo::detail::AtlasPage*> rendererAtlasPages() const override { return {}; }
    void closeAfterRendererFailure() override {}
    void resumeAfterRendererRebuild() override {}
};
// Fails the renderer under a session the way a desktop host's failed frame does.
inline void failRenderer(isoduo::detail::HostClaim& claim, isoduo::detail::HostSession& session) {
    IdleRendererHost host;
    isoduo::detail::DiagnosticQueue diagnostics({}, &claim);
    isoduo::detail::RendererRecovery recovery(host, session, claim, diagnostics, nullptr);
    recovery.fail({{isoduo::RendererFailureKind::frameError, 0, u"Frame failed"}, {}});
}
}
