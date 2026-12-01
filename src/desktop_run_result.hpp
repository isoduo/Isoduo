#pragma once
#include "renderer.hpp"
#include <new>

namespace isoduo::detail {
inline RunResult stoppedRunResult(const StopReason& reason, RendererTestHooks* hooks) noexcept {
    try {
        if (hooks && hooks->internalErrorOnce == RendererTestHooks::InternalErrorSite::stopResultCopy) {
            hooks->internalErrorOnce.reset();
            throw std::bad_alloc{};
        }
        return {Status::failed, {}, {}, reason};
    } catch (...) {
        // The Ui still owns the exact reason. Empty strings and moving this result need no allocation.
        return {Status::failed, {}, {}, StopReason{reason.kind, {}, {}}};
    }
}
}
