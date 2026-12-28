// GDI tests: raster operation and geometry invariants, regions, DIBs, icons; renders scenes to PNG.
//
//   gdi_test [output directory]
//
// Links with mw_core and mw_gdi. Built with -DGDI_TEST_STUBS it only needs mw_core and the raster half of
// src/gdi (objects, dc, region, raster, bitmap, shapes, theme_glue, gdi) plus platform/mac/theme.mm.
#define Point MacTypesPoint                                 // Carbon's names clash with the guest types
#define Rect MacTypesRect
#define ResType MacTypesResType
#include <CoreFoundation/CoreFoundation.h>
#include <ImageIO/ImageIO.h>
#undef Point
#undef Rect
#undef ResType

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <random>
#include <set>

#include "gdi/print.h"
#include "gdi/raster_internal.h"
#include "kernel/module.h"
#include "platform/mac/theme.h"

using namespace win16;

static int g_scale = 1;
static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { g_checks++; long long a_ = (long long)(a), b_ = (long long)(b); if (a_ != b_) { g_fail++; \
    printf("FAIL %s:%d: %s = %lld (0x%llx), expected %lld (0x%llx)\n", __FILE__, __LINE__, #a, a_, a_, b_, b_); } } while (0)

// ---- fake platform -------------------------------------------------------------------------------
namespace {
class TestPlatform : public Platform {
public:
    const char* name() const override { return "test"; }
    void screenSize(int& w, int& h) override { w = 1512; h = 982; }
    Rect workArea() override { return {0, 25, 1512, 900}; }
    int scale() override { return g_scale; }
    int captionHeight() override { return 28; }
    HostWin createWindow(const HostWindowDesc&, std::shared_ptr<Surface>) override { return 1; }
    void destroyWindow(HostWin) override {}
    void updateWindow(HostWin, const HostWindowDesc&, std::shared_ptr<Surface>) override {}
    void showWindow(HostWin, bool, bool, bool, bool) override {}
    void raise(HostWin, HostWin) override {}
    void activate(HostWin) override {}
    void enable(HostWin, bool) override {}
    void present(HostWin, Rect) override {}
    void setWindowIcon(HostWin, const HostImage&) override {}
    void setDocumentPath(HostWin, const std::string&) override {}
    void setMenu(HostWin, std::shared_ptr<MenuModel>) override {}
    u16 trackPopup(HostWin, std::shared_ptr<MenuModel>, int, int, bool, const sched::Serve&) override { return 0; }
    void closeMenu(std::shared_ptr<MenuModel>) override {}
    void setCapture(HostWin) override {}
    void setCursor(const HostCursor&) override {}
    Point cursorPos() override { return {}; }
    void warpCursor(Point) override {}
    bool keyDown(u8) override { return false; }
    void beep(u16) override {}
    bool messageBox(MessageBoxReq&) override { return false; }
    bool fileDialog(FileDialogReq&) override { return false; }
    bool colorDialog(ColorDialogReq&) override { return false; }
    bool fontDialog(FontDialogReq&) override { return false; }
    bool printDialog(PrintDialogReq&) override { return false; }
    void submitPrintJob(const std::string&, const std::string&, int, bool) override {}
    void setClipboard(const ClipboardData&) override {}
    ClipboardData getClipboard() override { return {}; }
    u32 clipboardSerial() override { return 0; }
    bool openExternal(const std::string&) override { return false; }
    void setAppIdentity(const std::string&, const HostImage&) override {}
    void appCrashed(const std::string&, const std::string&) override {}
};
}  // namespace

#ifdef GDI_TEST_STUBS
namespace {
TestPlatform g_platform;
struct MetaRec { u16 func; std::vector<u16> params; };
std::vector<MetaRec> g_meta;
std::map<u16, FarPtr> g_globals;
}  // namespace
Platform& platform() { return g_platform; }
namespace gdi {
struct MetaRecorder {};
struct PrintJob {};
struct RealFont {};
void textInit() {}
void registerTextApi(api::ModuleDef&) {}
void registerMetafileApi(api::ModuleDef&) {}
void registerPrintApi(api::ModuleDef&) {}
void registerPaletteApi(api::ModuleDef&) {}
void metaRecord(Dc& dc, u16 f, const std::vector<u16>& p) { if (isMeta(dc)) g_meta.push_back({f, p}); }
void metaRecordObject(Dc& dc, HGDIOBJ16 h) { if (isMeta(dc)) g_meta.push_back({META_SELECTOBJECT, {h}}); }
bool printerCanvas(Dc&, Canvas&, std::unique_lock<std::mutex>&) { return false; }
std::unique_ptr<Dc> createPrinterDC(bool, FarPtr) { return nullptr; }
int printerDeviceCaps(const Dc&, int) { return 0; }
}
namespace kernel {
FarPtr globalLock(u16 h) { auto it = g_globals.find(h); return it == g_globals.end() ? FarPtr() : it->second; }
bool globalUnlock(u16) { return false; }
u32 globalSize(u16 h) { return globalLock(h) ? mem::desc(globalLock(h).sel()).limit + 1 : 0; }
}
#endif

// ---- guest call helpers --------------------------------------------------------------------------
static void push(api::Args& a, int v) { a.w(u16(v)); }
static void push(api::Args& a, u32 v) { a.d(v); }
static void push(api::Args& a, FarPtr v) { a.p(v); }
static void push(api::Args& a, const api::Scratch& v) { a.p(v.ptr()); }
template <class... A> u32 G(const char* name, const A&... args) {
    api::Args a;
    (push(a, args), ...);
    FarPtr f = api::lookup("GDI", name);
    if (!f) { printf("FAIL no export %s\n", name); g_fail++; return 0; }
    u16 sp = cpu().sp();
    u32 r = api::callFar(f, a);
    if (cpu().sp() != sp) { printf("FAIL %s unbalanced the stack\n", name); g_fail++; }
    return r;
}
template <class... A> u16 GW(const char* n, const A&... a) { return u16(G(n, a...)); }
template <class... A> s16 GI(const char* n, const A&... a) { return s16(G(n, a...)); }
constexpr u32 rgb(int r, int g, int b) { return u32(r) | u32(g) << 8 | u32(b) << 16; }

static bool savePng(const std::string& path, const u32* px, int w, int h) {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(const_cast<u32*>(px), size_t(w), size_t(h), 8, size_t(w) * 4, cs,
                                           u32(kCGImageAlphaPremultipliedFirst) | u32(kCGBitmapByteOrder32Little));
    CGImageRef img = CGBitmapContextCreateImage(c);
    CFStringRef s = CFStringCreateWithCString(nullptr, path.c_str(), kCFStringEncodingUTF8);
    CFURLRef url = CFURLCreateWithFileSystemPath(nullptr, s, kCFURLPOSIXPathStyle, false);
    CGImageDestinationRef d = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
    bool ok = false;
    if (d) { CGImageDestinationAddImage(d, img, nullptr); ok = CGImageDestinationFinalize(d); CFRelease(d); }
    CFRelease(url); CFRelease(s); CGImageRelease(img); CGContextRelease(c); CGColorSpaceRelease(cs);
    return ok;
}

struct Win {                                               // a window DC on its own surface
    std::shared_ptr<Surface> s;
    u16 dc;
    int dirtyCalls = 0;
    Rect dirty;
    Win(int w, int h, int scale, int ox = 0, int oy = 0, std::optional<Region> vis = {}) : s(std::make_shared<Surface>(w, h, scale)) {
        dc = gdi::createWindowDC(0x1234);
        gdi::bindWindowDC(dc, s, ox, oy, w - ox, h - oy, vis ? *vis : Region(Rect{0, 0, w - ox, h - oy}),
                          [this](Rect r) { dirtyCalls++; dirty = dirty.unite(r); });
    }
    ~Win() { gdi::deleteDC(dc); }
    u32 at(int x, int y) const { return s->px[size_t(y * s->scale) * size_t(s->pw()) + size_t(x * s->scale)]; }
    void noise(u32 seed) {
        std::mt19937 rng(seed);
        for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) {
            u32 c = 0xFF000000u | (rng() & 0xFFFFFF);
            for (int j = 0; j < s->scale; j++) for (int i = 0; i < s->scale; i++) s->px[size_t(y * s->scale + j) * size_t(s->pw()) + size_t(x * s->scale + i)] = c;
        }
    }
    void clear(u32 px = 0xFFFFFFFFu) { std::fill(s->px.begin(), s->px.end(), px); }
    std::set<std::pair<int, int>> pixels(u32 px) const {
        std::set<std::pair<int, int>> r;
        for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) if (at(x, y) == px) r.insert({x, y});
        return r;
    }
    Rect box(u32 c) const {                                // guest pixels containing any native pixel of colour c
        Rect b{INT32_MAX, INT32_MAX, 0, 0};
        const int k = s->scale;
        for (int y = 0; y < s->ph(); y++) for (int x = 0; x < s->pw(); x++) if (s->px[size_t(y) * size_t(s->pw()) + size_t(x)] == c)
            b = {std::min(b.left, x / k), std::min(b.top, y / k), std::max(b.right, x / k + 1), std::max(b.bottom, y / k + 1)};
        return b;
    }
    bool blocky() const {                                  // every guest pixel uniform
        for (int y = 0; y < s->ph(); y++) for (int x = 0; x < s->pw(); x++) if (s->px[size_t(y) * size_t(s->pw()) + size_t(x)] != at(x / s->scale, y / s->scale)) return false;
        return true;
    }
};
static void show(const Win& w, int x0, int y0, int x1, int y1) {
    for (int y = y0; y < y1; y++) { for (int x = x0; x < x1; x++) putchar(w.at(x, y) == 0xFFFFFFFFu ? '.' : '#'); putchar('\n'); }
}

// ---- tests ---------------------------------------------------------------------------------------
static void testObjects() {
    u16 wb = GW("GETSTOCKOBJECT", WHITE_BRUSH);
    CHECK(wb != 0);
    CHECK_EQ(GW("DELETEOBJECT", wb), 1);
    CHECK_EQ(GW("GETSTOCKOBJECT", WHITE_BRUSH), wb);
    CHECK_EQ(GW("GETSTOCKOBJECT", 9), 0);
    CHECK_EQ(GW("ISGDIOBJECT", wb), GDIOBJ_BRUSH);
    api::Scratch buf(64u);
    u16 pen = GW("CREATEPEN", PS_DASH, 3, rgb(1, 2, 3));
    CHECK_EQ(GI("GETOBJECT", pen, 10, buf), 10);
    CHECK_EQ(mem::rd16(buf), PS_DASH);
    CHECK_EQ(mem::rd16(buf.ptr(2)), 3);
    CHECK_EQ(mem::rd32(buf.ptr(6)), rgb(1, 2, 3));
    mem::wr32(buf.ptr(4), 0xAAAAAAAA);
    CHECK_EQ(GI("GETOBJECT", pen, 4, buf), 4);
    CHECK_EQ(mem::rd32(buf.ptr(4)), 0xAAAAAAAA);
    u16 mdc = GW("CREATECOMPATIBLEDC", 0);
    u16 old = GW("SELECTOBJECT", mdc, pen);
    CHECK_EQ(old, GW("GETSTOCKOBJECT", BLACK_PEN));
    CHECK_EQ(GW("DELETEOBJECT", pen), 0);                  // selected
    CHECK_EQ(GW("SAVEDC", mdc), 1);
    GW("SELECTOBJECT", mdc, old);
    CHECK_EQ(GW("DELETEOBJECT", pen), 0);                  // still referenced by the saved state
    CHECK_EQ(GW("RESTOREDC", mdc, -1), 1);
    CHECK_EQ(GW("SELECTOBJECT", mdc, old), pen);
    CHECK_EQ(GW("DELETEOBJECT", pen), 1);
    CHECK_EQ(GW("DELETEOBJECT", pen), 0);
    CHECK_EQ(GI("GETOBJECT", pen, 10, buf), 0);
    u16 bm = GW("CREATEBITMAP", 9, 5, 1, 1, FarPtr());
    CHECK_EQ(GI("GETOBJECT", bm, 14, buf), 14);
    CHECK_EQ(mem::rd16(buf.ptr(6)), 2);
    CHECK_EQ(mem::rd8(buf.ptr(9)), 1);
    u16 def = GW("SELECTOBJECT", mdc, bm);
    CHECK(def != 0);
    u16 mdc2 = GW("CREATECOMPATIBLEDC", 0);
    CHECK_EQ(GW("SELECTOBJECT", mdc2, bm), 0);             // only one DC at a time
    CHECK_EQ(GW("SELECTOBJECT", mdc2, def), def);
    CHECK_EQ(GW("DELETEDC", mdc), 1);
    CHECK_EQ(GW("SELECTOBJECT", mdc2, bm), def);
    CHECK_EQ(GW("DELETEDC", mdc2), 1);
    CHECK_EQ(GW("DELETEOBJECT", bm), 1);
    u16 cb = 0;
    { Win w(10, 10, g_scale); cb = GW("CREATECOMPATIBLEBITMAP", w.dc, 7, 3); }
    CHECK_EQ(GI("GETOBJECT", cb, 14, buf), 14);
    CHECK_EQ(mem::rd16(buf.ptr(2)), 7);
    CHECK_EQ(mem::rd16(buf.ptr(6)), 22);
    CHECK_EQ(mem::rd8(buf.ptr(8)), 1);
    CHECK_EQ(mem::rd8(buf.ptr(9)), 24);
    CHECK_EQ(gdi::bitmapPtr(cb)->scale, g_scale);
    GW("DELETEOBJECT", cb);
    CHECK_EQ(GI("MULDIV", 100, 7, 3), 233);
    CHECK_EQ(GI("MULDIV", -100, 5, 3), -167);
    CHECK_EQ(GI("MULDIV", 30000, 30000, 1), -32768);
    CHECK_EQ(GI("MULDIV", 1, 1, 0), -32768);
}

static u32 ropBits(u8 rop, u32 p, u32 s, u32 d) {          // reference implementation, bit by bit
    u32 r = 0;
    for (int b = 0; b < 24; b++) { int i = (p >> b & 1) << 2 | (s >> b & 1) << 1 | (d >> b & 1); r |= u32(rop >> i & 1) << b; }
    return r | 0xFF000000u;
}
static void testRops() {
    const int W = 24, H = 12;
    Win dst(W, H, g_scale, 3, 2), src(W, H, g_scale), src1(W, H, 1);
    std::mt19937 rng(7);
    // Random 8x8 colour pattern.
    u16 pbm = GW("CREATEBITMAP", 8, 8, 1, 24, FarPtr());
    gdi::Bitmap* pb = gdi::bitmapPtr(pbm);
    for (u32& c : pb->px) c = 0xFF000000u | (rng() & 0xFFFFFF);
    std::vector<u32> pat = pb->px;
    u16 br = GW("CREATEPATTERNBRUSH", pbm);
    GW("DELETEOBJECT", pbm);
    GW("SELECTOBJECT", dst.dc, br);
    src.noise(3);
    src1.noise(4);
    int bad = 0;
    for (int pass = 0; pass < 2; pass++) for (int r = 0; r < 256; r++) {
        Win& sw = pass ? src1 : src;
        dst.noise(u32(r));
        std::vector<u32> before(size_t(W * H));
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) before[size_t(y * W + x)] = dst.at(x, y);
        CHECK_EQ(GW("BITBLT", dst.dc, 1, 1, 15, 7, sw.dc, 2, 3, u32(r) << 16), 1);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            int dx = x - 3, dy = y - 2;
            u32 want = before[size_t(y * W + x)];
            if (dx >= 1 && dx < 16 && dy >= 1 && dy < 8) want = ropBits(u8(r), pat[size_t((y & 7) * 8 + (x & 7))], sw.at(dx - 1 + 2, dy - 1 + 3), want);
            if (dst.at(x, y) != want) bad++;
        }
        if (!dst.blocky()) bad++;
    }
    CHECK_EQ(bad, 0);
    // Binary operations through a rectangle and a thin line.
    GW("SELECTOBJECT", dst.dc, GW("GETSTOCKOBJECT", WHITE_BRUSH));
    u16 solid = GW("CREATESOLIDBRUSH", rgb(0x12, 0x9A, 0x5C)), pen = GW("CREATEPEN", PS_SOLID, 1, rgb(0x12, 0x9A, 0x5C));
    GW("SELECTOBJECT", dst.dc, solid);
    GW("SELECTOBJECT", dst.dc, pen);
    const u32 P = 0xFF129A5C;
    auto rop2 = [&](int op, u32 d) -> u32 {
        const u32 f[17] = {0, 0, ~(P | d), d & ~P, ~P, P & ~d, ~d, P ^ d, ~(P & d), P & d, ~(P ^ d), d, d | ~P, P, P | ~d, P | d, ~0u};
        return f[op] | 0xFF000000u;
    };
    bad = 0;
    for (int op = 1; op <= 16; op++) {
        dst.noise(u32(op));
        u32 a = dst.at(3 + 4, 2 + 3), b = dst.at(3 + 2, 2 + 1), c = dst.at(3 + 9, 2 + 3);
        GW("SETROP2", dst.dc, op);
        GW("RECTANGLE", dst.dc, 2, 1, 7, 6);
        G("MOVETO", dst.dc, 8, 3);
        GW("LINETO", dst.dc, 12, 3);
        if (dst.at(7, 5) != rop2(op, a) || dst.at(5, 3) != rop2(op, b) || dst.at(12, 5) != rop2(op, c)) bad++;
    }
    CHECK_EQ(bad, 0);
    gdi::resetDC(dst.dc);
    GW("DELETEOBJECT", solid); GW("DELETEOBJECT", pen); GW("DELETEOBJECT", br);
}

static void testMono() {
    Win w(40, 20, g_scale);
    u16 mdc = GW("CREATECOMPATIBLEDC", w.dc);
    api::Scratch bits(16u);
    const u8 rows[4] = {0xA5, 0, 0x3C, 0};
    std::memcpy(mem::ptr(bits, 4), rows, 4);
    u16 bm = GW("CREATEBITMAP", 8, 2, 1, 1, bits);
    GW("SELECTOBJECT", mdc, bm);
    G("SETTEXTCOLOR", w.dc, rgb(255, 0, 0));
    G("SETBKCOLOR", w.dc, rgb(0, 0, 255));
    GW("BITBLT", w.dc, 0, 0, 8, 2, mdc, 0, 0, SRCCOPY);
    CHECK_EQ(w.at(0, 0), 0xFF0000FF);                      // 1 -> background
    CHECK_EQ(w.at(1, 0), 0xFFFF0000);                      // 0 -> text
    CHECK_EQ(w.at(2, 1), 0xFF0000FF);
    CHECK(w.blocky());
    // Colour -> mono: the source DC's background colour becomes 1.
    u16 m2 = GW("CREATECOMPATIBLEDC", w.dc), b2 = GW("CREATEBITMAP", 8, 2, 1, 1, FarPtr());
    GW("SELECTOBJECT", m2, b2);
    G("SETBKCOLOR", w.dc, rgb(255, 0, 0));
    GW("BITBLT", m2, 0, 0, 8, 2, w.dc, 0, 0, SRCCOPY);
    api::Scratch out(16u);
    CHECK_EQ(G("GETBITMAPBITS", b2, u32(4), out), 4);
    CHECK_EQ(mem::rd8(out), 0x5A);
    CHECK_EQ(mem::rd8(out.ptr(2)), 0xC3);
    // Mono -> mono ignores colours.
    GW("BITBLT", m2, 0, 0, 8, 2, mdc, 0, 0, NOTSRCCOPY);
    G("GETBITMAPBITS", b2, u32(4), out);
    CHECK_EQ(mem::rd8(out), 0x5A);
    // Pixels and brushes on a monochrome bitmap.
    CHECK_EQ(G("SETPIXEL", m2, 0, 0, rgb(250, 250, 200)), rgb(255, 255, 255));
    CHECK_EQ(G("GETPIXEL", m2, 0, 0), rgb(255, 255, 255));
    CHECK_EQ(G("GETPIXEL", m2, 8, 0), 0xFFFFFFFFu);
    // The classic transparent blit.
    w.clear(0xFF00FF00);
    GW("BITBLT", w.dc, 0, 0, 8, 2, mdc, 0, 0, SRCAND);
    GW("DELETEDC", mdc); GW("DELETEDC", m2);
    // 50 % grey dithers on a monochrome target.
    u16 m3 = GW("CREATECOMPATIBLEDC", 0), b3 = GW("CREATEBITMAP", 16, 16, 1, 1, FarPtr());
    GW("SELECTOBJECT", m3, b3);
    gdi::fillRect(m3, {0, 0, 16, 16}, GW("GETSTOCKOBJECT", GRAY_BRUSH));
    int on = 0;
    for (u32 c : gdi::bitmapPtr(b3)->px) on += c == 0xFFFFFFFFu;
    CHECK_EQ(on, 128);
    GW("DELETEDC", m3);
    for (u16 h : {bm, b2, b3}) CHECK_EQ(GW("DELETEOBJECT", h), 1);
}

static void testOverlapAndStretch() {
    std::mt19937 rng(5);
    int bad = 0;
    for (int it = 0; it < 60; it++) {                      // overlapping copies inside one surface
        Win w(40, 30, g_scale);
        w.noise(u32(it));
        std::vector<u32> b(40 * 30);
        for (int i = 0; i < 1200; i++) b[size_t(i)] = w.at(i % 40, i / 40);
        int x = int(rng() % 30), y = int(rng() % 20), sx = int(rng() % 30) - 4, sy = int(rng() % 20) - 4, cx = int(rng() % 20), cy = int(rng() % 15);
        GW("BITBLT", w.dc, x, y, cx, cy, w.dc, sx, sy, SRCCOPY);
        for (int i = 0; i < 1200; i++) {
            int px = i % 40, py = i / 40, qx = px - x + sx, qy = py - y + sy;
            bool in = px >= x && px < x + cx && py >= y && py < y + cy && qx >= 0 && qy >= 0 && qx < 40 && qy < 30;
            if (w.at(px, py) != (in ? b[size_t(qy * 40 + qx)] : b[size_t(i)])) bad++;
        }
    }
    CHECK_EQ(bad, 0);
    // Mirroring through negative extents.
    Win s(12, 9, g_scale), d(40, 30, g_scale);
    s.noise(1);
    GW("SETSTRETCHBLTMODE", d.dc, COLORONCOLOR);
    GW("STRETCHBLT", d.dc, 0, 0, 12, 9, s.dc, 11, 0, -12, 9, SRCCOPY);
    GW("STRETCHBLT", d.dc, 11, 20, -12, -9, s.dc, 0, 0, 12, 9, SRCCOPY);
    bad = 0;
    for (int y = 0; y < 9; y++) for (int x = 0; x < 12; x++) bad += (d.at(x, y) != s.at(11 - x, y)) + (d.at(x, 12 + y) != s.at(11 - x, 8 - y));
    CHECK_EQ(bad, 0);
    // Enlarging by three replicates pixels, shrinking keeps, ANDs or ORs them.
    GW("STRETCHBLT", d.dc, 2, 1, 36, 27, s.dc, 0, 0, 12, 9, SRCCOPY);
    bad = 0;
    for (int y = 0; y < 27; y++) for (int x = 0; x < 36; x++) bad += d.at(x + 2, y + 1) != s.at(x / 3, y / 3);
    CHECK_EQ(bad, 0);
    Win t(12, 9, 1);
    for (int mode : {BLACKONWHITE, WHITEONBLACK}) {
        GW("SETSTRETCHBLTMODE", t.dc, mode);
        GW("STRETCHBLT", t.dc, 0, 0, 4, 3, s.dc, 0, 0, 12, 9, SRCCOPY);
        for (int y = 0; y < 3; y++) for (int x = 0; x < 4; x++) {
            u32 v = mode == BLACKONWHITE ? ~0u : 0xFF000000u;
            for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) v = mode == BLACKONWHITE ? v & s.at(x * 3 + i, y * 3 + j) : v | s.at(x * 3 + i, y * 3 + j);
            bad += t.at(x, y) != v;
        }
    }
    CHECK_EQ(bad, 0);
}

static std::vector<u32> snap(const Win& w) { return w.s->px; }
static void testLines() {
    Win w(60, 60, g_scale);
    const u32 K = 0xFF000000u;
    auto line = [&](int x0, int y0, int x1, int y1) { w.clear(); G("MOVETO", w.dc, x0, y0); GW("LINETO", w.dc, x1, y1); return w.pixels(K); };
    auto p = line(5, 5, 10, 5);
    CHECK_EQ(p.size(), 5);
    CHECK(p.count({5, 5}) && p.count({9, 5}) && !p.count({10, 5}));
    CHECK_EQ(G("GETCURRENTPOSITION", w.dc), make32(10, 5));
    p = line(10, 5, 5, 5);
    CHECK(p.size() == 5 && p.count({10, 5}) && !p.count({5, 5}));
    CHECK_EQ(line(7, 7, 7, 7).size(), 0);
    int bad = 0;
    for (int x = 0; x < 60; x += 3) for (int y = 0; y < 60; y += 3) {
        auto q = line(30, 30, x, y);
        size_t n = size_t(std::max(std::abs(x - 30), std::abs(y - 30)));
        if (q.size() != n || (n && (!q.count({30, 30}) || q.count({x, y})))) bad++;
    }
    CHECK_EQ(bad, 0);
    // A closed or self-touching XOR figure undoes itself, whatever the pen.
    const int pens[][2] = {{PS_SOLID, 1}, {PS_SOLID, 0}, {PS_DOT, 1}, {PS_DASHDOT, 1}, {PS_SOLID, 2}, {PS_SOLID, 3}, {PS_SOLID, 7}, {PS_INSIDEFRAME, 5}, {PS_NULL, 1}};
    api::Scratch pts(64u);
    const s16 xy[] = {5, 5, 50, 20, 12, 40, 40, 3, 8, 30};
    for (int i = 0; i < 10; i++) mem::wr16(pts.ptr(u16(i * 2)), u16(xy[i]));
    for (auto& pp : pens) {
        u16 pen = GW("CREATEPEN", pp[0], pp[1], rgb(200, 100, 55)), br = GW("CREATEHATCHBRUSH", HS_DIAGCROSS, rgb(9, 99, 199));
        GW("SELECTOBJECT", w.dc, pen);
        GW("SELECTOBJECT", w.dc, br);
        for (int rop : {R2_XORPEN, R2_NOT, R2_NOTXORPEN}) {
            GW("SETROP2", w.dc, rop);
            w.noise(9);
            auto before = snap(w);
            for (int k = 0; k < 2; k++) {
                GW("POLYLINE", w.dc, pts, 5);
                GW("POLYGON", w.dc, pts, 5);
                GW("RECTANGLE", w.dc, 4, 6, 44, 39);
                GW("ELLIPSE", w.dc, 10, 5, 57, 40);
                GW("ROUNDRECT", w.dc, 3, 3, 50, 50, 14, 10);
                GW("ARC", w.dc, 5, 5, 55, 45, 50, 0, 0, 30);
                GW("PIE", w.dc, 5, 5, 55, 45, 50, 0, 0, 30);
                GW("CHORD", w.dc, 5, 5, 55, 45, 0, 30, 50, 0);
                if (!k) { CHECK(w.blocky()); CHECK((snap(w) != before) == (pp[0] != PS_NULL || true)); }
            }
            CHECK(snap(w) == before);
        }
        // Copy mode must be idempotent.
        GW("SETROP2", w.dc, R2_COPYPEN);
        w.noise(10);
        for (int k = 0; k < 2; k++) {
            static std::vector<u32> first;
            GW("ELLIPSE", w.dc, 10, 5, 57, 40);
            GW("ROUNDRECT", w.dc, 3, 23, 50, 50, 14, 10);
            GW("POLYLINE", w.dc, pts, 5);
            if (!k) first = snap(w); else CHECK(first == snap(w));
        }
        gdi::resetDC(w.dc);
        GW("DELETEOBJECT", pen);
        GW("DELETEOBJECT", br);
    }
    // Dotted pens: 3 on, 3 off, gaps in the background colour or untouched.
    u16 dot = GW("CREATEPEN", PS_DOT, 1, rgb(0, 0, 0));
    GW("SELECTOBJECT", w.dc, dot);
    GW("SETBKMODE", w.dc, TRANSPARENT);
    CHECK_EQ(line(0, 0, 12, 0).size(), 6);
    GW("SETBKMODE", w.dc, OPAQUE);
    G("SETBKCOLOR", w.dc, rgb(1, 2, 3));
    line(0, 0, 12, 0);
    CHECK_EQ(w.pixels(0xFF010203).size(), 6);
    gdi::resetDC(w.dc);
    GW("DELETEOBJECT", dot);
    // Wide horizontal and vertical lines have their exact thickness; the caps stick out by half of it.
    for (int width = 2; width <= 9; width++) {
        u16 pen = GW("CREATEPEN", PS_SOLID, width, rgb(0, 0, 0));
        GW("SELECTOBJECT", w.dc, pen);
        line(20, 30, 40, 30);
        int n = 0;
        for (int y = 0; y < 60; y++) n += w.at(30, y) == K;
        CHECK_EQ(n, width);
        CHECK(w.at(30, 30 - width / 2) == K && w.at(30, 30 - width / 2 - 1) != K);
        CHECK(w.at(20 - width / 2, 30) == K && w.at(20 - width / 2 - 1, 30) != K);
        CHECK_EQ(G("GETPIXEL", w.dc, 40, 30), 0);
        gdi::resetDC(w.dc);
        GW("DELETEOBJECT", pen);
    }
}

static void testShapes() {
    Win w(60, 60, g_scale);
    const u32 K = 0xFF000000u;
    w.clear(0xFF00FF00);
    GW("RECTANGLE", w.dc, 5, 6, 15, 12);
    CHECK_EQ(w.pixels(K).size(), 2 * 10 + 2 * 4);
    CHECK_EQ(w.pixels(0xFFFFFFFFu).size(), 8 * 4);
    CHECK(w.at(14, 11) == K && w.at(15, 11) != K && w.at(14, 12) != K);
    CHECK_EQ(w.dirtyCalls, 1);
    CHECK(w.dirty == (Rect{5, 6, 15, 12}));
    GW("SELECTOBJECT", w.dc, GW("GETSTOCKOBJECT", NULL_PEN));
    GW("SELECTOBJECT", w.dc, GW("GETSTOCKOBJECT", BLACK_BRUSH));
    w.clear();
    GW("RECTANGLE", w.dc, 5, 6, 15, 12);
    CHECK_EQ(w.pixels(K).size(), 9 * 5);
    // Round shapes stay inside their box and touch all four sides.
    for (int pen = 0; pen < 3; pen++) {
        u16 h = pen == 0 ? GW("GETSTOCKOBJECT", BLACK_PEN) : GW("CREATEPEN", pen == 1 ? PS_INSIDEFRAME : PS_SOLID, pen == 1 ? 4 : 1, rgb(0, 0, 0));
        GW("SELECTOBJECT", w.dc, h);
        for (int ww = 1; ww < 40; ww += 3) for (int hh = 1; hh < 40; hh += 4) {
            w.clear();
            GW("ELLIPSE", w.dc, 8, 9, 8 + ww, 9 + hh);
            const Rect b = w.box(K);
            if (!(b == Rect{8, 9, 8 + ww, 9 + hh})) { CHECK(!"ellipse box"); printf("  %dx%d -> %d %d %d %d\n", ww, hh, b.left, b.top, b.right, b.bottom); }
        }
        for (int hh = 1; hh <= 6; hh++) {                  // extremely flat ones too
            Win f(420, 12, g_scale);
            GW("ELLIPSE", f.dc, 10, 2, 410, 2 + hh);
            CHECK(f.box(K) == (Rect{10, 2, 410, 2 + hh}));
        }
        gdi::resetDC(w.dc);
        GW("SELECTOBJECT", w.dc, GW("GETSTOCKOBJECT", BLACK_BRUSH));
        GW("DELETEOBJECT", h);
    }
    gdi::resetDC(w.dc);
    // Adjacent polygons neither overlap nor leave gaps.
    api::Scratch pts(64u);
    auto poly = [&](std::initializer_list<int> v) { int i = 0; for (int c : v) mem::wr16(pts.ptr(u16(i++ * 2)), u16(c)); return int(v.size() / 2); };
    GW("SELECTOBJECT", w.dc, GW("GETSTOCKOBJECT", NULL_PEN));
    GW("SELECTOBJECT", w.dc, GW("GETSTOCKOBJECT", BLACK_BRUSH));
    GW("SETROP2", w.dc, R2_XORPEN);
    u16 inv = GW("CREATESOLIDBRUSH", rgb(255, 255, 255));
    GW("SELECTOBJECT", w.dc, inv);
    w.clear(K);
    int n = poly({3, 3, 50, 10, 20, 30}); GW("POLYGON", w.dc, pts, n);
    n = poly({50, 10, 20, 30, 45, 55}); GW("POLYGON", w.dc, pts, n);
    n = poly({20, 30, 45, 55, 3, 3}); GW("POLYGON", w.dc, pts, n);
    std::vector<u32> a = snap(w);
    w.clear(K);
    n = poly({3, 3, 50, 10, 45, 55}); GW("POLYGON", w.dc, pts, n);
    CHECK(a == snap(w));
    // Polygon and polygon region agree; winding fills the centre of a star, alternate does not.
    GW("SETROP2", w.dc, R2_COPYPEN);
    n = poly({30, 2, 47, 55, 2, 22, 58, 22, 13, 55});
    for (int mode : {ALTERNATE, WINDING}) {
        w.clear(K);
        GW("SETPOLYFILLMODE", w.dc, mode);
        GW("POLYGON", w.dc, pts, n);
        CHECK_EQ(w.at(30, 30), mode == WINDING ? 0xFFFFFFFFu : K);
        u16 rg = GW("CREATEPOLYGONRGN", pts, n, mode);
        int bad = 0;
        for (int y = 0; y < 60; y++) for (int x = 0; x < 60; x++) bad += (GW("PTINREGION", rg, x, y) != 0) != (w.at(x, y) != K);
        CHECK_EQ(bad, 0);
        GW("DELETEOBJECT", rg);
    }
    gdi::resetDC(w.dc);
    GW("DELETEOBJECT", inv);
    // Flood fill stops at the outline and respects the clip region.
    w.clear();
    GW("ELLIPSE", w.dc, 10, 10, 50, 50);
    u16 red = GW("CREATESOLIDBRUSH", rgb(255, 0, 0));
    GW("SELECTOBJECT", w.dc, red);
    CHECK_EQ(GW("FLOODFILL", w.dc, 30, 30, rgb(0, 0, 0)), 1);
    CHECK_EQ(w.at(30, 30), 0xFFFF0000);
    CHECK_EQ(w.at(3, 3), 0xFFFFFFFFu);
    CHECK_EQ(GW("FLOODFILL", w.dc, 30, 10, rgb(0, 0, 0)), 0);
    CHECK_EQ(GW("EXTFLOODFILL", w.dc, 3, 3, rgb(1, 1, 1), FLOODFILLSURFACE), 0);
    GI("EXCLUDECLIPRECT", w.dc, 0, 55, 60, 57);
    CHECK_EQ(GW("EXTFLOODFILL", w.dc, 3, 3, rgb(255, 255, 255), FLOODFILLSURFACE), 1);
    CHECK_EQ(w.at(58, 3), 0xFFFF0000);
    CHECK_EQ(w.at(3, 58), 0xFFFFFFFFu);
    gdi::resetDC(w.dc);
    GW("DELETEOBJECT", red);
    // Focus rectangles and inverted rectangles undo themselves.
    w.noise(2);
    a = snap(w);
    gdi::drawFocusRect(w.dc, {3, 4, 33, 21}); gdi::invertRect(w.dc, {0, 0, 9, 9});
    CHECK(a != snap(w));
    gdi::invertRect(w.dc, {0, 0, 9, 9}); gdi::drawFocusRect(w.dc, {3, 4, 33, 21});
    CHECK(a == snap(w));
    // Paint programs read their pictures back from the window: curves and wide lines must not use the half pixels
    // of the display, which no bitmap file can hold.
    w.clear();
    u16 wide = GW("CREATEPEN", PS_SOLID, 5, rgb(0, 0, 255)), fill = GW("CREATESOLIDBRUSH", rgb(255, 255, 0));
    GW("SELECTOBJECT", w.dc, wide);
    GW("SELECTOBJECT", w.dc, fill);
    GW("ELLIPSE", w.dc, 2, 3, 41, 30);
    GW("ROUNDRECT", w.dc, 10, 20, 57, 49, 15, 11);
    GW("PIE", w.dc, 30, 5, 59, 40, 31, 6, 50, 39);
    GW("ARC", w.dc, 1, 30, 30, 58, 1, 40, 28, 33);
    G("MOVETO", w.dc, 4, 55);
    GW("LINETO", w.dc, 55, 11);
    CHECK(w.blocky());
    u16 pic = GW("CREATECOMPATIBLEBITMAP", w.dc, 60, 60), file = GW("CREATECOMPATIBLEBITMAP", w.dc, 60, 60), mdc = GW("CREATECOMPATIBLEDC", w.dc);
    u16 old = GW("SELECTOBJECT", mdc, pic);
    GW("BITBLT", mdc, 0, 0, 60, 60, w.dc, 0, 0, SRCCOPY);
    GW("SELECTOBJECT", mdc, old);
    api::Scratch head(40u), rows(60u * 60 * 3);
    mem::wr32(head, 40); mem::wr32(head.ptr(4), 60); mem::wr32(head.ptr(8), 60); mem::wr16(head.ptr(12), 1); mem::wr16(head.ptr(14), 24);
    for (u16 o = 16; o < 40; o += 4) mem::wr32(head.ptr(o), 0);
    CHECK_EQ(GI("GETDIBITS", w.dc, pic, 0, 60, rows, head, DIB_RGB_COLORS), 60);
    CHECK_EQ(GI("SETDIBITS", w.dc, file, 0, 60, rows, head, DIB_RGB_COLORS), 60);
    a = snap(w);
    w.clear();
    GW("SELECTOBJECT", mdc, file);
    GW("BITBLT", w.dc, 0, 0, 60, 60, mdc, 0, 0, SRCCOPY);
    CHECK(a == snap(w));
    GW("DELETEDC", mdc);
    gdi::resetDC(w.dc);
    for (u16 h : {wide, fill, pic, file}) GW("DELETEOBJECT", h);
    // One dirty report per layer.
    w.dirtyCalls = 0;
    gdi::saveLayer(w.dc);
    gdi::fillRectColor(w.dc, {1, 1, 5, 5}, 0); gdi::fillRectColor(w.dc, {20, 20, 25, 25}, 0);
    CHECK_EQ(w.dirtyCalls, 0);
    w.dirty = {};
    gdi::restoreLayer(w.dc);
    CHECK_EQ(w.dirtyCalls, 1);
    CHECK(w.dirty == (Rect{1, 1, 25, 25}));
}

static void testRegions() {
    std::mt19937 rng(11);
    const int N = 24;
    using Grid = std::vector<bool>;
    auto rnd = [&](Grid& g) {
        std::vector<Rect> rs;
        for (int i = int(rng() % 6); i >= 0; i--) {
            int l = int(rng() % N), t = int(rng() % N);
            rs.push_back({l, t, l + 1 + int(rng() % 10), t + 1 + int(rng() % 10)});
        }
        g.assign(N * N * 4, false);
        for (Rect r : rs) for (int y = r.top; y < r.bottom; y++) for (int x = r.left; x < r.right; x++) g[size_t(y * N * 2 + x)] = true;
        return Region::fromRects(rs);
    };
    auto same = [&](const Region& r, const Grid& g) {
        Grid h(N * N * 4, false);
        size_t area = 0, set = 0;
        int lastB = -1, lastT = -1, lastR = -1;
        for (Rect q : r.rects()) {
            if (q.empty()) return false;
            if (q.top == lastT ? q.left <= lastR : q.top < lastB) return false;   // banding, maximal spans
            lastT = q.top; lastB = q.bottom; lastR = q.right;
            area += size_t(q.w()) * size_t(q.h());
            for (int y = q.top; y < q.bottom; y++) for (int x = q.left; x < q.right; x++) h[size_t(y * N * 2 + x)] = true;
        }
        for (bool b : g) set += b;
        return h == g && area == set;
    };
    int bad = 0;
    for (int it = 0; it < 4000; it++) {
        Grid ga, gb, g(N * N * 4);
        Region a = rnd(ga), b = rnd(gb);
        bad += !same(a, ga);
        auto combine = [&](auto f) { for (size_t i = 0; i < g.size(); i++) g[i] = f(bool(ga[i]), bool(gb[i])); return g; };
        bad += !same(a.intersect(b), combine([](bool x, bool y) { return x && y; }));
        bad += !same(a.unite(b), combine([](bool x, bool y) { return x || y; }));
        bad += !same(a.subtract(b), combine([](bool x, bool y) { return x && !y; }));
        bad += !same(a.xorWith(b), combine([](bool x, bool y) { return x != y; }));
        bad += !(a.unite(b) == b.unite(a)) || !(a.subtract(b).unite(a.intersect(b)) == a);
        int x = int(rng() % (N * 2)), y = int(rng() % (N * 2));
        bad += a.contains(x, y) != ga[size_t(y * N * 2 + x)];
        Rect q{x, y, x + 3, y + 5};
        bool hit = false;
        for (int j = y; j < std::min(N * 2, y + 5); j++) for (int i = x; i < std::min(N * 2, x + 3); i++) hit |= ga[size_t(j * N * 2 + i)];
        bad += a.intersects(q) != hit;
    }
    CHECK_EQ(bad, 0);
    u16 r1 = GW("CREATERECTRGN", 0, 0, 10, 10), r2 = GW("CREATERECTRGN", 5, 5, 20, 20), r3 = GW("CREATERECTRGN", 0, 0, 0, 0);
    CHECK_EQ(GI("COMBINERGN", r3, r1, r2, RGN_OR), COMPLEXREGION);
    CHECK_EQ(GI("COMBINERGN", r3, r1, r2, RGN_AND), SIMPLEREGION);
    api::Scratch rc(8u);
    CHECK_EQ(GI("GETRGNBOX", r3, rc), SIMPLEREGION);
    CHECK(mem::rdRect(rc) == (Rect{5, 5, 10, 10}));
    CHECK_EQ(GI("COMBINERGN", r3, r1, r1, RGN_DIFF), NULLREGION);
    CHECK_EQ(GI("COMBINERGN", r3, r1, 0, RGN_COPY), SIMPLEREGION);
    CHECK_EQ(GW("EQUALRGN", r3, r1), 1);
    CHECK_EQ(GI("COMBINERGN", r3, r1, 0, RGN_AND), ERROR);
    CHECK_EQ(GI("COMBINERGN", 0x1234, r1, r2, RGN_AND), ERROR);
    CHECK_EQ(GW("PTINREGION", r1, 9, 9), 1);
    CHECK_EQ(GW("PTINREGION", r1, 10, 9), 0);
    // Clipping.
    Win w(40, 40, g_scale, 5, 5);
    CHECK_EQ(GI("SELECTCLIPRGN", w.dc, r2), SIMPLEREGION);
    gdi::fillRectColor(w.dc, {0, 0, 35, 35}, 0);
    CHECK_EQ(w.pixels(0xFF000000u).size(), 15 * 15);
    CHECK_EQ(GI("GETCLIPBOX", w.dc, rc), SIMPLEREGION);
    CHECK(mem::rdRect(rc) == (Rect{5, 5, 20, 20}));
    CHECK_EQ(GI("INTERSECTCLIPRECT", w.dc, 0, 0, 8, 8), SIMPLEREGION);
    CHECK_EQ(GI("OFFSETCLIPRGN", w.dc, 1, 0), SIMPLEREGION);
    CHECK_EQ(GW("PTVISIBLE", w.dc, 8, 7), 1);
    CHECK_EQ(GW("PTVISIBLE", w.dc, 5, 7), 0);
    CHECK_EQ(GI("EXCLUDECLIPRECT", w.dc, 0, 0, 30, 30), NULLREGION);
    CHECK_EQ(GI("SELECTCLIPRGN", w.dc, 0), SIMPLEREGION);
    CHECK_EQ(GI("EXCLUDECLIPRECT", w.dc, 5, 5, 6, 6), COMPLEXREGION);
    GI("SELECTCLIPRGN", w.dc, 0);
    w.clear();
    u16 round = GW("CREATEROUNDRECTRGN", 2, 2, 30, 22, 10, 10);
    GW("FRAMERGN", w.dc, round, GW("GETSTOCKOBJECT", BLACK_BRUSH), 2, 1);
    CHECK_EQ(w.at(5 + 15, 5 + 2), 0xFF000000u);
    CHECK_EQ(w.at(5 + 15, 5 + 3), 0xFFFFFFFFu);
    CHECK_EQ(w.at(5 + 3, 5 + 12), 0xFF000000u);
    CHECK_EQ(w.at(5 + 4, 5 + 12), 0xFFFFFFFFu);
    for (u16 h : {r1, r2, r3, round}) CHECK_EQ(GW("DELETEOBJECT", h), 1);
}

static void testMapping() {
    Win w(200, 100, g_scale);
    api::Scratch pt(16u);
    auto conv = [&](const char* f, int x, int y) { mem::wr16(pt, u16(x)); mem::wr16(pt.ptr(2), u16(y)); GW(f, w.dc, pt, 1); return mem::rdPoint(pt); };
    CHECK_EQ(GI("SETMAPMODE", w.dc, MM_TWIPS), MM_TEXT);
    CHECK(conv("LPTODP", 1440, -1440) == (Point{96, 96}));
    CHECK(conv("DPTOLP", 96, 96) == (Point{1440, -1440}));
    GI("SETMAPMODE", w.dc, MM_HIMETRIC);
    CHECK(conv("LPTODP", 2540, -5080) == (Point{96, 192}));
    CHECK(s16(lo16(G("GETWINDOWEXT", w.dc))) > 0);
    GI("SETMAPMODE", w.dc, MM_ANISOTROPIC);
    G("SETWINDOWEXT", w.dc, 100, 100);
    G("SETVIEWPORTEXT", w.dc, 200, -50);
    CHECK_EQ(G("SETVIEWPORTORG", w.dc, 10, 60), 0);
    CHECK(conv("LPTODP", 10, 20) == (Point{30, 50}));
    CHECK_EQ(G("SCALEVIEWPORTEXT", w.dc, 1, 2, 2, 1), make32(200, u16(-50)));
    CHECK_EQ(G("GETVIEWPORTEXT", w.dc), make32(100, u16(-100)));
    CHECK_EQ(G("OFFSETVIEWPORTORG", w.dc, 1, 1), make32(10, 60));
    CHECK_EQ(G("GETVIEWPORTORG", w.dc), make32(11, 61));
    GI("SETMAPMODE", w.dc, MM_ISOTROPIC);
    G("SETWINDOWEXT", w.dc, 1000, 1000);
    G("SETVIEWPORTEXT", w.dc, 200, 100);
    CHECK_EQ(G("GETVIEWPORTEXT", w.dc), make32(100, 100));
    CHECK_EQ(GW("SETVIEWPORTEXTEX", w.dc, 50, 80, pt), 1);
    CHECK_EQ(mem::rd32(pt), make32(100, 100));
    CHECK_EQ(G("GETVIEWPORTEXT", w.dc), make32(50, 50));
    // Save levels.
    CHECK_EQ(GI("SAVEDC", w.dc), 1);
    GI("SETMAPMODE", w.dc, MM_TEXT);
    CHECK_EQ(GI("SAVEDC", w.dc), 2);
    CHECK_EQ(GI("SAVEDC", w.dc), 3);
    CHECK_EQ(GW("RESTOREDC", w.dc, 4), 0);
    CHECK_EQ(GW("RESTOREDC", w.dc, -2), 1);
    CHECK_EQ(GI("GETMAPMODE", w.dc), MM_TEXT);
    CHECK_EQ(GW("RESTOREDC", w.dc, 1), 1);
    CHECK_EQ(GI("GETMAPMODE", w.dc), MM_ISOTROPIC);
    CHECK_EQ(GW("RESTOREDC", w.dc, -1), 0);
    // Upwards y axis: a block transfer lands on the same pixels as a rectangle.
    gdi::resetDC(w.dc);
    GI("SETMAPMODE", w.dc, MM_ANISOTROPIC);
    G("SETWINDOWEXT", w.dc, 1, -1);
    G("SETVIEWPORTORG", w.dc, 0, 90);
    w.clear();
    GW("PATBLT", w.dc, 10, 50, 5, -7, BLACKNESS);          // down on the screen
    CHECK_EQ(w.at(10, 40), 0xFF000000u);
    CHECK_EQ(w.at(10, 46), 0xFF000000u);
    CHECK_EQ(w.pixels(0xFF000000u).size(), 35);
    // Capabilities.
    CHECK_EQ(GI("GETDEVICECAPS", w.dc, HORZRES), 1512);
    CHECK_EQ(GI("GETDEVICECAPS", w.dc, LOGPIXELSX), 96);
    CHECK_EQ(GI("GETDEVICECAPS", w.dc, BITSPIXEL), 24);
    CHECK_EQ(GI("GETDEVICECAPS", w.dc, NUMCOLORS), 2048);     // why not -1: see dc.cpp
    CHECK_EQ(GI("GETDEVICECAPS", w.dc, RASTERCAPS) & RC_PALETTE, 0);
    api::Scratch disp("DISPLAY");
    u16 ic = GW("CREATEIC", disp, FarPtr(), FarPtr(), FarPtr());
    CHECK(ic != 0);
    CHECK_EQ(GW("ISGDIOBJECT", ic), GDIOBJ_IC);
    CHECK_EQ(GI("GETDEVICECAPS", ic, VERTRES), 982);
    CHECK_EQ(GW("DELETEDC", ic), 1);
}

struct GuestBuf {                                          // large guest block with tiled selectors
    u16 sel; u32 base; int n;
    explicit GuestBuf(u32 size) {
        base = mem::linearAlloc(size);
        n = int((size + 0xFFFF) >> 16);
        sel = mem::allocSelectors(n);
        for (int i = 0; i < n; i++) mem::setDescriptor(u16(sel + i * 8), base + (u32(i) << 16), std::min<u32>(size - (u32(i) << 16), 0x10000) - 1, mem::kPresent | mem::kWritable);
    }
    ~GuestBuf() { mem::freeSelectors(sel, n); mem::linearFree(base); }
    operator FarPtr() const { return FarPtr(sel, 0); }
    u8* p(u32 off = 0) const { return mem::g_arena + base + off; }
};
static void header(FarPtr p, int w, int h, int bpp, u32 comp = 0) {
    mem::wr32(p, 40); mem::wr32(p + 4, u32(w)); mem::wr32(p + 8, u32(h)); mem::wr16(p + 12, 1); mem::wr16(p + 14, u16(bpp)); mem::wr32(p + 16, comp);
    for (int i = 20; i < 40; i += 4) mem::wr32(p + i, 0);
}
static void testDibs() {
    const int W = 300, H = 250;                            // more than 64 KB at 24 bpp
    Win w(W, H, g_scale);
    std::mt19937 rng(21);
    for (int bpp : {1, 4, 8, 24}) for (u32 comp : {BI_RGB, bpp == 8 ? BI_RLE8 : BI_RLE4}) {
        if (comp && bpp != 4 && bpp != 8) continue;
        // Source bitmap with few enough colours for an exact round trip.
        u16 bm = GW("CREATEBITMAP", W, H, 1, bpp == 1 ? 1 : 24, FarPtr());
        gdi::Bitmap* b = gdi::bitmapPtr(bm);
        const int colors = bpp == 1 ? 2 : bpp == 4 ? 16 : bpp == 8 ? 200 : 0;
        std::vector<u32> pal;
        for (int i = 0; i < colors; i++) pal.push_back(bpp == 1 ? (i ? 0xFFFFFFFFu : 0xFF000000u) : 0xFF000000u | (rng() & 0xFFFFFF));
        u32 last = colors ? pal[0] : 0xFF000000u;          // no colour outside the table
        for (u32& c : b->px) { if (rng() % 3 == 0) last = colors ? pal[rng() % size_t(colors)] : 0xFF000000u | (rng() & 0xFFFFFF); c = last; }
        gdi::touchBitmap(*b);
        std::vector<u32> want = b->px;
        GuestBuf bi(40 + 1024), bits(u32(W * 4 * H));
        header(bi, 0, 0, bpp, comp);
        CHECK_EQ(GI("GETDIBITS", w.dc, bm, 0, H, FarPtr(), bi, DIB_RGB_COLORS), H);
        CHECK_EQ(mem::rd32(FarPtr(bi) + 4), W);
        u32 size = mem::rd32(FarPtr(bi) + 20);
        if (!comp) CHECK_EQ(size, u32((W * bpp + 31) / 32 * 4 * H)); else CHECK(size > 0 && size < u32(W * H));
        CHECK_EQ(GI("GETDIBITS", w.dc, bm, 0, H, bits, bi, DIB_RGB_COLORS), H);
        u16 b2 = GW("CREATEDIBITMAP", w.dc, bi, CBM_INIT, bits, bi, DIB_RGB_COLORS);
        std::vector<u32> px;
        gdi::sample1x(*gdi::bitmapPtr(b2), px, false);
        CHECK(px == want);
        CHECK_EQ(gdi::bitmapPtr(b2)->scale, g_scale);
        // In bands, bottom up.
        u16 b3 = GW("CREATECOMPATIBLEBITMAP", w.dc, W, H);
        for (int y = 0; y < H; y += 77) {
            int n = std::min(77, H - y);
            header(bi, W, H, bpp, comp);
            CHECK_EQ(GI("GETDIBITS", w.dc, bm, y, n, bits, bi, DIB_RGB_COLORS), n);
            CHECK_EQ(GI("SETDIBITS", w.dc, b3, y, n, bits, bi, DIB_RGB_COLORS), n);
            // The same band straight to the device.
            CHECK_EQ(GI("SETDIBITSTODEVICE", w.dc, 0, 0, W, H, 0, 0, y, n, bits, bi, DIB_RGB_COLORS), n);
        }
        gdi::sample1x(*gdi::bitmapPtr(b3), px, false);
        CHECK(px == want);
        int bad = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) bad += w.at(x, y) != want[size_t(y * W + x)];
        CHECK_EQ(bad, 0);
        // Part of the DIB, source origin at the lower left.
        header(bi, W, H, bpp, comp);
        GI("GETDIBITS", w.dc, bm, 0, H, bits, bi, DIB_RGB_COLORS);
        w.clear();
        GI("SETDIBITSTODEVICE", w.dc, 7, 9, 20, 10, 30, 40, 0, H, bits, bi, DIB_RGB_COLORS);
        GI("STRETCHDIBITS", w.dc, 57, 9, 20, 10, 30, 40, 20, 10, bits, bi, DIB_RGB_COLORS, SRCCOPY);
        bad = 0;
        for (int y = 0; y < 10; y++) for (int x = 0; x < 20; x++) {
            u32 c = want[size_t((H - 40 - 10 + y) * W + 30 + x)];
            bad += (w.at(7 + x, 9 + y) != c) + (w.at(57 + x, 9 + y) != c);
        }
        CHECK_EQ(bad, 0);
        // Packed DIB helpers.
        std::vector<u8> dib = gdi::bitmapToDib(bm);
        u16 b4 = gdi::dibToBitmap(dib.data(), u32(dib.size()));
        CHECK(b4 && gdi::bitmapPtr(b4)->px == want);
        CHECK_EQ(gdi::bitmapPtr(b4)->mono, bpp == 1);
        for (u16 h : {bm, b2, b3, b4}) CHECK_EQ(GW("DELETEOBJECT", h), 1);
    }
    // Core header with its three byte colour table.
    api::Scratch core(64u);
    mem::wr32(core, 12); mem::wr16(core.ptr(4), 2); mem::wr16(core.ptr(6), 1); mem::wr16(core.ptr(8), 1); mem::wr16(core.ptr(10), 1);
    const u8 tb[6] = {1, 2, 3, 4, 5, 6};
    std::memcpy(mem::ptr(core.ptr(12), 6), tb, 6);
    mem::wr32(core.ptr(20), 0x40);
    w.clear();
    CHECK_EQ(GI("STRETCHDIBITS", w.dc, 0, 0, 2, 1, 0, 0, 2, 1, core.ptr(20), core, DIB_RGB_COLORS, SRCCOPY), 1);
    CHECK_EQ(w.at(0, 0), 0xFF030201);
    CHECK_EQ(w.at(1, 0), 0xFF060504);
    // RLE skips leave the destination alone.
    api::Scratch rle(1100u);
    header(rle, 6, 2, 8, BI_RLE8);
    for (int i = 0; i < 256; i++) mem::wr32(rle.ptr(u16(40 + i * 4)), u32(i) * 0x010101);
    const u8 stream[] = {2, 9, 0, 2, 2, 0, 1, 7, 0, 0, 3, 8, 0, 1};
    api::Scratch sb(32u);
    std::memcpy(mem::ptr(sb, sizeof stream), stream, sizeof stream);
    mem::wr32(rle.ptr(20), sizeof stream);
    w.clear(0xFF00FF00);
    GI("SETDIBITSTODEVICE", w.dc, 0, 0, 6, 2, 0, 0, 0, 2, sb, rle, DIB_RGB_COLORS);
    CHECK_EQ(w.at(1, 1), 0xFF090909);
    CHECK_EQ(w.at(2, 1), 0xFF00FF00);
    CHECK_EQ(w.at(4, 1), 0xFF070707);
    CHECK_EQ(w.at(2, 0), 0xFF080808);
    CHECK_EQ(w.at(3, 0), 0xFF00FF00);
    // DIB_PAL_COLORS indexes the logical palette (here: the default one).
    api::Scratch pc(80u);
    header(pc, 2, 1, 1);
    mem::wr16(pc.ptr(40), 13); mem::wr16(pc.ptr(42), 19);
    mem::wr32(pc.ptr(44), 0x40);
    GI("STRETCHDIBITS", w.dc, 0, 0, 2, 1, 0, 0, 2, 1, pc.ptr(44), pc, DIB_PAL_COLORS, SRCCOPY);
    CHECK_EQ(w.at(0, 0), 0xFFFF0000);
    CHECK_EQ(w.at(1, 0), 0xFFFFFFFFu);
    // Device dependent formats keep their identity.
    for (auto [planes, bpp] : {std::pair{1, 1}, {4, 1}, {1, 4}, {1, 8}, {1, 16}, {1, 24}}) {
        const int bytes = (13 * bpp + 15) / 16 * 2 * planes * 5;
        api::Scratch in{u32(bytes)}, out{u32(bytes)};
        u16 bm = GW("CREATEBITMAP", 13, 5, planes, bpp, FarPtr());
        for (int i = 0; i < bytes; i++) mem::wr8(in.ptr(u16(i)), u8(rng()));
        CHECK_EQ(G("SETBITMAPBITS", bm, u32(bytes), in), u32(bytes));
        CHECK_EQ(G("GETBITMAPBITS", bm, u32(100000), out), u32(bytes));
        // Compare through a second round so that padding bits and duplicate palette entries do not matter.
        std::vector<u32> px = gdi::bitmapPtr(bm)->px;
        G("SETBITMAPBITS", bm, u32(bytes), out);
        CHECK(px == gdi::bitmapPtr(bm)->px);
        GW("DELETEOBJECT", bm);
    }
    // Depths that no format has are refused, 15 bits take 16 in memory.
    for (int bpp : {2, 3, 5, 12, 17, 22, 31, 33}) CHECK_EQ(GW("CREATEBITMAP", 281, 2, 1, bpp, FarPtr()), 0);
    {
        api::Scratch in(281 * 4u), out(281 * 4u);
        for (int i = 0; i < 281 * 4; i++) mem::wr8(in.ptr(u16(i)), u8(rng() & 0x7F));
        const u16 b15 = GW("CREATEBITMAP", 281, 2, 1, 15, in);
        CHECK_EQ(G("GETBITMAPBITS", b15, u32(100000), out), 281 * 4);
        CHECK(std::memcmp(mem::ptr(in, 281 * 4), mem::ptr(out, 281 * 4), 281 * 4) == 0);
        GW("DELETEOBJECT", b15);
    }
    {   // the height with the value that has no positive counterpart
        api::Scratch bi(40u);
        for (u32 h : {0x80000000u, 0x80000001u}) { header(bi, 10, int(h), 24); CHECK_EQ(GW("CREATEDIBITMAP", w.dc, bi, u32(0), FarPtr(), FarPtr(), DIB_RGB_COLORS), 0); }
    }
    {   // the memory for all bitmaps together has a limit
        gdi::PixelShare rest;
        CHECK(rest.take((s64(1) << 30) - gdi::PixelShare::used - 1000));
        CHECK_EQ(GW("CREATEBITMAP", 100, 100, 1, 24, FarPtr()), 0);
        const u16 fits = GW("CREATEBITMAP", 10, 10, 1, 24, FarPtr());
        CHECK(fits != 0);
        GW("DELETEOBJECT", fits);
    }
    // 8 bpp output of a photo-like bitmap stays close to the original.
    u16 ph = GW("CREATEBITMAP", 64, 64, 1, 24, FarPtr());
    for (int i = 0; i < 4096; i++) gdi::bitmapPtr(ph)->px[size_t(i)] = 0xFF000000u | u32(i % 64 * 4) << 16 | u32(i / 64 * 4) << 8 | u32((i % 64 + i / 64) * 2);
    GuestBuf bi(40 + 1024), bits(64 * 64);
    header(bi, 64, 64, 8);
    CHECK_EQ(GI("GETDIBITS", w.dc, ph, 0, 64, bits, bi, DIB_RGB_COLORS), 64);
    int worst = 0;
    for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
        const u8* q = bi.p(40 + bits.p(u32((63 - y) * 64 + x))[0] * 4u);
        worst = std::max({worst, std::abs(q[2] - x * 4), std::abs(q[1] - y * 4), std::abs(q[0] - (x + y) * 2)});
    }
    CHECK(worst <= 32);
    // Without bits the call still answers with the colours that the pixel values will have.
    GuestBuf only(40 + 1024);
    header(only, 64, 64, 8);
    CHECK_EQ(GI("GETDIBITS", w.dc, ph, 0, 64, FarPtr(), only, DIB_RGB_COLORS), 64);
    CHECK(std::memcmp(only.p(40), bi.p(40), 1024) == 0);
    GW("DELETEOBJECT", ph);
    // A large picture passes through one bitmap in bands. The last band has fewer rows than the bitmap; its DIB
    // lines up with the top edge in both directions.
    u16 band = GW("CREATEBITMAP", 8, 10, 1, 24, FarPtr()), mdc = GW("CREATECOMPATIBLEDC", w.dc);
    GuestBuf head(40), rows(8 * 3 * 10), back(8 * 3 * 10);
    for (u32 i = 0; i < 240; i++) *rows.p(i) = u8(rng());
    for (int h : {10, 4}) {
        header(head, 8, h, 24);
        CHECK_EQ(GI("SETDIBITS", w.dc, band, 0, h, rows, head, DIB_RGB_COLORS), h);
        u16 old = GW("SELECTOBJECT", mdc, band);
        w.clear();
        GW("BITBLT", w.dc, 0, 0, 8, h, mdc, 0, 0, SRCCOPY);
        GW("SELECTOBJECT", mdc, old);
        int wrong = 0;
        for (int y = 0; y < h; y++) for (int x = 0; x < 8; x++) {
            const u8* q = rows.p(u32((h - 1 - y) * 24 + x * 3));
            wrong += w.at(x, y) != (0xFF000000u | u32(q[2]) << 16 | u32(q[1]) << 8 | q[0]);
        }
        CHECK_EQ(wrong, 0);
        CHECK_EQ(GI("GETDIBITS", w.dc, band, 0, h, back, head, DIB_RGB_COLORS), h);
        CHECK(std::memcmp(back.p(0), rows.p(0), size_t(h) * 24) == 0);
        CHECK_EQ(mem::rd32(FarPtr(head) + 8), u32(h));
    }
    GW("DELETEDC", mdc);
    GW("DELETEOBJECT", band);
}

// Symbols and small pictures on the dark appearance: black dots and lines have to stand out from a dark face.
static void testDarkPictures() {
    struct Dark { Dark() { theme::setDarkMode(true); } ~Dark() { theme::setDarkMode(false); } };
    auto pixel = [](int i) { return 0xFF000000u | gdi::colorFromPixel(gdi::sysColor(i)); };
    const u32 black = 0xFF000000u, white = 0xFFFFFFFFu;
    // A disabled symbol: D & (P | S) with a black and white bar and a dither of black and white dots.
    api::Scratch bits(16u);
    for (int i = 0; i < 8; i++) mem::wr8(bits.ptr(u16(i * 2)), u8(i & 1 ? 0x55 : 0xAA));
    const u16 pat = GW("CREATEBITMAP", 8, 8, 1, 1, bits), brush = GW("CREATEPATTERNBRUSH", pat);
    for (int i = 0; i < 8; i++) mem::wr8(bits.ptr(u16(i * 2)), 0xF0);        // the right half is black
    const u16 symbol = GW("CREATEBITMAP", 8, 8, 1, 1, bits);
    auto dots = [&](u32 back, u32 textColor) {
        Win w(8, 8, g_scale);
        w.clear(back);
        const u16 mem = GW("CREATECOMPATIBLEDC", w.dc), old = GW("SELECTOBJECT", mem, symbol), oldBrush = GW("SELECTOBJECT", w.dc, brush);
        G("SETTEXTCOLOR", w.dc, textColor);
        GW("BITBLT", w.dc, 0, 0, 8, 8, mem, 0, 0, u32(0x00A803A9));
        GW("SELECTOBJECT", w.dc, oldBrush);
        GW("SELECTOBJECT", mem, old);
        GW("DELETEDC", mem);
        std::map<u32, int> n;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) n[w.at(x, y)]++;
        return n;
    };
    CHECK((dots(white, 0) == std::map<u32, int>{{white, 48}, {black, 16}}));
    {
        Dark dark;
        const u32 face = pixel(COLOR_BTNFACE), text = pixel(COLOR_BTNTEXT);
        CHECK((dots(face, 0) == std::map<u32, int>{{face, 48}, {text, 16}}));
        CHECK((dots(white, 0) == std::map<u32, int>{{white, 48}, {black, 16}}));      // painted by the program
        CHECK((dots(black, 0) == std::map<u32, int>{{black, 64}}));
        CHECK(!dots(face, rgb(128, 0, 0)).count(text));                               // its own colours
    }
    for (u16 h : {brush, pat, symbol}) GW("DELETEOBJECT", h);

    // A picture whose light grey the program has replaced by the colour of buttons.
    GuestBuf bi(40 + 64), row(64);
    auto picture = [&](int replaceText, u32 other, bool replaceLight = false) {
        header(bi, 16, 1, 4);
        for (int i = 0; i < 16; i++) mem::wr32(FarPtr(bi) + 40 + i * 4, gdi::kVgaColors[i]);
        auto put = [&](int i, int color) { mem::wr32(FarPtr(bi) + 40 + i * 4, gdi::colorFromPixel(gdi::sysColor(color))); };
        put(7, COLOR_BTNFACE);
        put(8, COLOR_BTNSHADOW);
        put(12, COLOR_WINDOW);
        if (replaceText) put(0, COLOR_BTNTEXT);
        if (replaceLight) put(15, COLOR_BTNHIGHLIGHT);
        if (other) mem::wr32(FarPtr(bi) + 40 + 5 * 4, other);
        for (int i = 0; i < 8; i++) mem::wr8(FarPtr(row) + i, u8((i * 2) << 4 | (i * 2 + 1)));
        Win w(16, 1, 1);
        const u16 b = GW("CREATEDIBITMAP", w.dc, bi, CBM_INIT, row, bi, DIB_RGB_COLORS);
        std::vector<u32> px;
        gdi::sample1x(*gdi::bitmapPtr(b), px, false);
        GW("DELETEOBJECT", b);
        w.clear();
        GI("SETDIBITSTODEVICE", w.dc, 0, 0, 16, 1, 0, 0, 0, 1, row, bi, DIB_RGB_COLORS);
        CHECK(w.s->px == px);
        return px;
    };
    { std::vector<u32> px = picture(0, 0); CHECK(px[0] == black && px[7] == pixel(COLOR_BTNFACE) && px[8] == pixel(COLOR_BTNSHADOW)); }
    Dark dark;
    std::vector<u32> px = picture(0, 0);
    CHECK_EQ(px[0], black);
    CHECK_EQ(px[7], 0xFFC0C0C0u);
    CHECK_EQ(px[8], 0xFF808080u);
    CHECK_EQ(px[12], pixel(COLOR_WINDOW));                 // what surrounds the picture still matches the window
    px = picture(0, 0, true);                              // the light edge of a button is lighter than its face
    CHECK_EQ(px[7], 0xFFC0C0C0u);
    CHECK_EQ(px[15], 0xFFFFFFFFu);
    CHECK_EQ(px[12], pixel(COLOR_WINDOW));
    px = picture(1, 0);                                    // with the lines replaced as well everything fits
    CHECK_EQ(px[0], pixel(COLOR_BTNTEXT));
    CHECK_EQ(px[7], pixel(COLOR_BTNFACE));
    CHECK_EQ(picture(0, 0x123456)[7], pixel(COLOR_BTNFACE));    // not the standard colours: a picture of something
}
static void testScroll() {
    std::mt19937 rng(31);
    int bad = 0;
    for (int it = 0; it < 200; it++) {
        const int W = 40, H = 30;
        Region vis(Rect{0, 0, W, H});
        if (it & 1) vis = vis.subtract(Region(Rect{int(rng() % 30), int(rng() % 20), 35, 25}));
        Win w(W, H, g_scale, 0, 0, vis);
        w.noise(u32(it));
        std::vector<u32> b(size_t(W * H));
        for (int i = 0; i < W * H; i++) b[size_t(i)] = w.at(i % W, i / W);
        auto rr = [&] { int l = int(rng() % W), t = int(rng() % H); return Rect{l, t, l + int(rng() % W), t + int(rng() % H)}; };
        Rect area = it % 3 ? rr() : Rect{0, 0, W, H}, clip = it % 5 ? Rect{0, 0, W, H} : rr();
        int dx = int(rng() % 21) - 10, dy = int(rng() % 21) - 10;
        Region un;
        gdi::scroll(w.dc, area, clip, dx, dy, &un);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            bool writable = vis.contains(x, y) && clip.contains(x, y);
            int sx = x - dx, sy = y - dy;
            bool from = area.contains(sx, sy) && clip.contains(sx, sy) && vis.contains(sx, sy);
            u32 want = writable && from ? b[size_t(sy * W + sx)] : b[size_t(y * W + x)];
            bool touched = area.contains(x, y) || area.contains(sx, sy);
            bad += w.at(x, y) != want;
            bad += un.contains(x, y) != (writable && touched && !from);
        }
    }
    CHECK_EQ(bad, 0);
}

static void testIcons() {
    // 32x32 4 bpp icon: left half red, right half transparent, one inverting pixel.
    std::vector<u8> d(40 + 64 + 512 + 128, 0);
    auto p32 = [&](size_t o, u32 v) { std::memcpy(&d[o], &v, 4); };
    p32(0, 40); p32(4, 32); p32(8, 64); d[12] = 1; d[14] = 4;
    for (size_t i = 0; i < 16; i++) p32(40 + i * 4, gdi::kVgaColors[i]);
    for (size_t y = 0; y < 32; y++) {
        for (size_t x = 0; x < 8; x++) d[104 + y * 16 + x] = 0x99;
        d[104 + 512 + y * 4 + 2] = d[104 + 512 + y * 4 + 3] = 0xFF;
    }
    d[104 + 31 * 16 + 15] = 0x0F;                          // top right pixel: AND 1, XOR white
    gdi::IconImage ic = gdi::decodeIcon(d.data(), u32(d.size()), false);
    CHECK(ic.w == 32 && ic.h == 32);
    CHECK_EQ(ic.img.px[0], 0xFFFF0000);
    CHECK_EQ(ic.img.px[20], 0);
    CHECK_EQ(ic.img.px[31], 0xFF000000u);
    CHECK(ic.hasInvert && ic.xorMono[31] == 1 && ic.andMask[31] == 1 && ic.xorMono[20] == 0);
    std::vector<u8> cur{7, 0, 9, 0};
    cur.insert(cur.end(), d.begin(), d.end());
    ic = gdi::decodeIcon(cur.data(), u32(cur.size()), true);
    CHECK(ic.w == 32 && ic.hotX == 7 && ic.hotY == 9 && ic.img.px[0] == 0xFFFF0000);
    // Windows 2 cursor.
    std::vector<u8> old{3, 0, 4, 0, 5, 0, 16, 0, 2, 0, 2, 0, 0, 0, /*AND*/ 0xFF, 0x00, 0, 0, /*XOR*/ 0x80, 0x0F, 0, 0};
    ic = gdi::decodeIcon(old.data(), u32(old.size()), true);
    CHECK(ic.w == 16 && ic.h == 2 && ic.hotX == 4 && ic.hotY == 5);
    CHECK(ic.hasInvert && ic.xorMono[0] && !ic.xorMono[1]);
    CHECK_EQ(ic.img.px[8], 0xFF000000u);
    CHECK_EQ(ic.img.px[12], 0xFFFFFFFFu);
    CHECK_EQ(ic.img.px[1], 0);
    CHECK_EQ(gdi::decodeIcon(d.data(), 30, false).w, 0);   // truncated data must not crash
    Win w(64, 64, g_scale);
    ic = gdi::decodeIcon(d.data(), u32(d.size()), false);
    gdi::drawImage(w.dc, 3, 4, 32, 32, ic.img);
    CHECK_EQ(w.at(3, 4), 0xFFFF0000);
    CHECK_EQ(w.at(25, 9), 0xFFFFFFFFu);
    CHECK(w.blocky());
}

static void testCallbacks() {
    static std::vector<Point> pts;
    static int enumCount;
    FarPtr dda = api::addHostEntry([](Cpu& c) {
        pts.push_back({api::stackArg<s16>(c, 6), api::stackArg<s16>(c, 4)});
        api::farReturn(c, 8);
    }, "test dda");
    G("LINEDDA", 0, 0, 10, 4, dda, u32(5));
    CHECK_EQ(pts.size(), 10);
    CHECK(pts[0] == (Point{0, 0}) && pts[9].x == 9 && pts[9].y == 4);
    FarPtr en = api::addHostEntry([](Cpu& c) {
        FarPtr rec = api::stackArg<FarPtr>(c, 4);
        enumCount += mem::rd16(rec) <= 6 && api::stackArg<u32>(c, 0) == 77;
        c.ax(enumCount < 30);
        api::farReturn(c, 8);
    }, "test enum");
    Win w(4, 4, 1);
    CHECK_EQ(GI("ENUMOBJECTS", w.dc, OBJ_PEN, en, u32(77)), 0);
    CHECK_EQ(enumCount, 30);
}

static void testMeta() {
#ifdef GDI_TEST_STUBS
    auto d = std::make_unique<gdi::Dc>();
    d->kind = gdi::DcKind::Meta;
    u16 h = gdi::addObj(std::move(d));
    g_meta.clear();
    CHECK_EQ(GW("ARC", h, 1, 2, 3, 4, 5, 6, 7, 8), 1);
    CHECK(g_meta.back().func == META_ARC && g_meta.back().params == (std::vector<u16>{8, 7, 6, 5, 4, 3, 2, 1}));
    GW("PATBLT", h, 1, 2, 3, 4, PATCOPY);
    CHECK(g_meta.back().params == (std::vector<u16>{0x21, 0xF0, 4, 3, 2, 1}));
    G("SETWINDOWEXT", h, 100, 200);
    CHECK(g_meta.back().func == META_SETWINDOWEXT && g_meta.back().params == (std::vector<u16>{200, 100}));
    CHECK_EQ(GW("SELECTOBJECT", h, GW("GETSTOCKOBJECT", NULL_BRUSH)), GW("GETSTOCKOBJECT", WHITE_BRUSH));
    CHECK_EQ(g_meta.back().func, META_SELECTOBJECT);
    Win w(16, 16, g_scale);
    w.noise(1);
    CHECK_EQ(GW("BITBLT", h, 5, 6, 9, 8, w.dc, 1, 2, SRCCOPY), 1);
    CHECK_EQ(g_meta.back().func, META_DIBBITBLT);
    CHECK(g_meta.back().params[2] == 0 && g_meta.back().params[4] == 8 && g_meta.back().params[5] == 9 && g_meta.back().params[7] == 5);
    CHECK_EQ(g_meta.back().params[8], 40);
    CHECK_EQ(GW("STRETCHBLT", h, 5, 6, 19, 8, w.dc, 1, 2, 9, 8, SRCCOPY), 1);
    CHECK_EQ(g_meta.back().func, META_DIBSTRETCHBLT);
    GW("DELETEDC", h);
#else
    // Record a drawing in a memory metafile; playing it must give the same pixels as drawing directly.
    Win src(16, 16, g_scale), direct(120, 90, g_scale), played(120, 90, g_scale);
    src.noise(1);
    u16 pen = GW("CREATEPEN", PS_SOLID, 3, rgb(200, 0, 0)), dot = GW("CREATEPEN", PS_DOT, 1, rgb(0, 0, 90)), br = GW("CREATEHATCHBRUSH", HS_CROSS, rgb(0, 150, 0));
    u16 rg = GW("CREATEELLIPTICRGN", 50, 40, 90, 80);
    api::Scratch pts(32u), bmi(48u), bits(8u);
    const s16 xy[] = {5, 5, 40, 12, 22, 40};
    for (int i = 0; i < 6; i++) mem::wr16(pts.ptr(u16(i * 2)), u16(xy[i]));
    header(bmi, 2, 1, 24);
    for (int i = 0; i < 6; i++) mem::wr8(bits.ptr(u16(i)), u8(40 * i));
    auto draw = [&](u16 dc) {
        GW("SELECTOBJECT", dc, pen); GW("SELECTOBJECT", dc, br);
        CHECK_EQ(GW("ELLIPSE", dc, 3, 4, 60, 44), 1);
        GW("ROUNDRECT", dc, 30, 30, 80, 70, 12, 12);
        GW("SELECTOBJECT", dc, dot);
        G("SETBKCOLOR", dc, rgb(255, 255, 0));
        GW("POLYGON", dc, pts, 3);
        GW("ARC", dc, 60, 5, 110, 45, 110, 5, 60, 30); GW("PIE", dc, 60, 45, 110, 85, 110, 45, 60, 70); GW("CHORD", dc, 5, 50, 50, 85, 50, 50, 5, 80);
        G("MOVETO", dc, 1, 1); GW("LINETO", dc, 100, 80);
        GW("SETROP2", dc, R2_XORPEN); GW("RECTANGLE", dc, 20, 20, 70, 60); GW("SETROP2", dc, R2_COPYPEN);
        GW("PATBLT", dc, 100, 60, 15, 20, DSTINVERT);
        G("SETPIXEL", dc, 2, 80, rgb(1, 2, 3));
        CHECK_EQ(GW("BITBLT", dc, 85, 2, 16, 16, src.dc, 0, 0, SRCCOPY), 1);
        CHECK_EQ(GW("STRETCHBLT", dc, 85, 20, 32, 24, src.dc, 2, 3, 8, 6, SRCCOPY), 1);
        GI("STRETCHDIBITS", dc, 2, 84, 20, 5, 0, 0, 2, 1, bits, bmi, DIB_RGB_COLORS, SRCCOPY);
        GI("INTERSECTCLIPRECT", dc, 10, 10, 100, 80);
        GW("PAINTRGN", dc, rg);
        GW("RECTANGLE", dc, 0, 70, 120, 90);
    };
    draw(direct.dc);
    u16 mdc = GW("CREATEMETAFILE", FarPtr());
    CHECK(mdc != 0);
    draw(mdc);
    u16 mf = GW("CLOSEMETAFILE", mdc);
    CHECK(mf != 0);
    CHECK_EQ(GW("PLAYMETAFILE", played.dc, mf), 1);
    int bad = 0;
    for (size_t i = 0; i < direct.s->px.size(); i++) bad += direct.s->px[i] != played.s->px[i];
    CHECK_EQ(bad, 0);
    if (bad) { savePng("meta_direct.png", direct.s->px.data(), direct.s->pw(), direct.s->ph()); savePng("meta_played.png", played.s->px.data(), played.s->pw(), played.s->ph()); }
    CHECK_EQ(GW("DELETEMETAFILE", mf), 1);
    gdi::resetDC(direct.dc);
    for (u16 o : {pen, dot, br, rg}) CHECK_EQ(GW("DELETEOBJECT", o), 1);
#endif
}

// Random calls with extreme coordinates, wrong handles and garbage structures. Nothing to compare: it must
// neither crash, hang nor write outside the surface (run it with -fsanitize=address,undefined).
static void testFuzz() {
    std::mt19937 rng(g_scale == 1 ? 77 : 78);
    for (int i = 0; i < 20000; i++) {                      // image decoders
        std::vector<u8> d(rng() % 400);
        for (u8& c : d) c = u8(rng());
        if (d.size() > 40) {
            const u32 h[4] = {rng() % 8 ? 40u : 12u, rng() % 40, rng() % 70, 1u | (1u << (rng() % 6)) << 16};
            std::memcpy(d.data(), h, 16);
            u32 comp = rng() % 4;
            std::memcpy(&d[16], &comp, 4);
            if (rng() % 2) std::memset(&d[20], 0, 20);
        } else if (d.size() > 14 && rng() % 2) {
            const u8 h[14] = {u8(1 + rng() % 3), 0, 1, 0, 1, 0, u8(rng() % 32), 0, u8(rng() % 8), 0, 4, 0, 1, 1};
            std::memcpy(d.data(), h, 14);
        }
        gdi::IconImage ic = gdi::decodeIcon(d.data(), u32(d.size()), i & 1);
        CHECK(ic.img.px.size() == size_t(ic.w) * size_t(ic.h) && ic.andMask.size() == ic.img.px.size());
        if (u16 b = gdi::dibToBitmap(d.data(), u32(d.size()))) gdi::deleteObject(b);
    }
    // h dc, o object, r region, c coordinate, s small number, l colour or raster operation, p pointer
    static const char* const calls[] = {
        "ARC hcccccccc", "PIE hcccccccc", "CHORD hcccccccc", "ELLIPSE hcccc", "RECTANGLE hcccc", "ROUNDRECT hcccccc", "LINETO hcc", "MOVETO hcc",
        "PATBLT hccccl", "BITBLT hcccchccl", "STRETCHBLT hcccchccccl", "FLOODFILL hccl", "EXTFLOODFILL hccls", "SETPIXEL hccl", "GETPIXEL hcc",
        "POLYGON hps", "POLYLINE hps", "POLYPOLYGON hpps", "FILLRGN hro", "FRAMERGN hrocc", "INVERTRGN hr", "PAINTRGN hr", "SELECTOBJECT ho",
        "SETROP2 hs", "SETBKMODE hs", "SETBKCOLOR hl", "SETTEXTCOLOR hl", "SETMAPMODE hs", "SETWINDOWORG hcc", "SETWINDOWEXT hcc", "SETVIEWPORTORG hcc",
        "SETVIEWPORTEXT hcc", "SCALEWINDOWEXT hcccc", "SCALEVIEWPORTEXT hcccc", "OFFSETWINDOWORG hcc", "INTERSECTCLIPRECT hcccc", "EXCLUDECLIPRECT hcccc",
        "OFFSETCLIPRGN hcc", "SELECTCLIPRGN hr", "GETCLIPBOX hp", "PTVISIBLE hcc", "RECTVISIBLE hp", "SAVEDC h", "RESTOREDC hs", "SETSTRETCHBLTMODE hs",
        "SETPOLYFILLMODE hs", "SETBRUSHORG hcc", "UNREALIZEOBJECT o", "GETOBJECT osp", "COMBINERGN rrrs", "OFFSETRGN rcc", "SETRECTRGN rcccc", "PTINREGION rcc",
        "RECTINREGION rp", "EQUALRGN rr", "GETRGNBOX rp", "GETBITMAPBITS olp", "SETBITMAPBITS olp", "STRETCHDIBITS hccccccccppsl", "SETDIBITSTODEVICE hccccccsspps",
        "GETDIBITS hosspps", "SETDIBITS hosspps", "LPTODP hps", "DPTOLP hps", "GETNEARESTCOLOR hl", "GETDEVICECAPS hs"};
    Win w(90, 70, g_scale, 4, 3);
    GuestBuf mem1(0x18000);
    std::vector<u16> dcs{w.dc, GW("CREATECOMPATIBLEDC", w.dc), GW("CREATECOMPATIBLEDC", 0)}, objs, rgns;
    objs.push_back(GW("CREATECOMPATIBLEBITMAP", w.dc, 50, 40));
    objs.push_back(GW("CREATEBITMAP", 33, 20, 1, 1, FarPtr()));
    objs.push_back(GW("CREATEBITMAP", 20, 33, 4, 1, FarPtr()));
    const int widths[] = {0, 1, 2, 3, 10, 200, 32767};
    for (int st = 0; st <= 6; st++) for (int wd : widths) objs.push_back(GW("CREATEPEN", st, wd, u32(rng() & 0xFFFFFF)));
    for (int k = 0; k < 6; k++) objs.push_back(GW("CREATEHATCHBRUSH", k, u32(rng() & 0xFFFFFF)));
    objs.push_back(GW("CREATEPATTERNBRUSH", objs[1]));
    objs.push_back(GW("CREATEPATTERNBRUSH", objs[0]));
    for (int k = 0; k <= 8; k++) objs.push_back(GW("GETSTOCKOBJECT", k));
    for (int k = 0; k < 4; k++) rgns.push_back(GW("CREATEELLIPTICRGN", k, k, 40 + k * 9, 30 + k * 7));
    GW("SELECTOBJECT", dcs[1], objs[0]);
    GW("SELECTOBJECT", dcs[2], objs[1]);
    auto refill = [&] {
        for (u32 i = 0; i < 0x18000; i++) *mem1.p(i) = u8(rng());
        for (int off = 0; off < 0x8000; off += 0x800) {    // plausible headers here and there
            header(FarPtr(mem1) + off, int(rng() % 60), int(rng() % 60) - 10, 1 << (rng() % 6), rng() % 4);
            if (rng() % 4 == 0) mem::wr32(FarPtr(mem1) + off, 12);
        }
    };
    auto coord = [&]() -> int {
        static const int special[] = {0, 1, -1, 32767, -32768, 32766, -32767, 16384, 255};
        return rng() % 10 ? int(rng() % 130) - 20 : special[rng() % 9];
    };
    double slowest = 0;
    std::string slowestCall;
    for (int it = 0; it < 60000; it++) {
        if (it % 500 == 0) {
            refill();
            for (u16 h : dcs) gdi::resetDC(h);
            GW("SELECTOBJECT", dcs[1], objs[0]);
            GW("SELECTOBJECT", dcs[2], objs[1]);
        }
        const std::string_view call = calls[rng() % std::size(calls)];
        const size_t sp = call.find(' ');
        const std::string name(call.substr(0, sp));
        api::Args a;
        for (char t : call.substr(sp + 1)) switch (t) {
            case 'h': a.w(rng() % 50 ? dcs[rng() % 3] : u16(rng())); break;
            case 'o': a.w(rng() % 50 ? objs[rng() % objs.size()] : u16(rng())); break;
            case 'r': a.w(rng() % 50 ? rgns[rng() % 4] : u16(rng())); break;
            case 'c': a.w(u16(coord())); break;
            case 's': a.w(u16(rng() % 20 ? rng() % 20 : rng())); break;
            case 'l': a.d(rng() % 3 ? u32(rng() & 0xFF) << 16 : rng()); break;
            default: a.p(rng() % 12 == 0 ? FarPtr() : rng() % 20 == 0 ? FarPtr(u16(rng()), u16(rng())) : FarPtr(mem1) + int(rng() % 16 * 0x800)); break;
        }
        const auto t0 = std::chrono::steady_clock::now();
        api::callFar(api::lookup("GDI", name.c_str()), a);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms > slowest) { slowest = ms; slowestCall = name; }
    }
    if (getenv("SHOW")) printf("slowest fuzz call: %s, %.1f ms\n", slowestCall.c_str(), slowest);
    int bad = 0;                                           // the alpha channel of a surface stays opaque
    for (u32 c : w.s->px) bad += (c >> 24) != 0xFF;
    for (u32 c : gdi::bitmapPtr(objs[1])->px) bad += c != 0xFF000000u && c != 0xFFFFFFFFu;
    CHECK_EQ(bad, 0);
    for (u16 h : dcs) gdi::resetDC(h);
    GW("DELETEDC", dcs[1]);
    GW("DELETEDC", dcs[2]);
    for (u16 h : objs) CHECK_EQ(GW("DELETEOBJECT", h), 1);
    for (u16 h : rgns) CHECK_EQ(GW("DELETEOBJECT", h), 1);
}

// ---- pictures ------------------------------------------------------------------------------------
static void scene(const std::string& dir, int scale) {
    g_scale = scale;
    Win w(640, 480, scale);
    u16 dc = w.dc;
    int x = 10;
    auto pen = [&](int st, int wd, u32 c) { u16 h = GW("CREATEPEN", st, wd, c); GW("SELECTOBJECT", dc, h); };
    auto brush = [&](u32 c) { GW("SELECTOBJECT", dc, GW("CREATESOLIDBRUSH", c)); };
    auto line = [&](int a, int b, int c, int d) { G("MOVETO", dc, a, b); GW("LINETO", dc, c, d); };
    for (int st = 0; st <= 4; st++) { pen(st, 1, rgb(0, 0, 160)); line(10, 10 + st * 8, 200, 10 + st * 8); }
    for (int wd = 1; wd <= 8; wd++) { pen(PS_SOLID, wd, rgb(160, 0, 0)); line(215 + wd * 14, 10, 225 + wd * 14, 45); }
    pen(PS_SOLID, 1, rgb(0, 0, 0));
    for (int i = 0; i < 24; i++) line(400, 45, 400 + int(45 * std::cos(i * M_PI / 12)), 45 + int(40 * std::sin(i * M_PI / 12)));
    api::Scratch pts(64u);
    auto poly = [&](std::initializer_list<int> v) { int i = 0; for (int c : v) mem::wr16(pts.ptr(u16(i++ * 2)), u16(c)); return int(v.size() / 2); };
    pen(PS_SOLID, 6, rgb(0, 120, 0));
    int n = poly({470, 15, 520, 60, 545, 20, 600, 60});
    GW("POLYLINE", dc, pts, n);
    // Shapes: rows of pens, columns of figures.
    int y = 95;
    for (auto [st, wd] : {std::pair{int(PS_SOLID), 1}, {int(PS_SOLID), 5}, {int(PS_INSIDEFRAME), 5}, {int(PS_DOT), 1}, {int(PS_NULL), 0}}) {
        x = 10;
        pen(st, wd, rgb(0, 0, 0));
        brush(rgb(255, 210, 120));
        GW("RECTANGLE", dc, x, y, x + 60, y + 40); x += 72;
        GW("ELLIPSE", dc, x, y, x + 60, y + 40); x += 72;
        GW("ROUNDRECT", dc, x, y, x + 60, y + 40, 20, 16); x += 72;
        GW("ARC", dc, x, y, x + 60, y + 40, x + 60, y, x, y + 10); x += 72;
        GW("PIE", dc, x, y, x + 60, y + 40, x + 60, y + 5, x + 30, y - 10); x += 72;
        GW("CHORD", dc, x, y, x + 60, y + 40, x, y + 10, x + 60, y + 35); x += 72;
        GW("SELECTOBJECT", dc, GW("CREATEHATCHBRUSH", (y / 50) % 6, rgb(200, 0, 0)));
        GW("ELLIPSE", dc, x, y, x + 41, y + 41); x += 50;
        for (int k = 3; k < 12; k++) { GW("ELLIPSE", dc, x, y, x + k, y + k); GW("ELLIPSE", dc, x, y + 15, x + k, y + 15 + 12); x += k + 3; }
        y += 50;
    }
    // Star polygons, pattern brush, blits.
    pen(PS_SOLID, 1, rgb(0, 0, 0));
    brush(rgb(120, 180, 255));
    n = poly({40, 350, 57, 403, 12, 370, 68, 370, 23, 403});
    GW("POLYGON", dc, pts, n);
    GW("SETPOLYFILLMODE", dc, WINDING);
    n = poly({110, 350, 127, 403, 82, 370, 138, 370, 93, 403});
    GW("POLYGON", dc, pts, n);
    api::Scratch bits(16u);
    for (int i = 0; i < 8; i++) mem::wr8(bits.ptr(u16(i * 2)), u8(i & 1 ? 0x55 : 0xAA));
    u16 pb = GW("CREATEBITMAP", 8, 8, 1, 1, bits), br = GW("CREATEPATTERNBRUSH", pb);
    G("SETTEXTCOLOR", dc, rgb(0, 100, 100));
    GW("SELECTOBJECT", dc, br);
    GW("PATBLT", dc, 150, 350, 50, 50, PATCOPY);
    gdi::drawFocusRect(dc, {155, 355, 195, 395});
    GW("SETSTRETCHBLTMODE", dc, COLORONCOLOR);
    GW("BITBLT", dc, 215, 350, 70, 50, dc, 80, 95, SRCCOPY);
    GW("STRETCHBLT", dc, 300, 350, 105, 75, dc, 80, 95, 70, 50, SRCCOPY);
    GW("STRETCHBLT", dc, 420, 350, 70, 50, dc, 149, 95, -70, 50, NOTSRCCOPY);
    brush(rgb(255, 0, 255));
    GW("FLOODFILL", dc, 215 + 32, 370, rgb(0, 0, 0));
    HostImage img{3, 3, {0xFFFF0000, 0, 0xFF00FF00, 0, 0x80000080, 0, 0xFF0000FF, 0, 0xFF000000}};
    gdi::drawImage(dc, 510, 350, 48, 48, img);
    gdi::drawImage(dc, 570, 350, 50, 41, img);
    gdi::PartState st;
    gdi::drawPart(dc, gdi::Part::PushButton, st, {10, 430, 90, 452});
    gdi::drawPart(dc, gdi::Part::DefaultButton, st, {100, 430, 180, 452});
    st.checked = true;
    gdi::drawPart(dc, gdi::Part::Checkbox, st, {190, 430, 206, 446});
    gdi::drawPart(dc, gdi::Part::Radio, st, {215, 430, 231, 446});
    gdi::drawPart(dc, gdi::Part::TextField, {}, {240, 430, 340, 452});
    gdi::drawPart(dc, gdi::Part::ScrollKnobH, {}, {350, 432, 430, 448});
    for (int i = 0; i <= 20; i++) gdi::fillRect(dc, {440 + i * 9, 430, 448 + i * 9, 450}, gdi::sysColorBrush(i));
    CHECK(savePng(dir + "/scene" + std::to_string(scale) + "x.png", w.s->px.data(), w.s->pw(), w.s->ph()));
}

int main(int argc, char** argv) {
    // gdi_test [folder for the pictures]
    std::string dir = argc > 1 ? argv[1] : (std::filesystem::temp_directory_path() / "macwin3-gdi-test").string();
    std::filesystem::create_directories(dir);
#ifndef GDI_TEST_STUBS
    setPlatform(std::unique_ptr<Platform>(new TestPlatform));
#endif
    mem::init();
    gdi::init();
    gdi::registerApi();
    api::finalize(getenv("VERBOSE") != nullptr);
    bool done = false;                                     // an exception of the host ends the task, not the program
    sched::create([&](Task& t) {
        api::Scratch stack(0x4000u);
        t.h = 0x1017;
        t.cpu.loadSeg(S_SS, FarPtr(stack).sel());
        t.cpu.sp(0x3F00);
        for (g_scale = 1; g_scale <= 2; g_scale++) {
            int before = g_fail;
            testObjects(); testRops(); testMono(); testOverlapAndStretch(); testLines(); testShapes();
            testRegions(); testMapping(); testDibs(); testDarkPictures(); testScroll(); testIcons(); testMeta(); testFuzz();
            printf("scale %d: %s\n", g_scale, g_fail == before ? "ok" : "FAILED");
        }
        testCallbacks();
        if (getenv("SHOW")) {
            Win w(30, 14, 1);
            for (int k = 3; k < 9; k++) { w.clear(); GW("ELLIPSE", w.dc, 1, 1, 1 + k, 1 + k); GW("ELLIPSE", w.dc, 12, 1, 12 + 2 * k, 1 + k); show(w, 0, 0, 30, k + 2); }
        }
        scene(dir, 1);
        scene(dir, 2);
        done = true;
        // Task exit frees what is left; stock objects survive.
    });
    while (sched::anyAlive()) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
    CHECK(done);
    int left = 0;
    for (int h = 2; h < 0x10000; h += 4) if (gdi::Obj* o = gdi::obj(u16(h)); o && !o->stock) left++;
    CHECK_EQ(left, 0);
    printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail != 0;
}
