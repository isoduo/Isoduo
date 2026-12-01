#include "check.hpp"
#include "isoduo/desktop.hpp"
#include "isoduo/semantics.hpp"
#include <cstdlib>
#include <string_view>

using namespace isoduo;
using test::check;

namespace {
constexpr auto commandError = "button command stopped the UI";

ButtonHandle throwingButton(Ui& ui) {
    auto button = ui.addButton({.id = "stop", .label = u"Stop"}).value.value();
    check(bool(button.bind([]() -> Result { throw std::runtime_error(commandError); })), "Bind the throwing command");
    return button;
}

void checkStop(const RunResult& result, const Ui& ui) {
    const auto& reason = ui.stopReason();
    check(reason && reason->kind == StopReasonKind::applicationException && !reason->where.empty() &&
          reason->message == commandError, "Record the first stop reason on the affected UI");
    check(result.status == Status::failed && !result.failure && !result.startup && result.stop &&
          result.stop->kind == reason->kind && result.stop->where == reason->where &&
          result.stop->message == reason->message, "Return the first stop reason from run");
}

std::unique_ptr<Desktop> open(Ui& ui, std::function<layout::Node()> page, ScrollState& scroll, DesktopConfig config) {
    auto result = Desktop::create(ui, webAppearance(), std::move(page), scroll, config);
    if (config.renderBackend == RenderBackendKind::vulkan && result.failure &&
        (result.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         result.failure->kind == StartupFailureKind::contextVersion)) std::exit(77);
    check(bool(result.desktop), "Open the test window");
    const auto caps = result.desktop->capabilities();
    check(caps.renderBackend == config.renderBackend, "Use the requested renderer");
#ifdef __linux__
    std::cout << "Desktop: " << (result.desktop->nativeWindow()->backend == DesktopBackendKind::wayland ? "wayland" : "x11")
              << '\n';
#endif
    std::cout << "Renderer: " << std::string(caps.renderer.begin(), caps.renderer.end()) << " / "
              << std::string(caps.vendor.begin(), caps.vendor.end()) << " / "
              << std::string(caps.version.begin(), caps.version.end()) << '\n';
    return std::move(result.desktop);
}

void stoppedDesktopAdmission(DesktopConfig config) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    const auto button = throwingButton(ui);
    const auto page = [button] { return layout::component(button); };
    auto desktop = open(ui, page, scroll, config);
    bool ranWork = false;
    check(bool(desktop->post([&] { ranWork = true; desktop->close(); })), "Queue a fallback close");
    check(button.invoke().status == Status::failed, "Stop the UI before run");

    auto refusedWhileAttached = Desktop::create(ui, webAppearance(), page, scroll, config);
    check(refusedWhileAttached.status == Status::failed && !refusedWhileAttached.desktop && !refusedWhileAttached.failure,
          "A stopped UI refuses desktop creation while the old window still exists");
    check(desktop->rebuildRenderer().status == Status::failed, "The renderer cannot rebuild a stopped UI");
    const auto first = desktop->run();
    const auto again = desktop->run();
    auto refused = Desktop::create(ui, webAppearance(), page, scroll, config);
    std::cout << "Stopped desktop: first run failed=" << (first.status == Status::failed)
              << ", repeated run failed=" << (again.status == Status::failed)
              << ", create failed=" << (refused.status == Status::failed) << '\n';
    checkStop(first, ui);
    check(!ranWork && !desktop->nativeWindow(), "A pre-stopped run closes the window without running posted work");
    check(refused.status == Status::failed && !refused.desktop && !refused.failure,
          "A stopped UI refuses a new desktop");
    checkStop(again, ui);
}

void stopIsIsolated(DesktopConfig config) {
    auto failingUiOwner = test::createUi(); auto& failingUi = *failingUiOwner;
    ScrollState failingScroll;
    const auto failingButton = throwingButton(failingUi);
    config.title = u"Isoduo stop isolation: throwing command";
    auto failing = open(failingUi, [failingButton] { return layout::component(failingButton); }, failingScroll, config);

    auto healthyUiOwner = test::createUi(); auto& healthyUi = *healthyUiOwner;
    ScrollState healthyScroll;
    const auto button = healthyUi.addButton({.id = "continue", .label = u"Continue"}).value.value();
    const auto area = healthyUi.addDrawingArea({.id = "result"}).value.value();
    int actions = 0;
    bool drewResponse = false;
    bool queuedClose = false;
    std::unique_ptr<Desktop> healthy;
    check(bool(button.bind([&] {
        ++actions;
        return area.requestRedraw();
    })), "Bind the healthy input to a redraw");
    check(bool(area.onDraw([&](const DrawingEnvironment& env) {
        if (actions != 1) return Result{};
        const auto drawn = env.fillRect({0, 0, 12, 12}, {20, 80, 140});
        if (drawn && !drewResponse) {
            drewResponse = true;
            queuedClose = bool(healthy->post([&] { healthy->close(); }));
        }
        return drawn;
    })), "Draw a response to the healthy input");
    config.title = u"Isoduo stop isolation: healthy window";
    healthy = open(healthyUi, [&] {
        return layout::column({layout::component(button), layout::drawingArea(area, 24)});
    }, healthyScroll, config);

    Status command = Status::ok;
    check(bool(failing->post([&] { command = failingButton.invoke().status; })),
          "Queue the throwing command on its desktop");
    check(bool(failing->post([&] { failing->close(); })), "Queue a fallback close on the throwing desktop");
    checkStop(failing->run(), failingUi);
    check(command == Status::failed && !failing->nativeWindow() && healthy->nativeWindow() && !healthyUi.stopReason(),
          "The fault closes only the throwing desktop");

    Status input = Status::failed;
    check(bool(healthy->post([&] {
        input = healthyUi.semantics().perform({"continue"}, Verb::invoke).status;
        if (input != Status::ok) healthy->close();
    })), "Queue semantic input on the healthy desktop after the peer stopped");
    const auto result = healthy->run();
    check(result.status == Status::ok && !result.stop && !healthyUi.stopReason(), "The healthy desktop runs and closes normally");
    check(input == Status::ok && actions == 1 && drewResponse && queuedClose,
          "The healthy desktop processes input and draws its response after the peer stops");
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 1;
#ifdef __linux__
    if (!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) return 77;
#endif
    DesktopConfig config{.width = 320, .height = 200};
    config.platformAccessibilityEnabled = false;
    config.renderBackend = std::string_view(argv[1]) == "vulkan" ? RenderBackendKind::vulkan : RenderBackendKind::openGL;
    try {
        stoppedDesktopAdmission(config);
        std::cout << "PASS stopped desktop admission\n";
        stopIsIsolated(config);
        std::cout << "PASS UI stop isolation\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
