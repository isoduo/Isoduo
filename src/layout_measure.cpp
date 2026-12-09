#include "layout_measure.hpp"
#include "core_internal.hpp"

namespace isoduo::detail {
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
