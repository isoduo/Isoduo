#include "check.hpp"
#include "isoduo/diagnostics.hpp"
#include "isoduo/layout.hpp"
#include <cstdlib>
#include <new>

namespace {
thread_local int allocationsBeforeFailure = -1;
thread_local int rejectedAllocations = 0;

class RejectAllocations {
public:
    explicit RejectAllocations(int allowed) {
        rejectedAllocations = 0;
        allocationsBeforeFailure = allowed;
    }
    ~RejectAllocations() { allocationsBeforeFailure = -1; }
};
}

// The executable replaces allocation only for the marked public calls on this thread.
void* operator new(std::size_t bytes) {
    if (allocationsBeforeFailure == 0) {
        ++rejectedAllocations;
        throw std::bad_alloc{};
    }
    if (allocationsBeforeFailure > 0) --allocationsBeforeFailure;
    if (auto* memory = std::malloc(bytes ? bytes : 1)) return memory;
    throw std::bad_alloc{};
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {
using namespace isoduo;
using test::check;

static_assert(!std::is_default_constructible_v<Ui>);
static_assert(noexcept(Ui::create()));
static_assert(noexcept(std::declval<const Query<int>&>().get()));

void creationReturnsFailureWithoutAllocating() {
    for (int allowed : {0, 2}) {
        auto result = [allowed] {
            RejectAllocations reject(allowed);
            return Ui::create();
        }();
        check(rejectedAllocations == 1, "UI creation made no allocation after the injected failure");
        check(result.status == Status::failed && result.get() == nullptr, "No UI is returned after allocation fails");
    }
    auto created = Ui::create();
    check(created && *created.get() && (*created.get())->addButton({.id = "recover"}),
          "A later creation returns a usable environment");
}

void queryAccessChecksStatusAndPresence() {
    const Query<int> failed{Status::failed, {}, {}};
    const Query<int> empty;
    Query<int> zero{Status::ok, {}, 0};
    check(failed.get() == nullptr && empty.get() == nullptr, "Failed and empty queries have no value pointer");
    check(zero.get() && *zero.get() == 0, "A successful zero is available");
    zero.status = Status::failed;
    check(zero.get() == nullptr, "An error status takes precedence over a stored value");
}

struct ThrowingMeasure final : TextMeasure {
    TextRun measureText(std::u16string_view, int) override { throw std::bad_alloc{}; }
    int measureLineHeight(int) override { throw 5; }
};

struct EmptyMeasure final : TextMeasure {
    TextRun measureText(std::u16string_view, int) override { return {}; }
    int measureLineHeight(int pixels) override { return pixels; }
};

void frameFindDoesNotCopyTheHandle() {
    auto ui = test::createUi();
    const std::string id(128, 'b');
    const auto button = test::requireValue(ui->addButton({.id = id}));
    EmptyMeasure measure;
    ScrollState scroll;
    const auto frame = arrange(layout::component(button), *ui, webAppearance(), measure, 100, 100, 1.f, scroll);
    const Placement* found = nullptr;
    try {
        RejectAllocations reject(0);
        found = frame.find(button);
    } catch (const std::bad_alloc&) {
        check(false, "Looking up a typed handle must not allocate");
    }
    check(rejectedAllocations == 0 && found && found->id == id, "Find borrows the placement for this handle");
}

struct ThrowingClipboard final : Clipboard {
    bool writeText(std::u16string_view) override { throw 1; }
    Query<std::u16string> readText() override { throw 2; }
};

void clipboardDefaultsContainExceptions() {
    ThrowingClipboard host;
    Clipboard& clipboard = host;
    try {
        check(!clipboard.writeRich(u"plain", "opaque"), "A thrown plain write fails the default rich write");
        check(clipboard.read().status == Status::failed, "A thrown read returns failed");
        RejectAllocations reject(0);
        check(clipboard.readRich().status == Status::notSupported, "The default reports no rich payload");
    } catch (int) {
        check(false, "A clipboard callback exception crossed the public boundary");
    }
    check(rejectedAllocations == 0, "The absent payload path never allocates");
}

void visibleEditTextReportsAllocationFailure() {
    EditSession session;
    session.text.assign(128, u'a');
    const auto visible = [&] {
        RejectAllocations reject(0);
        return session.visible();
    }();
    check(rejectedAllocations == 1 && visible.status == Status::failed && !visible.get(),
          "A visible-text copy reports allocation failure");
    session.composing = true;
    session.selection = {0, 129};
    check(session.visible().status == Status::invalidValue, "An out-of-range composition selection is a usage error");
}

void diagnosticsAllocationFailureLeavesLogIntact() {
    const auto creation = [] {
        RejectAllocations reject(0);
        return Diagnostics::create();
    }();
    check(rejectedAllocations == 1 && creation.status == Status::failed && !creation.get(),
          "Failed diagnostics creation returns no log");
    const auto log = test::requireValue(Diagnostics::create(1));
    RenderDiagnostic observation;
    observation.nativeCode = 73;
    check(bool(log->record(observation)), "Start with one retained record");
    RenderDiagnostic failure;
    failure.nativeMessage.assign(128, 'x');
    for (bool first : {false, true}) {
        const auto result = [&] {
            RejectAllocations reject(0);
            return first ? log->recordFailure(failure) : log->record(failure);
        }();
        check(rejectedAllocations == 1 && result.status == Status::failed, "A failed record returns failed");
        check(!log->firstFailure() && log->recent().size() == 1 && log->recent().front().nativeCode == 73,
              "A failed record preserves the first failure and the bounded recent log");
    }
}

void standaloneMeasurementReturnsFailure() {
    ThrowingMeasure measure;
    TextMeasure& metrics = measure;
    check(metrics.measure(u"a", 12, FontStyle{.bold = true}).status == Status::failed,
          "Styled default measurement contains the exception from the unstyled hook");
    check(metrics.measureApart(u"a", 12, {}).status == Status::failed,
          "Default apart measurement preserves failure through both forwards");
    check(metrics.lineHeight(12).status == Status::failed, "Line height contains a non-standard callback exception");
    check(wrap(metrics, u"abcdef", 12, 40).status == Status::failed, "Wrapping reports a callback failure");
    check(wrapMarked(metrics, u"abcdef", 12, 40).status == Status::failed, "Marked wrapping reports a callback failure");
    check(wrapLines(metrics, u"abcdef", 12, 40).status == Status::failed, "Line wrapping reports a callback failure");
    EmptyMeasure empty;
    auto result = [&] {
        RejectAllocations reject(0);
        return wrap(empty, {}, 12, 40);
    }();
    check(rejectedAllocations == 1 && result.status == Status::failed && !result.get(),
          "Wrapping also reports framework allocation failure");
}

void builderFailurePropagatesThroughComposition() {
    auto scroll = [] {
        RejectAllocations reject(0);
        return layout::scroll(layout::Node{});
    }();
    check(rejectedAllocations == 1 && scroll.status == Status::failed, "Scroll reports allocation failure");
    check(layout::column({std::move(scroll)}).status == Status::failed, "Composition reports a failed child");
    auto modal = [] {
        RejectAllocations reject(0);
        return layout::modal(layout::Node{}, layout::Node{}, {});
    }();
    check(rejectedAllocations == 1 && modal.status == Status::failed, "Single-dialog modal reports allocation failure");
    const auto children = {layout::Node{}};
    auto column = [&] {
        RejectAllocations reject(0);
        return layout::column(children);
    }();
    check(rejectedAllocations == 1 && column.status == Status::failed, "List construction reports allocation failure");
    const auto composed = layout::column({layout::Node{}});
    auto copiedScroll = [&] {
        RejectAllocations reject(0);
        return layout::scroll(composed);
    }();
    check(rejectedAllocations == 1 && copiedScroll.status == Status::failed, "Scroll catches failure when copying a child");
    check(composed.status == Status::ok && composed.children.size() == 1, "A failed copy leaves its input intact");

    auto created = Ui::create();
    check(bool(created), "UI creation succeeds");
    auto& ui = **created.get();
    ThrowingMeasure measure;
    ScrollState page;
    auto frame = arrange(column, ui, webAppearance(), measure, 100, 100, 1.f, page);
    check(frame.result.status == Status::failed && frame.items.empty(), "A failed node yields an empty failed frame");
    check(ui.stopReason() && ui.stopReason()->kind == StopReasonKind::internalError,
          "A failed builder used by arrange records a framework failure");
}

void arrangeClassifiesCustomMeasurement() {
    auto created = Ui::create();
    check(bool(created), "UI creation succeeds");
    auto& ui = **created.get();
    auto label = ui.addLabel({.id = "label", .value = u"Label"});
    check(bool(label), "Label creation succeeds");
    ThrowingMeasure measure;
    ScrollState scroll;
    auto frame = arrange(layout::component(*label.get()), ui, webAppearance(), measure, 100, 100, 1.f, scroll);
    check(frame.result.status == Status::failed && frame.items.empty(), "Measurement failure returns an empty frame");
    const auto& stop = ui.stopReason();
    check(stop && stop->kind == StopReasonKind::applicationException && stop->where.starts_with("TextMeasure::"),
          "The UI attributes the failure to the custom measurement callback");
}
}

int main() {
    const test::Case cases[] = {
        {"UI allocation failure", creationReturnsFailureWithoutAllocating},
        {"Checked query access", queryAccessChecksStatusAndPresence},
        {"Allocation-free frame lookup", frameFindDoesNotCopyTheHandle},
        {"Clipboard default and custom callbacks", clipboardDefaultsContainExceptions},
        {"Edit session visible text failure", visibleEditTextReportsAllocationFailure},
        {"Diagnostics allocation failure", diagnosticsAllocationFailureLeavesLogIntact},
        {"Standalone measurement failure", standaloneMeasurementReturnsFailure},
        {"Layout builder allocation failure", builderFailurePropagatesThroughComposition},
        {"Custom measurement failure during arrange", arrangeClassifiesCustomMeasurement},
    };
    return test::run("Public API failure", cases);
}
