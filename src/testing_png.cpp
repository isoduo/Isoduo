#include <isoduo/testing.hpp>
#include "desktop_paint.hpp"
#include "font_files.hpp"
#include "lodepng.h"
#include "public_operation.hpp"
#include <array>
#include <fstream>

namespace isoduo {
namespace {
constexpr int maxDimension = 4096;
constexpr std::size_t maxEncodedBytes = 128 * 1024 * 1024;

Query<detail::Image> renderScene(Ui& ui, const layout::Node& root,
                                 const Appearance& appearance, const CpuSceneConfig& config) {
    auto& state = detail::access(ui);
    if (state.drawing()) return {Status::busy, {}, {}};
    if (config.width <= 0 || config.height <= 0 ||
        config.width > maxDimension || config.height > maxDimension ||
        !(config.scale >= 0.25f && config.scale <= 8.f) || config.font.empty()) {
        auto rejected = state.rejectUsage("TestingSession CPU scene", u"Invalid CPU scene dimensions, scale or font");
        return {rejected.status, std::move(rejected.message), {}};
    }
    std::error_code error;
    const bool regularFont = std::filesystem::is_regular_file(config.font, error);
    if (error && error != std::errc::no_such_file_or_directory)
        return {Status::failed, u"CPU scene font could not be checked", {}};
    if (!regularFont)
        return {Status::notFound, u"CPU scene font is unavailable", {}};

    const std::u16string family = u"Reference";
    bool fontFailed = false;
    detail::Text text([&](std::u16string_view) {
        return detail::FontFile{config.font, 0, {}};
    }, [&](const RenderDiagnostic& diagnostic) {
        if (diagnostic.code == "font.file_unreadable" || diagnostic.code == "text.glyph_missing")
            fontFailed = true;
    });
    text.setFontResolution({family, family, true, {}}, {});
    if (!text.hasFont())
        return {Status::failed, u"CPU scene font could not be loaded", {}};
    detail::ShapedMeasure measure(text);
    ScrollState scroll;
    auto frame = arrange(root, ui, appearance, measure, config.width, config.height, config.scale, scroll);
    if (!frame.result) return {frame.result.status, std::move(frame.result.message), {}};
    detail::RecordingCanvas canvas(config.width, config.height, state.effectivePalette(appearance).background);
    detail::paintDesktop(canvas, frame, config.scale, true, ui, appearance, text, measure);
    auto image = detail::renderCpu(canvas.list, config.width, config.height);
    if (fontFailed) return {Status::failed, u"CPU scene font is unreadable or lacks required glyphs", {}};
    if (ui.stopReason()) return {Status::failed, u"UI stopped during CPU rendering", {}};
    return {Status::ok, {}, std::move(image)};
}

Query<detail::Image> readPng(const std::filesystem::path& path) {
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);
    if (error == std::errc::no_such_file_or_directory)
        return {Status::notFound, u"Reference PNG is missing", {}};
    if (error) return {Status::failed, u"Reference PNG could not be checked", {}};
    if (bytes > maxEncodedBytes) return {Status::failed, u"Reference PNG is too large", {}};
    std::ifstream input(path, std::ios::binary);
    std::vector<unsigned char> encoded(static_cast<std::size_t>(bytes));
    if (!input.read(reinterpret_cast<char*>(encoded.data()), static_cast<std::streamsize>(bytes)))
        return {Status::failed, u"Reference PNG could not be read", {}};

    lodepng::State state;
    state.decoder.read_text_chunks = 0;
    state.decoder.zlibsettings.max_output_size = 9 * std::size_t(maxDimension) * maxDimension;
    state.info_raw.colortype = LCT_RGBA;
    state.info_raw.bitdepth = 8;
    unsigned width = 0, height = 0;
    std::vector<unsigned char> pixels;
    if (lodepng_inspect(&width, &height, &state, encoded.data(), encoded.size()) ||
        width > maxDimension || height > maxDimension ||
        lodepng::decode(pixels, width, height, state, encoded))
        return {Status::failed, u"Reference PNG is corrupt, unsupported or too large", {}};
    return {Status::ok, {}, detail::Image{static_cast<int>(width), static_cast<int>(height), std::move(pixels)}};
}

bool writePng(const std::filesystem::path& path, const detail::Image& image) {
    std::vector<unsigned char> encoded;
    if (lodepng::encode(encoded, image.pixels, image.width, image.height)) return false;
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
    output.close();
    return bool(output);
}

std::array<unsigned char, 4> pixel(const detail::Image& image, int x, int y) {
    if (x >= image.width || y >= image.height) return {};
    const auto offset = 4 * (static_cast<std::size_t>(y) * image.width + x);
    return {image.pixels[offset], image.pixels[offset + 1], image.pixels[offset + 2], image.pixels[offset + 3]};
}

std::pair<detail::Image, std::size_t> difference(const detail::Image& expected, const detail::Image& actual) {
    const int width = std::max(expected.width, actual.width);
    const int height = std::max(expected.height, actual.height);
    detail::Image image{width, height, std::vector<unsigned char>(4 * std::size_t(width) * height)};
    std::size_t changed = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool inExpected = x < expected.width && y < expected.height;
            const bool inActual = x < actual.width && y < actual.height;
            const bool differs = inExpected != inActual || pixel(expected, x, y) != pixel(actual, x, y);
            const auto offset = 4 * (static_cast<std::size_t>(y) * width + x);
            if (differs) {
                ++changed;
                image.pixels[offset] = 255;
                image.pixels[offset + 2] = 255;
            }
            image.pixels[offset + 3] = 255;
        }
    }
    return {std::move(image), changed};
}
}

Query<CpuPngComparison> TestingSession::compareCpuPng(
    const layout::Node& root, const Appearance& appearance, const CpuSceneConfig& config,
    const std::filesystem::path& reference, const std::filesystem::path& differences) const noexcept {
    auto environment = ui();
    if (!environment) return {environment.status, std::move(environment.message), {}};
    auto& ownerUi = **environment.get();
    return detail::publicOperation(&detail::access(ownerUi), [&]() -> Query<CpuPngComparison> {
        auto expected = readPng(reference);
        if (!expected) return {expected.status, std::move(expected.message), {}};
        auto actual = renderScene(ownerUi, root, appearance, config);
        if (!actual) return {actual.status, std::move(actual.message), {}};
        const auto& before = *expected.get();
        const auto& after = *actual.get();
        const bool sameDimensions = before.width == after.width && before.height == after.height;
        if (sameDimensions && before.pixels == after.pixels)
            return {Status::ok, {}, CpuPngComparison{true, true, 0}};
        const auto [diff, changed] = difference(before, after);
        std::error_code error;
        if (!std::filesystem::create_directory(differences, error) ||
            !writePng(differences / "expected.png", before) ||
            !writePng(differences / "actual.png", after) ||
            !writePng(differences / "difference.png", diff))
            return {Status::failed, u"Could not write CPU PNG difference images", {}};
        return {Status::ok, {}, CpuPngComparison{false, sameDimensions, changed}};
    });
}

Result TestingSession::writeCpuPngCandidate(
    const layout::Node& root, const Appearance& appearance, const CpuSceneConfig& config,
    const std::filesystem::path& destination) const noexcept {
    auto environment = ui();
    if (!environment) return {environment.status, std::move(environment.message)};
    auto& ownerUi = **environment.get();
    return detail::publicOperation(&detail::access(ownerUi), [&]() -> Result {
        auto image = renderScene(ownerUi, root, appearance, config);
        if (!image) return {image.status, std::move(image.message)};
        std::error_code error;
        if (!std::filesystem::create_directory(destination, error) || !writePng(destination / "candidate.png", *image.get()))
            return {Status::failed, u"Could not write CPU PNG candidate"};
        return {};
    });
}
}
