#include "font_files.hpp"
#include "utf.hpp"
#include "core_internal.hpp"
#include "component_type.hpp"
#include "desktop_host.hpp"
#include "renderer_vulkan.hpp"
#include "pointer_routing.hpp"
#include "uia_provider.hpp"
#include <windowsx.h>
#include <dwmapi.h>
#include <imm.h>
#include <objbase.h>
#include <UIAutomation.h>
#include <algorithm>
#include <cmath>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <type_traits>

namespace isoduo::detail {
namespace {
bool systemKeyboardCues() {
    BOOL on = FALSE;
    return SystemParametersInfoW(SPI_GETKEYBOARDCUES, 0, &on, 0) && on;
}
const wchar_t* windowClass = L"Isoduo.DesktopHost";
constexpr UINT_PTR presentRetryTimer = 4;
constexpr UINT_PTR tooltipTimer = 1;
constexpr UINT_PTR dragScrollTimer = 2;  // keeps a text drag scrolling while the pointer rests outside the field
constexpr UINT_PTR animationTimer = 3;    // distinct from the other timer ids: they run side by side
constexpr UINT animationFrameMs = 16;
// Windows "Show animations in Windows" (SPI_GETCLIENTAREAANIMATION). When it cannot be read, the
// Windows default (on) applies.
bool systemClientAnimations() {
    BOOL enabled = TRUE;
    return !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) || enabled != FALSE;
}
bool cloaked(HWND window) {
    BOOL value = FALSE;
    return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &value, sizeof(value))) && value;
}
// Best effort: one visible, opaque, unshaped window above ours covers all of our client area.
// A window covered by several smaller ones, or by a see-through one, still counts as visible.
bool coveredByAnotherWindow(HWND window) {
    RECT client{};
    if (!GetClientRect(window, &client)) return false;
    POINT topLeft{client.left, client.top}, bottomRight{client.right, client.bottom};
    ClientToScreen(window, &topLeft); ClientToScreen(window, &bottomRight);
    if (bottomRight.x <= topLeft.x || bottomRight.y <= topLeft.y) return false;
    for (HWND above = GetWindow(window, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || IsIconic(above)) continue;
        if (GetWindowLongPtrW(above, GWL_EXSTYLE) & (WS_EX_TRANSPARENT | WS_EX_LAYERED)) continue;
        if (cloaked(above)) continue;
        HRGN shape = CreateRectRgn(0, 0, 0, 0);
        const bool shaped = shape && GetWindowRgn(above, shape) != ERROR;
        if (shape) DeleteObject(shape);
        if (shaped) continue;
        RECT bounds{};
        if (FAILED(DwmGetWindowAttribute(above, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) && !GetWindowRect(above, &bounds)) continue;
        if (bounds.left <= topLeft.x && bounds.top <= topLeft.y && bounds.right >= bottomRight.x && bounds.bottom >= bottomRight.y) return true;
    }
    return false;
}

Key mapKey(WPARAM vk) {
    switch (vk) {
    case VK_TAB: return Key::tab;
    case VK_RETURN: return Key::enter;
    case VK_SPACE: return Key::space;
    case VK_ESCAPE: return Key::escape;
    case VK_LEFT: return Key::left;
    case VK_RIGHT: return Key::right;
    case VK_UP: return Key::up;
    case VK_DOWN: return Key::down;
    case VK_HOME: return Key::home;
    case VK_END: return Key::end;
    case VK_PRIOR: return Key::pageUp;
    case VK_NEXT: return Key::pageDown;
    case VK_BACK: return Key::backspace;
    case VK_DELETE: return Key::del;
    case VK_APPS: return Key::menu;
    case VK_F10: return Key::f10;
    case VK_MENU: return Key::alt;
    default: return Key::other;
    }
}
std::u16string composition(HIMC imc, DWORD kind) {
    LONG bytes = ImmGetCompositionStringW(imc, kind, nullptr, 0);
    if (bytes <= 0 || bytes > 8192 || bytes % 2) return {};
    std::u16string value(static_cast<std::size_t>(bytes) / 2, u'\0');
    return ImmGetCompositionStringW(imc, kind, value.data(), bytes) == bytes ? value : std::u16string{};
}
std::wstring wide(std::u16string_view text) { return std::wstring(text.begin(), text.end()); }

LRESULT CALLBACK windowProc(HWND window, UINT msg, WPARAM w, LPARAM l) noexcept {
    auto host = reinterpret_cast<DesktopHost*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        host = static_cast<DesktopHost*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        host->attach(window);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host));
    }
    if (!host) return DefWindowProcW(window, msg, w, l);
    try { return host->message(msg, w, l); }
    catch (...) {
        host->stopFromWindowProcedure(std::current_exception());
        return 0;
    }
}
}

DesktopHost::DesktopHost(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page, ScrollState& scroll,
                         const DesktopConfig& options, bool trace, bool background, RendererTestHooks* hooks)
    : DesktopHost(HostClaim(ui), ui, appearance, std::move(page), scroll, options, trace, background, hooks) {}
DesktopHost::DesktopHost(HostClaim claim, Ui& ui, const Appearance& appearance, std::function<layout::Node()> page,
                         ScrollState& scroll, const DesktopConfig& options, bool trace, bool background, RendererTestHooks* hooks)
    : claim_(std::move(claim)), ui_(ui), appearance_(appearance), page_(std::move(page)), scroll_(scroll), diagnostics_(options.onDiagnostic,&ui),
      text_(systemFontFile, [this](const RenderDiagnostic& event) { diagnostics_.push(event); if(window_) PostMessageW(window_,WM_APP+43,0,0); }) {
    if (claim_.status() == Status::busy) throw std::logic_error("Ui already has a host");
    hooks_ = hooks; debugContext_ = options.debugContext;
    RendererTestHooks::injectInternalError(hooks_, RendererTestHooks::InternalErrorSite::startupBeforeWindow);
    text_.setStyledLookup(systemStyledFontFile);
    configureFont(ui.presentation().fontFamily);
    tracing_ = trace;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = windowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = windowClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) throw StartupError{{StartupFailureKind::window, {}, {}, u"Window registration failed"}};
    auto title = wide(options.title);
    HWND window = CreateWindowExW(background ? WS_EX_NOACTIVATE : 0, windowClass, title.c_str(), WS_OVERLAPPEDWINDOW,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr, nullptr, wc.hInstance, this);
    if (!window) {
        window_ = nullptr;  // WM_NCCREATE may have attached a window that creation then destroyed
        if (stopReason()) return;
        throw StartupError{{StartupFailureKind::window, {}, {}, u"Window creation failed"}};
    }
    try {
        if (stopReason()) {
            reportStopAndRelease();
            return;
        }
        renderBackend_ = options.renderBackend;
        if (hooks_ && !hooks_->startupResourceError.empty())
            throw StartupError{{StartupFailureKind::resource, {}, {}, utf16FromUtf8(hooks_->startupResourceError)}};
        if (options.platformAccessibilityEnabled) uia_ = std::make_unique<UiaBridge>(ui_, window_, [this]() -> const Frame& {
            RECT client{}; GetClientRect(window_, &client);
            if (client.right > 0 && client.bottom > 0) updateLayout(client.right, client.bottom, scale());
            return frame_;
        }, hooks_);
        inputContext_ = ImmGetContext(window_);
        if (inputContext_) ImmReleaseContext(window_, inputContext_);
        clipboard_ = std::make_unique<WindowsClipboard>(window_);
        claim_.state().setClipboard(clipboard_.get());
        claim_.state().bindAppearance(&appearance_);
        claim_.state().tooltipClock([] { return static_cast<std::uint64_t>(GetTickCount64()); });
        claim_.state().setSystemKeyboardCues(systemKeyboardCues());
        claim_.state().animationTime(std::chrono::steady_clock::now);
        claim_.state().scheduleFrames = [this] { scheduleAnimation(); };
        refreshSystemAnimations();
        claim_.state().setClickClock([] { return static_cast<std::uint64_t>(GetTickCount64()); });  // multi-click counting
        refreshVisibility();
        claim_.state().onInvalidate([this] { ++layoutRevision_; if (window_) { scheduleTooltip(); InvalidateRect(window_, nullptr, FALSE); } });
        // Cursor keys need the current wrapping; a key can arrive before the paint that would settle it.
        claim_.state().onRelayout([this] { relayout(); });
        claim_.state().onSemanticPending([this] { if (window_) PostMessageW(window_, WM_APP + 45, 0, 0); });
        claim_.state().onReveal([this](const Id& id) { reveal_ = id; if (window_) InvalidateRect(window_, nullptr, FALSE); });
        atlasTextSize_ = ui_.presentation().textSize;
        atlasFontFamily_ = ui_.presentation().fontFamily;
        claim_.state().onPresentation([this] {
            const auto& settings = ui_.presentation();
            const auto clears = text_.atlasClears();
            configureFont(settings.fontFamily);
            if ((settings.textSize != atlasTextSize_ || settings.fontFamily != atlasFontFamily_) && text_.atlasClears() == clears)
                text_.clearAtlas();
            atlasTextSize_ = settings.textSize;
            atlasFontFamily_ = settings.fontFamily;
            if (!window_) return;
            RECT client{}; GetClientRect(window_, &client);
            if (client.right <= 0 || client.bottom <= 0) return;
            reveal_ = detail::access(ui_).focused();
            updateLayout(client.right, client.bottom, scale());
            reveal_.clear();
            syncIme();
        });
        claim_.state().beforeFocus([this] { finishComposition(); });
        RendererTestHooks::injectInternalError(hooks_, RendererTestHooks::InternalErrorSite::startupRenderer);
        renderer_ = createRenderer();
        capabilities_ = renderer_->capabilities();
        clientSize(options.width, options.height);
        if (stopReason()) {
            reportStopAndRelease();
            return;
        }
        PostMessageW(window_,WM_APP+43,0,0);
        claim_.state().onUsageDiagnostic([this](RenderDiagnostic event) { diagnostics_.notifyCore(std::move(event)); });
        std::lock_guard lock(postMutex_);
        postWindow_ = window_;
    } catch (const StartupError&) {
        if (stopReason()) {
            reportStopAndRelease();
            return;
        }
        release();  // the destructor will not run for a half-built host
        throw;
    } catch (...) {
        claim_.stop(StopReasonKind::internalError, "desktop startup", std::current_exception());
        reportStopAndRelease();
    }
}
std::unique_ptr<Renderer> DesktopHost::createRenderer() {
    if (renderBackend_ == RenderBackendKind::vulkan) return createVulkanRenderer(window_, hooks_, vulkanSession_, debugContext_,
        [this](RenderDiagnostic event){ diagnostics_.push(std::move(event)); });
    return std::make_unique<Renderer>(window_, hooks_, debugContext_,
        [this](RenderDiagnostic event) { diagnostics_.push(std::move(event)); },
        [this](std::string_view where, std::exception_ptr error) noexcept {
            if (reportingStop_) std::terminate();
            access(ui_).stop(StopReasonKind::internalError, where, std::move(error));
        });
}
Result DesktopHost::rebuildRenderer() {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopReason()) return {Status::failed, u"UI is stopped"};
    if (!window_) return {Status::notFound, u"Desktop window is closed"};
    if (painting_) return {Status::busy, u"Painting in progress"};
    if (!rendererFailure_) return access(ui_).rejectUsage("Desktop::rebuildRenderer", u"Renderer is not failed");
    if (hooks_) ++hooks_->rebuildAttempts;
    try {
        if (renderer_) renderer_->prepareTeardown();
        renderer_.reset();
        RendererTestHooks::injectInternalError(hooks_, RendererTestHooks::InternalErrorSite::rebuildRenderer);
        renderer_ = createRenderer();
        if (stopReason()) return {Status::failed, u"UI is stopped"};
        renderer_->restoreAtlas(text_.atlasPages());
        if (stopReason()) return {Status::failed, u"UI is stopped"};
        capabilities_=renderer_->capabilities();
        rendererFailure_.reset();
        claim_.state().rendererFailed(false);
        scheduleTooltip();
        InvalidateRect(window_, nullptr, FALSE);
        return {};
    } catch (StartupError& error) {
        if (renderer_) renderer_->prepareTeardown();
        renderer_.reset();
        return {Status::failed, std::move(error.failure.message)};
    } catch (...) {
        claim_.stop(StopReasonKind::internalError, "renderer rebuild", std::current_exception());
        finishStop();
        return {Status::failed, {}};
    }
}
void DesktopHost::failRenderer(RendererFailure failure) {
    rendererFailure_=std::move(failure);
    frameInterval_ = 0;
    transitionScheduled_ = false;
    if (window_) { KillTimer(window_, tooltipTimer); KillTimer(window_, animationTimer); }
    detail::access(ui_).finishAnimations();
    claim_.state().rendererFailed(true);
    if (auto session=detail::access(ui_).edit(detail::access(ui_).focused()); session && session->composing) {
        if (auto imc=ImmGetContext(window_)) { ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0); ImmReleaseContext(window_, imc); }
        detail::access(ui_).compositionCancel();
    }
    PostMessageW(window_,WM_APP+44,0,0);
}
void DesktopHost::configureFont(std::u16string_view family) {
    if(fontConfigured_ && requestedFont_==family) return;
    PresentationSettings settings; settings.fontFamily=family;
    auto resolution=FontCatalogAccess::resolve(settings);
    enqueueFontDiagnostics(diagnostics_,fontConfigured_?0:systemFontCatalogError(),resolution);
    requestedFont_=family; fontConfigured_=true;
    text_.setPrimaryFamily(!family.empty() && resolution.requestedAvailable ? resolution.primary : std::u16string{}, true);
    if(window_) PostMessageW(window_,WM_APP+43,0,0);
}
DesktopHost::~DesktopHost() { close(); }
Result DesktopHost::post(std::function<void()> work) try {
    // Destroy rejected work after unlocking since it can own application objects.
    std::vector<std::function<void()>> discarded;
    std::unique_lock lock(postMutex_);
    if (stopAdmission_->load(std::memory_order_acquire) || postFailure_) return {Status::failed, {}};
    const bool closed = postClosing_ || !postWindow_;
    try {
        if (!work) {
            Result rejected{Status::invalidValue, emptyPostMessage};
            const bool onOwner = std::this_thread::get_id() == owner_;
            if (!onOwner && !closed && !diagnostics_.delivering()) {
                if (rejectedPosts_++ == 0 && !(hooks_ && std::exchange(hooks_->failRejectedPostWakeOnce, false)))
                    PostMessageW(postWindow_, postedWorkMessage_, 0, 0);
            }
            lock.unlock();
            if (onOwner && !closed && !quit_) {
                auto& state = access(ui_);
                return UiState::publicOperation(&state, [&] { return state.rejectUsage("Desktop::post", emptyPostMessage); });
            }
            writeDesktopUsageDiagnostic(emptyPostDiagnostic);
            return rejected;
        }
        if (closed) return {Status::notFound, u"Desktop window is closed"};
        if (hooks_ && std::exchange(hooks_->failPostAllocationOnce, false)) throw std::bad_alloc();
        posted_.push_back(std::move(work));
        // One wake-up message serves everything queued before it is handled.
        if (posted_.size() == 1 && !PostMessageW(postWindow_, postedWorkMessage_, 0, 0)) {
            discarded.swap(posted_);
            return {Status::failed, u"Unable to wake the desktop thread"};
        }
        return {};
    } catch (...) {
        // Reserve the mailbox before unlocking. The owner handles it before
        // dispatching more work, even if a full native queue defeats this wake-up.
        if (!closed) {
            postFailure_ = std::current_exception();
            PostMessageW(postWindow_, postedWorkMessage_, 0, 0);
        }
        return {Status::failed, {}};
    }
} catch (...) {
    // Failure to acquire the queue lock leaves no safe path to publish work.
    return {Status::failed, {}};
}
void DesktopHost::checkPostFailure(bool closeAdmission) {
    std::exception_ptr failure;
    {
        std::lock_guard lock(postMutex_);
        if (closeAdmission) postClosing_ = true;
        failure = postFailure_;
    }
    if (failure) access(ui_).stop(StopReasonKind::internalError, "Desktop::post", std::move(failure));
}
void DesktopHost::reportRejectedPosts() {
    std::size_t rejected;
    {
        std::lock_guard lock(postMutex_);
        rejected = std::exchange(rejectedPosts_, 0);
    }
    for (; rejected != 0; --rejected) {
        checkPostFailure();
        if (quit_ || !window_ || stopReason()) break;
        // The worker already wrote the debug message.
        access(ui_).rejectUsage("Desktop::post", emptyPostMessage, {}, false);
    }
}
void DesktopHost::runPosted() {
    std::vector<std::function<void()>> work;
    {
        std::lock_guard lock(postMutex_);
        work.swap(posted_);
    }
    reportRejectedPosts();
    for (auto& item : work) {
        checkPostFailure();
        if (quit_ || !window_ || stopReason()) break;
        try {
            item();
        } catch (...) {
            access(ui_).stop("post", std::current_exception());
            break;
        }
    }
}
void DesktopHost::stopFromWindowProcedure(std::exception_ptr exception) noexcept {
    // An exception from finishStop() cannot start another stop while it is releasing the host.
    if (reportingStop_) std::terminate();
    access(ui_).stop(StopReasonKind::internalError, "window procedure", std::move(exception));
    finishStop();
}

bool DesktopHost::finishStop() {
    if (!stopAdmission_->load(std::memory_order_acquire)) checkPostFailure();
    if (!stopReason()) return false;
    if (reportingStop_) return true;
    if (!postWindow_) return false;
    // Let the outer native message unwind before destroying resources it may still be using.
    if (handlingMessage_) return true;
    reportStopAndRelease();
    // GetMessage may have delivered a sent message while waiting for a queued message.
    if (waitingForMessage_) PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
    return true;
}
void DesktopHost::reportStopAndRelease() noexcept {
    reportingStop_ = true;
    quit_ = true;
    failed_ = true;
    try {
        diagnostics_.notifyStop(*stopReason());
        if (hooks_ && hooks_->internalErrorOnce == RendererTestHooks::InternalErrorSite::stopCleanup) {
            hooks_->internalErrorOnce.reset();
            throw std::runtime_error("Injected stop cleanup failure");
        }
        release();
    } catch (...) {
        std::terminate();
    }
}
void DesktopHost::close() {
    if (claim_.status() != Status::ok) return;
    checkPostFailure(true);
    if (!finishStop()) release();
}
void DesktopHost::release() {
    if (claim_.status() != Status::ok) return;
    if (renderer_) {
        try { renderer_->prepareTeardown(); }
        catch (...) {
            if (stopReason()) std::terminate();
            claim_.stop(StopReasonKind::internalError, "renderer teardown", std::current_exception());
            return reportStopAndRelease();
        }
    }
    std::vector<std::function<void()>> discarded;
    {
        std::lock_guard lock(postMutex_);
        postWindow_ = nullptr;
        rejectedPosts_ = 0;
        discarded.swap(posted_);
        postFailure_ = {};
    }
    if (uia_) { uia_->close(); uia_.reset(); }
    // A host may be destroyed while its Ui remains alive. Discard an unfinished
    // preedit on both sides before detaching the window; closing must not leave
    // an orphaned composition in the retained text session.
    const auto* session = detail::access(ui_).edit(detail::access(ui_).focused());
    if (window_ && session && session->composing && !rendererFailure_) {
        if (auto imc = ImmGetContext(window_)) {
            ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            ImmReleaseContext(window_, imc);
        }
    }
    if (window_) { KillTimer(window_, tooltipTimer); KillTimer(window_, dragScrollTimer); KillTimer(window_, animationTimer); }
    if (!window_) { claim_.release(); return; }
    ImmAssociateContext(window_, inputContext_);
    SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
    renderer_.reset();
    vulkanSession_.reset();
    DestroyWindow(window_);
    window_ = nullptr;
    claim_.release();
    if (!stopReason()) diagnostics_.drain();
}
float DesktopHost::scale() const { return forcedScale_ > 0 ? forcedScale_ : GetDpiForWindow(window_) / 96.f; }
void DesktopHost::clientSize(int widthDip, int heightDip) {
    float s = scale();
    RECT wanted{0, 0, static_cast<LONG>(std::lround(widthDip * s)), static_cast<LONG>(std::lround(heightDip * s))};
    AdjustWindowRectExForDpi(&wanted, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(window_));
    SetWindowPos(window_, nullptr, 0, 0, wanted.right - wanted.left, wanted.bottom - wanted.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
int DesktopHost::run() {
    MSG msg{};
    BOOL result = 0;
    while (!finishStop() && !quit_) {
        waitingForMessage_ = true;
        result = GetMessageW(&msg, nullptr, 0, 0);
        waitingForMessage_ = false;
        if (result <= 0) break;
        dispatch(msg);
    }
    if (claim_.status() == Status::ok) finishStop();
    return result < 0 || failed_ ? 1 : quit_ ? 0 : static_cast<int>(msg.wParam);
}
void DesktopHost::dispatch(MSG& message) try {
    TranslateMessage(&message);
    DispatchMessageW(&message);
    if (!finishStop() && window_) {
        // A full native queue can reject our wake-up, but an already queued
        // message still gives the owner a chance to publish the diagnostic.
        reportRejectedPosts();
        if (finishStop() || !window_) return;
        if (hooks_ && hooks_->internalErrorOnce == RendererTestHooks::InternalErrorSite::followFocus) {
            hooks_->internalErrorOnce.reset();
            throw std::runtime_error("Injected focus synchronization failure");
        }
        followFocus();
    }
} catch (...) {
    access(ui_).stop(StopReasonKind::internalError, "DesktopHost::followFocus", std::current_exception());
    finishStop();
}
void DesktopHost::deliverFrameTimerForTest() {
    if (frameInterval_) SendMessageW(window_, WM_TIMER, animationTimer, 0);
}
void DesktopHost::scheduleTooltip() {
    if (!window_) return;
    KillTimer(window_, tooltipTimer);
    if (rendererFailure_) return;
    if (auto deadline = detail::access(ui_).tooltipDeadline()) {
        auto now = static_cast<std::uint64_t>(GetTickCount64());
        auto wait = *deadline > now ? *deadline - now : 1;
        SetTimer(window_, tooltipTimer, static_cast<UINT>(std::min<std::uint64_t>(wait, USER_TIMER_MAXIMUM)), nullptr);
    }
}
void DesktopHost::refreshSystemAnimations() {
    const bool enabled = animationReader_ ? animationReader_() : systemClientAnimations();
    claim_.state().setSystemMotion(enabled ? MotionPreference::noPreference : MotionPreference::off);
}
void DesktopHost::refreshVisibility() {
    const bool unavailable = hiddenReader_ ? hiddenReader_() : !window_ || IsIconic(window_) || !IsWindowVisible(window_) || cloaked(window_);
    covered_ = !unavailable && (coveredReader_ ? coveredReader_() : !hiddenReader_ && coveredByAnotherWindow(window_));
    const bool hidden = unavailable || covered_;
    if (hidden == hidden_) { scheduleAnimation(); return; }
    hidden_ = hidden;
    if (hidden && window_) KillTimer(window_, presentRetryTimer);
    claim_.state().setWindowHidden(hidden);
    scheduleAnimation();  // hiding lands every running transition at once
}
void DesktopHost::scheduleAnimation() {
    if (!window_ || claim_.status() != Status::ok) return;
    auto& state = claim_.state();
    UINT interval = 0;
    if (!rendererFailure_) {
        if (covered_ && state.hasFrameRequests()) interval = 250;
        else if (!hidden_ && (state.framesReady() || transitionScheduled_)) interval = animationFrameMs;
    }
    if (interval == frameInterval_) return;
    frameInterval_ = interval;
    if (interval) SetTimer(window_, animationTimer, interval, nullptr);
    else KillTimer(window_, animationTimer);
}
// Windows tags mouse messages that touch or pen input synthesizes in the message extra info.
bool DesktopHost::touchSignature(std::uintptr_t extraInfo) { return (extraInfo & 0xFFFFFF00) == 0xFF515700; }
bool DesktopHost::synthesizedByTouch() const { return touchSource_ ? touchSource_() : touchSignature(static_cast<std::uintptr_t>(GetMessageExtraInfo())); }
void DesktopHost::updateHover(int x, int y, bool touch) {
    detail::access(ui_).pointerOver(frame_, x, y, touch);
}
void DesktopHost::followFocus() {
    if (detail::access(ui_).focused() == syncedFocus_) return;
    reveal_ = detail::access(ui_).focused();
    syncIme();
    InvalidateRect(window_, nullptr, FALSE);
}
void DesktopHost::pump() {
    if (finishStop()) return;
    followFocus();
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) { failed_ = true; break; }
        dispatch(msg);
        if (stopReason()) return;
    }
    diagnostics_.drain([this] { return bool(stopReason()); });
    finishStop();
}

Frame DesktopHost::arrange(int width, int height, float scale) {
    if (atlasScale_ && atlasScale_ != scale) text_.clearAtlas();
    atlasScale_ = scale;
    return arrangePage(width, height, scale, scroll_, reveal_);
}
void DesktopHost::updateLayout(int width, int height, float scale) {
    auto candidate = arrange(width, height, scale);
    if (candidate.result.status == Status::invalidValue) {
        // A rejected layout leaves the previous geometry in use. Removed instances can no longer be painted or hit.
        auto retired = [this](const auto& entry) { return claim_.state().retiredComponent(entry.component); };
        std::erase_if(frame_.items, retired);
        std::erase_if(frame_.overlays, retired);
        std::erase_if(frame_.regions, retired);
        return;
    }
    frame_ = std::move(candidate);
}
Frame DesktopHost::arrangePage(int width, int height, float scale, ScrollState& scroll, std::string_view reveal) {
    if (stopReason()) return {};
    std::optional<layout::Node> page;
    try {
        page.emplace(page_());
    } catch (...) {
        access(ui_).stop("page", std::current_exception());
        return {};
    }
    if (stopReason()) return {};
    return isoduo::arrange(*page, ui_, appearance_, measure_, width, height, scale, scroll, reveal);
}
void DesktopHost::paint() {
    if (rendererFailure_ || painting_ || (renderBackend_==RenderBackendKind::vulkan && IsIconic(window_))) return;
    struct Guard { bool& flag; explicit Guard(bool& f):flag(f){flag=true;} ~Guard(){flag=false;} } guard(painting_);
    auto start=std::chrono::steady_clock::now();
    RECT r{};
    GetClientRect(window_, &r);
    if (!renderer_ || r.right <= 0 || r.bottom <= 0) return;
    float s = scale();
    if(perfEnabled_ && perfOffscreen_) { r.right=3840; r.bottom=2160; s=2.f; }
    auto& state = claim_.state();
    const auto dispatched = std::exchange(pendingPaintTime_, {});
    detail::UiState::HostFrame clock(state, dispatched);
    refreshVisibility();
    updateLayout(r.right, r.bottom, s);
    if (stopReason()) return;
    if (!dispatched && state.framesReady()) {
        const auto revision = layoutRevision_;
        state.dispatchFrames();
        if (!window_ || rendererFailure_ || stopReason()) return;
        if (revision != layoutRevision_) updateLayout(r.right, r.bottom, s);
        if (stopReason()) return;
    }
    auto afterLayout=std::chrono::steady_clock::now();
    reveal_.clear();
    RendererTestHooks::injectInternalError(hooks_, RendererTestHooks::InternalErrorSite::displayList);
    RecordingCanvas recording(r.right, r.bottom, detail::access(ui_).effectivePalette(appearance_).background);
    paintObservations_.clear();
    recording.countInk = observePaint_;
    draw(recording, frame_, s, GetFocus() == window_);
    if (stopReason()) return;
    auto afterList=std::chrono::steady_clock::now();
    for (const auto& observation : recording.list.observations) {
        paintObservations_.push_back({static_cast<PaintObservation::Type>(observation.type), observation.owner, observation.text,
            observation.bounds, observation.clip, observation.color,
            commandInk(recording.list, observation.begin, observation.end, observation.clip, r.right, r.bottom),
            observation.popup, observation.tooltip, observation.bold, observation.italic});
    }
    if(perfEnabled_ && perfDelay_) Sleep(static_cast<DWORD>(perfDelay_));
    auto beforeGpu=std::chrono::steady_clock::now();
    double submission=0; std::chrono::steady_clock::time_point presented;
    double gpu=0;
    try { gpu=renderer_->draw(recording.list, r.right, r.bottom, perfEnabled_, perfOffscreen_, &submission, &presented); }
    catch (const DeferredFrame&) {
        if (stopReason()) return;
        refreshVisibility();
        if (!hidden_) {
            SetTimer(window_, presentRetryTimer, 16, nullptr);
            if (hooks_) ++hooks_->retryTimers;
        }
        return;
    }
    catch (const FrameError& e) {
        if (stopReason()) return;
        for (auto code : e.codes) diagnostics_.push(frameDiagnostic(code));
        PostMessageW(window_,WM_APP+43,0,0);
        failRenderer(e.failure); return;
    }
    if (stopReason()) return;
    auto end=std::chrono::steady_clock::now();
    if(perfEnabled_) {
        FILETIME created{},exited{},kernel{},user{},now{}; GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user); GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER c{},n{}; c.LowPart=created.dwLowDateTime; c.HighPart=created.dwHighDateTime; n.LowPart=now.dwLowDateTime; n.HighPart=now.dwHighDateTime;
        double age=double(n.QuadPart-c.QuadPart)/10000. - std::chrono::duration<double,std::milli>(end-presented).count();
        if(firstPresentMs_<0) firstPresentMs_=age;
        double cpu=std::chrono::duration<double,std::milli>(beforeGpu-start).count();
        double sampleAge=age-std::chrono::duration<double,std::milli>(presented-start).count();
        gpuSamples_.add(sampleAge,gpu);
        perfSamples_.add(sampleAge,cpu+submission+gpu);
        perfBreakdown_.add(sampleAge,std::chrono::duration<double,std::milli>(afterLayout-start).count(),
            std::chrono::duration<double,std::milli>(afterList-afterLayout).count(),submission+gpu);
        if(inputTime_.time_since_epoch().count()) { inputPresentMs_=std::chrono::duration<double,std::milli>(presented-inputTime_).count(); inputTime_={}; }
    }
    ++frames_;
    if (onPresented) onPresented();
    syncIme();
    transitionScheduled_ = state.animationRunning();
    scheduleAnimation();
    PostMessageW(window_,WM_APP+43,0,0);
}
Frame DesktopHost::layout(int width, int height, float s, ScrollState& scroll, std::string_view reveal) {
    auto frame = arrangePage(width, height, s, scroll, reveal);
    if (!stopReason()) diagnostics_.drain();
    return frame;
}
Frame DesktopHost::render(int width, int height, float s, const std::filesystem::path& bmp, Image* copy) {
    auto frame = arrange(width, height, s);
    if (stopReason()) return frame;
    reveal_.clear();
    RecordingCanvas recording(width, height, detail::access(ui_).effectivePalette(appearance_).background);
    draw(recording, frame, s, true);
    auto image = renderBackend_ == RenderBackendKind::vulkan ? renderer_->readBack(recording.list, width, height) :
        renderCpu(recording.list, width, height);
    if (copy) *copy = image;
    std::vector<unsigned char> pixels(image.pixels);
    for (std::size_t i = 0; i < pixels.size(); i += 4) std::swap(pixels[i], pixels[i + 2]);
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + static_cast<DWORD>(pixels.size());
    info.biSize = sizeof(info); info.biWidth = width; info.biHeight = -height; info.biPlanes = 1; info.biBitCount = 32;
    info.biSizeImage = static_cast<DWORD>(pixels.size());
    std::ofstream out(bmp, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    if (!out) throw std::runtime_error("Screenshot write failed");
    diagnostics_.drain(); return frame;
}

GpuComparison DesktopHost::compareGpu(int width, int height, float s, int fault) {
    auto frame = arrange(width, height, s);
    if (stopReason()) return {};
    RecordingCanvas recording(width, height, detail::access(ui_).effectivePalette(appearance_).background);
    draw(recording, frame, s, true);
    return compareDrawList(*renderer_, recording.list, width, height, fault);
}
std::string DesktopHost::rendererName() const { return renderer_->name(); }

bool DesktopHost::compareLegacy(int width, int height, float s) {
    auto frame = arrange(width, height, s);
    if (stopReason()) return false;
    Canvas old(width, height, detail::access(ui_).effectivePalette(appearance_).background);
    draw(old, frame, s, true);
    RecordingCanvas recording(width, height, detail::access(ui_).effectivePalette(appearance_).background);
    draw(recording, frame, s, true);
    return old.pixels == renderCpu(recording.list, width, height).pixels;
}

template<class Target> void DesktopHost::draw(Target& canvas, const Frame& frame, float s, bool windowFocused) {
    paintDesktop(canvas, frame, s, windowFocused, ui_, appearance_, text_, measure_,
                 observePaint_ && canvas.countInk ? &paintObservations_ : nullptr);
}

void DesktopHost::logIme(const wchar_t* event, std::u16string_view detail) {
    const auto* session = detail::access(ui_).edit(detail::access(ui_).focused());
    std::wstring line = event;
    line += L"\t" + wide(detail) + L"\tfocus=" + std::wstring(detail::access(ui_).focused().begin(), detail::access(ui_).focused().end());
    if (session) line += L"\ttext=" + wide(session->text) + L"\tcomposing=" + (session->composing ? L"1" : L"0") +
                         L"\tpreedit=" + wide(session->preedit);
    if (tracing_) imeLog_.push_back(std::move(line));  // bounded by the verification run
}
void DesktopHost::finishComposition() {
    const auto* session = detail::access(ui_).edit(detail::access(ui_).focused());
    if (!session || !session->composing) return;
    logIme(L"host:complete-request");
    if (auto imc = ImmGetContext(window_)) {
        ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_COMPLETE, 0);
        session = detail::access(ui_).edit(detail::access(ui_).focused());
        if (session && session->composing) {
            // The IME did not deliver a result synchronously: discard on both sides.
            ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            detail::access(ui_).compositionCancel();
            logIme(L"host:complete-ignored-canceled");
        }
        ImmReleaseContext(window_, imc);
    }
}
void DesktopHost::syncIme() {
    const auto& id = detail::access(ui_).focused();
    syncedFocus_ = id;
    auto semantics = id.empty() ? std::nullopt : detail::access(ui_).describe(id);
    bool writable = semantics && detail::access(ui_).edit(id) && semantics->enabled && !semantics->readOnly;
    const auto* focusedSession = detail::access(ui_).edit(id);
    if (inputContext_ && ImmGetCompositionStringW(inputContext_, GCS_COMPSTR, nullptr, 0) > 0 &&
        !(focusedSession && focusedSession->composing)) {
        // Core dropped or never took this composition (focus moved, owner reset): keep the IME in step.
        ImmNotifyIME(inputContext_, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
        logIme(L"host:ime-cancel-stale");
    }
    if (writable != imeAssociated_) {
        ImmAssociateContext(window_, writable ? inputContext_ : nullptr);
        imeAssociated_ = writable;
    }
    const auto* field = writable ? detail::findPlacement(frame_, id) : nullptr;
    if (!field || GetFocus() != window_) return;
    const auto* session = detail::access(ui_).edit(id);
    const auto anchor = field->caretRect(session->visibleCaret());  // a wrapped line's own row in a multi-line field
    int x = anchor.x, y = anchor.y, h = anchor.h;
    if (auto imc = ImmGetContext(window_)) {
        CANDIDATEFORM candidate{};
        candidate.dwStyle = CFS_EXCLUDE;
        candidate.ptCurrentPos = {x, y + h};
        candidate.rcArea = {x, y, x + 2, y + h};
        COMPOSITIONFORM form{};
        form.dwStyle = CFS_POINT;
        form.ptCurrentPos = {x, y};
        ImmSetCandidateWindow(imc, &candidate);
        ImmSetCompositionWindow(imc, &form);
        ImmReleaseContext(window_, imc);
    }
}
// Right button released over a component: focus it, place the caret or select the row, open its menu.
void DesktopHost::openPointerMenu(int x, int y) {
    auto before = detail::access(ui_).focused();
    const auto target = detail::pointerMenuTarget(detail::access(ui_), frame_, x, y);
    if (!target) return;
    finishComposition();
    detail::openPointerMenu(detail::access(ui_), frame_, *target, x, y);
    afterInput(before);
    if (detail::componentType(target->kind).hasRowCursor()) reveal_.clear();  // the pressed row is already visible
}
// Extend the selection of the field being dragged; outside a multi-line field's top or bottom edge it
// scrolls a line, and a timer repeats that while the pointer rests there.
// Scrolling moves a composing caret's line; the input method's window must move with it.
void DesktopHost::followComposition() {
    const auto* session = detail::access(ui_).edit(detail::access(ui_).focused());
    if (!session || !session->composing) return;
    relayout();
    syncIme();
}
void DesktopHost::relayout() {
    RECT r{};
    if (window_ && !painting_ && GetClientRect(window_, &r) && r.right > 0 && r.bottom > 0) updateLayout(r.right, r.bottom, scale());
}
void DesktopHost::dragText(int x, int y) {
    const auto& id = detail::access(ui_).focused();
    auto handle = detail::access(ui_).layoutHandle(id);
    if (auto* field = std::get_if<TextFieldHandle>(&handle)) {
        if (!frame_.selectTo(ui_, *field, x, y)) return;
        const auto* placed = detail::findPlacement(frame_, id);
        const bool outside = placed && placed->multiline && (y < placed->view.text.y || y >= placed->view.text.y + placed->view.text.h);
        if (outside) SetTimer(window_, dragScrollTimer, 60, nullptr);
        else KillTimer(window_, dragScrollTimer);
    }
    syncIme();
    InvalidateRect(window_, nullptr, FALSE);
}
void DesktopHost::afterInput(const Id& focusBefore) {
    if (stopReason()) return;
    if (detail::access(ui_).focused() != focusBefore) reveal_ = detail::access(ui_).focused();
    // The input method anchors at the caret's wrapped line, so settle the lines this input changed first.
    if (const auto* focused = detail::access(ui_).find(detail::access(ui_).focused()); focused && focused->multiline) relayout();
    syncIme();
    InvalidateRect(window_, nullptr, FALSE);
}

LRESULT DesktopHost::message(UINT msg, WPARAM w, LPARAM l) {
    if (finishStop()) return 0;
    LRESULT result;
    {
        struct MessageScope {
            bool& handling;
            bool previous;
            explicit MessageScope(bool& flag) : handling(flag), previous(std::exchange(flag, true)) {}
            ~MessageScope() { handling = previous; }
        } messageScope(handlingMessage_);
        result = handleMessage(msg, w, l);
    }
    finishStop();
    return result;
}

LRESULT DesktopHost::handleMessage(UINT msg, WPARAM w, LPARAM l) {
    const bool closeKey = msg == WM_SYSKEYDOWN && w == VK_F4 && (l & (1LL << 29));
    if (rendererFailure_ && !closeKey && ((msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
        (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg >= WM_IME_STARTCOMPOSITION && msg <= WM_IME_COMPOSITION) ||
        msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_TIMER || msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE)) return 0;
    // Whether motion may play is decided before the input that could start it (a window that was
    // covered and is visible again sends us nothing).
    if (msg == WM_KEYDOWN || msg == WM_LBUTTONDOWN) refreshVisibility();
    if(perfEnabled_ && (msg==WM_KEYDOWN || msg==WM_CHAR)) inputTime_=std::chrono::steady_clock::now()-std::chrono::milliseconds(static_cast<DWORD>(GetTickCount()-GetMessageTime()));
    if (tracing_) {
        const wchar_t* name = msg == WM_KEYDOWN ? L"WM_KEYDOWN" : msg == WM_KEYUP ? L"WM_KEYUP" : msg == WM_CHAR ? L"WM_CHAR"
                            : msg == WM_LBUTTONDOWN ? L"WM_LBUTTONDOWN" : msg == WM_LBUTTONUP ? L"WM_LBUTTONUP" : nullptr;
        if (name) {
            const auto& focus = detail::access(ui_).focused();
            trace_.push_back(std::wstring(name) + L"\t" + std::to_wstring(w) + L"\t" + ((l >> 30) & 1 ? L"repeat" : L"first") +
                             L"\tfocus=" + std::wstring(focus.begin(), focus.end()));
        }
    }
    switch (msg) {
    case WM_GETOBJECT:
        if (uia_ && static_cast<LONG>(l) == UiaRootObjectId) return uia_->getObject(w, l);
        break;
    case uiaDispatchMessage:
        if (uia_) {
            if (auto error = uia_->takeInternalError()) {
                access(ui_).stop(StopReasonKind::internalError, error->where, std::move(error->exception));
            } else {
                uia_->dispatch();
            }
        }
        return 0;
    case WM_APP+44:
        if (rendererFailure_) {
            if (failureCallback_) {
                auto failure = *rendererFailure_;
                try {
                    failureCallback_(failure);
                } catch (...) {
                    access(ui_).stop("onRendererFailed", std::current_exception());
                }
            } else { quit_ = true; close(); }
        }
        return 0;
    case WM_APP+43:
        diagnostics_.drain([this] { return bool(stopReason()); }); return 0;
    case postedWorkMessage_:
        if (hooks_ && hooks_->internalErrorOnce == RendererTestHooks::InternalErrorSite::windowProcedure) {
            hooks_->internalErrorOnce.reset();
            throw std::runtime_error("Injected window procedure failure");
        }
        runPosted(); return 0;
    case WM_APP+45:
        ui_.semantics().dispatchEvents(); return 0;
    case WM_PAINT: {
        ++paintMessages_;
        PAINTSTRUCT ps{};
        BeginPaint(window_, &ps);
        try { paint(); } catch (...) { EndPaint(window_, &ps); throw; }
        EndPaint(window_, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: if (renderer_) renderer_->resized(); refreshVisibility(); InvalidateRect(window_, nullptr, FALSE); return 0;
    case WM_SHOWWINDOW: case WM_WINDOWPOSCHANGED: refreshVisibility(); break;
    case WM_DPICHANGED: {
        auto r = reinterpret_cast<RECT*>(l);
        SetWindowPos(window_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto info = reinterpret_cast<MINMAXINFO*>(l);
        info->ptMinTrackSize = {static_cast<LONG>(400 * scale()), static_cast<LONG>(300 * scale())};
        return 0;
    }
    case WM_CLOSE: {
        if (closingRequest_) return 0;
        closingRequest_ = true;
        if (!rendererFailure_) { logIme(L"host:close"); finishComposition(); }
        if (stopReason()) return 0;
        auto decision = CloseDecision::close;
        if (closeCallback_) {
            try {
                decision = closeCallback_();
            } catch (...) {
                access(ui_).stop("onCloseRequested", std::current_exception());
            }
        }
        closingRequest_ = false;
        if (!stopReason() && decision == CloseDecision::close) quit_ = true;
        return 0;
    }
    case WM_SETFOCUS: {
        claim_.state().windowActive(true);
        POINT point{};
        if (GetFocus() == window_ && GetCursorPos(&point) && ScreenToClient(window_, &point)) updateHover(point.x, point.y);
        syncIme(); InvalidateRect(window_, nullptr, FALSE); return 0;
    }
    case WM_TIMER:
        if (w == presentRetryTimer) {
            KillTimer(window_, presentRetryTimer);
            refreshVisibility();
            if (!hidden_) InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        if (w == animationTimer) {
            if (!frameInterval_) return 0;
            KillTimer(window_, animationTimer);
            frameInterval_ = 0;
            refreshVisibility();
            if (!hidden_ && !rendererFailure_) {
                auto& state = claim_.state();
                if (transitionScheduled_ || GetUpdateRect(window_, nullptr, FALSE)) {
                    InvalidateRect(window_, nullptr, FALSE);
                } else {
                    detail::UiState::HostFrame clock(state);
                    state.dispatchFrames();
                    if (window_ && GetUpdateRect(window_, nullptr, FALSE)) pendingPaintTime_ = clock.time();
                }
            }
            scheduleAnimation();
            return 0;
        }
        if (w == tooltipTimer) {
            KillTimer(window_, tooltipTimer);
            detail::access(ui_).tooltipTime(GetTickCount64());
            scheduleTooltip();
            return 0;
        }
        if (w == dragScrollTimer) {
            POINT point{};
            if (drag_ != Drag::text || !GetCursorPos(&point) || !ScreenToClient(window_, &point)) { KillTimer(window_, dragScrollTimer); return 0; }
            dragText(point.x, point.y);
            return 0;
        }
        break;
    case WM_KILLFOCUS:
        logIme(L"wm:killfocus");
        claim_.state().windowActive(false);
        detail::access(ui_).cancelInput();
        drag_ = Drag::none;
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE) {
            detail::access(ui_).cancelInput();
            // An interrupted slider drag returns its thumb to the value's tick.
            if (drag_ == Drag::slider) { drag_ = Drag::none; InvalidateRect(window_, nullptr, FALSE); }
            detail::access(ui_).hoverRelease();
        }
        break;
    case WM_CANCELMODE:
        detail::access(ui_).cancelInput();
        drag_ = Drag::none;
        detail::access(ui_).hoverRelease();
        if (GetCapture() == window_) ReleaseCapture();
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(l) != window_) { detail::access(ui_).cancelInput(); detail::access(ui_).hoverRelease(); drag_ = Drag::none; KillTimer(window_, dragScrollTimer); InvalidateRect(window_, nullptr, FALSE); }
        return 0;
    case WM_MOUSEWHEEL: {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(window_, &point);
        int delta = GET_WHEEL_DELTA_WPARAM(w) * static_cast<int>(48 * scale()) / WHEEL_DELTA;
        (void)frame_.wheel(ui_, point.x, point.y, delta, (GET_KEYSTATE_WPARAM(w) & MK_SHIFT) != 0);
        followComposition();
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(window_, &point);
        int delta = GET_WHEEL_DELTA_WPARAM(w) * static_cast<int>(48 * scale()) / WHEEL_DELTA;
        (void)frame_.hwheel(ui_, point.x, point.y, delta);
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }
    case WM_SETTINGCHANGE:  // one case for every system setting we follow (a second label would not compile)
        refreshSystemAnimations();  // "Show animations in Windows"
        // "Always underline access keys and show keyboard focus": takes effect without a restart.
        if (w == SPI_SETKEYBOARDCUES || w == 0) claim_.state().setSystemKeyboardCues(systemKeyboardCues());
        break;
    case WM_RBUTTONDOWN: {
        detail::access(ui_).pointerPressed();  // the right button is a press in the client area too (code review 2026-11-12, item 1)
        SetFocus(window_);
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        auto before = detail::access(ui_).focused();
        // A press outside only dismisses the menu; the release is swallowed with it.
        if (detail::access(ui_).menuOpen() && detail::routeMenuPointer(detail::access(ui_), frame_, detail::PointerAction::rightPress, x, y)) {
            swallowRight_ = true;
            afterInput(before);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        if (std::exchange(swallowRight_, false)) return 0;
        auto before = detail::access(ui_).focused();
        if (detail::access(ui_).menuOpen()) {
            detail::routeMenuPointer(detail::access(ui_), frame_, detail::PointerAction::rightRelease, x, y);
            afterInput(before);
            return 0;
        }
        openPointerMenu(x, y);
        return 0;
    }
    case WM_CONTEXTMENU: {
        auto before = detail::access(ui_).focused();
        if (detail::access(ui_).menuOpen()) return 0;
        if (l == -1) {
            finishComposition();
            detail::access(ui_).keyDown({Key::menu, false, false, false, 0});
            afterInput(before);
        } else {
            POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(window_, &point);
            openPointerMenu(point.x, point.y);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        detail::access(ui_).pointerPressed();  // any press in the client area hides the indicator
        SetFocus(window_);
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        const bool touch = synthesizedByTouch();
        if (detail::access(ui_).menuOpen()) {
            auto before = detail::access(ui_).focused();
            // Outside the menu the press only closes it: it reaches nothing underneath.
            if (detail::routeMenuPointer(detail::access(ui_), frame_, detail::PointerAction::press, x, y)) swallowLeft_ = true;
            afterInput(before);
            return 0;
        }
        auto before = detail::access(ui_).focused();
        pendingHigh_ = 0;
        const auto* hit = detail::hitPlacement(frame_, x, y);
        if (!hit || !hit->dropdownPanel) detail::access(ui_).closePopup();
        if ((thumbGrab_ = detail::pressThumb(ui_, frame_, hit, x, y))) {
            drag_ = Drag::thumb;
            if (!touch) detail::access(ui_).hoverCapture({});  // the thumb is not a component: keep what is hovered
            SetCapture(window_);
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        if (!hit || !detail::componentType(hit->kind).acceptsPointer()) return 0;
        Id id = hit->id;
        const auto& type = detail::componentType(hit->kind);
        const bool onList = type.hasRowCursor();  // afterInput may arrange again, which replaces the frame hit points into
        finishComposition();
        if (detail::access(ui_).pointerDown(id, frame_.optionAt(*hit, x, y))) {
            if (type.selectsText()) {
                // Core counts the clicks (double click time and box come from the current Windows settings) and
                // picks a caret, a word or a paragraph; a drag then grows the selection by the same unit.
                auto at = detail::placementTextHit(frame_, id, x, y);
                auto cell = detail::placementTextCell(frame_, id, x, y);
                claim_.state().setClickSettings({GetDoubleClickTime(), GetSystemMetrics(SM_CXDOUBLECLK), GetSystemMetrics(SM_CYDOUBLECLK)});
                detail::access(ui_).textPointerDown(id, at, cell, x, y, (w & MK_SHIFT) != 0);
                drag_ = Drag::text;
                if (!touch) detail::access(ui_).hoverCapture(id);
            }
            if (type.beginValueDrag(detail::access(ui_), *hit, x, scale())) drag_ = Drag::slider;
            SetCapture(window_);
        }
        afterInput(before);
        // A pointer already targets a visible row. Revealing the list's entry cursor here
        // would move the row before button-up and cancel or redirect the click.
        if (onList) reveal_.clear();
        return 0;
    }
    case WM_MOUSELEAVE:
        detail::access(ui_).pointerLeft();
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        const bool touch = synthesizedByTouch();
        if (!touch) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0};
            TrackMouseEvent(&track);
        }
        updateHover(x, y, touch);
        if (detail::access(ui_).menuOpen()) {
            // A menu row's hover is its own highlight (lines are ignored); touch moves do not hover.
            if (!touch) detail::routeMenuPointer(detail::access(ui_), frame_, detail::PointerAction::move, x, y);
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        if (drag_ == Drag::text && (w & MK_LBUTTON)) {
            dragText(x, y);
        } else if (drag_ == Drag::slider && (w & MK_LBUTTON)) {
            detail::access(ui_).sliderPointer(detail::access(ui_).focused(), x);
            InvalidateRect(window_, nullptr, FALSE);
        } else if (drag_ == Drag::thumb && (w & MK_LBUTTON)) {
            if (thumbGrab_) detail::dragThumb(ui_, frame_, *thumbGrab_, x, y);
            followComposition();
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        auto before = detail::access(ui_).focused();
        if (std::exchange(swallowLeft_, false)) return 0;
        if (detail::access(ui_).menuOpen()) {
            detail::routeMenuPointer(detail::access(ui_), frame_, detail::PointerAction::release, x, y);
            afterInput(before);
            return 0;
        }
        if (drag_ == Drag::slider) {
            const auto id = detail::access(ui_).focused();
            detail::access(ui_).sliderPointer(id, x);
            detail::access(ui_).pointerUp(id);
        } else if (drag_ == Drag::none) {
            const auto* hit = detail::hitPlacement(frame_, x, y);
            // Settle the press before releasing capture; capture loss would cancel it.
            detail::access(ui_).pointerUp(hit ? std::string_view(hit->id) : std::string_view{}, hit ? frame_.optionAt(*hit, x, y) : std::nullopt);
        }
        if (drag_ == Drag::text) detail::access(ui_).endTextDrag();
        drag_ = Drag::none; thumbGrab_.reset();
        KillTimer(window_, dragScrollTimer);
        if (GetCapture() == window_) ReleaseCapture();
        detail::access(ui_).hoverRelease();
        updateHover(x, y, synthesizedByTouch());  // the pointer may have left the dragged component
        afterInput(before);
        return 0;
    }
    case WM_SYSKEYDOWN:
        if (w == VK_F4 && (l & (1LL << 29))) { SendMessageW(window_, WM_CLOSE, 0, 0); return 0; }
        if (w == VK_F10 || w == VK_MENU) {
            // Alt and F10 close an open menu; Shift+F10 opens one. Their release must not reach the
            // system menu, which would take focus away from the window.
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (detail::access(ui_).menuOpen() || (w == VK_F10 && shift)) {
                auto before = detail::access(ui_).focused();
                finishComposition();
                detail::access(ui_).keyDown({mapKey(w), shift, false, (l & (1LL << 30)) != 0, 0});
                afterInput(before);
                menuSysSwallow_ = true;
                return 0;
            }
        }
        break;
    case WM_SYSKEYUP:
        if ((w == VK_F10 || w == VK_MENU) && std::exchange(menuSysSwallow_, false)) return 0;
        break;
    case WM_KEYDOWN: {
        if (w == VK_PROCESSKEY || w == VK_PACKET) break;  // owned by the IME / injected text
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0, shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        KeyPress key{mapKey(w), shift, ctrl, (l & (1LL << 30)) != 0, 0};
        if (ctrl && w >= 'A' && w <= 'Z') key.letter = static_cast<char16_t>(w);
        if (key.key == Key::other && !key.letter) break;
        auto before = detail::access(ui_).focused();
        if (key.key == Key::tab) finishComposition();
        // Space runs a menu item; the character it also produces must not then type into the field.
        if (key.key == Key::space && detail::access(ui_).menuOpen()) dropSpaceChar_ = true;
        detail::access(ui_).keyDown(key);
        if (const auto* focused = detail::access(ui_).find(detail::access(ui_).focused());
            focused && detail::revealsRowCursor(focused->kind, key.key))
            reveal_ = focused->id;
        afterInput(before);
        return 0;
    }
    case WM_KEYUP: {
        auto before = detail::access(ui_).focused();
        dropSpaceChar_ = false;
        detail::access(ui_).keyUp(mapKey(w));
        afterInput(before);
        return 0;
    }
    case WM_CHAR: {
        auto ch = static_cast<char16_t>(w);
        if (ch == u' ' && std::exchange(dropSpaceChar_, false)) return 0;
        if (ch >= 0xd800 && ch <= 0xdbff) { pendingHigh_ = ch; return 0; }
        std::u16string text;
        if (ch >= 0xdc00 && ch <= 0xdfff) {
            if (!pendingHigh_) return 0;
            text = {pendingHigh_, ch};
        } else text = std::u16string(1, ch);
        pendingHigh_ = 0;
        auto before = detail::access(ui_).focused();
        detail::access(ui_).textInput(text);  // a focused button simply refuses committed characters
        afterInput(before);
        return 0;
    }
    case WM_IME_SETCONTEXT: return DefWindowProcW(window_, msg, w, l & ~ISC_SHOWUICOMPOSITIONWINDOW);
    case WM_IME_STARTCOMPOSITION: logIme(L"wm:ime-start"); return 0;
    case WM_IME_COMPOSITION: {
        auto imc = ImmGetContext(window_);
        if (!imc) return 0;
        if (l & GCS_RESULTSTR) {
            auto result = composition(imc, GCS_RESULTSTR);
            detail::access(ui_).compositionCommit(result);
            logIme(L"wm:ime-result", result);
        }
        if (l & GCS_COMPSTR) {
            auto preedit = composition(imc, GCS_COMPSTR);
            auto caret = ImmGetCompositionStringW(imc, GCS_CURSORPOS, nullptr, 0);
            detail::access(ui_).compositionUpdate(preedit, static_cast<unsigned>(std::max(0L, caret)));
            logIme(L"wm:ime-compose", preedit);
        }
        ImmReleaseContext(window_, imc);
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }
    case WM_IME_ENDCOMPOSITION:
        detail::access(ui_).compositionCancel();  // no-op after a result; discards a canceled preedit
        logIme(L"wm:ime-end");
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    case WM_IME_CHAR: return 0;  // results arrive through GCS_RESULTSTR; avoid double insertion
    case WM_IME_REQUEST:
        if (w == IMR_QUERYCHARPOSITION && l) {
            auto info = reinterpret_cast<IMECHARPOSITION*>(l);
            const auto* field = detail::findPlacement(frame_, detail::access(ui_).focused());
            const auto* session = detail::access(ui_).edit(detail::access(ui_).focused());
            if (!field || !session || info->dwSize < sizeof(IMECHARPOSITION)) return 0;
            auto at = session->composing ? session->begin() + std::min<unsigned>(info->dwCharPos, static_cast<unsigned>(session->preedit.size()))
                                         : session->selection.caret;
            const auto anchor = field->caretRect(at);
            info->pt = {anchor.x, anchor.y};
            ClientToScreen(window_, &info->pt);
            info->cLineHeight = static_cast<UINT>(anchor.h);
            GetWindowRect(window_, &info->rcDocument);
            return 1;
        }
        break;
    }
    return DefWindowProcW(window_, msg, w, l);
}
}

namespace isoduo {
struct Desktop::Impl {
    std::unique_ptr<detail::DesktopHost> host;
    DesktopConfig options;
    std::thread::id owner = std::this_thread::get_id();
    bool running = false;
};
Desktop::Desktop(std::unique_ptr<Impl> impl):impl_(std::move(impl)) {}
Desktop::~Desktop() = default;
detail::DesktopHost& detail::DesktopHost::fromDesktop(Desktop& desktop) { return *desktop.impl_->host; }
CreateResult Desktop::create(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page, ScrollState& scroll, DesktopConfig options) {
    return detail::UiState::publicOperation(&detail::access(ui), [&] {
        return detail::DesktopHost::createForTest(ui, appearance, std::move(page), scroll, std::move(options), nullptr);
    });
}
CreateResult detail::DesktopHost::createForTest(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page, ScrollState& scroll, DesktopConfig options, detail::RendererTestHooks* hooks) {
    if (ui.stopReason()) return {Status::failed, {}, {}};
    HostClaim claim(ui);
    if (claim.status() == Status::busy) return {Status::busy, {}, {}};
    if (options.backend && *options.backend != DesktopBackendKind::windows)
        return {Status::failed, StartupFailure{StartupFailureKind::window, {}, {},
            u"Requested desktop backend is unavailable on Windows", options.backend}, {}};
    std::unique_ptr<Desktop> desktop;
    try {
        desktop.reset(new Desktop(std::make_unique<Desktop::Impl>()));
        auto& impl = *desktop->impl_;
        impl.options = std::move(options);
        impl.host.reset(new DesktopHost(std::move(claim), ui, appearance, std::move(page), scroll, impl.options, false, false, hooks));
        if (ui.stopReason()) return {Status::failed, {}, {}};
        if (desktop->impl_->options.onCloseRequested) {
            auto ptr = desktop.get();
            ptr->impl_->host->onCloseRequest([ptr] { return ptr->impl_->options.onCloseRequested(*ptr); });
        }
        if (desktop->impl_->options.onRendererFailed) {
            auto ptr=desktop.get();
            ptr->impl_->host->onRendererFailure([ptr](const RendererFailure& failure) { ptr->impl_->options.onRendererFailed(*ptr,failure); });
        }
        return {Status::ok,{},std::move(desktop)};
    } catch (StartupError& error) {
        error.failure.backend = DesktopBackendKind::windows;
        return {Status::failed, std::move(error.failure), {}};
    } catch (...) {
        access(ui).stop(StopReasonKind::internalError, "desktop startup", std::current_exception());
        if (desktop && desktop->impl_->host) desktop->impl_->host->reportStopAndRelease();
        return {Status::failed, {}, {}};
    }
}
RunResult Desktop::run() {
    if (std::this_thread::get_id() != impl_->owner) return {Status::wrongThread, {}, {}};
    auto& host = *impl_->host;
    if (impl_->running || !host.window()) {
        if (const auto& stop = host.stopReason()) return {Status::failed, {}, {}, stop};
        return {impl_->running ? Status::busy : Status::notFound, {}, {}};
    }
    impl_->running = true;
    struct RunScope {
        bool& running;
        ~RunScope() { running = false; }
    } run{impl_->running};
    RunResult result;
    try {
        if (!host.finishStop()) {
            ShowWindow(host.window(), SW_SHOW);
            if (host.window()) SetFocus(host.window());
            if (host.window()) UpdateWindow(host.window());
        }
        const auto exitCode = host.run();
        if (!host.stopReason()) {
            if (host.rendererFailure()) result = {Status::rendererFailed, host.rendererFailure(), {}};
            else if (exitCode) result.status = Status::failed;
        }
        host.close();
    } catch (...) {
        if (host.stopReason()) std::terminate();
        detail::access(host.ui_).stop(StopReasonKind::internalError, "Desktop::run", std::current_exception());
        host.finishStop();
    }
    if (const auto& stop = host.stopReason()) return {Status::failed, {}, {}, stop};
    return result;
}
Result Desktop::setTitle(std::u16string title) {
    auto& host = *impl_->host;
    if (host.stopAdmission_->load(std::memory_order_acquire)) return {Status::failed, {}};
    return detail::UiState::publicOperation(&detail::access(host.ui_), [&]() -> Result {
        if (std::this_thread::get_id() != impl_->owner) return {Status::wrongThread, u"Operation requires the UI thread"};
        if (!validSingleLine(title, title.size())) {
            constexpr auto message = u"Title must be valid single-line text";
            if (host.window() && !host.quit_)
                return detail::access(host.ui_).rejectUsage("Desktop::setTitle", message);
            detail::writeDesktopUsageDiagnostic("Isoduo usageError Desktop::setTitle: Title must be valid single-line text\n");
            return {Status::invalidValue, message};
        }
        if (!SetWindowTextW(host.window(), detail::wide(title).c_str())) return {Status::failed, u"Unable to set window title"};
        return {};
    });
}
Result Desktop::close() {
    auto& host = *impl_->host;
    return detail::UiState::publicOperation(&detail::access(host.ui_), [&]() -> Result {
        if (std::this_thread::get_id() != impl_->owner) return {Status::wrongThread, u"Operation requires the UI thread"};
        host.requestQuit();
        return {};
    });
}
void* Desktop::nativeWindow() const { return impl_->host->window(); }
Result Desktop::post(std::function<void()> work) { return impl_->host->post(std::move(work)); }
Result Desktop::rebuildRenderer() {
    auto& host = *impl_->host;
    return detail::UiState::publicOperation(&detail::access(host.ui_), [&] { return host.rebuildRenderer(); });
}
bool Desktop::rendererFailed() const { return impl_->host->rendererFailed(); }
const RendererCapabilities& Desktop::capabilities() const noexcept { return impl_->host->capabilities(); }
RunResult runDesktop(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page, ScrollState& scroll, DesktopConfig config) {
    auto creation=Desktop::create(ui,appearance,std::move(page),scroll,std::move(config));
    if (!creation.desktop) {
        if (const auto& stop = ui.stopReason()) return {Status::failed, {}, {}, stop};
        return {creation.status, {}, std::move(creation.failure)};
    }
    return creation.desktop->run();
}
}
