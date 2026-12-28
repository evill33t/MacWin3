// Windows bitmap and stroke fonts: the FNT format (versions 2.0 and 3.0) and the NE libraries that
// carry them (.FON). No GDI or platform dependencies.
#pragma once
#include "common/types.h"

namespace fnt {

struct Stroke { bool move; int x, y; };      // absolute cell coordinates, y down

struct Font {
    std::string face;
    u16 version = 0;
    bool vector = false;
    int points = 0, vertRes = 96, horizRes = 96;
    int ascent = 0, internalLeading = 0, externalLeading = 0;
    int height = 0;                          // cell height in pixels
    int fixedWidth = 0;                      // 0 = proportional
    int aveWidth = 0, maxWidth = 0;
    int weight = 400;
    bool italic = false, underline = false, strikeOut = false;
    u8 charSet = 0, pitchAndFamily = 0;
    u8 first = 32, last = 255, defChar = 0, breakChar = 0;   // defChar/breakChar relative to first

    int width(u8 c) const { return glyphs[index(c)].width; }
    // Set/clear state of one pixel of the character cell.
    bool pixel(u8 c, int x, int y) const;
    // Pen movements of a vector font character.
    std::vector<Stroke> strokes(u8 c) const;

    struct Glyph { int width = 0; u32 off = 0; };
    std::vector<Glyph> glyphs;               // one per character first..last
    std::vector<u8> data;                    // the whole FNT resource
    u32 bitsEnd = 0;

private:
    size_t index(u8 c) const { return c < first || c > last ? size_t(defChar) : size_t(c - first); }
};
using FontPtr = std::shared_ptr<const Font>;

// Returns nullptr for anything that is not a usable font.
FontPtr parse(const u8* p, size_t n);

struct NeRes { u16 typeId = 0, nameId = 0; std::string typeName, name; u32 off = 0, len = 0; };
std::vector<NeRes> neResources(const u8* p, size_t n);
// All fonts of a font library. Also accepts a bare .FNT file.
std::vector<FontPtr> parseLibrary(const u8* p, size_t n);
// Path of the outline font a .FOT stub refers to, empty if it is not one.
std::string fotTarget(const u8* p, size_t n);
// Builds a .FOT stub: an NE resource library naming the TrueType file.
std::vector<u8> makeFot(std::string_view ttfPath, std::string_view moduleName, const Font& metrics, std::string_view fullName,
                        std::string_view styleName, bool hidden);

}  // namespace fnt
