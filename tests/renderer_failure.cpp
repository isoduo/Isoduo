#include "check.hpp"
#include "stop_checks.hpp"
#include "desktop_host.hpp"
#include "core_internal.hpp"
#include "edit_form.hpp"
#include "isoduo/fonts.hpp"
#include "renderer_failure_checks.hpp"
#include "renderer_fault_sweep.hpp"
#include <iostream>
#include <algorithm>
#include <stdexcept>
#include <chrono>
#include <optional>
#include <thread>
#include <objbase.h>
#include <UIAutomation.h>
using namespace isoduo;
using namespace isoduo::detail;
static void check(bool value, const char* what) { if (!value) throw std::runtime_error(what); }

struct StopObservation {
    HWND window = nullptr;
    bool windowAliveAtDiagnostic = false;
    std::vector<RenderDiagnostic> stops;

    void observe(const RenderDiagnostic& event) {
        if (event.kind != DiagnosticKind::uiStopped) return;
        windowAliveAtDiagnostic = IsWindow(window);
        stops.push_back(event);
    }

    void verify(const Ui& ui, const Desktop& desktop, const RunResult& result,
                std::size_t diagnosticsBefore, std::string_view message, std::string_view where = {},
                StopReasonKind kind = StopReasonKind::applicationException) const {
        check(stops.size() == 1 && windowAliveAtDiagnostic, "One stop diagnostic arrives while the window exists");
        check(!IsWindow(window) && !desktop.nativeWindow(), "The stop closes the window before returning");
        test::checkStop(ui, result, stops.front(), diagnosticsBefore, kind, message, where);
    }
};

static int uiStop(RenderBackendKind backend) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto button = ui.addButton({.id = "stop", .label = u"Stop"}).value.value();
    constexpr auto message = "posted button command failed";
    check(bool(button.bind([=]() -> Result { throw std::runtime_error(message); })), "Bind the throwing command");
    int otherCallbacks = 0;
    StopObservation observation;
    const auto diagnosticsBefore = ui.diagnostics().size();
    DesktopConfig config;
    config.renderBackend = backend;
    config.onDiagnostic = [&](const RenderDiagnostic& event) { observation.observe(event); };
    config.onCloseRequested = [&](Desktop&) { ++otherCallbacks; return CloseDecision::keepOpen; };
    config.onRendererFailed = [&](Desktop&, const RendererFailure&) { ++otherCallbacks; };
    auto created = Desktop::create(ui, webAppearance(), [button] { return layout::component(button); }, scroll, config);
    if (backend == RenderBackendKind::vulkan && created.failure &&
        (created.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         created.failure->kind == StartupFailureKind::contextVersion)) return 77;
    check(bool(created.desktop), "Create the stop test window");
    auto& desktop = *created.desktop;
    observation.window = static_cast<HWND>(desktop.nativeWindow());
    Status command = Status::ok;
    check(bool(desktop.post([&] { command = button.invoke().status; })), "Post the throwing command");
    bool laterWork = false;
    check(bool(desktop.post([&] { laterWork = true; desktop.close(); })), "Post fallback close");
    const auto result = desktop.run();
    check(command == Status::failed, "The button command failed");
    observation.verify(ui, desktop, result, diagnosticsBefore, message);
    check(otherCallbacks == 0 && !laterWork, "Stopping bypasses other application handlers");
    return 0;
}

// Spec #206, cases 2-2 and 2-5 (Q9).
static int applicationException(RenderBackendKind backend, std::string_view where) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    StopObservation observation;
    const auto diagnosticsBefore = ui.diagnostics().size();
    const auto message = where == "post" ? "" : "application callback failed";
    DesktopConfig config;
    config.renderBackend = backend;
    config.onDiagnostic = [&](const RenderDiagnostic& event) { observation.observe(event); };
    int calls = 0;
    auto page = [&] {
        if (where == "page") {
            ++calls;
            throw std::runtime_error(message);
        }
        return layout::column({});
    };
    if (where == "onCloseRequested") config.onCloseRequested = [&](Desktop&) -> CloseDecision {
        ++calls;
        throw std::runtime_error(message);
    };
    RendererTestHooks hooks;
    if (where == "onRendererFailed") {
        if (backend == RenderBackendKind::vulkan) hooks.submitResultAtFrame = {1, -2};
        else hooks.errorAtFrame = 1;
        config.onRendererFailed = [&](Desktop&, const RendererFailure& failure) {
            check(failure.kind == RendererFailureKind::frameError, "Deliver the injected frame error");
            ++calls;
            throw std::runtime_error(message);
        };
    }
    auto created = config.onRendererFailed
        ? DesktopHost::createForTest(ui, webAppearance(), page, scroll, config, &hooks)
        : Desktop::create(ui, webAppearance(), page, scroll, config);
    if (backend == RenderBackendKind::vulkan && created.failure &&
        (created.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         created.failure->kind == StartupFailureKind::contextVersion)) return 77;
    check(bool(created.desktop), "Create the application exception test window");
    auto& desktop = *created.desktop;
    observation.window = static_cast<HWND>(desktop.nativeWindow());
    bool laterWork = false;
    if (where == "post") {
        check(bool(desktop.post([&] { ++calls; throw 214; })), "Post the throwing work");
        check(bool(desktop.post([&] { laterWork = true; desktop.close(); })), "Post fallback close");
    }
    if (where == "onCloseRequested")
        check(PostMessageW(observation.window, WM_CLOSE, 0, 0), "Queue a close request");
    auto result = desktop.run();
    check(calls == 1, "The desktop called the throwing application callback");
    observation.verify(ui, desktop, result, diagnosticsBefore, message, where);
    check(!laterWork, "Stopping discards later posted work");
    return 0;
}

// Spec #206, cases 2-3 and 2-4 (Q7).
static int layoutUsage(RenderBackendKind backend, bool initiallyInvalid) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto original = ui.addButton({.id = "original", .label = u"Original"}).value.value();
    auto replacement = ui.addButton({.id = "replacement", .label = u"Replacement"}).value.value();
    auto missing = ui.addButton({.id = "missing", .label = u"Missing"}).value.value();
    if (initiallyInvalid) check(bool(missing.remove()), "Make the first layout invalid");
    int originalClicks = 0;
    int replacementClicks = 0;
    check(bool(original.bind([&] { ++originalClicks; return Result{}; })), "Bind the original button");
    check(bool(replacement.bind([&] { ++replacementClicks; return Result{}; })), "Bind the replacement button");

    int usageErrors = 0;
    DesktopConfig config;
    config.renderBackend = backend;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind == DiagnosticKind::usageError && event.operationId == "arrange" && event.uiEnvironment == &ui)
            ++usageErrors;
    };
    bool recovered = false;
    auto created = Desktop::create(ui, webAppearance(), [&] {
        if (recovered) return layout::component(replacement);
        return layout::column({layout::component(original), layout::component(missing)});
    }, scroll, config);
    if (backend == RenderBackendKind::vulkan && created.failure &&
        (created.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         created.failure->kind == StartupFailureKind::contextVersion)) return 77;
    check(bool(created.desktop), "Create the layout usage test window");
    auto& desktop = *created.desktop;
    const auto caps = desktop.capabilities();
    check(caps.renderBackend == backend, "Use the requested renderer");
    std::cout << "Renderer: " << std::string(caps.renderer.begin(), caps.renderer.end()) << " / "
              << std::string(caps.vendor.begin(), caps.vendor.end()) << " / "
              << std::string(caps.version.begin(), caps.version.end()) << '\n';
    const auto window = static_cast<HWND>(desktop.nativeWindow());
    const auto paint = [&] {
        InvalidateRect(window, nullptr, FALSE);
        UpdateWindow(window);
    };
    const auto click = [&] {
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
        SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
    };

    int clicksWithInvalidPage = 0;
    bool originalVisible = false;
    bool removed = initiallyInvalid;
    check(bool(desktop.post([&] {
        if (!initiallyInvalid) {
            paint();
            click();
            removed = bool(missing.remove());
        }
        paint();
        const auto snapshot = original.describe();
        originalVisible = snapshot && snapshot.value->visible;
        click();
        clicksWithInvalidPage = originalClicks;
        recovered = true;
        paint();
        click();
        desktop.close();
    })), "Queue layout changes and native clicks");
    const auto result = desktop.run();
    check(result.status == Status::ok && !result.stop && !result.failure && !ui.stopReason(),
          "The desktop runs to a normal close after a layout usage error");
    check(removed, "Remove the button referenced by the invalid page");
    check(usageErrors > 0, "The desktop reports an arrange usage error");
    if (initiallyInvalid)
        check(!originalVisible && clicksWithInvalidPage == 0, "An invalid first layout has no visible or clickable button");
    else
        check(clicksWithInvalidPage == 2, "The last valid button remains clickable during an invalid layout");
    check(originalClicks == clicksWithInvalidPage && replacementClicks == 1, "The next valid layout becomes clickable");
    return 0;
}

// Spec #206, case 3-2 (Q9).
static int windowProcedureError(RenderBackendKind backend) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    StopObservation observation;
    const auto diagnosticsBefore = ui.diagnostics().size();
    DesktopConfig config;
    config.renderBackend = backend;
    config.onDiagnostic = [&](const RenderDiagnostic& event) { observation.observe(event); };
    RendererTestHooks hooks;
    auto created = DesktopHost::createForTest(ui, webAppearance(), [] { return layout::column({}); },
                                              scroll, config, &hooks);
    if (backend == RenderBackendKind::vulkan && created.failure &&
        (created.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         created.failure->kind == StartupFailureKind::contextVersion)) return 77;
    check(bool(created.desktop), "Create the window procedure error test window");
    auto& desktop = *created.desktop;
    observation.window = static_cast<HWND>(desktop.nativeWindow());
    hooks.internalErrorOnce = RendererTestHooks::InternalErrorSite::windowProcedure;
    bool ranWork = false;
    check(bool(desktop.post([&] { ranWork = true; desktop.close(); })), "Wake the window and queue a fallback close");
    const auto result = desktop.run();
    observation.verify(ui, desktop, result, diagnosticsBefore, "Injected window procedure failure", {},
                       StopReasonKind::internalError);
    check(!ranWork, "Stopping discards the queued work");
    return 0;
}

// Spec #206, case 3-3. The UIA client runs this host in a separate process.
static int uiaProviderError() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto field = ui.addTextField({.id = "uia.failure.field", .value = u"UIA fixture"}).value.value();
    StopObservation observation;
    const auto diagnosticsBefore = ui.diagnostics().size();
    const auto uiThread = GetCurrentThreadId();
    bool stoppedOnUiThread = false;
    DesktopConfig config;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind == DiagnosticKind::uiStopped) stoppedOnUiThread = GetCurrentThreadId() == uiThread;
        observation.observe(event);
    };
    RendererTestHooks hooks;
    hooks.internalErrorOnce = RendererTestHooks::InternalErrorSite::uiaProvider;
    auto created = DesktopHost::createForTest(ui, webAppearance(), [field] { return layout::component(field); },
                                              scroll, config, &hooks);
    check(bool(created.desktop), "Create the UIA provider error test window");
    auto& desktop = *created.desktop;
    observation.window = static_cast<HWND>(desktop.nativeWindow());
    const auto result = desktop.run();
    observation.verify(ui, desktop, result, diagnosticsBefore, "Injected UIA provider failure", "UIA provider",
                       StopReasonKind::internalError);
    check(stoppedOnUiThread, "The stop diagnostic arrives on the UI thread");
    std::cout << "UIA provider stop order and reason verified on the UI thread\n";
    return 0;
}

// Spec #206, case 3-5 (Q11).
static int externalCallbackError(RenderBackendKind backend, RendererTestHooks::InternalErrorSite site) {
    const bool uiaWorker = site == RendererTestHooks::InternalErrorSite::uiaWorker;
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    StopObservation observation;
    const auto owner = std::this_thread::get_id();
    const auto diagnosticsBefore = ui.diagnostics().size();
    bool onOwner = true;
    int otherCallbacks = 0;
    DesktopConfig config;
    config.renderBackend = backend;
    config.debugContext = uiaWorker ? DebugContext::off : DebugContext::on;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind == DiagnosticKind::uiStopped) onOwner &= std::this_thread::get_id() == owner;
        observation.observe(event);
    };
    config.onCloseRequested = [&](Desktop&) { ++otherCallbacks; return CloseDecision::close; };
    config.onRendererFailed = [&](Desktop& desktop, const RendererFailure&) { ++otherCallbacks; desktop.close(); };
    RendererTestHooks hooks;
    auto created = DesktopHost::createForTest(ui, webAppearance(), [] { return layout::column({}); }, scroll, config, &hooks);
    if (backend == RenderBackendKind::vulkan && created.failure &&
        (created.failure->kind == StartupFailureKind::renderBackendUnavailable ||
         created.failure->kind == StartupFailureKind::contextVersion)) return 77;
    check(bool(created.desktop), "Create the callback error test window");
    auto& desktop = *created.desktop;
    if (!uiaWorker && !desktop.capabilities().debugMessages) {
        std::cout << "OpenGL KHR_debug callback unavailable\n";
        return 77;
    }
    observation.window = static_cast<HWND>(desktop.nativeWindow());
    check(SetTimer(observation.window, 221, 5000, [](HWND window, UINT, UINT_PTR id, DWORD) {
        KillTimer(window, id);
        PostMessageW(window, WM_CLOSE, 0, 0);
    }) != 0, "Arm fallback close");
    hooks.internalErrorOnce = site;
    if (uiaWorker) {
        check(PostMessageW(observation.window, WM_GETOBJECT, 0, UiaRootObjectId), "Request the UIA root");
    } else {
        hooks.misuseOnce = true;
    }
    const auto result = desktop.run();
    observation.verify(ui, desktop, result, diagnosticsBefore,
                       uiaWorker ? "Injected UIA worker failure" : "Injected OpenGL debug callback failure",
                       uiaWorker ? "UIA worker" : "OpenGL debug callback", StopReasonKind::internalError);
    check(onOwner && otherCallbacks == 0, "The UI thread delivers the stop and bypasses other application handlers");
    check(desktop.post([] {}).status == Status::failed, "The stopped desktop rejects work after teardown");
    return 0;
}

static void diagnostics(const Appearance& appearance) {
    editForm::Form form;
    RendererTestHooks hooks; hooks.hideKhrDebug=true;
    auto created=DesktopHost::createForTest(form.ui,appearance,[&]{return form.page();},form.scroll,{},&hooks);
    check(created.desktop && !created.desktop->capabilities().debugMessages, "DG02 hidden debug");
    editForm::Form debugForm;
    RendererTestHooks debugHooks; debugHooks.misuseOnce=true;
    DesktopConfig options; options.debugContext=DebugContext::on;
    std::vector<RenderDiagnostic> events; auto owner=std::this_thread::get_id(); bool rightThread=true;
    options.onDiagnostic=[&](const RenderDiagnostic& event) { rightThread &= std::this_thread::get_id()==owner; events.push_back(event); };
    DesktopHost host(debugForm.ui,appearance,[&]{return debugForm.page();},debugForm.scroll,options,false,true,&debugHooks);
    check(host.capabilities().debugMessages,"DG01 KHR_debug available");
    host.paint(); host.pump();
    bool found=false;
    for (const auto& event:events) if (event.kind==DiagnosticKind::apiMisuse && event.backend==u"OpenGL" && event.nativeCode && !event.nativeMessage.empty() && !event.sourceTime && event.receivedAt.time_since_epoch().count()) found=true;
    check(found && rightThread,"DG01 debug event");
}
static void startup(const Appearance& appearance) {
    diagnostics(appearance);
    {
        editForm::Form form;
        RendererTestHooks hooks; hooks.startupResourceError = "resource \xe4\xb8\xad\xe6\x96\x87";
        auto result = DesktopHost::createForTest(form.ui, appearance, [&] { return form.page(); }, form.scroll, {}, &hooks);
        check(!result.desktop && result.failure && result.failure->kind == StartupFailureKind::resource && result.failure->message == u"resource 中文", "startup resource error preserves kind and UTF-8");
        auto next = Desktop::create(form.ui, appearance, [&] { return form.page(); }, form.scroll);
        check(bool(next.desktop), "Retry creation after a resource error");
        auto page = [&] { return form.page(); };
        auto duplicate = Desktop::create(form.ui, appearance, page, form.scroll);
        check(duplicate.status == Status::busy && !duplicate.desktop && !duplicate.failure, "Second desktop refused");
        check(runDesktop(form.ui, appearance, page, form.scroll).status == Status::busy, "Second run refused");
        bool pasted = false;
        next.desktop->post([&] {
            auto field = form.handles.name;
            pasted = field.setValue(u"abc") && field.focus() && field.select(0, 3) && field.copy() &&
                field.select(3, 3) && access(form.ui).pasteClipboard(form.ids().name) && field.draft().value == u"abcabc";
            next.desktop->close();
        });
        check(next.desktop->run().status == Status::ok && pasted, "Retried desktop paints, processes work and pastes");
    }
    for (int mode=0; mode<2; ++mode) {
        editForm::Form form;
        RendererTestHooks hooks; hooks.hideKhrDebug=true;
        if (mode==0) hooks.fragmentShaderOverride="invalid shader"; else hooks.failContext33=true;
        auto created=DesktopHost::createForTest(form.ui,appearance,[&]{return form.page();},form.scroll,{},&hooks);
        auto e=created.failure;
        bool rejected = !created.desktop && e && (mode==0 ? e->kind==StartupFailureKind::shader && !e->message.empty()
                : e->kind==StartupFailureKind::contextVersion && e->required==u"OpenGL 3.3 core" && !e->actual.empty());
        check(rejected,mode==0 ? "RF01" : "RF02");
    }
    editForm::Form form;
    RendererTestHooks hooks; hooks.hideRobustness=true;
    auto created=DesktopHost::createForTest(form.ui,appearance,[&]{return form.page();},form.scroll,{},&hooks);
    check(created.desktop && !created.desktop->capabilities().resetDetection, "RF05 unavailable reset detection");
}
static void closeRequest(const Appearance& appearance) {
    editForm::Form form;
    int calls = 0;
    DesktopConfig options;
    options.onCloseRequested = [&](Desktop& desktop) {
        ++calls;
        SendMessageW(static_cast<HWND>(desktop.nativeWindow()), WM_CLOSE, 0, 0);
        return CloseDecision::keepOpen;
    };
    auto created = Desktop::create(form.ui, appearance, [&]{ return form.page(); }, form.scroll, options);
    check(bool(created.desktop), "close desktop creation");
    auto hwnd = static_cast<HWND>(created.desktop->nativeWindow());
    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    check(calls == 1 && IsWindow(hwnd), "veto and reentrant close");
    SendMessageW(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
    check(calls == 2 && IsWindow(hwnd), "system close goes through same veto");
    SendMessageW(hwnd, WM_SYSKEYDOWN, VK_F4, 1LL << 29);
    check(calls == 3 && IsWindow(hwnd), "Alt F4 goes through same veto");
    Status status = Status::ok;
    std::thread worker([&] { status = created.desktop->close().status; }); worker.join();
    check(status == Status::wrongThread, "close requires UI thread");
    check(bool(created.desktop->close()), "explicit close");
    check(created.desktop->run().status == Status::ok, "explicit close run result");
    editForm::Form defaultForm;
    auto automatic=Desktop::create(defaultForm.ui, appearance, [&]{ return defaultForm.page(); }, defaultForm.scroll);
    check(bool(automatic.desktop), "default close desktop");
    PostMessageW(static_cast<HWND>(automatic.desktop->nativeWindow()), WM_CLOSE, 0, 0);
    check(automatic.desktop->run().status==Status::ok, "default request closes");
    editForm::Form callbackForm; DesktopConfig callbackOptions;
    callbackOptions.onCloseRequested=[](Desktop& desktop) { desktop.close(); return CloseDecision::keepOpen; };
    auto callback=Desktop::create(callbackForm.ui, appearance, [&]{ return callbackForm.page(); }, callbackForm.scroll, callbackOptions);
    check(bool(callback.desktop), "callback close desktop");
    PostMessageW(static_cast<HWND>(callback.desktop->nativeWindow()), WM_CLOSE, 0, 0);
    check(callback.desktop->run().status==Status::ok, "close inside callback takes effect");
}
static void titleUpdates(const Appearance& appearance) {
    editForm::Form form;
    DesktopConfig options; options.title = u"Initial title for test";
    auto created = Desktop::create(form.ui, appearance, [&]{return form.page();}, form.scroll, options);
    check(bool(created.desktop), "title test desktop");
    auto window = FindWindowW(nullptr, L"Initial title for test");
    check(window != nullptr, "find test window");
    check(bool(created.desktop->setTitle(u"Updated title")), "set title");
    wchar_t text[64]{}; GetWindowTextW(window, text, 64);
    check(std::wstring(text) == L"Updated title", "native title updated");
    check(created.desktop->setTitle(u"Bad\nTitle").status == Status::invalidValue, "reject multiline title");
    Status status = Status::ok;
    std::thread worker([&] { status=created.desktop->setTitle(u"Other thread").status; }); worker.join();
    check(status == Status::wrongThread, "title requires UI thread");
}
static void publicLifecycle(const Appearance& appearance, bool handled) {
    editForm::Form form;
    editForm::Form other;
    DesktopHost otherHost(other.ui,appearance,[&]{return other.page();},other.scroll,{},false,true);
    check(bool(form.handles.name.setValue(u"workstation A")), "prepare public draft");
    RendererTestHooks hooks; hooks.errorAtFrame=1; hooks.failRebuildOnce=handled;
    DesktopConfig options;
    int callbacks=0, closeCalls=0;
    options.onCloseRequested=[&](Desktop&) { ++closeCalls; return CloseDecision::keepOpen; };
    if (handled) options.onRendererFailed=[&](Desktop& desktop, const RendererFailure& failure) {
        ++callbacks;
        SendMessageW(static_cast<HWND>(desktop.nativeWindow()), WM_SYSKEYDOWN, VK_F4, 1LL << 29);
        check(closeCalls==1, "Alt F4 requests close during renderer failure");
        check(failure.kind==RendererFailureKind::frameError, "public failure kind");
        check(bool(desktop.setTitle(u"Title during failure")), "title works during renderer failure");
        check(rendererFailurePreservesDraft(form.handles.name,u"workstation A"), "public draft protected");
        check(form.ui.semantics().text(form.ids().name).value == u"workstation A" &&
              rendererFailureRejectsInvoke(form.ui.semantics(), {form.ids().apply}, [&] { return form.applies(); }),
              "SEM12 semantic read and admission during renderer failure");
        check(desktop.rebuildRenderer().status==Status::failed && desktop.rendererFailed(), "public rebuild failure");
        hooks.errorAtFrame=0;
        check(bool(desktop.rebuildRenderer()), "public rebuild succeeds");
        check(bool(form.ui.semantics().perform({form.ids().apply}, Verb::invoke)) && form.applies() == 1,
              "SEM12 semantic invoke resumes after renderer rebuild");
        PostQuitMessage(0);
    };
    auto created=DesktopHost::createForTest(form.ui,appearance,[&]{return form.page();},form.scroll,options,&hooks);
    check(bool(created.desktop), "public desktop creation");
    auto result=created.desktop->run();
    check(handled ? result.status==Status::ok && callbacks==1 : result.status==Status::rendererFailed && result.failure && result.failure->kind==RendererFailureKind::frameError, "public run result");
    check(form.handles.name.draft().value==u"workstation A", "public retained draft");
    check(IsWindow(otherHost.window()) != FALSE, "other host remains open");
    if (!handled) {
        auto next = Desktop::create(form.ui, appearance, [&] { return form.page(); }, form.scroll);
        check(next.desktop && !next.desktop->rendererFailed(), "Replacement host starts healthy");
        check(bool(form.handles.name.setValue(u"recovered")), "Replacement host accepts edits");
        UpdateWindow(static_cast<HWND>(next.desktop->nativeWindow()));
        next.desktop->post([&] { next.desktop->close(); });
        check(next.desktop->run().status == Status::ok, "Replacement host paints and closes");
    }
}
static void failure(const Appearance& appearance, bool reset, bool handled, bool modal = false, bool vulkan = false) {
    editForm::Form form(editForm::defaultIds(), true);
    auto original=form.handles.name.draft().value;
    check(bool(form.handles.name.setValue(u"workstation A")), "prepare draft");
    check(bool(form.handles.name.focus()) && bool(form.handles.name.select(0,11)), "prepare selection");
    if (modal) check(bool(form.handles.dialog.open(form.handles.name)), "prepare modal");
    auto selection=access(form.ui).editSnapshot(form.ids().name)->selection;
    RendererTestHooks hooks; hooks.hideKhrDebug=true; hooks.errorAtFrame=reset?0:2; hooks.resetAtFrame=reset?2:0; hooks.failRebuildOnce=handled;
    DesktopConfig config;
    if (vulkan) {
        config.renderBackend = RenderBackendKind::vulkan;
        hooks.submitResultAtFrame = {1,reset ? -4 : -2};
    }
    DesktopHost host(form.ui,appearance,[&]{return form.page();},form.scroll,config,false,false,&hooks);
    auto before=host.compareGpu(640,480,1.f);
    check(before.passed, "pre-failure comparison");
    int callbacks=0;
    const auto owner=std::this_thread::get_id();
    if (handled) host.onRendererFailure([&](const RendererFailure& f) {
        ++callbacks;
        check(std::this_thread::get_id()==owner, "notification on UI thread");
        check(f.kind==(reset?RendererFailureKind::deviceReset:RendererFailureKind::frameError), "failure kind");
        check(rendererFailurePreservesDraft(form.handles.name,u"workstation A"), "failed edit preserves draft");
        check(access(form.ui).editSnapshot(form.ids().name)->selection.anchor==selection.anchor && access(form.ui).editSnapshot(form.ids().name)->selection.caret==selection.caret, "selection preserved");
        check(rendererFailureOmitsInteractiveVerbs(test::requireValue(form.handles.name.describe())), "failed focus, editing and selection verbs omitted");
        check(form.handles.dialog.open().status==Status::rendererFailed, "dialog blocked");
        check(host.rebuildRenderer().status==Status::failed && host.rendererFailed(), "RF07 failed rebuild");
    });
    host.paint();
    check(host.rendererFailed(), "immediate failure");
    SendMessageW(host.window(),WM_CHAR,L'X',0);
    SendMessageW(host.window(),WM_KEYDOWN,VK_BACK,0);
    SendMessageW(host.window(),WM_KEYDOWN,VK_TAB,0);
    check(form.handles.name.draft().value==u"workstation A", "native input blocked");
    if (handled && GetEnvironmentVariableW(L"CI", nullptr, 0)) {
        ShowWindow(host.window(),SW_SHOW); SetForegroundWindow(host.window()); SetFocus(host.window());
        check(GetForegroundWindow()==host.window(), "RF03 foreground window");
        INPUT inputs[4]{};
        inputs[0].type=INPUT_KEYBOARD; inputs[0].ki.wVk='X';
        inputs[1]=inputs[0]; inputs[1].ki.dwFlags=KEYEVENTF_KEYUP;
        inputs[2].type=INPUT_KEYBOARD; inputs[2].ki.wVk=VK_BACK;
        inputs[3]=inputs[2]; inputs[3].ki.dwFlags=KEYEVENTF_KEYUP;
        check(SendInput(4,inputs,sizeof(INPUT))==4, "RF03 SendInput");
        host.pump();
        check(form.handles.name.draft().value==u"workstation A", "RF03 SendInput blocked");
    }
    if (handled) {
        host.pump(); check(callbacks==1, "single notification");
        if (!reset && !modal) {
            auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while (std::chrono::steady_clock::now()<deadline) { host.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
            check(hooks.rebuildAttempts==1 && host.rendererFailed(), "RF07 no automatic retry");
        }
        check(bool(host.rebuildRenderer()) && !host.rendererFailed(), "RF07 recovery");
        host.paint(); check(!host.rendererFailed(), "recovered paint");
        auto after=host.compareGpu(640,480,1.f);
        check(after.passed && compareImages(before.actual,after.actual,{}).differentPixels*200 <= 640u*480u, "recovered image");
        if (!modal) check(bool(form.handles.name.undo()) && form.handles.name.draft().value==original, "undo history preserved");
    }
    else { host.run(); check(host.rendererFailure()->kind==RendererFailureKind::frameError, "RF04 result"); host.close(); check(test::requireValue(form.handles.name.describe()).value==u"workstation A", "RF04 retained draft"); }
}
// Messages that arrive during a failure leave the frozen frame's overlays alone. What the session itself keeps and
// resumes across a failure is checked in tests/host_session_ime_recovery.cpp.
static void frozenOverlays(const Appearance& appearance) {
    editForm::Form form(editForm::defaultIds(), true);
    RendererTestHooks hooks; hooks.errorAtFrame = 1;
    DesktopHost host(form.ui, appearance, [&] { return form.page(); }, form.scroll, {}, false, true, &hooks);
    auto& state = access(form.ui);
    std::uint64_t now = 1000;
    state.tooltipClock([&] { return now; });
    state.windowActive(true);
    check(bool(form.handles.tabs.activate({"v03"})), "tooltip page");
    state.setSystemKeyboardCues(true);  // a focus tooltip needs the indicator state to be on
    check(bool(form.handles.progressHalf.focus()), "tooltip source focus");
    now += 10000; state.tooltipTime(now);
    check(test::requireValue(form.handles.progressTip.visible()), "tooltip shown before failure");
    host.paint();
    check(host.rendererFailed(), "overlay test failure");
    SendMessageW(host.window(), WM_TIMER, sessionTimer, 0);
    check(test::requireValue(form.handles.progressTip.visible()), "tooltip remains visible during failure");
    hooks.errorAtFrame = 0;
    check(bool(host.rebuildRenderer()), "overlay test recovery");
    editForm::Form dropdownForm(editForm::defaultIds(), true);
    RendererTestHooks wheelHooks; wheelHooks.errorAtFrame = 1;
    DesktopHost wheelHost(dropdownForm.ui, appearance, [&] { return layout::component(dropdownForm.handles.region); }, dropdownForm.scroll, {}, false, true, &wheelHooks);
    check(bool(dropdownForm.handles.region.open()), "dropdown opened before failure");
    wheelHost.paint();
    check(wheelHost.rendererFailed(), "wheel test failure");
    check(test::requireValue(dropdownForm.handles.region.describe()).expanded, "dropdown remains open immediately after failure");
    SendMessageW(wheelHost.window(), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    check(test::requireValue(dropdownForm.handles.region.describe()).expanded, "wheel preserves dropdown during failure");
}
// What the Win32 window itself does when the session drops what was in flight: the held drag gives up the capture and
// the failed frame leaves no observations. What the session drops is checked in tests/host_session.cpp.
static void inFlightAtFailure(const Appearance& appearance) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    std::u16string model = u"Station";
    auto name = ui.addTextField({.id="name", .label=u"Name"}).value.value();
    check(bool(name.connectSource({[&] { return model; }, test::ignoreNotifications})) &&
          bool(name.connectImmediate([&](const Change<TextFieldHandle>& change) { model = change.value; return Result{}; })),
          "in-flight field connection");
    ScrollState scroll; RendererTestHooks hooks;
    DesktopHost host(ui, appearance, [&] { return layout::component(name); }, scroll, {}, false, true, &hooks);
    host.observePaint(true);
    host.paint();
    check(!host.rendererFailed() && !host.paintObservations().empty(), "in-flight first frame");
    const auto text = host.frame().find(name)->view.text;
    SendMessageW(host.window(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(text.x + 2, text.y + text.h / 2));
    check(GetCapture() == host.window(), "in-flight press holds the capture");
    hooks.contextLostAtFrame = 1;
    host.paint();
    check(host.rendererFailed(), "in-flight failure");
    check(GetCapture() != host.window(), "renderer failure releases the capture");
    check(host.paintObservations().empty(), "renderer failure drops the failed frame");
}
// A command runs a modal loop, in which an unhandled renderer failure closes the host. The click it came from then
// ends without asking anything of the claim the host gave up (HostSession's part is in host_session_pointer.cpp).
static void commandClosesTheHost(const Appearance& appearance) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto button = ui.addButton({.id = "go", .label = u"Go"}).value.value();
    ScrollState scroll; RendererTestHooks hooks;
    DesktopHost host(ui, appearance, [&] { return layout::component(button); }, scroll, {}, false, true, &hooks);
    host.paint();
    check(!host.rendererFailed(), "command-close first frame");
    const auto window = host.window();
    bool closed = false;
    check(bool(button.bind([&] {
        hooks.contextLostAtFrame = 1;
        host.paint(); // in a modal loop of the command
        host.pump();  // which then delivers the failure
        closed = !host.window();
        return Result{};
    })), "command-close binding");
    const auto bounds = host.frame().find(button)->bounds;
    const auto point = MAKELPARAM(bounds.x + bounds.w / 2, bounds.y + bounds.h / 2);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(window, WM_LBUTTONUP, 0, point);
    check(closed && !IsWindow(window), "the unhandled failure closes the host during the command");
    check(!ui.stopReason() && GetCapture() == nullptr, "the click ends without a stop or a held capture");
}
// What the real window keeps of PS10: no frame is drawn while the renderer is down, and the first frame the rebuilt
// renderer draws uses the stored presentation (real font and density metrics, dark text color, CPU and GPU agreeing).
// That the failed renderer accepts the presentation, refuses an invalid one without a change and refuses the component
// that writes it, and that the first layout after the rebuild uses it, are checked on a fake window in
// tests/host_session_ime_recovery.cpp (presentationDuringARendererFailureIsKeptAndUsedAfterTheRebuild) and
// tests/tests.cpp (rendererFailureAdmission).
static void presentationDuringFailure(const Appearance& appearance) {
    editForm::Form form(editForm::defaultIds(), true);
    check(bool(form.handles.name.setValue(u"Station W")), "PS10 prepare Latin text");
    RendererTestHooks hooks; hooks.errorAtFrame = 1;
    DesktopHost host(form.ui, appearance, [&] { return form.page(); }, form.scroll, {}, false, true, &hooks);
    host.forceScale(1.f); host.clientSize(960, 720);
    host.paint();
    check(host.rendererFailed(), "PS10 simulated failure");
    int frames = host.frames();
    auto settings = form.ui.presentation();
    settings.textSize = 28; settings.variant = ThemeVariant::dark(); settings.density = Density::compact;
    const auto& families = test::requireValue(systemFontCatalog())->families();
    auto font = std::find_if(families.begin(), families.end(), [](const FontFamily& family) { return family.key != u"Segoe UI"; });
    settings.fontFamily = font == families.end() ? u"Isoduo missing PS10 font" : font->key;
    check(bool(form.ui.setPresentation(settings)), "PS10 settings stored while failed");  // setup for the frames below
    host.paint();
    check(host.frames() == frames && host.rendererFailed(), "PS10 failure suppresses drawing");
    hooks.errorAtFrame = 0;
    check(bool(host.rebuildRenderer()), "PS10 rebuild");
    host.observePaint(true);
    host.paint();
    auto field = host.frame().find(form.handles.name);
    auto dark = test::requireValue(appearance.palette(ThemeVariant::dark())).text;
    bool darkText = std::any_of(host.paintObservations().begin(), host.paintObservations().end(), [&](const auto& event) {
        return event.type == PaintObservation::Type::text && event.visible && event.color.r == dark.r && event.color.g == dark.g && event.color.b == dark.b;
    });
    check(host.frames() == frames + 1 && !host.rendererFailed() && field && field->textSize == 28 && darkText && form.ui.presentation() == settings,
          "PS10 first recovered frame uses stored presentation");
    editForm::Form reference(editForm::defaultIds(), true);
    check(bool(reference.handles.name.setValue(u"Station W")), "PS10 reference Latin text");
    check(bool(reference.ui.setPresentation(settings)), "PS10 reference settings");
    DesktopHost referenceHost(reference.ui, appearance, [&] { return reference.page(); }, reference.scroll, {}, false, true);
    referenceHost.forceScale(1.f); referenceHost.clientSize(960, 720); referenceHost.paint();
    auto expected = referenceHost.frame().find(reference.handles.name);
    check(expected && field->bounds.w == expected->bounds.w && field->bounds.h == expected->bounds.h &&
          field->textField.editor == expected->textField.editor && field->run.width == expected->run.width,
          "PS10 first recovered frame matches independently configured font and density");
    auto comparison = host.compareGpu(960, 720, 1.f);
    check(bool(comparison), "PS10 recovered CPU/GPU frame comparison");
}
// A real TDR without a robust context: every error query afterwards answers GL_CONTEXT_LOST.
// The frame must end as a device reset (not spin collecting errors) and the host must recover.
static void contextLost(const Appearance& appearance) {
    editForm::Form form(editForm::defaultIds(), true);
    RendererTestHooks hooks; hooks.hideKhrDebug=true; hooks.hideRobustness=true; hooks.contextLostAtFrame=2;
    DesktopHost host(form.ui,appearance,[&]{return form.page();},form.scroll,{},false,false,&hooks);
    check(host.compareGpu(640,480,1.f).passed, "context-lost pre-failure comparison");
    std::optional<RendererFailure> seen;
    host.onRendererFailure([&](const RendererFailure& f) { seen=f; });
    auto start=std::chrono::steady_clock::now();
    host.paint();
    check(std::chrono::steady_clock::now()-start < std::chrono::seconds(5), "TD01 a lost context ends the frame promptly");
    check(host.rendererFailed() && host.rendererFailure()->kind==RendererFailureKind::deviceReset &&
          host.rendererFailure()->nativeCode==0x0507, "TD01 a lost context is reported as a device reset");
    host.pump(); check(seen && seen->kind==RendererFailureKind::deviceReset, "TD01 the application is told once");
    check(bool(host.rebuildRenderer()) && !host.rendererFailed(), "TD01 rebuild after a lost context");
    host.paint(); check(!host.rendererFailed(), "TD01 recovered paint");
}
static void zeroExtentRecovery(DesktopConfig config) {
    editForm::Form form;
    RendererTestHooks hooks;
    hooks.submitResultAtFrame = {1, -4};
    bool recovered = false;
    config.onRendererFailed = [&](Desktop& desktop, const RendererFailure&) {
        hooks.failImageCreationOnce = true;
        auto failed = desktop.rebuildRenderer();
        check(failed.status == Status::failed && failed.message == u"vkCreateImage: VK_ERROR_OUT_OF_DEVICE_MEMORY" &&
              desktop.rendererFailed(), "Atlas image allocation must succeed before recovery completes");
        hooks.zeroSurfaceExtentOnce = true;
        recovered = desktop.rebuildRenderer() && !desktop.rendererFailed();
        desktop.close();
    };
    auto created = DesktopHost::createForTest(form.ui, webAppearance(), [&]{ return form.page(); }, form.scroll, config, &hooks);
    check(created.desktop && created.desktop->run().status == Status::ok && recovered,
          "A zero surface extent defers swapchain creation during recovery");
}
static void vulkanPresentation(DesktopConfig config) {
    constexpr int outOfDate = -1000001004, suboptimal = 1000001003;
    using Kind = RendererFailureKind;
    struct Case {
        const char* name;
        int acquire = 0, present = 0, create = 0, submit = 0;
        bool loseFence = false, deferred = false;
        std::optional<Kind> failure;
    };
    const Case cases[] = {
        {.name="late fence", .loseFence=true, .failure=Kind::deviceReset},
        {.name="lost surface", .present=-1000000000, .failure=Kind::presentFailed},
        {.name="out of date", .present=outOfDate},
        {.name="suboptimal", .present=suboptimal},
        {.name="not ready", .acquire=1, .deferred=true},
        {.name="timeout", .acquire=2, .deferred=true},
        {.name="rebuild out of memory", .present=outOfDate, .create=-2, .failure=Kind::resourceFailed},
        {.name="rebuild lost device", .present=outOfDate, .create=-4, .failure=Kind::deviceReset},
        {.name="rebuild other error", .present=outOfDate, .create=-3, .failure=Kind::presentFailed},
        {.name="unknown submit error", .submit=-1234567, .failure=Kind::frameError},
        {.name="out of date twice", .acquire=outOfDate, .present=outOfDate, .deferred=true}
    };
    for (const auto& row : cases) {
        editForm::Form form;
        RendererTestHooks fault;
        DesktopHost host(form.ui, webAppearance(), [&]{return form.page();}, form.scroll, config, false, false, &fault);
        host.paint();
        if (row.acquire) fault.acquireResultAtFrame={2,row.acquire};
        if (row.present) fault.presentResultAtFrame={2,row.present};
        if (row.submit) fault.submitResultAtFrame={2,row.submit};
        fault.swapchainCreateResultOnce=row.create;
        fault.fenceResultAtFrame=row.loseFence ? 2 : 0;
        auto before=host.frames();
        host.paint();
        if (row.failure) {
            auto seen=host.rendererFailure();
            check(seen && seen->kind==*row.failure,row.name);
            if (row.submit) check(seen->message==u"vkQueueSubmit: VkResult(-1234567)","VK05 unknown code");
            check(bool(host.rebuildRenderer()),"VK08 explicit rebuild");
        } else {
            check(!host.rendererFailed() && host.frames()==before+(row.deferred ? 0 : 1),row.name);
        }
        before=host.frames();
        host.paint();
        check(!host.rendererFailed() && host.frames()==before+1 && host.compareGpu(640,480,1.f).passed,row.name);
        if (row.present==suboptimal) {
            fault.presentResultAtFrame={4,suboptimal};
            fault.swapchainCreateResultOnce=-2;
            host.paint();
            check(!host.rendererFailed(),"Suboptimal frame presents");
            host.paint();
            check(host.rendererFailed(),"Suboptimal schedules swapchain rebuild before next frame");
        }
        std::cout << "PASS " << row.name << '\n';
    }
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--uia-provider-error") return uiaProviderError();
        if (argc == 3 && std::string_view(argv[1]) == "--ui-stop")
            return uiStop(test::rendererFaultSweep::renderBackend(argv[2]));
        if (argc == 4 && std::string_view(argv[1]) == "--application-exception")
            return applicationException(test::rendererFaultSweep::renderBackend(argv[2]), argv[3]);
        if (argc == 3 && std::string_view(argv[1]) == "--layout-usage")
            return layoutUsage(test::rendererFaultSweep::renderBackend(argv[2]), false);
        if (argc == 3 && std::string_view(argv[1]) == "--layout-usage-initial")
            return layoutUsage(test::rendererFaultSweep::renderBackend(argv[2]), true);
        if (argc == 3 && std::string_view(argv[1]) == "--window-procedure-error")
            return windowProcedureError(test::rendererFaultSweep::renderBackend(argv[2]));
        if (argc == 2 && std::string_view(argv[1]) == "--opengl-debug-error")
            return externalCallbackError(RenderBackendKind::openGL, RendererTestHooks::InternalErrorSite::openGLDebugCallback);
        if (argc == 3 && std::string_view(argv[1]) == "--uia-worker-error")
            return externalCallbackError(test::rendererFaultSweep::renderBackend(argv[2]), RendererTestHooks::InternalErrorSite::uiaWorker);
        if (argc == 4 && std::string_view(argv[1]) == "--fault-sweep" &&
            std::string_view(argv[2]) == "--render-backend") {
            DesktopConfig config;
            config.renderBackend = test::rendererFaultSweep::renderBackend(argv[3]);
            return test::rendererFaultSweep::run(config);
        }
        if (argc == 3 && std::string_view(argv[1]) == "--render-backend" && std::string_view(argv[2]) == "vulkan") {
            editForm::Form form;
            RendererTestHooks hooks;
            hooks.startupResultOnce = {"vkCreateShaderModule", -3};
            DesktopConfig config;
            config.renderBackend = RenderBackendKind::vulkan;
            auto result = DesktopHost::createForTest(form.ui, webAppearance(), [&]{ return form.page(); }, form.scroll, config, &hooks);
            if (result.failure && (result.failure->kind == StartupFailureKind::renderBackendUnavailable ||
                result.failure->kind == StartupFailureKind::contextVersion)) return 77;
            check(!result.desktop && result.failure && result.failure->kind == StartupFailureKind::shader &&
                !result.failure->message.empty(), "RF01 Vulkan shader module failure");
            {
                editForm::Form sample;
                RendererTestHooks fault;
                fault.hideBufferMemoryTypes = true;
                auto options = config;
                bool notified = false;
                options.onRendererFailed = [&](Desktop& desktop, const RendererFailure& failure) {
                    notified = desktop.rendererFailed() && failure.kind == RendererFailureKind::resourceFailed;
                    desktop.close();
                };
                auto created = DesktopHost::createForTest(sample.ui, webAppearance(), [&]{return sample.page();}, sample.scroll, options, &fault);
                check(created.desktop && created.desktop->run().status == Status::rendererFailed && notified,
                      "Missing buffer memory type during paint notifies the application");
            }
            {
                editForm::Form debugForm;
                RendererTestHooks debugHooks;
                debugHooks.hideValidationLayer=true;
                auto debug=config;
                debug.debugContext=DebugContext::on;
                std::vector<RenderDiagnostic> events;
                debug.onDiagnostic=[&](const auto& event){events.push_back(event);};
                DesktopHost desktop(debugForm.ui,webAppearance(),[&]{return debugForm.page();},debugForm.scroll,debug,false,false,&debugHooks);
                desktop.paint(); desktop.pump();
                check(!desktop.capabilities().debugContext && !desktop.capabilities().debugMessages &&
                      std::any_of(events.begin(),events.end(),[](const auto& e){
                          return e.backend==u"Vulkan" && e.severity==DiagnosticSeverity::info &&
                                 e.nativeMessage.find("VK_LAYER_KHRONOS_validation")!=std::string::npos;
                      }),"DG02 missing validation layer");
            }
            {
                editForm::Form sample;
                RendererTestHooks debugHooks;
                auto debug=config;
                debug.debugContext=DebugContext::on;
                auto owner=std::this_thread::get_id();
                bool correctThread=true;
                std::vector<RenderDiagnostic> events;
                debug.onDiagnostic=[&](const auto& event) {
                    correctThread &= owner==std::this_thread::get_id();
                    events.push_back(event);
                };
                DesktopHost desktop(sample.ui,webAppearance(),[&]{return sample.page();},sample.scroll,debug,false,false,&debugHooks);
                desktop.paint(); desktop.pump(); events.clear();
#ifdef ISODUO_REQUIRE_DG01
                check(desktop.capabilities().debugMessages,"DG01 requires the active validation messenger");
#endif
                if (desktop.capabilities().debugMessages) {
                    debugHooks.misuseOnce=true;
                    desktop.paint(); desktop.pump();
                    check(correctThread && std::count_if(events.begin(),events.end(),[](const auto& e) {
                        return e.backend==u"Vulkan" && e.kind==DiagnosticKind::apiMisuse &&
                               e.severity==DiagnosticSeverity::error && e.nativeCode && !e.sourceTime &&
                               e.backendDetail.find("scissorCount-arraylength")!=std::string::npos;
                    })==1,"DG01 real validation event delivered on UI thread");
                }
                events.clear();
                debugHooks.injectDebugMessage=1000;
                desktop.paint(); desktop.pump();
                check(std::any_of(events.begin(),events.end(),[](const auto& e){
                    return e.backend==u"Vulkan" && e.code=="Isoduo.TestMessage" && e.omittedBefore>=744;
                }),"DG04 bounded messenger queue");
            }
            {
                editForm::Form sample;
                RendererTestHooks fault;
                fault.hideDebugUtils=true;
                fault.submitResultAtFrame={1,-2};
                DesktopHost hidden(sample.ui,webAppearance(),[&]{return sample.page();},sample.scroll,config,false,false,&fault);
                hidden.paint();
                check(!hidden.capabilities().debugMessages && hidden.rendererFailed(),"DG02 errors without debug utils");
            }
            {
                editForm::Form sample;
                RendererTestHooks fault;
                fault.submitResultAtFrame={1,-2};
                check(bool(sample.handles.name.setValue(u"workstation A")),"RF04 prepare draft");
                auto created=DesktopHost::createForTest(sample.ui,webAppearance(),[&]{return sample.page();},
                                                        sample.scroll,config,&fault);
                check(bool(created.desktop),"RF04 startup");
                auto closed=created.desktop->run();
                check(closed.status==Status::rendererFailed && closed.failure &&
                      closed.failure->kind==RendererFailureKind::frameError &&
                      sample.handles.name.draft().value==u"workstation A","RF04 unhandled failure preserves draft");
            }
            failure(webAppearance(),false,true,false,true);
            failure(webAppearance(),false,true,true,true);
            failure(webAppearance(),true,true,false,true);

            zeroExtentRecovery(config);
            vulkanPresentation(config);
            hooks.submitResultAtFrame = {1, -4};
            DesktopHost host(form.ui,webAppearance(),[&]{return form.page();},form.scroll,config,false,false,&hooks);
            host.paint();
            auto failure = host.rendererFailure();
            check(failure && failure->kind == RendererFailureKind::deviceReset &&
                  failure->nativeCode == 0xfffffffc && failure->message == u"vkQueueSubmit: VK_ERROR_DEVICE_LOST",
                  "VK05 submit reports the native device reset");
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "--ps10") {
            for (auto appearance : {&webAppearance(), &materialAppearance()}) presentationDuringFailure(*appearance);
            std::cout << "PS10 passed for both appearances\n"; return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "--gdi-version") {
            editForm::Form form;
            auto result=Desktop::create(form.ui,webAppearance(),[&]{return form.page();},form.scroll);
            check(result.failure && result.failure->kind==StartupFailureKind::contextVersion &&
                  result.failure->actual.find(u"GDI Generic")!=std::u16string::npos, "RF02 GDI Generic");
            return 0;
        }
        for (auto appearance : {&webAppearance(), &materialAppearance()}) {
            closeRequest(*appearance); titleUpdates(*appearance); startup(*appearance); frozenOverlays(*appearance); failure(*appearance,false,true); failure(*appearance,false,true,true); failure(*appearance,true,true); failure(*appearance,false,false); contextLost(*appearance);
            publicLifecycle(*appearance,true); publicLifecycle(*appearance,false);
        }
        // Last on purpose: its press calls SetFocus on a window that is not in the foreground, after which Windows can
        // refuse the SetForegroundWindow that the RF03 SendInput check needs.
        for (auto appearance : {&webAppearance(), &materialAppearance()}) {
            inFlightAtFailure(*appearance);
            commandClosesTheHost(*appearance);
        }
        std::cout << "RF01-RF05, RF07 failure seam checks passed\n"; return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
