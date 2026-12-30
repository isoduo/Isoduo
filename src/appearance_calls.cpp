#include "appearance_calls.hpp"
#include "core_internal.hpp"

namespace isoduo::detail {
template<class Body> std::invoke_result_t<Body&> AppearanceCalls::call(const char* where, Body&& body) const {
    // A paint override can request several appearance values for the same placement.
    // Its adapter drops the abandoned paint, and later requests must skip application code.
    if (painted_ && (ui_.stopped() || ui_.retiredComponent(painted_->component))) return {};
    if (isBuiltinAppearance(appearance_)) return body();
    if (ui_.stopped()) throw std::logic_error("Appearance on a stopped UI");
    return *ui_.callApplication(StopAndRethrow{where}, std::array<bool*, 0>{}, body);
}
std::string_view AppearanceCalls::name() const { return call("Appearance::name", [&] { return appearance_.onName(); }); }
bool AppearanceCalls::supports(const ThemeVariant& variant) const {
    return call("Appearance::supports", [&] { return appearance_.onSupports(variant); });
}
Palette AppearanceCalls::palette(const ThemeVariant& variant) const {
    return call("Appearance::palette", [&] { return appearance_.onPalette(variant); });
}
int AppearanceCalls::radius() const { return call("Appearance::radius", [&] { return appearance_.onRadius(); }); }
TextFieldLayout AppearanceCalls::arrangeTextField(int width, const TextFieldHeights& text, float scale, Density density) const {
    return call("Appearance::arrangeTextField", [&] { return appearance_.onArrangeTextField(width, text, scale, density); });
}
int AppearanceCalls::buttonHeight(int lineHeight, float scale, Density density) const {
    return call("Appearance::buttonHeight", [&] { return appearance_.onButtonHeight(lineHeight, scale, density); });
}
int AppearanceCalls::buttonPadding(float scale, Density density) const {
    return call("Appearance::buttonPadding", [&] { return appearance_.onButtonPadding(scale, density); });
}
const ComponentPresentation& AppearanceCalls::componentPresentation() const {
    auto* presentation = call("Appearance::componentPresentation", [&] { return appearance_.onComponentPresentation(); });
    return Appearance::presentationOrDefault(presentation);
}
ComponentPresentation AppearanceCalls::componentPresentation(Density density) const {
    auto presentation = call("Appearance::componentPresentation", [&] { return appearance_.onComponentPresentation(density); });
    if (presentation) return std::move(*presentation);
    // Default wording and the copy belong to the framework and can themselves allocate.
    return Appearance::presentationAtDensity(componentPresentation(), density);
}
}
