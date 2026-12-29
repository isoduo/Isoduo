#include <windows.h>
#include <iostream>
#include <sstream>

namespace {
HWND host = reinterpret_cast<HWND>(1);
HWND foreground = reinterpret_cast<HWND>(2);
DWORD foregroundOwner = 30;
DWORD hostOwner = 10;
bool visible = true;
bool minimized = false;
int requests = 0;
int showMode = 0;
BOOL showWindow(HWND, int mode) { showMode = mode; return FALSE; }
HWND foregroundWindow() { return foreground; }
DWORD windowOwner(HWND window, DWORD* owner) {
    *owner = window == host ? hostOwner : foregroundOwner;
    return *owner;
}
DWORD currentProcess() { return 10; }
BOOL windowVisible(HWND) { return visible; }
BOOL windowMinimized(HWND) { return minimized; }
BOOL requestForeground(HWND window) {
    if (window == host) ++requests;
    return FALSE;
}
BOOL updateWindow(HWND) { return TRUE; }
}

#define ShowWindow showWindow
#define GetForegroundWindow foregroundWindow
#define GetWindowThreadProcessId windowOwner
#define GetCurrentProcessId currentProcess
#define IsWindowVisible windowVisible
#define IsIconic windowMinimized
#define SetForegroundWindow requestForeground
#define UpdateWindow updateWindow
#include "axe_windows_host.hpp"

int main() {
    SetEnvironmentVariableW(L"ISODUO_AXE_ISOLATED_ACTIVATION", nullptr);
    showAxeHost(host, 0);
    showAxeHost(host, 20);
    if (requests != 0 || showMode != SW_SHOWNOACTIVATE) return 1;

    if (!SetEnvironmentVariableW(L"ISODUO_AXE_ISOLATED_ACTIVATION", L"1")) return 1;
    showAxeHost(host, 0);
    if (requests != 0) return 1;
    std::ostringstream diagnostic;
    auto* previous = std::cerr.rdbuf(diagnostic.rdbuf());
    showAxeHost(host, 20);
    std::cerr.rdbuf(previous);
    if (requests != 1 || foreground == host ||
        diagnostic.str().find("Activation requested: refused by Windows") == std::string::npos) {
        std::cerr << "An isolated host must make one normal request with another foreground owner, "
                     "even when Windows denies it\n";
        return 1;
    }

    hostOwner = 30;
    showAxeHost(host, 20);
    hostOwner = 10;
    minimized = true;
    showAxeHost(host, 20);
    minimized = false;
    visible = false;
    showAxeHost(host, 20);
    if (requests != 1) return 1;

    if (!SetEnvironmentVariableW(L"ISODUO_AXE_ISOLATED_ACTIVATION", nullptr)) return 1;
    visible = true;
    foregroundOwner = 20;
    showAxeHost(host, 20);
    return requests == 2 ? 0 : 1;
}
