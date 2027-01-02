#include <gtest/gtest.h>
// What the Win32 host makes of native messages (#323). The messages are sent to a window that is never shown or brought
// to the foreground, and the input method is a stand-in behind DesktopHost::compositionSource, so none has to be
// installed or running. The assertions read what the framework received: the field's edit session, the open menu, the
// button's command. The one case about presented frames shows its window without activating it, since Windows paints no
// hidden window.
#include "desktop_host.hpp"
#include "check.hpp"
#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <algorithm>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <utility>

using namespace isoduo;
using test::check;

namespace {
// What the system would answer about the composition of the window's input context.
struct FakeInputMethod {
    std::u16string composing, result;
    unsigned cursor = 0;

    LONG read(DWORD kind, void* buffer, DWORD bytes) const {
        if (kind == GCS_CURSORPOS) return static_cast<LONG>(cursor);
        const auto& value = kind == GCS_COMPSTR ? composing : result;  // the host asks for no other string
        const auto size = static_cast<LONG>(value.size() * sizeof(char16_t));
        if (buffer && size && bytes >= static_cast<DWORD>(size)) std::memcpy(buffer, value.data(), size);
        return size;
    }
};

struct World {
    std::unique_ptr<Ui> uiOwner = test::createUi();
    Ui& ui = *uiOwner;
    ScrollState scroll;
    DesktopConfig config;
    FakeInputMethod input;
    int activations = 0;
    TextFieldHandle name = test::requireValue(ui.addTextField({.id = "name", .label = u"Name", .value = u"ab"}));
    ButtonHandle save = test::requireValue(ui.addButton({.id = "save", .label = u"Save"}));
    std::unique_ptr<detail::DesktopHost> host;

    World() {
        config.platformAccessibilityEnabled = false;
        check(bool(name.connectSource({[] { return std::u16string(u"ab"); }, test::ignoreNotifications})) &&
              bool(name.connectConfirmed([](const Change<TextFieldHandle>&) { return Result{}; })), "Connect the field");
        save.bind([this] { ++activations; return Result{}; });
        host = std::make_unique<detail::DesktopHost>(ui, webAppearance(), [this] {
            return layout::column({layout::component(name), layout::component(save)}, 0, 0);
        }, scroll, config, true, true, nullptr);
        host->compositionSource([this](DWORD kind, void* buffer, DWORD bytes) { return input.read(kind, buffer, bytes); });
        host->paint();
    }
    LRESULT send(UINT message, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(host->window(), message, w, l); }
    EditSession session() {
        const auto value = detail::access(ui).editSnapshot("name");
        check(value.has_value(), "The field has an edit session");
        return *value;
    }
    // The field takes the focus and the host follows it with the input method, as it does before a user types.
    void focusName() {
        check(bool(name.focus()) && bool(detail::access(ui).keyDown({Key::end})), "Focus the end of the field");
        host->pump();
    }
    void compose(std::u16string text, unsigned cursor) {
        input.composing = std::move(text);
        input.result.clear();
        input.cursor = cursor;
        send(WM_IME_COMPOSITION, 0, GCS_COMPSTR | GCS_CURSORPOS);
    }
    // The composition starts and holds "ni" in Bopomofo.
    void startComposing() {
        focusName();
        send(WM_IME_STARTCOMPOSITION);
        compose(u"ㄋㄧ", 2);
        check(session().composing, "The field composes");
    }
    POINT centerOf(const Id& id) {
        const auto* placed = detail::findPlacement(host->frame(), id);
        check(placed != nullptr, "The component is placed");
        return {placed->bounds.x + placed->bounds.w / 2, placed->bounds.y + placed->bounds.h / 2};
    }
    bool logged(std::wstring_view event) {
        const auto& log = host->imeLog();
        return std::any_of(log.begin(), log.end(), [&](const std::wstring& line) { return line.starts_with(event); });
    }
};

void compositionStartsAndUpdates() {
    World world;
    world.focusName();
    world.send(WM_IME_STARTCOMPOSITION);
    world.compose(u"ㄋ", 1);
    check(world.session().composing && world.session().preedit == u"ㄋ", "The first composition reaches the field");
    world.compose(u"ㄋㄧ", 1);
    check(world.session().preedit == u"ㄋㄧ" && world.session().preeditCaret == 1,
          "An update replaces the composition and places the caret where the input method has it");
    check(world.session().text == u"ab", "Composing changes no committed text");
}

void compositionCommits() {
    World world;
    world.startComposing();
    world.input.composing.clear();
    world.input.result = u"你";
    world.send(WM_IME_COMPOSITION, 0, GCS_RESULTSTR);
    check(!world.session().composing && world.session().preedit.empty() && world.session().text == u"ab你",
          "The result replaces the composition in the committed text");
    // DefWindowProc would turn this into WM_CHAR and type the result a second time.
    world.send(WM_IME_CHAR, u'你');
    world.send(WM_IME_ENDCOMPOSITION);
    world.host->pump();
    check(world.session().text == u"ab你", "The result is written once");
}

// Japanese and Chinese input methods commit the settled part while the rest is still composed.
void oneMessageCommitsAndKeepsComposing() {
    World world;
    world.startComposing();
    world.input.composing = u"ㄏ";
    world.input.result = u"你";
    world.input.cursor = 1;
    world.send(WM_IME_COMPOSITION, 0, GCS_RESULTSTR | GCS_COMPSTR | GCS_CURSORPOS);
    check(world.session().text == u"ab你" && world.session().composing && world.session().preedit == u"ㄏ",
          "The result is committed and the rest stays composed");
}

void emptiedCompositionCancels() {
    World world;
    world.startComposing();
    world.compose(u"", 0);
    check(!world.session().composing && world.session().preedit.empty() && world.session().text == u"ab",
          "An empty composition cancels it and keeps the committed text");
}

void endWithoutResultCancels() {
    World world;
    world.startComposing();
    world.send(WM_IME_ENDCOMPOSITION);
    check(!world.session().composing && world.session().preedit.empty() && world.session().text == u"ab",
          "A composition that ends without a result is discarded");
}

void droppedCompositionIsCanceledInTheInputMethod() {
    World world;
    world.startComposing();
    check(bool(detail::access(world.ui).compositionCancel()), "The framework drops the composition");
    check(!world.logged(L"host:ime-cancel-stale"), "Nothing was stale yet");
    world.send(WM_SETFOCUS);
    check(world.logged(L"host:ime-cancel-stale"), "The input method still composes, so the host cancels it there too");
}

// A character outside the basic plane arrives as two WM_CHAR messages, one per surrogate.
void surrogatePairIsTypedAsOneCharacter() {
    World world;
    world.focusName();
    world.send(WM_CHAR, 0xdfb7);
    check(world.session().text == u"ab", "A low surrogate alone types nothing");
    world.send(WM_CHAR, 0xd842);
    check(world.session().text == u"ab", "A high surrogate waits for its other half");
    world.send(WM_CHAR, 0xdfb7);
    check(world.session().text == u"ab\U00020BB7", "The pair types one character");
}

void windowKeepsItsMinimumSize() {
    World world;
    MINMAXINFO limits{};
    world.send(WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&limits));
    const float scale = world.host->scale();
    check(limits.ptMinTrackSize.x == static_cast<LONG>(400 * scale) &&
              limits.ptMinTrackSize.y == static_cast<LONG>(300 * scale),
          "The smallest window holds a 400 by 300 DIP window at its scale");
}

// Moving to a monitor with another scale comes with the window rectangle the system suggests there.
void dpiChangeTakesTheSuggestedRectangle() {
    World world;
    RECT before{};
    check(GetWindowRect(world.host->window(), &before) != 0, "Read the window rectangle");
    // Smaller than the window, so a small screen's maximum window size cannot clamp it.
    RECT suggested{before.left + 10, before.top + 20, before.right - 30, before.bottom - 40};
    world.send(WM_DPICHANGED, MAKEWPARAM(144, 144), reinterpret_cast<LPARAM>(&suggested));
    RECT after{};
    check(GetWindowRect(world.host->window(), &after) != 0 && EqualRect(&after, &suggested) != 0,
          "The window takes the suggested rectangle");
}

// A press that loses the mouse before its release must not act. The undisturbed press shows the release would have.
void pressEndedByThenReleased(UINT message, WPARAM w) {
    World world;
    const auto center = world.centerOf("save");
    const auto point = MAKELPARAM(center.x, center.y);
    world.send(WM_LBUTTONDOWN, MK_LBUTTON, point);
    world.send(WM_LBUTTONUP, 0, point);
    check(world.activations == 1, "A press and release activate the button");
    world.send(WM_LBUTTONDOWN, MK_LBUTTON, point);
    world.send(message, w, 0);
    world.send(WM_LBUTTONUP, 0, point);
    check(world.activations == 1, "The interrupted press does not activate the button");
}
void lostCaptureCancelsThePress() { pressEndedByThenReleased(WM_CAPTURECHANGED, 0); }
void deactivationCancelsThePress() { pressEndedByThenReleased(WM_ACTIVATE, WA_INACTIVE); }

// Runs a step once, just after the host's window has handled the next focus it gains. The focus starts on a child
// window, so moving it leaves the host's window active.
class FocusGain {
public:
    FocusGain(HWND window, std::function<void()> step) : window_(window), step_(std::move(step)) {
        other_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD, 0, 0, 10, 10, window_, nullptr, nullptr, nullptr);
        check(other_ != nullptr, "Create the child window");
        SetFocus(window_);  // whatever the system does when the thread first gains the focus is over before the press
        leave();
        check(GetFocus() == other_, "The child window has the focus");
        current_ = this;
        previous_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&handle)));
        check(previous_ != nullptr, "Watch the host's window");
    }
    ~FocusGain() {
        SetWindowLongPtrW(window_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(previous_));
        current_ = nullptr;
        DestroyWindow(other_);
    }
    FocusGain(const FocusGain&) = delete;
    FocusGain& operator=(const FocusGain&) = delete;
    void leave() { SetFocus(other_); }
    void leaveAndReturn() { leave(); SetFocus(window_); }
    bool ran() const { return !step_; }

private:
    static LRESULT CALLBACK handle(HWND window, UINT message, WPARAM w, LPARAM l) {
        const auto result = CallWindowProcW(current_->previous_, window, message, w, l);
        if (message == WM_SETFOCUS)
            if (auto step = std::exchange(current_->step_, {})) step();
        return result;
    }
    static inline FocusGain* current_ = nullptr;
    HWND window_ = nullptr, other_ = nullptr;
    WNDPROC previous_ = nullptr;
    std::function<void()> step_;
};

// Windows can take the focus back and return it while the pressed window gains it. The click is still the user's.
void focusReturnedWhileGainedKeepsThePress() {
    World world;
    const auto save = world.centerOf("save"), name = world.centerOf("name");
    {
        FocusGain* active = nullptr;
        FocusGain gain(world.host->window(), [&] { active->leaveAndReturn(); });
        active = &gain;
        world.send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(save.x, save.y));
        world.send(WM_LBUTTONUP, 0, MAKELPARAM(save.x, save.y));
        check(gain.ran() && world.activations == 1, "The left click activates the button");
    }
    FocusGain* active = nullptr;
    FocusGain gain(world.host->window(), [&] { active->leaveAndReturn(); });
    active = &gain;
    world.send(WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(name.x, name.y));
    world.send(WM_RBUTTONUP, 0, MAKELPARAM(name.x, name.y));
    check(gain.ran() && detail::access(world.ui).menuOpen(), "The right click opens the field's menu");
}

// What else can happen while the press takes the focus ends that press.
void pressIsDroppedWhenItsFocusIsNotKept() {
    const auto activations = [](const std::function<void(World&, FocusGain&, LPARAM)>& step) {
        World world;
        const auto center = world.centerOf("save");
        const auto point = MAKELPARAM(center.x, center.y);
        FocusGain* active = nullptr;
        FocusGain gain(world.host->window(), [&] { step(world, *active, point); });
        active = &gain;
        world.send(WM_LBUTTONDOWN, MK_LBUTTON, point);
        world.send(WM_LBUTTONUP, 0, point);
        check(gain.ran(), "The step runs while the press takes the focus");
        return world.activations;
    };
    check(activations([](World&, FocusGain& focus, LPARAM) { focus.leave(); }) == 0, "The focus stays elsewhere");
    check(activations([](World& world, FocusGain& focus, LPARAM) {
              focus.leaveAndReturn();
              world.send(WM_CANCELMODE);
          }) == 0, "The mode is canceled, as for a modal window");
    check(activations([](World& world, FocusGain& focus, LPARAM) {
              focus.leaveAndReturn();
              world.send(WM_ACTIVATE, WA_INACTIVE);
          }) == 0, "The window is deactivated");
    check(activations([](World& world, FocusGain& focus, LPARAM) {
              focus.leaveAndReturn();
              world.send(WM_CAPTURECHANGED);
          }) == 0, "The capture is lost");
    check(activations([](World& world, FocusGain& focus, LPARAM) {
              focus.leaveAndReturn();
              world.host->close();
          }) == 0, "The host is closed");
    check(activations([](World& world, FocusGain& focus, LPARAM point) {
              focus.leaveAndReturn();
              world.send(WM_LBUTTONDOWN, MK_LBUTTON, point);
              world.send(WM_LBUTTONUP, 0, point);
          }) == 1, "Only the newer click acts");

    World world;
    const auto name = world.centerOf("name");
    FocusGain* active = nullptr;
    FocusGain gain(world.host->window(), [&] { active->leaveAndReturn(); world.send(WM_CANCELMODE); });
    active = &gain;
    world.send(WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(name.x, name.y));
    world.send(WM_RBUTTONUP, 0, MAKELPARAM(name.x, name.y));
    check(gain.ran() && !detail::access(world.ui).menuOpen(), "The dropped right press opens no menu");
}

// The Menu key and Shift+F10 reach a window as WM_CONTEXTMENU with no position.
void contextMenuFromTheKeyboardOpensTheFocusedFieldsMenu() {
    World world;
    world.focusName();
    world.send(WM_CONTEXTMENU, 0, -1);
    check(detail::access(world.ui).menuOpen(), "The focused field's menu opens");
}

// The mouse form carries screen coordinates.
void contextMenuAtAPointFocusesAndOpens() {
    World world;
    POINT point = world.centerOf("name");
    check(ClientToScreen(world.host->window(), &point) != 0, "Map the point to the screen");
    world.send(WM_CONTEXTMENU, 0, MAKELPARAM(point.x, point.y));
    check(detail::access(world.ui).menuOpen() && detail::access(world.ui).focused() == "name",
          "The field under the point is focused and its menu opens");
}

// An edit the application posts reaches the screen without any input (#254), and the window then stops painting.
// The host's window shown without taking the foreground, and the frames it presents.
struct ShownWindow {
    detail::DesktopHost& host;
    int frames = 0;

    template<class Presented>
    ShownWindow(World& world, Presented presented) : host(*world.host) {
        host.hiddenSource([] { return false; });
        host.coveredSource([] { return false; });
        host.onPresented = [this, presented] { ++frames; presented(); };
        // Twice: the system replaces a process's first ShowWindow with what its parent asked for.
        ShowWindow(host.window(), SW_SHOWNOACTIVATE);
        ShowWindow(host.window(), SW_SHOWNOACTIVATE);
    }
    ~ShownWindow() { host.onPresented = {}; }
    // Pumps until the window presented nothing for half a second, and answers whether it did within ten seconds.
    bool settle() {
        const auto end = GetTickCount64() + 10000;
        auto quietSince = GetTickCount64();
        for (int seen = frames; GetTickCount64() < end;) {
            MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            host.pump();
            if (std::exchange(seen, frames) != frames) quietSince = GetTickCount64();
            else if (GetTickCount64() - quietSince > 500) return true;
        }
        return false;
    }
};

void postedEditIsPresented() {
    World world;
    auto& host = *world.host;
    unsigned presentedLength = 0;
    ShownWindow window(world, [&] {
        presentedLength = detail::findPlacement(host.frame(), "name")->run.stops.back().first;
    });
    check(window.settle() && window.frames > 0 && presentedLength == 2, "The window shows the first text and idles");
    const int before = window.frames;
    check(bool(host.post([&] { check(bool(world.name.setValue(u"abcde")), "Set the text"); })), "Post the edit");
    check(window.settle() && window.frames > before && presentedLength == 5, "A frame with the new text is presented");
    const int after = window.frames;
    // A failure inside posted work stops the UI, which would also present no frame.
    bool accepted = false;
    check(bool(host.post([&] { accepted = bool(world.name.setValue(u"abcde")); })), "Post the same text");
    check(window.settle() && accepted && !world.ui.stopReason(), "The same text is accepted");
    check(window.frames == after, "The same text presents no frame");
}

// What a component shows besides its text: each change is posted to an idle window, which gets no input.
void postedStateIsPresented() {
    World world;
    ComponentSnapshot presented;
    ShownWindow window(world, [&] { presented = test::requireValue(world.name.describe()); });
    check(window.settle() && window.frames > 0 && presented.error.empty(), "The window shows the field and idles");
    const auto presents = [&](const char* name, const std::function<Result()>& change, const auto& shown) {
        for (const bool again : {false, true}) {
            const int before = window.frames;
            bool accepted = false;
            check(bool(world.host->post([&] { accepted = bool(change()); })), name);
            check(window.settle() && accepted && !world.ui.stopReason(), name);
            check(again ? window.frames == before : window.frames > before && shown(), name);
        }
    };
    presents("An error is presented once", [&] { return world.name.setError(u"Refused"); }, [&] { return presented.error == u"Refused"; });
    presents("The focus is presented once", [&] { return world.name.focus(); }, [&] { return presented.focused; });
    presents("A read-only field is presented once", [&] { return world.name.readOnly(true); }, [&] { return presented.readOnly; });
    presents("A disabled field is presented once", [&] { return world.name.enable(false); }, [&] { return !presented.enabled; });
}
}

TEST(DesktopMessages, postedEditIsPresented) {
    postedEditIsPresented();
}

TEST(DesktopMessages, postedStateIsPresented) {
    postedStateIsPresented();
}

// Legacy case: composition_starts_and_updates
TEST(DesktopMessages, compositionStartsAndUpdates) {
    compositionStartsAndUpdates();
}

// Legacy case: composition_commits
TEST(DesktopMessages, compositionCommits) {
    compositionCommits();
}

// Legacy case: one_message_commits_and_keeps_composing
TEST(DesktopMessages, oneMessageCommitsAndKeepsComposing) {
    oneMessageCommitsAndKeepsComposing();
}

// Legacy case: emptied_composition_cancels
TEST(DesktopMessages, emptiedCompositionCancels) {
    emptiedCompositionCancels();
}

// Legacy case: end_without_result_cancels
TEST(DesktopMessages, endWithoutResultCancels) {
    endWithoutResultCancels();
}

// Legacy case: dropped_composition_is_canceled_in_the_input_method
TEST(DesktopMessages, droppedCompositionIsCanceledInTheInputMethod) {
    droppedCompositionIsCanceledInTheInputMethod();
}

// Legacy case: surrogate_pair_is_typed_as_one_character
TEST(DesktopMessages, surrogatePairIsTypedAsOneCharacter) {
    surrogatePairIsTypedAsOneCharacter();
}

// Legacy case: window_keeps_its_minimum_size
TEST(DesktopMessages, windowKeepsItsMinimumSize) {
    windowKeepsItsMinimumSize();
}

// Legacy case: dpi_change_takes_the_suggested_rectangle
TEST(DesktopMessages, dpiChangeTakesTheSuggestedRectangle) {
    dpiChangeTakesTheSuggestedRectangle();
}

// Legacy case: lost_capture_cancels_the_press
TEST(DesktopMessages, lostCaptureCancelsThePress) {
    lostCaptureCancelsThePress();
}

// Legacy case: deactivation_cancels_the_press
TEST(DesktopMessages, deactivationCancelsThePress) {
    deactivationCancelsThePress();
}

TEST(DesktopMessages, focusReturnedWhileGainedKeepsThePress) {
    focusReturnedWhileGainedKeepsThePress();
}

TEST(DesktopMessages, pressIsDroppedWhenItsFocusIsNotKept) {
    pressIsDroppedWhenItsFocusIsNotKept();
}

// Legacy case: context_menu_from_the_keyboard_opens_the_focused_fields_menu
TEST(DesktopMessages, contextMenuFromTheKeyboardOpensTheFocusedFieldsMenu) {
    contextMenuFromTheKeyboardOpensTheFocusedFieldsMenu();
}

// Legacy case: context_menu_at_a_point_focuses_and_opens
TEST(DesktopMessages, contextMenuAtAPointFocusesAndOpens) {
    contextMenuAtAPointFocusesAndOpens();
}
