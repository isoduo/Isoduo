#pragma once
// The arrangement itself, which layout.cpp implements and the public arrange (arrange.cpp) calls inside its operation.
#include "core_types.hpp"
#include <string_view>

namespace isoduo::detail {
Frame arrangeFrame(const layout::Node& root, Ui& ui, const Appearance& appearance, LayoutMeasure& measure,
                   int width, int height, float scale, ScrollState& scroll, std::string_view reveal);
}
