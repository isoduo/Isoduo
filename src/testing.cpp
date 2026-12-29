#include <isoduo/testing.hpp>
#include "core_internal.hpp"
#include "public_operation.hpp"

namespace isoduo::testing {
Session::Session(Ui& ui, std::weak_ptr<void> lifetime) noexcept
    : ui_(&ui), lifetime_(std::move(lifetime)), owner_(std::this_thread::get_id()) {}

Query<std::unique_ptr<Session>> Session::create() noexcept {
    auto ui = Ui::create();
    if (!ui) return {ui.status, std::move(ui.message), {}};
    auto session = borrow(**ui.get());
    if (session) (*session.get())->owned_ = std::move(*ui.get());
    return session;
}

Query<std::unique_ptr<Session>> Session::borrow(Ui& ui) noexcept {
    auto& state = detail::access(ui);
    if (!detail::ownedByCallingThread(&state)) return {Status::wrongThread, {}, {}};
    if (state.stopped()) return {Status::failed, {}, {}};
    return detail::publicOperation(nullptr, [&] {
        return Query<std::unique_ptr<Session>>{Status::ok, {},
            std::unique_ptr<Session>(new Session(ui, state.lifetime_))};
    });
}

Query<Ui*> Session::ui() const noexcept {
    if (owner_ != std::this_thread::get_id()) return {Status::wrongThread, {}, {}};
    if (lifetime_.expired()) return {Status::notFound, {}, {}};
    if (ui_->stopReason()) return {Status::failed, {}, {}};
    return {Status::ok, {}, ui_};
}
}
