#pragma once
#include "isoduo/appearance.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace isoduo::detail {
// The text field the native input method works for.
struct ImeState {
    std::uint64_t target; // a new number each time the input method has to start over
    Rect caret; // client pixels
    std::u16string_view text; // borrowed for updateIme
    unsigned anchor, cursor; // UTF-16 offsets in committed text
    bool multiline;
};

// What the native input method asks of the target it was given.
struct ImeEdit {
    std::uint64_t target = 0;
    std::u16string preedit{}, commit{};
    unsigned cursor = 0; // UTF-16 in preedit
    unsigned deleteBefore = 0, deleteAfter = 0; // UTF-8 bytes outside selection
    bool replacePreedit = false;
};
}
