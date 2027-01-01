#include <gtest/gtest.h>
// The keysym translation the X11 and Wayland windows share (#323): which key a symbol is, and which presses reach the
// framework at all. Needs no display.
#include "check.hpp"
#include "linux_window.hpp"
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace isoduo;
using detail::linuxKey;
using detail::linuxKeyDownAllowed;
using test::check;

namespace {
void symbolsMapToKeys() {
    const struct { unsigned symbol; Key key; } table[] = {
        {XKB_KEY_Tab, Key::tab},           {XKB_KEY_ISO_Left_Tab, Key::tab},
        {XKB_KEY_Return, Key::enter},      {XKB_KEY_KP_Enter, Key::enter},
        {XKB_KEY_space, Key::space},       {XKB_KEY_Escape, Key::escape},
        {XKB_KEY_Left, Key::left},         {XKB_KEY_KP_Left, Key::left},
        {XKB_KEY_Right, Key::right},       {XKB_KEY_KP_Right, Key::right},
        {XKB_KEY_Up, Key::up},             {XKB_KEY_KP_Up, Key::up},
        {XKB_KEY_Down, Key::down},         {XKB_KEY_KP_Down, Key::down},
        {XKB_KEY_Home, Key::home},         {XKB_KEY_KP_Home, Key::home},
        {XKB_KEY_End, Key::end},           {XKB_KEY_KP_End, Key::end},
        {XKB_KEY_BackSpace, Key::backspace},
        {XKB_KEY_Delete, Key::del},        {XKB_KEY_KP_Delete, Key::del},
        {XKB_KEY_Page_Up, Key::pageUp},    {XKB_KEY_KP_Page_Up, Key::pageUp},
        {XKB_KEY_Page_Down, Key::pageDown}, {XKB_KEY_KP_Page_Down, Key::pageDown},
        {XKB_KEY_Menu, Key::menu},         {XKB_KEY_F10, Key::f10},
        {XKB_KEY_Alt_L, Key::alt},         {XKB_KEY_Alt_R, Key::alt},
        {XKB_KEY_F1, Key::other},
    };
    for (const auto& [symbol, key] : table) check(linuxKey(symbol, false, false).key == key, "The symbol names its key");
}

void lettersAndModifiersAreCarried() {
    const auto lower = linuxKey(XKB_KEY_a, false, true), upper = linuxKey(XKB_KEY_Z, true, false);
    check(lower.key == Key::other && lower.letter == u'A' && lower.ctrl && !lower.shift, "Ctrl+A names its letter");
    check(upper.letter == u'Z' && upper.shift && !upper.ctrl && !upper.repeat, "A shifted letter is the same letter");
    check(linuxKey(XKB_KEY_1, false, true).letter == 0, "A digit is no letter");
}

void modifierAndAltPressesAreFiltered() {
    for (unsigned symbol : {XKB_KEY_Control_L, XKB_KEY_Control_R, XKB_KEY_Shift_L, XKB_KEY_Shift_R, XKB_KEY_Super_L,
                            XKB_KEY_Super_R, XKB_KEY_ISO_Level3_Shift})
        check(!linuxKeyDownAllowed(symbol, false), "A modifier on its own is not a key press");
    check(linuxKeyDownAllowed(XKB_KEY_Alt_L, true) && linuxKeyDownAllowed(XKB_KEY_Alt_R, false),
          "Alt itself is, for the menu");
    check(linuxKeyDownAllowed(XKB_KEY_a, false) && !linuxKeyDownAllowed(XKB_KEY_a, true),
          "A chord with Alt is left to the system");
}
}

// Legacy case: symbols_map_to_keys
TEST(LinuxKeys, symbolsMapToKeys) {
    symbolsMapToKeys();
}

// Legacy case: letters_and_modifiers_are_carried
TEST(LinuxKeys, lettersAndModifiersAreCarried) {
    lettersAndModifiersAreCarried();
}

// Legacy case: modifier_and_alt_presses_are_filtered
TEST(LinuxKeys, modifierAndAltPressesAreFiltered) {
    modifierAndAltPressesAreFiltered();
}
