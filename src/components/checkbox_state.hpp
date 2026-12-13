#pragma once
#include "../field_connection.hpp"

namespace isoduo::detail {
template <> struct FieldPolicy<CheckboxHandle> {
    static constexpr std::string_view readSite = "boolSourceChanged: read";  // StopReason::where when read throws
    static constexpr std::string_view sourceConnection = "CheckboxHandle::connectSource";
    static constexpr std::u16string_view sourceRefusal = u"A boolean source requires read and subscribe";
};
using CheckboxConnection = FieldConnection<bool, CheckboxHandle>;
template <> struct FieldKind<CheckboxHandle> { using Connection = CheckboxConnection; };
}
