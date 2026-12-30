#include <isoduo/testing.hpp>
#include <isoduo/layout.hpp>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace {
void check(bool passed, const char* message) {
    if (passed) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

isoduo::ComponentConfig component(std::string id, std::u16string label = {}) {
    isoduo::ComponentConfig config;
    config.id = std::move(id);
    config.label = std::move(label);
    return config;
}

void semanticQueries() {
    using namespace isoduo;
    auto created = TestingSession::create();
    check(bool(created), "Create semantic test session");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    const auto ignoreNotifications = [](std::function<void()>) { return [] {}; };
    auto box = ui.addCheckbox(component("remember", u"Remember"));
    check(box && box.get()->connectSource({[] { return false; }, ignoreNotifications}) &&
          box.get()->connectConfirmed([](const Change<CheckboxHandle>&) { return Result{}; }),
          "Create writable checkbox");
    auto checkbox = session.node({"remember"});
    check(checkbox && checkbox.get()->checked == false, "Lookup preserves a successful false value");
    check(session.node({"missing"}).status == Status::notFound, "Missing ID is a failure");
    auto empty = session.findAll(Role::button);
    check(empty && empty.get()->empty(), "No matches is a successful empty collection");
    check(session.findOne(Role::button).status == Status::notFound, "No single match reports notFound");
    check(session.findOne({}, u"Absent").status == Status::notFound, "No name match reports notFound");
    auto one = session.findOne(Role::checkbox, u"Remember");
    check(one && *one.get() == *checkbox.get(), "Single lookup preserves the semantic snapshot");
    auto byRole = session.findOne(Role::checkbox);
    auto byName = session.findOne({}, u"Remember");
    check(byRole && byName && byRole.get()->ref == checkbox.get()->ref &&
          byName.get()->ref == checkbox.get()->ref, "Either filter can resolve a single target");
    check(bool(ui.addCheckbox(component("other", u"Remember"))), "Create duplicate name");
    auto both = session.findAll({}, u"Remember");
    check(both && both.get()->size() == 2 && both.get()->at(0).ref.id == "remember" &&
          both.get()->at(1).ref.id == "other", "Name results are in semantic child order");
    check(session.findOne({}, u"Remember").status == Status::invalidValue &&
          session.findOne(Role::checkbox).status == Status::invalidValue, "Ambiguous matches fail");

    auto group = ui.addRadioGroup(component("direction"),
        {{{"north"}, u"North"}, {{"south"}, u"South"}});
    check(group && group.get()->connectSource({[] { return std::optional<OptionValue>{}; }, ignoreNotifications}) &&
          group.get()->connectConfirmed([](const Change<RadioGroupHandle>&) { return Result{}; }),
          "Create writable radio options");
    auto south = session.node({"direction", OptionValue{"south"}});
    check(south && south.get()->name == u"South", "Lookup option by owner ID and value");
    check(bool(session.perform(*south.get(), Verb::select)), "Select through semantic option");
    auto groupNode = session.node({"direction"});
    check(groupNode && session.perform(*groupNode.get(), Verb::focus), "Focus the radio group");
    auto selected = session.node(south.get()->ref);
    check(selected && selected.get()->selected && selected.get()->focused, "Option selection and focus are preserved");
    check(bool(session.perform(*checkbox.get(), Verb::toggle)), "Toggle through semantic action");
    auto checked = session.node(checkbox.get()->ref);
    check(checked && checked.get()->checked == true, "Toggle updates the checkbox snapshot");
    auto field = ui.addTextField(component("text"));
    check(field && field.get()->connectSource({[] { return std::u16string{}; }, ignoreNotifications}) &&
          field.get()->connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; }),
          "Create writable text field");
    auto text = session.node({"text"});
    check(text && text.get()->value.empty(), "Empty text is a successful value");
    check(bool(session.perform(*text.get(), Verb::setValue, std::u16string(u"updated"))), "Set semantic text value");
    auto updated = session.node({"text"});
    check(updated && updated.get()->value == u"updated", "Text update appears in the snapshot");
}

void semanticActionAdmission() {
    using namespace isoduo;
    auto created = TestingSession::create();
    check(bool(created), "Create action test session");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    auto button = ui.addButton(component("save"));
    auto modalButton = ui.addButton(component("close"));
    auto fallback = ui.addButton(component("fallback"));
    check(button && modalButton && fallback, "Create button targets");
    auto dialog = ui.addDialog("dialog", {*modalButton.get()}, *modalButton.get(), *fallback.get(), [](bool) {});
    auto save = session.node({"save"});
    auto close = session.node({"close"});
    check(dialog && save && close, "Resolve modal and ordinary targets");
    check(session.perform(*close.get(), Verb::invoke).status == Status::hidden, "Hidden target refuses action");
    check(bool(dialog.get()->open()), "Open modal");
    check(session.perform(*save.get(), Verb::invoke).status == Status::blockedByModal, "Modal blocks background action");
    check(bool(dialog.get()->settle(false)), "Close modal");
    check(bool(button.get()->enable(false)), "Disable button");
    check(session.perform(*save.get(), Verb::invoke).status == Status::disabled, "Disabled target refuses action");
    check(bool(button.get()->enable(true)), "Enable button");

    ui.semantics().dispatchEvents();
    std::vector<SemanticEvent> events;
    auto subscription = ui.semantics().subscribe([&](const SemanticEvent& event) { events.push_back(event); });
    check(bool(subscription), "Subscribe to public semantic events");
    check(bool(session.perform(*save.get(), Verb::focus)), "Focus the original button");
    ui.semantics().dispatchEvents();
    check(std::any_of(events.begin(), events.end(), [&](const SemanticEvent& event) {
        return event.kind == SemanticEventKind::focusChanged && event.ref == save.get()->ref &&
               event.instance == save.get()->instance;
    }), "Focus event identifies the original instance");

    check(bool(subscription.get()->reset()), "Detach focus observer");
    auto labelConfig = component("save.label");
    labelConfig.target = "save";
    labelConfig.labelKind = LabelKind::name;
    auto label = ui.addLabel(std::move(labelConfig));
    check(bool(label), "Add a dynamic name to the button");
    bool replaceOnRead = false;
    int nameReads = 0;
    int originalCalls = 0;
    int replacementCalls = 0;
    check(bool(button.get()->bind([&]() -> Result { ++originalCalls; return {}; })), "Bind original button action");
    auto labelRead = [&]() -> std::u16string {
        ++nameReads;
        if (std::exchange(replaceOnRead, false)) {
            check(bool(button.get()->remove()), "Remove original during its semantic name read");
            check(session.node({"save"}).status == Status::notFound, "Removed node is unavailable");
            ComponentConfig replacementConfig;
            replacementConfig.id = "save";
            auto replacement = ui.addButton(std::move(replacementConfig));
            check(bool(replacement), "Reuse the ID inside the callback");
            check(bool(replacement.get()->bind([&]() -> Result { ++replacementCalls; return {}; })),
                  "Bind replacement action");
        }
        return u"Save";
    };
    check(bool(label.get()->connectSource(labelRead)), "Install callback that can replace the target");
    replaceOnRead = true;
    check(session.perform(*save.get(), Verb::invoke).status == Status::notFound,
          "An action rejects a target replaced by a callback during resolution");
    check(!replaceOnRead && originalCalls == 0 && replacementCalls == 0, "Neither action ran during replacement");
    nameReads = 0;
    check(session.perform(*save.get(), Verb::invoke).status == Status::notFound && nameReads == 0,
          "Stale snapshot rejects the replacement before reading its name");
    auto replacement = session.node({"save"});
    check(replacement && replacement.get()->instance != save.get()->instance &&
          replacement.get()->name == u"Save" && nameReads == 1, "Fresh lookup reads the replacement's name once");
    check(bool(session.perform(*replacement.get(), Verb::invoke)) && replacementCalls == 1 && nameReads == 2,
          "Fresh snapshot action reads the replacement's name and invokes it once");
}

void semanticMenuReplacement() {
    using namespace isoduo;
    auto created = TestingSession::create();
    check(bool(created), "Create menu test session");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    int calls = 0;
    auto first = ui.addButton(component("first"));
    auto second = ui.addButton(component("second"));
    check(first && second, "Create two menu owners");
    auto attachment = ui.addContextMenu(*first.get(), {
        {.id = "run", .label = u"Run", .action = [&](const MenuContext&) { ++calls; return Result{}; }}
    });
    check(attachment && ui.addContextMenu(*second.get(), {{.id = "other", .label = u"Other"}}),
          "Attach menus to both owners");
    auto firstId = menuNodeId("first");
    auto secondId = menuNodeId("second");
    check(firstId && secondId, "Resolve both menu IDs");
    using Kind = SemanticEventKind;
    using Transition = std::pair<Kind, std::uint64_t>;
    std::vector<Transition> transitions;
    auto subscription = ui.semantics().subscribe([&](const SemanticEvent& event) {
        if (event.kind == Kind::menuOpened || event.kind == Kind::menuClosed)
            transitions.emplace_back(event.kind, event.instance.value_or(0));
    });
    check(bool(subscription), "Observe queued menu transitions");

    check(bool(ui.openContextMenu(*first.get())), "Open the first menu");
    const NodeRef item{*firstId.get(), OptionValue{"run"}};
    auto prior = session.node(item);
    check(bool(prior), "Capture the first menu item");
    check(bool(ui.openContextMenu(*first.get())), "Open again on the same live owner");
    auto refreshed = session.node(item);
    check(refreshed && refreshed.get()->instance == prior.get()->instance,
          "Refreshing a menu on the same owner retains semantic identity");
    check(bool(ui.openContextMenu(*second.get())), "Replace the first menu with the second");
    auto middle = session.node({*secondId.get()});
    check(middle && session.node(item).status == Status::notFound, "Only the second menu is available");
    check(bool(ui.openContextMenu(*first.get())), "Replace the second menu with the first");
    auto current = session.node(item);
    check(bool(current), "Resolve the reopened item");
    check(session.perform(*prior.get(), Verb::invoke).status == Status::notFound && calls == 0,
          "A replaced popup's snapshot cannot invoke the reopened menu item");
    check(current.get()->instance != prior.get()->instance, "The reopened menu has a fresh instance");
    check(bool(session.perform(*current.get(), Verb::invoke)) && calls == 1,
          "The current menu item invokes its action once");
    check(session.node(item).status == Status::notFound && bool(attachment.get()->items()),
          "Invocation closes the popup and leaves its attachment available");

    check(transitions.empty(), "Menu events wait for dispatch");
    ui.semantics().dispatchEvents();
    check(transitions == std::vector<Transition>{
              {Kind::menuOpened, prior.get()->instance}, {Kind::menuClosed, prior.get()->instance},
              {Kind::menuOpened, middle.get()->instance}, {Kind::menuClosed, middle.get()->instance},
              {Kind::menuOpened, current.get()->instance}, {Kind::menuClosed, current.get()->instance}},
          "Queued transitions identify each popup in order");
}

void semanticMenuRefreshInterrupted(bool removeOwner) {
    using namespace isoduo;
    auto created = TestingSession::create();
    check(bool(created), "Create interrupted menu refresh session");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    const auto addList = [&] {
        return ui.addList(component("list"), {{{"a"}, u"A"}, {{"b"}, u"B"}});
    };
    auto list = addList();
    check(bool(list), "Create original list");
    std::optional<OptionValue> selection{OptionValue{"a"}};
    int writes = 0;
    Source<std::optional<OptionValue>> source;
    source.read = [&] { return selection; };
    source.subscribe = [](std::function<void()>) { return [] {}; };
    const auto connected = list.get()->connectSource(std::move(source));
    check(bool(connected), "Connect original list selection");
    const auto bound = list.get()->connectImmediate([&](const Change<ListHandle>& change) {
        ++writes;
        selection = change.value;
        return removeOwner ? list.get()->remove() : list.get()->enable(false);
    });
    check(bool(bound), "Interrupt refresh during selection write");
    int calls = 0;
    const auto attach = [&](const ListHandle& owner) {
        return ui.addContextMenu(owner, {
            {.id = "run", .label = u"Run", .action = [&](const MenuContext&) { ++calls; return Result{}; }}
        });
    };
    check(bool(attach(*list.get())), "Attach original menu");
    using Kind = SemanticEventKind;
    std::vector<std::pair<Kind, std::uint64_t>> transitions;
    auto subscription = ui.semantics().subscribe([&](const SemanticEvent& event) {
        if (event.kind == Kind::menuOpened || event.kind == Kind::menuClosed)
            transitions.emplace_back(event.kind, event.instance.value_or(0));
    });
    check(bool(subscription), "Observe interrupted menu transitions");
    check(bool(ui.openContextMenu(*list.get())), "Open original list menu");
    auto menu = menuNodeId("list");
    check(bool(menu), "Resolve list menu ID");
    const NodeRef item{*menu.get(), OptionValue{"run"}};
    auto prior = session.node(item);
    check(bool(prior), "Capture item before refresh");

    const auto refreshed = ui.openContextMenu(*list.get(), MenuPosition{8, 8}, OptionValue{"b"});
    const auto expected = removeOwner ? Status::notFound : Status::disabled;
    check(refreshed.status == expected && writes == 1 && selection == OptionValue{"b"},
          "Interrupted refresh preserves the completed selection write");
    check(session.node(item).status == Status::notFound, "Interrupted refresh leaves no popup");
    if (removeOwner) {
        check(session.node({"list"}).status == Status::notFound, "Original list is gone");
        list = addList();
        check(list && attach(*list.get()), "Reuse the list and command IDs");
    } else {
        check(bool(list.get()->enable(true)), "Re-enable the same list");
    }
    check(bool(ui.openContextMenu(*list.get())), "Reopen the list menu");
    auto current = session.node(item);
    check(bool(current), "Resolve the replacement menu item");
    const auto stale = session.perform(*prior.get(), Verb::invoke);
    check(stale.status == Status::notFound && calls == 0,
          "Snapshot from an interrupted refresh cannot invoke the replacement command");
    check(current.get()->instance != prior.get()->instance, "Replacement popup has a fresh instance");
    check(transitions.empty(), "Interrupted menu events wait for dispatch");
    ui.semantics().dispatchEvents();
    check(transitions == std::vector<std::pair<Kind, std::uint64_t>>{
              {Kind::menuOpened, prior.get()->instance}, {Kind::menuClosed, prior.get()->instance},
              {Kind::menuOpened, current.get()->instance}},
          "Queued open, close and reopen events carry the two popup identities");
    check(bool(session.perform(*current.get(), Verb::invoke)) && calls == 1,
          "Fresh snapshot invokes the replacement command once");
}

void nestedMenuOpenSupersedesRefresh() {
    using namespace isoduo;
    auto created = TestingSession::create();
    check(bool(created), "Create nested menu session");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    auto list = ui.addList(component("list"), {{{"a"}, u"A"}, {{"b"}, u"B"}});
    check(bool(list), "Create list for nested menu");
    int calls = 0;
    auto attachment = ui.addContextMenu(*list.get(), {
        {.id = "run", .label = u"Run", .action = [&](const MenuContext&) { ++calls; return Result{}; }}
    });
    auto menu = menuNodeId("list");
    check(attachment && menu, "Attach nested menu and resolve its ID");
    const NodeRef item{*menu.get(), OptionValue{"run"}};
    bool openDuringRead = false;
    Query<NodeSnapshot> nested;
    std::optional<OptionValue> selection{OptionValue{"a"}};
    Source<std::optional<OptionValue>> source;
    source.read = [&] {
        if (std::exchange(openDuringRead, false)) {
            check(bool(ui.openContextMenu(*list.get(), MenuPosition{16, 16})), "Open a new popup during row read");
            nested = session.node(item);
        }
        return selection;
    };
    source.subscribe = [](std::function<void()>) { return [] {}; };
    const auto connected = list.get()->connectSource(std::move(source));
    check(bool(connected), "Connect nested menu row reader");
    const auto bound = list.get()->connectImmediate([&](const Change<ListHandle>& change) {
        selection = change.value;
        return Result{};
    });
    check(bool(bound), "Connect nested menu row writer");
    check(bool(ui.openContextMenu(*list.get())), "Open original popup before nested refresh");
    auto prior = session.node(item);
    check(bool(prior), "Capture item before nested refresh");

    openDuringRead = true;
    const auto outer = ui.openContextMenu(*list.get(), MenuPosition{8, 8}, OptionValue{"b"});
    check(outer.status == Status::notFound && !openDuringRead && nested && selection == OptionValue{"b"},
          "Nested open supersedes original refresh after the selection write");
    auto current = session.node(item);
    auto popup = ui.contextMenu();
    check(current && current.get()->instance == nested.get()->instance && popup && !popup.get()->item,
          "The popup opened by the nested operation survives with its own identity and context");
    check(session.perform(*prior.get(), Verb::invoke).status == Status::notFound && calls == 0,
          "The original snapshot cannot invoke the nested popup command");
    check(bool(session.perform(*nested.get(), Verb::invoke)) && calls == 1,
          "The nested popup snapshot invokes its command once");
}

class FixedTextMeasure : public isoduo::TextMeasure {
    isoduo::TextRun measureText(std::u16string_view text, int) override {
        isoduo::TextRun run;
        for (unsigned offset = 0; offset <= text.size(); ++offset)
            run.stops.emplace_back(offset, static_cast<float>(offset) * 8);
        run.width = run.stops.back().second;
        return run;
    }
    int measureLineHeight(int pixels) override { return pixels; }
};

void semanticIdentityAcrossLayout() {
    using namespace isoduo;
    auto created = TestingSession::create();
    check(bool(created), "Create layout test session");
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    auto list = ui.addList(component("places"), {{{"north"}, u"North"}, {{"south"}, u"South"}});
    auto button = ui.addButton(component("save"));
    auto labelConfig = component("places.label");
    labelConfig.target = "places";
    labelConfig.labelKind = LabelKind::name;
    auto label = ui.addLabel(std::move(labelConfig));
    std::u16string placesName = u"Places";
    check(list && button && label && label.get()->connectSource([&] { return placesName; }),
          "Create list, button and dynamic name label");
    FixedTextMeasure measure;
    ScrollState scroll;
    const auto listLayout = layout::component(*list.get());
    const auto buttonLayout = layout::component(*button.get());
    const auto labelLayout = layout::component(*label.get());
    auto first = arrange(layout::column({buttonLayout, labelLayout, listLayout}),
                         ui, webAppearance(), measure, 640, 480, 1, scroll);
    check(bool(first.result), "Arrange initial page");
    auto owner = session.node({"places"});
    auto option = session.node({"places", OptionValue{"north"}});
    check(owner && owner.get()->name == u"Places" && option && option.get()->name == u"North",
          "Resolve list and original option");
    placesName = u"Orte";
    check(bool(list.get()->setItems({{{"south"}, u"South"}, {{"north"}, u"Nord"}})), "Reorder and relabel options");
    auto second = arrange(layout::column({listLayout, labelLayout, buttonLayout}),
                          ui, webAppearance(), measure, 500, 450, 1, scroll);
    check(bool(second.result), "Arrange reordered page");
    auto after = session.node(option.get()->ref);
    auto ownerAfter = session.node(owner.get()->ref);
    check(ownerAfter && ownerAfter.get()->instance == owner.get()->instance &&
          ownerAfter.get()->bounds != owner.get()->bounds && ownerAfter.get()->name == u"Orte",
          "Component ID survives relabeling and a changed layout");
    check(after && after.get()->instance == option.get()->instance && after.get()->name == u"Nord",
          "Option owner and value survive relabeling and layout");
    auto options = session.findAll(Role::listItem);
    check(options && options.get()->size() == 2 &&
          options.get()->front().ref == NodeRef{"places", OptionValue{"south"}} &&
          options.get()->back().ref == option.get()->ref, "Option results follow current semantic order");
}

}

int main() {
    semanticQueries();
    semanticActionAdmission();
    semanticMenuReplacement();
    semanticMenuRefreshInterrupted(true);
    semanticMenuRefreshInterrupted(false);
    nestedMenuOpenSupersedesRefresh();
    semanticIdentityAcrossLayout();
}
