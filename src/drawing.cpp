// The shared UI foundation's side of the drawing area: the UiState members that visit every drawing area (redraw
// invalidation, drawing during arrange and the frame callbacks) and the drawing environment an application's draw callback
// receives. The component type, its operations and its handle are in components/drawing_area.cpp.
#include "components/drawing_area.hpp"
#include "core_internal.hpp"
#include <cmath>
#include <limits>

namespace isoduo {
namespace detail {
namespace {
DrawingTextLayout layoutDrawingText(LayoutMeasure& measure, int bodySize, float scale,
        std::u16string_view text, DrawingTextStyle style, std::optional<float> width) {
    DrawingTextLayout layout;
    layout.pixels = style.size == DrawingTextSize::caption ? std::max(1, bodySize * 7 / 8) : bodySize;
    layout.lineHeight = measure.lineHeight(layout.pixels);
    const int limit = std::numeric_limits<int>::max();
    const int wrapWidth = width ? static_cast<int>(std::min<double>(limit, std::round(double(*width) * scale))) : limit;
    layout.face = {style.bold, style.italic};
    layout.lines = wrapStyled(measure, text, layout.pixels, wrapWidth, layout.face);
    for (const auto& line : layout.lines)
        layout.width = std::max(layout.width, measure.measure(line, layout.pixels, layout.face).width);
    return layout;
}
struct ActiveFlag {
    explicit ActiveFlag(bool& flag) : active(flag) { active = true; }
    ~ActiveFlag() { active = false; }
    bool& active;
};

bool validDrawingRect(DipRect rect) {
    return std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.w) && std::isfinite(rect.h)
        && rect.w >= 0 && rect.h >= 0;
}
}

// Whether any drawing area, in id order, answers true; and each of them in turn.
template <class Predicate> bool UiState::anyDrawing(Predicate predicate) const {
    return components_.anyById([&](const Id& id, const ComponentStore::Record& record) {
        const auto* area = ComponentRead::Instance(record.state.get()).state<DrawingAreaState>();
        return area && predicate(id, *area);
    });
}
template <class Visit> void UiState::eachDrawing(Visit visit) {
    const auto borrow = borrowComponent("drawing-area traversal");
    components_.visitById([&](const Id& id, ComponentStore::Record& record) {
        if (auto* area = ComponentWrite::Instance(record.state.get()).state<DrawingAreaState>()) visit(id, *area);
    });
}

// ---- Every drawing area of the UI environment.
void UiState::invalidateDrawings() {
    eachDrawing([](const Id&, DrawingAreaState& area) { area.invalidate(); });
}

bool UiState::drawingsPending() const {
    return anyDrawing([](const Id&, const DrawingAreaState& area) { return area.pending(); });
}

void UiState::arrangeDrawing(const Placement& placement, const Appearance& appearance, float scale, LayoutMeasure& measure) {
    const auto* handle = std::get_if<DrawingAreaHandle>(&placement.component);
    if (!handle || handle->ui_ != this || drawing_ || stopped()) return;
    const ComponentIdentity identity(handle->id_, handle->lifetime_);
    const auto bounds = placement.bounds;
    const auto visible = intersect(bounds, placement.clip);
    const DipSize size{bounds.w / scale, bounds.h / scale};

    auto update = [&](std::string_view site, auto&& local) {
        return withComponentWrite(identity, site, [&](ComponentStore::Record& component) -> Result {
            ComponentWrite::Instance instance(component.state.get());
            auto* area = instance.state<DrawingAreaState>();
            if (!area) throw std::logic_error("Placed component has no drawing area state");
            local(component, *area);
            return {};
        });
    };

    bool pending = false;
#ifndef NDEBUG
    bool diagnoseHeight = false;
#endif
    if (!update("arrangeDrawing: check redraw", [&](const Component&, DrawingAreaState& area) {
#ifndef NDEBUG
        diagnoseHeight = bounds.h == 0 && area.diagnoseHeight();
#endif
        pending = area.hasDrawing() && !rendererFailed_ && area.needsDrawing(size, scale);
    })) return;
#ifndef NDEBUG
    if (diagnoseHeight) recordDiagnostic(placement.id + " needs layout::drawingArea with a positive height");
#endif
    if (windowHidden_ || !pending || visible.w <= 0 || visible.h <= 0) return;

    DrawingEnvironment env;
    env.motionPreference_ = motionPreference();
    env.measure_ = &measure;
    env.textSize_ = placement.textSize;
    env.size_ = size;
    env.scale_ = scale;
    env.palette_ = effectivePalette(appearance);
    if (windowHidden_ || rendererFailed_) return;
    env.variant_ = presentation_.variant;

    std::shared_ptr<DrawingAreaState::Draw> draw;
    if (!update("arrangeDrawing: take drawing", [&](const Component& component, DrawingAreaState& area) {
        if (area.hasDrawing() && area.needsDrawing(size, scale)) draw = area.draw.get();
        env.enabled_ = component.enabled;
    }) || !draw) return;

    auto commands = std::make_shared<std::vector<DrawingCommand>>();
    env.commands_ = commands;
    env.state_ = this;
    env.componentId_ = placement.id;
    bool callbackFailed = false;
    env.callbackFailed_ = &callbackFailed;
    const ActiveFlag drawingScope(drawing_);
    auto result = callApplication(Contain{}, std::array<bool*, 0>{}, retainApplication(draw, env));
    if (stopped()) return;

    DrawingContent content{DrawingStatus::failed, false, size, {}};
    std::shared_ptr<const std::vector<DrawingPrimitive>> primitives;
    if (result && *result && !callbackFailed) {
        content.status = DrawingStatus::drawn;
        content.commands = std::move(*commands);
        commands.reset();
        auto layoutText = [&](const DrawingCommand& command) {
            return layoutDrawingText(measure, placement.textSize, scale, command.text, command.style, command.rect.w);
        };
        primitives = std::make_shared<const std::vector<DrawingPrimitive>>(
            DrawingAreaState::flatten(content.commands, bounds, scale, layoutText));
    }
    if (!update("arrangeDrawing: publish content", [&](const Component&, DrawingAreaState& area) {
        area.scale = scale;
        area.content = std::move(content);
        area.primitives = std::move(primitives);
    })) return;
    if (!result || !*result || callbackFailed) recordDiagnostic(placement.id + " drawing failed");
}

bool UiState::hasFrameRequests() const {
    return anyDrawing([](const Id&, const DrawingAreaState& area) { return area.requested(); });
}

void UiState::discardFrameRequests() noexcept {
    eachDrawing([](const Id&, DrawingAreaState& area) { area.admitted = area.request = 0; });
}

bool UiState::framesReady() const {
    if (stopped() || windowHidden_ || rendererFailed_) return false;
    return anyDrawing([&](const Id& id, const DrawingAreaState& area) {
        return area.framePending() && semanticBounds_.contains(id) && !removalPending(id);
    });
}

Result UiState::dispatchFrames() {
    if (dispatchingFrames_) return {Status::busy, u"Frame in progress"};
    if (!framesReady()) return {};
    struct Request {
        std::uint64_t ticket;
        ComponentIdentity area;
    };
    std::vector<Request> batch;
    eachDrawing([&](const Id& id, DrawingAreaState& area) {
        if (area.requested() && semanticBounds_.contains(id) && !removalPending(id)) {
            auto identity = ComponentIdentity(id, componentLifetime(id));
            batch.push_back({area.admitFrame(), std::move(identity)});
        }
    });
    std::ranges::sort(batch, {}, &Request::ticket);
    const ActiveFlag dispatchScope(dispatchingFrames_);
    for (const auto& [ticket, identity] : batch) {
        if (stopped()) break;
        const auto& id = identity.id_;
        std::shared_ptr<DrawingAreaState::Frame> callback;
        if (!withComponentWrite(identity, "dispatchFrames: decide request", [&](ComponentStore::Record& component) -> Result {
            ComponentWrite::Instance instance(component.state.get());
            auto* area = instance.state<DrawingAreaState>();
            if (!area || !area->admittedFrame(ticket)) return {};
            if (windowHidden_ || rendererFailed_ || !semanticBounds_.contains(id))
                area->deferFrame();
            else
                callback = area->takeFrame();
            return {};
        }) || !callback) continue;

        const FrameInfo frame{frameTime_, motionPreference()};
        auto result = callApplication(Stop{"dispatchFrames: frame callback"}, std::array<bool*, 0>{},
                                      retainApplication(callback, frame));
        if (stopped()) break;
        if (result && !*result) {
            // A failed callback withdraws any continuation of this area, even after callback replacement.
            withComponentWrite(identity, "dispatchFrames: discard failed continuation", [&](ComponentStore::Record& component) -> Result {
                ComponentWrite::Instance instance(component.state.get());
                if (auto* area = instance.state<DrawingAreaState>()) area->discardRequest();
                return {};
            });
            recordDiagnostic(id + " frame callback failed");
        }
    }
    return stopped() ? Result{Status::failed, u"Frame callback stopped UI"} : Result{};
}
}

// ---- The drawing environment, which lasts as long as one draw callback.
Result DrawingEnvironment::access() const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Drawing requires the UI thread"};
    if (commands_.expired()) return {Status::notFound, u"Drawing has finished"};
    return {};
}
detail::UiState* DrawingEnvironment::activeState() const noexcept {
    return std::this_thread::get_id() == owner_ && !commands_.expired() ? state_ : nullptr;
}
Query<DipSize> DrawingEnvironment::measureText(std::u16string_view text, DrawingTextStyle style, std::optional<float> width) const {
    return detail::publicOperation(activeState(), [&]() -> Query<DipSize> {
        if (auto result = access(); !result) return {result.status, result.message, {}};
        if (!validMultiLine(text) || (width && (!std::isfinite(*width) || *width < 0))) {
            auto result = state_->rejectUsage("DrawingEnvironment::measureText",
                u"Measurement requires valid UTF-16 text and finite nonnegative wrap width", componentId_);
            return {result.status, std::move(result.message), {}};
        }
        const std::u16string ownedText(text);
        auto layout = detail::layoutDrawingText(*measure_, textSize_, scale_, ownedText, style, width);
        return {Status::ok, {}, DipSize{layout.width / scale_, float(layout.lines.size()) * layout.lineHeight / scale_}};
    });
}
Result DrawingEnvironment::drawText(std::u16string_view text, DipRect rect, DrawingTextStyle style, Color color, unsigned char opacity) const {
    return detail::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!validMultiLine(text) || !detail::validDrawingRect(rect))
            return state_->rejectUsage("DrawingEnvironment::drawText",
                u"Drawing text requires valid UTF-16 text and a finite rectangle with nonnegative dimensions", componentId_);
        commands->push_back({DrawingCommandKind::drawText, rect, color, opacity, 0, {}, std::u16string(text), style});
        return {};
    });
}
Result DrawingEnvironment::clip(DipRect rect, const std::function<Result(const DrawingEnvironment&)>& draw) const {
    return detail::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!detail::validDrawingRect(rect) || !draw)
            return state_->rejectUsage("DrawingEnvironment::clip",
                u"Clipping requires a finite rectangle with nonnegative dimensions and a draw callback", componentId_);

        // All copies of the environment write to the active block, including a captured outer environment.
        DrawingCommand block{DrawingCommandKind::clip, rect, {}};
        commands->swap(block.children);
        auto result = state_->callApplication(detail::Contain{}, std::array<bool*, 0>{},
                                                       [&] { return draw(*this); });
        commands->swap(block.children);
        if (!result) {
            *callbackFailed_ = true;
            return {Status::failed, {}};
        }
        commands->push_back(std::move(block));
        return std::move(*result);
    });
}

Result DrawingEnvironment::roundedRect(DipRect rect, float radius, Color color, unsigned char opacity) const {
    return detail::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!detail::validDrawingRect(rect) || !std::isfinite(radius) || radius < 0)
            return state_->rejectUsage("DrawingEnvironment::roundedRect",
                u"Rounded rectangles require finite coordinates and nonnegative finite dimensions and radius", componentId_);
        commands->push_back({DrawingCommandKind::roundedRect, rect, color, opacity, radius});
        return {};
    });
}

Result DrawingEnvironment::fillRect(DipRect rect, Color color, unsigned char opacity) const {
    return detail::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!detail::validDrawingRect(rect))
            return state_->rejectUsage("DrawingEnvironment::fillRect",
                u"Drawing rectangles require finite coordinates and nonnegative finite dimensions", componentId_);
        commands->push_back({DrawingCommandKind::fillRect, rect, color, opacity});
        return {};
    });
}

}
