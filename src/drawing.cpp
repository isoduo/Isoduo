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
    auto* entry = instanceState<DrawingAreaState>(placement.id);
    if (!entry || removalPending(placement.id)) return;
    auto& area = *entry;
    const auto bounds = placement.bounds;
#ifndef NDEBUG
    if (bounds.h == 0 && area.diagnoseHeight()) {
        recordDiagnostic(placement.id + " needs layout::drawingArea with a positive height");
    }
#endif
    if (!area.hasDrawing() || stopped() || rendererFailed_) return;
    DipSize size{bounds.w / scale, bounds.h / scale};
    const bool pending = area.needsDrawing(size, scale);
    auto visible = intersect(bounds, placement.clip);
    if (windowHidden_ || !pending || visible.w <= 0 || visible.h <= 0) return;

    DrawingEnvironment env;
    env.motionPreference_ = motionPreference();
    env.measure_ = &measure;
    env.textSize_ = placement.textSize;
    env.size_ = size;
    env.scale_ = scale;
    env.palette_ = effectivePalette(appearance);
    if (stopped()) return;
    env.variant_ = presentation_.variant;
    env.enabled_ = find(placement.id)->enabled;
    auto commands = std::make_shared<std::vector<DrawingCommand>>();
    env.commands_ = commands;
    env.state_ = this;
    env.componentId_ = placement.id;
    bool callbackFailed = false;
    env.callbackFailed_ = &callbackFailed;
    Result result;
    drawing_ = true;
    struct EndDrawing {
        bool& drawing;
        ~EndDrawing() { drawing = false; }
    } endDrawing{drawing_};
    if (auto answer = callApplication(Contain{}, std::array<bool*, 0>{}, [&] { return area.paint(env); }))
        result = std::move(*answer);
    else
        result.status = Status::failed;
    if (callbackFailed || stopped()) result.status = Status::failed;
    area.finishDrawing(result ? DrawingStatus::drawn : DrawingStatus::failed, size, scale);
    if (!result) {
        recordDiagnostic(placement.id + " drawing failed");
        return;
    }
    area.retain(commands, bounds, [&](const DrawingCommand& command) {
        return layoutDrawingText(measure, placement.textSize, scale, command.text, command.style, command.rect.w);
    });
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
        return area.framePending() && semanticBounds_.contains(id);
    });
}

Result UiState::dispatchFrames() {
    if (dispatchingFrames_) return {Status::busy, u"Frame in progress"};
    if (!framesReady()) return {};
    std::vector<std::pair<std::uint64_t, Id>> batch;
    eachDrawing([&](const Id& id, DrawingAreaState& area) {
        if (area.requested() && semanticBounds_.contains(id)) batch.emplace_back(area.admitFrame(), id);
    });
    std::sort(batch.begin(), batch.end());
    dispatchingFrames_ = true;
    for (const auto& [ticket, id] : batch) {
        auto* area = instanceState<DrawingAreaState>(id);
        if (!area || !area->admittedFrame(ticket) || removalPending(id)) continue;
        if (windowHidden_ || rendererFailed_ || !semanticBounds_.contains(id)) {
            area->deferFrame();
            continue;
        }
        std::weak_ptr<void> lifetime = componentLifetime(id);
        auto callback = area->takeFrame();
        Result result;
        if (auto answer = callApplication(Stop{"dispatchFrames: frame callback"}, std::array<bool*, 0>{},
                                          [&] { return (*callback)({frameTime_, motionPreference()}); }))
            result = std::move(*answer);
        if (stopped()) break;
        if (!result) {
            // The callback may have removed the area: look it up again.
            if (auto* current = instanceState<DrawingAreaState>(id); current && !lifetime.expired()) current->discardRequest();
            recordDiagnostic(id + " frame callback failed");
        }
    }
    dispatchingFrames_ = false;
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
        auto layout = detail::layoutDrawingText(*measure_, textSize_, scale_, text, style, width);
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
