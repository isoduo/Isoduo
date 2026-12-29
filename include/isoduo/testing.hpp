#pragma once
#include <isoduo/core.hpp>
#include <thread>

namespace isoduo::testing {
// Use and destroy a session on its UI thread. A Ui pointer is valid only while
// the Ui and the session are alive. Query again after operations that can stop
// the UI. Sessions do not install a host or run an event loop.
class Session {
public:
    [[nodiscard]] static Query<std::unique_ptr<Session>> create() noexcept;
    // The application retains ownership. Destroying the session detaches it.
    [[nodiscard]] static Query<std::unique_ptr<Session>> borrow(Ui& ui) noexcept;

    ~Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Reports wrongThread, notFound for an expired borrow, or failed for a stopped UI.
    [[nodiscard]] Query<Ui*> ui() const noexcept;

private:
    Session(Ui& ui, std::weak_ptr<void> lifetime) noexcept;

    std::unique_ptr<Ui> owned_;
    Ui* ui_;
    std::weak_ptr<void> lifetime_;
    std::thread::id owner_;
};
}
