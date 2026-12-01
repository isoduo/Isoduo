// Desktop::post through the public desktop interface: work from another thread runs once, in order, on the
// desktop thread inside run(), wakes an idle host, and is refused once the host has closed. On Linux run it
// in a native session (it opens a window); on Windows it is a CTest.
#include "isoduo/desktop.hpp"
#include "check.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace isoduo;
using test::check;

namespace {
void postedWorkRunsOnTheDesktopThread() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto label = ui.addLabel({.id = "status", .value = u"Waiting for posted work"}).value.value();
    DesktopConfig config{.title = u"Isoduo post verification", .width = 320, .height = 200};
    auto tabs = ui.addTabs({.id = "pages"}, {{{"first"}, u"First", true, {}},
        {{"second"}, u"Second", true, {}}}).value.value();
    auto field = ui.addTextField({.id = "field"}).value.value();
    field.connectSource({[] { return std::u16string{}; }, test::ignoreNotifications});
    field.connectConfirmed([](const auto&) { return Result{}; });
    auto page = [&] { return layout::column({layout::component(label), layout::component(tabs), layout::component(field)}); };
    auto created = Desktop::create(ui, webAppearance(), page, scroll, config);
    check(created.desktop != nullptr, "Open the native window");
    auto refused = Desktop::create(ui, webAppearance(), page, scroll, config);
    check(refused.status == Status::busy && !refused.failure && !refused.desktop, "Second desktop is busy");
    auto run = runDesktop(ui, webAppearance(), page, scroll, config);
    check(run.status == Status::busy && !run.startup && !run.failure, "Second run is busy");
    auto& desktop = *created.desktop;
    check(bool(tabs.activate({"second"})) && bool(field.setValue(u"keep")) && bool(field.focus()),
          "Prepare page, value and focus before switching hosts");
    const auto owner = std::this_thread::get_id();
    std::vector<int> order;
    bool ranOnOwner = true;
    // Queued before run() starts: it waits for the loop.
    check(bool(desktop.post([&] { order.push_back(0); ranOnOwner = ranOnOwner && std::this_thread::get_id() == owner; })),
          "Work posted before run is accepted");
    check(desktop.post({}).status == Status::invalidValue, "Empty work is rejected");
    std::atomic<bool> stop{false}, accepted{true};
    // The worker waits until the host is idle in its native wait, so only the post can wake it.
    std::thread worker([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        for (int i = 1; i <= 3; ++i) {
            const auto posted = desktop.post([&, i] {
                order.push_back(i);
                ranOnOwner = ranOnOwner && std::this_thread::get_id() == owner;
                if (i == 3) desktop.close();
            });
            if (!posted) accepted = false;
        }
    });
    // A watchdog fails the test instead of hanging when a post does not wake the host.
    std::thread watchdog([&] {
        for (int i = 0; i < 200 && !stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!stop) {
            std::cerr << "FAIL posted work did not wake the idle desktop within 10 s\n";
            std::_Exit(1);
        }
    });
    const auto result = desktop.run();
    stop = true;
    worker.join();
    watchdog.join();
    check(accepted, "Work posted from another thread is accepted");
    check(result.status == Status::ok, "Posted close ends run");
    check(order == std::vector<int>{0, 1, 2, 3}, "Posted work runs once each, in the order posted");
    auto replacement = Desktop::create(ui, webAppearance(), page, scroll, config);
    check(replacement.desktop && field.draft().value == u"keep" && test::requireValue(field.describe()).focused &&
          tabs.active().value == OptionValue{"second"}, "Replacement preserves the value, focus and active page");
    check(ranOnOwner, "Posted work runs on the desktop thread");
    auto token = std::make_shared<int>(0);
    std::weak_ptr<int> watch = token;
    bool ranLate = false;
    check(desktop.post([&ranLate, token = std::move(token)] { ranLate = true; }).status == Status::notFound,
          "A closed host refuses work");
    check(watch.expired() && !ranLate, "Refused work is destroyed without running");
}

void unrunWorkIsDiscardedWithTheHost() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    DesktopConfig config{.title = u"Isoduo post discard", .width = 320, .height = 200};
    auto created = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(created.desktop != nullptr, "Open the native window");
    auto token = std::make_shared<int>(0);
    std::weak_ptr<int> watch = token;
    bool ran = false;
    check(bool(created.desktop->post([&ran, token = std::move(token)] { ran = true; })), "Queue work that never runs");
    created.desktop.reset();
    auto next = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(bool(next.desktop), "Destroying an unrun host releases the Ui");
    check(watch.expired() && !ran, "Destroying the host destroys queued work without running it");
}

// Failure reporting spec #206, case 2-6.
void throwingDiagnosticReceiverIsDisabled() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto presentation = ui.presentation();
    presentation.fontFamily = u"Isoduo missing font for case 2-6";
    check(bool(ui.setPresentation(presentation)), "Request a missing font for the first diagnostic");
    check(bool(ui.addLabel({.id = "status"})), "Create the component used to trigger later diagnostics");
    ScrollState scroll;
    int calls = 0;
    DesktopConfig config;
    config.onDiagnostic = [&](const RenderDiagnostic&) {
        ++calls;
        throw std::runtime_error("diagnostic receiver failed");
    };
    auto created = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(created.desktop != nullptr, "Open the native window");
    auto& desktop = *created.desktop;
    int callsBeforeRejection = 0;
    Status rejection = Status::ok;
    Status addition = Status::failed;
    check(bool(desktop.post([&] {
        callsBeforeRejection = calls;
        rejection = ui.addLabel({.id = "status"}).status;
        addition = ui.addLabel({.id = "next"}).status;
        desktop.close();
    })), "Post work to verify the UI after the receiver throws");
    check(desktop.run().status == Status::ok && !ui.stopReason(), "The desktop closes normally after the exception");
    check(rejection == Status::invalidValue && addition == Status::ok, "The UI still handles rejected and valid work");
    check(callsBeforeRejection == 1 && calls == 1, "Only the first diagnostic reaches the throwing receiver");
}

// Failure reporting spec #206, case 2-7.
void diagnosticReceiverDoesNotReceiveItsOwnDiagnostics() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    check(bool(ui.addLabel({.id = "status"})), "Create the component used to trigger usage diagnostics");
    ScrollState scroll;
    int usageCalls = 0;
    int fontCalls = 0;
    Status nestedRejection = Status::ok;
    Status fontChange = Status::failed;
    DesktopConfig config;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind == DiagnosticKind::usageError && ++usageCalls == 1) {
            nestedRejection = ui.addLabel({.id = "status"}).status;
            auto presentation = ui.presentation();
            presentation.fontFamily = u"Isoduo missing font for case 2-7";
            fontChange = ui.setPresentation(presentation).status;
        }
        if (event.code == "font.family_unavailable") ++fontCalls;
    };
    auto created = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(created.desktop != nullptr, "Open the native window");
    auto& desktop = *created.desktop;
    Status outerRejection = Status::ok;
    check(bool(desktop.post([&] {
        outerRejection = ui.addLabel({.id = "status"}).status;
        desktop.close();
    })), "Trigger the first diagnostic and close after pending delivery");
    check(desktop.run().status == Status::ok && !ui.stopReason(), "The desktop closes normally");
    check(outerRejection == Status::invalidValue && nestedRejection == Status::invalidValue &&
          ui.diagnostics().size() == 2, "Both rejected operations are recorded by the core");
    check(fontChange == Status::ok, "The receiver requested a different, missing font");
    check(usageCalls == 1, "The receiver never receives its nested usage diagnostic");
    check(fontCalls == 0, "The receiver never receives the font diagnostic it generated");
}
}

int main() {
    const test::Case cases[] = {
        {"posted work runs on the desktop thread", postedWorkRunsOnTheDesktopThread},
        {"unrun work is discarded with the host", unrunWorkIsDiscardedWithTheHost},
        {"a throwing diagnostic receiver is disabled", throwingDiagnosticReceiverIsDisabled},
        {"a receiver does not receive its own diagnostics", diagnosticReceiverDoesNotReceiveItsOwnDiagnostics},
    };
    return test::run("desktop post", cases);
}
