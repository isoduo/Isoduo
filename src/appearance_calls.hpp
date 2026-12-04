#pragma once
#include "isoduo/appearance.hpp"

namespace isoduo::detail {
class UiState;
void stopApplicationCallback(const UiState& ui, const char* where) noexcept;

inline bool isBuiltinAppearance(const Appearance& appearance) noexcept {
    for (auto entry = builtinAppearances; entry; entry = entry->next)
        if (&entry->appearance == &appearance) return true;
    return false;
}

class AppearanceCalls {
public:
    AppearanceCalls(const Appearance& appearance, const UiState& ui) noexcept : appearance_(appearance), ui_(ui) {}

    std::string_view name() const { return call("Appearance::name", [&] { return appearance_.onName(); }); }
    bool supports(const ThemeVariant& variant) const {
        return call("Appearance::supports", [&] { return appearance_.onSupports(variant); });
    }
    Palette palette(const ThemeVariant& variant) const {
        return call("Appearance::palette", [&] { return appearance_.onPalette(variant); });
    }
    int radius() const { return call("Appearance::radius", [&] { return appearance_.onRadius(); }); }
    TextFieldLayout arrangeTextField(int width, const TextFieldHeights& text, float scale, Density density) const {
        return call("Appearance::arrangeTextField", [&] { return appearance_.onArrangeTextField(width, text, scale, density); });
    }
    int buttonHeight(int lineHeight, float scale, Density density) const {
        return call("Appearance::buttonHeight", [&] { return appearance_.onButtonHeight(lineHeight, scale, density); });
    }
    int buttonPadding(float scale, Density density) const {
        return call("Appearance::buttonPadding", [&] { return appearance_.onButtonPadding(scale, density); });
    }
    const ComponentPresentation& componentPresentation() const {
        auto* presentation = call("Appearance::componentPresentation", [&] { return appearance_.onComponentPresentation(); });
        return Appearance::presentationOrDefault(presentation);
    }
    ComponentPresentation componentPresentation(Density density) const {
        auto presentation = call("Appearance::componentPresentation", [&] { return appearance_.onComponentPresentation(density); });
        if (presentation) return std::move(*presentation);
        // Default wording and the copy belong to the framework and can themselves allocate.
        return Appearance::presentationAtDensity(componentPresentation(), density);
    }
private:
    template<class Body> std::invoke_result_t<Body&> call(const char* where, Body&& body) const {
        try { return body(); }
        catch (...) {
            if (!isBuiltinAppearance(appearance_)) stopApplicationCallback(ui_, where);
            throw;
        }
    }
    const Appearance& appearance_;
    const UiState& ui_;
};
}
