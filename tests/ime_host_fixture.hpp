#pragma once
// A HostSession with two text fields, for input method tests that follow an edit into the framework. The test connects
// its Linux input method class to `updateInputMethod` and hands what that class delivered to `editIme` with drain().
#include "check.hpp"
#include "core_internal.hpp"
#include "fake_measure.hpp"
#include "fake_window.hpp"
#include "isoduo/appearance.hpp"
#include <memory>
#include <vector>

namespace test {
struct ImeHostWorld {
    // A fake window whose input method calls go to the test's input method.
    struct Window final : FakeWindow {
        std::function<void(const std::optional<isoduo::detail::ImeState>&, bool)> inputMethod;
        void updateIme(const std::optional<isoduo::detail::ImeState>& state, bool externalChange) override {
            FakeWindow::updateIme(state, externalChange);
            if (inputMethod) inputMethod(state, externalChange);
        }
    };
    std::unique_ptr<isoduo::Ui> uiOwner = createUi();
    isoduo::Ui& ui = *uiOwner;
    isoduo::detail::HostClaim claim{ui};
    FakeMeasure measure;
    Window window;
    isoduo::ScrollState scroll;
    std::function<isoduo::layout::Node()> page;
    isoduo::detail::HostSession session{window, claim, ui, isoduo::webAppearance(), measure, [this] { return page(); },
                                        scroll};
    isoduo::TextFieldHandle first = addField("first", u"ab"), second = addField("second", u"");

    ImeHostWorld() {
        page = [this] {
            return isoduo::layout::column({isoduo::layout::component(first), isoduo::layout::component(second)}, 0, 0);
        };
        // As the desktop does: the application's focus() commits the residual composition into the field it leaves.
        claim.state().beforeFocus([this] { session.finishComposition(); });
        session.arrange();
    }
    void sync(bool externalChange = true) {
        if (session.layoutNeeded()) session.arrange();
        session.syncIme(true, externalChange);
    }
    // The application focuses a field and the host follows it with the input method.
    void focusEnd(isoduo::TextFieldHandle& field) {
        check(bool(field.focus()) && bool(claim.state().keyDown({isoduo::Key::end})), "Focus the end of the field");
        sync();
    }
    // What the desktop does with the events an input method class queued.
    void drain(std::vector<isoduo::detail::ImeEdit> edits) {
        for (auto& edit : edits) {
            session.editIme(std::move(edit));
            sync(false);
        }
    }
    std::u16string text(std::string_view id) { return claim.state().editSnapshot(id)->text; }
    std::u16string preedit(std::string_view id) { return claim.state().editSnapshot(id)->preedit; }

private:
    isoduo::TextFieldHandle addField(const char* id, std::u16string value) {
        auto model = std::make_shared<std::u16string>(value);
        auto field = requireValue(ui.addTextField({.id = id, .label = u"Name", .value = std::move(value)}));
        check(bool(field.connectSource({[model] { return *model; }, ignoreNotifications})) &&
              bool(field.connectConfirmed([](const isoduo::Change<isoduo::TextFieldHandle>&) { return isoduo::Result{}; })),
              "Connect the field");
        return field;
    }
};
}
