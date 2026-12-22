#pragma once
// Shared by the X11 and Wayland clipboard event tests: what a backend delivered to its ClipboardSink, the predicate
// both use for it, and a monotonic clock the test can move forward, so that transfer deadlines need no waiting.
// Include it from one translation unit of a program: it defines clock_gettime.
#include "check.hpp"
#include "linux_clipboard.hpp"
#include "utf.hpp"
#include <sys/syscall.h>
#include <atomic>
#include <ctime>
#include <unistd.h>

namespace test {
inline std::atomic<long> clockOffsetSeconds{0};
// std::chrono::steady_clock reads CLOCK_MONOTONIC through the definition below, so this moves ClipboardClock.
inline void advanceClock(std::chrono::seconds amount) { clockOffsetSeconds += static_cast<long>(amount.count()); }
inline void requireMovableClock() {
    const auto before = isoduo::detail::ClipboardClock::now();
    advanceClock(std::chrono::hours(1));
    check(isoduo::detail::ClipboardClock::now() - before >= std::chrono::hours(1), "The test can move the clock");
}

// The notifications in the order the sink received them.
using Deliveries = std::vector<isoduo::detail::ClipboardDelivery>;

inline void expectDelivery(const Deliveries& deliveries, std::size_t index, std::uint64_t request,
                           const isoduo::Result& result, std::u16string_view text, std::string_view rich,
                           const char* expectation) {
    check(deliveries.size() == index + 1, expectation);
    const auto& delivery = deliveries[index];
    const bool same = delivery.request == request && delivery.result.status == result.status &&
        delivery.result.message == result.message && delivery.data.text == text && delivery.data.rich == rich;
    if (!same)
        std::cout << "  request " << delivery.request << " status " << static_cast<int>(delivery.result.status)
                  << " message " << isoduo::detail::utf8FromUtf16(delivery.result.message) << " text units "
                  << delivery.data.text.size() << " rich bytes " << delivery.data.rich.size() << '\n';
    check(same, expectation);
}

// Text whose every line differs, so that a lost, repeated or reordered part changes it. Both forms are written from
// literals; neither is converted from the other by the code under test.
struct LargeText {
    std::u16string utf16;
    std::string utf8;
};
inline LargeText largeText(std::size_t bytes, char tag = 'a') {
    LargeText result;
    for (int line = 0; result.utf8.size() < bytes; ++line) {
        const auto number = std::to_string(line);
        result.utf8 += "繁體中文 é 🙂 " + number + tag + '\n';
        result.utf16 += u"繁體中文 é 🙂 ";
        result.utf16.append(number.begin(), number.end());
        result.utf16 += static_cast<char16_t>(tag);
        result.utf16 += u'\n';
    }
    return result;
}
inline std::string largeBytes(std::size_t size, unsigned seed = 0) {
    std::string result(size, '\0');
    for (std::size_t i = 0; i < size; ++i) result[i] = static_cast<char>((i * 31 + i / 251 + seed) & 0xff);
    return result;
}
}

extern "C" int clock_gettime(clockid_t id, timespec* result) noexcept {
    const auto status = static_cast<int>(syscall(SYS_clock_gettime, id, result));
    if (status == 0 && id == CLOCK_MONOTONIC) result->tv_sec += test::clockOffsetSeconds.load();
    return status;
}
