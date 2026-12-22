// The Wayland clipboard backend (linux_wayland_clipboard.cpp) inside the production host window, against data device
// events a test sends from its own compositor (tests/wayland_compositor_fixture.hpp; no compositor runs). Data moves
// through real pipes and the backend's non-blocking I/O, one host poll at a time.
#include "linux_clipboard_fixture.hpp"
#include "wayland_compositor_fixture.hpp"
#include <csignal>
#include <fcntl.h>
#include <poll.h>

using namespace isoduo;
using namespace std::chrono_literals;
using detail::NativeEvent;
using test::check;
using test::expectDelivery;
using test::FakeCompositor;

namespace {
const Result ok{};
const Result failed{Status::failed, u"Clipboard transfer failed"};
const Result noText{Status::notSupported, u"Clipboard has no text"};

constexpr char utf8Name[] = "text/plain;charset=utf-8";
constexpr char plainName[] = "text/plain";
constexpr char x11Name[] = "UTF8_STRING";
constexpr char richName[] = "Isoduo.RichText.1";
constexpr char richMimeName[] = "application/x-isoduo-rich-text;version=1";
constexpr char legacyName[] = "LcarsUI.RichText.1";
constexpr char legacyMimeName[] = "application/x-lcarsui-rich-text;version=1";
constexpr std::string_view markerPrefix = "application/x-isoduo-selection-";

constexpr char16_t text16[] = u"繁體中文 é 🙂\nIsoduo";
constexpr char text8[] = "繁體中文 é 🙂\nIsoduo";
const std::string richBytes = "{\"text\":\"繁體中文\",\"bold\":[0,4]}";

// One end of a pipe, closed with the object.
class Pipe {
public:
    explicit Pipe(int fd) : fd_(fd) { check(fcntl(fd_, F_SETFL, O_NONBLOCK) == 0, "Make the pipe non-blocking"); }
    Pipe(Pipe&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Pipe& operator=(Pipe&& other) noexcept {
        close();
        fd_ = std::exchange(other.fd_, -1);
        return *this;
    }
    ~Pipe() { close(); }
    void close() {
        if (fd_ >= 0) ::close(std::exchange(fd_, -1));
    }
    int fd() const { return fd_; }
    // Whether the other end of a write pipe is closed.
    bool abandoned() const {
        pollfd state{fd_, POLLOUT, 0};
        return ::poll(&state, 1, 0) == 1 && (state.revents & POLLERR);
    }

private:
    int fd_;
};

struct Host {
    FakeCompositor compositor;
    test::Deliveries deliveries;
    std::uint32_t pointerSerial = 100;

    explicit Host(std::uint32_t dataDevices = 3) : compositor(test::WaylandGlobals{.dataDeviceManager = dataDevices}) {
        compositor.open();
        wl_seat_send_capabilities(compositor.seat(), WL_SEAT_CAPABILITY_KEYBOARD);
        pump();
    }
    detail::AsyncClipboard& clipboard() { return compositor.window().clipboard(); }
    void pump(int times = 1) {
        for (int i = 0; i < times; ++i)
            for (auto& event : compositor.take())
                if (event.kind == NativeEvent::Kind::clipboard) deliveries.push_back(std::move(*event.clipboard));
    }
    void focus() {
        wl_array keys;
        wl_array_init(&keys);
        wl_keyboard_send_enter(compositor.keyboard(), compositor.serial(), compositor.surface(), &keys);
        wl_array_release(&keys);
        pump();
    }
    void unfocus() {
        wl_keyboard_send_leave(compositor.keyboard(), compositor.serial(), compositor.surface());
        pump();
    }
    void serial() { compositor.window().clipboardSerial(++pointerSerial); }

    // ---- the compositor offering another client's selection ----

    wl_resource* offer(std::initializer_list<std::string_view> formats) {
        auto* offer = compositor.dataOffer();
        for (const auto format : formats) wl_data_offer_send_offer(offer, std::string(format).c_str());
        select(offer);
        return offer;
    }
    void select(wl_resource* offer) {
        wl_data_device_send_selection(compositor.resource("wl_data_device"), offer);
        pump();
    }
    void startRead(std::uint64_t request, bool rich) {
        const auto before = deliveries.size();
        compositor.receives.clear();
        check(clipboard().read(request, rich).status == Status::ok, "The read is admitted");
        check(deliveries.size() == before, "Admission is not completion");
        pump();
    }
    // Takes the pipe the clipboard passed for a format.
    Pipe receiving(std::string_view format) {
        for (auto& receive : compositor.receives)
            if (receive.format == format && receive.fd >= 0) return Pipe(std::exchange(receive.fd, -1));
        check(false, ("The clipboard receives " + std::string(format)).c_str());
        return Pipe(-1);
    }
    void write(Pipe& pipe, std::string_view bytes) {
        for (int attempts = 0; !bytes.empty(); ++attempts) {
            check(attempts < 5000, "The clipboard keeps reading");
            const auto count = ::write(pipe.fd(), bytes.data(), bytes.size());
            if (count > 0) bytes.remove_prefix(static_cast<std::size_t>(count));
            else check(count < 0 && errno == EAGAIN, "Write to the clipboard's pipe");
            pump();
        }
    }
    void finish(Pipe& pipe, std::string_view bytes) {
        write(pipe, bytes);
        pipe.close();
        pump(4);
    }
    void expectReadable(std::uint64_t request) {
        offer({utf8Name});
        const auto before = deliveries.size();
        startRead(request, false);
        auto pipe = receiving(utf8Name);
        finish(pipe, text8);
        expectDelivery(deliveries, before, request, ok, text16, "", "A later read completes");
    }

    // ---- the backend's own sources ----

    // Admits a write and returns the index of the source it created.
    std::size_t startWrite(std::uint64_t request, std::u16string text, std::string rich = {}) {
        const auto sources = compositor.sourceFormats.size();
        const auto selections = compositor.selections.size();
        const auto before = deliveries.size();
        serial();
        check(clipboard().write(request, {std::move(text), std::move(rich)}).status == Status::ok,
              "The write is admitted");
        check(deliveries.size() == before, "Admission is not completion");
        pump();
        check(compositor.sourceFormats.size() == sources + 1 && compositor.selections.size() == selections + 1 &&
              compositor.selections.back() == std::pair{static_cast<int>(sources), pointerSerial},
              "The new source is set as the selection with the input serial");
        return sources;
    }
    std::string marker(std::size_t source) const {
        const auto& formats = compositor.sourceFormats.at(source);
        check(!formats.empty() && formats.back().starts_with(markerPrefix), "A source offers its marker");
        return formats.back();
    }
    std::size_t publish(std::uint64_t request, std::u16string text, std::string rich = {}) {
        const auto source = startWrite(request, std::move(text), std::move(rich));
        const auto before = deliveries.size();
        offer({utf8Name, marker(source)});
        expectDelivery(deliveries, before, request, ok, u"", "", "The marked selection confirms the write once");
        return source;
    }
    wl_resource* source(std::size_t index) { return compositor.resource("source" + std::to_string(index)); }
    bool sourceAlive(std::size_t index) const { return compositor.alive("source" + std::to_string(index)); }
    void cancel(std::size_t index) {
        wl_data_source_send_cancelled(source(index));
        pump();
    }
    // Asks a source for a format, as the compositor does for another client, and returns the reading end.
    Pipe request(std::size_t index, std::string_view format, int capacity = 0) {
        int fds[2];
        check(pipe2(fds, O_CLOEXEC) == 0, "Create a pipe");
        if (capacity) check(fcntl(fds[1], F_SETPIPE_SZ, capacity) >= capacity, "Set the pipe's size");
        Pipe reader(fds[0]);
        wl_data_source_send_send(source(index), std::string(format).c_str(), fds[1]);
        close(fds[1]);
        pump();
        return reader;
    }
    std::string drain(Pipe& pipe) {
        std::string result;
        char chunk[8192];
        for (int attempts = 0; attempts < 20000;) {
            const auto count = ::read(pipe.fd(), chunk, sizeof chunk);
            if (count == 0) return result;
            if (count > 0) result.append(chunk, static_cast<std::size_t>(count));
            else {
                check(errno == EAGAIN, "Read from the clipboard's pipe");
                ++attempts;
                pump();
            }
        }
        check(false, "The clipboard closes its pipe");
        return result;
    }
    void expectSupplied(std::size_t index, std::string_view format, std::string_view bytes) {
        auto pipe = request(index, format);
        check(drain(pipe) == bytes, ("The source supplies " + std::string(format)).c_str());
    }
};

// ---- reading ----

void plainAndRichTextAreRead() {
    Host host;
    host.offer({utf8Name, richMimeName});
    check(host.clipboard().hasText(), "The offered text is announced");
    host.startRead(7, true);
    check(host.compositor.receives.size() == 2, "Text and styled data are received together");
    auto text = host.receiving(utf8Name), rich = host.receiving(richMimeName);
    host.finish(text, text8);
    check(host.deliveries.empty(), "Text alone does not complete a rich read");
    host.finish(rich, richBytes);
    expectDelivery(host.deliveries, 0, 7, ok, text16, richBytes, "Text and styled data are delivered");

    host.startRead(8, false);
    check(host.compositor.receives.size() == 1, "A plain read receives text only");
    text = host.receiving(utf8Name);
    host.finish(text, text8);
    expectDelivery(host.deliveries, 1, 8, ok, text16, "", "The text is delivered");

    const std::initializer_list<const char*> preference{richMimeName, richName, legacyMimeName, legacyName};
    std::uint64_t request = 10;
    for (auto first = preference.begin(); first != preference.end(); ++first, ++request) {
        const auto before = host.deliveries.size();
        auto* offer = host.compositor.dataOffer();
        for (auto format = preference.end(); format != first;) wl_data_offer_send_offer(offer, *--format);
        wl_data_offer_send_offer(offer, utf8Name);
        host.select(offer);
        host.startRead(request, true);
        text = host.receiving(utf8Name);
        rich = host.receiving(*first);
        host.finish(text, text8);
        host.finish(rich, richBytes);
        expectDelivery(host.deliveries, before, request, ok, text16, richBytes, "The preferred styled format is read");
    }

    const std::pair<std::vector<const char*>, const char*> texts[] = {
        {{plainName, x11Name, utf8Name}, utf8Name}, {{plainName, x11Name}, x11Name}, {{plainName}, plainName}};
    for (const auto& [offered, read] : texts) {
        const auto before = host.deliveries.size();
        auto* offer = host.compositor.dataOffer();
        for (const auto* format : offered) wl_data_offer_send_offer(offer, format);
        host.select(offer);
        host.startRead(++request, false);
        text = host.receiving(read);
        host.finish(text, text8);
        expectDelivery(host.deliveries, before, request, ok, text16, "", "The preferred text format is read");
    }
}

void anAbsentTextFormatIsNotAFailure() {
    Host host;
    const auto expectNone = [&](const char* expectation) {
        const auto result = host.clipboard().read(1, true);
        check(!host.clipboard().hasText() && result.status == noText.status && result.message == noText.message,
              expectation);
        host.pump(2);
        check(host.compositor.receives.empty() && host.deliveries.empty(), "Nothing is received or delivered");
    };
    expectNone("Without a selection the read answers at once");
    host.offer({"image/png", richMimeName});
    expectNone("A selection without a text format is unsupported");
    host.offer({utf8Name});
    host.select(nullptr);
    expectNone("A cleared selection has no text");
    host.expectReadable(2);
}

void aFailedStyledTransferKeepsThePlainText() {
    Host host;
    host.offer({utf8Name, richName});
    host.startRead(1, true);
    auto text = host.receiving(utf8Name), rich = host.receiving(richName);
    host.finish(text, text8);
    host.write(rich, "{\"partial\"");
    test::advanceClock(4s);
    host.pump();
    check(host.deliveries.empty(), "The styled data is awaited until the deadline");
    test::advanceClock(2s);
    host.pump();
    expectDelivery(host.deliveries, 0, 1, ok, text16, "", "A stalled styled transfer leaves the text");

    host.startRead(2, true);
    text = host.receiving(utf8Name);
    rich = host.receiving(richName);
    host.finish(text, text8);
    // One byte more than a clipboard value may hold; the backend stops reading there.
    const std::string oversized(16 * 1024 * 1024 + 1, 'x');
    std::size_t offset = 0;
    signal(SIGPIPE, SIG_IGN);
    for (int attempts = 0; offset < oversized.size() && !rich.abandoned() && attempts < 5000; ++attempts) {
        const auto count = ::write(rich.fd(), oversized.data() + offset, oversized.size() - offset);
        if (count > 0) offset += static_cast<std::size_t>(count);
        host.pump();
    }
    signal(SIGPIPE, SIG_DFL);
    host.pump(4);
    expectDelivery(host.deliveries, 1, 2, ok, text16, "", "Styled data over the limit leaves the text");
}

void aFailedTextTransferFails() {
    Host host;
    host.offer({utf8Name, richName});
    host.startRead(1, true);
    auto text = host.receiving(utf8Name), rich = host.receiving(richName);
    host.write(text, "partial");
    host.finish(rich, richBytes);
    test::advanceClock(4s);
    host.pump();
    check(host.deliveries.empty(), "The text is awaited until the deadline");
    test::advanceClock(2s);
    host.pump();
    expectDelivery(host.deliveries, 0, 1, failed, u"", "", "Text without an end is not a result");
    check(text.abandoned(), "The clipboard closes the stalled pipe");

    host.startRead(2, false);
    text = host.receiving(utf8Name);
    host.finish(text, "bad \xff byte");
    expectDelivery(host.deliveries, 1, 2, failed, u"", "", "Text that is not UTF-8 fails");
    host.expectReadable(3);
}

// A known difference, reported from isoduo/Isoduo-issues#328: the UTF-8 conversion (utf.hpp) drops an incomplete last
// character without an error, so a source that closes its pipe inside a character completes the read as a success.
// Change the expectation with the fix.
void textCutInItsLastCharacterIsAccepted() {
    Host host;
    host.offer({utf8Name});
    host.startRead(1, false);
    auto text = host.receiving(utf8Name);
    host.finish(text, "cut \xe7\xb9");
    expectDelivery(host.deliveries, 0, 1, ok, u"cut ", "", "The incomplete character is dropped");
}

void aChangedSourceFailsTheRead() {
    Host host;
    std::uint64_t request = 1;
    for (const int change : {0, 1, 2}) {
        host.offer({utf8Name});
        host.startRead(request, false);
        auto old = host.receiving(utf8Name);
        host.write(old, "old source ");
        if (change == 0) host.offer({utf8Name});
        else if (change == 1) host.select(nullptr);
        else {
            host.focus();
            host.unfocus();
        }
        expectDelivery(host.deliveries, request - 1, request, failed, u"", "", "A changed selection fails the read");
        check(old.abandoned(), "and stops reading the old source");
        host.expectReadable(request + 1);
        request += 2;
    }
}

void staleAndRepeatedNotificationsAreIgnored() {
    Host host;
    auto* offer = host.offer({utf8Name});
    host.startRead(1, false);
    auto first = host.receiving(utf8Name);
    host.startRead(2, false);
    check(first.abandoned(), "A new read drops the replaced one");
    auto second = host.receiving(utf8Name);
    host.select(offer);  // the same selection again
    check(host.deliveries.empty(), "A repeated selection does not fail the read");
    host.finish(second, text8);
    expectDelivery(host.deliveries, 0, 2, ok, text16, "", "Only the current read completes");
    host.select(offer);
    test::advanceClock(6s);
    host.pump(2);
    check(host.deliveries.size() == 1, "Neither the replaced nor the completed read is reported later");
}

void largeDataIsReceived() {
    Host host;
    const auto value = test::largeText(300'000);
    const auto styles = test::largeBytes(200'000);
    host.offer({utf8Name, richName});
    host.startRead(1, true);
    auto text = host.receiving(utf8Name), rich = host.receiving(richName);
    host.finish(rich, styles);
    host.finish(text, value.utf8);
    expectDelivery(host.deliveries, 0, 1, ok, value.utf16, styles, "Both values arrive byte for byte");
}

// ---- providing ----

void aWriteNeedsFocusAndAnInputSerial() {
    Host host;
    const auto expectRefused = [&](const char* expectation) {
        const auto result = host.clipboard().write(1, {text16, {}});
        check(result.status == failed.status && result.message == failed.message, expectation);
        host.pump(2);
        check(host.compositor.sourceFormats.empty() && host.compositor.selections.empty() && host.deliveries.empty(),
              "A refused write sends and reports nothing");
    };
    expectRefused("Without focus or a serial the write fails");
    host.focus();
    expectRefused("Without a serial the write fails");
    host.unfocus();
    host.serial();
    expectRefused("Without focus the write fails");
    host.focus();
    host.serial();
    host.unfocus();
    host.focus();
    expectRefused("Losing focus forgets the serial");
    host.publish(2, text16);
}

void aWriteIsConfirmedByItsOwnMarker() {
    Host host;
    host.focus();
    const auto source = host.startWrite(1, text16, richBytes);
    const auto marker = host.marker(source);
    check(host.compositor.sourceFormats[source] == std::vector<std::string>{utf8Name, plainName, x11Name, richName,
          richMimeName, marker}, "The source offers each format and its marker");
    host.pump(2);
    check(host.deliveries.empty(), "set_selection alone confirms nothing");
    host.offer({utf8Name, plainName, std::string(markerPrefix) + "1-999999"});
    check(host.deliveries.empty(), "Another source's marker confirms nothing");
    auto* echo = host.offer({utf8Name, marker});
    expectDelivery(host.deliveries, 0, 1, ok, u"", "", "Its own marker confirms the write");
    host.select(echo);
    host.offer({marker});
    check(host.deliveries.size() == 1, "A confirmed write is reported once");

    const auto plain = host.startWrite(2, text16);
    check(host.compositor.sourceFormats[plain] == std::vector<std::string>{utf8Name, plainName, x11Name,
          host.marker(plain)}, "A value without styles offers no styled format");
    check(host.marker(plain) != marker, "Each source has its own marker");
}

void anUnconfirmedWriteFails() {
    Host host;
    host.focus();
    const auto cancelled = host.startWrite(1, u"cancelled");
    const auto marker = host.marker(cancelled);
    host.cancel(cancelled);
    expectDelivery(host.deliveries, 0, 1, failed, u"", "", "cancelled before confirmation fails the write");
    check(!host.sourceAlive(cancelled), "The cancelled source is destroyed");
    host.offer({marker});
    check(host.deliveries.size() == 1, "A later echo reports nothing more");

    const auto silent = host.startWrite(2, u"silent");
    test::advanceClock(4s);
    host.pump();
    check(host.deliveries.size() == 1 && host.sourceAlive(silent), "Confirmation is awaited until the deadline");
    test::advanceClock(2s);
    host.pump(2);
    expectDelivery(host.deliveries, 1, 2, failed, u"", "", "An unconfirmed write times out");
    check(!host.sourceAlive(silent), "The timed out source is destroyed");
    host.publish(3, u"later");
}

void aReplacedWriteIsNeverReported() {
    Host host;
    host.focus();
    const auto first = host.startWrite(1, u"first");
    const auto marker = host.marker(first);
    const auto second = host.startWrite(2, u"second");
    check(!host.sourceAlive(first), "The replaced source is destroyed");
    host.offer({marker});
    check(host.deliveries.empty(), "The replaced source's marker confirms nothing");
    host.offer({host.marker(second)});
    expectDelivery(host.deliveries, 0, 2, ok, u"", "", "Only the latest write is reported");
}

void requestedFormatsAreSupplied() {
    Host host;
    host.focus();
    const auto source = host.publish(1, text16, richBytes);
    for (const auto* format : {utf8Name, plainName, x11Name}) host.expectSupplied(source, format, text8);
    for (const auto* format : {richName, richMimeName}) host.expectSupplied(source, format, richBytes);
    for (const auto& format : {std::string("image/png"), std::string(legacyName), host.marker(source)})
        host.expectSupplied(source, format, "");
    const auto plain = host.publish(2, u"plain only");
    for (const auto* format : {richName, richMimeName}) host.expectSupplied(plain, format, "");
    host.expectSupplied(plain, utf8Name, "plain only");
    check(host.deliveries.size() == 2, "Supplying data reports nothing");
}

void aFullPipeResumes() {
    Host host;
    host.focus();
    const auto value = test::largeText(300'000);
    const auto source = host.publish(1, value.utf16, test::largeBytes(200'000));
    auto text = host.request(source, utf8Name, 4096);
    auto rich = host.request(source, richName, 4096);
    host.pump(10);  // both pipes are full and the backend keeps them
    check(host.drain(text) == value.utf8, "The text arrives byte for byte after the pipe was full");
    check(host.drain(rich) == test::largeBytes(200'000), "The styled data arrives byte for byte");
}

void aPeerThatClosesEarlyIsHarmless() {
    Host host;
    host.focus();
    const auto value = test::largeText(300'000);
    const auto source = host.publish(1, value.utf16);
    // SIGPIPE keeps its default action, which would end this program.
    struct sigaction action{};
    check(sigaction(SIGPIPE, nullptr, &action) == 0 && action.sa_handler == SIG_DFL, "SIGPIPE is not ignored");
    auto early = host.request(source, utf8Name, 4096);
    host.pump(2);
    early.close();
    host.pump(4);
    {
        int fds[2];
        check(pipe2(fds, O_CLOEXEC) == 0, "Create a pipe");
        close(fds[0]);  // closed before the first write
        wl_data_source_send_send(host.source(source), utf8Name, fds[1]);
        close(fds[1]);
        host.pump(4);
    }
    host.expectSupplied(source, utf8Name, value.utf8);
}

void aStalledSendExpires() {
    Host host;
    host.focus();
    const auto value = test::largeText(300'000);
    const auto source = host.publish(1, value.utf16);
    auto stalled = host.request(source, utf8Name, 4096);
    host.pump(2);
    auto patient = host.request(source, utf8Name, 4096);
    test::advanceClock(4s);
    host.pump(2);
    check(host.drain(patient) == value.utf8, "A send is alive before its deadline");
    test::advanceClock(2s);
    host.pump(2);
    const auto received = host.drain(stalled);
    check(received.size() < value.utf8.size() && value.utf8.starts_with(received),
          "An expired send closes its pipe with what it had written");
    host.expectSupplied(source, utf8Name, value.utf8);
}

void losingOwnershipLeavesTheNewSource() {
    Host host;
    host.focus();
    const auto first = test::largeText(300'000, 'a');
    const auto old = host.publish(1, first.utf16);
    auto inFlight = host.request(old, utf8Name, 4096);
    const auto pending = host.startWrite(2, u"second");
    host.cancel(old);
    check(!host.sourceAlive(old) && host.sourceAlive(pending), "Only the cancelled source is destroyed");
    check(host.deliveries.size() == 1, "Cancelling the old source leaves the pending write");
    host.offer({host.marker(pending)});
    expectDelivery(host.deliveries, 1, 2, ok, u"", "", "The new write is confirmed");
    host.expectSupplied(pending, utf8Name, "second");
    check(host.drain(inFlight) == first.utf8, "A send in progress finishes from the source it started with");

    const auto third = host.publish(3, u"third");
    host.cancel(pending);
    check(!host.sourceAlive(pending) && host.deliveries.size() == 3, "A lost, confirmed source reports nothing");
    host.expectSupplied(third, utf8Name, "third");
}

void withoutADataDeviceTheClipboardIsUnsupported() {
    Host host(0);
    host.focus();
    host.serial();
    const auto read = host.clipboard().read(1, false);
    const auto write = host.clipboard().write(2, {text16, {}});
    const Result unavailable{Status::notSupported, u"Wayland clipboard unavailable"};
    check(!host.clipboard().hasText() && read.status == unavailable.status && read.message == unavailable.message &&
          write.status == unavailable.status && write.message == unavailable.message,
          "Both operations answer at once");
    host.pump(2);
    check(host.deliveries.empty(), "An immediate result has no delivery");
}
}

int main() {
    test::requireMovableClock();
    const test::Case cases[] = {
        {"plain and rich text are read", plainAndRichTextAreRead},
        {"an absent text format is not a failure", anAbsentTextFormatIsNotAFailure},
        {"a failed styled transfer keeps the plain text", aFailedStyledTransferKeepsThePlainText},
        {"a failed text transfer fails", aFailedTextTransferFails},
        {"known difference: text cut in its last character is accepted", textCutInItsLastCharacterIsAccepted},
        {"a changed source fails the read", aChangedSourceFailsTheRead},
        {"stale and repeated notifications are ignored", staleAndRepeatedNotificationsAreIgnored},
        {"large data is received", largeDataIsReceived},
        {"a write needs focus and an input serial", aWriteNeedsFocusAndAnInputSerial},
        {"a write is confirmed by its own marker", aWriteIsConfirmedByItsOwnMarker},
        {"an unconfirmed write fails", anUnconfirmedWriteFails},
        {"a replaced write is never reported", aReplacedWriteIsNeverReported},
        {"requested formats are supplied", requestedFormatsAreSupplied},
        {"a full pipe resumes", aFullPipeResumes},
        {"a peer that closes early is harmless", aPeerThatClosesEarlyIsHarmless},
        {"a stalled send expires", aStalledSendExpires},
        {"losing ownership leaves the new source", losingOwnershipLeavesTheNewSource},
        {"without a data device the clipboard is unsupported", withoutADataDeviceTheClipboardIsUnsupported},
    };
    return test::run("wayland_clipboard_events", cases);
}
