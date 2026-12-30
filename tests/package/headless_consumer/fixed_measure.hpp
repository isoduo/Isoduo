#pragma once
#include <isoduo/layout.hpp>

// A deterministic text backend for headless fixtures. Every UTF-16 unit advances by
// the given pixels, or by half the text size when none are given.
class FixedMeasure final : public isoduo::TextMeasure {
public:
    explicit FixedMeasure(float advance = 0) : advance_(advance) {}
    isoduo::TextRun measureText(std::u16string_view text, int pixels) override {
        const float width = advance_ > 0 ? advance_ : static_cast<float>(pixels) / 2;
        isoduo::TextRun run;
        for (unsigned offset = 0; offset <= text.size(); ++offset)
            run.stops.emplace_back(offset, static_cast<float>(offset) * width);
        run.width = run.stops.back().second;
        return run;
    }
    int measureLineHeight(int pixels) override { return pixels; }

private:
    float advance_;
};
