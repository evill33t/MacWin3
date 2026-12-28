// Logical palettes. USER's SelectPalette and RealizePalette are thin wrappers around these.
#pragma once
#include "gdi/gdi.h"

namespace gdi {
HGDIOBJ16 selectPalette(HDC16 dc, HGDIOBJ16 palette, bool forceBackground);   // previous palette or 0
u16 realizePalette(HDC16 dc);                                                 // entries remapped: always 0 in true colour
}
