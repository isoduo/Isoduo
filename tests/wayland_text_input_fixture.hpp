#pragma once
// A text-input-v3 peer without a compositor, for tests of WaylandIme (linux_wayland_ime.cpp).
//
// It owns a Wayland connection to a socket nobody serves. The requests WaylandIme makes (enable, disable, commit and
// the rest) are marshaled into that socket and never answered, so the input method's protocol state is whatever the
// test says it is. The test plays the compositor: it calls the same listener WaylandIme registers with libwayland,
// one event at a time, in any order, and chooses each `done` serial. Messages that real compositors and input
// methods race against each other (a late commit_string, a bare done) become deterministic.
//
// Reused by the Wayland and X11 input method tests of isoduo/Isoduo-issues#323: drive the events through this class
// and put the property under test in the test, not in the fixture.
#include "check.hpp"
#include "linux_wayland_ime.hpp"
#include "text-input-v3-client-protocol.h"
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include <wayland-client.h>

namespace isoduo::detail {
// Friend of WaylandIme: the fixture reaches the registered listener, its proxy and its commit counter through it.
struct WaylandImeTestAccess {
    static const zwp_text_input_v3_listener& listener() { return WaylandIme::listener_; }
    static zwp_text_input_v3* input(WaylandIme& ime) { return ime.input_; }
    static std::uint32_t serial(const WaylandIme& ime) { return ime.serial_; }
    static std::uint32_t enabledAt(const WaylandIme& ime) { return ime.enabledAt_; }
};
}

namespace test {
class FakeTextInput {
public:
    FakeTextInput() {
        int fds[2];
        check(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) == 0, "Create the connection's socket pair");
        peer_ = fds[0];
        display_ = wl_display_connect_to_fd(fds[1]);
        check(display_ != nullptr, "Connect to the unserved socket");
        auto* registry = wl_display_get_registry(display_);
        // Globals nobody announced: bind only creates the client-side proxies the requests need.
        auto* seat = static_cast<wl_seat*>(wl_registry_bind(registry, 1, &wl_seat_interface, 1));
        auto* compositor = static_cast<wl_compositor*>(wl_registry_bind(registry, 2, &wl_compositor_interface, 1));
        surface_ = wl_compositor_create_surface(compositor);
        ime_ = std::make_unique<isoduo::detail::WaylandIme>([this](isoduo::detail::ImeEdit edit) {
            edits.push_back(std::move(edit));
        });
        ime_->surface(surface_);
        ime_->bind(registry, 3);
        ime_->seat(seat);
        input_ = isoduo::detail::WaylandImeTestAccess::input(*ime_);
        check(input_ != nullptr, "WaylandIme created its text input");
        proxies_ = {registry, seat, compositor};
    }
    ~FakeTextInput() {
        ime_.reset();
        wl_surface_destroy(surface_);
        wl_compositor_destroy(static_cast<wl_compositor*>(proxies_[2]));
        wl_seat_destroy(static_cast<wl_seat*>(proxies_[1]));
        wl_registry_destroy(static_cast<wl_registry*>(proxies_[0]));
        wl_display_disconnect(display_);
        close(peer_);
    }
    FakeTextInput(const FakeTextInput&) = delete;
    FakeTextInput& operator=(const FakeTextInput&) = delete;

    isoduo::detail::WaylandIme& ime() { return *ime_; }
    // The number of commit requests WaylandIme has sent: the serial a compositor that has received them all reports.
    std::uint32_t commits() const { return isoduo::detail::WaylandImeTestAccess::serial(*ime_); }
    std::uint32_t enabledAt() const { return isoduo::detail::WaylandImeTestAccess::enabledAt(*ime_); }

    // Compositor events, in the order of the protocol's listener.
    void enter() { listener().enter(ime_.get(), input_, surface_); }
    void leave() { listener().leave(ime_.get(), input_, surface_); }
    void preedit(const char* text, std::int32_t begin, std::int32_t end) {
        listener().preedit_string(ime_.get(), input_, text, begin, end);
    }
    void commit(const char* text) { listener().commit_string(ime_.get(), input_, text); }
    void deleteSurrounding(std::uint32_t before, std::uint32_t after) {
        listener().delete_surrounding_text(ime_.get(), input_, before, after);
    }
    void done(std::uint32_t serial) { listener().done(ime_.get(), input_, serial); }

    // What WaylandIme delivered to its owner since the test took it last.
    std::vector<isoduo::detail::ImeEdit> edits;
    std::vector<isoduo::detail::ImeEdit> take() { return std::exchange(edits, {}); }

private:
    static const zwp_text_input_v3_listener& listener() { return isoduo::detail::WaylandImeTestAccess::listener(); }
    int peer_ = -1;
    wl_display* display_ = nullptr;
    wl_surface* surface_ = nullptr;
    zwp_text_input_v3* input_ = nullptr;
    std::array<void*, 3> proxies_{};
    std::unique_ptr<isoduo::detail::WaylandIme> ime_;
};
}
