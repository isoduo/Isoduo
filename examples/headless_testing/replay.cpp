// Records a sign-up form, replays it in a fresh UI and shows where a changed build first differs.
#include <isoduo/testing.hpp>
#include <cstdio>
#include <memory>

namespace {
using namespace isoduo;

// The application's aliases. Only these numbers reach the trace.
constexpr auto signUpForm = applicationTraceFixture(0);
constexpr auto emailField = applicationTraceToken(0);
constexpr auto submitButton = applicationTraceToken(1);
constexpr auto accountService = applicationTraceToken(2);

constexpr TraceReplayStep steps[]{
    {TraceEventKind::setValue, emailField}, {TraceEventKind::result, emailField},
    {TraceEventKind::invoke, submitButton}, {TraceEventKind::service, accountService},
    {TraceEventKind::result, submitButton}, {TraceEventKind::checkpoint, submitButton}
};
constexpr TraceReplayStep commands[]{steps[0], steps[2], steps[5]};

struct SignUp {
    std::unique_ptr<TestingSession> session;
    std::u16string email;
    bool registered = false;
    // The substitute for the account service. A recording or a replay supplies the answer.
    std::function<Status()> createAccount;

    // keepResult false stands for a later build that forgets to remember the registration.
    bool build(bool keepResult = true) {
        auto created = TestingSession::create();
        if (!created) return false;
        session = std::move(*created.get());
        auto& ui = **session->ui().get();
        auto field = ui.addTextField({.id = "email", .label = u"Email"});
        auto button = ui.addButton({.id = "submit", .label = u"Sign up"});
        return field && button &&
            field.get()->connectSource({[this] { return email; }, [](std::function<void()>) { return [] {}; }}) &&
            field.get()->connectImmediate([this](const Change<TextFieldHandle>& change) {
                email = change.value;
                return Result{};
            }) &&
            button.get()->bind([this, keepResult] {
                const auto status = createAccount();
                if (status == Status::ok && keepResult) registered = true;
                return Result{status, {}};
            });
    }

    // Runs one command through the public testing calls and describes what happened.
    TraceReplayObservation run(TraceReplayStep step) {
        using std::chrono::milliseconds;
        if (step.event == TraceEventKind::checkpoint)
            return {step, milliseconds{0}, Status::ok, registered};
        const bool edit = step.event == TraceEventKind::setValue;
        const auto node = session->node({edit ? "email" : "submit"});
        auto status = node.status;
        if (node)
            status = edit ? session->perform(*node.get(), Verb::setValue,
                                             std::u16string(u"person@example.invalid")).status
                          : session->perform(*node.get(), Verb::invoke).status;
        return {{TraceEventKind::result, step.token}, milliseconds{0}, status};
    }
};

std::string record() {
    TestingTrace trace(signUpForm);
    SignUp app;
    app.createAccount = [&trace] {
        trace.record(TraceEventKind::service, accountService);
        return Status::ok;
    };
    if (!app.build()) return {};
    for (const auto command : commands) {
        // A request is written before the call, so that its service calls follow it.
        if (command.event != TraceEventKind::checkpoint) trace.record(command.event, command.token);
        const auto seen = app.run(command);
        trace.record(seen.step.event, seen.step.token, seen.status, seen.first, seen.second);
    }
    return trace.encode();
}

TraceReplayResult replay(std::string_view trace, bool keepResult) {
    return replayTrace(trace, {signUpForm, steps}, [keepResult]() -> TraceReplayDriver {
        auto app = std::make_shared<SignUp>();
        if (!app->build(keepResult)) return {};
        return [app](TraceReplayStep step, std::chrono::milliseconds tick, TraceReplayContext& context) {
            app->createAccount = [&context, tick] {
                return context.service(accountService, tick).value_or(Status::failed);
            };
            context.observe(app->run(step));
        };
    });
}

int fail(const char* message) {
    std::fprintf(stderr, "%s\n", message);
    return 1;
}
}

int main() {
    const auto trace = record();
    if (trace !=
        "isoduo-trace 1 100\n"
        "0 0 1 100 0 0 0\n"
        "1 0 0 100 0 0 0\n"
        "2 0 2 101 0 0 0\n"
        "3 0 3 102 0 0 0\n"
        "4 0 0 101 0 0 0\n"
        "5 0 4 101 0 1 0\n"
        "end complete\n") return fail("The trace holds other than numeric aliases and results");
    const auto same = replay(trace, true);
    if (same.status != TraceReplayStatus::matched || same.sequence != 6) return fail("Replay did not match");
    const auto changed = replay(trace, false);
    if (changed.status != TraceReplayStatus::diverged || changed.sequence != 5 || !changed.expected ||
        !changed.actual || !changed.expected->first || changed.actual->first)
        return fail("Replay did not report the lost registration");
}
