#include "stop_checks.hpp"
#include "isoduo/desktop.hpp"
#include "isoduo/semantics.hpp"
#include "renderer.hpp"
#ifdef _WIN32
#include "uncovered_desktop.hpp"
#else
#include "desktop_linux_test.hpp"
#endif
#include <cstdlib>
#include <string_view>
#include <thread>

using namespace isoduo;
using test::check;

namespace {
static_assert(std::is_same_v<decltype(std::declval<const Desktop&>().capabilities()), const RendererCapabilities&>);
static_assert(noexcept(std::declval<const Desktop&>().capabilities()));
static_assert(std::is_nothrow_copy_constructible_v<decltype(RunResult::stop)>);

constexpr auto commandError = "button command stopped the UI";

ButtonHandle throwingButton(Ui& ui) {
    auto button = ui.addButton({.id = "stop", .label = u"Stop"}).value.value();
    check(bool(button.bind([]() -> Result { throw std::runtime_error(commandError); })), "Bind the throwing command");
    return button;
}

void checkStop(const RunResult& result, const Ui& ui, StopReasonKind kind = StopReasonKind::applicationException,
               std::string_view where = {}, std::string_view message = commandError) {
    test::checkStopReason(ui, kind, message.empty() ? std::nullopt : std::optional{message}, where);
    test::checkFailedRun(result, ui);
}

struct PaintAppearance final : Appearance {
    bool broken = false;
    std::function<void()> onPaint;
    std::string_view onName() const override { return "Paint fixture"; }
    Palette onPalette() const override { return test::requireValue(webAppearance().palette()); }
    int onRadius() const override {
        if (broken) throw std::runtime_error("appearance radius failed");
        if (onPaint) onPaint();
        return 6;
    }
    TextFieldLayout onArrangeTextField(int width, const TextFieldHeights& text, float scale) const override {
        return test::requireValue(webAppearance().arrangeTextField(width, text, scale));
    }
    int onButtonHeight(int line, float) const override { return line; }
    int onButtonPadding(float) const override { return 0; }
};

void appearancePaintFailure(DesktopConfig config) {
    PaintAppearance appearance;
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ScrollState scroll;
    const auto field = test::requireValue(ui.addTextField({.id = "text", .value = u"Ready"}));
    const auto area = test::requireValue(ui.addDrawingArea({.id = "redraw"}));
    check(bool(area.onDraw([](const DrawingEnvironment& env) {
        return env.fillRect({0, 0, 12, 12}, {20, 80, 140});
    })), "Install a retained drawing to request the second paint");
    unsigned stopEvents = 0, rendererEvents = 0;
    bool diagnosticHadWindow = false, queued = false, paintedNormally = false;
    std::unique_ptr<Desktop> desktop;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind != DiagnosticKind::uiStopped) return;
        ++stopEvents;
        diagnosticHadWindow = desktop && desktop->nativeWindow();
    };
    config.onRendererFailed = [&](Desktop& failed, const RendererFailure&) {
        ++rendererEvents;
        failed.close();
    };
    auto result = Desktop::create(ui, appearance, [&] {
        return layout::column({layout::component(field), layout::drawingArea(area, 24)});
    }, scroll, config);
    if (config.renderBackend == RenderBackendKind::vulkan && result.failure &&
        (result.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         result.failure->kind == StartupFailureKind::contextVersion)) std::exit(77);
    check(bool(result.desktop), "Open a desktop with the custom appearance");
    desktop = std::move(result.desktop);
#ifdef _WIN32
    test::ignoreDesktopStacking(*desktop);
#endif
    appearance.onPaint = [&] {
        paintedNormally = true;
        if (!queued) {
            queued = bool(desktop->post([&] {
                appearance.broken = true;
                if (!area.requestRedraw()) desktop->close();
            }));
            if (!queued) desktop->close();
        }
    };

    const auto run = desktop->run();
    check(paintedNormally && queued && stopEvents == 1 && diagnosticHadWindow && !desktop->nativeWindow() &&
          rendererEvents == 0 && !desktop->rendererFailed(),
          "A drawing-time appearance exception reports a UI stop before closure");
    checkStop(run, ui, StopReasonKind::applicationException, "Appearance::radius", "appearance radius failed");
    checkStop(desktop->run(), ui, StopReasonKind::applicationException, "Appearance::radius", "appearance radius failed");
}

std::unique_ptr<Desktop> open(Ui& ui, std::function<layout::Node()> page, ScrollState& scroll, DesktopConfig config,
                              detail::RendererTestHooks* hooks = nullptr) {
#ifdef _WIN32
    auto result = hooks ? detail::DesktopHost::createForTest(ui, webAppearance(), std::move(page), scroll, config, hooks)
#else
    auto result = hooks ? detail::LinuxDesktopTest::create(ui, webAppearance(), std::move(page), scroll, config, hooks)
#endif
                        : Desktop::create(ui, webAppearance(), std::move(page), scroll, config);
    if (config.renderBackend == RenderBackendKind::vulkan && result.failure &&
        (result.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         result.failure->kind == StartupFailureKind::contextVersion)) std::exit(77);
    check(bool(result.desktop), "Open the test window");
#ifdef _WIN32
    test::ignoreDesktopStacking(*result.desktop);
#endif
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

void internalHostFailure(DesktopConfig config, bool workerPost) {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ScrollState scroll;
    detail::RendererTestHooks hooks;
    const auto label = test::requireValue(ui.addLabel({.id = "internal-error"}));
    unsigned stopEvents = 0;
    bool diagnosticOnOwnerWithWindow = false;
    bool queuedWorkRan = false;
    RunResult reentrantResult;
    const auto owner = std::this_thread::get_id();
    std::unique_ptr<Desktop> desktop;
#ifdef _WIN32
    unsigned rejectedPostEvents = 0;
    bool rejectedPostOnOwner = false;
#endif
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
#ifdef _WIN32
        if (event.kind == DiagnosticKind::usageError && event.operationId == "Desktop::post") {
            ++rejectedPostEvents;
            rejectedPostOnOwner = std::this_thread::get_id() == owner;
        }
#endif
        if (event.kind != DiagnosticKind::uiStopped) return;
        ++stopEvents;
        diagnosticOnOwnerWithWindow = std::this_thread::get_id() == owner && desktop->nativeWindow();
        reentrantResult = desktop->run();
    };
    desktop = open(ui, [label] { return layout::component(label); }, scroll, config, &hooks);
    const auto diagnosticsBefore = ui.diagnostics().size();
    check(desktop->rebuildRenderer().status == Status::invalidValue && !desktop->rendererFailed() &&
          ui.diagnostics().size() == diagnosticsBefore + 1 &&
          ui.diagnostics().back().find("Desktop::rebuildRenderer") != std::string::npos,
          "Reject rebuilding a healthy renderer with one usage diagnostic");
    if (workerPost) {
#ifdef _WIN32
        hooks.failRejectedPostWakeOnce = true;
        Status rejected = Status::ok;
        {
            std::jthread worker([&] { rejected = desktop->post({}).status; });
        }
        check(rejected == Status::invalidValue && !hooks.failRejectedPostWakeOnce && rejectedPostEvents == 0,
              "A failed wake preserves the rejected worker post without delivering on the worker");
        auto& host = detail::DesktopHost::fromDesktop(*desktop);
        MSG message{};
        message.hwnd = host.window();
        message.message = WM_NULL;
        host.dispatch(message);
        check(rejectedPostEvents == 1 && rejectedPostOnOwner,
              "The next native message delivers the rejected post diagnostic once on the owner");
#endif
        check(bool(desktop->post([&] { queuedWorkRan = true; desktop->close(); })), "Queue work before the allocation failure");
        hooks.failPostAllocationOnce = true;
        Status posted = Status::ok;
        std::exception_ptr escaped;
        {
            std::jthread worker([&] {
                try {
                    posted = desktop->post([&] { queuedWorkRan = true; }).status;
                } catch (...) {
                    escaped = std::current_exception();
                }
            });
        }
        check(!escaped && posted == Status::failed, "A failed worker post returns failure to its caller");
        check(!ui.stopReason() && stopEvents == 0, "The worker leaves stop reporting to the owner event queue");
        check(desktop->post([] {}).status == Status::failed, "Reject further posts while the stop is pending");
    }
#ifdef _WIN32
    else {
        hooks.internalErrorOnce = detail::RendererTestHooks::InternalErrorSite::followFocus;
        check(bool(desktop->post([&] { desktop->close(); })), "Queue a native wake with a fallback close");
    }
#endif
    const auto run = desktop->run();
    check(stopEvents == 1 && diagnosticOnOwnerWithWindow && !desktop->nativeWindow() && !queuedWorkRan,
          "The owner reports the stop before teardown and skips queued work");
    test::checkFailedRun(reentrantResult, ui);
    test::checkFailedRun(desktop->run(), ui);
    checkStop(run, ui, StopReasonKind::internalError,
              workerPost ? "Desktop::post" : "DesktopHost::followFocus",
              workerPost ? "" : "Injected focus synchronization failure");
    desktop.reset();
    uiOwner.reset();
    check(run.stop && !run.stop->where.empty() && !run.stop->message.empty(),
          "The complete stop reason outlives the desktop and UI");
}

void stoppedDesktopAdmission(DesktopConfig config) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    const auto button = throwingButton(ui);
    const auto page = [button] { return layout::component(button); };
    bool ranWork = false;
    bool diagnosticHadWindow = false;
    Status reentrantPost = Status::ok;
    RunResult reentrantRun;
    std::unique_ptr<Desktop> desktop;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind != DiagnosticKind::uiStopped) return;
        diagnosticHadWindow = desktop->nativeWindow() != nullptr;
        reentrantPost = desktop->post([&] { ranWork = true; }).status;
        reentrantRun = desktop->run();
    };
    desktop = open(ui, page, scroll, config);
    check(bool(desktop->post([&] { ranWork = true; desktop->close(); })), "Queue a fallback close");
    check(button.invoke().status == Status::failed, "Stop the UI before run");

    auto checkAdmission = [&] {
        Status workerPost = Status::ok;
        Status workerEmptyPost = Status::ok;
        Status workerTitle = Status::ok;
        const auto before = ui.diagnostics().size();
        {
            std::jthread worker([&] {
                workerPost = desktop->post([&] { ranWork = true; }).status;
                workerEmptyPost = desktop->post({}).status;
                workerTitle = desktop->setTitle(u"Invalid\ntitle").status;
            });
        }
        check(workerPost == Status::failed && workerEmptyPost == Status::failed &&
              desktop->post([&] { ranWork = true; }).status == Status::failed &&
              desktop->post({}).status == Status::failed,
              "A stopped desktop refuses to queue work from either thread");
        check(workerTitle == Status::failed && desktop->setTitle(u"Stopped").status == Status::failed &&
              desktop->setTitle(u"Invalid\ntitle").status == Status::failed &&
              desktop->close().status == Status::failed && desktop->rebuildRenderer().status == Status::failed,
              "A stopped desktop refuses title changes, close requests and renderer rebuilds");
        check(ui.diagnostics().size() == before, "Terminal admission emits no additional diagnostics");
    };
    auto refusedWhileAttached = Desktop::create(ui, webAppearance(), page, scroll, config);
    check(refusedWhileAttached.status == Status::failed && !refusedWhileAttached.desktop && !refusedWhileAttached.failure,
          "A stopped UI refuses desktop creation while the old window still exists");
    checkAdmission();
    const auto first = desktop->run();
    checkAdmission();
    const auto again = desktop->run();
    auto refused = Desktop::create(ui, webAppearance(), page, scroll, config);
    std::cout << "Stopped desktop: first run failed=" << (first.status == Status::failed)
              << ", repeated run failed=" << (again.status == Status::failed)
              << ", create failed=" << (refused.status == Status::failed) << '\n';
    checkStop(first, ui);
    check(diagnosticHadWindow && reentrantPost == Status::failed,
          "The stop diagnostic runs with a live window and cannot post more work");
    checkStop(reentrantRun, ui);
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
    check(healthy->post([] {}).status == Status::notFound && healthy->post({}).status == Status::invalidValue &&
          healthy->run().status == Status::notFound && healthy->close().status == Status::ok &&
          healthy->rebuildRenderer().status == Status::notFound, "Ordinary closure preserves desktop results");
#ifdef _WIN32
    // The legacy result forwards Win32's return value, including success on some hosts.
    const auto nativeTitleStatus = SetWindowTextW(nullptr, L"Closed") ? Status::ok : Status::failed;
    check(healthy->setTitle(u"Closed").status == nativeTitleStatus, "Windows forwards the native closed title result");
    check(healthy->setTitle(u"Invalid\ntitle").status == Status::invalidValue, "Windows still validates a closed title");
#else
    check(healthy->setTitle(u"Closed").status == Status::notFound &&
          healthy->setTitle(u"Invalid\ntitle").status == Status::notFound, "Linux preserves closed title results");
#endif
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
        internalHostFailure(config, true);
        std::cout << "PASS allocation failure on a posting thread\n";
        appearancePaintFailure(config);
        std::cout << "PASS custom appearance paint failure\n";
#ifdef _WIN32
        internalHostFailure(config, false);
        std::cout << "PASS internal error after native dispatch\n";
#endif
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
