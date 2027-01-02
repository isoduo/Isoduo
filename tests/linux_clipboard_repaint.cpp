// A clipboard result must reach the screen without further input. Each case runs the
// production desktop host, presses Ctrl+V or Ctrl+X, holds the clipboard peer's answer back until the frame of that key
// press is on screen, and then sends nothing more.
//
// So must a text the application sets itself (#254): that case presses nothing and posts the edit once the window idles.
//
// The test looks at the host each time it is about to wait for events, never at the clock: once the field holds the
// result, a frame showing it must have been presented. A posted empty function, which invalidates nothing, lets the
// host finish any frame it was already owed before the second look.
//
// The argument picks the backend. x11 needs a server of its own (tests/xvfb_session.cmake); the other client is a
// thread with a second connection. wayland needs no compositor: tests/wayland_compositor_fixture.hpp serves one from a
// second thread.
#include "wayland_compositor_fixture.hpp"
#include "core_types.hpp"
#include "desktop_linux_test.hpp"
#include "isoduo/desktop.hpp"
#include "utf.hpp"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#undef Status  // Xlib's name for int; isoduo::Status is meant below
#include <linux/input-event-codes.h>
#include <chrono>
#include <fcntl.h>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <poll.h>

using namespace isoduo;
using detail::LinuxDesktopTest;
using test::check;

namespace {
enum class Action { paste, cut, failedPaste, postedEdit, postedError };
// Whether the field's source reports the write-back itself. A field takes a paste or a cut only with a connected write.
enum class Binding { silent, notifying };
constexpr std::u16string_view original = u"replace me";
constexpr std::u16string_view pasted = u"pasted text";
constexpr std::string_view pastedBytes = "pasted text";
constexpr std::string_view cutCharacter = "pasted \xe7";  // ends inside a three-byte character

// The other side of the clipboard, and the keyboard.
class Peer {
public:
    virtual ~Peer() = default;
    // False while the host has no keyboard yet; call again after its next poll.
    virtual bool pressControl(const Desktop& desktop) = 0;
    // Whether the host's clipboard request has arrived, so that release() can answer it.
    virtual bool asked() = 0;
    virtual void release() = 0;
};

// Owns CLIPBOARD on a connection and thread of its own. A request waits until release().
class X11Peer : public Peer {
public:
    X11Peer(Action action) : action_(action), display_(XOpenDisplay(nullptr)) {
        check(display_, "The test session has an X server");
        window_ = XCreateSimpleWindow(display_, DefaultRootWindow(display_), 0, 0, 1, 1, 0, 0, 0);
        if (action_ != Action::cut) {
            XSetSelectionOwner(display_, atom("CLIPBOARD"), window_, CurrentTime);
            check(XGetSelectionOwner(display_, atom("CLIPBOARD")) == window_, "The peer owns CLIPBOARD");
        }
        XSync(display_, False);
        thread_ = std::thread([this] { serve(); });
    }
    ~X11Peer() override {
        release();
        {
            std::lock_guard lock(send_);
            XEvent stop{};
            stop.type = ClientMessage;
            stop.xclient.window = window_;
            stop.xclient.format = 32;
            XSendEvent(display_, window_, False, NoEventMask, &stop);
            XFlush(display_);
        }
        thread_.join();
        XCloseDisplay(display_);
    }
    bool pressControl(const Desktop& desktop) override {
        const auto target = static_cast<Window>(desktop.nativeWindow()->windowId);
        std::lock_guard lock(send_);
        for (const int type : {KeyPress, KeyRelease}) {
            XEvent event{};
            event.xkey.type = type;
            event.xkey.display = display_;
            event.xkey.window = target;
            event.xkey.root = DefaultRootWindow(display_);
            event.xkey.state = ControlMask;
            event.xkey.same_screen = True;
            event.xkey.keycode = XKeysymToKeycode(display_, action_ == Action::cut ? XK_x : XK_v);
            XSendEvent(display_, target, False, type == KeyPress ? KeyPressMask : KeyReleaseMask, &event);
        }
        XFlush(display_);
        return true;
    }
    // The server holds the request for the thread until then; a cut needs no answer from the peer.
    bool asked() override { return true; }
    void release() override {
        if (!std::exchange(released_, true)) gate_.set_value();
    }

private:
    Atom atom(const char* name) const { return XInternAtom(display_, name, False); }
    // XNextEvent would hold Xlib's display lock while it blocks, so wait on the connection instead.
    XEvent next() {
        for (;;) {
            {
                std::lock_guard lock(send_);
                if (XPending(display_)) {
                    XEvent event;
                    XNextEvent(display_, &event);
                    return event;
                }
            }
            pollfd fd{ConnectionNumber(display_), POLLIN, 0};
            ::poll(&fd, 1, 10);
        }
    }
    void serve() {
        for (;;) {
            const auto event = next();
            if (event.type == ClientMessage) return;
            if (event.type != SelectionRequest) continue;
            open_.wait();
            std::lock_guard lock(send_);
            const auto& request = event.xselectionrequest;
            XEvent reply{};
            reply.xselection.type = SelectionNotify;
            reply.xselection.display = display_;
            reply.xselection.requestor = request.requestor;
            reply.xselection.selection = request.selection;
            reply.xselection.target = request.target;
            reply.xselection.time = request.time;
            reply.xselection.property = request.property;
            if (request.target == atom("TARGETS")) {
                const Atom formats[]{atom("UTF8_STRING")};
                XChangeProperty(display_, request.requestor, request.property, XA_ATOM, 32, PropModeReplace,
                                reinterpret_cast<const unsigned char*>(formats), 1);
            } else if (request.target == atom("UTF8_STRING")) {
                const auto bytes = action_ == Action::failedPaste ? cutCharacter : pastedBytes;
                XChangeProperty(display_, request.requestor, request.property, request.target, 8, PropModeReplace,
                                reinterpret_cast<const unsigned char*>(bytes.data()), static_cast<int>(bytes.size()));
            } else reply.xselection.property = None;
            XSendEvent(display_, request.requestor, False, NoEventMask, &reply);
            XFlush(display_);
        }
    }

    Action action_;
    Display* display_;
    Window window_ = None;
    std::mutex send_;
    std::promise<void> gate_;
    std::shared_future<void> open_ = gate_.get_future().share();
    bool released_ = false;
    std::thread thread_;
};

// Four keys, written out so the test needs no system keyboard data. Control is modifier bit 4.
constexpr char keymap[] = R"(xkb_keymap {
xkb_keycodes "test" { minimum = 8; maximum = 255; <LCTL> = 37; <AB02> = 53; <AB04> = 55; };
xkb_types "test" { type "ONE_LEVEL" { modifiers = none; level_name[Level1] = "Any"; }; };
xkb_compatibility "test" { };
xkb_symbols "test" {
  key <LCTL> { repeat = No, type = "ONE_LEVEL", symbols[Group1] = [ Control_L ] };
  key <AB02> { repeat = No, type = "ONE_LEVEL", symbols[Group1] = [ x ] };
  key <AB04> { repeat = No, type = "ONE_LEVEL", symbols[Group1] = [ v ] };
  modifier_map Control { <LCTL> };
};
};)";

// Runs the fixture's compositor on a thread. Everything that touches it goes through run().
class WaylandPeer : public Peer {
private:
    // Runs on the compositor's thread and returns what the work returned.
    template<class Work> auto run(Work work) {
        std::packaged_task<decltype(work())()> task(std::move(work));
        auto result = task.get_future();
        {
            std::lock_guard lock(mutex_);
            tasks_.emplace_back([&task] { task(); });
        }
        return result.get();
    }

public:
    explicit WaylandPeer(Action action)
        : action_(action), compositor_(test::WaylandGlobals{.dataDeviceManager = 3}) {
        compositor_.presents = true;
        compositor_.announceShm();
        compositor_.connect();
        thread_ = std::thread([this] {
            while (!stop_) {
                compositor_.serve(1);
                std::lock_guard lock(mutex_);
                for (auto& task : tasks_) task();
                tasks_.clear();
            }
        });
    }
    ~WaylandPeer() override {
        stop_ = true;
        thread_.join();
    }
    bool pressControl(const Desktop&) override {
        return run([&] {
            // The window asks for the keyboard when it reads the capabilities.
            if (!compositor_.alive("wl_keyboard")) {
                if (!std::exchange(seatAnnounced_, true))
                    wl_seat_send_capabilities(compositor_.seat(), WL_SEAT_CAPABILITY_KEYBOARD);
                return false;
            }
            compositor_.sendKeymap(keymap);
            compositor_.enterKeyboard();
            if (action_ != Action::cut) {
                auto* offer = compositor_.dataOffer();
                wl_data_offer_send_offer(offer, "text/plain;charset=utf-8");
                wl_data_device_send_selection(compositor_.resource("wl_data_device"), offer);
            }
            wl_keyboard_send_modifiers(compositor_.keyboard(), compositor_.serial(), 4, 0, 0, 0);
            const auto code = action_ == Action::cut ? KEY_X : KEY_V;
            for (const auto state : {WL_KEYBOARD_KEY_STATE_PRESSED, WL_KEYBOARD_KEY_STATE_RELEASED})
                wl_keyboard_send_key(compositor_.keyboard(), compositor_.serial(), 0, code, state);
            return true;
        });
    }
    bool asked() override {
        return run([&] {
            return action_ == Action::cut ? !compositor_.selections.empty() : !compositor_.receives.empty();
        });
    }
    void release() override {
        run([&] {
            if (action_ == Action::cut) {
                // The compositor accepts the source: the client's selection carries the source's formats.
                auto* offer = compositor_.dataOffer();
                for (const auto& format : compositor_.sourceFormats.at(compositor_.selections.back().first))
                    wl_data_offer_send_offer(offer, format.c_str());
                wl_data_device_send_selection(compositor_.resource("wl_data_device"), offer);
                return;
            }
            const auto bytes = action_ == Action::failedPaste ? cutCharacter : pastedBytes;
            auto& fd = compositor_.receives.front().fd;
            check(write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()), "Send the text");
            close(std::exchange(fd, -1));
        });
    }

private:
    Action action_;
    bool seatAnnounced_ = false;
    test::FakeCompositor compositor_;
    std::atomic<bool> stop_ = false;
    std::mutex mutex_;
    std::vector<std::function<void()>> tasks_;
    std::thread thread_;
};

void clipboardResultIsPresented(DesktopBackendKind backend, Action action, Binding source) {
    std::u16string owned(original);  // the source; it outlives the Ui, which unsubscribes on destruction
    std::function<void()> notify;
    auto uiOwner = test::createUi();
    auto& ui = *uiOwner;
    ScrollState scroll;
    auto field = ui.addTextField({.id = "field", .label = u"Field", .value = std::u16string(original)}).value.value();
    check(bool(field.connectSource({[&] { return owned; }, [&](std::function<void()> callback) {
              if (source == Binding::notifying) notify = std::move(callback);
              return std::function<void()>([&] { notify = {}; });
          }})), "Connect the source");
    check(bool(field.connectConfirmed([&](const auto& change) {
              owned = change.value;
              if (notify) notify();
              return Result{};
          })), "Connect the write");

    check(bool(ui.addLabel({.id = "field.error", .target = "field", .labelKind = LabelKind::error})), "Add the error label");
    const bool posted = action == Action::postedEdit || action == Action::postedError;

    std::unique_ptr<Peer> peer;
    if (backend == DesktopBackendKind::wayland) peer = std::make_unique<WaylandPeer>(action);
    else peer = std::make_unique<X11Peer>(action);

    DesktopConfig config;
    config.backend = backend;
    config.platformAccessibilityEnabled = false;
    int failures = 0;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.code == "clipboard.transfer_failed") ++failures;
    };
    auto created = LinuxDesktopTest::create(ui, webAppearance(), [&] { return layout::component(field); }, scroll,
                                            config, nullptr);
    if (created.failure) std::cout << "  " << detail::utf8FromUtf16(created.failure->message) << '\n';
    check(bool(created.desktop), "The desktop opens");
    auto& desktop = *created.desktop;
    check(bool(field.focus()) && bool(field.select(0, static_cast<unsigned>(original.size()))), "Select the value");

    const std::u16string_view expected = action == Action::paste || action == Action::postedEdit ? pasted
                                       : action == Action::cut ? u"" : original;
    const auto draft = [&] { return test::requireValue(field.draft()); };
    const auto done = [&] {
        if (action == Action::postedError) return !test::requireValue(field.describe()).error.empty();
        return action == Action::failedPaste ? failures == 1 : draft() == expected;
    };
    int frames = 0;
    bool presented = false;
    LinuxDesktopTest::observeFrames(desktop, [&](const Frame& frame, const detail::ClientGeometry&) {
        ++frames;
        const auto* placed = detail::findPlacement(frame, "field");
        presented = done() && (action != Action::postedError || (placed && !placed->errorLines.empty()));
    });

    enum class Step { open, pressed, released, idle, closing } step = Step::open;
    int framesAtKey = 0, waits = 0, quietWaits = 0, stale = 0, idleWaits = 0, idleFrames = 0;
    const auto wake = [&] { check(bool(desktop.post([] {})), "Wake the host"); };
    // The next look depends on the X server or the compositor: give it time, so that a slow one is not a failure.
    const auto wakeLater = [&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        wake();
    };
    std::exception_ptr failure;
    const auto look = [&](int timeout) {
        check(++waits < 8000, "The case finishes");
        switch (step) {
        case Step::open:
            if (posted) {
                // A frame the host still owes the opened window would hide the defect.
                quietWaits = frames && frames == framesAtKey && timeout < 0 ? quietWaits + 1 : 0;
                framesAtKey = frames;
                if (quietWaits < 20) return wakeLater();
                step = Step::released;
                check(bool(desktop.post([&] {
                          check(bool(action == Action::postedEdit ? field.setValue(std::u16string(pasted)) : field.setError(u"Refused")),
                                "Change the field");
                      })), "Post the change");
                return;
            }
            if (!frames || !peer->pressControl(desktop)) return wakeLater();
            framesAtKey = frames;
            step = Step::pressed;
            return;
        case Step::pressed:
            // The key press invalidates on its own. Answer only after that frame, or it would hide the defect.
            if (frames == framesAtKey || !peer->asked()) return wakeLater();
            // An X11 cut has no peer to hold it back: the server may have answered already.
            if (backend == DesktopBackendKind::wayland || action != Action::cut)
                check(draft() == original, "The field waits for the clipboard");
            step = Step::released;
            peer->release();
            return wake();
        case Step::released:
            if (!done()) return;
            // A failed transfer changes nothing, so it owes no frame.
            if (action != Action::failedPaste && !presented) {
                check(++stale < 2, "The result is presented without further input");
                return wake();
            }
            step = Step::idle;
            idleFrames = frames;
            return wake();
        case Step::idle:
            if (++idleWaits == 1) idleFrames = frames;
            if (idleWaits < 4) return wake();
            check(frames == idleFrames && timeout < 0, "An idle window does not keep painting");
            check(draft() == expected, "The field holds the result");
            check(failures == (action == Action::failedPaste ? 1 : 0), "One diagnostic per failed transfer");
            step = Step::closing;
            check(bool(desktop.close()), "Close");
            return wake();
        case Step::closing: return;
        }
    };
    LinuxDesktopTest::observeWait(desktop, [&](int timeout) {
        // An exception must not unwind through the host's poll, so end the loop and rethrow after it.
        if (failure) return;
        try { look(timeout); }
        catch (...) {
            failure = std::current_exception();
            static_cast<void>(desktop.close());
            static_cast<void>(desktop.post([] {}));
        }
    });
    const auto result = desktop.run();
    if (failure) std::rethrow_exception(failure);
    check(result.status == Status::ok && step == Step::closing, "The desktop ran the whole case");
}
}

int main(int argc, char** argv) {
    const std::string_view name = argc == 2 ? argv[1] : "";
    if (name != "x11" && name != "wayland") return 2;
    const auto backend = name == "x11" ? DesktopBackendKind::x11 : DesktopBackendKind::wayland;
    if (backend == DesktopBackendKind::x11) XInitThreads();
    constexpr std::pair<Action, const char*> actions[]{
        {Action::paste, "paste"}, {Action::cut, "cut"}, {Action::failedPaste, "failed paste"},
        {Action::postedEdit, "posted edit"}, {Action::postedError, "posted error"}};
    constexpr std::pair<Binding, const char*> sources[]{
        {Binding::silent, "silent source"}, {Binding::notifying, "notifying source"}};
    int failures = 0;
    for (const auto& [action, actionName] : actions)
        for (const auto& [source, sourceName] : sources) {
            try {
                clipboardResultIsPresented(backend, action, source);
                std::cout << "PASS " << actionName << ", " << sourceName << std::endl;
            } catch (const std::exception& error) {
                ++failures;
                std::cout << "FAIL " << actionName << ", " << sourceName << ": " << error.what() << std::endl;
            }
        }
    return failures ? 1 : 0;
}
