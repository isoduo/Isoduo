#include <gtest/gtest.h>
#include "core_internal.hpp"
#include "check.hpp"
#include "isoduo/diagnostics.hpp"
#include <barrier>

using namespace isoduo;
using detail::HostClaim;
using test::check;

static void exclusiveHost() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto label = ui.addLabel({.id = "label"}).value.value();
    std::u16string value;
    std::function<void()> notify;
    label.connectSource(Source<std::u16string>{[&] { return value; }, [&](auto changed) {
        notify = std::move(changed);
        return [] {};
    }});
    HostClaim first(ui), second(ui);
    check(first.status() == Status::ok && second.status() == Status::busy, "Only the first host attaches");
    bool painted = false;
    first.state().onInvalidate([&] { painted = true; });
    first.state().bindAppearance(&webAppearance());
    second.release();
    value = u"attached";
    notify();
    check(painted, "The owner's invalidation survives a refused host");
    first.release();
    painted = false;
    notify();
    check(!painted, "The released host receives no invalidations");
    check(!ui.semantics().effectivePalette(), "The released appearance is unbound");
}

static void inputAndWindowStateEndWithHost() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto button = ui.addButton({.id = "button"}).value.value();
    auto tip = ui.addTooltip("tip", button, u"Help", 0).value.value();
    int invoked = 0;
    button.bind([&] { ++invoked; return Result{}; });
    HostClaim first(ui);
    auto& state = first.state();
    state.windowActive(true);
    state.setSystemKeyboardCues(true);
    button.focus();
    check(test::requireValue(tip.visible()), "The active window shows the focused tooltip");
    state.pointerDown("button");
    state.keyDown({Key::space});
    state.frameVisibility({{"button", false}});
    check(ui.simulateSystemMotion(MotionPreference::reduce).status == Status::notSupported, "Attached Ui uses host motion preferences");
    state.setSystemMotion(MotionPreference::off);
    state.setWindowHidden(true);
    first.release();

    HostClaim next(ui);
    auto& input = next.state();
    input.pointerUp("button");
    input.keyUp(Key::space);
    check(invoked == 0, "Input from the released host cannot complete");
    check(!ui.focusIndicatorVisible(), "The old keyboard cue preference is cleared");
    input.tooltipHover("button");
    check(!test::requireValue(tip.visible()), "The replacement starts inactive");
    input.windowActive(true);
    check(test::requireValue(tip.visible()), "The replacement uses fresh visibility");
    check(!input.motionEnabled(), "Transitions finish immediately without a host clock");
    input.animationTime([] { return std::chrono::steady_clock::time_point{}; });
    check(input.motionEnabled(), "The new clock animates with default visibility and system preferences");
}

static void rendererFailureEndsWithHost() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto button = ui.addButton({.id = "button"}).value.value();
    HostClaim first(ui);
    first.state().rendererFailed(true);
    check(button.focus().status == Status::rendererFailed, "Failed host refuses focus");
    first.release();
    HostClaim next(ui);
    check(next.status() == Status::ok && bool(button.focus()), "New host accepts focus");
}

static void partialAttachmentRollsBack() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto field = ui.addTextField({.id = "field"}).value.value();
    field.connectSource({[] { return u"original"; }, test::ignoreNotifications});
    field.connectConfirmed([](const auto&) { return Result{}; });
    struct ClipboardProbe : Clipboard {
        bool writeText(std::u16string_view) override { return true; }
        Query<std::u16string> readText() override { return {Status::ok, {}, u"copied"}; }
    } clipboard;
    {
        HostClaim partial(ui);
        partial.state().setClipboard(&clipboard);
        field.select(0, 2);
        check(bool(field.copy()), "The partially attached clipboard works");
        partial.state().bindAppearance(&webAppearance());
        check(bool(field.focus()) && bool(partial.state().compositionUpdate(u"preedit", 2)), "Compose while hosted");
        check(field.setValue(u"busy").status == Status::busy, "Composition owns the edit");
    }
    check(!ui.semantics().effectivePalette() && field.draft().value == u"original" && bool(field.setValue(u"new")),
          "Rollback discards preedit and restores editing");
    field.select(0, 2);
    check(field.copy().status == Status::failed, "Core-only editing has no clipboard");
    HostClaim next(ui);
    check(next.status() == Status::ok, "Partial attachment releases ownership");
}

static void diagnosticSurvivesHostRelease() {
    auto ui = test::createUi();
    HostClaim claim(*ui);
    auto capture = std::make_shared<int>(0);
    std::weak_ptr<int> observer = capture;
    bool retained = false;
    claim.state().onUsageDiagnostic([&, capture = std::move(capture)](RenderDiagnostic event) {
        auto* const original = &claim;
        auto* const result = &retained;
        const auto running = std::weak_ptr<int>(capture);
        check(event.kind == DiagnosticKind::usageError, "Deliver the usage diagnostic");
        original->release();
        *result = !running.expired();
    });
    check(ui->addButton({.id = ""}).status == Status::invalidValue, "Report the original refusal");
    check(retained && observer.expired(), "The running diagnostic owns its capture through host release");
    HostClaim replacement(*ui);
    int deliveries = 0;
    replacement.state().onUsageDiagnostic([&](RenderDiagnostic) { ++deliveries; });
    check(ui->addButton({.id = ""}).status == Status::invalidValue && deliveries == 1,
          "A later diagnostic belongs to the replacement host");
}

static void simultaneousClaims() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto label = ui.addLabel({.id = "label"}).value.value();
    std::function<void()> notify;
    label.connectSource(Source<std::u16string>{[] { return u"value"; }, [&](auto changed) {
        notify = std::move(changed);
        return [] {};
    }});
    std::barrier phase(3);
    Status results[2]{};
    int painted = -1;
    auto attempt = [&](int index) {
        for (int round = 0; round < 1000; ++round) {
            phase.arrive_and_wait();
            HostClaim claim(ui);
            results[index] = claim.status();
            if (claim.status() == Status::ok)
                claim.state().onInvalidate([&, index] { painted = index; });
            phase.arrive_and_wait();
            phase.arrive_and_wait();
        }
    };
    std::thread left(attempt, 0), right(attempt, 1);
    bool exclusive = true;
    for (int round = 0; round < 1000; ++round) {
        phase.arrive_and_wait();
        phase.arrive_and_wait();
        painted = -1;
        notify();
        exclusive &= (results[0] == Status::ok) != (results[1] == Status::ok);
        exclusive &= painted == (results[0] == Status::ok ? 0 : 1);
        phase.arrive_and_wait();
    }
    left.join();
    right.join();
    check(exclusive, "Every simultaneous claim leaves exactly one working host");
}

// Legacy case: exclusive host
TEST(HostClaim, exclusiveHost) {
    exclusiveHost();
}

// Legacy case: renderer recovery
TEST(HostClaim, rendererFailureEndsWithHost) {
    rendererFailureEndsWithHost();
}

// Legacy case: input and window state
TEST(HostClaim, inputAndWindowStateEndWithHost) {
    inputAndWindowStateEndWithHost();
}

// Legacy case: partial attachment
TEST(HostClaim, partialAttachmentRollsBack) {
    partialAttachmentRollsBack();
}

TEST(HostClaim, diagnosticSurvivesHostRelease) {
    diagnosticSurvivesHostRelease();
}

// Legacy case: simultaneous claims
TEST(HostClaim, simultaneousClaims) {
    simultaneousClaims();
}
