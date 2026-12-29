#include "uia_client_helpers.hpp"
#include <shlobj.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::wstring environment(const wchar_t* name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size == 0) return {};
    std::wstring value(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(name, value.data(), size);
    if (length == 0 || length >= size) return {};
    value.resize(length);
    return value;
}

fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    const HRESULT result = SHGetKnownFolderPath(id, 0, nullptr, &raw);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> memory(raw, CoTaskMemFree);
    return SUCCEEDED(result) ? fs::path(raw) : fs::path{};
}

std::optional<fs::path> disposableSettingsRoot() {
    // The trial orchestrator supplies the profile from the fresh VM allocation.
    if (environment(L"GITHUB_ACTIONS") != L"true" || environment(L"RUNNER_ENVIRONMENT") != L"github-hosted")
        return {};
    const fs::path profile = environment(L"ISODUO_DISPOSABLE_WINDOWS_PROFILE");
    if (!profile.is_absolute() || profile != profile.lexically_normal() ||
        profile != knownFolder(FOLDERID_Profile)) return {};
    const auto roaming = profile / "AppData" / "Roaming";
    if (roaming != knownFolder(FOLDERID_RoamingAppData)) return {};
    for (auto path = roaming;; path = path.parent_path()) {
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
        if (path == path.root_path()) break;
    }
    const auto root = roaming / "Isoduo";
    if (GetFileAttributesW(root.c_str()) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND)
        return {};
    return root;
}

struct DemoProcess {
    HANDLE process = nullptr;
    ~DemoProcess() {
        if (!process) return;
        if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
            TerminateProcess(process, 1);
            WaitForSingleObject(process, 10000);
        }
        CloseHandle(process);
    }
};

void runDemo(IUIAutomation* uia, const wchar_t* executable, const fs::path& directory,
             const std::string& expected, bool reopen, bool useDefaultPath) {
    std::wstring command = L"\"" + std::wstring(executable) + L"\"";
    if (!useDefaultPath) command += L" --settings-dir \"" + directory.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    require(CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info),
            "could not start the demo");
    DemoProcess demo{info.hProcess};
    CloseHandle(info.hThread);

    Search search{info.dwProcessId};
    ComPtr<IUIAutomationElement> root, field;
    for (int attempt = 0; attempt < 100 && !field; ++attempt) {
        if (!search.window) EnumWindows(findWindow, reinterpret_cast<LPARAM>(&search));
        if (search.window && SUCCEEDED(uia->ElementFromHandle(search.window, root.ReleaseAndGetAddressOf())))
            field.Attach(findId(uia, root.Get(), L"general.name"));
        if (!field && WaitForSingleObject(demo.process, 100) == WAIT_OBJECT_0) break;
    }
    require(field.Get(), "name field unavailable");
    ComPtr<IUIAutomationValuePattern> value;
    require(SUCCEEDED(field->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&value))) && value,
            "name value pattern unavailable");
    const std::wstring expectedWide(expected.begin(), expected.end());
    if (reopen) {
        BSTR actual = nullptr;
        const HRESULT read = value->get_CurrentValue(&actual);
        const bool matches = actual && expectedWide == std::wstring_view(actual, SysStringLen(actual));
        SysFreeString(actual);
        require(SUCCEEDED(read), "could not read the reopened name");
        require(matches, "reopened name differs from saved name");
    } else {
        require(SUCCEEDED(field->SetFocus()), "could not focus the name field");
        require(SUCCEEDED(setTextValue(value.Get(), expectedWide.c_str())), "rename failed");
        ComPtr<IUIAutomationElement> nav;
        nav.Attach(findId(uia, root.Get(), L"app.nav"));
        require(nav && SUCCEEDED(nav->SetFocus()), "could not leave the name field");
        require(SUCCEEDED(invokeId(uia, root.Get(), L"app.save")), "Save failed");
        const auto file = directory / "settings.json";
        for (int attempt = 0; attempt < 50 && !fs::exists(file); ++attempt) Sleep(100);
        require(fs::is_regular_file(file), "Save did not create settings.json at the expected path");
        std::ifstream saved(file, std::ios::binary);
        require(saved.is_open(), "could not read the saved settings file");
        const auto settings = nlohmann::json::parse(saved, nullptr, false);
        require(!settings.is_discarded() && settings.contains("general") &&
                settings["general"].contains("name") &&
                settings["general"]["name"] == expected,
                "persisted name differs from the edited name");
    }

    ComPtr<IUIAutomationWindowPattern> window;
    require(SUCCEEDED(root->GetCurrentPatternAs(UIA_WindowPatternId, IID_PPV_ARGS(&window))) &&
            window && SUCCEEDED(window->Close()), "could not close the window");
    DWORD exitCode = 1;
    require(WaitForSingleObject(demo.process, 10000) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(demo.process, &exitCode) && exitCode == 0, "demo did not exit cleanly");
}

bool checkAppearance(IUIAutomation* uia, const wchar_t* executable, const std::string& appearance,
                     const std::optional<fs::path>& defaultRoot) {
    const auto root = defaultRoot ? *defaultRoot :
        fs::temp_directory_path() / (L"isoduo smoke " + std::wstring(appearance.begin(), appearance.end()) + L" " +
        std::to_wstring(GetCurrentProcessId()) + L" " + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(root), "could not claim a fresh settings root");
    bool passed = false;
    try {
        const auto directory = defaultRoot ? root / "SettingsDemo" : root;
        const std::string expected = "APPDATA " + appearance + " " + std::to_string(GetTickCount64());
        runDemo(uia, executable, directory, expected, false, defaultRoot.has_value());
        runDemo(uia, executable, directory, expected, true, defaultRoot.has_value());
        passed = true;
    } catch (const std::exception& e) {
        std::cerr << appearance << ": " << e.what() << '\n';
    }
    fs::remove_all(root);
    return passed;
}
}

int wmain(int argc, wchar_t** argv) {
    const bool useDefaultPath = argc == 4 && std::wstring_view(argv[3]) == L"--default-profile";
    if ((argc != 3 && !useDefaultPath) || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    int result = 1;
    try {
        const auto defaultRoot = useDefaultPath ? disposableSettingsRoot() : std::nullopt;
        if (useDefaultPath && !defaultRoot) {
            std::cerr << "Unavailable: a verified disposable hosted Windows profile is required\n";
            result = 77;
        } else {
            ComPtr<IUIAutomation> uia;
            require(SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))),
                    "could not initialize UI Automation");
            const bool web = checkAppearance(uia.Get(), argv[1], "web", defaultRoot);
            const bool material = checkAppearance(uia.Get(), argv[2], "material", defaultRoot);
            result = web && material ? 0 : 1;
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    }
    CoUninitialize();
    return result;
}
