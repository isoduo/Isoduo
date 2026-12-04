#pragma once

#include "isoduo/core.hpp"

namespace test {
inline bool sameStopReason(const isoduo::StopReason& first, const isoduo::StopReason& current) {
    return first.kind == current.kind && first.where == current.where && first.message == current.message;
}
}
