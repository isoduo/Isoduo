#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace isoduo::detail {
inline constexpr std::string_view menuIdSuffix = "/menu";

inline std::string makeMenuNodeId(std::string_view target) {
    std::string id(target);
    id.append(menuIdSuffix);
    return id;
}

inline std::optional<std::string_view> menuOwnerId(std::string_view node) noexcept {
    if (node.size() <= menuIdSuffix.size() || !node.ends_with(menuIdSuffix)) return std::nullopt;
    return node.substr(0, node.size() - menuIdSuffix.size());
}
}
