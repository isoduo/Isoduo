#include <isoduo/testing.hpp>
#include "settings_demo.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>

using namespace isoduo;

namespace {
// Fails one allocation after this many succeed. A negative count is disarmed.
long allocationsUntilFailure = -1;
}

void* operator new(std::size_t size) {
    if (allocationsUntilFailure >= 0 && allocationsUntilFailure-- == 0) throw std::bad_alloc();
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {

void check(bool passed, const char* message) {
    if (passed) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

struct Outcome {
    Status edit, save;
    int writes, dirtyCallbacks;
    bool dirty, dialog, blocked, focus;
    bool operator==(const Outcome&) const = default;
};

Outcome settings(TestingTrace* trace, bool deny, bool blank) {
    settingsDemo::Demo demo;
    auto attached = TestingSession::borrow(demo.ui);
    check(bool(attached), "Borrow the settings UI");
    auto& session = **attached.get();
    int writes = 0;
    int dirtyCallbacks = 0;
    demo.onDirtyChanged([&](bool) { ++dirtyCallbacks; });
    demo.onSave([&](const auto& document) {
        ++writes;
        check(document.name == u"TRACE_PRIVATE_DRAFT", "Save receives the edited draft");
        if (trace) trace->record(TraceEventKind::service, TraceToken::save,
                                deny ? Status::invalidValue : Status::ok);
        return deny ? std::u16string(u"TRACE_PRIVATE_DENIAL") : std::u16string{};
    }, u"TRACE_PRIVATE_PATH");

    auto field = session.node({"general.name"});
    check(bool(field), "Resolve display name");
    const auto draft = blank ? TraceToken::blank : TraceToken::syntheticDraft;
    if (trace) trace->record(TraceEventKind::setValue, draft);
    const auto edit = session.perform(*field.get(), Verb::setValue,
                                      std::u16string(blank ? u" " : u"TRACE_PRIVATE_DRAFT"));
    if (trace) trace->record(TraceEventKind::result, draft, edit.status);
    auto save = session.node({"app.save"});
    check(bool(save), "Resolve Save");
    if (trace) trace->record(TraceEventKind::invoke, TraceToken::save);
    const auto result = session.perform(*save.get(), Verb::invoke);
    if (trace) trace->record(TraceEventKind::result, TraceToken::save, result.status);

    auto dialog = session.node({"app.error_dialog"});
    auto focus = session.node({blank ? "general.name" : "app.error_dialog.ok"});
    save = session.node({"app.save"});
    check(dialog && focus && save, "Query settings checkpoints");
    const Outcome observed{edit.status, result.status, writes, dirtyCallbacks, demo.isDirty(), !dialog.get()->hidden,
                           save.get()->blockedByModal, focus.get()->focused};
    if (trace) {
        trace->record(TraceEventKind::checkpoint, TraceToken::save, Status::ok, observed.dirty, observed.blocked);
        trace->record(TraceEventKind::checkpoint, TraceToken::dialog, Status::ok, observed.dialog, observed.focus);
    }
    return observed;
}

void publish(const TestingTrace& trace) {
    const char* destination = std::getenv("ISODUO_TEST_TRACE_PATH");
    const char* token = std::getenv("ISODUO_TEST_TRACE_TOKEN");
    if (!destination || !token) return;
    const std::string_view identity(token);
    if (identity.size() != 64 || identity.find_first_not_of("0123456789abcdef") != identity.npos) return;
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    output << "testing_trace " << identity << '\n' << trace.encode();
    output.close();
    if (output) std::printf("isoduo-trace testing_trace %s\n", token);
}

void encodeReportsAllocationFailure() {
    TestingTrace full(TraceFixtureKind::settingsDenied);
    for (std::size_t index = 0; index < TestingTrace::capacity; ++index)
        full.record(TraceEventKind::text, TraceToken::unavailable);
    const std::string expected = full.encode();
    int failures = 0;
    for (long allowed = 0; ; ++allowed) {
        allocationsUntilFailure = allowed;
        const std::string encoded = full.encode();
        const bool injected = allocationsUntilFailure < 0;
        allocationsUntilFailure = -1;
        if (!injected) {
            check(encoded == expected, "An undisturbed encoding is complete");
            break;
        }
        check(encoded.empty() || encoded == expected, "A failed allocation never truncates the trace");
        if (encoded.empty()) ++failures;
    }
    check(failures > 0, "Allocation failure is reported as an empty string");
    check(TestingTrace(TraceFixtureKind::editor).encode() == "isoduo-trace 1 3\nend complete\n",
          "A trace without events is not empty");
}
}

int main() {
    encodeReportsAllocationFailure();
    TestingTrace denied(TraceFixtureKind::settingsDenied);
    const Outcome denial{Status::ok, Status::invalidValue, 1, 2, true, true, true, true};
    const auto uncaptured = settings(nullptr, true, false);
    const auto captured = settings(&denied, true, false);
    publish(denied);
    check(uncaptured == denial && captured == denial,
          "Denied save calls the service once, keeps changes and focuses the error dialog");
    check(denied.encode() ==
          "isoduo-trace 1 0\n"
          "0 0 1 2 0 0 0\n"
          "1 0 0 2 0 0 0\n"
          "2 0 2 1 0 0 0\n"
          "3 0 3 1 6 0 0\n"
          "4 0 0 1 6 0 0\n"
          "5 0 4 1 0 1 1\n"
          "6 0 4 4 0 1 1\n"
          "end complete\n", "Trace preserves safe ordered settings observations");

    TestingTrace accepted(TraceFixtureKind::settingsAccepted);
    const Outcome success{Status::ok, Status::ok, 1, 3, false, false, false, false};
    check(settings(nullptr, false, false) == success && settings(&accepted, false, false) == success,
          "Successful save calls the service once and clears changes");
    TestingTrace invalid(TraceFixtureKind::settingsBlank);
    const Outcome blank{Status::ok, Status::invalidValue, 0, 2, true, false, false, true};
    check(settings(nullptr, true, true) == blank && settings(&invalid, true, true) == blank,
          "Blank name focuses the field and skips the save service");

    TestingTrace bounded(TraceFixtureKind::settingsDenied);
    for (std::size_t index = 0; index < TestingTrace::capacity; ++index)
        bounded.record(TraceEventKind::text, TraceToken::unavailable);
    check(bounded.encode().ends_with("63 0 6 0 0 0 0\nend complete\n"), "Capture exactly the event limit");
    bounded.record(TraceEventKind::invoke, TraceToken::save);
    check(bounded.encode().ends_with("63 0 6 0 0 0 0\nend incomplete\n"), "Overflow preserves the prefix");
    TestingTrace timed(TraceFixtureKind::editor);
    timed.advance(std::chrono::milliseconds(-1), Status::invalidValue);
    timed.advance(TestingTrace::maxTime, Status::ok);
    timed.advance(std::chrono::milliseconds(1), Status::ok);
    check(timed.encode() == "isoduo-trace 1 3\n0 0 9 9 6 0 0\n1 60000 9 9 0 0 0\nend incomplete\n",
          "Only successful bounded advances change trace time");
}
