#pragma once
// The wall of ADR 0024, checked by the compiler. Every component type module (src/components/<type>.cpp) ends with
// `#include "component_wall.hpp"`, which fails the build when that translation unit can see the complete UiState, that is
// when the module or a header it includes reaches core_internal.hpp (the only definition of UiState).
//
// The include graph is checked beside it (CTest include_boundary, tests/include_boundary.cmake), which also requires this
// include in every module file, so a module added later cannot skip the check.
//
// The second half keeps the Ui pointer of a handle on the foundation's side: a module makes a HandleRef from its handle
// (component_calls.hpp) and must not be able to read the pointer back out of it.
namespace isoduo::detail {
class UiState;
class HandleRef;

namespace wall {
// True when T is a complete type here: sizeof is ill-formed for an incomplete one, which makes the requirement false.
template <class T> inline constexpr bool complete = requires { sizeof(T); };
// True when code outside T's friends can name T's `ui` member.
template <class T> inline constexpr bool exposesUi = requires(T& value) { value.ui; };
}
static_assert(!wall::complete<UiState>,
              "A component module sees the complete UiState: it, or a header it includes, includes core_internal.hpp (ADR 0024)");
static_assert(!wall::exposesUi<HandleRef>, "A component module can read the UiState pointer out of a HandleRef (ADR 0024)");
}
