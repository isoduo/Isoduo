// Registration runs only as the last desktop action on a fresh GitHub-hosted Windows VM.
#include "primary.hpp"
#include <windows.h>
#include <dwrite_3.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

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

HRESULT localFilePath(IDWriteFontFaceReference& face, std::wstring& path) {
    ComPtr<IDWriteFontFile> file;
    if (const auto result = face.GetFontFile(&file); FAILED(result)) return result;
    ComPtr<IDWriteFontFileLoader> loader;
    if (const auto result = file->GetLoader(&loader); FAILED(result)) return result;
    ComPtr<IDWriteLocalFontFileLoader> local;
    if (const auto result = loader.As(&local); FAILED(result)) return result;
    const void* key = nullptr;
    UINT32 keySize = 0;
    if (const auto result = file->GetReferenceKey(&key, &keySize); FAILED(result)) return result;
    UINT32 length = 0;
    if (const auto result = local->GetFilePathLengthFromKey(key, keySize, &length); FAILED(result)) return result;
    path.resize(static_cast<std::size_t>(length) + 1);
    const auto result = local->GetFilePathFromKey(key, keySize, path.data(), length + 1);
    path.resize(length);
    return result;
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
    const auto count = set->GetFontCount();
    std::wstring expectedPath;
    if (const auto result = localFilePath(face, expectedPath); FAILED(result))
        return {"read requested font file path", result, count};
    Discovery unreadable{nullptr, S_OK, count};
    for (UINT32 index = 0; index < count; ++index) {
        ComPtr<IDWriteFontFaceReference> installed;
        if (const auto result = set->GetFontFaceReference(index, &installed); FAILED(result)) {
            unreadable = {"read refreshed system face", result, count};
            continue;
        }
        if (installed->GetLocality() != DWRITE_LOCALITY_LOCAL ||
            installed->GetFontFaceIndex() != face.GetFontFaceIndex() ||
            installed->GetSimulations() != face.GetSimulations()) continue;
        std::wstring installedPath;
        const auto result = localFilePath(*installed.Get(), installedPath);
        if (result == E_NOINTERFACE) continue;
        if (FAILED(result)) {
            unreadable = {"read installed font file path", result, count};
            continue;
        }
        // References rebuilt from a local path can use different DirectWrite keys.
        std::error_code error;
        if (std::filesystem::equivalent(expectedPath, installedPath, error))
            return {nullptr, S_OK, count, TRUE};
        if (error)
            unreadable = {"compare local font file identities", HRESULT_FROM_WIN32(error.value()), count};
    }
    return unreadable;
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

int expectDiscovery(IDWriteFactory3& factory, const wchar_t* path, UINT32 faceIndex,
                    DWRITE_FONT_SIMULATIONS simulations, bool expected, const char* sample) {
    ComPtr<IDWriteFontFaceReference> face;
    const auto result = factory.CreateFontFaceReference(path, nullptr, faceIndex, simulations, &face);
    if (FAILED(result)) return directWriteUnavailable("construct test face reference", result);
    const auto discovery = discoverFace(factory, *face.Get());
    if (FAILED(discovery.result)) return directWriteUnavailable(discovery.operation, discovery.result);
    if (static_cast<bool>(discovery.exists) != expected) {
        std::cerr << "PR03 FAIL " << sample << (expected ? " missing from" : " found in")
                  << " refreshed DirectWrite set\n";
        return 1;
    }
    std::cout << "PR03 PASS " << sample << (expected ? " found in" : " absent from")
              << " refreshed DirectWrite set\n";
    return 0;
}

int testInstalledDiscovery(const wchar_t* unrelatedFile) {
    auto factory = isolatedFactory();
    if (!factory) return unavailable("cannot create DirectWrite factory");
    ComPtr<IDWriteFontSet> set;
    if (const auto result = factory->GetSystemFontSet(&set); FAILED(result))
        return directWriteUnavailable("get installed test faces", result);
    std::wstring selectedPath;
    UINT32 faceIndex = 0;
    DWRITE_FONT_SIMULATIONS simulations = DWRITE_FONT_SIMULATIONS_NONE;
    std::set<DWRITE_FONT_SIMULATIONS> seenSimulations;
    for (UINT32 index = 0; index < set->GetFontCount(); ++index) {
        ComPtr<IDWriteFontFaceReference> installed;
        if (const auto result = set->GetFontFaceReference(index, &installed); FAILED(result))
            return directWriteUnavailable("read installed test face", result);
        if (installed->GetLocality() != DWRITE_LOCALITY_LOCAL) continue;
        seenSimulations.insert(installed->GetSimulations());
        if (!selectedPath.empty()) continue;
        std::wstring path;
        std::error_code error;
        if (FAILED(localFilePath(*installed.Get(), path)) || !std::filesystem::is_regular_file(path, error))
            continue;
        selectedPath = std::move(path);
        faceIndex = installed->GetFontFaceIndex();
        simulations = installed->GetSimulations();
    }
    if (selectedPath.empty()) return unavailable("no readable local test face in DirectWrite set");
    if (const auto result = expectDiscovery(*factory.Get(), selectedPath.c_str(), faceIndex, simulations, true,
                                            "exact installed file and face"); result != 0) return result;
    if (const auto result = expectDiscovery(*factory.Get(), unrelatedFile, 0, DWRITE_FONT_SIMULATIONS_NONE, false,
                                            "unrelated font fixture"); result != 0) return result;
    if (const auto result = expectDiscovery(*factory.Get(), selectedPath.c_str(), std::numeric_limits<UINT32>::max(),
                                            simulations, false, "wrong face index"); result != 0) return result;
    for (const auto other : {DWRITE_FONT_SIMULATIONS_BOLD, DWRITE_FONT_SIMULATIONS_OBLIQUE,
                             static_cast<DWRITE_FONT_SIMULATIONS>(DWRITE_FONT_SIMULATIONS_BOLD |
                                                                  DWRITE_FONT_SIMULATIONS_OBLIQUE),
                             DWRITE_FONT_SIMULATIONS_NONE}) {
        if (!seenSimulations.contains(other))
            return expectDiscovery(*factory.Get(), selectedPath.c_str(), faceIndex, other, false, "wrong simulations");
    }
    std::cout << "PR03 no simulation combination absent from the local system set\n";
    return 0;
}

const char* unrefreshedSetState() {
    ComPtr<IDWriteFactory3> factory;
    ComPtr<IDWriteFontSet> set, matches;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory3),
                                   reinterpret_cast<IUnknown**>(factory.GetAddressOf()))) ||
        FAILED(factory->GetSystemFontSet(&set)))
        return "unavailable";
    const DWRITE_FONT_PROPERTY family{DWRITE_FONT_PROPERTY_ID_TYPOGRAPHIC_FAMILY_NAME, L"Ubuntu", L""};
    if (FAILED(set->GetMatchingFonts(&family, 1, &matches))) return "unavailable";
    return matches->GetFontCount() ? "has Ubuntu" : "lacks Ubuntu";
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
    if (argc == 3 && std::wstring_view(argv[1]) == L"--test-installed-discovery")
        return testInstalledDiscovery(argv[2]);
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

    // Record whether a shared set read without a refresh already has the font. This read uses the catalog's
    // shared factory type, so the state it reports can differ from a run without it. The catalog must list
    // the font either way.
    std::cout << "PR03 shared system set before the catalog query: " << unrefreshedSetState() << '\n';

    const auto catalog = isoduo::systemFontCatalog();
    if (!catalog || !*catalog.get()) {
        std::cerr << "PR03 FAIL catalog query\n";
        return 1;
    }
    isoduo::PresentationSettings settings;
    settings.fontFamily = u"Ubuntu";
    const auto& families = **catalog.get();
    const auto resolved = families.resolve(settings);
    const bool listed = families.contains(u"Ubuntu");
    if (!resolved || !test::primaryFamily(u"Ubuntu", listed, *resolved.get())) {
        std::cerr << "PR03 FAIL registered Ubuntu is " << (listed ? "listed" : "not listed") << " among "
                  << families.families().size() << " families and "
                  << (!resolved ? "resolution failed"
                      : (*resolved.get()).primary == u"Ubuntu" ? "resolved as primary" : "not resolved as primary")
                  << '\n';
        return 1;
    }
    std::cout << "PR03 PASS registered Ubuntu listed and resolved as primary\n";
}
