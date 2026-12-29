#include <isoduo/testing.hpp>
#include <cstdio>
#include <cstdlib>

using namespace isoduo;

namespace {
void check(bool passed, const char* message) {
    if (passed) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

class Measure final : public TextMeasure {
    TextRun measureText(std::u16string_view text, int pixels) override {
        TextRun run;
        for (unsigned index = 0; index <= text.size(); ++index)
            run.stops.emplace_back(index, static_cast<float>(index) * pixels / 2);
        run.width = run.stops.back().second;
        return run;
    }
    int measureLineHeight(int pixels) override { return pixels; }
};
}

void occlusionAndEvents() {
    Measure measure;
    auto created = TestingSession::create();
    check(bool(created), "Create a testing session");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    auto back = ui.addButton({.id = "back", .label = u"Back"});
    auto front = ui.addButton({.id = "front", .label = u"Back"});
    int backCalls = 0, frontCalls = 0;
    check(back && front && back.get()->bind([&] { ++backCalls; return Result{}; }) &&
          front.get()->bind([&] { ++frontCalls; return Result{}; }), "Bind overlapping buttons");
    bool covered = true;
    check(bool(session.setPointerPage(webAppearance(), measure, [&] {
        if (!covered) return layout::component(*back.get());
        return layout::stack({layout::component(*back.get()), layout::component(*front.get())});
    }, 320, 240, 1.5f)), "Configure scaled headless pointer input");
    auto target = session.node({"back"});
    check(bool(target), "Resolve covered button");
    const auto blocked = session.click(*target.get());
    check(blocked.requested == target.get()->ref && blocked.hit == NodeRef{"front"} && !blocked,
          "Covered click reports the front button as the actual hit");
    check(backCalls == 0 && frontCalls == 0, "Covered gesture sends no click");
    check(session.perform(*target.get(), Verb::invoke) && backCalls == 1,
          "Direct semantic invocation still works");
    check(bool(front.get()->enable(false)), "Disable the covering button");
    const auto disabledCover = session.click(*target.get());
    check(disabledCover.hit == NodeRef{"front"} && !disabledCover, "Disabled front button still blocks the covered button");
    const auto frontNode = session.node({"front"});
    check(frontNode && session.click(*frontNode.get()).result.status == Status::disabled,
          "Disabled target refuses the gesture");
    check(bool(front.get()->remove()), "Remove the covering button");
    covered = false;
    check(session.click(*frontNode.get()).result.status == Status::notFound, "Removed target refuses the gesture");
    check(session.doubleClick(*target.get()) && backCalls == 3, "Double-click routes two complete pointer presses");
    const auto focused = session.node({"back"});
    check(focused && focused.get()->focused && focused.get()->bounds, "Gesture focuses the button");
    const Rect bounds = *focused.get()->bounds;
    const int x = bounds.x + bounds.w / 2;
    const int y = bounds.y + bounds.h / 2;
    check(session.pointer(PointerEvent::move, x, y).hit == target.get()->ref, "Move hits the scaled button");
    check(session.pointer(PointerEvent::press, x, y).captured && backCalls == 3, "Press captures without invoking");
    check(!session.pointer(PointerEvent::release, -1, -1).captured && backCalls == 3,
          "Release outside frees capture without invoking");
    check(session.pointer(PointerEvent::press, x, y).captured, "Second press captures");
    check(!session.pointer(PointerEvent::cancel).captured && session.pointer(PointerEvent::release, x, y) &&
          backCalls == 3, "Cancelled press leaves nothing to release");
    check(session.pointer(PointerEvent::press, x, y).captured, "Explicit press captures");
    const auto released = session.pointer(PointerEvent::release, x, y);
    const auto explicitFocus = session.node({"back"});
    check(released && !released.captured && backCalls == 4 && explicitFocus && explicitFocus.get()->focused,
          "Explicit pair invokes once and retains focus");
    check(session.pointer(PointerEvent::press, x, y).captured && back.get()->remove(), "Remove the pressed button");
    back = ui.addButton({.id = "back", .label = u"Back"});
    check(back && back.get()->bind([&] { ++backCalls; return Result{}; }), "Reuse the pressed button identifier");
    check(!session.pointer(PointerEvent::release, x, y).captured && backCalls == 4,
          "Release never invokes the replacement");
    check(session.click(*target.get()).result.status == Status::notFound, "Stale snapshot refuses targeted input");
}

void scrollAndVisibility() {
    Measure measure;
    ScrollState scrolling;
    auto created = TestingSession::create();
    check(bool(created), "Create scroll testing session");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    auto top = ui.addButton({.id = "top", .label = u"First"});
    auto bottom = ui.addButton({.id = "bottom", .label = u"Last"});
    auto hidden = ui.addButton({.id = "hidden", .label = u"Hidden"});
    check(top && bottom && hidden, "Create scroll and dialog buttons");
    auto dialog = ui.addDialog("dialog", {*hidden.get()}, *hidden.get(), *top.get(), [](bool) {});
    int calls = 0;
    check(dialog && bottom.get()->bind([&] { ++calls; return Result{}; }), "Configure hidden and scroll targets");
    check(bool(session.setPointerPage(webAppearance(), measure, [&] {
        return layout::scroll(layout::column({layout::component(*top.get()), layout::component(*bottom.get())}, 200),
                              scrolling, 100);
    }, 320, 240, 1.5f)), "Configure bounded scroll area");
    auto target = session.node({"bottom"});
    auto closed = session.node({"hidden"});
    check(target && closed && session.click(*closed.get()).result.status == Status::hidden, "Hidden dialog target refuses click");
    check(session.click(*target.get()).result.status == Status::notFound && calls == 0,
          "Fully clipped target cannot receive a click");
    check(session.scroll(10, 10, -1000) && scrolling.offset > 0, "Wheel scrolls the shared viewport");
    check(session.click(*target.get()) && calls == 1, "Scroll exposes the clipped target");
}

void expiredPointerBorrow() {
    Measure measure;
    auto created = Ui::create();
    check(bool(created), "Create application-owned UI");
    auto attached = TestingSession::borrow(**created.get());
    check(attached && (*attached.get())->setPointerPage(webAppearance(), measure,
          [] { return layout::column({}); }, 320, 240), "Attach pointer input to the borrowed UI");
    created.get()->reset();
    check((*attached.get())->pointer(PointerEvent::cancel).result.status == Status::notFound,
          "Pointer operation on an expired borrow reports notFound");
}

int main() {
    expiredPointerBorrow();
    occlusionAndEvents();
    scrollAndVisibility();
}
