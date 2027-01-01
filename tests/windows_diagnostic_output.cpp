#include "diagnostic_queue.hpp"
#include <windows.h>

#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

namespace {
constexpr std::wstring_view ready = L"DG03 observer ready \u2713";
constexpr std::wstring_view done = L"DG03 observer done \u2713";
constexpr std::wstring_view diagnostic = L"DG03 [177] dg03.capture disposable child\n";
constexpr DWORD captureTimeoutMs = 15000;
constexpr DWORD cleanupTimeoutMs = 2000;

int child(std::string_view mode) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (mode == "no-handshake") return 0;
    OutputDebugStringW(ready.data());
    OutputDebugStringW(L"DG03 unrelated output");
    if (mode == "product") {
        isoduo::detail::DiagnosticQueue queue({}, nullptr);
        isoduo::RenderDiagnostic event;
        event.backend = u"DG03";
        event.nativeCode = 177;
        event.code = "dg03.capture";
        event.nativeMessage = "disposable child";
        queue.push(std::move(event));
        queue.drain();
    } else if (mode == "duplicate") {
        OutputDebugStringW(diagnostic.data());
        OutputDebugStringW(diagnostic.data());
    } else if (mode == "leak") {
        OutputDebugStringW(diagnostic.data());
    }
    OutputDebugStringW(done.data());
    return 0;
}

struct ChildProcess {
    PROCESS_INFORMATION info{};

    ~ChildProcess() {
        if (!info.hProcess) return;
        if (WaitForSingleObject(info.hProcess, 0) != WAIT_OBJECT_0) {
            // Releasing the debug event lets Windows complete termination.
            // On failure, the debugger's default kill-on-exit remains in force.
            if (TerminateProcess(info.hProcess, 1)) DebugActiveProcessStop(info.dwProcessId);
            if (WaitForSingleObject(info.hProcess, cleanupTimeoutMs) != WAIT_OBJECT_0)
                std::fprintf(stderr, "DG03: child cleanup did not complete before deadline\n");
        }
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }
};

std::wstring_view readOutput(HANDLE process, const OUTPUT_DEBUG_STRING_INFO& message,
                             std::array<wchar_t, 128>& buffer, bool& readable) {
    const SIZE_T bytes = message.nDebugStringLength;
    if (!message.fUnicode || bytes == 0 || bytes > sizeof(buffer)) return {};
    const auto length = bytes / sizeof(wchar_t);
    SIZE_T read = 0;
    if (bytes % sizeof(wchar_t) != 0 ||
        !ReadProcessMemory(process, message.lpDebugStringData, buffer.data(), bytes, &read) ||
        read != bytes) {
        readable = false;
        return {};
    }
    return {buffer.data(), buffer[length - 1] == L'\0' ? length - 1 : length};
}

enum class Result { pass, wrongCount, unavailable, childFailed };

Result observe(std::string_view mode, unsigned expected) {
    std::array<wchar_t, 32768> executable{};
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(),
                                            static_cast<DWORD>(executable.size()));
    if (!length || length == executable.size()) return Result::unavailable;
    std::wstring command = L"\"" + std::wstring(executable.data(), length) + L"\" --child ";
    command.append(mode.begin(), mode.end());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    ChildProcess childProcess;
    if (!CreateProcessW(executable.data(), command.data(), nullptr, nullptr, FALSE,
                        DEBUG_ONLY_THIS_PROCESS, nullptr, nullptr, &startup, &childProcess.info)) {
        std::fprintf(stderr, "DG03: CreateProcessW failed (%lu)\n", GetLastError());
        return Result::unavailable;
    }

    unsigned readyCount = 0, doneCount = 0, count = 0;
    bool ordered = true, readable = true, initialBreakpoint = true;
    const auto deadline = GetTickCount64() + captureTimeoutMs;
    for (;;) {
        const auto now = GetTickCount64();
        if (now >= deadline) break;
        DEBUG_EVENT event{};
        if (!WaitForDebugEventEx(&event, static_cast<DWORD>(deadline - now))) {
            std::fprintf(stderr, "DG03: WaitForDebugEventEx failed (%lu)\n", GetLastError());
            return Result::unavailable;
        }
        DWORD continuation = DBG_CONTINUE;
        switch (event.dwDebugEventCode) {
        case CREATE_PROCESS_DEBUG_EVENT:
            if (event.u.CreateProcessInfo.hFile) CloseHandle(event.u.CreateProcessInfo.hFile);
            break;
        case LOAD_DLL_DEBUG_EVENT:
            if (event.u.LoadDll.hFile) CloseHandle(event.u.LoadDll.hFile);
            break;
        case EXCEPTION_DEBUG_EVENT:
            if (initialBreakpoint && event.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT)
                initialBreakpoint = false;
            else
                continuation = DBG_EXCEPTION_NOT_HANDLED;
            break;
        case OUTPUT_DEBUG_STRING_EVENT: {
            std::array<wchar_t, 128> buffer{};
            const auto output = readOutput(childProcess.info.hProcess, event.u.DebugString, buffer, readable);
            if (output == ready) {
                ordered &= doneCount == 0;
                ++readyCount;
            } else if (output == done) {
                ordered &= readyCount == 1;
                ++doneCount;
            } else if (output == diagnostic) {
                ordered &= readyCount == 1 && doneCount == 0;
                ++count;
            }
            break;
        }
        }
        if (!ContinueDebugEvent(event.dwProcessId, event.dwThreadId, continuation)) {
            std::fprintf(stderr, "DG03: ContinueDebugEvent failed (%lu)\n", GetLastError());
            return Result::unavailable;
        }
        if (event.dwDebugEventCode != EXIT_PROCESS_DEBUG_EVENT) continue;
        if (WaitForSingleObject(childProcess.info.hProcess, cleanupTimeoutMs) != WAIT_OBJECT_0)
            return Result::unavailable;
        if (event.u.ExitProcess.dwExitCode != 0) return Result::childFailed;
        std::printf("DG03 %.*s: ready=%u done=%u matching=%u expected=%u\n",
                    static_cast<int>(mode.size()), mode.data(), readyCount, doneCount, count, expected);
        if (!ordered || !readable || readyCount != 1 || doneCount != 1) return Result::unavailable;
        return count == expected ? Result::pass : Result::wrongCount;
    }
    std::fprintf(stderr, "DG03: debug capture deadline expired\n");
    return Result::unavailable;
}

int checkObserver() {
    struct Case {
        std::string_view mode;
        unsigned expectedCount;
        Result expectedResult;
    };
    constexpr Case cases[] = {
        {"missing", 1, Result::wrongCount},
        {"duplicate", 1, Result::wrongCount},
        {"leak", 0, Result::wrongCount},
        {"no-handshake", 0, Result::unavailable},
    };
    for (const auto& test : cases) {
        if (observe(test.mode, test.expectedCount) != test.expectedResult) {
            std::fprintf(stderr, "DG03: observer misclassified %.*s\n",
                         static_cast<int>(test.mode.size()), test.mode.data());
            return 1;
        }
    }
    return 0;
}
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--child") return child(argv[2]);
    if (argc != 2) return 2;
    const std::string_view argument = argv[1];
    if (argument == "--check-observer") return checkObserver();
    if (argument != "--expect-debug" && argument != "--expect-release") return 2;
    const auto result = observe("product", argument == "--expect-debug" ? 1u : 0u);
    switch (result) {
    case Result::pass: return 0;
    case Result::wrongCount: std::fprintf(stderr, "DG03: product diagnostic count mismatch\n"); return 1;
    case Result::unavailable: std::fprintf(stderr, "DG03: observer unavailable\n"); return 2;
    case Result::childFailed: std::fprintf(stderr, "DG03: diagnostic child failed\n"); return 1;
    }
    return 2;
}
