#include <gtest/gtest.h>
// The X11 clipboard backend (linux_x11_clipboard.cpp) against a second client of the same X server. One connection
// runs the production X11Clipboard and hands every event it receives to dispatch(); the other is the test's peer,
// which owns or asks for CLIPBOARD with plain Xlib requests. It replaces the clipboard of its server, so it needs a
// server of its own (tests/xvfb_session.cmake). Every step synchronizes both connections. The one wait on time is in
// writeFailsWhenANewerOwnerWins, for the server's timestamp to move on.
#include "linux_clipboard_fixture.hpp"
#include "linux_x11_clipboard.hpp"
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <cstdlib>
#include <string_view>
#undef Status  // Xlib's name for int; isoduo::Status is meant below

using namespace isoduo;
using namespace std::chrono_literals;
using detail::ClipboardData;
using detail::X11Clipboard;
using test::check;
using test::expectDelivery;
using namespace test::sample;

namespace {
std::shared_ptr<Display> connect() {
    std::shared_ptr<Display> display(XOpenDisplay(nullptr), [](Display* value) { if (value) XCloseDisplay(value); });
    check(display != nullptr, "The test session has an X server");
    return display;
}

struct Property {
    Atom type = None;
    int format = 0;
    std::string bytes;            // format 8
    std::vector<unsigned long> values;  // format 16 and 32
};

// The production clipboard and a peer client. `app` belongs to the clipboard, `peer` to the test.
struct Session {
    const test::StoppedClock stopped;
    std::shared_ptr<Display> app = connect(), peer = connect();
    test::Deliveries deliveries;
    std::vector<Window> ownerAtDelivery;
    std::unique_ptr<X11Clipboard> clipboard;
    Window requestor = None;  // the peer's window for asking and for owning

    Session() {
        clipboard = std::make_unique<X11Clipboard>(app.get(), [this](auto delivery) {
            ownerAtDelivery.push_back(XGetSelectionOwner(app.get(), atom(app, "CLIPBOARD")));
            deliveries.push_back(std::move(delivery));
        });
        requestor = window();
    }
    ~Session() {
        clipboard.reset();
        XSync(app.get(), False);
    }

    static Atom atom(const std::shared_ptr<Display>& display, const char* name) {
        return XInternAtom(display.get(), name, False);
    }
    Atom atom(const char* name) const { return atom(peer, name); }
    Window window() {
        const auto result = XCreateSimpleWindow(peer.get(), DefaultRootWindow(peer.get()), 0, 0, 1, 1, 0, 0, 0);
        XSelectInput(peer.get(), result, PropertyChangeMask);
        return result;
    }
    // The peer's requests reach the server first; its second round trip brings in what the app's requests sent it.
    void sync() {
        XSync(peer.get(), False);
        XSync(app.get(), False);
        XSync(peer.get(), False);
    }
    // Hands the clipboard everything the server has for it, including what that handling causes.
    void pump() {
        sync();
        for (int count = 0; XPending(app.get()); ++count) {
            check(count < 1000, "The clipboard consumes its queue");
            XEvent event{};
            XNextEvent(app.get(), &event);
            clipboard->dispatch(event);
            XSync(app.get(), False);
        }
        XSync(peer.get(), False);
    }
    void expire() {
        clipboard->expire();
        pump();
    }
    Window owner() {
        sync();
        return XGetSelectionOwner(peer.get(), atom("CLIPBOARD"));
    }

    // ---- the peer as owner ----

    void own(Window window = None) {
        sync();
        XSetSelectionOwner(peer.get(), atom("CLIPBOARD"), window ? window : requestor, CurrentTime);
        check(owner() == (window ? window : requestor), "The peer owns the clipboard");
    }
    // The next conversion the clipboard asked the peer for. It has reached the server once the queues are synced.
    XSelectionRequestEvent asked(const char* target) {
        sync();
        XEvent event{};
        check(XCheckTypedEvent(peer.get(), SelectionRequest, &event), "The clipboard asks the owner");
        const auto request = event.xselectionrequest;
        check(request.selection == atom("CLIPBOARD") && request.target == atom(target) && request.property != None,
              (std::string("The clipboard asks for ") + target).c_str());
        return request;
    }
    void expectNothingAsked() {
        sync();
        XEvent event{};
        check(!XCheckTypedEvent(peer.get(), SelectionRequest, &event), "The clipboard asks for nothing more");
    }
    void notify(const XSelectionRequestEvent& request, Atom property) {
        XEvent event{};
        event.xselection.type = SelectionNotify;
        event.xselection.requestor = request.requestor;
        event.xselection.selection = request.selection;
        event.xselection.target = request.target;
        event.xselection.property = property;
        event.xselection.time = request.time;
        XSendEvent(peer.get(), request.requestor, False, 0, &event);
        XSync(peer.get(), False);
    }
    void put(Window window, Atom property, Atom type, int format, const void* data, std::size_t count) {
        XChangeProperty(peer.get(), window, property, type, format, PropModeReplace,
            static_cast<const unsigned char*>(data), static_cast<int>(count));
        XSync(peer.get(), False);
    }
    void reply(const XSelectionRequestEvent& request, Atom type, std::string_view bytes) {
        put(request.requestor, request.property, type, 8, bytes.data(), bytes.size());
        notify(request, request.property);
    }
    void reply(const XSelectionRequestEvent& request, std::string_view bytes) { reply(request, request.target, bytes); }
    void refuse(const XSelectionRequestEvent& request) { notify(request, None); }
    void offer(const XSelectionRequestEvent& request, std::initializer_list<const char*> formats) {
        std::vector<unsigned long> atoms{atom("TARGETS")};
        for (const auto* format : formats) atoms.push_back(atom(format));
        put(request.requestor, request.property, XA_ATOM, 32, atoms.data(), atoms.size());
        notify(request, request.property);
    }
    // Answers TARGETS and returns once the clipboard has asked for the next format.
    void answerTargets(std::initializer_list<const char*> formats) {
        offer(asked("TARGETS"), formats);
        pump();
    }

    // INCR from the peer: each step is taken only after the clipboard deleted the previous part.
    void announceIncremental(const XSelectionRequestEvent& request, unsigned long minimum) {
        XSelectInput(peer.get(), request.requestor, PropertyChangeMask);
        put(request.requestor, request.property, atom("INCR"), 32, &minimum, 1);
        notify(request, request.property);
        pump();
        check(takeDeletion(request), "The clipboard deletes the INCR announcement to start the transfer");
    }
    bool takeDeletion(const XSelectionRequestEvent& request) {
        XEvent event{};
        bool deleted = false;
        while (XCheckTypedWindowEvent(peer.get(), request.requestor, PropertyNotify, &event))
            deleted |= event.xproperty.atom == request.property && event.xproperty.state == PropertyDelete;
        return deleted;
    }
    void part(const XSelectionRequestEvent& request, std::string_view bytes) {
        put(request.requestor, request.property, request.target, 8, bytes.data(), bytes.size());
        pump();
    }
    void parts(const XSelectionRequestEvent& request, std::string_view bytes, std::size_t size) {
        for (std::size_t offset = 0; offset < bytes.size(); offset += size) {
            part(request, bytes.substr(offset, size));
            // A deadline can have passed by now only if the case moved the clock.
            check(takeDeletion(request), "Deleting a part asks for the next one");
        }
    }
    void end(const XSelectionRequestEvent& request) { part(request, {}); }

    // ---- the peer as requestor ----

    Property read(Window window, Atom property) {
        Atom type = None;
        int format = 0;
        unsigned long count = 0, remaining = 0;
        unsigned char* data = nullptr;
        check(XGetWindowProperty(peer.get(), window, property, 0, 1 << 22, True, AnyPropertyType, &type, &format,
                  &count, &remaining, &data) == Success && remaining == 0, "Read the property");
        Property result{type, format, {}, {}};
        if (data && format == 8) result.bytes.assign(reinterpret_cast<char*>(data), count);
        if (data && format == 16)
            result.values.assign(reinterpret_cast<unsigned short*>(data), reinterpret_cast<unsigned short*>(data) + count);
        if (data && format == 32)
            result.values.assign(reinterpret_cast<unsigned long*>(data), reinterpret_cast<unsigned long*>(data) + count);
        if (data) XFree(data);
        XSync(peer.get(), False);
        return result;
    }
    // Sends the conversion request, lets the clipboard answer and returns the property it named, if any.
    Atom convert(Atom target, Window window = None, const char* property = "ISODUO_TEST") {
        if (!window) window = requestor;
        XConvertSelection(peer.get(), atom("CLIPBOARD"), target, atom(property), window, CurrentTime);
        return notified(target, window);
    }
    Atom notified(Atom target, Window window) {
        pump();
        XEvent event{};
        check(XCheckTypedWindowEvent(peer.get(), window, SelectionNotify, &event), "The owner answers the request");
        check(event.xselection.selection == atom("CLIPBOARD") && event.xselection.target == target,
              "The answer names the selection and target");
        return event.xselection.property;
    }
    void expectSupplied(const char* target, std::string_view bytes) {
        const auto property = convert(atom(target));
        check(property == atom("ISODUO_TEST"), (std::string("The owner supplies ") + target).c_str());
        const auto value = read(requestor, property);
        check(value.type == atom(target) && value.format == 8 && value.bytes == bytes,
              (std::string("The owner supplies the bytes of ") + target).c_str());
    }
    void expectRefused(Atom target, const char* expectation) { check(convert(target) == None, expectation); }

    // Starts an INCR transfer from the clipboard to a window of its own.
    Window startIncremental(const char* target, std::size_t size, const char* property = "ISODUO_TEST") {
        const auto window = this->window();
        check(convert(atom(target), window, property) == atom(property), "The owner starts the transfer");
        const auto announced = readKeeping(window, atom(property));
        check(announced.type == atom("INCR") && announced.format == 32 &&
              announced.values == std::vector<unsigned long>{size}, "A large value is announced as INCR with its size");
        return window;
    }
    Property readKeeping(Window window, Atom property) {
        Atom type = None;
        int format = 0;
        unsigned long count = 0, remaining = 0;
        unsigned char* data = nullptr;
        check(XGetWindowProperty(peer.get(), window, property, 0, 1, False, AnyPropertyType, &type, &format, &count,
                  &remaining, &data) == Success, "Read the property");
        Property result{type, format, {}, {}};
        if (data && format == 32)
            result.values.assign(reinterpret_cast<unsigned long*>(data), reinterpret_cast<unsigned long*>(data) + count);
        if (data) XFree(data);
        return result;
    }
    // Deletes the property to ask for the next part. Returns whether the owner wrote one.
    bool nextPart(Window window, const char* target, Property& out, const char* property = "ISODUO_TEST") {
        XEvent event{};
        sync();
        while (XCheckTypedWindowEvent(peer.get(), window, PropertyNotify, &event)) {}
        XDeleteProperty(peer.get(), window, atom(property));
        pump();
        bool written = false;
        while (XCheckTypedWindowEvent(peer.get(), window, PropertyNotify, &event))
            written |= event.xproperty.atom == atom(property) && event.xproperty.state == PropertyNewValue;
        if (!written) return false;
        out = readKeeping(window, atom(property));
        Atom type = None;
        int format = 0;
        unsigned long count = 0, remaining = 0;
        unsigned char* data = nullptr;
        check(XGetWindowProperty(peer.get(), window, atom(property), 0, 1 << 22, False, AnyPropertyType, &type,
                  &format, &count, &remaining, &data) == Success && remaining == 0, "Read the part");
        check(type == atom(target) && format == 8, "A part has the target's type");
        out.bytes.assign(data ? reinterpret_cast<char*>(data) : "", count);
        if (data) XFree(data);
        return true;
    }
    // The rest of a transfer, up to and including the empty property that ends it.
    std::string collect(Window window, const char* target, const char* property = "ISODUO_TEST") {
        std::string result;
        for (int parts = 0; parts < 1000; ++parts) {
            Property next;
            check(nextPart(window, target, next, property), "Each deletion brings the next part");
            if (next.bytes.empty()) {
                Property after;
                check(!nextPart(window, target, after, property), "The empty property ends the transfer");
                return result;
            }
            result += next.bytes;
        }
        check(false, "The transfer ends");
        return result;
    }

    // Writes through the production clipboard and takes its delivery.
    void write(std::uint64_t request, std::u16string text, std::string rich = {}) {
        const auto before = deliveries.size();
        check(clipboard->write(request, {std::move(text), std::move(rich)}).status == Status::ok, "The write is admitted");
        check(deliveries.size() == before, "Admission is not completion");
        pump();
        expectDelivery(deliveries, before, request, ok, u"", "", "The write completes once");
    }
    void startRead(std::uint64_t request, bool rich) {
        const auto before = deliveries.size();
        check(clipboard->read(request, rich).status == Status::ok, "The read is admitted");
        check(deliveries.size() == before, "Admission is not completion");
    }
    // A complete plain read, which shows that an earlier failure left the clipboard usable.
    void expectReadable(std::uint64_t request) {
        own();
        const auto before = deliveries.size();
        startRead(request, false);
        answerTargets({x11Utf8Name});
        reply(asked(x11Utf8Name), text8);
        pump();
        expectDelivery(deliveries, before, request, ok, text16, "", "A later read completes");
    }
};

// ---- providing ----

void writeSucceedsOnlyOnceTheSelectionIsOwned() {
    Session s;
    check(!s.clipboard->hasText(), "An unowned clipboard has no text");
    check(s.clipboard->write(1, {text16, {}}).status == Status::ok, "The write is admitted");
    check(s.deliveries.empty() && s.owner() == None, "Nothing is owned or reported before the server's time arrives");
    s.pump();
    expectDelivery(s.deliveries, 0, 1, ok, u"", "", "The property event publishes and reports once");
    const auto owner = s.owner();
    check(owner != None && s.ownerAtDelivery[0] == owner, "The selection is owned when success is reported");
    check(s.clipboard->hasText(), "The published text is there to read");
}

void writeFailsWhenANewerOwnerWins() {
    Session s;
    check(s.clipboard->write(1, {text16, {}}).status == Status::ok, "The write is admitted");
    XSync(s.app.get(), False);
    usleep(20'000);  // server time has millisecond steps; the peer's claim must be later than the write's
    s.own();
    s.pump();
    expectDelivery(s.deliveries, 0, 1, failed, u"", "", "A publication the server ignores is reported as failed");
    check(s.owner() == s.requestor, "The newer owner keeps the selection");
    s.write(2, text16);
    s.expectSupplied(x11Utf8Name, text8);
}

void aReplacedWriteIsNeverReported() {
    Session s;
    check(s.clipboard->write(1, {u"first", {}}).status == Status::ok, "The first write is admitted");
    check(s.clipboard->write(2, {u"second", {}}).status == Status::ok, "The second write is admitted");
    s.pump();
    expectDelivery(s.deliveries, 0, 2, ok, u"", "", "Only the latest write is reported, once");
    s.expectSupplied(x11Utf8Name, "second");
}

void targetsAndFormatsAreSupplied() {
    Session s;
    s.write(1, u"Caf\u00e9\nIsoduo", richBytes);
    const auto atoms = [&](std::initializer_list<const char*> names) {
        std::vector<unsigned long> result;
        for (const auto* name : names) result.push_back(s.atom(name));
        return result;
    };
    auto targets = s.convert(s.atom("TARGETS"));
    check(targets != None, "TARGETS is supplied");
    auto value = s.read(s.requestor, targets);
    auto expected = atoms({"TARGETS", "TIMESTAMP", "MULTIPLE", x11Utf8Name, utf8MimeName, plainName, "STRING", richName,
                           richMimeName});
    check(value.type == XA_ATOM && value.format == 32 && value.values == expected, "TARGETS lists every format");
    for (const auto* format : {x11Utf8Name, utf8MimeName, plainName}) s.expectSupplied(format, "Caf\xc3\xa9\nIsoduo");
    s.expectSupplied("STRING", "Caf\xe9\nIsoduo");
    for (const auto* format : {richName, richMimeName}) s.expectSupplied(format, richBytes);
    for (const auto* format : {"image/png", legacyName, legacyMimeName})
        s.expectRefused(s.atom(format), "An unsupported target is refused");
    const auto time = s.read(s.requestor, s.convert(s.atom("TIMESTAMP")));
    check(time.type == XA_INTEGER && time.format == 32 && time.values.size() == 1 && time.values[0] != 0,
          "TIMESTAMP is the time of the publication");

    const std::vector<unsigned long> pairs{s.atom(x11Utf8Name), s.atom("ISODUO_A"), s.atom("image/png"),
                                           s.atom("ISODUO_B"), s.atom(richName), s.atom("ISODUO_C")};
    s.put(s.requestor, s.atom("ISODUO_PAIRS"), s.atom("ATOM_PAIR"), 32, pairs.data(), pairs.size());
    check(s.convert(s.atom("MULTIPLE"), s.requestor, "ISODUO_PAIRS") == s.atom("ISODUO_PAIRS"), "MULTIPLE is supplied");
    value = s.read(s.requestor, s.atom("ISODUO_PAIRS"));
    auto answered = pairs;
    answered[3] = None;
    check(value.values == answered, "MULTIPLE marks the unsupported pair only");
    check(s.read(s.requestor, s.atom("ISODUO_A")).bytes == "Caf\xc3\xa9\nIsoduo" &&
          s.read(s.requestor, s.atom("ISODUO_C")).bytes == richBytes, "MULTIPLE writes each supplied format");

    s.write(2, text16);
    value = s.read(s.requestor, s.convert(s.atom("TARGETS")));
    expected = atoms({"TARGETS", "TIMESTAMP", "MULTIPLE", x11Utf8Name, utf8MimeName, plainName});
    check(value.values == expected, "Text outside Latin-1 without styles offers UTF-8 only");
    s.expectSupplied(x11Utf8Name, text8);
    for (const auto* format : {"STRING", richName, richMimeName})
        s.expectRefused(s.atom(format), "A format that was not offered is refused");
    check(s.deliveries.size() == 2, "Supplying data reports nothing");
}

void largeDataIsSuppliedInParts() {
    Session s;
    const auto text = test::largeText(200'000);
    const auto rich = test::largeBytes(150'000);
    s.write(1, text.utf16, rich);
    auto window = s.startIncremental(x11Utf8Name, text.utf8.size());
    check(s.convert(s.atom(x11Utf8Name), window) == None, "A property with a transfer in progress is refused");
    s.sync();
    check(s.collect(window, x11Utf8Name) == text.utf8, "The text arrives byte for byte");
    XWindowAttributes attributes{};
    check(XGetWindowAttributes(s.app.get(), window, &attributes) && attributes.your_event_mask == 0,
          "The finished transfer stops watching the requestor");
    window = s.startIncremental(richName, rich.size());
    check(s.collect(window, richName) == rich, "The styled data arrives byte for byte");
    check(s.deliveries.size() == 1, "Supplying data reports nothing");
}

void newContentsDoNotMixIntoATransfer() {
    Session s;
    const auto first = test::largeText(200'000, 'a'), second = test::largeText(150'000, 'b');
    s.write(1, first.utf16);
    const auto window = s.startIncremental(x11Utf8Name, first.utf8.size());
    Property part;
    check(s.nextPart(window, x11Utf8Name, part) && !part.bytes.empty(), "The first part arrives");
    auto received = part.bytes;
    s.write(2, second.utf16);
    received += s.collect(window, x11Utf8Name);
    check(received == first.utf8, "A transfer in progress keeps the source it started with");
    const auto next = s.startIncremental(x11Utf8Name, second.utf8.size());
    check(s.collect(next, x11Utf8Name) == second.utf8, "A new request gets the new source");
}

void anAbandonedTransferExpires() {
    Session s;
    const auto text = test::largeText(200'000);
    s.write(1, text.utf16);
    const auto window = s.startIncremental(x11Utf8Name, text.utf8.size());
    int wait = -1;
    s.clipboard->limitWait(wait);
    check(wait > 0 && wait <= 5000, "The host's wait is bounded by the transfer's deadline");
    test::advanceClock(4s);
    s.expire();
    Property part;
    check(s.nextPart(window, x11Utf8Name, part) && !part.bytes.empty(), "The transfer is alive before its deadline");
    test::advanceClock(2s);
    s.expire();
    check(!s.nextPart(window, x11Utf8Name, part), "An expired transfer writes nothing more");
    wait = -1;
    s.clipboard->limitWait(wait);
    check(wait == -1, "An expired transfer limits no wait");

    const auto closed = s.startIncremental(x11Utf8Name, text.utf8.size());
    XDestroyWindow(s.peer.get(), closed);
    s.pump();
    test::advanceClock(6s);
    s.expire();
    const auto later = s.startIncremental(x11Utf8Name, text.utf8.size());
    check(s.collect(later, x11Utf8Name) == text.utf8, "A later request completes");
    check(s.deliveries.size() == 1, "Abandoned transfers report nothing");
}

// What a requestor that still holds the old owner window would send.
void askOwner(Session& s, Window owner) {
    XEvent event{};
    event.xselectionrequest.type = SelectionRequest;
    event.xselectionrequest.owner = owner;
    event.xselectionrequest.requestor = s.requestor;
    event.xselectionrequest.selection = s.atom("CLIPBOARD");
    event.xselectionrequest.target = s.atom(x11Utf8Name);
    event.xselectionrequest.property = s.atom("ISODUO_TEST");
    XSendEvent(s.peer.get(), owner, False, 0, &event);
}

void losingTheSelectionStopsTheOldContents() {
    Session s;
    s.write(1, u"old");
    const auto old = s.owner();
    askOwner(s, old);
    check(s.notified(s.atom(x11Utf8Name), s.requestor) != None &&
          s.read(s.requestor, s.atom("ISODUO_TEST")).bytes == "old",
          "The owner window serves while it owns the selection");
    s.own();
    s.pump();
    askOwner(s, old);
    check(s.notified(s.atom(x11Utf8Name), s.requestor) == None,
          "After SelectionClear the old contents are not supplied");
    check(s.deliveries.size() == 1, "Losing the selection reports nothing");
}

void aLateSelectionClearKeepsTheNewContents() {
    Session s;
    s.write(1, u"old");
    s.own();
    s.sync();
    XEvent cleared{};
    check(XCheckTypedEvent(s.app.get(), SelectionClear, &cleared), "The takeover sends SelectionClear");
    s.write(2, u"new");
    check(s.clipboard->dispatch(cleared), "The clipboard takes the late event");
    s.expectSupplied(x11Utf8Name, "new");

    // A SelectionClear that names the current owner window while it still owns the selection is stale too.
    cleared.xselectionclear.window = s.owner();
    check(s.clipboard->dispatch(cleared), "The clipboard takes the stale event");
    s.expectSupplied(x11Utf8Name, "new");
}

// ---- reading ----

void plainAndRichTextAreRead() {
    Session s;
    s.own();
    check(s.clipboard->hasText(), "An owned clipboard may have text");
    s.startRead(7, true);
    s.answerTargets({x11Utf8Name, richMimeName});
    s.reply(s.asked(x11Utf8Name), text8);
    s.pump();
    check(s.deliveries.empty(), "Text alone does not complete a rich read");
    s.reply(s.asked(richMimeName), richBytes);
    s.pump();
    expectDelivery(s.deliveries, 0, 7, ok, text16, richBytes, "Text and styled data are delivered");

    s.startRead(8, false);
    s.answerTargets({x11Utf8Name, richMimeName});
    s.reply(s.asked(x11Utf8Name), text8);
    s.pump();
    s.expectNothingAsked();
    expectDelivery(s.deliveries, 1, 8, ok, text16, "", "A plain read asks for text only");

    const std::initializer_list<const char*> preference{richMimeName, richName, legacyMimeName, legacyName};
    std::uint64_t request = 10;
    for (auto first = preference.begin(); first != preference.end(); ++first, ++request) {
        const auto before = s.deliveries.size();
        s.startRead(request, true);
        auto targets = s.asked("TARGETS");
        std::vector<unsigned long> atoms{s.atom(x11Utf8Name)};
        for (auto format = preference.end(); format != first;) atoms.push_back(s.atom(*--format));
        s.put(targets.requestor, targets.property, XA_ATOM, 32, atoms.data(), atoms.size());
        s.notify(targets, targets.property);
        s.pump();
        s.reply(s.asked(x11Utf8Name), text8);
        s.pump();
        s.reply(s.asked(*first), richBytes);
        s.pump();
        expectDelivery(s.deliveries, before, request, ok, text16, richBytes, "The preferred styled format is read");
    }

    s.startRead(20, false);
    s.answerTargets({plainName, utf8MimeName});
    s.reply(s.asked(utf8MimeName), text8);
    s.pump();
    expectDelivery(s.deliveries, 6, 20, ok, text16, "", "UTF-8 plain text is preferred over text/plain");
    s.startRead(21, false);
    s.answerTargets({"STRING", plainName});
    s.reply(s.asked(plainName), text8);
    s.pump();
    expectDelivery(s.deliveries, 7, 21, ok, text16, "", "text/plain is preferred over STRING");
    s.startRead(22, false);
    s.answerTargets({"STRING"});
    s.reply(s.asked("STRING"), "Caf\xe9");
    s.pump();
    expectDelivery(s.deliveries, 8, 22, ok, u"Caf\u00e9", "", "STRING is Latin-1");

    s.startRead(23, false);
    s.refuse(s.asked("TARGETS"));
    s.pump();
    s.reply(s.asked(x11Utf8Name), text8);
    s.pump();
    expectDelivery(s.deliveries, 9, 23, ok, text16, "", "An owner without TARGETS is asked for UTF-8");
    s.startRead(24, false);
    s.refuse(s.asked("TARGETS"));
    s.pump();
    s.refuse(s.asked(x11Utf8Name));
    s.pump();
    s.reply(s.asked("STRING"), "old owner");
    s.pump();
    expectDelivery(s.deliveries, 10, 24, ok, u"old owner", "", "and then for STRING");
}

void anAbsentTextFormatIsNotAFailure() {
    Session s;
    const auto immediate = s.clipboard->read(1, true);
    check(immediate.status == Status::notSupported && immediate.message == noText.message,
          "An unowned clipboard answers at once");
    s.pump();
    s.expectNothingAsked();
    check(s.deliveries.empty(), "An immediate result has no delivery");
    s.own();
    s.startRead(2, true);
    s.answerTargets({"image/png", richName});
    expectDelivery(s.deliveries, 0, 2, noText, u"", "", "No text format is reported as unsupported");
    s.expectNothingAsked();
    s.expectReadable(3);
}

void aFailedStyledTransferKeepsThePlainText() {
    Session s;
    s.own();
    std::uint64_t request = 1;
    const auto throughText = [&] {
        s.startRead(request, true);
        s.answerTargets({x11Utf8Name, richName});
        s.reply(s.asked(x11Utf8Name), text8);
        s.pump();
        return s.asked(richName);
    };
    const auto expectPlain = [&](const char* expectation) {
        expectDelivery(s.deliveries, request - 1, request, ok, text16, "", expectation);
        ++request;
    };
    s.refuse(throughText());
    s.pump();
    expectPlain("A refused styled format leaves the text");
    s.reply(throughText(), XA_STRING, "wrong type");
    s.pump();
    expectPlain("A styled reply of another type leaves the text");
    auto rich = throughText();
    const unsigned long word = 1;
    s.put(rich.requestor, rich.property, rich.target, 32, &word, 1);
    s.notify(rich, rich.property);
    s.pump();
    expectPlain("A styled reply of another format leaves the text");
    rich = throughText();
    s.announceIncremental(rich, 100);
    s.parts(rich, "only ten b", 10);
    s.end(rich);
    expectPlain("A short styled transfer leaves the text");
    rich = throughText();
    test::advanceClock(4s);
    s.expire();
    check(s.deliveries.size() == request - 1, "The styled data is awaited until the deadline");
    test::advanceClock(2s);
    s.expire();
    expectPlain("An unanswered styled format leaves the text");
}

void aFailedTextTransferFails() {
    Session s;
    s.own();
    s.startRead(1, false);
    s.answerTargets({x11Utf8Name});
    s.refuse(s.asked(x11Utf8Name));
    s.pump();
    expectDelivery(s.deliveries, 0, 1, failed, u"", "", "A refused text format fails");
    s.startRead(2, false);
    s.answerTargets({x11Utf8Name});
    s.reply(s.asked(x11Utf8Name), "bad \xff byte");
    s.pump();
    expectDelivery(s.deliveries, 1, 2, failed, u"", "", "Text that is not UTF-8 fails");
    s.startRead(3, false);
    s.answerTargets({x11Utf8Name});
    auto text = s.asked(x11Utf8Name);
    const unsigned long tooLarge = 16 * 1024 * 1024 + 1;
    s.put(text.requestor, text.property, s.atom("INCR"), 32, &tooLarge, 1);
    s.notify(text, text.property);
    s.pump();
    expectDelivery(s.deliveries, 2, 3, failed, u"", "", "An announced size over the limit fails");

    s.startRead(4, true);
    const auto targets = s.asked("TARGETS");
    int wait = -1;
    s.clipboard->limitWait(wait);
    check(wait > 0 && wait <= 5000, "The host's wait is bounded by the read's deadline");
    test::advanceClock(4s);
    s.expire();
    check(s.deliveries.size() == 3, "The owner is awaited until the deadline");
    test::advanceClock(2s);
    s.expire();
    expectDelivery(s.deliveries, 3, 4, failed, u"", "", "An owner that never answers fails");
    XSetErrorHandler([](Display*, XErrorEvent*) { return 0; });  // the request's window is gone
    s.offer(targets, {x11Utf8Name});
    s.pump();
    XSetErrorHandler(nullptr);
    check(s.deliveries.size() == 4, "A late answer reports nothing");
    s.expectNothingAsked();
    s.expectReadable(5);
}

void textIsDeliveredWholeOrTheReadFails() {
    Session s;
    s.own();
    std::uint64_t request = 0;
    for (const auto& read : textReads) {
        ++request;
        s.startRead(request, false);
        s.answerTargets({x11Utf8Name});
        s.reply(s.asked(x11Utf8Name), read.bytes);
        s.pump();
        expectDelivery(s.deliveries, request - 1, request, read.result, read.text, "", read.expectation);
    }
    s.expectReadable(request + 1);
}

void incrementalDataIsReceived() {
    Session s;
    s.own();
    const auto text = test::largeText(200'000);
    const auto rich = test::largeBytes(150'000);
    s.startRead(1, true);
    s.answerTargets({x11Utf8Name, richName});
    auto request = s.asked(x11Utf8Name);
    s.announceIncremental(request, 1000);  // a lower bound
    s.notify(request, request.property);   // a repeated notification does not restart the transfer
    s.pump();
    check(s.deliveries.empty(), "A repeated notification during a transfer completes nothing");
    s.parts(request, text.utf8, 4093);     // parts split characters
    check(s.deliveries.empty(), "Parts alone complete nothing");
    s.end(request);
    request = s.asked(richName);
    s.announceIncremental(request, rich.size());
    s.parts(request, rich, 65536);
    check(s.deliveries.empty(), "The transfer ends with an empty property, not with the announced size");
    s.end(request);
    expectDelivery(s.deliveries, 0, 1, ok, text.utf16, rich, "Both values arrive byte for byte");
}

void anIncompleteTextTransferFails() {
    Session s;
    s.own();
    const auto start = [&](std::uint64_t id, unsigned long minimum) {
        s.startRead(id, false);
        s.answerTargets({x11Utf8Name});
        const auto request = s.asked(x11Utf8Name);
        s.announceIncremental(request, minimum);
        s.parts(request, "partial", 7);
        return request;
    };
    s.end(start(1, 8));
    expectDelivery(s.deliveries, 0, 1, failed, u"", "", "Ending below the announced bound fails");

    start(2, 7);
    test::advanceClock(4s);
    s.expire();
    check(s.deliveries.size() == 1, "The end is awaited until the deadline");
    test::advanceClock(2s);
    s.expire();
    expectDelivery(s.deliveries, 1, 2, failed, u"", "", "A transfer without an end times out");

    const auto source = s.window();
    s.own(source);
    start(3, 7);
    XDestroyWindow(s.peer.get(), source);
    s.pump();
    test::advanceClock(6s);
    s.expire();
    expectDelivery(s.deliveries, 2, 3, failed, u"", "", "An owner that disappears fails the read");

    s.own();
    const auto request = start(4, 7);
    s.own(s.window());
    s.end(request);
    expectDelivery(s.deliveries, 3, 4, failed, u"", "", "An owner replaced mid-transfer fails the read");
    s.expectReadable(5);
}

void anOwnerChangeBetweenTextAndStyledDataFails() {
    Session s;
    const auto other = s.window();
    // Replaced while the text is in flight.
    s.own();
    s.startRead(1, true);
    s.answerTargets({x11Utf8Name, richName});
    auto text = s.asked(x11Utf8Name);
    s.reply(text, text8);
    s.own(other);
    s.pump();
    expectDelivery(s.deliveries, 0, 1, failed, u"", "", "A new owner before the text is taken fails the read");
    s.expectNothingAsked();

    // Replaced after the styled data was asked for; the old owner still answers, or refuses.
    for (const bool answers : {true, false}) {
        const std::uint64_t id = answers ? 2 : 3;
        s.own();
        s.startRead(id, true);
        s.answerTargets({x11Utf8Name, richName});
        s.reply(s.asked(x11Utf8Name), text8);
        s.pump();
        const auto rich = s.asked(richName);
        s.own(other);
        if (answers) s.reply(rich, richBytes);
        else s.refuse(rich);
        s.pump();
        expectDelivery(s.deliveries, id - 1, id, failed, u"", "", "Data from two owners is never combined");
    }
    s.expectReadable(4);
}

void staleAndRepeatedNotificationsAreIgnored() {
    Session s;
    s.own();
    s.startRead(1, false);
    s.offer(s.asked("TARGETS"), {x11Utf8Name});  // answered, but not dispatched before the next read
    s.startRead(2, false);
    s.pump();
    check(s.deliveries.empty(), "The replaced read's answer completes nothing");
    const auto targets = s.asked("TARGETS");
    s.offer(targets, {x11Utf8Name});
    s.pump();
    const auto text = s.asked(x11Utf8Name);
    s.notify(targets, targets.property);  // repeated while the text is awaited
    s.pump();
    check(s.deliveries.empty(), "A repeated notification for another target completes nothing");
    s.expectNothingAsked();
    s.put(text.requestor, text.property, text.target, 8, text8, sizeof(text8) - 1);
    s.notify(text, text.property);
    s.notify(text, text.property);
    s.pump();
    expectDelivery(s.deliveries, 0, 2, ok, text16, "", "The current read completes once");
    test::advanceClock(6s);
    s.expire();
    check(s.deliveries.size() == 1, "Neither the replaced nor the completed read is reported later");
}
}

// Legacy case: write succeeds only once the selection is owned
TEST(LinuxX11ClipboardEvents, writeSucceedsOnlyOnceTheSelectionIsOwned) {
    writeSucceedsOnlyOnceTheSelectionIsOwned();
}

// Legacy case: write fails when a newer owner wins
TEST(LinuxX11ClipboardEvents, writeFailsWhenANewerOwnerWins) {
    writeFailsWhenANewerOwnerWins();
}

// Legacy case: a replaced write is never reported
TEST(LinuxX11ClipboardEvents, aReplacedWriteIsNeverReported) {
    aReplacedWriteIsNeverReported();
}

// Legacy case: TARGETS and formats are supplied
TEST(LinuxX11ClipboardEvents, targetsAndFormatsAreSupplied) {
    targetsAndFormatsAreSupplied();
}

// Legacy case: large data is supplied in parts
TEST(LinuxX11ClipboardEvents, largeDataIsSuppliedInParts) {
    largeDataIsSuppliedInParts();
}

// Legacy case: new contents do not mix into a transfer
TEST(LinuxX11ClipboardEvents, newContentsDoNotMixIntoATransfer) {
    newContentsDoNotMixIntoATransfer();
}

// Legacy case: an abandoned transfer expires
TEST(LinuxX11ClipboardEvents, anAbandonedTransferExpires) {
    anAbandonedTransferExpires();
}

// Legacy case: losing the selection stops the old contents
TEST(LinuxX11ClipboardEvents, losingTheSelectionStopsTheOldContents) {
    losingTheSelectionStopsTheOldContents();
}

// Legacy case: a late SelectionClear keeps the new contents
TEST(LinuxX11ClipboardEvents, aLateSelectionClearKeepsTheNewContents) {
    aLateSelectionClearKeepsTheNewContents();
}

// Legacy case: plain and rich text are read
TEST(LinuxX11ClipboardEvents, plainAndRichTextAreRead) {
    plainAndRichTextAreRead();
}

// Legacy case: an absent text format is not a failure
TEST(LinuxX11ClipboardEvents, anAbsentTextFormatIsNotAFailure) {
    anAbsentTextFormatIsNotAFailure();
}

// Legacy case: a failed styled transfer keeps the plain text
TEST(LinuxX11ClipboardEvents, aFailedStyledTransferKeepsThePlainText) {
    aFailedStyledTransferKeepsThePlainText();
}

// Legacy case: a failed text transfer fails
TEST(LinuxX11ClipboardEvents, aFailedTextTransferFails) {
    aFailedTextTransferFails();
}

// Legacy case: text is delivered whole or the read fails
TEST(LinuxX11ClipboardEvents, textIsDeliveredWholeOrTheReadFails) {
    textIsDeliveredWholeOrTheReadFails();
}

// Legacy case: incremental data is received
TEST(LinuxX11ClipboardEvents, incrementalDataIsReceived) {
    incrementalDataIsReceived();
}

// Legacy case: an incomplete text transfer fails
TEST(LinuxX11ClipboardEvents, anIncompleteTextTransferFails) {
    anIncompleteTextTransferFails();
}

// Legacy case: an owner change between text and styled data fails
TEST(LinuxX11ClipboardEvents, anOwnerChangeBetweenTextAndStyledDataFails) {
    anOwnerChangeBetweenTextAndStyledDataFails();
}

// Legacy case: stale and repeated notifications are ignored
TEST(LinuxX11ClipboardEvents, staleAndRepeatedNotificationsAreIgnored) {
    staleAndRepeatedNotificationsAreIgnored();
}

int main(int argc, char** argv) {
    // The case inventory lists the cases without any of the setup below.
    if (argc == 2 && std::string_view(argv[1]) == "--gtest_list_tests") {
        testing::InitGoogleTest(&argc, argv);
        return RUN_ALL_TESTS();
    }
    if (!std::getenv("ISODUO_ISOLATED_X11")) {
        std::cout << "Run through CTest (tests/xvfb_session.cmake): this test replaces the X server's clipboard\n";
        return 1;
    }
    {
        const auto display = connect();
        if (XGetSelectionOwner(display.get(), XInternAtom(display.get(), "CLIPBOARD", False)) != None) {
            std::cout << "This X server already has a clipboard owner, so it is not the test's own\n";
            return 1;
        }
    }
    test::requireMovableClock();
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
