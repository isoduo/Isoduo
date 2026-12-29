#pragma once
#include <windows.h>
#include <cstdlib>
#include <string_view>

// The next isolated scan must be able to activate its own host. Return
// permission to the launcher before this foreground host goes away.
inline void returnAxeForeground(HWND window, int argc, wchar_t** argv) {
    if (argc != 4 || std::wstring_view(argv[2]) != L"--axe-launcher" || GetForegroundWindow() != window) return;
    const DWORD launcher = std::wcstoul(argv[3], nullptr, 10);
    if (launcher && launcher != ASFW_ANY) AllowSetForegroundWindow(launcher);
}
