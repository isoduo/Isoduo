#pragma once
// Native desktop host: one native window that arranges `page` with `appearance`, paints it
// through the selected rendering backend and routes native keyboard, pointer, clipboard and IME input into `ui`.
// Requires ISODUO_BUILD_DESKTOP; core and layout never depend on it.
#include "isoduo/layout.hpp"
#include "isoduo/diagnostics.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace isoduo {
// The native desktop backend a host runs on.
enum class DesktopBackendKind { windows, wayland, x11 };
#ifdef __linux__
// Borrowed native objects. On Wayland display/surface are wl_display*/wl_surface*.
// On X11 display is Display* and windowId is the XID. Valid until the host closes.
struct NativeWindow {
    DesktopBackendKind backend;
    void* display;
    void* surface = nullptr;
    unsigned long windowId = 0;
};
#endif
enum class RenderBackendKind { openGL, vulkan };
enum class DebugContext { buildDefault, on, off };
enum class RendererFailureKind { frameError, deviceReset, presentFailed, resourceFailed };
struct RendererFailure { RendererFailureKind kind; std::uint32_t nativeCode = 0; std::u16string message; };
enum class StartupFailureKind { window, contextVersion, contextCreation, shader, resource, renderBackendUnavailable };
// backend is the backend that failed; it is empty when automatic selection found no native desktop session.
struct StartupFailure { StartupFailureKind kind; std::u16string required, actual, message; std::optional<DesktopBackendKind> backend = std::nullopt; };
struct RendererCapabilities { std::u16string version, vendor, renderer; bool debugContext = false, debugMessages = false, resetDetection = false; RenderBackendKind renderBackend = RenderBackendKind::openGL; };
enum class CloseDecision { close, keepOpen };
class Desktop;
struct CreateResult;
namespace detail { class DesktopHost; class LinuxDesktopTest; }
struct DesktopConfig {
    std::u16string title = u"Isoduo";
    int width = 960, height = 720;  // client size in DIP
    std::function<void(const RenderDiagnostic&)> onDiagnostic;
    DebugContext debugContext = DebugContext::buildDefault;
    std::function<void(Desktop&, const RendererFailure&)> onRendererFailed;
    std::function<CloseDecision(Desktop&)> onCloseRequested;
    // Fixed per host at creation. Disabling prevents assistive tools from reading or
    // operating Isoduo components through platform accessibility (UIA on Windows, AT-SPI on Linux).
    // Semantic queries, operations and events remain available; native window
    // information supplied by the operating system may still be exposed.
    bool platformAccessibilityEnabled = true;
    // Empty selects automatically: on Linux the login session decides. An explicit backend never falls back.
    std::optional<DesktopBackendKind> backend;
    RenderBackendKind renderBackend = RenderBackendKind::openGL;
};
struct CreateResult;
struct RunResult {
    Status status = Status::ok;
    std::optional<RendererFailure> failure;
    std::optional<StartupFailure> startup;
    // The first reason recorded by Ui::stopReason() if run() encounters a stopped UI.
    // If copying its text fails, this retains the kind and leaves where and message empty.
    // The Ui retains the complete reason.
    std::optional<StopReason> stop = std::nullopt;
};
class Desktop {
public:
    ~Desktop();
    // A stopped Ui refuses a new Desktop with Status::failed and no StartupFailure.
    // An internal startup error also yields this result and records the reason in Ui::stopReason().
    static CreateResult create(Ui&, const Appearance&, std::function<layout::Node()>, ScrollState&, DesktopConfig = {});
    // A UI stop affects only this Desktop's environment. The host reports the stop,
    // closes its window and returns Status::failed with RunResult::stop.
    // If its Ui has already stopped, run() returns that result without entering the event loop.
    RunResult run();
    // A stopped Ui is terminal. Result-bearing operations return failed, including after teardown.
    // Rebuilding can recover a renderer failure on a live Ui.
    Result rebuildRenderer();
    Result close();
#ifdef __linux__
    const NativeWindow* nativeWindow() const;
#else
    void* nativeWindow() const;
#endif
    Result setTitle(std::u16string title);
    // The one member any thread may call. Queues work to run once on the desktop thread inside run(), after
    // the native input already read, in the order posted; it wakes an idle host. Nonempty work returns notFound
    // after ordinary closure. All posts return failed after a UI stop. Work still queued at closure or stop is
    // discarded. The caller keeps the Desktop alive while it posts. On Windows the work runs from the window
    // procedure, so it can also run inside
    // a nested native message loop on the desktop thread, such as a modal dialog the application shows; on Linux
    // it runs only from run()'s own loop.
    // Empty work returns invalidValue even after ordinary close. For a call from
    // another thread, debug output is immediate. A live host records and delivers the
    // diagnostic when its owner pumps, unless the receiver is already handling
    // a diagnostic. Closing or destroying the host can discard pending delivery.
    Result post(std::function<void()> work);
    bool rendererFailed() const;
    // Borrows this Desktop's last recorded renderer capabilities. A renderer rebuild can update
    // the same object. Copy it in application code when a snapshot is needed across a rebuild.
    const RendererCapabilities& capabilities() const noexcept;
private:
    friend class detail::DesktopHost;
    friend class detail::LinuxDesktopTest;
    struct Impl;
    explicit Desktop(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
};
struct CreateResult { Status status; std::optional<StartupFailure> failure; std::unique_ptr<Desktop> desktop; };
// Includes the Ui's stop reason when an internal error prevents creation.
RunResult runDesktop(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page, ScrollState& scroll,
                DesktopConfig config = {});
}
