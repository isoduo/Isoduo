#pragma once
// The layout interface: what the layout engine (layout.cpp) may ask of the UI environment. It is a panel over a UiState
// that holds nothing else and forwards each call once (layout_panel.cpp), so code that includes only this header reaches
// no other member. Layout writes as well as reads: scroll positions, popup and menu state, visibility and the semantic
// frame are written back once a frame is placed. Each function is documented where UiState declares it
// (core_internal.hpp).
#include "core_types.hpp"
#include "component_type.hpp"
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace isoduo::detail {
class LayoutPanel {
public:
    LayoutPanel(UiState& ui) : ui_(ui) {}

    // Lookups.
    std::vector<std::pair<Id, LabelKind>> associatedLabels(std::string_view target) const;
    std::optional<ComponentLayout> componentLayout(const ComponentHandle& handle, const Appearance& appearance,
                                                    LayoutMeasure& measure, Placement& placement, int width,
                                                    float scale, bool settles);
    std::optional<Id> layoutId(const ComponentHandle& handle) const;
    ComponentHandle layoutHandle(std::string_view id);
    bool retiredComponent(const ComponentHandle& handle) const;
    Result available(std::string_view id, bool ignoreRendererFailure = false) const;
    bool live(const ComponentHandle& handle) const;
    bool stopped() const;
    bool popupOpen(std::string_view id) const;
    bool menuOpen() const;
    std::optional<ComponentSnapshot> describe(const Placement& placement) const;
    const PresentationSettings& presentation() const;
    Id focused() const;
    std::optional<std::u16string> tooltipText(const Placement& source) const;
    std::optional<MenuView> menuView() const;

    // Scroll and popup state that layout reads and keeps in step with the frame.
    ScrollState* menuScroll();
    ScrollState* dialogScroll();
    bool menuReveal();
    std::uint64_t popupRevision() const;
    std::optional<PopupParts> popupParts(const Placement& source);
    bool settlePopup(const Placement& source, std::uint64_t revision, const PopupParts& expected,
                     int offset, ScrollRegion* region);
    void closePopup();
    ScrollState& lineScroll(const Id& id);
    ScrollState* sidewaysScroll(std::string_view id);
    void setScrollableText(const ComponentHandle& handle, ScrollState& state, int maximum, int lineHeight);

    // What layout writes back once the frame is placed.
    void bindFrameOwner(Frame& frame) noexcept;
    void frameVisibility(std::map<Id, bool, std::less<>> visibility);
    void semanticFrame(const Frame& frame);
    bool arrangeDrawing(const Placement& placement, const Appearance& appearance, float scale, LayoutMeasure& measure);
    void hoverRefresh(const Frame& frame);
    void sliderTrackRefresh(const Frame& frame);

private:
    UiState& ui_;
};

// The arrangement itself, which layout.cpp implements and the public arrange (arrange.cpp) calls inside its operation.
Frame arrangeFrame(const layout::Node& root, UiState& ui, const Appearance& appearance, LayoutMeasure& measure,
                   int width, int height, float scale, ScrollState& scroll, std::string_view reveal);
}
