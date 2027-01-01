// Drive only the two UIA test hosts. No desktop-wide scan or simulated input.
#include "uia_demo_messages.hpp"
#include "uia_client_helpers.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {
namespace fs = std::filesystem;
constexpr const char* showcase[] = {"v01", "region", "v02", "v03", "dialog"};
constexpr const char* demo[] = {"general", "items", "appearance", "about", "items-dialog",
                                "delete-dialog", "close-dialog", "font-open"};
constexpr UINT showcaseMessage = WM_APP + 80;

struct Process {
    PROCESS_INFORMATION info{};
    Process() = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    ~Process() {
        if (!info.hProcess) return;
        if (WaitForSingleObject(info.hProcess, 0) != WAIT_OBJECT_0) {
            TerminateProcess(info.hProcess, 1);
            WaitForSingleObject(info.hProcess, 5000);
        }
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }

    bool finish(DWORD timeout, DWORD& code) const {
        return WaitForSingleObject(info.hProcess, timeout) == WAIT_OBJECT_0 &&
               GetExitCodeProcess(info.hProcess, &code);
    }

    bool start(const fs::path& exe, const std::wstring& args, const fs::path& log, bool activateHost = false) {
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        HANDLE stream = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (stream == INVALID_HANDLE_VALUE) return false;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = startup.hStdError = stream;
        std::wstring command = L"\"" + exe.wstring() + L"\" " + args;
        bool started = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                      CREATE_NO_WINDOW | (activateHost ? CREATE_SUSPENDED : 0),
                                      nullptr, nullptr, &startup, &info) != FALSE;
        CloseHandle(stream);
        if (!started || !activateHost) return started;
        const bool granted = AllowSetForegroundWindow(info.dwProcessId) != FALSE;
        std::cout << "Foreground permission " << (granted ? "granted" : "unavailable") << '\n';
        return ResumeThread(info.hThread) != static_cast<DWORD>(-1);
    }
};

bool owned(const Search& target) {
    DWORD pid = 0;
    return target.window && GetWindowThreadProcessId(target.window, &pid) && pid == target.pid &&
           IsWindowVisible(target.window) && !IsIconic(target.window);
}

bool request(const Search& target, UINT message, WPARAM action, LPARAM step, DWORD_PTR expected) {
    DWORD_PTR result = 0;
    return owned(target) && SendMessageTimeoutW(target.window, message, action, step,
        SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 3000, &result) && result == expected;
}

bool prepare(const Search& target, bool settings, unsigned step) {
    if (settings) return request(target, uiaDemo::messageNavigate, step, 0, 0);
    auto action = [&](WPARAM id) { return request(target, showcaseMessage, id, 0, 0); };
    switch (step) {
    case 0: return true;
    case 1: return action(34) && action(29); // reveal and open Region
    case 2: return action(6);
    // Pause the continuously repainting indicator via its own button before
    // walking the V03 tree. Keep the indicator and its UIA node in the scan.
    case 3: return action(2) && action(76);
    case 4: return action(2) && action(76) && action(7);
    default: return false;
    }
}

bool matches(const Search& target, bool settings, unsigned step) {
    // A dialog or expanded dropdown must not also count as its base page.
    for (unsigned i = 0; i < (settings ? std::size(demo) : std::size(showcase)); ++i) {
        if (settings ? !request(target, uiaDemo::messageExpectPage, i, 0, i == step)
                     : !request(target, showcaseMessage, 32, i, i == step)) {
            std::cerr << "State probe " << i << " disagreed with step " << step << '\n';
            return false;
        }
    }
    return true;
}

std::string state(const Process& app, const Search& target, bool settings, unsigned step) {
    if (WaitForSingleObject(app.info.hProcess, 0) != WAIT_TIMEOUT || !owned(target)) return "host-lost";
    if (GetForegroundWindow() != target.window) return "foreground-unavailable";
    if (!matches(target, settings, step)) return "wrong";
    if (GetForegroundWindow() != target.window) return "foreground-unavailable";
    return std::to_string(step);
}

void scan(const fs::path& host, const fs::path& axe, const fs::path& folder,
          const std::string& appearance, bool settings, unsigned step, bool firstStart, std::ostream& rows) {
    std::string key = appearance + (settings ? "-demo-" : "-showcase-") +
                      (settings ? demo[step] : showcase[step]);
    std::cout << "Scanning " << key << std::endl;
    const auto start = GetTickCount64();
    rows << key;
    Process app;
    const auto launch = std::wstring(appearance.begin(), appearance.end()) +
                        L" --axe-launcher " + std::to_wstring(GetCurrentProcessId());
    if (!app.start(host, launch, folder / (key + ".host.log"), true)) {
        rows << " host=start-failed" << std::endl;
        return;
    }
    Search target{app.info.dwProcessId};
    // The first start of a host can also wait for cold disk and driver caches.
    const ULONGLONG windowTimeoutMs = firstStart ? 60000 : 10000;
    while (!target.window && GetTickCount64() - start < windowTimeoutMs) {
        if (WaitForSingleObject(app.info.hProcess, 100) != WAIT_TIMEOUT) break;
        EnumWindows(findWindow, reinterpret_cast<LPARAM>(&target));
    }
    DWORD exited = 0;
    if (app.finish(0, exited)) {
        rows << " host=exited code=" << exited << " elapsed_ms=" << (GetTickCount64() - start) << std::endl;
        return;
    }
    if (!owned(target)) {
        rows << " host=" << (target.window ? "window-unusable" : "window-timeout")
             << " elapsed_ms=" << (GetTickCount64() - start) << std::endl;
        return;
    }
    WaitForInputIdle(app.info.hProcess, 10000);
    for (int i = 0; i < 40 && GetForegroundWindow() != target.window; ++i) {
        if (WaitForSingleObject(app.info.hProcess, 50) != WAIT_TIMEOUT) break;
    }
    if (GetForegroundWindow() != target.window &&
        WaitForSingleObject(app.info.hProcess, 0) == WAIT_TIMEOUT && owned(target)) {
        rows << " before=foreground-unavailable foreground="
             << (GetForegroundWindow() ? "other" : "none") << std::endl;
        return;
    }
    if (!prepare(target, settings, step)) {
        rows << " before=setup-failed" << std::endl;
        return;
    }
    const auto before = state(app, target, settings, step);
    rows << " before=" << before << std::flush;
    if (before != std::to_string(step)) {
        rows << std::endl;
        return;
    }
    const auto args = L"--processid " + std::to_wstring(target.pid) +
                      L" --outputdirectory \"" + folder.wstring() + L"\" --scanid " +
                      std::wstring(key.begin(), key.end()) +
                      L" --alwayssavetestfile --verbosity verbose";
    std::string exitCode = "start-failed";
    {
        // End a timed-out scanner before tearing down its UIA provider.
        Process tool;
        if (tool.start(axe, args, folder / (key + ".log"))) {
            DWORD code = 0;
            exitCode = tool.finish(60000, code) ? std::to_string(code) : "tool-failure";
        }
    }
    const auto after = state(app, target, settings, step);
    // End the fixture's message loop even when the close confirmation is on screen.
    DWORD hostCode = 0;
    bool stopped = WaitForSingleObject(app.info.hProcess, 0) == WAIT_TIMEOUT &&
                   PostThreadMessageW(app.info.dwThreadId, WM_QUIT, 0, 0) && app.finish(5000, hostCode);
    rows << " after=" << after
         << " exit=" << exitCode
         << " host=" << (stopped ? std::to_string(hostCode) : "shutdown-failed")
         << " elapsed_ms=" << (GetTickCount64() - start) << std::endl;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 5) return 1;
    const fs::path folder(argv[4]);
    std::ofstream rows(folder / "scans.txt");
    for (const std::string appearance : {"web", "material"}) {
        const bool first = appearance == "web";
        for (unsigned i = 0; i < std::size(showcase); ++i) scan(argv[1], argv[3], folder, appearance, false, i, first && i == 0, rows);
        for (unsigned i = 0; i < std::size(demo); ++i) scan(argv[2], argv[3], folder, appearance, true, i, first && i == 0, rows);
    }
    rows.close();
    return rows ? 0 : 1; // CTest checks the complete transcript and CLI artifacts.
}
