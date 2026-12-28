// The font mapper: turns a LOGFONT into a native font with Win16 metrics, builds glyph masks and
// enumerates fonts.
//
// The classic screen fonts keep their exact cell sizes, because dialog units and window layouts are
// derived from them, but their glyphs come from the macOS system font. San Francisco runs wider than the
// old faces at small sizes; its width axis is used to bring it back to the original text widths.
#include "platform/mac/cocoa.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "common/win16_consts.h"
#include "gdi/realfont.h"

namespace gdi {
namespace {

using namespace win16;

constexpr u32 kAxisWidth = 'wdth', kAxisWeight = 'wght', kAxisOptical = 'opsz';
unsigned g_generation = 1;

// Typical user interface text; its width decides how far the system font has to be narrowed.
constexpr std::string_view kCorpus =
    "List Files of Type Directories Drives Search Match Whole Word Only Replace All Print Setup Read Only "
    "the quick brown fox jumps over the lazy dog Cancel Help Open Save";

// ---- classic faces -------------------------------------------------------------------------------
enum class Look : u8 { System, Serif, Courier, Mono };
struct ClassicSize { int height, ascent, em, ave, max; int text; };   // text = width of kCorpus, 0 = do not narrow
struct ClassicFace {
    const char* name;
    Look look;
    u8 pitchAndFamily;                       // TEXTMETRIC form
    u8 charSet;
    int weight;                              // weight of the face itself
    const ClassicSize* sizes;
    int count;
    bool listed;                             // aliases are accepted but not enumerated
};

constexpr ClassicSize kSystemSizes[] = {{16, 13, 13, 7, 14, 0}};
constexpr ClassicSize kSansSizes[] = {{13, 11, 11, 5, 11, 828}, {16, 13, 13, 7, 14, 998}, {20, 16, 16, 8, 16, 1184},
                                      {24, 19, 19, 9, 20, 0}, {29, 23, 24, 12, 25, 0}, {37, 29, 32, 15, 32, 0}};
constexpr ClassicSize kSerifSizes[] = {{10, 8, 8, 4, 8, 0}, {11, 9, 9, 4, 9, 0}, {13, 11, 11, 5, 11, 0}, {16, 13, 13, 6, 14, 0},
                                       {19, 15, 16, 7, 16, 0}, {21, 16, 19, 8, 19, 0}, {27, 21, 24, 10, 24, 0}, {35, 27, 32, 14, 32, 0}};
constexpr ClassicSize kCourierSizes[] = {{13, 11, 13, 8, 8, 0}, {16, 13, 16, 9, 9, 0}, {20, 16, 20, 12, 12, 0}};
constexpr ClassicSize kFixedsysSizes[] = {{15, 12, 12, 8, 8, 0}};
constexpr ClassicSize kTerminalSizes[] = {{12, 10, 10, 8, 8, 0}};
constexpr ClassicSize kSmallSizes[] = {{3, 3, 3, 1, 2, 0}, {5, 4, 4, 2, 4, 0}, {6, 5, 5, 3, 5, 0}, {8, 7, 7, 4, 7, 0},
                                       {10, 8, 8, 4, 8, 0}, {11, 9, 9, 5, 9, 0}};

template <size_t N> constexpr int countOf(const ClassicSize (&)[N]) { return int(N); }
constexpr ClassicFace kClassic[] = {
    {"System", Look::System, 0x21, 0, 700, kSystemSizes, countOf(kSystemSizes), true},
    {"Fixedsys", Look::Mono, 0x30, 0, 400, kFixedsysSizes, countOf(kFixedsysSizes), true},
    {"Terminal", Look::Mono, 0x30, 255, 400, kTerminalSizes, countOf(kTerminalSizes), true},
    {"MS Sans Serif", Look::System, 0x21, 0, 400, kSansSizes, countOf(kSansSizes), true},
    {"MS Serif", Look::Serif, 0x11, 0, 400, kSerifSizes, countOf(kSerifSizes), true},
    {"Courier", Look::Courier, 0x30, 0, 400, kCourierSizes, countOf(kCourierSizes), true},
    {"Small Fonts", Look::System, 0x21, 0, 400, kSmallSizes, countOf(kSmallSizes), true},
    {"Helv", Look::System, 0x21, 0, 400, kSansSizes, countOf(kSansSizes), false},
    {"Tms Rmn", Look::Serif, 0x11, 0, 400, kSerifSizes, countOf(kSerifSizes), false},
    {"MS Shell Dlg", Look::System, 0x21, 0, 400, kSansSizes, countOf(kSansSizes), false},
};

// Faces that Windows programs name but macOS does not have, or has under another name.
struct Alias { const char* from; const char* to; };
constexpr Alias kAliases[] = {
    {"Times", "Times New Roman"}, {"Tms Rmn", "Times New Roman"}, {"MS Serif", "Times New Roman"},
    {"Helv", "Arial"}, {"MS Sans Serif", "Arial"}, {"MS Shell Dlg", "Arial"}, {"System", "Arial"}, {"Small Fonts", "Arial"},
    {"Courier", "Courier New"}, {"Fixedsys", "Courier New"}, {"Terminal", "Courier New"},
    {"Modern", "Helvetica Neue"}, {"Roman", "Times New Roman"}, {"Script", "Snell Roundhand"},
    {"Book Antiqua", "Palatino"}, {"Palatino Linotype", "Palatino"}, {"Bookman", "Georgia"}, {"Bookman Old Style", "Georgia"},
    {"Century", "Georgia"}, {"Century Schoolbook", "Georgia"}, {"New Century Schoolbook", "Georgia"}, {"NewCenturySchlbk", "Georgia"},
    {"Century Gothic", "Futura"}, {"ITC Avant Garde Gothic", "Futura"}, {"AvantGarde", "Futura"},
    {"Garamond", "Baskerville"}, {"Lucida Sans", "Lucida Grande"}, {"Lucida Sans Unicode", "Lucida Grande"},
    {"Lucida Console", "Monaco"}, {"Lucida Sans Typewriter", "Monaco"}, {"Lucida Bright", "Georgia"}, {"Lucida Fax", "Georgia"},
    {"Lucida Handwriting", "Apple Chancery"}, {"Lucida Calligraphy", "Apple Chancery"}, {"Monotype Corsiva", "Apple Chancery"},
    {"Zapf Chancery", "Apple Chancery"}, {"ZapfChancery", "Apple Chancery"}, {"ITC Zapf Chancery", "Apple Chancery"},
    {"Monotype Sorts", "Zapf Dingbats"}, {"ZapfDingbats", "Zapf Dingbats"}, {"ITC Zapf Dingbats", "Zapf Dingbats"},
    {"Univers", "Helvetica Neue"}, {"CG Times", "Times New Roman"}, {"CG Times (WN)", "Times New Roman"}, {"Univers (WN)", "Helvetica Neue"},
    {"Letter Gothic", "Menlo"}, {"LinePrinter", "Menlo"}, {"Line Printer", "Menlo"}, {"Prestige", "Courier New"},
    {"Brush Script", "Brush Script MT"}, {"Comic Sans", "Comic Sans MS"}, {"Trebuchet", "Trebuchet MS"},
};

// Mac families offered in font lists after the Windows ones. The rest stay reachable by name.
constexpr const char* kCurated[] = {
    "American Typewriter", "Apple Chancery", "Arial Black", "Arial Narrow", "Avenir", "Avenir Next", "Baskerville", "Big Caslon",
    "Bodoni 72", "Brush Script MT", "Chalkboard", "Charter", "Cochin", "Comic Sans MS", "Copperplate", "Didot", "Futura", "Geneva",
    "Georgia", "Gill Sans", "Helvetica", "Helvetica Neue", "Hoefler Text", "Impact", "Lucida Grande", "Marker Felt", "Menlo",
    "Monaco", "Optima", "Palatino", "Papyrus", "Rockwell", "Snell Roundhand", "Tahoma", "Trebuchet MS", "Verdana", "Webdings",
    "Zapf Dingbats", "Zapfino"};

// ---- character sets ------------------------------------------------------------------------------
constexpr u16 kCp1252Hi[32] = {0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
                               0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};
char32_t uniAnsi(u8 c) {
    if (c < 32) return 0;
    if (c == 0xAD) return '-';               // drawn like a hyphen by GDI, invisible in Unicode
    if (c >= 0x80 && c < 0xA0) return kCp1252Hi[c - 0x80];
    return c;
}
constexpr u16 kCp437Low[32] = {
    0x0000, 0x263A, 0x263B, 0x2665, 0x2666, 0x2663, 0x2660, 0x2022, 0x25D8, 0x25CB, 0x25D9, 0x2642, 0x2640, 0x266A, 0x266B, 0x263C,
    0x25BA, 0x25C4, 0x2195, 0x203C, 0x00B6, 0x00A7, 0x25AC, 0x21A8, 0x2191, 0x2193, 0x2192, 0x2190, 0x221F, 0x2194, 0x25B2, 0x25BC};
constexpr u16 kCp437High[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0};
char32_t uniOem(u8 c) { return c < 32 ? kCp437Low[c] : c >= 0x80 ? kCp437High[c - 0x80] : c; }

// Encoding of the Adobe Symbol font, which the Windows Symbol font shares.
constexpr u16 kSymbolLow[96] = {
    0x0020, 0x0021, 0x2200, 0x0023, 0x2203, 0x0025, 0x0026, 0x220B, 0x0028, 0x0029, 0x2217, 0x002B, 0x002C, 0x2212, 0x002E, 0x002F,
    0x0030, 0x0031, 0x0032, 0x0033, 0x0034, 0x0035, 0x0036, 0x0037, 0x0038, 0x0039, 0x003A, 0x003B, 0x003C, 0x003D, 0x003E, 0x003F,
    0x2245, 0x0391, 0x0392, 0x03A7, 0x2206, 0x0395, 0x03A6, 0x0393, 0x0397, 0x0399, 0x03D1, 0x039A, 0x039B, 0x039C, 0x039D, 0x039F,
    0x03A0, 0x0398, 0x03A1, 0x03A3, 0x03A4, 0x03A5, 0x03C2, 0x2126, 0x039E, 0x03A8, 0x0396, 0x005B, 0x2234, 0x005D, 0x22A5, 0x005F,
    0x203E, 0x03B1, 0x03B2, 0x03C7, 0x03B4, 0x03B5, 0x03C6, 0x03B3, 0x03B7, 0x03B9, 0x03D5, 0x03BA, 0x03BB, 0x00B5, 0x03BD, 0x03BF,
    0x03C0, 0x03B8, 0x03C1, 0x03C3, 0x03C4, 0x03C5, 0x03D6, 0x03C9, 0x03BE, 0x03C8, 0x03B6, 0x007B, 0x007C, 0x007D, 0x223C, 0x0000};
constexpr u16 kSymbolHigh[96] = {
    0x20AC, 0x03D2, 0x2032, 0x2264, 0x2044, 0x221E, 0x0192, 0x2663, 0x2666, 0x2665, 0x2660, 0x2194, 0x2190, 0x2191, 0x2192, 0x2193,
    0x00B0, 0x00B1, 0x2033, 0x2265, 0x00D7, 0x221D, 0x2202, 0x2022, 0x00F7, 0x2260, 0x2261, 0x2248, 0x2026, 0x23D0, 0x23AF, 0x21B5,
    0x2135, 0x2111, 0x211C, 0x2118, 0x2297, 0x2295, 0x2205, 0x2229, 0x222A, 0x2283, 0x2287, 0x2284, 0x2282, 0x2286, 0x2208, 0x2209,
    0x2220, 0x2207, 0x00AE, 0x00A9, 0x2122, 0x220F, 0x221A, 0x22C5, 0x00AC, 0x2227, 0x2228, 0x21D4, 0x21D0, 0x21D1, 0x21D2, 0x21D3,
    0x25CA, 0x2329, 0x00AE, 0x00A9, 0x2122, 0x2211, 0x239B, 0x239C, 0x239D, 0x23A1, 0x23A2, 0x23A3, 0x23A7, 0x23A8, 0x23A9, 0x23AA,
    0x0000, 0x232A, 0x222B, 0x2320, 0x23AE, 0x2321, 0x239E, 0x239F, 0x23A0, 0x23A4, 0x23A5, 0x23A6, 0x23AB, 0x23AC, 0x23AD, 0x0000};
char32_t uniSymbol(u8 c) { return c >= 0xA0 ? kSymbolHigh[c - 0xA0] : c >= 0x20 && c < 0x80 ? kSymbolLow[c - 0x20] : 0; }

// Line-drawing characters of code page 437 (B3h..DAh): weight of the arms up, down, left, right.
// 0 = none, 1 = single, 2 = double.
struct Arms { u8 u, d, l, r; };
constexpr Arms kBoxArms[40] = {
    {1, 1, 0, 0}, {1, 1, 1, 0}, {1, 1, 2, 0}, {2, 2, 1, 0}, {0, 2, 1, 0}, {0, 1, 2, 0}, {2, 2, 2, 0}, {2, 2, 0, 0},   // B3..BA
    {0, 2, 2, 0}, {2, 0, 2, 0}, {2, 0, 1, 0}, {1, 0, 2, 0}, {0, 1, 1, 0}, {1, 0, 0, 1}, {1, 0, 1, 1}, {0, 1, 1, 1},   // BB..C2
    {1, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}, {1, 1, 0, 2}, {2, 2, 0, 1}, {2, 0, 0, 2}, {0, 2, 0, 2}, {2, 0, 2, 2},   // C3..CA
    {0, 2, 2, 2}, {2, 2, 0, 2}, {0, 0, 2, 2}, {2, 2, 2, 2}, {1, 0, 2, 2}, {2, 0, 1, 1}, {0, 1, 2, 2}, {0, 2, 1, 1},   // CB..D2
    {2, 0, 0, 1}, {1, 0, 0, 2}, {0, 1, 0, 2}, {0, 2, 0, 1}, {2, 2, 1, 1}, {1, 1, 2, 2}, {1, 0, 1, 0}, {0, 1, 0, 1}};  // D3..DA
bool isBoxChar(u8 oem) { return oem >= 0xB0 && oem <= 0xDF; }

// ---- strings -------------------------------------------------------------------------------------
std::string lowerStr(std::string_view s) { std::string o(s); for (char& c : o) c = char(text::lower(u8(c))); return o; }
std::string trimmed(std::string_view s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string_view::npos ? std::string() : std::string(s.substr(a, b - a + 1));
}
std::string cfUtf8(CFStringRef s) { const char* c = s ? ((__bridge NSString*)s).UTF8String : nullptr; return c ? c : ""; }

// ---- macOS families ------------------------------------------------------------------------------
struct MacFace {
    CfRef<CTFontDescriptorRef> desc;
    double weight = 0, width = 0;            // CoreText trait values, 0 = regular
    bool italic = false;
    std::string style, fullName;             // cp1252
};
struct MacFamily { std::string name; std::vector<MacFace> faces; bool loaded = false; };   // name: UTF-8

std::unordered_map<std::string, MacFamily>& families() {   // key: lower-case cp1252
    static std::unordered_map<std::string, MacFamily> map;
    static unsigned gen = 0;
    if (gen == g_generation) return map;
    gen = g_generation;
    map.clear();
    CfRef<CFArrayRef> names(CTFontManagerCopyAvailableFontFamilyNames());
    for (CFIndex i = 0, n = names ? CFArrayGetCount(names.get()) : 0; i < n; i++) {
        std::string u = cfUtf8(static_cast<CFStringRef>(CFArrayGetValueAtIndex(names.get(), i)));
        if (u.empty() || u[0] == '.') continue;          // private system families
        MacFamily f;
        f.name = u;
        map.emplace(lowerStr(text::fromUtf8(u)), std::move(f));
    }
    return map;
}

double traitNumber(CFDictionaryRef traits, CFStringRef key) {
    double v = 0;
    if (auto n = static_cast<CFNumberRef>(CFDictionaryGetValue(traits, key))) CFNumberGetValue(n, kCFNumberDoubleType, &v);
    return v;
}

MacFamily* family(const std::string& face) {
    auto it = families().find(lowerStr(face));
    if (it == families().end()) return nullptr;
    MacFamily& f = it->second;
    if (f.loaded) return f.faces.empty() ? nullptr : &f;
    f.loaded = true;
    NSString* nm = [NSString stringWithUTF8String:f.name.c_str()];
    NSDictionary* attr = @{(__bridge NSString*)kCTFontFamilyNameAttribute: nm};
    CfRef<CTFontDescriptorRef> d(CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)attr));
    NSSet* must = [NSSet setWithObject:(__bridge NSString*)kCTFontFamilyNameAttribute];
    CfRef<CFArrayRef> all(CTFontDescriptorCreateMatchingFontDescriptors(d.get(), (__bridge CFSetRef)must));
    for (CFIndex i = 0, n = all ? CFArrayGetCount(all.get()) : 0; i < n; i++) {
        auto fd = static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(all.get(), i));
        MacFace m;
        m.desc = CfRef<CTFontDescriptorRef>::retained(fd);
        CfRef<CFDictionaryRef> traits(static_cast<CFDictionaryRef>(CTFontDescriptorCopyAttribute(fd, kCTFontTraitsAttribute)));
        if (traits) {
            m.weight = traitNumber(traits.get(), kCTFontWeightTrait);
            m.width = traitNumber(traits.get(), kCTFontWidthTrait);
            u32 sym = u32(traitNumber(traits.get(), kCTFontSymbolicTrait));
            m.italic = (sym & kCTFontTraitItalic) || traitNumber(traits.get(), kCTFontSlantTrait) > 0.01;
        }
        CfRef<CFStringRef> style(static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(fd, kCTFontStyleNameAttribute)));
        CfRef<CFStringRef> full(static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(fd, kCTFontDisplayNameAttribute)));
        m.style = text::fromUtf8(cfUtf8(style.get()));
        m.fullName = text::fromUtf8(cfUtf8(full.get()));
        f.faces.push_back(std::move(m));
    }
    return f.faces.empty() ? nullptr : &f;
}

double traitWeight(int w) {                  // LOGFONT weight -> CoreText weight
    static constexpr double kMap[10] = {-0.8, -0.8, -0.6, -0.4, 0, 0.23, 0.3, 0.4, 0.56, 0.62};
    if (w <= 0) return 0;
    w = std::min(w, 900);
    double lo = kMap[w / 100], hi = kMap[std::min(9, w / 100 + 1)];
    return lo + (hi - lo) * (w % 100) / 100.0;
}

const MacFace* pickFace(const MacFamily& f, int weight, bool italic) {
    const MacFace* best = nullptr;
    double want = traitWeight(weight), bestCost = 1e9;
    for (const MacFace& m : f.faces) {
        double cost = std::abs(m.weight - want) + std::abs(m.width) * 3 + (m.italic != italic ? 2 : 0);
        if (cost < bestCost) { bestCost = cost; best = &m; }
    }
    return best;
}

CfRef<CTFontRef> uiFont(double size, bool bold, bool italic, double wdth) {
    NSFont* f = [NSFont systemFontOfSize:size weight:bold ? NSFontWeightBold : NSFontWeightRegular];
    CfRef<CTFontRef> ct = CfRef<CTFontRef>::retained((__bridge CTFontRef)f);
    if (wdth < 100) {
        NSDictionary* var = @{@(kAxisWidth): @(wdth), @(kAxisWeight): bold ? @700 : @400, @(kAxisOptical): @(std::clamp(size, 17.0, 96.0))};
        NSDictionary* attr = @{(__bridge NSString*)kCTFontVariationAttribute: var};
        CfRef<CTFontDescriptorRef> d(CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)attr));
        if (CTFontRef v = CTFontCreateCopyWithAttributes(ct.get(), size, nullptr, d.get())) ct = CfRef<CTFontRef>(v);
    }
    if (italic)
        if (CTFontRef v = CTFontCreateCopyWithSymbolicTraits(ct.get(), size, nullptr, kCTFontTraitItalic, kCTFontTraitItalic)) ct = CfRef<CTFontRef>(v);
    return ct;
}
CfRef<CTFontRef> monoFont(double size, bool bold, bool italic) {
    NSFont* f = [NSFont monospacedSystemFontOfSize:size weight:bold ? NSFontWeightBold : NSFontWeightRegular];
    CfRef<CTFontRef> ct = CfRef<CTFontRef>::retained((__bridge CTFontRef)f);
    if (italic)
        if (CTFontRef v = CTFontCreateCopyWithSymbolicTraits(ct.get(), size, nullptr, kCTFontTraitItalic, kCTFontTraitItalic)) ct = CfRef<CTFontRef>(v);
    return ct;
}
CfRef<CTFontRef> namedFont(const char* ps, double size) {
    CfRef<CFStringRef> n(CFStringCreateWithCString(nullptr, ps, kCFStringEncodingUTF8));
    return CfRef<CTFontRef>(CTFontCreateWithName(n.get(), size, nullptr));
}

CGGlyph glyphFor(CTFontRef f, char32_t u) {
    UniChar c = UniChar(u);
    CGGlyph g = 0;
    if (!u || u > 0xFFFF || !CTFontGetGlyphsForCharacters(f, &c, &g, 1)) return 0;
    return g;
}
double advanceOf(CTFontRef f, CGGlyph g) {
    CGSize a{};
    CTFontGetAdvancesForGlyphs(f, kCTFontOrientationHorizontal, &g, &a, 1);
    return a.width;
}
double textWidth(CTFontRef f, std::string_view s) {
    double w = 0;
    for (char c : s) w += advanceOf(f, glyphFor(f, uniAnsi(u8(c))));
    return w;
}

// Glyphs of the figures that all share one width. Columns of numbers and clocks rely on that, and the
// system font's default figures are proportional.
void tabularDigits(CTFontRef f, CGGlyph out[10]) {
    NSDictionary* feat = @{(__bridge NSString*)kCTFontFeatureTypeIdentifierKey: @(kNumberSpacingType),
                           (__bridge NSString*)kCTFontFeatureSelectorIdentifierKey: @(kMonospacedNumbersSelector)};
    NSDictionary* attr = @{(__bridge NSString*)kCTFontFeatureSettingsAttribute: @[feat]};
    CfRef<CTFontDescriptorRef> d(CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)attr));
    CfRef<CTFontRef> tf(CTFontCreateCopyWithAttributes(f, 0, nullptr, d.get()));
    if (!tf) return;
    NSDictionary* sa = @{(__bridge NSString*)kCTFontAttributeName: (__bridge id)tf.get()};
    NSAttributedString* as = [[NSAttributedString alloc] initWithString:@"0123456789" attributes:sa];
    CfRef<CTLineRef> line(CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)as));
    CFArrayRef runs = CTLineGetGlyphRuns(line.get());
    CFIndex at = 0;
    CGGlyph got[10] = {};
    for (CFIndex i = 0; i < CFArrayGetCount(runs); i++) {
        auto r = static_cast<CTRunRef>(CFArrayGetValueAtIndex(runs, i));
        CFIndex n = CTRunGetGlyphCount(r);
        if (at + n > 10) return;
        CTRunGetGlyphs(r, CFRangeMake(0, 0), got + at);
        at += n;
    }
    if (at == 10) std::copy(got, got + 10, out);
}

// ---- building ------------------------------------------------------------------------------------
u8 familyBits(u8 pitchAndFamily) { return pitchAndFamily & 0xF0; }

// Supplies a character that the main font lacks. Colour fonts are useless as masks, so symbols come from
// the monochrome symbol fonts first. In a fixed pitch font the glyph is made to fit the cell.
CfRef<CTFontRef> fallbackFont(CTFontRef main, char32_t u) {
    CfRef<CTFontRef> alt;
    if (u >= 0x2000) {
        for (CFStringRef n : {CFSTR("Menlo-Regular"), CFSTR("AppleSymbols"), CFSTR("ZapfDingbatsITC")}) {
            CfRef<CTFontRef> f(CTFontCreateWithName(n, CTFontGetSize(main), nullptr));
            if (f && glyphFor(f.get(), u)) { alt = f; break; }
        }
    }
    if (!alt) {
        UniChar uc = UniChar(u);
        CfRef<CFStringRef> s(CFStringCreateWithCharacters(nullptr, &uc, 1));
        alt = CfRef<CTFontRef>(CTFontCreateForString(main, s.get(), CFRangeMake(0, 1)));
        if (!alt || !glyphFor(alt.get(), u) || (CTFontGetSymbolicTraits(alt.get()) & kCTFontTraitColorGlyphs)) return {};
    }
    if (CTFontGetSymbolicTraits(main) & kCTFontTraitMonoSpace) {
        double cell = advanceOf(main, glyphFor(main, 'M')), w = advanceOf(alt.get(), glyphFor(alt.get(), u));
        if (w > cell * 1.02) alt = CfRef<CTFontRef>(CTFontCreateCopyWithAttributes(alt.get(), CTFontGetSize(main) * cell / w, nullptr, nullptr));
    }
    return alt;
}

// Fills glyph ids, fallbacks and natural advances from fonts[0] and the code page of the font.
void loadGlyphs(RealFont& rf, bool ui) {
    CTFontRef main = rf.ct();
    CGGlyph digits[10];
    bool haveDigits = false;
    if (ui) {
        for (int i = 0; i < 10; i++) digits[i] = glyphFor(main, char32_t('0' + i));
        tabularDigits(main, digits);
        haveDigits = true;
    }
    for (int i = 0; i < 256; i++) {
        u8 c = u8(i);
        char32_t u = rf.symbol ? uniSymbol(c) : rf.oem ? uniOem(c) : uniAnsi(c);
        rf.uni[i] = u;
        rf.gkind[i] = RealFont::Glyph::Blank;
        rf.nat[i] = 0;
        if (rf.oem && isBoxChar(c)) { rf.gkind[i] = RealFont::Glyph::Box; continue; }
        CGGlyph g = 0;
        int which = 0;
        if (rf.symbol || c >= 32) g = glyphFor(main, 0xF000u + c);      // symbol-encoded fonts
        if (g && !rf.symbol && glyphFor(main, u)) g = 0;                // an ordinary font with extra private characters
        if (!g && u) g = haveDigits && c >= '0' && c <= '9' ? digits[c - '0'] : glyphFor(main, u);
        if (!g && u) {
            CfRef<CTFontRef> alt = fallbackFont(main, u);
            if (alt && (g = glyphFor(alt.get(), u)) != 0) {
                size_t k = 0;
                while (k < rf.fonts.size() && !CFEqual(rf.fonts[k].get(), alt.get())) k++;
                if (k == rf.fonts.size()) {
                    if (k > 250) { g = 0; k = 0; } else rf.fonts.push_back(alt);
                }
                which = int(k);
            }
        }
        if (!g) continue;
        rf.gid[i] = g;
        rf.fontOf[i] = u8(which);
        rf.nat[i] = advanceOf(rf.fonts[size_t(which)].get(), g) * rf.hscale;
        rf.gkind[i] = u == ' ' || u == 0xA0 ? RealFont::Glyph::Blank : RealFont::Glyph::Normal;
    }
}

void setLines(RealFont& rf) {
    CTFontRef f = rf.ct();
    double pos = f ? -CTFontGetUnderlinePosition(f) : rf.em * 0.1, thick = f ? CTFontGetUnderlineThickness(f) : rf.em * 0.06;
    if (thick <= 0 || thick > rf.em * 0.2) thick = rf.em * 0.06;
    if (pos <= 0 || pos > rf.em * 0.4) pos = rf.em * 0.12;
    rf.underlineThick = thick;
    rf.underlineTop = pos - thick / 2;
    double xh = f ? CTFontGetXHeight(f) : 0;
    rf.strikeTop = (xh > 0 ? xh * 0.5 : rf.em * 0.26) + thick / 2;
}

void commonFlags(RealFont& rf, const LogFont& lf) {
    rf.tm.italic = lf.italic != 0;
    rf.tm.underlined = lf.underline != 0;
    rf.tm.struckOut = lf.strikeOut != 0;
    rf.angle = lf.escapement ? lf.escapement / 1800.0 * std::numbers::pi : 0;
}

int roundPos(double v) { return std::max(1, int(std::lround(v))); }

// Chooses the size of a classic face like the original mapper: the largest one that is not taller than
// the request, or the smallest one. Only far outside the range of the font files sizes scale smoothly.
ClassicSize chooseSize(const ClassicFace& cf, int req) {
    bool cell = req >= 0;
    int want = req == 0 ? 16 : std::abs(req);
    auto key = [&](const ClassicSize& s) { return cell && req != 0 ? s.height : s.em; };
    const ClassicSize* best = &cf.sizes[0];
    for (int i = 0; i < cf.count; i++) if (key(cf.sizes[i]) <= want) best = &cf.sizes[i];
    const ClassicSize& top = cf.sizes[cf.count - 1];
    double k = 1;
    if (cf.count > 1 && want < key(cf.sizes[0]) * 3 / 4) k = double(want) / key(cf.sizes[0]);
    else if (cf.count == 1 ? want >= 2 * key(top) : want > key(top) * 9 / 8) k = double(want) / key(top);
    if (k == 1) return *best;
    ClassicSize s = *best;
    s.height = roundPos(s.height * k);
    s.ascent = std::min(s.height, roundPos(s.ascent * k));
    s.em = roundPos(s.em * k);
    s.ave = roundPos(s.ave * k);
    s.max = std::max(s.ave, roundPos(s.max * k));
    s.text = int(s.text * k);
    return s;
}

RealFontPtr buildClassic(const ClassicFace& cf, const LogFont& lf, int devH, int devW) {
    auto rf = std::make_shared<RealFont>();
    ClassicSize s = chooseSize(cf, devH);
    bool bold = lf.weight >= 600 && cf.weight < 600, italic = lf.italic != 0;
    // The bitmap fonts of Windows only come in whole multiples of their width. The stock ANSI_VAR_FONT even asks for
    // a width that MS Sans Serif does not have.
    int stretch = std::max(1, devW / s.ave), ave = s.ave * stretch;
    commonFlags(*rf, lf);
    rf->em = s.em;
    rf->face = cf.name;
    rf->oem = cf.charSet == OEM_CHARSET || (cf.look == Look::Mono && lf.charSet == OEM_CHARSET);
    bool ui = cf.look == Look::System;
    bool fixed = cf.look == Look::Mono || cf.look == Look::Courier;
    if (ui) {
        double wdth = 100;
        CfRef<CTFontRef> f = uiFont(s.em, bold, italic, wdth);
        if (s.text && !bold) {
            double natural = textWidth(f.get(), kCorpus);
            if (natural > s.text) {
                double at80 = textWidth(uiFont(s.em, bold, italic, 80).get(), kCorpus);
                if (at80 < natural) wdth = std::max(75.0, 100 - 20 * (natural - s.text) / (natural - at80));
                f = uiFont(s.em, bold, italic, wdth);
            }
        }
        rf->fonts.push_back(f);
        rf->hscale = stretch;
    } else if (cf.look == Look::Serif) {
        const char* ps = bold ? (italic ? "TimesNewRomanPS-BoldItalicMT" : "TimesNewRomanPS-BoldMT") : italic ? "TimesNewRomanPS-ItalicMT" : "TimesNewRomanPSMT";
        rf->fonts.push_back(namedFont(ps, s.em));
        rf->hscale = stretch;
    } else if (cf.look == Look::Courier) {
        const char* ps = bold ? (italic ? "CourierNewPS-BoldItalicMT" : "CourierNewPS-BoldMT") : italic ? "CourierNewPS-ItalicMT" : "CourierNewPSMT";
        CfRef<CTFontRef> f = namedFont(ps, s.em);
        rf->fonts.push_back(f);
        rf->hscale = ave / advanceOf(f.get(), glyphFor(f.get(), 'M'));
    } else {
        double ratio = advanceOf(monoFont(100, bold, italic).get(), glyphFor(monoFont(100, bold, italic).get(), 'M')) / 100;
        double size = std::min(ave / ratio, s.height * 0.96);
        CfRef<CTFontRef> f = monoFont(size, bold, italic);
        rf->fonts.push_back(f);
        rf->hscale = ave / advanceOf(f.get(), glyphFor(f.get(), 'M'));
    }
    loadGlyphs(*rf, ui);
    setLines(*rf);

    if (fixed) {
        for (int i = 0; i < 256; i++) {
            rf->adv[i] = ave;
            if (rf->gkind[i] != RealFont::Glyph::Normal || rf->nat[i] <= 0) { rf->nat[i] = ave; continue; }
            rf->nat[i] = ave;
        }
    } else {
        // Integer widths: pick the rounding point that keeps running text at its natural width on average.
        double cut = 0.5;
        if (ui) {
            double bestErr = 1e9;
            for (int k = 0; k <= 30; k++) {
                double t = 0.35 + k * 0.01, err = 0;
                for (char ch : kCorpus) { double n = rf->nat[u8(ch)]; err += std::floor(n + t) - n; }
                err = std::abs(err) + std::abs(t - 0.5) * 0.1;
                if (err < bestErr) { bestErr = err; cut = t; }
            }
        }
        for (int i = 0; i < 256; i++) {
            if (rf->nat[i] <= 0) rf->nat[i] = rf->adv[i] = ave;
            else rf->adv[i] = std::max(1, int(std::floor(rf->nat[i] + cut)));
        }
    }
    TextMetrics& t = rf->tm;
    t.height = s.height;
    t.ascent = s.ascent;
    t.descent = s.height - s.ascent;
    t.internalLeading = std::max(0, s.height - s.em);
    t.aveCharWidth = ave;
    t.maxCharWidth = fixed ? ave : std::max(ave, int(std::lround(s.max * stretch)));
    t.weight = cf.weight >= 600 ? cf.weight : bold ? 700 : 400;
    t.pitchAndFamily = cf.pitchAndFamily;
    t.charSet = rf->oem ? u8(OEM_CHARSET) : cf.charSet;
    if (rf->oem) t.firstChar = 0;
    return rf;
}

struct Os2 { bool ok = false; int winAscent = 0, winDescent = 0, avg = 0, weight = 400; };
int be16(const std::vector<u8>& t, size_t o) { return o + 1 < t.size() ? t[o] << 8 | t[o + 1] : 0; }
int bes16(const std::vector<u8>& t, size_t o) { return s16(be16(t, o)); }
Os2 readOs2(const RealFont& rf) {
    std::vector<u8> t = fontTable(rf, "OS/2");
    Os2 o;
    if (t.size() < 78) return o;
    o.ok = true;
    o.avg = bes16(t, 2);
    o.weight = be16(t, 4);
    o.winAscent = be16(t, 74);
    o.winDescent = be16(t, 76);
    return o;
}

// Exact cell extents for one size from the VDMX table, as the Windows rasteriser uses them.
bool vdmx(const RealFont& rf, int ppem, int& ascent, int& descent) {
    std::vector<u8> t = fontTable(rf, "VDMX");
    if (t.size() < 6) return false;
    int ratios = be16(t, 4);
    for (int i = 0; i < ratios; i++) {
        size_t r = 6 + size_t(i) * 4;
        if (r + 4 > t.size()) return false;
        int x = t[r + 1], y0 = t[r + 2], y1 = t[r + 3];
        if (!((x == 0 && y0 == 0 && y1 == 0) || (x && y0 <= x && y1 >= x))) continue;   // square pixels
        size_t g = size_t(be16(t, 6 + size_t(ratios) * 4 + size_t(i) * 2));
        int recs = be16(t, g);
        for (int k = 0; k < recs; k++) {
            size_t e = g + 4 + size_t(k) * 6;
            if (e + 6 > t.size()) return false;
            if (be16(t, e) == ppem) { ascent = bes16(t, e + 2); descent = -bes16(t, e + 4); return ascent > 0 && descent >= 0; }
        }
        return false;
    }
    return false;
}

// Hinted advance widths of one size, when the font carries them.
bool hdmxWidths(const RealFont& rf, int ppem, std::vector<u8>& out) {
    std::vector<u8> t = fontTable(rf, "hdmx");
    if (t.size() < 8) return false;
    size_t recs = size_t(be16(t, 2)), size = size_t(be16(t, 4)) << 16 | size_t(be16(t, 6));
    if (size < 3) return false;
    for (size_t i = 0; i < recs; i++) {
        size_t at = 8 + i * size;
        if (at + size > t.size()) return false;
        if (t[at] == ppem) { out.assign(t.begin() + long(at) + 2, t.begin() + long(at + size)); return true; }
    }
    return false;
}

// TrueType rules: the cell comes from the font's own Windows metrics.
RealFontPtr buildOutline(const MacFamily& fam, const std::string& reported, const LogFont& lf, int devH, int devW, int dpi, u8 familyHint) {
    const MacFace* mf = pickFace(fam, lf.weight, lf.italic != 0);
    if (!mf) return nullptr;
    auto rf = std::make_shared<RealFont>();
    commonFlags(*rf, lf);
    rf->trueType = true;
    rf->face = reported;
    rf->fonts.push_back(CfRef<CTFontRef>(CTFontCreateWithFontDescriptor(mf->desc.get(), 1000, nullptr)));
    if (!rf->ct()) return nullptr;
    std::string low = lowerStr(reported);
    bool symbolName = low == "symbol";
    rf->symbol = symbolName || low == "wingdings" || low == "wingdings 2" || low == "wingdings 3" || low == "webdings" || low == "zapf dingbats" ||
                 (glyphFor(rf->ct(), 0xF041) && !glyphFor(rf->ct(), 'A'));

    Os2 os2 = readOs2(*rf);
    double upem = CTFontGetUnitsPerEm(rf->ct());
    double wa = os2.ok ? os2.winAscent / upem : 0, wd = os2.ok ? os2.winDescent / upem : 0;
    double ha = CTFontGetAscent(rf->ct()) / 1000, hd = CTFontGetDescent(rf->ct()) / 1000, gap = CTFontGetLeading(rf->ct()) / 1000;
    if (wa + wd < 0.8 || wa + wd > 2) { wa = ha; wd = hd; }
    if (symbolName) { wa = 1.005; wd = 0.220; }              // cell of the Windows Symbol font
    rf->winAscent = wa;
    rf->winDescent = wd;
    auto cellAt = [&](int em, int& a, int& d) {
        if (symbolName || !vdmx(*rf, em, a, d)) { a = std::max(1, int(std::lround(wa * em))); d = int(std::lround(wd * em)); }
    };
    int em, a = 0, d = 0;
    if (devH > 0) {
        em = std::max(1, int(devH / (wa + wd) + 1));
        do cellAt(em, a, d); while (a + d > devH && --em > 1);
        if (em <= 1) { em = 1; cellAt(em, a, d); }
    } else {
        em = devH < 0 ? -devH : std::max(1, (12 * dpi + 36) / 72);
        cellAt(em, a, d);
    }
    em = std::min(em, 4000);
    rf->em = em;
    CGAffineTransform slant = CGAffineTransformMake(1, 0, 0.2126, 1, 0, 0);
    bool fakeItalic = lf.italic && !mf->italic;
    rf->fonts[0] = CfRef<CTFontRef>(CTFontCreateWithFontDescriptor(mf->desc.get(), em, fakeItalic ? &slant : nullptr));
    rf->synthBold = lf.weight >= 600 && mf->weight < 0.25;

    double aveUnits = os2.ok && os2.avg > 0 ? os2.avg / upem : 0;
    if (aveUnits <= 0) aveUnits = textWidth(rf->ct(), "abcdefghijklmnopqrstuvwxyz ") / 27 / em;
    double ave = std::max(1.0, aveUnits * em);
    if (devW) rf->hscale = devW / ave;
    loadGlyphs(*rf, false);
    setLines(*rf);

    std::vector<u8> hd2;
    bool device = !devW && dpi < 150 && !fakeItalic && !rf->synthBold && hdmxWidths(*rf, em, hd2);
    double extra = rf->synthBold ? std::max(1.0, em / 24.0) : 0;
    int aveInt = devW ? devW : roundPos(ave);
    for (int i = 0; i < 256; i++) {
        if (rf->nat[i] <= 0) { rf->nat[i] = rf->adv[i] = i < 32 ? roundPos(rf->nat[32]) : aveInt; continue; }
        rf->nat[i] += extra;
        rf->adv[i] = device && rf->fontOf[i] == 0 && rf->gid[i] < hd2.size() ? std::max<int>(1, hd2[rf->gid[i]]) : roundPos(rf->nat[i]);
    }
    std::vector<u8> hhea = fontTable(*rf, "hhea");
    double maxUnits = hhea.size() >= 12 ? be16(hhea, 10) / upem : 1.0;

    TextMetrics& t = rf->tm;
    t.ascent = a;
    t.descent = d;
    t.height = a + d;
    t.internalLeading = std::max(0, t.height - em);
    t.externalLeading = std::max(0, int(std::lround((gap - ((wa + wd) - (ha + hd))) * em)));
    t.aveCharWidth = aveInt;
    t.maxCharWidth = std::max(aveInt, roundPos(maxUnits * em * rf->hscale));
    t.weight = rf->synthBold ? 700 : mf->weight >= 0.25 ? 700 : lf.weight > 0 && lf.weight < 350 && mf->weight < -0.1 ? 300 : 400;
    CTFontSymbolicTraits st = CTFontGetSymbolicTraits(rf->ct());
    bool fixed = st & kCTFontTraitMonoSpace;
    u8 fam8 = familyHint;
    if (!fam8) {
        u32 cls = (st >> 28) & 15;
        fam8 = rf->symbol ? u8(FF_DECORATIVE) : fixed ? u8(FF_MODERN) : cls == 10 ? u8(FF_SCRIPT) : cls >= 1 && cls <= 7 ? u8(FF_ROMAN) : u8(FF_SWISS);
        if (symbolName) fam8 = FF_ROMAN;
    }
    t.pitchAndFamily = u8(fam8 | (fixed ? 0 : TMPF_FIXED_PITCH) | TMPF_VECTOR | TMPF_TRUETYPE);
    t.charSet = rf->symbol ? u8(SYMBOL_CHARSET) : u8(ANSI_CHARSET);
    t.firstChar = rf->symbol ? 32 : 30;
    t.defaultChar = 31;
    return rf;
}

// A request for "some fixed pitch font": the native monospaced face in the cell of Courier New.
RealFontPtr buildAnyFixed(const LogFont& lf, int devH, int devW, int dpi) {
    constexpr double wa = 0.833, wd = 0.300;
    auto rf = std::make_shared<RealFont>();
    commonFlags(*rf, lf);
    int em = devH > 0 ? std::max(1, int(devH / (wa + wd))) : devH < 0 ? -devH : std::max(1, (12 * dpi + 36) / 72);
    bool bold = lf.weight >= 600, italic = lf.italic != 0;
    int ave = devW ? devW : roundPos(em * 0.6);
    CfRef<CTFontRef> probe = monoFont(100, bold, italic);
    double ratio = advanceOf(probe.get(), glyphFor(probe.get(), 'M')) / 100;
    double size = std::min(ave / ratio, em * 1.05);
    rf->fonts.push_back(monoFont(size, bold, italic));
    rf->hscale = ave / (ratio * size);
    rf->em = em;
    rf->face = "Courier New";
    rf->trueType = true;
    rf->winAscent = wa;
    rf->winDescent = wd;
    rf->oem = lf.charSet == OEM_CHARSET;
    loadGlyphs(*rf, false);
    setLines(*rf);
    for (int i = 0; i < 256; i++) { rf->adv[i] = ave; rf->nat[i] = ave; }
    TextMetrics& t = rf->tm;
    t.ascent = roundPos(wa * em);
    t.descent = roundPos(wd * em);
    t.height = t.ascent + t.descent;
    t.internalLeading = std::max(0, t.height - em);
    t.aveCharWidth = t.maxCharWidth = ave;
    t.weight = bold ? 700 : 400;
    t.pitchAndFamily = FF_MODERN | TMPF_VECTOR | TMPF_TRUETYPE;
    t.charSet = rf->oem ? u8(OEM_CHARSET) : u8(ANSI_CHARSET);
    t.firstChar = 30;
    t.defaultChar = 31;
    return rf;
}

// ---- fonts installed by programs -----------------------------------------------------------------
struct FontFile { int uses = 0; std::vector<fnt::FontPtr> fnts; std::string hostPath; int outlines = 0; };
std::map<std::string, FontFile>& fontFiles() { static std::map<std::string, FontFile> m; return m; }

template <class F> void eachFnt(F f) { for (auto& [k, ff] : fontFiles()) for (const fnt::FontPtr& p : ff.fnts) f(p); }

RealFontPtr buildFnt(const std::string& face, const LogFont& lf, int devH, int devW, int dpi) {
    int want = devH == 0 ? (12 * dpi + 36) / 72 : std::abs(devH);
    fnt::FontPtr best;
    int bestMul = 1;
    double bestCost = 1e18;
    eachFnt([&](const fnt::FontPtr& f) {
        if (text::icmp(f->face, face) != 0) return;
        int v = std::max(1, devH > 0 ? f->height : f->height - f->internalLeading);
        int mul = 1;
        double cost = 0;
        if (!f->vector) {
            if (lf.quality != PROOF_QUALITY || dpi > 150) mul = std::clamp(want / v, 1, dpi > 150 ? 64 : 8);
            int got = v * mul;
            cost = got > want ? (got - want) * 8.0 + 4 : (want - got);
            cost += (mul - 1) * 0.5;
        }
        cost += std::abs((lf.weight ? lf.weight : 400) - f->weight) / 200.0;
        if ((lf.italic != 0) != f->italic) cost += f->italic ? 8 : 0.5;
        if (lf.charSet != f->charSet && lf.charSet != 1) cost += 0.2;
        if (cost < bestCost) { bestCost = cost; best = f; bestMul = mul; }
    });
    if (!best) return nullptr;
    const fnt::Font& f = *best;
    auto rf = std::make_shared<RealFont>();
    commonFlags(*rf, lf);
    rf->bits = best;
    rf->face = f.face;
    rf->synthBold = lf.weight >= 600 && f.weight < 600;
    rf->shear = lf.italic && !f.italic;
    TextMetrics& t = rf->tm;
    double kx, ky;
    if (f.vector) {
        rf->kind = RealFont::Kind::Stroke;
        ky = double(want) / std::max(1, devH > 0 ? f.height : f.height - f.internalLeading);
        kx = devW ? double(devW) / std::max(1, f.aveWidth) : ky * f.vertRes / f.horizRes;
        rf->strokeX = kx;
        rf->strokeY = ky;
        for (int i = 0; i < 256; i++) { rf->nat[i] = f.width(u8(i)) * kx; rf->adv[i] = std::max(0, int(std::lround(rf->nat[i]))); }
        rf->nat[0] = rf->adv[0];
    } else {
        rf->kind = RealFont::Kind::Raster;
        rf->mulY = bestMul;
        rf->mulX = devW ? std::max(1, devW / std::max(1, f.aveWidth)) : bestMul;
        kx = rf->mulX;
        ky = rf->mulY;
        for (int i = 0; i < 256; i++) rf->nat[i] = rf->adv[i] = f.width(u8(i)) * rf->mulX + (rf->synthBold ? 1 : 0);
    }
    t.height = roundPos(f.height * ky);
    t.ascent = std::min(t.height, roundPos(f.ascent * ky));
    t.descent = t.height - t.ascent;
    t.internalLeading = int(std::lround(f.internalLeading * ky));
    t.externalLeading = int(std::lround(f.externalLeading * ky));
    t.aveCharWidth = roundPos(f.aveWidth * kx);
    t.maxCharWidth = roundPos(f.maxWidth * kx) + (rf->synthBold && !f.vector ? 1 : 0);
    t.weight = rf->synthBold ? 700 : f.weight;
    t.italic = t.italic || f.italic;
    t.underlined = t.underlined || f.underline;
    t.struckOut = t.struckOut || f.strikeOut;
    t.firstChar = f.first;
    t.lastChar = f.last;
    t.defaultChar = u8(f.first + f.defChar);
    t.breakChar = u8(f.first + f.breakChar);
    t.pitchAndFamily = u8(f.pitchAndFamily | (f.vector ? TMPF_VECTOR : 0));
    t.charSet = f.charSet;
    rf->em = std::max(1, t.height - t.internalLeading);
    rf->oem = f.charSet == OEM_CHARSET;
    rf->underlineThick = std::max(1.0, std::floor(ky));
    rf->underlineTop = std::min<double>(t.descent > 1 ? 1 : 0, t.descent) * (f.vector ? 1 : ky);
    rf->strikeTop = std::round((t.ascent - t.internalLeading) * 0.4) + rf->underlineThick / 2;
    return rf;
}

const ClassicFace* classic(const std::string& face) {
    for (const ClassicFace& c : kClassic) if (text::icmp(c.name, face) == 0) return &c;
    return nullptr;
}

RealFontPtr outlineByName(const std::string& face, const std::string& reported, const LogFont& lf, int h, int w, int dpi, u8 hint = 0) {
    MacFamily* f = family(face);
    return f ? buildOutline(*f, reported, lf, h, w, dpi, hint) : nullptr;
}

RealFontPtr mapFont(const LogFont& lf, int h, int w, int dpi) {
    std::string face = trimmed(lf.face);
    bool screen = dpi < 150;
    if (!face.empty()) {
        if (RealFontPtr r = buildFnt(face, lf, h, w, dpi)) return r;
        if (screen) if (const ClassicFace* c = classic(face)) return buildClassic(*c, lf, h, w);
        if (RealFontPtr r = outlineByName(face, text::fromUtf8(family(face) ? family(face)->name : face), lf, h, w, dpi)) return r;
        for (const Alias& a : kAliases)
            if (text::icmp(a.from, face) == 0)
                if (RealFontPtr r = outlineByName(a.to, a.from, lf, h, w, dpi)) return r;
        // "Arial Bold" or "Futura Medium" instead of family plus style
        size_t cut = face.rfind(' ');
        if (cut != std::string::npos && family(face.substr(0, cut))) {
            MacFamily* fam = family(face.substr(0, cut));
            for (const MacFace& m : fam->faces)
                if (text::icmp(m.fullName, face) == 0) {
                    MacFamily one{fam->name, {m}, true};
                    if (RealFontPtr r = buildOutline(one, m.fullName, lf, h, w, dpi, 0)) return r;
                }
        }
    }
    if (lf.charSet == SYMBOL_CHARSET) if (RealFontPtr r = outlineByName("Symbol", "Symbol", lf, h, w, dpi)) return r;
    if (lf.charSet == OEM_CHARSET && screen) return buildClassic(*classic("Terminal"), lf, h, w);
    u8 fam = familyBits(lf.pitchAndFamily), pitch = lf.pitchAndFamily & 3;
    const char* to = "Arial";
    if (pitch == FIXED_PITCH || fam == FF_MODERN) {
        if (screen) return buildAnyFixed(lf, h, w, dpi);
        to = "Courier New";
    } else if (fam == FF_ROMAN) {
        to = "Times New Roman";
    } else if (fam == FF_SCRIPT) {
        to = "Snell Roundhand";
    } else if (screen && face.empty()) {
        return buildClassic(*classic("MS Sans Serif"), lf, h, w);
    }
    if (RealFontPtr r = outlineByName(to, to, lf, h, w, dpi)) return r;
    if (RealFontPtr r = outlineByName("Helvetica", "Arial", lf, h, w, dpi)) return r;
    return buildClassic(*classic("MS Sans Serif"), lf, h, w);
}

std::unordered_map<std::string, RealFontPtr>& realCache() { static std::unordered_map<std::string, RealFontPtr> m; return m; }

int boundedAbs(int v, int limit) { return std::min(std::abs(v), limit); }

}  // namespace

std::u32string cp437() { std::u32string s; for (int i = 0; i < 256; i++) s += uniOem(u8(i)); return s; }

std::vector<u8> fontTable(const RealFont& rf, const char tag[5]) {
    std::vector<u8> out;
    if (!rf.ct()) return out;
    u32 t = u32(u8(tag[0])) << 24 | u32(u8(tag[1])) << 16 | u32(u8(tag[2])) << 8 | u8(tag[3]);
    CfRef<CFDataRef> d(CTFontCopyTable(rf.ct(), t, kCTFontTableOptionNoOptions));
    if (d) out.assign(CFDataGetBytePtr(d.get()), CFDataGetBytePtr(d.get()) + CFDataGetLength(d.get()));
    return out;
}

void fontsChanged() { g_generation++; realCache().clear(); }

RealFontPtr realizeAt(const LogFont& lf, int devHeight, int devWidth, int dpi) {
    devHeight = devHeight < 0 ? -boundedAbs(devHeight, 4000) : boundedAbs(devHeight, 6000);
    devWidth = boundedAbs(devWidth, 4000);
    std::string key = lowerStr(lf.face);
    int nums[] = {devHeight, devWidth, dpi, lf.escapement, lf.weight, lf.italic, lf.underline, lf.strikeOut, lf.charSet, lf.pitchAndFamily, lf.quality};
    key.append(1, '\0');
    key.append(reinterpret_cast<const char*>(nums), sizeof nums);
    auto& cache = realCache();
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    @autoreleasepool {
        RealFontPtr r = mapFont(lf, devHeight, devWidth, dpi);
        r->generation = g_generation;
        if (cache.size() >= 400) cache.clear();
        cache.emplace(std::move(key), r);
        return r;
    }
}

RealFontPtr realize(const Dc& dc) {
    static const LogFont kDefault = [] { LogFont l; l.height = 16; l.weight = 700; l.face = "System"; return l; }();
    // Printers have no System font. Drivers put their built-in one in its place, and that is Courier:
    // Notepad and others print with it unasked and count on its columns.
    static const LogFont kPaper = [] { LogFont l; l.height = 16; l.weight = 400; l.pitchAndFamily = 0x31; l.face = "Courier New"; return l; }();
    Font* f = fontPtr(dc.s.font);
    bool printer = dc.dpiY >= 150;
    const LogFont& lf = printer && (!f || (f->stock && f->lf.face == "System")) ? kPaper : f ? f->lf : kDefault;
    int h = lf.height, w = lf.width;
    if (printer && (!f || f->stock)) {
        h = -(10 * dc.dpiY + 36) / 72;       // stock fonts are screen sizes; use 10 points on paper
        w = 0;
    } else {
        if (h) { int a = std::max(1, std::abs(scaleY(dc, std::abs(h)))); h = h < 0 ? -a : a; }
        if (w) w = std::max(1, std::abs(scaleX(dc, std::abs(w))));
    }
    if (!f) return realizeAt(lf, h, w, dc.dpiY);
    int key = int(u32(u16(h)) | u32(w & 0x7FFF) << 16 | (printer ? 0x80000000u : 0u));
    auto it = f->cache.find(key);
    if (it != f->cache.end() && it->second->generation == g_generation) return it->second;
    RealFontPtr r = realizeAt(lf, h, w, dc.dpiY);
    if (f->cache.size() > 32) f->cache.clear();
    f->cache[key] = r;
    return r;
}

// ---- LOGFONT and TEXTMETRIC in guest layout ------------------------------------------------------
LogFont readLogFont(FarPtr p) {
    const u8* b = mem::ptr(p, 18);
    auto w = [&](int o) { return s16(b[o] | b[o + 1] << 8); };
    LogFont l;
    l.height = w(0); l.width = w(2); l.escapement = w(4); l.orientation = w(6); l.weight = w(8);
    l.italic = b[10]; l.underline = b[11]; l.strikeOut = b[12]; l.charSet = b[13];
    l.outPrecision = b[14]; l.clipPrecision = b[15]; l.quality = b[16]; l.pitchAndFamily = b[17];
    for (int i = 0; i < 32 && mem::valid(p + (18 + i)); i++) {   // programs pass blocks cut off after the name
        char c = char(mem::rd8(p + (18 + i)));
        if (!c) break;
        if (i < 31) l.face += c;
    }
    return l;
}
void encodeLogFont(const LogFont& l, u8 o[50]) {
    std::memset(o, 0, 50);
    auto w = [&](int at, int v) { o[at] = u8(v); o[at + 1] = u8(v >> 8); };
    w(0, l.height); w(2, l.width); w(4, l.escapement); w(6, l.orientation); w(8, l.weight);
    o[10] = l.italic; o[11] = l.underline; o[12] = l.strikeOut; o[13] = l.charSet;
    o[14] = l.outPrecision; o[15] = l.clipPrecision; o[16] = l.quality; o[17] = l.pitchAndFamily;
    std::memcpy(o + 18, l.face.data(), std::min<size_t>(l.face.size(), 31));
}
void encodeTextMetric(const TextMetrics& t, int dpiX, int dpiY, u8 o[31]) {
    auto w = [&](int at, int v) { v = std::clamp(v, -32768, 32767); o[at] = u8(v); o[at + 1] = u8(v >> 8); };
    w(0, t.height); w(2, t.ascent); w(4, t.descent); w(6, t.internalLeading); w(8, t.externalLeading);
    w(10, t.aveCharWidth); w(12, t.maxCharWidth); w(14, t.weight);
    o[16] = t.italic ? 0xFF : 0; o[17] = t.underlined ? 0xFF : 0; o[18] = t.struckOut ? 0xFF : 0;
    o[19] = t.firstChar; o[20] = t.lastChar; o[21] = t.defaultChar; o[22] = t.breakChar;
    o[23] = t.pitchAndFamily; o[24] = t.charSet;
    w(25, t.overhang); w(27, dpiX); w(29, dpiY);
}

// ---- enumeration ---------------------------------------------------------------------------------
std::vector<std::string> enumFamilies(bool printer) {
    std::vector<std::string> out;
    auto add = [&](const std::string& n) {
        if (n.size() > 31) return;
        for (const std::string& o : out) if (text::icmp(o, n) == 0) return;
        out.push_back(n);
    };
    auto addMac = [&](const char* n) { if (MacFamily* f = family(n)) add(text::fromUtf8(f->name)); };
    if (!printer) {
        for (const ClassicFace& c : kClassic) if (c.listed) add(c.name);
        eachFnt([&](const fnt::FontPtr& f) { add(f->face); });
    }
    for (const char* n : {"Arial", "Courier New", "Times New Roman", "Symbol", "Wingdings"}) addMac(n);
    for (const char* n : {"Modern", "Roman", "Script"}) add(n);
    // Fonts the program brought along, then a selection of the Mac's own.
    for (auto& [k, ff] : fontFiles()) {
        if (ff.hostPath.empty()) continue;
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:ff.hostPath.c_str()]];
        CfRef<CFArrayRef> ds(CTFontManagerCreateFontDescriptorsFromURL((__bridge CFURLRef)url));
        for (CFIndex i = 0, n = ds ? CFArrayGetCount(ds.get()) : 0; i < n; i++) {
            auto d = static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(ds.get(), i));
            CfRef<CFStringRef> fam(static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(d, kCTFontFamilyNameAttribute)));
            add(text::fromUtf8(cfUtf8(fam.get())));
        }
    }
    for (const char* n : kCurated) addMac(n);
    return out;
}

std::vector<FontFace> enumFaces(const std::string& name, int dpi, bool familiesOnly) {
    std::vector<FontFace> out;
    bool screen = dpi < 150;
    auto push = [&](RealFontPtr rf, u16 type, std::string full, std::string style) {
        FontFace e;
        e.tm = rf->tm;
        e.lf.height = s16(rf->tm.height);
        e.lf.width = s16(rf->tm.aveCharWidth);
        e.lf.weight = s16(rf->tm.weight);
        e.lf.italic = rf->tm.italic ? 0xFF : 0;
        e.lf.charSet = rf->tm.charSet;
        e.lf.outPrecision = type == TRUETYPE_FONTTYPE ? u8(OUT_STROKE_PRECIS) : u8(OUT_STRING_PRECIS);
        e.lf.clipPrecision = CLIP_STROKE_PRECIS;
        e.lf.quality = DRAFT_QUALITY;
        e.lf.pitchAndFamily = u8((rf->tm.pitchAndFamily & 0xF0) | (rf->tm.pitchAndFamily & TMPF_FIXED_PITCH ? VARIABLE_PITCH : FIXED_PITCH));
        e.lf.face = rf->face;
        e.type = type;
        e.fullName = full.empty() ? rf->face : std::move(full);
        e.style = std::move(style);
        if (type == TRUETYPE_FONTTYPE) {
            double upem = CTFontGetUnitsPerEm(rf->ct());
            e.ntmFlags = (rf->tm.italic ? NTM_ITALIC : 0) | (rf->tm.weight >= 600 ? NTM_BOLD : 0);
            if (!e.ntmFlags) e.ntmFlags = NTM_REGULAR;
            e.emUnits = u16(upem);
            e.cellHeight = u16(std::lround((rf->winAscent + rf->winDescent) * upem));
            e.avgWidth = u16(std::max(0, readOs2(*rf).avg));
        }
        out.push_back(std::move(e));
    };
    LogFont lf;
    lf.weight = 400;
    lf.face = name;
    bool isFnt = false;
    std::vector<fnt::FontPtr> loaded;
    eachFnt([&](const fnt::FontPtr& f) { if (text::icmp(f->face, name) == 0) { isFnt = true; loaded.push_back(f); } });
    if (isFnt) {
        std::sort(loaded.begin(), loaded.end(), [](auto& a, auto& b) { return a->height < b->height; });
        for (const fnt::FontPtr& f : loaded) {
            lf.weight = s16(f->weight);
            lf.italic = f->italic;
            lf.charSet = f->charSet;
            push(realizeAt(lf, f->height, 0, 96), f->vector ? 0 : u16(RASTER_FONTTYPE), "", "");
            if (familiesOnly) break;
        }
        return out;
    }
    if (const ClassicFace* c = screen ? classic(name) : nullptr) {
        for (int i = 0; i < c->count; i++) {
            const ClassicSize& s = c->sizes[familiesOnly ? std::min(c->count - 1, c->count / 3) : i];
            lf.weight = s16(c->weight);
            lf.charSet = c->charSet;
            push(realizeAt(lf, s.height, 0, 96), RASTER_FONTTYPE, "", "");
            if (familiesOnly) break;
        }
        return out;
    }
    int size = -((32 * dpi + 48) / 96);
    MacFamily* fam = family(name);
    bool stroke = false;
    if (!fam) {
        for (const Alias& a : kAliases) if (text::icmp(a.from, name) == 0) { fam = family(a.to); stroke = text::icmp(name, "Modern") == 0 || text::icmp(name, "Roman") == 0 || text::icmp(name, "Script") == 0; }
        if (!fam) return out;
    }
    for (int k = 0; k < 4; k++) {
        lf.weight = k & 2 ? 700 : 400;
        lf.italic = k & 1;
        const MacFace* m = pickFace(*fam, lf.weight, lf.italic != 0);
        if (!m) break;
        if (k && (m->italic != (lf.italic != 0) || (m->weight >= 0.25) != (lf.weight == 700))) continue;   // no such style
        RealFontPtr rf = realizeAt(lf, size, 0, dpi);
        if (stroke) { push(rf, 0, "", ""); break; }
        push(rf, TRUETYPE_FONTTYPE, m->fullName, m->style.empty() ? std::string("Regular") : m->style);
        if (familiesOnly) break;
    }
    return out;
}

int addFontFile(const std::vector<u8>& bytes, const std::string& key, const std::string& hostPath) {
    auto it = fontFiles().find(key);
    if (it != fontFiles().end()) { it->second.uses++; return int(it->second.fnts.size()) + it->second.outlines; }
    FontFile ff;
    ff.uses = 1;
    ff.fnts = fnt::parseLibrary(bytes.data(), bytes.size());
    if (ff.fnts.empty() && bytes.size() > 12 && !hostPath.empty()) {
        u32 tag = u32(bytes[0]) << 24 | u32(bytes[1]) << 16 | u32(bytes[2]) << 8 | bytes[3];
        if (tag == 0x00010000 || tag == 'true' || tag == 'OTTO' || tag == 'ttcf') {
            NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:hostPath.c_str()]];
            CfRef<CFArrayRef> ds(CTFontManagerCreateFontDescriptorsFromURL((__bridge CFURLRef)url));
            ff.outlines = ds ? int(CFArrayGetCount(ds.get())) : 0;
            if (ff.outlines) {
                CFErrorRef err = nullptr;
                if (!CTFontManagerRegisterFontsForURL((__bridge CFURLRef)url, kCTFontManagerScopeProcess, &err)) {
                    // Already installed on this Mac: usable without registering.
                    if (err) CFRelease(err);
                } else {
                    ff.hostPath = hostPath;
                }
            }
        }
    }
    int n = int(ff.fnts.size()) + ff.outlines;
    if (!n) return 0;
    fontFiles().emplace(key, std::move(ff));
    fontsChanged();
    return n;
}

bool removeFontFile(const std::string& key) {
    auto it = fontFiles().find(key);
    if (it == fontFiles().end()) return false;
    if (--it->second.uses > 0) return true;
    if (!it->second.hostPath.empty()) {
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:it->second.hostPath.c_str()]];
        CTFontManagerUnregisterFontsForURL((__bridge CFURLRef)url, kCTFontManagerScopeProcess, nullptr);
    }
    fontFiles().erase(it);
    fontsChanged();
    return true;
}

// ---- glyph masks ---------------------------------------------------------------------------------
const GlyphMask& RealFont::mask(u8 c, int scale, int quarter, bool mono) {
    u32 key = c | u32(quarter & 3) << 8 | u32(mono) << 10 | u32(scale) << 12;
    auto it = masks_.find(key);
    if (it != masks_.end()) return it->second;
    if (maskBytes_ > (12u << 20)) { masks_.clear(); maskBytes_ = 0; }
    GlyphMask m;
    switch (kind) {
        case Kind::Raster: m = buildRaster(c, scale); break;
        case Kind::Stroke: m = buildStroke(c, scale, mono); break;
        case Kind::Outline: m = gkind[c] == Glyph::Box ? buildBox(c, scale) : gkind[c] == Glyph::Normal ? buildOutline(c, scale, quarter, mono) : GlyphMask{}; break;
    }
    maskBytes_ += m.a.size() + sizeof(GlyphMask);
    return masks_.emplace(key, std::move(m)).first->second;
}

GlyphMask RealFont::buildOutline(u8 c, int scale, int quarter, bool mono) const {
    GlyphMask m;
    CTFontRef f = fonts[fontOf[c]].get();
    CGGlyph g = gid[c];
    CGRect bb = CTFontGetBoundingRectsForGlyphs(f, kCTFontOrientationHorizontal, &g, nullptr, 1);
    if (CGRectIsNull(bb) || bb.size.width <= 0 || bb.size.height <= 0) return m;
    const double stroke = synthBold ? std::max(1.0, em / 24.0) : 0;
    double sx = scale * hscale, sy = scale, phase = quarter / 4.0;
    const bool fit = mono && em * scale < 32;
    if (fit) {                               // small one-bit text: lower case letters get a whole number of rows
        double xh = CTFontGetXHeight(f) * sy;
        if (xh > 2) sy *= std::clamp(std::round(xh) / xh, 0.88, 1.12);
    }
    const double widest = fit ? sx * 1.1 : sx;
    int x0 = int(std::floor(std::min(bb.origin.x * sx, bb.origin.x * widest) + phase)) - 2;
    int x1 = int(std::ceil((CGRectGetMaxX(bb) + stroke) * widest + phase)) + 2;
    int y0 = int(std::floor((bb.origin.y - stroke) * sy)) - 2, y1 = int(std::ceil((CGRectGetMaxY(bb) + stroke) * sy)) + 2;
    m.w = x1 - x0;
    m.h = y1 - y0;
    if (m.w <= 0 || m.h <= 0 || m.w > 16000 || m.h > 16000) return GlyphMask{};
    m.left = x0;
    m.top = -y1;
    m.a.assign(size_t(m.w) * size_t(m.h), 0);
    CGContextRef ctx = CGBitmapContextCreate(m.a.data(), size_t(m.w), size_t(m.h), 8, size_t(m.w), nullptr, kCGImageAlphaOnly);
    if (!ctx) return GlyphMask{};
    // Same stem weight as text drawn by AppKit; the user's font smoothing setting is honoured by CoreGraphics.
    CGContextSetAllowsFontSmoothing(ctx, true);
    CGContextSetShouldSmoothFonts(ctx, !mono && em * scale < 100);
    CGContextSetAllowsFontSubpixelPositioning(ctx, true);
    CGContextSetShouldSubpixelPositionFonts(ctx, true);
    CGContextSetAllowsFontSubpixelQuantization(ctx, false);
    CGContextSetShouldSubpixelQuantizeFonts(ctx, false);
    auto render = [&](double sxNow, double phaseNow) {
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, -x0 + phaseNow, -y0);
        CGContextScaleCTM(ctx, sxNow, sy);
        CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);
        if (stroke > 0) {
            CGContextSetTextDrawingMode(ctx, kCGTextFillStroke);
            CGContextSetLineWidth(ctx, stroke);
            CGContextTranslateCTM(ctx, stroke / 2, 0);
        }
        CGPoint zero = CGPointZero;
        CTFontDrawGlyphs(f, &g, &zero, 1, ctx);
        CGContextRestoreGState(ctx);
    };
    if (!fit) {
        render(sx, phase);
    } else {
        // Shift and stretch the glyph a little until its stems fall on whole pixels.
        std::vector<u8> best;
        double bestCost = 1e9;
        for (double stretch : {1.0, 0.96, 1.04, 0.92, 1.08})
            for (int k = -3; k <= 4; k++) {
                std::fill(m.a.begin(), m.a.end(), u8(0));
                render(sx * stretch, k / 8.0);
                double vague = 0, ink = 1;
                for (u8 v : m.a) { vague += std::min<int>(v, 255 - v); ink += v; }
                double cost = vague / ink + std::abs(stretch - 1) * 0.5 + std::abs(k) * 0.004;
                if (cost < bestCost) { bestCost = cost; best = m.a; }
            }
        m.a = std::move(best);
    }
    CGContextRelease(ctx);
    if (mono) {                              // serif faces have hairlines that would vanish at half coverage
        u32 cls = CTFontGetSymbolicTraits(f) >> kCTFontClassMaskShift & 15;
        const u8 limit = fit && cls >= 1 && cls <= 7 ? 72 : 112;
        for (u8& v : m.a) v = v >= limit ? 255 : 0;
    }
    // Trim empty margins so that blending touches as little as possible.
    auto rowEmpty = [&](int y) { const u8* r = &m.a[size_t(y) * size_t(m.w)]; return std::all_of(r, r + m.w, [](u8 v) { return v == 0; }); };
    int top = 0, bottom = m.h;
    while (top < bottom && rowEmpty(top)) top++;
    while (bottom > top && rowEmpty(bottom - 1)) bottom--;
    if (top == bottom) return GlyphMask{};
    if (top || bottom != m.h) {
        m.a = std::vector<u8>(m.a.begin() + long(top) * m.w, m.a.begin() + long(bottom) * m.w);
        m.h = bottom - top;
        m.top += top;
    }
    return m;
}

GlyphMask RealFont::buildRaster(u8 c, int scale) const {
    GlyphMask m;
    int gw = bits->width(c), gh = bits->height;
    int bold = synthBold ? 1 : 0, lean = shear ? (gh * mulY - 1) / 2 : 0;
    int w = gw * mulX + bold + lean, h = gh * mulY;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return m;
    std::vector<u8> one(size_t(w) * size_t(h), 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < gw * mulX; x++)
            if (bits->pixel(c, x / mulX, y / mulY)) {
                int at = x + (shear ? (h - 1 - y) / 2 : 0);
                one[size_t(y) * size_t(w) + size_t(at)] = 255;
                if (bold) one[size_t(y) * size_t(w) + size_t(at) + 1] = 255;
            }
    m.w = w * scale;
    m.h = h * scale;
    m.left = shear ? -((h - 1 - (tm.ascent - 1)) / 2) * scale : 0;
    m.top = -tm.ascent * scale;
    m.a.resize(size_t(m.w) * size_t(m.h));
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++) m.a[size_t(y) * size_t(m.w) + size_t(x)] = one[size_t(y / scale) * size_t(w) + size_t(x / scale)];
    return m;
}

GlyphMask RealFont::buildStroke(u8 c, int scale, bool mono) const {
    GlyphMask m;
    std::vector<fnt::Stroke> st = bits->strokes(c);
    if (st.empty()) return m;
    double pen = std::max(1.0, em / 24.0) * (synthBold ? 2 : 1) * scale;
    double k = shear ? 0.2126 : 0;
    auto px = [&](const fnt::Stroke& s) {
        double y = (s.y * strokeY - tm.ascent) * scale;        // relative to the baseline, down
        return CGPointMake(s.x * strokeX * scale - y * k + pen / 2, y);
    };
    double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
    for (auto& s : st) { CGPoint p = px(s); minX = std::min(minX, p.x); maxX = std::max(maxX, p.x); minY = std::min(minY, p.y); maxY = std::max(maxY, p.y); }
    int x0 = int(std::floor(minX - pen)) - 1, y0 = int(std::floor(minY - pen)) - 1;
    m.w = int(std::ceil(maxX + pen)) + 1 - x0;
    m.h = int(std::ceil(maxY + pen)) + 1 - y0;
    if (m.w > 8192 || m.h > 8192) return GlyphMask{};
    m.left = x0;
    m.top = y0;
    m.a.assign(size_t(m.w) * size_t(m.h), 0);
    CGContextRef ctx = CGBitmapContextCreate(m.a.data(), size_t(m.w), size_t(m.h), 8, size_t(m.w), nullptr, kCGImageAlphaOnly);
    if (!ctx) return GlyphMask{};
    CGContextSetShouldAntialias(ctx, !mono);
    CGContextTranslateCTM(ctx, 0, m.h);
    CGContextScaleCTM(ctx, 1, -1);
    CGContextTranslateCTM(ctx, -x0, -y0);
    CGContextSetLineWidth(ctx, pen);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);
    CGContextBeginPath(ctx);
    CGContextMoveToPoint(ctx, px({true, 0, 0}).x, px({true, 0, 0}).y);
    for (auto& s : st) { CGPoint p = px(s); if (s.move) CGContextMoveToPoint(ctx, p.x, p.y); else CGContextAddLineToPoint(ctx, p.x, p.y); }
    CGContextStrokePath(ctx);
    CGContextRelease(ctx);
    return m;
}

// Line-drawing characters fill the cell exactly, so that tables of any size join without gaps.
GlyphMask RealFont::buildBox(u8 c, int scale) const {
    GlyphMask m;
    int w = m.w = adv[c] * scale, h = m.h = tm.height * scale;
    m.left = 0;
    m.top = -tm.ascent * scale;
    m.a.assign(size_t(w) * size_t(h), 0);
    auto fill = [&](int l, int t, int r, int b, u8 v) {
        for (int y = std::max(0, t); y < std::min(h, b); y++)
            for (int x = std::max(0, l); x < std::min(w, r); x++) m.a[size_t(y) * size_t(w) + size_t(x)] = v;
    };
    if (c <= 0xB2) { fill(0, 0, w, h, c == 0xB0 ? 64 : c == 0xB1 ? 128 : 191); return m; }
    if (c >= 0xDB) {
        if (c == 0xDB) fill(0, 0, w, h, 255);
        if (c == 0xDC) fill(0, h / 2, w, h, 255);
        if (c == 0xDD) fill(0, 0, w / 2, h, 255);
        if (c == 0xDE) fill(w / 2, 0, w, h, 255);
        if (c == 0xDF) fill(0, 0, w, h / 2, 255);
        return m;
    }
    const Arms a = kBoxArms[c - 0xB3];
    int t = std::max(1, int(std::lround(adv[c] * scale / 8.0)));      // line thickness
    int cx = (w - t) / 2, cy = (h - t) / 2, gap = std::max(t + 1, w / 6);
    // Each arm is one or two parallel strokes from the cell edge towards the centre. How far a stroke of a
    // double line reaches depends on whether a perpendicular double arm leaves on the same side.
    auto reach = [&](u8 same, u8 opposite) { return same == 2 ? gap : opposite == 2 ? -gap : 0; };
    auto vertical = [&](u8 weight, bool up) {
        for (int side = weight == 2 ? -1 : 0; side <= (weight == 2 ? 1 : 0); side += 2) {
            int x = cx + side * gap, r;
            if (side == 0) r = (a.l == 2 && a.r == 2) && !(up ? a.d : a.u) ? gap : (a.l == 2 || a.r == 2) && !(up ? a.d : a.u) ? -gap : 0;
            else r = reach(side < 0 ? a.l : a.r, side < 0 ? a.r : a.l);
            if (up) fill(x, 0, x + t, cy - r + t, 255); else fill(x, cy + r, x + t, h, 255);
            if (side == 0) break;
        }
    };
    auto horizontal = [&](u8 weight, bool left) {
        for (int side = weight == 2 ? -1 : 0; side <= (weight == 2 ? 1 : 0); side += 2) {
            int y = cy + side * gap, r;
            if (side == 0) r = (a.u == 2 && a.d == 2) && !(left ? a.r : a.l) ? gap : (a.u == 2 || a.d == 2) && !(left ? a.r : a.l) ? -gap : 0;
            else r = reach(side < 0 ? a.u : a.d, side < 0 ? a.d : a.u);
            if (left) fill(0, y, cx - r + t, y + t, 255); else fill(cx + r, y, w, y + t, 255);
            if (side == 0) break;
        }
    };
    if (a.u) vertical(a.u, true);
    if (a.d) vertical(a.d, false);
    if (a.l) horizontal(a.l, true);
    if (a.r) horizontal(a.r, false);
    return m;
}

}  // namespace gdi
