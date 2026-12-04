#include "../startup_report.hpp"
#include "../require_query.hpp"
#include "settings_demo.hpp"
#include "isoduo/desktop.hpp"
#include "about_desktop.hpp"
#include "settings_store.hpp"
#include "failure_diagnostic.hpp"
#include <fstream>
#include <filesystem>
#include <iostream>
#ifdef _WIN32
#include "close_controller.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#else
#include "linux_failure_prompt.hpp"
#include <cstdlib>
#include <pwd.h>
#include <unistd.h>
#endif
namespace {
#ifdef _WIN32
class WindowsPrompt : public settingsDemo::NativePrompt {
    HWND owner_;
    static std::wstring wide(std::u16string_view s) { return {s.begin(), s.end()}; }
public:
    explicit WindowsPrompt(void* owner) : owner_(static_cast<HWND>(owner)) {}
    bool retry(std::u16string_view reason) override {
        auto message = L"Rendering failed (" + wide(reason) + L"). Choose Retry to rebuild the renderer or Cancel to quit. If you have unsaved changes, you will be asked whether to save them.";
        return MessageBoxW(owner_, message.c_str(), L"Rendering Failed", MB_RETRYCANCEL | MB_ICONERROR) == IDRETRY;
    }
    settingsDemo::SaveChoice save(bool blank) override {
        auto message = blank ? L"The display name is blank. Save the other changes and keep the last confirmed name?" : L"Save changes?";
        int result = MessageBoxW(owner_, message, L"Save changes?", MB_YESNOCANCEL | MB_ICONWARNING);
        return result == IDYES ? settingsDemo::SaveChoice::save : result == IDNO ? settingsDemo::SaveChoice::discard : settingsDemo::SaveChoice::cancel;
    }
    void error(std::u16string_view message) override { auto text=wide(message); MessageBoxW(owner_, text.c_str(), L"Cannot Save", MB_OK | MB_ICONERROR); }
};
settingsDemo::Demo* pendingDemo = nullptr;
std::u16string pendingTitle, pendingMessage;
void CALLBACK showPendingNotice(HWND, UINT, UINT_PTR timer, DWORD) {
    KillTimer(nullptr, timer);
    auto* demo = pendingDemo; pendingDemo = nullptr;
    if (demo) demo->showLoadNotice(std::move(pendingTitle), std::move(pendingMessage));
}
#else
std::filesystem::path defaultDirectory() {
    if (auto config = std::getenv("XDG_CONFIG_HOME"); config && std::filesystem::path(config).is_absolute())
        return std::filesystem::path(config) / "Isoduo" / "SettingsDemo";
    std::filesystem::path home;
    if (auto value = std::getenv("HOME")) home = value;
    if (!home.is_absolute()) {
        if (auto account = ::getpwuid(::getuid())) home = account->pw_dir;
    }
    if (!home.is_absolute()) throw std::runtime_error("Cannot locate the user's configuration directory");
    return home / ".config" / "Isoduo" / "SettingsDemo";
}
#endif
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
#ifdef ISODUO_APPEARANCE_material
        const auto& appearance = isoduo::materialAppearance();
#else
        const auto& appearance = isoduo::webAppearance();
#endif
        auto name = example::requireValue(appearance.name());
        isoduo::DesktopConfig options;
        std::filesystem::path directory, diagnosticsOut;
#ifdef _WIN32
        constexpr std::wstring_view settingsFlag = L"--settings-dir", diagnosticsFlag = L"--diagnostics-out";
#else
        constexpr std::string_view settingsFlag = "--settings-dir", diagnosticsFlag = "--diagnostics-out";
#endif
#ifdef _WIN32
        bool smoke = false;
#endif
        for (int i = 1; i < argc; ++i) {
#ifdef _WIN32
            if (std::wstring_view(argv[i]) == L"--smoke") { smoke = true; continue; }
#endif
            std::basic_string_view flag(argv[i]);
            bool hasValue = i + 1 < argc;
#ifndef _WIN32
            hasValue = hasValue && argv[i + 1][0] && !std::string_view(argv[i + 1]).starts_with("--");
#endif
            if (hasValue && flag == settingsFlag && directory.empty()) directory = argv[i + 1];
            else if (hasValue && flag == diagnosticsFlag && diagnosticsOut.empty()) diagnosticsOut = argv[i + 1];
            else if (hasValue && std::filesystem::path(argv[i]) == "--render-backend") options.renderBackend = parseRenderBackend(argv[i+1]);
            else { std::cerr << "Usage: [--render-backend opengl|vulkan] [--settings-dir <directory>] [--diagnostics-out <file>]\n"; return 1; }
            ++i;
        }
#ifndef ISODUO_DEMO_DIAGNOSTICS
        if (!diagnosticsOut.empty()) { std::cerr << "--diagnostics-out needs a build with Isoduo::Diagnostics\n"; return 1; }
#endif
#ifdef _WIN32
        if (directory.empty()) {
            PWSTR raw=nullptr; if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData,0,nullptr,&raw))) throw std::runtime_error("Cannot locate Roaming AppData");
            directory=std::filesystem::path(raw)/L"Isoduo"/L"SettingsDemo"; CoTaskMemFree(raw);
        }
#else
        directory = directory.empty() ? defaultDirectory() : std::filesystem::absolute(directory);
#endif
        settingsDemo::SettingsStore store(directory);
        auto loaded=store.load();
        auto about=settingsDemo::desktopAboutInfo(appearance);
#ifdef ISODUO_DEMO_DIAGNOSTICS
        auto log = isoduo::Diagnostics::create();
        auto* diagnostics = log ? log.get()->get() : nullptr;
        if (!diagnostics) {
            std::cerr << "Cannot create diagnostics log\n";
            if (!diagnosticsOut.empty()) return 1;
        }
        about.diagnostics = diagnostics != nullptr;
#endif
        auto pathText = store.path().u16string();
        about.settingsPath = pathText;
        settingsDemo::Demo demo(std::move(about));
        if (loaded.document) demo.loadDocument(*loaded.document);
        demo.onSave([&store](const auto& document) { return store.save(document); },pathText);
#ifdef ISODUO_DEMO_DIAGNOSTICS
        if (diagnostics) options.onDiagnostic = [&](const isoduo::RenderDiagnostic& event) {
            if (!diagnostics->record(event)) std::cerr << "Cannot record diagnostic\n";
        };
        // Evidence runs (TD01) save the in-memory record; normal runs never write it.
        auto exportDiagnostics = [&] {
            if (diagnosticsOut.empty()) return;
            std::ofstream out(diagnosticsOut, std::ios::binary | std::ios::trunc);
            if (!out || !diagnostics->save(out)) std::cerr << "Cannot write diagnostics export\n";
        };
        auto recordFailure = [&](const isoduo::Desktop& desktop, const isoduo::RendererFailure& failure) {
            if (!diagnostics) return;
            if (!diagnostics->recordFailure(settingsDemo::failureDiagnostic(failure, desktop.capabilities().renderBackend)))
                std::cerr << "Cannot record renderer failure\n";
            exportDiagnostics();
        };
#endif
        options.title = u"Isoduo Settings Demo — " + std::u16string(name.begin(), name.end());
#ifdef _WIN32
        settingsDemo::CloseController closeController(demo);
        options.onCloseRequested = [&](isoduo::Desktop& desktop) {
            WindowsPrompt prompt(desktop.nativeWindow());
            return closeController.request(desktop, prompt);
        };
        options.onRendererFailed = [&](isoduo::Desktop& desktop, const isoduo::RendererFailure& failure) {
#ifdef ISODUO_DEMO_DIAGNOSTICS
            recordFailure(desktop, failure);
#endif
            WindowsPrompt prompt(desktop.nativeWindow());
            closeController.failure(desktop, failure, prompt);
        };
#else
        settingsDemo::LinuxFailurePrompt prompt(demo);
        options.onCloseRequested = [&](isoduo::Desktop& desktop) { return prompt.requestClose(desktop); };
        options.onRendererFailed = [&](isoduo::Desktop& desktop, const isoduo::RendererFailure& failure) {
#ifdef ISODUO_DEMO_DIAGNOSTICS
            recordFailure(desktop, failure);
#endif
            prompt.show(desktop, failure.message);
        };
#endif
#ifdef _WIN32
        if (smoke) options.onRendererFailed = [](auto& desktop, const auto&) { desktop.close(); };
#endif
        auto creation = isoduo::Desktop::create(demo.ui, appearance, [&] { return demo.page(); }, demo.scroll, options);
        if (!creation.desktop) {
            reportStartupFailure(creation.failure);
#ifdef _WIN32
            if (smoke && creation.failure &&
                (creation.failure->kind == isoduo::StartupFailureKind::renderBackendUnavailable ||
                 creation.failure->kind == isoduo::StartupFailureKind::contextVersion)) return 77;
#endif
            return 1;
        }
#ifndef _WIN32
        // Declared after creation, so it stops the prompt before the Desktop is destroyed on every exit path,
        // including an exception from run(): the prompt's worker must not post to a destroyed Desktop.
        struct StopPrompt {
            settingsDemo::LinuxFailurePrompt& prompt;
            ~StopPrompt() { prompt.stop(); }
        } stopPrompt{prompt};
#endif
        demo.onClose([&] { creation.desktop->close(); });
        demo.onDirtyChanged([&](bool dirty) { creation.desktop->setTitle((dirty ? u"*" : u"") + options.title); });
        if (loaded.kind == settingsDemo::LoadKind::corrupt || loaded.kind == settingsDemo::LoadKind::unreadable) {
            bool corrupt = loaded.kind == settingsDemo::LoadKind::corrupt;
            std::u16string title = corrupt ? u"Settings File Is Corrupt" : u"Cannot Read Settings File";
            auto message = u"Cannot read " + pathText + u" (" + loaded.reason + u"). Started with default settings.";
            if (corrupt)
                message += loaded.renamed ? u" The original file was renamed to settings.json.bad." : u" The original file could not be renamed and will be overwritten the next time you save.";
#ifdef _WIN32
            pendingDemo = &demo;
            pendingTitle = std::move(title);
            pendingMessage = std::move(message);
#else
            demo.showLoadNotice(std::move(title), std::move(message));
#endif
        }
#ifdef _WIN32
        UINT_PTR noticeTimer = pendingDemo ? SetTimer(nullptr, 0, 1, showPendingNotice) : 0;
#endif
        const auto& caps = creation.desktop->capabilities();
        demo.setRenderer(caps.version + u" — " + caps.renderer);
#ifdef _WIN32
        if (smoke) {
            // run() shows and updates the window before it dispatches posted work.
            if (!creation.desktop->post([&] { creation.desktop->close(); })) return 1;
        }
#endif
        auto result=creation.desktop->run();
#ifdef _WIN32
        if (noticeTimer) KillTimer(nullptr, noticeTimer);
        pendingDemo=nullptr;
#else
        prompt.stop();  // an answer must not reach the Desktop after it is destroyed
        if (result.failure) {
            std::cerr << "Renderer failed: " << settingsDemo::promptUtf8(result.failure->message) << '\n';
        }
#endif
#ifdef ISODUO_DEMO_DIAGNOSTICS
        exportDiagnostics();
#endif
        return result.status == isoduo::Status::ok ? 0 : 1;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
