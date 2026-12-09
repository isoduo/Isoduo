#include "core_internal.hpp"
#include "layout_panel.hpp"
#include <algorithm>

// The public arrange: checks the request, refuses or stops on a bad layout and wraps the arrangement in an operation
// scope. The arrangement itself is layout.cpp.
namespace isoduo {
namespace {
using layout::Node;

std::u16string_view firstLayoutError(const Node& node, const detail::UiState& state) {
    if (!node.validationError.empty()) return node.validationError;
    if (node.kind == Node::Kind::component) {
        auto id = state.layoutId(node.component);
        if (!id || !state.find(*id)) return u"Layout component must exist in this UI";
    }
    for (const auto& child : node.children) {
        if (auto error = firstLayoutError(child, state); !error.empty()) return error;
    }
    return {};
}

bool layoutBuildFailed(const Node& node) {
    return node.status == Status::failed || std::ranges::any_of(node.children, layoutBuildFailed);
}

// The operation scope ends when the arrangement is done, before the drawing diagnostics are delivered.
Frame arrangeInScope(const layout::Node& root, detail::UiState& state, const Appearance& appearance,
                     detail::LayoutMeasure& measure, int width, int height, float scale, ScrollState& scroll,
                     std::string_view reveal) {
    detail::UiState::OperationScope operation(&state);
    return detail::arrangeFrame(root, state, appearance, measure, width, height, scale, scroll, reveal);
}
}

Frame arrange(const layout::Node& root, Ui& ui, const Appearance& appearance, TextMeasure& measure,
              int width, int height, float scale, ScrollState& scroll, std::string_view reveal) {
    auto& state = detail::access(ui);
    Frame frame;
    auto result = detail::UiState::publicOperation(&state, [&]() -> Result {
        if (state.drawing()) return {};
        if (layoutBuildFailed(root)) {
            state.stop(StopReasonKind::internalError, "layout builder", {});
            return {Status::failed, {}};
        }
        if (auto error = firstLayoutError(root, state); !error.empty())
            return state.rejectUsage("arrange", std::u16string(error));
        detail::LayoutMeasure metrics(measure, &state);
        frame = arrangeInScope(root, state, appearance, metrics, width, height, scale, scroll, reveal);
        state.deliverDrawingUsageDiagnostics();
        return {};
    });
    if (!result) frame = {};
    frame.result = std::move(result);
    return frame;
}
}
