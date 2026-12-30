#include "test_probe.hpp"
#include "component_type.hpp"
#include <stdexcept>
#include <utility>

namespace isoduo::detail {
void TestProbe::seedTestComponents(UiState& ui, std::vector<Component> components) {
    UiState::OperationScope operation(&ui);
    for (auto& component : components) {
        const auto& type = componentType(component.kind);
        if (component.id.empty() || ui.find(component.id)) throw std::invalid_argument("Component IDs must be nonempty and unique");
        const auto id = ui.addInstance(std::move(component));
        type.adopt(*ui.find(id));
    }
}
void TestProbe::injectFault(UiState& ui, FaultPoint point, void (*raise)()) {
    ui.injectedFault_ = UiState::InjectedFault{point, raise};
}
Result TestProbe::callDuringBorrow(UiState& ui, CallbackPolicy policy, int& entries, BorrowSite site) {
    return publicBoundary(&ui, [&]() -> Result {
        const auto identity = ui.identityOf(*ui.find("run"));
        constexpr auto named = "TestProbe::callDuringBorrow";
        const auto innerSite = site == BorrowSite::named ? std::string_view(named) : std::string_view{};
        const auto call = [&] { ++entries; };
        const std::array<bool*, 0> flags{};
        const auto invoke = [&]() -> Result {
            if (policy == CallbackPolicy::contain)
                return ui.withComponentRead(identity, innerSite, [&](const Component&) -> Result {
                    if (ui.callApplication(Contain{}, flags, call)) return {};
                    return {Status::failed, {}};
                });
            return ui.withComponentWrite(identity, innerSite, [&](Component&) -> Result {
                const bool answered = policy == CallbackPolicy::stop
                    ? bool(ui.callApplication(Stop{"borrowed command"}, flags, call))
                    : bool(ui.callApplication(StopAndRethrow{"borrowed appearance"}, flags, call));
                return answered ? Result{} : Result{Status::failed, {}};
            });
        };
        if (site == BorrowSite::nestedEmpty)
            return ui.withComponentRead(identity, named, [&](const Component&) -> Result { return invoke(); });
        return invoke();
    }, "TestProbe::callDuringBorrow");
}
bool TestProbe::readingSnapshot(const UiState& ui) { return ui.semanticInspecting_ && ui.operations_.depth_ == 0; }
}
