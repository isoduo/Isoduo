#pragma once
#include "../field_connection.hpp"

namespace isoduo::detail {
template <> struct FieldPolicy<SliderHandle> {
    static constexpr std::string_view readSite = "numericSourceChanged: read";
    static constexpr std::string_view sourceConnection = "SliderHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = u"A numeric source requires read and subscribe";
    static constexpr std::string_view initialReadSite = "connectSource: slider read";  // connectSliderSource
    SliderRange range{};
    std::u16string_view refusal(int value) const;  // outside the range or off its steps
};
using SliderConnection = FieldConnection<int, SliderHandle>;
template <> struct FieldKind<SliderHandle> { using Connection = SliderConnection; };
}
