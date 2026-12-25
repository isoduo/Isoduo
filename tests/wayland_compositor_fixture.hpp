#pragma once
// A compositor inside the test process, for tests of the Wayland host window (linux_wayland.cpp).
//
// The window connects to one end of a socket pair (WAYLAND_SOCKET), so no compositor runs and the production window
// needs no test entry point. The fixture serves the globals the test names with libwayland-server, records the
// requests the window sends and leaves every later event to the test, which sends it on the matching resource and then
// calls pump(). The events reach the registered listeners through libwayland, one host poll at a time.
//
// The fixture answers on its own only what creating a window needs: the registry, wl_display.sync (libwayland) and
// the configure that follows the first surface commit. Put the property under test in the test, not in the fixture.
//
// A test of the whole desktop host also needs a renderer that can present. It sets `presents`, serves shared memory and
// connects the host with connect() instead of open().
#include "check.hpp"
#include "linux_window.hpp"
#include "fractional-scale-v1-client-protocol.h"
#include "fractional-scale-v1-server-protocol.h"
#include "text-input-v3-client-protocol.h"
#include "text-input-v3-server-protocol.h"
#include "viewporter-server-protocol.h"
#include "xdg-shell-server-protocol.h"
#include <wayland-server.h>
#include <xkbcommon/xkbcommon.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace test {
// The versions the compositor announces. Zero leaves the global out.
struct WaylandGlobals {
    std::uint32_t compositor = 6, shell = 6, seat = 8, output = 4, fractionalScale = 1, viewporter = 1, textInput = 1;
    std::uint32_t dataDeviceManager = 0;  // the clipboard tests announce it
};

class FakeCompositor {
public:
    explicit FakeCompositor(const WaylandGlobals& globals = {}) {
        server_ = wl_display_create();
        check(server_ != nullptr, "Create the compositor");
        if (globals.compositor) announce("wl_compositor", &wl_compositor_interface, globals.compositor);
        if (globals.shell) announce("xdg_wm_base", &xdg_wm_base_interface, globals.shell);
        if (globals.viewporter) announce("wp_viewporter", &wp_viewporter_interface, globals.viewporter);
        if (globals.fractionalScale)
            announce("wp_fractional_scale_manager_v1", &wp_fractional_scale_manager_v1_interface, globals.fractionalScale);
        if (globals.textInput)
            announce("zwp_text_input_manager_v3", &zwp_text_input_manager_v3_interface, globals.textInput);
        if (globals.dataDeviceManager)
            announce("wl_data_device_manager", &wl_data_device_manager_interface, globals.dataDeviceManager);
        if (globals.seat) announce("wl_seat", &wl_seat_interface, globals.seat);
        if (globals.output) announce("wl_output", &wl_output_interface, globals.output);
    }
    ~FakeCompositor() {
        window_.reset();
        for (const auto& receive : receives)
            if (receive.fd >= 0) ::close(receive.fd);
        if (client_) wl_client_destroy(client_);
        wl_display_destroy(server_);
    }
    FakeCompositor(const FakeCompositor&) = delete;
    FakeCompositor& operator=(const FakeCompositor&) = delete;

    // Names a new connection in WAYLAND_SOCKET for the next Wayland window of this process.
    void connect() {
        int fds[2];
        check(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) == 0, "Create the connection's socket pair");
        client_ = wl_client_create(server_, fds[0]);
        check(client_ != nullptr, "Accept the connection");
        // The server destroys the client itself when the window disconnects while it is still serving.
        clientGone_.notify = [](wl_listener* listener, void*) {
            reinterpret_cast<ClientListener*>(listener)->self->client_ = nullptr;
        };
        clientGone_.self = this;
        wl_client_add_destroy_listener(client_, &clientGone_);
        check(setenv("WAYLAND_SOCKET", std::to_string(fds[1]).c_str(), 1) == 0, "Name the window's socket");
    }
    // Serves what has arrived. open() and pump() call it; a test that connects its own host calls it itself.
    void serve(int timeoutMs) {
        wl_display_flush_clients(server_);
        check(wl_event_loop_dispatch(wl_display_get_event_loop(server_), timeoutMs) >= 0, "Read the window's requests");
        wl_display_flush_clients(server_);
    }
    // wl_shm, which a software EGL driver presents through.
    void announceShm() { check(wl_display_init_shm(server_) == 0, "Serve shared memory"); }
    // Each commit releases the attached buffer and completes the frame callbacks, as a visible surface's would.
    bool presents = false;

    // Connects the production window. Its constructor blocks until the compositor answers, so it runs on a second
    // thread while this one serves; afterwards both sides run on this thread.
    isoduo::detail::LinuxWindow& open(int width = 400, int height = 300) {
        connect();
        isoduo::DesktopConfig config;
        config.width = width;
        config.height = height;
        config.renderBackend = isoduo::RenderBackendKind::vulkan;  // the window then needs no EGL driver
        std::atomic<bool> finished = false;
        std::string failure;
        std::thread opening([&] {
            try { window_ = isoduo::detail::makeWaylandWindow(config); }
            catch (...) { failure = "The window did not open on the test compositor"; }
            finished = true;
        });
        while (!finished) {
            wl_event_loop_dispatch(wl_display_get_event_loop(server_), 1);
            wl_display_flush_clients(server_);
        }
        opening.join();
        check(failure.empty(), failure.c_str());
        pump();
        return *window_;
    }
    isoduo::detail::LinuxWindow& window() { return *window_; }

    // Delivers the events sent so far, runs one host poll and takes in the requests the window made.
    void pump() {
        wl_display_flush_clients(server_);
        check(window_->poll(0), "The host poll keeps the connection");
        auto* display = static_cast<wl_display*>(window_->reference().display);
        check(::wl_display_flush(display) >= 0, "Send the window's requests");
        check(wl_event_loop_dispatch(wl_display_get_event_loop(server_), 0) >= 0, "Read the window's requests");
        wl_display_flush_clients(server_);
    }
    // What the window queued for its host since the test took it last.
    std::vector<isoduo::detail::NativeEvent> take() {
        pump();
        return std::exchange(window_->events, {});
    }

    void announce(const std::string& key, const wl_interface* interface, std::uint32_t version) {
        auto global = std::make_unique<Global>();
        global->owner = this;
        global->key = key;
        global->real = interface;
        // A copy lets a test announce a version newer than this machine's libwayland knows.
        global->announced = *interface;
        global->announced.version = static_cast<int>(version);
        global->handle = wl_global_create(server_, &global->announced, static_cast<int>(version), global.get(), bind);
        check(global->handle != nullptr, "Announce a global");
        globals_[key] = std::move(global);
    }
    void announceUnknown(const std::string& key) {
        static const wl_interface unknown{"isoduo_unknown", 1, 0, nullptr, 0, nullptr};
        announce(key, &unknown, 1);
    }
    void withdraw(const std::string& key) { wl_global_remove(globals_.at(key)->handle); }

    // The version the window bound, or 0 when it did not bind the global.
    std::uint32_t boundVersion(const std::string& key) const {
        auto* resource = find(key);
        return resource ?static_cast<std::uint32_t>(wl_resource_get_version(resource)) : 0;
    }
    bool alive(const std::string& key) const { return find(key) != nullptr; }
    wl_resource* resource(const std::string& key) const {
        auto* found = find(key);
        check(found != nullptr, ("The window holds " + key).c_str());
        return found;
    }
    wl_resource* surface() const { return resource("surface"); }
    wl_resource* toplevel() const { return resource("xdg_toplevel"); }
    wl_resource* shellSurface() const { return resource("xdg_surface"); }
    wl_resource* shell() const { return resource("xdg_wm_base"); }
    wl_resource* seat() const { return resource("wl_seat"); }
    wl_resource* keyboard() const { return resource("wl_keyboard"); }
    // `text` is a complete XKB keymap, so a test needs no system keyboard data.
    void sendKeymap(const std::string& text, std::uint32_t format = WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        const auto size = text.size() + 1;  // with the terminator, which the protocol counts
        const int fd = memfd_create("keymap", MFD_CLOEXEC);
        check(fd >= 0 && write(fd, text.c_str(), size) == static_cast<ssize_t>(size), "Write the keymap");
        wl_keyboard_send_keymap(keyboard(), format, fd, static_cast<std::uint32_t>(size));
        close(fd);
    }
    wl_resource* pointer() const { return resource("wl_pointer"); }
    wl_resource* frame() const { return resource("frame"); }
    std::uint32_t serial() { return wl_display_next_serial(server_); }
    // wl_keyboard.enter on the window's surface, with no key held. Delivered at the next pump.
    void enterKeyboard() {
        wl_array keys;
        wl_array_init(&keys);
        wl_keyboard_send_enter(keyboard(), serial(), surface(), &keys);
        wl_array_release(&keys);
    }

    // xdg_toplevel.configure followed by the xdg_surface.configure that applies it. Returns the latter's serial.
    std::uint32_t configure(int width, int height, std::initializer_list<std::uint32_t> states = {}) {
        toplevelConfigure(width, height, states);
        return surfaceConfigure();
    }
    void toplevelConfigure(int width, int height, std::initializer_list<std::uint32_t> states = {}) {
        wl_array array;
        wl_array_init(&array);
        for (auto state : states) *static_cast<std::uint32_t*>(wl_array_add(&array, sizeof state)) = state;
        xdg_toplevel_send_configure(toplevel(), width, height, &array);
        wl_array_release(&array);
    }
    std::uint32_t surfaceConfigure() {
        const auto value = serial();
        xdg_surface_send_configure(shellSurface(), value);
        return value;
    }
    void frameDone() {
        auto* callback = frame();
        wl_callback_send_done(callback, 0);
        wl_resource_destroy(callback);
    }

    // A data offer of the window's data device, to be announced with wl_data_offer.offer and selected by the test.
    wl_resource* dataOffer() {
        static const auto implementation = [] {
            struct wl_data_offer_interface offer{};
            offer.receive = [](wl_client*, wl_resource* resource, const char* format, std::int32_t fd) {
                owner(resource).receives.push_back({format, fd});
            };
            offer.destroy = destroyRequest;
            return offer;
        }();
        auto* device = resource("wl_data_device");
        auto* offer = create(&wl_data_offer_interface, wl_resource_get_version(device), 0, "wl_data_offer",
                             &implementation);
        wl_data_device_send_data_offer(device, offer);
        return offer;
    }

    // What the window asked for, in order.
    struct Receive {
        std::string format;
        int fd;  // the writing end; a test that takes it sets -1
    };
    std::vector<Receive> receives;
    // The formats of each data source, by creation order; source N has the key "sourceN".
    std::vector<std::vector<std::string>> sourceFormats;
    // wl_data_device.set_selection: the source's number and the serial.
    std::vector<std::pair<int, std::uint32_t>> selections;
    std::vector<std::uint32_t> acks, pongs;
    std::vector<int> bufferScales;
    std::vector<std::pair<int, int>> destinations;
    int commits = 0;
    std::map<std::string, int> released;  // by key: keyboard and pointer release requests

private:
    struct Global {
        FakeCompositor* owner;
        std::string key;
        const wl_interface* real;
        wl_interface announced;
        wl_global* handle;
    };
    struct Object {
        FakeCompositor* owner;
        std::string key;
    };

    wl_resource* find(const std::string& key) const {
        auto found = resources_.find(key);
        return found == resources_.end() ? nullptr : found->second;
    }
    // A resource the test addresses by key; the latest one of a key wins.
    wl_resource* create(const wl_interface* interface, int version, std::uint32_t id, const std::string& key,
                        const void* implementation) {
        auto* resource = wl_resource_create(client_, interface, version, id);
        check(resource != nullptr, "Create a resource");
        wl_resource_set_implementation(resource, implementation, new Object{this, key}, destroyed);
        resources_[key] = resource;
        return resource;
    }
    static void destroyed(wl_resource* resource) {
        std::unique_ptr<Object> object(static_cast<Object*>(wl_resource_get_user_data(resource)));
        std::erase(object->owner->frames_, resource);
        if (object->owner->attached_ == resource) object->owner->attached_ = nullptr;
        auto& resources = object->owner->resources_;
        auto found = resources.find(object->key);
        if (found != resources.end() && found->second == resource) resources.erase(found);
    }
    static FakeCompositor& owner(wl_resource* resource) {
        return *static_cast<Object*>(wl_resource_get_user_data(resource))->owner;
    }
    static void destroyRequest(wl_client*, wl_resource* resource) { wl_resource_destroy(resource); }
    static void releaseRequest(wl_client*, wl_resource* resource) {
        ++owner(resource).released[static_cast<Object*>(wl_resource_get_user_data(resource))->key];
        wl_resource_destroy(resource);
    }

    static void bind(wl_client*, void* data, std::uint32_t version, std::uint32_t id) {
        auto& global = *static_cast<Global*>(data);
        auto& self = *global.owner;
        const void* implementation = nullptr;
        const std::string_view name = global.real->name;
        if (name == "wl_compositor") implementation = &compositorImplementation();
        else if (name == "xdg_wm_base") implementation = &shellImplementation();
        else if (name == "wl_seat") implementation = &seatImplementation();
        else if (name == "wp_viewporter") implementation = &viewporterImplementation();
        else if (name == "wp_fractional_scale_manager_v1") implementation = &fractionalImplementation();
        else if (name == "zwp_text_input_manager_v3") implementation = &textInputImplementation();
        else if (name == "wl_data_device_manager") implementation = &dataManagerImplementation();
        self.create(global.real, static_cast<int>(version), id, global.key, implementation);
    }

    static const struct wl_compositor_interface& compositorImplementation() {
        static const struct wl_compositor_interface implementation{
            [](wl_client*, wl_resource* resource, std::uint32_t id) {
                owner(resource).create(&wl_surface_interface, wl_resource_get_version(resource), id, "surface",
                                       &surfaceImplementation());
            },
            nullptr
        };
        return implementation;
    }
    static const struct wl_surface_interface& surfaceImplementation() {
        static const auto implementation = [] {
            struct wl_surface_interface surface{};
            surface.destroy = destroyRequest;
            surface.frame = [](wl_client*, wl_resource* resource, std::uint32_t id) {
                auto& self = owner(resource);
                self.frames_.push_back(self.create(&wl_callback_interface, 1, id, "frame", nullptr));
            };
            // The buffers belong to wl_shm, which keeps its own user data, so their release needs no owner.
            surface.attach = [](wl_client*, wl_resource* resource, wl_resource* buffer, std::int32_t, std::int32_t) {
                owner(resource).attached_ = buffer;
            };
            surface.damage = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {};
            surface.damage_buffer = surface.damage;
            surface.commit = [](wl_client*, wl_resource* resource) {
                auto& self = owner(resource);
                if (++self.commits == 1) self.configure(0, 0);
                if (!self.presents) return;
                if (auto* buffer = std::exchange(self.attached_, nullptr)) wl_buffer_send_release(buffer);
                for (auto* callback : std::exchange(self.frames_, {})) {
                    wl_callback_send_done(callback, 0);
                    wl_resource_destroy(callback);
                }
            };
            surface.set_buffer_scale = [](wl_client*, wl_resource* resource, std::int32_t scale) {
                owner(resource).bufferScales.push_back(scale);
            };
            return surface;
        }();
        return implementation;
    }
    static const struct xdg_wm_base_interface& shellImplementation() {
        static const auto implementation = [] {
            struct xdg_wm_base_interface shell{};
            shell.destroy = destroyRequest;
            shell.get_xdg_surface = [](wl_client*, wl_resource* resource, std::uint32_t id, wl_resource*) {
                owner(resource).create(&xdg_surface_interface, wl_resource_get_version(resource), id, "xdg_surface",
                                       &shellSurfaceImplementation());
            };
            shell.pong = [](wl_client*, wl_resource* resource, std::uint32_t serial) {
                owner(resource).pongs.push_back(serial);
            };
            return shell;
        }();
        return implementation;
    }
    static const struct xdg_surface_interface& shellSurfaceImplementation() {
        static const auto implementation = [] {
            struct xdg_surface_interface surface{};
            surface.destroy = destroyRequest;
            surface.get_toplevel = [](wl_client*, wl_resource* resource, std::uint32_t id) {
                owner(resource).create(&xdg_toplevel_interface, wl_resource_get_version(resource), id, "xdg_toplevel",
                                       &toplevelImplementation());
            };
            surface.ack_configure = [](wl_client*, wl_resource* resource, std::uint32_t serial) {
                owner(resource).acks.push_back(serial);
            };
            return surface;
        }();
        return implementation;
    }
    static const struct xdg_toplevel_interface& toplevelImplementation() {
        static const auto implementation = [] {
            struct xdg_toplevel_interface toplevel{};
            toplevel.destroy = destroyRequest;
            toplevel.set_title = [](wl_client*, wl_resource*, const char*) {};
            toplevel.set_app_id = [](wl_client*, wl_resource*, const char*) {};
            return toplevel;
        }();
        return implementation;
    }
    static const struct wl_seat_interface& seatImplementation() {
        static const struct wl_seat_interface implementation{
            [](wl_client*, wl_resource* resource, std::uint32_t id) {
                static const struct wl_pointer_interface pointer{nullptr, releaseRequest};
                owner(resource).create(&wl_pointer_interface, wl_resource_get_version(resource), id, "wl_pointer",
                                       &pointer);
            },
            [](wl_client*, wl_resource* resource, std::uint32_t id) {
                static const struct wl_keyboard_interface keyboard{releaseRequest};
                owner(resource).create(&wl_keyboard_interface, wl_resource_get_version(resource), id, "wl_keyboard",
                                       &keyboard);
            },
            nullptr,
            releaseRequest
        };
        return implementation;
    }
    static const struct wl_data_device_manager_interface& dataManagerImplementation() {
        static const auto implementation = [] {
            struct wl_data_device_manager_interface manager{};
            manager.create_data_source = [](wl_client*, wl_resource* resource, std::uint32_t id) {
                auto& self = owner(resource);
                const auto number = self.sourceFormats.size();
                self.sourceFormats.emplace_back();
                self.create(&wl_data_source_interface, wl_resource_get_version(resource), id,
                            "source" + std::to_string(number), &dataSourceImplementation());
            };
            manager.get_data_device = [](wl_client*, wl_resource* resource, std::uint32_t id, wl_resource*) {
                owner(resource).create(&wl_data_device_interface, wl_resource_get_version(resource), id,
                                       "wl_data_device", &dataDeviceImplementation());
            };
            return manager;
        }();
        return implementation;
    }
    static int sourceNumber(wl_resource* source) {
        return std::stoi(static_cast<Object*>(wl_resource_get_user_data(source))->key.substr(6));
    }
    static const struct wl_data_source_interface& dataSourceImplementation() {
        static const auto implementation = [] {
            struct wl_data_source_interface source{};
            source.offer = [](wl_client*, wl_resource* resource, const char* format) {
                owner(resource).sourceFormats.at(sourceNumber(resource)).emplace_back(format);
            };
            source.destroy = destroyRequest;
            return source;
        }();
        return implementation;
    }
    static const struct wl_data_device_interface& dataDeviceImplementation() {
        static const auto implementation = [] {
            struct wl_data_device_interface device{};
            device.set_selection = [](wl_client*, wl_resource* resource, wl_resource* source, std::uint32_t serial) {
                owner(resource).selections.emplace_back(source ? sourceNumber(source) : -1, serial);
            };
            device.release = releaseRequest;
            return device;
        }();
        return implementation;
    }
    static const struct wp_viewporter_interface& viewporterImplementation() {
        static const struct wp_viewporter_interface implementation{
            destroyRequest,
            [](wl_client*, wl_resource* resource, std::uint32_t id, wl_resource*) {
                static const struct wp_viewport_interface viewport{
                    destroyRequest, nullptr,
                    [](wl_client*, wl_resource* target, std::int32_t width, std::int32_t height) {
                        owner(target).destinations.emplace_back(width, height);
                    }
                };
                owner(resource).create(&wp_viewport_interface, 1, id, "wp_viewport", &viewport);
            }
        };
        return implementation;
    }
    static const struct wp_fractional_scale_manager_v1_interface& fractionalImplementation() {
        static const struct wp_fractional_scale_manager_v1_interface implementation{
            destroyRequest,
            [](wl_client*, wl_resource* resource, std::uint32_t id, wl_resource*) {
                static const struct wp_fractional_scale_v1_interface scale{destroyRequest};
                owner(resource).create(&wp_fractional_scale_v1_interface, 1, id, "wp_fractional_scale_v1", &scale);
            }
        };
        return implementation;
    }
    static const struct zwp_text_input_manager_v3_interface& textInputImplementation() {
        static const struct zwp_text_input_manager_v3_interface implementation{
            destroyRequest,
            [](wl_client*, wl_resource* resource, std::uint32_t id, wl_resource*) {
                static const auto input = [] {
                    struct zwp_text_input_v3_interface text{};
                    text.destroy = destroyRequest;
                    text.enable = [](wl_client*, wl_resource*) {};
                    text.disable = [](wl_client*, wl_resource*) {};
                    text.set_surrounding_text = [](wl_client*, wl_resource*, const char*, std::int32_t, std::int32_t) {};
                    text.set_text_change_cause = [](wl_client*, wl_resource*, std::uint32_t) {};
                    text.set_content_type = [](wl_client*, wl_resource*, std::uint32_t, std::uint32_t) {};
                    text.set_cursor_rectangle = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t,
                                                   std::int32_t) {};
                    text.commit = [](wl_client*, wl_resource*) {};
                    return text;
                }();
                owner(resource).create(&zwp_text_input_v3_interface, 1, id, "zwp_text_input_v3", &input);
            }
        };
        return implementation;
    }

    struct ClientListener : wl_listener {
        FakeCompositor* self = nullptr;
    };

    wl_display* server_ = nullptr;
    wl_client* client_ = nullptr;
    ClientListener clientGone_{};
    std::map<std::string, std::unique_ptr<Global>> globals_;
    std::map<std::string, wl_resource*> resources_;
    std::vector<wl_resource*> frames_;  // callbacks not yet done
    wl_resource* attached_ = nullptr;
    std::unique_ptr<isoduo::detail::LinuxWindow> window_;
};
}
