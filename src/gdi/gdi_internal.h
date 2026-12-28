// GDI internals shared by the files in src/gdi only.
#pragma once
#include <array>
#include <map>

#include "common/log.h"
#include "core/task.h"
#include "gdi/gdi.h"

namespace gdi {

enum class ObjType : u8 { Pen, Brush, Font, Bitmap, Region, Palette, Dc, Metafile };

struct Obj {
    ObjType type;
    HGDIOBJ16 h = 0;
    HTASK16 owner = 0;
    bool stock = false;
    int selected = 0;            // number of DCs it is selected into
    explicit Obj(ObjType t) : type(t) {}
    virtual ~Obj() = default;
};
struct Pen : Obj { u16 style = 0; int width = 0; u32 color = 0; Pen() : Obj(ObjType::Pen) {} };

// Pixels are 0xFFRRGGBB. A bitmap may hold scale x scale pixels per guest pixel (created compatible with a
// 2x window DC) so double-buffered apps keep crisp text. Monochrome bitmaps are always scale 1 and
// contain only 0xFF000000 / 0xFFFFFFFF.
struct Bitmap : Obj {
    int w = 0, h = 0, scale = 1;
    bool mono = false;
    std::vector<u32> px;
    HDC16 dc = 0;                // memory DC it is selected into
    u16 dimX = 0, dimY = 0;
    Bitmap() : Obj(ObjType::Bitmap) {}
};
struct Brush : Obj {
    u16 style = 0;               // BS_SOLID, BS_NULL, BS_HATCHED, BS_PATTERN, BS_DIBPATTERN
    u32 color = 0; u16 hatch = 0;
    int pw = 0, ph = 0; bool patMono = false; std::vector<u32> pat;   // pattern pixels at 1x
    Brush() : Obj(ObjType::Brush) {}
};
struct LogFont { s16 height = 0, width = 0, escapement = 0, orientation = 0, weight = 0; u8 italic = 0, underline = 0, strikeOut = 0,
                 charSet = 0, outPrecision = 0, clipPrecision = 0, quality = 0, pitchAndFamily = 0; std::string face; };
struct RealFont;                 // text.mm
struct Font : Obj { LogFont lf; std::map<int, std::shared_ptr<RealFont>> cache; Font() : Obj(ObjType::Font) {} };
struct RegionObj : Obj { Region rgn; RegionObj() : Obj(ObjType::Region) {} };
struct Palette : Obj { std::vector<u32> entries; Palette() : Obj(ObjType::Palette) {} };   // PALETTEENTRY as stored (r,g,b,flags)

struct MetaRecorder;             // metafile.cpp
struct PrintJob;                 // print.mm

enum class DcKind : u8 { Window, Memory, Printer, Info, Meta };

struct DcState {                 // everything SaveDC saves
    u16 mapMode = 1; Point winOrg, vpOrg; int winExtX = 1, winExtY = 1, vpExtX = 1, vpExtY = 1;
    u16 textAlign = 0, bkMode = 2, rop2 = 13, polyFill = 1, stretchMode = 1;
    u32 textColor = 0, bkColor = 0xFFFFFF;
    bool whiteChosen = false;    // the program has set bkColor to the white it was from the start, see inkFor()
    Point cur, brushOrg;
    int charExtra = 0, breakExtra = 0, breakCount = 0;
    u32 mapperFlags = 0;
    HGDIOBJ16 pen = 0, brush = 0, font = 0, bitmap = 0, palette = 0;
    std::optional<Region> clip;  // device coords
};
struct Dc : Obj {
    DcKind kind = DcKind::Memory;
    DcState s;
    std::vector<DcState> saved;
    HWND16 hwnd = 0;
    std::shared_ptr<Surface> surface;    // window DCs
    int orgX = 0, orgY = 0;              // device (0,0) inside the surface, in points
    int devW = 0, devH = 0;
    Region vis;                          // device coords
    std::function<void(Rect)> onDirty;
    Rect pendingDirty; int layerDepth = 0;
    int dpiX = 96, dpiY = 96;            // 300 for printers
    std::shared_ptr<MetaRecorder> meta;
    std::shared_ptr<PrintJob> job;
    Dc() : Obj(ObjType::Dc) {}
};

// ---- objects: objects.cpp
Obj* obj(HGDIOBJ16 h);
template <class T> T* as(HGDIOBJ16 h, ObjType t) { Obj* o = obj(h); return o && o->type == t ? static_cast<T*>(o) : nullptr; }
inline Dc* dcPtr(HDC16 h) { return as<Dc>(h, ObjType::Dc); }
inline Pen* penPtr(HGDIOBJ16 h) { return as<Pen>(h, ObjType::Pen); }
inline Brush* brushPtr(HGDIOBJ16 h) { return as<Brush>(h, ObjType::Brush); }
inline Font* fontPtr(HGDIOBJ16 h) { return as<Font>(h, ObjType::Font); }
inline Bitmap* bitmapPtr(HGDIOBJ16 h) { return as<Bitmap>(h, ObjType::Bitmap); }
HGDIOBJ16 addObj(std::unique_ptr<Obj> o);   // assigns the handle; owner = current task

// ---- device access: dc.cpp
struct Canvas {                  // locked pixel target; unlocks and reports dirt on destruction
    u32* px = nullptr; int stride = 0, pw = 0, ph = 0, scale = 1;
    int orgX = 0, orgY = 0;      // points
    bool mono = false;
    bool seeThrough = false;     // pixels nobody painted yet are 0: the screen behind the window shows
    Region clip;                 // device coords (vis ∩ clip ∩ bounds)
    Rect dirty;                  // device coords, union of what was drawn
    explicit Canvas(Dc& dc);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    explicit operator bool() const { return px != nullptr; }
    void touch(const Rect& dev) { dirty = dirty.unite(dev); }
private:
    Dc& dc_;
    std::unique_lock<std::mutex> lock_;
};
Point lpToDp(const Dc& dc, Point p);
Point dpToLp(const Dc& dc, Point p);
Rect lpToDp(const Dc& dc, const Rect& r);          // normalised
int scaleX(const Dc& dc, int logicalDx);           // extents, sign preserved
int scaleY(const Dc& dc, int logicalDy);
int unscaleX(const Dc& dc, int deviceDx);
int unscaleY(const Dc& dc, int deviceDy);
u32 pixelFromColor(const Dc& dc, u32 colorref);    // COLORREF incl. PALETTEINDEX/PALETTERGB/DIBINDEX -> 0xFFRRGGBB (mono DCs: nearest)
u32 colorFromPixel(u32 px);                        // -> COLORREF

// ---- raster: raster.cpp (device coords, clipped by the canvas)
void fillRegionBrush(Dc& dc, const Region& dev, HGDIOBJ16 brush, u16 rop2);
void fillRegionColor(Dc& dc, const Region& dev, u32 pixel);
void strokePolyline(Dc& dc, const std::vector<Point>& dev, bool closed);       // current pen + rop2
void fillPolygon(Dc& dc, const std::vector<std::vector<Point>>& dev, u16 mode); // current brush + rop2
// Colours for text of a DC over area (device coords): its own ones, or those that can be read there when the
// appearance is dark. bg is for opaque text and for ETO_OPAQUE.
struct Ink { u32 fg, bg; };
Ink inkFor(Dc& dc, const Rect& area, bool opaque);
// 8-bit coverage mask placed at device PIXEL coordinates (scale applied), blended with colour; mono targets threshold at 128.
void blendMask(Canvas& cv, int pxX, int pxY, const u8* mask, int mw, int mh, int mstride, u32 pixel);

// ---- text: text.mm
void textInit();
void colorsInit();                                 // WIN.INI [colors]; in theme_glue.mm
void registerTextApi(api::ModuleDef& m);           // all font/text exports
bool extTextOut(Dc& dc, int x, int y, u16 options, const Rect* logicalRect, std::string_view s, const s16* dx);
// ---- metafile.cpp / print.mm / palette.cpp
void registerMetafileApi(api::ModuleDef& m);
void registerPrintApi(api::ModuleDef& m);          // Escape, StartDoc..., CreateDC for printers
void metaRecord(Dc& dc, u16 func, const std::vector<u16>& params);   // no-op unless dc.kind == Meta
inline bool isMeta(const Dc& dc) { return dc.kind == DcKind::Meta; }
void freshenScreen(Dc& dc);                        // before reading: a DC of the whole screen gets a current picture
void metaRecordObject(Dc& dc, HGDIOBJ16 h);        // SelectObject on a metafile DC: emits META_CREATExxx once + META_SELECTOBJECT
bool printerCanvas(Dc& dc, Canvas& cv, std::unique_lock<std::mutex>& lk);  // page bitmap of a printer DC
std::unique_ptr<Dc> createPrinterDC(bool infoOnly, FarPtr devmode);
}  // namespace gdi
