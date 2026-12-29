#pragma once
#include <isoduo/semantics.hpp>
#include <thread>

namespace isoduo {
// Use and destroy a session on its UI thread. A Ui pointer is valid only while
// the Ui and the session are alive. Query again after operations that can stop
// the UI. Sessions do not install a host or run an event loop.
class TestingSession {
public:
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> create() noexcept;
    // The application retains ownership. Destroying the session detaches it.
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> borrow(Ui& ui) noexcept;

    ~TestingSession() = default;
    TestingSession(const TestingSession&) = delete;
    TestingSession& operator=(const TestingSession&) = delete;

    // Reports wrongThread, notFound for an expired borrow, or failed for a stopped UI.
    [[nodiscard]] Query<Ui*> ui() const noexcept;

    [[nodiscard]] Query<NodeSnapshot> node(const NodeRef& ref) const;
    // Exact semantic name and role filters, combined when both are supplied.
    // Visits all nodes in depth-first semantic child order, including hidden nodes.
    [[nodiscard]] Query<std::vector<NodeSnapshot>> findAll(
        std::optional<Role> role = {}, std::optional<std::u16string_view> name = {}) const;
    // Reports notFound for zero matches and invalidValue for multiple matches.
    [[nodiscard]] Query<NodeSnapshot> findOne(
        std::optional<Role> role = {}, std::optional<std::u16string_view> name = {}) const;
    // Use a snapshot obtained from this UI. Removed or replaced instances report notFound.
    [[nodiscard]] Result perform(const NodeSnapshot& target, Verb verb, Argument argument = {}) const;

    // Advance the core timeline and service due tooltip timers without delivering frame callbacks or painting.
    // The first advance enables active-window tooltip behavior on a headless UI.
    [[nodiscard]] Result advanceTime(std::chrono::steady_clock::duration advance) noexcept;
    // Deliver one batch of visible frame requests at the current virtual time.
    [[nodiscard]] Result runFrame() noexcept;
    // Process runnable frames and tooltip deadlines, starting now and advancing by frameInterval between steps.
    // Return busy if maxFrames is exhausted with runnable frame work or a pending tooltip timer.
    [[nodiscard]] Result runUntilIdle(std::size_t maxFrames,
                                      std::chrono::steady_clock::duration frameInterval) noexcept;

private:
    TestingSession(Ui& ui, std::weak_ptr<void> lifetime) noexcept;

    std::unique_ptr<Ui> owned_;
    Ui* ui_;
    std::weak_ptr<void> lifetime_;
    std::thread::id owner_;
};
}
