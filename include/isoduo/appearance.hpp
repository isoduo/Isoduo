#pragma once
#include "isoduo/presentation.hpp"
#include "isoduo/result.hpp"
#include <optional>
#include <span>
#include <string_view>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
namespace isoduo {
struct Color { unsigned char r, g, b; bool operator==(const Color&) const = default; };
struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    bool operator==(const Rect&) const = default;
};
inline Rect intersect(Rect a, Rect b) {
    int x = a.x > b.x ? a.x : b.x, y = a.y > b.y ? a.y : b.y;
    int right = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w, bottom = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    return {x, y, right > x ? right - x : 0, bottom > y ? bottom - y : 0};
}
// border: decorative lines and dividers (light). outline: the edge that identifies a component (text field box,
// checkbox, radio circle, slider track, scrollbar thumb, ...), >= 3:1 against surface, background and panel.
struct Palette {
    Color background, panel, surface, text, muted, border, outline, accent, onAccent, selection, error; Color scrim{0,0,0}; unsigned char scrimAlpha = 110;
    // Pointer hover: this color at hoverAlpha (0-255) is laid over the hovered component or item.
    // Fields left out of a custom palette keep a faint black overlay (6%).
    Color hover{0,0,0}; unsigned char hoverAlpha = 15;
    // The focus ring's color; >= 3:1 on background, panel and surface. Left empty it is the accent, whatever the accent is
    // when the palette is used (focusColor()): a palette that assigns `accent` after construction, or an accent override,
    // moves the ring with it. Setting `focus` pins the ring to its own color. Read the ring color through focusColor().
    std::optional<Color> focus;
    Color focusColor() const { return focus.value_or(accent); }
    bool operator==(const Palette&) const = default;
};
// Palette roles are addressed by name so an override list never needs a field list of its own:
// every named color in Palette, plus "scrimAlpha" and "hoverAlpha" (0-255, int values), is a role.
using PaletteValue = std::variant<Color, int>;
// The returned names have static storage duration.
std::span<const std::string_view> paletteRoles() noexcept;
std::optional<PaletteValue> paletteValue(const Palette& palette, std::string_view role);
// False (palette untouched) for an unknown role, a value of the wrong kind or an alpha role outside 0-255.
bool setPaletteValue(Palette& palette, std::string_view role, const PaletteValue& value);
// WCAG 2.x contrast ratio (1 to 21) between two sRGB colors.
double contrastRatio(Color a, Color b);
struct ContrastFailure { std::string pair; double ratio = 0, required = 0; };  // pair such as "text/surface"
// Pairs below their WCAG threshold: text on background, panel, surface and selection, muted and error
// on surface, onAccent on accent (4.5:1 each), accent on surface and outline on surface, background and
// panel (3:1 each). border is a decorative divider color and is not checked. Empty when the palette passes.
[[nodiscard]] Query<std::vector<ContrastFailure>> checkPaletteContrast(const Palette& palette) noexcept;
// One entry of Ui::setPaletteOverrides: appearance name as reported by Appearance::name(), one
// theme variant, one palette role, and the replacement value (Color, or int for "scrimAlpha").
struct PaletteOverride {
    std::string appearance;
    ThemeVariant variant;
    std::string role;
    PaletteValue value;
    bool operator==(const PaletteOverride&) const = default;
};
// Measured text blocks a text field must host. Heights are physical pixels from the text backend.
struct TextFieldHeights {
    int label = 0, description = 0, error = 0;  // wrapped block heights; 0 when absent
    int editor = 0;                            // one line of editable text
};
// Where an appearance puts a text field's role carriers. Rects are relative to the text field origin.
struct TextFieldLayout {
    Rect label, surface, editor, description, error;
    int height = 0;
    bool underline = false;
};
// Appearance-owned wording and DIP dimensions used by common component presentations.
struct ComponentPresentation {
    std::u16string readOnlySuffix = u" (read-only)";
    std::u16string disabledSuffix = u" (disabled)";
    std::u16string executingSuffix = u" (running)";
    std::u16string conflictSuffix = u" (source updated)";
    std::u16string noSelection = u"No selection";
    std::u16string noItems = u"No items";
    std::u16string noOptions = u"No options available";
    std::u16string selectedMarker = u"\u2713 ", unselectedMarker = u"  ";
    std::u16string invalidTabMarker = u"! ", disabledTabMarker = u"[-] ", dropdownMarker = u"\u25be";
    int thin = 1, inset = 2, focus = 3, gapSmall = 4, gap = 8, sliderPad = 10;
    int rowPadding = 12, indicator = 14, bodySpacing = 16, sliderHeight = 18;
    int dropdownMarkerSpace = 20, checkboxExtra = 24, radioLabelOffset = 26;
};
// Visual structure only: an appearance arranges role carriers and colors. Applications
// implement the protected hooks. Direct callers use the checked queries.
namespace detail { class AppearanceCalls; }
class Appearance {
public:
    virtual ~Appearance() = default;
    [[nodiscard]] Query<std::string> name() const noexcept {
        return query([&] { return std::string(onName()); });
    }
    [[nodiscard]] Query<Palette> palette() const noexcept { return query([&] { return onPalette(); }); }
    [[nodiscard]] Query<bool> supports(const ThemeVariant& variant) const noexcept {
        return query([&] { return onSupports(variant); });
    }
    [[nodiscard]] Query<Palette> palette(const ThemeVariant& variant) const noexcept {
        return query([&] { return onPalette(variant); });
    }
    [[nodiscard]] Query<int> radius() const noexcept { return query([&] { return onRadius(); }); }
    [[nodiscard]] Query<TextFieldLayout> arrangeTextField(int width, const TextFieldHeights& text, float scale) const noexcept {
        return query([&] { return onArrangeTextField(width, text, scale); });
    }
    [[nodiscard]] Query<TextFieldLayout> arrangeTextField(int width, const TextFieldHeights& text, float scale, Density density) const noexcept {
        return query([&] { return onArrangeTextField(width, text, scale, density); });
    }
    [[nodiscard]] Query<int> buttonHeight(int lineHeight, float scale) const noexcept {
        return query([&] { return onButtonHeight(lineHeight, scale); });
    }
    [[nodiscard]] Query<int> buttonHeight(int lineHeight, float scale, Density density) const noexcept {
        return query([&] { return onButtonHeight(lineHeight, scale, density); });
    }
    [[nodiscard]] Query<int> buttonPadding(float scale) const noexcept {
        return query([&] { return onButtonPadding(scale); });
    }
    [[nodiscard]] Query<int> buttonPadding(float scale, Density density) const noexcept {
        return query([&] { return onButtonPadding(scale, density); });
    }
    [[nodiscard]] Query<ComponentPresentation> componentPresentation() const noexcept {
        return query([&] { return presentationOrDefault(onComponentPresentation()); });
    }
    [[nodiscard]] Query<ComponentPresentation> componentPresentation(Density density) const noexcept {
        return query([&] {
            if (auto value = onComponentPresentation(density)) return std::move(*value);
            return presentationAtDensity(presentationOrDefault(onComponentPresentation()), density);
        });
    }
    [[nodiscard]] Query<int> textSize() const noexcept { return query([&] { return onTextSize(); }); }
protected:
    // The name's storage is owned by the appearance, or has static storage duration.
    virtual std::string_view onName() const = 0;
    virtual Palette onPalette() const = 0;
    virtual bool onSupports(const ThemeVariant& variant) const { return variant.name == "light"; }
    virtual Palette onPalette(const ThemeVariant&) const { return onPalette(); }
    virtual int onRadius() const = 0;
    // The scale converts DIP spacing to physical pixels. Labels and errors retain
    // their association with the text field in every arrangement.
    virtual TextFieldLayout onArrangeTextField(int width, const TextFieldHeights& text, float scale) const = 0;
    virtual TextFieldLayout onArrangeTextField(int width, const TextFieldHeights& text, float scale, Density) const {
        return onArrangeTextField(width, text, scale);
    }
    virtual int onButtonHeight(int lineHeight, float scale) const = 0;
    virtual int onButtonHeight(int lineHeight, float scale, Density) const { return onButtonHeight(lineHeight, scale); }
    virtual int onButtonPadding(float scale) const = 0;
    virtual int onButtonPadding(float scale, Density) const { return onButtonPadding(scale); }
    // A nonnull pointer refers to wording and dimensions owned by the appearance or with static storage.
    // A null pointer selects the framework defaults.
    virtual const ComponentPresentation* onComponentPresentation() const { return nullptr; }
    // An absent density-specific presentation applies the framework's density adjustments to the base presentation.
    virtual std::optional<ComponentPresentation> onComponentPresentation(Density) const { return std::nullopt; }
    virtual int onTextSize() const { return 16; }  // body text in DIP
private:
    friend class detail::AppearanceCalls;
    template<class Read> static auto query(Read&& read) noexcept -> Query<std::invoke_result_t<Read&>> {
        try { return {Status::ok, {}, read()}; }
        catch (...) { return {Status::failed, {}, {}}; }
    }
    static const ComponentPresentation& presentationOrDefault(const ComponentPresentation* presentation) {
        if (presentation) return *presentation;
        static const ComponentPresentation defaults;
        return defaults;
    }
    static ComponentPresentation presentationAtDensity(ComponentPresentation presentation, Density density) {
        if (density == Density::compact) {
            presentation.gap = 4; presentation.gapSmall = 2; presentation.rowPadding = 6;
            presentation.bodySpacing = 8; presentation.sliderPad = 6;
        }
        return presentation;
    }
};
const Appearance& webAppearance();
const Appearance& materialAppearance();
namespace detail {
// Each linked built-in contributes a static registration. Registration allocates no storage.
struct BuiltinAppearanceRegistration;
inline const BuiltinAppearanceRegistration* builtinAppearances = nullptr;
struct BuiltinAppearanceRegistration {
    BuiltinAppearanceRegistration(const Appearance& appearance, std::string_view name) noexcept
        : appearance(appearance), name(name), next(builtinAppearances) { builtinAppearances = this; }
    const Appearance& appearance;
    std::string_view name;
    const BuiltinAppearanceRegistration* next;
};
}
// The built-in appearance with this name, when its module is linked.
inline const Appearance* builtinAppearance(std::string_view name) noexcept {
    for (auto entry = detail::builtinAppearances; entry; entry = entry->next)
        if (entry->name == name) return &entry->appearance;
    return nullptr;
}
}
