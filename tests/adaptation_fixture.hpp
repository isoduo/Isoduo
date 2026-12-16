#pragma once
// Shared checks and fixtures for the appearance-adaptation suites (CODING_STANDARDS: a property asserted through more
// than one test seam uses one shared predicate).
#include "check.hpp"

namespace test {
// An adaptation answered something the framework cannot use: the arrangement reports failed and the UI records an
// internal framework error (ADR 0022).
inline void expectInternalAdaptationError(const isoduo::Ui& ui, const isoduo::Frame& frame) {
    check(frame.result.status == isoduo::Status::failed, "A failed check fails the arrangement");
    check(ui.stopReason() && ui.stopReason()->kind == isoduo::StopReasonKind::internalError, "The failure is an internal framework error");
}
}
