#include "../require_query.hpp"
#include "../startup_report.hpp"
// Launches the V01 edit form. The appearance is chosen at link time (web or material);
// the form, its data and behavior are the same source for both executables.
#include "edit_form.hpp"
#include "isoduo/desktop.hpp"
#include <iostream>

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        auto resolveFont = [](std::u16string_view family) {
            isoduo::PresentationSettings settings; settings.fontFamily = family;
            return example::requireValue(example::requireValue(isoduo::systemFontCatalog())->resolve(settings));
        };
#ifdef _WIN32
        editForm::Form form(editForm::defaultIds(), true, resolveFont);
#else
        editForm::Form form(editForm::defaultIds(), true, resolveFont, example::requireValue(isoduo::systemFontCatalog())->families());
#endif
#ifdef ISODUO_APPEARANCE_material
        const auto& appearance = isoduo::materialAppearance();
#else
        const auto& appearance = isoduo::webAppearance();
#endif
        auto name = example::requireValue(appearance.name());
        isoduo::DesktopConfig options;
        if (argc == 3 && std::filesystem::path(argv[1]) == "--render-backend")
            options.renderBackend = parseRenderBackend(argv[2]);
        else if (argc != 1) throw std::invalid_argument("Usage: [--render-backend opengl|vulkan]");
        options.title = u"Isoduo Edit Form — " + std::u16string(name.begin(), name.end());
        auto creation = isoduo::Desktop::create(form.ui, appearance, [&] { return form.page(); }, form.scroll, options);
        if (!creation.desktop) { reportStartupFailure(creation.failure); return 1; }
        return creation.desktop->run().status == isoduo::Status::ok ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "Isoduo: " << e.what() << '\n';
        return 1;
    }
}
