#pragma once

#include "check.hpp"
#include "isoduo/desktop.hpp"

namespace test {
inline const isoduo::StopReason& checkStopReason(const isoduo::Ui& ui, isoduo::StopReasonKind kind,
                                                std::optional<std::string_view> message, std::string_view where = {}) {
    const auto& reason = ui.stopReason();
    check(reason && reason->kind == kind && !reason->where.empty() &&
          (where.empty() || reason->where == where) && (!message || reason->message == *message),
          "The UI records the kind and origin of the first stop");
    return *reason;
}

inline void checkFailedRun(const isoduo::RunResult& result, const isoduo::Ui& ui) {
    check(result.status == isoduo::Status::failed && result.stop && result.stop == ui.stopReason() &&
          !result.failure && !result.startup, "The failed run returns the same stop reason");
}

inline const char* stopCode(const isoduo::StopReason& reason) {
    return reason.kind == isoduo::StopReasonKind::internalError ? "internalError" : "applicationException";
}

inline void checkStopDiagnostic(const isoduo::RenderDiagnostic& diagnostic, const isoduo::Ui& ui,
                                const isoduo::StopReason& reason) {
    using namespace isoduo;
    check(diagnostic.kind == DiagnosticKind::uiStopped && diagnostic.severity == DiagnosticSeverity::error &&
          diagnostic.uiEnvironment == &ui && diagnostic.code == stopCode(reason) && diagnostic.operationId == reason.where &&
          diagnostic.nativeMessage == reason.message, "The diagnostic identifies the UI and stop reason");
}

inline std::string stopDiagnosticLine(const isoduo::StopReason& reason) {
    auto logged = std::string("Isoduo uiStopped [") + stopCode(reason) + "] " + reason.where;
    if (!reason.message.empty()) logged += ": " + reason.message;
    return logged;
}

inline void checkStop(const isoduo::Ui& ui, const isoduo::RunResult& result,
                      const isoduo::RenderDiagnostic& diagnostic, std::size_t diagnosticsBefore,
                      isoduo::StopReasonKind kind, std::string_view message, std::string_view where) {
    const auto& reason = checkStopReason(ui, kind, message, where);
    checkFailedRun(result, ui);
    checkStopDiagnostic(diagnostic, ui, reason);
    check(ui.diagnostics().size() == diagnosticsBefore + 1 && ui.diagnostics().back() == stopDiagnosticLine(reason),
          "The same stop is recorded in the core diagnostics");
}
}
