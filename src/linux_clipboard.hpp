#pragma once
#include "async_clipboard.hpp"
#include "utf.hpp"
#include <algorithm>
#include <chrono>
#include <functional>
#include <optional>
#include <stdexcept>

namespace isoduo::detail {
using ClipboardSink = std::function<void(ClipboardDelivery)>;
using ClipboardClock = std::chrono::steady_clock;
inline constexpr auto clipboardWait = std::chrono::seconds(5);
inline constexpr std::size_t clipboardLimit = 16 * 1024 * 1024;
inline constexpr char richClipboardFormat[] = "Isoduo.RichText.1";
inline constexpr char legacyClipboardFormat[] = "LcarsUI.RichText.1";
inline constexpr char richClipboardMime[] = "application/x-isoduo-rich-text;version=1";
inline constexpr char legacyClipboardMime[] = "application/x-lcarsui-rich-text;version=1";
inline constexpr char utf8ClipboardFormat[] = "text/plain;charset=utf-8";
inline constexpr char plainClipboardFormat[] = "text/plain";
inline constexpr char x11Utf8Format[] = "UTF8_STRING";

inline void limitClipboardWait(int& timeout, ClipboardClock::time_point deadline) {
    if (deadline == ClipboardClock::time_point{}) return;
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - ClipboardClock::now()).count();
    const auto wait = static_cast<int>(std::max<decltype(remaining)>(0, remaining));
    timeout = timeout < 0 ? wait : std::min(timeout, wait);
}
inline Result clipboardFailure() { return {Status::failed, u"Clipboard transfer failed"}; }
inline Result noClipboardText() { return {Status::notSupported, u"Clipboard has no text"}; }

// The text an owner sent, or nothing unless all of it is UTF-8. utf16FromUtf8 drops a last character that was cut
// short without reporting it, so the result must also convert back to the same bytes.
inline std::optional<std::u16string> decodeClipboardText(std::string_view bytes) {
    try {
        auto text = utf16FromUtf8(bytes);
        if (utf8FromUtf16(text) != bytes) return std::nullopt;
        return text;
    } catch (const std::range_error&) { return std::nullopt; }
}
}
