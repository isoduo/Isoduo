#pragma once
// The state of a drawing area: the drawing module (drawing_area.cpp) keeps and changes it through the component context, and
// the shared UI foundation (drawing.cpp) visits every drawing area's state to arrange, draw and deliver frames.
#include "../component_context.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace isoduo::detail {
struct DrawingTextLayout {
    std::vector<std::u16string> lines;
    int pixels = 0, lineHeight = 0;
    double x = 0, y = 0;
    FontStyle face{};
    float width = 0;
};
// One retained command flattened into client pixels relative to the area.
struct DrawingPrimitive {
    Rect rect, clip;
    int radius;
    Color color;
    unsigned char opacity;
    std::optional<DrawingTextLayout> text{};
};
// The callbacks, the retained drawing and the frame request. There is no source subscription to end.
struct DrawingAreaState final : InstanceState {
    using Draw = std::function<Result(const DrawingEnvironment&)>;
    using Frame = std::function<Result(const FrameInfo&)>;
    StoredCallback<std::shared_ptr<Draw>> draw;
    StoredCallback<std::shared_ptr<Frame>> frame;
    std::uint64_t request = 0, admitted = 0;  // tickets of the frame asked for and of the one in the running batch
    DrawingContent content;
    std::shared_ptr<const std::vector<DrawingPrimitive>> primitives;
    float scale = 0;
    bool diagnosedHeight = false;

    void invalidate() { if (draw) content.pending = true; }
    bool pending() const { return draw && content.pending; }
    bool diagnoseHeight() { return !std::exchange(diagnosedHeight, true); }
    bool hasDrawing() const { return bool(draw); }
    bool needsDrawing(DipSize size, float nextScale) {
        if (scale != nextScale || content.size != size) content.pending = true;
        return content.pending;
    }
    static std::vector<DrawingPrimitive> flatten(const std::vector<DrawingCommand>& commands, Rect bounds, float scale,
        StepRef<DrawingTextLayout(const DrawingCommand&)> layoutText);

    // A new request made during a batch belongs to the next one. The batch's ticket may be cancelled
    // or deferred before its turn, and the callback may replace itself while running.
    bool requested() const { return request != 0; }
    bool framePending() const { return admitted || request; }
    std::uint64_t admitFrame() {
        admitted = std::exchange(request, 0);
        return admitted;
    }
    bool admittedFrame(std::uint64_t ticket) const { return admitted == ticket; }
    void deferFrame() { request = std::exchange(admitted, 0); }
    auto takeFrame() {
        auto callback = frame.get();
        admitted = 0;
        return callback;
    }
    void discardRequest() { request = 0; }
};
}
