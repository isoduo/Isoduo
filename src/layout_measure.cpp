#include "layout_measure.hpp"
#include "core_internal.hpp"

namespace isoduo::detail {
template<class Body> std::invoke_result_t<Body&> LayoutMeasure::invoke(const char* where, Body&& body) {
    if (!ui_) return body();
    if (ui_->stopped()) throw std::logic_error("Measurement on a stopped UI");
    if (measure_.framework_) return body();
    auto result = ui_->callApplication(StopAndRethrow{where}, std::array<bool*, 0>{}, body);
    if (ui_->stopped()) throw std::logic_error("UI stopped during measurement");
    return std::move(*result);
}
TextRun LayoutMeasure::measure(std::u16string_view text, int pixels) {
    return invoke("TextMeasure::measure", [&] { return measure_.measureText(text, pixels); });
}
TextRun LayoutMeasure::measure(std::u16string_view text, int pixels, FontStyle style) {
    return invoke("TextMeasure::measure", [&] { return measure_.measureStyledText(text, pixels, style); });
}
TextRun LayoutMeasure::measureApart(std::u16string_view text, int pixels, FontStyle style) {
    return invoke("TextMeasure::measureApart", [&] { return measure_.measureTextApart(text, pixels, style); });
}
int LayoutMeasure::lineHeight(int pixels) {
    return invoke("TextMeasure::lineHeight", [&] { return measure_.measureLineHeight(pixels); });
}
}
