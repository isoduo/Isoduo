#include <isoduo/testing.hpp>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>
#include <stdexcept>
#include <utility>

namespace {
thread_local bool rejectAllocation = false;
thread_local bool allocationRejected = false;
}

void* operator new(std::size_t bytes) {
    if (std::exchange(rejectAllocation, false)) {
        allocationRejected = true;
        throw std::bad_alloc{};
    }
    if (auto* memory = std::malloc(bytes ? bytes : 1)) return memory;
    throw std::bad_alloc{};
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { ::operator delete(memory); }

namespace {
using isoduo::Status;
using isoduo::Ui;
using isoduo::TestingSession;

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
    });
    other.join();
    application.value.reset();
    check((*borrowed.get())->ui().status == Status::notFound, "A destroyed application UI must expire its borrow");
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

int main() {
    creationFailure();
    independentSessions();
    borrowedLifetimeAndThread();
    stoppedUi();
}
