#include <gtest/gtest.h>
#include "isoduo/desktop.hpp"
#include "check.hpp"
#include <cstdlib>
#include <string_view>

using namespace isoduo;

namespace {
// An empty backend requests automatic selection; an empty selection means no native session was found.
void expectWindowFailure(std::optional<DesktopBackendKind> requested, std::optional<DesktopBackendKind> selected) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto page = [] { return layout::column({}); };
    DesktopConfig config;
    config.backend = requested;
    auto created = Desktop::create(ui, webAppearance(), page, scroll, config);
    test::check(created.status == Status::failed, "Unavailable display fails creation");
    test::check(!created.desktop && created.failure, "Failed creation carries a diagnostic and no desktop");
    test::check(created.failure->kind == StartupFailureKind::window, "Unavailable display reports a window failure");
    test::check(created.failure->backend == selected && !created.failure->message.empty(),
        "Failure identifies the selected backend and reason");
    auto result = runDesktop(ui, webAppearance(), page, scroll, config);
    test::check(result.status == Status::failed && result.startup, "runDesktop propagates startup failure");
    test::check(result.startup->backend == selected, "runDesktop reports selected backend");
}
void noDisplay() {
    unsetenv("DISPLAY");
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("WAYLAND_SOCKET");
    unsetenv("XDG_SESSION_TYPE");
    unsetenv("XDG_RUNTIME_DIR");
    expectWindowFailure(std::nullopt, std::nullopt);
    expectWindowFailure(DesktopBackendKind::wayland, DesktopBackendKind::wayland);
    expectWindowFailure(DesktopBackendKind::x11, DesktopBackendKind::x11);
    expectWindowFailure(DesktopBackendKind::windows, DesktopBackendKind::windows);
}
void bothDisplayVariables() {
    unsetenv("WAYLAND_SOCKET");
    setenv("DISPLAY", "invalid-display", 1);
    setenv("WAYLAND_DISPLAY", "/nonexistent/isoduo-test-wayland", 1);
    setenv("XDG_SESSION_TYPE", "x11", 1);
    expectWindowFailure(std::nullopt, DesktopBackendKind::x11);
    expectWindowFailure(DesktopBackendKind::wayland, DesktopBackendKind::wayland);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    expectWindowFailure(std::nullopt, DesktopBackendKind::wayland);
    expectWindowFailure(DesktopBackendKind::x11, DesktopBackendKind::x11);
}
}

// Legacy case: Unavailable native displays report structured failures
TEST(LinuxDesktopStartup, noDisplay) {
    noDisplay();
}

// Legacy case: The login session chooses the backend unless explicitly overridden
TEST(LinuxDesktopStartup, bothDisplayVariables) {
    bothDisplayVariables();
}

int main(int argc, char** argv) {
    // The case inventory lists the cases without any of the setup below.
    if (argc == 2 && std::string_view(argv[1]) == "--gtest_list_tests") {
        testing::InitGoogleTest(&argc, argv);
        return RUN_ALL_TESTS();
    }
    // The other desktop is live in a private session. A fallback would now
    // succeed, unlike the fixture in which both displays are unavailable.
    if (argc == 2 && std::string_view(argv[1]) == "--opposite") {
        if (!getenv("ISODUO_VIRTUAL_SESSION") || !getenv("XDG_SESSION_TYPE")) return 2;
        const auto missing = std::string_view(getenv("XDG_SESSION_TYPE")) == "x11" ?
            DesktopBackendKind::wayland : DesktopBackendKind::x11;
        try {
            expectWindowFailure(missing, missing);
            std::cout << "PASS explicit unavailable backend did not fall back\n";
            return 0;
        } catch (const std::exception& error) {
            std::cerr << "FAIL " << error.what() << '\n';
            return 1;
        }
    }
    if (argc != 1) return 2;
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
