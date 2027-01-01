#pragma once
#include <isoduo/semantics.hpp>
#include <isoduo/layout.hpp>
#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <span>
#include <string_view>
#include <thread>

namespace isoduo {

struct CpuSceneConfig {
    // Physical pixels, with scale expressed as physical pixels per DIP.
    int width;
    int height;
    float scale;
    std::filesystem::path font;
};

struct CpuPngComparison {
    bool matches;
    bool dimensionsMatch;
    std::size_t differentPixels;
};

enum class PointerEventKind { move, press, release, cancel };

struct PointerResult {
    Result result;
    std::optional<NodeRef> hit;
    bool captured = false;
    std::optional<NodeRef> requested;
    explicit operator bool() const { return bool(result); }
};

// Version 1 fixture recipes and aliases. Their numeric values are part of the
// trace format. Only synthetic fixtures should use these identifiers.
enum class TraceFixtureKind { settingsDenied, settingsAccepted, settingsBlank, editor };
enum class TraceEventKind {
    result, setValue, invoke, service, checkpoint, click, text, keyDown,
    keyUp, advance, frame, frameDelivered
};
enum class TraceToken {
    unavailable, save, syntheticDraft, blank, dialog, editor, committedText,
    pasteShortcut, clipboardText, clock
};

// Applications declare aliases for their own fixtures and tokens, numbered from
// zero to traceAliasCount - 1. A trace stores only the number. What it stands for
// stays in the application's test code. An alias out of range gives an unknown
// fixture, which encode() refuses, or TraceToken::unavailable.
inline constexpr unsigned traceAliasCount = 64;
// The numbers below this value are reserved for Isoduo's own fixtures and tokens.
inline constexpr unsigned firstTraceAliasValue = 100;
[[nodiscard]] constexpr TraceFixtureKind applicationTraceFixture(unsigned alias) noexcept {
    return static_cast<TraceFixtureKind>(firstTraceAliasValue + (alias < traceAliasCount ? alias : traceAliasCount));
}
[[nodiscard]] constexpr TraceToken applicationTraceToken(unsigned alias) noexcept {
    return alias < traceAliasCount ? static_cast<TraceToken>(firstTraceAliasValue + alias) : TraceToken::unavailable;
}

// An opt-in journal for one synthetic scenario on its UI thread. Record from
// existing operation results and fixture callbacks. No UI or service access.
class TestingTrace {
public:
    static constexpr std::size_t capacity = 64;
    static constexpr std::chrono::milliseconds maxTime{60000};

    explicit TestingTrace(TraceFixtureKind fixture) noexcept : fixture_(fixture) {}
    void record(TraceEventKind event, TraceToken token, Status status = Status::ok,
                bool first = false, bool second = false) noexcept;
    void advance(std::chrono::milliseconds amount, Status status) noexcept;
    // Returns an empty string if the fixture is unknown or encoding fails. A successful
    // encoding always has a header and an end line, even without events.
    [[nodiscard]] std::string encode() const noexcept;

private:
    struct Entry {
        std::chrono::milliseconds tick;
        TraceEventKind event;
        TraceToken token;
        Status status;
        bool first;
        bool second;
    };
    TraceFixtureKind fixture_;
    std::array<Entry, capacity> entries_{};
    std::size_t count_ = 0;
    std::chrono::milliseconds tick_{0};
    bool incomplete_ = false;
};

struct TraceReplayStep {
    TraceEventKind event;
    TraceToken token;
    bool operator==(const TraceReplayStep&) const = default;
};

struct TraceReplayObservation {
    TraceReplayStep step;
    std::chrono::milliseconds tick{0};
    Status status = Status::ok;
    bool first = false;
    bool second = false;
    bool operator==(const TraceReplayObservation&) const = default;
};

enum class TraceReplayStatus {
    matched, malformed, unsupportedVersion, unavailableInput, incompatibleSetup, diverged
};

struct TraceReplayResult {
    TraceReplayStatus status;
    std::size_t sequence = 0;
    std::optional<TraceReplayObservation> expected = {};
    std::optional<TraceReplayObservation> actual = {};
};

struct TraceReplayConfig {
    TraceFixtureKind fixture = TraceFixtureKind::settingsDenied;
    // The fixed public operation and observation sequence supported by this
    // fresh fixture. This declares aliases and order without running the UI.
    // A journal that uses an application token absent here is unavailable input.
    std::span<const TraceReplayStep> steps = {};
};

class TraceReplayContext {
public:
    TraceReplayContext(const TraceReplayContext&) = delete;
    TraceReplayContext& operator=(const TraceReplayContext&) = delete;
    // Report actual results and deliveries in callback order. Supply the
    // observed virtual tick for frame deliveries.
    bool observe(TraceReplayObservation actual) noexcept;
    // Call from the fixture substitute when the application requests a service.
    // An empty result means divergence. Return a safe local failure in that case.
    std::optional<Status> service(TraceToken token, std::chrono::milliseconds tick) noexcept;

private:
    friend struct TraceReplayExecution;
    TraceReplayContext(std::span<const TraceReplayObservation> observations, TraceReplayResult& result)
        : observations_(observations), result_(result) {}
    std::span<const TraceReplayObservation> observations_;
    TraceReplayResult& result_;
};

// The driver receives one public operation or checkpoint at a time. The time
// argument is the destination tick, or the current tick for other commands.
using TraceReplayDriver = std::function<void(TraceReplayStep, std::chrono::milliseconds, TraceReplayContext&)>;

// Validate the complete v1 journal before calling the application factory.
// The factory creates a fresh, compatible scenario and returns its driver,
// or an empty driver for an incompatible initial environment.
[[nodiscard]] TraceReplayResult replayTrace(
    std::string_view encoded, TraceReplayConfig config,
    const std::function<TraceReplayDriver()>& create) noexcept;

// Use and destroy a session on its UI thread. A Ui pointer is valid only while
// the Ui and the session are alive. Query again after operations that can stop
// the UI. Sessions do not create a native window or run an event loop.
class TestingSession {
public:
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> create() noexcept;
    // Owns a substitute installed while this session performs an action, routes input or
    // runs the timeline, including the application handlers those calls run. With no
    // substitute, clipboard requests have no backend. This session never connects the
    // system clipboard.
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> createWithClipboard(
        std::unique_ptr<Clipboard> clipboard) noexcept;
    // The application retains ownership. Destroying the session detaches it. The UI keeps its
    // own clipboard, which is the system clipboard when a desktop window hosts it.
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> borrow(Ui& ui) noexcept;

    ~TestingSession();
    TestingSession(const TestingSession&) = delete;
    TestingSession& operator=(const TestingSession&) = delete;

    // Reports wrongThread, notFound for an expired borrow, or failed for a stopped UI.
    [[nodiscard]] Query<Ui*> ui() const noexcept;

    [[nodiscard]] Query<NodeSnapshot> node(const NodeRef& ref) const;
    // Exact semantic name and role filters, combined when both are supplied.
    // Visits all nodes in depth-first semantic child order, including hidden nodes.
    [[nodiscard]] Query<std::vector<NodeSnapshot>> findAll(
        std::optional<Role> role = {}, std::optional<std::u16string_view> name = {}) const;
    // Reports notFound for zero matches and invalidValue for multiple matches.
    [[nodiscard]] Query<NodeSnapshot> findOne(
        std::optional<Role> role = {}, std::optional<std::u16string_view> name = {}) const;
    // Use a snapshot obtained from this UI. Removed or replaced instances report notFound.
    [[nodiscard]] Result perform(const NodeSnapshot& target, Verb verb, Argument argument = {}) const;

    // Route input on a session-owned UI. Borrowed sessions can use semantic actions.
    [[nodiscard]] Result keyDown(KeyPress key) const;
    [[nodiscard]] Result keyUp(Key key) const;
    [[nodiscard]] Result textInput(std::u16string_view text) const;

    // Claims the UI for in-process input. Appearance and measurement must outlive
    // the session. The page function supplies current layout for each input.
    [[nodiscard]] Result setPointerPage(const Appearance& appearance, TextMeasure& measure,
                                        std::function<layout::Node()> page, int width, int height, float scale = 1.f);
    // Coordinates and viewport dimensions are physical client pixels.
    [[nodiscard]] PointerResult pointer(PointerEventKind event, int x = 0, int y = 0);
    // Wheel amount follows host convention: positive scrolls toward the start.
    [[nodiscard]] PointerResult scroll(int x, int y, int amount, bool horizontal = false);
    // Targeted gestures use the current visible bounds of this snapshot's instance.
    // A covered target reports the component at that point and refuses the gesture.
    [[nodiscard]] PointerResult click(const NodeSnapshot& target);
    [[nodiscard]] PointerResult doubleClick(const NodeSnapshot& target);

    // Advance the core timeline and service due tooltip timers without delivering frame callbacks or painting.
    // The first advance enables active-window tooltip behavior on a headless UI.
    [[nodiscard]] Result advanceTime(std::chrono::steady_clock::duration advance) noexcept;
    // Deliver one batch of visible frame requests at the current virtual time.
    [[nodiscard]] Result runFrame() noexcept;
    // Process runnable frames and tooltip deadlines, starting now and advancing by frameInterval between steps.
    // Return busy if maxFrames is exhausted with runnable frame work or a pending tooltip timer.
    [[nodiscard]] Result runUntilIdle(std::size_t maxFrames,
                                      std::chrono::steady_clock::duration frameInterval) noexcept;

    // Renders with one explicit font file and no system font fallback. Comparison
    // is exact for every channel, including text, focus and other small details.
    // On mismatch, writes expected.png, actual.png and difference.png to a new
    // directory. Missing references return notFound; invalid PNGs return failed.
    [[nodiscard]] Query<CpuPngComparison> compareCpuPng(
        const layout::Node& root, const Appearance& appearance, const CpuSceneConfig& config,
        const std::filesystem::path& reference, const std::filesystem::path& differences) const noexcept;

    // Writes a candidate in a new directory for review and explicit promotion.
    [[nodiscard]] Result writeCpuPngCandidate(
        const layout::Node& root, const Appearance& appearance, const CpuSceneConfig& config,
        const std::filesystem::path& destination) const noexcept;

private:
    TestingSession(Ui& ui, std::weak_ptr<void> lifetime) noexcept;
    template<class Action> Result routeInput(Action action) const;
    template<class Operation> PointerResult routePointer(Operation operation);

    std::unique_ptr<Clipboard> clipboard_;
    std::unique_ptr<Ui> owned_;
    Ui* ui_;
    std::weak_ptr<void> lifetime_;
    std::thread::id owner_;
    struct PointerState;
    std::unique_ptr<PointerState> pointer_;
};
}
