// The characters of the current Mac keyboard layout. Kept apart from the rest of the project because the
// system headers define Point, Rect and ResType themselves. Call on the AppKit main thread.
#pragma once
#include <cstdint>

namespace keylayout {
enum Mods { kPlain = 0, kShift = 1, kOption = 2, kShiftOption = 3 };
struct KeyChars {
    uint16_t ch[4] = {};     // UTF-16, by Mods; 0 = nothing. For dead keys the accent itself
    bool dead[4] = {};
};
// Fills one entry per Mac virtual key code; false when the layout has no Unicode data.
bool read(KeyChars out[128]);
}  // namespace keylayout
