#pragma once
#include <memory>
#include <optional>
#include <string>

namespace isoduo {
enum class Status { ok, notFound, disabled, readOnly, blockedByModal, busy, invalidValue, wrongThread, failed, notSupported, emptyHistory, hidden, rendererFailed };
struct Result {
    Status status = Status::ok;
    std::u16string message;
    explicit operator bool() const { return status == Status::ok; }
};
// A query reports failure separately from a legitimate false or empty value.
template<class T> struct Query {
    Status status = Status::ok;
    std::u16string message;
    std::optional<T> value;
    explicit operator bool() const noexcept { return status == Status::ok && value.has_value(); }
    // The pointer belongs to this query and is null for failure or an absent value.
    T* get() noexcept { return *this ? std::addressof(*value) : nullptr; }
    const T* get() const noexcept { return *this ? std::addressof(*value) : nullptr; }
};
}
