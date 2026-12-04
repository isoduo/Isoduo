#include "font_files.hpp"
#include "linux_window.hpp"
#include "renderer_vulkan.hpp"
#include "linux_preferences.hpp"
#include "linux_accessibility.hpp"
#include "desktop_linux_test.hpp"
#include "desktop_paint.hpp"
#include "diagnostic_queue.hpp"
#include "pointer_routing.hpp"
#include "renderer.hpp"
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

struct Desktop::Impl {
    HostClaim claim;
    Ui& ui;
    const std::shared_ptr<const std::atomic<bool>> stopAdmission = access(ui).stopAdmission();
    const Appearance& appearance;
    std::function<layout::Node()> page;
    ScrollState& scroll;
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
    std::unique_ptr<Renderer> renderer;
    RendererCapabilities caps;
    std::optional<RendererFailure> failure;
    Frame frame;
    std::optional<LinuxAccessibility> accessibility;
    Id imeField;
    std::uint64_t imeTarget = 0;
    bool imeComposing = false;
    std::string reveal;
    std::optional<TextFieldHandle> textDrag;
    std::optional<std::uint64_t> textScrollDeadline;
    std::pair<int, int> textDragPoint{};
    Id sliderDrag;
    std::optional<ThumbGrab> thumbDrag;
    // Work posted from any thread; it runs on the owner thread inside run(). Guarded by postMutex.
    std::mutex postMutex;
    std::vector<std::function<void()>> posted;
    std::exception_ptr postFailure;
    std::size_t rejectedPosts = 0;
    bool accepting = true;
    Id spaceTextTarget;
    bool focused = false, attached = false, dirty = true, closing = false, running = false;
    bool reportingStop = false;
    bool layoutDirty = true;
    bool leftPressed = false, rightPressed = false, hidden = false;
    std::uint64_t retryAt = 0;
    bool animationScheduled = false;
    std::uint64_t nextAnimationAt = 0;
    bool painting = false, arranging = false;
    struct WorkScope {
        bool& flag;
        explicit WorkScope(bool& active) : flag(active) { flag = true; }
        ~WorkScope() { flag = false; }
    };
    float atlasScale = 0;
    LinuxClientGeometry layoutGeometry;
    std::function<void(const Frame&, const LinuxClientGeometry&)> observeFrame;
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
        : claim(std::move(ownerClaim)), ui(ui), appearance(appearance), page(std::move(page)), scroll(scroll), config(std::move(config)), hooks(hooks) {}
    ~Impl() { release(); }
    void createRenderer() {
        if (config.renderBackend == RenderBackendKind::vulkan) {
            const auto size = window->geometry();
            renderer = createVulkanRenderer(window->reference(), hooks, size.width, size.height, vulkanSession, config.debugContext,
                [this](RenderDiagnostic event){ diagnostics.push(std::move(event)); });
        } else {
            renderer = std::make_unique<Renderer>(window->renderWindow(), hooks, config.debugContext,
                [this](auto event) { diagnostics.push(std::move(event)); },
                [this](std::string_view where, std::exception_ptr error) noexcept {
                    claim.stop(StopReasonKind::internalError, where, std::move(error));
                });
        }
        caps = renderer->capabilities();
    }
    void attach() {
        RendererTestHooks::injectInternalError(hooks, RendererTestHooks::InternalErrorSite::startupBeforeWindow);
        window = openWindow(config);
        RendererTestHooks::injectInternalError(hooks, RendererTestHooks::InternalErrorSite::startupRenderer);
        createRenderer();
        text.setStyledLookup(systemStyledFontFile);
        auto& state = claim.state();
        configureFont();
        attached = true;
        state.setAsyncClipboard(&window->clipboard());
        state.beforeFocus([this] { finishIme(); });
        state.bindAppearance(&appearance);
        {
            std::lock_guard lock(postMutex);
            preferences.emplace();
        }
        window->observePreferences(*preferences);
        refreshPreferences();
        state.animationTime(std::chrono::steady_clock::now);
        state.tooltipClock(nowMs);
        state.setClickClock(nowMs);
        state.onInvalidate([this] { invalidateFrame(); });
        state.onRelayout([this] { if (!arranging && !painting && !closing) arrange(); });
        state.onReveal([this](const Id& id) { reveal = id; invalidateFrame(); });
        state.onPresentation([this] {
            configureFont();
            reveal = access(ui).focused();
            invalidateFrame();
        });
        state.onUsageDiagnostic([this](RenderDiagnostic event) { diagnostics.notifyCore(std::move(event)); });
    }
    void refreshPreferences() {
        applyLinuxDesktopPreferences(claim.state(), readLinuxDesktopPreferences());
    }
    void release() {
        checkPostFailure(true);
        reportStop();
        if (renderer) {
            try { renderer->prepareTeardown(); }
            catch (...) {
                if (ui.stopReason()) std::terminate();
                access(ui).stop(StopReasonKind::internalError, "renderer teardown", std::current_exception());
                reportStop();
            }
        }
        accessibility.reset();
        if (attached) {
            stopIme();
            attached = false;
        }
        claim.release();
        renderer.reset();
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
                    return UiState::publicOperation(&state, [&] { return state.rejectUsage("Desktop::post", emptyPostMessage); });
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
    void reportStop() noexcept try {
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
    } catch (...) {
        std::terminate();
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
            if (closing || ui.stopReason()) break;
            // The worker already wrote the debug message.
            claim.state().rejectUsage("Desktop::post", emptyPostMessage, {}, false);
        }
        for (auto& item : work) {
            checkPostFailure();
            if (closing || ui.stopReason()) break;
            try {
                item();
            } catch (...) {
                claim.stop("post", std::current_exception());
            }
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
    void invalidateFrame() {
        dirty = layoutDirty = true;
    }
    void arrangeIfNeeded() {
        // Input and IME may already have arranged the state we are about to paint.
        if (layoutDirty || layoutGeometry != window->geometry()) arrange();
    }
    Frame arrangePage(int width, int height, float scale, std::string_view target) {
        if (ui.stopReason()) return {};
        std::optional<layout::Node> root;
        try {
            root.emplace(page());
        } catch (...) {
            claim.stop("page", std::current_exception());
            return {};
        }
        if (ui.stopReason()) return {};
        return isoduo::arrange(*root, ui, appearance, measure, width, height, scale, scroll, target);
    }
    void arrange() {
        if (ui.stopReason()) return;
        const auto start = measureFrame ? PerfClock::now() : PerfClock::time_point{};
        WorkScope work(arranging);
        layoutDirty = false;
        layoutGeometry = window->geometry();
        const auto target = std::exchange(reveal, {});
        auto next = arrangePage(layoutGeometry.width, layoutGeometry.height, layoutGeometry.scale, target);
        if (ui.stopReason()) return;
        if (next.result) {
            frame = std::move(next);
        } else if (next.result.status == Status::invalidValue) {
            // Keep the previous geometry. Retired instances can no longer be painted or hit.
            const auto retired = [this](const auto& entry) {
                return claim.state().retiredComponent(entry.component);
            };
            std::erase_if(frame.items, retired);
            std::erase_if(frame.overlays, retired);
            std::erase_if(frame.regions, retired);
        }
        if (measureFrame) pendingLayoutMs += elapsedMs(start, PerfClock::now());
    }
    void stopIme() {
        if (imeField.empty()) return;
        imeField.clear();
        imeComposing = false;
        window->updateIme(std::nullopt, false);
    }
    void finishIme() {
        if (ui.stopReason()) return;
        auto& state = access(ui);
        const auto* session = state.edit(state.focused());
        if (!session || !session->composing) return;
        auto text = session->preedit;
        stopIme();
        state.compositionCommit(text);
        invalidateFrame();
    }
    void syncIme(bool externalChange = true) {
        if (failure || closing || !focused) {
            stopIme();
            return;
        }
        auto& state = access(ui);
        const auto& id = state.focused();
        const auto* field = state.find(id);
        const auto* session = state.edit(id);
        const auto* placement = findPlacement(frame, id);
        if (!field || !field->enabled || field->readOnly || !session || !placement || state.menuOpen()) {
            if (session && session->composing) {
                state.compositionCancel();
                invalidateFrame();
            }
            stopIme();
            return;
        }
        if (imeField != id || (imeComposing && !session->composing)) {
            stopIme();
            imeField = id;
            ++imeTarget;
        }
        imeComposing = session->composing;
        window->updateIme(LinuxImeState{imeTarget, placement->caretRect(session->visibleCaret()),
            session->text, session->selection.anchor, session->selection.caret, field->multiline}, externalChange);
    }
    void editIme(LinuxImeEdit& edit) {
        auto& state = access(ui);
        if (imeField.empty() || imeField != state.focused() || edit.target != imeTarget) return;
        const auto* session = state.edit(imeField);
        if (!session || (imeComposing && !session->composing)) return;
        if (!edit.commit.empty() || edit.deleteBefore || edit.deleteAfter) {
            unsigned before = 0, after = 0;
            if (edit.deleteBefore || edit.deleteAfter) {
                const std::u16string_view text = session->text;
                const auto left = utf8FromUtf16(text.substr(0, session->begin()));
                const auto right = utf8FromUtf16(text.substr(session->end()));
                if (edit.deleteBefore > left.size() || edit.deleteAfter > right.size()) return;
                const auto start = left.size() - edit.deleteBefore;
                const auto boundary = [](char byte) { return (static_cast<unsigned char>(byte) & 0xc0) != 0x80; };
                if (!boundary(left[start]) || !boundary(right[edit.deleteAfter])) return;
                before = static_cast<unsigned>(utf16FromUtf8(std::string_view(left).substr(start)).size());
                after = static_cast<unsigned>(utf16FromUtf8(std::string_view(right).substr(0, edit.deleteAfter)).size());
            }
            state.compositionCommit(edit.commit, before, after);
        }
        if (edit.replacePreedit && state.focused() == imeField) {
            if (edit.preedit.empty()) state.compositionCancel();
            else state.compositionUpdate(std::move(edit.preedit), edit.cursor);
        }
        // A native cancel or commit is already reflected by the input method.
        session = state.edit(imeField);
        imeComposing = session && session->composing;
        invalidateFrame();
    }
    void paint() {
        retryAt = 0;
        auto& state = access(ui);
        UiState::HostFrame clock(state);
        WorkScope work(painting);
        try {
            arrangeIfNeeded();
            if (ui.stopReason()) return;
            state.dispatchFrames();
            if (closing || hidden || failure || ui.stopReason()) return;
            const bool transitionFrame = animationScheduled || state.animationRunning();
            animationScheduled = state.animationRunning();
            nextAnimationAt = nowMs() + 16;
            if (!dirty && !transitionFrame) {
                if (state.framesReady() && config.backend == DesktopBackendKind::wayland) {
                    window->requestFrame();
                    window->deferFrame();
                }
                return;
            }
            dirty = false;
            if (transitionFrame) layoutDirty = true;
            arrangeIfNeeded();
            if (ui.stopReason()) return;
            const auto listStart = measureFrame ? PerfClock::now() : PerfClock::time_point{};
            const auto [width, height, scale] = layoutGeometry;
            prepareAtlas(scale);
            RendererTestHooks::injectInternalError(hooks, RendererTestHooks::InternalErrorSite::displayList);
            std::optional<RecordingCanvas> recording;
            try {
                recording.emplace(width, height, state.effectivePalette(appearance).background);
                paintDesktop(*recording, frame, scale, focused, ui, appearance, text, measure);
            } catch (...) {
                // A failed application callback has already recorded the first stop reason.
                claim.stop(StopReasonKind::internalError, "Linux event dispatch", std::current_exception());
                return;
            }
            const auto& canvas = *recording;
            if (closing || ui.stopReason()) return;
            window->requestFrame();
            if (measureFrame) {
                const auto beforeDelay = PerfClock::now();
                if (paintDelay.count()) std::this_thread::sleep_for(paintDelay);
                const double delayMs = elapsedMs(beforeDelay, PerfClock::now());
                double submissionMs = 0;
                PerfClock::time_point presented;
                const auto gpuMs = renderer->draw(canvas.list, width, height, true, false, &submissionMs, &presented);
                if (ui.stopReason()) return;
                measureFrame({frame, layoutGeometry, presented, std::exchange(pendingLayoutMs, 0),
                    elapsedMs(listStart, beforeDelay), submissionMs, gpuMs, delayMs, focused,
                    access(ui).animationRunning()});
            } else {
                renderer->draw(canvas.list, width, height);
            }
            if (!ui.stopReason() && observeFrame) observeFrame(frame, layoutGeometry);
            if (!ui.stopReason() && observePaint) observePaint(frame, canvas.list);
        } catch (const DeferredFrame&) {
            if (ui.stopReason()) return;
            dirty = true;
            window->deferFrame();
            if (config.backend == DesktopBackendKind::x11) retryAt = nowMs() + 16;
        } catch (const FrameError& error) {
            if (ui.stopReason()) return;
            for (auto code : error.codes) diagnostics.push(frameDiagnostic(code));
            fail(error.failure);
        }
    }
    void fail(RendererFailure error) {
        failure = std::move(error);
        stopIme();
        access(ui).compositionCancel();
        cancelPointer();
        window->discardFrame();
        access(ui).finishAnimations();
        claim.state().rendererFailed(true);
        if (!config.onRendererFailed) closing = true;
    }
    void clearDrag() {
        textDrag.reset();
        textScrollDeadline.reset();
        sliderDrag.clear();
        thumbDrag.reset();
    }
    void cancelPointer() {
        auto& state = access(ui);
        clearDrag();
        leftPressed = rightPressed = false;
        state.cancelPointer();
        state.pointerLeft();
    }
    bool beginThumbDrag(const Placement* hit, int x, int y) {
        thumbDrag = pressThumb(ui, frame, hit, x, y);
        if (!thumbDrag) return false;
        access(ui).hoverCapture({});  // the thumb is not a component: keep what is hovered
        invalidateFrame();
        return true;
    }
    void dragText(int x, int y) {
        textDragPoint = {x, y};
        arrangeIfNeeded();
        if (ui.stopReason()) return;
        const auto* field = textDrag ? frame.find(*textDrag) : nullptr;
        if (!field || access(ui).focused() != field->id) { textScrollDeadline.reset(); return; }
        const auto& view = field->view;
        const bool scrollAbove = y < view.text.y && view.first > 0;
        const bool scrollBelow = y >= view.text.y + view.text.h && view.first + view.visible < view.lines.size();
        if (field->multiline && (scrollAbove || scrollBelow)) textScrollDeadline = nowMs() + 60;
        else textScrollDeadline.reset();
        const auto selected = frame.selectTo(ui, *textDrag, x, y);
        if (selected && *selected.get()) invalidateFrame();
    }
    void pointer(const NativeEvent& event) {
        using Kind = NativeEvent::Kind;
        auto& state = access(ui);
        if (event.kind == Kind::leave) {
            if (!textDrag && !thumbDrag && sliderDrag.empty()) state.pointerLeft();
            return;
        }
        if (event.kind == Kind::press || event.kind == Kind::rightPress) finishIme();
        arrangeIfNeeded();
        if (ui.stopReason()) return;
        if (event.kind == Kind::wheel || event.kind == Kind::horizontalWheel) {
            if (event.kind == Kind::horizontalWheel && state.menuOpen()) return;
            const auto scrolled = event.kind == Kind::wheel
                ? frame.wheel(ui, event.x, event.y, event.amount, event.shift)
                : frame.hwheel(ui, event.x, event.y, event.amount);
            if (scrolled && *scrolled.get()) invalidateFrame();
            return;
        }
        if (event.kind == Kind::rightPress) {
            state.pointerPressed();
            // A press outside the open menu only closes it; its release is swallowed with it.
            rightPressed = !(state.menuOpen() && routeMenuPointer(state, frame, PointerAction::rightPress, event.x, event.y));
            return;
        }
        if (event.kind == Kind::rightRelease && !std::exchange(rightPressed, false)) return;
        if (event.kind == Kind::press) {
            leftPressed = true;
            state.pointerPressed();
        }
        if (event.kind == Kind::release && !std::exchange(leftPressed, false)) return;
        if (state.menuOpen()) {
            const auto action = event.kind == Kind::press ? PointerAction::press
                              : event.kind == Kind::release ? PointerAction::release
                              : event.kind == Kind::rightRelease ? PointerAction::rightRelease : PointerAction::move;
            if (routeMenuPointer(state, frame, action, event.x, event.y)) leftPressed = false;
            return;
        }
        const auto* hit = hitPlacement(frame, event.x, event.y);
        const auto option = hit ? frame.optionAt(*hit, event.x, event.y) : std::nullopt;
        const Id id = hit ? hit->id : Id{};
        const bool selectsText = hit && componentType(hit->kind).selectsText();
        if (event.kind == Kind::motion || event.kind == Kind::press)
            state.pointerOver(frame, event.x, event.y);
        if (event.kind == Kind::rightRelease) {
            if (const auto target = pointerMenuTarget(state, frame, event.x, event.y))
                openPointerMenu(state, frame, *target, event.x, event.y);
        } else if (event.kind == Kind::motion) {
            if (textDrag) dragText(event.x, event.y);
            else if (!sliderDrag.empty()) state.sliderPointer(sliderDrag, event.x);
            else if (thumbDrag && dragThumb(ui, frame, *thumbDrag, event.x, event.y)) invalidateFrame();
        } else if (event.kind == Kind::press) {
            if (!hit || !hit->dropdownPanel) state.closePopup();
            if (beginThumbDrag(hit, event.x, event.y) || !hit) return;
            const auto& type = componentType(hit->kind);
            if (!type.acceptsPointer() || !state.pointerDown(id, option)) return;
            if (type.hasRowCursor()) reveal.clear(); // the pressed row is already visible
            const auto* placed = findPlacement(frame, id);
            if (!placed) return;
            if (selectsText) {
                auto handle = state.layoutHandle(id);
                auto* field = std::get_if<TextFieldHandle>(&handle);
                auto caret = placementTextHit(frame, id, event.x, event.y);
                auto cell = placementTextCell(frame, id, event.x, event.y);
                if (field && state.textPointerDown(id, caret, cell, event.x, event.y, event.shift)) {
                    textDrag = *field;
                    state.hoverCapture(id);
                }
            } else if (type.beginValueDrag(state, *placed, event.x, layoutGeometry.scale)) sliderDrag = id;
        } else if (event.kind == Kind::release) {
            if (!sliderDrag.empty()) {
                state.sliderPointer(sliderDrag, event.x);
                state.pointerUp(sliderDrag);
            } else if (!textDrag && !thumbDrag && !id.empty()) state.pointerUp(id, option);
            state.cancelPointer();
            clearDrag();
            state.hoverRelease();
            state.pointerOver(frame, event.x, event.y);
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
        case Kind::close:
            finishIme();
            if (ui.stopReason()) return;
            try {
                if (!config.onCloseRequested || config.onCloseRequested(desktop) == CloseDecision::close) closing = true;
            } catch (...) {
                claim.stop("onCloseRequested", std::current_exception());
            }
            return;
        case Kind::focus:
            if (!event.focused) {
                finishIme();
                stopIme();
            }
            focused = event.focused;
            claim.state().windowActive(focused && !hidden);
            if (!focused) {
                // A recovery prompt can take focus while the last frame is frozen.
                if (!failure) state.closePopup();
                state.cancelInput();
                spaceTextTarget.clear();
                cancelPointer();
            }
            invalidateFrame();
            return;
        case Kind::captureLost:
            cancelPointer();
            return;
        case Kind::visibility:
            hidden = !event.visible;
            claim.state().setWindowHidden(hidden);
            claim.state().windowActive(focused && !hidden);
            if (hidden) cancelPointer();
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
            return;
        }
        default: break;
        }
        if (failure) return;
        if (event.kind == Kind::imeEdit) {
            editIme(*event.ime);
            return;
        }
        if (event.inputSerial) window->clipboardSerial(*event.inputSerial);
        if (event.kind != Kind::keyDown && event.kind != Kind::keyUp) {
            window->pointerToClient(event);
            pointer(event);
            return;
        }
        if (event.kind == Kind::keyDown && event.key.key == Key::escape) {
            if (const auto* session = state.edit(state.focused()); session && session->composing) {
                stopIme();
                state.compositionCancel();
                invalidateFrame();
                return;
            }
        }
        if (event.kind == Kind::keyDown) arrangeIfNeeded();
        if (ui.stopReason()) return;
        const auto previous = state.focused();
        if (event.kind == Kind::keyDown) {
            const bool menu = state.menuOpen();
            if (event.key.key == Key::space && !event.key.repeat) {
                const auto* component = state.find(previous);
                spaceTextTarget = !menu && component && componentType(component->kind).selectsText() ? previous : Id{};
            }
            state.keyDown(event.key);
            // Keyboard navigation can change retained viewport offsets or the
            // selection without an invalidation from the component.
            invalidateFrame();
            if (const auto* component = state.find(state.focused());
                component && revealsRowCursor(component->kind, event.key.key)) reveal = component->id;
            const bool typingSpace = event.key.key != Key::space || (!spaceTextTarget.empty() && spaceTextTarget == previous);
            if (!closing && typingSpace && previous == state.focused() && !event.text.empty() && event.text.front() >= u' ' &&
                event.text.front() != u'\x7f') state.textInput(event.text);
        } else {
            if (event.key.key == Key::space) spaceTextTarget.clear();
            state.keyUp(event.key.key);
        }
        if (previous != state.focused()) {
            reveal = state.focused();
            invalidateFrame();
        }
    }
    bool frameReady() {
        if (hidden || failure || nowMs() < retryAt) return false;
        const bool wantsFrame = animationScheduled || access(ui).animationRunning() || access(ui).framesReady();
        const bool due = config.backend == DesktopBackendKind::wayland || nowMs() >= nextAnimationAt;
        return (dirty || (wantsFrame && due)) && window->prepareFrame();
    }
    int delay() {
        if (failure) return -1;
        int timeout = -1;
        const auto now = nowMs();
        if (!hidden && config.backend == DesktopBackendKind::x11 &&
            (animationScheduled || access(ui).animationRunning() || access(ui).framesReady()))
            timeout = nextAnimationAt > now ? static_cast<int>(nextAnimationAt - now) : 0;
        if (dirty && !hidden && retryAt) {
            const auto wait = retryAt > now ? static_cast<int>(retryAt - now) : 0;
            timeout = timeout < 0 ? wait : std::min(timeout, wait);
        }
        for (auto deadline : {access(ui).tooltipDeadline(), textScrollDeadline}) if (deadline) {
            int wait = *deadline <= now ? 0 : static_cast<int>(std::min<std::uint64_t>(*deadline - now, INT_MAX));
            timeout = timeout < 0 ? wait : std::min(timeout, wait);
        }
        return timeout;
    }
};

Desktop::Desktop(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Desktop::~Desktop() = default;

CreateResult Desktop::create(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page,
                             ScrollState& scroll, DesktopConfig config) {
    return LinuxDesktopTest::create(ui, appearance, std::move(page), scroll, std::move(config), nullptr);
}
CreateResult LinuxDesktopTest::create(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page,
                                      ScrollState& scroll, DesktopConfig config, RendererTestHooks* hooks) {
    return UiState::publicOperation(&access(ui), [&]() -> CreateResult {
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
    return detail::compareDrawList(*desktop.impl_->renderer, list, width, height);
}
Frame LinuxDesktopTest::layoutFrame(Desktop& desktop, int width, int height, float scale, std::string_view reveal) {
    auto& host = *desktop.impl_;
    Desktop::Impl::WorkScope work(host.arranging);
    return host.arrangePage(width, height, scale, reveal.empty() ? std::string_view(host.reveal) : reveal);
}
GpuComparison LinuxDesktopTest::compareFrame(Desktop& desktop, int width, int height, float scale, Frame& frame,
                                             int fault, std::string_view reveal) {
    auto& host = *desktop.impl_;
    frame = layoutFrame(desktop, width, height, scale, reveal);
    if (host.ui.stopReason()) return {};
    host.prepareAtlas(scale);
    RecordingCanvas canvas(width, height, access(host.ui).effectivePalette(host.appearance).background);
    paintDesktop(canvas, frame, scale, true, host.ui, host.appearance, host.text, host.measure);
    return detail::compareDrawList(*host.renderer, canvas.list, width, height, fault);
}
void LinuxDesktopTest::observeWait(Desktop& desktop, std::function<void(int)> observer) {
    desktop.impl_->window->observeWait = std::move(observer);
}
void LinuxDesktopTest::setVisible(Desktop& desktop, bool visible) {
    NativeEvent event(NativeEvent::Kind::visibility);
    event.visible = visible;
    desktop.impl_->dispatch(event, desktop);
}
void LinuxDesktopTest::queueCloseRequest(Desktop& desktop) {
    desktop.impl_->window->events.emplace_back(NativeEvent::Kind::close);
}
void LinuxDesktopTest::click(Desktop& desktop, int x, int y) {
    auto& host = *desktop.impl_;
    for (auto kind : {NativeEvent::Kind::press, NativeEvent::Kind::release}) {
        NativeEvent event(kind);
        event.x = x;
        event.y = y;
        host.pointer(event);
        if (host.ui.stopReason()) return;
    }
}
void LinuxDesktopTest::observeFrames(Desktop& desktop, std::function<void(const Frame&, const LinuxClientGeometry&)> observer) {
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
            host.accessibility.emplace(host.preferences->context(), host.ui, *host.window, host.frame, host.config.title,
                                       host.closing, host.hooks);
        while (!host.closing && !host.ui.stopReason()) {
            host.checkPostFailure();
            if (host.ui.stopReason()) break;
            if (host.frameReady()) {
                host.paint();
                if (host.ui.stopReason()) break;
                if (host.failure && host.config.onRendererFailed) {
                    const auto error = *host.failure;
                    try {
                        host.config.onRendererFailed(*this, error);
                    } catch (...) {
                        host.claim.stop("onRendererFailed", std::current_exception());
                    }
                }
            }
            if (host.ui.stopReason()) break;
            host.diagnostics.drain([&host] { return bool(host.ui.stopReason()); });
            if (host.ui.stopReason()) break;
            host.ui.semantics().dispatchEvents();
            if (host.ui.stopReason()) break;
            if (host.accessibility) host.accessibility->flushLayout();
            if (host.closing) break;
            host.syncIme();
            // Dispatching the shared GLib context can consume a wake from work
            // queued after the last batch. Check the queues before blocking.
            const bool polled = host.window->poll(host.frameReady() || host.hasPendingPosts() ? 0 : host.delay());
            host.checkPostFailure();
            if (host.ui.stopReason()) break;
            if (!polled) { pollFailed = true; break; }
            if (host.layoutGeometry != host.window->geometry()) {
                if (host.renderer) host.renderer->resized();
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
                if (host.dirty && !host.failure) host.arrangeIfNeeded();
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
            if (!host.failure && !host.closing) {
                auto& state = access(host.ui);
                const auto deadline = state.tooltipDeadline();
                if (deadline && *deadline <= nowMs()) state.refreshTooltips();
                if (!host.ui.stopReason() && host.textScrollDeadline && *host.textScrollDeadline <= nowMs())
                    host.dragText(host.textDragPoint.first, host.textDragPoint.second);
            }
        }
        host.checkPostFailure();
        if (!host.ui.stopReason()) {
            if (pollFailed) result.status = Status::failed;
            else {
                host.window->handoffClipboard();
                if (host.failure) result = {Status::rendererFailed, host.failure, {}};
            }
            host.release();
        }
    } catch (...) {
        if (host.ui.stopReason()) std::terminate();
        access(host.ui).stop(StopReasonKind::internalError, "Linux event dispatch", std::current_exception());
    }
    if (const auto& stop = host.ui.stopReason()) {
        try {
            host.release();
        } catch (...) {
            std::terminate();
        }
        return {Status::failed, {}, {}, stop};
    }
    return result;
}
Result Desktop::setTitle(std::u16string title) {
    if (impl_->stopAdmission->load(std::memory_order_acquire)) return {Status::failed, {}};
    return UiState::publicOperation(&access(impl_->ui), [&]() -> Result {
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
    return UiState::publicOperation(&access(impl_->ui), [&]() -> Result {
        if (impl_->owner != std::this_thread::get_id()) return {Status::wrongThread, wrongThread};
        if (impl_->attached && !impl_->failure) impl_->finishIme();
        impl_->closing = true;
        return {};
    });
}
const NativeWindow* Desktop::nativeWindow() const { return impl_->window ? &impl_->window->reference() : nullptr; }
const RendererCapabilities& Desktop::capabilities() const noexcept { return impl_->caps; }
bool Desktop::rendererFailed() const { return impl_->failure.has_value(); }
Result Desktop::rebuildRenderer() {
    auto& host = *impl_;
    return UiState::publicOperation(&access(host.ui), [&]() -> Result {
        if (host.owner != std::this_thread::get_id()) return {Status::wrongThread, wrongThread};
        if (!host.window) return {Status::notFound, u"Desktop window is closed"};
        if (host.painting) return {Status::busy, u"Painting in progress"};
        if (!host.failure) return access(host.ui).rejectUsage("Desktop::rebuildRenderer", u"Renderer is not failed");
        if (host.hooks) ++host.hooks->rebuildAttempts;
        if (host.renderer) host.renderer->prepareTeardown();
        host.renderer.reset();
        try {
            RendererTestHooks::injectInternalError(host.hooks, RendererTestHooks::InternalErrorSite::rebuildRenderer);
            host.createRenderer();
            if (host.ui.stopReason()) return {Status::failed, u"UI is stopped"};
            host.renderer->restoreAtlas(host.text.atlasPages());
            if (host.ui.stopReason()) return {Status::failed, u"UI is stopped"};
        } catch (StartupError& error) {
            if (host.renderer) host.renderer->prepareTeardown();
            host.renderer.reset();
            return {Status::failed, std::move(error.failure.message)};
        }
        host.failure.reset();
        host.claim.state().rendererFailed(false);
        host.invalidateFrame();
        return {};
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
