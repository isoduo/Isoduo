#include "isoduo/core.hpp"
#include "isoduo/semantics.hpp"
#include "isoduo/layout.hpp"
#include "fake_measure.hpp"
#include "check.hpp"
#include <stdexcept>
#include <algorithm>
#include <string>
#include <utility>
using namespace isoduo;
static void check(bool ok) { if (!ok) throw std::runtime_error("SEM01 failed"); }
namespace {
struct CreationProbe {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    ButtonHandle source = ui.addButton({.id = "source", .label = u"Source"}).value.value();
    ButtonHandle fallback = ui.addButton({.id = "fallback", .label = u"Fallback"}).value.value();
    int changes = 0;
    int events = 0;
    int reads = 0;
    Subscription subscription;

    CreationProbe() {
        auto label = ui.addLabel({.id = "observed"}).value.value();
        test::check(bool(label.connectSource([this] { ++reads; return u"Observed"; })), "connect an observable read callback");
        subscription = test::requireValue(ui.semantics().subscribe([this](const auto&) { ++events; }));
        test::check(bool(ui.onChange([this] { ++changes; })), "observe changes");
    }

    template <class Create>
    void rejects(Create create, std::string_view parameter, std::string_view reason) {
        ui.semantics().dispatchEvents();
        const auto children = ui.semantics().children({}).value.value();
        const auto before = ui.diagnostics().size();
        const auto beforeChanges = changes;
        const auto beforeEvents = events;
        const auto beforeReads = reads;
        const auto answer = create();
        ui.semantics().dispatchEvents();
        test::check(answer.status == Status::invalidValue && !answer.value, "rejects invalid creation");
        test::check(ui.semantics().children({}).value.value() == children, "keeps the semantic tree intact");
        test::check(changes == beforeChanges && events == beforeEvents, "emits no change or semantic notification");
        test::check(reads == beforeReads, "does not invoke a read callback during rejection");
        test::check(ui.diagnostics().size() == before + 1, "records exactly one usage diagnostic");
        const auto& message = ui.diagnostics().back();
        test::check(message.find(parameter) != std::string::npos && message.find(reason) != std::string::npos,
                    "explains the parameter and why it was rejected");
    }
};

void duplicateCreation() {
    CreationProbe probe;
    probe.rejects([&] { return probe.ui.addLabel({.id = "source"}); }, "id 'source'", "already in use");
}

void duplicateOpaqueId() {
    CreationProbe probe;
    const std::string id = "opaque\xff";
    test::check(bool(probe.ui.addButton({.id = id, .label = u"Opaque"})), "creates a component with an opaque ID");
    probe.rejects([&] { return probe.ui.addLabel({.id = id}); }, "id", "opaque\\xff");
}

void invalidDialogCreation() {
    CreationProbe probe;
    int results = 0;
    probe.rejects([&] {
        return probe.ui.addDialog("dialog", {probe.source}, probe.source, probe.source, [&](bool) { ++results; });
    }, "fallback", "member");
    test::check(results == 0, "the rejected dialog never calls its result handler");
    test::check(bool(probe.ui.addDialog("dialog", {probe.source}, probe.source, probe.fallback, [&](bool) { ++results; })),
                "a corrected dialog can reuse the rejected ID and members");
}

void invalidTooltipCreation() {
    CreationProbe probe;
    probe.rejects([&] { return probe.ui.addTooltip("tip", probe.source, u""); }, "text", "empty");
    test::check(bool(probe.ui.addTooltip("tip", probe.source, u"Help")), "a corrected tooltip can reuse the rejected ID and source");
}

enum class CaptureChangeKind { none, alreadyDisabled, disable, replace, stop };

void invokeAcrossCapture(bool semantic, CaptureChangeKind change) {
    auto owner = test::createUi();
    auto& ui = *owner;
    auto target = test::requireValue(ui.addButton({.id = "target", .label = u"Original"}));
    test::requireValue(ui.addButton({.id = "witness"}));
    auto trigger = test::requireValue(ui.addButton({.id = "trigger"}));
    int originalCalls = 0;
    int replacementCalls = 0;
    int triggerCalls = 0;
    int reads = 0;
    int readsAtCommand = 0;
    bool recording = false;
    bool armed = false;
    Status effect = Status::failed;
    Status rebound = Status::failed;
    test::check(bool(target.bind([&] {
        ++originalCalls;
        readsAtCommand = reads;
        return Result{};
    })), "bind the original command");
    test::check(bool(trigger.bind([&]() -> Result {
        ++triggerCalls;
        throw std::runtime_error("capture stop");
    })), "bind a command that stops the UI");
    if (change == CaptureChangeKind::alreadyDisabled)
        test::check(bool(target.enable(false)), "disable before capture");
    auto label = test::requireValue(ui.addLabel({.id = "name", .target = "witness", .labelKind = LabelKind::name}));
    test::check(bool(label.connectSource([&] {
        if (recording) ++reads;
        if (std::exchange(armed, false)) {
            switch (change) {
            case CaptureChangeKind::disable:
                effect = target.enable(false).status;
                break;
            case CaptureChangeKind::replace: {
                effect = target.remove().status;
                auto replacement = ui.addButton({.id = "target", .label = u"Replacement"});
                rebound = replacement ? replacement.get()->bind([&] {
                    ++replacementCalls;
                    return Result{};
                }).status : replacement.status;
                break;
            }
            case CaptureChangeKind::stop:
                effect = trigger.invoke().status;
                break;
            default:
                break;
            }
        }
        return u"Witness";
    })), "connect a witness name reader");
    const auto before = test::requireValue(ui.semantics().get({"target"}));
    auto subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
    armed = change != CaptureChangeKind::none && change != CaptureChangeKind::alreadyDisabled;
    recording = true;
    const auto invoke = [&] { return semantic ? ui.semantics().perform({"target"}, Verb::invoke) : target.invoke(); };
    const auto result = invoke();
    recording = false;

    test::check(!armed && replacementCalls == 0, "capture consumes the reentry without calling a replacement");
    if (change == CaptureChangeKind::stop) {
        const auto reason = ui.stopReason();
        test::check(result.status == Status::failed && effect == Status::failed && triggerCalls == 1 && originalCalls == 0,
                    "only the throwing command runs and the interrupted action fails");
        test::check(reads == 1 && reason && reason->kind == StopReasonKind::applicationException &&
                    reason->where == "invoke: action" && reason->message == "capture stop", "capture stops at the first error");
        test::check(invoke().status == Status::failed && ui.stopReason() == reason && triggerCalls == 1,
                    "a later action retains the first stop reason");
        return;
    }
    const auto after = test::requireValue(ui.semantics().get({"target"}));
    if (change == CaptureChangeKind::replace) {
        test::check(result.status == Status::notFound && effect == Status::ok && rebound == Status::ok && originalCalls == 0,
                    "an action interrupted by replacement invokes neither instance");
        test::check(after.instance != before.instance && after.name == u"Replacement" && target.invoke().status == Status::notFound,
                    "the original handle stays stale after ID reuse");
        test::check(bool(ui.semantics().perform({"target"}, Verb::invoke)) && replacementCalls == 1,
                    "a fresh action invokes the replacement once");
    } else if (change == CaptureChangeKind::none) {
        test::check(bool(result) && originalCalls == 1 && after.instance == before.instance && after.enabled,
                    "an admitted action uses the original enabled instance once");
        test::check(readsAtCommand > 0 && reads > readsAtCommand, "the command runs between before and after capture");
    } else {
        test::check(result.status == Status::disabled && originalCalls == 0 && after.instance == before.instance && !after.enabled,
                    "both disabled paths refuse the same instance without invoking");
        if (change == CaptureChangeKind::disable)
            test::check(effect == Status::ok && reads > 0, "the same instance became disabled during capture");
        else
            test::check(reads == 0, "initial rejection runs no capture");
    }
}

void typedInvokeAcrossCapture() {
    for (auto change : {CaptureChangeKind::none, CaptureChangeKind::alreadyDisabled, CaptureChangeKind::disable,
                        CaptureChangeKind::replace, CaptureChangeKind::stop})
        invokeAcrossCapture(false, change);
}

void semanticInvokeAcrossCapture() {
    for (auto change : {CaptureChangeKind::none, CaptureChangeKind::alreadyDisabled, CaptureChangeKind::disable,
                        CaptureChangeKind::replace, CaptureChangeKind::stop})
        invokeAcrossCapture(true, change);
}

enum class CaptureEntryKind { description, typedHover, semanticHover, semanticMenu };

void entryCannotRetargetDuringCapture(CaptureEntryKind entry) {
    auto owner = test::createUi();
    auto& ui = *owner;
    auto target = test::requireValue(ui.addButton({.id = "target", .label = u"Original"}));
    if (entry == CaptureEntryKind::semanticMenu)
        test::requireValue(ui.addContextMenu(target, {{.id = "command", .label = u"Command"}}));
    test::requireValue(ui.addButton({.id = "witness"}));
    auto label = test::requireValue(ui.addLabel({.id = "name", .target = "witness", .labelKind = LabelKind::name}));
    bool armed = false;
    Result removed;
    Status added = Status::failed;
    Status menuAdded = Status::failed;
    test::check(bool(label.connectSource([&] {
        if (std::exchange(armed, false)) {
            removed = target.remove();
            auto replacement = ui.addButton({.id = "target", .label = u"Replacement"});
            added = replacement.status;
            if (replacement && entry == CaptureEntryKind::semanticMenu)
                menuAdded = ui.addContextMenu(*replacement.get(), {{.id = "command", .label = u"Command"}}).status;
        }
        return u"Witness";
    })), "connect a name reader that can replace the target");
    auto subscription = test::requireValue(ui.semantics().subscribe([](const SemanticEvent&) {}));
    armed = true;
    const auto status = [&] {
        switch (entry) {
        case CaptureEntryKind::description: {
            const auto result = target.describe();
            test::check(!result.value, "the old handle cannot describe the replacement");
            return result.status;
        }
        case CaptureEntryKind::typedHover: return ui.simulateHover(target).status;
        case CaptureEntryKind::semanticHover: return ui.semantics().perform({"target"}, Verb::hover).status;
        case CaptureEntryKind::semanticMenu: return ui.semantics().perform({"target"}, Verb::contextMenu).status;
        }
        throw std::logic_error("unhandled capture entry");
    }();
    test::check(!armed && bool(removed) && added == Status::ok, "capture retires and replaces the original button");
    test::check(status == Status::notFound, "the in-progress operation rejects the retired instance");
    if (entry == CaptureEntryKind::semanticMenu) {
        test::check(menuAdded == Status::ok && !test::requireValue(ui.contextMenuOpen()),
                    "the in-progress action never opens the replacement menu");
        test::check(bool(ui.semantics().perform({"target"}, Verb::contextMenu)), "a fresh action opens the replacement menu");
    } else if (entry != CaptureEntryKind::description) {
        test::check(!test::requireValue(ui.hover()), "the in-progress action never hovers the replacement");
        test::check(bool(ui.semantics().perform({"target"}, Verb::hover)), "a fresh action hovers the replacement");
    }
    test::check(test::requireValue(ui.semantics().get({"target"})).name == u"Replacement", "a fresh lookup finds the replacement");
}

void descriptionCannotRetargetDuringCapture() {
    entryCannotRetargetDuringCapture(CaptureEntryKind::description);
}
void hoverCannotRetargetDuringCapture() {
    entryCannotRetargetDuringCapture(CaptureEntryKind::typedHover);
    entryCannotRetargetDuringCapture(CaptureEntryKind::semanticHover);
}
void menuCannotRetargetDuringCapture() {
    entryCannotRetargetDuringCapture(CaptureEntryKind::semanticMenu);
}
}

int main() {
    const test::Case usageCases[] = {
        {"1-1 duplicate component creation", duplicateCreation},
        {"duplicate opaque component ID", duplicateOpaqueId},
        {"1-2 invalid dialog creation", invalidDialogCreation},
        {"1-2 invalid tooltip creation", invalidTooltipCreation},
        {"typed invoke across capture", typedInvokeAcrossCapture},
        {"semantic invoke across capture", semanticInvokeAcrossCapture},
        {"description cannot retarget during capture", descriptionCannotRetargetDuringCapture},
        {"hover cannot retarget during capture", hoverCannotRetargetDuringCapture},
        {"menu cannot retarget during capture", menuCannotRetargetDuringCapture},
    };
    if (test::run("usage diagnostics", usageCases)) return 1;
    {
        auto probeOwner = test::createUi(); auto& probe = *probeOwner;
        auto unnamed = probe.addButton({.id = "probe.unnamed"}).value.value();
        test::FakeMeasure measure; ScrollState scroll;
        arrange(layout::component(unnamed), probe, webAppearance(), measure, 300, 200, 1.f, scroll);
        arrange(layout::component(unnamed), probe, webAppearance(), measure, 300, 200, 1.f, scroll);
        check(test::requireValue(probe.semantics().get({"probe.unnamed"})).name.empty());
        auto node = probe.semantics().get({"probe.unnamed"});
        check(std::find(test::requireValue(node).verbs.begin(), test::requireValue(node).verbs.end(), Verb::invoke) == test::requireValue(node).verbs.end());
        check(probe.semantics().perform({"probe.unnamed"}, Verb::invoke).status == Status::notSupported);
        auto field = probe.addTextField({.id = "unconnected"}).value.value();
        check(bool(field.readOnly(true)));
        check(field.setValue(u"x").status == Status::readOnly);
        auto error = probe.addLabel({.id = "unconnected.error", .target = "unconnected", .labelKind = LabelKind::error}).value.value();
        auto described = probe.semantics().get({"unconnected"});
        check(test::requireValue(described).describedBy.size() == 1 && test::requireValue(described).describedBy[0].id == "unconnected.error");
#ifndef NDEBUG
        check(probe.diagnostics().size() == 1);
#endif
    }
    {
        auto orderOwner = test::createUi(); auto& order = *orderOwner;
        auto second = order.addButton({.id = "second", .label = u"Second"}).value.value();
        auto first = order.addButton({.id = "first", .label = u"First"}).value.value();
        test::FakeMeasure measure; ScrollState scroll;
        arrange(layout::column({layout::component(first), layout::component(second)}), order, webAppearance(), measure, 300, 0, 1.f, scroll);
        auto children = order.semantics().children({});
        check(children && test::requireValue(children).size() == 2 && (test::requireValue(children))[0].id == "first" && (test::requireValue(children))[1].id == "second");
    }
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto first = ui.addTextField({.id = "form.name"});
    check(bool(first));
    auto duplicate = ui.addButton({.id = "form.name"});
    check(duplicate.status == Status::invalidValue && !duplicate.value && bool(first.value->describe()));
    auto empty = ui.addList({.id = ""}, {});
    check(empty.status == Status::invalidValue && !empty.value);
#ifndef NDEBUG
    check(ui.diagnostics().size() == 2);
    check(ui.diagnostics()[0].find("form.name") != std::string::npos && ui.diagnostics()[0].find("text") != std::string::npos);
#endif
    auto source = ui.addButton({.id = "source"}).value.value();
    auto tip = ui.addTooltip("source.tip", source, u"Help");
    check(bool(tip));
    check(ui.addButton({.id = "source.tip"}).status == Status::invalidValue);
    check(ui.addTooltip("form.name", source, u"Help").status == Status::invalidValue);
    check(bool(source.remove()));
    check(bool(ui.addButton({.id = "source.tip"})));
    auto button = ui.addButton({.id = "form.title.pages.v03.temporary"}).value.value();
    Status pending = Status::ok;
    button.bind([&] {
        check(bool(button.remove()));
        pending = ui.addButton({.id = "form.title.pages.v03.temporary"}).status;
        return Result{};
    });
    check(bool(button.invoke()) && pending == Status::invalidValue);
    auto replacement = ui.addButton({.id = "form.title.pages.v03.temporary"});
    check(bool(replacement) && button.describe().status == Status::notFound);
}
