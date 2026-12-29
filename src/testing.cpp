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
    return detail::publicOperation(&state, [&] {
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

Query<NodeSnapshot> TestingSession::node(const NodeRef& ref) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message), {}};
    return (*current.get())->semantics().get(ref);
}

namespace {
Query<std::vector<NodeSnapshot>> collectMatches(
    SemanticTree& tree, std::optional<Role> role, std::optional<std::u16string_view> name) {
    std::vector<NodeSnapshot> matches;
    auto visit = [&](auto&& self, const NodeRef& parent) -> Result {
        auto children = tree.children(parent);
        if (!children) return {children.status, std::move(children.message)};
        for (const auto& ref : *children.get()) {
            auto snapshot = tree.get(ref);
            if (!snapshot) return {snapshot.status, std::move(snapshot.message)};
            if ((!role || snapshot.get()->role == *role) &&
                (!name || snapshot.get()->name == *name))
                matches.push_back(std::move(*snapshot.get()));
            if (!ref.item) {
                if (auto result = self(self, ref); !result) return result;
            }
        }
        return {};
    };
    if (auto result = visit(visit, {}); !result)
        return {result.status, std::move(result.message), {}};
    return {Status::ok, {}, std::move(matches)};
}
}

Query<std::vector<NodeSnapshot>> TestingSession::findAll(
    std::optional<Role> role, std::optional<std::u16string_view> name) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message), {}};
    auto& environment = **current.get();
    return detail::publicOperation(&detail::access(environment), [&] {
        return collectMatches(environment.semantics(), role, name);
    });
}

Query<NodeSnapshot> TestingSession::findOne(
    std::optional<Role> role, std::optional<std::u16string_view> name) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message), {}};
    auto& environment = **current.get();
    return detail::publicOperation(&detail::access(environment), [&]() -> Query<NodeSnapshot> {
        auto matches = collectMatches(environment.semantics(), role, name);
        if (!matches) return {matches.status, std::move(matches.message), {}};
        if (matches.get()->empty()) return {Status::notFound, {}, {}};
        if (matches.get()->size() != 1) return {Status::invalidValue, u"Multiple semantic nodes match", {}};
        return {Status::ok, {}, std::move(matches.get()->front())};
    });
}

Result TestingSession::perform(const NodeSnapshot& target, Verb verb, Argument argument) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message)};
    return (*current.get())->semantics().performImpl(
        target.ref, verb, std::move(argument), target.instance, std::source_location::current());
}
}
