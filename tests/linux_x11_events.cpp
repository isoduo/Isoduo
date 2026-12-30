#include <gtest/gtest.h>
// The XEvent translation of the X11 window (#326). Each case queues events with XPutBackEvent and reads them back
// through LinuxWindow::poll(). It rewrites the root window's resources, so it needs a server of its own
// (tests/xvfb_session.cmake).
#include "check.hpp"
#include "linux_window.hpp"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cstdlib>
#include <string_view>

using namespace isoduo;
using detail::LinuxWindow;
using detail::NativeEvent;
using test::check;
using Kind = NativeEvent::Kind;
using Events = std::vector<NativeEvent>;
// isoduo::KeyPress, whose name Xlib takes over with a macro.
using Stroke = decltype(NativeEvent::key);

namespace {
NativeEvent event(Kind kind) { return NativeEvent(kind); }
NativeEvent at(Kind kind, int x, int y, bool shift = false) {
    NativeEvent result(kind);
    result.x = x;
    result.y = y;
    result.shift = shift;
    return result;
}
NativeEvent scrolled(Kind kind, int amount, bool shift = false) {
    auto result = at(kind, 30, 40, shift);
    result.amount = amount;
    return result;
}
NativeEvent focus(bool focused) {
    NativeEvent result(Kind::focus);
    result.focused = focused;
    return result;
}
NativeEvent visibility(bool visible) {
    NativeEvent result(Kind::visibility);
    result.visible = visible;
    return result;
}
NativeEvent keyDown(Stroke key, std::u16string text = {}) {
    NativeEvent result(Kind::keyDown);
    result.key = key;
    result.text = std::move(text);
    return result;
}
NativeEvent keyUp(Stroke key) {
    NativeEvent result(Kind::keyUp);
    result.key = key;
    return result;
}
constexpr Stroke plainA{Key::other, false, false, false, u'A'};
constexpr Stroke repeatedA{Key::other, false, false, true, u'A'};

bool same(const NativeEvent& a, const NativeEvent& b) {
    return a.kind == b.kind && a.x == b.x && a.y == b.y && a.amount == b.amount && a.focused == b.focused &&
        a.visible == b.visible && a.shift == b.shift && a.key.key == b.key.key && a.key.shift == b.key.shift &&
        a.key.ctrl == b.key.ctrl && a.key.repeat == b.key.repeat && a.key.letter == b.key.letter && a.text == b.text &&
        !a.inputSerial && !a.clipboard && !a.ime;
}
void print(const char* label, const Events& events) {
    std::cout << "  " << label << ':';
    for (const auto& e : events) {
        std::cout << " {kind " << static_cast<int>(e.kind) << " at " << e.x << ',' << e.y << " amount " << e.amount
                  << " flags " << e.focused << e.visible << e.shift << " key " << static_cast<int>(e.key.key) << ' '
                  << e.key.shift << e.key.ctrl << e.key.repeat << " letter " << static_cast<int>(e.key.letter)
                  << " text";
        for (const auto unit : e.text) std::cout << ' ' << static_cast<int>(unit);
        std::cout << '}';
    }
    std::cout << '\n';
}
void expect(const Events& actual, const Events& expected, const char* expectation) {
    bool equal = actual.size() == expected.size();
    for (std::size_t i = 0; equal && i < actual.size(); ++i) equal = same(actual[i], expected[i]);
    if (!equal) {
        print("expected", expected);
        print("actual", actual);
    }
    check(equal, expectation);
}

// A connection of the test's own, for the root window resources the window reads its scale from.
class Resources {
public:
    Resources() : display_(XOpenDisplay(nullptr)) { check(display_, "The test session has an X server"); }
    ~Resources() { XCloseDisplay(display_); }
    void set(std::string_view value) {
        XChangeProperty(display_, RootWindow(display_, 0), XA_RESOURCE_MANAGER, XA_STRING, 8, PropModeReplace,
            reinterpret_cast<const unsigned char*>(value.data()), static_cast<int>(value.size()));
        XSync(display_, False);
    }
    void clear() {
        XDeleteProperty(display_, RootWindow(display_, 0), XA_RESOURCE_MANAGER);
        XSync(display_, False);
    }

private:
    Display* display_;
};

struct Host {
    Resources resources;
    std::unique_ptr<LinuxWindow> window;
    Display* display = nullptr;
    Window id = 0, root = 0;

    explicit Host(std::string_view initialResources = {}) {
        if (initialResources.empty()) resources.clear();
        else resources.set(initialResources);
        DesktopConfig config;
        config.width = 320;
        config.height = 240;
        config.renderBackend = RenderBackendKind::vulkan;  // the window alone needs no graphics context
        window = detail::makeX11Window(config);
        display = static_cast<Display*>(window->reference().display);
        id = static_cast<Window>(window->reference().windowId);
        root = RootWindow(display, 0);
        window->detectableRepeatForTest(true);
        settle();
    }
    // Drops whatever the server sent while the case was being set up.
    void settle() {
        XSync(display, True);
        window->events.clear();
    }
    // Returns everything the window reports for these events, in order. An empty queue afterwards shows that
    // ignored events were read too.
    Events deliver(std::vector<XEvent> input) {
        for (auto next = input.rbegin(); next != input.rend(); ++next) XPutBackEvent(display, &*next);
        Events result;
        for (int polls = 0; XEventsQueued(display, QueuedAlready); ++polls) {
            check(polls < 1000, "The window consumes its queue");
            check(window->poll(0), "The connection stays usable");
            result.insert(result.end(), window->events.begin(), window->events.end());
            window->events.clear();
        }
        return result;
    }

    XEvent blank(int type, Window target) const {
        XEvent result{};
        result.xany.type = type;
        result.xany.display = display;
        result.xany.window = target;
        return result;
    }
    XEvent blank(int type) const { return blank(type, id); }
    unsigned code(KeySym symbol) const {
        const auto result = XKeysymToKeycode(display, symbol);
        check(result != 0, "The server's keymap has the key");
        return result;
    }
    XEvent key(int type, KeySym symbol, unsigned state = 0, Time time = 100) const {
        auto result = blank(type);
        result.xkey.root = root;
        result.xkey.keycode = code(symbol);
        result.xkey.state = state;
        result.xkey.time = time;
        result.xkey.same_screen = True;
        return result;
    }
    XEvent press(KeySym symbol, unsigned state = 0, Time time = 100) const { return key(KeyPress, symbol, state, time); }
    XEvent release(KeySym symbol, unsigned state = 0, Time time = 100) const {
        return key(KeyRelease, symbol, state, time);
    }
    XEvent button(int type, unsigned number, unsigned state = 0) const {
        auto result = blank(type);
        result.xbutton.root = root;
        result.xbutton.x = 30;
        result.xbutton.y = 40;
        result.xbutton.button = number;
        result.xbutton.state = state;
        result.xbutton.same_screen = True;
        return result;
    }
    XEvent motion(int x, int y) const {
        auto result = blank(MotionNotify);
        result.xmotion.x = x;
        result.xmotion.y = y;
        return result;
    }
    XEvent crossing(int type, int x, int y) const {
        auto result = blank(type);
        result.xcrossing.x = x;
        result.xcrossing.y = y;
        return result;
    }
    XEvent keymap(std::initializer_list<KeySym> held) const {
        auto result = blank(KeymapNotify, 0);
        for (const auto symbol : held) {
            const auto keycode = code(symbol);
            result.xkeymap.key_vector[keycode / 8] |= static_cast<char>(1u << (keycode % 8));
        }
        return result;
    }
    XEvent configure(int width, int height) const {
        auto result = blank(ConfigureNotify);
        result.xconfigure.window = result.xconfigure.event;
        result.xconfigure.width = width;
        result.xconfigure.height = height;
        return result;
    }
    XEvent visibilityChange(int state) const {
        auto result = blank(VisibilityNotify);
        result.xvisibility.state = state;
        return result;
    }
    XEvent closeRequest() const {
        auto result = blank(ClientMessage);
        result.xclient.message_type = XInternAtom(display, "WM_PROTOCOLS", False);
        result.xclient.format = 32;
        result.xclient.data.l[0] = static_cast<long>(XInternAtom(display, "WM_DELETE_WINDOW", False));
        return result;
    }
    XEvent property(Window target, Atom atom) const {
        auto result = blank(PropertyNotify, target);
        result.xproperty.atom = atom;
        result.xproperty.state = PropertyNewValue;
        return result;
    }
};

void keysReportModifiersAndText() {
    Host host;
    expect(host.deliver({host.press(XK_a), host.release(XK_a)}), {keyDown(plainA, u"a"), keyUp(plainA)},
           "A printable key has text on the press only");
    const Stroke shifted{Key::other, true, false, false, u'A'};
    expect(host.deliver({host.press(XK_a, ShiftMask), host.release(XK_a, ShiftMask)}),
           {keyDown(shifted, u"A"), keyUp(shifted)}, "Shift is reported and shifts the text");
    const Stroke chord{Key::other, false, true, false, u'A'};
    expect(host.deliver({host.press(XK_a, ControlMask), host.release(XK_a, ControlMask)}),
           {keyDown(chord), keyUp(chord)}, "A Ctrl chord has no text");
    expect(host.deliver({host.press(XK_a, Mod1Mask), host.release(XK_a, Mod1Mask)}), {keyUp(plainA)},
           "An Alt chord is left to the window manager");
    const Stroke space{Key::space};
    expect(host.deliver({host.press(XK_space), host.release(XK_space)}), {keyDown(space, u" "), keyUp(space)},
           "Space is a key with text");
    const Stroke left{Key::left};
    expect(host.deliver({host.press(XK_Left), host.release(XK_Left)}), {keyDown(left), keyUp(left)},
           "An arrow key has no text");
    expect(host.deliver({host.press(XK_Shift_L), host.release(XK_Shift_L, ShiftMask)}),
           {keyUp({Key::other, true})}, "A modifier press is not dispatched; its release is");
    const Stroke alt{Key::alt};
    expect(host.deliver({host.press(XK_Alt_L), host.release(XK_Alt_L)}), {keyDown(alt), keyUp(alt)},
           "Alt alone is a key");
}

void heldKeysRepeatUntilReleased() {
    Host host;
    expect(host.deliver({host.press(XK_a), host.press(XK_a), host.press(XK_b), host.press(XK_a)}),
           {keyDown(plainA, u"a"), keyDown(repeatedA, u"a"), keyDown({Key::other, false, false, false, u'B'}, u"b"),
            keyDown(repeatedA, u"a")},
           "Only a key already down repeats");
    expect(host.deliver({host.release(XK_a), host.press(XK_a)}), {keyUp(plainA), keyDown(plainA, u"a")},
           "A press after a release is a first press");
}

void detectableRepeatKeepsEveryRelease() {
    Host host;
    expect(host.deliver({host.press(XK_a), host.release(XK_a, 0, 200), host.press(XK_a, 0, 200)}),
           {keyDown(plainA, u"a"), keyUp(plainA), keyDown(plainA, u"a")},
           "With detectable auto repeat a release is always real");
}

void compatibleRepeatDropsThePairedRelease() {
    Host host;
    host.window->detectableRepeatForTest(false);
    expect(host.deliver({host.press(XK_a), host.release(XK_a, 0, 200), host.press(XK_a, 0, 200),
                         host.release(XK_a, 0, 300)}),
           {keyDown(plainA, u"a"), keyDown(repeatedA, u"a"), keyUp(plainA)},
           "A release paired with a press is auto repeat");

    const Stroke b{Key::other, false, false, false, u'B'};
    expect(host.deliver({host.release(XK_a, 0, 400), host.press(XK_a, 0, 401)}),
           {keyUp(plainA), keyDown(plainA, u"a")}, "A later press keeps the release");
    host.deliver({host.release(XK_a)});
    expect(host.deliver({host.release(XK_a, 0, 500), host.press(XK_b, 0, 500)}), {keyUp(plainA), keyDown(b, u"b")},
           "Another key keeps the release");
    auto elsewhere = host.press(XK_a, 0, 600);
    elsewhere.xkey.window = host.root;
    expect(host.deliver({host.release(XK_a, 0, 600), elsewhere}), {keyUp(plainA)},
           "A press for another window keeps the release");
    expect(host.deliver({host.release(XK_a, 0, 700), host.release(XK_a, 0, 700)}), {keyUp(plainA), keyUp(plainA)},
           "Only a press pairs with a release");
    expect(host.deliver({host.release(XK_a, 0, 800)}), {keyUp(plainA)}, "A release with nothing behind it is kept");
}

void focusChangesAreReportedAndForgetKeys() {
    Host host;
    expect(host.deliver({host.blank(FocusIn), host.blank(FocusOut)}), {focus(true), focus(false)},
           "Focus is reported as it changes");
    expect(host.deliver({host.press(XK_a), host.blank(FocusOut), host.press(XK_a)}),
           {keyDown(plainA, u"a"), focus(false), keyDown(plainA, u"a")}, "Losing focus forgets the held keys");
}

void theFirstKeymapAfterFocusIsAdopted() {
    Host host;
    expect(host.deliver({host.blank(FocusIn), host.keymap({XK_a}), host.press(XK_a)}),
           {focus(true), keyDown(repeatedA, u"a")}, "A key held while focus arrives repeats");
    host.deliver({host.blank(FocusOut)});
    expect(host.deliver({host.blank(FocusIn), host.keymap({}), host.keymap({XK_a}), host.press(XK_a)}),
           {focus(true), keyDown(plainA, u"a")}, "A second keymap is ignored");
    host.deliver({host.blank(FocusOut)});
    expect(host.deliver({host.keymap({XK_a}), host.press(XK_a)}), {keyDown(plainA, u"a")},
           "A keymap without a focus change is ignored");
    host.deliver({host.blank(FocusOut)});
    expect(host.deliver({host.blank(FocusIn), host.blank(FocusOut), host.keymap({XK_a}), host.press(XK_a)}),
           {focus(true), focus(false), keyDown(plainA, u"a")}, "Losing focus cancels the pending keymap");
}

void buttonsReportPressAndRelease() {
    Host host;
    for (const bool shift : {false, true}) {
        const unsigned state = shift ? ShiftMask : 0;
        expect(host.deliver({host.button(ButtonPress, Button1, state), host.button(ButtonRelease, Button1, state),
                             host.button(ButtonPress, Button3, state), host.button(ButtonRelease, Button3, state)}),
               {at(Kind::press, 30, 40, shift), at(Kind::release, 30, 40, shift), at(Kind::rightPress, 30, 40, shift),
                at(Kind::rightRelease, 30, 40, shift)},
               "The left and right buttons report position and Shift");
    }
    std::vector<XEvent> ignored;
    for (const unsigned number : {2u, 8u, 9u})
        for (const int type : {ButtonPress, ButtonRelease}) ignored.push_back(host.button(type, number));
    for (const unsigned number : {4u, 5u, 6u, 7u}) ignored.push_back(host.button(ButtonRelease, number));
    expect(host.deliver(ignored), {}, "Other buttons and wheel releases report nothing");
}

// X11 buttons 4 to 7 are wheel up, down, left and right; a step is 48 DIP.
void wheelButtonsScrollByTheScaledStep() {
    const struct { const char* resources; int step; } scales[] = {
        {"", 48}, {"Xft.dpi:\t192\n", 96}, {"Xft.dpi:\t101.5\n", 51}};
    for (const auto& [resources, step] : scales) {
        Host host(resources);
        for (const bool shift : {false, true}) {
            const unsigned state = shift ? ShiftMask : 0;
            expect(host.deliver({host.button(ButtonPress, 4, state), host.button(ButtonPress, 5, state),
                                 host.button(ButtonPress, 6, state), host.button(ButtonPress, 7, state)}),
                   {scrolled(Kind::wheel, step, shift), scrolled(Kind::wheel, -step, shift),
                    scrolled(Kind::horizontalWheel, -step, shift), scrolled(Kind::horizontalWheel, step, shift)},
                   "Each wheel button scrolls its own axis and direction");
        }
    }
}

void thePointerMovesAndLeaves() {
    Host host;
    expect(host.deliver({host.crossing(EnterNotify, 11, 12), host.motion(13, 14), host.crossing(LeaveNotify, 15, 16)}),
           {at(Kind::motion, 11, 12), at(Kind::motion, 13, 14), event(Kind::leave)},
           "Entering and moving report the position; leaving reports only that");
}

void onlyTheDeleteProtocolRequestsClose() {
    Host host;
    expect(host.deliver({host.closeRequest()}), {event(Kind::close)}, "WM_DELETE_WINDOW requests a close");
    auto otherType = host.closeRequest();
    otherType.xclient.message_type = XInternAtom(host.display, "_NET_WM_PING", False);
    auto otherProtocol = host.closeRequest();
    otherProtocol.xclient.data.l[0] = static_cast<long>(XInternAtom(host.display, "WM_TAKE_FOCUS", False));
    auto format8 = host.closeRequest(), format16 = host.closeRequest();
    format8.xclient.format = 8;
    format16.xclient.format = 16;
    expect(host.deliver({otherType, otherProtocol, format8, format16}), {}, "Unrelated messages do not close");
}

void configureAndExposeAskForRedraw() {
    Host host;
    XResizeWindow(host.display, host.id, 500, 300);
    host.settle();
    expect(host.deliver({host.configure(500, 300)}), {event(Kind::redraw)}, "A new size is redrawn");
    check(host.window->geometry().width == 500 && host.window->geometry().height == 300, "The size is updated");
    expect(host.deliver({host.blank(Expose)}), {event(Kind::redraw)}, "Exposed contents are redrawn");
}

void destructionForgetsTheNativeWindow() {
    Host host;
    check(host.window->screenOrigin().has_value(), "A live window has a screen position");
    auto destroy = host.blank(DestroyNotify);
    destroy.xdestroywindow.window = host.id;
    expect(host.deliver({destroy}), {event(Kind::destroyed)}, "Destruction is reported");
    check(!host.window->screenOrigin(), "The window id is cleared");
    expect(host.deliver({host.blank(Expose)}), {}, "Nothing more is read for the destroyed window");
}

void mappingReportsVisibilityAndReadsTheSize() {
    Host host;
    // As a window manager does while handling the map request. The ConfigureNotify this causes is dropped.
    XResizeWindow(host.display, host.id, 410, 290);
    host.settle();
    check(host.window->geometry().width == 320 && host.window->geometry().height == 240, "The old size is cached");
    expect(host.deliver({host.blank(MapNotify)}), {visibility(true)}, "A mapped window is visible");
    check(host.window->geometry().width == 410 && host.window->geometry().height == 290, "The actual size is read");
    check(host.window->prepareFrame(), "A mapped window takes frames");
    host.settle();
    expect(host.deliver({host.blank(UnmapNotify)}), {visibility(false)}, "An unmapped window is hidden");
    check(!host.window->prepareFrame(), "An unmapped window takes no frames");
}

void onlyFullObscuringHides() {
    Host host;
    expect(host.deliver({host.visibilityChange(VisibilityFullyObscured),
                         host.visibilityChange(VisibilityPartiallyObscured),
                         host.visibilityChange(VisibilityUnobscured)}),
           {visibility(false), visibility(true), visibility(true)}, "Only a fully obscured window is hidden");
}

void resourceChangesRescale() {
    Host host;
    const auto notice = host.property(host.root, XA_RESOURCE_MANAGER);
    const auto change = [&](std::string_view value) {
        host.resources.set(value);
        host.settle();  // the server's own notification is replaced by the queued one
    };
    change("Xft.dpi:\t192\n");
    expect(host.deliver({host.property(host.root, XA_WM_NAME), host.property(host.id, XA_RESOURCE_MANAGER)}), {},
           "Another property or another window does not rescale");
    check(host.window->geometry().scale == 1.f, "The scale is unread");
    expect(host.deliver({notice}), {event(Kind::redraw)}, "A new scale is redrawn");
    check(host.window->geometry().scale == 2.f, "The scale is updated");
    change("Xft.dpi:\t192\nXft.antialias:\t1\n");
    expect(host.deliver({notice}), {}, "An unchanged scale asks for nothing");
    check(host.window->geometry().scale == 2.f, "The scale is kept");
    host.resources.clear();
    host.settle();
    expect(host.deliver({notice}), {event(Kind::redraw)}, "Removing the resources restores the default scale");
    check(host.window->geometry().scale == 1.f, "The default scale is restored");
}

void eventsForOtherWindowsAreIgnored() {
    Host host;
    const Window other = XCreateSimpleWindow(host.display, host.root, 0, 0, 10, 10, 0, 0, 0);
    host.settle();
    host.deliver({host.press(XK_a)});
    auto destroy = host.blank(DestroyNotify);
    destroy.xdestroywindow.window = host.id;
    std::vector<XEvent> input{
        host.press(XK_a), host.release(XK_a), host.button(ButtonPress, Button1), host.button(ButtonRelease, Button1),
        host.button(ButtonPress, 4), host.motion(1, 2), host.crossing(EnterNotify, 1, 2),
        host.crossing(LeaveNotify, 1, 2), host.blank(FocusIn), host.blank(FocusOut), host.closeRequest(),
        host.configure(500, 300), host.blank(Expose), destroy, host.blank(MapNotify), host.blank(UnmapNotify),
        host.visibilityChange(VisibilityFullyObscured)};
    for (auto& next : input) next.xany.window = other;
    expect(host.deliver(input), {}, "Another window's events are not this window's");
    check(host.window->geometry().width == 320 && host.window->screenOrigin().has_value(), "The window is unchanged");
    expect(host.deliver({host.press(XK_a)}), {keyDown(repeatedA, u"a")}, "The held keys are unchanged");
}
}

// Legacy case: keys report modifiers and text
TEST(LinuxX11Events, keysReportModifiersAndText) {
    keysReportModifiersAndText();
}

// Legacy case: held keys repeat until released
TEST(LinuxX11Events, heldKeysRepeatUntilReleased) {
    heldKeysRepeatUntilReleased();
}

// Legacy case: detectable auto repeat keeps every release
TEST(LinuxX11Events, detectableRepeatKeepsEveryRelease) {
    detectableRepeatKeepsEveryRelease();
}

// Legacy case: compatible auto repeat drops the paired release
TEST(LinuxX11Events, compatibleRepeatDropsThePairedRelease) {
    compatibleRepeatDropsThePairedRelease();
}

// Legacy case: focus changes are reported and forget keys
TEST(LinuxX11Events, focusChangesAreReportedAndForgetKeys) {
    focusChangesAreReportedAndForgetKeys();
}

// Legacy case: the first keymap after focus is adopted
TEST(LinuxX11Events, theFirstKeymapAfterFocusIsAdopted) {
    theFirstKeymapAfterFocusIsAdopted();
}

// Legacy case: buttons report press and release
TEST(LinuxX11Events, buttonsReportPressAndRelease) {
    buttonsReportPressAndRelease();
}

// Legacy case: wheel buttons scroll by the scaled step
TEST(LinuxX11Events, wheelButtonsScrollByTheScaledStep) {
    wheelButtonsScrollByTheScaledStep();
}

// Legacy case: the pointer moves and leaves
TEST(LinuxX11Events, thePointerMovesAndLeaves) {
    thePointerMovesAndLeaves();
}

// Legacy case: only the delete protocol requests close
TEST(LinuxX11Events, onlyTheDeleteProtocolRequestsClose) {
    onlyTheDeleteProtocolRequestsClose();
}

// Legacy case: configure and expose ask for a redraw
TEST(LinuxX11Events, configureAndExposeAskForRedraw) {
    configureAndExposeAskForRedraw();
}

// Legacy case: destruction forgets the native window
TEST(LinuxX11Events, destructionForgetsTheNativeWindow) {
    destructionForgetsTheNativeWindow();
}

// Legacy case: mapping reports visibility and reads the size
TEST(LinuxX11Events, mappingReportsVisibilityAndReadsTheSize) {
    mappingReportsVisibilityAndReadsTheSize();
}

// Legacy case: only full obscuring hides
TEST(LinuxX11Events, onlyFullObscuringHides) {
    onlyFullObscuringHides();
}

// Legacy case: resource changes rescale
TEST(LinuxX11Events, resourceChangesRescale) {
    resourceChangesRescale();
}

// Legacy case: events for other windows are ignored
TEST(LinuxX11Events, eventsForOtherWindowsAreIgnored) {
    eventsForOtherWindowsAreIgnored();
}

int main(int argc, char** argv) {
    // The case inventory lists the cases without any of the setup below.
    if (argc == 2 && std::string_view(argv[1]) == "--gtest_list_tests") {
        testing::InitGoogleTest(&argc, argv);
        return RUN_ALL_TESTS();
    }
    if (!std::getenv("ISODUO_ISOLATED_X11")) {
        std::cout << "Run through CTest (tests/xvfb_session.cmake): this test rewrites the X server's resources\n";
        return 1;
    }
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
