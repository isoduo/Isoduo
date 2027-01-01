#include "diagnostic_queue.hpp"
#include "utf.hpp"
#include "application_callback.hpp"
#include "core_types.hpp"
#include <array>
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdio>
#endif
#include <utility>

namespace isoduo::detail {
void writeDesktopUsageDiagnostic(const char* message) {
#ifdef _WIN32
    OutputDebugStringA(message);
#else
    std::fputs(message, stderr);
#endif
}

DiagnosticQueue::DiagnosticQueue(Callback callback, const void* environment)
    : callback_(std::move(callback)), environment_(environment) {}
void DiagnosticQueue::push(RenderDiagnostic event) {
    // Renderer producers can run on other threads. Events produced during
    // delivery go straight to debug output, even in Release.
    if (dispatching_) {
        writeOutput(event);
        return;
    }
    std::lock_guard lock(mutex_);
    if(pending_.size() == 256) { ++omitted_; return; }
    event.uiEnvironment = environment_;
    pending_.push_back(std::move(event));
}
void DiagnosticQueue::notifyCore(RenderDiagnostic event) {
    if (!callback_ || dispatching_) return;
    event.uiEnvironment = environment_;
    deliver(event);
}
void DiagnosticQueue::notifyStop(const StopReason& reason) {
    RenderDiagnostic event;
    event.severity = DiagnosticSeverity::error;
    event.kind = DiagnosticKind::uiStopped;
    event.code = stopReasonCode(reason.kind);
    event.operationId = reason.where;
    event.nativeMessage = reason.message;
    notifyCore(std::move(event));
}
void DiagnosticQueue::deliver(const RenderDiagnostic& event) {
    struct ResetDispatch {
        std::atomic<bool>& dispatching;
        ~ResetDispatch() { dispatching = false; }
    };
    dispatching_ = true;
    const ResetDispatch reset{dispatching_};
    if (!executeApplication(std::array<bool*, 0>{}, [&] { callback_(event); })) {
        callback_ = {};
        constexpr auto message = L"Isoduo: onDiagnostic threw and was disabled\n";
        if (output_) output_(message);
#ifdef _WIN32
        else OutputDebugStringW(message);
#else
        else std::fputs("Isoduo: onDiagnostic threw and was disabled\n", stderr);
#endif
    }
}
void DiagnosticQueue::writeOutput(const RenderDiagnostic& event) const {
    const auto text = utf8FromUtf16(event.backend) + " [" + std::to_string(event.nativeCode) + "] " +
                      event.code + " " + event.nativeMessage + "\n";
#ifndef _WIN32
    if (!output_) {
        std::fputs(text.c_str(), stderr);
        return;
    }
#endif
    const auto message = utf16FromUtf8(text);
    const std::wstring wide(message.begin(), message.end());
    if (output_) {
        output_(wide);
        return;
    }
#ifdef _WIN32
    OutputDebugStringW(wide.c_str());
#endif
}
void DiagnosticQueue::drain(const std::function<bool()>& stopped) {
    if (dispatching_) return;
    std::deque<RenderDiagnostic> batch;
    std::size_t omitted;
    { std::lock_guard lock(mutex_); batch.swap(pending_); omitted=std::exchange(omitted_,std::size_t{0}); }
    for (auto& event : batch) {
        if (stopped && stopped()) break;
        event.omittedBefore = std::exchange(omitted,std::size_t{0});
        if (callback_) deliver(event);
#ifndef NDEBUG
        else writeOutput(event);
#endif
    }
}
void enqueueFontDiagnostics(DiagnosticQueue& queue,long catalogError,const FontResolution& resolution) {
#ifdef _WIN32
    constexpr auto backend = u"DirectWrite";
    constexpr auto catalogMessage = "DirectWrite system font catalog unavailable";
#else
    constexpr auto backend = u"Fontconfig";
    constexpr auto catalogMessage = "Fontconfig system font catalog unavailable";
#endif
    if(catalogError<0) {
        RenderDiagnostic event; event.backend=backend; event.code="font.catalog_unavailable";
        event.severity=DiagnosticSeverity::error; event.kind=DiagnosticKind::resource;
        event.nativeCode=catalogError; event.nativeMessage=catalogMessage;
        queue.push(std::move(event));
    }
    if(!resolution.requestedAvailable) {
        RenderDiagnostic event; event.backend=backend; event.code="font.family_unavailable";
        event.severity=DiagnosticSeverity::warning; event.kind=DiagnosticKind::resource;
        event.nativeMessage="requested="+utf8FromUtf16(resolution.requested)+"; fallback="+utf8FromUtf16(resolution.primary);
        queue.push(std::move(event));
    }
}
}
