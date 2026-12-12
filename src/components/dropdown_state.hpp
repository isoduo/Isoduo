#pragma once
#include "../field_connection.hpp"

namespace isoduo::detail {
template <> struct FieldPolicy<DropdownHandle> {
    static constexpr std::string_view readSite = "dropdownSourceChanged: read";
    static constexpr std::string_view sourceConnection = "DropdownHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = optionSourceRefusal;
    std::vector<OptionItem> items{};  // the dropdown's items
    std::optional<OptionValue> shown(const std::optional<OptionValue>& value) const;  // empty unless an enabled item
};
using DropdownConnection = FieldConnection<std::optional<OptionValue>, DropdownHandle>;
template <> struct FieldKind<DropdownHandle> { using Connection = DropdownConnection; };
}
