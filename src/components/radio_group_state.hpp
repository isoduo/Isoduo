#pragma once
#include "../field_connection.hpp"

namespace isoduo::detail {
template <> struct FieldPolicy<RadioGroupHandle> {
    static constexpr std::string_view readSite = "optionSourceChanged: read";
    static constexpr std::string_view sourceConnection = "RadioGroupHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = optionSourceRefusal;
    std::vector<OptionItem> items{};  // the radio group's items
};
using RadioConnection = FieldConnection<std::optional<OptionValue>, RadioGroupHandle>;
template <> struct FieldKind<RadioGroupHandle> { using Connection = RadioConnection; };
}
