#include <isoduo/testing.hpp>
#include <locale>
#include <sstream>
#include "core_internal.hpp"
#include "host_session.hpp"
#include <cmath>
#include "public_operation.hpp"
#include "testing_trace.hpp"

namespace isoduo {

void TestingTrace::record(TraceEventKind event, TraceToken token, Status status,
                          bool first, bool second) noexcept {
    if (incomplete_) return;
    if (count_ == capacity || !detail::knownTraceValues(event, token, status)) {
        incomplete_ = true;
        return;
    }
    entries_[count_++] = {tick_, event, token, status, first, second};
}

void TestingTrace::advance(std::chrono::milliseconds amount, Status status) noexcept {
    if (status == Status::ok) {
        if (amount.count() < 0 || amount > maxTime - tick_) {
            incomplete_ = true;
            return;
        }
        tick_ += amount;
    }
    record(TraceEventKind::advance, TraceToken::clock, status);
}

std::string TestingTrace::encode() const noexcept {
    // A trace has no UI environment to stop, so the boundary only contains the failure.
    return detail::publicOperation(nullptr, [&]() -> std::string {
        const auto fixture = static_cast<unsigned>(fixture_);
        if (!detail::knownTraceFixture(fixture)) return {};
        std::ostringstream output;
        output.imbue(std::locale::classic());
        output << "isoduo-trace 1 " << fixture << '\n';
        for (std::size_t index = 0; index < count_; ++index) {
            const auto& entry = entries_[index];
            output << index << ' ' << entry.tick.count() << ' '
                   << static_cast<unsigned>(entry.event) << ' ' << static_cast<unsigned>(entry.token) << ' '
                   << static_cast<unsigned>(entry.status) << ' ' << entry.first << ' ' << entry.second << '\n';
        }
        output << (incomplete_ ? "end incomplete\n" : "end complete\n");
        // A stream records a failed growth in its state instead of throwing.
        if (!output) return {};
        return output.str();
    });
}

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

    // The claim a timeline operation shares with an attached pointer host.
    static detail::HostClaim* claimOf(const std::unique_ptr<PointerState>& input) {
        return input ? &input->claim : nullptr;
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
    return createWithClipboard(nullptr);
}

Query<std::unique_ptr<TestingSession>> TestingSession::createWithClipboard(std::unique_ptr<Clipboard> clipboard) noexcept {
    auto ui = Ui::create();
    if (!ui) return {ui.status, std::move(ui.message), {}};
    auto session = borrow(**ui.get());
    if (session) {
        (*session.get())->owned_ = std::move(*ui.get());
        (*session.get())->clipboard_ = std::move(clipboard);
    }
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

Result TestingSession::setPointerPage(const Appearance& appearance, TextMeasure& measure,
                                      std::function<layout::Node()> page, int width, int height, float scale) {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message)};
    if (pointer_) return {Status::busy, {}};
    auto& state = detail::access(**current.get());
    return detail::publicOperation(&state, [&]() -> Result {
        if (!page || width <= 0 || height <= 0 || !std::isfinite(scale) || scale <= 0)
            return state.rejectUsage("TestingSession::setPointerPage",
                                     u"Pointer page needs a page function, a positive size and a finite positive scale");
        auto input = std::make_unique<PointerState>(**current.get(), appearance, measure,
                                                   std::move(page), detail::ClientGeometry{width, height, scale});
        if (input->claim.status() != Status::ok) return {input->claim.status(), {}};
        input->claim.state().setClickClock([window = input.get()] { return window->timestamp(); });
        pointer_ = std::move(input);
        return {};
    });
}

namespace {
// Installs a session's substitute for one simulated call and puts back what was there. It does
// nothing without a substitute, so a borrowed UI keeps its own clipboard, or in a nested call.
class SubstituteClipboard {
public:
    SubstituteClipboard(detail::UiState& state, Clipboard* substitute)
        : state_(state), previous_(state.clipboard()), installed_(substitute && substitute != previous_) {
        if (installed_) state_.setClipboard(substitute);
    }
    ~SubstituteClipboard() {
        if (installed_) state_.setClipboard(previous_);
    }
    SubstituteClipboard(const SubstituteClipboard&) = delete;
    SubstituteClipboard& operator=(const SubstituteClipboard&) = delete;

private:
    detail::UiState& state_;
    Clipboard* previous_;
    bool installed_;
};

PointerResult pointerFailure(Status status, std::u16string message = {}) {
    return {{status, std::move(message)}, {}, false, {}};
}

template<class Operation>
PointerResult pointerOperation(detail::UiState& state, Operation&& operation) {
    PointerResult report;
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

template<class Operation>
PointerResult TestingSession::routePointer(Operation operation) {
    auto current = ui();
    if (!current) return pointerFailure(current.status, std::move(current.message));
    if (!pointer_) return pointerFailure(Status::notSupported);
    if (pointer_->sending) return pointerFailure(Status::busy);
    auto& input = *pointer_;
    auto& state = detail::access(**current.get());
    return pointerOperation(state, [&]() -> PointerResult {
        const PointerState::InputScope scope(input.sending);
        const SubstituteClipboard clipboard(state, clipboard_.get());
        return operation(input, state);
    });
}

PointerResult TestingSession::pointer(PointerEventKind event, int x, int y) {
    return routePointer([&](PointerState& input, detail::UiState& state) -> PointerResult {
        if (event == PointerEventKind::cancel) {
            input.host.cancelPointer();
            return {};
        }
        detail::PointerAction action;
        switch (event) {
        case PointerEventKind::move: action = detail::PointerAction::move; break;
        case PointerEventKind::press: action = detail::PointerAction::press; break;
        case PointerEventKind::release: action = detail::PointerAction::release; break;
        default: {
            auto rejected = state.rejectUsage("TestingSession::pointer", u"Unknown pointer event");
            return pointerFailure(rejected.status, std::move(rejected.message));
        }
        }
        input.host.arrange();
        auto hit = pointerHit(input.host.frame(), x, y);
        input.host.pointer({action, x, y, false, input.timestamp()});
        return {{}, std::move(hit), input.captured, {}};
    });
}

PointerResult TestingSession::scroll(int x, int y, int amount, bool horizontal) {
    return routePointer([&](PointerState& input, detail::UiState&) -> PointerResult {
        input.host.arrange();
        auto hit = pointerHit(input.host.frame(), x, y);
        input.host.wheel({x, y, amount, horizontal});
        return {{}, std::move(hit), input.captured, {}};
    });
}

PointerResult TestingSession::click(const NodeSnapshot& target) {
    return routePointer([&](PointerState& input, detail::UiState& state) -> PointerResult {
        if (input.captured) return pointerFailure(Status::busy);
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
        PointerResult report;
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

PointerResult TestingSession::doubleClick(const NodeSnapshot& target) {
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
        if (matches.get()->size() != 1) {
            auto rejected = detail::access(environment).rejectUsage("TestingSession::findOne",
                                                                   u"Multiple semantic nodes match");
            return {rejected.status, std::move(rejected.message), {}};
        }
        return {Status::ok, {}, std::move(matches.get()->front())};
    });
}

Result TestingSession::perform(const NodeSnapshot& target, Verb verb, Argument argument) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message)};
    auto& environment = **current.get();
    const SubstituteClipboard clipboard(detail::access(environment), clipboard_.get());
    return environment.semantics().performImpl(
        target.ref, verb, std::move(argument), target.instance, std::source_location::current());
}

Result TestingSession::advanceTime(std::chrono::steady_clock::duration advance) noexcept {
    auto target = ui();
    if (!target) return {target.status, std::move(target.message)};
    auto& state = detail::access(**target.get());
    return detail::publicOperation(&state, [&] {
        const SubstituteClipboard clipboard(state, clipboard_.get());
        auto result = state.advanceFrameTime(advance, true, PointerState::claimOf(pointer_));
        if (result.status == Status::invalidValue)
            return state.rejectUsage("TestingSession::advanceTime", std::move(result.message));
        return result;
    });
}

Result TestingSession::runFrame() noexcept {
    auto target = ui();
    if (!target) return {target.status, std::move(target.message)};
    auto& state = detail::access(**target.get());
    return detail::publicOperation(&state, [&]() -> Result {
        const SubstituteClipboard clipboard(state, clipboard_.get());
        if (auto result = state.advanceFrameTime({}, false, PointerState::claimOf(pointer_)); !result)
            return result;
        return state.dispatchFrames();
    });
}

Result TestingSession::runUntilIdle(std::size_t maxFrames,
                                    std::chrono::steady_clock::duration frameInterval) noexcept {
    auto target = ui();
    if (!target) return {target.status, std::move(target.message)};
    auto& state = detail::access(**target.get());
    return detail::publicOperation(&state, [&]() -> Result {
        const SubstituteClipboard clipboard(state, clipboard_.get());
        using Clock = std::chrono::steady_clock;
        if (frameInterval <= Clock::duration::zero())
            return state.rejectUsage("TestingSession::runUntilIdle", u"Frame interval must be positive");
        if (auto result = state.advanceFrameTime({}, true, PointerState::claimOf(pointer_)); !result) return result;
        for (std::size_t frames = 0; ; ++frames) {
            auto pending = state.animating();
            if (!pending) return {pending.status, std::move(pending.message)};
            const bool tooltipPending = state.tooltipDeadline().has_value();
            if (!*pending.get() && !tooltipPending) return {};
            if (frames == maxFrames)
                return {Status::busy, tooltipPending ? u"Frame limit reached with a pending tooltip timer"
                                                     : u"Frame limit reached with runnable work remaining"};
            if (frames != 0) {
                if (auto result = state.advanceFrameTime(frameInterval, true, PointerState::claimOf(pointer_)); !result) {
                    if (result.status == Status::invalidValue)
                        return state.rejectUsage("TestingSession::runUntilIdle", std::move(result.message));
                    return result;
                }
            }
            if (auto result = state.dispatchFrames(); !result) return result;
        }
    });
}

template<class Action>
Result TestingSession::routeInput(Action action) const {
    auto current = ui();
    if (!current) return {current.status, std::move(current.message)};
    if (!owned_) return {Status::notSupported, u"Input requires a session-owned UI"};
    auto& state = detail::access(**current.get());
    // Pointer attachment already holds this session's claim. Never release it
    // between a key event and the next pointer event.
    if (pointer_ ? pointer_->sending : state.hostClaimed_.test_and_set(std::memory_order_acquire))
        return {Status::busy, u"UI is already routing input or attached to a host"};
    struct Release {
        detail::UiState& state;
        std::atomic_flag& claim;
        PointerState* pointer;
        ~Release() {
            if (pointer) pointer->sending = false;
            else claim.clear(std::memory_order_release);
        }
    } release{state, state.hostClaimed_, pointer_.get()};
    if (pointer_) pointer_->sending = true;
    const SubstituteClipboard clipboard(state, clipboard_.get());
    return detail::publicOperation(&state, [&] { return action(state); });
}

Result TestingSession::keyDown(KeyPress key) const {
    return routeInput([key](detail::UiState& state) { return state.keyDown(key); });
}

Result TestingSession::keyUp(Key key) const {
    return routeInput([key](detail::UiState& state) { return state.keyUp(key); });
}

Result TestingSession::textInput(std::u16string_view text) const {
    return routeInput([text](detail::UiState& state) { return state.textInput(text); });
}
}
