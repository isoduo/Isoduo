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
bool TestProbe::readingSnapshot(const UiState& ui) { return ui.semanticInspecting_ && ui.operations_.depth_ == 0; }
}
