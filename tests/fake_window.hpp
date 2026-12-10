#pragma once
#include "host_session.hpp"
namespace test {
// Window adapter without a native window. A test sets what the window would report and moves its clock by hand.
struct FakeWindow final : isoduo::detail::HostSession::Window {
    isoduo::detail::ClientGeometry client{600, 400, 1.f};
    isoduo::detail::ClientGeometry geometry() const override { return client; }
    int redraws = 0;
    void requestRedraw() override { ++redraws; }
    bool captured = false;
    void capturePointer() override { captured = true; }
    void releasePointer() override { captured = false; }
    isoduo::detail::HostSession::Clock::time_point time{std::chrono::seconds(10)};
    bool paced = false;
    isoduo::detail::HostSession::Clock::time_point now() const override { return time; }
    bool pacesFrames() const override { return paced; }
    int timerStops = 0, discardedFrames = 0;
    void stopTimers() override { ++timerStops; }
    void discardFrame() override { ++discardedFrames; }
    // What the native input method was last told.
    struct Ime {
        std::uint64_t target;
        isoduo::Rect caret;
        std::u16string text;
        unsigned anchor, cursor;
        bool multiline, externalChange;
    };
    std::optional<Ime> ime;
    int imeUpdates = 0;
    void updateIme(const std::optional<isoduo::detail::ImeState>& state, bool externalChange) override {
        ++imeUpdates;
        if (state) ime = Ime{state->target, state->caret, std::u16string(state->text), state->anchor, state->cursor,
                             state->multiline, externalChange};
        else ime.reset();
    }
    bool obscured = false;
    bool covered() const override { return obscured; }
};
}
