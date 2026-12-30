// The drawing area component type module (module.hpp says what a module holds). Its state is in drawing_area.hpp. The
// code that visits every drawing area and the drawing environment is the shared UI foundation's (drawing.cpp).
#include "module.hpp"
#include "drawing_area.hpp"
#include <cmath>
#include <limits>

namespace isoduo {
namespace detail {
std::vector<DrawingPrimitive> DrawingAreaState::flatten(const std::vector<DrawingCommand>& commands, Rect bounds,
        float pixelScale, StepRef<DrawingTextLayout(const DrawingCommand&)> layoutText) {
    std::vector<DrawingPrimitive> primitives;
    // Preserve the original corners when a rounded shape extends beyond the clip.
    // Leave integer headroom for edge differences and translation into client coordinates.
    auto edge = [pixelScale](double dip) {
        constexpr double limit = std::numeric_limits<int>::max() / 4;
        return static_cast<int>(std::clamp(std::round(dip * pixelScale), -limit, limit));
    };
    auto visitCommands = [&](auto& visit, const std::vector<DrawingCommand>& list, Rect clip) -> void {
        for (const auto& command : list) {
            auto r = command.rect;
            int left = edge(r.x), top = edge(r.y);
            Rect rect{left, top, edge(double(r.x) + r.w) - left, edge(double(r.y) + r.h) - top};
            auto visibleRect = intersect(rect, clip);
            if (visibleRect.w <= 0 || visibleRect.h <= 0) continue;
            if (command.kind == DrawingCommandKind::clip) {
                visit(visit, command.children, visibleRect);
            } else if (command.kind == DrawingCommandKind::drawText) {
                auto layout = layoutText(command);
                layout.x = std::round(double(r.x) * pixelScale);
                layout.y = std::round(double(r.y) * pixelScale);
                primitives.push_back({rect, visibleRect, 0, command.color, command.opacity, std::move(layout)});
            } else {
                int radius = std::min({edge(command.radius), rect.w / 2, rect.h / 2});
                primitives.push_back({radius ? rect : visibleRect, clip, radius, command.color, command.opacity});
            }
        }
    };
    visitCommands(visitCommands, commands, {0, 0, bounds.w, bounds.h});
    return primitives;
}

template <> struct TypeModule<DrawingAreaHandle> {
    using State = DrawingAreaState;
    // ---- Operations. Each declaration borrows its arguments until it has run.
    // `readOnly` operations only ask for work, so a failed renderer does not refuse them.
    template <class Apply> static auto configured(std::string_view name, bool readOnly, Apply apply) {
        return Operation{name,
            [readOnly](const ComponentRead& c, const UsageError&) { return c.configurationAccess(readOnly); },
            std::move(apply)};
    }
    template<class Local>
    static Result inspect(const ComponentRead& c, std::string_view site, Local&& local) {
        return c.inspectInstance(site, [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto* area = instance.state<State>();
            if (!area) throw std::logic_error("Component has no drawing area state");
            return local(*area);
        });
    }
    template<class Local>
    static Result update(ComponentWrite& c, std::string_view site, Local&& local) {
        return c.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
            auto* area = instance.state<State>();
            if (!area) throw std::logic_error("Component has no drawing area state");
            local(*area);
            return {};
        });
    }
    static auto onDraw(State::Draw& draw) {
        return configured("DrawingAreaHandle::onDraw", false, [&draw](ComponentWrite& c) -> Result {
            auto replacement = shareForReplacement(std::move(draw));
            std::shared_ptr<State::Draw> displaced;
            if (auto result = update(c, "DrawingAreaHandle::onDraw", [&](State& area) {
                displaced = std::exchange(area.draw.get(), std::move(replacement));
                if (area.draw) area.content.pending = true;
                else {
                    area.content = {};
                    area.primitives.reset();
                }
            }); !result) return result;
            c.invalidate();
            return {};
        });
    }
    static auto onFrame(State::Frame& callback) {
        return configured("DrawingAreaHandle::onFrame", false, [&callback](ComponentWrite& c) -> Result {
            auto replacement = shareForReplacement(std::move(callback));
            std::shared_ptr<State::Frame> displaced;
            if (auto result = update(c, "DrawingAreaHandle::onFrame", [&](State& area) {
                displaced = std::exchange(area.frame.get(), std::move(replacement));
                if (!area.frame) area.admitted = area.request = 0;
            }); !result) return result;
            c.scheduleFrames();
            return {};
        });
    }
    static auto requestFrame() {
        return Operation{"DrawingAreaHandle::requestFrame",
            [](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(true); !access) return access;
                bool registered = false;
                if (auto result = inspect(c, "DrawingAreaHandle::requestFrame", [&](const State& area) -> Result {
                    registered = bool(area.frame);
                    return {};
                }); !result) return result;
                return registered ? Result{} : usage(u"No frame callback registered");
            },
            [](ComponentWrite& c) -> Result {
                bool accepted = false;
                if (auto result = update(c, "DrawingAreaHandle::requestFrame", [&](State& area) {
                    if (area.request) return;
                    area.request = c.nextFrameRequest();
                    accepted = true;
                }); !result) return result;
                if (accepted) c.scheduleFrames();
                return {};
            }};
    }
    static auto cancelFrame() {
        return configured("DrawingAreaHandle::cancelFrame", true, [](ComponentWrite& c) -> Result {
            if (auto result = update(c, "DrawingAreaHandle::cancelFrame", [](State& area) {
                area.admitted = area.request = 0;
            }); !result) return result;
            c.scheduleFrames();
            return {};
        });
    }
    static auto requestRedraw() {
        return configured("DrawingAreaHandle::requestRedraw", true, [](ComponentWrite& c) -> Result {
            bool invalidate = false;
            if (auto result = update(c, "DrawingAreaHandle::requestRedraw", [&](State& area) {
                if (!area.draw || area.content.pending) return;
                area.content.pending = true;
                invalidate = true;
            }); !result) return result;
            if (invalidate) c.invalidate();
            return {};
        });
    }
    static auto enable(bool enabled) {
        return configured("DrawingAreaHandle::enable", false, [enabled](ComponentWrite& c) -> Result {
            if (c.component().enabled == enabled) return {};
            c.enable(enabled);
            auto repaint = update(c, "DrawingAreaHandle::enable", [](State& area) {
                area.content.pending = bool(area.draw);
            });
            if (repaint) c.invalidate();
            // The enable completed before reentry, even if the original area no longer needs a repaint.
            return repaint.status == Status::notFound ? Result{} : repaint;
        });
    }
    static Query<DrawingContent> content(const ComponentRead& c) {
        if (auto r = c.configurationAccess(true); !r) return {r.status, r.message, {}};
        DrawingContent content;
        if (auto result = inspect(c, "DrawingAreaHandle::content", [&](const State& area) -> Result {
            content = area.content;
            return {};
        }); !result) return {result.status, std::move(result.message), {}};
        return {Status::ok, {}, std::move(content)};
    }
    // The fields of ComponentConfig a drawing area has no use for.
    static Result supported(const ComponentConfig& component) {
        const ComponentConfig defaults{};
        if (!component.value.empty() || component.readOnly || component.checked || !component.target.empty() ||
            component.labelKind != defaults.labelKind || component.maxLength != defaults.maxLength || component.multiline ||
            component.visibleLines != defaults.visibleLines || component.writingMode != defaults.writingMode ||
            component.verticalDigits != defaults.verticalDigits || component.rich)
            return {Status::invalidValue, u"config contains fields a drawing area does not support"};
        return {};
    }
};

namespace {
using Module = TypeModule<DrawingAreaHandle>;
using S = ComponentState;
class DrawingArea final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    std::string_view name() const override { return "drawingArea"; }
    Role role() const override { return Role::drawingArea; }
    bool acceptsContextMenu() const override { return false; }
    bool handlesKey(const ComponentRead&, KeyPress) const override { return false; }
    void describe(const ComponentRead&, ComponentSnapshot& snapshot) const override {
        snapshot.value.clear();
        snapshot.readOnly = false;
    }
    bool requiresTypedCreation() const override { return true; }
    bool canFocus() const override { return false; }
    bool acceptsPointer() const override { return false; }
    bool acceptsError() const override { return false; }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled}); }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<DrawingAreaHandle>(); }
    void arrange(ComponentLayout& c) const override {
        c.placement.bounds = {0, 0, c.width, c.drawingHeight};
    }
    void paint(ComponentPaint& c) const override {
        std::shared_ptr<const std::vector<DrawingPrimitive>> primitives;
        if (!Module::inspect(c.read(), "DrawingArea::paint", [&](const Module::State& area) -> Result {
            primitives = area.primitives;
            return {};
        }) || !primitives) return;
        auto translate = [&](Rect rect) {
            rect.x += c.placement.bounds.x;
            rect.y += c.placement.bounds.y;
            return rect;
        };
        for (const auto& primitive : *primitives) {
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
}

// ---- The public interface: creation and the typed handle.
using DrawingAreaModule = detail::TypeModule<DrawingAreaHandle>;
Query<DrawingAreaHandle> Ui::addDrawingArea(ComponentConfig config) {
    return detail::addChecked<DrawingAreaHandle>(state_.get(), ComponentKind::drawingArea, std::move(config),
        "Ui::addDrawingArea", [](const detail::Component& component) { return DrawingAreaModule::supported(component); });
}
Result DrawingAreaHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result DrawingAreaHandle::onDraw(std::function<Result(const DrawingEnvironment&)> draw) const {
    return detail::execute(*this, DrawingAreaModule::onDraw(draw));
}
Result DrawingAreaHandle::onFrame(std::function<Result(const FrameInfo&)> callback) const {
    return detail::execute(*this, DrawingAreaModule::onFrame(callback));
}
Result DrawingAreaHandle::requestFrame() const {
    return detail::execute(*this, DrawingAreaModule::requestFrame());
}
Result DrawingAreaHandle::cancelFrame() const {
    return detail::execute(*this, DrawingAreaModule::cancelFrame());
}
Result DrawingAreaHandle::requestRedraw() const {
    return detail::execute(*this, DrawingAreaModule::requestRedraw());
}
Result DrawingAreaHandle::enable(bool enabled) const {
    return detail::execute(*this, DrawingAreaModule::enable(enabled));
}
Query<DrawingContent> DrawingAreaHandle::content() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) { return DrawingAreaModule::content(c); });
}
Query<ComponentSnapshot> DrawingAreaHandle::describe() const {
    return detail::describeOf(*this);
}
}
#include "component_wall.hpp"
