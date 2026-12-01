#ifdef _WIN32
#include "desktop_host.hpp"
#else
#include "desktop_linux_test.hpp"
#endif
#include "renderer.hpp"
#include "check.hpp"
#include "subprocess.hpp"
#include "utf.hpp"

#include <vulkan/vulkan_core.h>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
using namespace isoduo;
using namespace isoduo::detail;
using isoduo::test::ProcessChar;
using Site = RendererTestHooks::InternalErrorSite;
constexpr int terminated = 86;
constexpr int unavailable = 77;
#ifdef _WIN32
bool hostWindowExists() {
    // Match the class without querying the title through the window procedure during stop.
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, L"Isoduo.DesktopHost", nullptr)))
        if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) return true;
    return false;
}
#endif

void check(bool pass, const char* message) {
    if (!pass) throw std::runtime_error(message);
}

struct Host {
    std::unique_ptr<Ui> uiOwner = ::test::createUi();
    Ui& ui = *uiOwner;
    ScrollState scroll;
    RendererTestHooks hooks;
    std::vector<RenderDiagnostic> stops;
    int rendererCallbacks = 0;
    int teardownLossDiagnostics = 0;
    bool liveAtStop = false;
    std::unique_ptr<Desktop> desktop;

    CreateResult create(RenderBackendKind backend, std::function<void()> onStop = {},
                        std::function<void(Desktop&, const RendererFailure&)> onRendererFailure = {}) {
        DesktopConfig config;
        config.renderBackend = backend;
        config.debugContext = DebugContext::off;
        config.platformAccessibilityEnabled = false;
        config.onDiagnostic = [this, onStop = std::move(onStop)](const RenderDiagnostic& event) {
            if (event.kind == DiagnosticKind::deviceReset && event.nativeMessage.starts_with("vkDeviceWaitIdle:"))
                ++teardownLossDiagnostics;
            if (event.kind != DiagnosticKind::uiStopped) return;
            stops.push_back(event);
#ifdef _WIN32
            liveAtStop = hostWindowExists();
#else
            liveAtStop = desktop && desktop->nativeWindow();
#endif
            if (onStop) onStop();
        };
        config.onRendererFailed = [this, callback = std::move(onRendererFailure)](Desktop& host, const RendererFailure& failure) {
            ++rendererCallbacks;
            if (callback) callback(host, failure);
            else host.close(); // Let a misclassified frame return for the assertion.
        };
        const auto page = [] { return layout::column({}); };
#ifdef _WIN32
        return DesktopHost::createForTest(ui, webAppearance(), page, scroll, std::move(config), &hooks);
#else
        return LinuxDesktopTest::create(ui, webAppearance(), page, scroll, std::move(config), &hooks);
#endif
    }

    bool open(RenderBackendKind backend, std::function<void()> onStop = {},
              std::function<void(Desktop&, const RendererFailure&)> onRendererFailure = {}) {
        auto created = create(backend, std::move(onStop), std::move(onRendererFailure));
        if (backend == RenderBackendKind::vulkan && created.failure &&
            (created.failure->kind == StartupFailureKind::renderBackendUnavailable ||
             created.failure->kind == StartupFailureKind::contextVersion)) return false;
        check(created.status == Status::ok && bool(created.desktop), "Open the test window");
        desktop = std::move(created.desktop);
        const auto caps = desktop->capabilities();
        check(caps.renderBackend == backend, "Select the requested renderer");
        std::cout << "Renderer " << utf8FromUtf16(caps.renderer) << " / " << utf8FromUtf16(caps.version) << '\n';
        return true;
    }

    void afterFirstFrame(std::function<void()> action) {
        auto presented = [this, scheduled = false, action = std::move(action)]() mutable {
            if (std::exchange(scheduled, true)) return;
            check(bool(desktop->post(action)), "Post work after the first frame");
        };
#ifdef _WIN32
        DesktopHost::fromDesktop(*desktop).onPresented = std::move(presented);
#else
        LinuxDesktopTest::observeFrames(*desktop, [presented = std::move(presented)](const auto&, const auto&) mutable { presented(); });
#endif
    }

    void verifyReason(StopReasonKind kind, std::string_view message, std::size_t hostDiagnostics) const {
        const auto& reason = ui.stopReason();
        check(reason && reason->kind == kind && !reason->where.empty() && reason->message == message,
              "The UI records the exception kind, origin and message");
        const auto* code = kind == StopReasonKind::internalError ? "internalError" : "applicationException";
        auto diagnostic = std::string("Isoduo uiStopped [") + code + "] " + reason->where;
        if (!message.empty()) diagnostic += ": " + reason->message;
        check(std::ranges::count(ui.diagnostics(), diagnostic) == 1, "The UI retains one matching stop diagnostic");
        check(stops.size() == hostDiagnostics, "The desktop reports each stop once while attached");
        if (!stops.empty()) {
            const auto& event = stops.front();
            check(event.severity == DiagnosticSeverity::error && event.uiEnvironment == &ui &&
                  event.code == code && event.operationId == reason->where && event.nativeMessage == reason->message,
                  "The stop diagnostic matches the UI stop reason");
        }
    }

    void verifyRun(const RunResult& result, StopReasonKind kind, std::string_view message) const {
        verifyReason(kind, message, 1);
        check(liveAtStop && !desktop->nativeWindow(), "The stop diagnostic precedes closing the live window");
        const auto& reason = *ui.stopReason();
        check(result.status == Status::failed && !result.startup && !result.failure && result.stop &&
              result.stop->kind == reason.kind && result.stop->where == reason.where && result.stop->message == reason.message,
              "Run returns the same stop reason without an environmental failure");
    }
};

// #206 Q10, Q15 and Q19. Only test hooks inject the faults; results and diagnostics are public.
int internalError(RenderBackendKind backend, std::string_view site, bool nonstandard) {
    Host host;
    const std::string message = nonstandard ? "" : std::bad_alloc().what();
    host.hooks.nonStandardInternalError = nonstandard;
    if (site == "pre-window" || site == "startup") {
        const bool hasWindow = site == "startup";
        host.hooks.internalErrorOnce = hasWindow ? Site::startupRenderer : Site::startupBeforeWindow;
        const auto created = host.create(backend);
        check(created.status == Status::failed && !created.desktop && !created.failure,
              "Internal startup failure returns failed without a StartupFailure");
        host.verifyReason(StopReasonKind::internalError, message, hasWindow ? 1 : 0);
#ifdef _WIN32
        check(host.liveAtStop == hasWindow && !hostWindowExists(),
              "Startup stop reports before releasing a window when one exists");
#endif
        const auto run = runDesktop(host.ui, webAppearance(), [] { return layout::column({}); }, host.scroll);
        const auto& reason = *host.ui.stopReason();
        check(run.status == Status::failed && !run.failure && !run.startup && run.stop &&
              run.stop->where == reason.where && run.stop->kind == reason.kind && run.stop->message == reason.message,
              "runDesktop reports the startup stop on the UI");
        return EXIT_SUCCESS;
    }

    const bool rebuild = site == "rebuild";
    Status rebuildStatus = Status::ok;
    bool environmentalFailure = false;
    if (!host.open(backend, {}, [&](Desktop& desktop, const RendererFailure& failure) {
        if (rebuild) {
            environmentalFailure = failure.kind == RendererFailureKind::deviceReset && desktop.rendererFailed() && !host.ui.stopReason();
            host.hooks.internalErrorOnce = Site::rebuildRenderer;
            rebuildStatus = desktop.rebuildRenderer().status;
        }
        if (!host.ui.stopReason()) desktop.close();
    })) return unavailable;
    host.afterFirstFrame([&] {
        if (rebuild) {
            if (backend == RenderBackendKind::vulkan) host.hooks.submitResultAtFrame = {2, VK_ERROR_DEVICE_LOST};
            else host.hooks.resetAtFrame = 2;
        } else {
            host.hooks.internalErrorOnce = site == "list" ? Site::displayList : Site::rendererDraw;
        }
        auto settings = host.ui.presentation();
        ++settings.textSize;
        check(bool(host.ui.setPresentation(settings)), "Schedule a second frame");
    });
    const auto result = host.desktop->run();
    host.verifyRun(result, StopReasonKind::internalError, message);
    check(host.rendererCallbacks == (rebuild ? 1 : 0), "Only the environmental failure reaches onRendererFailed");
    if (rebuild) check(environmentalFailure && rebuildStatus == Status::failed, "The rebuild operation reports the internal failure");
    return EXIT_SUCCESS;
}

// #222 and #206 Q17. Exercise the real Vulkan teardown, after a successful frame.
int vulkanTeardown(bool stop, bool failEnqueue) {
    Host host;
    if (!host.open(RenderBackendKind::vulkan, [&] {
        if (stop && failEnqueue && host.liveAtStop) std::set_terminate([] { std::_Exit(terminated); });
    })) return unavailable;
    host.afterFirstFrame([&] {
        host.hooks.loseVulkanDeviceOnTeardown = true;
        if (failEnqueue) host.hooks.internalErrorOnce = Site::vulkanTeardownDiagnostic;
        if (stop) throw std::runtime_error("Teardown control stop");
        host.desktop->close();
    });
    const auto result = host.desktop->run();
    if (stop && failEnqueue) {
        std::cerr << "Run returned after a secondary Vulkan teardown error\n";
        return EXIT_FAILURE;
    }
    if (stop) {
        host.verifyRun(result, StopReasonKind::applicationException, "Teardown control stop");
    } else {
        check(result.status == Status::ok && !result.stop && !result.failure && !host.ui.stopReason() && !host.desktop->nativeWindow(),
              "Ordinary Vulkan teardown closes without stopping the UI");
        check(host.teardownLossDiagnostics == (failEnqueue ? 0 : 1), "Device-loss reporting is best effort during ordinary teardown");
    }
    check(host.rendererCallbacks == 0, "Vulkan teardown never enters renderer recovery");
    return EXIT_SUCCESS;
}

int run(int argc, ProcessChar* argv[], ProcessChar* childMode) try {
    using Argument = std::basic_string_view<ProcessChar>;
    const auto arg = [&](int index, std::string_view expected) { return Argument(argv[index]) == std::basic_string<ProcessChar>(expected.begin(), expected.end()); };
    if (argc == 2 && Argument(argv[1]) == childMode) return vulkanTeardown(true, true);
    check(argc == 3 || argc == 4, "Expected a renderer and scenario");
    const auto backend = arg(1, "vulkan") ? RenderBackendKind::vulkan : RenderBackendKind::openGL;
    if (arg(2, "teardown")) {
        if (const auto result = vulkanTeardown(false, false); result != EXIT_SUCCESS) return result;
        if (const auto result = vulkanTeardown(false, true); result != EXIT_SUCCESS) return result;
        if (const auto result = vulkanTeardown(true, false); result != EXIT_SUCCESS) return result;
        const auto status = isoduo::test::subprocessExitCode(argv[0], childMode);
        check(status == terminated, "Vulkan stop teardown invokes std::terminate");
        return EXIT_SUCCESS;
    }
    check(argc == 4, "Expected an exception type");
    for (std::string_view site : {"pre-window", "startup", "rebuild", "list", "draw"})
        if (arg(2, site)) return internalError(backend, site, arg(3, "nonstandard"));
    check(false, "Unknown scenario");
    return EXIT_FAILURE;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
} catch (...) {
    std::cerr << "A nonstandard exception escaped the host\n";
    return EXIT_FAILURE;
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    wchar_t childMode[] = L"--vulkan-stop-child";
    return run(argc, argv, childMode);
}
#else
int main(int argc, char* argv[]) {
    char childMode[] = "--vulkan-stop-child";
    return run(argc, argv, childMode);
}
#endif
