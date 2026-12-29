#include <gtest/gtest.h>
#include "diagnostic_queue.hpp"
#include "check.hpp"
#include <stdexcept>

using namespace isoduo;
using namespace isoduo::detail;

namespace {
void boundedDelivery() {
    std::size_t delivered = 0, omitted = 0;
    bool receivedFollowUp = false;
    int followUpLines = 0;
    DiagnosticQueue* active = nullptr;
    DiagnosticQueue queue([&](const RenderDiagnostic& event) {
        ++delivered;
        omitted += event.omittedBefore;
        if (delivered == 1) {
            RenderDiagnostic followUp;
            followUp.code = "follow-up";
            active->push(std::move(followUp));
            active->drain();
        }
        if (event.code == "follow-up") receivedFollowUp = true;
    }, nullptr);
    active = &queue;
    queue.setOutput([&](const std::wstring& message) {
        if (message.find(L"follow-up") != std::wstring::npos) ++followUpLines;
    });
    for (int i = 0; i < 1000; ++i) queue.push({});
    queue.drain();
    test::check(delivered == 256 && omitted == 744, "Bound the queue and report all omitted diagnostics");
    test::check(followUpLines == 1, "Write a callback-produced diagnostic directly to debug output");
    queue.drain();
    test::check(delivered == 256 && !receivedFollowUp, "The receiver never sees a callback-produced diagnostic");
}

void defaultOutput() {
    int lines = 0;
    DiagnosticQueue output({}, nullptr);
    output.setOutput([&](const std::wstring&) { ++lines; });
    RenderDiagnostic event;
    event.backend=u"Vulkan";
    output.push(event);
    output.drain();
#ifdef NDEBUG
    test::check(lines == 0, "Release stays quiet without a receiver");
#else
    test::check(lines == 1, "Debug reports to the developer sink without a receiver");
#endif
}

void disableThrowingReceiver() {
    int throwingCalls = 0;
    int disabledMessages = 0;
    DiagnosticQueue throwing([&](const RenderDiagnostic&) {
        ++throwingCalls;
        throw std::runtime_error("renderer diagnostic receiver failed");
    }, nullptr);
    throwing.setOutput([&](const std::wstring& message) {
        if (message == L"Isoduo: onDiagnostic threw and was disabled\n") ++disabledMessages;
    });
    throwing.push({});
    throwing.push({});
    throwing.drain();
    throwing.notifyCore({});
    test::check(throwingCalls == 1, "Disable the receiver across queued and core diagnostics");
    test::check(disabledMessages == 1, "Report that the throwing receiver was disabled exactly once");
}
}

// Legacy case: bounded diagnostic delivery
TEST(DiagnosticQueue, boundedDelivery) {
    boundedDelivery();
}

// Legacy case: default diagnostic output
TEST(DiagnosticQueue, defaultOutput) {
    defaultOutput();
}

// Legacy case: disable a throwing diagnostic receiver
TEST(DiagnosticQueue, disableThrowingReceiver) {
    disableThrowingReceiver();
}
