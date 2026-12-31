#pragma once
// Internal host type shared by runDesktop and the native verification driver.
#include "isoduo/desktop.hpp"
#include "renderer_recovery.hpp"
#include "core_internal.hpp"
#include "desktop_paint.hpp"
#include "host_session.hpp"
#include "text.hpp"
#include "diagnostic_queue.hpp"
#include "perf.hpp"
#include "pointer_routing.hpp"
#include <chrono>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace isoduo::detail {
// The window timers of a host. The window tests read the same ids.
inline constexpr UINT_PTR sessionTimer = 1;       // set for the next time HostSession reports
// Only the Win32 timer id: HostSession owns the drag and its deadline (dragDeadline), scheduleDragScroll arms this timer to it.
inline constexpr UINT_PTR dragScrollTimer = 2;    // keeps a text drag scrolling while the pointer rests outside the field
inline constexpr UINT_PTR presentRetryTimer = 4;  // tries a deferred frame again
class UiaBridge;
class WindowsClipboard final : public Clipboard {
public:
    explicit WindowsClipboard(HWND window) : Clipboard(true), window_(window) {}
private:
    bool writeText(std::u16string_view text) override;
    bool writeRichText(std::u16string_view text, std::string_view payload) override;
    Query<std::string> readRichText() override;
    Query<std::u16string> readText() override;
    HWND window_;
};

class DesktopHost : private RendererRecovery::Host, private HostSession::Window {
    friend class isoduo::Desktop;
public:
    static CreateResult createForTest(Ui&, const Appearance&, std::function<layout::Node()>, ScrollState&, DesktopConfig, RendererTestHooks*);
    DesktopHost(Ui& ui, const Appearance& appearance, std::function<layout::Node()> page, ScrollState& scroll,
                const DesktopConfig& options, bool trace = false, bool background = false, RendererTestHooks* hooks = nullptr);
    ~DesktopHost() override;
    DesktopHost(const DesktopHost&) = delete;
    DesktopHost& operator=(const DesktopHost&) = delete;

    static DesktopHost& fromDesktop(Desktop&);
    std::function<void()> onPresented;  // Native frame verification observer.
    HWND window() const { return window_; }
    void attach(HWND window) { window_ = window; }  // from WM_NCCREATE, before CreateWindowExW returns
    int run();                              // GetMessage loop until quit or a UI stop
    void dispatch(MSG& message);            // as run() does; due timers go before a paint
    void pump();                            // dispatch everything already queued, at most one paint of each window
    void clientSize(int widthDip, int heightDip);
    float scale() const;
    void forceScale(float scale) { forcedScale_ = scale; }  // 0 follows the window DPI
    // Mouse messages that touch or pen input synthesizes carry this signature in the message extra info.
    static bool touchSignature(std::uintptr_t extraInfo);
    // Test seam: replaces the extra-info read, which a posted message cannot carry.
    void touchSource(std::function<bool()> source) { touchSource_ = std::move(source); }
    void paint();                           // explicit paint for native verification, including hidden test windows
    // Arrange and raster offscreen at an arbitrary physical size; saves a 32-bit BMP.
    Frame render(int width, int height, float scale, const std::filesystem::path& bmp, Image* pixels = nullptr);
    bool compareLegacy(int width, int height, float scale);
    GpuComparison compareGpu(int width, int height, float scale, int fault = 0, Frame* comparedFrame = nullptr);
    std::string rendererName() const;
    // Arrange only, with the host's real text measurement and an independent scroll state.
    Frame layout(int width, int height, float scale, ScrollState& scroll, std::string_view reveal);
    const Frame& frame() const { return hostSession_.frame(); }
    // Verification observer: records only the most recently painted actual frame.
    void observePaint(bool enabled) { observePaint_ = enabled; paintObservations_.clear(); }
    const std::vector<PaintObservation>& paintObservations() const { return paintObservations_; }
    void configureAtlas(int size, int pages) { text_.configureAtlas(size, pages); }
    void clearAtlas() { text_.clearAtlas(); }
    unsigned atlasClears() const { return text_.atlasClears(); }
    unsigned atlasBatches() const { return text_.atlasBatches(); }
    unsigned atlasPeakPages() const { return text_.atlasPeakPages(); }
    unsigned rasterizations() const { return text_.rasterizations(); }
    void perfEnable(int delayMs=0, bool offscreen=false) { perfEnabled_=true; perfDelay_=delayMs; perfOffscreen_=offscreen; }
    void perfReset() { perfSamples_.clear(); gpuSamples_.clear(); perfBreakdown_.clear(); }
    const PerfSamples& perfSamples() const { return perfSamples_; }
    const PerfSamples& gpuSamples() const { return gpuSamples_; }
    const PerfBreakdown& perfBreakdown() const { return perfBreakdown_; }
    int paintMessages() const { return paintMessages_; }
    double firstPresentMs() const { return firstPresentMs_; }
    double inputPresentMs() const { return inputPresentMs_; }
    int frames() const { return frames_; }
    bool failed() const { return failed_; }
    const std::shared_ptr<const StopReason>& stopReason() const noexcept { return ui_.stopReason(); }
    bool rendererFailed() const { return recovery_.failed(); }
    const std::optional<RendererFailure>& rendererFailure() const { return recovery_.failure(); }
    void onRendererFailure(std::function<void(const RendererFailure&)> callback) { recovery_.onFailure(std::move(callback)); }
    Result rebuildRenderer();
    // #75: the system "Show animations in Windows" preference, re-read on WM_SETTINGCHANGE. Tests may
    // replace the reader to simulate it being on or off (and flip it while running).
    void systemAnimationSource(std::function<bool()> reader) { animationReader_ = std::move(reader); refreshSystemAnimations(); }
    // Tests replace the minimized / not shown / cloaked / covered check so another window on a shared
    // desktop cannot decide the outcome; with no reader the real window state is used.
    void hiddenSource(std::function<bool()> reader) { hiddenReader_ = std::move(reader); refreshVisibility(); }
    void coveredSource(std::function<bool()> reader) { coveredReader_ = std::move(reader); refreshVisibility(); }
    // Test seam: stands in for ImmGetCompositionStringW, so composition messages need no input method. `kind` is
    // GCS_COMPSTR, GCS_RESULTSTR or GCS_CURSORPOS, and the return value means what the system call's does.
    using CompositionReader = std::function<LONG(DWORD kind, void* buffer, DWORD bytes)>;
    void compositionSource(CompositionReader reader) { compositionReader_ = std::move(reader); }
    // Test seam: sees the window handle of every redraw request the host makes.
    void redrawObserver(std::function<void(HWND)> observer) { redrawObserver_ = std::move(observer); }
    bool imeAssociated() const { return imeAssociated_; }
    UINT scheduledTimerDelay() const { return timerDelay_; }  // 0 while HostSession reports no time
    void deliverTimerForTest();
    // Controls the time seen by the native timer and the shared frame preparation in event-order tests.
    void clockSource(std::function<HostSession::Clock::time_point()> clock) { clockSource_ = std::move(clock); }
    bool windowHidden() const { return hidden_; }
    void close();
    void requestQuit() { quit_ = true; }
    void onCloseRequest(std::function<CloseDecision()> callback) { closeCallback_ = std::move(callback); }
    // Any thread: queues work for the window's thread (Desktop::post).
    Result post(std::function<void()> work);
    const RendererCapabilities& capabilities() const noexcept { return recovery_.capabilities(); }
    std::vector<std::wstring>& imeLog() { return imeLog_; }
    std::vector<std::wstring>& trace() { return trace_; }  // verification mode: input messages as handled
    LRESULT message(UINT msg, WPARAM w, LPARAM l);
    void stopFromWindowProcedure(std::exception_ptr exception) noexcept;

private:
    DesktopHost(HostClaim claim, Ui& ui, const Appearance& appearance, std::function<layout::Node()> page,
                ScrollState& scroll, const DesktopConfig& options, bool trace, bool background, RendererTestHooks* hooks);
    HostClaim claim_;
    Ui& ui_;
    const std::shared_ptr<const std::atomic<bool>> stopAdmission_ = access(ui_).stopAdmission();
    std::unique_ptr<UiaBridge> uia_;
    const Appearance& appearance_;
    HWND window_ = nullptr;
    HIMC inputContext_ = nullptr;
    // Native state only. imeAssociated_ mirrors whether the window's IMM context is attached (ImmAssociateContext has
    // no getter). imeTarget_ is the tag the IMM context was last bound to: HostSession owns the current target and
    // refuses an edit whose tag is not it, so this copy must be the native context's own. Reading the session's
    // instead would stamp a late edit from the old context with the new target.
    bool imeAssociated_ = true;
    std::optional<std::uint64_t> imeTarget_;
    DiagnosticQueue diagnostics_;
    Text text_;
    std::u16string requestedFont_;
    bool fontConfigured_ = false;
    ShapedMeasure measure_{text_};
    std::shared_ptr<VulkanSession> vulkanSession_;
    std::unique_ptr<WindowsClipboard> clipboard_;
    HostSession hostSession_;  // the current frame, page layout and input method target
    float forcedScale_ = 0;
    float atlasScale_ = 0;
    int atlasTextSize_ = 0;
    std::u16string atlasFontFamily_;
    bool perfEnabled_=false, perfOffscreen_=false;
    int perfDelay_=0, paintMessages_=0;
    double firstPresentMs_=-1, inputPresentMs_=0;
    std::chrono::steady_clock::time_point inputTime_{};
    PerfSamples perfSamples_, gpuSamples_;
    PerfBreakdown perfBreakdown_;
    int frames_ = 0;
    bool failed_ = false;
    bool painting_ = false;
    bool quit_ = false;
    bool waitingForMessage_ = false;
    bool handlingMessage_ = false;
    bool reportingStop_ = false;
    bool closingRequest_ = false;
    ReplaceableCallback<std::function<CloseDecision()>> closeCallback_;
    std::thread::id owner_ = std::this_thread::get_id();
    RendererTestHooks* hooks_ = nullptr;
    RenderBackendKind renderBackend_ = RenderBackendKind::openGL;
    RendererRecovery recovery_{*this, hostSession_, claim_, diagnostics_, hooks_};
    std::unique_ptr<Renderer> createRenderer() override;
    std::vector<const AtlasPage*> rendererAtlasPages() const override;
    void closeAfterRendererFailure() override;
    void resumeAfterRendererRebuild() override;
    DebugContext debugContext_ = DebugContext::buildDefault;
    static constexpr UINT postedWorkMessage_ = WM_APP + 47;  // Desktop::post wakes the window thread
    std::mutex postMutex_;                      // guards admission, work and failure handoff
    HWND postWindow_ = nullptr;                 // cleared before destroying the native window
    std::vector<std::function<void()>> posted_;
    std::size_t rejectedPosts_ = 0;
    std::exception_ptr postFailure_;
    bool postClosing_ = false;
    void checkPostFailure(bool closeAdmission = false);
    void reportRejectedPosts();
    void runPosted();
    char16_t pendingHigh_ = 0;
    bool menuSysSwallow_ = false, dropSpaceChar_ = false;
    void openPointerMenu(int x, int y);
    std::vector<std::wstring> imeLog_, trace_;
    bool tracing_ = false;
    bool observePaint_ = false;
    std::vector<PaintObservation> paintObservations_;

    ClientGeometry geometry() const override;  // the client area and the scale it is drawn at
    void requestRedraw() override;
    bool live() const;
    void arrangeFrame(HostSession&) override { updateLayout(); }
    void capturePointer() override { SetCapture(window_); }
    void releasePointer() override;
    std::optional<std::uint64_t> focusForPress();  // the pointer revision of the press, or nothing when it is dropped
    std::optional<std::uint64_t> pressFocus_;  // the pointer revision a press expects while it takes the focus
    bool releasingCapture_ = false;    // our own release also reports WM_CAPTURECHANGED
    std::function<void(HWND)> redrawObserver_;
    // Hands a native button or move message to the session; x and y are client pixels.
    void sendPointer(PointerAction action, int x, int y, WPARAM keys);
    void sendWheel(WPARAM w, LPARAM l, bool horizontal);
    void cancelPointer();              // the held press ends without acting
    void scheduleDragScroll();         // the native timer follows the session's drag deadline
    void prepareAtlas(float scale);
    void updateLayout();               // make the current frame match the client area, if it has one
    void paintFrame(HostSession::FrameOpportunity opportunity);
    Frame arrangeAt(int width, int height, float scale);  // offscreen: the current frame is left alone
    void configureFont(std::u16string_view family);
    void release();
    bool finishStop();
    void reportStopAndRelease() noexcept;
    LRESULT handleMessage(UINT msg, WPARAM w, LPARAM l);
    template<class Target> void draw(Target& canvas, const Frame& frame, float scale, bool windowFocused);
    void finishComposition();         // ask the IME to commit before focus moves
    void syncIme();                   // let HostSession follow the focused field
    void updateIme(const std::optional<ImeState>& state, bool externalChange) override;
    void associateIme(bool associated);
    void followComposition();          // re-anchor the input method after a scroll
    void relayout();                    // arrange again now, outside a paint
    bool covered() const override { return covered_; }
    void stopTimers() override;        // the renderer failed
    void discardFrame() override;
    void scheduleTimer();              // set the native timer for the next time HostSession reports
    void cancelTimer();
    void runTimer();                   // the native timer fired
    void updateHover(int x, int y, bool touch = false);  // pointer position in client pixels; touch/pen messages are ignored
    bool synthesizedByTouch() const;  // the message being handled came from touch or pen
    std::function<bool()> touchSource_;
    void followFocus();               // notice focus moved by application or semantic calls
    void dispatchDueTimers();         // before a paint, which would otherwise keep them waiting
    std::string syncedFocus_;
    std::function<bool()> animationReader_, hiddenReader_;
    std::function<bool()> coveredReader_;
    CompositionReader compositionReader_;
    bool hidden_ = false, covered_ = false;
    std::function<HostSession::Clock::time_point()> clockSource_;
    HostSession::Clock::time_point now() const override { return clockSource_ ? clockSource_() : HostSession::Window::now(); }
    std::optional<std::chrono::steady_clock::time_point> timerDue_;  // what the native timer is set for
    UINT timerDelay_ = 0;
    void refreshSystemAnimations();
    void refreshVisibility();         // minimized / not shown / cloaked / fully covered: motion ends at once
    void afterInput(const std::string& focusBefore);  // input the session did not route: reveal, then settle
    void settleInput();               // follow up on input the session has already applied
    // What the input method context holds, or the test's reader: ImmGetCompositionStringW and the text it describes.
    LONG readComposition(HIMC imc, DWORD kind, void* buffer, DWORD bytes) const;
    std::u16string compositionText(HIMC imc, DWORD kind) const;
    void logIme(const wchar_t* event, std::u16string_view detail = {});
};
}

