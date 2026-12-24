#include "isoduo/appearance.hpp"
#include "text_field_adaptation.hpp"
#include <cmath>
namespace isoduo {
namespace {
constexpr std::string_view appearanceName = "Minimal Web";
// Label above an outlined box; description and error stacked below it.
class WebTextField final : public detail::TextFieldAdaptation {
public:
    TextFieldLayout arrange(int width, const TextFieldHeights& text, float scale, Density density) const override {
        bool compact = density == Density::compact;
        auto d = [&](int v) { return static_cast<int>(std::lround(v * scale)); };
        TextFieldLayout f;
        int y = 0;
        f.label = {0, y, width, text.label};
        y += text.label + (text.label ? d(compact ? 4 : 6) : 0);
        f.surface = {0, y, width, text.editor + d(compact ? 10 : 20)};
        f.editor = {d(12), y + d(compact ? 5 : 10), width - d(24), text.editor};
        y += f.surface.h;
        if (text.description) { y += d(compact ? 4 : 6); f.description = {0, y, width, text.description}; y += text.description; }
        if (text.error) { y += d(compact ? 4 : 6); f.error = {0, y, width, text.error}; y += text.error; }
        f.height = y;
        return f;
    }
};
const WebTextField& textField() { static const WebTextField adaptation; return adaptation; }
class Web final : public Appearance {
    std::string_view onName() const override { return appearanceName; }
    Palette onPalette() const override {
        return {{245,247,250},{255,255,255},{255,255,255},{24,33,48},{91,105,126},
                {211,218,228},{118,128,145},{30,79,187},{255,255,255},{200,220,255},{172,37,49},{0,0,0},110,{0,0,0},15};
    }
    bool onSupports(const ThemeVariant& variant) const override { return variant.name == "light" || variant.name == "dark"; }
    Palette onPalette(const ThemeVariant& variant) const override {
        if (variant.name == "dark") return {{16,19,25},{24,28,36},{30,35,45},{231,235,241},{156,166,182},
                {66,75,92},{128,138,156},{122,166,255},{12,22,44},{44,72,128},{255,128,128},{0,0,0},160,{255,255,255},20};
        return onPalette();
    }
    int onRadius() const override { return 6; }
    // The framework arranges the text field through its adaptation; the public hook answers the same for who asks it.
    TextFieldLayout onArrangeTextField(int width, const TextFieldHeights& text, float scale) const override { return onArrangeTextField(width, text, scale, Density::standard); }
    TextFieldLayout onArrangeTextField(int width, const TextFieldHeights& text, float scale, Density density) const override {
        return textField().arrange(width, text, scale, density);
    }
    int onButtonHeight(int lineHeight, float scale) const override { return lineHeight + static_cast<int>(std::lround(16 * scale)); }
    int onButtonPadding(float scale) const override { return static_cast<int>(std::lround(16 * scale)); }
    int onButtonHeight(int lineHeight, float scale, Density density) const override { return lineHeight + static_cast<int>(std::lround((density == Density::compact ? 8 : 16) * scale)); }
    int onButtonPadding(float scale, Density density) const override { return static_cast<int>(std::lround((density == Density::compact ? 12 : 16) * scale)); }
};
}
const Appearance& webAppearance() { static Web skin; return skin; }
namespace {
const detail::BuiltinAppearanceRegistration registered(webAppearance(), appearanceName);
const detail::BuiltinAdaptationRegistration adaptedTextField(webAppearance(), textField());
}
}
