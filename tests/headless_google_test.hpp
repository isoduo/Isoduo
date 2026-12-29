#pragma once

#include "check.hpp"

#include <gtest/gtest.h>

namespace test {
class HeadlessCase : public testing::Test {
public:
    HeadlessCase(void (*body)(), std::function<void()> setup) : body_(body), setup_(std::move(setup)) {}

private:
    void TestBody() override {
        checks = 0;
        if (setup_) setup_();
        if (!IsSkipped()) body_();
    }

    void (*body_)();
    std::function<void()> setup_;
};

inline std::string headlessCaseName(std::string_view title) {
    std::string name;
    bool separator = false;
    for (const char ch : title) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
            if (separator && !name.empty()) name += '_';
            name += ch;
            separator = false;
        } else {
            separator = true;
        }
    }
    return name;
}

template<std::size_t N>
void registerHeadlessCases(const char* suite, const Case (&cases)[N], std::function<void()> setup = {}) {
    for (const auto& entry : cases) {
        const auto name = headlessCaseName(entry.name);
        testing::RegisterTest(suite, name.c_str(), nullptr, entry.name, __FILE__, __LINE__,
            [body = entry.body, setup]() -> HeadlessCase* { return new HeadlessCase(body, setup); });
    }
}

inline int runHeadless(int argc, char** argv) {
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
}
