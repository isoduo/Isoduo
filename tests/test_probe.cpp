#include "test_probe.hpp"
#include "component_type.hpp"
#include <stdexcept>
#include <utility>

namespace isoduo::detail {
void TestProbe::seedTestControls(UiState& ui, std::vector<Component> controls) {
    UiState::OperationScope operation(&ui);
    for (auto& control : controls) {
        const auto& type = componentType(control.kind);
        if (control.id.empty() || ui.find(control.id)) throw std::invalid_argument("Control IDs must be nonempty and unique");
        ui.addInstance(std::move(control));
        type.adopt(ui, ui.controls_.back());
    }
}
void TestProbe::injectFault(UiState& ui, FaultPoint point, void (*raise)()) {
    ui.injectedFault_ = UiState::InjectedFault{point, raise};
}
}
