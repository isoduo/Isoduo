#pragma once
#include "isoduo/layout.hpp"
#include <functional>
namespace test {
// Deterministic text backend: ASCII is half an em wide, everything else one em, surrogate
// pairs advance once. Lets layout run without fonts. A bold run is a quarter wider.
struct FakeMeasure final : isoduo::TextMeasure {
    isoduo::TextRun measureText(std::u16string_view text, int pixels) override {
        isoduo::TextRun run;
        run.stops.push_back({0, 0.f});
        float x = 0;
        for (unsigned i = 0; i < text.size();) {
            bool pair = text[i] >= 0xd800 && text[i] <= 0xdbff && i + 1 < text.size();
            x += text[i] < 0x80 ? pixels * 0.5f : static_cast<float>(pixels);
            i += pair ? 2 : 1;
            run.stops.push_back({i, x});
        }
        run.width = x;
        return run;
    }
    isoduo::TextRun measureStyledText(std::u16string_view text, int pixels, isoduo::FontStyle style) override {
        auto run = measureText(text, pixels);
        if (!style.bold) return run;
        for (auto& stop : run.stops) stop.second *= 1.25f;
        run.width *= 1.25f;
        return run;
    }
    int measureLineHeight(int pixels) override { return pixels * 3 / 2; }
};
// The fake measure, calling application code of the test's before it answers.
struct CallingMeasure final : isoduo::TextMeasure {
    std::function<void()> call = [] {};
    FakeMeasure fake;
    isoduo::TextRun measureText(std::u16string_view text, int pixels) override { call(); return fake.measureText(text, pixels); }
    isoduo::TextRun measureStyledText(std::u16string_view text, int pixels, isoduo::FontStyle style) override {
        call();
        return fake.measureStyledText(text, pixels, style);
    }
    int measureLineHeight(int pixels) override { call(); return fake.measureLineHeight(pixels); }
};
}
