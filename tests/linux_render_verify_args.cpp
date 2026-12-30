#include <gtest/gtest.h>
#include "linux_render_verify_args.hpp"
#include "check.hpp"
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

using namespace isoduo;
using namespace isoduo::detail;

namespace {
LinuxRenderVerifyArgs parse(std::initializer_list<const char*> arguments) {
    const std::vector<const char*> values(arguments);
    return parseLinuxRenderVerifyArgs(static_cast<int>(values.size()), values.data());
}

bool rejected(std::initializer_list<const char*> arguments) {
    try {
        parse(arguments);
    } catch (const std::runtime_error& error) {
        return error.what() == linuxRenderVerifyUsage;
    }
    return false;
}

void recoverySelectsVulkanWithFlag() {
    const auto parsed = parse({"isoduo_linux_render_verify", "wayland", "recovery", "--vulkan"});
    test::check(parsed.backend == DesktopBackendKind::wayland, "Select the Wayland backend");
    test::check(parsed.mode == "recovery", "Select recovery mode");
    test::check(parsed.renderBackend == RenderBackendKind::vulkan, "recovery --vulkan selects Vulkan without an evidence folder");
    test::check(!parsed.evidence, "recovery needs no evidence folder");
}

void recoveryWithoutFlagSelectsOpenGL() {
    const auto parsed = parse({"isoduo_linux_render_verify", "x11", "recovery"});
    test::check(parsed.backend == DesktopBackendKind::x11, "Select the X11 backend");
    test::check(parsed.renderBackend == RenderBackendKind::openGL, "recovery without the flag uses the OpenGL default");
}

void recoveryWithEvidenceSelectsVulkan() {
    const auto parsed = parse({"isoduo_linux_render_verify", "wayland", "recovery", "evidence", "--vulkan"});
    test::check(parsed.renderBackend == RenderBackendKind::vulkan, "recovery with an evidence folder still selects Vulkan");
    test::check(parsed.evidence && *parsed.evidence == "evidence", "Keep the tolerated evidence folder");
}

void evidenceModesSelectVulkan() {
    for (const auto* mode : {"draw-list", "compare", "presentation-matrix"}) {
        const auto flagged = parse({"isoduo_linux_render_verify", "x11", mode, "evidence", "--vulkan"});
        test::check(flagged.renderBackend == RenderBackendKind::vulkan, "Evidence modes select Vulkan with the flag");
        test::check(flagged.evidence && *flagged.evidence == "evidence", "Evidence modes keep their evidence folder");
        const auto bare = parse({"isoduo_linux_render_verify", "x11", mode, "evidence", "vulkan"});
        test::check(bare.renderBackend == RenderBackendKind::vulkan, "The bare vulkan word keeps working for evidence modes");
        const auto unflagged = parse({"isoduo_linux_render_verify", "x11", mode, "evidence"});
        test::check(unflagged.renderBackend == RenderBackendKind::openGL, "Evidence modes default to OpenGL");
    }
}

void folderlessModesSelectVulkan() {
    for (const auto* mode : {"diagnostics", "no-receiver"}) {
        const auto parsed = parse({"isoduo_linux_render_verify", "wayland", mode, "--vulkan"});
        test::check(parsed.renderBackend == RenderBackendKind::vulkan, "Folderless modes select Vulkan without an evidence folder");
        test::check(!parsed.evidence, "Folderless modes report no evidence folder");
    }
}

void flagIsNotAnEvidenceFolder() {
    test::check(rejected({"isoduo_linux_render_verify", "wayland", "draw-list", "--vulkan"}),
                "draw-list --vulkan without a folder is a usage error, not a folder named --vulkan");
    test::check(rejected({"isoduo_linux_render_verify", "wayland", "recovery", "--vulkan", "--vulkan"}),
                "A doubled flag is a usage error");
}

void invalidArgumentsAreRejected() {
    test::check(rejected({"isoduo_linux_render_verify"}), "Missing backend and mode is a usage error");
    test::check(rejected({"isoduo_linux_render_verify", "wayland"}), "Missing mode is a usage error");
    test::check(rejected({"isoduo_linux_render_verify", "bogus", "recovery", "--vulkan"}), "An unknown backend is a usage error");
    test::check(rejected({"isoduo_linux_render_verify", "wayland", "bogus-mode", "evidence"}), "An unknown mode is a usage error");
    test::check(rejected({"isoduo_linux_render_verify", "wayland", "compare"}), "compare without an evidence folder is a usage error");
    test::check(rejected({"isoduo_linux_render_verify", "wayland", "compare", "evidence", "--vulkan", "extra"}),
                "Extra arguments are a usage error");
}

void usageListsRecovery() {
    test::check(linuxRenderVerifyUsage.find("recovery") != std::string_view::npos, "The usage text lists the recovery mode");
}
}

// Legacy case: recovery --vulkan selects Vulkan
TEST(LinuxRenderVerifyArgs, recoverySelectsVulkanWithFlag) {
    recoverySelectsVulkanWithFlag();
}

// Legacy case: recovery without the flag defaults to OpenGL
TEST(LinuxRenderVerifyArgs, recoveryWithoutFlagSelectsOpenGL) {
    recoveryWithoutFlagSelectsOpenGL();
}

// Legacy case: recovery with an evidence folder selects Vulkan
TEST(LinuxRenderVerifyArgs, recoveryWithEvidenceSelectsVulkan) {
    recoveryWithEvidenceSelectsVulkan();
}

// Legacy case: Evidence modes select Vulkan
TEST(LinuxRenderVerifyArgs, evidenceModesSelectVulkan) {
    evidenceModesSelectVulkan();
}

// Legacy case: Folderless modes select Vulkan
TEST(LinuxRenderVerifyArgs, folderlessModesSelectVulkan) {
    folderlessModesSelectVulkan();
}

// Legacy case: The flag is not an evidence folder
TEST(LinuxRenderVerifyArgs, flagIsNotAnEvidenceFolder) {
    flagIsNotAnEvidenceFolder();
}

// Legacy case: Invalid arguments are rejected
TEST(LinuxRenderVerifyArgs, invalidArgumentsAreRejected) {
    invalidArgumentsAreRejected();
}

// Legacy case: The usage text lists recovery
TEST(LinuxRenderVerifyArgs, usageListsRecovery) {
    usageListsRecovery();
}
