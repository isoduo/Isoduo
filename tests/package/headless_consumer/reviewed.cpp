#include <isoduo/appearance.hpp>
#include <isoduo/testing.hpp>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace isoduo;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

void check(bool condition, const char* expectation) {
    if (!condition) throw std::runtime_error(expectation);
}

template<class T> T requireValue(Query<T> query) {
    if (auto* value = query.get()) return std::move(*value);
    throw std::runtime_error("Query failed with status " + std::to_string(static_cast<int>(query.status)));
}

// Only the input page uses fixed metrics. CPU rendering uses the pinned scene font.
class PointerMeasure final : public TextMeasure {
    TextRun measureText(std::u16string_view text, int pixels) override {
        TextRun run;
        for (unsigned offset = 0; offset <= text.size(); ++offset)
            run.stops.emplace_back(offset, static_cast<float>(offset) * pixels / 2);
        run.width = run.stops.back().second;
        return run;
    }
    int measureLineHeight(int pixels) override { return pixels; }
};

enum class Scene { showcase, motion, settings };
enum class Language { english, chinese, mixed };

struct Row {
    std::string_view name;
    Scene scene;
    Language language;
    const Appearance& appearance;
    ThemeVariant theme;
    int width, height;
    float scale;
    std::chrono::milliseconds elapsed{};
};

constexpr int settingsWideWidth = 840, settingsWideHeight = 370;

const Row rows[] = {
    {"showcase-web-light", Scene::showcase, Language::english, webAppearance(), ThemeVariant::light(), 480, 220, 1},
    {"showcase-material-dark", Scene::showcase, Language::chinese, materialAppearance(), ThemeVariant::dark(), 600, 275, 1.25f},
    {"showcase-material-light-start", Scene::motion, Language::english, materialAppearance(), ThemeVariant::light(), 840, 210, 1.5f, 0ms},
    {"showcase-material-light-midpoint", Scene::motion, Language::english, materialAppearance(), ThemeVariant::light(), 840, 210, 1.5f, 75ms},
    {"showcase-material-light-end", Scene::motion, Language::english, materialAppearance(), ThemeVariant::light(), 840, 210, 1.5f, 150ms},
    {"settings-web-dark", Scene::settings, Language::mixed, webAppearance(), ThemeVariant::dark(), 600, 350, 1.25f},
    {"settings-web-high-contrast", Scene::settings, Language::chinese, webAppearance(), ThemeVariant::highContrast(), 390, 335, 2},
    {"settings-material-high-contrast-wide", Scene::settings, Language::mixed, materialAppearance(), ThemeVariant::highContrast(), settingsWideWidth, settingsWideHeight, 1.5f},
    {"settings-material-high-contrast-narrow", Scene::settings, Language::mixed, materialAppearance(), ThemeVariant::highContrast(), 340, 250, 1.5f},
};

void require(Result result, const char* operation) {
    if (!result) {
        std::cerr << operation << " (status " << static_cast<int>(result.status) << ")\n";
        throw std::runtime_error(operation);
    }
}

void useHighContrastPalette(Ui& ui, const Appearance& appearance) {
    const std::string name(requireValue(appearance.name()));
    const auto dark = ThemeVariant::dark();
    constexpr Color black{0, 0, 0}, white{255, 255, 255}, yellow{255, 255, 0};
    require(ui.setPaletteOverrides({
        {name, dark, "background", black}, {name, dark, "panel", black}, {name, dark, "surface", black},
        {name, dark, "text", white}, {name, dark, "muted", white}, {name, dark, "border", white},
        {name, dark, "outline", white}, {name, dark, "accent", yellow}, {name, dark, "on_accent", black},
        {name, dark, "selection", Color{0, 55, 105}}, {name, dark, "error", Color{255, 150, 165}},
    }), "set high-contrast fixture palette");
}

void render(const Row& row, std::string_view mode, const fs::path& references, const fs::path& output) {
    int volume = 20;
    std::function<void()> volumeChanged;
    // The model and pointer measurement outlive the session and its callbacks.
    PointerMeasure measure;
    auto session = requireValue(TestingSession::create());
    auto& ui = *requireValue(session->ui());
    auto presentation = ui.presentation();
    // The built-in appearances reserve the high-contrast variant. Exercise
    // both component layouts with an explicit high-contrast palette instead.
    const bool highContrast = row.theme == ThemeVariant::highContrast();
    presentation.variant = highContrast ? ThemeVariant::dark() : row.theme;
    presentation.focusIndicator = mode == "missing-indicator" ? FocusIndicatorMode::never : FocusIndicatorMode::always;
    presentation.motion = row.scene == Scene::motion ? Motion::automatic : Motion::off;
    require(ui.setPresentation(presentation), "set presentation");

    const auto& appearance = row.appearance;
    check(requireValue(appearance.supports(presentation.variant)), "appearance must support the requested theme");
    if (highContrast) useHighContrastPalette(ui, appearance);
    const auto font = references / (row.language == Language::english ? "RobotoMono-Regular.ttf" : "SourceHanSansTW-Regular.otf");
    CpuSceneConfig config{row.width, row.height, row.scale, font};
    layout::Node tree;
    if (row.scene == Scene::showcase) {
        const bool chinese = row.language == Language::chinese;
        auto title = requireValue(ui.addLabel({.id = "title", .value = chinese ? u"元件展示" : u"Component showcase"}));
        auto normal = requireValue(ui.addButton({.id = "normal", .label = chinese ? u"重設" : u"Reset"}));
        auto active = requireValue(ui.addButton({.id = "active", .label = chinese ? u"儲存" : u"Save"}));
        auto disabled = requireValue(ui.addButton({.id = "disabled", .label = chinese ? u"套用" : u"Apply", .enabled = false}));
        require(normal.bind([] { return Result{}; }), "bind Reset");
        require(active.bind([] { return Result{}; }), "bind Save");
        tree = layout::column({layout::component(title), layout::component(normal),
                               layout::component(active), layout::component(disabled)}, 8, 12);
        require(session->setPointerPage(appearance, measure, [tree] { return tree; },
                                        row.width, row.height, row.scale), "attach showcase pointer input");
        // The first move arranges the page so we can aim at the visible button.
        require(session->pointer(PointerEventKind::move, -1, -1).result, "arrange showcase");
        const auto save = requireValue(session->node({"active"}));
        check(save.bounds.has_value(), "Save must have visible bounds");
        const auto& bounds = *save.bounds;
        const int x = bounds.x + bounds.w / 2;
        const int y = bounds.y + bounds.h / 2;
        const auto move = session->pointer(PointerEventKind::move, x, y);
        check(move && move.hit == save.ref, "move to Save");
        // Headless input has no active native window to track mouse hover.
        require(ui.simulateHover(active), "hover over Save");
        if (chinese) {
            const auto press = session->pointer(PointerEventKind::press, x, y);
            check(press && press.hit == save.ref && press.captured, "press and hold Save");
        }
        check(requireValue(ui.hover()) == HoverTarget{"active"}, "Save must remain hovered");
    } else if (row.scene == Scene::motion) {
        auto title = requireValue(ui.addLabel({.id = "title", .value = u"Component showcase"}));
        auto slider = requireValue(ui.addSlider({.id = "volume", .label = u"Volume"}, {0, 100, 20}));
        require(slider.connectSource({[&] { return volume; }, [&](std::function<void()> notify) {
            volumeChanged = std::move(notify);
            return [&] { volumeChanged = {}; };
        }}), "connect volume source");
        require(slider.connectImmediate([&](const Change<SliderHandle>& change) {
            volume = change.value;
            if (volumeChanged) volumeChanged();
            return Result{};
        }), "connect volume write");
        require(slider.focus(), "focus slider");
        require(session->advanceTime(0ms), "start virtual clock");
        require(session->keyDown({.key = Key::right}), "step slider by keyboard");
        check(requireValue(ui.animating()), "slider should animate after the key press");
        require(session->advanceTime(row.elapsed), "advance virtual clock");
        check(requireValue(ui.animating()) == (row.elapsed < 150ms), "slider animation phase");
        if (mode == "displaced-text") require(title.setTextAlign(TextAlign::right), "displace title text");
        tree = layout::column({layout::component(title),
                               layout::component(slider)}, 10, 16);
    } else {
        const bool chinese = row.language == Language::chinese;
        auto title = requireValue(ui.addLabel({.id = "title", .value = chinese ? u"設定" : u"Settings 設定"}));
        auto name = requireValue(ui.addTextField({.id = "name", .label = chinese ? u"顯示名稱" : u"Name 名稱",
            .value = chinese ? u"這是一個很長的顯示名稱用來測試欄位溢出" : u"Isoduo 工作空間 Desktop profile with a long name"}));
        requireValue(ui.addLabel({.id = "caption", .value = chinese ? u"顯示名稱" : u"Name 名稱",
                                  .target = "name", .labelKind = LabelKind::name}));
        auto apply = requireValue(ui.addButton({.id = "apply", .label = chinese ? u"套用設定" : u"Apply 設定"}));
        auto help = requireValue(ui.addLabel({.id = "help", .value = chinese
            ? u"更新顯示名稱後請儲存設定。名稱會顯示在工作空間。"
            : u"儲存設定 to update the display name shown in the workspace."}));
        require(name.focus(), "focus display name");
        require(name.select(0, 4), "select display name text");
        require(name.setError(chinese ? u"請輸入有效的顯示名稱" : u"Invalid name 名稱錯誤"), "set name validation error");
        tree = layout::scroll(layout::column({layout::component(title), layout::component(name),
                                              layout::component(apply), layout::component(help)}, 10, 12));

        if (row.name == "settings-material-high-contrast-narrow") {
            const CpuSceneConfig wide{settingsWideWidth, settingsWideHeight, config.scale, config.font};
            if (mode == "candidate") {
                require(session->writeCpuPngCandidate(tree, appearance, wide, output / "before-resize"),
                        "render wide viewport before resizing");
            } else {
                const auto before = session->compareCpuPng(tree, appearance, wide,
                    references / "settings-material-high-contrast-wide.png", output / "before-resize");
                check(requireValue(before).matches, "wide viewport differs before resizing");
            }
        }
    }

    if (mode == "candidate") {
        require(session->writeCpuPngCandidate(tree, appearance, config, output / "rendered"), "render candidate");
        return;
    }

    const auto result = session->compareCpuPng(tree, appearance, config,
        references / (std::string(row.name) + ".png"), output / "comparison");
    if (!result)
        std::cerr << "PNG comparison status " << static_cast<int>(result.status) << '\n';
    const auto& comparison = requireValue(result);
    if (mode == "same") {
        check(comparison.matches && comparison.differentPixels == 0, "render differs from reviewed PNG");
        check(!fs::exists(output / "comparison"), "exact match unexpectedly wrote diagnostics");
    } else {
        check(comparison.dimensionsMatch && !comparison.matches && comparison.differentPixels > 0,
              "negative control must change pixels at the original dimensions");
        for (const auto* file : {"expected.png", "actual.png", "difference.png"})
            check(fs::is_regular_file(output / "comparison" / file), "missing comparison image");
    }
}
}

int main(int argc, char** argv) try {
    if (argc != 5) return 2;
    const std::string_view name = argv[1], mode = argv[2];
    const bool negative = mode == "missing-indicator" || mode == "displaced-text";
    if (mode != "same" && mode != "candidate" && !negative) return 2;
    for (const auto& row : rows) {
        if (row.name != name) continue;
        if (negative && row.scene != Scene::motion) return 2;
        if (!fs::create_directory(argv[4])) return 2;
        render(row, mode, argv[3], argv[4]);
        return 0;
    }
    std::cerr << "Unknown reviewed scene " << name << '\n';
    return 2;
} catch (const std::exception& error) {
    std::cerr << argv[1] << ": " << error.what() << '\n';
    return 1;
}
