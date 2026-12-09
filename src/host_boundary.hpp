#pragma once
// The one place a desktop host turns a failing cleanup into std::terminate (ADR 0022).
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
