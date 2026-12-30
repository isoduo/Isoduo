// The wait loop of the native verification tool, run on a scripted millisecond clock.
#include "check.hpp"
#include <gtest/gtest.h>
#include "tick_wait.hpp"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace {
void deadlinePassesAfterTheCheck() {
    const std::uint64_t ticks[] = {984, 1016};  // the last reading repeats
    std::size_t reads = 0;
    std::vector<std::uint32_t> waits;
    waitUntil(1000, [&] { return ticks[std::min<std::size_t>(reads++, 1)]; },
              [&](std::uint32_t milliseconds) { waits.push_back(milliseconds); });
    test::check(waits == std::vector<std::uint32_t>{16}, "One wait, for the 16 ms that were left when the clock was read");
}
}

TEST(tick_wait, the_deadline_passes_after_the_check) {
    deadlinePassesAfterTheCheck();
}
