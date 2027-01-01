#include <gtest/gtest.h>
#include "isoduo/desktop.hpp"
#include "check.hpp"
#include <windows.h>
#include <thread>

using namespace isoduo;
using test::check;

namespace {
void runChecks() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    auto created = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, {});
    check(created.desktop != nullptr, "Create the desktop");
    auto& desktop = *created.desktop;
    auto window = static_cast<HWND>(desktop.nativeWindow());
    RunResult other;
    std::thread worker([&] { other = desktop.run(); });
    worker.join();
    check(other.status == Status::wrongThread, "Only the owner thread may run the desktop");
    check(!IsWindowVisible(window), "A rejected run leaves the window hidden");
    bool visible = false;
    RunResult nested;
    check(bool(desktop.post([&] {
        visible = IsWindowVisible(window);
        nested = desktop.run();
    })), "Queue a nested run");
    check(bool(desktop.post([&] {
        desktop.close();
    })), "Queue work for the owner thread");
    check(desktop.run().status == Status::ok, "The owner can run and close the desktop");
    check(visible, "The owner's run shows the window and dispatches posted work");
    check(nested.status == Status::busy, "A nested run is refused and the outer loop continues");
    check(desktop.run().status == Status::notFound, "A completed desktop cannot run again");
}

void usageDiagnostics() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    check(bool(ui.addButton({.id = "save", .label = u"Save"})), "Create a named button");
    ScrollState scroll;
    std::vector<RenderDiagnostic> received;
    DesktopConfig config;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind == DiagnosticKind::usageError) received.push_back(event);
    };
    auto created = Desktop::create(ui, webAppearance(), [] { return layout::column({}); }, scroll, config);
    check(created.desktop != nullptr, "Create the desktop");
    auto& desktop = *created.desktop;
    Status rejection = Status::ok;
    check(bool(desktop.post([&] {
        rejection = ui.addLabel({.id = "save"}).status;
        desktop.close();
    })), "Post an invalid creation");
    check(desktop.run().status == Status::ok, "The desktop runs to normal close");
    check(rejection == Status::invalidValue, "The hosted UI refuses the duplicate");
    check(received.size() == 1, "The receiver gets exactly one usage diagnostic");
    check(received[0].uiEnvironment == &ui, "The diagnostic identifies its Ui");
    check(received[0].componentId == "save" && received[0].operationId.find("addLabel") != std::string::npos,
          "The diagnostic identifies the rejected component and operation");
    check(ui.diagnostics().size() == 1 && ui.diagnostics().back().ends_with(received[0].nativeMessage),
          "The hosted and headless diagnostic channels describe the same failure");
    check(ui.addLabel({.id = "save"}).status == Status::invalidValue, "A detached Ui still rejects the duplicate");
    check(ui.diagnostics().size() == 2 && received.size() == 1, "Closing detaches the diagnostic receiver");
}
}

// Legacy case: desktop run checks
TEST(DesktopRun, runChecks) {
    runChecks();
}

// Legacy case: host receives usage diagnostics
TEST(DesktopRun, usageDiagnostics) {
    usageDiagnostics();
}
