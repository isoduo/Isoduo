#include "linux_session_process.hpp"
#include <gio/gio.h>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string_view>

namespace {
using namespace session;
using Bus = std::unique_ptr<GDBusConnection, decltype(&g_object_unref)>;
using Variant = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;
constexpr auto accessible = "org.a11y.atspi.Accessible";
constexpr auto registry = "org.a11y.atspi.Registry";
constexpr auto root = "/org/a11y/atspi/accessible/root";
constexpr auto objectEvent = "org.a11y.atspi.Event.Object";

Variant call(GDBusConnection* bus, const char* name, const char* path, const char* iface,
             const char* method, GVariant* args = nullptr, GError** error = nullptr) {
    return {g_dbus_connection_call_sync(bus, name, path, iface, method, args, nullptr,
                G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, error), g_variant_unref};
}

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Node {
    std::string name;
    std::string path;

    Variant request(GDBusConnection* bus, const char* iface, const char* method, GVariant* args = nullptr) const {
        return call(bus, name.c_str(), path.c_str(), iface, method, args);
    }

    // Empty means the query failed: a node with no children answers with an empty list.
    std::optional<std::vector<Node>> children(GDBusConnection* bus) const {
        auto reply = request(bus, accessible, "GetChildren");
        if (!reply) return std::nullopt;
        Variant items(g_variant_get_child_value(reply.get(), 0), g_variant_unref);
        std::vector<Node> nodes;
        const gchar* sender;
        const gchar* object;
        GVariantIter iterator;
        g_variant_iter_init(&iterator, items.get());
        while (g_variant_iter_next(&iterator, "(&s&o)", &sender, &object))
            nodes.push_back({*sender ? sender : name, object});
        return nodes;
    }

    std::string find(GDBusConnection* bus, std::string_view id, int depth = 0) const {
        auto reply = request(bus, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", accessible, "AccessibleId"));
        if (reply) {
            GVariant* property;
            g_variant_get(reply.get(), "(v)", &property);
            Variant value(property, g_variant_unref);
            if (g_variant_is_of_type(value.get(), G_VARIANT_TYPE_STRING) &&
                id == g_variant_get_string(value.get(), nullptr)) return path;
        }
        if (depth < 6) {
            // A node can disappear while the tree is walked, so a failed query only means no match here.
            if (const auto nodes = children(bus)) {
                for (const auto& child : *nodes) {
                    auto match = child.find(bus, id, depth + 1);
                    if (!match.empty()) return match;
                }
            }
        }
        return {};
    }

    bool action(GDBusConnection* bus) const {
        auto reply = request(bus, "org.a11y.atspi.Action", "DoAction", g_variant_new("(i)", 0));
        gboolean ok = FALSE;
        if (reply) g_variant_get(reply.get(), "(b)", &ok);
        return ok;
    }

    bool showing(GDBusConnection* bus) const {
        auto reply = request(bus, accessible, "GetState");
        if (!reply) return false;
        Variant words(g_variant_get_child_value(reply.get(), 0), g_variant_unref);
        if (g_variant_n_children(words.get()) == 0) return false;
        guint32 first;
        g_variant_get_child(words.get(), 0, "u", &first);
        // AT-SPI_STATE_SHOWING is bit 25 of the first state word.
        return (first & (1u << 25)) != 0;
    }

    std::string text(GDBusConnection* bus) const {
        auto reply = request(bus, "org.a11y.atspi.Text", "GetText", g_variant_new("(ii)", 0, -1));
        require(bool(reply), "GetText failed");
        const gchar* value;
        g_variant_get(reply.get(), "(&s)", &value);
        return value;
    }
};

struct Event {
    std::string path;
    std::string kind;
    int offset;
    int length;
    std::string value;

    bool operator==(const Event&) const = default;
};

class Events {
    GDBusConnection* bus_;
    guint subscription_;
public:
    std::vector<Event> entries;

    Events(GDBusConnection* bus, const Node& application) : bus_(bus) {
        subscription_ = g_dbus_connection_signal_subscribe(bus, application.name.c_str(), objectEvent,
            nullptr, nullptr, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection*, const gchar*, const gchar* path, const gchar*, const gchar* member,
               GVariant* args, gpointer data) {
                const gchar* detail;
                gint first, second;
                GVariant* payload;
                if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(siiva{sv})"))) return;
                g_variant_get_child(args, 0, "&s", &detail);
                g_variant_get_child(args, 1, "i", &first);
                g_variant_get_child(args, 2, "i", &second);
                g_variant_get_child(args, 3, "v", &payload);
                Variant value(payload, g_variant_unref);
                const std::string_view type(member);
                if (type == "TextChanged" || (type == "StateChanged" && std::string_view(detail) == "showing")) {
                    static_cast<Events*>(data)->entries.push_back({path, detail, first, second,
                        g_variant_is_of_type(value.get(), G_VARIANT_TYPE_STRING) ? g_variant_get_string(value.get(), nullptr) : ""});
                }
            }, this, nullptr);
    }

    ~Events() { g_dbus_connection_signal_unsubscribe(bus_, subscription_); }
};

void pump() {
    while (g_main_context_iteration(nullptr, FALSE)) {}
}

bool waitForTextEdits(Events& events, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    do {
        pump();
        if (events.entries.size() >= 4) return true;
        std::this_thread::sleep_for(20ms);
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

int run(const char* executable, const char* protocol, std::string_view scenario) {
    const Bus sessionBus(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr), g_object_unref);
    const auto addressReply = sessionBus ? call(sessionBus.get(), "org.a11y.Bus", "/org/a11y/bus",
        "org.a11y.Bus", "GetAddress") : Variant(nullptr, g_variant_unref);
    if (!addressReply) {
        std::cerr << "AT-SPI service unavailable\n";
        return scenario == "unavailable" ? 0 : 77;
    }
    require(scenario != "unavailable", "Unexpected accessibility service on isolated session");
    const gchar* address;
    g_variant_get(addressReply.get(), "(&s)", &address);
    const Bus connection(g_dbus_connection_new_for_address_sync(address,
        GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, nullptr, nullptr), g_object_unref);
    if (!connection) {
        std::cerr << "AT-SPI bus unavailable\n";
        return 77;
    }
    auto* bus = connection.get();
    if (!Node{registry, root}.request(bus, accessible, "GetChildren")) {
        std::cerr << "AT-SPI registry unavailable\n";
        return 77;
    }
    const std::string mode = scenario == "missing" ? "default" : "queued-" + std::string(scenario);
    const auto host = start({executable, mode, protocol});
    Node application;
    Node button;
    Node field;
    Node closeButton;
    await("Host undiscoverable on AT-SPI registry", [&] {
        const auto apps = Node{registry, root}.children(bus);
        if (!apps || apps->size() != 1) return false;
        application = apps->front();
        button = {application.name, application.find(bus, "fixture.invoke")};
        field = {application.name, application.find(bus, "fixture.text")};
        closeButton = {application.name, application.find(bus, "fixture.close")};
        return !button.path.empty() && !field.path.empty() && !closeButton.path.empty() && button.showing(bus);
    });
    require(field.text(bus) == "A\xF0\x9F\x99\x82\xE4\xB8\xAD", "Initial value mismatch");
    Events events(bus, application);
    pump();
    events.entries.clear();
    require(button.action(bus), "Fixture action failed");
    if (scenario == "missing") {
        require(!waitForTextEdits(events, 500ms) && events.entries.empty(),
            "Unexpected queued event in missing-event control");
        std::cout << "Missing queued event reached deadline with live accessibility service\n";
    } else if (scenario == "menu") {
        await("Missing queued menu transitions", [&] { pump(); return events.entries.size() >= 4; });
        const auto& seen = events.entries;
        require(seen.size() == 4 && seen[0].kind == "showing" && seen[1].kind == "showing" &&
            seen[2].kind == "showing" && seen[3].kind == "showing" &&
            seen[0].offset == 1 && seen[1].offset == 0 && seen[2].offset == 1 && seen[3].offset == 0 &&
            seen[0].path == seen[1].path && seen[2].path == seen[3].path &&
            seen[0].path != seen[2].path, "Menu event order or identity mismatch");
        const auto exposed = field.children(bus);
        require(exposed.has_value(), "GetChildren failed after menu dismissal");
        require(exposed->empty(), "Menu remained exposed after dismissal");
    } else if (scenario == "replacement") {
        Node current{application.name, {}};
        await("Missing fresh text object and its edit", [&] {
            current.path = application.find(bus, "fixture.text");
            pump();
            return !current.path.empty() && current.path != field.path &&
                std::ranges::any_of(events.entries, [&](const Event& event) { return event.path == current.path; });
        });
        for (const auto& event : events.entries) {
            if (event.kind != "insert" && event.kind != "delete") continue;
            require(event.path == field.path || event == Event{current.path, "insert", 3, 1, "!"},
                "Old event attributed to replacement");
        }
        require(std::ranges::count(events.entries, Event{current.path, "insert", 3, 1, "!"}) == 1,
            "Expected one replacement edit");
        GError* error = nullptr;
        const auto stale = call(bus, field.name.c_str(), field.path.c_str(), "org.a11y.atspi.EditableText",
            "SetTextContents", g_variant_new("(s)", "Stale"), &error);
        const std::unique_ptr<GError, decltype(&g_error_free)> rejection(error, g_error_free);
        gboolean changed = FALSE;
        if (stale) g_variant_get(stale.get(), "(b)", &changed);
        const bool rejected = stale ? !changed :
            g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_OBJECT) ||
            g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD);
        require(rejected && current.text(bus) == "New!", "Expected a rejected stale edit and unchanged replacement");
    } else {
        require(waitForTextEdits(events, 5s), "Missing queued text edits");
        const std::vector<Event> expected{
            {field.path, "delete", 2, 1, "\xE4\xB8\xAD"},
            {field.path, "insert", 2, 1, "\xE7\x95\x8C"},
            {field.path, "delete", 2, 1, "\xE7\x95\x8C"},
            {field.path, "insert", 2, 1, "\xE4\xB8\xAD"}};
        require(events.entries == expected, "Text event order, identity or payload mismatch");
        require(field.text(bus) == "A\xF0\x9F\x99\x82\xE4\xB8\xAD", "Final text mismatch");
    }
    require(closeButton.action(bus), "Fixture close failed");
    require(finish(host) == 0, "Fixture exited unsuccessfully");
    std::cout << "AT-SPI " << protocol << ' ' << scenario << " passed\n";
    return 0;
}
}

int main(int argc, char** argv) {
    const auto* protocol = std::getenv("XDG_SESSION_TYPE");
    if (argc != 4 || !std::getenv("ISODUO_VIRTUAL_SESSION") ||
        !protocol || std::string_view(argv[2]) != protocol) {
        std::cerr << "Expected a matching virtual desktop session\n";
        return 2;
    }
    try {
        return run(argv[1], argv[2], argv[3]);
    } catch (const std::runtime_error& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
