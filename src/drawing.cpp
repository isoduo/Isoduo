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
    for (const auto& [id, instance] : instances_)
        if (auto* area = dynamic_cast<DrawingAreaState*>(instance.state.get()); area && predicate(id, *area)) return true;
    return false;
}
template <class Visit> void UiState::eachDrawing(Visit visit) const {
    anyDrawing([&](const Id& id, DrawingAreaState& area) { visit(id, area); return false; });
}

// ---- Every drawing area of the UI environment.
void UiState::invalidateDrawings() {
    eachDrawing([](const Id&, DrawingAreaState& area) {
        if (area.draw) area.content.pending = true;
    });
}

bool UiState::drawingsPending() const {
    return anyDrawing([](const Id&, const DrawingAreaState& area) { return area.draw && area.content.pending; });
}

void UiState::arrangeDrawing(const Placement& placement, const Appearance& appearance, float scale, LayoutMeasure& measure) {
    auto* entry = instanceState<DrawingAreaState>(placement.id);
    if (!entry || removalPending(placement.id)) return;
    auto& area = *entry;
    const auto bounds = placement.bounds;
#ifndef NDEBUG
    if (bounds.h == 0 && !area.diagnosedHeight) {
        area.diagnosedHeight = true;
        recordDiagnostic(placement.id + " needs layout::drawingArea with a positive height");
    }
#endif
    if (!area.draw || stopped() || rendererFailed_) return;
    DipSize size{bounds.w / scale, bounds.h / scale};
    if (area.scale != scale || area.content.size != size) area.content.pending = true;
    auto visible = intersect(bounds, placement.clip);
    if (windowHidden_ || !area.content.pending || visible.w <= 0 || visible.h <= 0) return;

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
    if (auto answer = callApplication(Contain{}, std::array<bool*, 0>{}, [&] { return area.draw.get()(env); }))
        result = std::move(*answer);
    else
        result.status = Status::failed;
    if (callbackFailed || stopped()) result.status = Status::failed;
    area.scale = scale;
    area.content = {result ? DrawingStatus::drawn : DrawingStatus::failed, false, size, {}};
    area.primitives.clear();
    if (!result) {
        recordDiagnostic(placement.id + " drawing failed");
        return;
    }
    area.content.commands = std::move(*commands);
    commands.reset();
    // Preserve the original corners when a rounded shape extends beyond the clip.
    // Leave integer headroom for edge differences and translation into client coordinates.
    auto edge = [scale](double dip) {
        constexpr double limit = std::numeric_limits<int>::max() / 4;
        return static_cast<int>(std::clamp(std::round(dip * scale), -limit, limit));
    };
    auto flatten = [&](auto& visit, const std::vector<DrawingCommand>& list, Rect clip) -> void {
        for (const auto& command : list) {
            auto r = command.rect;
            int left = edge(r.x), top = edge(r.y);
            Rect rect{left, top, edge(double(r.x) + r.w) - left, edge(double(r.y) + r.h) - top};
            auto visibleRect = intersect(rect, clip);
            if (visibleRect.w <= 0 || visibleRect.h <= 0) continue;
            if (command.kind == DrawingCommandKind::clip) {
                visit(visit, command.children, visibleRect);
            } else if (command.kind == DrawingCommandKind::drawText) {
                auto layout = layoutDrawingText(measure, placement.textSize, scale, command.text, command.style, r.w);
                layout.x = std::round(double(r.x) * scale);
                layout.y = std::round(double(r.y) * scale);
                area.primitives.push_back({rect, visibleRect, 0, command.color, command.opacity, std::move(layout)});
            } else {
                int radius = std::min({edge(command.radius), rect.w / 2, rect.h / 2});
                area.primitives.push_back({radius ? rect : visibleRect, clip, radius, command.color, command.opacity});
            }
        }
    };
    flatten(flatten, area.content.commands, {0, 0, bounds.w, bounds.h});
}

bool UiState::hasFrameRequests() const {
    return anyDrawing([](const Id&, const DrawingAreaState& area) { return area.request != 0; });
}

bool UiState::framesReady() const {
    if (stopped() || windowHidden_ || rendererFailed_) return false;
    return anyDrawing([&](const Id& id, const DrawingAreaState& area) {
        return (area.admitted || area.request) && semanticBounds_.contains(id);
    });
}

Result UiState::dispatchFrames() {
    if (dispatchingFrames_) return {Status::busy, u"Frame in progress"};
    if (!framesReady()) return {};
    std::vector<std::pair<std::uint64_t, Id>> batch;
    eachDrawing([&](const Id& id, DrawingAreaState& area) {
        if (!area.request || !semanticBounds_.contains(id)) return;
        area.admitted = std::exchange(area.request, 0);
        batch.emplace_back(area.admitted, id);
    });
    std::sort(batch.begin(), batch.end());
    dispatchingFrames_ = true;
    for (const auto& [ticket, id] : batch) {
        auto* area = instanceState<DrawingAreaState>(id);
        if (!area || area->admitted != ticket || removalPending(id)) continue;
        if (windowHidden_ || rendererFailed_ || !semanticBounds_.contains(id)) {
            area->request = std::exchange(area->admitted, 0);
            continue;
        }
        std::weak_ptr<void> lifetime = componentLifetime(id);
        auto callback = area->frame.get();
        area->admitted = 0;
        Result result;
        if (auto answer = callApplication(Stop{"dispatchFrames: frame callback"}, std::array<bool*, 0>{},
                                          [&] { return (*callback)({frameTime_, motionPreference()}); }))
            result = std::move(*answer);
        if (stopped()) break;
        if (!result) {
            // The callback may have removed the area: look it up again.
            if (auto* current = instanceState<DrawingAreaState>(id); current && !lifetime.expired()) current->request = 0;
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
        auto result = detail::UiState::callApplication(detail::Contain{}, std::array<bool*, 0>{},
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
