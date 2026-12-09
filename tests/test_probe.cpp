#include "test_probe.hpp"
#include "component_type.hpp"
#include <stdexcept>
#include <utility>

namespace isoduo::detail {
void TestProbe::seedTestComponents(UiState& ui, std::vector<Component> components) {
    UiState::OperationScope operation(&ui);
    for (auto& component : components) {
        const auto& type = componentType(component.kind);
        if (component.id.empty() || ui.find(component.id)) throw std::invalid_argument("Control IDs must be nonempty and unique");
        ui.addInstance(std::move(component));
        type.adopt(ui, ui.controls_.back());
    }
}
void TestProbe::injectFault(UiState& ui, FaultPoint point, void (*raise)()) {
    ui.injectedFault_ = UiState::InjectedFault{point, raise};
}
}
