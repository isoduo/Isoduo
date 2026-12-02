#pragma once

#include "check.hpp"
#include "isoduo/desktop.hpp"

namespace test {
inline void checkStop(const isoduo::Ui& ui, const isoduo::RunResult& result,
                      const isoduo::RenderDiagnostic& diagnostic, std::size_t diagnosticsBefore,
                      isoduo::StopReasonKind kind, std::string_view message, std::string_view where) {
    using namespace isoduo;
    const auto& reason = ui.stopReason();
    check(reason && reason->kind == kind && !reason->where.empty() &&
          (where.empty() || reason->where == where) && reason->message == message,
          "The UI records the kind and origin of the first stop");
    check(result.status == Status::failed && result.stop && result.stop->kind == reason->kind &&
          result.stop->where == reason->where && result.stop->message == reason->message &&
          !result.failure && !result.startup, "The failed run returns the same stop reason");
    const auto* code = kind == StopReasonKind::internalError ? "internalError" : "applicationException";
    check(diagnostic.kind == DiagnosticKind::uiStopped && diagnostic.severity == DiagnosticSeverity::error &&
          diagnostic.uiEnvironment == &ui && diagnostic.code == code && diagnostic.operationId == reason->where &&
          diagnostic.nativeMessage == reason->message, "The diagnostic identifies the UI and stop reason");
    auto logged = std::string("Isoduo uiStopped [") + code + "] " + reason->where;
    if (!message.empty()) logged += ": " + reason->message;
    check(ui.diagnostics().size() == diagnosticsBefore + 1 && ui.diagnostics().back() == logged,
          "The same stop is recorded in the core diagnostics");
}
}
