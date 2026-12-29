#include "text.hpp"
#include "font_files.hpp"
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdio>
#endif

namespace isoduo::detail {
namespace {
void diagnostic(std::string_view code) {
#ifndef NDEBUG
#ifdef _WIN32
    std::wstring message(code.begin(), code.end());
    OutputDebugStringW(message.c_str());
    OutputDebugStringW(L"\n");
#else
    std::fprintf(stderr, "%.*s\n", static_cast<int>(code.size()), code.data());
#endif
#else
    (void)code;
#endif
}
}

Text::Text() : Text(systemFontFile, diagnostic) {
    setStyledLookup(systemStyledFontFile);
#ifndef _WIN32
    setFontResolution(FontCatalogAccess::resolve({}), systemEmojiFamily());
#endif
}
}
