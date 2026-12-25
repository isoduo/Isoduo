#pragma once
// Shared by the X11 and Wayland clipboard event tests: the sample values, format names and outcomes, what a backend
// delivered to its ClipboardSink, the predicate both use for it, and a monotonic clock the test can move forward or
// stop. Each test's Session or Host holds a StoppedClock, so that transfer deadlines need no waiting and pass only when
// the test says so.
// Include it from one translation unit of a program: it defines clock_gettime.
#include "check.hpp"
#include "linux_clipboard.hpp"
#include "utf.hpp"
#include <sys/syscall.h>
#include <atomic>
#include <ctime>
#include <unistd.h>

// Written out here instead of taken from the backends, so that a renamed format or message fails the tests.
namespace test::sample {
inline const isoduo::Result ok{};
inline const isoduo::Result failed{isoduo::Status::failed, u"Clipboard transfer failed"};
inline const isoduo::Result noText{isoduo::Status::notSupported, u"Clipboard has no text"};

inline constexpr char x11Utf8Name[] = "UTF8_STRING";
inline constexpr char utf8MimeName[] = "text/plain;charset=utf-8";
inline constexpr char plainName[] = "text/plain";
inline constexpr char richName[] = "Isoduo.RichText.1";
inline constexpr char richMimeName[] = "application/x-isoduo-rich-text;version=1";
inline constexpr char legacyName[] = "LcarsUI.RichText.1";
inline constexpr char legacyMimeName[] = "application/x-lcarsui-rich-text;version=1";

inline constexpr char16_t text16[] = u"繁體中文 é 🙂\nIsoduo";
inline constexpr char text8[] = "繁體中文 é 🙂\nIsoduo";
inline const std::string richBytes = "{\"text\":\"繁體中文\",\"bold\":[0,4]}";

// Plain text bytes as an owner sends them, and what reading them must report.
struct TextRead {
    std::string_view bytes;
    isoduo::Result result;
    std::u16string_view text;
    const char* expectation;
};
inline const TextRead textReads[] = {
    {"cut \xc3\xa9", ok, u"cut é", "Text ending in a two-byte character is complete"},
    {"cut \xe7\xb9\x81", ok, u"cut 繁", "Text ending in a three-byte character is complete"},
    {"cut \xf0\x9f\x99\x82", ok, u"cut 🙂", "Text ending in a four-byte character is complete"},
    {"", ok, u"", "Empty text is complete"},
    {"cut \xc3", failed, u"", "A two-byte character cut after one byte fails"},
    {"cut \xe7", failed, u"", "A three-byte character cut after one byte fails"},
    {"cut \xe7\xb9", failed, u"", "A three-byte character cut after two bytes fails"},
    {"cut \xf0", failed, u"", "A four-byte character cut after one byte fails"},
    {"cut \xf0\x9f", failed, u"", "A four-byte character cut after two bytes fails"},
    {"cut \xf0\x9f\x99", failed, u"", "A four-byte character cut after three bytes fails"},
    {"\xe7\xb9", failed, u"", "Nothing but a cut character fails"},
    {"bad \xff byte", failed, u"", "An invalid byte in the middle fails"},
    {"cut \xe7\xb9 short", failed, u"", "A cut character in the middle fails"},
};
}

namespace test {
inline std::atomic<long> clockOffsetSeconds{0};
inline std::atomic<long long> clockStoppedAt{0};  // nanoseconds of the real monotonic clock; 0 while it runs
// std::chrono::steady_clock reads CLOCK_MONOTONIC through the definition below, so this moves ClipboardClock.
inline void advanceClock(std::chrono::seconds amount) { clockOffsetSeconds += static_cast<long>(amount.count()); }
inline void requireMovableClock() {
    const auto before = isoduo::detail::ClipboardClock::now();
    advanceClock(std::chrono::hours(1));
    check(isoduo::detail::ClipboardClock::now() - before >= std::chrono::hours(1), "The test can move the clock");
}
// While one lives, the monotonic clock moves only by advanceClock, however long the test takes.
class StoppedClock {
public:
    StoppedClock() {
        timespec now{};
        check(syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &now) == 0, "Read the clock to stop it");
        clockStoppedAt = now.tv_sec * 1'000'000'000LL + now.tv_nsec;
    }
    ~StoppedClock() { clockStoppedAt = 0; }
    StoppedClock(const StoppedClock&) = delete;
    StoppedClock& operator=(const StoppedClock&) = delete;
};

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
    if (status == 0 && id == CLOCK_MONOTONIC) {
        if (const auto stopped = test::clockStoppedAt.load()) {
            result->tv_sec = static_cast<time_t>(stopped / 1'000'000'000);
            result->tv_nsec = static_cast<long>(stopped % 1'000'000'000);
        }
        result->tv_sec += test::clockOffsetSeconds.load();
    }
    return status;
}
