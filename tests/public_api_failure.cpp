#include "check.hpp"
#include <gtest/gtest.h>
#include "fake_measure.hpp"
#include "isoduo/diagnostics.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/semantics.hpp"
#ifdef ISODUO_TEST_FONT_CATALOG
#include "isoduo/fonts.hpp"
#endif
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <new>

namespace {
thread_local int allocationsBeforeFailure = -1;
thread_local int rejectedAllocations = 0;
thread_local bool rejectOnce = false;

class RejectAllocations {
public:
    explicit RejectAllocations(int allowed, bool once = false) {
        rejectedAllocations = 0;
        allocationsBeforeFailure = allowed;
        rejectOnce = once;
    }
    ~RejectAllocations() {
        allocationsBeforeFailure = -1;
        rejectOnce = false;
    }
};
}

// Both forms of scalar new share the same failure counter and malloc/free pair.
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    if (allocationsBeforeFailure == 0) {
        ++rejectedAllocations;
        if (rejectOnce) allocationsBeforeFailure = -1;
        return nullptr;
    }
    if (allocationsBeforeFailure > 0) --allocationsBeforeFailure;
    return std::malloc(bytes ? bytes : 1);
}
void* operator new(std::size_t bytes) {
    if (auto* memory = ::operator new(bytes, std::nothrow)) return memory;
    throw std::bad_alloc{};
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { ::operator delete(memory); }
void operator delete(void* memory, const std::nothrow_t&) noexcept { ::operator delete(memory); }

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

void drawingConfigFailureStaysInsideCreation() {
    auto ui = test::createUi();
    ComponentConfig config{.id = "drawing", .checked = true};
    const auto result = [&] {
        RejectAllocations reject(0, true);
        return ui->addDrawingArea(std::move(config));
    }();
    check(rejectedAllocations == 1 && result.status == Status::failed && !result.get(),
          "Building the unsupported configuration message can fail inside creation");
    check(ui->stopReason() && ui->stopReason()->kind == StopReasonKind::internalError,
          "An allocation failure during drawing validation stops the UI");
}

// Fail each allocation in turn, including the preparation of the page check and the return of a handle
// with an ID too long for inline storage. The allocation count depends on the standard library.
void navigationCreationContainsAllocationFailures() {
    for (int allowed = 0; ; ++allowed) {
        auto ui = test::createUi();
        ComponentConfig config{.id = std::string(120, 'n')};
        std::vector<NavigationPage> pages;
        pages.push_back({{"one"}, u"One", true, {}});
        OptionValue initial{"one"};
        const auto result = [&] {
            RejectAllocations reject(allowed, true);
            return ui->addNavigationList(std::move(config), std::move(pages), std::move(initial));
        }();
        if (rejectedAllocations == 0) {
            check(allowed > 0 && result && result.get() && !ui->stopReason(), "The navigation list can be created");
            return;
        }
        check(result.status == Status::failed && !result.get(), "Failed creation returns no navigation list");
        check(ui->stopReason() && ui->stopReason()->kind == StopReasonKind::internalError,
              "A failed allocation in navigation list creation stops the UI");
    }
}

void removedLabelQueryContainsAllocationFailures() {
    auto ui = test::createUi();
    const auto label = test::requireValue(ui->addLabel({.id = "label", .label = u"Label"}));
    check(bool(label.remove()), "Remove the label before querying its writing mode");
    for (int allowed = 0; ; ++allowed) {
        const auto result = [&] {
            RejectAllocations reject(allowed, true);
            return label.writingMode();
        }();
        check(!result.get(), "A removed label has no writing mode");
        if (rejectedAllocations == 0) {
            check(result.status == Status::notFound && result.message == u"Component no longer exists",
                  "The query preserves the removed component diagnostic");
            return;
        }
        check(result.status == Status::failed, "Failure to build the removed label diagnostic stays inside the query");
    }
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

void semanticSubscriptionReportsFailure() {
    auto owner = test::createUi();
    auto& ui = *owner;
    auto& tree = ui.semantics();
    const auto rejected = tree.subscribe({});
    check(rejected.status == Status::invalidValue && !rejected.get(), "Empty subscriber returns an explicit usage error");
    check(ui.diagnostics().size() == 1, "The rejected subscriber reports one usage diagnostic");
    int deliveries = 0;
    auto subscribed = tree.subscribe([&](const SemanticEvent&) { ++deliveries; });
    check(subscribed.get() != nullptr, "A successful subscriber has an owned subscription");
    check(bool(subscribed.get()->reset()), "The subscription can be explicitly disconnected");
    tree.dispatchEvents();
    check(deliveries == 0, "Disconnected subscriptions do not receive events");
}

void semanticSubscriptionContainsAllocationFailure() {
    auto ui = test::createUi();
    auto& tree = ui->semantics();
    int deliveries = 0;
    std::function<void(const SemanticEvent&)> callback = [&](const SemanticEvent&) { ++deliveries; };
    const auto failed = [&] {
        RejectAllocations reject(0, true);
        return tree.subscribe(std::move(callback));
    }();
    check(rejectedAllocations > 0 && failed.status == Status::failed && !failed.get(),
          "An allocation failure returns a failed subscription query");
    check(ui->stopReason() && ui->stopReason()->kind == StopReasonKind::internalError,
          "The owning UI records the internal subscription failure");
    tree.dispatchEvents();
    check(deliveries == 0, "Failed subscriptions do not receive events");
}

// Every typed checkbox operation that has a usage error, with the request that raises it. The operation name is the
// literal an application matches diagnostics against, so it is spelled out here.
enum class CheckboxWiring { none, source, immediate, confirmed };
struct CheckboxUsageError {
    const char* operation;
    const char* message;
    CheckboxWiring wiring;
    Result (*request)(const CheckboxHandle&);
    bool dialogMember = false;
};
constexpr const char* checkboxWriteMessage = "Provide a write callback for an ungrouped connected source";
const CheckboxUsageError checkboxUsageErrors[] = {
    {"CheckboxHandle::toggle", "Connect an explicit write timing before editing", CheckboxWiring::source,
     [](const CheckboxHandle& box) { return box.toggle(); }},
    {"CheckboxHandle::confirm", "No confirmed write is connected", CheckboxWiring::immediate,
     [](const CheckboxHandle& box) { return box.confirm(); }},
    {"CheckboxHandle::useLatest", "Source is not connected", CheckboxWiring::none,
     [](const CheckboxHandle& box) { return box.useLatest(); }},
    {"CheckboxHandle::connectSource", "A boolean source requires read and subscribe", CheckboxWiring::confirmed,
     [](const CheckboxHandle& box) { return box.connectSource({{}, test::ignoreNotifications}); }},
    {"CheckboxHandle::connectSource", "A boolean source requires read and subscribe", CheckboxWiring::confirmed,
     [](const CheckboxHandle& box) { return box.connectSource({[] { return true; }, {}}); }},
    {"connectImmediate", checkboxWriteMessage, CheckboxWiring::source,
     [](const CheckboxHandle& box) { return box.connectImmediate({}); }},
    {"connectImmediate", checkboxWriteMessage, CheckboxWiring::confirmed,
     [](const CheckboxHandle& box) { return box.connectImmediate([](const auto&) { return Result{}; }); }},
    {"connectConfirmed", checkboxWriteMessage, CheckboxWiring::source,
     [](const CheckboxHandle& box) { return box.connectConfirmed({}); }},
    {"connectConfirmed", checkboxWriteMessage, CheckboxWiring::none,
     [](const CheckboxHandle& box) { return box.connectConfirmed([](const auto&) { return Result{}; }); }},
    {"removeComponent", "Dialog references must remain alive", CheckboxWiring::confirmed,
     [](const CheckboxHandle& box) { return box.remove(); }, true},
};

struct CheckboxFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    CheckboxHandle box = test::requireValue(ui->addCheckbox({.id = "box"}));
    int writes = 0;
    explicit CheckboxFixture(const CheckboxUsageError& row) : CheckboxFixture(row.wiring, row.operation, row.dialogMember) {}
    CheckboxFixture(CheckboxWiring wiring, const char* what, bool dialogMember = false) {
        if (wiring != CheckboxWiring::none)
            check(bool(box.connectSource({[] { return true; }, test::ignoreNotifications})), what);
        auto write = [this](const auto&) { ++writes; return Result{}; };
        if (wiring == CheckboxWiring::immediate) check(bool(box.connectImmediate(write)), what);
        if (wiring == CheckboxWiring::confirmed) check(bool(box.connectConfirmed(write)), what);
        if (!dialogMember) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        const auto title = test::requireValue(ui->addLabel({.id = "title"}));
        test::requireValue(ui->addDialog("dialog", {box, close, title}, close, opener, [](bool) {}, title));
    }
};

void checkboxUsageErrorsChangeNothing() {
    for (const auto& row : checkboxUsageErrors) {
        CheckboxFixture f(row);
        const auto before = test::requireValue(f.box.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.box).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.operation);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && f.writes == 0, row.operation);
        const auto after = test::requireValue(f.box.describe());
        check(after.checked == before.checked && after.enabled == before.enabled && after.error == before.error &&
              after.sourceConflict == before.sourceConflict, row.operation);
        check(!f.ui->stopReason(), row.operation);
    }
}

// The checkbox operations the semantic tree also offers, asked for through each channel. Both give the same answer; only
// the typed handle reports a usage error as a diagnostic (ADR 0022).
enum class CheckboxState { ready, disabled, behindDialog, removed };
struct CheckboxRequest {
    const char* what;
    Verb verb;
    CheckboxWiring wiring;
    CheckboxState state;
    Status typed, semantic;
    const char* diagnostic = nullptr;  // what the typed handle reports
};
const CheckboxRequest checkboxRequests[] = {
    {"toggle unconnected", Verb::toggle, CheckboxWiring::none, CheckboxState::ready, Status::invalidValue,
     Status::invalidValue, "CheckboxHandle::toggle: Connect an explicit write timing before editing"},
    {"toggle read-only source", Verb::toggle, CheckboxWiring::source, CheckboxState::ready, Status::invalidValue,
     Status::invalidValue, "CheckboxHandle::toggle: Connect an explicit write timing before editing"},
    {"toggle immediate", Verb::toggle, CheckboxWiring::immediate, CheckboxState::ready, Status::ok, Status::ok},
    {"toggle confirmed", Verb::toggle, CheckboxWiring::confirmed, CheckboxState::ready, Status::ok, Status::ok},
    {"toggle disabled", Verb::toggle, CheckboxWiring::source, CheckboxState::disabled, Status::disabled, Status::disabled},
    {"toggle behind a dialog", Verb::toggle, CheckboxWiring::source, CheckboxState::behindDialog, Status::blockedByModal,
     Status::blockedByModal},
    {"toggle removed", Verb::toggle, CheckboxWiring::source, CheckboxState::removed, Status::notFound, Status::notFound},
    {"focus", Verb::focus, CheckboxWiring::none, CheckboxState::ready, Status::ok, Status::ok},
    {"focus disabled", Verb::focus, CheckboxWiring::none, CheckboxState::disabled, Status::disabled, Status::disabled},
    {"focus behind a dialog", Verb::focus, CheckboxWiring::none, CheckboxState::behindDialog, Status::blockedByModal,
     Status::blockedByModal},
    {"focus removed", Verb::focus, CheckboxWiring::none, CheckboxState::removed, Status::notFound, Status::notFound},
    {"confirm", Verb::confirm, CheckboxWiring::confirmed, CheckboxState::ready, Status::ok, Status::ok},
    {"confirm disabled", Verb::confirm, CheckboxWiring::confirmed, CheckboxState::disabled, Status::disabled,
     Status::disabled},
    {"confirm behind a dialog", Verb::confirm, CheckboxWiring::confirmed, CheckboxState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"confirm removed", Verb::confirm, CheckboxWiring::confirmed, CheckboxState::removed, Status::notFound,
     Status::notFound},
    // A node without a confirmed write has no confirm action at all, as for every field type.
    {"confirm without a confirmed write", Verb::confirm, CheckboxWiring::immediate, CheckboxState::ready,
     Status::invalidValue, Status::notSupported, "CheckboxHandle::confirm: No confirmed write is connected"},
};

void checkboxChannelsAcceptAndRefuseAlike() {
    for (const auto& row : checkboxRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            CheckboxFixture f(row.wiring, what.c_str());
            if (row.state == CheckboxState::disabled) check(bool(f.box.enable(false)), what.c_str());
            if (row.state == CheckboxState::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == CheckboxState::removed) check(bool(f.box.remove()), what.c_str());
            const auto before = f.box.describe();
            const auto diagnostics = f.ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
            auto tree = f.ui->semantics();
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            Result result;
            if (!typed) result = tree.perform({"box"}, row.verb);
            else if (row.verb == Verb::toggle) result = f.box.toggle();
            else if (row.verb == Verb::focus) result = f.box.focus();
            else result = f.box.confirm();

            check(result.status == (typed ? row.typed : row.semantic), what.c_str());
            const bool reported = typed && row.diagnostic;
            check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported)
                check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.diagnostic, what.c_str());
            check(!f.ui->stopReason(), what.c_str());
            if (result) {
                check(f.writes == (row.verb != Verb::focus && !(row.verb == Verb::toggle &&
                                                                 row.wiring == CheckboxWiring::confirmed) ? 1 : 0),
                      (what + " writes").c_str());
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0 && f.writes == 0, (what + " notifications").c_str());
            const auto after = f.box.describe();
            check(after.status == before.status, what.c_str());
            if (before)
                check(after.get()->checked == before.get()->checked && after.get()->enabled == before.get()->enabled &&
                      after.get()->error == before.get()->error &&
                      after.get()->sourceConflict == before.get()->sourceConflict, (what + " state").c_str());
        }
}

// Creation refusals and internal failures name the public function as the application spells it, on every platform.
void checkboxCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addCheckbox({.id = "box"})), "Create the checkbox that takes the id");
    const auto refused = [&](ComponentConfig config, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addCheckbox(std::move(config));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addCheckbox: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, "id must not be empty");
    refused({.id = "box"}, "id 'box' is already in use; existing component type: checkbox");
    refused({.id = "spaced", .lineSpacing = 2.0}, "config has invalid text alignment, justification, or spacing");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

// A framework failure inside an operation stops the UI under the declared name, which every platform spells alike.
void checkboxInternalFailureNamesTheOperation() {
    for (const auto& row : checkboxUsageErrors) {
        CheckboxFixture f(row);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.box);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The same for the slider. Its range is 0 to 10 in steps of 2, and its source reads 4.
enum class SliderWiring { none, source, immediate, confirmed };
struct SliderUsageError {
    const char* operation;
    const char* message;
    SliderWiring wiring;
    Result (*request)(const SliderHandle&);
    bool dialogMember = false;
};
constexpr const char* sliderWriteMessage = "Provide a write callback for an ungrouped connected source";
const SliderUsageError sliderUsageErrors[] = {
    {"SliderHandle::setValue", "Value is outside the slider range", SliderWiring::immediate,
     [](const SliderHandle& slider) { return slider.setValue(11); }},
    {"SliderHandle::setValue", "Connect an explicit write timing before editing", SliderWiring::source,
     [](const SliderHandle& slider) { return slider.setValue(6); }},
    {"SliderHandle::confirm", "No confirmed write is connected", SliderWiring::immediate,
     [](const SliderHandle& slider) { return slider.confirm(); }},
    {"SliderHandle::useLatest", "Source is not connected", SliderWiring::none,
     [](const SliderHandle& slider) { return slider.useLatest(); }},
    {"SliderHandle::connectSource", "A numeric source requires read and subscribe", SliderWiring::confirmed,
     [](const SliderHandle& slider) { return slider.connectSource({{}, test::ignoreNotifications}); }},
    {"SliderHandle::connectSource", "A numeric source requires read and subscribe", SliderWiring::confirmed,
     [](const SliderHandle& slider) { return slider.connectSource({[] { return 4; }, {}}); }},
    {"SliderHandle::connectSource", "Source value is outside the slider's valid values", SliderWiring::confirmed,
     [](const SliderHandle& slider) { return slider.connectSource({[] { return 3; }, test::ignoreNotifications}); }},
    {"connectImmediate", sliderWriteMessage, SliderWiring::source,
     [](const SliderHandle& slider) { return slider.connectImmediate({}); }},
    {"connectImmediate", sliderWriteMessage, SliderWiring::confirmed,
     [](const SliderHandle& slider) { return slider.connectImmediate([](const auto&) { return Result{}; }); }},
    {"connectConfirmed", sliderWriteMessage, SliderWiring::source,
     [](const SliderHandle& slider) { return slider.connectConfirmed({}); }},
    {"connectConfirmed", sliderWriteMessage, SliderWiring::none,
     [](const SliderHandle& slider) { return slider.connectConfirmed([](const auto&) { return Result{}; }); }},
    {"removeComponent", "Dialog references must remain alive", SliderWiring::confirmed,
     [](const SliderHandle& slider) { return slider.remove(); }, true},
};

struct SliderFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    SliderHandle slider = test::requireValue(ui->addSlider({.id = "level"}, {0, 10, 2}));
    int writes = 0;
    explicit SliderFixture(const SliderUsageError& row) : SliderFixture(row.wiring, row.operation, row.dialogMember) {}
    SliderFixture(SliderWiring wiring, const char* what, bool dialogMember = false) {
        if (wiring != SliderWiring::none)
            check(bool(slider.connectSource({[] { return 4; }, test::ignoreNotifications})), what);
        auto write = [this](const auto&) { ++writes; return Result{}; };
        if (wiring == SliderWiring::immediate) check(bool(slider.connectImmediate(write)), what);
        if (wiring == SliderWiring::confirmed) check(bool(slider.connectConfirmed(write)), what);
        if (!dialogMember) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        const auto title = test::requireValue(ui->addLabel({.id = "title"}));
        test::requireValue(ui->addDialog("dialog", {slider, close, title}, close, opener, [](bool) {}, title));
    }
};

bool sameSliderState(const ComponentSnapshot& after, const ComponentSnapshot& before) {
    return after.numericValue == before.numericValue && after.enabled == before.enabled && after.error == before.error &&
           after.sourceConflict == before.sourceConflict;
}

void sliderUsageErrorsChangeNothing() {
    for (const auto& row : sliderUsageErrors) {
        SliderFixture f(row);
        const auto before = test::requireValue(f.slider.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.slider).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.operation);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && f.writes == 0, row.operation);
        check(sameSliderState(test::requireValue(f.slider.describe()), before), row.operation);
        check(!f.ui->stopReason(), row.operation);
    }
}

// The slider operations the semantic tree also offers, asked for through each channel.
enum class SliderState { ready, readOnly, disabled, behindDialog, removed };
struct SliderRequest {
    const char* what;
    Verb verb;
    SliderWiring wiring;
    SliderState state;
    Status typed, semantic;
    const char* diagnostic = nullptr;  // what the typed handle reports
    int value = 6;                     // the argument of setValue
};
const SliderRequest sliderRequests[] = {
    {"setValue unconnected", Verb::setValue, SliderWiring::none, SliderState::ready, Status::invalidValue,
     Status::invalidValue, "SliderHandle::setValue: Connect an explicit write timing before editing"},
    {"setValue read-only source", Verb::setValue, SliderWiring::source, SliderState::ready, Status::invalidValue,
     Status::invalidValue, "SliderHandle::setValue: Connect an explicit write timing before editing"},
    {"setValue outside the range", Verb::setValue, SliderWiring::immediate, SliderState::ready, Status::invalidValue,
     Status::invalidValue, "SliderHandle::setValue: Value is outside the slider range", 11},
    {"setValue immediate", Verb::setValue, SliderWiring::immediate, SliderState::ready, Status::ok, Status::ok},
    {"setValue confirmed", Verb::setValue, SliderWiring::confirmed, SliderState::ready, Status::ok, Status::ok},
    {"setValue read-only component", Verb::setValue, SliderWiring::immediate, SliderState::readOnly, Status::readOnly,
     Status::readOnly},
    {"setValue disabled", Verb::setValue, SliderWiring::immediate, SliderState::disabled, Status::disabled,
     Status::disabled},
    {"setValue behind a dialog", Verb::setValue, SliderWiring::immediate, SliderState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"setValue removed", Verb::setValue, SliderWiring::immediate, SliderState::removed, Status::notFound,
     Status::notFound},
    {"focus", Verb::focus, SliderWiring::none, SliderState::ready, Status::ok, Status::ok},
    {"focus disabled", Verb::focus, SliderWiring::none, SliderState::disabled, Status::disabled, Status::disabled},
    {"focus behind a dialog", Verb::focus, SliderWiring::none, SliderState::behindDialog, Status::blockedByModal,
     Status::blockedByModal},
    {"focus removed", Verb::focus, SliderWiring::none, SliderState::removed, Status::notFound, Status::notFound},
    {"confirm", Verb::confirm, SliderWiring::confirmed, SliderState::ready, Status::ok, Status::ok},
    {"confirm disabled", Verb::confirm, SliderWiring::confirmed, SliderState::disabled, Status::disabled,
     Status::disabled},
    {"confirm behind a dialog", Verb::confirm, SliderWiring::confirmed, SliderState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"confirm removed", Verb::confirm, SliderWiring::confirmed, SliderState::removed, Status::notFound,
     Status::notFound},
    {"confirm without a confirmed write", Verb::confirm, SliderWiring::immediate, SliderState::ready,
     Status::invalidValue, Status::notSupported, "SliderHandle::confirm: No confirmed write is connected"},
};

void sliderChannelsAcceptAndRefuseAlike() {
    for (const auto& row : sliderRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            auto ui = test::createUi();
            const auto slider = test::requireValue(
                ui->addSlider({.id = "level", .readOnly = row.state == SliderState::readOnly}, {0, 10, 2}));
            int writes = 0;
            if (row.wiring != SliderWiring::none)
                check(bool(slider.connectSource({[] { return 4; }, test::ignoreNotifications})), what.c_str());
            auto write = [&](const auto&) { ++writes; return Result{}; };
            if (row.wiring == SliderWiring::immediate) check(bool(slider.connectImmediate(write)), what.c_str());
            if (row.wiring == SliderWiring::confirmed) check(bool(slider.connectConfirmed(write)), what.c_str());
            if (row.state == SliderState::disabled) check(bool(slider.enable(false)), what.c_str());
            if (row.state == SliderState::behindDialog) {
                const auto close = test::requireValue(ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == SliderState::removed) check(bool(slider.remove()), what.c_str());
            const auto before = slider.describe();
            const auto diagnostics = ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(ui->onChange([&] { ++changes; })), what.c_str());
            auto tree = ui->semantics();
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            Result result;
            if (!typed)
                result = row.verb == Verb::setValue ? tree.perform({"level"}, row.verb, row.value)
                                                    : tree.perform({"level"}, row.verb);
            else if (row.verb == Verb::setValue) result = slider.setValue(row.value);
            else if (row.verb == Verb::focus) result = slider.focus();
            else result = slider.confirm();

            check(result.status == (typed ? row.typed : row.semantic), what.c_str());
            const bool reported = typed && row.diagnostic;
            check(ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported)
                check(ui->diagnostics().back() == std::string("Isoduo usageError ") + row.diagnostic, what.c_str());
            check(!ui->stopReason(), what.c_str());
            if (result) {
                check(writes == (row.verb != Verb::focus && !(row.verb == Verb::setValue &&
                                                              row.wiring == SliderWiring::confirmed) ? 1 : 0),
                      (what + " writes").c_str());
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0 && writes == 0, (what + " notifications").c_str());
            const auto after = slider.describe();
            check(after.status == before.status, what.c_str());
            if (before) check(sameSliderState(*after.get(), *before.get()), (what + " state").c_str());
        }
}

void sliderCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addSlider({.id = "level"}, {0, 10, 2})), "Create the slider that takes the id");
    const auto refused = [&](ComponentConfig config, SliderRange range, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addSlider(std::move(config), range);
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addSlider: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, {0, 10, 2}, "id must not be empty");
    refused({.id = "level"}, {0, 10, 2}, "id 'level' is already in use; existing component type: slider");
    refused({.id = "spaced", .lineSpacing = 2.0}, {0, 10, 2},
            "config has invalid text alignment, justification, or spacing");
    refused({.id = "empty-range"}, {10, 10, 2}, "range needs minimum < maximum and a positive step");
    refused({.id = "no-step"}, {0, 10, 0}, "range needs minimum < maximum and a positive step");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

void sliderInternalFailureNamesTheOperation() {
    for (const auto& row : sliderUsageErrors) {
        SliderFixture f(row);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.slider);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The progress bar's operations: it has no user input, so these are all owner configuration.
struct ProgressUsageError {
    const char* operation;
    const char* message;
    Result (*request)(const ProgressHandle&);
    bool dialogMember = false;
};
constexpr const char* progressSourceMessage = "A numeric source requires read and subscribe";
const ProgressUsageError progressUsageErrors[] = {
    {"ProgressHandle::connectSource", progressSourceMessage,
     [](const ProgressHandle& bar) { return bar.connectSource({{}, test::ignoreNotifications}); }},
    {"ProgressHandle::connectSource", progressSourceMessage,
     [](const ProgressHandle& bar) { return bar.connectSource({[] { return 60; }, {}}); }},
    {"removeComponent", "Dialog references must remain alive",
     [](const ProgressHandle& bar) { return bar.remove(); }, true},
};

// A progress bar showing 40%, optionally a member of a closed dialog.
struct ProgressFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    ProgressHandle bar = test::requireValue(ui->addProgress({.id = "bar"}));
    explicit ProgressFixture(const char* what, bool dialogMember = false) {
        check(bool(bar.connectSource({[] { return 40; }, test::ignoreNotifications})), what);
        if (!dialogMember) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        const auto title = test::requireValue(ui->addLabel({.id = "title"}));
        test::requireValue(ui->addDialog("dialog", {bar, close, title}, close, opener, [](bool) {}, title));
    }
};

void progressUsageErrorsChangeNothing() {
    for (const auto& row : progressUsageErrors) {
        ProgressFixture f(row.operation, row.dialogMember);
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.bar).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.operation);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && !f.ui->stopReason(), row.operation);
        check(test::requireValue(f.bar.describe()).value == u"40%", row.operation);
    }
}

// Each request through its channel. The semantic tree offers a progress bar no action, and refuses without a diagnostic.
enum class ProgressState { ready, behindDialog, removed };
struct ProgressRequest {
    const char* what;
    std::optional<Verb> verb;  // empty: a typed handle call
    Result (*typed)(const ProgressHandle&);
    ProgressState state;
    Status expected;
    Argument argument{};
};
Result reconnectProgress(const ProgressHandle& bar) {
    return bar.connectSource({[] { return 70; }, test::ignoreNotifications});
}
Result removeProgress(const ProgressHandle& bar) { return bar.remove(); }
const ProgressRequest progressRequests[] = {
    {"connectSource", {}, reconnectProgress, ProgressState::ready, Status::ok},
    {"connectSource behind a dialog", {}, reconnectProgress, ProgressState::behindDialog, Status::ok},
    {"connectSource removed", {}, reconnectProgress, ProgressState::removed, Status::notFound},
    {"remove", {}, removeProgress, ProgressState::ready, Status::ok},
    {"remove removed", {}, removeProgress, ProgressState::removed, Status::notFound},
    {"semantic focus", Verb::focus, nullptr, ProgressState::ready, Status::notSupported},
    {"semantic invoke", Verb::invoke, nullptr, ProgressState::ready, Status::notSupported},
    {"semantic toggle", Verb::toggle, nullptr, ProgressState::ready, Status::notSupported},
    {"semantic setValue", Verb::setValue, nullptr, ProgressState::ready, Status::notSupported, 50},
    {"semantic confirm", Verb::confirm, nullptr, ProgressState::ready, Status::notSupported},
    {"semantic focus removed", Verb::focus, nullptr, ProgressState::removed, Status::notFound},
};

void progressChannelsAnswerFromTheTable() {
    for (const auto& row : progressRequests) {
        ProgressFixture f(row.what);
        if (row.state == ProgressState::behindDialog) {
            const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
            const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
            const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
            const auto dialog = test::requireValue(
                f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
            check(bool(dialog.open()), row.what);
        }
        if (row.state == ProgressState::removed) check(bool(f.bar.remove()), row.what);
        const auto diagnostics = f.ui->diagnostics().size();
        auto tree = f.ui->semantics();

        const Result result = row.verb ? tree.perform({"bar"}, *row.verb, row.argument) : row.typed(f.bar);

        if (result.status != row.expected)
            throw std::runtime_error(std::string(row.what) + " answered " + std::to_string(static_cast<int>(result.status)));
        check(f.ui->diagnostics().size() == diagnostics && !f.ui->stopReason(), row.what);
        if (row.state == ProgressState::removed || (row.typed == removeProgress && result)) {
            check(f.bar.describe().status == Status::notFound, row.what);
            continue;
        }
        const auto after = test::requireValue(f.bar.describe());
        check(after.value == (row.typed == reconnectProgress && result ? u"70%" : u"40%") && after.readOnly &&
              after.verbs.empty(), row.what);
    }
}

void progressCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addProgress({.id = "bar"})), "Create the progress bar that takes the id");
    const auto refused = [&](ComponentConfig config, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addProgress(std::move(config));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addProgress: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, "id must not be empty");
    refused({.id = "bar"}, "id 'bar' is already in use; existing component type: progress");
    refused({.id = "spaced", .lineSpacing = 2.0}, "config has invalid text alignment, justification, or spacing");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

void progressInternalFailureNamesTheOperation() {
    for (const auto& row : progressUsageErrors) {
        ProgressFixture f(row.operation, row.dialogMember);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.bar);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The radio group operations, in the same two tables as the checkbox's: every typed usage error, and the requests the
// semantic tree also offers.
struct RadioUsageError {
    const char* operation;
    const char* message;
    CheckboxWiring wiring;
    Result (*request)(const RadioGroupHandle&);
    bool dialogMember = false;
    bool takesOption = false;  // the request itself builds an OptionValue
};
const RadioUsageError radioUsageErrors[] = {
    {"RadioGroupHandle::select", "Connect an explicit write timing before editing", CheckboxWiring::source,
     [](const RadioGroupHandle& radio) { return radio.select({"b"}); }, false, true},
    {"RadioGroupHandle::select", "Unknown option", CheckboxWiring::immediate,
     [](const RadioGroupHandle& radio) { return radio.select({"missing"}); }, false, true},
    {"RadioGroupHandle::enableOption", "Unknown option", CheckboxWiring::immediate,
     [](const RadioGroupHandle& radio) { return radio.enableOption({"missing"}, false); }, false, true},
    {"RadioGroupHandle::confirm", "No confirmed write is connected", CheckboxWiring::immediate,
     [](const RadioGroupHandle& radio) { return radio.confirm(); }},
    {"RadioGroupHandle::useLatest", "Source is not connected", CheckboxWiring::none,
     [](const RadioGroupHandle& radio) { return radio.useLatest(); }},
    {"RadioGroupHandle::connectSource", "An option source requires read and subscribe", CheckboxWiring::confirmed,
     [](const RadioGroupHandle& radio) { return radio.connectSource({{}, test::ignoreNotifications}); }},
    {"RadioGroupHandle::connectSource", "An option source requires read and subscribe", CheckboxWiring::confirmed,
     [](const RadioGroupHandle& radio) {
         return radio.connectSource({[] { return std::optional<OptionValue>{}; }, {}});
     }},
    {"connectImmediate", checkboxWriteMessage, CheckboxWiring::source,
     [](const RadioGroupHandle& radio) { return radio.connectImmediate({}); }},
    {"connectImmediate", checkboxWriteMessage, CheckboxWiring::confirmed,
     [](const RadioGroupHandle& radio) { return radio.connectImmediate([](const auto&) { return Result{}; }); }},
    {"connectConfirmed", checkboxWriteMessage, CheckboxWiring::source,
     [](const RadioGroupHandle& radio) { return radio.connectConfirmed({}); }},
    {"connectConfirmed", checkboxWriteMessage, CheckboxWiring::none,
     [](const RadioGroupHandle& radio) { return radio.connectConfirmed([](const auto&) { return Result{}; }); }},
    {"removeComponent", "Dialog references must remain alive", CheckboxWiring::confirmed,
     [](const RadioGroupHandle& radio) { return radio.remove(); }, true},
};

// Options "a" and "b"; a connected source reads "a".
struct RadioFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    RadioGroupHandle radio =
        test::requireValue(ui->addRadioGroup({.id = "radio"}, {{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}}));
    int writes = 0;
    RadioFixture(CheckboxWiring wiring, const char* what, bool dialogMember = false) {
        if (wiring != CheckboxWiring::none)
            check(bool(radio.connectSource({[] { return std::optional{OptionValue{"a"}}; }, test::ignoreNotifications})),
                  what);
        auto write = [this](const auto&) { ++writes; return Result{}; };
        if (wiring == CheckboxWiring::immediate) check(bool(radio.connectImmediate(write)), what);
        if (wiring == CheckboxWiring::confirmed) check(bool(radio.connectConfirmed(write)), what);
        if (!dialogMember) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        const auto title = test::requireValue(ui->addLabel({.id = "title"}));
        test::requireValue(ui->addDialog("dialog", {radio, close, title}, close, opener, [](bool) {}, title));
    }
};

bool sameRadioState(const ComponentSnapshot& a, const ComponentSnapshot& b) {
    if (a.enabled != b.enabled || a.error != b.error || a.sourceConflict != b.sourceConflict ||
        a.items.size() != b.items.size())
        return false;
    for (std::size_t i = 0; i < a.items.size(); ++i)
        if (a.items[i].selected != b.items[i].selected || a.items[i].enabled != b.items[i].enabled) return false;
    return true;
}

void radioUsageErrorsChangeNothing() {
    for (const auto& row : radioUsageErrors) {
        RadioFixture f(row.wiring, row.operation, row.dialogMember);
        const auto before = test::requireValue(f.radio.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.radio).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.operation);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && f.writes == 0, row.operation);
        check(sameRadioState(test::requireValue(f.radio.describe()), before), row.operation);
        check(!f.ui->stopReason(), row.operation);
    }
}

enum class RadioState { ready, disabled, optionDisabled, behindDialog, removed };
struct RadioRequest {
    const char* what;
    Verb verb;
    const char* option;  // what select asks for
    CheckboxWiring wiring;
    RadioState state;
    Status typed, semantic;
    int writes = 0;
    const char* diagnostic = nullptr;  // what the typed handle reports
};
constexpr const char* radioUnwired = "RadioGroupHandle::select: Connect an explicit write timing before editing";
const RadioRequest radioRequests[] = {
    {"select unconnected", Verb::select, "b", CheckboxWiring::none, RadioState::ready, Status::invalidValue,
     Status::invalidValue, 0, radioUnwired},
    {"select read-only source", Verb::select, "b", CheckboxWiring::source, RadioState::ready, Status::invalidValue,
     Status::invalidValue, 0, radioUnwired},
    // A node ref that names no option is gone before the radio group is asked.
    {"select unknown option", Verb::select, "missing", CheckboxWiring::immediate, RadioState::ready,
     Status::invalidValue, Status::notFound, 0, "RadioGroupHandle::select: Unknown option"},
    {"select immediate", Verb::select, "b", CheckboxWiring::immediate, RadioState::ready, Status::ok, Status::ok, 1},
    {"select confirmed", Verb::select, "b", CheckboxWiring::confirmed, RadioState::ready, Status::ok, Status::ok},
    {"select the selected option", Verb::select, "a", CheckboxWiring::immediate, RadioState::ready, Status::ok,
     Status::ok},
    {"select disabled", Verb::select, "b", CheckboxWiring::immediate, RadioState::disabled, Status::disabled,
     Status::disabled},
    {"select a disabled option", Verb::select, "b", CheckboxWiring::immediate, RadioState::optionDisabled,
     Status::disabled, Status::disabled},
    {"select behind a dialog", Verb::select, "b", CheckboxWiring::immediate, RadioState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"select removed", Verb::select, "b", CheckboxWiring::immediate, RadioState::removed, Status::notFound,
     Status::notFound},
    {"focus", Verb::focus, nullptr, CheckboxWiring::none, RadioState::ready, Status::ok, Status::ok},
    {"focus disabled", Verb::focus, nullptr, CheckboxWiring::none, RadioState::disabled, Status::disabled,
     Status::disabled},
    {"focus behind a dialog", Verb::focus, nullptr, CheckboxWiring::none, RadioState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"focus removed", Verb::focus, nullptr, CheckboxWiring::none, RadioState::removed, Status::notFound,
     Status::notFound},
    {"confirm", Verb::confirm, nullptr, CheckboxWiring::confirmed, RadioState::ready, Status::ok, Status::ok, 1},
    {"confirm disabled", Verb::confirm, nullptr, CheckboxWiring::confirmed, RadioState::disabled, Status::disabled,
     Status::disabled},
    {"confirm behind a dialog", Verb::confirm, nullptr, CheckboxWiring::confirmed, RadioState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"confirm removed", Verb::confirm, nullptr, CheckboxWiring::confirmed, RadioState::removed, Status::notFound,
     Status::notFound},
    {"confirm without a confirmed write", Verb::confirm, nullptr, CheckboxWiring::immediate, RadioState::ready,
     Status::invalidValue, Status::notSupported, 0, "RadioGroupHandle::confirm: No confirmed write is connected"},
};

void radioChannelsAcceptAndRefuseAlike() {
    for (const auto& row : radioRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            RadioFixture f(row.wiring, what.c_str());
            if (row.state == RadioState::disabled) check(bool(f.radio.enable(false)), what.c_str());
            if (row.state == RadioState::optionDisabled)
                check(bool(f.radio.enableOption({"b"}, false)), what.c_str());
            if (row.state == RadioState::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == RadioState::removed) check(bool(f.radio.remove()), what.c_str());
            const auto before = f.radio.describe();
            const auto diagnostics = f.ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
            auto tree = f.ui->semantics();
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            Result result;
            if (!typed)
                result = tree.perform(row.option ? NodeRef{"radio", OptionValue{row.option}} : NodeRef{"radio"},
                                      row.verb);
            else if (row.verb == Verb::select) result = f.radio.select({row.option});
            else if (row.verb == Verb::focus) result = f.radio.focus();
            else result = f.radio.confirm();

            if (result.status != (typed ? row.typed : row.semantic))
                throw std::runtime_error(what + ": status " + std::to_string(static_cast<int>(result.status)));
            const bool reported = typed && row.diagnostic;
            check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported)
                check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.diagnostic, what.c_str());
            check(!f.ui->stopReason(), what.c_str());
            if (result) {
                check(f.writes == row.writes, (what + " writes").c_str());
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0 && f.writes == 0, (what + " notifications").c_str());
            const auto after = f.radio.describe();
            check(after.status == before.status, what.c_str());
            if (before) check(sameRadioState(*after.get(), *before.get()), (what + " state").c_str());
        }
}

void radioCreationNamesTheOperation() {
    auto ui = test::createUi();
    const std::vector<OptionItem> items{{{"a"}, u"Alpha"}};
    check(bool(ui->addRadioGroup({.id = "radio"}, items)), "Create the radio group that takes the id");
    const auto refused = [&](ComponentConfig config, std::vector<OptionItem> options, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addRadioGroup(std::move(config), std::move(options));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addRadioGroup: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, items, "id must not be empty");
    refused({.id = "radio"}, items, "id 'radio' is already in use; existing component type: radio_group");
    refused({.id = "spaced", .lineSpacing = 2.0}, items, "config has invalid text alignment, justification, or spacing");
    refused({.id = "twice"}, {items.front(), items.front()}, "items must have distinct nonempty IDs");
    refused({.id = "blank"}, {{{""}, u"Blank"}}, "items must have distinct nonempty IDs");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

void radioInternalFailureNamesTheOperation() {
    for (const auto& row : radioUsageErrors) {
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
        // A checked standard library allocates for the request's own OptionValue, before the operation starts.
        if (row.takesOption) continue;
#endif
        RadioFixture f(row.wiring, row.operation, row.dialogMember);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.radio);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The same for the dropdown: every typed operation that has a usage error. Option "a" is enabled and selected by the
// source, "b" enabled, "c" disabled.
const std::vector<OptionItem> dropdownItems{{{"a"}, u"A"}, {{"b"}, u"B"}, {{"c"}, u"C", false}};
enum class DropdownWiring { none, source, immediate, confirmed };
struct DropdownFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    DropdownHandle drop = test::requireValue(ui->addDropdown({.id = "drop"}, dropdownItems));
    std::vector<OptionItem> duplicates{dropdownItems.front(), dropdownItems.front()};  // built before allocations fail
    int writes = 0;
    DropdownFixture(DropdownWiring wiring, const char* what, bool dialogMember = false) {
        if (wiring != DropdownWiring::none)
            check(bool(drop.connectSource({[] { return std::optional{OptionValue{"a"}}; }, test::ignoreNotifications})), what);
        auto write = [this](const auto&) { ++writes; return Result{}; };
        if (wiring == DropdownWiring::immediate) check(bool(drop.connectImmediate(write)), what);
        if (wiring == DropdownWiring::confirmed) check(bool(drop.connectConfirmed(write)), what);
        if (!dialogMember) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        const auto title = test::requireValue(ui->addLabel({.id = "title"}));
        test::requireValue(ui->addDialog("dialog", {drop, close, title}, close, opener, [](bool) {}, title));
    }
};
struct DropdownUsageError {
    const char* operation;
    const char* message;
    DropdownWiring wiring;
    Result (*request)(DropdownFixture&);
    bool dialogMember = false;
};
const DropdownUsageError dropdownUsageErrors[] = {
    {"DropdownHandle::open", "Connect an explicit write timing before editing", DropdownWiring::source,
     [](DropdownFixture& f) { return f.drop.open(); }},
    {"DropdownHandle::select", "Connect an explicit write timing before editing", DropdownWiring::source,
     [](DropdownFixture& f) { return f.drop.select({"b"}); }},
    {"DropdownHandle::select", "Unknown option", DropdownWiring::immediate,
     [](DropdownFixture& f) { return f.drop.select({"missing"}); }},
    {"DropdownHandle::focus", "Unknown option", DropdownWiring::immediate,
     [](DropdownFixture& f) { return f.drop.focus({"missing"}); }},
    {"DropdownHandle::focus", "The dropdown is closed", DropdownWiring::immediate,
     [](DropdownFixture& f) { return f.drop.focus({"b"}); }},
    {"DropdownHandle::setItems", "Items require distinct nonempty IDs", DropdownWiring::immediate,
     [](DropdownFixture& f) { return f.drop.setItems(std::move(f.duplicates)); }},
    {"DropdownHandle::confirm", "No confirmed write is connected", DropdownWiring::immediate,
     [](DropdownFixture& f) { return f.drop.confirm(); }},
    {"DropdownHandle::useLatest", "Source is not connected", DropdownWiring::none,
     [](DropdownFixture& f) { return f.drop.useLatest(); }},
    {"DropdownHandle::connectSource", "An option source requires read and subscribe", DropdownWiring::confirmed,
     [](DropdownFixture& f) { return f.drop.connectSource({{}, test::ignoreNotifications}); }},
    {"connectImmediate", checkboxWriteMessage, DropdownWiring::source,
     [](DropdownFixture& f) { return f.drop.connectImmediate({}); }},
    {"connectConfirmed", checkboxWriteMessage, DropdownWiring::none,
     [](DropdownFixture& f) { return f.drop.connectConfirmed([](const auto&) { return Result{}; }); }},
    {"removeComponent", "Dialog references must remain alive", DropdownWiring::confirmed,
     [](DropdownFixture& f) { return f.drop.remove(); }, true},
};

void dropdownUsageErrorsChangeNothing() {
    for (const auto& row : dropdownUsageErrors) {
        DropdownFixture f(row.wiring, row.operation, row.dialogMember);
        const auto before = test::requireValue(f.drop.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.operation);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && f.writes == 0, row.operation);
        check(test::requireValue(f.drop.describe()) == before, row.operation);
        check(!f.ui->stopReason(), row.operation);
    }
}

// The dropdown operations the semantic tree also offers, asked for through each channel.
enum class DropdownState { ready, expanded, disabled, behindDialog, removed };
struct DropdownRequest {
    const char* what;
    Verb verb;
    const char* item;  // null: the dropdown itself
    DropdownWiring wiring;
    DropdownState state;
    Status typed, semantic;
    const char* diagnostic = nullptr;  // what the typed handle reports
    int writes = 0;
};
const DropdownRequest dropdownRequests[] = {
    {"select unconnected", Verb::select, "b", DropdownWiring::none, DropdownState::ready, Status::invalidValue,
     Status::invalidValue, "DropdownHandle::select: Connect an explicit write timing before editing"},
    {"select read-only source", Verb::select, "b", DropdownWiring::source, DropdownState::ready, Status::invalidValue,
     Status::invalidValue, "DropdownHandle::select: Connect an explicit write timing before editing"},
    {"select immediate", Verb::select, "b", DropdownWiring::immediate, DropdownState::ready, Status::ok, Status::ok,
     nullptr, 1},
    {"select confirmed", Verb::select, "b", DropdownWiring::confirmed, DropdownState::ready, Status::ok, Status::ok},
    {"select a disabled option", Verb::select, "c", DropdownWiring::immediate, DropdownState::ready, Status::disabled,
     Status::disabled},
    {"select disabled", Verb::select, "b", DropdownWiring::immediate, DropdownState::disabled, Status::disabled,
     Status::disabled},
    {"select behind a dialog", Verb::select, "b", DropdownWiring::immediate, DropdownState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"select removed", Verb::select, "b", DropdownWiring::immediate, DropdownState::removed, Status::notFound,
     Status::notFound},
    {"open unconnected", Verb::open, nullptr, DropdownWiring::source, DropdownState::ready, Status::invalidValue,
     Status::invalidValue, "DropdownHandle::open: Connect an explicit write timing before editing"},
    {"open", Verb::open, nullptr, DropdownWiring::immediate, DropdownState::ready, Status::ok, Status::ok},
    {"open disabled", Verb::open, nullptr, DropdownWiring::immediate, DropdownState::disabled, Status::disabled,
     Status::disabled},
    {"open behind a dialog", Verb::open, nullptr, DropdownWiring::immediate, DropdownState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"open removed", Verb::open, nullptr, DropdownWiring::immediate, DropdownState::removed, Status::notFound,
     Status::notFound},
    {"cancel", Verb::cancel, nullptr, DropdownWiring::immediate, DropdownState::expanded, Status::ok, Status::ok},
    {"cancel disabled", Verb::cancel, nullptr, DropdownWiring::immediate, DropdownState::disabled, Status::disabled,
     Status::disabled},
    {"cancel removed", Verb::cancel, nullptr, DropdownWiring::immediate, DropdownState::removed, Status::notFound,
     Status::notFound},
    {"focus an option of a closed list", Verb::focus, "b", DropdownWiring::immediate, DropdownState::ready,
     Status::invalidValue, Status::invalidValue, "DropdownHandle::focus: The dropdown is closed"},
    {"focus an option", Verb::focus, "b", DropdownWiring::immediate, DropdownState::expanded, Status::ok, Status::ok},
    {"focus a disabled option", Verb::focus, "c", DropdownWiring::immediate, DropdownState::expanded, Status::disabled,
     Status::disabled},
    {"focus an option removed", Verb::focus, "b", DropdownWiring::immediate, DropdownState::removed, Status::notFound,
     Status::notFound},
    {"focus", Verb::focus, nullptr, DropdownWiring::none, DropdownState::ready, Status::ok, Status::ok},
    {"focus disabled", Verb::focus, nullptr, DropdownWiring::none, DropdownState::disabled, Status::disabled,
     Status::disabled},
    {"focus behind a dialog", Verb::focus, nullptr, DropdownWiring::none, DropdownState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"focus removed", Verb::focus, nullptr, DropdownWiring::none, DropdownState::removed, Status::notFound,
     Status::notFound},
    {"confirm", Verb::confirm, nullptr, DropdownWiring::confirmed, DropdownState::ready, Status::ok, Status::ok,
     nullptr, 1},
    {"confirm disabled", Verb::confirm, nullptr, DropdownWiring::confirmed, DropdownState::disabled, Status::disabled,
     Status::disabled},
    {"confirm removed", Verb::confirm, nullptr, DropdownWiring::confirmed, DropdownState::removed, Status::notFound,
     Status::notFound},
    {"confirm without a confirmed write", Verb::confirm, nullptr, DropdownWiring::immediate, DropdownState::ready,
     Status::invalidValue, Status::notSupported, "DropdownHandle::confirm: No confirmed write is connected"},
};

void dropdownChannelsAcceptAndRefuseAlike() {
    for (const auto& row : dropdownRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            DropdownFixture f(row.wiring, what.c_str());
            if (row.state == DropdownState::expanded) check(bool(f.drop.open()), what.c_str());
            if (row.state == DropdownState::disabled) check(bool(f.drop.enable(false)), what.c_str());
            if (row.state == DropdownState::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == DropdownState::removed) check(bool(f.drop.remove()), what.c_str());
            const auto before = f.drop.describe();
            const auto diagnostics = f.ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
            auto tree = f.ui->semantics();
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            std::optional<OptionValue> item;
            if (row.item) item = OptionValue{row.item};
            Result result;
            if (!typed) result = tree.perform({"drop", item}, row.verb);
            else if (row.verb == Verb::select) result = f.drop.select(*item);
            else if (row.verb == Verb::open) result = f.drop.open();
            else if (row.verb == Verb::cancel) result = f.drop.cancel();
            else if (row.verb == Verb::confirm) result = f.drop.confirm();
            else result = item ? f.drop.focus(*item) : f.drop.focus();

            check(result.status == (typed ? row.typed : row.semantic), what.c_str());
            const bool reported = typed && row.diagnostic;
            check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported)
                check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.diagnostic, what.c_str());
            check(!f.ui->stopReason(), what.c_str());
            check(f.writes == row.writes, (what + " writes").c_str());
            if (result) {
                const auto after = test::requireValue(f.drop.describe());
                if (row.verb == Verb::select)
                    check(test::requireValue(f.drop.draft()) == item, (what + " draft").c_str());
                if (row.verb == Verb::open) check(after.expanded && after.candidate == OptionValue{"a"}, what.c_str());
                if (row.verb == Verb::cancel) check(!after.expanded && !after.candidate, what.c_str());
                if (row.verb == Verb::focus) check(after.focused && (!item || after.candidate == item), what.c_str());
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0, (what + " notifications").c_str());
            const auto after = f.drop.describe();
            check(after.status == before.status, what.c_str());
            if (before) check(*after.get() == *before.get(), (what + " state").c_str());
        }
}

void dropdownCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addDropdown({.id = "drop"}, dropdownItems)), "Create the dropdown that takes the id");
    const auto refused = [&](ComponentConfig config, std::vector<OptionItem> items, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addDropdown(std::move(config), std::move(items));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addDropdown: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, dropdownItems, "id must not be empty");
    refused({.id = "drop"}, dropdownItems, "id 'drop' is already in use; existing component type: dropdown");
    refused({.id = "spaced", .lineSpacing = 2.0}, dropdownItems,
            "config has invalid text alignment, justification, or spacing");
    refused({.id = "twice"}, {dropdownItems.front(), dropdownItems.front()}, "items must have distinct nonempty IDs");
    check(ui->semantics().get({"twice"}).status == Status::notFound, "A refused creation adds nothing");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

void dropdownInternalFailureNamesTheOperation() {
    for (const auto& row : dropdownUsageErrors) {
        DropdownFixture f(row.wiring, row.operation, row.dialogMember);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The list operations, in the same two tables as the checkbox's: every typed usage error, and the requests the semantic
// tree also offers.
struct ListUsageError {
    const char* operation;
    const char* message;
    CheckboxWiring wiring;
    Result (*request)(const ListHandle&);
    bool dialogMember = false;
    bool buildsArgument = false;  // the request itself builds an OptionValue or an item list
    bool allocatesArgument = false;  // and that allocates with any standard library
};
constexpr const char* listWriteMessage = "A connected source and a write callback are required";
const ListUsageError listUsageErrors[] = {
    {"ListHandle::select", "Invalid list item", CheckboxWiring::immediate,
     [](const ListHandle& list) { return list.select({"missing"}); }, false, true},
    {"ListHandle::select", "Connect an immediate write", CheckboxWiring::source,
     [](const ListHandle& list) { return list.select({"b"}); }, false, true},
    {"ListHandle::focus", "Unknown item", CheckboxWiring::immediate,
     [](const ListHandle& list) { return list.focus({"missing"}); }, false, true},
    {"ListHandle::setItems", "Items require distinct nonempty IDs", CheckboxWiring::immediate,
     [](const ListHandle& list) { return list.setItems({{{"a"}, u"Alpha"}, {{"a"}, u"Again"}}); }, false, true, true},
    {"ListHandle::setItems", "Cannot clear selection without a write connection", CheckboxWiring::source,
     [](const ListHandle& list) { return list.setItems({}); }, false, true},
    {"ListHandle::connectSource", "An option source requires read and subscribe", CheckboxWiring::immediate,
     [](const ListHandle& list) { return list.connectSource({{}, test::ignoreNotifications}); }},
    {"ListHandle::connectSource", "An option source requires read and subscribe", CheckboxWiring::immediate,
     [](const ListHandle& list) { return list.connectSource({[] { return std::optional<OptionValue>{}; }, {}}); }},
    {"ListHandle::connectImmediate", listWriteMessage, CheckboxWiring::source,
     [](const ListHandle& list) { return list.connectImmediate({}); }},
    {"ListHandle::connectImmediate", listWriteMessage, CheckboxWiring::none,
     [](const ListHandle& list) { return list.connectImmediate([](const auto&) { return Result{}; }); }},
    {"removeComponent", "Dialog references must remain alive", CheckboxWiring::immediate,
     [](const ListHandle& list) { return list.remove(); }, true},
};

// Items "a", "b" and a disabled "c"; a connected source reads "a".
struct ListFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    ListHandle list;
    int writes = 0;
    ListFixture(CheckboxWiring wiring, const char* what, bool dialogMember = false, bool readOnly = false)
        : list(test::requireValue(ui->addList({.id = "list", .readOnly = readOnly},
                                              {{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}, {{"c"}, u"Gamma", false}}))) {
        if (wiring != CheckboxWiring::none)
            check(bool(list.connectSource({[] { return std::optional{OptionValue{"a"}}; }, test::ignoreNotifications})),
                  what);
        if (wiring == CheckboxWiring::immediate)
            check(bool(list.connectImmediate([this](const auto&) { ++writes; return Result{}; })), what);
        if (!dialogMember) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        const auto title = test::requireValue(ui->addLabel({.id = "title"}));
        test::requireValue(ui->addDialog("dialog", {list, close, title}, close, opener, [](bool) {}, title));
    }
};

bool sameListState(const ComponentSnapshot& a, const ComponentSnapshot& b) {
    if (a.enabled != b.enabled || a.error != b.error || a.candidate != b.candidate || a.items.size() != b.items.size())
        return false;
    for (std::size_t i = 0; i < a.items.size(); ++i)
        if (a.items[i].selected != b.items[i].selected || a.items[i].enabled != b.items[i].enabled) return false;
    return true;
}

void listUsageErrorsChangeNothing() {
    for (const auto& row : listUsageErrors) {
        ListFixture f(row.wiring, row.operation, row.dialogMember);
        const auto before = test::requireValue(f.list.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.list).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.operation);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && f.writes == 0, row.operation);
        check(sameListState(test::requireValue(f.list.describe()), before), row.operation);
        check(!f.ui->stopReason(), row.operation);
    }
}

enum class ListState { ready, disabled, readOnly, behindDialog, removed };
struct ListRequest {
    const char* what;
    Verb verb;
    const char* item;  // null: the whole list
    CheckboxWiring wiring;
    ListState state;
    Status typed, semantic;
    int writes = 0;
    const char* diagnostic = nullptr;  // what the typed handle reports
};
constexpr const char* listUnwired = "ListHandle::select: Connect an immediate write";
const ListRequest listRequests[] = {
    {"select unconnected", Verb::select, "b", CheckboxWiring::none, ListState::ready, Status::invalidValue,
     Status::invalidValue, 0, listUnwired},
    {"select without a write", Verb::select, "b", CheckboxWiring::source, ListState::ready, Status::invalidValue,
     Status::invalidValue, 0, listUnwired},
    // A node ref that names no item is gone before the list is asked.
    {"select unknown item", Verb::select, "missing", CheckboxWiring::immediate, ListState::ready,
     Status::invalidValue, Status::notFound, 0, "ListHandle::select: Invalid list item"},
    {"select", Verb::select, "b", CheckboxWiring::immediate, ListState::ready, Status::ok, Status::ok, 1},
    {"select the selected item", Verb::select, "a", CheckboxWiring::immediate, ListState::ready, Status::ok, Status::ok},
    {"select a disabled item", Verb::select, "c", CheckboxWiring::immediate, ListState::ready, Status::disabled,
     Status::disabled},
    {"select disabled", Verb::select, "b", CheckboxWiring::immediate, ListState::disabled, Status::disabled,
     Status::disabled},
    {"select read only", Verb::select, "b", CheckboxWiring::immediate, ListState::readOnly, Status::readOnly,
     Status::readOnly},
    {"select behind a dialog", Verb::select, "b", CheckboxWiring::immediate, ListState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"select removed", Verb::select, "b", CheckboxWiring::immediate, ListState::removed, Status::notFound,
     Status::notFound},
    {"focus an item", Verb::focus, "b", CheckboxWiring::none, ListState::ready, Status::ok, Status::ok},
    {"focus unknown item", Verb::focus, "missing", CheckboxWiring::none, ListState::ready, Status::invalidValue,
     Status::notFound, 0, "ListHandle::focus: Unknown item"},
    {"focus a disabled item", Verb::focus, "c", CheckboxWiring::none, ListState::ready, Status::disabled,
     Status::disabled},
    {"focus an item of a disabled list", Verb::focus, "b", CheckboxWiring::none, ListState::disabled, Status::disabled,
     Status::disabled},
    {"focus an item behind a dialog", Verb::focus, "b", CheckboxWiring::none, ListState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"focus a removed item", Verb::focus, "b", CheckboxWiring::none, ListState::removed, Status::notFound,
     Status::notFound},
    {"focus", Verb::focus, nullptr, CheckboxWiring::none, ListState::ready, Status::ok, Status::ok},
    {"focus disabled", Verb::focus, nullptr, CheckboxWiring::none, ListState::disabled, Status::disabled,
     Status::disabled},
    {"focus behind a dialog", Verb::focus, nullptr, CheckboxWiring::none, ListState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"focus removed", Verb::focus, nullptr, CheckboxWiring::none, ListState::removed, Status::notFound,
     Status::notFound},
};

void listChannelsAcceptAndRefuseAlike() {
    for (const auto& row : listRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            ListFixture f(row.wiring, what.c_str(), false, row.state == ListState::readOnly);
            if (row.state == ListState::disabled) check(bool(f.list.enable(false)), what.c_str());
            if (row.state == ListState::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == ListState::removed) check(bool(f.list.remove()), what.c_str());
            const auto before = f.list.describe();
            const auto diagnostics = f.ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
            auto tree = f.ui->semantics();
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            Result result;
            if (!typed)
                result = tree.perform(row.item ? NodeRef{"list", OptionValue{row.item}} : NodeRef{"list"}, row.verb);
            else if (row.verb == Verb::select) result = f.list.select({row.item});
            else if (row.item) result = f.list.focus({row.item});
            else result = f.list.focus();

            if (result.status != (typed ? row.typed : row.semantic))
                throw std::runtime_error(what + ": status " + std::to_string(static_cast<int>(result.status)));
            const bool reported = typed && row.diagnostic;
            check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported)
                check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.diagnostic, what.c_str());
            check(!f.ui->stopReason(), what.c_str());
            if (result) {
                check(f.writes == row.writes, (what + " writes").c_str());
                // A typed selection moves the entry cursor to the item; a semantic one leaves it where it was.
                if (row.verb == Verb::select) {
                    const auto cursor = test::requireValue(f.list.describe()).candidate;
                    check(typed ? cursor == OptionValue{row.item} : cursor == before.get()->candidate,
                          (what + " cursor").c_str());
                }
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0 && f.writes == 0, (what + " notifications").c_str());
            const auto after = f.list.describe();
            check(after.status == before.status, what.c_str());
            if (before) check(sameListState(*after.get(), *before.get()), (what + " state").c_str());
        }
    // focus(item) on a dead handle has always answered without text, unlike the other operations.
    ListFixture f(CheckboxWiring::none, "dead handle");
    check(bool(f.list.remove()), "Remove the list");
    check(f.list.focus({"a"}).message.empty() && f.list.focus().message == u"Component no longer exists",
          "A removed list keeps its notFound texts");
}

void listCreationNamesTheOperation() {
    auto ui = test::createUi();
    const std::vector<OptionItem> items{{{"a"}, u"Alpha"}};
    check(bool(ui->addList({.id = "list"}, items)), "Create the list that takes the id");
    const auto refused = [&](ComponentConfig config, std::vector<OptionItem> options, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addList(std::move(config), std::move(options));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addList: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, items, "id must not be empty");
    refused({.id = "list"}, items, "id 'list' is already in use; existing component type: list");
    refused({.id = "spaced", .lineSpacing = 2.0}, items, "config has invalid text alignment, justification, or spacing");
    refused({.id = "twice"}, {items.front(), items.front()}, "items must have distinct nonempty IDs");
    refused({.id = "blank"}, {{{""}, u"Blank"}}, "items must have distinct nonempty IDs");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

void listInternalFailureNamesTheOperation() {
    for (const auto& row : listUsageErrors) {
        // The rejected allocation must be the operation's own, not the request's.
        if (row.allocatesArgument) continue;
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
        // A checked standard library allocates for the request's own argument, before the operation starts.
        if (row.buildsArgument) continue;
#endif
        ListFixture f(row.wiring, row.operation, row.dialogMember);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.list);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The button operations that have a usage error, with the request that raises each; names are the literals an application
// matches diagnostics against.
enum class ButtonWiring { none, action, confirmation };
struct ButtonFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    ButtonHandle button = test::requireValue(ui->addButton({.id = "button"}));
    int calls = 0;
    ButtonFixture(ButtonWiring wiring, const char* what, bool dialogMember = false) {
        if (wiring == ButtonWiring::action)
            check(bool(button.bind([this] { ++calls; return Result{}; })), what);
        if (wiring == ButtonWiring::confirmation) {
            const auto box = test::requireValue(ui->addCheckbox({.id = "box"}));
            check(bool(box.connectSource({[] { return true; }, test::ignoreNotifications})), what);
            check(bool(ui->connectConfirmation(button, {box}, [this](const auto&) {
                ++calls;
                return ConfirmationResult{};
            })), what);
        }
        if (!dialogMember) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        const auto title = test::requireValue(ui->addLabel({.id = "title"}));
        test::requireValue(ui->addDialog("dialog", {button, close, title}, close, opener, [](bool) {}, title));
    }
};
struct ButtonUsageError {
    const char* operation;
    const char* message;
    ButtonWiring wiring;
    Result (*request)(const ButtonHandle&);
    bool dialogMember = false;
};
const ButtonUsageError buttonUsageErrors[] = {
    {"ButtonHandle::bind", "An action is required", ButtonWiring::action,
     [](const ButtonHandle& button) { return button.bind({}); }},
    {"ButtonHandle::bind", "An action is required", ButtonWiring::confirmation,
     [](const ButtonHandle& button) { return button.bind({}); }},
    {"ButtonHandle::bind", "Confirmation action cannot be rebound", ButtonWiring::confirmation,
     [](const ButtonHandle& button) { return button.bind([] { return Result{}; }); }},
    {"removeComponent", "Dialog references must remain alive", ButtonWiring::action,
     [](const ButtonHandle& button) { return button.remove(); }, true},
};

void buttonUsageErrorsChangeNothing() {
    for (const auto& row : buttonUsageErrors) {
        ButtonFixture f(row.wiring, row.message, row.dialogMember);
        const auto before = test::requireValue(f.button.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.message);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.button).status == Status::invalidValue, row.message);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.message);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && f.calls == 0, row.message);
        check(test::requireValue(f.button.describe()) == before && !f.ui->stopReason(), row.message);
    }
}

// The button operations the semantic tree also offers, asked for through each channel.
enum class ButtonState { ready, disabled, behindDialog, removed };
struct ButtonRequest {
    const char* what;
    Verb verb;
    ButtonWiring wiring;
    ButtonState state;
    Status expected;
};
const ButtonRequest buttonRequests[] = {
    {"invoke", Verb::invoke, ButtonWiring::action, ButtonState::ready, Status::ok},
    {"invoke confirmation", Verb::invoke, ButtonWiring::confirmation, ButtonState::ready, Status::ok},
    {"invoke unbound", Verb::invoke, ButtonWiring::none, ButtonState::ready, Status::notSupported},
    {"invoke disabled", Verb::invoke, ButtonWiring::action, ButtonState::disabled, Status::disabled},
    {"invoke behind a dialog", Verb::invoke, ButtonWiring::action, ButtonState::behindDialog, Status::blockedByModal},
    {"invoke removed", Verb::invoke, ButtonWiring::action, ButtonState::removed, Status::notFound},
    {"focus", Verb::focus, ButtonWiring::none, ButtonState::ready, Status::ok},
    {"focus disabled", Verb::focus, ButtonWiring::none, ButtonState::disabled, Status::disabled},
    {"focus behind a dialog", Verb::focus, ButtonWiring::none, ButtonState::behindDialog, Status::blockedByModal},
    {"focus removed", Verb::focus, ButtonWiring::none, ButtonState::removed, Status::notFound},
};

void buttonChannelsAcceptAndRefuseAlike() {
    for (const auto& row : buttonRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            ButtonFixture f(row.wiring, what.c_str());
            if (row.state == ButtonState::disabled) check(bool(f.button.enable(false)), what.c_str());
            if (row.state == ButtonState::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == ButtonState::removed) check(bool(f.button.remove()), what.c_str());
            const auto before = f.button.describe();
            const auto diagnostics = f.ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
            auto tree = f.ui->semantics();
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            Result result;
            if (!typed) result = tree.perform({"button"}, row.verb);
            else if (row.verb == Verb::invoke) result = f.button.invoke();
            else result = f.button.focus();

            check(result.status == row.expected, what.c_str());
            check(f.ui->diagnostics().size() == diagnostics && !f.ui->stopReason(), (what + " diagnostics").c_str());
            if (result) {
                check(f.calls == (row.verb == Verb::invoke ? 1 : 0), (what + " calls").c_str());
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0 && f.calls == 0, (what + " notifications").c_str());
            const auto after = f.button.describe();
            check(after.status == before.status && (!before || *after.get() == *before.get()), (what + " state").c_str());
        }
}

void buttonCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addButton({.id = "button"})), "Create the button that takes the id");
    const auto refused = [&](ComponentConfig config, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addButton(std::move(config));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addButton: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, "id must not be empty");
    refused({.id = "button"}, "id 'button' is already in use; existing component type: button");
    refused({.id = "spaced", .lineSpacing = 2.0}, "config has invalid text alignment, justification, or spacing");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

void buttonInternalFailureNamesTheOperation() {
    for (const auto& row : buttonUsageErrors) {
        ButtonFixture f(row.wiring, row.message, row.dialogMember);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.button);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.message);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The drawing area's operations, asked for through the typed handle. The semantic tree offers none of them (a drawing
// area is a passive image), so its channel is the table below this one.
enum class DrawingState { ready, disabled, behindDialog, removed };
struct DrawingRequest {
    const char* operation;
    Result (*request)(const DrawingAreaHandle&);
};
const DrawingRequest drawingRequests[] = {
    {"DrawingAreaHandle::onDraw", [](const DrawingAreaHandle& area) { return area.onDraw({}); }},
    {"DrawingAreaHandle::onFrame", [](const DrawingAreaHandle& area) { return area.onFrame({}); }},
    {"DrawingAreaHandle::enable", [](const DrawingAreaHandle& area) { return area.enable(false); }},
    {"DrawingAreaHandle::requestFrame", [](const DrawingAreaHandle& area) { return area.requestFrame(); }},
    {"DrawingAreaHandle::cancelFrame", [](const DrawingAreaHandle& area) { return area.cancelFrame(); }},
    {"DrawingAreaHandle::requestRedraw", [](const DrawingAreaHandle& area) { return area.requestRedraw(); }},
};

struct DrawingFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    DrawingAreaHandle area = test::requireValue(ui->addDrawingArea({.id = "area", .label = u"Chart"}));
    DrawingFixture(DrawingState state, bool frameCallback, const char* what) {
        check(bool(area.onDraw([](const DrawingEnvironment&) { return Result{}; })), what);
        if (frameCallback) check(bool(area.onFrame([](const FrameInfo&) { return Result{}; })), what);
        if (state == DrawingState::disabled) check(bool(area.enable(false)), what);
        if (state == DrawingState::behindDialog) {
            const auto close = test::requireValue(ui->addButton({.id = "close"}));
            const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
            const auto title = test::requireValue(ui->addLabel({.id = "title"}));
            const auto dialog = test::requireValue(
                ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
            check(bool(dialog.open()), what);
        }
        if (state == DrawingState::removed) check(bool(area.remove()), what);
    }
};

// A refused request leaves the area as it was and notifies nobody.
template <class Request>
void refusedDrawingRequestChangesNothing(DrawingFixture& f, Request request, const std::string& what,
                                         Status expected, const char* diagnostic) {
    const auto before = f.area.describe();
    const auto content = f.area.content();
    const auto diagnostics = f.ui->diagnostics().size();
    int changes = 0, events = 0;
    check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
    auto tree = f.ui->semantics();
    auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

    const Result result = request(tree);
    check(result.status == expected, what.c_str());
    check(f.ui->diagnostics().size() == diagnostics + (diagnostic ? 1 : 0), (what + " diagnostics").c_str());
    if (diagnostic)
        check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + diagnostic, what.c_str());
    tree.dispatchEvents();
    check(changes == 0 && events == 0 && !f.ui->stopReason(), (what + " notifications").c_str());
    const auto after = f.area.describe();
    check(after.status == before.status && f.area.content().status == content.status, what.c_str());
    if (before)
        check(after.get()->enabled == before.get()->enabled && *f.area.content().get() == *content.get(),
              (what + " state").c_str());
}

void drawingTypedChannelAcceptsAndRefuses() {
    for (const auto& row : drawingRequests)
        for (const auto state : {DrawingState::ready, DrawingState::disabled, DrawingState::behindDialog,
                                 DrawingState::removed}) {
            const auto what = std::string(row.operation) + " in state " + std::to_string(static_cast<int>(state));
            DrawingFixture f(state, true, what.c_str());
            const Status expected = state == DrawingState::removed ? Status::notFound : Status::ok;
            if (expected == Status::ok) {
                const auto diagnostics = f.ui->diagnostics().size();
                check(bool(row.request(f.area)) && f.ui->diagnostics().size() == diagnostics && !f.ui->stopReason(),
                      what.c_str());
                continue;
            }
            refusedDrawingRequestChangesNothing(f, [&](SemanticTree&) { return row.request(f.area); }, what, expected,
                                                nullptr);
        }
    // The one usage error: a frame requested from an area without a frame callback.
    for (const auto state : {DrawingState::ready, DrawingState::disabled, DrawingState::behindDialog}) {
        const auto what = "requestFrame without a callback in state " + std::to_string(static_cast<int>(state));
        DrawingFixture f(state, false, what.c_str());
        refusedDrawingRequestChangesNothing(f, [&](SemanticTree&) { return f.area.requestFrame(); }, what,
            Status::invalidValue, "DrawingAreaHandle::requestFrame: No frame callback registered");
    }
}

struct DrawingSemanticRequest {
    Verb verb;
    DrawingState state;
    Status expected;
};
const DrawingSemanticRequest drawingSemanticRequests[] = {
    {Verb::focus, DrawingState::ready, Status::notSupported},
    {Verb::invoke, DrawingState::ready, Status::notSupported},
    {Verb::toggle, DrawingState::ready, Status::notSupported},
    {Verb::confirm, DrawingState::ready, Status::notSupported},
    {Verb::contextMenu, DrawingState::ready, Status::notSupported},
    {Verb::focus, DrawingState::disabled, Status::notSupported},
    {Verb::contextMenu, DrawingState::disabled, Status::disabled},
    {Verb::focus, DrawingState::behindDialog, Status::notSupported},
    {Verb::contextMenu, DrawingState::behindDialog, Status::blockedByModal},
    {Verb::focus, DrawingState::removed, Status::notFound},
    {Verb::invoke, DrawingState::removed, Status::notFound},
};

void drawingSemanticChannelOffersNoOperation() {
    for (const auto& row : drawingSemanticRequests) {
        const auto what = "semantic verb " + std::to_string(static_cast<int>(row.verb)) + " in state " +
                          std::to_string(static_cast<int>(row.state));
        DrawingFixture f(row.state, true, what.c_str());
        if (row.state != DrawingState::removed)
            check(test::requireValue(f.ui->semantics().get({"area"})).verbs.empty(), what.c_str());
        refusedDrawingRequestChangesNothing(f, [&](SemanticTree& tree) { return tree.perform({"area"}, row.verb); },
                                            what, row.expected, nullptr);
    }
}

void drawingCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addDrawingArea({.id = "area"})), "Create the drawing area that takes the id");
    const auto refused = [&](ComponentConfig config, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addDrawingArea(std::move(config));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addDrawingArea: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, "id must not be empty");
    refused({.id = "area"}, "id 'area' is already in use; existing component type: drawingArea");
    refused({.id = "spaced", .lineSpacing = 2.0}, "config has invalid text alignment, justification, or spacing");
    refused({.id = "valued", .value = u"x"}, "config contains fields a drawing area does not support");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

// A framework failure inside an operation stops the UI under the declared name, which every platform spells alike.
// These are the two that allocate themselves: storing the frame callback and diagnosing a request without one.
void drawingInternalFailureNamesTheOperation() {
    const struct {
        const char* operation;
        Result (*request)(const DrawingAreaHandle&);
    } rows[] = {
        {"DrawingAreaHandle::onFrame",
         [](const DrawingAreaHandle& area) { return area.onFrame([](const FrameInfo&) { return Result{}; }); }},
        {"DrawingAreaHandle::requestFrame", [](const DrawingAreaHandle& area) { return area.requestFrame(); }},
    };
    for (const auto& row : rows) {
        DrawingFixture f(DrawingState::ready, false, row.operation);  // no frame callback yet
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.area);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The label's operations are all owner configuration; the text flow ones are declared once for labels and text fields.
struct LabelUsageError {
    const char* operation;
    const char* message;
    Result (*request)(const LabelHandle&);
    bool dialogName = false;
};
std::u16string labelReading() { return u"read"; }
constexpr const char* labelSourceMessage = "A label source requires read and subscribe";
const LabelUsageError labelUsageErrors[] = {
    {"LabelHandle::connectSource", "A label source requires a reader",
     [](const LabelHandle& label) { return label.connectSource(std::function<std::u16string()>{}); }},
    {"LabelHandle::connectSource", labelSourceMessage,
     [](const LabelHandle& label) { return label.connectSource(Source<std::u16string>{{}, test::ignoreNotifications}); }},
    {"LabelHandle::connectSource", labelSourceMessage,
     [](const LabelHandle& label) { return label.connectSource(Source<std::u16string>{labelReading, {}}); }},
    {"LabelHandle::setWritingMode", "Unknown writing mode",
     [](const LabelHandle& label) { return label.setWritingMode(static_cast<WritingMode>(-1)); }},
    {"LabelHandle::setVerticalDigits", "verticalDigits must be between 0 and 3",
     [](const LabelHandle& label) { return label.setVerticalDigits(4); }},
    {"setTextAlign", "Unknown text alignment",
     [](const LabelHandle& label) { return label.setTextAlign(static_cast<TextAlign>(-1)); }},
    {"setJustifyMethod", "Unknown justification method",
     [](const LabelHandle& label) { return label.setJustifyMethod(static_cast<JustifyMethod>(-1)); }},
    {"setLineSpacing", "Line spacing is 1.0 to 3.0 times the line height",
     [](const LabelHandle& label) { return label.setLineSpacing(0.5); }},
    {"setParagraphSpacing", "Paragraph spacing is 0 to 48 DIP",
     [](const LabelHandle& label) { return label.setParagraphSpacing(49); }},
    {"removeComponent", "Dialog references must remain alive",
     [](const LabelHandle& label) { return label.remove(); }, true},
};

// A label showing "text", optionally the name of a closed dialog.
struct LabelFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    LabelHandle label = test::requireValue(ui->addLabel({.id = "label", .value = u"text"}));
    explicit LabelFixture(bool dialogName = false) {
        if (!dialogName) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        test::requireValue(ui->addDialog("dialog", {close, label}, close, opener, [](bool) {}, label));
    }
};

void labelUsageErrorsChangeNothing() {
    for (const auto& row : labelUsageErrors) {
        LabelFixture f(row.dialogName);
        const auto before = test::requireValue(f.label.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.label).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.operation);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && !f.ui->stopReason(), row.operation);
        check(test::requireValue(f.label.describe()) == before, row.operation);
    }
}

// Each request through its channel. The channels refuse the same values; only the typed one diagnoses them.
enum class LabelState { ready, behindDialog, removed };
struct LabelRequest {
    const char* what;
    Verb verb;
    Argument argument;
    Result (*typed)(const LabelHandle&);
    LabelState state;
    Status typedStatus, semanticStatus;
    const char* diagnostic = nullptr;  // of the typed call
};
Result verticalLabel(const LabelHandle& label) { return label.setWritingMode(WritingMode::vertical); }
Result twoDigits(const LabelHandle& label) { return label.setVerticalDigits(2); }
Result centeredLabel(const LabelHandle& label) { return label.setTextAlign(TextAlign::center); }
Result perCharacterLabel(const LabelHandle& label) { return label.setJustifyMethod(JustifyMethod::perCharacter); }
Result spacedLabel(const LabelHandle& label) { return label.setLineSpacing(1.5); }
Result paragraphLabel(const LabelHandle& label) { return label.setParagraphSpacing(8); }
const LabelRequest labelRequests[] = {
    {"setWritingMode", Verb::setWritingMode, WritingMode::vertical, verticalLabel, LabelState::ready, Status::ok,
     Status::ok},
    {"setVerticalDigits", Verb::setVerticalDigits, 2, twoDigits, LabelState::ready, Status::ok, Status::ok},
    {"setTextAlign", Verb::setTextAlign, TextAlign::center, centeredLabel, LabelState::ready, Status::ok, Status::ok},
    {"setJustifyMethod", Verb::setJustifyMethod, JustifyMethod::perCharacter, perCharacterLabel, LabelState::ready,
     Status::ok, Status::ok},
    {"setLineSpacing", Verb::setLineSpacing, 1.5, spacedLabel, LabelState::ready, Status::ok, Status::ok},
    {"setParagraphSpacing", Verb::setParagraphSpacing, 8, paragraphLabel, LabelState::ready, Status::ok, Status::ok},
    {"unknown writing mode", Verb::setWritingMode, static_cast<WritingMode>(-1),
     [](const LabelHandle& label) { return label.setWritingMode(static_cast<WritingMode>(-1)); }, LabelState::ready,
     Status::invalidValue, Status::invalidValue, "LabelHandle::setWritingMode: Unknown writing mode"},
    {"too many vertical digits", Verb::setVerticalDigits, 4,
     [](const LabelHandle& label) { return label.setVerticalDigits(4); }, LabelState::ready, Status::invalidValue,
     Status::invalidValue, "LabelHandle::setVerticalDigits: verticalDigits must be between 0 and 3"},
    {"unknown alignment", Verb::setTextAlign, static_cast<TextAlign>(-1),
     [](const LabelHandle& label) { return label.setTextAlign(static_cast<TextAlign>(-1)); }, LabelState::ready,
     Status::invalidValue, Status::invalidValue, "setTextAlign: Unknown text alignment"},
    {"unknown justification", Verb::setJustifyMethod, static_cast<JustifyMethod>(-1),
     [](const LabelHandle& label) { return label.setJustifyMethod(static_cast<JustifyMethod>(-1)); },
     LabelState::ready, Status::invalidValue, Status::invalidValue, "setJustifyMethod: Unknown justification method"},
    {"line spacing out of range", Verb::setLineSpacing, 0.5,
     [](const LabelHandle& label) { return label.setLineSpacing(0.5); }, LabelState::ready, Status::invalidValue,
     Status::invalidValue, "setLineSpacing: Line spacing is 1.0 to 3.0 times the line height"},
    {"paragraph spacing out of range", Verb::setParagraphSpacing, 49,
     [](const LabelHandle& label) { return label.setParagraphSpacing(49); }, LabelState::ready, Status::invalidValue,
     Status::invalidValue, "setParagraphSpacing: Paragraph spacing is 0 to 48 DIP"},
    // The writing verbs act for a user, who cannot reach behind a dialog; the text flow verbs configure, as the owner does.
    {"setWritingMode behind a dialog", Verb::setWritingMode, WritingMode::vertical, verticalLabel,
     LabelState::behindDialog, Status::ok, Status::blockedByModal},
    {"setVerticalDigits behind a dialog", Verb::setVerticalDigits, 2, twoDigits, LabelState::behindDialog, Status::ok,
     Status::blockedByModal},
    {"setTextAlign behind a dialog", Verb::setTextAlign, TextAlign::center, centeredLabel, LabelState::behindDialog,
     Status::ok, Status::ok},
    {"setWritingMode removed", Verb::setWritingMode, WritingMode::vertical, verticalLabel, LabelState::removed,
     Status::notFound, Status::notFound},
    {"setVerticalDigits removed", Verb::setVerticalDigits, 2, twoDigits, LabelState::removed, Status::notFound,
     Status::notFound},
    {"setTextAlign removed", Verb::setTextAlign, TextAlign::center, centeredLabel, LabelState::removed,
     Status::notFound, Status::notFound},
    {"setJustifyMethod removed", Verb::setJustifyMethod, JustifyMethod::perCharacter, perCharacterLabel,
     LabelState::removed, Status::notFound, Status::notFound},
    {"setLineSpacing removed", Verb::setLineSpacing, 1.5, spacedLabel, LabelState::removed, Status::notFound,
     Status::notFound},
    {"setParagraphSpacing removed", Verb::setParagraphSpacing, 8, paragraphLabel, LabelState::removed,
     Status::notFound, Status::notFound},
};
// The label property a request writes, as the snapshot shows it.
bool shows(const ComponentSnapshot& s, Verb verb, const Argument& argument) {
    switch (verb) {
    case Verb::setWritingMode: return s.writingMode == std::get<WritingMode>(argument);
    case Verb::setVerticalDigits: return s.verticalDigits == std::get<int>(argument);
    case Verb::setTextAlign: return s.textAlign == std::get<TextAlign>(argument);
    case Verb::setJustifyMethod: return s.justifyMethod == std::get<JustifyMethod>(argument);
    case Verb::setLineSpacing: return s.lineSpacing == std::get<double>(argument);
    default: return s.paragraphSpacing == std::get<int>(argument);
    }
}

void labelChannelsAcceptAndRefuseAlike() {
    for (const auto& row : labelRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            LabelFixture f;
            if (row.state == LabelState::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == LabelState::removed) check(bool(f.label.remove()), what.c_str());
            const auto before = f.label.describe();
            const auto diagnostics = f.ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
            auto tree = f.ui->semantics();
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            const Result result = typed ? row.typed(f.label) : tree.perform({"label"}, row.verb, row.argument);

            check(result.status == (typed ? row.typedStatus : row.semanticStatus), what.c_str());
            const bool reported = typed && row.diagnostic;
            check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported)
                check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.diagnostic, what.c_str());
            check(!f.ui->stopReason(), what.c_str());
            if (result) {
                check(shows(test::requireValue(f.label.describe()), row.verb, row.argument), (what + " state").c_str());
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0, (what + " notifications").c_str());
            const auto after = f.label.describe();
            check(after.status == before.status, what.c_str());
            if (before) check(*after.get() == *before.get(), (what + " state").c_str());
        }
}

// Connecting and removing have no semantic verb, and a label offers the semantic tree no input.
void labelOwnerOperationsAndUnofferedVerbs() {
    {
        LabelFixture f;
        check(bool(f.label.connectSource(labelReading)) && test::requireValue(f.label.describe()).value == u"read",
              "A reader supplies the text");
        check(bool(f.label.connectSource(Source<std::u16string>{[] { return std::u16string(u"source"); },
                                                              test::ignoreNotifications})) &&
              test::requireValue(f.label.describe()).value == u"source", "A source replaces the reader");
        auto tree = f.ui->semantics();
        for (const Verb verb : {Verb::focus, Verb::invoke, Verb::toggle, Verb::confirm})
            check(tree.perform({"label"}, verb).status == Status::notSupported, "A label offers no input");
        check(bool(f.label.remove()), "Remove the label");
        check(f.label.remove().status == Status::notFound &&
              f.label.connectSource(labelReading).status == Status::notFound, "A removed label refuses");
        check(f.ui->diagnostics().empty() && !f.ui->stopReason(), "None of this is a usage error");
    }
    LabelFixture f;
    check(f.label.connectSource(Source<std::u16string>{labelReading, [](std::function<void()>) -> std::function<void()> {
              throw std::runtime_error("subscribe failed");
          }}).status == Status::failed && test::requireValue(f.label.describe()).value == u"text" && !f.ui->stopReason(),
          "A first subscription that throws leaves the label unbound");
}

void labelCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addLabel({.id = "label"})), "Create the label that takes the id");
    const auto refused = [&](ComponentConfig config, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addLabel(std::move(config));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addLabel: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, "id must not be empty");
    refused({.id = "label"}, "id 'label' is already in use; existing component type: label");
    refused({.id = "spaced", .lineSpacing = 9.0}, "config has invalid text alignment, justification, or spacing");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

void labelInternalFailureNamesTheOperation() {
    for (const auto& row : labelUsageErrors) {
        LabelFixture f(row.dialogName);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.label);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The same for the two paged types, which differ in their typed names. Page "one" is current; "two" is enabled and holds
// nothing; "off" is disabled.
const std::vector<TabPage> tabPages{{{"one"}, u"One", true, {}}, {{"two"}, u"Two", true, {}}, {{"off"}, u"Off", false, {}}};
template <class Handle> struct Paged;
template <> struct Paged<TabsHandle> {
    static constexpr const char* chooseName = "TabsHandle::activate";
    static constexpr const char* focusName = "TabsHandle::focus";
    static TabsHandle create(Ui& ui) { return test::requireValue(ui.addTabs({.id = "pages"}, tabPages)); }
    static Result choose(const TabsHandle& pages, OptionValue page) { return pages.activate(std::move(page)); }
    static Query<OptionValue> chosen(const TabsHandle& pages) { return pages.active(); }
};
template <> struct Paged<NavigationListHandle> {
    static constexpr const char* chooseName = "NavigationListHandle::select";
    static constexpr const char* focusName = "NavigationListHandle::focus";
    static NavigationListHandle create(Ui& ui) {
        return test::requireValue(ui.addNavigationList({.id = "pages"}, tabPages, {"one"}));
    }
    static Result choose(const NavigationListHandle& pages, OptionValue page) { return pages.select(std::move(page)); }
    static Query<OptionValue> chosen(const NavigationListHandle& pages) { return pages.selected(); }
};
// Move the arguments into the public call so only the framework's allocations can fail. Some page operations
// need no allocation at all, even when the page and member IDs exceed inline storage.
enum class PageAction { choose, focus, disable, addMember };
template <class Handle, PageAction action> void pageActionContainsAllocationFailures() {
    const OptionValue first{std::string(120, 'a')};
    const OptionValue second{std::string(120, 'b')};
    const std::vector<TabPage> items{{first, u"One", true, {}}, {second, u"Two", true, {}}};
    for (int allowed = 0; ; ++allowed) {
        auto ui = test::createUi();
        ComponentHandle member = test::requireValue(ui->addButton({.id = std::string(120, 'm')}));
        OptionValue page = second;
        const auto pages = [&] {
            if constexpr (std::is_same_v<Handle, TabsHandle>)
                return test::requireValue(ui->addTabs({.id = "pages"}, items));
            else
                return test::requireValue(ui->addNavigationList({.id = "pages"}, items, first));
        }();
        const auto result = [&] {
            RejectAllocations reject(allowed, true);
            if constexpr (action == PageAction::choose) return Paged<Handle>::choose(pages, std::move(page));
            if constexpr (action == PageAction::focus) return pages.focus(std::move(page));
            if constexpr (action == PageAction::disable) return pages.enablePage(std::move(page), false);
            if constexpr (action == PageAction::addMember) return pages.addMember(std::move(page), std::move(member));
        }();
        if (rejectedAllocations == 0) {
            check(result && !ui->stopReason(), "The page operation accepts long IDs");
            return;
        }
        check(result.status == Status::failed, "The page operation reports allocation failure");
        check(ui->stopReason() && ui->stopReason()->kind == StopReasonKind::internalError,
              "A failed allocation in a page operation stops the UI");
    }
}

template <class Handle> struct PagedFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    Handle pages = Paged<Handle>::create(*ui);
    ButtonHandle member = test::requireValue(ui->addButton({.id = "member"}));
    int changes = 0;
    PagedFixture() { check(bool(pages.onPageChange([this](OptionValue, OptionValue) { ++changes; })), "Observe page changes"); }
};
template <class Handle> struct PagedUsageError {
    const char* operation;
    const char* message;
    Result (*request)(PagedFixture<Handle>&);
};
template <class Handle> const PagedUsageError<Handle> pagedUsageErrors[] = {
    {Paged<Handle>::chooseName, "Unknown page",
     [](PagedFixture<Handle>& f) { return Paged<Handle>::choose(f.pages, {"missing"}); }},
    {Paged<Handle>::focusName, "Unknown page", [](PagedFixture<Handle>& f) { return f.pages.focus({"missing"}); }},
    {"enablePage", "Unknown page", [](PagedFixture<Handle>& f) { return f.pages.enablePage({"missing"}, false); }},
    {"enablePage", "Active page cannot be disabled",
     [](PagedFixture<Handle>& f) { return f.pages.enablePage({"one"}, false); }},
    {"addMember", "Unknown page", [](PagedFixture<Handle>& f) { return f.pages.addMember({"missing"}, f.member); }},
    {"addMember", "The member must be live in this UI and belong to no page or dialog",
     [](PagedFixture<Handle>& f) { return f.pages.addMember({"two"}, ComponentHandle{}); }},
};

template <class Handle> void pagedUsageErrorsChangeNothing() {
    for (const auto& row : pagedUsageErrors<Handle>) {
        PagedFixture<Handle> f;
        const auto before = test::requireValue(f.pages.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1 &&
              f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.operation + ": " + row.message,
              row.operation);
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && f.changes == 0, row.operation);
        check(test::requireValue(f.pages.describe()) == before, row.operation);
        check(!f.ui->stopReason(), row.operation);
    }
}

// The paged operations the semantic tree also offers, asked for through each channel. `choose` is the tabs' activate and
// the navigation list's select; the semantic tree calls both select.
enum class PagesCondition { ready, behindDialog, changing };
struct PagedRequest {
    const char* what;
    Verb verb;
    const char* page;  // null: the component itself
    PagesCondition condition;
    Status typed, semantic;
    bool diagnosed = false;  // the typed handle reports an unknown page
};
const PagedRequest pagedRequests[] = {
    {"choose", Verb::select, "two", PagesCondition::ready, Status::ok, Status::ok},
    {"choose the current page", Verb::select, "one", PagesCondition::ready, Status::ok, Status::ok},
    {"choose a disabled page", Verb::select, "off", PagesCondition::ready, Status::disabled, Status::disabled},
    // The semantic tree has no node for a page that does not exist.
    {"choose an unknown page", Verb::select, "missing", PagesCondition::ready, Status::invalidValue, Status::notFound,
     true},
    {"choose behind a dialog", Verb::select, "two", PagesCondition::behindDialog, Status::blockedByModal,
     Status::blockedByModal},
    {"choose during a page change", Verb::select, "one", PagesCondition::changing, Status::busy, Status::busy},
    {"focus a page", Verb::focus, "two", PagesCondition::ready, Status::ok, Status::ok},
    {"focus a disabled page", Verb::focus, "off", PagesCondition::ready, Status::disabled, Status::disabled},
    {"focus an unknown page", Verb::focus, "missing", PagesCondition::ready, Status::invalidValue, Status::notFound,
     true},
    {"focus a page behind a dialog", Verb::focus, "two", PagesCondition::behindDialog, Status::blockedByModal,
     Status::blockedByModal},
    {"focus", Verb::focus, nullptr, PagesCondition::ready, Status::ok, Status::ok},
    {"focus behind a dialog", Verb::focus, nullptr, PagesCondition::behindDialog, Status::blockedByModal,
     Status::blockedByModal},
};

template <class Handle> void pagedChannelsAcceptAndRefuseAlike() {
    using Type = Paged<Handle>;
    for (const auto& row : pagedRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            PagedFixture<Handle> f;
            auto tree = f.ui->semantics();
            const auto request = [&]() -> Result {
                if (!typed)
                    return tree.perform(row.page ? NodeRef{"pages", OptionValue{row.page}} : NodeRef{"pages"}, row.verb);
                if (!row.page) return f.pages.focus();
                if (row.verb == Verb::select) return Type::choose(f.pages, {row.page});
                return f.pages.focus({row.page});
            };
            if (row.condition == PagesCondition::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            Result during;
            std::size_t reportedDuring = 0;
            if (row.condition == PagesCondition::changing) {
                check(bool(f.pages.onPageChange([&](OptionValue, OptionValue) {
                    const auto diagnostics = f.ui->diagnostics().size();
                    during = request();
                    reportedDuring = f.ui->diagnostics().size() - diagnostics;
                })), what.c_str());
                check(bool(Type::choose(f.pages, {"two"})), what.c_str());
                check(during.status == (typed ? row.typed : row.semantic) && reportedDuring == 0, what.c_str());
                check(test::requireValue(Type::chosen(f.pages)) == OptionValue{"two"}, what.c_str());
                continue;
            }
            const auto before = test::requireValue(f.pages.describe());
            const auto diagnostics = f.ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            const auto result = request();

            check(result.status == (typed ? row.typed : row.semantic), what.c_str());
            const bool reported = typed && row.diagnosed;
            check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported) {
                const auto* name = row.verb == Verb::select ? Type::chooseName : Type::focusName;
                check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + name + ": Unknown page",
                      what.c_str());
            }
            check(!f.ui->stopReason(), what.c_str());
            const auto after = test::requireValue(f.pages.describe());
            if (result) {
                const bool chooses = row.verb == Verb::select && std::string_view(row.page) == "two";
                check(f.changes == (chooses ? 1 : 0), (what + " page changes").c_str());
                check(test::requireValue(Type::chosen(f.pages)) == OptionValue{chooses ? "two" : "one"}, what.c_str());
                if (row.verb == Verb::focus)
                    check(after.focused && after.candidate == OptionValue{row.page ? row.page : "one"},
                          (what + " focus").c_str());
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0 && f.changes == 0, (what + " notifications").c_str());
            check(after == before, (what + " state").c_str());
        }
}

void tabsCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addTabs({.id = "tabs"}, tabPages)), "Create the tabs that take the id");
    const auto member = test::requireValue(ui->addButton({.id = "member"}));
    const auto refused = [&](ComponentConfig config, std::vector<TabPage> pages, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addTabs(std::move(config), std::move(pages));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addTabs: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, tabPages, "id must not be empty");
    refused({.id = "tabs"}, tabPages, "id 'tabs' is already in use; existing component type: tabs");
    refused({.id = "spaced", .lineSpacing = 2.0}, tabPages,
            "config has invalid text alignment, justification, or spacing");
    refused({.id = "none"}, {}, "pages must start with an enabled tab");
    refused({.id = "off"}, {{{"one"}, u"One", false, {}}}, "pages must start with an enabled tab");
    refused({.id = "twice"}, {{{"one"}, u"One", true, {}}, {{"one"}, u"Again", true, {}}},
            "pages must have distinct nonempty IDs");
    refused({.id = "shared"}, {{{"one"}, u"One", true, {member}}, {{"two"}, u"Two", true, {member}}},
            "pages must have distinct live members that belong to no page");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
    check(bool(ui->addTabs({.id = "free"}, {{{"one"}, u"One", true, {member}}})), "A refusal takes no member");
}

void navigationListCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addNavigationList({.id = "pages"}, tabPages, {"one"})), "Create the list that takes the id");
    const auto member = test::requireValue(ui->addButton({.id = "member"}));
    const auto refused = [&](ComponentConfig config, std::vector<NavigationPage> pages, OptionValue initial,
                             const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addNavigationList(std::move(config), std::move(pages), std::move(initial));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addNavigationList: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, tabPages, {"one"}, "id must not be empty");
    refused({.id = "pages"}, tabPages, {"one"}, "id 'pages' is already in use; existing component type: navigation_list");
    refused({.id = "spaced", .lineSpacing = 2.0}, tabPages, {"one"},
            "config has invalid text alignment, justification, or spacing");
    refused({.id = "none"}, {}, {"one"}, "pages must contain at least one navigation page");
    refused({.id = "unknown"}, tabPages, {"missing"}, "initial must identify an enabled page");
    refused({.id = "off"}, tabPages, {"off"}, "initial must identify an enabled page");
    refused({.id = "blank"}, {{{"  "}, u"Blank", true, {}}}, {"  "},
            "pages must have distinct IDs that are neither empty nor whitespace");
    refused({.id = "twice"}, {{{"one"}, u"One", true, {}}, {{"one"}, u"Again", true, {}}}, {"one"},
            "pages must have distinct IDs that are neither empty nor whitespace");
    refused({.id = "shared"}, {{{"one"}, u"One", true, {member}}, {{"two"}, u"Two", true, {member}}}, {"one"},
            "pages must have distinct live members that belong to no page or dialog");
    check(!ui->stopReason(), "A refused creation does not stop the UI");
    check(bool(ui->addNavigationList({.id = "free"}, {{{"one"}, u"One", true, {member}}}, {"one"})),
          "A refusal takes no member");
}

template <class Handle> void pagedInternalFailureNamesTheOperation() {
    for (const auto& row : pagedUsageErrors<Handle>) {
        PagedFixture<Handle> f;
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The text field's own operations (creation, basic operations and data connection) that have a usage error. A rich field
// has its own source and writes. CheckboxWiring says what is connected before the request.
struct TextUsageError {
    const char* operation;
    const char* message;
    CheckboxWiring wiring;
    Result (*request)(const TextFieldHandle&);
    bool rich = false;
    bool dialogMember = false;
    bool buildsArgument = false;  // the request itself allocates under a checked standard library
    bool buildsList = false;      // and under every one
};
constexpr const char* textUnwired = "Connect an explicit write timing before editing";
constexpr const char* textSourceMessage = "A text source requires read and subscribe";
constexpr const char* textRichSourceMessage = "A rich text source requires read and subscribe";
constexpr const char* textStyleRangeMessage = "begin and end must form a valid UTF-16 text range";
constexpr const char* textColorMessage = "Color names must be nonempty and distinct";
const TextUsageError textUsageErrors[] = {
    {"TextFieldHandle::setValue", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.setValue(u"New"); }, false, false, true},
    {"TextFieldHandle::setValue", "Enter valid single-line text (up to 4 UTF-16 code units)", CheckboxWiring::immediate,
     [](const TextFieldHandle& field) { return field.setValue(u"Longer"); }, false, false, true},
    {"TextFieldHandle::setRichValue", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.setRichValue({u"New", {}}); }, true, false, true},
    // The style and color operations: only a rich field has them.
    {"TextFieldHandle::setStyle", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.setStyle(0, 1, {.bold = true}); }, true},
    {"TextFieldHandle::setStyle", textStyleRangeMessage, CheckboxWiring::immediate,
     [](const TextFieldHandle& field) { return field.setStyle(2, 1, {.bold = true}); }, true},
    {"TextFieldHandle::setStyle", textStyleRangeMessage, CheckboxWiring::confirmed,
     [](const TextFieldHandle& field) { return field.setStyle(0, 4, {.bold = true}); }, true},
    {"TextFieldHandle::applyStyle", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.applyStyle({.bold = true}); }, true},
    {"TextFieldHandle::toggleStyle", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.toggleStyle(StyleAttribute::bold); }, true},
    {"TextFieldHandle::setTypingStyle", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.setTypingStyle({.bold = true}); }, true, false, true},
    {"TextFieldHandle::setColors", textColorMessage, CheckboxWiring::immediate,
     [](const TextFieldHandle& field) { return field.setColors({{"", {}, {}}}); }, true, false, true, true},
    {"TextFieldHandle::setColors", textColorMessage, CheckboxWiring::none,
     [](const TextFieldHandle& field) { return field.setColors({{"same", {}, {}}, {"same", {}, {}}}); }, true, false, true, true},
    {"TextFieldHandle::resetToSource", "Text source is not connected", CheckboxWiring::none,
     [](const TextFieldHandle& field) { return field.resetToSource(); }},
    {"TextFieldHandle::useLatest", "Text source is not connected", CheckboxWiring::none,
     [](const TextFieldHandle& field) { return field.useLatest(); }},
    {"TextFieldHandle::confirm", "No confirmed write is connected", CheckboxWiring::immediate,
     [](const TextFieldHandle& field) { return field.confirm(); }},
    {"TextFieldHandle::connectSource", textSourceMessage, CheckboxWiring::confirmed,
     [](const TextFieldHandle& field) { return field.connectSource({{}, test::ignoreNotifications}); }},
    {"TextFieldHandle::connectSource", textSourceMessage, CheckboxWiring::confirmed,
     [](const TextFieldHandle& field) { return field.connectSource({[] { return std::u16string(); }, {}}); }},
    {"TextFieldHandle::connectRichSource", textRichSourceMessage, CheckboxWiring::confirmed,
     [](const TextFieldHandle& field) { return field.connectRichSource({{}, test::ignoreNotifications}); }, true},
    {"TextFieldHandle::connectRichSource", textRichSourceMessage, CheckboxWiring::confirmed,
     [](const TextFieldHandle& field) { return field.connectRichSource({[] { return RichText{}; }, {}}); }, true},
    {"connectImmediate", checkboxWriteMessage, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.connectImmediate({}); }},
    {"connectImmediate", checkboxWriteMessage, CheckboxWiring::confirmed,
     [](const TextFieldHandle& field) { return field.connectImmediate([](const auto&) { return Result{}; }); }},
    {"connectConfirmed", checkboxWriteMessage, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.connectConfirmed({}); }},
    {"connectConfirmed", checkboxWriteMessage, CheckboxWiring::none,
     [](const TextFieldHandle& field) { return field.connectConfirmed([](const auto&) { return Result{}; }); }},
    {"TextFieldHandle::connectRichImmediate", "A write callback is required", CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.connectRichImmediate({}); }, true},
    {"TextFieldHandle::connectRichConfirmed", "A write callback is required", CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.connectRichConfirmed({}); }, true},
    {"connectImmediate", checkboxWriteMessage, CheckboxWiring::confirmed,
     [](const TextFieldHandle& field) { return field.connectRichImmediate([](const auto&) { return Result{}; }); }, true},
    {"connectConfirmed", checkboxWriteMessage, CheckboxWiring::none,
     [](const TextFieldHandle& field) { return field.connectRichConfirmed([](const auto&) { return Result{}; }); }, true},
    {"removeComponent", "Dialog references must remain alive", CheckboxWiring::confirmed,
     [](const TextFieldHandle& field) { return field.remove(); }, false, true},
    {"TextFieldHandle::paste", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.paste(u"New"); }},
    {"TextFieldHandle::paste", "Enter valid single-line text (up to 4 UTF-16 code units)", CheckboxWiring::immediate,
     [](const TextFieldHandle& field) { return field.paste(u"Longer"); }},
    {"TextFieldHandle::undo", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.undo(); }},
    {"TextFieldHandle::redo", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.redo(); }},
    {"TextFieldHandle::cut", textUnwired, CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.cut(); }},
    {"TextFieldHandle::select", "anchor and caret must be valid UTF-16 offsets", CheckboxWiring::source,
     [](const TextFieldHandle& field) { return field.select(4, 0); }},
    {"TextFieldHandle::select", "anchor and caret must be valid UTF-16 offsets", CheckboxWiring::immediate,
     [](const TextFieldHandle& field) { return field.select(0, 4); }},
};

// A text field "box" holding "Old", at most four code units long; a rich one is multi-line.
struct TextFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    TextFieldHandle field;
    int writes = 0;
    explicit TextFixture(const TextUsageError& row) : TextFixture(row.wiring, row.rich, row.operation, row.dialogMember) {}
    TextFixture(CheckboxWiring wiring, bool rich, const char* what, bool dialogMember = false) {
        field = test::requireValue(ui->addTextField({.id = "box", .maxLength = 4, .multiline = rich, .rich = rich}));
        if (wiring != CheckboxWiring::none)
            check(bool(rich ? field.connectRichSource({[] { return RichText{u"Old", {}}; }, test::ignoreNotifications})
                            : field.connectSource({[] { return std::u16string(u"Old"); }, test::ignoreNotifications})), what);
        auto write = [this](const auto&) { ++writes; return Result{}; };
        if (wiring == CheckboxWiring::immediate)
            check(bool(rich ? field.connectRichImmediate(write) : field.connectImmediate(write)), what);
        if (wiring == CheckboxWiring::confirmed)
            check(bool(rich ? field.connectRichConfirmed(write) : field.connectConfirmed(write)), what);
        if (!dialogMember) return;
        const auto close = test::requireValue(ui->addButton({.id = "close"}));
        const auto opener = test::requireValue(ui->addButton({.id = "opener"}));
        const auto title = test::requireValue(ui->addLabel({.id = "title"}));
        test::requireValue(ui->addDialog("dialog", {field, close, title}, close, opener, [](bool) {}, title));
    }
};

bool sameTextState(const ComponentSnapshot& a, const ComponentSnapshot& b) {
    return a.value == b.value && a.enabled == b.enabled && a.readOnly == b.readOnly && a.error == b.error &&
           a.sourceConflict == b.sourceConflict && a.focused == b.focused;
}

void textFieldUsageErrorsChangeNothing() {
    for (const auto& row : textUsageErrors) {
        TextFixture f(row);
        const auto before = test::requireValue(f.field.describe());
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto tree = f.ui->semantics();
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.field).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1, row.operation);
        if (f.ui->diagnostics().back() != std::string("Isoduo usageError ") + row.operation + ": " + row.message)
            throw std::runtime_error("Diagnosed as \"" + f.ui->diagnostics().back() + "\"");
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && f.writes == 0, row.operation);
        check(sameTextState(test::requireValue(f.field.describe()), before), row.operation);
        if (row.rich)
            check(test::requireValue(f.field.richValue()).spans.empty() && test::requireValue(f.field.colors()).empty() &&
                  test::requireValue(f.field.typingStyle()) == TextStyle{}, row.operation);
        check(!f.ui->stopReason(), row.operation);
    }
}

// The text field operations the semantic tree also offers, asked for through each channel. Both give the same answer;
// only the typed handle reports a usage error as a diagnostic (ADR 0022).
enum class TextState { ready, readOnly, disabled, behindDialog, removed };
enum class TextAsk { focus, setValue, tooLong, confirm };
struct TextRequest {
    const char* what;
    TextAsk ask;
    CheckboxWiring wiring;
    TextState state;
    Status typed, semantic;
    int writes = 0;
    const char* diagnostic = nullptr;  // what the typed handle reports, after the operation name's "TextFieldHandle::"
};
constexpr const char* unwiredValue = "Connect an explicit write timing before editing";
const TextRequest textRequests[] = {
    {"focus", TextAsk::focus, CheckboxWiring::none, TextState::ready, Status::ok, Status::ok},
    {"focus read-only", TextAsk::focus, CheckboxWiring::none, TextState::readOnly, Status::ok, Status::ok},
    {"focus disabled", TextAsk::focus, CheckboxWiring::none, TextState::disabled, Status::disabled, Status::disabled},
    {"focus behind a dialog", TextAsk::focus, CheckboxWiring::none, TextState::behindDialog, Status::blockedByModal,
     Status::blockedByModal},
    {"focus removed", TextAsk::focus, CheckboxWiring::none, TextState::removed, Status::notFound, Status::notFound},
    {"set unconnected", TextAsk::setValue, CheckboxWiring::none, TextState::ready, Status::invalidValue,
     Status::invalidValue, 0, unwiredValue},
    {"set read-only source", TextAsk::setValue, CheckboxWiring::source, TextState::ready, Status::invalidValue,
     Status::invalidValue, 0, unwiredValue},
    {"set immediate", TextAsk::setValue, CheckboxWiring::immediate, TextState::ready, Status::ok, Status::ok, 1},
    {"set confirmed", TextAsk::setValue, CheckboxWiring::confirmed, TextState::ready, Status::ok, Status::ok},
    {"set a read-only field", TextAsk::setValue, CheckboxWiring::immediate, TextState::readOnly, Status::readOnly,
     Status::readOnly},
    {"set disabled", TextAsk::setValue, CheckboxWiring::immediate, TextState::disabled, Status::disabled,
     Status::disabled},
    {"set behind a dialog", TextAsk::setValue, CheckboxWiring::immediate, TextState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"set removed", TextAsk::setValue, CheckboxWiring::immediate, TextState::removed, Status::notFound,
     Status::notFound},
    {"set too long", TextAsk::tooLong, CheckboxWiring::immediate, TextState::ready, Status::invalidValue,
     Status::invalidValue, 0, ""},
    {"confirm", TextAsk::confirm, CheckboxWiring::confirmed, TextState::ready, Status::ok, Status::ok, 1},
    {"confirm read-only", TextAsk::confirm, CheckboxWiring::confirmed, TextState::readOnly, Status::ok, Status::ok, 1},
    {"confirm disabled", TextAsk::confirm, CheckboxWiring::confirmed, TextState::disabled, Status::disabled,
     Status::disabled},
    {"confirm behind a dialog", TextAsk::confirm, CheckboxWiring::confirmed, TextState::behindDialog,
     Status::blockedByModal, Status::blockedByModal},
    {"confirm removed", TextAsk::confirm, CheckboxWiring::confirmed, TextState::removed, Status::notFound,
     Status::notFound},
    // A node without a confirmed write has no confirm action at all, as for every field type.
    {"confirm without a confirmed write", TextAsk::confirm, CheckboxWiring::immediate, TextState::ready,
     Status::invalidValue, Status::notSupported, 0, "No confirmed write is connected"},
};

void textFieldChannelsAcceptAndRefuseAlike() {
    for (const auto& row : textRequests)
        for (const bool rich : {false, true})
            for (const bool typed : {true, false}) {
                const auto what = std::string(row.what) + (rich ? " rich" : "") + (typed ? " (typed)" : " (semantic)");
                TextFixture f(row.wiring, rich, what.c_str());
                if (row.state == TextState::readOnly) check(bool(f.field.readOnly(true)), what.c_str());
                if (row.state == TextState::disabled) check(bool(f.field.enable(false)), what.c_str());
                if (row.state == TextState::behindDialog) {
                    const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                    const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                    const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                    const auto dialog = test::requireValue(
                        f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                    check(bool(dialog.open()), what.c_str());
                }
                if (row.state == TextState::removed) check(bool(f.field.remove()), what.c_str());
                const auto before = f.field.describe();
                const auto diagnostics = f.ui->diagnostics().size();
                int changes = 0, events = 0;
                check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
                auto tree = f.ui->semantics();
                auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

                const std::u16string value = row.ask == TextAsk::tooLong ? u"Longer" : u"New";
                Result result;
                if (row.ask == TextAsk::focus)
                    result = typed ? f.field.focus() : tree.perform({"box"}, Verb::focus);
                else if (row.ask == TextAsk::confirm)
                    result = typed ? f.field.confirm() : tree.perform({"box"}, Verb::confirm);
                else if (rich)
                    result = typed ? f.field.setRichValue({value, {}})
                                   : tree.perform({"box"}, Verb::setValue, RichText{value, {}});
                else
                    result = typed ? f.field.setValue(value) : tree.perform({"box"}, Verb::setValue, value);

                check(result.status == (typed ? row.typed : row.semantic), what.c_str());
                const bool reported = typed && row.diagnostic;
                check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
                if (reported) {
                    const bool editsValue = row.ask == TextAsk::setValue || row.ask == TextAsk::tooLong;
                    const std::string operation = std::string("Isoduo usageError TextFieldHandle::") +
                        (editsValue ? (rich ? "setRichValue: " : "setValue: ") : "confirm: ");
                    check(f.ui->diagnostics().back().starts_with(operation + row.diagnostic), what.c_str());
                }
                check(!f.ui->stopReason(), what.c_str());
                check(f.writes == row.writes, (what + " writes").c_str());
                if (result) {
                    if (row.ask == TextAsk::setValue)
                        check(test::requireValue(f.field.draft()) == u"New", (what + " draft").c_str());
                    continue;
                }
                tree.dispatchEvents();
                check(changes == 0 && events == 0, (what + " notifications").c_str());
                const auto after = f.field.describe();
                check(after.status == before.status, what.c_str());
                if (before) check(sameTextState(*after.get(), *before.get()), (what + " state").c_str());
            }
}

// The editing and clipboard operations through each channel, answering alike; only the typed handle reports a usage
// error. No clipboard is installed and nothing is selected, so copy and cut succeed without moving any text.
enum class TextEdit { paste, tooLongPaste, undo, redo, select, badSelect, copy, cut };
struct TextEditRequest {
    const char* what;
    TextEdit ask;
    CheckboxWiring wiring;
    TextState state;
    Status expected;
    int writes = 0;
    const char* diagnostic = nullptr;  // what the typed handle reports after the operation name
    bool history = true;  // a wired field first gets the edit that undo takes back, or that redo repeats
};
const TextEditRequest textEdits[] = {
    {"paste", TextEdit::paste, CheckboxWiring::immediate, TextState::ready, Status::ok, 1},
    {"paste confirmed", TextEdit::paste, CheckboxWiring::confirmed, TextState::ready, Status::ok},
    {"paste unconnected", TextEdit::paste, CheckboxWiring::source, TextState::ready, Status::invalidValue, 0, unwiredValue},
    {"paste too long", TextEdit::tooLongPaste, CheckboxWiring::immediate, TextState::ready, Status::invalidValue, 0,
     "Enter valid "},
    {"paste read-only", TextEdit::paste, CheckboxWiring::immediate, TextState::readOnly, Status::readOnly},
    {"paste disabled", TextEdit::paste, CheckboxWiring::immediate, TextState::disabled, Status::disabled},
    {"paste behind a dialog", TextEdit::paste, CheckboxWiring::immediate, TextState::behindDialog, Status::blockedByModal},
    {"paste removed", TextEdit::paste, CheckboxWiring::immediate, TextState::removed, Status::notFound},
    {"undo", TextEdit::undo, CheckboxWiring::immediate, TextState::ready, Status::ok, 1},
    {"undo nothing", TextEdit::undo, CheckboxWiring::immediate, TextState::ready, Status::emptyHistory, 0, nullptr, false},
    {"undo unconnected", TextEdit::undo, CheckboxWiring::source, TextState::ready, Status::invalidValue, 0, unwiredValue},
    {"undo read-only", TextEdit::undo, CheckboxWiring::immediate, TextState::readOnly, Status::readOnly},
    {"undo disabled", TextEdit::undo, CheckboxWiring::immediate, TextState::disabled, Status::disabled},
    {"undo behind a dialog", TextEdit::undo, CheckboxWiring::immediate, TextState::behindDialog, Status::blockedByModal},
    {"undo removed", TextEdit::undo, CheckboxWiring::immediate, TextState::removed, Status::notFound},
    {"redo", TextEdit::redo, CheckboxWiring::immediate, TextState::ready, Status::ok, 1},
    {"redo nothing", TextEdit::redo, CheckboxWiring::immediate, TextState::ready, Status::emptyHistory, 0, nullptr, false},
    {"redo unconnected", TextEdit::redo, CheckboxWiring::source, TextState::ready, Status::invalidValue, 0, unwiredValue},
    {"redo read-only", TextEdit::redo, CheckboxWiring::immediate, TextState::readOnly, Status::readOnly},
    {"redo removed", TextEdit::redo, CheckboxWiring::immediate, TextState::removed, Status::notFound},
    {"select", TextEdit::select, CheckboxWiring::source, TextState::ready, Status::ok},
    {"select read-only", TextEdit::select, CheckboxWiring::source, TextState::readOnly, Status::ok},
    {"select past the end", TextEdit::badSelect, CheckboxWiring::source, TextState::ready, Status::invalidValue, 0,
     "anchor and caret must be valid UTF-16 offsets"},
    {"select disabled", TextEdit::select, CheckboxWiring::source, TextState::disabled, Status::disabled},
    {"select behind a dialog", TextEdit::select, CheckboxWiring::source, TextState::behindDialog, Status::blockedByModal},
    {"select removed", TextEdit::select, CheckboxWiring::source, TextState::removed, Status::notFound},
    {"copy nothing", TextEdit::copy, CheckboxWiring::none, TextState::ready, Status::ok},
    {"copy read-only", TextEdit::copy, CheckboxWiring::source, TextState::readOnly, Status::ok},
    {"copy disabled", TextEdit::copy, CheckboxWiring::source, TextState::disabled, Status::disabled},
    {"copy behind a dialog", TextEdit::copy, CheckboxWiring::source, TextState::behindDialog, Status::blockedByModal},
    {"copy removed", TextEdit::copy, CheckboxWiring::source, TextState::removed, Status::notFound},
    {"cut nothing", TextEdit::cut, CheckboxWiring::immediate, TextState::ready, Status::ok},
    {"cut unconnected", TextEdit::cut, CheckboxWiring::source, TextState::ready, Status::invalidValue, 0, unwiredValue},
    {"cut read-only", TextEdit::cut, CheckboxWiring::immediate, TextState::readOnly, Status::readOnly},
    {"cut disabled", TextEdit::cut, CheckboxWiring::immediate, TextState::disabled, Status::disabled},
    {"cut behind a dialog", TextEdit::cut, CheckboxWiring::immediate, TextState::behindDialog, Status::blockedByModal},
    {"cut removed", TextEdit::cut, CheckboxWiring::immediate, TextState::removed, Status::notFound},
};

Result askTextEdit(TextFixture& f, SemanticTree& tree, TextEdit ask, bool typed) {
    switch (ask) {
    case TextEdit::paste: return typed ? f.field.paste(u"+") : tree.perform({"box"}, Verb::paste, std::u16string(u"+"));
    case TextEdit::tooLongPaste:
        return typed ? f.field.paste(u"Longer") : tree.perform({"box"}, Verb::paste, std::u16string(u"Longer"));
    case TextEdit::undo: return typed ? f.field.undo() : tree.perform({"box"}, Verb::undo);
    case TextEdit::redo: return typed ? f.field.redo() : tree.perform({"box"}, Verb::redo);
    case TextEdit::select: return typed ? f.field.select(0, 2) : tree.perform({"box"}, Verb::select, Selection{0, 2});
    case TextEdit::badSelect: return typed ? f.field.select(0, 9) : tree.perform({"box"}, Verb::select, Selection{0, 9});
    case TextEdit::copy: return typed ? f.field.copy() : tree.perform({"box"}, Verb::copy);
    case TextEdit::cut: return typed ? f.field.cut() : tree.perform({"box"}, Verb::cut);
    }
    return {};
}

void textFieldEditingChannelsAcceptAndRefuseAlike() {
    constexpr const char* names[] = {"paste", "paste", "undo", "redo", "select", "select", "copy", "cut"};
    for (const auto& row : textEdits)
        for (const bool rich : {false, true})
            for (const bool typed : {true, false}) {
                const auto what = std::string(row.what) + (rich ? " rich" : "") + (typed ? " (typed)" : " (semantic)");
                TextFixture f(row.wiring, rich, what.c_str());
                const bool wired = row.wiring == CheckboxWiring::immediate || row.wiring == CheckboxWiring::confirmed;
                if (wired && row.history && (row.ask == TextEdit::undo || row.ask == TextEdit::redo)) {
                    check(bool(rich ? f.field.setRichValue({u"New", {}}) : f.field.setValue(u"New")), what.c_str());
                    if (row.ask == TextEdit::redo) check(bool(f.field.undo()), what.c_str());
                }
                if (row.state == TextState::readOnly) check(bool(f.field.readOnly(true)), what.c_str());
                if (row.state == TextState::disabled) check(bool(f.field.enable(false)), what.c_str());
                if (row.state == TextState::behindDialog) {
                    const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                    const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                    const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                    const auto dialog = test::requireValue(
                        f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                    check(bool(dialog.open()), what.c_str());
                }
                if (row.state == TextState::removed) check(bool(f.field.remove()), what.c_str());
                f.writes = 0;
                const auto before = f.field.describe();
                const auto diagnostics = f.ui->diagnostics().size();
                int changes = 0, events = 0;
                check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
                auto tree = f.ui->semantics();
                auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

                const auto result = askTextEdit(f, tree, row.ask, typed);

                check(result.status == row.expected, what.c_str());
                const bool reported = typed && row.diagnostic;
                check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
                if (reported)
                    check(f.ui->diagnostics().back().starts_with(std::string("Isoduo usageError TextFieldHandle::") +
                              names[static_cast<int>(row.ask)] + ": " + row.diagnostic), what.c_str());
                check(!f.ui->stopReason(), what.c_str());
                check(f.writes == row.writes, (what + " writes").c_str());
                if (result) continue;
                tree.dispatchEvents();
                check(changes == 0 && events == 0, (what + " notifications").c_str());
                const auto after = f.field.describe();
                check(after.status == before.status, what.c_str());
                if (before) check(sameTextState(*after.get(), *before.get()), (what + " state").c_str());
            }
}

// The basic operations the semantic tree has no verb for: owner configuration, through the typed handle only. A disabled
// field accepts them; a removed one answers notFound, to them and to describe().
struct TextConfiguration {
    const char* what;
    Result (*request)(const TextFieldHandle&);
};
const TextConfiguration textConfigurations[] = {
    {"remove", [](const TextFieldHandle& field) { return field.remove(); }},
    {"setError", [](const TextFieldHandle& field) { return field.setError(u"Wrong"); }},
    {"enable", [](const TextFieldHandle& field) { return field.enable(true); }},
    {"readOnly", [](const TextFieldHandle& field) { return field.readOnly(true); }},
    {"onBlur", [](const TextFieldHandle& field) { return field.onBlur([] {}); }},
};

void textFieldConfigurationAnswersFromTheTable() {
    for (const auto& row : textConfigurations) {
        TextFixture f(CheckboxWiring::immediate, false, row.what);
        check(bool(f.field.enable(false)), row.what);
        const auto diagnostics = f.ui->diagnostics().size();
        check(bool(row.request(f.field)), row.what);
        check(f.ui->diagnostics().size() == diagnostics && !f.ui->stopReason() && f.writes == 0, row.what);
        TextFixture gone(CheckboxWiring::immediate, false, row.what);
        check(bool(gone.field.remove()), row.what);
        check(row.request(gone.field).status == Status::notFound && gone.field.describe().status == Status::notFound,
              row.what);
    }
}

void textFieldCreationNamesTheOperation() {
    auto ui = test::createUi();
    check(bool(ui->addTextField({.id = "box"})), "Create the text field that takes the id");
    const auto refused = [&](ComponentConfig config, const char* message) {
        const auto diagnostics = ui->diagnostics().size();
        const auto created = ui->addTextField(std::move(config));
        check(created.status == Status::invalidValue && !created.get() && ui->diagnostics().size() == diagnostics + 1,
              message);
        if (ui->diagnostics().back() != std::string("Isoduo usageError Ui::addTextField: ") + message)
            throw std::runtime_error("Diagnosed as \"" + ui->diagnostics().back() + "\"");
    };
    refused({.id = ""}, "id must not be empty");
    refused({.id = "box"}, "id 'box' is already in use; existing component type: text");
    refused({.id = "wide", .textAlign = TextAlign::distribute}, "config has invalid text alignment, justification, or spacing");
    constexpr const char* invalid = "config.value, config.visibleLines, or config.rich is invalid for the text field";
    refused({.id = "long", .value = u"Longer", .maxLength = 4}, invalid);
    refused({.id = "single", .rich = true}, invalid);
    refused({.id = "none", .multiline = true, .visibleLines = 0}, invalid);
    check(!ui->stopReason(), "A refused creation does not stop the UI");
}

void textFieldInternalFailureNamesTheOperation() {
    for (const auto& row : textUsageErrors) {
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
        // A checked standard library allocates for the request's own argument, before the operation starts.
        if (row.buildsArgument) continue;
#endif
        if (row.buildsList) continue;  // below
        TextFixture f(row);
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.field);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
    // A color list allocates as it is built, so it is built before allocations are refused.
    TextFixture f(CheckboxWiring::none, true, "TextFieldHandle::setColors");
    std::vector<NamedColor> colors{{"", {}, {}}};
    const auto result = [&] {
        RejectAllocations reject(0, true);
        return f.field.setColors(std::move(colors));
    }();
    const auto& stop = f.ui->stopReason();
    check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
          stop->kind == StopReasonKind::internalError && stop->where == "TextFieldHandle::setColors",
          "TextFieldHandle::setColors");
}

// The style operations the semantic tree also offers, asked for through each channel on a field holding "Old". Both give
// the same answer; only the typed handle reports a usage error as a diagnostic (ADR 0022).
enum class StyleAsk { range, badRange, typing };
struct TextStyleRequest {
    const char* what;
    StyleAsk ask;
    CheckboxWiring wiring;
    TextState state;
    Status status;
    int writes = 0;
    const char* diagnostic = nullptr;  // what the typed handle reports, operation included
    bool rich = true;
};
const TextStyleRequest textStyleRequests[] = {
    {"style a range", StyleAsk::range, CheckboxWiring::immediate, TextState::ready, Status::ok, 1},
    {"style a confirmed field", StyleAsk::range, CheckboxWiring::confirmed, TextState::ready, Status::ok},
    {"style an invalid range", StyleAsk::badRange, CheckboxWiring::immediate, TextState::ready, Status::invalidValue, 0,
     "TextFieldHandle::setStyle: begin and end must form a valid UTF-16 text range"},
    {"style unconnected", StyleAsk::range, CheckboxWiring::source, TextState::ready, Status::invalidValue, 0,
     "TextFieldHandle::setStyle: Connect an explicit write timing before editing"},
    {"style read-only", StyleAsk::range, CheckboxWiring::immediate, TextState::readOnly, Status::readOnly},
    {"style disabled", StyleAsk::range, CheckboxWiring::immediate, TextState::disabled, Status::disabled},
    {"style behind a dialog", StyleAsk::range, CheckboxWiring::immediate, TextState::behindDialog,
     Status::blockedByModal},
    {"style removed", StyleAsk::range, CheckboxWiring::immediate, TextState::removed, Status::notFound},
    {"style a plain field", StyleAsk::range, CheckboxWiring::immediate, TextState::ready, Status::notSupported, 0,
     nullptr, false},
    {"type in a style", StyleAsk::typing, CheckboxWiring::immediate, TextState::ready, Status::ok},
    {"type unconnected", StyleAsk::typing, CheckboxWiring::source, TextState::ready, Status::invalidValue, 0,
     "TextFieldHandle::setTypingStyle: Connect an explicit write timing before editing"},
    {"type read-only", StyleAsk::typing, CheckboxWiring::immediate, TextState::readOnly, Status::readOnly},
    {"type in a plain field", StyleAsk::typing, CheckboxWiring::immediate, TextState::ready, Status::notSupported, 0,
     nullptr, false},
};

void textFieldStyleChannelsAcceptAndRefuseAlike() {
    for (const auto& row : textStyleRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            TextFixture f(row.wiring, row.rich, what.c_str());
            if (row.state == TextState::readOnly) check(bool(f.field.readOnly(true)), what.c_str());
            if (row.state == TextState::disabled) check(bool(f.field.enable(false)), what.c_str());
            if (row.state == TextState::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == TextState::removed) check(bool(f.field.remove()), what.c_str());
            const auto diagnostics = f.ui->diagnostics().size();
            auto tree = f.ui->semantics();

            const StyleEdit edit = row.ask == StyleAsk::badRange ? StyleEdit{2, 1, {.bold = true}}
                                                                 : StyleEdit{0, 1, {.bold = true}};
            const TextStyle bold{.bold = true};
            Result result;
            if (row.ask == StyleAsk::typing)
                result = typed ? f.field.setTypingStyle(bold) : tree.perform({"box"}, Verb::setTypingStyle, bold);
            else
                result = typed ? f.field.setStyle(edit.begin, edit.end, edit.change)
                               : tree.perform({"box"}, Verb::setStyle, edit);

            check(result.status == row.status, what.c_str());
            const bool reported = typed && row.diagnostic;
            check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported)
                check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.diagnostic, what.c_str());
            check(!f.ui->stopReason(), what.c_str());
            check(f.writes == row.writes, (what + " writes").c_str());
            if (!row.rich || row.state == TextState::removed) continue;
            const bool styled = bool(result) && row.ask == StyleAsk::range;
            check(test::requireValue(f.field.richValue()).spans.empty() != styled, (what + " styles").c_str());
            check(test::requireValue(f.field.typingStyle()).bold == bool(result), (what + " typing").c_str());
        }
}

// The color list is owner configuration of a rich field: a disabled or read-only one accepts it.
void textFieldColorsAnswerFromTheTable() {
    const std::vector<NamedColor> colors{{"red", {200, 0, 0}, {255, 120, 120}}};
    struct Row { const char* what; TextState state; bool rich; Status status; };
    const Row rows[] = {
        {"ready", TextState::ready, true, Status::ok},
        {"read-only", TextState::readOnly, true, Status::ok},
        {"disabled", TextState::disabled, true, Status::ok},
        {"removed", TextState::removed, true, Status::notFound},
        {"plain", TextState::ready, false, Status::notSupported},
    };
    for (const auto& row : rows) {
        TextFixture f(CheckboxWiring::none, row.rich, row.what);
        if (row.state == TextState::readOnly) check(bool(f.field.readOnly(true)), row.what);
        if (row.state == TextState::disabled) check(bool(f.field.enable(false)), row.what);
        if (row.state == TextState::removed) check(bool(f.field.remove()), row.what);
        const auto diagnostics = f.ui->diagnostics().size();
        check(f.field.setColors(colors).status == row.status, row.what);
        const auto read = f.field.colors();
        check(read.status == row.status && (!read || read.get()->size() == 1), row.what);
        check(f.ui->diagnostics().size() == diagnostics && !f.ui->stopReason(), row.what);
    }
}

// ---- The text field's layout, scroll and word operations.
// A multi-line field "box" of five display lines showing two, laid out once so that it has a last scroll position; or a
// single-line field of the same name.
struct TextViewFixture {
    std::unique_ptr<Ui> ui = test::createUi();
    TextFieldHandle field;
    test::FakeMeasure measure;
    ScrollState page;
    explicit TextViewFixture(bool multiline = true) {
        field = test::requireValue(ui->addTextField(
            {.id = "box", .value = multiline ? u"one two\nthree\nfour\nfive\nsix" : u"one two",
             .multiline = multiline, .visibleLines = 2}));
        arrange(layout::component(field), *ui, webAppearance(), measure, 300, 400, 1.f, page);
    }
};

struct TextViewUsageError {
    const char* operation;
    const char* message;
    Result (*request)(const TextFieldHandle&);
};
template <class Value> Result answerOf(const Query<Value>& query) { return {query.status, query.message}; }
constexpr const char* visibleLinesMessage = "visibleLines must be between 1 and 1000";
constexpr const char* lineSpacingMessage = "Line spacing is 1.0 to 3.0 times the line height";
constexpr const char* paragraphSpacingMessage = "Paragraph spacing is 0 to 48 DIP";
constexpr const char* offsetMessage = "Offset is past the end of the text";
const TextViewUsageError textViewUsageErrors[] = {
    {"setVisibleLines", visibleLinesMessage, [](const TextFieldHandle& field) { return field.setVisibleLines(0); }},
    {"setVisibleLines", visibleLinesMessage, [](const TextFieldHandle& field) { return field.setVisibleLines(1001); }},
    {"TextFieldHandle::setScrollLine", "firstVisibleLine is past the last scroll position",
     [](const TextFieldHandle& field) { return field.setScrollLine(99); }},
    {"setTextAlign", "Unknown text alignment",
     [](const TextFieldHandle& field) { return field.setTextAlign(static_cast<TextAlign>(-1)); }},
    {"setTextAlign", "Only a label can distribute its text",
     [](const TextFieldHandle& field) { return field.setTextAlign(TextAlign::distribute); }},
    {"setJustifyMethod", "Unknown justification method",
     [](const TextFieldHandle& field) { return field.setJustifyMethod(static_cast<JustifyMethod>(-1)); }},
    {"setLineSpacing", lineSpacingMessage, [](const TextFieldHandle& field) { return field.setLineSpacing(0.5); }},
    {"setLineSpacing", lineSpacingMessage, [](const TextFieldHandle& field) { return field.setLineSpacing(3.5); }},
    {"setParagraphSpacing", paragraphSpacingMessage,
     [](const TextFieldHandle& field) { return field.setParagraphSpacing(-1); }},
    {"setParagraphSpacing", paragraphSpacingMessage,
     [](const TextFieldHandle& field) { return field.setParagraphSpacing(49); }},
    {"setWordSegmentation", "Unknown word segmentation",
     [](const TextFieldHandle& field) { return field.setWordSegmentation(static_cast<WordSegmentation>(-1)); }},
    {"TextFieldHandle::wordAt", offsetMessage,
     [](const TextFieldHandle& field) { return answerOf(field.wordAt(99)); }},
    {"TextFieldHandle::paragraphAt", offsetMessage,
     [](const TextFieldHandle& field) { return answerOf(field.paragraphAt(99)); }},
    {"TextFieldHandle::nextWordStop", offsetMessage,
     [](const TextFieldHandle& field) { return answerOf(field.nextWordStop(99)); }},
    {"TextFieldHandle::previousWordStop", offsetMessage,
     [](const TextFieldHandle& field) { return answerOf(field.previousWordStop(99)); }},
    {"TextFieldHandle::selectWord", offsetMessage,
     [](const TextFieldHandle& field) { return field.selectWord(99); }},
    {"TextFieldHandle::selectParagraph", offsetMessage,
     [](const TextFieldHandle& field) { return field.selectParagraph(99); }},
    {"TextFieldHandle::doubleClick", offsetMessage,
     [](const TextFieldHandle& field) { return field.doubleClick(99); }},
    {"TextFieldHandle::tripleClick", offsetMessage,
     [](const TextFieldHandle& field) { return field.tripleClick(99); }},
};

void textFieldViewUsageErrorsChangeNothing() {
    for (const auto& row : textViewUsageErrors) {
        TextViewFixture f;
        auto tree = f.ui->semantics();
        const auto before = test::requireValue(tree.get({"box"}));
        const auto diagnostics = f.ui->diagnostics().size();
        int changes = 0, events = 0;
        check(bool(f.ui->onChange([&] { ++changes; })), row.operation);
        auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

        check(row.request(f.field).status == Status::invalidValue, row.operation);
        check(f.ui->diagnostics().size() == diagnostics + 1, row.operation);
        if (f.ui->diagnostics().back() != std::string("Isoduo usageError ") + row.operation + ": " + row.message)
            throw std::runtime_error("Diagnosed as \"" + f.ui->diagnostics().back() + "\"");
        tree.dispatchEvents();
        check(changes == 0 && events == 0 && !f.ui->stopReason(), row.operation);
        check(test::requireValue(tree.get({"box"})) == before &&
              test::requireValue(f.field.visibleLines()) == 2, row.operation);
    }
}

// The layout, scroll and word operations the semantic tree also offers, asked for through each channel. Both give the
// same answer; only the typed handle reports a usage error as a diagnostic (ADR 0022).
enum class TextViewState { ready, disabled, behindDialog, removed, singleLine };
struct TextViewRequest {
    const char* what;
    Result (*typed)(const TextFieldHandle&);
    Result (*semantic)(SemanticTree&);
    TextViewState state;
    Status status;
    const char* diagnostic = nullptr;                // what the typed handle reports
    bool (*applied)(const NodeSnapshot&) = nullptr;  // what an accepted request leaves behind
};
Result scrollToSecond(const TextFieldHandle& field) { return field.setScrollLine(1); }
Result scrollToSecondVerb(SemanticTree& tree) { return tree.perform({"box"}, Verb::scroll, 1); }
bool scrolledToSecond(const NodeSnapshot& n) { return n.scroll && n.scroll->firstLine == 1; }
Result centerText(const TextFieldHandle& field) { return field.setTextAlign(TextAlign::center); }
Result centerTextVerb(SemanticTree& tree) { return tree.perform({"box"}, Verb::setTextAlign, TextAlign::center); }
bool centered(const NodeSnapshot& n) { return n.textAlign == TextAlign::center; }
Result byCharacter(const TextFieldHandle& field) {
    return field.setWordSegmentation(WordSegmentation::perCharacter);
}
Result byCharacterVerb(SemanticTree& tree) {
    return tree.perform({"box"}, Verb::setWordSegmentation, WordSegmentation::perCharacter);
}
bool segmentsByCharacter(const NodeSnapshot& n) { return n.wordSegmentation == WordSegmentation::perCharacter; }
Result secondWord(const TextFieldHandle& field) { return field.selectWord(5); }
Result secondWordVerb(SemanticTree& tree) { return tree.perform({"box"}, Verb::selectWord, 5); }
bool selectsSecondWord(const NodeSnapshot& n) {
    return n.textSelection && n.textSelection->anchor == 4 && n.textSelection->caret == 7;
}
bool selectsFirstParagraph(const NodeSnapshot& n) {
    return n.textSelection && n.textSelection->anchor == 0 && n.textSelection->caret == 7;
}
const TextViewRequest textViewRequests[] = {
    {"scroll", scrollToSecond, scrollToSecondVerb, TextViewState::ready, Status::ok, nullptr, scrolledToSecond},
    {"scroll disabled", scrollToSecond, scrollToSecondVerb, TextViewState::disabled, Status::disabled},
    {"scroll behind a dialog", scrollToSecond, scrollToSecondVerb, TextViewState::behindDialog,
     Status::blockedByModal},
    {"scroll removed", scrollToSecond, scrollToSecondVerb, TextViewState::removed, Status::notFound},
    {"scroll a single line", scrollToSecond, scrollToSecondVerb, TextViewState::singleLine, Status::notSupported},
    {"scroll past the end", [](const TextFieldHandle& field) { return field.setScrollLine(99); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::scroll, 99); }, TextViewState::ready,
     Status::invalidValue, "TextFieldHandle::setScrollLine: firstVisibleLine is past the last scroll position"},
    {"align", centerText, centerTextVerb, TextViewState::ready, Status::ok, nullptr, centered},
    {"align disabled", centerText, centerTextVerb, TextViewState::disabled, Status::ok, nullptr, centered},
    {"align behind a dialog", centerText, centerTextVerb, TextViewState::behindDialog, Status::ok, nullptr, centered},
    {"align removed", centerText, centerTextVerb, TextViewState::removed, Status::notFound},
    {"distribute", [](const TextFieldHandle& field) { return field.setTextAlign(TextAlign::distribute); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::setTextAlign, TextAlign::distribute); },
     TextViewState::ready, Status::invalidValue, "setTextAlign: Only a label can distribute its text"},
    {"justify by character",
     [](const TextFieldHandle& field) { return field.setJustifyMethod(JustifyMethod::perCharacter); },
     [](SemanticTree& tree) {
         return tree.perform({"box"}, Verb::setJustifyMethod, JustifyMethod::perCharacter);
     }, TextViewState::ready, Status::ok, nullptr,
     [](const NodeSnapshot& n) { return n.justifyMethod == JustifyMethod::perCharacter; }},
    {"unknown justification",
     [](const TextFieldHandle& field) { return field.setJustifyMethod(static_cast<JustifyMethod>(-1)); },
     [](SemanticTree& tree) {
         return tree.perform({"box"}, Verb::setJustifyMethod, static_cast<JustifyMethod>(-1));
     }, TextViewState::ready, Status::invalidValue, "setJustifyMethod: Unknown justification method"},
    {"line spacing", [](const TextFieldHandle& field) { return field.setLineSpacing(1.5); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::setLineSpacing, 1.5); }, TextViewState::ready,
     Status::ok, nullptr, [](const NodeSnapshot& n) { return n.lineSpacing == 1.5; }},
    {"line spacing out of range", [](const TextFieldHandle& field) { return field.setLineSpacing(0.5); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::setLineSpacing, 0.5); }, TextViewState::ready,
     Status::invalidValue, "setLineSpacing: Line spacing is 1.0 to 3.0 times the line height"},
    {"paragraph spacing", [](const TextFieldHandle& field) { return field.setParagraphSpacing(8); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::setParagraphSpacing, 8); }, TextViewState::ready,
     Status::ok, nullptr, [](const NodeSnapshot& n) { return n.paragraphSpacing == 8; }},
    {"paragraph spacing out of range", [](const TextFieldHandle& field) { return field.setParagraphSpacing(49); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::setParagraphSpacing, 49); }, TextViewState::ready,
     Status::invalidValue, "setParagraphSpacing: Paragraph spacing is 0 to 48 DIP"},
    {"segmentation", byCharacter, byCharacterVerb, TextViewState::ready, Status::ok, nullptr, segmentsByCharacter},
    {"segmentation disabled", byCharacter, byCharacterVerb, TextViewState::disabled, Status::ok, nullptr,
     segmentsByCharacter},
    {"segmentation removed", byCharacter, byCharacterVerb, TextViewState::removed, Status::notFound},
    {"unknown segmentation",
     [](const TextFieldHandle& field) { return field.setWordSegmentation(static_cast<WordSegmentation>(-1)); },
     [](SemanticTree& tree) {
         return tree.perform({"box"}, Verb::setWordSegmentation, static_cast<WordSegmentation>(-1));
     }, TextViewState::ready, Status::invalidValue, "setWordSegmentation: Unknown word segmentation"},
    {"select word", secondWord, secondWordVerb, TextViewState::ready, Status::ok, nullptr, selectsSecondWord},
    {"select word disabled", secondWord, secondWordVerb, TextViewState::disabled, Status::disabled},
    {"select word behind a dialog", secondWord, secondWordVerb, TextViewState::behindDialog, Status::blockedByModal},
    {"select word removed", secondWord, secondWordVerb, TextViewState::removed, Status::notFound},
    {"select word past the end", [](const TextFieldHandle& field) { return field.selectWord(99); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::selectWord, 99); }, TextViewState::ready,
     Status::invalidValue, "TextFieldHandle::selectWord: Offset is past the end of the text"},
    {"select paragraph", [](const TextFieldHandle& field) { return field.selectParagraph(5); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::selectParagraph, 5); }, TextViewState::ready,
     Status::ok, nullptr, selectsFirstParagraph},
    {"double click", [](const TextFieldHandle& field) { return field.doubleClick(5); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::doubleClick, 5); }, TextViewState::ready,
     Status::ok, nullptr, selectsSecondWord},
    {"triple click", [](const TextFieldHandle& field) { return field.tripleClick(5); },
     [](SemanticTree& tree) { return tree.perform({"box"}, Verb::tripleClick, 5); }, TextViewState::ready,
     Status::ok, nullptr, selectsFirstParagraph},
    {"word at the end", [](const TextFieldHandle& field) { return answerOf(field.wordAt(99)); },
     [](SemanticTree& tree) { return answerOf(tree.textUnit("box", TextUnitKind::word, 99)); }, TextViewState::ready,
     Status::invalidValue, "TextFieldHandle::wordAt: Offset is past the end of the text"},
    {"paragraph at", [](const TextFieldHandle& field) { return answerOf(field.paragraphAt(5)); },
     [](SemanticTree& tree) { return answerOf(tree.textUnit("box", TextUnitKind::paragraph, 5)); },
     TextViewState::disabled, Status::ok},
    {"next word stop past the end", [](const TextFieldHandle& field) { return answerOf(field.nextWordStop(99)); },
     [](SemanticTree& tree) { return answerOf(tree.wordStop("box", 99, true)); }, TextViewState::ready,
     Status::invalidValue, "TextFieldHandle::nextWordStop: Offset is past the end of the text"},
    {"previous word stop removed",
     [](const TextFieldHandle& field) { return answerOf(field.previousWordStop(5)); },
     [](SemanticTree& tree) { return answerOf(tree.wordStop("box", 5, false)); }, TextViewState::removed,
     Status::notFound},
};

void textFieldViewChannelsAcceptAndRefuseAlike() {
    for (const auto& row : textViewRequests)
        for (const bool typed : {true, false}) {
            const auto what = std::string(row.what) + (typed ? " (typed)" : " (semantic)");
            TextViewFixture f(row.state != TextViewState::singleLine);
            if (row.state == TextViewState::disabled) check(bool(f.field.enable(false)), what.c_str());
            if (row.state == TextViewState::behindDialog) {
                const auto close = test::requireValue(f.ui->addButton({.id = "close"}));
                const auto opener = test::requireValue(f.ui->addButton({.id = "opener"}));
                const auto title = test::requireValue(f.ui->addLabel({.id = "title"}));
                const auto dialog = test::requireValue(
                    f.ui->addDialog("dialog", {close, title}, close, opener, [](bool) {}, title));
                check(bool(dialog.open()), what.c_str());
            }
            if (row.state == TextViewState::removed) check(bool(f.field.remove()), what.c_str());
            auto tree = f.ui->semantics();
            const auto before = tree.get({"box"});
            const auto diagnostics = f.ui->diagnostics().size();
            int changes = 0, events = 0;
            check(bool(f.ui->onChange([&] { ++changes; })), what.c_str());
            auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));

            const Result result = typed ? row.typed(f.field) : row.semantic(tree);

            check(result.status == row.status, what.c_str());
            const bool reported = typed && row.diagnostic;
            check(f.ui->diagnostics().size() == diagnostics + (reported ? 1 : 0), (what + " diagnostics").c_str());
            if (reported)
                check(f.ui->diagnostics().back() == std::string("Isoduo usageError ") + row.diagnostic, what.c_str());
            check(!f.ui->stopReason(), what.c_str());
            if (result) {
                if (row.applied) check(row.applied(test::requireValue(tree.get({"box"}))), (what + " state").c_str());
                continue;
            }
            tree.dispatchEvents();
            check(changes == 0 && events == 0, (what + " notifications").c_str());
            const auto after = tree.get({"box"});
            check(after.status == before.status, what.c_str());
            if (before) check(*after.get() == *before.get(), (what + " state").c_str());
        }
}

void textFieldViewInternalFailureNamesTheOperation() {
    for (const auto& row : textViewUsageErrors) {
        TextViewFixture f;
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(f.field);
        }();
        const auto& stop = f.ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

// The context menu's validated operations name themselves in the stop of an internal failure, the same on every
// compiler. Each request is refused, so building the diagnostic or the id set is what allocates.
void contextMenuInternalFailureNamesTheOperation() {
    struct Row {
        const char* operation;
        Result (*request)(const ContextMenuHandle&, std::vector<MenuItem>&&, MenuItem&&);
    };
    const Row rows[] = {
        {"ContextMenuHandle::setItems",
         [](const ContextMenuHandle& menu, std::vector<MenuItem>&& items, MenuItem&&) { return menu.setItems(std::move(items)); }},
        {"ContextMenuHandle::addItem",
         [](const ContextMenuHandle& menu, std::vector<MenuItem>&&, MenuItem&& item) { return menu.addItem(std::move(item)); }},
        {"ContextMenuHandle::updateItem",
         [](const ContextMenuHandle& menu, std::vector<MenuItem>&&, MenuItem&&) { return menu.updateItem(MenuItem::divider()); }},
    };
    for (const auto& row : rows) {
        auto ui = test::createUi();
        const auto target = test::requireValue(ui->addButton({.id = "target"}));
        const MenuItem command{.id = "app.command", .label = u"Command"};
        const auto menu = test::requireValue(ui->addContextMenu(target, {command}));
        std::vector<MenuItem> duplicates{command, command};
        MenuItem duplicate = command;
        const auto result = [&] {
            RejectAllocations reject(0, true);
            return row.request(menu, std::move(duplicates), std::move(duplicate));
        }();
        const auto& stop = ui->stopReason();
        check(rejectedAllocations == 1 && result.status == Status::failed && stop &&
              stop->kind == StopReasonKind::internalError, row.operation);
        if (stop->where != row.operation)
            throw std::runtime_error(std::string("Stopped at \"") + stop->where + "\" instead of " + row.operation);
    }
}

void typedSelectionReportsStaleOptions() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const std::vector<OptionItem> options{{{"first"}, u"First"}};
    const std::vector<TabPage> pages{{{"first"}, u"First"}};
    auto radio = test::requireValue(ui.addRadioGroup({.id = "radio"}, options));
    auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown"}, options));
    auto tabs = test::requireValue(ui.addTabs({.id = "tabs"}, pages));
    auto navigation = test::requireValue(ui.addNavigationList({.id = "navigation"}, pages, {"first"}));
    int changed = 0;
    check(bool(ui.onChange([&] { ++changed; })), "Install the state notification");
    const auto before = ui.diagnostics().size();
    check(radio.select({"missing"}).status == Status::invalidValue, "Reject an unknown typed radio option");
    check(dropdown.select({"missing"}).status == Status::invalidValue, "Reject an unknown typed dropdown option");
    check(tabs.activate({"missing"}).status == Status::invalidValue, "Reject an unknown typed tab page");
    check(navigation.focus({"missing"}).status == Status::invalidValue, "Reject an unknown typed navigation page");
    check(ui.diagnostics().size() == before + 4 && changed == 0,
          "Each rejected argument reports one diagnostic without notifying a state change");
    check(test::requireValue(tabs.active()) == OptionValue{"first"} &&
          test::requireValue(navigation.selected()) == OptionValue{"first"}, "The current pages remain unchanged");
}

void rejectedOperationsSkipSemanticCapture() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const std::vector<OptionItem> options{{{"first"}, u"First"}};
    const std::vector<TabPage> pages{{{"first"}, u"First", true, {}}, {{"second"}, u"Second", true, {}}};
    const auto dropdown = test::requireValue(ui.addDropdown({.id = "dropdown"}, options));
    const auto radio = test::requireValue(ui.addRadioGroup({.id = "radio"}, options));
    const auto list = test::requireValue(ui.addList({.id = "list"}, options));
    const auto chosenList = test::requireValue(ui.addList({.id = "chosen"}, options));
    const auto tabs = test::requireValue(ui.addTabs({.id = "tabs"}, pages));
    const auto navigation = test::requireValue(ui.addNavigationList({.id = "navigation"}, pages, {"first"}));
    const auto slider = test::requireValue(ui.addSlider({.id = "level"}, {0, 10, 2}));
    const auto text = test::requireValue(ui.addTextField({.id = "text", .value = u"A\U0001f600", .maxLength = 4}));
    const auto rich = test::requireValue(ui.addTextField({.id = "rich", .maxLength = 4, .multiline = true, .rich = true}));
    const auto label = test::requireValue(ui.addLabel({.id = "name"}));
    const auto initial = test::requireValue(ui.addButton({.id = "initial"}));
    const auto fallback = test::requireValue(ui.addButton({.id = "fallback"}));
    const auto checkbox = test::requireValue(ui.addCheckbox({.id = "check"}));
    const auto unwiredText = test::requireValue(ui.addTextField({.id = "unwired"}));
    const auto unwiredRich = test::requireValue(ui.addTextField({.id = "unwired-rich", .multiline = true, .rich = true}));
    const auto progress = test::requireValue(ui.addProgress({.id = "progress"}));
    const auto drawing = test::requireValue(ui.addDrawingArea({.id = "drawing"}));
    MenuItem command;
    command.id = "command";
    command.label = u"Command";
    const std::vector<MenuItem> commands{command};
    MenuItem reservedCommand;
    reservedCommand.id = "isoduo.cut";
    const auto menu = test::requireValue(ui.addContextMenu(text, commands));
    test::requireValue(ui.addDialog("dialog", {initial, label}, initial, fallback, [](bool) {}, label));
    check(bool(ui.addShortcut({.letter = u'S', .ctrl = true}, fallback)), "Register a valid shortcut");

    int sourceReads = 0;
    int chosenReads = 0;
    check(bool(list.connectSource({[&] { ++sourceReads; return std::optional{OptionValue{"first"}}; },
                                   test::ignoreNotifications})), "Connect an unrelated list reader");
    check(bool(chosenList.connectSource({[&] { ++chosenReads; return std::optional{OptionValue{"first"}}; },
                                         test::ignoreNotifications})), "Connect a selected list without a write");
    check(bool(text.connectSource({[] { return std::u16string(u"A\U0001f600"); }, test::ignoreNotifications})) &&
          bool(text.connectConfirmed([](const auto&) { return Result{}; })), "Connect a writable text field");
    check(bool(rich.connectRichSource({[] { return RichText{u"Rich", {}}; }, test::ignoreNotifications})) &&
          bool(rich.connectRichConfirmed([](const auto&) { return Result{}; })), "Connect a writable rich text field");
    int changes = 0;
    int events = 0;
    check(bool(ui.onChange([&] { ++changes; })), "Observe operation notifications");
    auto tree = ui.semantics();
    auto subscription = test::requireValue(tree.subscribe([&](const SemanticEvent&) { ++events; }));
    auto reject = [&](auto request, const char* expectation) {
        const auto before = ui.diagnostics().size();
        sourceReads = 0;
        check(request().status == Status::invalidValue, expectation);
        check(sourceReads == 0, expectation);
        check(ui.diagnostics().size() == before + 1, expectation);
    };
    reject([&] { return dropdown.select({"missing"}); }, "Unknown dropdown option rejects without sampling sources");
    reject([&] { return dropdown.select({"first"}); }, "Unwired dropdown selection rejects without sampling sources");
    reject([&] { return dropdown.open(); }, "Unwired dropdown open rejects without sampling sources");
    reject([&] { return dropdown.focus({"first"}); }, "Closed dropdown focus rejects without sampling sources");
    reject([&] { return dropdown.focus({"missing"}); }, "Unknown dropdown focus rejects without sampling sources");
    reject([&] { return dropdown.setItems({{{""}, u"Invalid"}}); }, "Malformed dropdown items reject without sampling sources");
    reject([&] { return dropdown.connectSource({}); }, "Malformed dropdown source rejects without sampling sources");
    reject([&] { return dropdown.connectConfirmed({}); }, "Missing dropdown write rejects without sampling sources");
    reject([&] { return radio.select({"missing"}); }, "Unknown radio option rejects without sampling sources");
    reject([&] { return radio.select({"first"}); }, "Unwired radio selection rejects without sampling sources");
    reject([&] { return radio.enableOption({"missing"}, false); }, "Unknown radio option configuration rejects without sampling sources");
    reject([&] { return radio.connectSource({}); }, "Malformed radio source rejects without sampling sources");
    reject([&] { return radio.connectImmediate({}); }, "Missing radio write rejects without sampling sources");
    reject([&] { return list.focus({"missing"}); }, "Unknown list focus rejects without sampling sources");
    reject([&] { return list.select({"missing"}); }, "Unknown list selection rejects without sampling sources");
    reject([&] { return list.select({"first"}); }, "Unwired list selection rejects without sampling sources");
    reject([&] { return list.setItems({options.front(), options.front()}); }, "Duplicate list items reject without sampling sources");
    chosenReads = 0;
    reject([&] { return chosenList.setItems({}); }, "An unwritable list selection rejects before sampling unrelated sources");
    check(chosenReads == 0, "List validation uses the selection already received from the source");
    reject([&] { return tree.perform({"list"}, Verb::contextMenu, TextAlign::left); },
           "Wrong semantic argument shape rejects before reading the node snapshot");
    reject([&] { return list.connectSource({}); }, "Malformed list source rejects without sampling sources");
    reject([&] { return list.connectImmediate({}); }, "Missing list write rejects without sampling sources");
    reject([&] { return tabs.activate({"missing"}); }, "Unknown tab activation rejects without sampling sources");
    reject([&] { return tabs.focus({"missing"}); }, "Unknown tab focus rejects without sampling sources");
    reject([&] { return tabs.enablePage({"missing"}, false); }, "Unknown tab page rejects without sampling sources");
    reject([&] { return tabs.addMember({"missing"}, fallback); }, "Adding to an unknown page rejects without sampling sources");
    reject([&] { return tabs.addMember({"second"}, initial); }, "Adding a dialog member rejects without sampling sources");
    reject([&] { return navigation.select({"missing"}); }, "Unknown navigation selection rejects without sampling sources");
    reject([&] { return navigation.focus({"missing"}); }, "Unknown navigation focus rejects without sampling sources");
    reject([&] { return navigation.enablePage({"first"}, false); }, "Disabling the active page rejects without sampling sources");
    reject([&] { return fallback.remove(); }, "Removing a live dialog reference rejects without sampling sources");
    reject([&] { return fallback.bind({}); }, "Missing button action rejects without sampling sources");
    reject([&] { return checkbox.connectSource({}); }, "Malformed checkbox source rejects without sampling sources");
    reject([&] { return checkbox.connectImmediate({}); }, "Missing checkbox write rejects without sampling sources");
    reject([&] { return checkbox.toggle(); }, "Unwired checkbox toggle rejects without sampling sources");
    reject([&] { return checkbox.confirm(); }, "Unwired checkbox confirmation rejects without sampling sources");
    reject([&] { return checkbox.useLatest(); }, "Unwired checkbox reset rejects without sampling sources");
    reject([&] { return radio.confirm(); }, "Unwired radio confirmation rejects without sampling sources");
    reject([&] { return dropdown.useLatest(); }, "Unwired dropdown reset rejects without sampling sources");
    reject([&] { return slider.setValue(4); }, "Unwired slider edit rejects without sampling sources");
    reject([&] { return unwiredText.confirm(); }, "Unwired text confirmation rejects without sampling sources");
    reject([&] { return unwiredText.resetToSource(); }, "Unwired text reset rejects without sampling sources");
    reject([&] { return unwiredText.useLatest(); }, "Unwired text reload rejects without sampling sources");
    reject([&] { return unwiredText.setValue(u"Draft"); }, "Unwired text edit rejects without sampling sources");
    reject([&] { return unwiredText.paste(u"Draft"); }, "Unwired paste rejects without sampling sources");
    reject([&] { return unwiredText.undo(); }, "Unwired undo rejects without sampling sources");
    reject([&] { return unwiredText.redo(); }, "Unwired redo rejects without sampling sources");
    reject([&] { return unwiredText.cut(); }, "Unwired cut rejects without sampling sources");
    reject([&] { return unwiredRich.setStyle(0, 0, {}); }, "Unwired range styling rejects without sampling sources");
    reject([&] { return unwiredRich.applyStyle({}); }, "Unwired selection styling rejects without sampling sources");
    reject([&] { return unwiredRich.toggleStyle(StyleAttribute::bold); }, "Unwired style toggle rejects without sampling sources");
    reject([&] { return unwiredRich.setTypingStyle({}); }, "Unwired typing style rejects without sampling sources");
    reject([&] { return progress.connectSource({}); }, "Malformed progress source rejects without sampling sources");
    reject([&] { return drawing.requestFrame(); }, "Unregistered frame request rejects without sampling sources");
    reject([&] { return ui.addShortcut({.letter = u'S', .ctrl = true}, fallback); }, "Duplicate shortcut rejects without sampling sources");
    reject([&] { return ui.connectConfirmation(fallback, {}, {}); }, "Malformed confirmation rejects without sampling sources");
    reject([&] { return ui.addContextMenu(initial, {reservedCommand}); }, "Reserved menu item rejects without sampling sources");
    reject([&] { return ui.addContextMenu(text, {}); }, "Duplicate menu attachment rejects without sampling sources");
    reject([&] { return menu.setItems({commands.front(), commands.front()}); }, "Duplicate menu items reject without sampling sources");
    reject([&] { return menu.addItem(commands.front()); }, "Inserting a duplicate menu item rejects without sampling sources");
    reject([&] { return menu.updateItem(MenuItem::divider()); }, "Updating a menu separator rejects without sampling sources");
    reject([&] { return slider.setValue(11); }, "An out-of-range slider request rejects without sampling sources");
    reject([&] { return slider.connectSource({{}, test::ignoreNotifications}); },
           "A missing slider reader rejects without sampling sources");
    reject([&] { return slider.connectSource({[] { return 4; }, {}}); },
           "A missing slider subscription rejects without sampling sources");
    reject([&] { return slider.connectImmediate({}); }, "An empty slider write rejects without sampling sources");
    reject([&] { return slider.connectConfirmed({}); }, "An empty confirmed slider write rejects without sampling sources");
    int candidateReads = 0;
    int candidateSubscriptions = 0;
    reject([&] { return slider.connectSource({[&] { ++candidateReads; return 3; },
        [&](std::function<void()>) { ++candidateSubscriptions; return [] {}; }}); },
        "An invalid initial slider value rejects without sampling unrelated sources");
    check(candidateReads == 1 && candidateSubscriptions == 0, "Only the candidate slider value is read");
    reject([&] { return label.connectSource(std::function<std::u16string()>{}); }, "Missing label reader rejects without sampling sources");
    reject([&] { return label.connectSource(Source<std::u16string>{}); }, "Malformed label source rejects without sampling sources");
    reject([&] { return label.setWritingMode(static_cast<WritingMode>(-1)); }, "Unknown writing mode rejects without sampling sources");
    reject([&] { return label.setVerticalDigits(4); }, "Invalid vertical digits reject without sampling sources");
    reject([&] { return label.setLineSpacing(0.5); }, "Invalid label line spacing rejects without sampling sources");
    reject([&] { return label.setParagraphSpacing(49); }, "Invalid paragraph spacing rejects without sampling sources");
    reject([&] { return label.setJustifyMethod(static_cast<JustifyMethod>(-1)); }, "Unknown justification rejects without sampling sources");
    reject([&] { return text.setLineSpacing(0.5); }, "Invalid field line spacing rejects without sampling sources");
    reject([&] { return text.setTextAlign(TextAlign::distribute); }, "Unsupported text alignment rejects without sampling sources");
    reject([&] { return text.setWordSegmentation(static_cast<WordSegmentation>(-1)); }, "Unknown segmentation rejects without sampling sources");
    reject([&] { return text.connectSource({}); }, "Malformed text source rejects without sampling sources");
    reject([&] { return text.connectImmediate({}); }, "Missing text write rejects without sampling sources");
    reject([&] { return text.setValue(u"Too long"); }, "Invalid replacement text rejects without sampling sources");
    reject([&] { return text.paste(u"Too long"); }, "Invalid pasted text rejects without sampling sources");
    reject([&] { return rich.connectRichSource({}); }, "Malformed rich text source rejects without sampling sources");
    reject([&] { return rich.connectRichImmediate({}); }, "Missing rich text write rejects without sampling sources");
    reject([&] { return rich.setVisibleLines(0); }, "Invalid visible line count rejects without sampling sources");
    reject([&] { return rich.setRichValue({u"Too long", {}}); }, "Oversized rich text rejects without sampling sources");
    reject([&] { return rich.setColors({{"same", {}, {}}, {"same", {}, {}}}); }, "Duplicate color names reject without sampling sources");
    reject([&] { return rich.setStyle(0, 5, {}); }, "An invalid style range rejects without sampling sources");
    reject([&] { return text.select(2, 2); }, "An offset within a surrogate pair rejects without sampling sources");
    reject([&] { return text.wordAt(4); }, "An invalid word lookup rejects without sampling sources");
    reject([&] { return text.paragraphAt(4); }, "An invalid paragraph lookup rejects without sampling sources");
    reject([&] { return text.nextWordStop(4); }, "An invalid forward word offset rejects without sampling sources");
    reject([&] { return text.previousWordStop(4); }, "An invalid backward word offset rejects without sampling sources");
    reject([&] { return text.selectWord(4); }, "An invalid word selection rejects without sampling sources");
    reject([&] { return text.selectParagraph(4); }, "An invalid paragraph selection rejects without sampling sources");
    reject([&] { return text.doubleClick(4); }, "An invalid double-click rejects without sampling sources");
    reject([&] { return text.tripleClick(4); }, "An invalid triple-click rejects without sampling sources");
    auto presentation = ui.presentation();
    presentation.density = static_cast<Density>(-1);
    reject([&] { return ui.setPresentation(presentation); }, "Invalid presentation rejects without sampling sources");
    tree.dispatchEvents();
    check(changes == 0 && events == 0, "Rejected requests emit no operation notifications");
    check(tree.perform({"dropdown", OptionValue{"missing"}}, Verb::select).status == Status::notFound,
          "A stale semantic option remains not found");
    sourceReads = 0;
    check(bool(tabs.activate({"second"})), "A valid page activation succeeds");
    tree.dispatchEvents();
    check(sourceReads > 0 && events > 0, "Accepted operations still capture and publish semantic changes");
    const int eventsAfterActivation = events;
    sourceReads = 0;
    check(bool(rich.setRichValue({u"New", {}})), "A valid rich replacement succeeds");
    tree.dispatchEvents();
    check(sourceReads > 0 && events > eventsAfterActivation, "A rich replacement still captures and publishes its semantic changes");
}

void validatedOperationRechecksTargetAfterCapture() {
    auto owner = test::createUi();
    auto& ui = *owner;
    const std::vector<OptionItem> options{{{"first"}, u"First"}};
    const auto list = test::requireValue(ui.addList({.id = "list"}, options));
    const std::vector<TabPage> pages{{{"first"}, u"First", true, {}}, {{"second"}, u"Second", true, {}}};
    const auto tabs = test::requireValue(ui.addTabs({.id = "tabs"}, pages));
    const auto label = test::requireValue(ui.addLabel({.id = "replaceable"}));
    bool replace = false;
    bool activate = false;
    Result activation;
    std::optional<LabelHandle> replacement;
    check(bool(list.connectSource({[&] {
        if (std::exchange(replace, false)) {
            if (label.remove()) replacement = test::requireValue(ui.addLabel({.id = "replaceable"}));
        }
        if (std::exchange(activate, false)) activation = tabs.activate({"second"});
        return std::optional{OptionValue{"first"}};
    }, test::ignoreNotifications})), "Connect a reader that can replace the target during capture");
    auto subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
    replace = true;
    check(label.setLineSpacing(2).status == Status::notFound && replacement,
          "An admitted operation detects when a snapshot reader retires its target");
    check(test::requireValue(replacement->lineSpacing()) == 1.0,
          "The operation leaves the replacement's line spacing alone");
    activate = true;
    check(tabs.enablePage({"second"}, false).status == Status::invalidValue && activation,
          "Disabling a tab rechecks the active page after snapshot readers run");
    check(bool(tabs.activate({"first"})) && bool(tabs.activate({"second"})),
          "The rejected request leaves the newly active page enabled");
}

void explicitDisconnectionContainsCallbackFailure() {
    int calls = 0;
    Subscription subscription([&] {
        ++calls;
        throw std::runtime_error("disconnection failed");
    });
    check(subscription.reset().status == Status::failed, "Explicit reset reports an application callback exception");
    check(bool(subscription.reset()), "An empty subscription resets successfully");
    check(calls == 1, "Explicit reset consumes the failing callback once");
}

void pasteContainsAllocationFailure() {
    const std::u16string text(128, u'x');
    for (auto paste : {pasteAsSingleLine, pasteAsMultiLine}) {
        const auto result = [&] {
            RejectAllocations reject(0);
            return paste(text);
        }();
        check(rejectedAllocations == 1 && result.status == Status::failed && !result.get(),
              "Paste normalization reported the injected allocation failure");
    }
}

void compositionContainsAllocationFailure() {
    EditSession session;
    session.text.assign(128, u'x');
    check(bool(session.updateComposition(u"old", 2)), "Preedit starts successfully");
    const std::u16string newPreedit(128, u'y');
    const auto update = [&] {
        RejectAllocations reject(0);
        return session.updateComposition(newPreedit, 3);
    }();
    check(rejectedAllocations == 1 && update.status == Status::failed &&
          session.composing && session.preedit == u"old" && session.preeditCaret == 2,
          "A failed preedit update leaves the old composition intact");
    const auto result = [&] {
        RejectAllocations reject(0);
        return session.visible();
    }();
    check(rejectedAllocations == 1 && result.status == Status::failed && !result.get(),
          "Visible text reports the injected allocation failure");
}

void styleContainsAllocationFailure() {
    const StyleSpan span{0, 1, true, false, false, std::string(128, 'x')};
    const auto style = [&] {
        RejectAllocations reject(0);
        return span.style();
    }();
    check(rejectedAllocations == 1 && style.status == Status::failed && !style.get(),
          "The style lookup reports the injected allocation failure");
    const RichText text{std::u16string(128, u'x'), {span}};
    const auto value = [&] {
        RejectAllocations reject(0);
        return normalizeRichText(text);
    }();
    check(rejectedAllocations == 1 && value.status == Status::failed && !value.get(),
          "Normalizing a borrowed rich value contains failure while copying it");
    check(test::requireValue(normalizeRichText(text)) == text, "The rich value remains available for retry");
}

void menuIdsContainAllocationFailure() {
    const std::string target(128, 'x');
    const auto node = target + "/menu";
    const auto encoded = [&] {
        RejectAllocations reject(0);
        return menuNodeId(target);
    }();
    check(rejectedAllocations == 1 && encoded.status == Status::failed && !encoded.get(),
          "Menu node ID reports the injected allocation failure");
    const auto decoded = [&] {
        RejectAllocations reject(0);
        return menuTargetId(node);
    }();
    check(rejectedAllocations == 1 && decoded.status == Status::failed && !decoded.get(),
          "Menu target ID reports the injected allocation failure");
    check(menuTargetId(target).status == Status::notFound, "An ID without a menu owner is an ordinary miss");
    check(test::requireValue(menuTargetId(test::requireValue(menuNodeId(target)))) == target,
          "A successful menu lookup owns its decoded component ID");
}

void menuHitDoesNotAllocate() {
    Frame frame;
    const std::string id(128, 'x');
    frame.overlays.push_back({.menu = true, .menuInner = {0, 0, 50, 20},
                              .menuRows = {{id, {0, 0, 50, 20}}}});
    auto row = [&] {
        RejectAllocations reject(0);
        return frame.menuItemAt(10, 10);
    }();
    check(rejectedAllocations == 0 && row && row->id == id, "A menu hit finds a long row ID without allocating");
    check(!frame.menuItemAt(60, 10), "A hit outside the rows returns no row");
}

void paletteInspectionDoesNotAllocate() {
    const auto roles = [] {
        RejectAllocations reject(0);
        return paletteRoles();
    }();
    check(rejectedAllocations == 0 && roles.size() == 16, "All palette roles are available without allocating");
}

void paletteContrastContainsAllocationFailure() {
    const auto contrast = [] {
        RejectAllocations reject(0);
        return checkPaletteContrast(Palette{});
    }();
    check(rejectedAllocations == 1 && contrast.status == Status::failed && !contrast.get(),
          "Contrast inspection distinguishes a failed inspection from a passing palette");
}

struct ThrowingAppearance : Appearance {
    std::string_view onName() const override { return "throwing appearance"; }
    Palette onPalette() const override { throw std::runtime_error("palette callback failed"); }
    int onRadius() const override { return 0; }
    TextFieldLayout onArrangeTextField(int, const TextFieldHeights&, float) const override {
        throw std::runtime_error("text field arrangement failed");
    }
    int onButtonHeight(int line, float) const override { return line; }
    int onButtonPadding(float) const override { return 0; }
};

void appearanceDirectlyContainsCallbackFailure() {
    const ThrowingAppearance appearance;
    const auto palette = appearance.palette(ThemeVariant::light());
    check(palette.status == Status::failed && !palette.get(),
          "The inherited variant method contains failure from the base palette hook");
    const auto layout = appearance.arrangeTextField(80, {}, 1.f, Density::compact);
    check(layout.status == Status::failed && !layout.get(),
          "The inherited density method contains failure from the base arrangement hook");
    const auto presentation = test::requireValue(appearance.componentPresentation(Density::compact));
    check(presentation.gap == 4 && presentation.disabledSuffix == u" (disabled)",
          "Inherited presentation preserves compact spacing and default wording");
}

#ifdef ISODUO_TEST_FONT_CATALOG
void fontQueriesContainAllocationFailure() {
    const auto initial = [] {
        RejectAllocations reject(0);
        return systemFontCatalog();
    }();
    // A system without eligible fonts can produce an empty snapshot without allocating.
    if (rejectedAllocations != 0)
        check(initial.status == Status::failed && !initial.get(), "Initial catalog allocation fails as a query");
    const auto* catalog = test::requireValue(systemFontCatalog());
    check(catalog == test::requireValue(systemFontCatalog()), "A successful snapshot remains available");
    PresentationSettings settings;
    settings.fontFamily.assign(128, u'x');
    const auto failed = [&] {
        RejectAllocations reject(0);
        return catalog->resolve(settings);
    }();
    check(rejectedAllocations == 1 && failed.status == Status::failed && !failed.get(),
          "Font resolution distinguishes allocation failure from an unavailable family");
    const auto resolved = test::requireValue(catalog->resolve(settings));
    check(!resolved.requestedAvailable && resolved.requested == settings.fontFamily,
          "An unavailable family remains a successful resolution with a fallback");
}
#endif

struct ThrowingMeasure final : TextMeasure {
    TextRun measureText(std::u16string_view, int) override { throw std::bad_alloc{}; }
    int measureLineHeight(int) override { throw 5; }
};

struct EmptyMeasure final : TextMeasure {
    TextRun measureText(std::u16string_view, int) override { return {}; }
    int measureLineHeight(int pixels) override { return pixels; }
};

void arrangeClassifiesCustomAppearance() {
    const ThrowingAppearance appearance;
    auto ui = test::createUi();
    const auto field = test::requireValue(ui->addTextField({.id = "field"}));
    EmptyMeasure measure;
    ScrollState scroll;
    auto frame = arrange(layout::component(field), *ui, appearance, measure, 100, 100, 1.f, scroll);
    const auto& stop = ui->stopReason();
    check(frame.result.status == Status::failed && frame.items.empty() && stop &&
          stop->kind == StopReasonKind::applicationException && stop->where == "Appearance::arrangeTextField" &&
          stop->message == "text field arrangement failed", "Arrange retains the custom appearance's origin");
    const auto result = ui->effectivePalette(appearance, ThemeVariant::light());
    check(result.status == Status::failed && !result.get() && stop->where == "Appearance::arrangeTextField",
          "A stopped UI preserves the first appearance failure");
}

void nestedPaletteFailureStaysWithItsUi() {
    struct NestedAppearance final : ThrowingAppearance {
        Ui& otherUi;
        ComponentPresentation presentation;
        mutable bool innerFailed = false;

        explicit NestedAppearance(Ui& other) : otherUi(other) {
            presentation.noOptions.assign(128, u'x');
        }
        const ComponentPresentation* onComponentPresentation() const override {
            const ThrowingAppearance inner;
            innerFailed = otherUi.effectivePalette(inner, ThemeVariant::light()).status == Status::failed;
            // Returning the pointer succeeds. The framework then copies the fallback presentation.
            allocationsBeforeFailure = 0;
            rejectOnce = true;
            return &presentation;
        }
    };

    auto inner = test::createUi();
    auto outer = test::createUi();
    NestedAppearance appearance(*inner);
    const auto field = test::requireValue(outer->addTextField({.id = "field"}));
    const auto page = layout::component(field);
    EmptyMeasure measure;
    ScrollState scroll;
    const auto frame = [&] {
        RejectAllocations reject(-1);
        return arrange(page, *outer, appearance, measure, 100, 100, 1.f, scroll);
    }();
    const auto& innerStop = inner->stopReason();
    check(appearance.innerFailed && innerStop && innerStop->kind == StopReasonKind::applicationException &&
          innerStop->where == "Appearance::palette" && innerStop->message == "palette callback failed",
          "The nested palette query stops its own UI with the original reason");
    const auto& outerStop = outer->stopReason();
    check(rejectedAllocations == 1 && frame.result.status == Status::failed && frame.items.empty() &&
          outerStop && outerStop->kind == StopReasonKind::internalError,
          "The framework copy failure stops the outer UI with its own classification");
}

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
        const auto rich = [&] {
            RejectAllocations reject(0);
            return clipboard.readRich();
        }();
        check(rich.status == Status::notSupported, "The default reports no rich payload");
    } catch (int) {
        check(false, "A clipboard callback exception crossed the public boundary");
    }
    check(rejectedAllocations == 0, "The absent payload path never allocates");
}

void visibleEditTextRejectsInvalidComposition() {
    EditSession session;
    session.text.assign(128, u'a');
    session.composing = true;
    session.selection = {0, 129};
    check(session.visible().status == Status::invalidValue, "An out-of-range composition selection is a usage error");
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
}

void wrappingContainsAllocationFailure() {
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
    check(stop && stop->kind == StopReasonKind::applicationException && stop->where == "TextMeasure::lineHeight" &&
          stop->message.empty(), "The nonstandard measurement exception records its original site and no message");
}
}

// Whichever allocation of a connection fails, the subscription it made is canceled, at the latest with the UI. A source
// may also have nothing to cancel.
void failedConnectionStillCancelsItsSubscription(bool cancelable) {
    for (const bool display : {false, true}) {
        [[maybe_unused]] bool afterSubscribing = false;
        for (int allowed = 0;; ++allowed) {
            int subscribed = 0, canceled = 0;
            const std::function<void()> cancel = cancelable ? std::function<void()>([&] { ++canceled; }) : nullptr;
            const auto subscribe = [&](std::function<void()>) { ++subscribed; return cancel; };
            auto ui = test::createUi();
            const auto label = test::requireValue(ui->addLabel({.id = "label"}));
            const auto checkbox = test::requireValue(ui->addCheckbox({.id = "field"}));
            Source<std::u16string> text{[] { return std::u16string(u"Ready"); }, subscribe};
            Source<bool> choice{[] { return true; }, subscribe};
            const auto result = [&] {
                RejectAllocations reject(allowed, true);
                return display ? label.connectSource(std::move(text)) : checkbox.connectSource(std::move(choice));
            }();
            const bool rejected = rejectedAllocations > 0;
            if (rejected && !result && subscribed == 1) afterSubscribing = true;
            ui.reset();
            check(canceled == (cancelable ? subscribed : 0), "Every subscription is canceled once");
            if (!rejected) {
                check(bool(result) && subscribed == 1, "The connection succeeds without a failure");
                break;
            }
        }
#ifdef __GLIBCXX__  // other libraries may publish the subscription without allocating
        check(afterSubscribing, "An allocation fails after the source was subscribed");
#endif
    }
}

void synchronousSourceStopEndsFieldAction(bool replacingSource) {
    std::function<void()> changed;
    int oldDisconnects = 0;
    int newDisconnects = 0;
    int notifications = 0;
    auto ui = test::createUi();
    const auto text = test::requireValue(ui->addTextField({.id = "source"}));
    const auto checkbox = test::requireValue(ui->addCheckbox({.id = "field"}));
    bool rejectRead = false;
    auto readText = [&] {
        if (rejectRead) throw std::runtime_error("source read failed");
        return std::u16string(u"Ready");
    };
    const std::function<void()> ignoreDisconnect = [] {};
    auto subscribeText = [&](std::function<void()> callback) {
        changed = std::move(callback);
        return ignoreDisconnect;
    };
    Source<std::u16string> textSource{readText, subscribeText};
    check(bool(text.connectSource(std::move(textSource))), "Connect the triggering source");
    const std::function<void()> disconnectOriginal = [&] { ++oldDisconnects; };
    Source<bool> original{[] { return false; }, [&](std::function<void()>) { return disconnectOriginal; }};
    check(bool(checkbox.connectSource(std::move(original))), "Connect the original checkbox source");
    check(bool(checkbox.connectConfirmed([&](const auto&) {
        changed();
        return Result{};
    })), "Bind a write that fires the source notification");
    check(bool(ui->onChange([&] { ++notifications; })), "Observe subsequent change notifications");
    rejectRead = true;
    Result result;
    if (replacingSource) {
        const std::function<void()> disconnectReplacement = [&] { ++newDisconnects; };
        auto subscribeReplacement = [&](std::function<void()>) {
            changed();
            return disconnectReplacement;
        };
        Source<bool> replacement{[] { return true; }, subscribeReplacement};
        result = checkbox.connectSource(std::move(replacement));
    } else {
        result = checkbox.confirm();
    }
    check(result.status == Status::failed && ui->stopReason() &&
          ui->stopReason()->message == "source read failed", "Retain the first stop caused by the source notification");
    check(notifications == 0 && oldDisconnects == 0 && newDisconnects == 0,
          "A field action never calls another application callback after the stop");
    ui.reset();
    check(oldDisconnects == 1 && newDisconnects == static_cast<int>(replacingSource),
          "Disposal disconnects the original registration and any interrupted replacement");
}

void stopDuringRetirementSkipsQueuedUnsubscribe() {
    int laterDisconnects = 0;
    auto ui = test::createUi();
    const auto later = test::requireValue(ui->addCheckbox({.id = "later"}));
    const auto first = test::requireValue(ui->addCheckbox({.id = "first"}));
    const auto button = test::requireValue(ui->addButton({.id = "retire"}));
    const std::function<void()> disconnectLater = [&] { ++laterDisconnects; };
    const std::function<void()> disconnectFirst = [] { throw std::runtime_error("first unsubscribe failed"); };
    Source<bool> laterSource{[] { return false; }, [&](std::function<void()>) { return disconnectLater; }};
    Source<bool> firstSource{[] { return false; }, [&](std::function<void()>) { return disconnectFirst; }};
    check(bool(later.connectSource(std::move(laterSource))), "Install the queued unsubscribe");
    check(bool(first.connectSource(std::move(firstSource))), "Install the throwing unsubscribe");
    check(bool(button.bind([&] {
        check(bool(later.remove()) && bool(first.remove()), "Queue both retirements");
        return Result{};
    })), "Bind the removal command");
    const auto result = ui->semantics().perform({"retire"}, Verb::invoke);
    check(result.status == Status::failed && ui->stopReason() &&
          ui->stopReason()->message == "first unsubscribe failed", "The first unsubscribe stops the UI");
    check(laterDisconnects == 0, "A pending unsubscribe does not run after the stop");
    ui.reset();
    check(laterDisconnects == 1, "Disposal still releases the pending registration");
}

void richWritePreparationIsInternal() {
    for (int allowed = 0; allowed < 4; ++allowed) {
        auto ui = test::createUi();
        const auto field = test::requireValue(ui->addTextField({.id = "rich", .multiline = true, .rich = true}));
        const RichText document{std::u16string(120, u'a'), {{.start = 0, .length = 20, .bold = true}}};
        auto read = [&] { return document; };
        check(bool(field.connectRichSource({read, test::ignoreNotifications})), "Connect the rich document");
        bool called = false;
        check(bool(field.connectRichConfirmed([&](const auto&) { called = true; return Result{}; })),
              "Connect the confirmed rich write");
        const auto result = [&] {
            RejectAllocations reject(allowed, true);
            return field.confirm();
        }();
        check(rejectedAllocations == 1 && !called && result.status == Status::failed,
              "Inject a failure while preparing the write, before applying it");
        check(ui->stopReason() && ui->stopReason()->kind == StopReasonKind::internalError,
              "Rich write preparation failures are framework errors");
    }
}

void listPreflightUsesNotifiedSelection() {
    int reads = 0;
    std::function<void()> changed;
    std::optional<OptionValue> selection{OptionValue{"first"}};
    auto ui = test::createUi();
    const auto list = test::requireValue(ui->addList({.id = "list"}, {{{"first"}, u"First"}}));
    auto read = [&] { ++reads; return selection; };
    auto subscribe = [&](std::function<void()> callback) {
        changed = std::move(callback);
        return test::ignoreNotifications({});
    };
    Source<std::optional<OptionValue>> source{read, subscribe};
    check(bool(list.connectSource(std::move(source))), "Connect the initial selection");
    reads = 0;
    check(list.setItems({}).status == Status::invalidValue && reads == 0,
          "Reject dropping the connected selection without reading it again");
    selection.reset();
    changed();
    check(reads == 1, "A source notification refreshes the selection used by validation");
    check(bool(list.setItems({})) && reads == 1, "Allow replacing unselected items using the refreshed selection");
}


TEST(public_api_failure, Checked_query_access) {
    queryAccessChecksStatusAndPresence();
}

TEST(public_api_failure, Checked_semantic_subscription) {
    semanticSubscriptionReportsFailure();
}

TEST(public_api_failure, Typed_stale_selection_diagnostics) {
    typedSelectionReportsStaleOptions();
}

TEST(public_api_failure, Checkbox_usage_errors_change_nothing) {
    checkboxUsageErrorsChangeNothing();
}

TEST(public_api_failure, Checkbox_channels_accept_and_refuse_alike) {
    checkboxChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Checkbox_creation_names_the_operation) {
    checkboxCreationNamesTheOperation();
}

TEST(public_api_failure, Tabs_usage_errors_change_nothing) {
    pagedUsageErrorsChangeNothing<TabsHandle>();
}

TEST(public_api_failure, Tabs_channels_accept_and_refuse_alike) {
    pagedChannelsAcceptAndRefuseAlike<TabsHandle>();
}

TEST(public_api_failure, Tabs_creation_names_the_operation) {
    tabsCreationNamesTheOperation();
}

TEST(public_api_failure, Navigation_list_usage_errors_change_nothing) {
    pagedUsageErrorsChangeNothing<NavigationListHandle>();
}

TEST(public_api_failure, Navigation_list_channels_accept_and_refuse_alike) {
    pagedChannelsAcceptAndRefuseAlike<NavigationListHandle>();
}

TEST(public_api_failure, Navigation_list_creation_names_the_operation) {
    navigationListCreationNamesTheOperation();
}

TEST(public_api_failure, Label_usage_errors_change_nothing) {
    labelUsageErrorsChangeNothing();
}

TEST(public_api_failure, Label_channels_accept_and_refuse_alike) {
    labelChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Label_owner_operations_and_unoffered_verbs) {
    labelOwnerOperationsAndUnofferedVerbs();
}

TEST(public_api_failure, Label_creation_names_the_operation) {
    labelCreationNamesTheOperation();
}

TEST(public_api_failure, Slider_usage_errors_change_nothing) {
    sliderUsageErrorsChangeNothing();
}

TEST(public_api_failure, Slider_channels_accept_and_refuse_alike) {
    sliderChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Slider_creation_names_the_operation) {
    sliderCreationNamesTheOperation();
}

TEST(public_api_failure, Progress_usage_errors_change_nothing) {
    progressUsageErrorsChangeNothing();
}

TEST(public_api_failure, Progress_channels_answer_from_the_table) {
    progressChannelsAnswerFromTheTable();
}

TEST(public_api_failure, Progress_creation_names_the_operation) {
    progressCreationNamesTheOperation();
}

TEST(public_api_failure, Progress_internal_failure_names_the_operation) {
    progressInternalFailureNamesTheOperation();
}

TEST(public_api_failure, Radio_usage_errors_change_nothing) {
    radioUsageErrorsChangeNothing();
}

TEST(public_api_failure, Radio_channels_accept_and_refuse_alike) {
    radioChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Radio_creation_names_the_operation) {
    radioCreationNamesTheOperation();
}

TEST(public_api_failure, Dropdown_usage_errors_change_nothing) {
    dropdownUsageErrorsChangeNothing();
}

TEST(public_api_failure, Dropdown_channels_accept_and_refuse_alike) {
    dropdownChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Dropdown_creation_names_the_operation) {
    dropdownCreationNamesTheOperation();
}

TEST(public_api_failure, List_usage_errors_change_nothing) {
    listUsageErrorsChangeNothing();
}

TEST(public_api_failure, List_channels_accept_and_refuse_alike) {
    listChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, List_creation_names_the_operation) {
    listCreationNamesTheOperation();
}

TEST(public_api_failure, Button_usage_errors_change_nothing) {
    buttonUsageErrorsChangeNothing();
}

TEST(public_api_failure, Button_channels_accept_and_refuse_alike) {
    buttonChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Button_creation_names_the_operation) {
    buttonCreationNamesTheOperation();
}

TEST(public_api_failure, Drawing_area_typed_channel) {
    drawingTypedChannelAcceptsAndRefuses();
}

TEST(public_api_failure, Drawing_area_semantic_channel) {
    drawingSemanticChannelOffersNoOperation();
}

TEST(public_api_failure, Drawing_area_creation_names_the_operation) {
    drawingCreationNamesTheOperation();
}

TEST(public_api_failure, Text_field_usage_errors_change_nothing) {
    textFieldUsageErrorsChangeNothing();
}

TEST(public_api_failure, Text_field_channels_accept_and_refuse_alike) {
    textFieldChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Text_field_configuration_answers_from_the_table) {
    textFieldConfigurationAnswersFromTheTable();
}

TEST(public_api_failure, Text_field_creation_names_the_operation) {
    textFieldCreationNamesTheOperation();
}

TEST(public_api_failure, Text_field_editing_channels_accept_and_refuse_alike) {
    textFieldEditingChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Text_field_style_channels_accept_and_refuse_alike) {
    textFieldStyleChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Text_field_colors_answer_from_the_table) {
    textFieldColorsAnswerFromTheTable();
}

TEST(public_api_failure, Text_field_view_usage_errors_change_nothing) {
    textFieldViewUsageErrorsChangeNothing();
}

TEST(public_api_failure, Text_field_view_channels_accept_and_refuse_alike) {
    textFieldViewChannelsAcceptAndRefuseAlike();
}

TEST(public_api_failure, Rejected_operations_skip_semantic_capture) {
    rejectedOperationsSkipSemanticCapture();
}

TEST(public_api_failure, Context_menu_internal_failure_names_the_operation) {
    contextMenuInternalFailureNamesTheOperation();
}

TEST(public_api_failure, List_preflight_uses_notified_selection) {
    listPreflightUsesNotifiedSelection();
}

TEST(public_api_failure, Source_stop_ends_synchronous_confirmation) {
    synchronousSourceStopEndsFieldAction(false);
}

TEST(public_api_failure, Source_stop_ends_synchronous_replacement) {
    synchronousSourceStopEndsFieldAction(true);
}

TEST(public_api_failure, Source_stop_ends_queued_retirements) {
    stopDuringRetirementSkipsQueuedUnsubscribe();
}

TEST(public_api_failure, Validated_operation_rechecks_the_target_after_capture) {
    validatedOperationRechecksTargetAfterCapture();
}

TEST(public_api_failure, Explicit_disconnection_callback_failure) {
    explicitDisconnectionContainsCallbackFailure();
}

TEST(public_api_failure, Nonallocating_menu_hit) {
    menuHitDoesNotAllocate();
}

TEST(public_api_failure, Nonallocating_palette_inspection) {
    paletteInspectionDoesNotAllocate();
}

TEST(public_api_failure, Standalone_appearance_callback_failure) {
    appearanceDirectlyContainsCallbackFailure();
}

TEST(public_api_failure, Custom_appearance_failure_during_arrange) {
    arrangeClassifiesCustomAppearance();
}

TEST(public_api_failure, Allocation_free_frame_lookup) {
    frameFindDoesNotCopyTheHandle();
}

TEST(public_api_failure, Clipboard_default_and_custom_callbacks) {
    clipboardDefaultsContainExceptions();
}

TEST(public_api_failure, Invalid_visible_composition) {
    visibleEditTextRejectsInvalidComposition();
}

TEST(public_api_failure, Standalone_measurement_failure) {
    standaloneMeasurementReturnsFailure();
}

TEST(public_api_failure, Custom_measurement_failure_during_arrange) {
    arrangeClassifiesCustomMeasurement();
}

TEST(public_api_failure_allocation, UI_allocation_failure) {
    creationReturnsFailureWithoutAllocating();
}

TEST(public_api_failure_allocation, Drawing_configuration_allocation_failure) {
    drawingConfigFailureStaysInsideCreation();
}

TEST(public_api_failure_allocation, Navigation_list_creation_allocation_failures) {
    navigationCreationContainsAllocationFailures();
}

TEST(public_api_failure_allocation, Removed_label_query_allocation_failures) {
    removedLabelQueryContainsAllocationFailures();
}

TEST(public_api_failure_allocation, Tabs_activate_allocation_failures) {
    pageActionContainsAllocationFailures<TabsHandle, PageAction::choose>();
}

TEST(public_api_failure_allocation, Tabs_focus_allocation_failures) {
    pageActionContainsAllocationFailures<TabsHandle, PageAction::focus>();
}

TEST(public_api_failure_allocation, Tabs_enablePage_allocation_failures) {
    pageActionContainsAllocationFailures<TabsHandle, PageAction::disable>();
}

TEST(public_api_failure_allocation, Tabs_addMember_allocation_failures) {
    pageActionContainsAllocationFailures<TabsHandle, PageAction::addMember>();
}

TEST(public_api_failure_allocation, Navigation_list_select_allocation_failures) {
    pageActionContainsAllocationFailures<NavigationListHandle, PageAction::choose>();
}

TEST(public_api_failure_allocation, Navigation_list_focus_allocation_failures) {
    pageActionContainsAllocationFailures<NavigationListHandle, PageAction::focus>();
}

TEST(public_api_failure_allocation, Navigation_list_enablePage_allocation_failures) {
    pageActionContainsAllocationFailures<NavigationListHandle, PageAction::disable>();
}

TEST(public_api_failure_allocation, Navigation_list_addMember_allocation_failures) {
    pageActionContainsAllocationFailures<NavigationListHandle, PageAction::addMember>();
}

TEST(public_api_failure_allocation, Semantic_subscription_allocation_failure) {
    semanticSubscriptionContainsAllocationFailure();
}

TEST(public_api_failure_allocation, Rich_write_preparation_is_internal) {
    richWritePreparationIsInternal();
}

TEST(public_api_failure_allocation, Checkbox_internal_failure_names_the_operation) {
    checkboxInternalFailureNamesTheOperation();
    failedConnectionStillCancelsItsSubscription(true);
    failedConnectionStillCancelsItsSubscription(false);
}

TEST(public_api_failure_allocation, Tabs_internal_failure_names_the_operation) {
    pagedInternalFailureNamesTheOperation<TabsHandle>();
}

TEST(public_api_failure_allocation, Navigation_list_internal_failure_names_the_operation) {
    pagedInternalFailureNamesTheOperation<NavigationListHandle>();
}

TEST(public_api_failure_allocation, Label_internal_failure_names_the_operation) {
    labelInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, Slider_internal_failure_names_the_operation) {
    sliderInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, Radio_internal_failure_names_the_operation) {
    radioInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, Dropdown_internal_failure_names_the_operation) {
    dropdownInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, List_internal_failure_names_the_operation) {
    listInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, Button_internal_failure_names_the_operation) {
    buttonInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, Drawing_area_internal_failure_names_the_operation) {
    drawingInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, Text_field_internal_failure_names_the_operation) {
    textFieldInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, Text_field_view_internal_failure_names_the_operation) {
    textFieldViewInternalFailureNamesTheOperation();
}

TEST(public_api_failure_allocation, Source_notification_contains_framework_allocation_failure) {
    std::function<void()> changed;
    auto ui = test::createUi();
    const auto text = test::requireValue(ui->addTextField({.id = "text"}));
    bool inject = false;
    int reads = 0;
    const std::function<void()> ignoreDisconnect = [] {};
    Source<std::u16string> textSource;
    textSource.read = [&] {
        ++reads;
        std::u16string value(inject ? 256 : 128, u'a');
        if (inject) allocationsBeforeFailure = 0;
        return value;
    };
    textSource.subscribe = [&](std::function<void()> notification) {
        changed = std::move(notification);
        return ignoreDisconnect;
    };
    check(bool(text.connectSource(std::move(textSource))), "Connect an application text source");
    inject = true;
    {
        RejectAllocations reject(-1, true);
        changed();
        check(rejectedAllocations == 1, "Reject allocation during the source notification");
    }
    check(ui->stopReason() && ui->stopReason()->kind == StopReasonKind::internalError,
          "Framework failure during a source notification stops the UI");
    const auto priorReads = reads;
    changed();
    check(reads == priorReads, "A stopped UI ignores source notifications");
}

TEST(public_api_failure_allocation, Paste_allocation_failure) {
    pasteContainsAllocationFailure();
}

TEST(public_api_failure_allocation, Visible_composition_allocation_failure) {
    compositionContainsAllocationFailure();
}

TEST(public_api_failure_allocation, Rich_text_style_allocation_failure) {
    styleContainsAllocationFailure();
}

TEST(public_api_failure_allocation, Menu_ID_allocation_failure) {
    menuIdsContainAllocationFailure();
}

TEST(public_api_failure_allocation, Palette_contrast_allocation_failure) {
    paletteContrastContainsAllocationFailure();
}

TEST(public_api_failure_allocation, Nested_palette_failure_stays_with_its_UI) {
    nestedPaletteFailureStaysWithItsUi();
}

#ifdef ISODUO_TEST_FONT_CATALOG
TEST(public_api_failure_allocation, Font_catalog_and_resolution_allocation_failure) {
    fontQueriesContainAllocationFailure();
}

#endif
TEST(public_api_failure_allocation, Edit_session_visible_text_failure) {
    visibleEditTextReportsAllocationFailure();
}

TEST(public_api_failure_allocation, Diagnostics_allocation_failure) {
    diagnosticsAllocationFailureLeavesLogIntact();
}

TEST(public_api_failure_allocation, Wrapping_allocation_failure) {
    wrappingContainsAllocationFailure();
}

TEST(public_api_failure_allocation, Layout_builder_allocation_failure) {
    builderFailurePropagatesThroughComposition();
}

int main(int argc, char** argv) {
    std::set_terminate([] {
        std::fprintf(stderr, "Unexpected std::terminate in public API failure tests (%d rejected allocations)\n",
                     rejectedAllocations);
        std::_Exit(EXIT_FAILURE);
    });
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
