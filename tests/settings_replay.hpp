// The Settings Demo replay recipe, shared by the trace suites and the reproduction program.
#pragma once
#include <isoduo/testing.hpp>
#include "settings_demo.hpp"
#include <array>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace settingsReplay {
using namespace isoduo;
using namespace std::chrono_literals;

inline constexpr TraceReplayStep steps[]{
    {TraceEventKind::setValue, TraceToken::syntheticDraft}, {TraceEventKind::result, TraceToken::syntheticDraft},
    {TraceEventKind::invoke, TraceToken::save}, {TraceEventKind::service, TraceToken::save},
    {TraceEventKind::result, TraceToken::save}, {TraceEventKind::checkpoint, TraceToken::save},
    {TraceEventKind::checkpoint, TraceToken::dialog}
};

// The journal of a denied save, as the recording suite captures it.
inline constexpr std::string_view deniedTrace =
    "isoduo-trace 1 0\n"
    "0 0 1 2 0 0 0\n"
    "1 0 0 2 0 0 0\n"
    "2 0 2 1 0 0 0\n"
    "3 0 3 1 6 0 0\n"
    "4 0 0 1 6 0 0\n"
    "5 0 4 1 0 1 1\n"
    "6 0 4 4 0 1 1\n"
    "end complete\n";

struct Scenario {
    settingsDemo::Demo demo;
    std::unique_ptr<TestingSession> session;
    TraceReplayContext* replay = nullptr;
    int saves = 0;
    int dirtyChanges = 0;
    int dialogReads = 0;
    bool receivedDraft = false;

    bool attach() {
        auto borrowed = TestingSession::borrow(demo.ui);
        if (!borrowed) return false;
        session = std::move(*borrowed.get());
        demo.onDirtyChanged([this](bool) { ++dirtyChanges; });
        demo.onSave([this](const auto& document) {
            ++saves;
            receivedDraft = document.name == u"TRACE_PRIVATE_DRAFT";
            const auto response = replay->service(TraceToken::save, 0ms);
            return response == Status::ok ? std::u16string{} : std::u16string(u"TRACE_PRIVATE_DENIAL");
        }, u"TRACE_PRIVATE_PATH");
        return true;
    }

    void drive(TraceReplayStep step, TraceReplayContext& context) {
        if (step.event == TraceEventKind::checkpoint) {
            if (step.token == TraceToken::save) {
                const auto save = session->node({"app.save"});
                context.observe({step, 0ms, save.status, demo.isDirty(), save && save.get()->blockedByModal});
            } else {
                ++dialogReads;
                const auto dialog = session->node({"app.error_dialog"});
                const auto ok = session->node({"app.error_dialog.ok"});
                context.observe({step, 0ms, dialog ? ok.status : dialog.status,
                                 dialog && !dialog.get()->hidden, ok && ok.get()->focused});
            }
            return;
        }
        const bool edit = step.event == TraceEventKind::setValue;
        const auto node = session->node({edit ? "general.name" : "app.save"});
        auto status = node.status;
        if (node) {
            replay = &context;
            status = edit ? session->perform(*node.get(), Verb::setValue, std::u16string(u"TRACE_PRIVATE_DRAFT")).status
                          : session->perform(*node.get(), Verb::invoke).status;
            replay = nullptr;
        }
        context.observe({{TraceEventKind::result, step.token}, 0ms, status});
    }
};

inline TraceReplayResult run(std::string_view trace, TraceFixtureKind fixture, std::shared_ptr<Scenario>& scenario) {
    return replayTrace(trace, {fixture, steps}, [&]() -> TraceReplayDriver {
        scenario = std::make_shared<Scenario>();
        if (!scenario->attach()) return {};
        return [owner = scenario](auto step, auto, auto& context) { owner->drive(step, context); };
    });
}

inline std::string describe(const std::optional<TraceReplayObservation>& observation) {
    if (!observation) return "absent";
    const auto& [step, tick, status, first, second] = *observation;
    std::ostringstream output;
    output << "event " << static_cast<unsigned>(step.event) << ", token " << static_cast<unsigned>(step.token)
           << ", tick " << tick.count() << ", status " << static_cast<unsigned>(status)
           << ", flags " << first << ' ' << second;
    return output.str();
}

inline const char* statusName(TraceReplayStatus status) {
    switch (status) {
    case TraceReplayStatus::matched: return "matched";
    case TraceReplayStatus::malformed: return "malformed";
    case TraceReplayStatus::unsupportedVersion: return "unsupportedVersion";
    case TraceReplayStatus::unavailableInput: return "unavailableInput";
    case TraceReplayStatus::incompatibleSetup: return "incompatibleSetup";
    case TraceReplayStatus::diverged: return "diverged";
    }
    return "unknown";
}

// Replays a downloaded denial sidecar. Returns an empty string when it reproduces and
// otherwise says why it does not. There is no built-in fallback trace.
inline std::string reproduce(const std::string& path) {
    if (path.empty()) return "No trace file was given";
    std::ifstream input(path, std::ios::binary);
    if (!input) return "Unable to open the trace: " + path;
    std::array<char, 4096 + 80> bytes{};
    input.read(bytes.data(), bytes.size());
    if (!input.eof()) return "The trace exceeds the replay size limit";
    std::string_view trace(bytes.data(), static_cast<std::size_t>(input.gcount()));
    constexpr std::string_view marker = "testing_trace ";
    if (trace.starts_with(marker)) {
        const auto newline = trace.find('\n');
        if (newline == trace.npos) return "The run marker line is incomplete";
        auto identity = trace.substr(marker.size(), newline - marker.size());
        if (identity.ends_with('\r')) identity.remove_suffix(1);
        if (identity.size() != 64 || identity.find_first_not_of("0123456789abcdef") != identity.npos)
            return "The run marker is not a 64-digit lowercase hex identity";
        trace.remove_prefix(newline + 1);
    }
    std::shared_ptr<Scenario> scenario;
    const auto result = run(trace, TraceFixtureKind::settingsDenied, scenario);
    if (result.status == TraceReplayStatus::matched) return {};
    return std::string("Replay reported ") + statusName(result.status) + " at sequence " +
           std::to_string(result.sequence) + ", expected " + describe(result.expected) +
           ", actual " + describe(result.actual);
}
}
