#pragma once
// Query and assertion helpers shared by behavior suites and standalone verifiers.
#include "isoduo/layout.hpp"
#include <exception>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace test {
template<class T> const T& requireValue(const isoduo::Query<T>& query) {
    if (const auto* value = query.get()) return *value;
    throw std::runtime_error("Expected a successful Isoduo query");
}
template<class T> T requireValue(isoduo::Query<T>&& query) {
    if (auto* value = query.get()) return std::move(*value);
    throw std::runtime_error("Expected a successful Isoduo query");
}
inline auto createUi() { return requireValue(isoduo::Ui::create()); }

inline const isoduo::Placement* hitAt(const isoduo::Frame& frame, int x, int y) {
    auto hit = frame.hit(x, y);
    return hit.status == isoduo::Status::notFound ? nullptr : requireValue(std::move(hit));
}

// A test program with its own main lists its cases for the case inventory without running its setup.
inline bool listsCasesOnly(int argc, char** argv) {
    return argc == 2 && std::string_view(argv[1]) == "--gtest_list_tests";
}
inline std::function<void()> ignoreNotifications(std::function<void()>) { return [] {}; }
inline void check(bool condition, const char* expectation) {
    if (!condition) throw std::runtime_error(expectation);
}
}
