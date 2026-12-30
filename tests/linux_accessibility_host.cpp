#include "check.hpp"
#include "isoduo/desktop.hpp"
#include "isoduo/semantics.hpp"
#include "core_internal.hpp"
#include "desktop_linux_test.hpp"
#include "linux_accessibility.hpp"
#include "linux_accessibility_protocol.hpp"
#include "linux_preferences.hpp"
#include "linux_window.hpp"
#include "renderer.hpp"
#include <gio/gio.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <memory>
#include <future>
#include <iostream>
#include <stdexcept>
#include <syncstream>
#include <thread>

using namespace isoduo;

namespace {
// Failure reporting case 3-4 (Q9). Use the registry to discover the host from
// an independent D-Bus connection on the test's private session bus.
int runAtSpiHandlerFailure(std::string_view protocol) {
    if (!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) return 77;
    using Bus = std::unique_ptr<GDBusConnection, decltype(&g_object_unref)>;
    using Variant = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;
    using namespace std::chrono_literals;
    constexpr auto accessible = "org.a11y.atspi.Accessible";
    constexpr auto root = "/org/a11y/atspi/accessible/root";
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    detail::RendererTestHooks hooks;
    Desktop* host = nullptr;
    DesktopConfig config;
    config.platformAccessibilityEnabled = true;
    const auto owner = std::this_thread::get_id();
    bool diagnosticOnOwnerWithWindow = false;
    config.onDiagnostic = [&](const RenderDiagnostic& event) {
        if (event.kind == DiagnosticKind::uiStopped)
            diagnosticOnOwnerWithWindow = std::this_thread::get_id() == owner && host->nativeWindow();
    };
    auto created = detail::LinuxDesktopTest::create(ui, webAppearance(), [] { return layout::column({}); },
                                                   scroll, config, &hooks);
    if (!created.desktop) return 1;
    host = created.desktop.get();
    const auto backend = host->nativeWindow()->backend;
    if ((protocol == "wayland" && backend != DesktopBackendKind::wayland) ||
        (protocol == "x11" && backend != DesktopBackendKind::x11)) return 2;
    std::cout << "AT-SPI desktop: " << (backend == DesktopBackendKind::wayland ? "wayland" : "x11") << '\n';

    std::promise<void> armed;
    auto ready = armed.get_future();
    int clientStatus = 0;
    const auto client = [&]() -> int {
        const Bus session(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr), g_object_unref);
        if (!session) return 1;
        const Variant address(g_dbus_connection_call_sync(session.get(), "org.a11y.Bus", "/org/a11y/bus",
            "org.a11y.Bus", "GetAddress", nullptr, G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE,
            2000, nullptr, nullptr), g_variant_unref);
        if (!address) return 2;
        const gchar* busAddress;
        g_variant_get(address.get(), "(&s)", &busAddress);
        const Bus bus(g_dbus_connection_new_for_address_sync(busAddress,
            GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
            nullptr, nullptr, nullptr), g_object_unref);
        if (!bus) return 3;

        std::string destination;
        auto deadline = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < deadline && destination.empty()) {
            const Variant children(g_dbus_connection_call_sync(bus.get(), "org.a11y.atspi.Registry", root,
                accessible, "GetChildren", nullptr, G_VARIANT_TYPE("(a(so))"), G_DBUS_CALL_FLAGS_NONE,
                1000, nullptr, nullptr), g_variant_unref);
            if (children) {
                const Variant entries(g_variant_get_child_value(children.get(), 0), g_variant_unref);
                if (g_variant_n_children(entries.get()) == 1) {
                    const gchar* name;
                    const gchar* path;
                    g_variant_get_child(entries.get(), 0, "(&s&o)", &name, &path);
                    if (std::string_view(path) == root) destination = name;
                }
            }
            if (destination.empty()) std::this_thread::sleep_for(20ms);
        }
        if (destination.empty()) return 4;
        if (!host->post([&] {
            hooks.internalErrorOnce = detail::RendererTestHooks::InternalErrorSite::atSpiHandler;
            armed.set_value();
        }) || ready.wait_for(3s) != std::future_status::ready) return 5;

        GError* error = nullptr;
        const Variant reply(g_dbus_connection_call_sync(bus.get(), destination.c_str(), root, accessible,
            "GetRoleName", nullptr, G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, &error),
            g_variant_unref);
        const std::unique_ptr<GError, decltype(&g_error_free)> failure(error, g_error_free);
        if (reply || !error || !g_dbus_error_is_remote_error(error) ||
            !g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED) ||
            !std::string_view(error->message).ends_with("Injected AT-SPI handler failure")) return 6;
        std::cout << "D-Bus client received " << error->message << '\n';
        return 0;
    };
    std::jthread worker([&] {
        clientStatus = client();
        host->post([&] { host->close(); });
    });
    const auto result = host->run();
    worker.join();
    if (clientStatus) {
        std::cerr << "AT-SPI client check failed: " << clientStatus << '\n';
        return 3;
    }
    const auto& stop = ui.stopReason();
    if (result.status != Status::failed || !stop || stop->kind != StopReasonKind::internalError ||
        !result.stop || result.stop->kind != stop->kind || host->nativeWindow() ||
        !diagnosticOnOwnerWithWindow) {
        std::cerr << "Expected an internal-error diagnostic on the owner thread before teardown and a failed run\n";
        return 4;
    }
    std::cout << "Run stopped with internalError after reporting on the owner thread\n";
    return 0;
}

constexpr auto boundaryText = u"First words. Second sentence!";
constexpr auto unicodeBoundaryText = u"Caf\u00e9,\u00a0\U00020000! \nLast?";

// The accessibility bridge can answer text requests with committed text alone.
class HeadlessWindow final : public detail::LinuxWindow {
    NativeWindow reference_;
public:
    const NativeWindow& reference() const override { return reference_; }
    detail::EglWindow& renderWindow() override { throw std::logic_error("No headless renderer"); }
    detail::AsyncClipboard& clipboard() override { throw std::logic_error("No headless clipboard"); }
    void title(std::string_view) override {}
    bool poll(int) override { return false; }
};

using MainContextPtr = std::unique_ptr<GMainContext, decltype(&g_main_context_unref)>;
using BusPtr = std::unique_ptr<GDBusConnection, decltype(&g_object_unref)>;
using VariantPtr = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;

enum class CallKind { text, itemCount };
struct CallOutcome {
    bool connected = false;  // false: the call was never sent, which says nothing about the bridge
    bool ok = false;
    std::string text;
};

// One synchronous call on a fresh connection whose sources live on a context owned by the calling thread.
CallOutcome syncCall(const char* address, const char* destination, const char* path, const char* iface,
                     const char* method, const GVariantType* replyType, CallKind kind) {
    CallOutcome outcome;
    MainContextPtr context(g_main_context_new(), g_main_context_unref);
    g_main_context_push_thread_default(context.get());
    BusPtr bus(g_dbus_connection_new_for_address_sync(address,
        GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, nullptr, nullptr), g_object_unref);
    outcome.connected = bool(bus);
    if (bus) {
        GError* error = nullptr;
        VariantPtr reply(g_dbus_connection_call_sync(bus.get(), destination, path, iface, method, nullptr, replyType,
            G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, &error), g_variant_unref);
        if (reply) {
            outcome.ok = true;
            if (kind == CallKind::text) {
                const gchar* value = nullptr;
                g_variant_get(reply.get(), "(&s)", &value);
                outcome.text = value ? value : "";
            } else {
                VariantPtr items(g_variant_get_child_value(reply.get(), 0), g_variant_unref);
                outcome.text = std::to_string(items ? g_variant_n_children(items.get()) : 0);
            }
        }
        if (error) g_error_free(error);
    }
    g_main_context_pop_thread_default(context.get());
    return outcome;
}

template <typename Done>
bool pumpContextUntil(GMainContext* context, Done done, std::chrono::milliseconds timeout) {
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!done() && std::chrono::steady_clock::now() < deadline) {
        g_main_context_iteration(context, FALSE);
        std::this_thread::sleep_for(5ms);
    }
    return done();
}

void fakeBusAddress(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*,
                    GVariant*, GDBusMethodInvocation* invocation, gpointer) {
    const char* address = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(s)", address ? address : ""));
}

// A fake org.a11y.Bus on the private session bus makes the real bridge register there; no desktop session is needed.
class FakeAccessibilityBus {
public:
    FakeAccessibilityBus() = default;
    FakeAccessibilityBus(const FakeAccessibilityBus&) = delete;
    FakeAccessibilityBus& operator=(const FakeAccessibilityBus&) = delete;
    ~FakeAccessibilityBus() {
        if (!worker_.joinable()) return;
        g_main_loop_quit(loop_.get());
        worker_.join();
    }
    bool start(const char* address) {
        g_main_context_push_thread_default(context_.get());
        bus_.reset(g_dbus_connection_new_for_address_sync(address,
            GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
            nullptr, nullptr, nullptr));
        g_main_context_pop_thread_default(context_.get());
        if (!bus_) return false;
        static const GDBusInterfaceVTable vtable{fakeBusAddress, nullptr, nullptr, {}};
        auto* iface = node_ ? g_dbus_node_info_lookup_interface(node_.get(), "org.a11y.Bus") : nullptr;
        if (!iface || !g_dbus_connection_register_object(bus_.get(), "/org/a11y/bus", iface, &vtable, nullptr, nullptr,
                                                         nullptr))
            return false;
        guint32 owned = 0;
        g_main_context_push_thread_default(context_.get());
        {
            VariantPtr reply(g_dbus_connection_call_sync(bus_.get(), "org.freedesktop.DBus", "/org/freedesktop/DBus",
                "org.freedesktop.DBus", "RequestName", g_variant_new("(su)", "org.a11y.Bus", 0), G_VARIANT_TYPE("(u)"),
                G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr), g_variant_unref);
            if (reply) g_variant_get(reply.get(), "(u)", &owned);
        }
        g_main_context_pop_thread_default(context_.get());
        if (owned != 1) {
            std::cerr << "Fake org.a11y.Bus could not own its name\n";
            return false;
        }
        worker_ = std::thread([this] { g_main_loop_run(loop_.get()); });
        return true;
    }
    std::string uniqueName() const { return g_dbus_connection_get_unique_name(bus_.get()); }

private:
    MainContextPtr context_{g_main_context_new(), g_main_context_unref};
    std::unique_ptr<GMainLoop, decltype(&g_main_loop_unref)> loop_{g_main_loop_new(context_.get(), FALSE), g_main_loop_unref};
    BusPtr bus_{nullptr, g_object_unref};
    std::unique_ptr<GDBusNodeInfo, decltype(&g_dbus_node_info_unref)> node_{g_dbus_node_info_new_for_xml(
        "<node><interface name='org.a11y.Bus'>"
        "<method name='GetAddress'><arg direction='out' type='s'/></method>"
        "</interface></node>", nullptr), g_dbus_node_info_unref};
    std::thread worker_;
};

// The bridge's synchronous session-bus lookup needs the default context pumped while it connects; no desktop session
// pumps it in this headless test.
std::unique_ptr<detail::LinuxAccessibility> connectBridge(Ui& ui, detail::LinuxWindow& window, const Frame& frame,
                                                          const bool& closing) {
    std::atomic<bool> stopDefaultPump{false};
    std::thread defaultPump([&] {
        while (!stopDefaultPump.load()) {
            g_main_context_iteration(nullptr, FALSE);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    auto accessibility = std::make_unique<detail::LinuxAccessibility>(detail::LinuxPreferenceMonitor::context(), ui,
        window, frame, u"Isoduo Accessibility lifetime", closing);
    stopDefaultPump = true;
    defaultPump.join();
    return accessibility;
}

// The bus name of the bridge's connection: the one that is neither the fake bus nor the caller's own. Empty when the
// bus does not hold exactly one.
std::string bridgeName(const std::string& fakeUnique) {
    BusPtr discovery(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr), g_object_unref);
    if (!discovery) return {};
    const std::string ownUnique = g_dbus_connection_get_unique_name(discovery.get());
    VariantPtr namesReply(g_dbus_connection_call_sync(discovery.get(), "org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus", "ListNames", nullptr, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 3000,
        nullptr, nullptr), g_variant_unref);
    if (!namesReply) return {};
    VariantPtr listed(g_variant_get_child_value(namesReply.get(), 0), g_variant_unref);
    if (!listed) return {};
    std::vector<std::string> candidates;
    const auto count = g_variant_n_children(listed.get());
    for (gsize index = 0; index < count; ++index) {
        const gchar* name = nullptr;
        g_variant_get_child(listed.get(), index, "&s", &name);
        if (name && name[0] == ':' && std::string_view(name) != ownUnique && std::string_view(name) != fakeUnique)
            candidates.emplace_back(name);
    }
    if (candidates.size() != 1) {
        std::cerr << "Expected exactly one accessibility bus connection, found " << candidates.size() << '\n';
        return {};
    }
    return candidates.front();
}

// #309: an introspect queued on the shared preference context must not reach the accessibility
// bridge after the bridge object is destroyed. A fake org.a11y.Bus on the private session bus
// makes the real bridge register there; no desktop session is needed.
int runAtSpiAfterFree() {
    using namespace std::chrono_literals;
    const char* address = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!address || !*address) return 77;

    FakeAccessibilityBus fakeBus;
    if (!fakeBus.start(address)) return 2;

    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    if (!ui.addButton({.id = "fixture.button", .label = u"Activate"})) return 3;
    HeadlessWindow window;
    Frame frame;
    const bool closing = false;
    auto* context = detail::LinuxPreferenceMonitor::context();
    auto accessibility = connectBridge(ui, window, frame, closing);
    const std::string serverName = bridgeName(fakeBus.uniqueName());
    if (serverName.empty()) return 2;

    std::atomic<bool> sanityDone{false};
    CallOutcome sanityIntrospect, sanityRole;
    std::thread sanityThread([&] {
        sanityIntrospect = syncCall(address, serverName.c_str(), detail::atspi::applicationPath,
            "org.freedesktop.DBus.Introspectable", "Introspect", G_VARIANT_TYPE("(s)"), CallKind::text);
        sanityRole = syncCall(address, serverName.c_str(), detail::atspi::applicationPath,
            "org.a11y.atspi.Accessible", "GetRoleName", G_VARIANT_TYPE("(s)"), CallKind::text);
        sanityDone = true;
    });
    const bool sanityFinished = pumpContextUntil(context, [&] { return sanityDone.load(); }, 8s);
    sanityThread.join();
    if (!sanityFinished || !sanityIntrospect.ok || !sanityRole.ok ||
        sanityIntrospect.text.find("org.a11y.atspi.Accessible") == std::string::npos ||
        sanityIntrospect.text.find("org.a11y.atspi.Application") == std::string::npos ||
        sanityRole.text != "application") {
        std::cerr << "Live accessibility bridge did not answer the sanity calls\n";
        return 3;
    }

    std::atomic<int> pending{2};
    CallOutcome queuedIntrospect, queuedCache;
    std::thread introspectThread([&] {
        queuedIntrospect = syncCall(address, serverName.c_str(), detail::atspi::applicationPath,
            "org.freedesktop.DBus.Introspectable", "Introspect", G_VARIANT_TYPE("(s)"), CallKind::text);
        pending.fetch_sub(1);
    });
    std::thread cacheThread([&] {
        queuedCache = syncCall(address, serverName.c_str(), detail::atspi::cachePath, "org.a11y.atspi.Cache",
            "GetItems", G_VARIANT_TYPE("(a((so)(so)(so)iiassusau))"), CallKind::itemCount);
        pending.fetch_sub(1);
    });
    // Let both calls reach the bridge connection and queue on the shared context, then destroy
    // the bridge and only then dispatch the context, as a later host's run loop would.
    std::this_thread::sleep_for(600ms);
    accessibility.reset();
    const bool queuedFinished = pumpContextUntil(context, [&] { return pending.load() == 0; }, 8s);
    introspectThread.join();
    cacheThread.join();
    if (!queuedFinished) {
        std::cerr << "Queued calls did not complete after the bridge was destroyed\n";
        return 4;
    }
    if (!queuedIntrospect.connected || !queuedCache.connected) {
        std::cerr << "A queued call was never sent\n";
        return 4;
    }
    if ((queuedIntrospect.ok && queuedIntrospect.text.find("org.a11y.atspi.Accessible") != std::string::npos) ||
        (queuedCache.ok && queuedCache.text != "0")) {
        std::cerr << "A queued call still reached the destroyed bridge\n";
        return 5;
    }

    std::atomic<bool> freshDone{false};
    CallOutcome freshIntrospect;
    std::thread freshThread([&] {
        freshIntrospect = syncCall(address, serverName.c_str(), detail::atspi::applicationPath,
            "org.freedesktop.DBus.Introspectable", "Introspect", G_VARIANT_TYPE("(s)"), CallKind::text);
        freshDone = true;
    });
    const bool freshFinished = pumpContextUntil(context, [&] { return freshDone.load(); }, 8s);
    freshThread.join();
    if (!freshFinished || !freshIntrospect.connected) {
        std::cerr << "A call sent after destruction did not complete\n";
        return 4;
    }
    if (freshIntrospect.ok && freshIntrospect.text.find("org.a11y.atspi.Accessible") != std::string::npos) {
        std::cerr << "A call sent after destruction still reached the bridge\n";
        return 5;
    }
    std::cout << "Queued and later calls completed safely after the bridge was destroyed\n";
    return 0;
}

// Application code that a bridge callback is running may destroy the bridge, on the same thread. A label source does it
// here, from each way the bridge reaches application code: a D-Bus introspect, a layout flush and a semantic event.
int runAtSpiDestroyedInCallback(std::string_view entry) {
    using namespace std::chrono_literals;
    const char* address = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!address || !*address) return 77;
    FakeAccessibilityBus fakeBus;
    if (!fakeBus.start(address)) return 2;

    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    // The event case needs a second component whose description reads the label: a button the label names.
    const bool named = entry == "event";
    auto button = named ? std::optional(ui.addButton({.id = "fixture.button", .label = u"Activate"})) : std::nullopt;
    auto label = ui.addLabel({.id = "fixture.label", .target = named ? "fixture.button" : "",
                              .labelKind = named ? LabelKind::name : LabelKind::plain});
    if (!label || (button && !*button)) return 3;
    std::unique_ptr<detail::LinuxAccessibility> accessibility;
    bool armed = false;
    if (!label.value->connectSource(std::function<std::u16string()>([&] {
            if (std::exchange(armed, false)) accessibility.reset();
            return std::u16string(u"Label");
        })))
        return 3;
    HeadlessWindow window;
    Frame frame;
    const bool closing = false;
    auto* context = detail::LinuxPreferenceMonitor::context();
    accessibility = connectBridge(ui, window, frame, closing);

    if (entry == "introspect") {
        const std::string serverName = bridgeName(fakeBus.uniqueName());
        if (serverName.empty()) return 2;
        // The window's only child, so the first component path the bridge gave out.
        const auto labelPath = std::string(detail::atspi::objectBase) + "/n2";
        std::atomic<bool> done{false};
        CallOutcome reply;
        armed = true;
        std::thread client([&] {
            reply = syncCall(address, serverName.c_str(), labelPath.c_str(), "org.a11y.atspi.Accessible",
                "GetRoleName", G_VARIANT_TYPE("(s)"), CallKind::text);
            done = true;
        });
        const bool finished = pumpContextUntil(context, [&] { return done.load(); }, 20s);
        client.join();
        if (!finished || !reply.connected) return 4;
        if (reply.ok) {
            std::cerr << "The destroyed bridge answered the call\n";
            return 5;
        }
    } else if (entry == "flush") {
        if (!ui.addButton({.id = "fixture.added", .label = u"Added"})) return 3;
        ui.semantics().dispatchEvents();
        armed = true;
        accessibility->flushLayout();
    } else if (entry == "event") {
        if (!button->value->focus()) return 3;
        armed = true;
        ui.semantics().dispatchEvents();
    } else {
        return 2;
    }
    if (armed || accessibility) {
        std::cerr << "The label source did not destroy the bridge\n";
        return 6;
    }
    // Whatever the bridge queued before it went is still safe to dispatch.
    while (g_main_context_iteration(context, FALSE)) {}
    std::cout << "The bridge survived its destruction from " << entry << '\n';
    return 0;
}

int runTextFixture(bool headless) {
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    auto text = ui.addTextField({.id = "fixture.text", .value = boundaryText, .multiline = true});
    auto unicode = ui.addTextField({.id = "fixture.unicode", .value = unicodeBoundaryText, .multiline = true});
    if (!text || !unicode) return 1;
    constexpr auto title = u"Isoduo Accessibility text-boundaries";
    if (!headless) {
        ScrollState scroll;
        DesktopConfig config;
        config.title = title;
        auto created = Desktop::create(ui, webAppearance(), [&] {
            return layout::column({layout::component(test::requireValue(text)), layout::component(test::requireValue(unicode))});
        }, scroll, config);
        return created.desktop && created.desktop->run().status == Status::ok ? 0 : 2;
    }
    HeadlessWindow window;
    Frame frame;
    const bool closing = false;
    auto* context = g_main_context_default();
    detail::LinuxAccessibility accessibility(context, ui, window, frame, title, closing);
    auto loop = std::unique_ptr<GMainLoop, decltype(&g_main_loop_unref)>(g_main_loop_new(context, FALSE), g_main_loop_unref);
    g_main_loop_run(loop.get());
    return 0;
}

int runFixture(std::string mode, std::string_view protocol = {}) {
    const bool enabled = mode != "disabled";
    const bool injectFailure = mode == "renderer-failure";
    const std::string prefix = enabled ? "fixture." : "private.";
    const auto id = [&](std::string_view suffix) { return prefix + std::string(suffix); };
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    Desktop* host = nullptr;
    detail::RendererTestHooks hooks;
    auto button = ui.addButton({.id = id("invoke"), .label = u"Activate"}).value.value();
    auto text = ui.addTextField({.id = id("text"), .label = u"Name"}).value.value();
    auto label = ui.addLabel({.id = id("label"), .value = u"Display name",
                             .target = id("text"), .labelKind = LabelKind::name}).value.value();
    auto close = ui.addButton({.id = id("close"), .label = u"Close"}).value.value();
    auto remove = ui.addButton({.id = id("remove"), .label = u"Replace"}).value.value();
    auto replaced = ui.addButton({.id = id("replaced"), .label = u"Original"}).value.value();
    auto check = ui.addCheckbox({.id = id("check"), .label = u"Check"}).value.value();
    auto slider = ui.addSlider({.id = id("slider"), .label = u"Volume"}, {0, 10, 2}).value.value();
    auto progress = ui.addProgress({.id = id("progress"), .label = u"Progress"}).value.value();
    auto dropdown = ui.addDropdown({.id = id("dropdown"), .label = u"Option"},
        {{{"one"}, u"One"}, {{"two"}, u"Two"}, {{"disabled"}, u"Disabled", false}}).value.value();
    auto image = test::requireValue(ui.addDrawingArea({.id = id("image"), .label = u"Chart", .enabled = false}));
    ui.addLabel({.id = id("caption"), .value = u"Yearly totals", .target = id("image"), .labelKind = LabelKind::description});
    const auto subscribe = [](auto) { return [] {}; };
    std::u16string saved = injectFailure ? u"Retained draft" : u"A\U0001F642\u4e2d";
    std::u16string replacementValue = u"New";
    bool checked = false;
    int volume = 2;
    std::optional<OptionValue> choice{{"one"}};
    if (!text.connectSource({[&] { return saved; }, subscribe}) ||
        !text.connectImmediate([&](const auto& change) { saved = change.value; return Result{}; }) ||
        !check.connectSource({[&] { return checked; }, subscribe}) ||
        !check.connectImmediate([&](const auto& change) { checked = change.value; return Result{}; }) ||
        !slider.connectSource({[&] { return volume; }, subscribe}) ||
        !slider.connectImmediate([&](const auto& change) { volume = change.value; return Result{}; }) ||
        !progress.connectSource({[] { return 42; }, subscribe}) ||
        !dropdown.connectSource({[&] { return choice; }, subscribe}) ||
        !dropdown.connectImmediate([&](const auto& change) { choice = change.value; return Result{}; }))
        return 1;
    auto queuedChanges = [&]() -> Result {
        if (mode == "queued-replacement") {
            if (auto changed = text.setValue(u"Old edit"); !changed) return changed;
            if (auto removed = text.remove(); !removed) return removed;
            auto replacement = ui.addTextField({.id = id("text"), .label = u"Replacement", .value = replacementValue});
            if (!replacement) return {replacement.status, replacement.message};
            text = test::requireValue(replacement);
            if (auto connected = text.connectSource({[&] { return replacementValue; }, subscribe}); !connected)
                return connected;
            if (auto connected = text.connectImmediate([&](const auto& change) {
                replacementValue = change.value;
                return Result{};
            }); !connected) return connected;
            return text.setValue(u"New!");
        }
        if (mode == "queued-text") {
            const auto before = ui.semantics().text(id("text"));
            auto changed = text.setValue(u"A\U0001F642\u754c");
            return changed ? text.setValue(test::requireValue(before)) : changed;
        }
        if (mode == "queued-menu") {
            for (int round = 0; round < 2; ++round) {
                if (auto opened = ui.openContextMenu(text); !opened) return opened;
                if (auto closed = detail::access(ui).keyDown({.key = Key::escape}); !closed) return closed;
            }
        }
        return {};
    };
    std::unique_ptr<GSource, decltype(&g_source_unref)> queuedSource(nullptr, g_source_unref);
    button.bind([&] {
        if (mode == "queued-text" || mode == "queued-menu" || mode == "queued-replacement") {
            if (queuedSource) return Result{Status::busy, {}};
            // Run separate UI operations in one GLib dispatch, outside the
            // button action's outer operation, before the host delivers events.
            queuedSource.reset(g_idle_source_new());
            g_source_set_callback(queuedSource.get(), [](gpointer data) -> gboolean {
                if (!(*static_cast<decltype(queuedChanges)*>(data))())
                    std::cerr << "Queued fixture operation failed\n";
                return G_SOURCE_REMOVE;
            }, &queuedChanges, nullptr);
            g_source_attach(queuedSource.get(), detail::LinuxPreferenceMonitor::context());
            return Result{};
        }
        if (injectFailure) {
            hooks.contextLostAtFrame = 1;
            auto settings = ui.presentation();
            settings.textSize = 18;
            return ui.setPresentation(settings);
        }
        const auto status = host->setTitle(u"\u7121\u969c\u7919");
        std::osyncstream(std::cout) << "Invoked " << bool(status) << std::endl;
        return status;
    });
    close.bind([&] {
        if (enabled) {
            std::osyncstream(std::cout) << "Model " << checked << ' ' << volume << ' '
                << (choice ? choice->id : "") << ' ' << (saved == u"Updated \u4e2d") << std::endl;
        }
        return host->close();
    });
    replaced.bind([] { return Result{}; });
    remove.bind([&] {
        auto result = replaced.remove();
        if (!result) return result;
        return Result{};
    });
    // Replacement follows the safe removal boundary in the next host dispatch.
    bool focusEvent = false, propertyEvent = false, structureEvent = false;
    auto subscription = test::requireValue(ui.semantics().subscribe([&](const SemanticEvent& event) {
        if (event.kind == SemanticEventKind::structureChanged && !replaced.describe()) {
            auto next = ui.addButton({.id = id("replaced"), .label = u"Replacement"});
            if (next) {
                replaced = test::requireValue(next);
                replaced.bind([] { return Result{}; });
            }
        }
        if (enabled) return;
        focusEvent |= event.kind == SemanticEventKind::focusChanged && event.ref.id == id("text");
        propertyEvent |= event.kind == SemanticEventKind::textChanged && event.ref.id == id("text");
        structureEvent |= event.kind == SemanticEventKind::structureChanged;
        if (focusEvent && propertyEvent && structureEvent) {
            std::osyncstream(std::cout) << "Disabled host dispatched local focus, text and structure" << std::endl;
            focusEvent = propertyEvent = structureEvent = false;
            button.focus();
        }
    }));
    if (mode == "drawing-area") {
        auto pages = test::requireValue(ui.addTabs({.id = id("pages")}, {{{"chart"}, u"Chart", true, {image}}, {{"other"}, u"Other", true, {}}}));
        close.bind([pages] { return pages.activate({"other"}); });
    }
    DesktopConfig config;
    config.title = u"Isoduo Accessibility ";
    config.title.append(mode.begin(), mode.end());
    if (mode != "default") config.platformAccessibilityEnabled = enabled;
    if (injectFailure) config.onRendererFailed = [](Desktop&, const RendererFailure& failure) {
        if (failure.kind == RendererFailureKind::deviceReset) std::cout << "Renderer failed: device reset" << std::endl;
    };
    config.onCloseRequested = [&](Desktop&) {
        std::osyncstream(std::cout) << "Native close " << mode << ' '
            << (saved.find(u'z') != std::u16string::npos) << std::endl;
        return CloseDecision::close;
    };
    auto created = detail::LinuxDesktopTest::create(ui, webAppearance(), [&] {
        return layout::column({layout::drawingArea(image, 12), layout::component(button), layout::component(label), layout::component(text),
            layout::component(check), layout::component(slider), layout::component(progress),
            layout::component(dropdown), layout::component(remove), layout::component(replaced),
            layout::component(close)});
    }, scroll, config, injectFailure ? &hooks : nullptr);
    if (!created.desktop) return 2;
    host = created.desktop.get();
    if (!protocol.empty()) {
        const auto expected = protocol == "x11" ? DesktopBackendKind::x11 : DesktopBackendKind::wayland;
        if (!host->nativeWindow() || host->nativeWindow()->backend != expected) {
            std::cerr << "Unexpected accessibility fixture backend\n";
            return 7;
        }
    }
    if (host->setTitle(u"Invalid\nTitle").status != Status::invalidValue) return 3;
    Status status{};
    std::thread worker([&] { status = host->setTitle(u"Wrong thread").status; });
    worker.join();
    if (status != Status::wrongThread) return 4;
    if (!enabled) {
        if (!text.setValue(u"Local") || !ui.semantics().perform({id("text")}, Verb::focus) ||
            !ui.addLabel({.id = id("dynamic"), .label = u"Dynamic"}) ||
            ui.semantics().text(id("text")).value != u"Local") return 5;
    }
    std::osyncstream(std::cout) << "Ready " << mode << std::endl;
    auto result = host->run();
    if (queuedSource) g_source_destroy(queuedSource.get());
    return result.status == Status::ok ? 0 : 6;
}
}

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "default";
    if (mode == "atspi-handler-failure") return runAtSpiHandlerFailure(argc > 2 ? argv[2] : "");
    if (mode == "atspi-after-free") return runAtSpiAfterFree();
    if (mode == "atspi-destroyed-in-callback") return runAtSpiDestroyedInCallback(argc > 2 ? argv[2] : "");
    if (mode == "text-boundaries" || mode == "text-boundaries-headless")
        return runTextFixture(mode == "text-boundaries-headless");
    if (mode != "dual") return runFixture(mode, argc > 2 ? argv[2] : "");
    // Each host runs on its own UI thread, with both windows alive in one process.
    std::jthread disabled([] {
        if (const int status = runFixture("disabled")) std::exit(status);
    });
    return runFixture("enabled");
}
