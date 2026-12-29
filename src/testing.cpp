#include <isoduo/testing.hpp>
#include "core_internal.hpp"
#include "host_session.hpp"
#include <cmath>
#include "public_operation.hpp"

namespace isoduo {
struct TestingSession::PointerState : detail::HostSession::Window {
    detail::ClientGeometry client;
    detail::HostClaim claim;
    ScrollState scrolling;
    detail::HostSession host;
    bool captured = false;
    bool sending = false;
    std::optional<std::uint64_t> gestureTime;

    PointerState(Ui& ui, const Appearance& appearance, TextMeasure& measure,
                 std::function<layout::Node()> page, detail::ClientGeometry geometry)
        : client(geometry), claim(ui), host(*this, claim, ui, appearance, measure, std::move(page), scrolling) {}

    detail::ClientGeometry geometry() const override { return client; }
    void capturePointer() override { captured = true; }
    void releasePointer() override { captured = false; }

    std::uint64_t timestamp() const {
        if (gestureTime) return *gestureTime;
        const auto elapsed = now().time_since_epoch();
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
    }

    struct InputScope {
        bool& active;
        explicit InputScope(bool& flag) : active(flag) { active = true; }
        ~InputScope() { active = false; }
    };
};

TestingSession::~TestingSession() = default;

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

Result TestingSession::setPointerPage(const Appearance& appearance, TextMeasure& measure,
                                      std::function<layout::Node()> page, int width, int height, float scale) {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message)};
    if (pointer_) return {Status::busy, {}};
    if (!page || width <= 0 || height <= 0 || !std::isfinite(scale) || scale <= 0)
        return {Status::invalidValue, {}};
    return detail::publicOperation(&detail::access(**current.get()), [&]() -> Result {
        auto input = std::make_unique<PointerState>(**current.get(), appearance, measure,
                                                   std::move(page), detail::ClientGeometry{width, height, scale});
        if (input->claim.status() != Status::ok) return {input->claim.status(), {}};
        input->claim.state().setClickClock([window = input.get()] { return window->timestamp(); });
        pointer_ = std::move(input);
        return {};
    });
}

namespace {
PointerReport pointerFailure(Status status, std::u16string message = {}) {
    return {{status, std::move(message)}, {}, false, {}};
}

template<class Operation>
PointerReport pointerOperation(detail::UiState& state, Operation&& operation) {
    PointerReport report;
    report.result = detail::publicOperation(&state, [&] {
        report = operation();
        return std::move(report.result);
    });
    return report;
}

std::optional<NodeRef> pointerHit(const Frame& frame, int x, int y) {
    const auto* hit = detail::hitPlacement(frame, x, y);
    if (!hit) return {};
    return NodeRef{hit->id};
}
}

PointerReport TestingSession::pointer(PointerEvent event, int x, int y) {
    auto current = ui();
    if (!current) return pointerFailure(current.status, std::move(current.message));
    if (!pointer_) return pointerFailure(Status::notSupported);
    if (pointer_->sending) return pointerFailure(Status::busy);
    auto& input = *pointer_;
    return pointerOperation(detail::access(**current.get()), [&]() -> PointerReport {
        const PointerState::InputScope scope(input.sending);
        if (event == PointerEvent::cancel) {
            input.host.cancelPointer();
            return {};
        }
        detail::PointerAction action;
        switch (event) {
        case PointerEvent::move: action = detail::PointerAction::move; break;
        case PointerEvent::press: action = detail::PointerAction::press; break;
        case PointerEvent::release: action = detail::PointerAction::release; break;
        default: return pointerFailure(Status::invalidValue);
        }
        input.host.arrange();
        auto hit = pointerHit(input.host.frame(), x, y);
        input.host.pointer({action, x, y, false, input.timestamp()});
        return {{}, std::move(hit), input.captured, {}};
    });
}

PointerReport TestingSession::scroll(int x, int y, int amount, bool horizontal) {
    auto current = ui();
    if (!current) return pointerFailure(current.status, std::move(current.message));
    if (!pointer_) return pointerFailure(Status::notSupported);
    if (pointer_->sending) return pointerFailure(Status::busy);
    auto& input = *pointer_;
    return pointerOperation(detail::access(**current.get()), [&]() -> PointerReport {
        const PointerState::InputScope scope(input.sending);
        input.host.arrange();
        auto hit = pointerHit(input.host.frame(), x, y);
        input.host.wheel({x, y, amount, horizontal});
        return {{}, std::move(hit), input.captured, {}};
    });
}

PointerReport TestingSession::click(const NodeSnapshot& target) {
    auto current = ui();
    if (!current) return pointerFailure(current.status, std::move(current.message));
    if (!pointer_) return pointerFailure(Status::notSupported);
    if (pointer_->sending || pointer_->captured) return pointerFailure(Status::busy);
    auto& input = *pointer_;
    auto& state = detail::access(**current.get());
    return pointerOperation(state, [&]() -> PointerReport {
        const PointerState::InputScope scope(input.sending);
        input.host.arrange();
        if (state.stopped()) return pointerFailure(Status::failed);
        auto fresh = node(target.ref);
        if (!fresh) return pointerFailure(fresh.status, std::move(fresh.message));
        const auto& snapshot = *fresh.get();
        if (snapshot.instance != target.instance) return pointerFailure(Status::notFound);
        if (snapshot.hidden) return pointerFailure(Status::hidden);
        if (snapshot.blockedByModal || state.menuOpen()) return pointerFailure(Status::blockedByModal);
        if (!snapshot.enabled) return pointerFailure(Status::disabled);
        if (!snapshot.bounds) return pointerFailure(Status::notFound, u"Target has no visible bounds");
        const auto bounds = *snapshot.bounds;
        const auto handle = state.layoutHandle(target.ref.id);
        std::optional<std::size_t> optionIndex;
        std::vector<OptionSnapshot> items;
        if (target.ref.item) {
            auto owner = state.describe(target.ref.id);
            if (!owner || state.layoutHandle(target.ref.id) != handle) return pointerFailure(Status::notFound);
            if (!owner->enabled) return pointerFailure(Status::disabled);
            items = std::move(owner->items);
            for (std::size_t index = 0; index < items.size(); ++index)
                if (items[index].value == *target.ref.item) optionIndex = index;
            if (!optionIndex) return pointerFailure(Status::notFound);
        }
        const int x = bounds.x + bounds.w / 2;
        const int y = bounds.y + bounds.h / 2;
        PointerReport report;
        report.requested = target.ref;
        const detail::HostSession::PointerFilter check = [&](const Placement* hit, std::optional<std::size_t> option) {
            report.hit.reset();
            if (hit) report.hit = NodeRef{hit->id};
            if (hit && hit->component == handle && option && *option < items.size())
                report.hit->item = items[*option].value;
            if (hit && hit->component == handle && (!optionIndex || option == optionIndex) &&
                state.layoutHandle(target.ref.id) == handle)
                return true;
            report.result = {Status::notFound, u"Pointer did not hit the requested target"};
            return false;
        };
        const auto* hit = detail::hitPlacement(input.host.frame(), x, y);
        if (!check(hit, hit ? input.host.frame().optionAt(*hit, x, y) : std::nullopt)) return report;
        input.host.pointer({detail::PointerAction::press, x, y, false, input.timestamp()}, &check);
        if (!report.result) return report;
        if (!input.captured) {
            input.host.cancelPointer();
            report.result = {Status::notSupported, u"Target did not accept the pointer press"};
            return report;
        }
        input.host.arrange();
        input.host.pointer({detail::PointerAction::release, x, y, false, input.timestamp()}, &check);
        report.captured = input.captured;
        return report;
    });
}

PointerReport TestingSession::doubleClick(const NodeSnapshot& target) {
    auto current = ui();
    if (!current || !pointer_ || pointer_->sending || pointer_->captured) return click(target);
    auto& input = *pointer_;
    struct GestureTimeScope {
        std::optional<std::uint64_t>& time;
        ~GestureTimeScope() { time.reset(); }
    };
    input.gestureTime = input.timestamp();
    const GestureTimeScope gesture{input.gestureTime};
    detail::access(**current.get()).clickRun_ = {};
    auto first = click(target);
    if (!first) return first;
    return click(target);
}

Query<NodeSnapshot> TestingSession::node(const NodeRef& ref) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message), {}};
    return (*current.get())->semantics().get(ref);
}

Query<std::vector<NodeSnapshot>> TestingSession::findAll(
    std::optional<Role> role, std::optional<std::u16string_view> name) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message), {}};
    return detail::publicOperation(nullptr, [&]() -> Query<std::vector<NodeSnapshot>> {
        auto& tree = (*current.get())->semantics();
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
    });
}

Query<NodeSnapshot> TestingSession::findOne(
    std::optional<Role> role, std::optional<std::u16string_view> name) const {
    auto matches = findAll(role, name);
    if (!matches) return {matches.status, std::move(matches.message), {}};
    if (matches.get()->empty()) return {Status::notFound, {}, {}};
    if (matches.get()->size() != 1) return {Status::invalidValue, u"Multiple semantic nodes match", {}};
    return {Status::ok, {}, std::move(matches.get()->front())};
}

Result TestingSession::perform(const NodeSnapshot& target, Verb verb, Argument argument) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message)};
    return (*current.get())->semantics().performImpl(
        target.ref, verb, std::move(argument), target.instance, std::source_location::current());
}
}
