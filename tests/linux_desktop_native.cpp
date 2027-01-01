#include "drawing_frame_checks.hpp"
#include "isoduo/desktop.hpp"
#include "desktop_linux_test.hpp"
#include "client_geometry.hpp"
#include "desktop_paint.hpp"
#include "renderer.hpp"
#include "renderer_failure_checks.hpp"
#include "check.hpp"
#include "stop_checks.hpp"
#include "core_internal.hpp"
#include "perf.hpp"
#include <ctime>
#include "utf.hpp"
#include <algorithm>
#include <atomic>
#include <barrier>
#include <clocale>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <thread>
#include <wayland-client-core.h>

using namespace isoduo;
using namespace isoduo::detail;

#include "renderer_fault_sweep.hpp"

namespace {
void check(bool condition, const char* expectation) { test::check(condition, expectation); }
void printCapabilities(const RendererCapabilities& caps) {
    std::cout << "Version " << utf8FromUtf16(caps.version)
              << "\nVendor " << utf8FromUtf16(caps.vendor)
              << "\nRenderer " << utf8FromUtf16(caps.renderer)
              << "\nDebug context " << caps.debugContext << ", messages " << caps.debugMessages
              << ", reset detection " << caps.resetDetection << '\n';
    int major = 0, minor = 0;
    check(std::sscanf(utf8FromUtf16(caps.version).c_str(), "%d.%d", &major, &minor) == 2 &&
        (major > 3 || (major == 3 && minor >= 3)), "Context version is at least 3.3");
    check(!caps.vendor.empty() && !caps.renderer.empty(), "Context vendor and renderer are reported");
}
void checkStartup(const CreateResult& result) {
    if (result.failure) {
        std::cerr << "Startup failed " << static_cast<int>(result.failure->kind) << ' '
                  << utf8FromUtf16(result.failure->message) << " actual " << utf8FromUtf16(result.failure->actual) << '\n';
    }
    check(result.status == Status::ok && !!result.desktop, "Native desktop opens");
}
void checkFrameBackend(Desktop& host, const DesktopConfig& config) {
    const auto* window = host.nativeWindow();
    const auto caps = host.capabilities();
    check(window && window->display && (!config.backend || window->backend == *config.backend) &&
          (window->backend == DesktopBackendKind::wayland ? window->surface != nullptr : window->windowId != 0) &&
          caps.renderBackend == config.renderBackend && !caps.renderer.empty(),
          "The requested desktop and renderer are active");
    std::cout << "Backend " << (window->backend == DesktopBackendKind::wayland ? "wayland" : "x11") << '\n'
              << "Renderer " << utf8FromUtf16(caps.renderer) << " / " << utf8FromUtf16(caps.version) << '\n';
}
enum class StopScenario { command, page, post, close, renderer, firstCause, eventDispatch, openGLDebug, frame };

// Failure reporting spec, cases 2-1, 2-2, 2-5, 3-2 and 3-5 (Q11).
int uiStop(DesktopConfig config, StopScenario scenario) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    const auto button = ui.addButton({.id = "stop", .label = u"Stop"}).value.value();
    const bool invokesCommand = scenario == StopScenario::command || scenario == StopScenario::firstCause;
    const bool dispatchError = scenario == StopScenario::eventDispatch;
    const bool openGLDebug = scenario == StopScenario::openGLDebug;
    const bool frameStop = scenario == StopScenario::frame;
    DrawingAreaHandle firstArea, nextArea;
    if (frameStop) {
        firstArea = test::requireValue(ui.addDrawingArea({.id = "first", .label = u"First"}));
        nextArea = test::requireValue(ui.addDrawingArea({.id = "next", .label = u"Next"}));
    }
    if (openGLDebug) config.debugContext = DebugContext::on;
    constexpr auto commandMessage = "posted button command failed";
    if (invokesCommand)
        check(bool(button.bind([=]() -> Result { throw std::runtime_error(commandMessage); })), "Bind the throwing command");

    std::string_view where;
    std::string message;
    switch (scenario) {
    case StopScenario::command:
    case StopScenario::firstCause: where = "invoke: action"; message = commandMessage; break;
    case StopScenario::page: where = "page"; message = "page failed"; break;
    case StopScenario::post: where = "post"; message = "posted work failed"; break;
    case StopScenario::close: where = "onCloseRequested"; break;
    case StopScenario::renderer: where = "onRendererFailed"; message = "renderer handler failed"; break;
    case StopScenario::eventDispatch:
        where = "Linux event dispatch";
        message = "Injected Linux event dispatch failure";
        break;
    case StopScenario::openGLDebug:
        where = "OpenGL debug callback";
        message = "Injected OpenGL debug callback failure";
        break;
    case StopScenario::frame:
        where = "dispatchFrames: frame callback";
        message = "frame callback failed";
        break;
    }

    Desktop* desktop = nullptr;
    bool windowAliveAtDiagnostic = false;
    bool onOwner = true;
    const auto owner = std::this_thread::get_id();
    bool laterWork = false;
    int closeCalls = 0;
    int rendererCalls = 0;
    bool rendererFailedBeforeCallback = false;
    std::vector<RenderDiagnostic> stops;
    const auto diagnosticsBefore = ui.diagnostics().size();
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind != DiagnosticKind::uiStopped) return;
        onOwner &= std::this_thread::get_id() == owner;
        const auto* window = desktop ? desktop->nativeWindow() : nullptr;
        windowAliveAtDiagnostic = window && window->display &&
            (window->backend == DesktopBackendKind::wayland ? window->surface != nullptr : window->windowId != 0);
        stops.push_back(event);
    };
    config.onCloseRequested = [&](Desktop&) {
        ++closeCalls;
        if (scenario == StopScenario::close) throw 215;
        return CloseDecision::keepOpen;
    };
    const auto fallbackClose = [&] { laterWork = true; desktop->close(); };
    config.onRendererFailed = [&](Desktop& host, const RendererFailure& failure) {
        ++rendererCalls;
        if (scenario == StopScenario::renderer) {
            rendererFailedBeforeCallback = host.rendererFailed() && failure.kind == RendererFailureKind::deviceReset;
            check(bool(host.post(fallbackClose)), "Queue later work while the renderer is failed");
            throw std::runtime_error(message);
        }
    };

    bool pageCalled = false, frameCalled = false, layoutAfterFrame = false;
    bool presentedAfterStop = false;
    RendererTestHooks hooks;
    if (dispatchError) hooks.internalErrorOnce = RendererTestHooks::InternalErrorSite::linuxEventDispatch;
    if (scenario == StopScenario::renderer) {
        if (config.renderBackend == RenderBackendKind::vulkan) hooks.submitResultAtFrame = {1, VK_ERROR_DEVICE_LOST};
        else hooks.resetAtFrame = 1;
    }
    auto created = LinuxDesktopTest::create(ui, webAppearance(), [&] {
        pageCalled = true;
        if (scenario == StopScenario::page) {
            check(desktop && bool(desktop->post(fallbackClose)), "Queue later work from the page");
            throw std::runtime_error(message);
        }
        if (frameStop) {
            layoutAfterFrame |= frameCalled;
            return layout::column({layout::drawingArea(firstArea, 20), layout::drawingArea(nextArea, 20)}, 0, 0);
        }
        return layout::component(button);
    }, scroll, config, dispatchError || openGLDebug || scenario == StopScenario::renderer ? &hooks : nullptr);
    if (config.renderBackend == RenderBackendKind::vulkan && created.failure &&
        (created.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         created.failure->kind == StartupFailureKind::contextVersion)) return 77;
    checkStartup(created);
    desktop = created.desktop.get();
    const auto* window = desktop->nativeWindow();
    check(window && (!config.backend || window->backend == *config.backend), "Window uses the selected desktop backend");
    const auto caps = desktop->capabilities();
    check(caps.renderBackend == config.renderBackend && !caps.renderer.empty(), "Window uses the selected renderer");
    std::cout << "Backend " << (window->backend == DesktopBackendKind::wayland ? "wayland" : "x11") << '\n';
    std::cout << "Renderer " << utf8FromUtf16(caps.renderer)
              << "\nVersion " << utf8FromUtf16(caps.version) << '\n';
    if (openGLDebug && !caps.debugMessages) {
        std::cout << "OpenGL KHR_debug callback unavailable\n";
        return 77;
    }

    Status command = Status::ok;
    if (invokesCommand) {
        check(bool(desktop->post([&] {
            command = button.invoke().status;
            if (scenario == StopScenario::firstCause) throw std::runtime_error("second exception");
        })), "Post the throwing command");
    }
    if (scenario == StopScenario::post)
        check(bool(desktop->post([&] { throw std::runtime_error(message); })), "Post throwing work");
    if (frameStop) {
        check(bool(firstArea.onFrame([&](const FrameInfo&) -> Result {
            frameCalled = true;
            nextArea.enable(false);
            throw std::runtime_error(message);
        })) && bool(nextArea.onFrame([&](const FrameInfo&) {
            laterWork = true;
            return Result{};
        })), "Register the throwing callback and later frame work");
        check(bool(firstArea.requestFrame()) && bool(nextArea.requestFrame()), "Queue callbacks in acceptance order");
        LinuxDesktopTest::observeFrames(*desktop, [&](const Frame&, const ClientGeometry&) {
            presentedAfterStop |= frameCalled;
        });
    }
    if (scenario == StopScenario::close || dispatchError) LinuxDesktopTest::queueCloseRequest(*desktop);
    if (scenario != StopScenario::page && scenario != StopScenario::renderer && !openGLDebug && !frameStop)
        check(bool(desktop->post(fallbackClose)), "Post fallback close");
    std::jthread fallback;
    if (openGLDebug) {
        hooks.internalErrorOnce = RendererTestHooks::InternalErrorSite::openGLDebugCallback;
        hooks.misuseOnce = true;
    }
    if (openGLDebug || frameStop) {
        fallback = std::jthread([&](std::stop_token stop) {
            std::condition_variable_any wake;
            std::mutex mutex;
            std::unique_lock lock(mutex);
            wake.wait_for(lock, stop, std::chrono::seconds(5), [] { return false; });
            if (!stop.stop_requested()) desktop->post(fallbackClose);
        });
    }
    const auto result = desktop->run();
    if (scenario == StopScenario::page) check(pageCalled, "The desktop called page to arrange a frame");
    if (invokesCommand) check(command == Status::failed, "The button command failed");
    if (frameStop)
        check(frameCalled && !layoutAfterFrame && !presentedAfterStop, "The frame stop skips final layout and presentation");
    check(result.status == Status::failed, "The desktop reports the UI stop");
    check(stops.size() == 1 && windowAliveAtDiagnostic && onOwner,
          "One stop diagnostic arrives on the UI thread while the window exists");
    check(closeCalls == (scenario == StopScenario::close ? 1 : 0) &&
          rendererCalls == (scenario == StopScenario::renderer ? 1 : 0) && !laterWork,
          "Stopping bypasses remaining application handlers");
    if (scenario == StopScenario::renderer)
        check(rendererFailedBeforeCallback, "The renderer handler receives the environmental failure");
    check(!desktop->nativeWindow() && desktop->post([] {}).status == Status::failed,
          "The stop closes the window and detaches the host before returning");
    const auto kind = dispatchError || openGLDebug ? StopReasonKind::internalError : StopReasonKind::applicationException;
    test::checkStop(ui, result, stops.front(), diagnosticsBefore, kind, message, where);
    return 0;
}
// Failure reporting spec, cases 2-3 and 2-4: what the running host paints and reports. Hit testing on the blank,
// retained and corrected layouts is checked in tests/host_session_scrolling.cpp.
int layoutUsageError(DesktopConfig config, bool initiallyInvalid) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    const auto original = ui.addButton({.id = "original", .label = u"Original"}).value.value();
    const auto replacement = ui.addButton({.id = "replacement", .label = u"Replacement"}).value.value();
    const auto removed = ui.addButton({.id = "removed", .label = u"Will be removed"}).value.value();
    const OptionItem firstItem{.value = {"first"}, .label = u"First"};
    const OptionItem survivingItem{.value = {"second"}, .label = u"Second"};
    const auto list = ui.addList({.id = "items", .label = u"Items"}, {firstItem, survivingItem}).value.value();
    const auto originalPage = layout::column({layout::component(removed), layout::component(original), layout::component(list)});
    if (initiallyInvalid) check(bool(removed.remove()), "Remove a component before the first layout");

    enum class Page { original, invalid, replacement };
    auto page = initiallyInvalid ? Page::invalid : Page::original;
    int layoutDiagnostics = 0;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind == DiagnosticKind::usageError && event.operationId == "arrange" &&
            event.uiEnvironment == &ui && !event.nativeMessage.empty())
            ++layoutDiagnostics;
    };
    auto opened = Desktop::create(ui, webAppearance(), [&] {
        return page == Page::replacement ? layout::component(replacement) : originalPage;
    }, scroll, config);
    if (config.renderBackend == RenderBackendKind::vulkan && opened.failure &&
        (opened.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         opened.failure->kind == StartupFailureKind::contextVersion)) return 77;
    checkStartup(opened);
    auto& host = *opened.desktop;
    const auto* window = host.nativeWindow();
    const auto caps = host.capabilities();
    check(window && (!config.backend || window->backend == *config.backend) &&
          caps.renderBackend == config.renderBackend && !caps.renderer.empty(),
          "Use the selected native desktop and renderer");
    std::cout << "Backend " << (window->backend == DesktopBackendKind::wayland ? "wayland" : "x11")
              << "\nRenderer " << utf8FromUtf16(caps.renderer)
              << "\nVersion " << utf8FromUtf16(caps.version) << '\n';

    Rect originalBounds{};
    bool checkedInvalid = false, invalidPresentation = false, checkedRecovery = false, workQueued = false;
    LinuxDesktopTest::observePaint(host, [&](const Frame& frame, const DrawList& drawing) {
        if (workQueued) return;
        std::vector<std::string_view> painted;
        for (const auto& command : drawing.commands)
            if (command.type == DrawCommand::Type::beginGroup) painted.push_back(command.owner);
        const auto* placed = frame.find(original);
        if (page == Page::original) {
            check(placed && placed->bounds.w > 0 && placed->bounds.h > 0 &&
                  painted == std::vector<std::string_view>{"removed", "original", "items"},
                  "Present the original page");
            originalBounds = placed->bounds;
        } else if (page == Page::invalid) {
            invalidPresentation = initiallyInvalid ? frame.items.empty() && frame.overlays.empty() && painted.empty()
                                                  : placed && placed->bounds == originalBounds &&
                                                    painted == std::vector<std::string_view>{"original", "items"};
            checkedInvalid = true;
        } else {
            placed = frame.find(replacement);
            check(placed && painted == std::vector<std::string_view>{"replacement"}, "Present the corrected page");
            checkedRecovery = true;
        }

        workQueued = true;
        check(bool(host.post([&] {
            workQueued = false;
            if (page == Page::replacement || (page == Page::invalid && initiallyInvalid)) {
                host.close();
                return;
            }
            if (page == Page::original) {
                page = Page::invalid;
                check(bool(removed.remove()), "Invalidate the current page by removing its first component");
                check(bool(list.setItems({survivingItem})), "Remove the first list item while retaining its layout");
            } else {
                page = Page::replacement;
                auto settings = ui.presentation();
                settings.focusIndicator = FocusIndicatorMode::always;
                check(bool(ui.setPresentation(settings)), "Invalidate layout for the corrected page");
            }
        })), "Post page change or close after presentation");
    });
    const auto result = host.run();
    check(checkedInvalid && (initiallyInvalid || checkedRecovery), "Present every expected page state");
    check(invalidPresentation, initiallyInvalid ? "Present a blank page after the first layout fails" :
                                                  "Present the last successful layout for the surviving button");
    check(layoutDiagnostics > 0, "Deliver an arrange usage diagnostic");
    check(result.status == Status::ok && !ui.stopReason() && !result.stop && !result.failure,
          "Layout usage errors leave the UI and renderer running");
    return 0;
}

void retainedItemPainting() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    const OptionItem first{.value = {"first"}, .label = u"First row"};
    const OptionItem second{.value = {"second"}, .label = u"Second row"};
    const auto list = ui.addList({.id = "list", .label = u"List"}, {first, second}).value.value();
    const auto dropdown = ui.addDropdown({.id = "dropdown", .label = u"Dropdown"}, {first, second}).value.value();
    check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{}; }, [](auto) { return [] {}; }})),
          "Connect the dropdown selection");
    check(bool(dropdown.connectImmediate([](const auto&) { return Result{}; })), "Set an explicit dropdown write timing");
    check(bool(dropdown.open()), "Open the dropdown before retaining its layout");
    const auto& appearance = webAppearance();
    Text text;
    ShapedMeasure measure(text);
    constexpr int width = 480, height = 320;
    const auto page = layout::column({layout::component(list), layout::component(dropdown)});
    const auto retained = arrange(page, ui, appearance, measure, width, height, 1, scroll);
    check(bool(retained.result), "Arrange the list and open dropdown before changing their items");
    auto draw = [&] {
        RecordingCanvas canvas(width, height, test::requireValue(appearance.palette()).background);
        std::vector<PaintObservation> observations;
        paintDesktop(canvas, retained, 1, true, ui, appearance, text, measure, &observations);
        return std::move(canvas.list);
    };
    auto drawsRow = [](const DrawList& drawing, std::string_view owner, std::u16string_view label) {
        return std::ranges::any_of(drawing.observations, [&](const DrawObservation& entry) {
            return entry.type == DrawObservation::Type::text && entry.owner == owner &&
                   (owner != "dropdown" || entry.popup) && entry.text.ends_with(label);
        });
    };

    const auto before = draw();
    for (const auto* owner : {"list", "dropdown"})
        check(drawsRow(before, owner, first.label) && drawsRow(before, owner, second.label),
              "Both items are painted before the live collections change");
    check(bool(list.setItems({})) && bool(dropdown.setItems({})), "Empty both collections while retaining their geometry");
    const auto empty = draw();
    for (const auto* owner : {"list", "dropdown"})
        check(!drawsRow(empty, owner, first.label) && !drawsRow(empty, owner, second.label),
              "Empty collections do not paint their retained rows");
    check(bool(list.setItems({first})) && bool(dropdown.setItems({first})), "Restore only the first live item");
    const auto shrunk = draw();
    for (const auto* owner : {"list", "dropdown"})
        check(drawsRow(shrunk, owner, first.label) && !drawsRow(shrunk, owner, second.label),
              "Paint the surviving row in its retained layout");
    check(bool(list.setItems({second})) && bool(dropdown.setItems({second})), "Move the second item into the first slot");
    const auto moved = draw();
    for (const auto* owner : {"list", "dropdown"})
        check(drawsRow(moved, owner, second.label) && !drawsRow(moved, owner, first.label),
              "Paint the current item in its retained row bounds");
}

// Focus moved by application code, with no input event, is scrolled into view by the running host.
int focusReveal(DesktopConfig config) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    std::vector<ButtonHandle> buttons;
    for (int i = 0; i < 40; ++i)
        buttons.push_back(ui.addButton({.id = "row" + std::to_string(i), .label = u"Go"}).value.value());
    auto created = LinuxDesktopTest::create(ui, webAppearance(), [&] {
        std::vector<layout::Node> nodes;
        for (const auto& button : buttons) nodes.push_back(layout::component(button));
        return layout::scroll(layout::column(std::move(nodes), 0, 0));
    }, scroll, config, nullptr);
    if (config.renderBackend == RenderBackendKind::vulkan && created.failure &&
        (created.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         created.failure->kind == StartupFailureKind::contextVersion)) return 77;
    checkStartup(created);
    auto& host = *created.desktop;
    auto last = buttons.back();
    const auto* window = host.nativeWindow();
    const auto caps = host.capabilities();
    check(window && (!config.backend || window->backend == *config.backend) &&
          caps.renderBackend == config.renderBackend && !caps.renderer.empty(),
          "Focus reveal uses the requested native desktop and renderer");
    std::cout << "Backend " << (window->backend == DesktopBackendKind::wayland ? "wayland" : "x11")
              << "\nRenderer " << utf8FromUtf16(caps.renderer)
              << "\nVersion " << utf8FromUtf16(caps.version) << '\n';
    bool asked = false, shown = false;
    LinuxDesktopTest::observeFrames(host, [&](const Frame& frame, const ClientGeometry& geometry) {
        const auto* placed = frame.find(last);
        if (!std::exchange(asked, true)) {
            check(!placed || placed->bounds.y + placed->bounds.h > geometry.height,
                  "The last button is outside the initial viewport");
            check(bool(host.post([&] { check(bool(last.focus()), "Application code moves focus off screen"); })),
                  "Post the focus change");
            return;
        }
        if (placed && placed->bounds.h > 0 && placed->bounds.y >= 0 &&
            placed->bounds.y + placed->bounds.h <= geometry.height && test::requireValue(last.describe()).focused) {
            shown = true;
            host.close();
        }
    });
    std::jthread fallback([&](std::stop_token stop) {
        std::condition_variable_any wake;
        std::mutex mutex;
        std::unique_lock lock(mutex);
        wake.wait_for(lock, stop, std::chrono::seconds(10), [] { return false; });
        if (!stop.stop_requested()) host.post([&] { host.close(); });
    });
    check(host.run().status == Status::ok && shown, "The newly focused button is presented inside the window");
    return 0;
}

int pauseDuringFrameLayout(DesktopConfig config) {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ScrollState scroll;
    auto area = test::requireValue(ui.addDrawingArea({.id = "indicator", .label = u"Indicator"}));
    auto peer = test::requireValue(ui.addDrawingArea({.id = "peer", .label = u"Peer"}));
    Desktop* host = nullptr;
    bool hideDuringLayout = false, paused = false;
    auto opened = Desktop::create(ui, webAppearance(), [&] {
        if (std::exchange(hideDuringLayout, false)) {
            LinuxDesktopTest::setVisible(*host, false);
            paused = true;
            host->post([&] { host->close(); });
        }
        return layout::column({layout::drawingArea(area, 20), layout::drawingArea(peer, 20)}, 0, 0);
    }, scroll, config);
    if (config.renderBackend == RenderBackendKind::vulkan && opened.failure &&
        (opened.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         opened.failure->kind == StartupFailureKind::contextVersion)) return 77;
    checkStartup(opened);
    host = opened.desktop.get();
    checkFrameBackend(*host, config);
    int calls = 0, draws = 0, presents = 0;
    check(bool(area.onFrame([&](const FrameInfo&) {
        ++calls;
        hideDuringLayout = true;
        return peer.enable(false);
    })), "Register the layout-changing frame callback");
    check(bool(area.onDraw([&](const DrawingEnvironment&) {
        if (paused) ++draws;
        return Result{};
    })), "Register the drawing callback");
    LinuxDesktopTest::observeFrames(*host, [&](const Frame&, const ClientGeometry&) {
        if (paused) ++presents;
    });
    check(bool(area.requestFrame()), "Request the frame that hides during relayout");
    check(host->run().status == Status::ok, "The closed window exits normally");
    check(calls == 1 && paused, "The frame callback leads to a layout pass that hides the window");
    check(draws == 0 && presents == 0, "Hiding during final layout skips drawing and presentation");
    return 0;
}

int frameHandoff(DesktopConfig config) {
    using namespace std::chrono_literals;
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ScrollState scroll;
    auto area = test::requireValue(ui.addDrawingArea({.id = "indicator", .label = u"Indicator"}));
    auto slider = test::requireValue(ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 5}));
    int volume = 45;
    check(bool(slider.connectSource({[&] { return volume; }, test::ignoreNotifications})) &&
          bool(slider.connectImmediate([&](const Change<SliderHandle>& change) {
              volume = change.value;
              return Result{};
          })), "Connect the slider");
    int height = 20;
    auto opened = Desktop::create(ui, webAppearance(), [&] {
        return layout::column({layout::drawingArea(area, height), layout::component(slider)}, 0, 0);
    }, scroll, config);
    if (config.renderBackend == RenderBackendKind::vulkan && opened.failure &&
        (opened.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         opened.failure->kind == StartupFailureKind::contextVersion)) return 77;
    checkStartup(opened);
    auto& host = *opened.desktop;
    checkFrameBackend(host, config);
    check(bool(access(ui).setSystemMotion(MotionPreference::noPreference)), "Enable system motion for the controlled transition");
    std::chrono::steady_clock::time_point now{};
    access(ui).animationTime([&] { return now; });
    int calls = 0, initialPaints = 0, endpointPaints = 0;
    check(bool(area.onDraw([](const DrawingEnvironment& env) {
        return env.fillRect({0, 0, 10, 10}, {17, 83, 197});
    })), "Register identifiable drawing content");
    check(bool(area.onFrame([&](const FrameInfo& frame) {
        ++calls;
        check(frame.time == now, "The callback uses the current controlled time");
        if (calls == 1) {
            height = 60;
            check(bool(slider.focus()) && bool(access(ui).keyDown({.key = Key::right})), "Start a slider transition");
            now += 200ms;
            check(bool(area.requestRedraw()), "Request redraw alongside a continuation");
            return area.requestFrame();
        }
        check(calls == 2 && initialPaints == 1, "One draw handoff precedes the continuation");
        return Result{};
    })) && bool(area.requestFrame()), "Request the first frame");
    LinuxDesktopTest::observePaint(host, [&](const Frame& frame, const DrawList& list) {
        if (!calls) return; // Native mapping may paint before the callback becomes eligible.
        const auto* indicator = frame.find(area);
        const auto* placedSlider = frame.find(slider);
        check(indicator && indicator->bounds.h == 60 && placedSlider, "Present the callback's updated layout");
        check(std::ranges::any_of(list.commands, [](const DrawCommand& command) {
            return command.type == DrawCommand::Type::fill &&
                   command.color.r == 17 && command.color.g == 83 && command.color.b == 197;
        }), "Present the drawing area's ink");
        const auto track = placedSlider->sliderTrack;
        const auto expected = track.x + static_cast<int>(std::lround(track.w * (calls == 1 ? 0.45 : 0.50)));
        bool sliderGroup = false, thumb = false;
        for (const auto& command : list.commands) {
            if (command.type == DrawCommand::Type::beginGroup) sliderGroup = command.owner == "volume";
            if (command.type == DrawCommand::Type::endGroup) sliderGroup = false;
            if (sliderGroup && command.type == DrawCommand::Type::rounded &&
                command.rect.x + command.rect.w / 2 == expected &&
                command.rect.y == track.y + (track.h - command.rect.h) / 2)
                thumb = true;
        }
        check(thumb, "Present the thumb at the original sample and then at its endpoint");
        if (calls == 1) ++initialPaints;
        else if (++endpointPaints == 1) check(bool(host.close()), "Close after presenting the endpoint");
    });
    check(host.run().status == Status::ok && calls == 2 && volume == 50 && initialPaints == 1 && endpointPaints == 1,
          "Present the two sampled frames in order");
    return 0;
}

int applicationFrames(DesktopConfig config) {
    using namespace std::chrono_literals;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto draft = test::requireValue(ui.addTextField({.id = "draft", .value = u"Saved value"}));
    check(bool(draft.connectSource({[] { return std::u16string(u"Saved value"); }, test::ignoreNotifications})),
          "Connect the draft's saved value");
    check(bool(draft.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; })),
          "Connect the draft's write policy");
    check(bool(draft.setValue(u"Unsaved edit")), "Create an unsaved edit before opening the desktop");
    auto area = test::requireValue(ui.addDrawingArea({.id = "indicator", .label = u"Indicator"}));
    auto spacer = test::requireValue(ui.addDrawingArea({.id = "spacer", .label = u"Spacer"}));
    auto page = [&] { return layout::scroll(layout::column({
        layout::drawingArea(area, 20), layout::drawingArea(spacer, 800)}, 0, 0)); };
    RendererTestHooks hooks;
    if (config.renderBackend == RenderBackendKind::vulkan) hooks.submitResultAtFrame = {1, -2};
    else hooks.errorAtFrame = 1;
    std::chrono::steady_clock::time_point now{};
    int calls = 0, presents = 0, recovery = 0, recoveredRequests = 0;
    config.onRendererFailed = [&](Desktop& host, const RendererFailure&) {
        check(calls == 1 && !test::requireValue(ui.animating()), "Failed presentation pauses the continuation");
        check(presents == 0, "The failed first frame is not presented");
        check(rendererFailurePreservesDraft(draft, u"Unsaved edit"), "Renderer failure makes the draft read-only");
        hooks.failRebuildOnce = true;
        check(host.rebuildRenderer().status == Status::failed && host.rendererFailed(),
              "A controlled rebuild failure leaves the renderer failed");
        check(rendererFailurePreservesDraft(draft, u"Unsaved edit"), "Failed rebuild leaves the draft read-only");
        check(recoveredRequests == 0, "The queued peer request has not run during failure");
        check(area.cancelFrame() && area.requestFrame(), "Accept cancellation and requests during failure");
        now += 1s;
        check(bool(host.rebuildRenderer()), "Rebuild after the callback already ran");
        check(draft.draft().value == u"Unsaved edit" && bool(draft.setValue(u"Recovered edit")),
              "Successful rebuild preserves the draft and restores editing");
        ++recovery;
    };
    auto opened = LinuxDesktopTest::create(ui, webAppearance(), page, scroll, config, &hooks);
    if (config.renderBackend == RenderBackendKind::vulkan && opened.failure &&
        (opened.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         opened.failure->kind == StartupFailureKind::contextVersion)) {
        std::cerr << utf8FromUtf16(opened.failure->message) << '\n';
        return 77;
    }
    checkStartup(opened);
    auto& host = *opened.desktop;
    checkFrameBackend(host, config);
    check(ui.simulateFrame({}).status == Status::notSupported, "Desktop owns frame time");
    access(ui).animationTime([&] { return now; });
    check(bool(spacer.onFrame([&](const FrameInfo& frame) {
        check(recovery == 1 && frame.time.time_since_epoch() == 1s,
              "The pending request runs at fresh time after successful rebuild");
        ++recoveredRequests;
        return Result{};
    })), "Register a peer request that will remain pending through recovery");
    int quietStart = 0, lastPresentCount = -1, scrollFrame = 0, compositorWaits = 0;
    bool shortWait = false, resumed = false, idle = false;
    std::jthread idleProbe;
    LinuxDesktopTest::observeWait(host, [&](int timeout) {
        if (calls >= 4 && !scrollFrame && host.nativeWindow()->backend == DesktopBackendKind::wayland) {
            if (timeout < 0) ++compositorWaits;
            if (timeout == 16) shortWait = true;
        }
    });
    std::chrono::steady_clock::time_point previous;
    bool ordered = true, clipped = false;
    area.onFrame([&](const FrameInfo& frame) {
        ++calls;
        if (calls == 1) check(bool(spacer.requestFrame()), "Queue a request before the first submission fails");
        ordered = ordered && frame.time >= previous;
        previous = frame.time;
        // Native map/expose traffic can submit during startup. Require four consecutive
        // callback-only intervals after the last such submission.
        if (presents != lastPresentCount) {
            quietStart = calls;
            lastPresentCount = presents;
        }
        if (!scrollFrame && recovery && calls - quietStart == 4) {
            scrollFrame = calls;
            scroll.offset = 100;
            area.requestRedraw();
        }
        if (!scrollFrame && calls > 64) return host.close();
        if (scrollFrame && calls == scrollFrame + 1) {
            LinuxDesktopTest::setVisible(host, false);
            area.requestFrame();
            const bool paused = !test::requireValue(ui.animating());
            host.post([&, paused] {
                now += 3s;
                resumed = paused && calls == scrollFrame + 1;
                LinuxDesktopTest::setVisible(host, true);
            });
            return Result{};
        }
        if (scrollFrame && calls == scrollFrame + 2) {
            resumed = resumed && frame.time == now && now.time_since_epoch() == 4s;
            return area.requestFrame();
        }
        if (scrollFrame && calls == scrollFrame + 3) {
            const int start = presents;
            const auto cpu = std::clock();
            idleProbe = std::jthread([&, start, cpu] {
                std::this_thread::sleep_for(10s);
                host.post([&, start, cpu] {
                    idle = idlePass(presents - start, 0, 1000.0 * (std::clock() - cpu) / CLOCKS_PER_SEC);
                    host.close();
                });
            });
            return Result{};
        }
        return area.requestFrame();
    });
    area.onDraw([](const DrawingEnvironment&) { return Result{}; });
    area.requestFrame();
    LinuxDesktopTest::observeFrames(host, [&](const Frame& frame, const ClientGeometry&) {
        ++presents;
        if (scrollFrame && calls == scrollFrame && !clipped) {
            clipped = test::drawingFramesPaused(ui);
            check(test::requireValue(frame.scrollTo(ui, scroll, 0)) && spacer.enable(false), "Scroll the pending area back into view");
        }
    });
    const bool wayland = host.nativeWindow()->backend == DesktopBackendKind::wayland;
    auto run = host.run();
    check(run.status == Status::ok, "The frame and recovery scenario runs to completion");
    check(idle, "Ten seconds idle after the last frame request");
    check(!wayland || (compositorWaits > 0 && !shortWait), "Wayland waits for compositor release without a 16ms timer");
    check(scrollFrame && calls == scrollFrame + 3 && recovery == 1, "Resume the continuation after explicit rebuild");
    check(recoveredRequests == 1, "Deliver the preserved peer request exactly once");
    check(ordered, "Ordered times and no submissions for callback-only frames");
    check(clipped, "Scrolling out pauses the request");
    check(resumed, "Visibility restoration runs the callback at the advanced time");
    return 0;
}
void checkFaults(DesktopConfig config) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto page = [] { return layout::column({}); };
    auto create = [&](RendererTestHooks& hooks) {
        auto result = LinuxDesktopTest::create(ui, webAppearance(), page, scroll, config, &hooks);
        if (!result.desktop)
            check(result.status == Status::failed && result.failure && result.failure->backend == config.backend,
                "Structured startup failure names the selected backend");
        return result;
    };
    RendererTestHooks hooks;
    hooks.failContext33 = true;
    auto result = create(hooks);
    check(result.failure && result.failure->kind == StartupFailureKind::contextVersion &&
        result.failure->required == u"OpenGL 3.3 core" && result.failure->actual == u"2.1", "Version failure includes both versions");
    hooks = {};
    hooks.fragmentShaderOverride = "invalid shader";
    result = create(hooks);
    check(result.failure && result.failure->kind == StartupFailureKind::shader &&
        !result.failure->message.empty(), "Shader compile failure includes driver message");
    hooks = {};
    hooks.startupResourceError = "resource 中文";
    result = create(hooks);
    check(result.failure && result.failure->kind == StartupFailureKind::resource &&
        result.failure->message == u"resource 中文", "Resource error keeps its Unicode text");

    hooks = {};
    hooks.hideKhrDebug = hooks.hideRobustness = true;
    config.debugContext = DebugContext::on;
    result = create(hooks);
    checkStartup(result);
    auto caps = result.desktop->capabilities();
    check(caps.debugContext && !caps.debugMessages && !caps.resetDetection,
        "Debug context remains available without optional messages or reset detection");
    auto* desktop = result.desktop.get();
    Status status = Status::ok;
    std::thread worker([&] { status = desktop->close().status; });
    worker.join();
    check(status == Status::wrongThread, "Wrong thread cannot close");
    check(desktop->nativeWindow() != nullptr, "Wrong-thread close preserves the window");
    check(bool(desktop->close()), "Owner can close before running");
    check(desktop->run().status == Status::ok && !desktop->nativeWindow(), "Run returns and releases closed window");
    result.desktop.reset();

    hooks = {};
    hooks.resetAtFrame = 1;
    config.debugContext = DebugContext::off;
    int recovered = 0;
    const NativeWindow* reference = nullptr;
    config.onRendererFailed = [&](Desktop& host, const RendererFailure& failure) {
        check(failure.kind == RendererFailureKind::deviceReset, "Run reports a simulated graphics reset");
        check(host.rendererFailed(), "Host enters renderer failure");
        check(bool(host.rebuildRenderer()), "Owner rebuilds renderer explicitly");
        check(!host.rendererFailed() && host.nativeWindow() == reference, "Rebuild preserves the native window reference");
        ++recovered;
        host.close();
    };
    result = create(hooks);
    checkStartup(result);
    reference = result.desktop->nativeWindow();
    check(result.desktop->run().status == Status::ok && recovered == 1, "Run returns after the recovery callback closes");
    hooks = {};
    hooks.errorAtFrame = 1;
    config.onRendererFailed = [](Desktop& host, const RendererFailure&) { host.close(); };
    result = create(hooks);
    checkStartup(result);
    check(result.desktop->run().status == Status::rendererFailed, "Close a failed host");
    auto button = ui.addButton({.id = "recovered"}).value.value();
    auto next = Desktop::create(ui, webAppearance(), [&] { return layout::component(button); }, scroll, config);
    checkStartup(next);
    check(!next.desktop->rendererFailed() && bool(button.focus()), "Replacement host accepts focus");
    bool painted = false;
    LinuxDesktopTest::observeFrames(*next.desktop, [&](const Frame&, const ClientGeometry&) {
        painted = true;
        next.desktop->close();
    });
    check(next.desktop->run().status == Status::ok && painted, "Replacement host paints a frame");
    std::cout << "PASS startup fixtures, close thread, renderer rebuild\n";
}
void concurrentX11Locale(DesktopConfig config) {
    check(config.backend == DesktopBackendKind::x11, "Locale verification requires X11");
    check(std::setlocale(LC_CTYPE, "C") != nullptr, "Select the C locale");
    for (int round = 0; round < 50; ++round) {
        std::barrier start(2);
        auto open = [&](bool& opened) {
            auto uiOwner = test::createUi(); auto& ui = *uiOwner;
            ScrollState scroll;
            start.arrive_and_wait();
            auto host = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
            opened = host.desktop && LinuxDesktopTest::x11InputMethodOpen(*host.desktop);
            start.arrive_and_wait();
        };
        bool first = false, second = false;
        std::jthread worker([&] { open(first); });
        open(second);
        worker.join();
        check(first && second, "Both concurrent desktops open their X11 input method");
        check(std::string_view(std::setlocale(LC_CTYPE, nullptr)) == "C", "Concurrent opens restore LC_CTYPE");
    }
}
void configuredX11Locale(DesktopConfig config) {
    check(config.backend == DesktopBackendKind::x11, "Locale verification requires X11");
    const char* locale = std::setlocale(LC_CTYPE, "C.UTF-8");
    check(locale != nullptr, "Select the application UTF-8 locale");
    const std::string expected(locale);
    std::atomic<bool> changed = false;
    std::barrier ready(2);
    std::jthread observer([&](std::stop_token stop) {
        ready.arrive_and_wait();
        do {
            if (std::string_view(std::setlocale(LC_CTYPE, nullptr)) != expected) changed = true;
        } while (!stop.stop_requested());
    });
    ready.arrive_and_wait();
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto host = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    observer.request_stop();
    observer.join();
    checkStartup(host);
    check(!changed && std::string_view(std::setlocale(LC_CTYPE, nullptr)) == expected,
        "Application LC_CTYPE is preserved during and after opening");
}
void lowVersion(DesktopConfig config) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto result = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(!result.desktop && result.failure && result.failure->backend == config.backend &&
        result.failure->kind == StartupFailureKind::contextVersion, "A driver below minimum GL version fails startup");
    check(result.failure->required == u"OpenGL 3.3 core" && result.failure->actual.starts_with(u"2.1"),
        "Version failure reports the driver version");
    std::cout << "Required " << utf8FromUtf16(result.failure->required) << ", actual "
              << utf8FromUtf16(result.failure->actual) << '\n';
}
void interactive(DesktopConfig config, std::string_view mode) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    ComponentConfig component;
    component.id = "action";
    component.label = u"Activate after first close";
    auto button = ui.addButton(component).value.value();
    const bool wrapper = mode == "wrapper";
    int requests = 0, activations = 0;
    Desktop* desktop = nullptr;
    const NativeWindow* reference = nullptr;
    NativeWindow identity{};
    const auto observe = [&](Desktop& host) {
        const auto* window = host.nativeWindow();
        check(window && window->display && (window->backend == DesktopBackendKind::x11 ?
            window->windowId != 0 && !window->surface :
            window->backend == DesktopBackendKind::wayland && window->surface && !window->windowId),
            "Tagged native reference identifies the display and window");
        check(!config.backend || window->backend == config.backend, "Native reference uses the selected backend");
        if (!reference) {
            reference = window;
            identity = *window;
        }
        check(window == reference && window->backend == identity.backend && window->display == identity.display &&
            window->windowId == identity.windowId && window->surface == identity.surface,
            "Input and close callbacks see the same native window");
        const bool x11 = window->backend == DesktopBackendKind::x11;
        std::cout << "Backend " << (x11 ? "x11" : "wayland") << '\n'
                  << "Window " << (x11 ? window->windowId : wl_proxy_get_id(static_cast<wl_proxy*>(window->surface)))
                  << std::endl;
    };
    check(bool(button.bind([&] {
        if (!wrapper) {
            check(requests == 1, "Activation follows the first close veto");
            observe(*desktop);
        }
        std::cout << "Activated " << ++activations << std::endl;
        return Result{};
    })), "Bind the activation probe");
    auto page = [&] { return layout::column({layout::component(button)}); };
    config.onCloseRequested = [&](Desktop& host) {
        observe(host);
        std::cout << "Close request " << ++requests << std::endl;
        if (wrapper) return CloseDecision::close;
        if (requests == 1) return CloseDecision::keepOpen;
        check(activations == 1, "Window receives input after close veto");
        if (mode == "program") {
            check(bool(host.close()), "Programmatic close bypasses veto");
            return CloseDecision::keepOpen;
        }
        return CloseDecision::close;
    };
    if (wrapper) {
        check(runDesktop(ui, materialAppearance(), page, scroll, config).status == Status::ok,
            "runDesktop returns success on native close");
    } else {
        auto created = Desktop::create(ui, webAppearance(), page, scroll, config);
        checkStartup(created);
        desktop = created.desktop.get();
        observe(*desktop);
        check(bool(desktop->setTitle(u"Isoduo native verification 中文")), "Title update accepted");
        printCapabilities(desktop->capabilities());
        check(desktop->capabilities().debugContext == (config.debugContext == DebugContext::on),
            "Context matches its requested debug mode");
        check(desktop->run().status == Status::ok && !desktop->nativeWindow(), "Run returns and releases window");
    }
    check(activations == 1 && requests == (wrapper ? 1 : 2), "Exact activation and close callback counts");
    std::cout << "PASS " << (identity.backend == DesktopBackendKind::wayland ? "wayland" : "x11") << ' '
              << mode << " activations=" << activations << " requests=" << requests << std::endl;
}
}

int main(int argc, char** argv) {
    const bool rendererCase = argc == 5 && std::string_view(argv[3]) == "--render-backend";
    if (argc != 3 && !rendererCase) {
        std::cerr << "Usage: isoduo_linux_desktop_native <wayland|x11|auto> "
                     "<faults|close|program|wrapper|low-version|locale|configured-locale|retained-item-painting"
                     "|{fault-sweep|first-acquire-retry|frames|ui-stop|page-exception|post-exception|close-exception"
                     "|renderer-exception|first-cause-exception|event-dispatch-error|opengl-debug-error"
                     "|layout-retained|layout-initially-invalid|focus-reveal|pause-during-frame-layout"
                     "|frame-handoff|frame-stop} --render-backend {opengl|vulkan}>\n";
        return 2;
    }
    try {
        DesktopConfig config;
        const std::string_view backend = argv[1], mode = argv[2];
        if (backend == "wayland") config.backend = DesktopBackendKind::wayland;
        else if (backend == "x11") config.backend = DesktopBackendKind::x11;
        else check(backend == "auto", "Backend must be wayland, x11, or auto");
        config.width = 480;
        config.height = 320;
        config.title = u"Isoduo native verification";
        config.debugContext = mode == "program" ? DebugContext::on : DebugContext::off;
        if (rendererCase) {
            config.debugContext = DebugContext::buildDefault;
            config.renderBackend = test::rendererFaultSweep::renderBackend(argv[4]);
            if (mode == "fault-sweep") return test::rendererFaultSweep::run(config);
            if (!config.backend && !std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) return 77;
            if (mode == "first-acquire-retry") {
                check(config.renderBackend == RenderBackendKind::vulkan, "First acquisition retry requires Vulkan");
                for (const auto result : {VK_TIMEOUT, VK_NOT_READY}) {
                    std::cout << "First acquire retry: " << (result == VK_TIMEOUT ? "timeout" : "not ready") << std::endl;
                    using namespace test::rendererFaultSweep;
                    paints(config, [result](auto& hooks) { hooks.acquireResultAtFrame = {1, result}; },
                        [](const auto&, const auto&, const auto& hooks) {
                            check(hooks.acquireResultAtFrame.frame == 0 && hooks.vulkanDrawAttempts > 1,
                                  "The first acquisition defers and a later draw presents");
                        }, PaintInjection::beforeRun);
                }
                return 0;
            }
            if (mode == "ui-stop") return uiStop(config, StopScenario::command);
            if (mode == "page-exception") return uiStop(config, StopScenario::page);
            if (mode == "post-exception") return uiStop(config, StopScenario::post);
            if (mode == "close-exception") return uiStop(config, StopScenario::close);
            if (mode == "renderer-exception") return uiStop(config, StopScenario::renderer);
            if (mode == "first-cause-exception") return uiStop(config, StopScenario::firstCause);
            if (mode == "event-dispatch-error") return uiStop(config, StopScenario::eventDispatch);
            if (mode == "layout-retained") return layoutUsageError(config, false);
            if (mode == "layout-initially-invalid") return layoutUsageError(config, true);
            if (mode == "focus-reveal") return focusReveal(config);
            if (mode == "pause-during-frame-layout") return pauseDuringFrameLayout(config);
            if (mode == "frame-handoff") return frameHandoff(config);
            if (mode == "frame-stop") return uiStop(config, StopScenario::frame);
            if (mode == "opengl-debug-error" && config.renderBackend == RenderBackendKind::openGL)
                return uiStop(config, StopScenario::openGLDebug);
            check(mode == "frames", "Unknown renderer verification mode");
            return applicationFrames(config);
        }
        if (mode == "retained-item-painting") retainedItemPainting();
        else if (mode == "locale") concurrentX11Locale(config);
        else if (mode == "configured-locale") configuredX11Locale(config);
        else if (mode == "faults") checkFaults(config);
        else if (mode == "low-version") lowVersion(config);
        else {
            check(mode == "close" || mode == "program" || mode == "wrapper", "Unknown verification mode");
            interactive(config, mode);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "FAIL non-standard exception escaped the test body\n";
        return 1;
    }
}
