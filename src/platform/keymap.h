// Key translation shared by the platforms: Mac virtual key codes, key names and characters -> Windows
// virtual keys with PC/AT (set 1) scan codes.
#pragma once
#include "common/types.h"

namespace keymap {
struct Key { u8 vk = 0, scan = 0; bool extended = false; explicit operator bool() const { return vk != 0; } };

// base = the character the key produces without modifiers in the current layout (0 if unknown). Letters
// follow the layout as they do in Windows (AZERTY 'A' is VK_A); digits and punctuation follow the position.
Key fromMac(u16 macKeyCode, char32_t base);
// "Enter", "F5", "PgUp", "Del", "A", "7", "+" ... case-insensitive.
Key fromName(std::string_view name);
// Key and modifiers that type a cp1252 character on a US keyboard; vk 0 when there is none.
struct Typed { Key key; bool shift = false, ctrl = false; };
Typed forChar(u8 ch);
// Character code WM_CHAR carries for Ctrl+<key>, 0 if none.
u8 controlChar(u8 vk);
}  // namespace keymap
