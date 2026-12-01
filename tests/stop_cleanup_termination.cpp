#include "check.hpp"
#include <isoduo/desktop.hpp>

#ifdef _WIN32
#include "desktop_host.hpp"
#else
#include "desktop_linux_test.hpp"
#endif
#include "renderer.hpp"
#include "subprocess.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace isoduo;
using isoduo::detail::RendererTestHooks;
using isoduo::test::ProcessChar;

constexpr int terminated = 86;

// Spec #206, case 4-2 (Q17).
int runScenario(bool injectCleanupFailure) {
    auto uiOwner = ::test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    RendererTestHooks hooks;
    DesktopConfig config;
    config.platformAccessibilityEnabled = false;
    int stopDiagnostics = 0;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind != DiagnosticKind::uiStopped || event.operationId != "post") return;
        ++stopDiagnostics;
        if (injectCleanupFailure) std::set_terminate([] { std::_Exit(terminated); });
        throw std::runtime_error("Application stop diagnostic receiver failed");
    };
#ifdef _WIN32
    using TestHost = isoduo::detail::DesktopHost;
    auto created = TestHost::createForTest(ui, webAppearance(), [] { return layout::column({}); },
                                          scroll, config, &hooks);
#else
    using TestHost = isoduo::detail::LinuxDesktopTest;
    auto created = TestHost::create(ui, webAppearance(), [] { return layout::column({}); },
                                   scroll, config, &hooks);
#endif
    if (!created.desktop) {
        std::cerr << "Could not create the desktop window\n";
        return EXIT_FAILURE;
    }
    auto& desktop = *created.desktop;
    if (injectCleanupFailure) hooks.internalErrorOnce = RendererTestHooks::InternalErrorSite::stopCleanup;
    if (!desktop.post([] { throw std::runtime_error("Trigger UI stop"); }) ||
        !desktop.post([&] { desktop.close(); })) {
        std::cerr << "Could not post work to the desktop\n";
        return EXIT_FAILURE;
    }
    const auto result = desktop.run();
    if (!injectCleanupFailure && result.status == Status::failed && result.stop &&
        result.stop->kind == StopReasonKind::applicationException && result.stop->where == "post" &&
        stopDiagnostics == 1 && !desktop.nativeWindow()) return EXIT_SUCCESS;
    std::cerr << "Unexpected desktop outcome after the stop, status " << static_cast<int>(result.status) << '\n';
    return EXIT_FAILURE;
}

int run(int argc, ProcessChar* argv[], ProcessChar* childMode) try {
    if (argc == 2 && std::basic_string_view<ProcessChar>(argv[1]) == childMode) return runScenario(true);
    // A receiver exception on its own must preserve the ordinary stop result.
    if (argc != 1 || runScenario(false) != EXIT_SUCCESS) return EXIT_FAILURE;

    const auto exitCode = isoduo::test::subprocessExitCode(argv[0], childMode);
    if (exitCode == terminated) return EXIT_SUCCESS;
    if (exitCode)
        std::cerr << "Expected the terminate handler's exit code, got " << *exitCode << '\n';
    else
        std::cerr << "Child could not start or did not report an exit code\n";
    return EXIT_FAILURE;
} catch (const std::exception& error) {
    std::cerr << "Exception escaped the desktop: " << error.what() << '\n';
    return EXIT_FAILURE;
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    wchar_t childMode[] = L"--fail-stop-cleanup";
    return run(argc, argv, childMode);
}
#else
int main(int argc, char* argv[]) {
    char childMode[] = "--fail-stop-cleanup";
    return run(argc, argv, childMode);
}
#endif
