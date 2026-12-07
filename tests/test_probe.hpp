#pragma once
#include "core_internal.hpp"
#include <vector>

namespace isoduo::detail {
// Test-only entry points into the UI environment. UiState befriends this type and nothing else of it is in the
// library: the definitions live in the isoduo_test_probe static library, built only with tests and never installed.
struct TestProbe {
    // Controls supplied as data after construction: registered exactly as the UiState constructor registers them.
    static void seedTestControls(UiState& ui, std::vector<Component> controls);
};
}
