// Realised fonts: a LOGFONT mapped to native glyphs with Win16 metrics. Private to text.mm, fontmap.mm
// and print.mm.
#pragma once
#include "platform/mac/cocoa.h"

#include <CoreText/CoreText.h>

#include <unordered_map>

#include "gdi/fnt.h"
#include "gdi/gdi_internal.h"

namespace gdi {

template <class T> class CfRef {             // owning CoreFoundation reference
public:
    CfRef() = default;
    explicit CfRef(T v) : v_(v) {}           // takes ownership
    CfRef(const CfRef& o) : v_(o.v_) { if (v_) CFRetain(v_); }
    CfRef(CfRef&& o) noexcept : v_(o.v_) { o.v_ = nullptr; }
    CfRef& operator=(CfRef o) noexcept { std::swap(v_, o.v_); return *this; }
    ~CfRef() { if (v_) CFRelease(v_); }
    static CfRef retained(T v) { if (v) CFRetain(v); return CfRef(v); }
    T get() const { return v_; }
    explicit operator bool() const { return v_ != nullptr; }
private:
    T v_ = nullptr;
};

struct TextMetrics {                         // device units
    int height = 0, ascent = 0, descent = 0, internalLeading = 0, externalLeading = 0, aveCharWidth = 0, maxCharWidth = 0;
    int weight = 400;
    bool italic = false, underlined = false, struckOut = false;
    u8 firstChar = 32, lastChar = 255, defaultChar = 128, breakChar = 32, pitchAndFamily = 0, charSet = 0;
    int overhang = 0;
};

// 8-bit coverage of one glyph. left/top locate the first row and column relative to the pen pixel and
// the baseline row (y grows downwards).
struct GlyphMask { int w = 0, h = 0, left = 0, top = 0; std::vector<u8> a; };

struct RealFont {
    enum class Kind : u8 { Outline, Raster, Stroke };
    Kind kind = Kind::Outline;
    TextMetrics tm;
    std::string face;                        // cp1252, what GetTextFace reports
    int em = 0;                              // character height in device units
    double hscale = 1;                       // horizontal stretch on top of the size
    double angle = 0;                        // radians, counterclockwise
    bool trueType = false;                   // offers the outline API (ABC widths, glyph outlines...)
    bool symbol = false, oem = false;
    bool synthBold = false;
    unsigned generation = 0;

    int adv[256] = {};                       // advance widths handed to the program
    double nat[256] = {};                    // unrounded advance of the native glyph

    // Outline fonts. fonts[0] is the main font at size em; the others supply missing characters.
    enum class Glyph : u8 { Normal, Blank, Box };
    std::vector<CfRef<CTFontRef>> fonts;
    CGGlyph gid[256] = {};
    u8 fontOf[256] = {};
    Glyph gkind[256] = {};
    char32_t uni[256] = {};
    double winAscent = 0, winDescent = 0;    // fractions of the em

    // FNT fonts
    fnt::FontPtr bits;
    int mulX = 1, mulY = 1;                  // integer stretch of raster fonts
    double strokeX = 1, strokeY = 1;         // scale of stroke fonts
    bool shear = false;                      // synthesised italic

    double underlineTop = 1, underlineThick = 1, strikeTop = 0;   // relative to the baseline, y down / up

    CTFontRef ct() const { return fonts.empty() ? nullptr : fonts[0].get(); }
    // quarter: horizontal subpixel phase 0..3. mono: hard-edged pixels.
    const GlyphMask& mask(u8 c, int scale, int quarter, bool mono);
private:
    std::unordered_map<u32, GlyphMask> masks_;
    size_t maskBytes_ = 0;
    GlyphMask buildOutline(u8 c, int scale, int quarter, bool mono) const;
    GlyphMask buildRaster(u8 c, int scale) const;
    GlyphMask buildStroke(u8 c, int scale, bool mono) const;
    GlyphMask buildBox(u8 c, int scale) const;
};
using RealFontPtr = std::shared_ptr<RealFont>;

RealFontPtr realize(const Dc& dc);                               // the font selected into dc; never null
// charHeight as in LOGFONT but in device units; dpi decides whether screen or printer rules apply.
RealFontPtr realizeAt(const LogFont& lf, int devHeight, int devWidth, int dpi);

LogFont readLogFont(FarPtr p);
void encodeLogFont(const LogFont& lf, u8 out[50]);
void encodeTextMetric(const TextMetrics& tm, int dpiX, int dpiY, u8 out[31]);

struct FontFace {                            // one enumeration result
    LogFont lf;
    TextMetrics tm;
    std::string fullName, style;
    u16 type = 0;                            // RASTER_FONTTYPE, TRUETYPE_FONTTYPE or 0 (stroke font)
    u32 ntmFlags = 0;
    u16 emUnits = 0, cellHeight = 0, avgWidth = 0;
};
std::vector<std::string> enumFamilies(bool printer);             // display order
std::vector<FontFace> enumFaces(const std::string& family, int dpi, bool familiesOnly);

// Fonts installed by the program. Returns the number of fonts added.
int addFontFile(const std::vector<u8>& bytes, const std::string& key, const std::string& hostPath);
bool removeFontFile(const std::string& key);
void fontsChanged();                         // invalidates every realised font

// Table data of the main outline font, big-endian as in the file. Empty when missing.
std::vector<u8> fontTable(const RealFont& rf, const char tag[5]);
std::u32string cp437();                      // 256 code points

}  // namespace gdi
