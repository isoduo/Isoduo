#include "isoduo/core.hpp"
#include "isoduo/semantics.hpp"
#include "isoduo/layout.hpp"
#include "fake_measure.hpp"
#include "check.hpp"
#include <stdexcept>
#include <algorithm>
#include <string>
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
}

int main() {
    const test::Case usageCases[] = {
        {"1-1 duplicate component creation", duplicateCreation},
        {"duplicate opaque component ID", duplicateOpaqueId},
        {"1-2 invalid dialog creation", invalidDialogCreation},
        {"1-2 invalid tooltip creation", invalidTooltipCreation},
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
