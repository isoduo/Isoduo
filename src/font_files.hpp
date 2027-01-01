#pragma once
#include "isoduo/fonts.hpp"
#include <filesystem>
#include <string_view>
#include <vector>
#include <cstdint>

namespace isoduo::detail {
// Hosts preserve the exception until the UI boundary classifies it.
class FontCatalogAccess {
public:
    static const FontCatalog& system();
    static FontResolution resolve(const PresentationSettings& settings) { return system().resolveImpl(settings); }
};
struct FontAxis { std::uint32_t tag; float value; };
struct FontFile { std::filesystem::path path; unsigned faceIndex = 0; std::vector<FontAxis> axes; };
FontFile systemFontFile(std::u16string_view family);
// The family's own file for a bold and/or italic face; empty (path) when it has none, and the text backend
// then draws the look from the regular face. (false, false) is systemFontFile.
FontFile systemStyledFontFile(std::u16string_view family, bool bold, bool italic);
long systemFontCatalogError();
#ifdef _WIN32
// Decides between equally suitable faces, because the order of the system set can change between reads.
// Files in the Windows Fonts folder come first: an application package can remove its own copy.
bool fontFilePrecedes(const FontFile& a, const FontFile& b, const std::filesystem::path& fontsFolder);
#else
std::u16string_view systemEmojiFamily();
#endif
}
