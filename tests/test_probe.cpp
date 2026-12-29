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
Result TestProbe::callDuringBorrow(UiState& ui, CallbackPolicy policy, int& entries) {
    return publicBoundary(&ui, [&]() -> Result {
        const auto identity = ui.identityOf(*ui.find("run"));
        const auto call = [&] { ++entries; };
        const std::array<bool*, 0> flags{};
        if (policy == CallbackPolicy::contain)
            return ui.withComponentRead(identity, "TestProbe::callDuringBorrow", [&](const Component&) -> Result {
                if (ui.callApplication(Contain{}, flags, call)) return {};
                return {Status::failed, {}};
            });
        return ui.withComponentWrite(identity, "TestProbe::callDuringBorrow", [&](Component&) -> Result {
            const bool answered = policy == CallbackPolicy::stop
                ? bool(ui.callApplication(Stop{"borrowed command"}, flags, call))
                : bool(ui.callApplication(StopAndRethrow{"borrowed appearance"}, flags, call));
            return answered ? Result{} : Result{Status::failed, {}};
        });
    }, "TestProbe::callDuringBorrow");
}
bool TestProbe::readingSnapshot(const UiState& ui) { return ui.semanticInspecting_ && ui.operations_.depth_ == 0; }
}
