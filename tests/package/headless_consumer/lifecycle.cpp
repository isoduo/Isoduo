#include <isoduo/testing.hpp>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
thread_local bool rejectAllocation = false;
thread_local bool allocationRejected = false;
thread_local std::size_t watchedAllocation = 0;
thread_local std::size_t watchedAllocations = 0;
}

void* operator new(std::size_t bytes) {
    if (watchedAllocation == bytes && watchedAllocation != 0) ++watchedAllocations;
    if (watchedAllocation == 0 || bytes == watchedAllocation) {
        if (std::exchange(rejectAllocation, false)) {
            allocationRejected = true;
            throw std::bad_alloc{};
        }
    }
    if (auto* memory = std::malloc(bytes ? bytes : 1)) return memory;
    throw std::bad_alloc{};
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { ::operator delete(memory); }

namespace {
using isoduo::Role;
using isoduo::Status;
using isoduo::TestingSession;
using isoduo::Ui;

void check(bool passed, const char* message) {
    if (passed) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

void creationFailure() {
    rejectAllocation = true;
    auto failed = TestingSession::create();
    check(allocationRejected && failed.status == Status::failed && !failed.value,
          "Allocation failure must leave no session");
    check(bool(TestingSession::create()), "Creation must recover after allocation failure");
}

void checkInternalStop(Ui& ui, Ui& other, std::string_view operation) {
    const auto reason = ui.stopReason();
    check(reason && reason->kind == isoduo::StopReasonKind::internalError &&
              reason->where.find(operation) != std::string::npos,
          "The allocation failure must stop the affected UI at the testing boundary");
    check(TestingSession::borrow(ui).status == Status::failed && ui.stopReason() == reason,
          "A later operation must preserve the first stop reason");
    check(!other.stopReason() && bool(other.addButton({.id = "still-live"})),
          "A testing failure must leave the other UI usable");
}

void borrowFailure() {
    auto application = Ui::create();
    auto other = Ui::create();
    check(application && other, "Create independent UIs for the borrow failure");
    auto& ui = **application.get();
    allocationRejected = false;
    rejectAllocation = true;
    auto failed = TestingSession::borrow(ui);
    check(allocationRejected && failed.status == Status::failed && !failed.value,
          "A failed borrow must return failed without a session");
    checkInternalStop(ui, **other.get(), "TestingSession::borrow");
}

void queryFailure(bool borrowed, bool single) {
    auto application = Ui::create();
    auto other = Ui::create();
    check(application && other, "Create independent UIs for the query failure");
    auto created = borrowed ? TestingSession::borrow(**application.get()) : TestingSession::create();
    check(bool(created), "Create the session under test");
    auto& session = **created.get();
    auto current = session.ui();
    check(bool(current), "Get the session UI");
    auto& ui = **current.get();
    check(bool(ui.addButton({.id = "first", .label = u"Save"})), "Add a matching button");
    if (single)
        check(bool(ui.addButton({.id = "second", .label = u"Save"})), "Add a second matching button");

    auto matches = session.findAll(Role::button, u"Save");
    check(matches && matches.get()->size() == (single ? 2u : 1u), "Find all matching buttons");
    check(session.findOne(Role::button, u"Missing").status == Status::notFound,
          "A missing button must return notFound");
    const auto ambiguous = single ? session.findOne(Role::button, u"Save") : isoduo::Query<isoduo::NodeSnapshot>{};
    if (single)
        check(ambiguous.status == Status::invalidValue && ambiguous.message == u"Multiple semantic nodes match",
              "An ambiguous query must retain its diagnostic");
    check(!ui.stopReason(), "Normal query results must leave the UI running");

    // Derive the allocation from the public result and check it is absent in the
    // control query, which traverses the same tree without producing that result.
    watchedAllocation = single ? (ambiguous.message.capacity() + 1) * sizeof(char16_t)
                               : matches.get()->capacity() * sizeof(isoduo::NodeSnapshot);
    watchedAllocations = 0;
    auto control = session.findAll(Role::button, single ? u"Save" : u"Missing");
    check(control && watchedAllocations == 0, "The control query must not request the target allocation");
    if (single)
        check(session.findOne(Role::button, u"Save").status == Status::invalidValue,
              "The observed query must remain ambiguous");
    else
        check(bool(session.findAll(Role::button, u"Save")), "The observed query must succeed");
    check(watchedAllocations == 1, "The result must account for exactly one matching allocation");

    allocationRejected = false;
    rejectAllocation = true;
    try {
        if (single) {
            auto failed = session.findOne(Role::button, u"Save");
            check(failed.status == Status::failed && !failed.value, "findOne must return failed without a node");
        } else {
            auto failed = session.findAll(Role::button, u"Save");
            check(failed.status == Status::failed && !failed.value, "findAll must return failed without matches");
        }
    } catch (const std::bad_alloc&) {
        check(false, "A query boundary must contain the allocation exception");
    }
    watchedAllocation = 0;
    check(allocationRejected, "The query must reach the target allocation");
    checkInternalStop(ui, **other.get(), single ? "TestingSession::findOne" : "TestingSession::findAll");
}

void independentSessions() {
    auto first = TestingSession::create();
    auto second = TestingSession::create();
    check(first && second, "Create two headless sessions");
    auto firstUi = (*first.get())->ui();
    auto secondUi = (*second.get())->ui();
    check(firstUi && secondUi, "Access both headless environments");
    isoduo::ComponentConfig buttonConfig;
    buttonConfig.id = "button";
    auto firstButton = (*firstUi.get())->addButton(buttonConfig);
    auto secondButton = (*secondUi.get())->addButton(std::move(buttonConfig));
    check(firstButton && secondButton, "Independent environments accept the same component ID");
    first.value.reset();
    check(bool(secondButton.get()->describe()), "Destroying one session must leave the other usable");
}

void borrowedLifetimeAndThread() {
    auto application = Ui::create();
    check(bool(application), "Create application environment");
    auto& ui = **application.get();
    auto borrowed = TestingSession::borrow(ui);
    check(bool(borrowed), "Borrow the application environment on its UI thread");
    std::jthread other([&] {
        check(TestingSession::borrow(ui).status == Status::wrongThread, "A foreign thread cannot borrow the application UI");
        check((*borrowed.get())->ui().status == Status::wrongThread, "A foreign thread cannot access the session UI");
        check((*borrowed.get())->findAll().status == Status::wrongThread &&
                  (*borrowed.get())->findOne().status == Status::wrongThread,
              "A foreign thread cannot query the session UI");
    });
    other.join();
    check(!ui.stopReason(), "Foreign-thread rejections must leave the application UI running");
    application.value.reset();
    check((*borrowed.get())->ui().status == Status::notFound, "A destroyed application UI must expire its borrow");
    check((*borrowed.get())->findAll().status == Status::notFound &&
              (*borrowed.get())->findOne().status == Status::notFound,
          "Queries must reject an expired borrow");
}

void stoppedUi() {
    std::function<void()> changed;
    bool failRead = false;
    auto application = Ui::create();
    check(bool(application), "Create UI for stopped-session case");
    auto& ui = **application.get();
    auto borrowed = TestingSession::borrow(ui);
    isoduo::ComponentConfig textConfig;
    textConfig.id = "text";
    auto text = ui.addTextField(std::move(textConfig));
    check(borrowed && text, "Borrow running UI and add source field");
    isoduo::Source<std::u16string> source;
    source.read = [&] {
        if (failRead) throw std::runtime_error("source failed");
        return std::u16string(u"ready");
    };
    source.subscribe = [&](std::function<void()> callback) -> std::function<void()> {
        changed = std::move(callback);
        return [] {};
    };
    check(bool(text.get()->connectSource(std::move(source))) && changed,
          "Install a public source and capture its notification");
    failRead = true;
    changed();
    check(bool(ui.stopReason()), "The failed source read must stop the environment");
    check((*borrowed.get())->ui().status == Status::failed && TestingSession::borrow(ui).status == Status::failed,
          "Existing and new borrows must reject a stopped UI");
}
}

int main(int argc, char** argv) {
    if (argc == 2) {
        const std::string_view scenario = argv[1];
        if (scenario == "borrow") borrowFailure();
        else if (scenario == "all-owned") queryFailure(false, false);
        else if (scenario == "all-borrowed") queryFailure(true, false);
        else if (scenario == "one-owned") queryFailure(false, true);
        else if (scenario == "one-borrowed") queryFailure(true, true);
        else check(false, "Unknown failure scenario");
        return 0;
    }
    creationFailure();
    independentSessions();
    borrowedLifetimeAndThread();
    stoppedUi();
}
