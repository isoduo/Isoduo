#include "palette.hpp"
#include <algorithm>
#include <array>
#include <cmath>
namespace isoduo {
namespace {
struct ColorRole { std::string_view name; Color Palette::* member; };
// Every named color in Palette. A new Color field must be added here: the static_assert below
// fails until it is, so new palette colors are overridable without any other change.
constexpr std::array colorRoles{
    ColorRole{"background", &Palette::background}, ColorRole{"panel", &Palette::panel}, ColorRole{"surface", &Palette::surface},
    ColorRole{"text", &Palette::text}, ColorRole{"muted", &Palette::muted}, ColorRole{"border", &Palette::border}, ColorRole{"outline", &Palette::outline},
    ColorRole{"accent", &Palette::accent}, ColorRole{"on_accent", &Palette::onAccent}, ColorRole{"selection", &Palette::selection},
    ColorRole{"error", &Palette::error}, ColorRole{"scrim", &Palette::scrim}, ColorRole{"hover", &Palette::hover},
};
// "focus" is a role too, but its field is optional (empty = follows the accent), so it is handled by name beside this list.
constexpr std::string_view focusRole = "focus";
struct AlphaRole { std::string_view name; unsigned char Palette::* member; };
constexpr std::array alphaRoles{
    AlphaRole{"scrim_alpha", &Palette::scrimAlpha}, AlphaRole{"hover_alpha", &Palette::hoverAlpha},
};
static_assert(sizeof(Palette) == colorRoles.size() * sizeof(Color) + alphaRoles.size() * sizeof(unsigned char) + sizeof(std::optional<Color>),
              "Palette gained a field that palette_roles() does not list; add it to color_roles or alpha_roles in palette.cpp");

double linear(unsigned char channel) {
    double c = channel / 255.0;
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double luminance(Color c) { return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b); }
// What a surface looks like with the hover overlay laid over it (same integer blend as the painter).
Color hovered(const Palette& p, Color under) {
    auto mix = [&](unsigned char over, unsigned char below) { return static_cast<unsigned char>((over * p.hoverAlpha + below * (255 - p.hoverAlpha)) / 255); };
    return {mix(p.hover.r, under.r), mix(p.hover.g, under.g), mix(p.hover.b, under.b)};
}
}
std::span<const std::string_view> paletteRoles() noexcept {
    static constexpr auto names = [] {
        std::array<std::string_view, colorRoles.size() + 1 + alphaRoles.size()> roles;
        auto next = roles.begin();
        for (const auto& role : colorRoles) *next++ = role.name;
        *next++ = focusRole;
        for (const auto& role : alphaRoles) *next++ = role.name;
        return roles;
    }();
    return names;
}
std::optional<PaletteValue> paletteValue(const Palette& palette, std::string_view role) {
    for (const auto& entry : alphaRoles)
        if (entry.name == role) return PaletteValue{static_cast<int>(palette.*entry.member)};
    for (const auto& entry : colorRoles)
        if (entry.name == role) return PaletteValue{palette.*entry.member};
    if (role == focusRole) return PaletteValue{palette.focusColor()};
    return std::nullopt;
}
bool setPaletteValue(Palette& palette, std::string_view role, const PaletteValue& value) {
    for (const auto& entry : alphaRoles) {
        if (entry.name != role) continue;
        const int* alpha = std::get_if<int>(&value);
        if (!alpha || *alpha < 0 || *alpha > 255) return false;
        palette.*entry.member = static_cast<unsigned char>(*alpha);
        return true;
    }
    const Color* color = std::get_if<Color>(&value);
    if (!color) return false;
    for (const auto& entry : colorRoles)
        if (entry.name == role) { palette.*entry.member = *color; return true; }
    if (role == focusRole) { palette.focus = *color; return true; }
    return false;
}
double contrastRatio(Color a, Color b) {
    double x = luminance(a), y = luminance(b);
    if (x < y) std::swap(x, y);
    return (x + 0.05) / (y + 0.05);
}
Query<std::vector<ContrastFailure>> checkPaletteContrast(const Palette& palette) noexcept {
    try { return {Status::ok, {}, detail::paletteContrastFailures(palette)}; }
    catch (...) { return {Status::failed, {}, {}}; }
}
std::vector<ContrastFailure> detail::paletteContrastFailures(const Palette& p) {
    struct Pair { const char* name; Color foreground, background; double required; };
    const Pair pairs[] = {
        {"text/background", p.text, p.background, 4.5}, {"text/panel", p.text, p.panel, 4.5},
        {"text/surface", p.text, p.surface, 4.5}, {"text/selection", p.text, p.selection, 4.5},
        {"muted/surface", p.muted, p.surface, 4.5}, {"error/surface", p.error, p.surface, 4.5},
        {"on_accent/accent", p.onAccent, p.accent, 4.5}, {"accent/surface", p.accent, p.surface, 3.0},
        // The focus ring is drawn on the page, on panels and on surfaces (WCAG 1.4.11).
        {"focus/surface", p.focusColor(), p.surface, 3.0}, {"focus/background", p.focusColor(), p.background, 3.0}, {"focus/panel", p.focusColor(), p.panel, 3.0},
        {"outline/surface", p.outline, p.surface, 3.0}, {"outline/background", p.outline, p.background, 3.0}, {"outline/panel", p.outline, p.panel, 3.0},
        // Hover must not take an outline below 3:1 against the surface it is drawn on (WCAG 1.4.11).
        {"outline/hovered surface", p.outline, hovered(p, p.surface), 3.0}, {"outline/hovered background", p.outline, hovered(p, p.background), 3.0},
        {"outline/hovered panel", p.outline, hovered(p, p.panel), 3.0},
    };
    std::vector<ContrastFailure> failures;
    for (const auto& pair : pairs) {
        double ratio = contrastRatio(pair.foreground, pair.background);
        if (ratio < pair.required) failures.push_back({pair.name, ratio, pair.required});
    }
    return failures;
}
}
