#include <gtest/gtest.h>
// Input method and renderer recovery as every desktop host gets them: a HostSession on a fake window. The real-window
// tests keep only the translation of native messages into these calls; the real input method sessions in
// tests/host_verify.cpp (--ime, --dpi) still drive the same scenarios through the platform.
#include "check.hpp"
#include "core_internal.hpp"
#include "fake_measure.hpp"
#include "fake_renderer_failure.hpp"
#include "fake_window.hpp"
#include "isoduo/appearance.hpp"
#include <algorithm>
#include <memory>

using namespace isoduo;
using test::check;
using test::failRenderer;
using detail::PointerAction;

namespace {
// A HostSession on a fake window; each case supplies its page.
struct World {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    detail::HostClaim claim{ui};
    test::FakeMeasure measure;
    test::FakeWindow window;
    ScrollState scroll;
    std::function<layout::Node()> page;
    detail::HostSession session{window, claim, ui, webAppearance(), measure, [this] { return page(); }, scroll};

    // The layout and input method sync a host does after each event.
    void sync(bool externalChange = true) {
        if (session.layoutNeeded()) session.arrange();
        session.syncIme(true, externalChange);
    }
    // A press and release of the left button at a point, then what the host does after them.
    void click(int x, int y) {
        for (const auto action : {PointerAction::press, PointerAction::release}) {
            session.pointer({action, x, y});
            sync();
        }
    }
    // Uncommitted text from the input method for its current target.
    void compose(std::u16string text) {
        check(window.ime.has_value(), "The input method has a target to compose into");
        const auto cursor = static_cast<unsigned>(text.size());
        session.editIme({.target = window.ime ? window.ime->target : 0, .preedit = std::move(text), .cursor = cursor,
                         .replacePreedit = true});
        sync(false);
    }
    EditSession edit(std::string_view id) { return claim.state().editSnapshot(id).value(); }
};

// A text field that keeps its edits and counts what it would write.
struct Field {
    TextFieldHandle handle;
    std::shared_ptr<int> writes = std::make_shared<int>(0);
};
Field addField(World& world, ComponentConfig config) {
    auto model = std::make_shared<std::u16string>(config.value);
    Field field{test::requireValue(world.ui.addTextField(std::move(config)))};
    check(bool(field.handle.connectSource({[model] { return *model; }, test::ignoreNotifications})) &&
          bool(field.handle.connectConfirmed([writes = field.writes](const Change<TextFieldHandle>&) {
              ++*writes;
              return Result{};
          })), "Connect the field");
    return field;
}
void focusAtEnd(World& world, const TextFieldHandle& field) {
    check(bool(field.focus()) && bool(world.claim.state().keyDown({Key::end})), "Focus the field's end");
    world.sync();
}
bool offers(const TextFieldHandle& field, Verb verb) {
    const auto verbs = test::requireValue(field.describe()).verbs;
    return std::find(verbs.begin(), verbs.end(), verb) != verbs.end();
}
// The commit is one history step: undoing once gets back `before` and leaves nothing to undo.
bool committedOnce(World& world, const Field& field, std::string_view id, std::u16string_view before) {
    const bool undone = bool(field.handle.undo()) && world.edit(id).text == before && !offers(field.handle, Verb::undo);
    return undone && bool(field.handle.redo()) && *field.writes == 0;
}
const Placement& placed(const World& world, const TextFieldHandle& field) {
    const auto* item = world.session.frame().find(field);
    check(item != nullptr, "The field is placed");
    static const Placement none;
    return item ? *item : none;
}

// A field the page does not lay out gets no input-method target.
void fieldThePageDoesNotLayOutGetsNoTarget() {
    World world;
    const auto shown = addField(world, {.id = "placed", .label = u"Name"});
    const auto hidden = addField(world, {.id = "unplaced", .label = u"Name"});
    world.page = [&] { return layout::column({layout::component(shown.handle)}, 12, 12); };
    world.session.arrange();
    focusAtEnd(world, shown.handle);
    const auto first = world.window.ime ? world.window.ime->target : 0;
    check(first != 0, "The placed field is the target");

    check(bool(hidden.handle.focus()) && bool(world.claim.state().compositionUpdate(u"x", 1)),
          "Compose in the field the page leaves out");
    world.sync();
    check(!world.window.ime, "A field that is not laid out gets no input method");
    check(!world.edit("unplaced").composing && world.edit("unplaced").text.empty(), "And keeps no composition");

    check(bool(shown.handle.focus()), "Focus the placed field again");
    world.sync();
    check(world.window.ime && world.window.ime->target != first, "It becomes a new target");
}

// Core-seam twin of E01-cancel: the native cancel arrives as an empty preedit.
void emptyPreeditCancelsAndKeepsTheHistory() {
    World world;
    const auto name = addField(world, {.id = "name", .label = u"Name", .value = u"ab"});
    world.page = [&] { return layout::component(name.handle); };
    world.session.arrange();
    focusAtEnd(world, name.handle);
    check(bool(world.claim.state().textInput(u"c")) && bool(name.handle.undo()), "Leave an edit to redo");
    world.sync();
    world.compose(u"ni");
    check(world.session.composing(), "The input method composes");

    world.session.editIme({.target = world.window.ime->target, .replacePreedit = true});
    world.sync(false);
    check(!world.session.composing() && world.edit("name").text == u"ab", "The preedit is discarded");
    check(offers(name.handle, Verb::redo), "The redo position survives a canceled composition");
}

// Core-seam twin of E01-pointer.
void pressOnAnotherFieldCommitsOnceThenMovesFocus() {
    World world;
    const auto name = addField(world, {.id = "name", .label = u"Name", .value = u"ab"});
    const auto other = addField(world, {.id = "other", .label = u"Other"});
    world.page = [&] { return layout::column({layout::component(name.handle), layout::component(other.handle)}, 0, 0); };
    world.session.arrange();
    focusAtEnd(world, name.handle);
    world.compose(u"ni");

    const auto text = placed(world, other.handle).view.text;
    world.click(text.x + 2, text.y + text.h / 2);
    check(!world.session.composing() && world.edit("name").text == u"abni", "The press commits the preedit");
    check(world.claim.state().focused() == "other" && world.edit("other").text.empty(), "Then focus moves, with no text");
    check(world.window.ime && world.window.ime->text.empty(), "The pressed field is the next target");
    check(committedOnce(world, name, "name", u"ab"), "The commit is one edit and writes nothing");
}

// Core-seam twin of E01-pointer-same-field.
void pressInTheComposingFieldCommitsOnceThenPlacesTheCaret() {
    World world;
    const auto name = addField(world, {.id = "name", .label = u"Name", .value = u"ab"});
    world.page = [&] { return layout::component(name.handle); };
    world.session.arrange();
    focusAtEnd(world, name.handle);
    world.compose(u"ni");

    const auto text = placed(world, name.handle).view.text;
    world.click(text.x, text.y + text.h / 2);
    check(!world.session.composing() && world.edit("name").text == u"abni", "The press commits the preedit");
    check(world.claim.state().focused() == "name" && world.edit("name").selection.caret == 0 &&
          world.edit("name").selection.anchor == 0, "Then it places the caret where it pressed");
    check(committedOnce(world, name, "name", u"ab"), "The commit is one edit and writes nothing");
}

// Core-seam twin of E01-page-switch.
void pressOnATabCommitsOnceThenSwitchesPage() {
    World world;
    const auto name = addField(world, {.id = "name", .label = u"Name", .value = u"ab"});
    auto button = test::requireValue(world.ui.addButton({.id = "second", .label = u"Second"}));
    auto tabs = test::requireValue(world.ui.addTabs({.id = "tabs"}, {{{"one"}, u"One", true, {name.handle}},
                                                                    {{"two"}, u"Two", true, {button}}}));
    world.page = [&] {
        return layout::column({layout::component(tabs), layout::component(name.handle), layout::component(button)}, 0, 0);
    };
    world.session.arrange();
    focusAtEnd(world, name.handle);
    world.compose(u"ni");

    const auto* strip = world.session.frame().find(tabs);
    check(strip && strip->options.size() == 2, "Both tabs are placed");
    const auto second = strip && strip->options.size() == 2 ? strip->options[1] : Rect{};
    world.click(second.x + second.w / 2, second.y + second.h / 2);
    check(test::requireValue(tabs.active()) == OptionValue{"two"} && test::requireValue(tabs.describe()).focused,
          "The click switches the page and focuses the tabs");
    check(!world.session.composing() && world.edit("name").text == u"abni", "The preedit is committed first");
    check(!world.window.ime, "The tabs are no input method target");
    check(bool(tabs.activate({"one"})), "Return to the field's page");
    world.sync();
    check(committedOnce(world, name, "name", u"ab"), "The commit is one edit and writes nothing");
}

// The commit a press asks for writes the field at once, which is application code (#311): when that code closes the
// host, the press ends there, for a left or a right button alike.
void commitThatClosesTheHostEndsThePress() {
    for (const auto action : {PointerAction::press, PointerAction::rightPress}) {
        World world;
        bool close = false;
        auto name = test::requireValue(world.ui.addTextField({.id = "name", .label = u"Name", .value = u"ab"}));
        auto model = std::make_shared<std::u16string>(u"ab");
        check(bool(name.connectSource({[model] { return *model; }, test::ignoreNotifications})) &&
              bool(name.connectImmediate([&, model](const Change<TextFieldHandle>& change) {
                  *model = change.value;
                  if (std::exchange(close, false)) world.claim.release();
                  return Result{};
              })), "Connect the field");
        world.page = [&] { return layout::component(name); };
        world.session.arrange();
        focusAtEnd(world, name);
        world.compose(u"ni");
        check(world.session.composing(), "The input method composes");

        close = true;
        const auto text = placed(world, name).view.text;
        // No sync after the press: the session has nothing to ask of a host that is gone.
        world.session.pointer({action, text.x, text.y + text.h / 2});
        check(!close && world.claim.status() == Status::busy, "The commit closed the host");
    }
}

// Core-seam twin of D01-composition and ML06: the input method's window follows the composing caret.
void composingTargetFollowsItsCaret() {
    World world;
    const auto note = addField(world, {.id = "note", .label = u"Note", .value = u"one\ntwo", .multiline = true,
                                       .visibleLines = 3});
    auto filler = test::requireValue(world.ui.addLabel({.id = "filler", .value = u"1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12"}));
    world.page = [&] {
        return layout::scroll(layout::column({layout::component(note.handle), layout::component(filler)}, 0, 0));
    };
    world.window.client.height = 160;
    world.session.arrange();
    check(bool(note.handle.focus()) && bool(note.handle.select(0, 0)), "Focus the first line");
    world.sync();
    const auto top = world.window.ime->caret;
    focusAtEnd(world, note.handle);
    check(bool(world.claim.state().keyDown({Key::end, false, true, false, 0})), "Move to the end of the text");
    world.sync();
    const auto target = world.window.ime->target;
    world.compose(u"ni");
    const auto composing = world.window.ime->caret;
    check(composing.y > top.y, "The caret is reported on its own line, not at the field's top");

    // A wheel step over the page, below the field.
    world.session.wheel({.x = 100, .y = placed(world, note.handle).bounds.h + 4, .amount = -48});
    world.sync(false);
    check(world.window.ime && world.window.ime->caret.y == composing.y - 48, "Scrolling carries the caret along");

    const auto before = world.window.ime->caret;
    world.window.client = {1200, 320, 2.f};
    world.sync(false);
    check(world.window.ime && world.window.ime->caret.h > before.h && world.window.ime->caret.x > before.x,
          "A new scale reports the caret in the new pixels");
    check(world.session.composing() && world.window.ime->target == target, "Neither one restarts the composition");
}

// A page with a button whose tooltip waits `delay` ms, and a dropdown.
struct Overlays {
    World world;
    ButtonHandle button = test::requireValue(world.ui.addButton({.id = "button", .label = u"Go"}));
    TooltipHandle tip = test::requireValue(world.ui.addTooltip("button.tip", button, u"Help", 1000));
    DropdownHandle dropdown = test::requireValue(
        world.ui.addDropdown({.id = "dropdown", .label = u"Font"}, {{{"0"}, u"Zero"}, {{"1"}, u"One"}}));

    Overlays() {
        check(bool(dropdown.connectSource({[] { return std::optional<OptionValue>{}; }, test::ignoreNotifications})) &&
              bool(dropdown.connectImmediate([](const Change<DropdownHandle>&) { return Result{}; })),
              "Connect the dropdown");
        world.page = [this] { return layout::column({layout::component(button), layout::component(dropdown)}, 0, 0); };
        world.session.startClocks();
        world.claim.state().windowActive(true);
        world.claim.state().setSystemKeyboardCues(true); // a focus tooltip needs the focus indicator
        world.session.arrange();
    }
    void advance(int ms) {
        world.window.time += std::chrono::milliseconds(ms);
        world.session.runDueTimers();
    }
    bool tipVisible() const { return test::requireValue(tip.visible()); }
};

// Core-seam twin of the shown tooltip and open dropdown in tests/renderer_failure.cpp.
void rendererFailureKeepsOpenOverlays() {
    Overlays page;
    check(bool(page.button.focus()), "Focus the tooltip's source");
    page.advance(1000);
    check(page.tipVisible(), "The tooltip is shown before the failure");
    failRenderer(page.world.claim, page.world.session);
    page.advance(10000);
    check(page.tipVisible(), "The tooltip stays with the frozen frame");
    auto presentation = page.world.ui.presentation();
    presentation.textSize = 28;
    check(bool(page.world.ui.setPresentation(presentation)), "Change the presentation during the failure");
    page.world.session.arrange();
    check(page.tipVisible(), "Laying the page out again keeps it");

    Overlays open;
    check(bool(open.dropdown.open()), "Open the dropdown");
    open.world.session.arrange();
    failRenderer(open.world.claim, open.world.session);
    check(test::requireValue(open.dropdown.describe()).expanded, "The open dropdown stays with the frozen frame");
}

void rendererFailureFreezesAPendingTooltipDelay() {
    Overlays page;
    check(bool(page.button.focus()), "Focus the tooltip's source");
    page.advance(400);
    failRenderer(page.world.claim, page.world.session);
    page.advance(5000);
    check(!page.tipVisible() && !page.world.session.nextDeadline(false), "Nothing is scheduled while failed");
    page.world.claim.state().rendererFailed(false); // rebuilt
    const auto next = page.world.session.nextDeadline(false);
    check(next && *next - page.world.window.time == std::chrono::milliseconds(600),
          "The rebuilt renderer resumes the remaining delay");
    page.advance(599);
    check(!page.tipVisible(), "The tooltip is still waiting");
    page.advance(1);
    check(page.tipVisible(), "It appears after the remaining delay");
}

// A text field and a "Dark" checkbox that writes the presentation, the way the settings page does.
struct PresentationPage {
    World world;
    Field field = addField(world, {.id = "name", .label = u"Name", .value = u"Station W"});
    CheckboxHandle dark = test::requireValue(world.ui.addCheckbox({.id = "dark", .label = u"Dark"}));
    PresentationPage() {
        check(bool(dark.connectSource({[this] { return world.ui.presentation().variant == ThemeVariant::dark(); },
                                       test::ignoreNotifications})) &&
              bool(dark.connectImmediate([this](const Change<CheckboxHandle>& change) {
                  auto settings = world.ui.presentation();
                  settings.variant = change.value ? ThemeVariant::dark() : ThemeVariant::light();
                  return world.ui.setPresentation(settings);
              })), "Connect the checkbox");
        world.page = [this] { return layout::column({layout::component(field.handle), layout::component(dark)}, 0, 0); };
        world.session.arrange();
    }
    const Placement& placedField() { return *world.session.frame().find(field.handle); }
};

// A presentation chosen while the renderer is down is kept as it is given, and the first layout after the rebuild
// uses it. The real window keeps the check that the rebuilt renderer draws it (tests/renderer_failure.cpp, --ps10).
void presentationDuringARendererFailureIsKeptAndUsedAfterTheRebuild() {
    PresentationPage page;
    failRenderer(page.world.claim, page.world.session);
    auto settings = page.world.ui.presentation();
    settings.textSize = 28;
    settings.variant = ThemeVariant::dark();
    settings.density = Density::compact;
    check(bool(page.world.ui.setPresentation(settings)) && page.world.ui.presentation() == settings,
          "The failed renderer still accepts the presentation");
    auto invalid = settings;
    invalid.textSize = 29;
    check(page.world.ui.setPresentation(invalid).status == Status::invalidValue && page.world.ui.presentation() == settings,
          "An invalid presentation changes nothing");
    check(page.dark.toggle().status == Status::rendererFailed && page.world.ui.presentation() == settings,
          "The checkbox that writes the presentation is refused");

    page.world.claim.state().rendererFailed(false); // rebuilt
    page.world.session.arrange();
    PresentationPage reference;
    check(bool(reference.world.ui.setPresentation(settings)), "The reference takes the same presentation");
    reference.world.session.arrange();
    const auto& frame = page.placedField();
    const auto& expected = reference.placedField();
    check(frame.textSize == 28 && frame.bounds.w == expected.bounds.w && frame.bounds.h == expected.bounds.h &&
          frame.textField.editor == expected.textField.editor && frame.run.width == expected.run.width,
          "The first layout after the rebuild matches a page that had the presentation from the start");
    check(frame.bounds.h != PresentationPage().placedField().bounds.h,
          "That layout differs from the default presentation");
}
}

// Legacy case: field_the_page_does_not_lay_out_gets_no_target
TEST(HostSessionImeRecovery, fieldThePageDoesNotLayOutGetsNoTarget) {
    fieldThePageDoesNotLayOutGetsNoTarget();
}

// Legacy case: empty_preedit_cancels_and_keeps_the_history
TEST(HostSessionImeRecovery, emptyPreeditCancelsAndKeepsTheHistory) {
    emptyPreeditCancelsAndKeepsTheHistory();
}

// Legacy case: press_on_another_field_commits_once_then_moves_focus
TEST(HostSessionImeRecovery, pressOnAnotherFieldCommitsOnceThenMovesFocus) {
    pressOnAnotherFieldCommitsOnceThenMovesFocus();
}

// Legacy case: press_in_the_composing_field_commits_once_then_places_the_caret
TEST(HostSessionImeRecovery, pressInTheComposingFieldCommitsOnceThenPlacesTheCaret) {
    pressInTheComposingFieldCommitsOnceThenPlacesTheCaret();
}

// Legacy case: press_on_a_tab_commits_once_then_switches_page
TEST(HostSessionImeRecovery, pressOnATabCommitsOnceThenSwitchesPage) {
    pressOnATabCommitsOnceThenSwitchesPage();
}

// Legacy case: commit_that_closes_the_host_ends_the_press
TEST(HostSessionImeRecovery, commitThatClosesTheHostEndsThePress) {
    commitThatClosesTheHostEndsThePress();
}

// Legacy case: composing_target_follows_its_caret
TEST(HostSessionImeRecovery, composingTargetFollowsItsCaret) {
    composingTargetFollowsItsCaret();
}

// Legacy case: renderer_failure_keeps_open_overlays
TEST(HostSessionImeRecovery, rendererFailureKeepsOpenOverlays) {
    rendererFailureKeepsOpenOverlays();
}

// Legacy case: renderer_failure_freezes_a_pending_tooltip_delay
TEST(HostSessionImeRecovery, rendererFailureFreezesAPendingTooltipDelay) {
    rendererFailureFreezesAPendingTooltipDelay();
}

// Legacy case: presentation_during_a_renderer_failure_is_kept_and_used_after_the_rebuild
TEST(HostSessionImeRecovery, presentationDuringARendererFailureIsKeptAndUsedAfterTheRebuild) {
    presentationDuringARendererFailureIsKeptAndUsedAfterTheRebuild();
}
