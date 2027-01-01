#pragma once
#include <windows.h>
#include <cstdlib>
#include <iostream>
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
        wchar_t activation[2]{};
        const bool isolated = GetEnvironmentVariableW(L"ISODUO_AXE_ISOLATED_ACTIVATION", activation, 2) == 1 &&
                              activation[0] == L'1';
        const HWND foreground = GetForegroundWindow();
        DWORD owner = 0;
        if (foreground) GetWindowThreadProcessId(foreground, &owner);
        DWORD hostOwner = 0;
        if (!GetWindowThreadProcessId(window, &hostOwner) || hostOwner != GetCurrentProcessId() ||
            !IsWindowVisible(window) || IsIconic(window)) {
            std::cerr << "Activation skipped: host window is invalid\n";
        } else if (isolated || !foreground || owner == launcher) {
            // Request activation once. The driver independently checks the actual foreground window.
            const bool accepted = SetForegroundWindow(window) != FALSE;
            std::cerr << "Activation requested: " << (accepted ? "accepted" : "refused by Windows") << '\n';
        } else {
            std::cerr << "Activation skipped: other foreground owner on a shared desktop\n";
        }
    }
    UpdateWindow(window);
}

// The next isolated scan must be able to activate its own host. Return
// permission to the launcher before this foreground host goes away.
inline void returnAxeForeground(HWND window, DWORD launcher) {
    if (launcher && GetForegroundWindow() == window) AllowSetForegroundWindow(launcher);
}
