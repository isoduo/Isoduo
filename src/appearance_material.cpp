#include "isoduo/appearance.hpp"
#include "text_field_adaptation.hpp"
#include <cmath>
namespace isoduo {
namespace {
constexpr std::string_view appearanceName = "Material-inspired";
// Filled surface carrying the label inside, underline indicator, supporting text below.
class MaterialTextField final : public detail::TextFieldAdaptation {
public:
    TextFieldLayout arrange(int width, const TextFieldHeights& text, float scale, Density density) const override {
        bool compact = density == Density::compact;
        auto d = [&](int v) { return static_cast<int>(std::lround(v * scale)); };
        TextFieldLayout f;
        f.underline = true;
        int inner = d(14), y = d(compact ? 4 : 8);
        f.label = {inner, y, width - 2 * inner, text.label};
        y += text.label + (text.label ? d(compact ? 2 : 4) : 0);
        f.editor = {inner, y, width - 2 * inner, text.editor};
        y += text.editor + d(compact ? 6 : 10);
        f.surface = {0, 0, width, y};
        if (text.error) { y += d(compact ? 2 : 4); f.error = {inner, y, width - 2 * inner, text.error}; y += text.error; }
        if (text.description) { y += d(compact ? 2 : 4); f.description = {inner, y, width - 2 * inner, text.description}; y += text.description; }
        f.height = y;
        return f;
    }
};
const MaterialTextField& textField() { static const MaterialTextField adaptation; return adaptation; }
class Material final : public Appearance {
    std::string_view onName() const override { return appearanceName; }
    Palette onPalette() const override {
        return {{247,244,251},{255,251,255},{235,229,242},{35,30,44},{105,94,118},
                {202,193,213},{121,116,126},{105,74,153},{255,255,255},{221,205,249},{174,40,51},{0,0,0},110,{35,30,44},10};
    }
    bool onSupports(const ThemeVariant& variant) const override { return variant.name == "light" || variant.name == "dark"; }
    Palette onPalette(const ThemeVariant& variant) const override {
        if (variant.name == "dark") return {{20,18,24},{29,27,33},{43,40,49},{232,225,234},{202,196,208},
                {88,82,98},{147,143,153},{208,188,255},{56,30,114},{79,55,139},{242,184,181},{0,0,0},160,{232,225,234},20};
        return onPalette();
    }
    int onRadius() const override { return 16; }
    // The framework arranges the text field through its adaptation; the public hook answers the same for who asks it.
    TextFieldLayout onArrangeTextField(int width, const TextFieldHeights& text, float scale) const override { return onArrangeTextField(width, text, scale, Density::standard); }
    TextFieldLayout onArrangeTextField(int width, const TextFieldHeights& text, float scale, Density density) const override {
        return textField().arrange(width, text, scale, density);
    }
    int onButtonHeight(int lineHeight, float scale) const override { return lineHeight + static_cast<int>(std::lround(20 * scale)); }
    int onButtonPadding(float scale) const override { return static_cast<int>(std::lround(24 * scale)); }
    int onButtonHeight(int lineHeight, float scale, Density density) const override { return lineHeight + static_cast<int>(std::lround((density == Density::compact ? 10 : 20) * scale)); }
    int onButtonPadding(float scale, Density density) const override { return static_cast<int>(std::lround((density == Density::compact ? 16 : 24) * scale)); }
};
}
const Appearance& materialAppearance() { static Material skin; return skin; }
namespace {
const detail::BuiltinAppearanceRegistration registered(materialAppearance(), appearanceName);
const detail::BuiltinAdaptationRegistration adaptedTextField(materialAppearance(), textField());
}
}
