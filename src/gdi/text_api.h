// Text services that are exported by USER but belong to the text engine. Included by src/user.
#pragma once
#include "gdi/gdi.h"

namespace gdi {

// TabbedTextOut (draw = true) and GetTabbedTextExtent. Tab stops are logical units relative to
// tabOrigin; with no stops every 8 average character widths is one. Returns MAKELONG(width, height).
u32 tabbedText(HDC16 dc, int x, int y, std::string_view s, int tabCount, const s16* tabs, int tabOrigin, bool draw);

// GrayString. With a null output function data points to the text (count 0 = NUL terminated).
bool grayString(HDC16 dc, HGDIOBJ16 brush, FarPtr outputProc, u32 data, int count, int x, int y, int w, int h);

// '&' underlines are hidden like in a Mac app until this is switched on (Alt held down).
void setShowMnemonics(bool show);
bool showMnemonics();

// Removes '&' prefixes as DrawText does. mnemonicPos = index of the underlined character or -1.
std::string stripPrefix(std::string_view s, int* mnemonicPos = nullptr);

}  // namespace gdi
