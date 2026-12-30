#pragma once
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

namespace isoduo::detail {
// A callable that application code may replace while it is running: a source's read, a field's write, a button's action or
// the Ui::onChange callback. Whoever runs it holds it first, so a replacement takes its place without destroying the
// running one. It is shared, never copied, so what it keeps between calls stays with it. An empty callable is held as null.
template <class Callback> std::shared_ptr<Callback> shareForReplacement(Callback callback) {
    return callback ? std::make_shared<Callback>(std::move(callback)) : nullptr;
}
// An installed callable. Read-only access can check whether it exists.
template <class Callback> class ReplaceableCallback {
public:
    ReplaceableCallback() = default;
    ReplaceableCallback(const ReplaceableCallback&) = delete;
    ReplaceableCallback& operator=(const ReplaceableCallback&) = delete;
    ReplaceableCallback& operator=(Callback callback) { callback_ = shareForReplacement(std::move(callback)); return *this; }
    explicit operator bool() const { return static_cast<bool>(callback_); }
    std::shared_ptr<Callback> hold() noexcept { return callback_; }
    std::shared_ptr<Callback> replace(std::shared_ptr<Callback> next) noexcept {
        return std::exchange(callback_, std::move(next));
    }
private:
    std::shared_ptr<Callback> callback_;
};
// Bind arguments for a synchronous call while retaining the original callable and its mutable state.
template <class Callback, class... Args>
auto retainApplication(std::shared_ptr<Callback> callback, Args&... args) {
    return [callback = std::move(callback), &args...] { return (*callback)(args...); };
}

// The boundary around a framework call into application code. Every such call goes through here and says what an
// exception does. The flags (null entries are skipped) are true for the duration of the call and false afterwards,
// however it ends. No value means the call threw; a call without a result answers std::monostate when it returns.
template <class Call>
using Answered = std::optional<std::conditional_t<std::is_void_v<std::invoke_result_t<Call&>>, std::monostate,
                                                  std::invoke_result_t<Call&>>>;
// The one handler of application exceptions; onThrow runs while the exception is being handled.
template <class Flags, class Call, class OnThrow>
Answered<Call> executeApplication(const Flags& flags, Call& call, OnThrow&& onThrow) {
    struct Lower {
        const Flags& flags;
        ~Lower() { for (bool* flag : flags) if (flag) *flag = false; }
    } lower{flags};
    for (bool* flag : flags) if (flag) *flag = true;
    try {
        if constexpr (std::is_void_v<std::invoke_result_t<Call&>>) {
            call();
            return std::monostate{};
        } else {
            return call();
        }
    } catch (...) {
        onThrow();
        return std::nullopt;
    }
}

template <class Flags, class Call>
Answered<Call> executeApplication(const Flags& flags, Call&& call) {
    return executeApplication(flags, call, [] {});
}
}  // namespace isoduo::detail
