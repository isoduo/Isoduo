#include <isoduo/testing.hpp>
#include "core_internal.hpp"
#include "public_operation.hpp"

namespace isoduo {
TestingSession::TestingSession(Ui& ui, std::weak_ptr<void> lifetime) noexcept
    : ui_(&ui), lifetime_(std::move(lifetime)), owner_(std::this_thread::get_id()) {}

Query<std::unique_ptr<TestingSession>> TestingSession::create() noexcept {
    auto ui = Ui::create();
    if (!ui) return {ui.status, std::move(ui.message), {}};
    auto session = borrow(**ui.get());
    if (session) (*session.get())->owned_ = std::move(*ui.get());
    return session;
}

Query<std::unique_ptr<TestingSession>> TestingSession::borrow(Ui& ui) noexcept {
    auto& state = detail::access(ui);
    if (!detail::ownedByCallingThread(&state)) return {Status::wrongThread, {}, {}};
    if (state.stopped()) return {Status::failed, {}, {}};
    return detail::publicOperation(nullptr, [&] {
        return Query<std::unique_ptr<TestingSession>>{Status::ok, {},
            std::unique_ptr<TestingSession>(new TestingSession(ui, state.lifetime_))};
    });
}

Query<Ui*> TestingSession::ui() const noexcept {
    if (owner_ != std::this_thread::get_id()) return {Status::wrongThread, {}, {}};
    if (lifetime_.expired()) return {Status::notFound, {}, {}};
    if (ui_->stopReason()) return {Status::failed, {}, {}};
    return {Status::ok, {}, ui_};
}

Result TestingSession::advanceTime(std::chrono::steady_clock::duration advance) noexcept {
    auto target = ui();
    if (!target) return {target.status, std::move(target.message)};
    auto& state = detail::access(**target.get());
    return detail::publicOperation(&state, [&] {
        auto result = state.advanceFrameTime(advance, true);
        if (result.status == Status::invalidValue)
            return state.rejectUsage("TestingSession::advanceTime", std::move(result.message));
        return result;
    });
}

Result TestingSession::runFrame() noexcept {
    auto target = ui();
    if (!target) return {target.status, std::move(target.message)};
    return (*target.get())->simulateFrame({});
}

Result TestingSession::runUntilIdle(std::size_t maxFrames,
                                    std::chrono::steady_clock::duration frameInterval) noexcept {
    auto target = ui();
    if (!target) return {target.status, std::move(target.message)};
    auto& state = detail::access(**target.get());
    return detail::publicOperation(&state, [&]() -> Result {
        using Clock = std::chrono::steady_clock;
        if (frameInterval <= Clock::duration::zero())
            return state.rejectUsage("TestingSession::runUntilIdle", u"Frame interval must be positive");
        if (auto result = state.advanceFrameTime({}, true); !result) return result;
        for (std::size_t frames = 0; ; ++frames) {
            auto pending = state.animating();
            if (!pending) return {pending.status, std::move(pending.message)};
            const bool tooltipPending = state.tooltipDeadline().has_value();
            if (!*pending.get() && !tooltipPending) return {};
            if (frames == maxFrames)
                return {Status::busy, tooltipPending ? u"Frame limit reached with a pending tooltip timer"
                                                     : u"Frame limit reached with runnable work remaining"};
            if (frames != 0) {
                if (auto result = state.advanceFrameTime(frameInterval, true); !result) {
                    if (result.status == Status::invalidValue)
                        return state.rejectUsage("TestingSession::runUntilIdle", std::move(result.message));
                    return result;
                }
            }
            if (auto result = state.dispatchFrames(); !result) return result;
        }
    });
}
}
