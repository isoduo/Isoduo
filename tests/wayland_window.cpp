#include <gtest/gtest.h>
// The Wayland host window's listeners (linux_wayland.cpp) against events a test sends from its own compositor
// (no compositor runs). The fixture is tests/wayland_compositor_fixture.hpp; wayland_ime.cpp covers text input.
#include "wayland_compositor_fixture.hpp"
#include <linux/input-event-codes.h>
#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <tuple>

using namespace isoduo;
using detail::NativeEvent;
using test::check;
using test::FakeCompositor;
using Kind = NativeEvent::Kind;
using Events = std::vector<NativeEvent>;

namespace {
void expectKinds(const Events& events, std::initializer_list<Kind> kinds, const char* expectation) {
    bool same = events.size() == kinds.size();
    auto kind = kinds.begin();
    for (std::size_t i = 0; same && i < events.size(); ++i) same = events[i].kind == *kind++;
    check(same, expectation);
}
void expectSilence(FakeCompositor& compositor, const char* expectation) { check(compositor.take().empty(), expectation); }
void expectSize(FakeCompositor& compositor, int width, int height, float scale, const char* expectation) {
    check(compositor.window().geometry() == detail::ClientGeometry{width, height, scale}, expectation);
}
// Longer than the 1 ms interval of repeatInfo's rate, so a repeat that is still armed is due at the next poll.
void waitPastRepeatInterval() { std::this_thread::sleep_for(std::chrono::milliseconds(5)); }

// ---- keyboard ----

// Four keys, written out so the test needs no system keyboard data. Modifier bits: Shift 1, Control 4, Mod1 (Alt) 8.
constexpr char keymap[] = R"(xkb_keymap {
xkb_keycodes "test" { minimum = 8; maximum = 255; <RTRN> = 36; <LCTL> = 37; <AC01> = 38; <LFSH> = 50; <LALT> = 64; };
xkb_types "test" {
  type "ONE_LEVEL" { modifiers = none; level_name[Level1] = "Any"; };
  type "TWO_LEVEL" { modifiers = Shift; map[Shift] = Level2; level_name[Level1] = "Base"; level_name[Level2] = "Shift"; };
};
xkb_compatibility "test" { };
xkb_symbols "test" {
  key <RTRN> { repeat = Yes, type = "ONE_LEVEL", symbols[Group1] = [ Return ] };
  key <AC01> { repeat = Yes, type = "TWO_LEVEL", symbols[Group1] = [ a, A ] };
  key <LCTL> { repeat = No, type = "ONE_LEVEL", symbols[Group1] = [ Control_L ] };
  key <LFSH> { repeat = No, type = "ONE_LEVEL", symbols[Group1] = [ Shift_L ] };
  key <LALT> { repeat = No, type = "ONE_LEVEL", symbols[Group1] = [ Alt_L ] };
  modifier_map Shift { <LFSH> };
  modifier_map Control { <LCTL> };
  modifier_map Mod1 { <LALT> };
};
};)";
constexpr std::uint32_t shiftMask = 1, ctrlMask = 4, altMask = 8;

void sendKeymap(FakeCompositor& compositor, std::uint32_t format = WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
    compositor.sendKeymap(keymap, format);
}
void addSeat(FakeCompositor& compositor, std::uint32_t capabilities) {
    wl_seat_send_capabilities(compositor.seat(), capabilities);
    compositor.pump();
}
void leaveKeyboard(FakeCompositor& compositor) {
    wl_keyboard_send_leave(compositor.keyboard(), compositor.serial(), compositor.surface());
}
std::uint32_t sendKey(FakeCompositor& compositor, std::uint32_t code, bool pressed) {
    const auto serial = compositor.serial();
    wl_keyboard_send_key(compositor.keyboard(), serial, 0, code,
                         pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
    return serial;
}
void sendModifiers(FakeCompositor& compositor, std::uint32_t mask) {
    wl_keyboard_send_modifiers(compositor.keyboard(), compositor.serial(), mask, 0, 0, 0);
}
void repeatInfo(FakeCompositor& compositor, int delayMs, int rate = 1000) {
    wl_keyboard_send_repeat_info(compositor.keyboard(), rate, delayMs);
    compositor.pump();
}
// A window with a focused keyboard that has its keymap.
void openWithKeyboard(FakeCompositor& compositor) {
    compositor.open();
    addSeat(compositor, WL_SEAT_CAPABILITY_KEYBOARD);
    sendKeymap(compositor);
    compositor.enterKeyboard();
    compositor.take();
}

void keysNeedAKeymap() {
    FakeCompositor compositor;
    compositor.open();
    addSeat(compositor, WL_SEAT_CAPABILITY_KEYBOARD);
    compositor.take();
    sendKey(compositor, KEY_A, true);
    expectSilence(compositor, "A key before any keymap is ignored");
    sendKeymap(compositor, WL_KEYBOARD_KEYMAP_FORMAT_NO_KEYMAP);
    sendKey(compositor, KEY_A, true);
    expectSilence(compositor, "A keymap in another format is ignored");
    sendKeymap(compositor);
    sendKey(compositor, KEY_A, true);
    expectKinds(compositor.take(), {Kind::keyDown}, "The same key is delivered once the keymap is loaded");
}

void keyboardFocusIsReported() {
    FakeCompositor compositor;
    compositor.open();
    addSeat(compositor, WL_SEAT_CAPABILITY_KEYBOARD);
    compositor.take();
    compositor.enterKeyboard();
    auto events = compositor.take();
    expectKinds(events, {Kind::focus}, "Enter reports one focus event");
    check(events[0].focused, "Enter gives the focus");
    leaveKeyboard(compositor);
    events = compositor.take();
    expectKinds(events, {Kind::focus}, "Leave reports one focus event");
    check(!events[0].focused, "Leave takes the focus");
}

void pressAndReleaseCarryTextAndSerial() {
    FakeCompositor compositor;
    openWithKeyboard(compositor);
    const auto pressed = sendKey(compositor, KEY_A, true);
    auto events = compositor.take();
    expectKinds(events, {Kind::keyDown}, "A press is one keyDown");
    check(events[0].key.key == Key::other && events[0].key.letter == u'A' && !events[0].key.shift &&
          !events[0].key.ctrl && !events[0].key.repeat, "The key is the plain letter");
    check(events[0].text == u"a" && events[0].inputSerial == pressed, "The press has its text and serial");
    const auto released = sendKey(compositor, KEY_A, false);
    events = compositor.take();
    expectKinds(events, {Kind::keyUp}, "A release is one keyUp");
    check(events[0].text.empty() && events[0].inputSerial == released && events[0].key.letter == u'A' &&
          !events[0].key.repeat, "The release has its serial and no text");
    sendKey(compositor, KEY_ENTER, true);
    events = compositor.take();
    expectKinds(events, {Kind::keyDown}, "Enter is one keyDown");
    check(events[0].key.key == Key::enter && events[0].key.letter == 0, "The keymap's symbol names the key");
}

void modifiersChangeTheKey() {
    FakeCompositor compositor;
    openWithKeyboard(compositor);
    sendModifiers(compositor, shiftMask);
    sendKey(compositor, KEY_LEFTSHIFT, true);
    sendKey(compositor, KEY_A, true);
    auto events = compositor.take();
    expectKinds(events, {Kind::keyDown}, "A Shift press alone is no keyDown");
    check(events[0].key.shift && !events[0].key.ctrl && events[0].text == u"A", "Shift marks the key and its text");
    sendModifiers(compositor, ctrlMask);
    sendKey(compositor, KEY_A, true);
    events = compositor.take();
    expectKinds(events, {Kind::keyDown}, "Ctrl+A is one keyDown");
    check(events[0].key.ctrl && !events[0].key.shift && events[0].key.letter == u'A' && events[0].text.empty(),
          "A Ctrl combination carries its letter and no text");
    sendModifiers(compositor, altMask);
    sendKey(compositor, KEY_A, true);
    expectSilence(compositor, "An Alt combination is no keyDown");
    sendKey(compositor, KEY_LEFTALT, true);
    events = compositor.take();
    expectKinds(events, {Kind::keyDown}, "Alt itself is a keyDown");
    check(events[0].key.key == Key::alt && events[0].text.empty(), "A lone Alt has no text");
}

void heldKeyRepeats() {
    FakeCompositor compositor;
    openWithKeyboard(compositor);
    repeatInfo(compositor, 0);
    const auto pressed = sendKey(compositor, KEY_A, true);
    auto events = compositor.take();
    expectKinds(events, {Kind::keyDown, Kind::keyDown}, "With no delay the first repeat follows the press");
    check(!events[0].key.repeat && events[0].inputSerial == pressed, "The press is not a repeat");
    check(events[1].key.repeat && !events[1].inputSerial && events[1].text == u"a" && events[1].key.letter == u'A',
          "The repeat is marked, repeats the text and does not reuse the serial");
    waitPastRepeatInterval();
    events = compositor.take();
    expectKinds(events, {Kind::keyDown}, "A held key keeps repeating, once per poll");
    check(events[0].key.repeat && !events[0].inputSerial, "Later repeats are marked too");
    sendKey(compositor, KEY_ENTER, false);
    waitPastRepeatInterval();
    expectKinds(compositor.take(), {Kind::keyUp, Kind::keyDown}, "Releasing another key does not stop the repeat");
    sendKey(compositor, KEY_A, false);
    waitPastRepeatInterval();
    expectKinds(compositor.take(), {Kind::keyUp}, "Releasing the key stops the repeat");
    waitPastRepeatInterval();
    expectSilence(compositor, "The repeat stays stopped");
}

void repeatWaitsForItsDelay() {
    FakeCompositor compositor;
    openWithKeyboard(compositor);
    repeatInfo(compositor, 60000);
    sendKey(compositor, KEY_A, true);
    expectKinds(compositor.take(), {Kind::keyDown}, "The press alone");
    waitPastRepeatInterval();
    expectSilence(compositor, "Nothing repeats before the delay");
}

void repeatStops() {
    FakeCompositor compositor;
    openWithKeyboard(compositor);
    repeatInfo(compositor, 0, 0);
    sendKey(compositor, KEY_A, true);
    expectKinds(compositor.take(), {Kind::keyDown}, "Rate zero disables repeat");
    waitPastRepeatInterval();
    expectSilence(compositor, "No repeat arrives later either");

    repeatInfo(compositor, 0);
    sendKey(compositor, KEY_A, true);
    compositor.take();
    repeatInfo(compositor, 0, 0);
    compositor.take();
    waitPastRepeatInterval();
    expectSilence(compositor, "Disabling repeat stops a held key");

    repeatInfo(compositor, 0);
    sendKey(compositor, KEY_A, true);
    compositor.take();
    leaveKeyboard(compositor);
    waitPastRepeatInterval();
    expectKinds(compositor.take(), {Kind::focus}, "Losing the focus stops the repeat");
    waitPastRepeatInterval();
    expectSilence(compositor, "The repeat does not come back without a new press");
}

// ---- pointer ----

void openWithPointer(FakeCompositor& compositor) {
    compositor.open();
    addSeat(compositor, WL_SEAT_CAPABILITY_POINTER);
    compositor.take();
}
std::uint32_t enterPointer(FakeCompositor& compositor, double x, double y) {
    const auto serial = compositor.serial();
    wl_pointer_send_enter(compositor.pointer(), serial, compositor.surface(), wl_fixed_from_double(x),
                          wl_fixed_from_double(y));
    return serial;
}
void movePointer(FakeCompositor& compositor, double x, double y) {
    wl_pointer_send_motion(compositor.pointer(), 0, wl_fixed_from_double(x), wl_fixed_from_double(y));
}
std::uint32_t sendButton(FakeCompositor& compositor, std::uint32_t button, bool pressed) {
    const auto serial = compositor.serial();
    wl_pointer_send_button(compositor.pointer(), serial, 0, button,
                           pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
    return serial;
}
bool at(const NativeEvent& event, double x, double y) {
    return event.x == wl_fixed_from_double(x) && event.y == wl_fixed_from_double(y);
}

void pointerPositionKeepsItsPrecision() {
    FakeCompositor compositor;
    openWithPointer(compositor);
    enterPointer(compositor, 10.5, 20.25);
    auto events = compositor.take();
    expectKinds(events, {Kind::motion}, "Enter is a motion to the entry point");
    check(at(events[0], 10.5, 20.25), "The position stays surface-local and unrounded");
    movePointer(compositor, 30.75, 40.5);
    events = compositor.take();
    expectKinds(events, {Kind::motion}, "Motion is one event");
    check(at(events[0], 30.75, 40.5), "Motion has the new position");
    wp_fractional_scale_v1_send_preferred_scale(compositor.resource("wp_fractional_scale_v1"), 240);
    compositor.take();
    compositor.window().pointerToClient(events[0]);
    check(events[0].x == 61 && events[0].y == 81, "The fraction survives until the host scales the position");
    wl_pointer_send_leave(compositor.pointer(), compositor.serial(), compositor.surface());
    expectKinds(compositor.take(), {Kind::leave}, "Leave is one event");
}

void buttonsCarryShiftAndSerial() {
    FakeCompositor compositor;
    compositor.open();
    addSeat(compositor, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    sendKeymap(compositor);
    enterPointer(compositor, 12.5, 14);
    compositor.take();
    const struct { std::uint32_t button; bool pressed; Kind kind; } buttons[]{
        {BTN_LEFT, true, Kind::press}, {BTN_LEFT, false, Kind::release},
        {BTN_RIGHT, true, Kind::rightPress}, {BTN_RIGHT, false, Kind::rightRelease}};
    for (bool shift : {false, true}) {
        sendModifiers(compositor, shift ? shiftMask : 0);
        for (const auto& button : buttons) {
            const auto serial = sendButton(compositor, button.button, button.pressed);
            const auto events = compositor.take();
            expectKinds(events, {button.kind}, "Each left or right transition is its own event");
            check(events[0].shift == shift && events[0].inputSerial == serial && at(events[0], 12.5, 14),
                  "The button event has Shift, the serial and the position");
        }
    }
    sendButton(compositor, BTN_MIDDLE, true);
    sendButton(compositor, BTN_MIDDLE, false);
    expectSilence(compositor, "An unsupported button is ignored");
}

// ---- scrolling ----

constexpr auto vertical = WL_POINTER_AXIS_VERTICAL_SCROLL;
constexpr auto horizontal = WL_POINTER_AXIS_HORIZONTAL_SCROLL;
void axis(FakeCompositor& compositor, std::uint32_t which, double value) {
    wl_pointer_send_axis(compositor.pointer(), 0, which, wl_fixed_from_double(value));
}
void endFrame(FakeCompositor& compositor) { wl_pointer_send_frame(compositor.pointer()); }
// One wheel event of this amount, or none for zero.
void expectWheel(FakeCompositor& compositor, Kind kind, int amount, const char* expectation) {
    const auto events = compositor.take();
    if (!amount) return check(events.empty(), expectation);
    check(events.size() == 1 && events[0].kind == kind && events[0].amount == amount, expectation);
}

void scrollIsSentAtTheFrame() {
    FakeCompositor compositor;
    openWithPointer(compositor);
    enterPointer(compositor, 5.5, 6);
    compositor.take();
    axis(compositor, vertical, 4);
    axis(compositor, vertical, 6);
    axis(compositor, horizontal, 7);
    expectSilence(compositor, "Axis events wait for the frame");
    endFrame(compositor);
    const auto events = compositor.take();
    expectKinds(events, {Kind::wheel, Kind::horizontalWheel}, "The frame sends one event per axis");
    check(events[0].amount == -10 && events[1].amount == 7,
          "Vertical is reversed, horizontal is not, and each axis adds up its own distance");
    check(at(events[0], 5.5, 6) && !events[0].shift && !events[1].shift, "The wheel event is at the pointer");
    endFrame(compositor);
    expectSilence(compositor, "An empty frame sends nothing");
}

void scrollCarriesTheRemainder() {
    FakeCompositor compositor;
    openWithPointer(compositor);
    for (const auto& [which, kind, sign] : {std::tuple{vertical, Kind::wheel, -1},
                                            std::tuple{horizontal, Kind::horizontalWheel, 1}}) {
        axis(compositor, which, 0.375);
        endFrame(compositor);
        expectWheel(compositor, kind, 0, "Less than half a pixel sends nothing");
        axis(compositor, which, 0.375);
        endFrame(compositor);
        expectWheel(compositor, kind, sign, "The remainder carries into the next frame");
        axis(compositor, which, 0.375);
        endFrame(compositor);
        expectWheel(compositor, kind, 0, "What rounding took too much is owed back");
    }
}

void discreteStepsReplaceTheDistance() {
    FakeCompositor compositor({.seat = 7});
    openWithPointer(compositor);
    axis(compositor, vertical, 10);
    wl_pointer_send_axis_discrete(compositor.pointer(), vertical, 1);
    endFrame(compositor);
    expectWheel(compositor, Kind::wheel, -48, "One step is 48 units and the distance is not counted again");
    wl_pointer_send_axis_discrete(compositor.pointer(), horizontal, 1);
    wl_pointer_send_axis_discrete(compositor.pointer(), horizontal, 1);
    endFrame(compositor);
    expectWheel(compositor, Kind::horizontalWheel, 96, "Steps add up within a frame");
    axis(compositor, vertical, 10);
    endFrame(compositor);
    expectWheel(compositor, Kind::wheel, -10, "A later frame without steps uses its distance");
}

void value120ReplacesTheDistance() {
    FakeCompositor compositor;
    openWithPointer(compositor);
    axis(compositor, vertical, 10);
    wl_pointer_send_axis_value120(compositor.pointer(), vertical, 30);
    wl_pointer_send_axis_value120(compositor.pointer(), vertical, 30);
    endFrame(compositor);
    expectWheel(compositor, Kind::wheel, -24, "Half a detent is 24 units and the distance is not counted again");
    axis(compositor, horizontal, 10);
    wl_pointer_send_axis_value120(compositor.pointer(), horizontal, -120);
    endFrame(compositor);
    expectWheel(compositor, Kind::horizontalWheel, -48, "Horizontal detents keep their direction");
}

void scrollIsScaledAndShifted() {
    FakeCompositor compositor;
    compositor.open();
    addSeat(compositor, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    sendKeymap(compositor);
    sendModifiers(compositor, shiftMask);
    wp_fractional_scale_v1_send_preferred_scale(compositor.resource("wp_fractional_scale_v1"), 180);
    compositor.take();
    axis(compositor, vertical, 2.25);
    endFrame(compositor);
    auto events = compositor.take();
    expectKinds(events, {Kind::wheel}, "One wheel event");
    check(events[0].amount == -3 && events[0].shift, "The distance is scaled by 1.5 and rounded, with Shift");
    axis(compositor, vertical, 2.25);
    endFrame(compositor);
    events = compositor.take();
    expectKinds(events, {Kind::wheel}, "One wheel event");
    check(events[0].amount == -4, "What was left of the scaled distance joins the next frame");
}

void leavingDropsScroll() {
    FakeCompositor compositor;
    openWithPointer(compositor);
    axis(compositor, vertical, 10);
    axis(compositor, horizontal, 10);
    wl_pointer_send_leave(compositor.pointer(), compositor.serial(), compositor.surface());
    endFrame(compositor);
    expectKinds(compositor.take(), {Kind::leave}, "Leave drops the scroll that had no frame yet");
    axis(compositor, horizontal, 0.375);
    endFrame(compositor);
    expectSilence(compositor, "A remainder below half a pixel");
    wl_pointer_send_leave(compositor.pointer(), compositor.serial(), compositor.surface());
    axis(compositor, horizontal, 0.375);
    endFrame(compositor);
    expectKinds(compositor.take(), {Kind::leave}, "Leave drops the remainder");
}

// ---- seat ----

void keyboardComesAndGoes() {
    FakeCompositor compositor;
    compositor.open();
    addSeat(compositor, WL_SEAT_CAPABILITY_KEYBOARD);
    check(compositor.alive("wl_keyboard"), "The capability creates a keyboard");
    auto* first = compositor.keyboard();
    addSeat(compositor, WL_SEAT_CAPABILITY_KEYBOARD);
    check(compositor.keyboard() == first && compositor.released["wl_keyboard"] == 0, "A repeated capability keeps it");
    sendKeymap(compositor);
    compositor.enterKeyboard();
    repeatInfo(compositor, 0);
    sendKey(compositor, KEY_A, true);
    compositor.take();
    wl_seat_send_capabilities(compositor.seat(), 0);
    waitPastRepeatInterval();
    const auto events = compositor.take();
    expectKinds(events, {Kind::focus}, "Removing the keyboard loses the focus and stops the repeat");
    check(!events[0].focused, "The focus is lost");
    compositor.pump();
    check(compositor.released["wl_keyboard"] == 1 && !compositor.alive("wl_keyboard"), "The keyboard is released");
    waitPastRepeatInterval();
    expectSilence(compositor, "Nothing repeats without a keyboard");
    addSeat(compositor, WL_SEAT_CAPABILITY_KEYBOARD);
    sendKey(compositor, KEY_A, true);
    expectKinds(compositor.take(), {Kind::keyDown, Kind::keyDown}, "A restored keyboard delivers keys again");
}

void pointerComesAndGoes() {
    FakeCompositor compositor;
    compositor.open();
    addSeat(compositor, WL_SEAT_CAPABILITY_POINTER);
    check(compositor.alive("wl_pointer") && !compositor.alive("wl_keyboard"), "Only the pointer is created");
    auto* first = compositor.pointer();
    addSeat(compositor, WL_SEAT_CAPABILITY_POINTER);
    check(compositor.pointer() == first && compositor.released["wl_pointer"] == 0, "A repeated capability keeps it");
    axis(compositor, horizontal, 10);
    compositor.take();
    wl_seat_send_capabilities(compositor.seat(), 0);
    expectKinds(compositor.take(), {Kind::captureLost}, "Removing the pointer loses the capture");
    compositor.pump();
    check(compositor.released["wl_pointer"] == 1 && !compositor.alive("wl_pointer"), "The pointer is released");
    addSeat(compositor, WL_SEAT_CAPABILITY_POINTER);
    endFrame(compositor);
    expectSilence(compositor, "The removed pointer's scroll is gone");
    movePointer(compositor, 1, 2);
    expectKinds(compositor.take(), {Kind::motion}, "A restored pointer delivers motion again");
}

// ---- window ----

void initialConfigureSizesTheWindow() {
    FakeCompositor compositor;
    compositor.open(400, 300);
    check(compositor.acks.size() == 1, "The first configure is acknowledged");
    expectSize(compositor, 400, 300, 1, "A zero size keeps the requested one");
    expectKinds(compositor.take(), {Kind::redraw}, "The first configure asks for a frame");
}

void sizeAppliesAtTheSurfaceConfigure() {
    FakeCompositor compositor;
    compositor.open();
    compositor.take();
    compositor.toplevelConfigure(640, 480);
    expectSilence(compositor, "The toplevel size is only pending");
    expectSize(compositor, 400, 300, 1, "Nothing changed yet");
    const auto serial = compositor.surfaceConfigure();
    expectKinds(compositor.take(), {Kind::redraw}, "The surface configure applies the size");
    expectSize(compositor, 640, 480, 1, "The new size");
    check(compositor.acks.back() == serial, "The configure is acknowledged with its serial");
    const auto unchanged = compositor.configure(640, 480);
    expectSilence(compositor, "The same size asks for no frame");
    check(compositor.acks.back() == unchanged, "It is still acknowledged");
    compositor.configure(0, 500);
    compositor.take();
    expectSize(compositor, 640, 500, 1, "A zero width keeps the width");
    compositor.configure(700, 0);
    compositor.take();
    expectSize(compositor, 700, 500, 1, "A zero height keeps the height");
    xdg_toplevel_send_close(compositor.toplevel());
    expectKinds(compositor.take(), {Kind::close}, "Close asks the host to close");
}

#ifdef XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION
void suspensionHidesTheWindow() {
    FakeCompositor compositor;
    compositor.open();
    compositor.take();
    compositor.window().requestFrame();
    compositor.pump();
    check(!compositor.window().prepareFrame(), "A frame callback is pending");
    compositor.toplevelConfigure(0, 0, {XDG_TOPLEVEL_STATE_SUSPENDED});
    expectSilence(compositor, "Suspension waits for the surface configure");
    const int commits = compositor.commits;
    compositor.surfaceConfigure();
    auto events = compositor.take();
    expectKinds(events, {Kind::visibility}, "Suspension is one visibility event");
    check(!events[0].visible, "The window is hidden");
    check(compositor.window().prepareFrame(), "The pending frame callback is cancelled");
    compositor.pump();
    check(compositor.commits == commits + 1, "The acknowledged state is committed without a frame");
    compositor.frameDone();
    expectSilence(compositor, "The cancelled callback does nothing");
    compositor.configure(0, 0, {XDG_TOPLEVEL_STATE_SUSPENDED});
    expectSilence(compositor, "Repeated suspension is not reported again");
    compositor.configure(0, 0, {XDG_TOPLEVEL_STATE_ACTIVATED});
    events = compositor.take();
    expectKinds(events, {Kind::visibility}, "Resuming is one visibility event");
    check(events[0].visible, "The window is visible");
    compositor.configure(0, 0);
    expectSilence(compositor, "Repeated resume is not reported again");
}
#endif

void pingIsAnswered() {
    FakeCompositor compositor;
    compositor.open();
    const auto serial = compositor.serial();
    xdg_wm_base_send_ping(compositor.shell(), serial);
    compositor.take();
    compositor.pump();
    check(compositor.pongs == std::vector<std::uint32_t>{serial}, "Pong repeats the ping's serial");
}

// Gives the window's input method a focused target with a caret, as the host does while a text field has the focus.
void focusTextInput(FakeCompositor& compositor) {
    zwp_text_input_v3_send_enter(compositor.resource("zwp_text_input_v3"), compositor.surface());
    compositor.pump();
    compositor.window().updateIme(detail::ImeState{1, {10, 20, 1, 16}, u"", 0, 0, false}, false);
    compositor.pump();
}
void presentFrame(FakeCompositor& compositor) {
    compositor.window().requestFrame();
    compositor.pump();
    check(!compositor.window().prepareFrame(), "A frame callback is pending");
    compositor.frameDone();
}

void frameDoneClearsTheCallback() {
    FakeCompositor compositor;
    compositor.open();
    addSeat(compositor, 0);
    focusTextInput(compositor);
    compositor.take();
    presentFrame(compositor);  // carries the initial geometry
    compositor.take();
    compositor.window().updateIme(detail::ImeState{1, {10, 20, 1, 16}, u"", 0, 0, false}, false);
    presentFrame(compositor);
    expectSilence(compositor, "A frame that changed no geometry asks for nothing");
    check(compositor.window().prepareFrame(), "The done callback is no longer pending");
    compositor.configure(500, 300);
    compositor.take();
    presentFrame(compositor);
    expectKinds(compositor.take(), {Kind::redraw}, "A resized frame re-sends the caret and asks for a frame");
    check(compositor.window().prepareFrame(), "The done callback is no longer pending");
}

void resizedFrameWithoutCaretAsksForNothing() {
    FakeCompositor compositor;
    compositor.open();
    compositor.take();
    presentFrame(compositor);
    expectSilence(compositor, "Without a focused text input there is no caret to re-send");
    check(compositor.window().prepareFrame(), "The callback is cleared all the same");
}

#ifdef XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION
void discardedFrameKeepsItsGeometryChange() {
    FakeCompositor compositor;
    compositor.open();
    addSeat(compositor, 0);
    focusTextInput(compositor);
    compositor.take();
    compositor.window().requestFrame();
    compositor.configure(0, 0, {XDG_TOPLEVEL_STATE_SUSPENDED});
    compositor.configure(0, 0);
    compositor.take();
    presentFrame(compositor);
    expectKinds(compositor.take(), {Kind::redraw}, "The next frame still re-sends the caret after the resize");
}
#endif

// ---- outputs and scale ----

wl_resource* addOutput(FakeCompositor& compositor, const std::string& key, int scale) {
    compositor.announce(key, &wl_output_interface, 4);
    compositor.pump();
    auto* output = compositor.resource(key);
    wl_output_send_scale(output, scale);
    wl_output_send_done(output);
    compositor.pump();
    return output;
}
void preferredScale(FakeCompositor& compositor, int scale) {
    wl_surface_send_preferred_buffer_scale(compositor.surface(), scale);
}

void surfaceTakesTheLargestOutputScale() {
    FakeCompositor compositor({.fractionalScale = 0});
    compositor.open();
    // The denser output is announced first, so the largest scale is not merely the last one looked at.
    auto* three = addOutput(compositor, "three", 3);
    auto* two = addOutput(compositor, "two", 2);
    compositor.take();
    expectSize(compositor, 400, 300, 1, "An output the surface is not on has no say");
    wl_surface_send_enter(compositor.surface(), two);
    expectKinds(compositor.take(), {Kind::redraw}, "Entering an output rescales");
    expectSize(compositor, 800, 600, 2, "The output's scale");
    wl_surface_send_enter(compositor.surface(), three);
    expectKinds(compositor.take(), {Kind::redraw}, "Entering a denser output rescales");
    expectSize(compositor, 1200, 900, 3, "The largest entered scale");
    wl_surface_send_leave(compositor.surface(), three);
    expectKinds(compositor.take(), {Kind::redraw}, "Leaving it rescales back");
    expectSize(compositor, 800, 600, 2, "The remaining output's scale");
    wl_surface_send_leave(compositor.surface(), two);
    wl_surface_send_enter(compositor.surface(), three);
    expectKinds(compositor.take(), {Kind::redraw, Kind::redraw},
                "A move between outputs in one batch never reports the surface off every output");
    wl_surface_send_leave(compositor.surface(), three);
    expectKinds(compositor.take(), {Kind::redraw, Kind::leftOutputs}, "Leaving the last output is reported");
    expectSize(compositor, 400, 300, 1, "No output means scale 1");
    compositor.pump();
    check(compositor.bufferScales == std::vector<int>{2, 3, 2, 1, 3, 1}, "Each change sets the buffer scale");
}

void preferredIntegerScaleWins() {
    FakeCompositor compositor({.fractionalScale = 0});
    compositor.open();
    wl_surface_send_enter(compositor.surface(), addOutput(compositor, "three", 3));
    compositor.take();
    preferredScale(compositor, 2);
    expectKinds(compositor.take(), {Kind::redraw}, "The preference rescales");
    expectSize(compositor, 800, 600, 2, "The preference overrides the output");
    preferredScale(compositor, 4);
    compositor.take();
    expectSize(compositor, 1600, 1200, 4, "A changed preference applies");
    preferredScale(compositor, 0);
    compositor.take();
    expectSize(compositor, 400, 300, 1, "The preference is at least 1");
}

void outputScaleAppliesAtDone() {
    FakeCompositor compositor({.fractionalScale = 0});
    compositor.open();
    auto* output = addOutput(compositor, "output", 1);
    wl_surface_send_enter(compositor.surface(), output);
    compositor.take();
    wl_output_send_scale(output, 2);
    expectSilence(compositor, "The scale waits for done");
    expectSize(compositor, 400, 300, 1, "Nothing changed yet");
    wl_output_send_done(output);
    expectKinds(compositor.take(), {Kind::redraw}, "Done applies the scale");
    expectSize(compositor, 800, 600, 2, "Drawable pixels follow the scale");
    wl_output_send_done(output);
    expectSilence(compositor, "Unchanged geometry asks for no frame");
    wl_output_send_scale(output, 0);
    wl_output_send_done(output);
    compositor.take();
    expectSize(compositor, 400, 300, 1, "The scale is at least 1");
}

void surfaceWithoutBufferScaleStaysAtOne() {
    FakeCompositor compositor({.compositor = 2, .fractionalScale = 0});
    compositor.open();
    wl_surface_send_enter(compositor.surface(), addOutput(compositor, "two", 2));
    compositor.take();
    expectSize(compositor, 400, 300, 1, "A surface that cannot scale its buffer keeps scale 1");
    check(compositor.bufferScales.empty(), "And is not asked to");
}

wl_resource* fractionalScale(FakeCompositor& compositor) { return compositor.resource("wp_fractional_scale_v1"); }
void sendFraction(FakeCompositor& compositor, std::uint32_t scale) {
    wp_fractional_scale_v1_send_preferred_scale(fractionalScale(compositor), scale);
}

void fractionalScaleWins() {
    FakeCompositor compositor;
    compositor.open(101, 99);
    auto* output = addOutput(compositor, "two", 2);
    wl_surface_send_enter(compositor.surface(), output);
    compositor.take();
    expectSize(compositor, 202, 198, 2, "The integer scale until a fraction arrives");
    check(compositor.destinations.empty(), "No viewport destination without a fraction");
    sendFraction(compositor, 150);
    expectKinds(compositor.take(), {Kind::redraw}, "The fraction rescales");
    expectSize(compositor, 126, 124, 1.25f, "150/120 of each side, rounded to whole pixels");
    compositor.pump();
    check(compositor.destinations == std::vector<std::pair<int, int>>{{101, 99}},
          "The viewport keeps the surface at its logical size");
    check(compositor.bufferScales == std::vector<int>{2, 1}, "The buffer scale returns to 1");
    sendFraction(compositor, 150);
    preferredScale(compositor, 3);
    expectSilence(compositor, "The same fraction, or an integer preference, asks for nothing");
    expectSize(compositor, 126, 124, 1.25f, "The fraction still wins");
    sendFraction(compositor, 0);
    expectSilence(compositor, "A zero fraction is ignored");
    expectSize(compositor, 126, 124, 1.25f, "The state is kept");
    compositor.configure(200, 100);
    expectKinds(compositor.take(), {Kind::redraw}, "A resize asks for a frame");
    expectSize(compositor, 250, 125, 1.25f, "The new size at the same fraction");
    compositor.pump();
    check(compositor.destinations.size() == 2 && compositor.destinations.back() == std::pair{200, 100},
          "The viewport follows the logical size");
}

void firstViewportDestinationAsksForAFrame() {
    FakeCompositor compositor;
    compositor.open();
    compositor.take();
    sendFraction(compositor, 120);
    expectKinds(compositor.take(), {Kind::redraw}, "A new viewport destination needs a commit");
    expectSize(compositor, 400, 300, 1, "Scale 1 leaves the pixels alone");
    sendFraction(compositor, 120);
    expectSilence(compositor, "Unchanged geometry and viewport ask for nothing");
}

void fractionalScalingNeedsBothGlobals() {
    for (const auto& globals : {test::WaylandGlobals{.fractionalScale = 0}, test::WaylandGlobals{.viewporter = 0}}) {
        FakeCompositor compositor(globals);
        compositor.open();
        check(!compositor.alive("wp_fractional_scale_v1") && !compositor.alive("wp_viewport"),
              "Neither object is created without both globals");
    }
}

// ---- registry ----

void globalsAreBoundAtSupportedVersions() {
    FakeCompositor compositor({.compositor = 99, .shell = 99, .seat = 99, .output = 99, .fractionalScale = 99,
                               .viewporter = 99, .textInput = 99, .dataDeviceManager = 99});
    compositor.announceUnknown("unknown");
    compositor.open();
    check(compositor.boundVersion("wl_compositor") == 6, "wl_compositor is capped at 6");
    check(compositor.boundVersion("xdg_wm_base") ==
          static_cast<std::uint32_t>(std::min(xdg_wm_base_interface.version, 6)), "xdg_wm_base is capped");
    check(compositor.boundVersion("wl_seat") == 8, "wl_seat is capped at 8");
    check(compositor.boundVersion("wl_output") == 2, "wl_output is bound at 2");
    check(compositor.boundVersion("wl_data_device_manager") == 3, "wl_data_device_manager is capped at 3");
    check(compositor.boundVersion("wp_viewporter") == 1 &&
          compositor.boundVersion("wp_fractional_scale_manager_v1") == 1 &&
          compositor.boundVersion("zwp_text_input_manager_v3") == 1, "The other managers are bound at 1");
    check(compositor.boundVersion("unknown") == 0, "An unknown interface is not bound");
    compositor.announce("seat.second", &wl_seat_interface, 8);
    compositor.pump();
    compositor.pump();
    check(compositor.boundVersion("seat.second") == 0, "Only the first seat is used");
}

void olderGlobalsKeepTheirVersionOrAreSkipped() {
    FakeCompositor compositor({.compositor = 4, .shell = 1, .seat = 4, .output = 1});
    compositor.open();
    check(compositor.boundVersion("wl_compositor") == 4 && compositor.boundVersion("xdg_wm_base") == 1,
          "An older version is bound as announced");
    check(compositor.boundVersion("wl_seat") == 0, "A wl_seat older than 5 is unsupported");
    check(compositor.boundVersion("wl_output") == 0, "A wl_output older than 2 is unsupported");
}

void removedOutputStopsCounting() {
    FakeCompositor compositor({.fractionalScale = 0});
    compositor.announceUnknown("unknown");
    compositor.open();
    wl_surface_send_enter(compositor.surface(), addOutput(compositor, "two", 2));
    compositor.take();
    compositor.withdraw("unknown");
    expectSilence(compositor, "Removing a global the window does not know changes nothing");
    expectSize(compositor, 800, 600, 2, "The scale is kept");
    compositor.withdraw("two");
    expectKinds(compositor.take(), {Kind::redraw}, "Removing a known output rescales");
    expectSize(compositor, 400, 300, 1, "The removed output no longer counts");
}
}

// Legacy case: keys need a keymap
TEST(WaylandWindow, keysNeedAKeymap) {
    keysNeedAKeymap();
}

// Legacy case: keyboard focus is reported
TEST(WaylandWindow, keyboardFocusIsReported) {
    keyboardFocusIsReported();
}

// Legacy case: press and release carry text and serial
TEST(WaylandWindow, pressAndReleaseCarryTextAndSerial) {
    pressAndReleaseCarryTextAndSerial();
}

// Legacy case: modifiers change the key
TEST(WaylandWindow, modifiersChangeTheKey) {
    modifiersChangeTheKey();
}

// Legacy case: held key repeats
TEST(WaylandWindow, heldKeyRepeats) {
    heldKeyRepeats();
}

// Legacy case: repeat waits for its delay
TEST(WaylandWindow, repeatWaitsForItsDelay) {
    repeatWaitsForItsDelay();
}

// Legacy case: repeat stops
TEST(WaylandWindow, repeatStops) {
    repeatStops();
}

// Legacy case: pointer position keeps its precision
TEST(WaylandWindow, pointerPositionKeepsItsPrecision) {
    pointerPositionKeepsItsPrecision();
}

// Legacy case: buttons carry shift and serial
TEST(WaylandWindow, buttonsCarryShiftAndSerial) {
    buttonsCarryShiftAndSerial();
}

// Legacy case: scroll is sent at the frame
TEST(WaylandWindow, scrollIsSentAtTheFrame) {
    scrollIsSentAtTheFrame();
}

// Legacy case: scroll carries the remainder
TEST(WaylandWindow, scrollCarriesTheRemainder) {
    scrollCarriesTheRemainder();
}

// Legacy case: discrete steps replace the distance
TEST(WaylandWindow, discreteStepsReplaceTheDistance) {
    discreteStepsReplaceTheDistance();
}

// Legacy case: value120 replaces the distance
TEST(WaylandWindow, value120ReplacesTheDistance) {
    value120ReplacesTheDistance();
}

// Legacy case: scroll is scaled and shifted
TEST(WaylandWindow, scrollIsScaledAndShifted) {
    scrollIsScaledAndShifted();
}

// Legacy case: leaving drops scroll
TEST(WaylandWindow, leavingDropsScroll) {
    leavingDropsScroll();
}

// Legacy case: keyboard comes and goes
TEST(WaylandWindow, keyboardComesAndGoes) {
    keyboardComesAndGoes();
}

// Legacy case: pointer comes and goes
TEST(WaylandWindow, pointerComesAndGoes) {
    pointerComesAndGoes();
}

// Legacy case: initial configure sizes the window
TEST(WaylandWindow, initialConfigureSizesTheWindow) {
    initialConfigureSizesTheWindow();
}

// Legacy case: size applies at the surface configure
TEST(WaylandWindow, sizeAppliesAtTheSurfaceConfigure) {
    sizeAppliesAtTheSurfaceConfigure();
}

#ifdef XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION

// Legacy case: suspension hides the window
TEST(WaylandWindow, suspensionHidesTheWindow) {
    suspensionHidesTheWindow();
}

// Legacy case: discarded frame keeps its geometry change
TEST(WaylandWindow, discardedFrameKeepsItsGeometryChange) {
    discardedFrameKeepsItsGeometryChange();
}

#endif

// Legacy case: ping is answered
TEST(WaylandWindow, pingIsAnswered) {
    pingIsAnswered();
}

// Legacy case: frame done clears the callback
TEST(WaylandWindow, frameDoneClearsTheCallback) {
    frameDoneClearsTheCallback();
}

// Legacy case: resized frame without caret asks for nothing
TEST(WaylandWindow, resizedFrameWithoutCaretAsksForNothing) {
    resizedFrameWithoutCaretAsksForNothing();
}

// Legacy case: surface takes the largest output scale
TEST(WaylandWindow, surfaceTakesTheLargestOutputScale) {
    surfaceTakesTheLargestOutputScale();
}

// Legacy case: preferred integer scale wins
TEST(WaylandWindow, preferredIntegerScaleWins) {
    preferredIntegerScaleWins();
}

// Legacy case: output scale applies at done
TEST(WaylandWindow, outputScaleAppliesAtDone) {
    outputScaleAppliesAtDone();
}

// Legacy case: surface without buffer scale stays at one
TEST(WaylandWindow, surfaceWithoutBufferScaleStaysAtOne) {
    surfaceWithoutBufferScaleStaysAtOne();
}

// Legacy case: fractional scale wins
TEST(WaylandWindow, fractionalScaleWins) {
    fractionalScaleWins();
}

// Legacy case: first viewport destination asks for a frame
TEST(WaylandWindow, firstViewportDestinationAsksForAFrame) {
    firstViewportDestinationAsksForAFrame();
}

// Legacy case: fractional scaling needs both globals
TEST(WaylandWindow, fractionalScalingNeedsBothGlobals) {
    fractionalScalingNeedsBothGlobals();
}

// Legacy case: globals are bound at supported versions
TEST(WaylandWindow, globalsAreBoundAtSupportedVersions) {
    globalsAreBoundAtSupportedVersions();
}

// Legacy case: older globals keep their version or are skipped
TEST(WaylandWindow, olderGlobalsKeepTheirVersionOrAreSkipped) {
    olderGlobalsKeepTheirVersionOrAreSkipped();
}

// Legacy case: removed output stops counting
TEST(WaylandWindow, removedOutputStopsCounting) {
    removedOutputStopsCounting();
}
