#include <isoduo/testing.hpp>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include "fixed_measure.hpp"

using namespace isoduo;

namespace {
void check(bool passed, const char* message) {
    if (passed) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

}

void occlusionAndEvents() {
    FixedMeasure measure;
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
    check(session.pointer(PointerEventKind::move, x, y).hit == target.get()->ref, "Move hits the scaled button");
    check(session.pointer(PointerEventKind::press, x, y).captured && backCalls == 3, "Press captures without invoking");
    check(!session.pointer(PointerEventKind::release, -1, -1).captured && backCalls == 3,
          "Release outside frees capture without invoking");
    check(session.pointer(PointerEventKind::press, x, y).captured, "Second press captures");
    check(!session.pointer(PointerEventKind::cancel).captured && session.pointer(PointerEventKind::release, x, y) &&
          backCalls == 3, "Cancelled press leaves nothing to release");
    check(session.pointer(PointerEventKind::press, x, y).captured, "Explicit press captures");
    const auto released = session.pointer(PointerEventKind::release, x, y);
    const auto explicitFocus = session.node({"back"});
    check(released && !released.captured && backCalls == 4 && explicitFocus && explicitFocus.get()->focused,
          "Explicit pair invokes once and retains focus");
    check(session.pointer(PointerEventKind::press, x, y).captured && back.get()->remove(), "Remove the pressed button");
    back = ui.addButton({.id = "back", .label = u"Back"});
    check(back && back.get()->bind([&] { ++backCalls; return Result{}; }), "Reuse the pressed button identifier");
    check(!session.pointer(PointerEventKind::release, x, y).captured && backCalls == 4,
          "Release never invokes the replacement");
    check(session.click(*target.get()).result.status == Status::notFound, "Stale snapshot refuses targeted input");
}

void scrollAndVisibility() {
    FixedMeasure measure;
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
    FixedMeasure measure;
    auto created = Ui::create();
    check(bool(created), "Create application-owned UI");
    auto attached = TestingSession::borrow(**created.get());
    check(attached && (*attached.get())->setPointerPage(webAppearance(), measure,
          [] { return layout::column({}); }, 320, 240), "Attach pointer input to the borrowed UI");
    created.get()->reset();
    check((*attached.get())->pointer(PointerEventKind::cancel).result.status == Status::notFound,
          "Pointer operation on an expired borrow reports notFound");
}

struct InputCounts {
    int sourceReads = 0;
    int changes = 0;
    int pages = 0;
    bool operator==(const InputCounts&) const = default;
};

InputCounts combinedInputAndFrames(TestingTrace* trace = nullptr) {
    using namespace std::chrono_literals;
    struct Paste final : Clipboard {
        int reads = 0;
        TestingTrace* trace = nullptr;
        bool writeText(std::u16string_view) override { return false; }
        Query<std::u16string> readText() override {
            ++reads;
            if (trace) trace->record(TraceEventKind::service, TraceToken::clipboardText);
            return {Status::ok, {}, u"\u8CBC\u4E0A"};
        }
    };
    FixedMeasure measure;
    InputCounts counts;
    std::u16string value;
    auto clipboard = std::make_unique<Paste>();
    auto& service = *clipboard;
    service.trace = trace;
    auto created = TestingSession::createWithClipboard(std::move(clipboard));
    check(bool(created), "Create session with an isolated clipboard");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    auto field = ui.addTextField({.id = "editor"});
    auto area = ui.addDrawingArea({.id = "clock"});
    check(field && area, "Create editor and frame target");
    check(field.get()->connectSource({[&] {
              ++counts.sourceReads;
              return value;
          }, [](std::function<void()>) { return [] {}; }}) &&
          field.get()->connectImmediate([&](const Change<TextFieldHandle>& change) {
              ++counts.changes;
              check(session.pointer(PointerEventKind::cancel).result.status == Status::busy &&
                    session.textInput(u"nested").status == Status::busy, "Reject nested input");
              value = change.value;
              return Result{};
          }), "Connect text editing");
    auto page = [&] {
        ++counts.pages;
        return layout::column({layout::component(*field.get()), layout::drawingArea(*area.get(), 20)});
    };
    check(bool(session.setPointerPage(webAppearance(), measure, page, 320, 240)), "Attach input");
    auto other = TestingSession::borrow(ui);
    check(other && (*other.get())->setPointerPage(webAppearance(), measure, page, 320, 240).status == Status::busy &&
          (*other.get())->advanceTime(1ms).status == Status::notSupported &&
          ui.simulateFrame({}).status == Status::notSupported, "Keep the attached host exclusive");
    auto editor = session.node({"editor"});
    check(bool(editor), "Resolve editor");
    const auto clicked = session.click(*editor.get());
    check(bool(clicked), "Focus the editor by clicking it");
    if (trace) trace->record(TraceEventKind::click, TraceToken::editor, clicked.result.status,
                            clicked.hit == editor.get()->ref, clicked.captured);
    auto focused = session.node({"editor"});
    check(focused && focused.get()->focused, "Click gives the editor focus");
    const auto inserted = session.textInput(u"A");
    if (trace) trace->record(TraceEventKind::text, TraceToken::committedText, inserted.status);
    check(bool(inserted), "Accept committed text with the pointer attached");
    if (trace) trace->record(TraceEventKind::keyDown, TraceToken::pasteShortcut);
    const auto pasted = session.keyDown({Key::other, false, true, false, u'V'});
    if (trace) trace->record(TraceEventKind::result, TraceToken::pasteShortcut, pasted.status);
    check(pasted && service.reads == 1 &&
          value == u"A\u8CBC\u4E0A", "Paste once through the session clipboard");
    int frames = 0;
    check(area.get()->onFrame([&](const FrameInfo& frame) {
        ++frames;
        if (trace) trace->record(TraceEventKind::frameDelivered, TraceToken::clock);
        check(frame.time.time_since_epoch() == 16ms, "Use the virtual timeline");
        return Result{};
    }) && area.get()->requestFrame(), "Request one frame");
    const auto advanced = session.advanceTime(16ms);
    if (trace) trace->advance(16ms, advanced.status);
    check(advanced && frames == 0, "Advance without dispatch");
    if (trace) trace->record(TraceEventKind::frame, TraceToken::clock);
    const auto frame = session.runFrame();
    if (trace) trace->record(TraceEventKind::result, TraceToken::clock, frame.status);
    check(frame && frames == 1 && session.runUntilIdle(0, 1ms), "Dispatch once and reach idle");
    check(counts.changes == 2, "Committed text and paste each edit once");
    return counts;
}


void rejectedCallsAreDiagnosed() {
    FixedMeasure measure;
    auto created = TestingSession::create();
    check(bool(created), "Create a session for rejected calls");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    const auto page = [] { return layout::column({}); };
    std::size_t reported = ui.diagnostics().size();
    const auto diagnosed = [&](std::string_view expected) {
        const auto& log = ui.diagnostics();
        return log.size() == ++reported && log.back() == expected;
    };
    constexpr std::string_view badPage = "Isoduo usageError TestingSession::setPointerPage: "
        "Pointer page needs a page function, a positive size and a finite positive scale";
    check(session.setPointerPage(webAppearance(), measure, {}, 320, 240).status == Status::invalidValue &&
          diagnosed(badPage), "A missing page function is diagnosed");
    check(session.setPointerPage(webAppearance(), measure, page, 0, 240).status == Status::invalidValue &&
          diagnosed(badPage), "An empty viewport is diagnosed");
    check(bool(session.setPointerPage(webAppearance(), measure, page, 320, 240)), "Rejected calls attach nothing");
    check(session.pointer(static_cast<PointerEventKind>(99)).result.status == Status::invalidValue &&
          diagnosed("Isoduo usageError TestingSession::pointer: Unknown pointer event"),
          "An unknown pointer event is diagnosed");
    check(bool(ui.addButton({.id = "one", .label = u"Same"})) && bool(ui.addButton({.id = "two", .label = u"Same"})),
          "Create two buttons with one name");
    check(session.findOne({}, u"Same").status == Status::invalidValue && ui.diagnostics().size() == reported,
          "An ambiguous query is an ordinary result, not a usage error");
}

// Handlers reach the clipboard through the session's substitute, whichever way the test triggers them.
void handlersUseTheSubstituteClipboard() {
    using namespace std::chrono_literals;
    enum class OutcomeKind { success, rejection, failure };
    struct Service final : Clipboard {
        OutcomeKind outcome = OutcomeKind::success;
        int writes = 0;
        int reads = 0;
        std::u16string written;
        bool writeText(std::u16string_view text) override {
            ++writes;
            if (outcome == OutcomeKind::failure) throw std::runtime_error("substitute failure");
            written = text;
            return outcome == OutcomeKind::success;
        }
        Query<std::u16string> readText() override {
            ++reads;
            return {Status::ok, {}, u"Z"};
        }
    };
    for (const bool byClick : {true, false}) {
        for (const auto outcome : {OutcomeKind::success, OutcomeKind::rejection, OutcomeKind::failure}) {
            FixedMeasure measure;
            auto clipboard = std::make_unique<Service>();
            auto& service = *clipboard;
            service.outcome = outcome;
            auto created = TestingSession::createWithClipboard(std::move(clipboard));
            check(bool(created), "Create a session with a substitute");
            auto& session = **created.get();
            auto& ui = **session.ui().get();
            auto field = ui.addTextField({.id = "field"});
            auto button = ui.addButton({.id = "button", .label = u"Copy"});
            check(field && button &&
                  field.get()->connectSource({[] { return std::u16string(u"abc"); },
                                              [](std::function<void()>) { return [] {}; }}) &&
                  field.get()->connectImmediate([](const Change<TextFieldHandle>&) { return Result{}; }) &&
                  ui.semantics().perform({"field"}, Verb::select, Selection{0, 3}), "Select the text to copy");
            Status handled = Status::busy;
            check(bool(button.get()->bind([&] {
                auto copied = field.get()->copy();
                handled = copied.status;
                return copied;
            })), "Bind a copying handler");
            check(bool(session.setPointerPage(webAppearance(), measure, [&] {
                return layout::column({layout::component(*field.get()), layout::component(*button.get())});
            }, 320, 240)), "Attach pointer input");
            const auto target = session.node({"button"});
            check(bool(target), "Resolve the copy button");

            if (byClick) static_cast<void>(session.click(*target.get()));
            else static_cast<void>(session.perform(*target.get(), Verb::invoke));
            const auto expected = outcome == OutcomeKind::success ? Status::ok : Status::failed;
            check(service.writes == 1 && handled == expected,
                  byClick ? "A click copies to the substitute" : "A semantic action copies to the substitute");
            check((service.written == u"abc") == (outcome != OutcomeKind::failure), "The substitute received the selection");
            check(bool(ui.stopReason()) == (outcome == OutcomeKind::failure), "Only a thrown failure stops the UI");
            if (outcome != OutcomeKind::failure)
                check(!field.get()->copy() && service.writes == 1, "The substitute is removed after the call");
        }
    }

    auto clipboard = std::make_unique<Service>();
    auto& service = *clipboard;
    auto created = TestingSession::createWithClipboard(std::move(clipboard));
    check(bool(created), "Create a session for the timeline and nesting");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    std::u16string value = u"abc";
    auto field = ui.addTextField({.id = "field"});
    auto button = ui.addButton({.id = "button", .label = u"Copy"});
    auto area = ui.addDrawingArea({.id = "frames"});
    check(field && button && area &&
          field.get()->connectSource({[&] { return value; }, [](std::function<void()>) { return [] {}; }}) &&
          field.get()->connectImmediate([&](const Change<TextFieldHandle>& change) {
              value = change.value;
              return Result{};
          }) && ui.semantics().perform({"field"}, Verb::select, Selection{0, 3}), "Create the targets");
    FixedMeasure measure;
    check(session.setPointerPage(webAppearance(), measure, [&] {
        return layout::column({layout::component(*field.get()), layout::component(*button.get()),
                               layout::drawingArea(*area.get(), 20)});
    }, 320, 240) && session.pointer(PointerEventKind::move, -1, -1), "Lay the targets out");
    check(area.get()->onFrame([&](const FrameInfo&) { return field.get()->copy(); }) &&
          area.get()->requestFrame() && session.runFrame() && service.writes == 1,
          "A frame callback copies to the substitute");
    check(area.get()->requestFrame() && session.runUntilIdle(2, 1ms) && service.writes == 2,
          "An idle wait copies to the substitute");
    check(bool(button.get()->bind([&] {
        const auto nested = session.perform(*session.node({"field"}).get(), Verb::copy);
        if (!nested) return nested;
        return field.get()->copy();
    })), "Bind a nesting handler");
    const auto target = session.node({"button"});
    check(target && session.perform(*target.get(), Verb::invoke) && service.writes == 4,
          "A nested session call leaves the substitute installed for its caller");

    const auto editor = session.node({"field"});
    const auto menu = menuNodeId("field");
    check(editor && menu && session.perform(*editor.get(), Verb::contextMenu), "Open the context menu");
    const auto paste = session.node({*menu.get(), OptionValue{menuPaste}});
    check(paste && paste.get()->enabled && session.perform(*paste.get(), Verb::invoke) && value == u"Z",
          "A semantic paste reads the substitute");
}

// The page may reorder the options once the press has focused the list: the click names the option it released over.
void clickReportsTheOptionItReleasedOver(bool reorder) {
    FixedMeasure measure;
    auto created = TestingSession::create();
    check(bool(created), "Create a session for a list");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    const OptionItem first{{"first"}, u"First"}, second{{"second"}, u"Second"};
    auto list = ui.addList({.id = "list"}, {first, second});
    std::optional<OptionValue> model;
    check(list && list.get()->connectSource({[&] { return model; }, [](std::function<void()>) { return [] {}; }}) &&
          list.get()->connectImmediate([&](const Change<ListHandle>& change) { model = change.value; return Result{}; }),
          "Connect the list");
    bool pending = reorder;
    check(bool(session.setPointerPage(webAppearance(), measure, [&] {
        const auto node = ui.semantics().get({"list"});
        if (pending && node && node.get()->focused) {
            pending = false;
            check(bool(list.get()->setItems({second, first})), "Reorder the options");
        }
        return layout::component(*list.get());
    }, 320, 240)), "Show the list");
    const NodeRef row{"list", OptionValue{"first"}};
    const auto target = session.node(row);
    check(bool(target), "Resolve the option");
    const auto clicked = session.click(*target.get());
    check(!pending && clicked.requested == row && !clicked.captured, "The gesture ends after any reorder");
    if (!reorder) {
        check(clicked && clicked.hit == row && model == OptionValue{"first"}, "An option that stays is chosen");
        return;
    }
    check(clicked.hit == NodeRef{"list", OptionValue{"second"}} && clicked.result.status == Status::notFound,
          "The click reports the option now under it");
    check(!model, "The option that moved away is not chosen");
}

int main() {
    const auto counts = combinedInputAndFrames();
    TestingTrace trace(TraceFixtureKind::editor);
    check(combinedInputAndFrames(&trace) == counts, "Capture preserves source, edit and page callback counts");
    check(trace.encode() ==
          "isoduo-trace 1 3\n"
          "0 0 5 5 0 1 0\n"
          "1 0 6 6 0 0 0\n"
          "2 0 7 7 0 0 0\n"
          "3 0 3 8 0 0 0\n"
          "4 0 0 7 0 0 0\n"
          "5 16 9 9 0 0 0\n"
          "6 16 10 9 0 0 0\n"
          "7 16 11 9 0 0 0\n"
          "8 16 0 9 0 0 0\n"
          "end complete\n", "Trace preserves routed input and actual frame delivery");
    expiredPointerBorrow();
    occlusionAndEvents();
    scrollAndVisibility();
    clickReportsTheOptionItReleasedOver(false);
    clickReportsTheOptionItReleasedOver(true);
    rejectedCallsAreDiagnosed();
    handlersUseTheSubstituteClipboard();
}
