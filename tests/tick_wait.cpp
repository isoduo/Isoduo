// The wait loop of the native verification tool, run on a scripted millisecond clock.
#include "check.hpp"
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

int main() {
    const test::Case cases[] = {{"the deadline passes after the check", deadlinePassesAfterTheCheck}};
    return test::run("tick_wait", cases);
}
