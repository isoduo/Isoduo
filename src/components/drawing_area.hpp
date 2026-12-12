#pragma once
// The state of a drawing area: the drawing module (drawing_area.cpp) keeps and changes it through the component context, and
// the shared UI foundation (drawing.cpp) visits every drawing area's state to arrange, draw and deliver frames.
#include "../core_types.hpp"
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
    StoredCallback<std::function<Result(const DrawingEnvironment&)>> draw;
    StoredCallback<std::shared_ptr<std::function<Result(const FrameInfo&)>>> frame;  // shared: a running callback may replace itself
    std::uint64_t request = 0, admitted = 0;  // tickets of the frame asked for and of the one in the running batch
    DrawingContent content;
    std::vector<DrawingPrimitive> primitives;
    float scale = 0;
    bool diagnosedHeight = false;
};
}
