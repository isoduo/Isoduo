#pragma once
#include "isoduo/desktop.hpp"
#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace isoduo::detail {
// Argument parsing for isoduo_linux_render_verify, kept desktop-free so the
// <wayland|x11> <mode> [evidence] [--vulkan] forms can be tested without a
// native session. The trailing --vulkan flag (or the bare vulkan word kept
// for compatibility) is recognized with or without an evidence folder;
// recovery, diagnostics and no-receiver do not need one, but tolerate it.
inline constexpr std::string_view linuxRenderVerifyUsage =
    "Usage: isoduo_linux_render_verify <wayland|x11> "
    "<draw-list|compare|presentation-matrix|diagnostics|no-receiver|recovery> [evidence] [--vulkan]";

struct LinuxRenderVerifyArgs {
    DesktopBackendKind backend = DesktopBackendKind::wayland;
    std::string_view mode;
    RenderBackendKind renderBackend = RenderBackendKind::openGL;
    std::optional<std::string_view> evidence;
};

[[noreturn]] inline void throwLinuxRenderVerifyUsageError() {
    throw std::runtime_error(std::string(linuxRenderVerifyUsage));
}

inline LinuxRenderVerifyArgs parseLinuxRenderVerifyArgs(int argc, const char* const* argv) {
    if (argc < 3 || !argv) throwLinuxRenderVerifyUsageError();
    int argumentCount = argc;
    bool vulkan = false;
    const std::string_view last = argv[argc - 1];
    if (argc > 3 && (last == "--vulkan" || last == "vulkan")) {
        vulkan = true;
        --argumentCount;
    }
    if (argumentCount != 3 && argumentCount != 4) throwLinuxRenderVerifyUsageError();
    LinuxRenderVerifyArgs parsed;
    const std::string_view backend = argv[1];
    if (backend == "wayland") parsed.backend = DesktopBackendKind::wayland;
    else if (backend == "x11") parsed.backend = DesktopBackendKind::x11;
    else throwLinuxRenderVerifyUsageError();
    parsed.mode = argv[2];
    constexpr std::array modes{"draw-list", "compare", "presentation-matrix", "diagnostics", "no-receiver", "recovery"};
    bool knownMode = false;
    bool needsEvidence = false;
    for (const auto mode : modes) {
        if (parsed.mode == mode) {
            knownMode = true;
            needsEvidence = mode == "draw-list" || mode == "compare" || mode == "presentation-matrix";
            break;
        }
    }
    if (!knownMode) throwLinuxRenderVerifyUsageError();
    if (argumentCount == 4) {
        const std::string_view evidence = argv[3];
        if (evidence == "--vulkan" || evidence == "vulkan") throwLinuxRenderVerifyUsageError();
        parsed.evidence = evidence;
    }
    if (needsEvidence && !parsed.evidence) throwLinuxRenderVerifyUsageError();
    if (vulkan) parsed.renderBackend = RenderBackendKind::vulkan;
    return parsed;
}
}
