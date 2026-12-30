#include "layout_measure.hpp"
#include "core_internal.hpp"

namespace isoduo::detail {
namespace {
void requireActiveDrawing(const UiState* ui) {
    if (ui && ui->drawing() && ui->stopped())
        throw std::logic_error("Text measurement interrupted by UI stop");
}
}

TextRun LayoutMeasure::measure(std::u16string_view text, int pixels) {
    return invoke("TextMeasure::measure", [&] { return measure_.measureText(text, pixels); });
}
TextRun LayoutMeasure::measure(std::u16string_view text, int pixels, FontStyle style) {
    auto run = invoke("TextMeasure::measure", [&] { return measure_.measureStyledText(text, pixels, style); });
    requireActiveDrawing(ui_);
    return run;
}
TextRun LayoutMeasure::measureApart(std::u16string_view text, int pixels, FontStyle style) {
    return invoke("TextMeasure::measureApart", [&] { return measure_.measureTextApart(text, pixels, style); });
}
int LayoutMeasure::lineHeight(int pixels) {
    const int height = invoke("TextMeasure::lineHeight", [&] { return measure_.measureLineHeight(pixels); });
    requireActiveDrawing(ui_);
    return height;
}
}
