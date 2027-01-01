#include "check.hpp"
#include "core_internal.hpp"
#include "renderer_failure_checks.hpp"
#include "test_probe.hpp"
#include "isoduo/appearance.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace isoduo;
namespace {
int checks=0;
void check(bool condition,const char* name){++checks;if(!condition)throw std::runtime_error(name);}
void coreBehavior(){
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto name = ui.addTextField({.id = "name", .value = u"\u7e41\u9ad4\u4e2d\u6587"}).value.value();
    auto locked = ui.addTextField({.id = "locked", .value = u"keep", .readOnly = true}).value.value();
    auto run = ui.addButton({.id = "run"}).value.value();
    (void)ui.addButton({.id = "cancel", .page = "dialog"}).value.value();
    name.connectSource({[] { return std::u16string(u"\u7e41\u9ad4\u4e2d\u6587"); }, [](std::function<void()>) { return [] {}; }});
    name.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    locked.connectSource({[] { return std::u16string(u"keep"); }, [](std::function<void()>) { return [] {}; }});
    locked.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    int calls=0;run.bind([&]{++calls;return Result{};});
    check(detail::access(ui).setValue("absent",u"x").status==Status::notFound,"Unknown ID must fail");
    check(locked.setValue(u"x").status==Status::readOnly,"Read-only write must fail");
    check(name.setValue(u"line\nbreak").status==Status::invalidValue,"Multiline must fail");
    check(name.setValue(std::u16string(1,0xd800)).status==Status::invalidValue,"Malformed UTF16 must fail");
    check(name.setValue(std::u16string(4097,u'x')).status==Status::invalidValue,"Oversize text must fail");
    check(test::requireValue(name.describe()).value==u"繁體中文","Rejected writes must preserve value");
    auto& host = detail::access(ui);
    const auto identity = host.layoutIdentity(*host.find("name"));
    check(bool(name.focus()) && bool(name.select(1, 3)), "Select the composition range");
    check(bool(host.compositionUpdate(u"\u6e2c", 1)), "Preedit update succeeds");
    auto session = host.editSnapshot("name");
    check(test::requireValue(session->visible())==u"繁測文"&&session->text==u"繁體中文","Preedit must not replace committed text");
    check(name.setValue(u"x").status==Status::busy,"Semantic write must not interrupt composition");
    check(bool(host.compositionCancel()), "Cancel the preedit through the host");
    session = host.editSnapshot("name");
    check(session->text==u"繁體中文"&&session->selection.anchor==1&&session->selection.caret==3,"Cancel must retain committed text and selection");
    detail::access(ui).modal(true);
    check(run.invoke().status==Status::blockedByModal&&calls==0,"Modal must block commands");
    check(name.setValue(u"x").status==Status::blockedByModal,"Modal must block writes");
    detail::access(ui).modal(false);detail::access(ui).enable("run",false);
    check(detail::access(ui).invoke("cancel").status==Status::hidden,"Hidden dialog actions must not execute");
    check(run.invoke().status==Status::disabled,"Disabled command must fail");
    detail::access(ui).enable("run",true);check(bool(run.invoke())&&calls==1,"Enabled command executes once");
    Status background=Status::ok;
    std::thread worker([&]{background=name.setValue(u"wrong").status;});worker.join();
    session = host.editSnapshot("name");
    check(background==Status::wrongThread&&session->text==u"繁體中文","Wrong-thread mutation must fail before touching state");
    check(bool(name.setValue(u"A\U00020000B")),"Valid surrogate pair must succeed");
    EditSession standalone = host.editSnapshot("name").value();
    standalone.select(2, 2);
    check(standalone.selection.caret == 1, "Selection cannot split surrogate pair");
    check(name.select(2, 2).status == Status::invalidValue, "A field rejects a split surrogate pair");
    check(host.layoutRecord(identity) != nullptr, "Text field instance identity must survive value changes");
    ui.onChange([&]{check(name.setValue(u"recursive").status==Status::busy,"Reentrant change must be rejected");});
    check(bool(name.setValue(u"new")),"Normal callback must finish");
    run.bind([&]{return run.invoke();});
    check(run.invoke().status==Status::busy&&!detail::access(ui).stopped(),"Recursive commands must be rejected without stopping UI");
    run.bind([]() -> Result { throw std::runtime_error("extension"); });
    check(run.invoke().status==Status::failed&&detail::access(ui).stopped(),"Throwing extension stops the affected UI");
    check(name.setValue(u"unsafe").status==Status::failed,"Stopped UI rejects new work");
    auto badOwner = test::createUi(); auto& bad = *badOwner; bad.addButton({.id="x"}); bool duplicate = bad.addButton({.id="x"}).status == Status::invalidValue;
    check(duplicate,"Duplicate IDs must be rejected");
}
// #145 rules 4 and 15, acceptance case 3-1.
void publicOperationStopsOnInternalError() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto button = ui.addButton({.id = "run"}).value.value();
    detail::TestProbe::injectFault(detail::access(ui), detail::FaultPoint::buttonBind,
                                   [] { throw std::runtime_error("injected button bind failure"); });
    check(button.bind({}).status == Status::invalidValue && !ui.stopReason(),
          "A rejected bind must not reach the armed fault");
    check(button.bind([] { return Result{}; }).status == Status::failed,
          "Button bind must return failed when its internal operation throws");
    const auto& stop = ui.stopReason();
    check(stop && stop->kind == StopReasonKind::internalError && !stop->where.empty()
              && stop->message == "injected button bind failure",
          "The UI must record the internal error");
    check(button.invoke().status == Status::failed && button.describe().status == Status::failed
              && ui.addLabel({.id = "late"}).status == Status::failed
              && ui.onChange([] {}).status == Status::failed
              && ui.semantics().get({"run"}).status == Status::failed,
          "A stopped UI must reject subsequent public operations");
    auto otherOwner = test::createUi(); auto& other = *otherOwner;
    check(bool(other.addButton({.id = "run"})), "Another UI can still accept work");
}
void applicationEntryDuringBorrowStopsUi() {
    using Policy = detail::TestProbe::CallbackPolicy;
    using Site = detail::TestProbe::BorrowSite;
    int entriesWithEmptySite = 0;
    int entriesWithNestedEmptySite = 0;
    for (auto policy : {Policy::contain, Policy::stop, Policy::stopAndRethrow}) {
        for (auto site : {Site::named, Site::empty, Site::nestedEmpty}) {
            auto owner = test::createUi();
            auto button = test::requireValue(owner->addButton({.id = "run"}));
            auto& state = detail::access(*owner);
            int entries = 0;
            const auto result = detail::TestProbe::callDuringBorrow(state, policy, entries, site);
            if (entries != 0 && site != Site::named) {
                (site == Site::empty ? entriesWithEmptySite : entriesWithNestedEmptySite) += entries;
                continue;
            }
            check(entries == 0, "An active component borrow must block application entry");
            check(result.status == Status::failed, "An attempted application call under a borrow must fail");
            const auto reason = owner->stopReason();
            check(reason && reason->kind == StopReasonKind::internalError,
                  "Borrow violations must stop the UI as framework-internal errors");
#ifndef NDEBUG
            const auto label = site == Site::named ? "TestProbe::callDuringBorrow" : "unnamed component borrow";
            check(reason->where.ends_with(label),
                  "Debug stop reason must identify the active borrow");
#endif
            check(button.invoke().status == Status::failed && owner->stopReason() == reason,
                  "Subsequent work must keep the first stop reason");
        }
    }
    const auto emptySiteEntries = "Application entries under empty borrow sites: direct=" + std::to_string(entriesWithEmptySite) +
                                  ", nested=" + std::to_string(entriesWithNestedEmptySite);
    check(entriesWithEmptySite == 0 && entriesWithNestedEmptySite == 0, emptySiteEntries.c_str());
    auto other = test::createUi();
    auto button = test::requireValue(other->addButton({.id = "run"}));
    int entries = 0;
    check(bool(button.bind([&] { ++entries; return Result{}; })) && bool(button.invoke()) && entries == 1,
          "Borrow failure must leave another environment usable");
}
void rendererFailureAdmission() {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto name = ui.addTextField({.id="name", .value=u"draft"}).value.value();
    name.connectSource({[] { return std::u16string(u"draft"); }, [](std::function<void()>) { return [] {}; }});
    name.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; });
    check(bool(detail::access(ui).focus("name")), "Initial focus succeeds");
    detail::access(ui).rendererFailed(true);
    check(rendererFailurePreservesDraft(name,u"draft"), "Failure rejects edits and preserves readable draft");
    check(detail::access(ui).setValue("missing", u"x").status == Status::notFound, "Missing ID precedes failure");
    check(detail::access(ui).keyDown({.key=Key::tab}).status == Status::rendererFailed, "Failure rejects focus traversal");
    check(name.enable(false).status == Status::rendererFailed, "Failure rejects disabling focused component");
    check(name.resetToSource().status == Status::rendererFailed, "Failure rejects resetting draft");
    check(detail::access(ui).focused() == "name", "Failure freezes focus");
    check(ui.addButton({.id="new"}).status == Status::rendererFailed, "Failure rejects adding components");
    Status background=Status::ok;
    std::thread worker([&] { background=name.setValue(u"x").status; }); worker.join();
    check(background == Status::wrongThread, "Wrong thread precedes renderer failure");
    check(rendererFailureOmitsInteractiveVerbs(test::requireValue(name.describe())), "Failure omits focus, editing and selection verbs");
    auto settings = ui.presentation(); settings.textSize = 28; settings.variant = ThemeVariant::dark(); settings.density = Density::compact;
    check(bool(ui.setPresentation(settings)) && ui.presentation() == settings, "PS10 presentation accepted while failed");
    auto invalid = settings; invalid.textSize = 29;
    check(ui.setPresentation(invalid).status == Status::invalidValue && ui.presentation() == settings, "PS10 invalid presentation stays atomic");
    Status otherThread = Status::ok;
    std::thread presentationWorker([&] { otherThread = ui.setPresentation(settings).status; }); presentationWorker.join();
    check(otherThread == Status::wrongThread, "PS10 presentation remains UI-thread only");
    detail::access(ui).rendererFailed(false);
    check(bool(name.setValue(u"recovered")), "Recovery permits edits");
}
void appearances(){
    auto& a=webAppearance();auto& b=materialAppearance();
    for(int size:{16,18,24,26,39}){
        TextFieldHeights heights{size + 8, 0, 0, size + 4};
        auto web=test::requireValue(a.arrangeTextField(500,heights,1.f)),material=test::requireValue(b.arrangeTextField(500,heights,1.f));
        check(web.label.y<web.surface.y,"Web label is outside the field surface");
        check(material.label.y>material.surface.y&&material.underline,"Material label is inside filled field");
        for(auto parts:{web,material}){
            check(parts.editor.x>=parts.surface.x&&parts.editor.x+parts.editor.w<=parts.surface.x+parts.surface.w,"Editor stays in surface horizontally");
            check(parts.editor.y+parts.editor.h<=parts.surface.y+parts.surface.h,"Editor stays in surface vertically");
        }
    }
}
}
int main(int argc, char** argv){
    try {
        if (argc == 2 && std::string_view(argv[1]) == "3-1") {
            publicOperationStopsOnInternalError();
            std::cout << "PASS " << checks << " checks: case 3-1\n";
            return 0;
        }
        coreBehavior(); publicOperationStopsOnInternalError(); applicationEntryDuringBorrowStopsUi();
        rendererFailureAdmission(); appearances();
        std::cout << "PASS " << checks << " checks: core admission and appearance geometry\n"; return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << '\n'; return 1;
    }
}
