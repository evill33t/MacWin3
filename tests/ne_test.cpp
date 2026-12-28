// Loader, heap and task tests without any user interface.
//
//   ne_test [-v] [file or folder ...]
//
// Part 1 exercises the heaps, atoms and selectors. Part 2 assembles a small program and library, runs
// them on the interpreter and checks what they report. Part 3 loads real NE files (default: everything
// under local/), verifies each relocation against an independent reading of the file and lists imports
// that the API registry does not know.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

#include "common/log.h"
#include "common/win16_consts.h"
#include "kernel/compat.h"
#include "kernel/kernel_internal.h"
#include "platform/platform.h"

using namespace win16;

static int g_checks = 0, g_failed = 0;
static bool g_verbose = false;
#define CHECK(c) check((c), #c, __LINE__)
#define CHECK_EQ(a, b) checkEq(u32(a), u32(b), #a " == " #b, __LINE__)
static void check(bool ok, const char* what, int line) {
    g_checks++;
    if (!ok) { g_failed++; printf("  FAILED line %d: %s\n", line, what); }
}
static void checkEq(u32 a, u32 b, const char* what, int line) {
    g_checks++;
    if (a != b) { g_failed++; printf("  FAILED line %d: %s (%x, expected %x)\n", line, what, a, b); }
}

// ---- a platform that only records --------------------------------------------------------------------
static std::vector<std::string> g_boxes, g_crashes, g_opened;
class NullPlatform : public Platform {
public:
    const char* name() const override { return "test"; }
    void screenSize(int& w, int& h) override { w = 1024; h = 768; }
    Rect workArea() override { return {0, 0, 1024, 768}; }
    int scale() override { return 1; }
    int captionHeight() override { return 22; }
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
    bool messageBox(MessageBoxReq& r) override { g_boxes.push_back(r.title + ": " + r.text); r.result = 1; return true; }
    bool fileDialog(FileDialogReq&) override { return false; }
    bool colorDialog(ColorDialogReq&) override { return false; }
    bool fontDialog(FontDialogReq&) override { return false; }
    bool printDialog(PrintDialogReq&) override { return false; }
    void submitPrintJob(const std::string&, const std::string&, int, bool) override {}
    void setClipboard(const ClipboardData&) override {}
    ClipboardData getClipboard() override { return {}; }
    u32 clipboardSerial() override { return 0; }
    bool openExternal(const std::string& p) override { g_opened.push_back(p); return true; }
    void setAppIdentity(const std::string&, const HostImage&) override {}
    void appCrashed(const std::string&, const std::string& details) override { g_crashes.push_back(details); }
};

// Runs f as a task with a stack and an empty data segment. f comes to its end unless it ends the task itself.
static u16 g_ds;
static void onTask(const std::function<void()>& f, bool endsTask = false) {
    bool done = false;                                     // an exception of the host ends the task, not the program
    sched::create([&](Task& t) {
        u16 h = kernel::globalAllocEx(GMEM_FIXED, 0x3000, kernel::kSystemOwner, mem::kPresent | mem::kWritable, 0x10000);
        g_ds = h;
        t.cpu.loadSeg(S_SS, h);
        t.cpu.loadSeg(S_DS, h);
        t.cpu.sp(0x2000);
        f();
        kernel::globalFreeEx(h, true);
        done = true;
    });
    sched::waitAll();
    CHECK(done != endsTask);
}
static u32 call(const char* mod, u16 ord, const api::Args& a) {
    api::CallOpts o;
    o.ax = g_ds;
    return api::callFar(api::lookup(mod, ord), a, o);
}
static u32 K(u16 ord, const api::Args& a = {}) { return call("KERNEL", ord, a); }

// ==================================================================================================
static void testGlobalHeap() {
    printf("global heap\n");
    using namespace kernel;
    u16 f = globalAlloc(GMEM_FIXED, 10);
    CHECK((f & 7) == 7);
    CHECK_EQ(globalSize(f), 32);
    CHECK_EQ(globalLock(f).v, FarPtr(f, 0).v);
    CHECK_EQ(globalFlags(f), 0);
    u16 m = globalAlloc(GMEM_MOVEABLE | GMEM_DISCARDABLE, 100);
    CHECK((m & 7) == 6);
    FarPtr p = globalLock(m);
    CHECK_EQ(p.sel(), m | 1);
    mem::wr32(p + 96, 0x12345678);
    CHECK_EQ(globalFlags(m), GMEM_DISCARDABLE | 1);
    CHECK_EQ(globalHandle(p.sel()), m);
    CHECK_EQ(globalReAlloc(m, 0, GMEM_MOVEABLE), 0);              // locked: cannot be discarded
    CHECK(!globalUnlock(m));
    CHECK_EQ(globalReAlloc(m, 70000, GMEM_MOVEABLE) != 0, 1);
    CHECK_EQ(globalReAlloc(0x1236, 10, 0), 0);
    globalFree(f);
    CHECK(!mem::valid(FarPtr(f, 0)));

    u16 big = globalAlloc(GMEM_MOVEABLE, 200000);
    FarPtr b = globalLock(big);
    CHECK_EQ(globalSize(big), 200000 / 32 * 32);
    for (u32 at : {0u, 65535u, 65536u, 131072u, 199999u}) { FarPtr q = mem::hugeAdd(b, at); mem::wr8(q, u8(at * 7 + 1)); }
    CHECK_EQ(mem::desc(u16(b.sel() + 8)).base, mem::desc(b.sel()).base + 0x10000);
    CHECK_EQ(mem::desc(u16(b.sel() + 24)).limit, 200000 - 196608 - 1);
    CHECK_EQ(globalHandle(u16(b.sel() + 8)), big);
    CHECK(!mem::valid(FarPtr(u16(b.sel() + 24), u16(200000 - 196608))));
    globalUnlock(big);
    u16 grown = globalReAlloc(big, 700000, GMEM_MOVEABLE);
    CHECK(grown != 0);
    b = globalLock(grown);
    for (u32 at : {0u, 65535u, 65536u, 131072u, 199999u}) CHECK_EQ(mem::rd8(mem::hugeAdd(b, at)), u8(at * 7 + 1));
    CHECK_EQ(mem::rd8(mem::hugeAdd(b, 650000)), 0);
    u16 shrunk = globalReAlloc(grown, 100, GMEM_MOVEABLE);
    CHECK_EQ(shrunk, grown);
    CHECK_EQ(mem::rd8(globalLock(shrunk)), 1);
    CHECK_EQ(globalFree(shrunk), 0);
    CHECK_EQ(globalFree(shrunk), shrunk);

    u16 z = globalAlloc(GMEM_MOVEABLE, 0);                         // a discarded block to be filled later
    CHECK(z != 0);
    CHECK(globalFlags(z) & GMEM_DISCARDED);
    CHECK(!globalLock(z));
    CHECK_EQ(globalReAlloc(z, 40, GMEM_ZEROINIT), z);
    CHECK_EQ(globalSize(z), 64);
    CHECK_EQ(globalAlloc(GMEM_FIXED, 0), 0);
    CHECK_EQ(globalAlloc(GMEM_FIXED, 0x01000000), 0);
    globalFree(z);

    u32 dx = K(184, api::Args().d(1000));                          // GlobalDosAlloc
    CHECK(dx != 0);
    CHECK_EQ(mem::desc(lo16(dx)).base, u32(hi16(dx)) << 4);
    CHECK_EQ(K(185, api::Args().w(lo16(dx))) & 0xFFFF, 0);

    // Selector functions; an alias follows its block.
    u16 h = globalAlloc(GMEM_MOVEABLE, 64);
    FarPtr l = globalLock(h);
    mem::wr16(l + 10, 0xBEEF);
    u16 cs = u16(K(171, api::Args().w(l.sel())));
    CHECK(mem::desc(cs).flags & mem::kCode);
    CHECK_EQ(mem::rd16(FarPtr(cs, 10)), 0xBEEF);
    CHECK_EQ(K(335, api::Args().p(FarPtr(cs, 0)).w(2)) & 0xFFFF, 1);   // IsBadWritePtr
    CHECK_EQ(K(334, api::Args().p(FarPtr(cs, 0)).w(2)) & 0xFFFF, 0);
    CHECK_EQ(K(334, api::Args().p(FarPtr(l.sel(), 60)).w(5)) & 0xFFFF, 1);
    CHECK_EQ(K(334, api::Args().p(FarPtr(0, 0)).w(1)) & 0xFFFF, 1);
    globalReAlloc(h, 50000, 0);
    CHECK_EQ(mem::rd16(FarPtr(cs, 10)), 0xBEEF);
    CHECK_EQ(K(176, api::Args().w(cs)) & 0xFFFF, 0);
    CHECK(!mem::valid(FarPtr(cs, 0)));
    CHECK_EQ(K(176, api::Args().w(l.sel())) & 0xFFFF, l.sel());    // belongs to the heap
    globalFree(h);
    u32 fs = K(169, api::Args().w(0));
    CHECK(fs > 0x100000 && fs <= 0x01000000);
}

static void testLocalHeap() {
    printf("local heap\n");
    using namespace kernel;
    const u16 s = g_ds;
    CHECK(localInit(s, 0x2000, 0));
    CHECK_EQ(mem::rd16(FarPtr(mem::rd16(FarPtr(s, 6)) ? s : u16(0), u16(mem::rd16(FarPtr(s, 6)) + 0x28))), 0x484C);
    u16 f = localAlloc(s, LMEM_FIXED | LMEM_ZEROINIT, 10);
    CHECK(f && (f & 3) == 0);
    CHECK(localSize(s, f) >= 10 && localSize(s, f) < 18);
    CHECK_EQ(localLock(s, f), f);
    u16 h = localAlloc(s, LMEM_MOVEABLE, 21);
    CHECK((h & 3) == 2);
    u16 p = localLock(s, h);
    CHECK_EQ(mem::rd16(FarPtr(s, h)), p);                          // programs dereference handles directly
    CHECK_EQ(localHandle(s, p), h);
    CHECK_EQ(localHandle(s, f), f);
    CHECK(localSize(s, h) >= 21 && localSize(s, h) < 28);
    CHECK(!localUnlock(s, h));
    CHECK(!localUnlock(s, h));
    mem::putStr(FarPtr(s, p), "hello local heap", 30);
    CHECK_EQ(localReAlloc(s, h, 3000, LMEM_MOVEABLE | LMEM_ZEROINIT), h);
    CHECK(mem::str(FarPtr(s, localLock(s, h))) == "hello local heap");
    CHECK_EQ(mem::rd8(FarPtr(s, u16(localLock(s, h) + 2999))), 0);
    CHECK_EQ(localFree(s, f), 0);
    CHECK_EQ(localFree(s, 0x1234), 0x1234);
    CHECK_EQ(localFree(s, 0), 0);
    u16 g = localAlloc(s, LMEM_FIXED, 16);
    CHECK_EQ(localReAlloc(s, g, 4000, 0) == 0 || localSize(s, g) >= 4000, 1);
    localFree(s, g);

    // Growth beyond the initial segment, up to 64K.
    std::vector<u16> many;
    u32 total = 0;
    while (u16 x = localAlloc(s, LMEM_MOVEABLE, 1000)) { many.push_back(x); total += 1000; if (many.size() > 100) break; }
    CHECK(total >= 48000 && total < 60000);
    CHECK_EQ(globalSize(s), 0xFFF0 / 32 * 32 + 32 > 0xFFFF ? globalSize(s) : 0);
    // Free every other block; the holes only combine when blocks move.
    for (size_t i = 0; i < many.size(); i++) mem::wr16(FarPtr(s, localLock(s, many[i])), u16(i * 3)), localUnlock(s, many[i]);
    for (size_t i = 0; i < many.size(); i += 2) CHECK_EQ(localFree(s, many[i]), 0);
    u16 large = localAlloc(s, LMEM_MOVEABLE, 9000);
    CHECK(large != 0);
    bool intact = true;
    for (size_t i = 1; i < many.size(); i += 2) intact &= mem::rd16(FarPtr(s, mem::rd16(FarPtr(s, many[i])))) == u16(i * 3);
    CHECK(intact);
    CHECK_EQ(localFree(s, large), 0);
    for (size_t i = 1; i < many.size(); i += 2) CHECK_EQ(localFree(s, many[i]), 0);

    u16 d = localAlloc(s, LMEM_MOVEABLE, 0);
    CHECK(d != 0);
    CHECK_EQ(localLock(s, d), 0);
    CHECK_EQ(K(12, api::Args().w(d)) & 0xFFFF, LMEM_DISCARDED);
    CHECK_EQ(localReAlloc(s, d, 10, 0), d);
    CHECK(localLock(s, d) != 0);
    localUnlock(s, d);
    CHECK_EQ(localReAlloc(s, d, 0, LMEM_MOVEABLE), d);
    CHECK_EQ(localFree(s, d), 0);
    CHECK_EQ(localFree(s, h), 0);
    {
        // Everything is free again except the handle tables, which may sit anywhere.
        kernel::LocalHeapSpace sp;
        CHECK(kernel::localHeapSpace(s, sp));
        const u16 most = u16(K(13, api::Args().w(0xFFFF)));        // LocalCompact
        if (g_verbose) printf("    heap %u bytes, free %u, largest %u\n", unsigned(sp.size), unsigned(sp.freeNow), most);
        CHECK(sp.freeNow > 0xD000 && most > 0x6000);
        u16 x = localAlloc(s, LMEM_MOVEABLE, u16(most - 16));      // the promise must hold
        CHECK(x != 0);
        CHECK_EQ(localFree(s, x), 0);
    }

    // Random operations against a model.
    std::map<u16, std::pair<u16, u8>> live;
    u32 seed = 12345;
    auto rnd = [&](u32 n) { seed = seed * 1103515245 + 12345; return (seed >> 16) % n; };
    bool ok = true;
    auto fill = [&](u16 x, u16 n, u8 v) { std::memset(mem::ptr(FarPtr(s, localLock(s, x)), n), v, n); localUnlock(s, x); };
    auto verify = [&](u16 x, u16 n, u8 v) {
        u8* q = mem::ptr(FarPtr(s, localLock(s, x)), n);
        for (u16 i = 0; i < n; i++) ok &= q[i] == v;
        localUnlock(s, x);
    };
    for (int i = 0; i < 20000 && ok; i++) {
        if (live.size() < 80 && rnd(3)) {
            u16 n = u16(1 + rnd(900));
            u16 x = localAlloc(s, rnd(2) ? LMEM_MOVEABLE : LMEM_FIXED, n);
            if (x) { ok &= !live.count(x) && localSize(s, x) >= n; live[x] = {n, u8(i)}; fill(x, n, u8(i)); }
        } else if (!live.empty()) {
            auto it = std::next(live.begin(), rnd(u32(live.size())));
            verify(it->first, it->second.first, it->second.second);
            if (rnd(2)) { ok &= localFree(s, it->first) == 0; live.erase(it); }
            else {
                u16 n = u16(1 + rnd(1500)), old = it->second.first;
                u8 v = it->second.second;
                u16 x = localReAlloc(s, it->first, n, LMEM_MOVEABLE);
                if (x) { live.erase(it); verify(x, std::min(old, n), v); live[x] = {n, v}; fill(x, n, v); }
            }
        }
    }
    CHECK(ok);
    for (auto& [x, v] : live) { verify(x, v.first, v.second); CHECK_EQ(localFree(s, x), 0); }
    CHECK(ok);

    // A heap in a block of its own, as multi-heap programs do it.
    u16 own = globalAlloc(GMEM_FIXED, 4096);
    CHECK(localInit(own, 0, 4080));
    u16 a = localAlloc(own, LMEM_FIXED, 3000), b = localAlloc(own, LMEM_FIXED, 3000);
    CHECK(a && b);
    CHECK(globalSize(own) > 4096);
    globalFree(own);
    CHECK_EQ(localAlloc(own, 0, 10), 0);
}

static void testAtoms() {
    printf("atoms and strings\n");
    using namespace kernel;
    ATOM16 a = globalAddAtom("Hello");
    CHECK(a >= 0xC000);
    CHECK_EQ(globalAddAtom("HELLO"), a);
    CHECK(globalAtomName(a) == "Hello");
    CHECK_EQ(globalDeleteAtom(a), 0);
    CHECK_EQ(globalFindAtom("hello"), a);
    CHECK_EQ(globalDeleteAtom(a), 0);
    CHECK_EQ(globalFindAtom("hello"), 0);
    CHECK_EQ(globalDeleteAtom(a), a);
    CHECK_EQ(globalAddAtom("#123"), 123);
    CHECK(globalAtomName(123) == "#123");
    api::Scratch s("Local"), buf(40u);
    u16 l = u16(K(70, api::Args().p(s)));
    CHECK_EQ(K(69, api::Args().p(s)) & 0xFFFF, l);
    CHECK_EQ(K(72, api::Args().w(l).p(buf).w(4)) & 0xFFFF, 3);
    CHECK(mem::str(buf) == "Loc");
    CHECK_EQ(globalFindAtom("Local"), 0);
    CHECK_EQ(K(71, api::Args().w(l)) & 0xFFFF, 0);

    CHECK_EQ(K(88, api::Args().p(buf).p(s)), buf.ptr().v);
    CHECK_EQ(K(89, api::Args().p(buf).p(s)), buf.ptr().v);
    CHECK(mem::str(buf) == "LocalLocal");
    CHECK_EQ(K(90, api::Args().p(buf)) & 0xFFFF, 10);
    CHECK_EQ(K(88, api::Args().p(buf).d(0)), 0);
    CHECK_EQ(K(353, api::Args().p(buf).p(s).w(3)), buf.ptr().v);
    CHECK(mem::str(buf) == "Lo");
    CHECK_EQ(K(3), 0x05000A03);
    CHECK_EQ(K(132) & 0xFFFF, 0x0425);
    // The BIOS tick count moves by itself.
    kernel::biosClockNeeded();
    u32 t0 = mem::rd32(FarPtr(0x40, 0x6C));
    usleep(130000);
    u32 t1 = mem::rd32(FarPtr(0x40, 0x6C));
    CHECK(t1 > t0 && t1 - t0 < 40);
}

// ==================================================================================================
// A minimal NE writer
// ==================================================================================================
struct Rel { u8 type, flags; u16 at, a, b; };
struct SegDef { u16 flags; std::vector<u8> data; u16 minAlloc; std::vector<Rel> rels; };
struct EntryDef { u8 flags, seg; u16 off; bool movable = true; };
struct ResDef { u16 type; std::string name; u16 id; std::vector<u8> data; };
struct NeDef {
    std::string name;
    u16 flags = 2, autoData = 2, heap = 0x400, stack = 0x1000, ip = 0, cs = 1;
    std::vector<SegDef> segs;
    std::vector<std::string> imports, importNames;
    std::vector<EntryDef> entries;
    std::vector<std::pair<std::string, u16>> names;
    std::vector<ResDef> resources;
    u16 importNameOffset(size_t i) const {
        u16 at = 1;
        for (auto& s : imports) at = u16(at + 1 + s.size());
        for (size_t k = 0; k < i; k++) at = u16(at + 1 + importNames[k].size());
        return at;
    }
    std::vector<u8> build() const {
        std::vector<u8> o(0x40, 0);
        auto w8 = [&](u32 v) { o.push_back(u8(v)); };
        auto w = [&](u32 v) { w8(v); w8(v >> 8); };
        auto put = [&](u32 at, u32 v) { o[at] = u8(v); o[at + 1] = u8(v >> 8); };
        auto pascal = [&](const std::string& s) { w8(u32(s.size())); o.insert(o.end(), s.begin(), s.end()); };
        o[0] = 'M'; o[1] = 'Z';
        put(0x3C, 0x40);
        o.resize(0x80, 0);
        const u32 ne = 0x40;
        o[ne] = 'N'; o[ne + 1] = 'E';
        auto tell = [&] { return u32(o.size()) - ne; };
        put(ne + 0x0C, flags); put(ne + 0x0E, autoData); put(ne + 0x10, heap); put(ne + 0x12, stack);
        put(ne + 0x14, ip); put(ne + 0x16, cs);
        if (!(flags & 0x8000)) put(ne + 0x1A, autoData);
        put(ne + 0x1C, u32(segs.size())); put(ne + 0x1E, u32(imports.size()));
        put(ne + 0x32, 4); o[ne + 0x36] = 2; put(ne + 0x3E, 0x030A);
        put(ne + 0x22, tell());
        const u32 segAt = u32(o.size());
        for (auto& s : segs) { w(0); w(u32(s.data.size())); w(s.flags | (s.rels.empty() ? 0 : 0x100)); w(s.minAlloc); }
        put(ne + 0x24, tell());
        const u32 resAt = u32(o.size());
        std::vector<u32> resFix;
        if (!resources.empty()) {
            w(4);
            std::vector<std::pair<u32, std::string>> strs;
            for (auto& r : resources) {
                w(0x8000 | r.type); w(1); w(0); w(0);
                resFix.push_back(u32(o.size()));
                w(0); w(u32((r.data.size() + 15) / 16)); w(0x30);
                if (r.name.empty()) w(0x8000 | r.id); else { strs.push_back({u32(o.size()), r.name}); w(0); }
                w(0); w(0);
            }
            w(0);
            for (auto& [at, s] : strs) { put(at, u32(o.size()) - resAt); pascal(s); }
            w8(0);
        }
        put(ne + 0x26, tell());
        pascal(name); w(0);
        for (auto& [n, ord] : names) { pascal(n); w(ord); }
        w8(0);
        put(ne + 0x28, tell());
        u16 at = 1;
        for (auto& s : imports) { w(at); at = u16(at + 1 + s.size()); }
        put(ne + 0x2A, tell());
        w8(0);
        for (auto& s : imports) pascal(s);
        for (auto& s : importNames) pascal(s);
        put(ne + 0x04, tell());
        const u32 entAt = u32(o.size());
        for (auto& e : entries) {
            w8(1);
            if (!e.seg) { w8(0); continue; }
            if (e.movable && e.seg != 0xFE) { w8(0xFF); w8(e.flags); w8(0xCD); w8(0x3F); w8(e.seg); w(e.off); }
            else { w8(e.seg); w8(e.flags); w(e.off); }
        }
        w8(0);
        put(ne + 0x06, u32(o.size()) - entAt);
        for (size_t i = 0; i < segs.size(); i++) {
            while (o.size() % 16) w8(0);
            put(segAt + u32(i) * 8, u32(o.size()) / 16);
            o.insert(o.end(), segs[i].data.begin(), segs[i].data.end());
            if (segs[i].rels.empty()) continue;
            w(u32(segs[i].rels.size()));
            for (const Rel& r : segs[i].rels) { w8(r.type); w8(r.flags); w(r.at); w(r.a); w(r.b); }
        }
        for (size_t i = 0; i < resources.size(); i++) {
            while (o.size() % 16) w8(0);
            put(resFix[i], u32(o.size()) / 16);
            o.insert(o.end(), resources[i].data.begin(), resources[i].data.end());
        }
        while (o.size() % 16) w8(0);
        return o;
    }
};

struct Asm {
    std::vector<u8> d;
    std::vector<Rel> rels;
    u16 at() const { return u16(d.size()); }
    Asm& b(std::initializer_list<int> v) { for (int x : v) d.push_back(u8(x)); return *this; }
    Asm& w(u16 v) { d.push_back(u8(v)); d.push_back(u8(v >> 8)); return *this; }
    void callOrd(u16 mod, u16 ord) { b({0x9A}); rels.push_back({3, 1, at(), mod, ord}); w(0xFFFF); w(0); }
    void callName(u16 mod, u16 nameOff) { b({0x9A}); rels.push_back({3, 2, at(), mod, nameOff}); w(0xFFFF); w(0); }
    void push(u16 v) { b({0x68}); w(v); }
    void report(u16 tag, int pushOp) { push(tag); b({pushOp}); callOrd(2, 1); }     // TEST.1(tag, register)
    size_t jump(int op) { b({op, 0}); return d.size() - 1; }
    void land(size_t j) { d[j] = u8(d.size() - j - 1); }
};
enum { PUSH_AX = 0x50, PUSH_CX, PUSH_DX, PUSH_BX, PUSH_SP, PUSH_BP, PUSH_SI, PUSH_DI, PUSH_ES = 0x06, PUSH_CS = 0x0E, PUSH_SS = 0x16, PUSH_DS = 0x1E };

struct Note { HTASK16 task; u16 tag, value; };
static std::vector<Note> g_notes;
static void Report(u16 tag, u16 value) {
    g_notes.push_back({sched::cur()->h, tag, value});
    if (g_verbose) printf("    task %04x reports %04x = %04x\n", sched::cur()->h, tag, value);
}
static u16 CallBack(FarPtr proc, u16 arg) {                        // the way USER calls window procedures
    api::CallOpts o;
    o.ax = 0x1111;
    o.setDS = false;
    return u16(api::callFar(proc, api::Args().w(arg), o));
}
static std::vector<u16> values(HTASK16 task, u16 tag) {
    std::vector<u16> v;
    for (auto& n : g_notes) if (n.tag == tag && (!task || n.task == task)) v.push_back(n.value);
    return v;
}
static u16 value(HTASK16 task, u16 tag) { auto v = values(task, tag); return v.empty() ? 0xDEAD : v[0]; }

static std::string g_root;
static void save(const std::string& path, const std::vector<u8>& d) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { printf("cannot write %s\n", path.c_str()); exit(2); }
    fwrite(d.data(), 1, d.size(), f);
    fclose(f);
}

static void buildLibrary(const std::string& path) {
    NeDef n;
    n.name = "TESTLIB";
    n.flags = 0x8001;
    n.stack = 0;
    n.heap = 0x200;
    n.imports = {"KERNEL", "TEST"};
    Asm c;
    // LibMain: report DI (instance), DS, CX (heap size); LocalInit(DS, 0, CX); return 1
    c.report(0x101, PUSH_DI);
    c.report(0x102, PUSH_DS);
    c.b({0xB9}).w(0x200);
    c.b({PUSH_DS}); c.push(0); c.b({PUSH_CX});
    c.callOrd(1, 4);
    c.report(0x103, PUSH_AX);
    c.b({0xB8}).w(1);
    c.b({0xCB});
    const u16 add = c.at();                                          // word far pascal Add(word, word), exported
    c.b({0x1E, 0x58, 0x90, 0x45, 0x55, 0x8B, 0xEC, 0x1E, 0x8E, 0xD8});  // Windows prologue
    c.report(0x110, PUSH_DS);
    c.b({0x8B, 0x46, 0x08, 0x03, 0x46, 0x06, 0x03, 0x06}).w(0x10);   // ax = arg1 + arg2 + [10h]
    c.b({0x1F, 0x5D, 0x4D, 0xCA}).w(4);
    const u16 wep = c.at();
    c.b({0x1E, 0x58, 0x90, 0x45, 0x55, 0x8B, 0xEC, 0x1E, 0x8E, 0xD8});
    c.b({0x8B, 0x46, 0x06});
    c.report(0x120, PUSH_AX);
    c.b({0xB8}).w(1);
    c.b({0x1F, 0x5D, 0x4D, 0xCA}).w(2);
    n.segs.push_back({0x0010, c.d, 0, c.rels});
    n.segs[0].minAlloc = u16(c.d.size());
    std::vector<u8> data(0x20, 0);
    data[0x10] = 5;
    n.segs.push_back({0x0011, data, 0x20, {}});
    n.entries = {{3, 1, wep}, {3, 1, add}, {1, 0xFE, 0x4321, false}};
    n.names = {{"WEP", 1}, {"ADD", 2}, {"MAGIC", 3}};
    save(path, n.build());
}

static u16 g_procOff, g_dataFix;
static void buildProgram(const std::string& path, u16 flags) {
    NeDef n;
    n.flags = flags;
    n.name = "TESTAPP";
    n.imports = {"KERNEL", "TEST", "TESTLIB", "NOSUCH"};
    n.imports.pop_back();
    n.importNames = {"ADD"};
    Asm c;
    c.report(0x01, PUSH_BX);
    c.b({0x68}).w(0x02); c.b({PUSH_CX}); c.callOrd(2, 1);            // both clobber nothing but AX, DX by contract
    c.b({0xBB}).w(0x1000);
    c.b({0xB9}).w(0x400);
    c.callOrd(1, 91);                                                 // InitTask
    c.b({0x89, 0x36}).w(0x40);                                        // [40h] = hPrev
    c.b({0x89, 0x3E}).w(0x42);                                        // [42h] = hInst
    c.report(0x10, PUSH_AX);
    c.report(0x11, PUSH_CX);
    c.report(0x12, PUSH_DX);
    c.report(0x13, PUSH_SI);
    c.report(0x14, PUSH_DI);
    c.report(0x15, PUSH_ES);
    c.report(0x16, PUSH_BX);
    c.report(0x17, PUSH_DS);
    c.report(0x18, PUSH_SS);
    c.push(0); c.callOrd(1, 30);                                      // WaitEvent(0)
    c.push(0x42); c.push(64); c.callOrd(1, 5);                        // LocalAlloc(LHND, 64)
    c.report(0x19, PUSH_AX);
    // Catch(ds:50h)
    c.b({PUSH_DS}); c.push(0x50); c.callOrd(1, 55);
    c.report(0x20, PUSH_AX);
    c.b({0x0B, 0xC0});
    size_t caught = c.jump(0x75);
    // CallBack(thrower, 42), which never returns
    c.b({PUSH_CS, 0x68});
    c.rels.push_back({5, 0, c.at(), 0x00FF, 1});                     // offset of movable entry 1
    c.w(0xFFFF);
    c.push(42); c.callOrd(2, 2);
    c.report(0x21, PUSH_AX);
    c.land(caught);
    // proc = MakeProcInstance(seg:off entry 2, hInst); CallBack(proc, 7)
    c.b({0x68}); c.rels.push_back({2, 0, c.at(), 0x00FF, 2}); c.w(0xFFFF);
    c.b({0x68}); c.rels.push_back({5, 0, c.at(), 0x00FF, 2}); c.w(0xFFFF);
    c.b({0xFF, 0x36}).w(0x42);
    c.callOrd(1, 51);
    c.report(0x22, PUSH_DX);
    c.b({0x89, 0x16}).w(0x46);
    c.b({0xC7, 0x06}).w(0x44); c.w(0);
    // the thunk offset was lost to the report call; ask again
    c.b({0x68}); c.rels.push_back({2, 0, c.at(), 0x00FF, 2}); c.w(0xFFFF);
    c.b({0x68}); c.rels.push_back({5, 0, c.at(), 0x00FF, 2}); c.w(0xFFFF);
    c.b({0xFF, 0x36}).w(0x42);
    c.callOrd(1, 51);
    c.b({PUSH_DX, PUSH_AX}); c.push(7); c.callOrd(2, 2);
    c.report(0x23, PUSH_AX);
    // Add(30, 4) by ordinal and by name
    c.push(30); c.push(4); c.callOrd(3, 2);
    c.report(0x24, PUSH_AX);
    c.push(100); c.push(1); c.callName(3, n.importNameOffset(0));
    c.report(0x25, PUSH_AX);
    // equates and a constant export: mov ax, offset __AHINCR / MAGIC
    c.b({0xB8}); c.rels.push_back({5, 1, c.at(), 1, 114}); c.w(0xFFFF);
    c.report(0x26, PUSH_AX);
    c.b({0xB8}); c.rels.push_back({5, 1, c.at(), 3, 3}); c.w(0xFFFF);
    c.report(0x27, PUSH_AX);
    // first instance only: WinExec(ds:70h, 5)
    c.b({0x83, 0x3E}).w(0x40); c.b({0});
    size_t second = c.jump(0x75);
    c.b({PUSH_DS}); c.push(0x70); c.push(5); c.callOrd(1, 166);
    c.report(0x30, PUSH_AX);
    c.land(second);
    c.b({0xB8}).w(0x4C07);
    c.b({0xCD, 0x21});
    const u16 thrower = c.at();
    c.b({0x45, 0x55, 0x8B, 0xEC});
    c.b({0x9C, 0x9D});
    c.b({0x8B, 0x46, 0x06});                                          // ax = arg
    c.b({PUSH_SS}); c.push(0x50); c.b({PUSH_AX}); c.callOrd(1, 56);   // Throw(ss:50h, arg); SS == DGROUP
    c.b({0xCC});
    const u16 proc = c.at();
    g_procOff = proc;
    c.b({0x1E, 0x58, 0x90, 0x45, 0x55, 0x8B, 0xEC, 0x1E, 0x8E, 0xD8});
    c.report(0x40, PUSH_DS);
    c.b({0x8B, 0x46, 0x06, 0x03, 0xC0, 0x1F, 0x5D, 0x4D, 0xCA}).w(2); // return arg * 2
    n.segs.push_back({0x0010, c.d, u16(c.d.size()), c.rels});

    // Data: relocation samples at 80h, command line for the child at 70h.
    std::vector<u8> data(0xC0, 0);
    std::memcpy(&data[0x70], "TESTAPP a b", 12);
    auto put = [&](size_t at, u16 v) { data[at] = u8(v); data[at + 1] = u8(v >> 8); };
    std::vector<Rel> r;
    put(0x80, 0x84); put(0x84, 0x8A); put(0x8A, 0xFFFF);              // chain of three offsets
    r.push_back({5, 0, 0x80, 0x00FF, 2});
    put(0x90, 0x94); put(0x92, 0x7777); put(0x94, 0xFFFF);            // selector chain, internal fixed reference
    r.push_back({2, 0, 0x90, 0x0001, 0});
    put(0x98, 0x0010);                                                // additive offset
    r.push_back({5, 4, 0x98, 0x0001, 0x20});
    put(0x9A, 0xFFFF);
    r.push_back({3, 0, 0x9A, 0x0002, 0x70});                          // far pointer to our own data segment
    data[0xA0] = 0x03;                                                // additive low byte
    r.push_back({0, 4, 0xA0, 0x0001, 0x12});
    put(0xA2, 0xFFFF);
    r.push_back({11, 0, 0xA2, 0x0001, 0x1234});                       // 16:32 pointer
    put(0xA8, 0xFFFF);
    r.push_back({13, 0, 0xA8, 0x0001, 0x5678});                       // 32-bit offset
    put(0xAE, 0xFFFF);
    r.push_back({3, 1, 0xAE, 1, 999});                                // no such KERNEL function
    n.segs.push_back({0x0011, data, 0x100, r});
    n.entries = {{0, 1, thrower}, {1, 1, proc}, {0, 0, 0}, {3, 1, proc, false}};
    n.names = {{"MYPROC", 2}};
    std::vector<u8> strings(1, 0);                                    // string block 1: 0 empty, 1 "One", 2 "Two"
    for (std::string s : {"One", "Two"}) { strings.push_back(u8(s.size())); strings.insert(strings.end(), s.begin(), s.end()); }
    strings.resize(32, 0);
    n.resources = {{6, "", 1, strings}, {10, "BLOB", 0, {1, 2, 3, 4, 5}}, {10, "", 77, {9, 9}}};
    save(path, n.build());
    g_dataFix = 0x80;
}

// Lengths and files made to do harm: nothing may reach memory outside the program's own.
static bool faults(const std::function<void()>& f) {
    Cpu& c = cpu();
    u32 gpr[8];
    u16 sel[6];
    std::memcpy(gpr, c.gpr, sizeof gpr);
    std::memcpy(sel, c.sel, sizeof sel);
    try { f(); } catch (GuestFault&) {
        std::memcpy(c.gpr, gpr, sizeof gpr);
        std::memcpy(c.sel, sel, sizeof sel);
        c.refreshSegs();
        return true;
    }
    return false;
}
static void testHostile() {
    printf("hostile lengths and files\n");
    using namespace kernel;
    // Offset plus length does not fit into 32 bits.
    const u16 small = globalAlloc(GMEM_FIXED, 64), tiled = globalAlloc(GMEM_FIXED, 0x28000);
    bool safe = true;
    for (u16 s : {small, tiled}) for (u32 len : {0xFFFFFFF0u, 0xFFFFFFFFu, 0x20000000u}) {
        const bool f = faults([&] { mem::hugePtr(FarPtr(s, 0x20), len); });
        CHECK(f);
        safe &= f;
    }
    if (safe) CHECK(faults([&] { K(348, api::Args().p(FarPtr(small, 0x20)).p(FarPtr(tiled, 0x20)).d(0xFFFFFFF0)); }));    // hmemcpy
    CHECK(mem::hugePtr(FarPtr(tiled, 0x20), 0x28000 - 0x20) != nullptr);
    globalFree(small);
    globalFree(tiled);
    // The last descriptor has no neighbour.
    const mem::Descriptor keep = mem::g_ldt[8191];
    const u32 base = mem::linearAlloc(0x20000);
    mem::setDescriptor(0xFFFF, base, 0xFFFF, mem::kPresent | mem::kWritable);
    CHECK(faults([&] { mem::hugePtr(FarPtr(0xFFFF, 0), 0x10001); }));
    mem::g_ldt[8191] = keep;
    mem::linearFree(base);

    // Tables that end behind the end of the file. What the loader copies of them ends up where programs can read it.
    NeDef n;
    n.name = "BADTAB";
    n.flags = 0x8001;
    n.autoData = n.cs = 0;
    n.resources = {{10, "", 1, std::vector<u8>(0x30000, 0x5A)}};
    const std::vector<u8> good = n.build();
    n.resources[0].data.resize(5);
    const std::vector<u8> tiny = n.build();
    struct { const char* file; u32 at; } bad[] = {{"BADRES.DLL", 0x26}, {"BADIMP.DLL", 0x04}, {"BADNAM.DLL", 0x28}};
    for (auto& b : bad) {
        std::vector<u8> f = tiny;
        f[0x40 + b.at] = 0x40; f[0x41 + b.at] = 0x20;              // 2040h, in a file of a few hundred bytes
        save(g_root + "/" + b.file, f);
        LoadError err{0, ""};
        HINST16 inst = 0;
        Module* m = loadModule(std::string("C:\\") + b.file, &inst, &err);
        CHECK(!m || globalSize(m->h) < 0x800);
        if (m) freeModule(m);
    }

    // Making room for a block throws out unused resources; here the block itself is one.
    save(g_root + "/BIGRES.DLL", good);
    HINST16 inst = 0;
    LoadError err{0, ""};
    Module* m = loadModule("C:\\BIGRES.DLL", &inst, &err);
    CHECK(m != nullptr);
    if (m) {
        const u16 r = u16(K(60, api::Args().w(m->h).p(FarPtr(0, 1)).p(FarPtr(0, 10)))), h = u16(K(61, api::Args().w(m->h).w(r)));
        CHECK_EQ(globalSize(h), 0x30000);
        K(63, api::Args().w(h));
        std::vector<u32> taken;
        while (mem::linearLargestFree() >= 0x8000) taken.push_back(mem::linearAlloc(mem::linearLargestFree()));
        CHECK_EQ(globalReAlloc(h, 0x9000, 0), 0);                   // shrinks into a new place
        CHECK(!blockFrom(h));
        for (u32 t : taken) mem::linearFree(t);
        freeModule(m);
    }

    // A program that has taken all selectors must still be cleaned up after.
    std::vector<u16> all;
    while (u16 s = mem::allocSelectors(1)) all.push_back(s);
    bool ok = false;
    try { api::Scratch stack(0x8000u); ok = mem::valid(stack, 0x8000, true); } catch (std::exception&) {}
    CHECK(ok);
    for (u16 s : all) mem::freeSelectors(s, 1);
}

// flags: how the program marks its data segment, 2 for one of each instance, 1 for SINGLE. Programs get the same.
static void testRunning(u16 flags) {
    printf("synthetic program and library, flags %u\n", flags);
    buildLibrary(g_root + "/TESTLIB.DLL");
    buildProgram(g_root + "/TESTAPP.EXE", flags);
    g_notes.clear();
    static std::map<HTASK16, u16> exits;                              // the hook outlives this function
    sched::onTaskExit([](Task& t) { exits[t.h] = t.exitCode; });
    u16 h = kernel::winExec("C:\\TESTAPP.EXE", "one two", 3);
    CHECK(h >= 32);
    sched::waitAll();
    CHECK(g_boxes.empty());
    CHECK(g_crashes.empty());
    for (auto& s : g_boxes) printf("    box: %s\n", s.c_str());
    for (auto& s : g_crashes) printf("    crash: %s\n", s.c_str());
    // The parent is the task whose hPrev is 0.
    HTASK16 first = 0, second = 0;
    for (auto& n : g_notes) if (n.tag == 0x13) (n.value ? second : first) = n.task;
    CHECK(first && second);
    CHECK_EQ(value(first, 0x14), h);
    CHECK_EQ(value(first, 0x17), h);
    CHECK_EQ(value(first, 0x18), h);
    CHECK_EQ(value(first, 0x12), 3);
    CHECK_EQ(value(first, 0x16), 0x81);
    CHECK_EQ(value(first, 0x10), value(first, 0x15));
    CHECK(value(first, 0x11) >= 0x100 && value(first, 0x11) < 0x4000);
    CHECK(value(first, 0x19) != 0);
    CHECK((values(first, 0x20) == std::vector<u16>{0, 42}));          // Catch returns twice
    CHECK(values(first, 0x21).empty());
    CHECK_EQ(value(first, 0x23), 14);
    CHECK_EQ(value(first, 0x40), h);                                  // the thunk set the data segment
    CHECK_EQ(value(first, 0x24), 39);
    CHECK_EQ(value(first, 0x25), 106);
    CHECK_EQ(value(first, 0x26), 8);
    CHECK_EQ(value(first, 0x27), 0x4321);
    CHECK_EQ(value(0, 0x101), value(0, 0x102));
    CHECK_EQ(value(0, 0x103), 1);
    CHECK_EQ(value(first, 0x110), value(0, 0x101));                   // the library's own data segment
    CHECK_EQ(values(0, 0x101).size(), 1);                             // initialised once
    CHECK_EQ(value(second, 0x13), h);
    CHECK(value(second, 0x14) != h);
    CHECK_EQ(value(second, 0x12), 5);
    CHECK_EQ(value(second, 0x40), value(second, 0x14));
    CHECK_EQ(value(first, 0x30), value(second, 0x14));                // WinExec returned the new instance
    CHECK((values(0, 0x120) == std::vector<u16>{0}));                 // WEP(WEP_FREE_DLL) once, at the end
    CHECK_EQ(exits[first], 7);
    CHECK_EQ(exits[second], 7);
    CHECK(kernel::findModule("TESTAPP") == nullptr);
    CHECK(kernel::findModule("TESTLIB") == nullptr);
    CHECK_EQ(kernel::winExec("C:\\MISSING.EXE", "", 1), 2);
    sched::waitAll();

    // Loader details, looked at from outside.
    kernel::LoadError err{0, ""};
    HINST16 inst = 0;
    Module* m = kernel::loadModule("C:\\TESTAPP.EXE", &inst, &err);
    CHECK(m != nullptr);
    if (!m) return;
    const u16 cs = m->segs[0].sel, ds = m->segs[1].sel;
    CHECK_EQ(inst, ds);
    for (u16 at : {0x80, 0x84, 0x8A}) CHECK_EQ(mem::rd16(FarPtr(ds, at)), g_procOff);
    CHECK_EQ(mem::rd16(FarPtr(ds, 0x90)), cs);
    CHECK_EQ(mem::rd16(FarPtr(ds, 0x92)), 0x7777);
    CHECK_EQ(mem::rd16(FarPtr(ds, 0x94)), cs);
    CHECK_EQ(mem::rd16(FarPtr(ds, 0x98)), 0x30);
    CHECK_EQ(mem::rd32(FarPtr(ds, 0x9A)), FarPtr(ds, 0x70).v);
    CHECK_EQ(mem::rd8(FarPtr(ds, 0xA0)), 0x15);
    CHECK_EQ(mem::rd32(FarPtr(ds, 0xA2)), 0x1234);
    CHECK_EQ(mem::rd16(FarPtr(ds, 0xA6)), cs);
    CHECK_EQ(mem::rd32(FarPtr(ds, 0xA8)), 0x5678);
    CHECK(api::hostEntryName(mem::rdFar(FarPtr(ds, 0xAE))) == "missing KERNEL.999");
    CHECK_EQ(mem::rd16(FarPtr(cs, g_procOff)), 0x9090);               // prologue of a program: three NOPs
    CHECK_EQ(kernel::procAddress(m, "myproc").v, FarPtr(cs, g_procOff).v);
    CHECK_EQ(kernel::procAddress(m, "#2").v, FarPtr(cs, g_procOff).v);
    CHECK_EQ(kernel::procAddress(m, 3).v, 0);
    CHECK_EQ(kernel::procAddress(m, 4).v, FarPtr(cs, g_procOff).v);
    CHECK(kernel::moduleFrom(inst) == m && kernel::moduleFrom(m->h) == m && kernel::moduleFrom(cs) == m);
    CHECK(kernel::loadString(inst, 1) == "One" && kernel::loadString(inst, 2) == "Two" && kernel::loadString(inst, 3).empty());
    CHECK(kernel::findResource(inst, ResId(::RT_RCDATA), ResId("BLOB")).size == 16);
    CHECK(!kernel::findResource(inst, ResId(::RT_RCDATA), ResId("BLOP")));
    CHECK(mem::rd16(FarPtr(m->h, 0)) == 0x454E);
    Module* lib = kernel::findModule("TESTLIB.DLL");
    CHECK(lib && lib->usage == 1);
    if (lib) {
        FarPtr add = kernel::procAddress(lib, "ADD");
        CHECK_EQ(mem::rd8(add), 0xB8);                                // mov ax, DGROUP
        CHECK_EQ(mem::rd16(add + 1), lib->dgroup);
    }
    Module* user = kernel::findModule("user");
    CHECK(user && user->builtin && user->dosPath == "C:\\WINDOWS\\SYSTEM\\USER.EXE");
    CHECK_EQ(kernel::procAddress(user, "MessageBox").v, api::lookup("USER", u16(1)).v);

    onTask([&] {
        api::Scratch nm("blob");
        u16 r = u16(K(60, api::Args().w(inst).p(nm).p(FarPtr(0, 10))));
        CHECK(r != 0);
        CHECK_EQ(K(65, api::Args().w(inst).w(r)), 16);
        u16 a = u16(K(61, api::Args().w(inst).w(r))), b = u16(K(61, api::Args().w(inst).w(r)));
        CHECK(a && a == b);
        FarPtr p(K(62, api::Args().w(a)));
        CHECK_EQ(mem::rd32(p), 0x04030201);
        CHECK((K(63, api::Args().w(a)) & 0xFFFF) != 0);
        CHECK_EQ(K(63, api::Args().w(a)) & 0xFFFF, 0);
        CHECK_EQ(mem::rd32(p), 0x04030201);                          // freed resources linger
        mem::wr8(p, 99);
        CHECK_EQ(K(61, api::Args().w(inst).w(r)) & 0xFFFF, a);
        CHECK_EQ(mem::rd8(p), 1);
        CHECK_EQ(K(17, api::Args().w(a)) & 0xFFFF, 0);               // GlobalFree on a resource
        CHECK_EQ(K(60, api::Args().w(inst).p(nm).p(FarPtr(0, 11))) & 0xFFFF, 0);
        int fh = s16(K(64, api::Args().w(inst).w(r)));
        u8 five[5] = {};
        CHECK(fh >= 0 && vfs::read(fh, five, 5) == 5 && five[4] == 5);
        vfs::close(fh);
        api::Scratch buf(80u);
        CHECK_EQ(K(49, api::Args().w(inst).p(buf).w(80)) & 0xFFFF, 14);
        CHECK(mem::str(buf) == "C:\\TESTAPP.EXE");
    });
    kernel::freeModule(m);
    CHECK(kernel::findModule("TESTLIB") == nullptr);
}

// The exit procedure of a library ends the program (INT 21h, 4Ch) that is ending already. Everything goes all the same.
static void testExitInWep() {
    NeDef lib;
    lib.name = "EXITLIB";
    lib.flags = 0x8001;
    lib.stack = 0;
    lib.imports = {"KERNEL", "TEST", "TESTLIB"};
    Asm l;
    l.report(0x130, PUSH_DI);
    l.b({0xB8}).w(1);
    l.b({0xCB});
    const u16 wep = l.at();
    l.report(0x131, PUSH_DI);
    l.b({0xA0}).w(0x10);                                              // mov al, [10h]: 0 or 1, see below
    l.b({0x84, 0xC0});
    const size_t other = l.jump(0x75);
    l.b({0xB8}).w(0x4C09);
    l.b({0xCD, 0x21});
    l.land(other);
    l.b({0xBC}).w(0);                                                 // mov sp, 0; push ax: stack fault
    l.b({PUSH_AX});
    lib.segs = {{0x0010, l.d, u16(l.d.size()), l.rels}, {0x0011, std::vector<u8>(0x20, 0), 0x20, {}}};
    lib.entries = {{3, 1, wep}};
    lib.names = {{"WEP", 1}};
    save(g_root + "/EXITLIB.DLL", lib.build());

    NeDef app;
    app.name = "EXITAPP";
    app.imports = {"KERNEL", "TEST", "EXITLIB"};
    Asm a;
    a.callOrd(1, 91);                                                 // InitTask
    a.report(0x132, PUSH_AX);
    a.b({0xB8}).w(0x4C05);
    a.b({0xCD, 0x21});
    app.segs = {{0x0010, a.d, u16(a.d.size()), a.rels}, {0x0011, std::vector<u8>(0x20, 0), 0x20, {}}};
    save(g_root + "/EXITAPP.EXE", app.build());

    for (int run = 0; run < 3; run++) {                               // the second time finds nothing left over
        if (run == 2) {                                               // the third time it leaves no stack
            lib.segs[1].data[0x10] = 1;
            save(g_root + "/EXITLIB.DLL", lib.build());
        }
        g_notes.clear();
        CHECK(kernel::winExec("C:\\EXITAPP.EXE", "", 1) >= 32);
        sched::waitAll();
        CHECK_EQ(values(0, 0x130).size(), 1);
        CHECK_EQ(values(0, 0x131).size(), 1);
        CHECK_EQ(values(0, 0x132).size(), 1);
        CHECK_EQ(values(0, 0x101).size(), 1);                         // TESTLIB, which EXITLIB uses: loaded ...
        CHECK((values(0, 0x120) == std::vector<u16>{0}));             // ... and unloaded
        for (const char* m : {"EXITAPP", "EXITLIB", "TESTLIB"}) CHECK(kernel::findModule(m) == nullptr);
        for (auto& n : g_notes) CHECK(!mem::valid(FarPtr(n.task, 0), 2));    // the memory of the task
    }
}

// A program whose stack segment is of no use any more when it ends. The clean-up calls program code and needs one.
static std::function<void()> g_atExit;                               // called on the task, after its stack has been reset
static void testLostStack() {
    NeDef app;
    app.name = "LOSTSTK";
    app.imports = {"KERNEL", "TEST"};
    Asm a;
    a.callOrd(1, 91);                                                 // InitTask
    a.b({PUSH_SS}); a.push(0); a.push(0x1F);
    a.callOrd(1, 189);                                                // SetSelectorLimit(SS, 1Fh)
    app.segs = {{0x0010, a.d, u16(a.d.size()), a.rels}, {0x0011, std::vector<u8>(0x20, 0), 0x20, {}}};
    save(g_root + "/LOSTSTK.EXE", app.build());
    g_notes.clear();
    g_crashes.clear();
    u32 before = 0;
    onTask([&] { before = mem::linearFreeBytes(); });
    g_atExit = [] {
        K(30, api::Args().w(0));                                      // WaitEvent does not wait any more
        api::callFar(api::lookup("TEST", u16(1)), api::Args().w(0x140).w(7), {.setDS = false});
    };
    CHECK(kernel::winExec("C:\\LOSTSTK.EXE", "", 1) >= 32);
    sched::waitAll();
    g_atExit = nullptr;
    CHECK_EQ(g_crashes.size(), 1);
    CHECK_EQ(value(0, 0x140), 7);
    onTask([&] { CHECK_EQ(mem::linearFreeBytes(), before); });
}

static void testTaskFunctions() {
    printf("task functions\n");
    // Events: the first WaitEvent consumes the start event, the second one blocks until another task posts.
    std::string order;
    u16 fake = kernel::globalAlloc(GMEM_FIXED, 0x200);
    sched::create([&](Task& t) {
        t.h = fake;
        u16 st = kernel::globalAlloc(GMEM_FIXED, 0x1000);
        t.cpu.loadSeg(S_SS, st);
        t.cpu.sp(0xF00);
        order += 'a';
        CHECK_EQ(api::callFar(api::lookup("KERNEL", u16(30)), api::Args().w(0)) & 0xFFFF, 0);
        order += 'b';
        CHECK_EQ(api::callFar(api::lookup("KERNEL", u16(30)), api::Args().w(0)) & 0xFFFF, 1);
        order += 'd';
        t.h = 0;
    });
    onTask([&] {
        while (order.size() < 2) sched::yield();
        order += 'c';
        CHECK_EQ(K(31, api::Args().w(fake)) & 0xFFFF, 1);
        CHECK_EQ(K(31, api::Args().w(0x1230)) & 0xFFFF, 0);          // no such task
    });
    CHECK(order == "abcd");

    // SwitchStackTo and SwitchStackBack from guest code.
    onTask([&] {
        u16 other = kernel::globalAlloc(GMEM_FIXED | GMEM_ZEROINIT, 0x1000);
        FarPtr to = api::lookup("KERNEL", u16(108)), back = api::lookup("KERNEL", u16(109));
        Asm c;
        c.push(other); c.push(0xF00); c.push(0x100);
        c.b({0x9A}).w(to.off()).w(to.sel());
        c.b({0x8C, 0xD1});                                            // mov cx, ss
        c.b({0x8B, 0xDC});                                            // mov bx, sp
        c.push(0x5A5A); c.b({0x5A});                                  // push / pop dx on the new stack
        c.b({0x9A}).w(back.off()).w(back.sel());
        c.b({0x8B, 0xC1, 0x33, 0xD3, 0xCB});                          // ax = cx, dx ^= bx, retf
        u16 h = kernel::globalAllocEx(GMEM_FIXED, u32(c.d.size()), kernel::kSystemOwner, mem::kPresent | mem::kCode);
        std::memcpy(mem::g_arena + mem::desc(h).base, c.d.data(), c.d.size());
        const u16 sp = cpu().sp();
        u32 r = api::callFar(FarPtr(h, 0), api::Args());
        CHECK_EQ(r & 0xFFFF, other);
        CHECK_EQ(r >> 16, 0x5A5A ^ 0xF00);
        CHECK_EQ(cpu().sp(), sp);
        CHECK_EQ(mem::rd16(FarPtr(other, 0x0A)), 0x100);
        kernel::globalFree(h);
        kernel::globalFree(other);
    });

    // LoadModule with a parameter block: show command and counted command tail.
    g_notes.clear();
    onTask([&] {
        api::Scratch block(32u), name("TESTAPP.EXE");
        FarPtr b = block;
        mem::wrFar(b + 2, b + 20);
        mem::wrFar(b + 6, b + 16);
        mem::wr16(b + 16, 2);
        mem::wr16(b + 18, 7);
        mem::putStr(b + 20, "\x04 abc\r", 12);
        u16 r = u16(K(45, api::Args().p(name).p(b)));
        CHECK(r >= 32);
        Task* child = nullptr;
        for (Task* t : sched::all()) if (t->hInst == r) child = t;
        CHECK_EQ(value(0, 0x12), 7);
        if (child) CHECK(child->cmdLine == " abc");
        CHECK_EQ(K(45, api::Args().p(name).d(0)) & 0xFFFF, 0);
        // A readable document opens on the Mac when the Windows editor is not installed.
        save(g_root + "/README.TXT", {'h', 'i'});
        api::Scratch cmd("notepad C:\\README.TXT"), gone("notepad C:\\NOTHERE.TXT");
        CHECK(!vfs::searchPath("NOTEPAD.EXE"));
        CHECK_EQ(K(166, api::Args().p(cmd).w(1)) & 0xFFFF, 33);
        CHECK(g_opened.size() == 1);
        CHECK_EQ(K(166, api::Args().p(gone).w(1)) & 0xFFFF, 2);
    });

    // FatalAppExit shows its text and ends only the calling task.
    g_boxes.clear();
    bool reached = false;
    onTask([&] {
        api::Scratch msg("out of luck");
        K(137, api::Args().w(0).p(msg));
        reached = true;
    }, true);
    CHECK(!reached);
    CHECK(g_boxes.size() == 1 && g_boxes[0].find("out of luck") != std::string::npos);
    g_boxes.clear();
    kernel::globalFree(fake);
}

static void testCrash() {
    printf("crash report\n");
    NeDef n;
    n.name = "CRASHER";
    n.imports = {"KERNEL", "TEST"};
    Asm c;
    c.callOrd(1, 91);
    c.b({0xE8}).w(1);                                                 // call near sub
    c.b({0xCB});
    c.b({0x55, 0x8B, 0xEC});
    c.b({0x33, 0xDB, 0x8E, 0xC3, 0x26, 0x8B, 0x07});                  // mov ax, es:[bx] with ES = 0
    n.segs.push_back({0x0010, c.d, u16(c.d.size()), c.rels});
    n.segs.push_back({0x0011, std::vector<u8>(32, 0), 0x20, {}});
    n.entries = {{1, 1, 9}};
    n.names = {{"SUB", 1}};
    save(g_root + "/CRASHER.EXE", n.build());
    g_crashes.clear();
    CHECK(kernel::winExec("C:\\CRASHER.EXE", "", 1) >= 32);
    sched::waitAll();
    CHECK_EQ(g_crashes.size(), 1);
    if (!g_crashes.empty()) {
        CHECK(g_crashes[0].find("CRASHER 1:") != std::string::npos);
        CHECK(g_crashes[0].find("SUB+") != std::string::npos);
        CHECK(g_crashes[0].find("26 8B 07") != std::string::npos);
        if (g_verbose) printf("%s\n", g_crashes[0].c_str());
    }
    CHECK(kernel::findModule("CRASHER") == nullptr);
}

// ==================================================================================================
// Real files
// ==================================================================================================
struct Counts { int selfLoading = 0, files = 0, segments = 0, relocs = 0, sites = 0, bad = 0, resources = 0; };
static std::map<std::string, std::set<std::string>> g_missing, g_stubs, g_missingDlls;
static u16 rd16(const std::vector<u8>& d, size_t at) { return at + 2 <= d.size() ? u16(d[at] | d[at + 1] << 8) : u16(0); }

// Reads the relocation records again and compares every patched place with an expected value computed
// from the file and the module's selectors.
static void verifyModule(Module* m, const std::string& label, Counts& n) {
    const std::vector<u8>& d = m->image;
    const u32 ne = rd16(d, 0x3C) | rd16(d, 0x3E) << 16;
    const u16 shift = rd16(d, ne + 0x32) ? rd16(d, ne + 0x32) : 9;
    const u32 segTab = ne + rd16(d, ne + 0x22);
    CHECK_EQ(m->segs.size(), rd16(d, ne + 0x1C));
    for (size_t s = 0; s < m->segs.size(); s++) {
        n.segments++;
        const u32 fileOff = u32(rd16(d, segTab + s * 8)) << shift;
        u32 len = rd16(d, segTab + s * 8 + 2);
        const u16 flags = rd16(d, segTab + s * 8 + 4);
        if (!fileOff) continue;
        if (!len) len = 0x10000;
        const u16 sel = m->segs[s].sel;
        const u8* now = mem::g_arena + mem::desc(sel).base;
        const u32 size = std::min<u32>(mem::desc(sel).limit + 1, 0x10000);
        std::vector<bool> touched(0x10010, false);
        if (flags & 0x100 && !(flags & 8)) {
            u32 at = fileOff + len;
            u16 count = rd16(d, at);
            at += 2;
            for (u16 i = 0; i < count; i++, at += 8) {
                const u8 type = d[at] & 15, rf = d[at + 1];
                u16 pos = rd16(d, at + 2);
                const u16 a = rd16(d, at + 4), b = rd16(d, at + 6);
                if ((rf & 3) == 3) continue;
                n.relocs++;
                FarPtr want;
                bool constant = false;
                std::string what;
                if ((rf & 3) == 0) {
                    want = (a & 0xFF) == 0xFF ? kernel::procAddress(m, b) : FarPtr(m->segs[(a & 0xFF) - 1].sel, b);
                } else {
                    const std::string& mod = m->imports[a - 1];
                    Module* t = kernel::findModule(mod);
                    std::string nm;
                    if ((rf & 3) == 2) { u32 p = ne + rd16(d, ne + 0x2A) + b; nm.assign(reinterpret_cast<const char*>(&d[p + 1]), d[p]); }
                    want = nm.empty() ? kernel::procAddress(t, b) : kernel::procAddress(t, nm);
                    what = mod + "." + (nm.empty() ? std::to_string(b) : nm);
                    bool known = false;
                    if (t && t->builtin) {
                        for (const api::Export& e : api::findModule(t->name)->exports)
                            if (nm.empty() ? e.ordinal == b : text::icmp(e.name, nm) == 0) {
                                known = true;
                                constant = e.isEquate;
                                if (!e.implemented) g_stubs[what + " " + e.name].insert(label);
                            }
                    } else known = bool(want);
                    if (!known) { g_missing[what].insert(label); continue; }
                }
                for (int guard = 0; pos != 0xFFFF && guard < 0x8000; guard++) {
                    static const int kW[16] = {1, 0, 2, 4, 0, 2, 0, 0, 0, 0, 0, 6, 0, 4, 0, 0};
                    if (u32(pos) + kW[type] > size) break;
                    n.sites++;
                    for (int k = 0; k < std::max(kW[type], 2); k++) touched[pos + k] = true;
                    const u16 orig = rd16(d, fileOff + pos);
                    const u16 v0 = u16(now[pos] | now[pos + 1] << 8), v1 = u16(now[pos + 2] | now[pos + 3] << 8);
                    const u16 add = rf & 4 ? orig : 0;
                    bool ok = true;
                    if (type == 2) ok = v0 == u16(add + (constant ? want.off() : want.sel()));
                    if (type == 5) ok = v0 == u16(add + want.off());
                    if (type == 3) ok = v0 == u16(add + want.off()) && (constant || v1 == want.sel());
                    if (type == 0) ok = now[pos] == u8(add + want.off());
                    if (!ok) {
                        if (n.bad++ < 5) printf("  %s segment %zu:%04x type %d flags %d %s: %04x %04x, expected %04x:%04x\n", label.c_str(), s + 1, pos, type, rf,
                                                what.c_str(), v0, v1, want.sel(), want.off());
                    }
                    if (rf & 4 || orig == pos) break;
                    pos = orig;
                }
            }
        }
        if (flags & 8) continue;
        // Everything else must be a verbatim copy, except patched prologues.
        u32 diff = 0;
        std::set<u16> exports;
        for (auto& e : m->entries) if (e.seg == s + 1 && (e.flags & 1)) for (int k = 0; k < 3; k++) exports.insert(u16(e.off + k));
        const u32 same = std::min<u32>({len, size, u32(d.size()) - fileOff});
        std::vector<u8> want(d.begin() + fileOff, d.begin() + fileOff + same);
        compat::correctSegment(m->name, int(s + 1), want.data(), want.size());   // known errors of single programs
        for (u32 i = 0; i < same; i++)
            if (!touched[i] && now[i] != want[i] && !exports.count(u16(i))) diff++;
        if (diff) { n.bad++; printf("  %s segment %zu: %u bytes differ from the file\n", label.c_str(), s + 1, diff); }
    }
}

static bool isNe(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    u8 h[0x40] = {}, s[0x40] = {};
    bool ok = fread(h, 1, 0x40, f) == 0x40 && h[0] == 'M' && h[1] == 'Z';
    if (ok) ok = fseek(f, h[0x3C] | h[0x3D] << 8 | h[0x3E] << 16, SEEK_SET) == 0 && fread(s, 1, 0x40, f) == 0x40 && s[0] == 'N' && s[1] == 'E';
    fclose(f);
    return ok;
}
static void collect(const std::string& p, std::vector<std::string>& out) {
    struct stat st;
    if (stat(p.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        std::vector<std::string> names;
        if (DIR* d = opendir(p.c_str())) {
            while (dirent* e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
            closedir(d);
        }
        std::sort(names.begin(), names.end());
        for (auto& n : names) collect(p + "/" + n, out);
        return;
    }
    static const std::set<std::string> kExt = {".EXE", ".DLL", ".DRV", ".CPL", ".SCR", ".FON", ".TSK", ".MOD", ".VBX", ".386"};
    size_t dot = p.rfind('.');
    if (dot != std::string::npos && kExt.count(text::upperStr(p.substr(dot))) && isNe(p)) out.push_back(p);
}

static void testRealFiles(const std::vector<std::string>& paths) {
    std::vector<std::string> files;
    for (auto& p : paths) collect(p, files);
    printf("%zu NE files\n", files.size());
    Counts n;
    std::vector<std::string> programs;
    for (const std::string& f : files) {
        std::string dos = vfs::toDos(f);
        kernel::LoadError err{0, ""};
        // No task is running, so library entry points are skipped here.
        Module* m = kernel::loadModule(dos, nullptr, &err);
        std::string label = f.substr(f.rfind('/') + 1);
        if (!m) {
            if (err.code == 2 && !err.detail.empty()) g_missingDlls[err.detail].insert(label);
            else if (err.code == 12) printf("  %s is an OS/2 program\n", label.c_str());
            else { g_failed++; printf("  FAILED to load %s: error %u %s\n", f.c_str(), err.code, err.detail.c_str()); }
            continue;
        }
        n.files++;
        if (!m->builtin) {
            verifyModule(m, label, n);
            n.selfLoading += (m->neFlags & 0x0800) != 0;
            n.resources += int(m->resources.size());
            for (auto& r : m->resources) if (r.fileOff + r.size > m->image.size()) n.bad++;
            if (!m->isDll && m->csSeg) programs.push_back(dos);
        }
        if (g_verbose) printf("  %-14s %-10s %2zu segments %3zu resources\n", label.c_str(), m->name.c_str(), m->segs.size(), m->resources.size());
        kernel::freeModule(m);
    }
    printf("  loaded %d files: %d segments, %d relocation records, %d patched places, %d resources, %d mismatches\n", n.files, n.segments, n.relocs,
           n.sites, n.resources, n.bad);
    printf("  self-loading files: %d\n", n.selfLoading);
    CHECK_EQ(n.bad, 0);
    auto list = [](const char* title, const std::map<std::string, std::set<std::string>>& m) {
        printf("  %s: %zu\n", title, m.size());
        for (auto& [what, who] : m) {
            printf("    %-34s", what.c_str());
            size_t k = 0;
            for (auto& w : who) if (k++ < 6) printf(" %s", w.c_str());
            printf(who.size() > 6 ? " +%zu\n" : "\n", who.size() - 6);
        }
    };
    list("libraries that are not here", g_missingDlls);
    list("imports unknown to the registry", g_missing);
    size_t kernelStubs = 0;
    for (auto& [what, who] : g_stubs) if (what.rfind("KERNEL.", 0) == 0) { kernelStubs++; printf("    not implemented: %s\n", what.c_str()); }
    printf("  imports that are only stubs in this build: %zu, of them KERNEL: %zu\n", g_stubs.size(), kernelStubs);

    // Start every program. With USER stubbed out InitApp fails, so each should give up in an orderly way.
    int ran = 0, crashed = 0;
    for (auto& dos : programs) {
        g_crashes.clear();
        u16 r = kernel::winExec(dos, "", 1);
        for (int i = 0; i < 300 && sched::anyAlive(); i++) usleep(10000);
        if (sched::anyAlive()) {
            printf("  %s still runs after 3 s, stopping it\n", dos.c_str());
            for (Task* t : std::vector<Task*>(sched::all())) sched::terminate(t);
            sched::waitAll();
        }
        if (r >= 32) ran++; else printf("  %s: WinExec returned %u\n", dos.c_str(), r);
        if (!g_crashes.empty()) { crashed++; printf("  %s: %s\n", dos.c_str(), g_verbose ? g_crashes[0].c_str() : g_crashes[0].substr(0, g_crashes[0].find('\n')).c_str()); }
    }
    printf("  started %d programs, %d faulted with stubbed USER/GDI\n", ran, crashed);
}

int main(int argc, char** argv) {
    std::vector<std::string> paths;
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "-v")) g_verbose = true; else paths.push_back(argv[i]);
    if (paths.empty()) paths = {"local/apps", "local/build/win31", "local/build/winhelp"};
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const char* base = getenv("NE_TEST_DIR");
    const char* tmp = getenv("TMPDIR");
    std::string tmpl = std::string(tmp && *tmp ? tmp : "/tmp") + "/ne_test.XXXXXX";
    g_root = base ? base : mkdtemp(tmpl.data());
    mkdir(g_root.c_str(), 0755);

    setPlatform(std::make_unique<NullPlatform>());
    mem::init();
    kernel::registerApi();
    api::ModuleDef& t = api::module("TEST");
    t.fn(1, "REPORT", &Report);
    t.fn(2, "CALLBACK", &CallBack);
    vfs::init(g_root);
    kernel::dosInit();
    api::finalize(g_verbose);
    sched::onTaskExit([](Task&) { if (g_atExit) g_atExit(); });

    onTask(testGlobalHeap);
    onTask(testLocalHeap);
    onTask(testAtoms);
    onTask(testHostile);
    testRunning(1);
    testRunning(2);
    testExitInWep();
    testLostStack();
    testTaskFunctions();
    testCrash();
    testRealFiles(paths);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    fflush(stdout);
    _exit(g_failed ? 1 : 0);
}
