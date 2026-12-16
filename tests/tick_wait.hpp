#pragma once
#include <cstdint>

// Calls `wait` with the milliseconds left until `clock` reaches `end`. Each turn reads the clock once: after a second
// read past `end`, the unsigned difference would wrap to a wait of weeks that only a new message ends.
template <class Clock, class Wait>
void waitUntil(std::uint64_t end, Clock&& clock, Wait&& wait) {
    for (std::uint64_t now = clock(); now < end; now = clock()) wait(static_cast<std::uint32_t>(end - now));
}
