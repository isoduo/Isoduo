// Registration runs only as the last desktop action on a fresh GitHub-hosted Windows VM.
#include "primary.hpp"
#include <windows.h>
#include <dwrite_3.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string_view>
#include <thread>

namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t valueName[] = L"Ubuntu (TrueType)";
constexpr wchar_t fontKey[] = LR"(Software\Microsoft\Windows NT\CurrentVersion\Fonts)";

int unavailable(const char* why) {
    std::cerr << "PR03 UNAVAILABLE " << why << '\n';
    return 77;
}

int directWriteUnavailable(const char* operation, HRESULT result) {
    std::cerr << "PR03 UNAVAILABLE " << operation << " HRESULT=0x"
              << std::hex << static_cast<unsigned long>(result) << '\n';
    return 77;
}

bool hosted() {
    wchar_t actions[16]{}, runner[32]{};
    return GetEnvironmentVariableW(L"GITHUB_ACTIONS", actions, 16) == 4 &&
           std::wstring_view(actions) == L"true" &&
           GetEnvironmentVariableW(L"RUNNER_ENVIRONMENT", runner, 32) == 13 &&
           std::wstring_view(runner) == L"github-hosted";
}

ComPtr<IDWriteFactory3> isolatedFactory() {
    ComPtr<IDWriteFactory3> factory;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory3),
                        reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
    return factory;
}

struct Discovery {
    const char* operation = nullptr;
    HRESULT result = S_OK;
    UINT32 count = 0;
    BOOL exists = FALSE;
};

Discovery discoverFace(IDWriteFactory3& factory, IDWriteFontFaceReference& face) {
    // The collection API can explicitly refresh installed fonts. The factory's
    // direct system-set getter has no checkForUpdates parameter.
    ComPtr<IDWriteFontCollection1> collection;
    const auto collectionResult = factory.GetSystemFontCollection(FALSE, &collection, TRUE);
    if (FAILED(collectionResult)) return {"refresh system font collection", collectionResult};
    ComPtr<IDWriteFontSet> set;
    const auto setResult = collection->GetFontSet(&set);
    if (FAILED(setResult)) return {"get refreshed system font set", setResult};
    UINT32 index = 0;
    BOOL exists = FALSE;
    const auto findResult = set->FindFontFaceReference(&face, &index, &exists);
    return {"find staged face in refreshed system font set", findResult, set->GetFontCount(), exists};
}

int awaitDiscovery(auto query, auto wait) {
    constexpr int maxAttempts = 21;
    UINT32 lastCount = 0;
    for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
        if (attempt > 1) wait();
        const auto result = query();
        if (FAILED(result.result)) return directWriteUnavailable(result.operation, result.result);
        if (result.exists) {
            std::cout << "PR03 DirectWrite found the staged face on attempt " << attempt << '\n';
            return 0;
        }
        lastCount = result.count;
    }
    std::cerr << "PR03 UNAVAILABLE staged face missing after " << maxAttempts
              << " refreshed local DirectWrite queries (" << lastCount
              << " faces in the last set) after HKCU registration and AddFontResourceExW\n";
    return 77;
}

int verifyRegistration(const std::filesystem::path& path) {
    ComPtr<IDWriteFactory3> factory;
    const auto factoryResult = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory3),
        reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
    if (FAILED(factoryResult)) return directWriteUnavailable("DWriteCreateFactory", factoryResult);
    ComPtr<IDWriteFontFaceReference> face;
    const auto faceResult = factory->CreateFontFaceReference(path.c_str(), nullptr, 0, DWRITE_FONT_SIMULATIONS_NONE, &face);
    if (FAILED(faceResult)) return directWriteUnavailable("CreateFontFaceReference", faceResult);
    return awaitDiscovery([&] { return discoverFace(*factory.Get(), *face.Get()); },
                          [] { std::this_thread::sleep_for(std::chrono::milliseconds(250)); });
}

// Controlled discovery results exercise the same bounded decision without opening a profile.
int testDiscovery(std::wstring_view scenario) {
    if (scenario != L"present" && scenario != L"delayed" && scenario != L"absent" && scenario != L"failed") return 2;
    int publication = 0;
    return awaitDiscovery([&] {
        if (scenario == L"failed" && publication == 1)
            return Discovery{"refresh system font collection", E_FAIL};
        const bool exists = scenario == L"present" || (scenario == L"delayed" && publication >= 2);
        return Discovery{nullptr, S_OK, 272, exists};
    }, [&] { ++publication; });
}

struct Registration {
    std::filesystem::path path;
    HKEY key = nullptr;
    bool copied = false, written = false, loaded = false;

    ~Registration() {
        if (loaded) RemoveFontResourceExW(path.c_str(), 0, nullptr);
        if (written) RegDeleteValueW(key, valueName);
        if (key) RegCloseKey(key);
        if (copied) DeleteFileW(path.c_str());
    }
};
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring_view(argv[1]) == L"--test-discovery")
        return testDiscovery(argv[2]);
    if (argc != 3 || std::wstring_view(argv[1]) != L"--disposable-profile" || !hosted())
        return unavailable("requires an isolated GitHub-hosted profile");
    std::error_code error;
    if (!std::filesystem::is_regular_file(argv[2], error)) return unavailable("Ubuntu fixture missing");
    {
        auto factory = isolatedFactory();
        ComPtr<IDWriteFontCollection> collection;
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (!factory || FAILED(factory->GetSystemFontCollection(&collection, TRUE)) ||
            FAILED(collection->FindFamilyName(L"Ubuntu", &index, &exists)) || exists)
            return unavailable("cannot establish a clean profile without Ubuntu");
    }

    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)))
        return unavailable("profile directory missing");
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> local(raw, CoTaskMemFree);
    Registration font;
    font.path = std::filesystem::path(raw) / L"Microsoft/Windows/Fonts/Isoduo-Ubuntu-Regular.ttf";
    font.path.make_preferred();
    std::filesystem::create_directories(font.path.parent_path(), error);
    if (error || RegCreateKeyExW(HKEY_CURRENT_USER, fontKey, 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
                                 nullptr, &font.key, nullptr) != ERROR_SUCCESS ||
        RegQueryValueExW(font.key, valueName, nullptr, nullptr, nullptr, nullptr) != ERROR_FILE_NOT_FOUND)
        return unavailable("per-user font registration unavailable or occupied");
    font.copied = CopyFileW(argv[2], font.path.c_str(), TRUE) != FALSE;
    if (!font.copied) return unavailable("cannot stage fixture in profile");
    font.written = RegSetValueExW(font.key, valueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(font.path.c_str()),
                                  static_cast<DWORD>((font.path.native().size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    if (!font.written) return unavailable("cannot register fixture in HKCU");
    font.loaded = AddFontResourceExW(font.path.c_str(), 0, nullptr) > 0;
    if (!font.loaded) return unavailable("Windows rejected fixture");
    SendMessageTimeoutW(HWND_BROADCAST, WM_FONTCHANGE, 0, 0, SMTO_ABORTIFHUNG, 500, nullptr);
    if (const auto registration = verifyRegistration(font.path); registration != 0) return registration;

    const auto catalog = isoduo::systemFontCatalog();
    if (!catalog || !*catalog.get()) {
        std::cerr << "PR03 FAIL catalog query\n";
        return 1;
    }
    isoduo::PresentationSettings settings;
    settings.fontFamily = u"Ubuntu";
    const auto& families = **catalog.get();
    const auto resolved = families.resolve(settings);
    if (!resolved || !test::primaryFamily(u"Ubuntu", families.contains(u"Ubuntu"), *resolved.get())) {
        std::cerr << "PR03 FAIL registered Ubuntu absent from catalog or primary resolution\n";
        return 1;
    }
    std::cout << "PR03 PASS registered Ubuntu listed and resolved as primary\n";
}
