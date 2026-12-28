// Dialog templates: parsing and geometry, private to dialog.cpp and its tests.
#pragma once
#include "user/controls.h"

namespace user {

struct DlgText {                 // sz, or FF + ordinal
    bool isId = false;
    u16 id = 0;
    std::string s;
    u32 off = 0;                 // position in the template
};
struct DlgItemDef {
    int x = 0, y = 0, cx = 0, cy = 0;
    u16 id = 0;
    u32 style = 0;
    u8 clsOrd = 0;               // 0x80..0x85, 0 = named
    std::string cls;
    u32 clsOff = 0;
    DlgText text;
    u32 dataOff = 0;             // creation data
};
struct DlgTemplate {
    u32 style = 0;
    int x = 0, y = 0, cx = 0, cy = 0;
    bool defaultX = false, defaultCx = false;
    DlgText menu, title;
    std::string cls;             // empty = standard dialog class
    u32 clsOff = 0;
    int pt = 0;
    std::string face;
    std::vector<DlgItemDef> items;
};
bool parseDialogTemplate(const u8* data, u32 size, DlgTemplate& t);
const char* dialogClassName(u8 ordinal);     // nullptr when unknown

struct DlgUnits { int x = 8, y = 16; };
// Units rounded like MulDiv, also for negative coordinates.
int dlgScale(int v, int base, int div);
// Base units a dialog with this font had on Windows 3.1 (bold text, 96 dpi).
DlgUnits classicUnits(int pt, const std::string& face);
}  // namespace user
