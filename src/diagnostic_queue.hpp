#pragma once
#include "isoduo/diagnostics.hpp"
#include "isoduo/fonts.hpp"
#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>

namespace isoduo { struct StopReason; }

namespace isoduo::detail {
class DiagnosticQueue {
public:
    using Callback = std::function<void(const RenderDiagnostic&)>;
    DiagnosticQueue(Callback callback, const void* environment);
    void push(RenderDiagnostic event);
    void drain(const std::function<bool()>& stopped = {});
    // The core has already recorded and written this to debug output. The host
    // delivers it synchronously, even when the pending renderer queue is full.
    void notifyCore(RenderDiagnostic event);
    bool delivering() const { return dispatching_.load(); }
    void notifyStop(const StopReason& reason);
    using Output = std::function<void(const std::wstring&)>;
    void setOutput(Output output) { output_ = std::move(output); }
private:
    void deliver(const RenderDiagnostic& event);
    void writeOutput(const RenderDiagnostic& event) const;
    Callback callback_;
    Output output_;
    std::mutex mutex_;
    const void* environment_;
    std::deque<RenderDiagnostic> pending_;
    std::size_t omitted_ = 0;
    std::atomic<bool> dispatching_ = false;
};
inline constexpr auto emptyPostMessage = u"No work to post";
inline constexpr auto emptyPostDiagnostic = "Isoduo usageError Desktop::post: No work to post\n";
void writeDesktopUsageDiagnostic(const char* message);
void enqueueFontDiagnostics(DiagnosticQueue& queue, long catalogError, const FontResolution& resolution);
}
