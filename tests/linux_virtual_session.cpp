// Run one command and its helpers on an isolated virtual desktop.
#include "linux_session_process.hpp"
#include <algorithm>
#include <filesystem>
#include <random>
#include <sys/prctl.h>

namespace {
namespace fs = std::filesystem;
using namespace session;

void set(const char* key, const std::string& value) {
    if (setenv(key, value.c_str(), 1)) throw std::runtime_error(key);
}

void isolate(const std::string& path, const std::string& backend) {
    // No inherited session bus, Wayland file descriptor, X authority or login profile.
    const char* names[] = {"PATH", "LD_LIBRARY_PATH", "XDG_DATA_DIRS"};
    Command values;
    for (auto name : names) values.emplace_back(getenv(name) ? getenv(name) : "");
    if (clearenv()) throw std::runtime_error("clearenv");
    for (size_t i = 0; i < values.size(); ++i)
        if (!values[i].empty()) set(names[i], values[i]);
    set("LANG", "C.UTF-8");
    set("HOME", path);
    set("TMPDIR", path);
    set("XDG_RUNTIME_DIR", path);
    set("XDG_SESSION_TYPE", backend);
    set("ISODUO_VIRTUAL_SESSION", "1");
    set("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + path + "/no-bus");
    set("LIBGL_ALWAYS_SOFTWARE", "1");
}

pid_t x11() {
    // Use a private cookie and only connect after our server announces readiness.
    const auto number = std::to_string(1000 + getpid() % 30000);
    set("DISPLAY", ":" + number);
    set("XAUTHORITY", std::string(getenv("HOME")) + "/authority");
    std::ofstream("authority");
    std::random_device random;
    std::string cookie;
    for (int i = 0; i < 32; ++i) cookie += "0123456789abcdef"[random() % 16];
    if (finish(start({"xauth", "add", getenv("DISPLAY"), ".", cookie})))
        throw std::runtime_error("xauth failed");
    const auto server = start({"Xvfb", getenv("DISPLAY"), "-nolisten", "tcp", "-auth", getenv("XAUTHORITY"),
                               "-noreset", "-screen", "0", "1280x800x24", "-displayfd", "1"}, "display");
    await("Xvfb not ready", [&] {
        if (waitpid(server, nullptr, WNOHANG)) throw std::runtime_error("Xvfb exited");
        return readFile("display") == number + "\n";
    });
    std::ofstream("rc.xml") << "<openbox_config><theme><name>Clearlooks</name></theme></openbox_config>";
    // _NET_SUPPORTING_WM_CHECK appears before Openbox is ready to manage
    // clients. Its startup command runs after the initial window scan.
    const auto manager = start({"openbox", "--config-file", "rc.xml", "--sm-disable",
                                "--startup", "touch manager-ready"});
    await("Openbox not ready", [&] {
        if (waitpid(manager, nullptr, WNOHANG)) throw std::runtime_error("Openbox exited");
        return fs::exists("manager-ready");
    });
    return server;
}

pid_t wayland() {
    set("WLR_BACKENDS", "headless");
    set("WLR_HEADLESS_OUTPUTS", "1");
    set("WLR_RENDERER", "pixman");
    std::ofstream("sway.conf") << "xwayland disable\noutput * mode 1280x800\n";
    const auto server = start({"sway", "-c", "sway.conf"});
    await("Sway not ready", [&] {
        if (waitpid(server, nullptr, WNOHANG)) throw std::runtime_error("Sway exited");
        for (const auto& file : fs::directory_iterator(getenv("XDG_RUNTIME_DIR"))) {
            if (!file.is_socket()) continue;
            const auto name = file.path().filename().string();
            if (name.starts_with("wayland-")) set("WAYLAND_DISPLAY", name);
            if (name.starts_with("sway-ipc.")) set("SWAYSOCK", file.path());
        }
        return getenv("WAYLAND_DISPLAY") && getenv("SWAYSOCK") &&
               finish(start({"swaymsg", "-t", "get_version"}, "manager")) == 0;
    });
    return server;
}

// The only case a registration may skip: a program the session needs is not installed. A program that is present and
// cannot start is a failure.
std::string missingProgram(const std::string& backend) {
    const auto* variable = getenv("PATH");
    const std::string search = variable ? variable : "/bin:/usr/bin";
    const auto found = [&](const std::string& name) {
        size_t begin = 0;
        while (begin <= search.size()) {
            const auto end = std::min(search.find(':', begin), search.size());
            const auto directory = end == begin ? fs::path(".") : fs::path(search.substr(begin, end - begin));
            if (access((directory / name).c_str(), X_OK) == 0) return true;
            begin = end + 1;
        }
        return false;
    };
    const std::vector<std::string> needed = backend == "x11" ? std::vector<std::string>{"Xvfb", "xauth", "openbox"}
                                                             : std::vector<std::string>{"sway", "swaymsg"};
    for (const auto& name : needed)
        if (!found(name)) return name;
    return {};
}

int run(const std::string& path, const std::string& backend, Command command) {
    auto cwd = fs::current_path();
    fs::current_path(path);
    isolate(path, backend);
    const auto server = backend == "x11" ? x11() : wayland();
    std::cout << "Ready " << backend << " " << path << std::endl;
    fs::current_path(cwd);
    const auto child = start(std::move(command));
    std::cout << "Session worker=" << getpid() << " server=" << server << " child=" << child << std::endl;
    return finish(child);
}

volatile sig_atomic_t interrupted = 0;
void interrupt(int) { interrupted = 1; }

int supervise(const std::string& path, const std::string& backend, int seconds, Command command) {
    // Own the whole process group, including a hung driver and orphaned grandchildren.
    if (prctl(PR_SET_CHILD_SUBREAPER, 1)) return 1;
    signal(SIGTERM, interrupt);
    signal(SIGINT, interrupt);
    const auto worker = fork();
    if (worker < 0) return 1;
    if (!worker) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        if (setpgid(0, 0)) _exit(1);
        if (const auto missing = missingProgram(backend); !missing.empty()) {
            std::cerr << "Unavailable " << backend << " session: " << missing << " is not installed" << std::endl;
            _exit(77);
        }
        try {
            _exit(run(path, backend, std::move(command)));
        } catch (const std::exception& error) {
            std::cerr << "Failed " << backend << " session: " << error.what() << std::endl;
            _exit(1);
        }
    }
    setpgid(worker, worker);
    int result = 124;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    int status;
    while (!interrupted && std::chrono::steady_clock::now() < end) {
        if (waitpid(worker, &status, WNOHANG) == worker) {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
            break;
        }
        std::this_thread::sleep_for(20ms);
    }
    if (result == 124) std::cerr << "Virtual session interrupted or timed out\n";
    kill(-worker, SIGTERM);
    for (int i = 0; i < 100; ++i) {
        const auto child = waitpid(-1, nullptr, WNOHANG);
        if (child < 0 && errno == ECHILD) return result;
        if (i == 50) kill(-worker, SIGKILL);
        if (!child) std::this_thread::sleep_for(20ms);
    }
    std::cerr << "Session teardown failed\n";
    return 1;
}
}

int main(int argc, char** argv) {
    if (argc < 4 || (std::string_view(argv[1]) != "x11" && std::string_view(argv[1]) != "wayland")
        || std::atoi(argv[2]) <= 0) {
        std::cerr << "Usage: isoduo_linux_session x11|wayland seconds command [arguments...]\n";
        return 2;
    }
    auto path = (fs::temp_directory_path() / "iso-XXXXXX").string();
    if (!mkdtemp(path.data())) return 1;
    int result = supervise(path, argv[1], std::atoi(argv[2]), Command(argv + 3, argv + argc));
    fs::remove_all(path);
    return result;
}
