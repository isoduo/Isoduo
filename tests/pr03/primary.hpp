#pragma once
#include "isoduo/fonts.hpp"

namespace test {
inline bool primaryFamily(std::u16string_view family, bool listed, const isoduo::FontResolution& resolved) {
    return listed && resolved.requested == family && resolved.requestedAvailable && resolved.primary == family;
}
}
