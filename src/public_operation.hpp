#pragma once
// The failure boundary of a public operation, for code that works through a narrow interface and so cannot see
// UiState's members (semantic_tree.cpp). UiState::publicOperation and UiState::publicBoundary are these same templates.
#include "core_types.hpp"
#include <exception>
#include <source_location>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>

namespace isoduo::detail {
// Three questions the boundary asks of a UiState, answered in core.cpp where it is complete. A null state answers no.
bool ownedByCallingThread(const UiState* state) noexcept;
bool stoppedByOwner(const UiState* state) noexcept;
// Records an internal failure: the UI environment stops and keeps `where` and the exception as its reason.
void stopAfterInternalError(UiState* state, std::string_view where, std::exception_ptr exception) noexcept;

// Runs `body` as one public operation. A stopped UI answers failed without running it; an exception escaping it stops
// the UI (`where` names the operation) and answers failed. R is the body's own return type.
template <class Body, class R = std::invoke_result_t<Body&>>
R publicBoundary(UiState* state, Body&& body, std::string_view where) {
    const bool owner = ownedByCallingThread(state);
    auto hasStopped = [&] { return owner && stoppedByOwner(state); };
    auto failed = []() -> R {
        if constexpr (requires(R result) { result.status = Status::failed; }) {
            R result{};
            result.status = Status::failed;
            return result;
        } else if constexpr (!std::is_void_v<R>) {
            return R{};
        }
    };
    if constexpr (!std::is_void_v<R>)
        if (hasStopped()) return failed();
    try {
        if constexpr (std::is_void_v<R>) {
            body();
        } else {
            auto result = body();
            if constexpr (requires { result.status; })
                if (hasStopped() && result.status != Status::failed) return failed();
            return result;
        }
    } catch (...) {
        if (owner) stopAfterInternalError(state, where, std::current_exception());
        return failed();
    }
}

// Return a default failure without allocating in the exception path. The operation's name in a stop reason is the name
// of the function that calls this.
template <class Body, class R = std::invoke_result_t<Body&>>
R publicOperation(UiState* state, Body&& body, std::source_location site = std::source_location::current()) {
    return publicBoundary(state, std::forward<Body>(body), site.function_name());
}
}
