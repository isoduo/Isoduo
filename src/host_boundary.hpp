#pragma once
// Turns a failing cleanup that follows a stop into std::terminate, for both desktop hosts (ADR 0022). A handler that
// terminates only under a condition, such as RendererRecovery::prepareTeardownOrStop, stays beside its own state.
#include <exception>

namespace isoduo::detail {
// Runs the cleanup that follows a stop: reporting it, closing the window, releasing the host. A framework error that
// strikes here leaves no state that can be trusted, so the program ends. The function is noexcept, but
// bugprone-exception-escape only accepts that with the handler written out.
template <class Cleanup>
void terminateIfThrows(Cleanup&& cleanup) noexcept {
    try {
        cleanup();
    } catch (...) {
        std::terminate();
    }
}
}
