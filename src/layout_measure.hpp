#pragma once
// Text measurement as layout calls it: the application's TextMeasure behind the UI environment's failure rule (a throw
// stops the UI environment and reaches the public function). The member bodies are in layout_measure.cpp, where UiState
// is complete.
#include "core_types.hpp"
#include <string_view>
#include <type_traits>

namespace isoduo::detail {
class LayoutMeasure {
public:
    explicit LayoutMeasure(TextMeasure& measure, UiState* ui = nullptr) noexcept : measure_(measure), ui_(ui) {}
    TextRun measure(std::u16string_view text, int pixels);
    TextRun measure(std::u16string_view text, int pixels, FontStyle style);
    TextRun measureApart(std::u16string_view text, int pixels, FontStyle style);
    int lineHeight(int pixels);
private:
    // Defined in core_internal.hpp, after UiState, and used only by layout_measure.cpp.
    template<class Body> std::invoke_result_t<Body&> invoke(const char* where, Body&& body);
    TextMeasure& measure_;
    UiState* ui_;
};
std::vector<std::u16string> wrapStyled(LayoutMeasure&, std::u16string_view, int pixels, int width, FontStyle);
std::vector<WrappedLine> wrapMarked(LayoutMeasure&, std::u16string_view, int pixels, int width);
std::vector<TextFieldLine> wrapLines(LayoutMeasure&, std::u16string_view, int pixels, int width,
                                     const std::vector<StyleSpan>* spans = nullptr);
}
