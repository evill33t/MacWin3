// GDI services used by USER and ext. All coordinates are guest logical/device units ("points");
// surfaces may carry 2x pixels, which only text, theme parts and smooth images exploit. Everything
// else is rasterised exactly on the 1x grid and replicated, so raster ops stay bit exact.
#pragma once
#include "core/api.h"
#include "platform/platform.h"

class Region {   // y-x banded rectangle list
public:
    Region() = default;
    explicit Region(const Rect& r) { if (!r.empty()) rects_.push_back(r); }
    static Region fromRects(std::vector<Rect> rs);
    bool empty() const { return rects_.empty(); }
    Rect bounds() const;
    const std::vector<Rect>& rects() const { return rects_; }
    bool contains(int x, int y) const;
    bool intersects(const Rect& r) const;
    void offset(int dx, int dy);
    Region intersect(const Region& o) const;
    Region unite(const Region& o) const;
    Region subtract(const Region& o) const;
    Region xorWith(const Region& o) const;
    bool isRect() const { return rects_.size() == 1; }
    bool operator==(const Region& o) const { return rects_ == o.rects_; }
private:
    std::vector<Rect> rects_;
};

namespace gdi {
void registerApi();       // GDI + DISPLAY module exports
void init();

// --- window DCs. USER owns the logic of which DC to hand out.
// surface pixel (originX, originY) [points] corresponds to device (0,0); size = client or window size.
HDC16 createWindowDC(HWND16 hwnd);                                     // default attributes
void bindWindowDC(HDC16 dc, std::shared_ptr<Surface> s, int originX, int originY, int w, int h,
                  const Region& visRgn /* device coords */, std::function<void(Rect surfacePoints)> onDirty);
void unbindWindowDC(HDC16 dc);
// The picture that DCs of the whole screen draw on. With `current` it is first brought up to date with the windows.
// `drawn` hands what a program drew there with a DC from CreateDC to the windows at that place.
void setScreenPicture(std::shared_ptr<Surface> (*picture)(bool current), void (*drawn)(Rect r));
// SaveDC and RestoreDC. For scopes: calling the exports from a destructor would run guest code while an exception
// is on its way.
s16 saveDC(HDC16 dc);
bool restoreDC(HDC16 dc, s16 level = -1);
void resetDC(HDC16 dc);                                                // default attributes (pen, brush, font...)
void deleteDC(HDC16 dc);
HWND16 windowFromDC(HDC16 dc);
void setVisRgn(HDC16 dc, const Region& r);
Region dcClip(HDC16 dc);                                               // vis ∩ clip, device coords
Point dcOrigin(HDC16 dc);

// --- objects
HGDIOBJ16 stock(int index);                                            // WHITE_BRUSH ... SYSTEM_FIXED_FONT
HGDIOBJ16 createSolidBrush(u32 colorref);
HGDIOBJ16 createFontIndirect(int height, int weight, bool italic, const char* face, u8 charset = 0, u8 pitch = 0);
HGDIOBJ16 createBitmapFromResource(const u8* dib, u32 size);           // RT_BITMAP data -> DDB
HGDIOBJ16 createCompatibleBitmap(HDC16 dc, int w, int h);
bool deleteObject(HGDIOBJ16 h);
HGDIOBJ16 selectObject(HDC16 dc, HGDIOBJ16 h);
void bitmapSize(HGDIOBJ16 h, int& w, int& hgt);
HostImage bitmapToImage(HGDIOBJ16 color, HGDIOBJ16 mask = 0);
u16 createRegion(const Region& r);
bool getRegion(u16 hrgn, Region& out);
bool setRegion(u16 hrgn, const Region& r);
void setObjectOwner(HGDIOBJ16 h, HTASK16 task);

// --- drawing, for USER and controls (device = logical coords, ignores mapping mode unless noted)
u32 setTextColor(HDC16 dc, u32 colorref);
u32 setBkColor(HDC16 dc, u32 colorref);
int setBkMode(HDC16 dc, int mode);                                     // 1 transparent, 2 opaque
void fillRect(HDC16 dc, const Rect& r, HGDIOBJ16 brush);               // logical coords
void fillRectColor(HDC16 dc, const Rect& r, u32 colorref);
void frameRect(HDC16 dc, const Rect& r, HGDIOBJ16 brush);
void invertRect(HDC16 dc, const Rect& r);
void drawFocusRect(HDC16 dc, const Rect& r);                           // XOR semantics: twice = restore
// A program that inverts the same spot twice in a row wants it to flash, like a pressed key of the Calculator. Between
// two frames of the display nobody would see it, so the second call waits until the first has been visible for a moment.
// To be called before a program's inverting operation (logical coords). endFlash() says that the program has looked for
// messages since: from then on the same operation just removes a drag outline.
void flash(HDC16 dc, const Rect& r);
void endFlash();
void textOut(HDC16 dc, int x, int y, std::string_view s, const Rect* clip = nullptr, bool opaque = false);
void textExtent(HDC16 dc, std::string_view s, int& w, int& h);
// x offset of every caret position (n+1 entries), matching how textOut places the glyphs.
std::vector<int> caretPositions(HDC16 dc, std::string_view s);
struct FontInfo { int height, ascent, descent, internalLeading, externalLeading, aveCharWidth, maxCharWidth; bool fixedPitch; };
FontInfo fontInfo(HDC16 dc);
// DrawText with DT_* flags. Implements &-prefix handling; underlines are only drawn when showMnemonics.
int drawText(HDC16 dc, std::string_view s, Rect& r, u16 dtFlags);
void drawImage(HDC16 dc, int x, int y, int w, int h, const HostImage& img);   // alpha blended, smooth when scaled
void bitBlt(HDC16 dst, int x, int y, int w, int h, HDC16 src, int sx, int sy, u32 rop);
void scroll(HDC16 dc, const Rect& area, const Rect& clip, int dx, int dy, Region* uncovered);
void saveLayer(HDC16 dc);    // coalesce onDirty until restoreLayer
void restoreLayer(HDC16 dc);

// Native look. Uses platform/mac/theme (available in headless mode as well).
enum class Part { PushButton, DefaultButton, Checkbox, Radio, TextField, PopUpButton, ComboButton, ListFrame, GroupBox,
                  ScrollTrackV, ScrollTrackH, ScrollKnobV, ScrollKnobH, ScrollArrowUp, ScrollArrowDown, ScrollArrowLeft,
                  ScrollArrowRight, TitleClose, TitleMinimize, TitleZoom, MdiTitlebar, SelectionRow, FocusRing, SizeGrip, MenuSelection };
struct PartState { bool pressed = false, disabled = false, focused = false, checked = false, mixed = false, windowActive = true, hot = false,
                   plate = false; /* opaque face: for backdrops native controls are not made for */ };
void drawPart(HDC16 dc, Part p, const PartState& st, const Rect& r);

// System colours as COLORREF 0x00BBGGRR (COLOR_*), native-derived defaults; SetSysColors overrides.
u32 sysColor(int index);
HGDIOBJ16 sysColorBrush(int index);
void setSysColor(int index, u32 colorref);

// Icons/cursors: resource bits -> image (AND/XOR). For monochrome "invert" pixels see .cpp.
struct IconImage { HostImage img; int hotX = 0, hotY = 0; int w = 0, h = 0; std::vector<u8> andMask, xorMono; bool hasInvert = false; };
IconImage decodeIcon(const u8* dib, u32 size, bool isCursor);

// Metafile and DDB payloads for the clipboard/OLE.
std::vector<u8> bitmapToDib(HGDIOBJ16 bmp);
HGDIOBJ16 dibToBitmap(const u8* dib, u32 size);
bool playMetafile(HDC16 dc, const u8* data, u32 size, const Rect* viewport = nullptr);

u32 printSerial();                       // changes whenever something was drawn on a printer page
}  // namespace gdi
