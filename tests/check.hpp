#pragma once
// Minimal case runner shared by the behavior suites; no third-party test framework.
#include "isoduo/layout.hpp"
#include <exception>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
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

inline std::function<void()> ignoreNotifications(std::function<void()>) { return [] {}; }
inline int checks = 0;
inline void check(bool condition, const char* expectation) {
    ++checks;
    if (!condition) throw std::runtime_error(expectation);
}
struct Case { const char* name; void (*body)(); };
template <std::size_t N>
int run(const char* suite, const Case (&cases)[N]) {
    int failures = 0;
    for (const auto& c : cases) {
        try { c.body(); std::cout << "PASS " << c.name << '\n'; }
        catch (const std::exception& e) { ++failures; std::cout << "FAIL " << c.name << ": " << e.what() << '\n'; }
    }
    std::cout << suite << ": " << N - failures << '/' << N << " cases, " << checks << " checks\n";
    return failures ? 1 : 0;
}
}
