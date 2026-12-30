#include "list_page.hpp"
#include "core_internal.hpp"
#include "check.hpp"
#include <gtest/gtest.h>
#include <memory>
using namespace isoduo;
using test::check;

void duplicateNamesSurviveSorting() {
    listPage::Page page;
    check(bool(page.handles.list.select({"T006"})), "Select T006");
    check(bool(page.handles.sort.invoke()), "Reverse the order");
    check(page.selection() == OptionValue{"T006"}, "The second shared-name identity survives sorting");
    check(page.handles.sort.invoke() && page.selection() == OptionValue{"T006"}, "Restoring order keeps identity");
}
void deletionRecoversCursorThenReentryStartsAtFirst() {
    listPage::Page page; auto& list = page.handles.list;
    list.focus(); list.select({"T003"});
    check(bool(page.handles.erase.invoke()), "Delete the selected item");
    check(!page.selection() && test::requireValue(list.describe()).candidate == OptionValue{"T004"}, "Deletion clears selection and focuses T004");
    check(page.handles.erase.invoke().status == Status::disabled, "Deleting again is disabled");
    page.handles.search.focus(); list.focus();
    check(!page.selection() && test::requireValue(list.describe()).candidate == OptionValue{"T001"}, "Reentry without selection starts at the first item");
}
void filteringClearsSelectionWithoutRestoringIt() {
    listPage::Page page; auto& list = page.handles.list;
    list.focus(); list.select({"T003"});
    check(bool(page.handles.search.setValue(u"Template 20")), "Filter by name");
    check(!page.selection() && test::requireValue(list.describe()).items.size() == 1 && test::requireValue(list.describe()).items[0].value == OptionValue{"T020"}, "Filtering clears the hidden selection");
    check(bool(page.handles.search.setValue(u"")) && !page.selection(), "Clearing search does not restore it");
}
void sampleResetClearsImmediateSearch() {
    listPage::Page page; auto& search = page.handles.search;
    check(page.searchConnection().owns(search), "Search is attached to the immediate-only connection");
    check(bool(search.setValue(u"20")) && !test::requireValue(search.describe()).sourceConflict, "Search writes through immediately");
    check(bool(page.handles.twenty.invoke()) && test::requireValue(search.describe()).value.empty() &&
          !test::requireValue(search.describe()).sourceConflict && test::requireValue(page.handles.list.describe()).items.size() == 20,
          "Sample reset clears search and restores the list without a conflict");
    check(search.undo().status == Status::emptyHistory, "Sample reset clears the old search edit history");
}

void disablingASelectedRowClearsIt() {
    listPage::Page page; auto& list = page.handles.list;
    list.focus(); list.select({"T008"});
    check(bool(page.handles.disableEight.invoke()), "Disable T008");
    check(!page.selection() && test::requireValue(list.describe()).candidate == OptionValue{"T009"}, "Disabled selection clears and cursor advances");
    check(list.select({"T008"}).status == Status::disabled, "Disabled row cannot be selected");
    list.select({"T007"}); detail::access(page.ui).keyDown({.key = Key::down});
    check(page.selection() == OptionValue{"T009"}, "Down skips disabled T008");
}
void emptySingleAndKeyboardEndpoints() {
    listPage::Page page; auto& list = page.handles.list; auto& host = detail::access(page.ui);
    page.handles.zero.invoke(); list.focus();
    host.keyDown({.key = Key::down}); host.keyDown({.key = Key::space});
    check(test::requireValue(list.describe()).focused && !test::requireValue(list.describe()).candidate && !page.selection(), "Empty list accepts focus and never selects");
    host.keyDown({.key = Key::tab});
    check(!test::requireValue(list.describe()).focused, "Tab exits the empty list");
    page.handles.one.invoke(); list.focus(); host.keyDown({.key = Key::space});
    check(page.selection() == OptionValue{"T001"}, "Space selects the only row");
    page.handles.twenty.invoke(); list.focus(); list.select({"T003"}); host.keyDown({.key = Key::down});
    bool down = page.selection() == OptionValue{"T004"}; host.keyDown({.key = Key::end});
    bool end = page.selection() == OptionValue{"T020"}; host.keyDown({.key = Key::home});
    check(down && end && page.selection() == OptionValue{"T001"}, "Down, End and Home select the expected identities");
}
void filteringUsesOldOrderForCursorRecovery() {
    listPage::Page page; page.handles.hundred.invoke(); auto& list = page.handles.list;
    list.focus(); list.select({"T009"}); page.handles.search.setValue(u"Template 1");
    check(!page.selection() && test::requireValue(list.describe()).candidate == OptionValue{"T010"}, "T010 is the next surviving item after filtering T009");
}
void focusUsesReplacementSelection() {
    auto ui = test::createUi();
    const auto list = test::requireValue(ui->addList({.id = "list", .label = u"List"},
        {{{"a"}, u"Alpha"}, {{"b"}, u"Beta"}, {{"c"}, u"Gamma"}}));
    std::optional<OptionValue> selection{{"b"}};
    int oldReads = 0, newReads = 0, writes = 0;
    bool armed = false, readerSurvived = false;
    check(bool(list.connectSource({[&, token = std::make_shared<int>(0)]() -> std::optional<OptionValue> {
        ++oldReads;
        if (std::exchange(armed, false)) {
            const std::weak_ptr<int> capture = token;
            auto& survived = readerSurvived;
            check(bool(list.connectSource({[&] {
                ++newReads;
                return selection;
            }, test::ignoreNotifications})), "Install replacement from the old reader");
            survived = !capture.expired();
        }
        return OptionValue{"a"};
    }, test::ignoreNotifications})), "Connect the original reader");
    check(bool(list.connectImmediate([&](const Change<ListHandle>& change) {
        ++writes;
        selection = change.value;
        return Result{};
    })), "Connect the writer");
    oldReads = 0;
    armed = true;
    check(bool(list.focus()), "Focus succeeds across reconnection");
    check(readerSurvived, "The displaced reader survives reconnection");
    check(oldReads == 1 && newReads == 1 && writes == 0, "Focus reads only the old source and the replacement's initial value");
    const auto shown = test::requireValue(list.describe());
    check(shown.focused && shown.candidate == OptionValue{"b"}, "Focus candidate follows the replacement selection");
    detail::access(*ui).keyDown({.key = Key::down});
    check(writes == 1 && selection == OptionValue{"c"}, "Down selects the row after the replacement candidate");

    const auto other = test::requireValue(ui->addButton({.id = "other", .label = u"Other"}));
    check(bool(other.focus()), "Move focus away");
    selection = OptionValue{"a"};
    const auto readsBeforeReentry = newReads;
    check(bool(list.focus()) && newReads == readsBeforeReentry + 1 && writes == 1,
          "Reentry reads the stable source once without writing");
    check(test::requireValue(list.describe()).candidate == OptionValue{"a"}, "Stable focus follows the live selection");
}
void focusFallsBackForUnusableReplacementSelection() {
    struct Scenario {
        std::optional<OptionValue> replacement;
        bool hasEnabledItems = true;
    };
    const Scenario scenarios[] = {{std::nullopt}, {OptionValue{"missing"}}, {OptionValue{"disabled"}},
                                  {OptionValue{"first"}, false}};
    for (const auto& scenario : scenarios) {
        auto ui = test::createUi();
        const auto list = test::requireValue(ui->addList({.id = "list", .label = u"List"},
            {{{"disabled"}, u"Disabled", false}, {{"first"}, u"First", scenario.hasEnabledItems},
             {{"old"}, u"Old", scenario.hasEnabledItems}}));
        bool armed = false;
        int reads = 0, writes = 0;
        std::optional<OptionValue> written;
        check(bool(list.connectSource({[&]() -> std::optional<OptionValue> {
            if (std::exchange(armed, false)) {
                check(bool(list.connectSource({[&] {
                    ++reads;
                    return scenario.replacement;
                }, test::ignoreNotifications})), "Install a replacement with no usable selection");
            }
            return OptionValue{"old"};
        }, test::ignoreNotifications})), "Connect the original reader");
        check(bool(list.connectImmediate([&](const Change<ListHandle>& change) {
            ++writes;
            written = change.value;
            return Result{};
        })), "Connect the writer");
        armed = true;
        check(bool(list.focus()) && reads == 1 && writes == 0, "Fallback focus uses only the replacement's initial read");
        const std::optional<OptionValue> expected = scenario.hasEnabledItems ? std::optional{OptionValue{"first"}} : std::nullopt;
        const auto shown = test::requireValue(list.describe());
        check(shown.focused && shown.candidate == expected, "Fallback focus chooses the first enabled row or no candidate");
        detail::access(*ui).keyDown({.key = Key::space});
        check(written == expected && writes == int(scenario.hasEnabledItems), "Space acts only on an enabled fallback candidate");
    }
}

TEST(list_page, L03_duplicate_names_and_sorting) {
    duplicateNamesSurviveSorting();
}

TEST(list_page, L05_R03_R10_deletion_and_reentry) {
    deletionRecoversCursorThenReentryStartsAtFirst();
}

TEST(list_page, L04_filtering_clears_selection) {
    filteringClearsSelectionWithoutRestoringIt();
}

TEST(list_page, Sample_reset_clears_immediate_search) {
    sampleResetClearsImmediateSearch();
}

TEST(list_page, R09_N08_disabling_selected_row) {
    disablingASelectedRowClearsIt();
}

TEST(list_page, L01_L02_empty_single_and_keyboard_endpoints) {
    emptySingleAndKeyboardEndpoints();
}

TEST(list_page, R11_filtering_uses_old_order) {
    filteringUsesOldOrderForCursorRecovery();
}

TEST(list_page, focusUsesReplacementSelection) {
    focusUsesReplacementSelection();
}

TEST(list_page, focusFallsBackForUnusableReplacementSelection) {
    focusFallsBackForUnusableReplacementSelection();
}
