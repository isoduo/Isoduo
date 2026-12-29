#include "linux_session_process.hpp"
#include <X11/Xlib.h>
#include <filesystem>
#include <memory>

namespace {
using namespace session;

void send(Command command) {
    if (finish(start(command)) != 0) throw std::runtime_error(command.front() + " failed");
}

void expect(pid_t pid, const char* output, const std::string& marker) {
    await(marker.c_str(), [&] {
        if (waitpid(pid, nullptr, WNOHANG)) throw std::runtime_error("Clipboard peer exited early");
        return readFile(output).find(marker + "\n") != std::string::npos;
    });
}

void exercise(const std::string& probe, const std::string& backend, const std::string& scenario) {
    const bool x11 = backend == "x11";
    if (!x11) {
        start({"wtype", "-k", "Escape", "-s", "60000"});
        await("No virtual keyboard", [] {
            return finish(start({"swaymsg", "-t", "get_seats", "-r"}, "seats")) == 0 &&
                   readFile("seats").find("\"keyboard\"") != std::string::npos;
        });
    }
    const auto activate = [&](const char* title, pid_t pid) {
        if (x11) {
            send({"xdotool", "search", "--sync", "--onlyvisible", "--name", title, "windowactivate", "--sync"});
        } else {
            await("Clipboard window did not map", [&] {
                return finish(start({"swaymsg", "-t", "get_tree", "-r"}, "windows")) == 0 &&
                       readFile("windows").find(title) != std::string::npos;
            });
            send({"swaymsg", "-q", "[pid=" + std::to_string(pid) + "] focus"});
        }
    };
    const auto close = [&](const char* title, pid_t pid) {
        if (x11) send({"wmctrl", "-c", title});
        else send({"swaymsg", "-q", "[pid=" + std::to_string(pid) + "] kill"});
    };
    const auto shortcut = [&](const char* letter) {
        if (x11) send({"xdotool", "key", std::string("ctrl+") + letter});
        else send({"wtype", "-M", "ctrl", "-k", letter, "-m", "ctrl"});
    };

    const auto source = start({probe, "source", backend, scenario}, "clipboard-source");
    activate("Isoduo Clipboard Source", source);
    shortcut("g");
    expect(source, "clipboard-source", "Copy accepted");
    if (x11) {
        const std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
        if (!display) throw std::runtime_error("Cannot open the isolated X11 display");
        const auto clipboard = XInternAtom(display.get(), "CLIPBOARD", False);
        await("Source did not publish the X11 clipboard", [&] {
            return XGetSelectionOwner(display.get(), clipboard) != None;
        });
    }
    const auto target = start({probe, "target", backend, scenario}, "clipboard-target");
    activate("Isoduo Clipboard Target", target);
    shortcut("a");
    shortcut("v");
    const bool truncated = scenario == "truncated";
    expect(target, "clipboard-target", truncated ? "Truncated payload" : "Exact payload");
    close("Isoduo Clipboard Target", target);
    if (finish(target) != (truncated ? 3 : 0)) throw std::runtime_error("Unexpected clipboard target exit");
    close("Isoduo Clipboard Source", source);
    if (finish(source) != 0) throw std::runtime_error("Clipboard source failed to exit");
}
}

int main(int argc, char** argv) {
    if (argc != 4 || !getenv("XDG_RUNTIME_DIR") || !getenv("XDG_SESSION_TYPE") ||
        std::string_view(argv[2]) != getenv("XDG_SESSION_TYPE") || !getenv("ISODUO_VIRTUAL_SESSION")) {
        std::cerr << "Expected a matching virtual desktop session\n";
        return 1;
    }
    const auto probe = std::filesystem::absolute(argv[1]);
    std::filesystem::current_path(getenv("XDG_RUNTIME_DIR"));
    try {
        exercise(probe, argv[2], argv[3]);
        std::cout << readFile("clipboard-source") << readFile("clipboard-target")
                  << "PASS clipboard " << argv[2] << ' ' << argv[3] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << readFile("clipboard-source") << readFile("clipboard-target") << "FAIL " << error.what() << '\n';
        return 1;
    }
}
