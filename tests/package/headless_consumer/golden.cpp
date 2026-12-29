#include <isoduo/appearance.hpp>
#include <isoduo/layout.hpp>
#include <isoduo/testing.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string_view>

int main(int argc, char** argv) {
    using namespace isoduo;
    if (argc != 5) return 2;
    const std::string_view mode = argv[1];
    const std::filesystem::path reference = argv[3];
    const std::filesystem::path output = argv[4];
    auto session = TestingSession::create();
    if (!session) return 2;
    auto& testing = **session.get();
    auto ui = testing.ui();
    if (!ui) return 2;
    auto& scene = **ui.get();
    auto settings = scene.presentation();
    settings.focusIndicator = FocusIndicatorMode::always;
    settings.motion = Motion::off;
    if (!scene.setPresentation(settings)) return 2;
    auto button = scene.addButton({.id = "save", .label = u"Save"});
    if (!button || (mode != "focus" && !button.get()->focus())) return 2;
    auto tree = layout::column({layout::component(*button.get())}, 0, mode == "shift" ? 17 : 16);
    const CpuSceneConfig config{.width = mode == "resize" ? 239 : 240, .height = 120,
                                .scale = 1, .font = argv[2]};
    if (mode == "candidate")
        return testing.writeCpuPngCandidate(tree, webAppearance(), config, output) ? 0 : 1;
    auto input = reference;
    if (mode == "missing" || mode == "corrupt") input = output / "reference.png";
    if (mode == "corrupt") {
        std::filesystem::create_directory(output);
        std::ofstream(input, std::ios::binary) << "invalid PNG";
    }
    const auto result = testing.compareCpuPng(tree, webAppearance(), config, input, output / "comparison");
    if (mode == "missing" && result.status == Status::notFound) return 0;
    if (mode == "corrupt" && result.status == Status::failed) return 0;
    if (mode == "same" && result && result.get()->matches && result.get()->differentPixels == 0 &&
        !std::filesystem::exists(output / "comparison")) return 0;
    if ((mode == "shift" || mode == "resize" || mode == "focus") && result && !result.get()->matches &&
        result.get()->dimensionsMatch == (mode != "resize") && result.get()->differentPixels > 0 &&
        std::filesystem::exists(output / "comparison/expected.png") &&
        std::filesystem::exists(output / "comparison/actual.png") &&
        std::filesystem::exists(output / "comparison/difference.png")) return 0;
    std::fprintf(stderr, "Unexpected CPU PNG comparison result in %s (status %d)\n",
                 argv[1], static_cast<int>(result.status));
    return 1;
}
