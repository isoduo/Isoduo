// Drive the existing interactive probe through the virtual window manager.
#include "linux_session_process.hpp"
#include <filesystem>

namespace {
using namespace session;

void send(Command command) {
    const auto result = finish(start(command));
    if (result) throw std::runtime_error(command.front() + " failed: " + std::to_string(result));
}

void exercise(const std::string& probe, const std::string& backend, const std::string& mode) {
    const bool x11 = backend == "x11";
    // A headless seat initially has no keyboard. Keep one attached while the
    // client binds wl_keyboard so a transient wtype cannot outrun that bind.
    if (!x11) {
        start({"wtype", "-k", "Escape", "-s", "60000"});
        await("No virtual keyboard", [] {
            return finish(start({"swaymsg", "-t", "get_seats", "-r"}, "seats")) == 0 &&
                   readFile("seats").find("\"keyboard\"") != std::string::npos;
        });
    }
    const auto pid = start({probe, backend, mode}, "events");
    const auto close = [&] {
        if (x11) send({"wmctrl", "-c", ":ACTIVE:"});
        else send({"swaymsg", "-q", "[pid=" + std::to_string(pid) + "] kill"});
    };
    const auto expect = [&](const std::string& event) {
        await(event.c_str(), [&] {
            if (readFile("events").find(event + "\n") != std::string::npos) return true;
            if (waitpid(pid, nullptr, WNOHANG)) throw std::runtime_error("Probe exited before " + event);
            return false;
        });
    };

    // Wait for a mapped window, not just successful Desktop::create.
    if (x11) {
        send({"xdotool", "search", "--sync", "--onlyvisible", "--name", "Isoduo native verification",
              "windowactivate", "--sync"});
    } else {
        await("Window did not map", [&] {
            if (waitpid(pid, nullptr, WNOHANG)) throw std::runtime_error("Probe exited before mapping");
            return finish(start({"swaymsg", "-t", "get_tree", "-r"}, "windows")) == 0 &&
                   readFile("windows").find("Isoduo native verification") != std::string::npos;
        });
    }
    if (mode != "wrapper") {
        close();
        expect("Close request 1");
    }
    if (x11) send({"xdotool", "key", "Tab", "Return"});
    else send({"wtype", "-k", "Tab", "-k", "Return"});
    expect("Activated 1");
    close();
    const int result = finish(pid);
    if (result != 0) throw std::runtime_error("Probe exit " + std::to_string(result));
    const auto evidence = readFile("events");
    const std::string summary = "PASS " + backend + " " + mode + " activations=1 requests=" +
                                (mode == "wrapper" ? "1" : "2") + "\n";
    if (!evidence.ends_with(summary)) throw std::runtime_error("Missing native outcome: " + summary);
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
        std::cout << readFile("events");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << readFile("events") << "FAIL " << error.what() << '\n';
        return 1;
    }
}
