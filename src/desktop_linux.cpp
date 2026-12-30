#include "font_files.hpp"
#include "linux_window.hpp"
#include "renderer_vulkan.hpp"
#include "linux_preferences.hpp"
#include "linux_accessibility.hpp"
#include "desktop_linux_test.hpp"
#include "desktop_paint.hpp"
#include "diagnostic_queue.hpp"
#include "core_internal.hpp"
#include "host_boundary.hpp"
#include "host_session.hpp"
#include "renderer_recovery.hpp"
#include "utf.hpp"
#include <xkbcommon/xkbcommon-keysyms.h>
#include <poll.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <climits>
#include <exception>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>
#include <thread>
#include <vector>

namespace isoduo::detail {
int LinuxWindow::pollFileDescriptors(std::span<pollfd> descriptors, int timeout) {
    if (observeWait) observeWait(timeout);
    if (preferences_) return preferences_->poll(descriptors, timeout);
    return ::poll(descriptors.data(), descriptors.size(), timeout);
}

bool linuxKeyDownAllowed(unsigned symbol, bool alt) {
    switch (symbol) {
    case XKB_KEY_Alt_L: case XKB_KEY_Alt_R: return true;
    case XKB_KEY_Control_L: case XKB_KEY_Control_R:
    case XKB_KEY_Shift_L: case XKB_KEY_Shift_R:
    case XKB_KEY_Super_L: case XKB_KEY_Super_R:
    case XKB_KEY_ISO_Level3_Shift: return false;
    default: return !alt;
    }
}
KeyPress linuxKey(unsigned symbol, bool shift, bool ctrl) {
    Key key = Key::other;
    switch (symbol) {
    case XKB_KEY_Tab: case XKB_KEY_ISO_Left_Tab: key = Key::tab; break;
    case XKB_KEY_Return: case XKB_KEY_KP_Enter: key = Key::enter; break;
    case XKB_KEY_space: key = Key::space; break;
    case XKB_KEY_Escape: key = Key::escape; break;
    case XKB_KEY_Left: case XKB_KEY_KP_Left: key = Key::left; break;
    case XKB_KEY_Right: case XKB_KEY_KP_Right: key = Key::right; break;
    case XKB_KEY_Up: case XKB_KEY_KP_Up: key = Key::up; break;
    case XKB_KEY_Down: case XKB_KEY_KP_Down: key = Key::down; break;
    case XKB_KEY_Home: case XKB_KEY_KP_Home: key = Key::home; break;
    case XKB_KEY_End: case XKB_KEY_KP_End: key = Key::end; break;
    case XKB_KEY_BackSpace: key = Key::backspace; break;
    case XKB_KEY_Delete: case XKB_KEY_KP_Delete: key = Key::del; break;
    case XKB_KEY_Page_Up: case XKB_KEY_KP_Page_Up: key = Key::pageUp; break;
    case XKB_KEY_Page_Down: case XKB_KEY_KP_Page_Down: key = Key::pageDown; break;
    case XKB_KEY_Menu: key = Key::menu; break;
    case XKB_KEY_F10: key = Key::f10; break;
    case XKB_KEY_Alt_L: case XKB_KEY_Alt_R: key = Key::alt; break;
    }
    char16_t letter = 0;
    if (symbol >= 'a' && symbol <= 'z') letter = static_cast<char16_t>(symbol - 'a' + 'A');
    else if (symbol >= 'A' && symbol <= 'Z') letter = static_cast<char16_t>(symbol);
    return {key, shift, ctrl, false, letter};
}
}

namespace isoduo {
namespace {
using namespace detail;
using PerfClock = std::chrono::steady_clock;
double elapsedMs(PerfClock::time_point begin, PerfClock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - begin).count();
}
constexpr auto wrongThread = u"Operation requires the UI thread";
std::uint64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
bool hasEnv(const char* name) {
    auto value = std::getenv(name);
    return value && *value;
}
// Empty when automatic selection finds no native desktop session.
std::optional<DesktopBackendKind> selectedBackend(std::optional<DesktopBackendKind> requested) {
    if (requested) return requested;
    auto session = std::getenv("XDG_SESSION_TYPE");
    if (session && std::string_view(session) == "wayland") return DesktopBackendKind::wayland;
    if (session && std::string_view(session) == "x11") return DesktopBackendKind::x11;
    if (hasEnv("WAYLAND_DISPLAY") || hasEnv("WAYLAND_SOCKET")) return DesktopBackendKind::wayland;
    if (hasEnv("DISPLAY")) return DesktopBackendKind::x11;
    return std::nullopt;
}
std::unique_ptr<LinuxWindow> openWindow(const DesktopConfig& config) {
    if (config.width <= 0 || config.height <= 0 || !validSingleLine(config.title, config.title.size()))
        throw StartupError{{StartupFailureKind::window, {}, {}, u"Invalid window dimensions or title"}};
    if (!config.backend) throw StartupError{{StartupFailureKind::window, {}, {}, u"No native desktop session found"}};
    switch (*config.backend) {
    case DesktopBackendKind::wayland: return makeWaylandWindow(config);
    case DesktopBackendKind::x11: return makeX11Window(config);
    case DesktopBackendKind::windows:
        throw StartupError{{StartupFailureKind::window, {}, {}, u"Windows desktop backend is unavailable on Linux"}};
    }
    throw StartupError{{StartupFailureKind::window, {}, {}, u"Unknown desktop backend"}};
}
}

struct Desktop::Impl : RendererRecovery::Host, HostSession::Window {
    HostClaim claim;
    Ui& ui;
    const std::shared_ptr<const std::atomic<bool>> stopAdmission = access(ui).stopAdmission();
    const Appearance& appearance;
    DesktopConfig config;  // config.backend holds the selected backend
    RendererTestHooks* hooks;
    std::thread::id owner = std::this_thread::get_id();
    DiagnosticQueue diagnostics{config.onDiagnostic, &ui};
    Text text{systemFontFile, std::function<void(const RenderDiagnostic&)>(
        [this](const auto& event) { diagnostics.push(event); })};
    ShapedMeasure measure{text};
    std::optional<LinuxPreferenceMonitor> preferences;
    std::unique_ptr<LinuxWindow> window;
    std::shared_ptr<VulkanSession> vulkanSession;
    HostSession hostSession;
    RendererRecovery recovery{*this, hostSession, claim, diagnostics, hooks};
    std::optional<LinuxAccessibility> accessibility;
    // Work posted from any thread; it runs on the owner thread inside run(). Guarded by postMutex.
    std::mutex postMutex;
    std::vector<std::function<void()>> posted;
    std::exception_ptr postFailure;
    std::size_t rejectedPosts = 0;
    bool accepting = true;
    std::optional<std::uint64_t> spaceTextFocus;
    bool focused = false, attached = false, dirty = true, closing = false, running = false;
    bool closingRequest = false;
    bool reportingStop = false;
    bool hidden = false;
    bool hasPresentedFrame = false;
    std::uint64_t retryAt = 0;
    bool painting = false;
    struct WorkScope {
        bool& flag;
        explicit WorkScope(bool& active) : flag(active) { flag = true; }
        ~WorkScope() { flag = false; }
    };
    float atlasScale = 0;
    std::function<void(const Frame&, const ClientGeometry&)> observeFrame;
    std::function<void(const Frame&, const DrawList&)> observePaint;
    std::function<void(const LinuxFrameMeasurement&)> measureFrame;
    std::function<void()> observeRedraw;
    std::chrono::milliseconds paintDelay{};
    double pendingLayoutMs = 0;
    int textSize = 0;
    std::u16string fontFamily;
    std::set<std::u16string> unavailableFamilies;

    Impl(HostClaim ownerClaim, Ui& ui, const Appearance& appearance, std::function<layout::Node()> page, ScrollState& scroll,
         DesktopConfig config, RendererTestHooks* hooks)
        : claim(std::move(ownerClaim)), ui(ui), appearance(appearance), config(std::move(config)), hooks(hooks),
          hostSession(*this, claim, ui, appearance, measure, std::move(page), scroll) {}
    ~Impl() override { release(); }
    ClientGeometry geometry() const override { return window->geometry(); }
    void requestRedraw() override { dirty = true; }
    void arrangeFrame(HostSession&) override { arrange(); }
    bool pacesFrames() const override { return config.backend == DesktopBackendKind::wayland; }
    void updateIme(const std::optional<ImeState>& state, bool externalChange) override {
        window->updateIme(state, externalChange);
    }
    void stopTimers() override { retryAt = 0; }
    void discardFrame() override { window->discardFrame(); }
    std::unique_ptr<Renderer> createRenderer() override {
        if (config.renderBackend == RenderBackendKind::vulkan) {
            const auto size = window->geometry();
            return createVulkanRenderer(window->reference(), hooks, size.width, size.height, vulkanSession, config.debugContext,
                [this](RenderDiagnostic event){ diagnostics.push(std::move(event)); });
        }
        return std::make_unique<Renderer>(window->renderWindow(), hooks, config.debugContext,
            [this](auto event) { diagnostics.push(std::move(event)); },
            [this](std::string_view where, std::exception_ptr error) noexcept {
                claim.stop(StopReasonKind::internalError, where, std::move(error));
            });
    }
    std::vector<const AtlasPage*> rendererAtlasPages() const override { return text.atlasPages(); }
    void closeAfterRendererFailure() override { closing = true; }
    void resumeAfterRendererRebuild() override { invalidateFrame(); }
    void attach() {
        RendererTestHooks::injectInternalError(hooks, RendererTestHooks::InternalErrorSite::startupBeforeWindow);
        window = openWindow(config);
        RendererTestHooks::injectInternalError(hooks, RendererTestHooks::InternalErrorSite::startupRenderer);
        recovery.initialize();
        text.setStyledLookup(systemStyledFontFile);
        auto& state = claim.state();
        configureFont();
        attached = true;
        state.setAsyncClipboard(&window->clipboard());
        state.beforeFocus([this] { hostSession.finishComposition(); });
        state.bindAppearance(&appearance);
        {
            std::lock_guard lock(postMutex);
            preferences.emplace();
        }
        window->observePreferences(*preferences);
        refreshPreferences();
        hostSession.startClocks();
        state.setClickClock(nowMs);
        state.onInvalidate([this] { invalidateFrame(); });
        state.onRelayout([this] { if (!hostSession.arranging() && !painting && !closing) arrange(); });
        state.onReveal([this](const Id& id) { hostSession.reveal(id); });
        state.onPresentation([this] {
            configureFont();
            hostSession.reveal(access(ui).focused());
        });
        state.onUsageDiagnostic([this](RenderDiagnostic event) { diagnostics.notifyCore(std::move(event)); });
    }
    void refreshPreferences() {
        applyLinuxDesktopPreferences(claim.state(), readLinuxDesktopPreferences());
    }
    void release() {
        checkPostFailure(true);
        reportStop();
        if (!recovery.prepareTeardownOrStop()) reportStop();
        accessibility.reset();
        if (attached) {
            hostSession.stopIme();
            attached = false;
        }
        claim.release();
        recovery.releaseRenderer();
        vulkanSession.reset();
        window.reset();
        std::vector<std::function<void()>> discarded;
        {
            std::lock_guard lock(postMutex);
            rejectedPosts = 0;
            discarded.swap(posted);
            postFailure = {};
            preferences.reset();
        }
        if (!ui.stopReason()) diagnostics.drain();
    }
    Result post(std::function<void()> work) try {
        std::unique_lock lock(postMutex);
        if (stopAdmission->load(std::memory_order_acquire) || postFailure) return {Status::failed, {}};
        const bool closed = !accepting || !preferences;
        try {
            if (!work) {
                Result rejected{Status::invalidValue, emptyPostMessage};
                const bool onOwner = std::this_thread::get_id() == owner;
                if (!onOwner && !closed && !diagnostics.delivering()) {
                    ++rejectedPosts;
                    preferences->wake();
                }
                lock.unlock();
                if (onOwner && !closed && !closing) {
                    auto& state = access(ui);
                    return detail::publicOperation(&state, [&] { return state.rejectUsage("Desktop::post", emptyPostMessage); });
                }
                writeDesktopUsageDiagnostic(emptyPostDiagnostic);
                return rejected;
            }
            if (closed) return {Status::notFound, u"Desktop window is closed"};
            if (hooks && std::exchange(hooks->failPostAllocationOnce, false)) throw std::bad_alloc();
            posted.push_back(std::move(work));
            preferences->wake();
            return {};
        } catch (...) {
            if (!closed) {
                postFailure = std::current_exception();
                preferences->wake();
            }
            return {Status::failed, {}};
        }
    } catch (...) {
        // Failure to acquire the queue lock leaves no safe path to publish work.
        return {Status::failed, {}};
    }
    void checkPostFailure(bool closeAdmission = false) {
        std::exception_ptr error;
        {
            std::lock_guard lock(postMutex);
            if (closeAdmission) accepting = false;
            error = postFailure;
        }
        if (error) access(ui).stop(StopReasonKind::internalError, "Desktop::post", std::move(error));
    }
    bool hasPendingPosts() {
        std::lock_guard lock(postMutex);
        return postFailure || !posted.empty() || rejectedPosts != 0;
    }
    void reportStop() noexcept {
        terminateIfThrows([&] {
            if (!window || reportingStop) return;
            const auto& stop = ui.stopReason();
            if (!stop) return;
            reportingStop = true;
            closing = true;
            diagnostics.notifyStop(*stop);
            if (hooks && hooks->internalErrorOnce == RendererTestHooks::InternalErrorSite::stopCleanup) {
                hooks->internalErrorOnce.reset();
                throw std::runtime_error("Injected stop cleanup failure");
            }
        });
    }
    void runPosted() {
        std::vector<std::function<void()>> work;
        std::size_t rejected;
        {
            std::lock_guard lock(postMutex);
            work.swap(posted);
            rejected = std::exchange(rejectedPosts, 0);
        }
        for (; rejected != 0; --rejected) {
            checkPostFailure();
            if (closing || ui.stopReason() || claim.status() != Status::ok) break;
            // The worker already wrote the debug message.
            claim.state().rejectUsage("Desktop::post", emptyPostMessage, {}, false);
        }
        for (auto& item : work) {
            checkPostFailure();
            if (closing || ui.stopReason() || claim.status() != Status::ok) break;
            if (!claim.state().callApplication(Stop{"post"}, std::array<bool*, 0>{}, item)) break;
        }
    }
    void configureFont() {
        const auto& settings = ui.presentation();
        if (settings.textSize == textSize && settings.fontFamily == fontFamily) return;
        if (!textSize || settings.fontFamily != fontFamily) {
            const auto resolution = FontCatalogAccess::resolve(settings);
            if (resolution.requestedAvailable || unavailableFamilies.insert(resolution.requested).second)
                enqueueFontDiagnostics(diagnostics, textSize ? 0 : systemFontCatalogError(), resolution);
            text.setFontResolution(resolution, systemEmojiFamily());
        } else {
            text.clearAtlas();
        }
        textSize = settings.textSize;
        fontFamily = settings.fontFamily;
    }
    void prepareAtlas(float scale) {
        if (atlasScale && atlasScale != scale) text.clearAtlas();
        atlasScale = scale;
    }
    void invalidateFrame() { hostSession.invalidate(); }
    void arrangeIfNeeded() {
        // Input and IME may already have arranged the state we are about to paint.
        if (hostSession.layoutNeeded()) arrange();
    }
    void arrange() {
        if (ui.stopReason()) return;
        const auto start = measureFrame ? PerfClock::now() : PerfClock::time_point{};
        hostSession.arrange();
        if (ui.stopReason()) return;
        if (measureFrame) pendingLayoutMs += elapsedMs(start, PerfClock::now());
    }
    void syncIme(bool externalChange = true) {
        hostSession.syncIme(focused && !closing && !recovery.failed(), externalChange);
    }
    void paint() {
        const bool retryingFirstFrame = retryAt && pacesFrames();
        retryAt = 0;
        auto& state = access(ui);
        WorkScope work(painting);
        try {
            const auto prepared = hostSession.prepareFrame(std::exchange(dirty, false), hidden,
                                                           HostSession::FrameOpportunity::singlePass);
            if (closing) return;
            using Disposition = HostSession::FrameDisposition;
            if (prepared.disposition == Disposition::complete) {
                if (prepared.scheduleFrame && pacesFrames()) {
                    window->requestFrame();
                    window->deferFrame();
                }
                return;
            }
            if (prepared.disposition != Disposition::draw) return;
            // A handoff satisfies redraws through the final layout. Keep work raised by that layout.
            dirty = hostSession.layoutNeeded();
            const auto listStart = measureFrame ? PerfClock::now() : PerfClock::time_point{};
            const auto [width, height, scale] = hostSession.geometry();
            prepareAtlas(scale);
            RendererTestHooks::injectInternalError(hooks, RendererTestHooks::InternalErrorSite::displayList);
            std::optional<RecordingCanvas> recording;
            try {
                HostInput{state}.withFrameTime(prepared.time, [&](auto) {
                    recording.emplace(width, height, state.effectivePalette(appearance).background);
                    paintDesktop(*recording, hostSession.frame(), scale, focused, ui, appearance, text, measure);
                });
            } catch (...) {
                // A failed application callback has already recorded the first stop reason.
                claim.stop(StopReasonKind::internalError, "Linux event dispatch", std::current_exception());
                return;
            }
            const auto& canvas = *recording;
            if (closing || hidden || recovery.failed() || ui.stopReason()) return;
            // A first-buffer retry can already have a callback queued for
            // the commit that attaches the buffer.
            if (!retryingFirstFrame || window->prepareFrame()) window->requestFrame();
            if (measureFrame) {
                const auto beforeDelay = PerfClock::now();
                if (paintDelay.count()) std::this_thread::sleep_for(paintDelay);
                const double delayMs = elapsedMs(beforeDelay, PerfClock::now());
                double submissionMs = 0;
                PerfClock::time_point presented;
                const auto gpuMs = recovery.renderer()->draw(canvas.list, width, height, true, false, &submissionMs, &presented);
                if (ui.stopReason()) return;
                measureFrame({hostSession.frame(), hostSession.geometry(), presented, std::exchange(pendingLayoutMs, 0),
                    elapsedMs(listStart, beforeDelay), submissionMs, gpuMs, delayMs, focused,
                    access(ui).animationRunning()});
            } else {
                recovery.renderer()->draw(canvas.list, width, height);
            }
            hasPresentedFrame = true;
            if (!ui.stopReason() && observeFrame) observeFrame(hostSession.frame(), hostSession.geometry());
            if (!ui.stopReason() && observePaint) observePaint(hostSession.frame(), canvas.list);
        } catch (const DeferredFrame&) {
            if (ui.stopReason()) return;
            dirty = true;
            if (pacesFrames() && !hasPresentedFrame) {
                // Wayland cannot pace an unmapped surface. Keep the callback
                // pending for the first buffer commit and retry the dirty frame
                // after yielding to the event loop.
                retryAt = nowMs() + 16;
            } else {
                window->deferFrame();
                if (!pacesFrames()) retryAt = nowMs() + 16;
            }
        } catch (const FrameError& error) {
            if (ui.stopReason()) return;
            recovery.fail(error);
        }
    }
    // Translates a native pointer event, in client pixels, into HostSession calls.
    void pointer(const NativeEvent& event) {
        using Kind = NativeEvent::Kind;
        const auto button = [&](PointerAction action) {
            hostSession.pointer({action, event.x, event.y, event.shift, nowMs()});
        };
        const auto wheel = [&](bool horizontal) {
            hostSession.wheel({event.x, event.y, event.amount, horizontal, event.shift});
        };
        switch (event.kind) {
        case Kind::leave: hostSession.pointerLeft(); return;
        case Kind::motion: button(PointerAction::move); return;
        case Kind::press: button(PointerAction::press); return;
        case Kind::release: button(PointerAction::release); return;
        case Kind::rightPress: button(PointerAction::rightPress); return;
        case Kind::rightRelease: button(PointerAction::rightRelease); return;
        case Kind::wheel: wheel(false); return;
        case Kind::horizontalWheel: wheel(true); return;
        default: return;
        }
    }
    void dispatch(NativeEvent& event, Desktop& desktop) {
        using Kind = NativeEvent::Kind;
        auto& state = access(ui);
        switch (event.kind) {
        case Kind::redraw:
            if (observeRedraw) observeRedraw();
            invalidateFrame();
            return;
        case Kind::destroyed: closing = true; return;
        case Kind::close: {
            if (closingRequest || closing || claim.status() != Status::ok) return;
            closingRequest = true;
            struct ResetClose {
                bool& pending;
                ~ResetClose() { pending = false; }
            } reset{closingRequest};
            hostSession.finishComposition();
            if (closing || ui.stopReason() || claim.status() != Status::ok) return;
            auto decision = std::optional{CloseDecision::close};
            if (config.onCloseRequested)
                decision = claim.state().callApplication(Stop{"onCloseRequested"}, std::array<bool*, 0>{},
                                                        [&] { return config.onCloseRequested(desktop); });
            if (decision == CloseDecision::close && !ui.stopReason() && claim.status() == Status::ok)
                closing = true;
            return;
        }
        case Kind::focus:
            if (!event.focused) {
                hostSession.finishComposition();
                if (closing || ui.stopReason() || claim.status() != Status::ok) return;
                hostSession.stopIme();
            }
            focused = event.focused;
            claim.state().windowActive(focused && !hidden);
            if (!focused) {
                // A recovery prompt can take focus while the last frame is frozen.
                if (!recovery.failed()) state.closePopup();
                state.cancelInput();
                spaceTextFocus.reset();
                hostSession.cancelPointer();
            }
            invalidateFrame();
            return;
        case Kind::captureLost:
            hostSession.cancelPointer();
            return;
        case Kind::visibility:
            hidden = !event.visible;
            hostSession.setFrameHidden(hidden);
            claim.state().windowActive(focused && !hidden);
            if (hidden) hostSession.cancelPointer();
            invalidateFrame();
            return;
        case Kind::leftOutputs:
            state.finishAnimations();
            return;
        case Kind::clipboard: {
            const bool transferFailed = event.clipboard->result.status == Status::failed;
            const auto result = state.completeClipboard(std::move(*event.clipboard));
            if (transferFailed && result.status == Status::failed) {
                diagnostics.push({.backend = config.backend == DesktopBackendKind::wayland ? u"Wayland" : u"X11",
                                  .severity = DiagnosticSeverity::error, .code = "clipboard.transfer_failed",
                                  .nativeMessage = utf8FromUtf16(result.message)});
            }
            // A paste or a cut changes the field here, after the frame of the input that asked for it.
            if (!closing && !ui.stopReason() && claim.status() == Status::ok) invalidateFrame();
            return;
        }
        default: break;
        }
        if (recovery.failed()) return;
        if (event.kind == Kind::imeEdit) {
            hostSession.editIme(std::move(*event.ime));
            return;
        }
        if (event.inputSerial) window->clipboardSerial(*event.inputSerial);
        if (event.kind != Kind::keyDown && event.kind != Kind::keyUp) {
            window->pointerToClient(event);
            pointer(event);
            return;
        }
        // Escape cancels a composition and does nothing else.
        if (event.kind == Kind::keyDown && event.key.key == Key::escape && hostSession.cancelComposition()) return;
        if (event.kind == Kind::keyDown) arrangeIfNeeded();
        if (closing || ui.stopReason() || claim.status() != Status::ok) return;
        const auto previous = state.focused();
        const auto focusRevision = state.focusRevision();
        if (event.kind == Kind::keyDown) {
            const bool menu = state.menuOpen();
            if (event.key.key == Key::space && !event.key.repeat) {
                const auto* component = state.find(previous);
                spaceTextFocus = !menu && component && componentType(component->kind).selectsText()
                    ? std::optional{focusRevision} : std::nullopt;
            }
            state.keyDown(event.key);
            if (closing || ui.stopReason() || claim.status() != Status::ok) return;
            // Keyboard navigation can change retained viewport offsets or the
            // selection without an invalidation from the component.
            invalidateFrame();
            hostSession.revealRowCursor(event.key.key);
            const bool typingSpace = event.key.key != Key::space || spaceTextFocus == focusRevision;
            if (typingSpace && focusRevision == state.focusRevision() && !event.text.empty() && event.text.front() >= u' ' &&
                event.text.front() != u'\x7f') state.textInput(event.text);
        } else {
            if (event.key.key == Key::space) spaceTextFocus.reset();
            state.keyUp(event.key.key);
        }
        hostSession.afterInput(previous);
    }
    bool frameReady() {
        if (hidden || recovery.failed() || nowMs() < retryAt) return false;
        return (dirty || hostSession.animationDue()) && ((retryAt && pacesFrames()) || window->prepareFrame());
    }
    int delay() {
        if (recovery.failed()) return -1;
        const auto now = nowMs();
        int timeout = -1;
        const auto waitUntil = [&](std::uint64_t deadline) {
            const int wait = deadline <= now ? 0 : static_cast<int>(std::min<std::uint64_t>(deadline - now, INT_MAX));
            timeout = timeout < 0 ? wait : std::min(timeout, wait);
        };
        if (const auto next = hostSession.nextDeadline(hidden))
            waitUntil(std::chrono::floor<std::chrono::milliseconds>(next->time_since_epoch()).count());
        if (dirty && !hidden && retryAt) waitUntil(retryAt);
        if (const auto drag = hostSession.dragDeadline()) waitUntil(*drag);
        return timeout;
    }
};

Desktop::Desktop(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {
    if (auto callback = std::move(impl_->config.onRendererFailed))
        impl_->recovery.onFailure([this, callback = std::move(callback)](const RendererFailure& error) {
            callback(*this, error);
        });
}
Desktop::~Desktop() = default;

CreateResult Desktop::create(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page,
                             ScrollState& scroll, DesktopConfig config) {
    return LinuxDesktopTest::create(ui, appearance, std::move(page), scroll, std::move(config), nullptr);
}
CreateResult LinuxDesktopTest::create(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page,
                                      ScrollState& scroll, DesktopConfig config, RendererTestHooks* hooks) {
    return detail::publicOperation(&access(ui), [&]() -> CreateResult {
        HostClaim claim(ui);
        if (claim.status() == Status::busy) return {Status::busy, {}, {}};
        const auto backend = config.backend = selectedBackend(config.backend);
        std::unique_ptr<Desktop::Impl> impl;
        try {
            impl = std::make_unique<Desktop::Impl>(std::move(claim), ui, appearance, std::move(page), scroll, std::move(config), hooks);
            impl->attach();
            if (ui.stopReason()) return {Status::failed, {}, {}};
            return {Status::ok, {}, std::unique_ptr<Desktop>(new Desktop(std::move(impl)))};
        } catch (StartupError& error) {
            if (ui.stopReason()) return {Status::failed, {}, {}};
            error.failure.backend = backend;
            return {Status::failed, std::move(error.failure), {}};
        } catch (...) {
            // Before Impl exists, publicOperation records the error without a host.
            if (!impl) throw;
            impl->claim.stop(StopReasonKind::internalError, "desktop startup", std::current_exception());
            return {Status::failed, {}, {}};
        }
    });
}
bool LinuxDesktopTest::x11InputMethodOpen(const Desktop& desktop) {
    const auto& window = desktop.impl_->window;
    return window && window->x11InputMethodOpen();
}
GpuComparison LinuxDesktopTest::compareDrawList(Desktop& desktop, const DrawList& list, int width, int height) {
    return detail::compareDrawList(*desktop.impl_->recovery.renderer(), list, width, height);
}
Frame LinuxDesktopTest::layoutFrame(Desktop& desktop, int width, int height, float scale, std::string_view reveal) {
    auto& host = *desktop.impl_;
    return host.hostSession.arrangePage({width, height, scale},
                                        reveal.empty() ? std::string_view(host.hostSession.revealTarget()) : reveal);
}
GpuComparison LinuxDesktopTest::compareFrame(Desktop& desktop, int width, int height, float scale, Frame& frame,
                                             int fault, std::string_view reveal) {
    auto& host = *desktop.impl_;
    frame = layoutFrame(desktop, width, height, scale, reveal);
    if (host.ui.stopReason()) return {};
    host.prepareAtlas(scale);
    RecordingCanvas canvas(width, height, access(host.ui).effectivePalette(host.appearance).background);
    paintDesktop(canvas, frame, scale, true, host.ui, host.appearance, host.text, host.measure);
    return detail::compareDrawList(*host.recovery.renderer(), canvas.list, width, height, fault);
}
void LinuxDesktopTest::observeWait(Desktop& desktop, std::function<void(int)> observer) {
    desktop.impl_->window->observeWait = std::move(observer);
}
void LinuxDesktopTest::setVisible(Desktop& desktop, bool visible) {
    NativeEvent event(NativeEvent::Kind::visibility);
    event.visible = visible;
    desktop.impl_->dispatch(event, desktop);
}
void LinuxDesktopTest::placeWindow(Desktop& desktop, int x, int y) {
    desktop.impl_->window->placeForTest(x, y);
}
void LinuxDesktopTest::queueCloseRequest(Desktop& desktop) {
    desktop.impl_->window->events.emplace_back(NativeEvent::Kind::close);
}
void LinuxDesktopTest::observeFrames(Desktop& desktop, std::function<void(const Frame&, const ClientGeometry&)> observer) {
    desktop.impl_->observeFrame = std::move(observer);
}
void LinuxDesktopTest::observePaint(Desktop& desktop, std::function<void(const Frame&, const DrawList&)> observer) {
    desktop.impl_->observePaint = std::move(observer);
}
void LinuxDesktopTest::measureFrames(Desktop& desktop, std::chrono::milliseconds delay,
                                    std::function<void(const LinuxFrameMeasurement&)> observer,
                                    std::function<void()> redraw) {
    auto& host = *desktop.impl_;
    host.paintDelay = delay;
    host.measureFrame = std::move(observer);
    host.observeRedraw = std::move(redraw);
    host.window->fullscreenForTest();
}
void LinuxDesktopTest::configureAtlas(Desktop& desktop, int size, int pages) {
    desktop.impl_->text.configureAtlas(size, pages);
}
LinuxAtlasStats LinuxDesktopTest::atlasStats(const Desktop& desktop) {
    const auto& text = desktop.impl_->text;
    return {text.rasterizations(), text.atlasClears(), text.atlasBatches(), text.atlasPeakPages()};
}
RunResult Desktop::run() {
    auto& host = *impl_;
    if (host.owner != std::this_thread::get_id()) return {Status::wrongThread, {}, {}};
    if (host.running || !host.window) {
        if (const auto& stop = host.ui.stopReason()) return {Status::failed, {}, {}, stop};
        return {host.running ? Status::busy : Status::notFound, {}, {}};
    }
    host.running = true;
    struct RunScope {
        bool& running;
        ~RunScope() { running = false; }
    } run{host.running};
    RunResult result;
    bool pollFailed = false;
    try {
        host.checkPostFailure();
        if (!host.closing && !host.ui.stopReason() && host.config.platformAccessibilityEnabled)
            host.accessibility.emplace(host.preferences->context(), host.ui, *host.window, host.hostSession.frame(), host.config.title,
                                       host.closing, host.hooks);
        while (!host.closing && !host.ui.stopReason()) {
            host.checkPostFailure();
            if (host.ui.stopReason()) break;
            host.hostSession.followFocus(); // posted work, accessibility calls and timers
            if (host.frameReady()) {
                host.paint();
                if (host.ui.stopReason()) break;
                host.recovery.notifyAfterPaint(host.painting);
            }
            if (host.ui.stopReason()) break;
            host.diagnostics.drain([&host] { return bool(host.ui.stopReason()); });
            if (host.ui.stopReason()) break;
            host.ui.semantics().dispatchEvents();
            if (host.ui.stopReason()) break;
            if (host.accessibility) host.accessibility->flushLayout();
            if (host.closing) break;
            host.hostSession.followFocus(); // frame callbacks and semantic subscribers
            host.syncIme();
            // Dispatching the shared GLib context can consume a wake from work
            // queued after the last batch. Check the queues before blocking.
            const bool polled = host.window->poll(host.frameReady() || host.hasPendingPosts() ? 0 : host.delay());
            host.checkPostFailure();
            if (host.ui.stopReason()) break;
            if (!polled) { pollFailed = true; break; }
            if (host.hostSession.geometry() != host.window->geometry()) {
                if (auto* renderer = host.recovery.renderer()) renderer->resized();
                host.invalidateFrame();
            }
            auto events = std::exchange(host.window->events, {});
            for (auto& event : events) {
                host.checkPostFailure();
                if (host.ui.stopReason()) break;
                if (host.hooks && host.hooks->internalErrorOnce == RendererTestHooks::InternalErrorSite::linuxEventDispatch) {
                    host.hooks->internalErrorOnce.reset();
                    throw std::runtime_error("Injected Linux event dispatch failure");
                }
                host.dispatch(event, *this);
                if (host.closing || host.ui.stopReason()) break;
                if (host.dirty && !host.recovery.failed()) host.arrangeIfNeeded();
                if (host.ui.stopReason()) break;
                host.syncIme(event.kind != NativeEvent::Kind::imeEdit);
            }
            if (host.ui.stopReason()) break;
            if (!host.closing) host.runPosted();
            if (host.ui.stopReason()) break;
            if (!host.closing) {
                const bool preferencesChanged = host.preferences->changed();
                if (host.accessibility) {
                    if (auto failure = host.accessibility->takeHandlerFailure())
                        host.claim.stop(StopReasonKind::internalError, "AT-SPI D-Bus handler", failure);
                }
                if (preferencesChanged && !host.ui.stopReason()) host.refreshPreferences();
            }
            if (host.ui.stopReason()) break;
            if (!host.recovery.failed() && !host.closing) {
                host.hostSession.runDueTimers();
                host.hostSession.continueDrag(nowMs());
            }
        }
        host.checkPostFailure();
        if (!host.ui.stopReason()) {
            if (pollFailed) result.status = Status::failed;
            else {
                host.window->handoffClipboard();
                if (host.recovery.failed()) result = {Status::rendererFailed, host.recovery.failure(), {}};
            }
            host.release();
        }
    } catch (...) {
        if (host.ui.stopReason()) std::terminate();
        access(host.ui).stop(StopReasonKind::internalError, "Linux event dispatch", std::current_exception());
    }
    if (const auto& stop = host.ui.stopReason()) {
        terminateIfThrows([&] { host.release(); });
        return {Status::failed, {}, {}, stop};
    }
    return result;
}
Result Desktop::setTitle(std::u16string title) {
    if (impl_->stopAdmission->load(std::memory_order_acquire)) return {Status::failed, {}};
    return detail::publicOperation(&access(impl_->ui), [&]() -> Result {
        if (impl_->owner != std::this_thread::get_id()) return {Status::wrongThread, wrongThread};
        if (!impl_->window) return {Status::notFound, u"Desktop window is closed"};
        if (!validSingleLine(title, title.size())) {
            constexpr auto message = u"Title must be valid single-line text";
            if (!impl_->closing) return access(impl_->ui).rejectUsage("Desktop::setTitle", message);
            writeDesktopUsageDiagnostic("Isoduo usageError Desktop::setTitle: Title must be valid single-line text\n");
            return {Status::invalidValue, message};
        }
        impl_->window->title(utf8FromUtf16(title));
        if (impl_->accessibility) impl_->accessibility->title(title);
        impl_->config.title = std::move(title);
        return {};
    });
}
Result Desktop::post(std::function<void()> work) { return impl_->post(std::move(work)); }
Result Desktop::close() {
    return detail::publicOperation(&access(impl_->ui), [&]() -> Result {
        if (impl_->owner != std::this_thread::get_id()) return {Status::wrongThread, wrongThread};
        if (impl_->attached && !impl_->recovery.failed()) impl_->hostSession.finishComposition();
        impl_->closing = true;
        return {};
    });
}
const NativeWindow* Desktop::nativeWindow() const { return impl_->window ? &impl_->window->reference() : nullptr; }
const RendererCapabilities& Desktop::capabilities() const noexcept { return impl_->recovery.capabilities(); }
bool Desktop::rendererFailed() const { return impl_->recovery.failed(); }
Result Desktop::rebuildRenderer() {
    auto& host = *impl_;
    return detail::publicOperation(&access(host.ui), [&]() -> Result {
        if (host.owner != std::this_thread::get_id()) return {Status::wrongThread, wrongThread};
        if (!host.window) return {Status::notFound, u"Desktop window is closed"};
        return host.recovery.rebuild(host.painting);
    });
}
RunResult runDesktop(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page,
                     ScrollState& scroll, DesktopConfig config) {
    auto creation = Desktop::create(ui, appearance, std::move(page), scroll, std::move(config));
    if (!creation.desktop) {
        if (const auto& stop = ui.stopReason()) return {Status::failed, {}, {}, stop};
        return {creation.status, {}, std::move(creation.failure)};
    }
    return creation.desktop->run();
}
}
