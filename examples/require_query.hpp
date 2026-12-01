#pragma once
#include "isoduo/core.hpp"
#include <stdexcept>

namespace example {
// The executable's error handler reports failed setup and exits.
template<class T> const T& requireValue(const isoduo::Query<T>& query) {
    if (const auto* value = query.get()) return *value;
    throw std::runtime_error("Isoduo operation failed");
}
template<class T> T requireValue(isoduo::Query<T>&& query) {
    if (auto* value = query.get()) return std::move(*value);
    throw std::runtime_error("Isoduo operation failed");
}
inline auto createUi() { return requireValue(isoduo::Ui::create()); }
}
