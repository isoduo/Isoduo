#pragma once
#include "../field_connection.hpp"

namespace isoduo::detail {
template <> inline constexpr bool keepsDraft<ListHandle> = false;
template <> struct FieldPolicy<ListHandle> {
    static constexpr std::string_view readSite = "ListHandle::source: read";
    static constexpr std::string_view sourceConnection = "ListHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = optionSourceRefusal;
    std::vector<OptionItem> items{};  // the list's items
};
// The connection's sourceValue is the selection the source last notified; reads that need the live one ask again.
using ListConnection = FieldConnection<std::optional<OptionValue>, ListHandle>;
template <> struct FieldKind<ListHandle> { using Connection = ListConnection; };
}
