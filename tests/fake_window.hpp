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
    int droppedReveals = 0;
    void dropReveal() override { ++droppedReveals; }
    isoduo::detail::HostSession::Clock::time_point time{std::chrono::seconds(10)};
    bool paced = false;
    isoduo::detail::HostSession::Clock::time_point now() const override { return time; }
    bool pacesFrames() const override { return paced; }
    bool obscured = false;
    bool covered() const override { return obscured; }
};
}
