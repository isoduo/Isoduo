#include "font_files.hpp"
#include "utf.hpp"
#include "core_internal.hpp"
#include "host_boundary.hpp"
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
// Enough for every timer of the host and a few of the application's; a timer due again at once waits for the next paint.
constexpr int timersPerPaint = 8;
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
std::wstring wide(std::u16string_view text) { return std::wstring(text.begin(), text.end()); }

constexpr std::size_t extraPaints = 64;  // room in the list for the windows painted beside the one from the queue
BOOL CALLBACK paintIfPending(HWND window, LPARAM list) {
    auto& painted = *reinterpret_cast<std::vector<HWND>*>(list);
    if (painted.size() == painted.capacity()) return FALSE;  // never allocate inside the system's callback
    if (std::find(painted.begin(), painted.end(), window) == painted.end() && GetUpdateRect(window, nullptr, FALSE)) {
        painted.push_back(window);
        UpdateWindow(window);
    }
    return TRUE;
}
// Windows offers WM_PAINT for the same window of a thread for as long as it has a paint pending, and an animating
// window has one again as soon as it has painted. So a paint taken from the queue brings the thread's other pending
// windows with it. Adds the windows it paints to `painted`, which holds those that have had their paint already.
void paintOtherWindows(std::vector<HWND>& painted) {
    painted.reserve(painted.size() + extraPaints);
    EnumThreadWindows(GetCurrentThreadId(), paintIfPending, reinterpret_cast<LPARAM>(&painted));
}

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
    : claim_(std::move(claim)), ui_(ui), appearance_(appearance), diagnostics_(options.onDiagnostic,&ui),
      text_(systemFontFile, [this](const RenderDiagnostic& event) { diagnostics_.push(event); if(window_) PostMessageW(window_,WM_APP+43,0,0); }),
      hostSession_(*this, claim_, ui, appearance, measure_, std::move(page), scroll), hooks_(hooks) {
    if (claim_.status() == Status::busy) throw std::logic_error("Ui already has a host");
    debugContext_ = options.debugContext;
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
            relayout();
            return hostSession_.frame();
        }, hooks_);
        inputContext_ = ImmGetContext(window_);
        if (inputContext_) ImmReleaseContext(window_, inputContext_);
        clipboard_ = std::make_unique<WindowsClipboard>(window_);
        claim_.state().setClipboard(clipboard_.get());
        claim_.state().bindAppearance(&appearance_);
        hostSession_.startClocks();
        claim_.state().setSystemKeyboardCues(systemKeyboardCues());
        claim_.state().scheduleFrames = [this] { scheduleTimer(); };
        refreshSystemAnimations();
        claim_.state().setClickClock([] { return static_cast<std::uint64_t>(GetTickCount64()); });  // multi-click counting
        refreshVisibility();
        claim_.state().onInvalidate([this] {
            hostSession_.invalidateLayout();
            if (window_) { scheduleTimer(); requestRedraw(); }
        });
        // Cursor keys need the current wrapping; a key can arrive before the paint that would settle it.
        claim_.state().onRelayout([this] { relayout(); });
        claim_.state().onSemanticPending([this] { if (window_) PostMessageW(window_, WM_APP + 45, 0, 0); });
        claim_.state().onReveal([this](const Id& id) { hostSession_.reveal(id); if (window_) requestRedraw(); });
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
            const auto client = geometry();
            if (client.width <= 0 || client.height <= 0) return;
            hostSession_.reveal(detail::access(ui_).focused());
            relayout();
            syncIme();
        });
        claim_.state().beforeFocus([this] { finishComposition(); });
        RendererTestHooks::injectInternalError(hooks_, RendererTestHooks::InternalErrorSite::startupRenderer);
        recovery_.initialize();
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
    try {
        return recovery_.rebuild(painting_);
    } catch (...) {
        claim_.stop(StopReasonKind::internalError, "renderer rebuild", std::current_exception());
        finishStop();
        return {Status::failed, {}};
    }
}
std::vector<const AtlasPage*> DesktopHost::rendererAtlasPages() const {
    return text_.atlasPages();
}
void DesktopHost::resumeAfterRendererRebuild() {
    scheduleTimer();
    requestRedraw();
}
void DesktopHost::stopTimers() {
    cancelTimer();
    for (auto timer : {dragScrollTimer, presentRetryTimer}) KillTimer(window_, timer);
}
void DesktopHost::discardFrame() {
    paintObservations_.clear(); // Renderer::draw discards the failed submission.
}
void DesktopHost::closeAfterRendererFailure() {
    quit_ = true;
    close();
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
                return detail::publicOperation(&state, [&] { return state.rejectUsage("Desktop::post", emptyPostMessage); });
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
        if (quit_ || !window_ || !live()) break;
        if (!access(ui_).callApplication(detail::Stop{"post"}, std::array<bool*, 0>{}, item)) break;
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
    terminateIfThrows([&] {
        diagnostics_.notifyStop(*stopReason());
        if (hooks_ && hooks_->internalErrorOnce == RendererTestHooks::InternalErrorSite::stopCleanup) {
            hooks_->internalErrorOnce.reset();
            throw std::runtime_error("Injected stop cleanup failure");
        }
        release();
    });
}
void DesktopHost::close() {
    if (claim_.status() != Status::ok) return;
    checkPostFailure(true);
    if (!finishStop()) release();
}
void DesktopHost::release() {
    if (claim_.status() != Status::ok) return;
    if (!recovery_.prepareTeardownOrStop()) return reportStopAndRelease();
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
    if (window_ && !recovery_.failed()) hostSession_.cancelComposition();
    if (window_) { cancelTimer(); KillTimer(window_, dragScrollTimer); }
    if (!window_) { claim_.release(); return; }
    ImmAssociateContext(window_, inputContext_);
    SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
    recovery_.releaseRenderer();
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
        if (msg.message == WM_PAINT) {
            std::vector<HWND> painted{msg.hwnd};
            paintOtherWindows(painted);
        }
    }
    if (claim_.status() == Status::ok) finishStop();
    return result < 0 || failed_ ? 1 : quit_ ? 0 : static_cast<int>(msg.wParam);
}
// Windows hands out WM_TIMER only when no WM_PAINT is pending, and a window whose every frame asks for the next always
// has one. Input and posted messages still come before both, so taking the due timers here keeps their order.
void DesktopHost::dispatchDueTimers() {
    MSG timer{};
    for (int taken = 0; taken < timersPerPaint && !finishStop() && !quit_; ++taken) {
        if (!PeekMessageW(&timer, nullptr, WM_TIMER, WM_TIMER, PM_REMOVE)) return;
        if (timer.message == WM_QUIT) {  // a filter does not hold it back; the loop takes it in its turn
            PostQuitMessage(static_cast<int>(timer.wParam));
            return;
        }
        DispatchMessageW(&timer);
    }
}
void DesktopHost::dispatch(MSG& message) try {
    if (message.message == WM_PAINT) dispatchDueTimers();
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
void DesktopHost::deliverTimerForTest() {
    if (timerDue_) SendMessageW(window_, WM_TIMER, sessionTimer, 0);
}
void DesktopHost::cancelTimer() {
    timerDue_.reset();
    timerDelay_ = 0;
    KillTimer(window_, sessionTimer);
}
void DesktopHost::scheduleTimer() {
    if (!window_ || claim_.status() != Status::ok) return;
    const auto time = now();
    const auto next = recovery_.failed() ? std::nullopt : hostSession_.nextDeadline(hidden_, time);
    if (!next) return cancelTimer();
    // Setting a timer again restarts its wait. Keep the one that is set for this time, or already overdue.
    if (timerDue_ && (*timerDue_ == *next || (*timerDue_ <= time && *next <= time))) return;
    const auto wait = std::chrono::ceil<std::chrono::milliseconds>(*next - std::chrono::floor<std::chrono::milliseconds>(time));
    timerDue_ = next;
    timerDelay_ = static_cast<UINT>(std::clamp<std::chrono::milliseconds::rep>(wait.count(), 1, USER_TIMER_MAXIMUM));
    SetTimer(window_, sessionTimer, timerDelay_, nullptr);
}
void DesktopHost::runTimer() {
    if (!timerDue_) return;
    // The native timer may fire a little before the session's clock reaches its time.
    const auto reached = std::max(*timerDue_, now());
    cancelTimer();
    refreshVisibility();
    hostSession_.runDueTimers(reached);
    if (live() && !hidden_ && !recovery_.failed() && hostSession_.animationDue(reached) &&
        !GetUpdateRect(window_, nullptr, FALSE)) {
        const auto prepared = hostSession_.prepareFrame(false, false, HostSession::FrameOpportunity::dispatch);
        if (prepared.disposition == HostSession::FrameDisposition::awaitingPaint) requestRedraw();
    }
    scheduleTimer();
}
void DesktopHost::refreshSystemAnimations() {
    const bool enabled = animationReader_ ? animationReader_() : systemClientAnimations();
    claim_.state().setSystemMotion(enabled ? MotionPreference::noPreference : MotionPreference::off);
}
void DesktopHost::refreshVisibility() {
    const bool unavailable = hiddenReader_ ? hiddenReader_() : !window_ || IsIconic(window_) || !IsWindowVisible(window_) || cloaked(window_);
    covered_ = !unavailable && (coveredReader_ ? coveredReader_() : !hiddenReader_ && coveredByAnotherWindow(window_));
    const bool hidden = unavailable || covered_;
    if (hidden == hidden_) { scheduleTimer(); return; }
    hidden_ = hidden;
    if (hidden) {
        if (window_) KillTimer(window_, presentRetryTimer);
    }
    hostSession_.setFrameHidden(hidden);
    scheduleTimer();  // hiding lands every running transition at once
}
// Windows tags mouse messages that touch or pen input synthesizes in the message extra info.
bool DesktopHost::touchSignature(std::uintptr_t extraInfo) { return (extraInfo & 0xFFFFFF00) == 0xFF515700; }
bool DesktopHost::synthesizedByTouch() const { return touchSource_ ? touchSource_() : touchSignature(static_cast<std::uintptr_t>(GetMessageExtraInfo())); }
void DesktopHost::updateHover(int x, int y, bool touch) {
    detail::access(ui_).pointerOver(hostSession_.frame(), x, y, touch);
}
void DesktopHost::followFocus() {
    const bool revealing = hostSession_.followFocus();
    if (!revealing && detail::access(ui_).focused() == syncedFocus_) return;
    syncIme();
    requestRedraw();
}
void DesktopHost::pump() {
    if (finishStop()) return;
    followFocus();
    MSG msg{};
    std::vector<HWND> painted;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) { failed_ = true; break; }
        // One frame of each window per call. Everything else queued has been handled by the time a window paints again
        // (WM_PAINT stays pending until then), so a window whose every frame asks for the next cannot hold the caller.
        const bool paint = msg.message == WM_PAINT;
        if (paint) {
            if (std::find(painted.begin(), painted.end(), msg.hwnd) != painted.end()) break;
            painted.push_back(msg.hwnd);
        }
        dispatch(msg);
        if (stopReason()) return;
        if (paint) {
            paintOtherWindows(painted);  // runs application code, which may stop the UI
            if (finishStop()) return;
        }
    }
    diagnostics_.drain([this] { return bool(stopReason()); });
    finishStop();
}

ClientGeometry DesktopHost::geometry() const {
    RECT client{};
    if (!GetClientRect(window_, &client)) return {};
    // The offscreen performance run draws a fixed size, whatever the window's size is.
    if (painting_ && perfEnabled_ && perfOffscreen_ && client.right > 0 && client.bottom > 0) return {3840, 2160, 2.f};
    return {client.right, client.bottom, scale()};
}
// The one redraw request of the window. Without a window (the host was closed) it asks for nothing: a null handle would
// ask every window of the system to redraw.
void DesktopHost::requestRedraw() {
    if (!window_) return;
    if (redrawObserver_) redrawObserver_(window_);
    InvalidateRect(window_, nullptr, FALSE);
}
// False once the application's code, run for the message being handled, has stopped the UI or closed the host: the window
// and the claim on the Ui are gone, and nothing of the message may use either.
bool DesktopHost::live() const { return !stopReason() && claim_.status() == Status::ok; }
// Windows can take the focus back and return it while a window gains it. The press continues when that is all that
// happened, and is dropped after any newer button input or cancellation, or when the focus stays elsewhere.
std::optional<std::uint64_t> DesktopHost::focusForPress() {
    const auto before = hostSession_.pointerRevision();
    const auto outer = std::exchange(pressFocus_, before);
    SetFocus(window_);
    const auto expected = std::exchange(pressFocus_, outer);
    if (!live() || expected != hostSession_.pointerRevision()) return {};
    if (expected != before && GetFocus() != window_) return {};
    return expected;
}
void DesktopHost::releasePointer() {
    if (GetCapture() != window_) return;
    releasingCapture_ = true;
    ReleaseCapture();
    releasingCapture_ = false;
}
void DesktopHost::sendPointer(PointerAction action, int x, int y, WPARAM keys) {
    hostSession_.pointer({action, x, y, (keys & MK_SHIFT) != 0, static_cast<std::uint64_t>(GetTickCount64()),
                          synthesizedByTouch(), action == PointerAction::move && !(keys & MK_LBUTTON)});
    scheduleDragScroll();
}
void DesktopHost::sendWheel(WPARAM w, LPARAM l, bool horizontal) {
    POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    ScreenToClient(window_, &point);
    const int amount = GET_WHEEL_DELTA_WPARAM(w) * static_cast<int>(48 * scale()) / WHEEL_DELTA;
    hostSession_.wheel({point.x, point.y, amount, horizontal, (GET_KEYSTATE_WPARAM(w) & MK_SHIFT) != 0});
}
void DesktopHost::cancelPointer() {
    hostSession_.cancelPointer();
    scheduleDragScroll();
}
void DesktopHost::scheduleDragScroll() {
    if (!window_) return;
    const auto deadline = hostSession_.dragDeadline();
    if (!deadline) { KillTimer(window_, dragScrollTimer); return; }
    const auto now = static_cast<std::uint64_t>(GetTickCount64());
    SetTimer(window_, dragScrollTimer, static_cast<UINT>(*deadline > now ? *deadline - now : 1), nullptr);
}
void DesktopHost::prepareAtlas(float scale) {
    if (atlasScale_ && atlasScale_ != scale) text_.clearAtlas();
    atlasScale_ = scale;
}
void DesktopHost::updateLayout() {
    const auto client = geometry();
    if (client.width <= 0 || client.height <= 0) return;
    prepareAtlas(client.scale);
    hostSession_.arrange();
}
Frame DesktopHost::arrangeAt(int width, int height, float scale) {
    prepareAtlas(scale);
    return hostSession_.arrangePage({width, height, scale}, hostSession_.revealTarget());
}
void DesktopHost::paint() {
    hostSession_.invalidateLayout();
    paintFrame(HostSession::FrameOpportunity::verificationPaint);
}
void DesktopHost::paintFrame(HostSession::FrameOpportunity opportunity) {
    if (recovery_.failed() || !live() || !recovery_.renderer() ||
        (renderBackend_ == RenderBackendKind::vulkan && IsIconic(window_))) return;
    if (painting_) {
        // Paint delivered during preparation must leave its redraw with the active frame.
        if (hostSession_.preparingFrame()) hostSession_.prepareFrame(true, hidden_, HostSession::FrameOpportunity::paint);
        return;
    }
    struct Guard { bool& flag; explicit Guard(bool& f):flag(f){flag=true;} ~Guard(){flag=false;} } guard(painting_);
    auto start=std::chrono::steady_clock::now();
    refreshVisibility();
    const auto prepared = hostSession_.prepareFrame(true, hidden_, opportunity);
    if (prepared.disposition != HostSession::FrameDisposition::draw) {
        // A covered paint can leave a pending redraw after refreshVisibility scheduled the timer.
        if (prepared.disposition == HostSession::FrameDisposition::paused) scheduleTimer();
        return;
    }
    // Layout and callbacks can invalidate while preparing. This paint satisfies that region
    // unless the final layout pass left more work for another frame.
    if (prepared.redrawNextFrame) requestRedraw();
    else ValidateRect(window_, nullptr);
    scheduleTimer();
    // Draw at the size the current frame was arranged for.
    const auto [width, height, s] = hostSession_.geometry();
    auto afterLayout=std::chrono::steady_clock::now();
    RendererTestHooks::injectInternalError(hooks_, RendererTestHooks::InternalErrorSite::displayList);
    RecordingCanvas recording(width, height, detail::access(ui_).effectivePalette(appearance_).background);
    paintObservations_.clear();
    recording.countInk = observePaint_;
    hostSession_.drawPreparedFrame(prepared, [&] {
        draw(recording, hostSession_.frame(), s, GetFocus() == window_);
    });
    if (stopReason()) return;
    auto afterList=std::chrono::steady_clock::now();
    for (const auto& observation : recording.list.observations) {
        paintObservations_.push_back({static_cast<PaintObservation::Type>(observation.type), observation.owner, observation.text,
            observation.bounds, observation.clip, observation.color,
            commandInk(recording.list, observation.begin, observation.end, observation.clip, width, height),
            observation.popup, observation.tooltip, observation.bold, observation.italic});
    }
    if(perfEnabled_ && perfDelay_) Sleep(static_cast<DWORD>(perfDelay_));
    auto beforeGpu=std::chrono::steady_clock::now();
    double submission=0; std::chrono::steady_clock::time_point presented;
    double gpu=0;
    try { gpu=recovery_.renderer()->draw(recording.list, width, height, perfEnabled_, perfOffscreen_, &submission, &presented); }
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
        recovery_.fail(e);
        PostMessageW(window_,WM_APP+43,0,0);
        PostMessageW(window_,WM_APP+44,0,0);
        return;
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
    scheduleTimer();
    PostMessageW(window_,WM_APP+43,0,0);
}
Frame DesktopHost::layout(int width, int height, float s, ScrollState& scroll, std::string_view reveal) {
    auto frame = hostSession_.arrangePage({width, height, s}, scroll, reveal);
    diagnostics_.drain([this] { return !live() || quit_; });
    return frame;
}
Frame DesktopHost::render(int width, int height, float s, const std::filesystem::path& bmp, Image* copy) {
    auto frame = arrangeAt(width, height, s);
    if (stopReason()) return frame;
    hostSession_.dropReveal();
    RecordingCanvas recording(width, height, detail::access(ui_).effectivePalette(appearance_).background);
    draw(recording, frame, s, true);
    auto image = renderBackend_ == RenderBackendKind::vulkan ? recovery_.renderer()->readBack(recording.list, width, height) :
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
    diagnostics_.drain([this] { return !live() || quit_; });
    return frame;
}

GpuComparison DesktopHost::compareGpu(int width, int height, float s, int fault, Frame* comparedFrame) {
    auto frame = arrangeAt(width, height, s);
    if (stopReason()) {
        if (comparedFrame) *comparedFrame = {};
        return {};
    }
    RecordingCanvas recording(width, height, detail::access(ui_).effectivePalette(appearance_).background);
    draw(recording, frame, s, true);
    if (comparedFrame) *comparedFrame = std::move(frame);
    return compareDrawList(*recovery_.renderer(), recording.list, width, height, fault);
}
std::string DesktopHost::rendererName() const { return recovery_.renderer()->name(); }

bool DesktopHost::compareLegacy(int width, int height, float s) {
    auto frame = arrangeAt(width, height, s);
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

LONG DesktopHost::readComposition(HIMC imc, DWORD kind, void* buffer, DWORD bytes) const {
    return compositionReader_ ? compositionReader_(kind, buffer, bytes) : ImmGetCompositionStringW(imc, kind, buffer, bytes);
}
std::u16string DesktopHost::compositionText(HIMC imc, DWORD kind) const {
    LONG bytes = readComposition(imc, kind, nullptr, 0);
    if (bytes <= 0 || bytes > 8192 || bytes % 2) return {};
    std::u16string value(static_cast<std::size_t>(bytes) / 2, u'\0');
    return readComposition(imc, kind, value.data(), bytes) == bytes ? value : std::u16string{};
}
void DesktopHost::logIme(const wchar_t* event, std::u16string_view detail) {
    const detail::HostInput state(detail::access(ui_));
    const Id id = state.focused();
    const auto session = state.edit(id);
    std::wstring line = event;
    line += L"\t" + wide(detail) + L"\tfocus=" + std::wstring(id.begin(), id.end());
    if (session) line += L"\ttext=" + wide(session->text) + L"\tcomposing=" + (session->composing ? L"1" : L"0") +
                         L"\tpreedit=" + wide(session->preedit);
    if (tracing_) imeLog_.push_back(std::move(line));  // bounded by the verification run
}
void DesktopHost::finishComposition() {
    if (!live()) return;
    const detail::HostInput state(detail::access(ui_));
    const auto revision = state.textSession();
    const auto session = state.edit(state.focused());
    if (!live() || revision != state.textSession() || !session || !session->composing) return;
    logIme(L"host:complete-request");
    if (!live() || revision != state.textSession()) return;
    const auto window = window_;
    if (auto imc = ImmGetContext(window)) {
        ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_COMPLETE, 0);
        ImmReleaseContext(window, imc);
        if (!live() || revision != state.textSession()) return;
        if (hostSession_.composing() && live() && revision == state.textSession()) {
            // The IME did not deliver a result synchronously: discard on both sides. The next paint
            // gives the field a new target.
            hostSession_.cancelComposition();
            requestRedraw();
            logIme(L"host:complete-ignored-canceled");
        }
    }
}
void DesktopHost::syncIme() {
    if (!live()) return;
    auto& state = claim_.state();
    const Id id = state.focused();
    const auto revision = state.focusRevision();
    syncedFocus_ = id;
    if ((inputContext_ || compositionReader_) && readComposition(inputContext_, GCS_COMPSTR, nullptr, 0) > 0 &&
        !hostSession_.composing()) {
        // Core dropped or never took this composition (focus moved, owner reset): keep the IME in step.
        ImmNotifyIME(inputContext_, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
        logIme(L"host:ime-cancel-stale");
    }
    // Only a field in the frame can be the target, and input can focus one before the next paint.
    if (!live() || revision != state.focusRevision()) return;
    if (!recovery_.failed() && detail::HostInput(state).edit(id) && live() && revision == state.focusRevision() &&
        !detail::findPlacement(hostSession_.frame(), id)) relayout();
    if (!live()) return;  // the page ran, and may have closed the host
    hostSession_.syncIme(!recovery_.failed());
    if (!imeTarget_) associateIme(false);
}
void DesktopHost::associateIme(bool associated) {
    if (associated == imeAssociated_) return;
    ImmAssociateContext(window_, associated ? inputContext_ : nullptr);
    imeAssociated_ = associated;
}
// The native input method is told no surrounding text, so an external change asks nothing more of it.
void DesktopHost::updateIme(const std::optional<ImeState>& state, bool) {
    if (!state) {
        imeTarget_.reset();
        // Whatever it still holds belongs to the target it is leaving.
        if (auto imc = ImmGetContext(window_)) {
            ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            ImmReleaseContext(window_, imc);
        }
        return;
    }
    imeTarget_ = state->target;
    associateIme(true);
    if (GetFocus() != window_) return;
    const int x = state->caret.x, y = state->caret.y, h = state->caret.h;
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
// A context menu asked for at a point (WM_CONTEXTMENU): focus the component there, place the caret or select the row,
// open its menu. The right button's own release goes through the session.
void DesktopHost::openPointerMenu(int x, int y) {
    const auto revision = hostSession_.pointerRevision();
    auto before = detail::access(ui_).focused();
    const auto target = detail::pointerMenuTarget(detail::access(ui_), hostSession_.frame(), x, y);
    if (!target || !live() || revision != hostSession_.pointerRevision()) return;
    finishComposition();
    if (!live() || revision != hostSession_.pointerRevision()) return;
    detail::openPointerMenu(detail::access(ui_), hostSession_.frame(), *target, x, y);
    if (!live() || revision != hostSession_.pointerRevision()) return;
    afterInput(before);
    if (detail::pressNeedsNoReveal(target->kind, target->option)) hostSession_.dropReveal();  // the pressed option is already visible
}
// Scrolling moves a composing caret's line; the input method's window must move with it.
void DesktopHost::followComposition() {
    // A command run by the input may have closed the host, which gave up its claim.
    if (claim_.status() != Status::ok || !hostSession_.composing()) return;
    relayout();
    syncIme();
}
void DesktopHost::relayout() {
    if (window_ && !painting_) hostSession_.relayout();
}
void DesktopHost::afterInput(const Id& focusBefore) {
    if (stopReason()) return;
    hostSession_.afterInput(focusBefore);
    settleInput();
}
void DesktopHost::settleInput() {
    if (!live()) return;
    // The input method anchors at the caret's wrapped line, so settle the lines this input changed first.
    if (const auto* focused = detail::access(ui_).find(detail::access(ui_).focused()); focused && focused->multiline) relayout();
    if (!live()) return;
    syncIme();
    if (live()) requestRedraw();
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
    if (recovery_.failed() && !closeKey && ((msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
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
        recovery_.notifyAfterPaint(painting_);
        return 0;
    case WM_APP+43:
        // A diagnostic receiver can rebuild too. Deliver the failure to its
        // handler first so it can still rebuild this renderer.
        if (recovery_.hasFailureHandler()) recovery_.notifyAfterPaint(painting_);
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
        {
            struct PaintScope {  // EndPaint also when paint() throws
                HWND window;
                PAINTSTRUCT ps{};
                explicit PaintScope(HWND w) : window(w) { BeginPaint(window, &ps); }
                ~PaintScope() { EndPaint(window, &ps); }
                PaintScope(const PaintScope&) = delete;
                PaintScope& operator=(const PaintScope&) = delete;
            } scope(window_);
            paintFrame(HostSession::FrameOpportunity::paint);
        }
        if (recovery_.hasFailureHandler()) recovery_.notifyAfterPaint(painting_);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: if (recovery_.renderer()) recovery_.renderer()->resized(); refreshVisibility(); requestRedraw(); return 0;
    case WM_SHOWWINDOW: case WM_WINDOWPOSCHANGED: refreshVisibility(); break;
    case WM_DPICHANGED: {
        auto r = reinterpret_cast<RECT*>(l);
        SetWindowPos(window_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        requestRedraw();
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
        struct ResetClose {
            bool& pending;
            ~ResetClose() { pending = false; }
        } reset{closingRequest_};
        if (!recovery_.failed()) { logIme(L"host:close"); finishComposition(); }
        if (!window_ || quit_ || !live()) return 0;
        auto decision = CloseDecision::close;
        if (auto close = closeCallback_.hold())
            if (auto answer = access(ui_).callApplication(detail::Stop{"onCloseRequested"}, std::array<bool*, 0>{},
                                                          retainApplication(std::move(close))))
                decision = *answer;
        if (window_ && live() && decision == CloseDecision::close) quit_ = true;
        return 0;
    }
    // The focus messages change the Ui in one operation of their own. Its captures of the semantic tree read the
    // application's sources, which may close the host: the first one runs before anything changes. A host that has
    // already closed gets neither message, having detached itself from its window before destroying it.
    case WM_SETFOCUS: {
        auto& state = claim_.state();
        {
            const detail::UiState::OperationScope operation(&state);
            if (!live()) return 0;
            state.windowActive(true);
            POINT point{};
            if (GetFocus() == window_ && GetCursorPos(&point) && ScreenToClient(window_, &point)) updateHover(point.x, point.y);
        }
        if (!live()) return 0;
        syncIme();
        if (live()) requestRedraw();
        return 0;
    }
    case WM_TIMER:
        if (w == presentRetryTimer) {
            KillTimer(window_, presentRetryTimer);
            refreshVisibility();
            if (!hidden_) requestRedraw();
            return 0;
        }
        if (w == sessionTimer) {
            runTimer();
            return 0;
        }
        if (w == dragScrollTimer) {
            KillTimer(window_, dragScrollTimer);
            hostSession_.continueDrag(GetTickCount64());
            followComposition();
            scheduleDragScroll();
            return 0;
        }
        break;
    case WM_KILLFOCUS: {
        logIme(L"wm:killfocus");
        if (!live()) return 0;  // reading the edit session captures the semantic tree too
        auto& state = claim_.state();
        {
            const detail::UiState::OperationScope operation(&state);
            if (!live()) return 0;
            state.windowActive(false);
            state.cancelInput();
            const auto revision = hostSession_.pointerRevision();
            cancelPointer();
            // The press taking the focus has not reached the session yet, so this loss cancels nothing of it.
            if (pressFocus_ == revision && hostSession_.pointerRevision() == revision + 1) ++*pressFocus_;
        }
        if (live()) requestRedraw();
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE) {
            detail::access(ui_).cancelInput();
            cancelPointer();  // an interrupted slider drag returns its thumb to the value's tick
            requestRedraw();
        }
        break;
    case WM_CANCELMODE:
        detail::access(ui_).cancelInput();
        cancelPointer();
        requestRedraw();
        return 0;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(l) != window_ && !releasingCapture_) {
            detail::access(ui_).cancelInput();
            cancelPointer();
            requestRedraw();
        }
        return 0;
    case WM_MOUSEWHEEL:
        sendWheel(w, l, false);
        followComposition();
        requestRedraw();
        return 0;
    case WM_MOUSEHWHEEL:
        sendWheel(w, l, true);
        requestRedraw();
        return 0;
    case WM_SETTINGCHANGE:  // one case for every system setting we follow (a second label would not compile)
        refreshSystemAnimations();  // "Show animations in Windows"
        // "Always underline access keys and show keyboard focus": takes effect without a restart.
        if (w == SPI_SETKEYBOARDCUES || w == 0) claim_.state().setSystemKeyboardCues(systemKeyboardCues());
        break;
    case WM_RBUTTONDOWN: {
        const auto revision = focusForPress();
        if (!revision) return 0;
        finishComposition();  // only the host can ask the native IME, so before the session sees the press
        if (!live() || *revision != hostSession_.pointerRevision()) return 0;
        sendPointer(PointerAction::rightPress, GET_X_LPARAM(l), GET_Y_LPARAM(l), w);
        settleInput();
        return 0;
    }
    case WM_RBUTTONUP:
        sendPointer(PointerAction::rightRelease, GET_X_LPARAM(l), GET_Y_LPARAM(l), w);
        settleInput();
        return 0;
    case WM_CONTEXTMENU: {
        auto before = detail::access(ui_).focused();
        if (detail::access(ui_).menuOpen()) return 0;
        if (l == -1) {
            finishComposition();
            if (!live()) return 0;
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
        const auto revision = focusForPress();
        if (!revision) return 0;
        finishComposition();  // only the host can ask the native IME, so before the session sees the press
        // The focus change and the commit of the composition run application code, which can close the host.
        if (!live() || *revision != hostSession_.pointerRevision()) return 0;
        pendingHigh_ = 0;
        // Core counts the clicks and picks a caret, a word or a paragraph, from the current Windows settings.
        claim_.state().setClickSettings({GetDoubleClickTime(), GetSystemMetrics(SM_CXDOUBLECLK), GetSystemMetrics(SM_CYDOUBLECLK)});
        sendPointer(PointerAction::press, GET_X_LPARAM(l), GET_Y_LPARAM(l), w);
        settleInput();
        return 0;
    }
    case WM_MOUSELEAVE:
        hostSession_.pointerLeft();
        return 0;
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        const bool touch = synthesizedByTouch();
        if (!touch) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0};
            TrackMouseEvent(&track);
        }
        // An open menu takes the pointer, but hover and tooltips still follow its position.
        const bool menu = detail::access(ui_).menuOpen();
        if (menu) updateHover(x, y, touch);
        sendPointer(PointerAction::move, x, y, w);
        if (w & MK_LBUTTON) followComposition();  // a drag may have scrolled the composing caret's line
        if (menu || (w & MK_LBUTTON)) requestRedraw();
        return 0;
    }
    case WM_LBUTTONUP:
        sendPointer(PointerAction::release, GET_X_LPARAM(l), GET_Y_LPARAM(l), w);
        settleInput();
        return 0;
    case WM_SYSKEYDOWN:
        if (w == VK_F4 && (l & (1LL << 29))) { SendMessageW(window_, WM_CLOSE, 0, 0); return 0; }
        if (w == VK_F10 || w == VK_MENU) {
            // Alt and F10 close an open menu; Shift+F10 opens one. Their release must not reach the
            // system menu, which would take focus away from the window.
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (detail::access(ui_).menuOpen() || (w == VK_F10 && shift)) {
                auto before = detail::access(ui_).focused();
                finishComposition();
                if (!live()) return 0;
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
        if (!live()) return 0;
        // Space runs a menu item; the character it also produces must not then type into the field.
        if (key.key == Key::space && detail::access(ui_).menuOpen()) dropSpaceChar_ = true;
        detail::access(ui_).keyDown(key);
        hostSession_.revealRowCursor(key.key);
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
        if (!imc && !compositionReader_) return 0;
        detail::ImeEdit edit{.target = imeTarget_.value_or(0)};  // targets count from 1
        edit.replacePreedit = (l & (GCS_RESULTSTR | GCS_COMPSTR)) != 0;
        if (l & GCS_RESULTSTR) edit.commit = compositionText(imc, GCS_RESULTSTR);
        if (l & GCS_COMPSTR) {
            edit.preedit = compositionText(imc, GCS_COMPSTR);
            auto caret = readComposition(imc, GCS_CURSORPOS, nullptr, 0);
            edit.cursor = static_cast<unsigned>(std::max(0L, caret));
        }
        if (imc) ImmReleaseContext(window_, imc);
        const auto result = edit.commit, preedit = edit.preedit;
        hostSession_.editIme(std::move(edit));
        if (l & GCS_RESULTSTR) logIme(L"wm:ime-result", result);
        if (l & GCS_COMPSTR) logIme(L"wm:ime-compose", preedit);
        requestRedraw();
        return 0;
    }
    case WM_IME_ENDCOMPOSITION:
        // Changes nothing after a result; discards a canceled preedit.
        hostSession_.editIme({.target = imeTarget_.value_or(0), .replacePreedit = true});
        logIme(L"wm:ime-end");
        requestRedraw();
        return 0;
    case WM_IME_CHAR: return 0;  // results arrive through GCS_RESULTSTR; avoid double insertion
    case WM_IME_REQUEST:
        if (w == IMR_QUERYCHARPOSITION && l) {
            auto info = reinterpret_cast<IMECHARPOSITION*>(l);
            const detail::HostInput state(detail::access(ui_));
            const auto revision = state.focusRevision();
            const Id id = state.focused();
            const auto session = state.edit(id);
            if (!live() || revision != state.focusRevision()) return 0;
            const auto* field = detail::findPlacement(hostSession_.frame(), id);
            if (!field || state.retiredComponent(field->component) || !session || info->dwSize < sizeof(IMECHARPOSITION)) return 0;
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
    return detail::publicOperation(&detail::access(ui), [&] {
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
    return detail::publicOperation(&detail::access(host.ui_), [&]() -> Result {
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
    return detail::publicOperation(&detail::access(host.ui_), [&]() -> Result {
        if (std::this_thread::get_id() != impl_->owner) return {Status::wrongThread, u"Operation requires the UI thread"};
        host.requestQuit();
        return {};
    });
}
void* Desktop::nativeWindow() const { return impl_->host->window(); }
Result Desktop::post(std::function<void()> work) { return impl_->host->post(std::move(work)); }
Result Desktop::rebuildRenderer() {
    auto& host = *impl_->host;
    return detail::publicOperation(&detail::access(host.ui_), [&] { return host.rebuildRenderer(); });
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
