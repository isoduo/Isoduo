#include <isoduo/testing.hpp>
#include <gtest/gtest.h>
#include "package/headless_consumer/fixed_measure.hpp"
#include "settings_replay.hpp"
#include <filesystem>

using namespace isoduo;

TEST(TraceReplay, RejectsMalformedBeforeCreatingScenario) {
    bool created = false;
    const auto result = replayTrace("isoduo-trace 1 0\n0 0 1 2 0 0 0\n", {},
        [&]() -> TraceReplayDriver { created = true; return {}; });
    EXPECT_EQ(result.status, TraceReplayStatus::malformed);
    EXPECT_FALSE(created);
}


namespace {

using namespace std::chrono_literals;
using Event = TraceEventKind;
using Token = TraceToken;
using settingsReplay::deniedTrace;
using SettingsScenario = settingsReplay::Scenario;
constexpr auto& settingsSteps = settingsReplay::steps;
constexpr auto& runSettings = settingsReplay::run;

constexpr std::string_view acceptedTrace =
    "isoduo-trace 1 1\n"
    "0 0 1 2 0 0 0\n"
    "1 0 0 2 0 0 0\n"
    "2 0 2 1 0 0 0\n"
    "3 0 3 1 0 0 0\n"
    "4 0 0 1 0 0 0\n"
    "5 0 4 1 0 0 0\n"
    "6 0 4 4 0 0 0\n"
    "end complete\n";

std::string replaced(std::string_view input, std::string_view from, std::string_view to) {
    std::string copy(input);
    const auto offset = copy.find(from);
    EXPECT_NE(offset, copy.npos);
    if (offset != copy.npos) copy.replace(offset, from.size(), to);
    return copy;
}

} // namespace

TEST(TraceReplay, ReproducesAcceptedAndDeniedSavesInFreshApplications) {
    for (bool deny : {false, true}) {
        std::shared_ptr<SettingsScenario> previous;
        for (int attempt = 0; attempt < 2; ++attempt) {
            std::shared_ptr<SettingsScenario> scenario;
            const auto result = runSettings(deny ? deniedTrace : acceptedTrace,
                deny ? TraceFixtureKind::settingsDenied : TraceFixtureKind::settingsAccepted, scenario);
            ASSERT_EQ(result.status, TraceReplayStatus::matched) << result.sequence;
            EXPECT_EQ(result.sequence, 7u);
            ASSERT_TRUE(scenario);
            EXPECT_NE(scenario, previous);
            EXPECT_TRUE(scenario->receivedDraft);
            EXPECT_EQ(scenario->saves, 1);
            EXPECT_EQ(scenario->dirtyChanges, deny ? 2 : 3);
            EXPECT_EQ(scenario->demo.isDirty(), deny);
            EXPECT_EQ(scenario->dialogReads, 1);
            previous = std::move(scenario);
        }
    }
}

TEST(TraceReplay, ReproducesWindowsLineEndings) {
    std::string trace;
    for (const char character : deniedTrace) {
        if (character == '\n') trace += '\r';
        trace += character;
    }
    std::shared_ptr<SettingsScenario> scenario;
    const auto result = runSettings(trace, TraceFixtureKind::settingsDenied, scenario);
    ASSERT_EQ(result.status, TraceReplayStatus::matched) << result.sequence;
    ASSERT_TRUE(scenario);
    EXPECT_EQ(scenario->saves, 1);
    EXPECT_TRUE(scenario->demo.isDirty());
}

TEST(TraceReplay, StopsBeforeTheNextCheckpoint) {
    const auto changed = replaced(deniedTrace, "5 0 4 1 0 1 1", "5 0 4 1 0 0 1");
    std::shared_ptr<SettingsScenario> scenario;
    const auto result = runSettings(changed, TraceFixtureKind::settingsDenied, scenario);
    ASSERT_EQ(result.status, TraceReplayStatus::diverged);
    EXPECT_EQ(result.sequence, 5u);
    ASSERT_TRUE(result.expected);
    ASSERT_TRUE(result.actual);
    EXPECT_EQ(result.expected->step.token, Token::save);
    EXPECT_EQ(result.actual->step.token, Token::save);
    EXPECT_EQ(result.actual->status, Status::ok);
    EXPECT_FALSE(result.expected->first);
    EXPECT_TRUE(result.actual->first);
    ASSERT_TRUE(scenario);
    EXPECT_EQ(scenario->saves, 1);
    EXPECT_EQ(scenario->dialogReads, 0);
}

TEST(TraceReplay, RejectsUnsupportedUnavailableAndIncompatibleInputBeforeSetup) {
    auto reject = [](std::string_view trace, TraceFixtureKind fixture, TraceReplayStatus status) {
        std::shared_ptr<SettingsScenario> scenario;
        EXPECT_EQ(runSettings(trace, fixture, scenario).status, status);
        EXPECT_FALSE(scenario);
    };
    const auto fixture = TraceFixtureKind::settingsDenied;
    reject(replaced(deniedTrace, "trace 1", "trace 2"), fixture, TraceReplayStatus::unsupportedVersion);
    reject(replaced(deniedTrace, "0 0 1 2", "0 0 1 0"), fixture, TraceReplayStatus::unavailableInput);
    reject(deniedTrace, TraceFixtureKind::settingsAccepted, TraceReplayStatus::incompatibleSetup);
    reject(replaced(deniedTrace, "end complete", "end incomplete"), fixture, TraceReplayStatus::malformed);
    reject(replaced(deniedTrace, "2 0 2", "3 0 2"), fixture, TraceReplayStatus::malformed);
    reject(replaced(deniedTrace, "2 0 2", "2 1 2"), fixture, TraceReplayStatus::malformed);
    reject(replaced(deniedTrace, "4 0 0 1", "4 0 0 2"), fixture, TraceReplayStatus::malformed);
    reject(replaced(deniedTrace, "4 0 0 1", "4 0 255 1"), fixture, TraceReplayStatus::malformed);
    reject(std::string(4097, '0'), fixture, TraceReplayStatus::malformed);
    std::string tooManyRecords = "isoduo-trace 1 0\n";
    for (std::size_t index = 0; index <= TestingTrace::capacity; ++index)
        tooManyRecords += std::to_string(index) + " 0 4 1 0 0 0\n";
    tooManyRecords += "end complete\n";
    reject(tooManyRecords, fixture, TraceReplayStatus::malformed);
    reject("isoduo-trace 1 3\n0 60001 9 9 0 0 0\nend complete\n", TraceFixtureKind::editor,
           TraceReplayStatus::malformed);
    reject("isoduo-trace 1 3\n0 0 9 9 6 0 0\nend complete\n", TraceFixtureKind::editor,
           TraceReplayStatus::unavailableInput);
    const auto result = replayTrace(deniedTrace, {fixture, settingsSteps}, [] { return TraceReplayDriver{}; });
    EXPECT_EQ(result.status, TraceReplayStatus::incompatibleSetup);
}

TEST(TraceReplay, TreatsUnknownAliasesAsUnavailableInput) {
    constexpr auto fixture = applicationTraceFixture(0);
    constexpr auto declared = applicationTraceToken(0);
    static_assert(applicationTraceToken(traceAliasCount) == TraceToken::unavailable);
    constexpr TraceReplayStep steps[]{{Event::checkpoint, declared}};
    const auto status = [&](std::string_view trace) {
        bool created = false;
        const auto result = replayTrace(trace, {fixture, steps}, [&]() -> TraceReplayDriver {
            created = true;
            return {};
        });
        EXPECT_EQ(created, result.status == TraceReplayStatus::incompatibleSetup);
        return result.status;
    };
    const auto journal = [](unsigned fixtureNumber, unsigned token) {
        return "isoduo-trace 1 " + std::to_string(fixtureNumber) + "\n0 0 4 " + std::to_string(token) +
               " 0 0 0\nend complete\n";
    };
    // The empty driver shows that a declared alias passes admission.
    EXPECT_EQ(status(journal(100, 100)), TraceReplayStatus::incompatibleSetup);
    for (const unsigned token : {10u, 99u, 101u, 163u, 164u})
        EXPECT_EQ(status(journal(100, token)), TraceReplayStatus::unavailableInput) << token;
    for (const unsigned other : {4u, 99u, 164u})
        EXPECT_EQ(status(journal(other, 100)), TraceReplayStatus::unavailableInput) << other;
    TestingTrace outOfRange(applicationTraceFixture(traceAliasCount));
    EXPECT_TRUE(outOfRange.encode().empty());
}


namespace {

constexpr TraceReplayStep editorSteps[]{
    {Event::click, Token::editor}, {Event::text, Token::committedText},
    {Event::keyDown, Token::pasteShortcut}, {Event::service, Token::clipboardText},
    {Event::result, Token::pasteShortcut}, {Event::advance, Token::clock},
    {Event::frame, Token::clock}, {Event::frameDelivered, Token::clock}, {Event::result, Token::clock}
};

constexpr std::string_view editorTrace =
    "isoduo-trace 1 3\n"
    "0 0 5 5 0 1 0\n"
    "1 0 6 6 0 0 0\n"
    "2 0 7 7 0 0 0\n"
    "3 0 3 8 0 0 0\n"
    "4 0 0 7 0 0 0\n"
    "5 16 9 9 0 0 0\n"
    "6 16 10 9 0 0 0\n"
    "7 16 11 9 0 0 0\n"
    "8 16 0 9 0 0 0\n"
    "end complete\n";

struct EditorScenario {
    struct Paste final : Clipboard {
        explicit Paste(EditorScenario& scenario) : owner(scenario) {}
        bool writeText(std::u16string_view) override { return false; }
        Query<std::u16string> readText() override {
            ++owner.reads;
            const auto response = owner.replay->service(Token::clipboardText, owner.tick);
            if (response != Status::ok) return {Status::notSupported, {}, {}};
            return {Status::ok, {}, u"\u8CBC\u4E0A"};
        }
        EditorScenario& owner;
    };

    FixedMeasure measure;
    std::u16string value;
    std::chrono::milliseconds tick{0};
    std::vector<std::chrono::milliseconds> frames;
    int writes = 0;
    int reads = 0;
    TraceReplayContext* replay = nullptr;
    std::unique_ptr<TestingSession> session;

    bool attach(bool requestFrame = true) {
        auto created = TestingSession::createWithClipboard(std::make_unique<Paste>(*this));
        if (!created) return false;
        session = std::move(*created.get());
        auto& ui = **session->ui().get();
        auto field = ui.addTextField({.id = "editor"});
        auto area = ui.addDrawingArea({.id = "clock"});
        if (!field || !area) return false;
        if (!field.get()->connectSource({[this] { return value; }, [](std::function<void()>) { return [] {}; }}) ||
            !field.get()->connectImmediate([this](const Change<TextFieldHandle>& change) {
                ++writes;
                value = change.value;
                return Result{};
            })) return false;
        if (!session->setPointerPage(webAppearance(), measure, [field = *field.get(), area = *area.get()] {
            return layout::column({layout::component(field), layout::drawingArea(area, 20)});
        }, 320, 240)) return false;
        return area.get()->onFrame([this](const FrameInfo& info) {
            const auto delivered = std::chrono::duration_cast<std::chrono::milliseconds>(info.time.time_since_epoch());
            frames.push_back(delivered);
            replay->observe({{Event::frameDelivered, Token::clock}, delivered});
            return Result{};
        }) && (!requestFrame || area.get()->requestFrame());
    }

    void drive(TraceReplayStep step, std::chrono::milliseconds time, TraceReplayContext& context) {
        switch (step.event) {
        case Event::click: {
            const auto node = session->node({"editor"});
            if (!node) {
                context.observe({step, tick, node.status});
                return;
            }
            const auto clicked = session->click(*node.get());
            context.observe({step, tick, clicked.result.status,
                             clicked.hit == node.get()->ref, clicked.captured});
            return;
        }
        case Event::text:
            context.observe({step, tick, session->textInput(u"A").status});
            return;
        case Event::keyDown: {
            replay = &context;
            const auto result = session->keyDown({Key::other, false, true, false, u'V'});
            replay = nullptr;
            context.observe({{Event::result, step.token}, tick, result.status});
            return;
        }
        case Event::advance: {
            const auto advance = session->advanceTime(time - tick);
            if (advance) tick = time;
            context.observe({step, tick, advance.status});
            return;
        }
        case Event::frame: {
            replay = &context;
            const auto result = session->runFrame();
            replay = nullptr;
            context.observe({{Event::result, step.token}, tick, result.status});
            return;
        }
        default:
            ADD_FAILURE() << "Unexpected editor command";
        }
    }
};

TraceReplayResult runEditor(std::string_view trace, std::shared_ptr<EditorScenario>& scenario,
                            bool requestFrame = true) {
    return replayTrace(trace, {TraceFixtureKind::editor, editorSteps}, [&]() -> TraceReplayDriver {
        scenario = std::make_shared<EditorScenario>();
        if (!scenario->attach(requestFrame)) return {};
        return [owner = scenario](auto step, auto time, auto& context) { owner->drive(step, time, context); };
    });
}

} // namespace

TEST(TraceReplay, ReplaysRoutedInputClipboardAndFrameTime) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::shared_ptr<EditorScenario> scenario;
        const auto result = runEditor(editorTrace, scenario);
        ASSERT_EQ(result.status, TraceReplayStatus::matched) << result.sequence;
        EXPECT_EQ(result.sequence, 9u);
        ASSERT_TRUE(scenario);
        EXPECT_EQ(scenario->writes, 2);
        EXPECT_EQ(scenario->reads, 1);
        EXPECT_TRUE(scenario->value == u"A\u8CBC\u4E0A");
        EXPECT_EQ(scenario->frames, std::vector{16ms});
        auto editor = scenario->session->node({"editor"});
        ASSERT_TRUE(editor);
        EXPECT_TRUE(editor.get()->focused);
    }
}

TEST(TraceReplay, ReportsMissingFrameDeliveryBeforeTheFrameResult) {
    std::shared_ptr<EditorScenario> scenario;
    const auto result = runEditor(editorTrace, scenario, false);
    ASSERT_EQ(result.status, TraceReplayStatus::diverged);
    EXPECT_EQ(result.sequence, 7u);
    ASSERT_TRUE(result.expected && result.actual);
    EXPECT_EQ(result.expected->step.event, Event::frameDelivered);
    EXPECT_EQ(result.expected->tick, 16ms);
    EXPECT_EQ(result.actual->step.event, Event::result);
}

TEST(TraceReplay, StopsBeforeTypingWhenThePointerHitDiffers) {
    std::shared_ptr<EditorScenario> scenario;
    const auto changed = replaced(editorTrace, "0 0 5 5 0 1 0", "0 0 5 5 0 0 0");
    const auto result = runEditor(changed, scenario);
    ASSERT_EQ(result.status, TraceReplayStatus::diverged);
    EXPECT_EQ(result.sequence, 0u);
    ASSERT_TRUE(result.expected && result.actual);
    EXPECT_EQ(result.expected->step.token, Token::editor);
    EXPECT_EQ(result.actual->step.token, Token::editor);
    EXPECT_FALSE(result.expected->first);
    EXPECT_TRUE(result.actual->first);
    ASSERT_TRUE(scenario);
    EXPECT_EQ(scenario->writes, 0);
    EXPECT_EQ(scenario->reads, 0);
    EXPECT_TRUE(scenario->frames.empty());
}

TEST(TraceReplay, ReproductionNeedsAValidTraceFile) {
    using settingsReplay::reproduce;
    const auto file = std::filesystem::temp_directory_path() /
        ("isoduo-reproduce-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto reproduceText = [&](std::string_view text) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        return reproduce(file.string());
    };
    EXPECT_EQ(reproduce({}), "No trace file was given");
    EXPECT_NE(reproduce(file.string()).find("Unable to open"), std::string::npos);
    EXPECT_NE(reproduceText("").find("malformed"), std::string::npos);
    EXPECT_NE(reproduceText("testing_trace short\n").find("run marker"), std::string::npos);
    EXPECT_NE(reproduceText(replaced(deniedTrace, "5 0 4 1 0 1 1", "5 0 4 1 0 0 1")).find("diverged"),
              std::string::npos);
    EXPECT_EQ(reproduceText(deniedTrace), "");
    EXPECT_EQ(reproduceText("testing_trace " + std::string(64, 'a') + "\n" + std::string(deniedTrace)), "");
    std::filesystem::remove(file);
}
