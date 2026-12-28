// Tests for fonts, text output, palettes, metafiles and printing. Renders samples to PNG and PDF files when
// argument 1 names a directory. Links mw_core, mw_kernel, mw_gdi and mw_platform; uses the headless
// platform and a private drive C:, so it opens no windows and prints nothing. After a CMake build in B:
//   clang++ -std=c++20 -fobjc-arc -Isrc tests/text_test.mm $(find B/CMakeFiles/mw_{core,kernel,gdi,platform}.dir -name '*.o') \
//     -framework Cocoa -framework CoreText -framework Quartz -framework QuartzCore -framework AVFoundation \
//     -framework AudioToolbox -framework CoreAudio -framework UniformTypeIdentifiers -framework Metal -framework IOSurface -o text_test
#include "gdi/realfont.h"

#import <PDFKit/PDFKit.h>

#include <unistd.h>

#include <cmath>
#include <filesystem>

#include "common/win16_consts.h"
#include "gdi/print.h"
#include "gdi/text_api.h"
#include "platform/headless/headless.h"
#include "platform/mac/theme.h"
#define ResType Win16ResType
#include "kernel/module.h"
#undef ResType

using namespace gdi;
using namespace win16;

static int g_failed = 0, g_checks = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { g_checks++; auto va = (a); auto vb = (b); if (!(va == vb)) { g_failed++; printf("FAILED %s:%d %s = %d, expected %d\n", __FILE__, __LINE__, #a, int(va), int(vb)); } } while (0)

static std::string g_out;
static void savePng(const Surface& s, const std::string& name) {
    if (g_out.empty()) return;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(const_cast<u32*>(s.px.data()), size_t(s.pw()), size_t(s.ph()), 8, size_t(s.pw()) * 4, cs,
                                           u32(kCGBitmapByteOrder32Little) | u32(kCGImageAlphaNoneSkipFirst));
    CGImageRef im = CGBitmapContextCreateImage(c);
    NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:(g_out + "/" + name).c_str()]];
    CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
    CGImageDestinationAddImage(d, im, nullptr);
    CGImageDestinationFinalize(d);
    CFRelease(d);
    CGImageRelease(im);
    CGContextRelease(c);
    CGColorSpaceRelease(cs);
}

struct TestDc {
    std::shared_ptr<Surface> s;
    HDC16 h;
    TestDc(int w, int hgt, int scale, u32 back = 0xFFFFFFFF) : s(std::make_shared<Surface>(w, hgt, scale)) {
        std::fill(s->px.begin(), s->px.end(), back);
        h = createWindowDC(0);
        bindWindowDC(h, s, 0, 0, w, hgt, Region(Rect{0, 0, w, hgt}), nullptr);
        setBkMode(h, TRANSPARENT);
    }
    ~TestDc() { deleteDC(h); }
    Dc& dc() { return *dcPtr(h); }
};
struct UseFont {
    HDC16 dc; HGDIOBJ16 f, old;
    UseFont(HDC16 d, int height, const char* face, int weight = 400, bool italic = false, u8 cs = 0, u8 pitch = 0) : dc(d) {
        f = createFontIndirect(height, weight, italic, face, cs, pitch);
        old = selectObject(d, f);
    }
    ~UseFont() { selectObject(dc, old); deleteObject(f); }
};

static void metrics() {
    TestDc t(100, 100, 2);
    struct Want { const char* face; int req, height, ascent, ave, max; };
    for (const Want& w : {Want{"MS Sans Serif", -11, 13, 11, 5, 11}, Want{"MS Sans Serif", 13, 13, 11, 5, 11}, Want{"Helv", -11, 13, 11, 5, 11},
                          Want{"MS Sans Serif", -12, 13, 11, 5, 11}, Want{"Helv", -13, 16, 13, 7, 14}, Want{"System", 0, 16, 13, 7, 14},
                          Want{"System", -20, 16, 13, 7, 14}, Want{"Fixedsys", 15, 15, 12, 8, 8}, Want{"Courier", 12, 13, 11, 8, 8},
                          Want{"Terminal", 12, 12, 10, 8, 8}}) {
        UseFont f(t.h, w.req, w.face);
        gdi::FontInfo i = fontInfo(t.h);
        CHECK_EQ(i.height, w.height);
        CHECK_EQ(i.ascent, w.ascent);
        CHECK_EQ(i.aveCharWidth, w.ave);
        CHECK_EQ(i.maxCharWidth, w.max);
    }
    auto width = [&](std::string_view s) { int w, h; textExtent(t.h, s, w, h); return w; };
    const char* letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    { UseFont f(t.h, 0, "System", 700); CHECK_EQ((width(letters) / 26 + 1) / 2, 8); }        // dialog base units
    { UseFont f(t.h, -11, "MS Sans Serif"); CHECK_EQ((width(letters) / 26 + 1) / 2, 6); }
    { UseFont f(t.h, -11, "Helv"); CHECK_EQ((width(letters) / 26 + 1) / 2, 6); }
    // Additive widths, monotonic carets, equal digits.
    for (const char* face : {"System", "MS Sans Serif", "Times New Roman", "Arial", "Fixedsys", "Verdana", "Symbol"})
        for (int h : {-11, -13, 16, 24, -40}) {
            UseFont f(t.h, h, face);
            std::string s = "The quick brown fox (1992) jumps, over & under!";
            int sum = 0;
            for (char c : s) sum += width(std::string(1, c));
            CHECK_EQ(width(s), sum);
            std::vector<int> cp = caretPositions(t.h, s);
            CHECK_EQ(cp.size(), s.size() + 1);
            CHECK_EQ(cp.back(), sum);
            for (size_t i = 0; i + 1 < cp.size(); i++) CHECK(cp[i] <= cp[i + 1]);
            for (char c = '1'; c <= '9'; c++) CHECK_EQ(width(std::string(1, c)), width("0"));
        }
    { UseFont f(t.h, 16, "Arial"); gdi::FontInfo i = fontInfo(t.h); CHECK(i.height <= 16 && i.height >= 15); }
    { UseFont f(t.h, -13, "Arial"); gdi::FontInfo i = fontInfo(t.h); CHECK_EQ(i.height, 16); CHECK_EQ(i.internalLeading, 3); }
    { UseFont f(t.h, -13, "No Such Face At All", 400, false, 0, FIXED_PITCH | FF_MODERN); CHECK(fontInfo(t.h).fixedPitch); CHECK_EQ(width("iii"), width("WWW")); }
    { UseFont f(t.h, -13, "Tms Rmn"); CHECK_EQ(fontInfo(t.h).height, 16); }
}

static void drawTextRules() {
    TestDc t(300, 200, 1);
    UseFont f(t.h, -11, "MS Sans Serif");
    auto width = [&](std::string_view s) { int w, h; textExtent(t.h, s, w, h); return w; };
    Rect r{10, 10, 110, 60};
    CHECK_EQ(drawText(t.h, "one\r\ntwo\nthree\r\n", r, DT_CALCRECT), 39);
    CHECK_EQ(r.right, 10 + width("three"));
    CHECK_EQ(r.bottom, 10 + 39);
    r = {0, 0, width("alpha beta") + 1, 5};
    CHECK_EQ(drawText(t.h, "alpha beta gamma", r, DT_CALCRECT | DT_WORDBREAK), 26);
    CHECK_EQ(r.w(), width("alpha beta"));
    r = {0, 0, 10, 5};
    CHECK_EQ(drawText(t.h, "alpha beta gamma", r, DT_CALCRECT | DT_WORDBREAK), 39);   // no word fits: one per line
    r = {0, 0, 200, 50};
    CHECK_EQ(drawText(t.h, "&File && E&xit", r, DT_CALCRECT | DT_SINGLELINE), 13);
    CHECK_EQ(r.w(), width("File & Exit"));
    r = {0, 0, 200, 50};
    drawText(t.h, "&File", r, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    CHECK_EQ(r.w(), width("&File"));
    r = {0, 0, 200, 50};
    drawText(t.h, "a\tb", r, DT_CALCRECT | DT_EXPANDTABS);
    CHECK_EQ(r.w(), 40 + width("b"));
    r = {0, 0, 200, 50};
    drawText(t.h, "a\tb", r, u16(DT_CALCRECT >> 0 & 0) | DT_TABSTOP | 4 << 8);        // draws; must not crash
    int pos = 0;
    CHECK(stripPrefix("Save &As...", &pos) == "Save As...");
    CHECK_EQ(pos, 5);
    CHECK_EQ(lo16(tabbedText(t.h, 0, 0, "a\tb", 0, nullptr, 0, false)), 40 + width("b"));
    s16 stops[2] = {30, 90};
    CHECK_EQ(lo16(tabbedText(t.h, 0, 0, "a\tb\tc", 2, stops, 0, false)), 90 + width("c"));
}

static void dialogSample(int scale) {
    TestDc t(420, 330, scale, 0xFFECECEC);
    const char* labels[] = {"File &Name:", "&Directories:", "List Files of &Type:", "Dri&ves:", "Match &Whole Word Only", "Match &Case",
                            "Print Set&up...", "Cancel", "OK", "&Read Only", "Text Files (*.TXT)", "c:\\windows\\system"};
    int y = 8;
    {
        UseFont f(t.h, -11, "MS Sans Serif");
        for (const char* l : labels) { Rect r{10, y, 150, y + 16}; drawText(t.h, l, r, DT_SINGLELINE | DT_VCENTER); y += 17; }
    }
    y = 8;
    {
        UseFont f(t.h, 0, "System", 700);
        for (const char* l : labels) { Rect r{150, y, 300, y + 18}; drawText(t.h, l, r, DT_SINGLELINE | DT_VCENTER); y += 20; }
    }
    y = 8;
    {
        UseFont f(t.h, -11, "MS Sans Serif", 700);
        for (const char* l : labels) { Rect r{300, y, 418, y + 16}; drawText(t.h, l, r, DT_SINGLELINE | DT_VCENTER); y += 17; }
    }
    {
        UseFont f(t.h, -11, "MS Sans Serif");
        Rect r{10, 255, 410, 325};
        drawText(t.h, "MacWin3 runs Windows 3.1 programs. This paragraph is wrapped by DrawText with the classic 8 point metrics "
                      "(13 pixels per line) while the glyphs come from the system font. 0123456789, 1,111.11 and 8,888.88.", r, DT_WORDBREAK);
    }
    savePng(*t.s, "dialog_" + std::to_string(scale) + "x.png");
}

static void fontSample(int scale) {
    TestDc t(700, 640, scale);
    int y = 4;
    auto line = [&](const char* face, int h, const char* s, int weight = 400, bool italic = false, u8 cs = 0, u8 pitch = 0) {
        UseFont f(t.h, h, face, weight, italic, cs, pitch);
        textOut(t.h, 6, y, s);
        y += fontInfo(t.h).height + 3;
    };
    const char* pangram = "The quick brown fox jumps over the lazy dog 0123456789 \xC4\xD6\xDC\xE4\xF6\xFC\xDF \x93quotes\x94 \x80";
    line("System", 16, pangram, 700);
    line("MS Sans Serif", -11, pangram);
    line("MS Sans Serif", -13, pangram);
    line("MS Sans Serif", -13, pangram, 700);
    line("MS Sans Serif", -13, pangram, 400, true);
    line("MS Sans Serif", -16, pangram);
    line("MS Sans Serif", -24, pangram);
    line("MS Serif", -13, pangram);
    line("Times New Roman", -16, pangram);
    line("Times New Roman", -16, pangram, 700, true);
    line("Arial", -13, pangram);
    line("Courier", -13, pangram);
    line("Courier New", -13, pangram);
    line("Fixedsys", 15, pangram);
    line("Fixedsys", 15, pangram, 700);
    line("", -13, pangram, 400, false, 0, FIXED_PITCH | FF_MODERN);
    line("Terminal", 12, "\xDA\xC4\xC4\xC2\xC4\xC4\xBF  \xC9\xCD\xCD\xCB\xCD\xCD\xBB  \xD5\xCD\xD1\xCD\xB8  \xD6\xC4\xD2\xC4\xB7 \xB0\xB1\xB2\xDB\xDC\xDD\xDE\xDF \x01\x02\x03 \x84\x94\x81\xE1", 400, false, 255);
    y -= 3;
    line("Terminal", 12, "\xB3\x31\x32\xB3\x33\x34\xB3  \xBA\x31\x32\xBA\x33\x34\xBA  \xB3 \xB3 \xB3  \xBA \xBA \xBA", 400, false, 255);
    y -= 3;
    line("Terminal", 12, "\xC3\xC4\xC4\xC5\xC4\xC4\xB4  \xCC\xCD\xCD\xCE\xCD\xCD\xB9  \xC6\xCD\xD8\xCD\xB5  \xC7\xC4\xD7\xC4\xB6", 400, false, 255);
    y -= 3;
    line("Terminal", 12, "\xC0\xC4\xC4\xC1\xC4\xC4\xD9  \xC8\xCD\xCD\xCA\xCD\xCD\xBC  \xD4\xCD\xCF\xCD\xBE  \xD3\xC4\xD0\xC4\xBD", 400, false, 255);
    line("Symbol", -16, "abcdefghijklmnopqrstuvwxyz ABCDEFG \xA5\xAB\xAC\xAD\xAE\xE5\xF2\xD6\xB7", 400, false, 2);
    line("Wingdings", -20, "abcdefgABCDEFGHIJ0123456 \xFC\xFB\xA8", 400, false, 2);
    line("Script", -20, "Script face sample");
    line("Helvetica Neue", -20, "Helvetica Neue by name", 300);
    line("Brush Script MT", -20, "Brush Script by name");
    savePng(*t.s, "fonts_" + std::to_string(scale) + "x.png");
}

static void effects(int scale) {
    TestDc t(500, 420, scale);
    Dc& dc = t.dc();
    for (int i = 0; i < 8; i++) {
        auto f = std::make_unique<Font>();
        f->lf.height = -16;
        f->lf.escapement = s16(i * 450);
        f->lf.face = "Arial";
        f->lf.underline = i & 1;
        HGDIOBJ16 h = addObj(std::move(f)), old = selectObject(t.h, h);
        setBkColor(t.h, 0x00C0FFFF);
        setBkMode(t.h, i % 3 == 0 ? OPAQUE : TRANSPARENT);
        extTextOut(dc, 130, 130, 0, nullptr, "   Rotated text", nullptr);
        selectObject(t.h, old);
        deleteObject(h);
    }
    setBkMode(t.h, TRANSPARENT);
    int y = 10;
    for (int k = 0; k < 4; k++) {
        auto f = std::make_unique<Font>();
        f->lf.height = -16;
        f->lf.face = k & 1 ? "MS Sans Serif" : "Times New Roman";
        f->lf.underline = k < 2;
        f->lf.strikeOut = k >= 2;
        HGDIOBJ16 h = addObj(std::move(f)), old = selectObject(t.h, h);
        textOut(t.h, 290, y, "Underline/strikeout gy");
        selectObject(t.h, old);
        deleteObject(h);
        y += 26;
    }
    {
        UseFont f(t.h, -13, "Arial");
        dc.s.charExtra = 3;
        textOut(t.h, 290, y, "character extra 3");
        dc.s.charExtra = 0;
        y += 20;
        dc.s.breakExtra = 25;
        dc.s.breakCount = 3;
        textOut(t.h, 290, y, "justified by 25 pixels");
        dc.s.breakExtra = dc.s.breakCount = 0;
        y += 20;
        s16 dx[12];
        for (int i = 0; i < 12; i++) dx[i] = s16(8 + i);
        extTextOut(dc, 290, y, 0, nullptr, "dx array 123", dx);
        y += 24;
        Rect box{290, y, 420, y + 20};
        setBkColor(t.h, 0x00FFD0A0);
        extTextOut(dc, 295, y + 6, ETO_OPAQUE | ETO_CLIPPED, &box, "opaque and clipped to box", nullptr);
        y += 30;
        dc.s.textAlign = TA_CENTER;
        extTextOut(dc, 390, y, 0, nullptr, "centered", nullptr);
        y += 18;
        dc.s.textAlign = TA_RIGHT | TA_BASELINE;
        extTextOut(dc, 390, y + 12, 0, nullptr, "right, baseline", nullptr);
        dc.s.textAlign = 0;
        y += 24;
        setShowMnemonics(true);
        Rect r{290, y, 480, y + 16};
        drawText(t.h, "&Open  Save &As  E&xit && more", r, DT_SINGLELINE | DT_VCENTER);
        setShowMnemonics(false);
        y += 20;
        s16 stops[3] = {40, 100, -180};
        tabbedText(t.h, 290, y, "one\ttwo\tthree\t44.50", 3, stops, 290, true);
        y += 20;
        fillRectColor(t.h, Rect{280, y, 490, y + 24}, 0x00D86A0A);
        setTextColor(t.h, 0x00FFFFFF);
        textOut(t.h, 290, y + 4, "white on accent colour");
        setTextColor(t.h, 0);
    }
    savePng(*t.s, "effects_" + std::to_string(scale) + "x.png");
}

static void fntFormat() {
    // A two-character 9x10 bitmap font built in memory: 'A' is a frame, 'B' a diagonal.
    std::vector<u8> f(118, 0);
    auto w = [&](size_t at, u32 v, int n) { for (int i = 0; i < n; i++) f[at + size_t(i)] = u8(v >> (8 * i)); };
    const int H = 10, W = 9;
    size_t table = f.size(), bits = table + 3 * 4;
    f.resize(bits + size_t(H) * 2 * 2, 0);
    w(table, W, 2); w(table + 2, u32(bits), 2);
    w(table + 4, W, 2); w(table + 6, u32(bits + H * 2), 2);
    auto set = [&](int ch, int x, int y) { f[bits + size_t(ch * H * 2 + (x / 8) * H + y)] |= u8(0x80 >> (x & 7)); };
    for (int i = 0; i < W; i++) { set(0, i, 0); set(0, i, H - 1); }
    for (int i = 0; i < H; i++) { set(0, 0, i); set(0, W - 1, i); }
    for (int i = 0; i < W; i++) set(1, i, i);
    size_t name = f.size();
    for (char c : std::string("Testfont")) f.push_back(u8(c));
    f.push_back(0);
    w(0, 0x200, 2); w(2, u32(f.size()), 4); w(68, 8, 2); w(70, 96, 2); w(72, 96, 2); w(74, 8, 2); w(76, 1, 2);
    w(83, 400, 2); w(86, 0, 2); w(88, H, 2); w(90, 0x21, 1); w(91, W, 2); w(93, W, 2); w(95, 'A', 1); w(96, 'B', 1); w(105, u32(name), 4); w(113, u32(bits), 4);
    CHECK_EQ(addFontFile(f, "TEST", ""), 1);
    for (int scale : {1, 2}) {
        TestDc t(60, 30, scale);
        UseFont use(t.h, 10, "testfont");
        gdi::FontInfo i = fontInfo(t.h);
        CHECK_EQ(i.height, 10);
        CHECK_EQ(i.ascent, 8);
        CHECK_EQ(i.maxCharWidth, 9);
        textOut(t.h, 3, 4, "AB");
        bool same = true;
        for (int y = 0; y < 30 * scale; y++)
            for (int x = 0; x < 60 * scale; x++) {
                int gx = x / scale - 3, gy = y / scale - 4;
                bool on = gx >= 0 && gx < 18 && gy >= 0 && gy < H && (gx < 9 ? (gx == 0 || gx == 8 || gy == 0 || gy == H - 1) : gx - 9 == gy);
                if ((t.s->px[size_t(y * t.s->pw() + x)] == 0xFF000000u) != on) same = false;
            }
        CHECK(same);
    }
    {
        TestDc t(60, 40, 1);
        UseFont use(t.h, 22, "Testfont");            // stretched by a whole factor
        CHECK_EQ(fontInfo(t.h).height, 20);
    }
    CHECK(removeFontFile("TEST"));
    CHECK(!removeFontFile("TEST"));
    fnt::Font m;
    m.face = "Demo Face";
    m.height = 1100; m.ascent = 900;
    std::vector<u8> fot = fnt::makeFot("C:\\WINDOWS\\SYSTEM\\DEMO.TTF", "DEMO", m, "Demo Face Bold", "Bold", false);
    CHECK(fnt::fotTarget(fot.data(), fot.size()) == "C:\\WINDOWS\\SYSTEM\\DEMO.TTF");
    CHECK_EQ(fnt::neResources(fot.data(), fot.size()).size(), 2u);
    for (size_t cut = 0; cut < f.size(); cut += 7) fnt::parseLibrary(f.data(), cut);        // truncated input must be harmless
    for (size_t cut = 0; cut < fot.size(); cut += 5) fnt::fotTarget(fot.data(), cut);
}

static void monoBitmap() {
    TestDc view(300, 60, 1);
    auto b = std::make_unique<Bitmap>();
    b->w = 300; b->h = 60; b->mono = true;
    b->px.assign(300 * 60, 0xFFFFFFFF);
    HGDIOBJ16 bmp = addObj(std::move(b));
    auto d = std::make_unique<Dc>();
    d->kind = DcKind::Memory;
    d->s = view.dc().s;
    d->s.bitmap = 0;
    d->s.clip.reset();
    HDC16 mem = addObj(std::move(d));
    selectObject(mem, bmp);
    setBkMode(mem, TRANSPARENT);
    { UseFont f(mem, 16, "System", 700); textOut(mem, 4, 2, "Monochrome System text 123"); }
    { UseFont f(mem, -11, "MS Sans Serif"); textOut(mem, 4, 22, "Monochrome MS Sans Serif 8 point"); }
    { UseFont f(mem, -13, "Times New Roman"); textOut(mem, 4, 38, "Monochrome Times New Roman"); }
    int black = 0;
    bool pure = true;
    for (u32 p : bitmapPtr(bmp)->px) { black += p == 0xFF000000u; pure &= p == 0xFF000000u || p == 0xFFFFFFFFu; }
    CHECK(pure);
    CHECK(black > 600);
    view.s->px = bitmapPtr(bmp)->px;
    savePng(*view.s, "mono.png");
    deleteDC(mem);
    deleteObject(bmp);
}

// Text drawn over without a background, then once more in the background's colour, leaves nothing behind.
static void drawnOverAgain() {
    const Rect all{0, 0, 260, 120};
    for (int scale : {1, 2})
        for (const char* face : {"Arial", "Times New Roman", "MS Sans Serif"})
            for (u32 paper : {0x000000u, 0xFFFFFFu, 0x40C080u}) {
                TestDc t(260, 120, scale);
                UseFont f(t.h, -40, face, 400, true);
                auto draw = [&](TestDc& d, const char* text, int x, int y, u32 color) { setTextColor(d.h, color); textOut(d.h, x, y, text); };
                fillRectColor(t.h, all, paper);
                const std::vector<u32> empty = t.s->px;
                draw(t, "Wave", 12, 10, 0x2030E0);
                const std::vector<u32> once = t.s->px;
                CHECK(once != empty);
                draw(t, "Wave", 12, 10, 0x2030E0);
                CHECK(t.s->px == once);                    // edges do not grow
                draw(t, "Wave", 12, 10, paper);
                CHECK(t.s->px == empty);
                draw(t, "Wave", 12, 10, 0x2030E0);         // crossing texts, the lower one goes first
                draw(t, "Rope", 40, 26, 0x30D020);
                draw(t, "Wave", 12, 10, paper);
                draw(t, "Rope", 40, 26, paper);
                CHECK(t.s->px == empty);
                // A place filled anew, as in the selected line of a list, gets smooth edges again.
                TestDc fresh(260, 120, scale);
                UseFont g(fresh.h, -40, face, 400, true);
                draw(t, "Wave", 12, 10, 0x000000);
                for (TestDc* d : {&t, &fresh}) { fillRectColor(d->h, all, 0x000000); draw(*d, "Wave", 12, 10, 0xFFFFFF); }
                CHECK(t.s->px == fresh.s->px);
            }
}

static void enumeration() {
    std::vector<std::string> f = enumFamilies(false);
    CHECK(f.size() > 15 && f.size() < 90);
    CHECK(f[0] == "System");
    for (auto& n : f) { auto v = enumFaces(n, 96, true); if (v.empty()) { printf("no faces for %s\n", n.c_str()); g_failed++; } }
    CHECK_EQ(enumFaces("MS Sans Serif", 96, false).size(), 6u);
    CHECK_EQ(enumFaces("Arial", 96, false).size(), 4u);
    CHECK_EQ(enumFaces("Arial", 96, false)[0].type, TRUETYPE_FONTTYPE);
    printf("%zu families offered\n", f.size());
}

// ---- through the exported functions, as a program calls them -------------------------------------
static u32 gdiCall(u16 ordinal, const api::Args& a) {
    FarPtr p = api::lookup("GDI", ordinal);
    if (!p) { printf("GDI.%d is missing\n", ordinal); g_failed++; return 0; }
    return api::callFar(p, a);
}
using A = api::Args;

// Black on white is what a program gets, or asks for, when it takes the window for white. With the dark appearance the
// text has to stay readable on a system colour as well as on the white of a program that paints its own background.
static void darkAppearance() {
    struct Dark { Dark() { theme::setDarkMode(true); } ~Dark() { theme::setDarkMode(false); } };
    auto pixel = [](int i) { return 0xFF000000u | colorFromPixel(sysColor(i)); };
    const u32 black = 0xFF000000u, white = 0xFFFFFFFFu;
    const Rect all{0, 0, 200, 60};
    // The colour inside the thick letters. Their smooth edges contain all shades between it and the background.
    auto has = [](const std::vector<u32>& px, u32 c) { return std::count(px.begin(), px.end(), c) * 50 > ptrdiff_t(px.size()); };
    auto draw = [&](HDC16 h) { for (int x : {10, 100}) extTextOut(*dcPtr(h), x, 10, 0, nullptr, "HELD", nullptr); };
    for (int scale : {1, 2}) {
        {   // light: nothing changes
            TestDc t(200, 60, scale);
            UseFont f(t.h, -24, "MS Sans Serif", 700);
            fillRect(t.h, all, sysColorBrush(COLOR_WINDOW));
            draw(t.h);
            CHECK(has(t.s->px, black));
        }
        Dark dark;
        const u32 window = pixel(COLOR_WINDOW), face = pixel(COLOR_BTNFACE), text = pixel(COLOR_WINDOWTEXT);
        CHECK((window & 0xFF) < 64 && (face & 0xFF) < 64 && (text & 0xFF) > 192);
        for (int back : {int(COLOR_WINDOW), int(COLOR_BTNFACE), int(COLOR_APPWORKSPACE)}) {
            TestDc t(200, 60, scale);
            UseFont f(t.h, -24, "MS Sans Serif", 700);
            fillRect(t.h, all, sysColorBrush(back));
            draw(t.h);
            CHECK(has(t.s->px, text) && !has(t.s->px, black));
            CHECK_EQ(dcPtr(t.h)->s.textColor, 0);          // the program does not see a difference
            const std::vector<u32> once = t.s->px;
            draw(t.h);                                     // nor does it matter what is there already
            CHECK(t.s->px == once);
            Rect r{10, 30, 190, 58};
            setShowMnemonics(true);
            drawText(t.h, "&File", r, DT_SINGLELINE);
            setShowMnemonics(false);
            CHECK(!has(t.s->px, black));
            setBkMode(t.h, OPAQUE);                        // the box in the default colour matches the window, too
            draw(t.h);
            draw(t.h);
            tabbedText(t.h, 5, 40, "a\tb", 0, nullptr, 0, true);
            extTextOut(t.dc(), 5, 40, ETO_OPAQUE, &r, "HELD", nullptr);
            CHECK(has(t.s->px, text) && has(t.s->px, pixel(back)) && !has(t.s->px, black) && !has(t.s->px, white));
            const std::vector<u32> page = t.s->px;
            fillRect(t.h, r, sysColorBrush(back));
            extTextOut(t.dc(), 0, 0, ETO_OPAQUE, &r, "", nullptr);      // an empty line of the page is no white bar
            CHECK(has(t.s->px, pixel(back)) && !has(t.s->px, white));
            extTextOut(t.dc(), 5, 40, ETO_OPAQUE, &r, "HELD", nullptr);
            CHECK(t.s->px == page);
        }
        {   // pieces of a line in several colours share one background, and all can be read on it
            const std::pair<u32, bool> pieces[] = {{0, false}, {0x800000, false}, {0x000080, false}, {0xFF0000, false}, {0x0000FF, true}, {0x008000, true}, {sysColor(COLOR_WINDOWTEXT), true}};
            for (auto [color, stays] : pieces)
                for (bool opaque : {false, true}) {
                    TestDc t(200, 60, scale);
                    UseFont f(t.h, -24, "MS Sans Serif", 700);
                    fillRect(t.h, all, sysColorBrush(COLOR_WINDOW));
                    setBkColor(t.h, setBkColor(t.h, 0x00FFFF));         // back to the old colour is as if nothing had happened
                    setBkMode(t.h, opaque ? OPAQUE : TRANSPARENT);
                    setTextColor(t.h, color);
                    draw(t.h);
                    CHECK(has(t.s->px, window) && !has(t.s->px, white));
                    CHECK_EQ(has(t.s->px, 0xFF000000u | colorFromPixel(color)), stays);
                    u32 seen = window;                                  // the colour of the letters
                    for (u32 c : t.s->px) if (c != window && has(t.s->px, c)) { seen = c; break; }
                    const int r = int(seen >> 16 & 0xFF), g = int(seen >> 8 & 0xFF), b = int(seen & 0xFF);
                    CHECK(r * 30 + g * 59 + b * 11 > 7000);
                    CHECK((color != 0x800000 && color != 0xFF0000) || (b > r && b > g));    // blue is still blue
                    CHECK(color != 0x000080 || (r > b && r > g));
                }
            TestDc t(200, 60, scale);                      // text in the colour of the window is there to vanish
            fillRect(t.h, all, sysColorBrush(COLOR_WINDOW));
            setTextColor(t.h, sysColor(COLOR_WINDOW));
            draw(t.h);
            CHECK(t.s->px == std::vector<u32>(t.s->px.size(), window));
        }
        {   // white that the program has asked for stays white, with and without text
            TestDc t(200, 60, scale);
            UseFont f(t.h, -24, "MS Sans Serif", 700);
            fillRect(t.h, all, sysColorBrush(COLOR_WINDOW));
            setBkMode(t.h, OPAQUE);
            setBkColor(t.h, 0xFFFFFF);
            draw(t.h);
            CHECK(has(t.s->px, black) && has(t.s->px, white) && !has(t.s->px, text));
            fillRect(t.h, all, sysColorBrush(COLOR_WINDOW));
            extTextOut(t.dc(), 0, 0, ETO_OPAQUE, &all, "", nullptr);
            CHECK(t.s->px == std::vector<u32>(t.s->px.size(), white));
        }
        for (u32 back : {white, 0xFFC0C0C0u})              // the light text of the system where the program paints for dark text
            for (bool opaque : {false, true}) {
                TestDc t(200, 60, scale, back);
                UseFont f(t.h, -24, "MS Sans Serif", 700);
                setBkMode(t.h, opaque ? OPAQUE : TRANSPARENT);
                setTextColor(t.h, sysColor(COLOR_WINDOWTEXT));
                draw(t.h);
                CHECK(has(t.s->px, black) && !has(t.s->px, text));
            }
        for (u32 back : {white, 0xFFC0C0C0u, 0xFFFFFFC0u, black}) {     // painted by the program itself
            TestDc t(200, 60, scale, back);
            UseFont f(t.h, -24, "MS Sans Serif", 700);
            for (bool opaque : {false, true}) {
                setBkMode(t.h, opaque ? OPAQUE : TRANSPARENT);
                draw(t.h);
                CHECK(has(t.s->px, black) && !has(t.s->px, text) && has(t.s->px, back) && !has(t.s->px, window));
            }
        }
        {   // colours that the program has chosen
            TestDc t(200, 60, scale);
            UseFont f(t.h, -24, "MS Sans Serif", 700);
            fillRect(t.h, all, sysColorBrush(COLOR_WINDOW));
            setBkMode(t.h, OPAQUE);
            setBkColor(t.h, 0x00FFFF);
            draw(t.h);
            CHECK(has(t.s->px, black) && has(t.s->px, 0xFFFFFF00u) && !has(t.s->px, text));       // black on yellow
            fillRectColor(t.h, all, 0xFFFFFF);
            setBkColor(t.h, sysColor(COLOR_WINDOW));
            draw(t.h);
            CHECK(!has(t.s->px, black) && has(t.s->px, text));                                    // on the window colour
            setBkMode(t.h, TRANSPARENT);
            fillRect(t.h, all, sysColorBrush(COLOR_WINDOW));
            setTextColor(t.h, 0x0000FF);
            draw(t.h);
            CHECK(has(t.s->px, 0xFFFF0000u) && !has(t.s->px, text));
        }
        {   // turned text, and a picture that is built off the screen
            TestDc t(200, 60, scale);
            fillRect(t.h, all, sysColorBrush(COLOR_WINDOW));
            const HDC16 mem = u16(gdiCall(52, A().w(t.h)));
            const HGDIOBJ16 bmp = createCompatibleBitmap(t.h, 200, 60), was = selectObject(mem, bmp);
            fillRect(mem, all, sysColorBrush(COLOR_BTNFACE));
            for (HDC16 h : {t.h, mem}) {
                Dc& d = *dcPtr(h);
                UseFont f(h, -24, "MS Sans Serif", 700);
                fontPtr(f.f)->lf.escapement = h == t.h ? 100 : 0;
                setBkMode(h, TRANSPARENT);
                extTextOut(d, 10, 20, 0, nullptr, "HELD", nullptr);
            }
            CHECK(has(t.s->px, text) && !has(t.s->px, black));
            CHECK(has(bitmapPtr(bmp)->px, text) && !has(bitmapPtr(bmp)->px, black));
            selectObject(mem, was);
            deleteObject(bmp);
            deleteDC(mem);
        }
    }
}

// Disabled text is light grey on a white window. Many programs paint their dialogs with LTGRAY_BRUSH, though.
static void disabledText() {
    struct Mode { explicit Mode(bool dark) { theme::setDarkMode(dark); } ~Mode() { theme::setDarkMode(false); } };
    for (bool dark : {false, true}) {
        Mode mode(dark);
        const u32 gray = 0xFF000000u | colorFromPixel(sysColor(COLOR_GRAYTEXT));
        for (u32 back : {0xFFFFFFFFu, 0xFFC0C0C0u, 0xFF808080u, 0xFF000000u | colorFromPixel(sysColor(COLOR_WINDOW))})
            for (bool opaque : {false, true}) {
                TestDc t(200, 60, 1, back);
                UseFont f(t.h, -24, "MS Sans Serif", 700);
                setBkMode(t.h, opaque ? OPAQUE : TRANSPARENT);
                setBkColor(t.h, colorFromPixel(back));
                setTextColor(t.h, sysColor(COLOR_GRAYTEXT));
                extTextOut(*dcPtr(t.h), 10, 10, 0, nullptr, "HELD", nullptr);
                int most = 0;                              // these are all greys
                for (u32 c : t.s->px) most = std::max(most, std::abs(int(c & 0xFF) - int(back & 0xFF)));
                CHECK(most >= 38);
                if (back == 0xFFFFFFFFu) CHECK(std::count(t.s->px.begin(), t.s->px.end(), gray) > 100);       // as it always was
            }
        TestDc t(200, 60, 1, 0xFFC0C0C0u);                 // a program's own grey on grey: this removes text
        UseFont f(t.h, -24, "MS Sans Serif", 700);
        extTextOut(*dcPtr(t.h), 10, 10, 0, nullptr, "HELD", nullptr);
        CHECK(std::count(t.s->px.begin(), t.s->px.end(), 0xFFC0C0C0u) < 200 * 60);
        fillRectColor(t.h, {0, 0, 200, 60}, 0xC0C0C0);
        setTextColor(t.h, 0xC0C0C0);
        extTextOut(*dcPtr(t.h), 10, 10, 0, nullptr, "HELD", nullptr);
        CHECK_EQ(std::count(t.s->px.begin(), t.s->px.end(), 0xFFC0C0C0u), 200 * 60);
    }
}

static void fontApi() {
    TestDc t(100, 100, 1);
    UseFont f(t.h, -24, "Arial");
    {
        api::Scratch b(600);
        CHECK_EQ(gdiCall(93, A().w(t.h).p(b)), 1u);
        CHECK_EQ(mem::rd16(b), 27);                                       // from the VDMX table of the font
        CHECK_EQ(mem::rd16(b.ptr(2)) + mem::rd16(b.ptr(4)), 27);
        CHECK_EQ(gdiCall(92, A().w(t.h).w(40).p(b)), 5u);
        CHECK(mem::str(b) == "Arial");
        u16 need = u16(gdiCall(308, A().w(t.h).w(0).p({})));
        CHECK(need > 114 && need < 400);
        CHECK_EQ(gdiCall(308, A().w(t.h).w(need).p(b)), need);
        CHECK_EQ(mem::rd16(b), need);
        CHECK_EQ(mem::rd16(b.ptr(54)), 2048);
        CHECK(mem::str(b.ptr(mem::rd16(b.ptr(106)))) == "Arial");
        CHECK(mem::str(b.ptr(mem::rd16(b.ptr(110)))) == "Regular");
        CHECK_EQ(gdiCall(307, A().w(t.h).w('A').w('Z').p(b)), 1u);        // ABC widths add up to the advance
        api::Scratch w(200);
        CHECK_EQ(gdiCall(350, A().w(t.h).w('A').w('Z').p(w)), 1u);
        for (int i = 0; i < 26; i++) CHECK_EQ(mem::rds16(b.ptr(u16(i * 6))) + mem::rds16(b.ptr(u16(i * 6 + 2))) + mem::rds16(b.ptr(u16(i * 6 + 4))), mem::rds16(w.ptr(u16(i * 2))));
    }
    {
        api::Scratch gm(12), mat(16);
        const u16 id[8] = {0, 1, 0, 0, 0, 0, 0, 1};
        std::memcpy(mem::ptr(mat, 16), id, 16);
        u32 n = gdiCall(309, A().w(t.h).w('H').w(GGO_BITMAP).p(gm).d(0).p({}).p(mat));
        int w = mem::rd16(gm), h = mem::rd16(gm.ptr(2));
        CHECK(w >= 12 && w <= 16 && h >= 17 && h <= 18);
        CHECK_EQ(n, u32((w + 31) / 32 * 4 * h));
        api::Scratch bits(n);
        CHECK_EQ(gdiCall(309, A().w(t.h).w('H').w(GGO_BITMAP).p(gm).d(n).p(bits).p(mat)), n);
        u32 set = 0;
        for (u32 i = 0; i < n; i++) set += u32(__builtin_popcount(mem::rd8(bits.ptr(u16(i)))));
        CHECK(set > 60);
        n = gdiCall(309, A().w(t.h).w('O').w(GGO_NATIVE).p(gm).d(0).p({}).p(mat));
        api::Scratch poly(n);
        CHECK_EQ(gdiCall(309, A().w(t.h).w('O').w(GGO_NATIVE).p(gm).d(n).p(poly).p(mat)), n);
        int contours = 0;
        for (u32 at = 0; at < n; at += mem::rd32(poly.ptr(u16(at)))) { contours++; CHECK_EQ(mem::rd32(poly.ptr(u16(at + 4))), 24u); if (!mem::rd32(poly.ptr(u16(at)))) break; }
        CHECK_EQ(contours, 2);
        CHECK_EQ(gdiCall(309, A().w(t.h).w(' ').w(GGO_NATIVE).p(gm).d(0).p({}).p(mat)), 0u);
    }
    {
        u32 n = gdiCall(311, A().w(t.h).d(0x64616568).d(0).p({}).d(0));   // 'head'
        CHECK_EQ(n, 54u);
        api::Scratch b(54);
        CHECK_EQ(gdiCall(311, A().w(t.h).d(0x64616568).d(0).p(b).d(54)), 54u);
        CHECK_EQ(mem::rd32(b.ptr(12)), 0xF53C0F5Fu);
        CHECK_EQ(gdiCall(311, A().w(t.h).d(0x78787878).d(0).p({}).d(0)), 0xFFFFFFFFu);
        s16 pairs = s16(gdiCall(332, A().w(t.h).w(0).p({})));
        CHECK(pairs > 80);
        api::Scratch k(u32(pairs) * 6);
        CHECK_EQ(s16(gdiCall(332, A().w(t.h).w(u16(pairs)).p(k))), pairs);
        int av = 0;
        for (int i = 0; i < pairs; i++) if (mem::rd16(k.ptr(u16(i * 6))) == 'A' && mem::rd16(k.ptr(u16(i * 6 + 2))) == 'V') av = mem::rds16(k.ptr(u16(i * 6 + 4)));
        CHECK_EQ(av, -2);
    }
    {
        static std::vector<std::string> seen;
        static int stopAfter;
        static FarPtr cb = api::addHostEntry([](Cpu& c) {
            FarPtr lf = api::stackArg<FarPtr>(c, 10), tm = api::stackArg<FarPtr>(c, 6);
            CHECK_EQ(api::stackArg<u32>(c, 0), 0x12345678u);
            CHECK(mem::rd16(tm) == mem::rd16(lf));                        // cell height in both structures
            seen.push_back(mem::str(lf + 18));
            c.ax(int(seen.size()) == stopAfter ? 0 : 7);
            api::farReturn(c, 14);
        }, "enum");
        seen.clear();
        stopAfter = -1;
        CHECK_EQ(gdiCall(70, A().w(t.h).p({}).p(cb).d(0x12345678)), 7u);
        CHECK(std::count(seen.begin(), seen.end(), "Arial") == 1 && std::count(seen.begin(), seen.end(), "Courier New") == 1);
        seen.clear();
        CHECK_EQ(gdiCall(330, A().w(t.h).p(api::Scratch("arial")).p(cb).d(0x12345678)), 7u);
        CHECK_EQ(seen.size(), 4u);
        seen.clear();
        stopAfter = 2;
        CHECK_EQ(gdiCall(330, A().w(t.h).p({}).p(cb).d(0x12345678)), 0u);
        CHECK_EQ(seen.size(), 2u);
        CHECK_EQ(gdiCall(70, A().w(t.h).p(api::Scratch("Nonexistent")).p(cb).d(0x12345678)), 1u);
    }
    {
        api::Scratch rc(6);
        CHECK_EQ(gdiCall(313, A().p(rc).w(6)), 1u);
        CHECK_EQ(mem::rd16(rc.ptr(2)), 3);
        CHECK_EQ(gdiCall(91, A().w(t.h).p({}).w(5)), 0u);                  // bad pointer
        CHECK_EQ(gdiCall(91, A().w(0x7777).p(rc).w(2)), 0u);               // bad DC
        CHECK_EQ(gdiCall(136, A().p(api::Scratch("NOFILE.FON"))), 0u);
        CHECK_EQ(gdiCall(119, A().p(api::Scratch("NOFILE.FON"))), 0u);
    }
    {   // scalable font resource for a font file, then the round trip through AddFontResource
        std::error_code ec;
        std::filesystem::copy_file("/System/Library/Fonts/Supplemental/Georgia.ttf", *vfs::toHost("C:\\WINDOWS\\SYSTEM\\GEORGIA.TTF"), ec);
        CHECK(!ec);
        CHECK_EQ(gdiCall(310, A().w(0).p(api::Scratch("C:\\WINDOWS\\SYSTEM\\GEORGIA.FOT")).p(api::Scratch("GEORGIA.TTF")).p(api::Scratch("C:\\WINDOWS\\SYSTEM"))), 1u);
        CHECK_EQ(gdiCall(310, A().w(0).p(api::Scratch("C:\\WINDOWS\\SYSTEM\\GEORGIA.FOT")).p(api::Scratch("GEORGIA.TTF")).p({})), 0u);
        CHECK_EQ(gdiCall(119, A().p(api::Scratch("GEORGIA.FOT"))), 1u);
        CHECK_EQ(gdiCall(136, A().p(api::Scratch("GEORGIA.FOT"))), 1u);
    }
}

static int inkRows(const Surface& s, int& top, int& bottom) {           // rows with anything but white
    top = -1;
    bottom = -1;
    for (int y = 0; y < s.ph(); y++)
        for (int x = 0; x < s.pw(); x++)
            if (s.px[size_t(y * s.pw() + x)] != 0xFFFFFFFF) { if (top < 0) top = y; bottom = y; break; }
    return bottom - top;
}

static void mappingAndGray() {
    // Upwards y axis: text still hangs below the reference point, rectangles grow downwards.
    TestDc a(200, 60, 1), b(200, 60, 1);
    Dc& up = b.dc();
    up.s.mapMode = MM_ANISOTROPIC;
    up.s.vpOrg = {0, 50};
    up.s.winExtX = 200; up.s.vpExtX = 200;
    up.s.winExtY = 60; up.s.vpExtY = -60;
    UseFont fa(a.h, -13, "Arial"), fb(b.h, -13, "Arial");
    CHECK_EQ(fontInfo(b.h).height, 16);
    textOut(a.h, 5, 20, "Upward axis");
    textOut(b.h, 5, 30, "Upward axis");
    CHECK(a.s->px == b.s->px);
    Rect r{5, 40, 100, 0};
    CHECK_EQ(drawText(b.h, "one two three four five six", r, DT_CALCRECT | DT_WORDBREAK), 32);
    CHECK_EQ(r.bottom, 40 - 32);
    // TA_UPDATECP moves along.
    Dc& d = a.dc();
    d.s.textAlign = TA_UPDATECP;
    d.s.cur = {10, 40};
    int w, h;
    textExtent(a.h, "abc", w, h);
    extTextOut(d, 0, 0, 0, nullptr, "abc", nullptr);
    CHECK_EQ(d.s.cur.x, 10 + w);
    CHECK_EQ(d.s.cur.y, 40);
    d.s.textAlign = 0;

    // GrayString with and without a drawing procedure gives the same picture.
    TestDc g1(200, 40, 1), g2(200, 40, 1);
    UseFont f1(g1.h, -13, "Arial"), f2(g2.h, -13, "Arial");
    static FarPtr proc = api::addHostEntry([](Cpu& c) {
        CHECK_EQ(api::stackArg<u32>(c, 2), 0xCAFEu);
        CHECK_EQ(api::stackArg<u16>(c, 0), 11);
        textOut(api::stackArg<u16>(c, 6), 0, 0, "Grey string");
        c.ax(1);
        api::farReturn(c, 8);
    }, "gray");
    CHECK(grayString(g1.h, 0, {}, api::Scratch("Grey string").ptr().v, 0, 10, 12, 0, 0));
    CHECK(grayString(g2.h, 0, proc, 0xCAFE, 11, 10, 12, 150, 20));
    CHECK(g1.s->px == g2.s->px);
    int top, bottom;
    CHECK(inkRows(*g1.s, top, bottom) > 8);
    CHECK_EQ(g1.dc().s.textColor, 0u);
    CHECK_EQ(g2.dc().s.vpOrg.x, 0);

    // A string split over several TextOut calls lands on the same pixels as one call (integer positions).
    TestDc one(300, 20, 2), parts(300, 20, 2);
    UseFont p1(one.h, -11, "MS Sans Serif"), p2(parts.h, -11, "MS Sans Serif");
    textOut(one.h, 3, 3, "words are placed on whole pixels");
    int x = 3;
    for (std::string_view s : {"words ", "are ", "placed ", "on ", "whole ", "pixels"}) {
        textOut(parts.h, x, 3, s);
        textExtent(parts.h, s, w, h);
        x += w;
    }
    CHECK(one.s->px == parts.s->px);
}

static void palettes() {
    TestDc t(40, 10, 1);
    api::Scratch lp(4 + 4 * 4);
    mem::wr16(lp, 0x300);
    mem::wr16(lp.ptr(2), 4);
    const u32 e[4] = {0x000000FF, 0x0000FF00, 0x00FF0000, 0x01102030};     // the last one may be animated
    std::memcpy(mem::ptr(lp.ptr(4), 16), e, 16);
    u16 pal = u16(gdiCall(360, A().p(lp)));
    CHECK(pal != 0);
    u16 old = u16(gdiCall(361, A().w(t.h).w(pal).w(0)));
    CHECK(old != 0);
    CHECK_EQ(gdiCall(362, A().w(t.h)), 0u);
    for (u32 i = 0; i < 3; i++) fillRectColor(t.h, Rect{int(i) * 10, 0, int(i) * 10 + 10, 10}, 0x01000000 | i);   // PALETTEINDEX
    CHECK_EQ(t.s->px[5], 0xFFFF0000u);
    CHECK_EQ(t.s->px[15], 0xFF00FF00u);
    CHECK_EQ(t.s->px[25], 0xFF0000FFu);
    CHECK_EQ(gdiCall(370, A().w(pal).d(0x0000F010)), 1u);
    api::Scratch b(64);
    CHECK_EQ(gdiCall(363, A().w(pal).w(1).w(10).p(b)), 3u);
    CHECK_EQ(mem::rd32(b), 0x0000FF00u);
    for (int i = 0; i < 4; i++) mem::wr32(b.ptr(u16(i * 4)), 0x01AABBCC);
    gdiCall(367, A().w(pal).w(0).w(4).p(b));                               // changes only the reserved entry
    CHECK_EQ(gdiCall(363, A().w(pal).w(0).w(4).p(b)), 4u);
    CHECK_EQ(mem::rd32(b), 0x000000FFu);
    CHECK_EQ(mem::rd32(b.ptr(12)), 0x01AABBCCu);
    CHECK_EQ(gdiCall(368, A().w(pal).w(300)), 1u);
    CHECK_EQ(gdiCall(363, A().w(pal).w(0).w(0).p({})), 300u);
    gdiCall(361, A().w(t.h).w(old).w(0));
    CHECK(deleteObject(pal));
}

// The same picture for the screen, a metafile and the printer.
static void drawPicture(HDC16 dc) {
    u16 pen = u16(gdiCall(61, A().w(PS_SOLID).w(3).d(0x000000C0)));                       // CreatePen
    u16 brush = u16(gdiCall(66, A().d(0x0000C8FF)));                                      // CreateSolidBrush
    u16 hatch = u16(gdiCall(58, A().w(HS_DIAGCROSS).d(0x00B06000)));                      // CreateHatchBrush
    u16 op = selectObject(dc, pen), ob = selectObject(dc, brush);
    gdiCall(27, A().w(dc).w(10).w(10).w(110).w(80));                                      // Rectangle
    selectObject(dc, hatch);
    gdiCall(24, A().w(dc).w(120).w(10).w(220).w(80));                                     // Ellipse
    api::Scratch pts(12);
    const s16 tri[6] = {230, 80, 280, 10, 330, 80};
    std::memcpy(mem::ptr(pts, 12), tri, 12);
    selectObject(dc, brush);
    gdiCall(36, A().w(dc).p(pts).w(3));                                                   // Polygon
    gdiCall(28, A().w(dc).w(340).w(10).w(390).w(80).w(20).w(20));                         // RoundRect
    gdiCall(20, A().w(dc).w(10).w(90));
    gdiCall(19, A().w(dc).w(390).w(90));
    u16 font = createFontIndirect(-24, 700, true, "Times New Roman"), of = selectObject(dc, font);
    gdiCall(9, A().w(dc).d(0x00800000));                                                  // SetTextColor
    gdiCall(2, A().w(dc).w(TRANSPARENT));
    gdiCall(33, A().w(dc).w(12).w(98).p(api::Scratch("Metafile text")).w(13));            // TextOut
    u16 small = createFontIndirect(-13, 400, false, "Arial");
    selectObject(dc, small);
    api::Scratch rc(8), dx(26);
    mem::wrRect(rc, Rect{200, 98, 330, 122});
    for (int i = 0; i < 12; i++) mem::wr16(dx.ptr(u16(i * 2)), 11);
    gdiCall(1, A().w(dc).d(0x00C0F0C0));                                                  // SetBkColor
    gdiCall(351, A().w(dc).w(204).w(102).w(ETO_OPAQUE | ETO_CLIPPED).p(rc).p(api::Scratch("spaced chars")).w(12).p(dx));
    // A small colour bitmap, stretched.
    std::vector<u8> dib(40 + 3 * 4 * 4, 0);
    dib[0] = 40; dib[4] = 3; dib[8] = 4; dib[12] = 1; dib[14] = 24;
    for (int y = 0; y < 4; y++) for (int x = 0; x < 3; x++) for (int c = 0; c < 3; c++) dib[size_t(40 + y * 12 + x * 3 + c)] = u8((x + y + c) % 3 * 120);
    api::Scratch d(u32(dib.size()));
    std::memcpy(mem::ptr(d, u32(dib.size())), dib.data(), dib.size());
    gdiCall(439, A().w(dc).w(340).w(96).w(48).w(32).w(0).w(0).w(3).w(4).p(d.ptr(40)).p(d).w(DIB_RGB_COLORS).d(SRCCOPY));
    selectObject(dc, of);
    selectObject(dc, op);
    selectObject(dc, ob);
    for (u16 h : {pen, brush, hatch, font, small}) CHECK(deleteObject(h));
}

static void metafiles() {
    TestDc direct(400, 140, 1), played(400, 140, 1), fromDisk(400, 140, 1);
    drawPicture(direct.h);
    drawPicture(direct.h);                                                                // smooth text gets darker, so draw as often
    u16 mdc = u16(gdiCall(125, A().p({})));
    CHECK(mdc != 0);
    drawPicture(mdc);
    drawPicture(mdc);                                                                     // equal objects are recorded once
    u16 mf = u16(gdiCall(126, A().w(mdc)));
    CHECK(mf != 0);
    CHECK_EQ(gdiCall(410, A().w(mf)), 1u);
    CHECK_EQ(gdiCall(123, A().w(played.h).w(mf)), 1u);
    CHECK(played.s->px == direct.s->px);
    CHECK(fontPtr(played.dc().s.font) && fontPtr(played.dc().s.font)->stock);
    // A copy on disk behaves the same.
    u16 disk = u16(gdiCall(151, A().w(mf).p(api::Scratch("C:\\WINDOWS\\TEST.WMF"))));
    CHECK(disk != 0);
    CHECK_EQ(gdiCall(123, A().w(fromDisk.h).w(disk)), 1u);
    CHECK(fromDisk.s->px == direct.s->px);
    CHECK_EQ(gdiCall(127, A().w(disk)), 1u);
    std::vector<u8> file;
    CHECK(vfs::readAll("C:\\WINDOWS\\TEST.WMF", file));
    auto w16 = [&](size_t o) { return file[o] | file[o + 1] << 8; };
    CHECK_EQ(w16(0), 1);
    CHECK_EQ(w16(2), 9);
    CHECK_EQ(w16(4), 0x300);
    CHECK_EQ(size_t(w16(6) | w16(8) << 16) * 2, file.size());
    CHECK(w16(10) >= 6 && w16(10) <= 12);
    // Enumeration with playback by the program, record by record.
    TestDc byRecord(400, 140, 1);
    static int records;
    static u16 lastFunc;
    records = 0;
    static FarPtr cb = api::addHostEntry([](Cpu& c) {
        u16 count = api::stackArg<u16>(c, 4), dc = api::stackArg<u16>(c, 14);
        FarPtr rec = api::stackArg<FarPtr>(c, 6), table = api::stackArg<FarPtr>(c, 10);
        records++;
        lastFunc = mem::rd16(rec + 4);
        gdiCall(176, A().w(dc).p(table).p(rec).w(count));
        c.ax(1);
        api::farReturn(c, 16);
    }, "enummeta");
    CHECK_EQ(gdiCall(175, A().w(byRecord.h).w(mf).p(cb).d(0)), 1u);
    CHECK(records > 40);
    CHECK(lastFunc != 0);
    CHECK(byRecord.s->px == direct.s->px);
    // Placeable file, scaled to a frame, and damaged data.
    std::vector<u8> placeable(22, 0);
    const u16 head[11] = {0xCDD7, 0x9AC6, 0, 0, 0, 400, 140, 96, 0, 0, 0};
    std::memcpy(placeable.data(), head, 22);
    placeable.insert(placeable.end(), file.begin(), file.end());
    TestDc scaled(820, 300, 2);
    Rect frame{10, 10, 810, 290};
    CHECK(playMetafile(scaled.h, placeable.data(), u32(placeable.size()), &frame));
    CHECK_EQ(scaled.dc().s.mapMode, MM_TEXT);
    CHECK(scaled.s->px[size_t(5 * scaled.s->pw() + 5)] == 0xFFFFFFFF);
    savePng(*direct.s, "picture_1x.png");
    savePng(*scaled.s, "picture_scaled_2x.png");
    std::vector<u8> bad = file;
    u32 seed = 12345;
    for (int round = 0; round < 400; round++) {
        bad = file;
        for (int k = 0; k < 6; k++) { seed = seed * 1103515245 + 12345; bad[18 + (seed >> 8) % (bad.size() - 18)] = u8(seed >> 24); }
        if (round % 5 == 0) bad.resize(18 + (seed >> 8) % (bad.size() - 18));
        playMetafile(scaled.h, bad.data(), u32(bad.size()), &frame);
    }
    CHECK_EQ(gdiCall(127, A().w(mf)), 1u);
    CHECK_EQ(gdiCall(127, A().w(mf)), 0u);
}

static void printing() {
    CHECK(kernel::profileString("windows", "device", "") == "Mac Printer,MACPRN,PDF:");
    CHECK(kernel::profileString("devices", "Mac Printer", "") == "MACPRN,PDF:");
    api::Scratch drv("MACPRN"), dev("Mac Printer"), port("PDF:"), dm(68), b(64);
    FarPtr edm = api::lookup("MACPRN", 90);
    CHECK_EQ(u16(api::callFar(edm, A().w(0).w(0).p({}).p(dev).p(port).p({}).p({}).w(0))), 68);
    CHECK_EQ(u16(api::callFar(edm, A().w(0).w(0).p(dm).p(dev).p(port).p({}).p({}).w(DM_OUT_BUFFER))), IDOK);
    CHECK(mem::str(dm) == "Mac Printer");
    mem::wr16(dm.ptr(44), DMORIENT_LANDSCAPE);
    mem::wr16(dm.ptr(46), DMPAPER_LETTER);
    u16 dc = u16(gdiCall(53, A().p(drv).p(dev).p(port).p(dm)));
    CHECK(dc != 0);
    auto caps = [&](int i) { return s16(gdiCall(80, A().w(dc).w(u16(i)))); };
    CHECK_EQ(caps(HORZRES), 3150);
    CHECK_EQ(caps(VERTRES), 2400);
    CHECK_EQ(caps(LOGPIXELSX), 300);
    CHECK_EQ(caps(TECHNOLOGY), DT_RASPRINTER);
    CHECK_EQ(gdiCall(68, A().w(dc)), 1u);
    mem::wr16(dm.ptr(44), DMORIENT_PORTRAIT);
    dc = u16(gdiCall(53, A().p(drv).p(dev).p(port).p(dm)));
    CHECK_EQ(gdiCall(38, A().w(dc).w(GETPHYSPAGESIZE).w(0).p({}).p(b)), 1u);
    CHECK_EQ(mem::rd16(b), 2550);
    CHECK_EQ(mem::rd16(b.ptr(2)), 3300);
    mem::wr16(b, NEXTBAND);
    CHECK_EQ(gdiCall(38, A().w(dc).w(QUERYESCSUPPORT).w(2).p(b).p({})), 1u);
    mem::wr16(b, PASSTHROUGH);
    CHECK_EQ(gdiCall(38, A().w(dc).w(QUERYESCSUPPORT).w(2).p(b).p({})), 0u);
    CHECK_EQ(s16(gdiCall(380, A().w(dc))), -1);                                           // EndPage without a document

    static int aborts;
    static bool go;
    aborts = 0;
    go = true;
    static FarPtr abortProc = api::addHostEntry([](Cpu& c) { aborts++; c.ax(go); api::farReturn(c, 4); }, "abort");
    CHECK_EQ(gdiCall(381, A().w(dc).p(abortProc)), 1u);
    api::Scratch docName("Test document"), out("C:\\WINDOWS\\OUT.PDF"), di(10);
    mem::wr16(di, 10);
    mem::wrFar(di.ptr(2), docName);
    mem::wrFar(di.ptr(6), out);
    CHECK(s16(gdiCall(377, A().w(dc).p(di))) > 0);
    CHECK_EQ(gdiCall(379, A().w(dc)), 1u);
    {
        UseFont f(dc, -50, "Arial");                                                      // 12 pt at 300 dpi
        setBkMode(dc, TRANSPARENT);
        textOut(dc, 200, 200, "Vector text line one");
        textOut(dc, 200, 260, "Vector text line two, underneath");
        textOut(dc, 201, 260, "Vector text line two, underneath");                        // double strike
        textOut(dc, 200, 400, "inverted by a raster operation");
        invertRect(dc, Rect{190, 390, 1100, 470});
    }
    gdiCall(3, A().w(dc).w(MM_ANISOTROPIC));
    gdiCall(12, A().w(dc).w(400).w(140));
    gdiCall(14, A().w(dc).w(2000).w(700));
    gdiCall(13, A().w(dc).w(200).w(700));
    drawPicture(dc);
    CHECK_EQ(gdiCall(380, A().w(dc)), 1u);
    CHECK_EQ(aborts, 1);
    gdiCall(3, A().w(dc).w(MM_TEXT));
    gdiCall(13, A().w(dc).w(0).w(0));
    // Second page through the banding interface.
    CHECK_EQ(gdiCall(38, A().w(dc).w(NEXTBAND).w(0).p({}).p(b)), 1u);
    CHECK_EQ(mem::rdRect(b).w(), 2400);
    { UseFont f(dc, -100, "Times New Roman"); textOut(dc, 100, 100, "Page two"); }
    CHECK_EQ(gdiCall(38, A().w(dc).w(NEXTBAND).w(0).p({}).p(b)), 1u);
    CHECK(mem::rdRect(b).empty());
    CHECK_EQ(gdiCall(378, A().w(dc)), 1u);
    std::string pdf = *vfs::toHost("C:\\WINDOWS\\OUT.PDF");
    PDFDocument* doc = [[PDFDocument alloc] initWithURL:[NSURL fileURLWithPath:@(pdf.c_str())]];
    CHECK_EQ(doc.pageCount, 2u);
    if (doc.pageCount == 2) {
        NSString* one = [doc pageAtIndex:0].string;
        CHECK([one containsString:@"Vector text line one"]);
        CHECK([one containsString:@"Metafile text"]);
        CHECK(![one containsString:@"inverted"]);                                          // must stay raster
        CHECK([[doc pageAtIndex:1].string containsString:@"Page two"]);
        CHECK_EQ(int([[doc pageAtIndex:0] boundsForBox:kPDFDisplayBoxMediaBox].size.width), 612);
        if (!g_out.empty()) [doc writeToFile:@((g_out + "/print.pdf").c_str())];
        if (!g_out.empty()) {
            NSImage* im = [[doc pageAtIndex:0] thumbnailOfSize:NSMakeSize(1224, 1584) forBox:kPDFDisplayBoxMediaBox];
            NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:im.TIFFRepresentation];
            [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@((g_out + "/print_page1.png").c_str()) atomically:YES];
        }
    }
    // The abort procedure can stop a job.
    CHECK(s16(gdiCall(377, A().w(dc).p(di))) > 0);
    CHECK_EQ(gdiCall(379, A().w(dc)), 1u);
    go = false;
    CHECK_EQ(s16(gdiCall(380, A().w(dc))), -2);
    CHECK_EQ(s16(gdiCall(379, A().w(dc))), -1);
    go = true;
    // A document without a file name goes to the platform.
    mem::wr32(di.ptr(6), 0);
    CHECK(s16(gdiCall(377, A().w(dc).p(di))) > 0);
    CHECK_EQ(gdiCall(379, A().w(dc)), 1u);
    { UseFont f(dc, -50, "Arial"); textOut(dc, 100, 100, "To the platform"); }
    CHECK_EQ(gdiCall(380, A().w(dc)), 1u);
    CHECK_EQ(gdiCall(378, A().w(dc)), 1u);
    CHECK_EQ(gdiCall(68, A().w(dc)), 1u);
    PrintSetup s;
    s.landscape = true; s.copies = 3; s.paperWpt = 595.3; s.paperHpt = 841.9;
    u8 raw[68];
    encodeDevMode(s, raw);
    PrintSetup back;
    CHECK(decodeDevMode(raw, 68, back));
    CHECK(back.landscape && back.copies == 3 && std::abs(back.paperWpt - 595.3) < 0.5);
}

static void everything() {
    metrics();
    drawTextRules();
    fntFormat();
    monoBitmap();
    enumeration();
    drawnOverAgain();
    fontApi();
    darkAppearance();
    disabledText();
    mappingAndGray();
    palettes();
    metafiles();
    printing();
    for (int s : {1, 2}) { dialogSample(s); fontSample(s); effects(s); }
}

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc > 1) { g_out = argv[1]; std::filesystem::create_directories(g_out); }
        std::string root = std::string(NSTemporaryDirectory().UTF8String) + "macwin3-text-XXXXXX";
        if (!mkdtemp(root.data())) { perror("mkdtemp"); return 2; }
        headless::Options o;
        o.scale = 2;
        o.screenshotDir = root;
        setPlatform(headless::create(o));
        mainexec::install([](std::function<void()> f, bool) { f(); });     // the main thread only waits here
        for (bool dark : {true, false}) {
            theme::setDarkMode(dark);
            for (int s : {1, 2}) theme::prewarm(s);
        }
        kernel::registerApi();
        vfs::init(root + "/c");
        kernel::dosInit();
        registerApi();
        api::finalize(true);
        init();
        static bool done = false;                          // an exception of the host ends the task, not the program
        sched::create([](Task& t) {
            u16 stack = mem::allocSelectors(1);
            mem::setDescriptor(stack, mem::linearAlloc(0x10000), 0xFFFF, mem::kPresent | mem::kWritable, 0);
            t.cpu.loadSeg(S_SS, stack);
            t.cpu.sp(0xFFF0);
            t.hInst = stack;
            @autoreleasepool {
                try {
                    everything();
                } catch (GuestFault& f) {
                    printf("FAILED: guest fault %04x:%04x %s\n", f.sel, f.off, f.what.c_str());
                    g_failed++;
                }
            }
            done = true;
        });
        sched::waitAll();
        if (!done) { printf("FAILED: the tests ended early\n"); g_failed++; }
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        printf("%d checks, %d failed\n", g_checks, g_failed);
    }
    return g_failed ? 1 : 0;
}

// USER is not needed here.
#define WEAK __attribute__((weak))
namespace hostevents {
WEAK void post(InputEvent) {}
WEAK std::shared_ptr<MenuModel> menuWillOpen(HostWin, HMENU16, int, bool) { return {}; }
WEAK void menuHighlight(HostWin, HMENU16, u16, u16) {}
WEAK void menuClosed(HostWin) {}
WEAK void popupClosed() {}
}
