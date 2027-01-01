#pragma once
#include "core_internal.hpp"
#include <vector>

namespace isoduo::detail {
// Test-only entry points into the UI environment. UiState befriends this type and nothing else of it is in the
// library: the definitions live in the isoduo_test_probe static library, built only with tests and never installed.
struct TestProbe {
    // Components supplied as data after construction: registered exactly as the UiState constructor registers them.
    static void seedTestComponents(UiState& ui, std::vector<Component> components);
    // Arms the UI environment's one fault: the next time its code reaches `point`, `raise` runs there, once.
    // Arming again replaces a fault that has not run.
    static void injectFault(UiState& ui, FaultPoint point, void (*raise)());
    // Whether a semantic snapshot is reading the components while no operation runs.
    static bool readingSnapshot(const UiState& ui);
    enum class CallbackPolicy { contain, stop, stopAndRethrow };
    enum class BorrowSite { named, empty, nestedEmpty };
    static Result callDuringBorrow(UiState& ui, CallbackPolicy policy, int& entries, BorrowSite site = BorrowSite::named);
};
}
