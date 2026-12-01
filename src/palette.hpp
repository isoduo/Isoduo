#pragma once
#include "isoduo/appearance.hpp"

namespace isoduo::detail {
std::vector<ContrastFailure> paletteContrastFailures(const Palette& palette);
}
