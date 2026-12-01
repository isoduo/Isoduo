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
int runChild() {
    Ui ui;
    ScrollState scroll;
    RendererTestHooks hooks;
    DesktopConfig config;
    config.platformAccessibilityEnabled = false;
    config.onDiagnostic = [](const RenderDiagnostic& event) {
        if (event.kind == DiagnosticKind::uiStopped && event.operationId == "post")
            std::set_terminate([] { std::_Exit(terminated); });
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
    hooks.internalErrorOnce = RendererTestHooks::InternalErrorSite::stopCleanup;
    if (!desktop.post([] { throw std::runtime_error("Trigger UI stop"); }) ||
        !desktop.post([&] { desktop.close(); })) {
        std::cerr << "Could not post work to the desktop\n";
        return EXIT_FAILURE;
    }
    const auto result = desktop.run();
    std::cerr << "Desktop run returned " << static_cast<int>(result.status) << " after the stop\n";
    return EXIT_SUCCESS;
}

int run(int argc, ProcessChar* argv[], ProcessChar* childMode) {
    if (argc == 2 && std::basic_string_view<ProcessChar>(argv[1]) == childMode) {
        try {
            return runChild();
        } catch (const std::exception& error) {
            std::cerr << "Exception escaped the desktop: " << error.what() << '\n';
            return EXIT_FAILURE;
        }
    }
    if (argc != 1) return EXIT_FAILURE;

    const auto exitCode = isoduo::test::subprocessExitCode(argv[0], childMode);
    if (exitCode == terminated) return EXIT_SUCCESS;
    if (exitCode)
        std::cerr << "Expected the terminate handler's exit code, got " << *exitCode << '\n';
    else
        std::cerr << "Child could not start or did not report an exit code\n";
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
