// The drawing area component type module (module.hpp says what a module holds). Besides the usual four parts it holds
// the drawing environment and the UiState members that visit every drawing area: redraw invalidation, drawing during
// arrange and the frame callbacks.
#include "module.hpp"
#include <cmath>
#include <limits>

namespace isoduo {
namespace detail {
namespace {
struct DrawingTextLayout {
    std::vector<std::u16string> lines;
    int pixels = 0, lineHeight = 0;
    double x = 0, y = 0;
    FontStyle face{};
    float width = 0;
};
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
// One retained command flattened into client pixels relative to the area.
struct DrawingPrimitive {
    Rect rect, clip;
    int radius;
    Color color;
    unsigned char opacity;
    std::optional<DrawingTextLayout> text{};
};
}

template <> struct UiState::TypeModule<DrawingAreaHandle> {
    // ---- State: the callbacks, the retained drawing and the frame request. There is no source subscription to end.
    struct State final : InstanceState {
        std::function<Result(const DrawingEnvironment&)> draw;
        std::shared_ptr<std::function<Result(const FrameInfo&)>> frame;  // shared: a running callback may replace itself
        std::uint64_t request = 0, admitted = 0;  // tickets of the frame asked for and of the one in the running batch
        DrawingContent content;
        std::vector<DrawingPrimitive> primitives;
        float scale = 0;
        bool diagnosedHeight = false;
    };
    static State& state(UiState& ui, std::string_view id) {
        auto* area = ui.instanceState<State>(id);
        if (!area) throw std::logic_error("Component has no drawing area state");
        return *area;
    }
    // Whether any drawing area, in id order, answers true.
    template <class Predicate> static bool any(const UiState& ui, Predicate predicate) {
        for (const auto& [id, instance] : ui.instances_)
            if (auto* area = dynamic_cast<State*>(instance.state.get()); area && predicate(id, *area)) return true;
        return false;
    }
    template <class Visit> static void each(const UiState& ui, Visit visit) {
        any(ui, [&](const Id& id, State& area) { visit(id, area); return false; });
    }
    // ---- Operations. Each declaration borrows its id until it has run.
    // `readOnly` operations only ask for work, so a failed renderer does not refuse them.
    template <class Apply> static auto configured(std::string_view name, const Id& id, bool readOnly, Apply apply) {
        return Operation{name,
            [&id, readOnly](UiState& ui, const UsageError&) { return ui.configurationAccess(id, readOnly); },
            std::move(apply)};
    }
    static auto onDraw(const Id& id, std::function<Result(const DrawingEnvironment&)>& draw) {
        return configured("DrawingAreaHandle::onDraw", id, false, [&id, &draw](UiState& ui) -> Result {
            auto& area = state(ui, id);
            area.draw = std::move(draw);
            if (area.draw) area.content.pending = true;
            else {
                area.content = {};
                area.primitives.clear();
            }
            ui.invalidate();
            return {};
        });
    }
    static auto onFrame(const Id& id, std::function<Result(const FrameInfo&)>& callback) {
        return configured("DrawingAreaHandle::onFrame", id, false, [&id, &callback](UiState& ui) -> Result {
            auto& area = state(ui, id);
            area.frame = callback ? std::make_shared<std::function<Result(const FrameInfo&)>>(std::move(callback)) : nullptr;
            if (!area.frame) area.admitted = area.request = 0;
            if (ui.scheduleFrames) ui.scheduleFrames();
            return {};
        });
    }
    static auto requestFrame(const Id& id) {
        return Operation{"DrawingAreaHandle::requestFrame",
            [&id](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id, true); !access) return access;
                if (!state(ui, id).frame) return usage(u"No frame callback registered");
                return {};
            },
            [&id](UiState& ui) -> Result {
                auto& area = state(ui, id);
                if (!area.request) {
                    area.request = ++ui.nextRequest_;
                    if (ui.scheduleFrames) ui.scheduleFrames();
                }
                return {};
            }};
    }
    static auto cancelFrame(const Id& id) {
        return configured("DrawingAreaHandle::cancelFrame", id, true, [&id](UiState& ui) -> Result {
            auto& area = state(ui, id);
            area.admitted = area.request = 0;
            if (ui.scheduleFrames) ui.scheduleFrames();
            return {};
        });
    }
    static auto requestRedraw(const Id& id) {
        return configured("DrawingAreaHandle::requestRedraw", id, true, [&id](UiState& ui) -> Result {
            auto& area = state(ui, id);
            if (area.draw && !area.content.pending) {
                area.content.pending = true;
                ui.invalidate();
            }
            return {};
        });
    }
    static auto enable(const Id& id, bool enabled) {
        return configured("DrawingAreaHandle::enable", id, false, [&id, enabled](UiState& ui) -> Result {
            if (ui.find(id)->enabled != enabled) {
                ui.enable(id, enabled);
                auto& area = state(ui, id);
                area.content.pending = bool(area.draw);
                ui.invalidate();
            }
            return {};
        });
    }
    static Query<DrawingContent> content(UiState& ui, const Id& id) {
        if (auto r = ui.configurationAccess(id, true); !r) return {r.status, r.message, {}};
        return {Status::ok, {}, state(ui, id).content};
    }
    // The fields of ComponentConfig a drawing area has no use for.
    static Result supported(const Component& component) {
        const ComponentConfig defaults{};
        if (!component.value.empty() || component.readOnly || component.checked || !component.target.empty() ||
            component.labelKind != defaults.labelKind || component.maxLength != defaults.maxLength || component.multiline ||
            component.visibleLines != defaults.visibleLines || component.writingMode != defaults.writingMode ||
            component.verticalDigits != defaults.verticalDigits || component.rich)
            return {Status::invalidValue, u"config contains fields a drawing area does not support"};
        return {};
    }
    static DrawingAreaHandle create(UiState& ui, Component component) {
        OperationScope scope(&ui);
        const Id id = ui.addInstance(std::move(component));
        return DrawingAreaHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<DrawingAreaHandle>;
using S = ComponentState;
class DrawingArea final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    std::string_view name() const override { return "drawingArea"; }
    Role role() const override { return Role::drawingArea; }
    bool acceptsContextMenu() const override { return false; }
    bool handlesKey(const UiState&, const Component&, KeyPress) const override { return false; }
    void describe(const UiState&, const Component&, ComponentSnapshot& snapshot) const override {
        snapshot.value.clear();
        snapshot.readOnly = false;
    }
    bool requiresTypedCreation() const override { return true; }
    bool canFocus() const override { return false; }
    bool acceptsPointer() const override { return false; }
    bool acceptsError() const override { return false; }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled}); }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<DrawingAreaHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        c.placement.bounds = {0, 0, c.width, c.drawingHeight};
    }
    void paint(ComponentPaint& c) const override {
        const auto& area = Module::state(c.ui, c.placement.id);
        auto translate = [&](Rect rect) {
            rect.x += c.placement.bounds.x;
            rect.y += c.placement.bounds.y;
            return rect;
        };
        for (const auto& primitive : area.primitives) {
            const auto rect = translate(primitive.clip);
            c.clip(rect);
            if (primitive.text) {
                const auto& layout = *primitive.text;
                const double x = c.placement.bounds.x + layout.x;
                double y = c.placement.bounds.y + layout.y;
                if (x + layout.width + layout.pixels < rect.x) continue;
                for (const auto& line : layout.lines) {
                    if (y >= double(rect.y) + rect.h) break;
                    if (y + layout.lineHeight > rect.y)
                        c.drawingTextLine(line, layout.pixels, layout.face,
                            static_cast<int>(x), static_cast<int>(y), primitive.color, primitive.opacity, rect);
                    y += layout.lineHeight;
                }
            } else {
                c.overlay(translate(primitive.rect), primitive.radius, primitive.color, primitive.opacity);
            }
        }
    }
};
}
const ComponentType& drawingAreaType() {
    static const DrawingArea type;
    return type;
}

// ---- Every drawing area of the UI environment.
void UiState::invalidateDrawings() {
    Module::each(*this, [](const Id&, Module::State& area) {
        if (area.draw) area.content.pending = true;
    });
}

bool UiState::drawingsPending() const {
    return Module::any(*this, [](const Id&, const Module::State& area) { return area.draw && area.content.pending; });
}

void UiState::arrangeDrawing(const Placement& placement, const Appearance& appearance, float scale, LayoutMeasure& measure) {
    auto* entry = instanceState<Module::State>(placement.id);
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
    if (auto answer = callApplication(Contain{}, std::array<bool*, 0>{}, [&] { return area.draw(env); }))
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
    return Module::any(*this, [](const Id&, const Module::State& area) { return area.request != 0; });
}

bool UiState::framesReady() const {
    if (stopped() || windowHidden_ || rendererFailed_) return false;
    return Module::any(*this, [&](const Id& id, const Module::State& area) {
        return (area.admitted || area.request) && semanticBounds_.contains(id);
    });
}

Result UiState::dispatchFrames() {
    if (dispatchingFrames_) return {Status::busy, u"Frame in progress"};
    if (!framesReady()) return {};
    std::vector<std::pair<std::uint64_t, Id>> batch;
    Module::each(*this, [&](const Id& id, Module::State& area) {
        if (!area.request || !semanticBounds_.contains(id)) return;
        area.admitted = std::exchange(area.request, 0);
        batch.emplace_back(area.admitted, id);
    });
    std::sort(batch.begin(), batch.end());
    dispatchingFrames_ = true;
    for (const auto& [ticket, id] : batch) {
        auto* area = instanceState<Module::State>(id);
        if (!area || area->admitted != ticket || removalPending(id)) continue;
        if (windowHidden_ || rendererFailed_ || !semanticBounds_.contains(id)) {
            area->request = std::exchange(area->admitted, 0);
            continue;
        }
        std::weak_ptr<void> lifetime = componentLifetime(id);
        auto callback = area->frame;
        area->admitted = 0;
        Result result;
        if (auto answer = callApplication(Stop{"dispatchFrames: frame callback"}, std::array<bool*, 0>{},
                                          [&] { return (*callback)({frameTime_, motionPreference()}); }))
            result = std::move(*answer);
        if (stopped()) break;
        if (!result) {
            // The callback may have removed the area: look it up again.
            if (auto* current = instanceState<Module::State>(id); current && !lifetime.expired()) current->request = 0;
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
    return detail::UiState::publicOperation(activeState(), [&]() -> Query<DipSize> {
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
    return detail::UiState::publicOperation(activeState(), [&]() -> Result {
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
    return detail::UiState::publicOperation(activeState(), [&]() -> Result {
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
    return detail::UiState::publicOperation(activeState(), [&]() -> Result {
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
    return detail::UiState::publicOperation(activeState(), [&]() -> Result {
        if (auto result = access(); !result) return result;
        auto commands = commands_.lock();
        if (!detail::validDrawingRect(rect))
            return state_->rejectUsage("DrawingEnvironment::fillRect",
                u"Drawing rectangles require finite coordinates and nonnegative finite dimensions", componentId_);
        commands->push_back({DrawingCommandKind::fillRect, rect, color, opacity});
        return {};
    });
}

// ---- The public interface: creation and the typed handle.
using DrawingAreaModule = detail::UiState::TypeModule<DrawingAreaHandle>;
Query<DrawingAreaHandle> Ui::addDrawingArea(ComponentConfig config) {
    constexpr std::string_view operation = "Ui::addDrawingArea";
    return detail::UiState::publicBoundary(state_.get(), [&]() -> Query<DrawingAreaHandle> {
        detail::Component component(ComponentKind::drawingArea, std::move(config));
        if (auto admitted = detail::admitCreation(*state_, component, operation, DrawingAreaModule::supported(component));
            !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, DrawingAreaModule::create(*state_, std::move(component))};
    }, operation);
}
Result DrawingAreaHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result DrawingAreaHandle::onDraw(std::function<Result(const DrawingEnvironment&)> draw) const {
    return detail::UiState::execute(*this, DrawingAreaModule::onDraw(id_, draw));
}
Result DrawingAreaHandle::onFrame(std::function<Result(const FrameInfo&)> callback) const {
    return detail::UiState::execute(*this, DrawingAreaModule::onFrame(id_, callback));
}
Result DrawingAreaHandle::requestFrame() const {
    return detail::UiState::execute(*this, DrawingAreaModule::requestFrame(id_));
}
Result DrawingAreaHandle::cancelFrame() const {
    return detail::UiState::execute(*this, DrawingAreaModule::cancelFrame(id_));
}
Result DrawingAreaHandle::requestRedraw() const {
    return detail::UiState::execute(*this, DrawingAreaModule::requestRedraw(id_));
}
Result DrawingAreaHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, DrawingAreaModule::enable(id_, enabled));
}
Query<DrawingContent> DrawingAreaHandle::content() const {
    return detail::UiState::operate(*this, [&]() -> Query<DrawingContent> { return DrawingAreaModule::content(*ui_, id_); });
}
Query<ComponentSnapshot> DrawingAreaHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
}
