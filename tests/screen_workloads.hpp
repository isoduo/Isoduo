#pragma once
#include "check.hpp"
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
        root_ = layout::scroll(layout::column(std::move(children)));
    }

    Frame arrange() {
        return isoduo::arrange(root_, *ui, webAppearance(), metrics_, width, height, 1.f, scroll);
    }

    std::unique_ptr<Ui> ui = test::createUi();
    ButtonHandle first;
    ButtonHandle last;
    ScrollState scroll;
    int width = 320;
    int height = 240;

private:
    test::FakeMeasure metrics_;
    layout::Node root_;
};
}
