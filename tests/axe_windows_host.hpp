#pragma once
#include <windows.h>
#include <cstdlib>
#include <string_view>

inline DWORD axeLauncher(int argc, wchar_t** argv) {
    if (argc != 4 || std::wstring_view(argv[2]) != L"--axe-launcher") return 0;
    wchar_t* end = nullptr;
    const DWORD launcher = std::wcstoul(argv[3], &end, 10);
    return *end == L'\0' && launcher != ASFW_ANY ? launcher : 0;
}

inline void showAxeHost(HWND window, DWORD launcher) {
    ShowWindow(window, SW_SHOWNOACTIVATE);
    if (launcher) {
        const HWND foreground = GetForegroundWindow();
        DWORD owner = 0;
        if (foreground) GetWindowThreadProcessId(foreground, &owner);
        if (!foreground || owner == launcher) SetForegroundWindow(window);
    }
    UpdateWindow(window);
}

// The next isolated scan must be able to activate its own host. Return
// permission to the launcher before this foreground host goes away.
inline void returnAxeForeground(HWND window, DWORD launcher) {
    if (launcher && GetForegroundWindow() == window) AllowSetForegroundWindow(launcher);
}
