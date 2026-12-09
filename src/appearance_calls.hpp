#pragma once
#include "isoduo/appearance.hpp"

namespace isoduo::detail {
class UiState;

inline bool isBuiltinAppearance(const Appearance& appearance) noexcept {
    for (auto entry = builtinAppearances; entry; entry = entry->next)
        if (&entry->appearance == &appearance) return true;
    return false;
}

class AppearanceCalls {
public:
    AppearanceCalls(const Appearance& appearance, const UiState& ui) noexcept : appearance_(appearance), ui_(ui) {}

    std::string_view name() const;
    bool supports(const ThemeVariant& variant) const;
    Palette palette(const ThemeVariant& variant) const;
    int radius() const;
    TextFieldLayout arrangeTextField(int width, const TextFieldHeights& text, float scale, Density density) const;
    int buttonHeight(int lineHeight, float scale, Density density) const;
    int buttonPadding(float scale, Density density) const;
    const ComponentPresentation& componentPresentation() const;
    ComponentPresentation componentPresentation(Density density) const;
private:
    // Defined in core_internal.hpp, after UiState, and used only by appearance_calls.cpp.
    template<class Body> std::invoke_result_t<Body&> call(const char* where, Body&& body) const;
    const Appearance& appearance_;
    const UiState& ui_;
};
}
