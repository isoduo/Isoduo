#pragma once

#include <optional>

#ifdef _WIN32
#include <string>
#include <windows.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#endif

namespace isoduo::test {
#ifdef _WIN32
using ProcessChar = wchar_t;

inline std::optional<unsigned> subprocessExitCode(const ProcessChar* executable, ProcessChar* mode) {
    std::wstring command = L"\"" + std::wstring(executable) + L"\" \"" + mode + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &startup, &process))
        return std::nullopt;
    CloseHandle(process.hThread);
    DWORD exitCode = 0;
    const bool exited = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                        GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    if (!exited) return std::nullopt;
    return exitCode;
}
#else
using ProcessChar = char;

inline std::optional<unsigned> subprocessExitCode(ProcessChar* executable, ProcessChar* mode) {
    char* arguments[] = {executable, mode, nullptr};
    pid_t child;
    if (posix_spawn(&child, executable, nullptr, nullptr, arguments, environ) != 0)
        return std::nullopt;
    int status;
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited == -1 && errno == EINTR);
    if (waited != child || !WIFEXITED(status)) return std::nullopt;
    return static_cast<unsigned>(WEXITSTATUS(status));
}
#endif
}
