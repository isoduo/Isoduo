#pragma once
#include "check.hpp"
#include "component_type.hpp"
#include "core_internal.hpp"
#include "fake_measure.hpp"
#include "isoduo/appearance.hpp"
#include "render.hpp"

namespace workload {
using namespace isoduo;
using test::check;
using test::requireValue;

class Screen {
public:
    explicit Screen(std::size_t size) {
        std::vector<layout::Node> children;
        children.reserve(size);
        first = requireValue(ui->addButton({.id = "first", .label = u"Run"}));
        children.push_back(layout::component(first));
        for (std::size_t index = 1; index + 1 < size; ++index) {
            auto progress = requireValue(ui->addProgress({.id = "p" + std::to_string(index)}));
            children.push_back(layout::component(progress));
        }
        last = requireValue(ui->addButton({.id = "last", .label = u"Run"}));
        children.push_back(layout::component(last));
        root = layout::scroll(layout::column(std::move(children)));
    }

    Frame arrange() {
        return isoduo::arrange(root, *ui, webAppearance(), metrics, width, height, 1.f, scroll);
    }

    std::unique_ptr<Ui> ui = test::createUi();
    ButtonHandle first;
    ButtonHandle last;
    ScrollState scroll;
    int width = 320;
    int height = 240;

private:
    test::FakeMeasure metrics;
    layout::Node root;
};

// Record the component geometry with the same command recorder as the desktop.
// Text shaping and GPU submission are outside this headless workload.
class GeometryPaint final : public detail::ComponentPaint {
public:
    GeometryPaint(Screen& screen, const Placement& item, const ComponentSnapshot& semantics,
                  detail::RecordingCanvas& canvas)
        : ComponentPaint(detail::access(*screen.ui), item, semantics, webAppearance(), 1.f, false),
          canvas_(canvas) {}

    void role(detail::PaintRole value) override { canvas_.currentRole = value; }
    void fill(Rect rect, Color color) override { canvas_.fill(rect, color); }
    void rounded(Rect rect, int radius, Color color) override { canvas_.rounded(rect, radius, color); }
    void overlay(Rect rect, int radius, Color color, unsigned char alpha) override {
        canvas_.overlay(rect, radius, color, alpha);
    }
    void clip(Rect rect) override { canvas_.clip = intersect(canvas_.clip, rect); }
    void text(std::u16string_view, int, int, int, Color) override {}

private:
    detail::RecordingCanvas& canvas_;
};
}
