#include "layout_panel.hpp"
#include "core_internal.hpp"

namespace isoduo::detail {
std::vector<std::pair<Id, LabelKind>> LayoutPanel::associatedLabels(std::string_view target) const {
    std::vector<std::pair<Id, LabelKind>> labels;
    ui_.readComponentsInOrder([&](const Component& component) {
        if (component.target == target && ui_.available(component.id, true).status != Status::notFound)
            labels.emplace_back(component.id, component.labelKind);
    });
    return labels;
}
const Component* LayoutPanel::find(std::string_view id) const { return ui_.find(id); }
std::optional<Id> LayoutPanel::layoutId(const ComponentHandle& handle) const { return ui_.layoutId(handle); }
ComponentHandle LayoutPanel::layoutHandle(std::string_view id) { return ui_.layoutHandle(id); }
bool LayoutPanel::retiredComponent(const ComponentHandle& handle) const { return ui_.retiredComponent(handle); }
Result LayoutPanel::available(std::string_view id, bool ignoreRendererFailure) const {
    return ui_.available(id, ignoreRendererFailure);
}
bool LayoutPanel::stopped() const { return ui_.stopped(); }
bool LayoutPanel::popupOpen(std::string_view id) const { return ui_.popupOpen(id); }
bool LayoutPanel::menuOpen() const { return ui_.menuOpen(); }
bool LayoutPanel::live(const ComponentHandle& handle) const {
    return !ui_.stopped() && !std::holds_alternative<std::monostate>(handle) && !ui_.retiredComponent(handle);
}
std::optional<ComponentSnapshot> LayoutPanel::describe(const Placement& placement) const {
    if (!live(placement.component)) return std::nullopt;
    auto snapshot = ui_.describe(placement.id);
    return live(placement.component) ? std::move(snapshot) : std::nullopt;
}
const PresentationSettings& LayoutPanel::presentation() const { return ui_.presentation(); }
const Id& LayoutPanel::focused() const { return ui_.focused(); }
std::optional<std::u16string> LayoutPanel::tooltipText(const Placement& source) const {
    if (!live(source.component)) return std::nullopt;
    if (const auto* text = ui_.tooltipText(source.id)) return *text;
    return std::nullopt;
}
std::optional<MenuView> LayoutPanel::menuView() const { return ui_.menuView(); }

ScrollState* LayoutPanel::menuScroll() { return ui_.menuScroll(); }
ScrollState* LayoutPanel::dialogScroll() { return ui_.dialogScroll(); }
bool LayoutPanel::menuReveal() { return ui_.menuReveal(); }
PopupParts LayoutPanel::popupAt(std::string_view id) { return ui_.popupAt(id); }
void LayoutPanel::closePopup() { ui_.closePopup(); }
ScrollState& LayoutPanel::lineScroll(const Id& id) { return ui_.lineScroll(id); }
ScrollState* LayoutPanel::sidewaysScroll(std::string_view id) { return ui_.sidewaysScroll(id); }
void LayoutPanel::setScrollableText(std::string id, ScrollState& state, int maximum, int lineHeight) {
    ui_.setScrollableText(std::move(id), state, maximum, lineHeight);
}

void LayoutPanel::bindFrameOwner(Frame& frame) noexcept { ui_.bindFrameOwner(frame); }
void LayoutPanel::frameVisibility(std::map<Id, bool, std::less<>> visibility) { ui_.frameVisibility(std::move(visibility)); }
void LayoutPanel::semanticFrame(const Frame& frame) { ui_.semanticFrame(frame); }
bool LayoutPanel::arrangeDrawing(const Placement& placement, const Appearance& appearance, float scale, LayoutMeasure& measure) {
    ui_.arrangeDrawing(placement, appearance, scale, measure);
    return !ui_.stopped();
}
void LayoutPanel::hoverRefresh(const Frame& frame) { ui_.hoverRefresh(frame); }
void LayoutPanel::sliderTrackRefresh(const Frame& frame) { ui_.sliderTrackRefresh(frame); }
}
