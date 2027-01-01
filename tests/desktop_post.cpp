#include <gtest/gtest.h>
// Desktop::post through the public desktop interface: work from another thread runs once, in order, on the
// desktop thread inside run(), wakes an idle host, and is refused once the host has closed. On Linux run it
// in a native session (it opens a window); on Windows it is a CTest.
#include "isoduo/desktop.hpp"
#include "check.hpp"
#include "fake_measure.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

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

void hostedLineSpacingRejection() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto caption = test::requireValue(ui.addLabel({.id = "caption", .lineSpacing = 1.5}));
    int changes = 0;
    check(bool(ui.onChange([&] { ++changes; })), "Observe UI changes");
    ScrollState scroll;
    std::vector<RenderDiagnostic> received;
    DesktopConfig config;
    config.onDiagnostic = [&](const auto& event) {
        if (event.kind == DiagnosticKind::usageError) received.push_back(event);
    };
    auto created = Desktop::create(ui, webAppearance(), [&] { return layout::component(caption); }, scroll, config);
    check(bool(created.desktop), "Open a native window with a label");
    const auto before = ui.diagnostics().size();
    check(caption.setLineSpacing(0.9).status == Status::invalidValue, "Reject invalid spacing on a hosted label");
    check(test::requireValue(caption.lineSpacing()) == 1.5 && changes == 0, "Keep the layout setting without notifying");
    check(received.size() == 1 && received[0].uiEnvironment == &ui && received[0].componentId == "caption" &&
          received[0].operationId == "setLineSpacing" && ui.diagnostics().size() == before + 1,
          "Record and deliver one usage diagnostic for the rejected label operation");
}

void invalidTitleRejection() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ScrollState scroll;
    std::vector<RenderDiagnostic> received;
    DesktopConfig config{.title = u"Original title"};
    config.onDiagnostic = [&](const auto& event) {
        if (event.kind == DiagnosticKind::usageError) received.push_back(event);
    };
    auto created = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(bool(created.desktop), "Open a native window with a title");
    auto& desktop = *created.desktop;
    auto native = desktop.nativeWindow();
    const auto before = ui.diagnostics().size();
    Status wrongThread = Status::ok;
    std::thread worker([&] { wrongThread = desktop.setTitle(u"Bad\nTitle").status; });
    worker.join();
    check(wrongThread == Status::wrongThread && received.empty() && ui.diagnostics().size() == before,
          "Thread affinity takes precedence over title validation");
    check(desktop.setTitle(u"Bad\nTitle").status == Status::invalidValue, "Reject a multiline title");
    check(desktop.nativeWindow() == native, "Keep the original native window");
#ifdef _WIN32
    wchar_t title[32]{};
    GetWindowTextW(static_cast<HWND>(native), title, 32);
    check(std::wstring_view(title) == L"Original title", "Keep the original native title");
#endif
    check(received.size() == 1 && received[0].uiEnvironment == &ui &&
          received[0].operationId == "Desktop::setTitle" && ui.diagnostics().size() == before + 1,
          "Record and deliver one usage diagnostic for the title");
    check(bool(desktop.post([&] { desktop.close(); })) && desktop.run().status == Status::ok, "Close the desktop");
#ifdef __linux__
    constexpr auto closedTitle = Status::notFound;
#else
    constexpr auto closedTitle = Status::invalidValue;
#endif
    check(desktop.setTitle(u"Bad\nTitle").status == closedTitle && received.size() == 1,
          "Keep native closed-title status and leave the former receiver detached");
}

void emptyOwnerPostRejection() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ScrollState scroll;
    std::vector<RenderDiagnostic> received;
    Desktop* desktop = nullptr;
    Status nestedPost = Status::failed;
    DesktopConfig config;
    config.onDiagnostic = [&](const auto& event) {
        if (event.kind != DiagnosticKind::usageError) return;
        received.push_back(event);
        nestedPost = desktop->post([] {}).status;
    };
    auto created = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(bool(created.desktop), "Open a native window");
    desktop = created.desktop.get();
    const auto before = ui.diagnostics().size();
    check(created.desktop->post({}).status == Status::invalidValue, "Reject empty work on the owner thread");
    check(received.size() == 1 && received[0].uiEnvironment == &ui &&
          received[0].operationId == "Desktop::post" && ui.diagnostics().size() == before + 1,
          "Record and deliver one usage diagnostic for the empty post");
    check(nestedPost == Status::ok, "A diagnostic receiver can post work without the post lock");
}

void drawingUsageDiagnosticDeliveryFollowsTheDraw() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    auto area = test::requireValue(ui.addDrawingArea({.id = "plot", .label = u"Plot"}));
    auto field = test::requireValue(ui.addTextField({.id = "field", .label = u"Field"}));
    auto node = layout::drawingArea(area, 20);
    ScrollState scroll;
    bool drawing = false;
    bool receiverEnteredDuringDraw = false;
    std::vector<RenderDiagnostic> received;
    DesktopConfig config;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind != DiagnosticKind::usageError) return;
        receiverEnteredDuringDraw |= drawing;
        received.push_back(event);
    };
    auto created = Desktop::create(ui, webAppearance(), [&] { return node; }, scroll, config);
    check(bool(created.desktop), "Open a native window with a drawing area");
    auto& desktop = *created.desktop;
    const std::u16string malformed{static_cast<char16_t>(0xd800)};
    const DipRect valid{0, 0, 10, 10}, invalid{0, 0, -1, 10};
    bool statusesMatch = false;
    int clipCalls = 0;
    auto draw = [&](const DrawingEnvironment& env) {
        drawing = true;
        const auto callback = [&](const DrawingEnvironment&) {
            ++clipCalls;
            return Result{Status::invalidValue, u"Application rejected the clip"};
        };
        const auto measured = env.measureText(u"text", {}, -1);
        const auto text = env.drawText(malformed, valid, {}, {});
        const auto clipped = env.clip(invalid, callback);
        const auto noDraw = env.clip(valid, {});
        const auto rounded = env.roundedRect(valid, -1, {});
        const auto filled = env.fillRect(invalid, {});
        const auto word = field.wordAt(1);
        const auto declined = env.clip(valid, callback);
        statusesMatch = measured.status == Status::invalidValue && text.status == Status::invalidValue &&
                        clipped.status == Status::invalidValue && noDraw.status == Status::invalidValue &&
                        rounded.status == Status::invalidValue && filled.status == Status::invalidValue &&
                        word.status == Status::invalidValue && declined.status == Status::invalidValue &&
                        declined.message == u"Application rejected the clip";
        drawing = false;
        return env.fillRect(valid, {});
    };

    test::FakeMeasure metrics;
    Frame frame;
    Result registered{Status::failed, {}};
    std::size_t before = 0;
    // Win32 keeps the window hidden until run(), and a hidden window skips drawing.
    check(bool(desktop.post([&] {
        before = ui.diagnostics().size();
        registered = area.onDraw(draw);
        frame = arrange(node, ui, webAppearance(), metrics, 100, 40, 1, scroll);
        desktop.close();
    })), "Post the draw after the host shows the window");
    check(desktop.run().status == Status::ok && registered, "Run with a registered draw callback");
    const auto content = test::requireValue(area.content());
    check(bool(frame.result) && statusesMatch && clipCalls == 1 &&
          content.commands == std::vector<DrawingCommand>{
              {DrawingCommandKind::clip, valid, {}}, {DrawingCommandKind::fillRect, valid, {}}},
          "Keep valid commands and preserve the application result");
    const std::string_view expected[] = {"DrawingEnvironment::measureText", "DrawingEnvironment::drawText",
        "DrawingEnvironment::clip", "DrawingEnvironment::clip", "DrawingEnvironment::roundedRect",
        "DrawingEnvironment::fillRect", "TextFieldHandle::wordAt"};
    check(!receiverEnteredDuringDraw && received.size() == std::size(expected) &&
          ui.diagnostics().size() == before + std::size(expected), "Deliver only explicit usage errors after drawing");
    for (std::size_t i = 0; i < std::size(expected); ++i) {
        check(received[i].uiEnvironment == &ui && received[i].operationId == expected[i] &&
              received[i].componentId == (i + 1 == std::size(expected) ? "field" : "plot"),
              "Identify the operation and component for each deferred diagnostic");
    }
}

void emptyWorkerPostRejection() {
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ScrollState scroll;
    const auto owner = std::this_thread::get_id();
    std::vector<RenderDiagnostic> received;
    std::mutex receivedMutex;
    std::promise<void> secondDelivered;
    auto delivery = secondDelivered.get_future();
    bool deliveredOnOwner = true;
    Desktop* reportingDesktop = nullptr;
    Status followUp = Status::failed;
    DesktopConfig config;
    config.onDiagnostic = [&](const auto& event) {
        if (event.kind != DiagnosticKind::usageError) return;
        std::lock_guard lock(receivedMutex);
        received.push_back(event);
        deliveredOnOwner &= std::this_thread::get_id() == owner;
        if (received.size() == 2) {
            followUp = reportingDesktop->post([&] {
                secondDelivered.set_value();
                reportingDesktop->close();
            }).status;
        }
    };
    auto created = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(bool(created.desktop), "Open a native window");
    auto& desktop = *created.desktop;
    reportingDesktop = &desktop;
    const auto before = ui.diagnostics().size();
    auto rejectFromWorker = [&] {
        Status status = Status::ok;
        std::thread worker([&] { status = desktop.post({}).status; });
        worker.join();
        return status;
    };
    check(rejectFromWorker() == Status::invalidValue, "Reject empty work from a worker before run");
    check(received.empty() && ui.diagnostics().size() == before, "Defer the diagnostic until the owner pumps");
    std::promise<void> started;
    auto startup = started.get_future();
    check(bool(desktop.post([&] { started.set_value(); })), "Observe when the desktop is pumping");
    Status liveRejection = Status::ok;
    bool deliveredBeforeClose = false;
    std::jthread activeWorker([&] {
        if (startup.wait_for(std::chrono::seconds(5)) == std::future_status::ready) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            liveRejection = desktop.post({}).status;
            deliveredBeforeClose = delivery.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
        }
        if (!deliveredBeforeClose) {
            std::cerr << "FAIL worker diagnostic or its follow-up work did not wake the owner\n";
            std::_Exit(1);
        }
    });
    const auto run = desktop.run();
    activeWorker.join();
    check(run.status == Status::ok && liveRejection == Status::invalidValue, "Reject empty work while the desktop runs");
    check(deliveredBeforeClose && deliveredOnOwner && followUp == Status::ok &&
          received.size() == 2 && ui.diagnostics().size() == before + 2,
          "Deliver worker diagnostics once on the owner and run the receiver's follow-up work");
    for (const auto& event : received)
        check(event.uiEnvironment == &ui && event.operationId == "Desktop::post", "Identify the originating UI and operation");
    check(rejectFromWorker() == Status::invalidValue && received.size() == 2 && ui.diagnostics().size() == before + 2,
          "Empty work still takes precedence after close and the receiver remains detached");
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

// Legacy case: posted work runs on the desktop thread
TEST(DesktopPost, postedWorkRunsOnTheDesktopThread) {
    postedWorkRunsOnTheDesktopThread();
}

// Legacy case: unrun work is discarded with the host
TEST(DesktopPost, unrunWorkIsDiscardedWithTheHost) {
    unrunWorkIsDiscardedWithTheHost();
}

// Legacy case: hosted line spacing rejection
TEST(DesktopPost, hostedLineSpacingRejection) {
    hostedLineSpacingRejection();
}

// Legacy case: invalid title rejection
TEST(DesktopPost, invalidTitleRejection) {
    invalidTitleRejection();
}

// Legacy case: empty owner post rejection
TEST(DesktopPost, emptyOwnerPostRejection) {
    emptyOwnerPostRejection();
}

// Legacy case: empty worker post rejection
TEST(DesktopPost, emptyWorkerPostRejection) {
    emptyWorkerPostRejection();
}

// Legacy case: drawing usage diagnostic delivery follows the draw
TEST(DesktopPost, drawingUsageDiagnosticDeliveryFollowsTheDraw) {
    drawingUsageDiagnosticDeliveryFollowsTheDraw();
}

// Legacy case: a throwing diagnostic receiver is disabled
TEST(DesktopPost, throwingDiagnosticReceiverIsDisabled) {
    throwingDiagnosticReceiverIsDisabled();
}

// Legacy case: a receiver does not receive its own diagnostics
TEST(DesktopPost, diagnosticReceiverDoesNotReceiveItsOwnDiagnostics) {
    diagnosticReceiverDoesNotReceiveItsOwnDiagnostics();
}
