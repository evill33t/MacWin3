// Tests for the built-in helper libraries: KEYBOARD, SYSTEM, SOUND, COMM, TOOLHELP, LZEXPAND, VER, WIN87EM.
// Links mw_core, mw_kernel and the files under test; USER and the platform are replaced by the stand-ins at
// the end. Works on a private temporary directory, plays no sound and uses a pseudo terminal as COM1.
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <set>

#include "common/win16_consts.h"
#include "core/fpu.h"
#include "ext/ext.h"
#include "ext/lz.h"
#include "ext/toolhelp.h"
#include "kernel/dosfs.h"
#include "kernel/kernel_internal.h"
#include "user/user.h"

namespace user { void registerCommApi(api::ModuleDef& m); }

static int g_checks = 0, g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
#define EQ(a, b) do { g_checks++; long long x_ = (long long)(a), y_ = (long long)(b); if (x_ != y_) { g_failed++; \
    printf("FAILED line %d: %s = %lld (%llx), expected %lld (%llx)\n", __LINE__, #a, x_, x_, y_, y_); } } while (0)
#define EQS(a, b) do { g_checks++; std::string x_ = (a), y_ = (b); if (x_ != y_) { g_failed++; \
    printf("FAILED line %d: %s = \"%s\", expected \"%s\"\n", __LINE__, #a, x_.c_str(), y_.c_str()); } } while (0)

static std::string g_root;
static std::string host(const std::string& rel) { return g_root + "/" + rel; }
using Bytes = std::vector<u8>;
static void spit(const std::string& path, const Bytes& d) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { printf("cannot write %s\n", path.c_str()); return; }
    fwrite(d.data(), 1, d.size(), f);
    fclose(f);
}
static Bytes slurp(const std::string& path) {
    Bytes o;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        u8 b[4096];
        for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) o.insert(o.end(), b, b + n);
        fclose(f);
    }
    return o;
}
static Bytes bytes(std::string_view s) { return Bytes(s.begin(), s.end()); }

struct Guest {
    u16 sel = 0;
    explicit Guest(u8 flags = mem::kPresent | mem::kWritable) {
        u32 base = mem::linearAlloc(0x10000);
        sel = mem::allocSelectors(1);
        mem::setDescriptor(sel, base, 0xFFFF, flags);
    }
    FarPtr at(u16 off) const { return FarPtr(sel, off); }
    FarPtr str(u16 off, std::string_view s) const { mem::putStr(at(off), s, s.size() + 1); return at(off); }
    void code(u16 off, std::initializer_list<u8> b) const { std::copy(b.begin(), b.end(), mem::ptr(at(off), u32(b.size()))); }
};
using A = api::Args;
static u32 call(const char* mod, const char* fn, const A& a = {}) {
    FarPtr p = api::lookup(mod, fn);
    if (!p) { printf("FAILED: no export %s.%s\n", mod, fn); g_failed++; return 0; }
    return api::callFar(p, a);
}
static u16 call16(const char* mod, const char* fn, const A& a = {}) { return u16(call(mod, fn, a)); }

// ---- events posted to the "message loop" -----------------------------------------------------------
static std::mutex g_evMu;
static std::vector<InputEvent> g_events;
struct Posted { u16 hwnd, msg, wp; u32 lp; };
static std::vector<Posted> g_posted;
static void pump() {
    std::vector<InputEvent> l;
    { std::lock_guard<std::mutex> lk(g_evMu); l.swap(g_events); }
    for (InputEvent& e : l) if (e.call) e.call();
}
template <class F> static bool waitFor(F f, int ms = 2000) {
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        pump();
        if (f()) return true;
        if (std::chrono::steady_clock::now() > end) return false;
        sched::wait(std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
    }
}

static void testKeyboard(const Guest& g) {
    using namespace win16;
    call("KEYBOARD", "ANSITOOEM", A().p(g.str(0, "M\xFCller \xE9")).p(g.at(0x100)));
    EQS(mem::str(g.at(0x100)), "M\x81ller \x82");
    call("KEYBOARD", "OEMTOANSI", A().p(g.at(0x100)).p(g.at(0x100)));
    EQS(mem::str(g.at(0x100)), "M\xFCller \xE9");
    call("KEYBOARD", "ANSITOOEMBUFF", A().p(g.str(0, "\xE4\xF6x")).p(g.at(0x100)).w(2));
    EQ(mem::rd16(g.at(0x100)), 0x9484);
    EQ(call16("KEYBOARD", "VKKEYSCAN", A().w('a')), 0x0041);
    EQ(call16("KEYBOARD", "VKKEYSCAN", A().w('A')), 0x0141);
    EQ(call16("KEYBOARD", "VKKEYSCAN", A().w('!')), 0x0131);
    EQ(call16("KEYBOARD", "VKKEYSCAN", A().w('5')), 0x0035);
    EQ(call16("KEYBOARD", "VKKEYSCAN", A().w('+')), 0x01BB);
    EQ(call16("KEYBOARD", "VKKEYSCAN", A().w(13)), 0x000D);
    EQ(call16("KEYBOARD", "VKKEYSCAN", A().w(3)), 0x0243);
    EQ(call16("KEYBOARD", "VKKEYSCAN", A().w(0xE9)), 0xFFFF);
    EQ(call("KEYBOARD", "OEMKEYSCAN", A().w('A')), 0x0001001E);
    EQ(call16("KEYBOARD", "MAPVIRTUALKEY", A().w('A').w(0)), 0x1E);
    EQ(call16("KEYBOARD", "MAPVIRTUALKEY", A().w(0x1E).w(1)), 'A');
    EQ(call16("KEYBOARD", "MAPVIRTUALKEY", A().w('A').w(2)), 'A');
    EQ(call16("KEYBOARD", "MAPVIRTUALKEY", A().w(0xBE).w(2)), '.');
    EQ(call16("KEYBOARD", "MAPVIRTUALKEY", A().w(0x70).w(0)), 0x3B);
    EQ(call16("KEYBOARD", "GETKEYBOARDTYPE", A().w(0)), 4);
    EQ(call16("KEYBOARD", "GETKBCODEPAGE"), 437);
    auto name = [&](u32 lp) { call("KEYBOARD", "GETKEYNAMETEXT", A().d(lp).p(g.at(0x200)).w(32)); return mem::str(g.at(0x200)); };
    EQS(name(0x1E << 16), "A");
    EQS(name(0x3B << 16), "F1");
    EQS(name(0x1D << 16), "Ctrl");
    EQS(name(0x1D << 16 | 1 << 24), "Right Ctrl");
    EQS(name(0x48 << 16 | 1 << 24), "Up");
    EQS(name(0x48 << 16), "Num 8");
    u8* ks = mem::ptr(g.at(0x300), 256);
    std::memset(ks, 0, 256);
    auto ascii = [&](u16 vk, u16 scan) { mem::wr32(g.at(0x400), 0); return s16(call16("KEYBOARD", "TOASCII", A().w(vk).w(scan).p(g.at(0x300)).p(g.at(0x400)).w(0))); };
    EQ(ascii('Q', 0x10), 1); EQ(mem::rd16(g.at(0x400)), 'q');
    ks[0x14] = 1;
    EQ(ascii('Q', 0x10), 1); EQ(mem::rd16(g.at(0x400)), 'Q');
    EQ(ascii('1', 2), 1); EQ(mem::rd16(g.at(0x400)), '1');
    ks[0x14] = 0; ks[0x10] = 0x80;
    EQ(ascii('1', 2), 1); EQ(mem::rd16(g.at(0x400)), '!');
    ks[0x10] = 0; ks[0x11] = 0x80;
    EQ(ascii('C', 0x2E), 1); EQ(mem::rd16(g.at(0x400)), 3);
    EQ(ascii('5', 6), 0);
    ks[0x11] = 0;
    EQ(ascii('Q', 0x8010), 0);
    EQ(ascii(0x26, 0x48), 0);
    EQ(ascii(0x64, 0x4B), 1); EQ(mem::rd16(g.at(0x400)), '4');
}

static void testFpu(const Guest& g) {
    Fpu& f = *cpu().fpu;
    auto fp = [&](u16 bx, u32 dxax = 0) {
        Cpu& c = cpu();
        api::CallOpts o;
        o.bx = bx; o.ax = u16(dxax); o.dx = u16(dxax >> 16); o.setDS = false;
        (void)c;
        return api::callFar(api::lookup("WIN87EM", 1), {}, o);
    };
    EQ(u16(fp(0)), 0);
    EQ(fp(11), 1);
    fp(4, 0x1332);
    EQ(u16(fp(5)), 0x1372);                 // bit 6 always reads as 1
    f.push(2.75); f.push(-1.0);
    EQ(u16(fp(10)), 2);
    EQ(s32(fp(7)), -1);
    fp(6, 0x0F3F);                         // round toward zero
    CHECK(f.st().toDouble() == 2.0);
    EQ(s32(fp(7)), 2);
    f.push(1e12);
    EQ(fp(7), 0x80000000);
    fp(9);
    EQ(u16(fp(8)) & 0xFF, 0);
    // save, reset, restore
    f.push(3.5); f.push(7.0);
    EQ(call16("WIN87EM", "__WINEM87SAVE", A().p(g.at(0)).w(94)), 0);
    EQ(u16(fp(10)), 0);
    f.push(1.0);
    EQ(call16("WIN87EM", "__WINEM87RESTORE", A().p(g.at(0)).w(94)), 0);
    EQ(u16(fp(10)), 2);
    CHECK(f.st().toDouble() == 7.0 && f.st(1).toDouble() == 3.5);
    EQ(call16("SYSTEM", "GET80X87SAVESIZE"), 94);
    call("SYSTEM", "SAVE80X87STATE", A().p(g.at(0)));
    call("SYSTEM", "RESTORE80X87STATE", A().p(g.at(0)));
    CHECK(f.popDouble() == 7.0 && f.popDouble() == 3.5);
    EQ(call16("WIN87EM", "__WINEM87INFO", A().p(g.at(0x100)).w(12)), 0);
    EQ(mem::rd16(g.at(0x102)), 94);
    // Unmasked division by zero reaches the handler with code 83h in AL. Code segment aliases g at 4000h.
    u16 code = mem::allocSelectors(1);
    mem::setDescriptor(code, mem::desc(g.sel).base + 0x4000, 0x3FFF, mem::kPresent | mem::kCode);
    g.code(0x4000, {0x9B, 0xD9, 0xE8, 0x9B, 0xD9, 0xEE, 0x9B, 0xDE, 0xF9, 0x9B, 0xCB});       // fld1 fldz fdivp fwait retf
    g.code(0x4040, {0xBB, 0x00, 0x00, 0x8E, 0xDB, 0xA3, 0x00, 0x05, 0xCB});                   // mov bx,sel / mov ds,bx / mov [500h],ax / retf
    mem::wr16(g.at(0x4041), g.sel);
    fp(1);
    fp(4, 0x1332);
    fp(3, FarPtr(code, 0x40).v);
    mem::wr16(g.at(0x500), 0);
    api::callFar(FarPtr(code, 0), {});
    EQ(mem::rd16(g.at(0x500)) & 0xFF, 0x83);
    EQ(u16(fp(8)) & 0x3F, 0);
    fp(2);
    f.reset();
}

static void testSystem() {
    EQ(call("SYSTEM", "INQUIRESYSTEM", A().w(0).w(0)), 54925);
    EQ(call("SYSTEM", "INQUIRESYSTEM", A().w(1).w(2)), 0x00020003);
    static int hits = 0;
    static u16 seen = 0;
    FarPtr cb = api::addHostEntry([](Cpu& c) { hits++; seen = c.ax(); api::farReturn(c, 0); }, "timer callback");
    u16 t = call16("SYSTEM", "CREATESYSTEMTIMER", A().w(10).p(cb));
    CHECK(t != 0);
    CHECK(waitFor([] { return hits >= 3; }));
    EQ(seen, t);
    EQ(call16("SYSTEM", "KILLSYSTEMTIMER", A().w(t)), 0);
    CHECK(call16("SYSTEM", "KILLSYSTEMTIMER", A().w(t)) != 0);
    pump();
    int before = hits;
    CHECK(!waitFor([&] { return hits != before; }, 50));
    EQ(call16("MOUSE", "MOUSEGETINTVECT"), 0xFFFF);
}

static void testSound() {
    using namespace win16;
    EQ(call16("SOUND", "OPENSOUND"), 1);
    EQ(call16("SOUND", "SETVOICEACCENT", A().w(1).w(240).w(100).w(S_NORMAL).w(0)), 0);
    EQ(call16("SOUND", "SETVOICENOTE", A().w(1).w(85).w(4).w(0)), S_SERBDNT);
    for (int i = 0; i < 4; i++) EQ(call16("SOUND", "SETVOICENOTE", A().w(1).w(u16(34 + i)).w(32).w(0)), 0);   // 4 x 31 ms
    EQ(call16("SOUND", "COUNTVOICENOTES", A().w(1)), 4);
    u32 t0 = sched::ticks();
    EQ(call16("SOUND", "STARTSOUND"), 0);
    EQ(call16("SOUND", "WAITSOUNDSTATE", A().w(S_QUEUEEMPTY)), 0);
    u32 took = sched::ticks() - t0;
    CHECK(took >= 110 && took < 600);
    EQ(call16("SOUND", "COUNTVOICENOTES", A().w(1)), 0);
    int fit = 0;
    while (fit < 100 && call16("SOUND", "SETVOICENOTE", A().w(1).w(1).w(1).w(0)) == 0) fit++;
    EQ(fit, 32);
    EQ(call16("SOUND", "STARTSOUND"), 0);
    EQ(call16("SOUND", "STOPSOUND"), 0);
    EQ(call16("SOUND", "COUNTVOICENOTES", A().w(1)), 0);
    call("SOUND", "CLOSESOUND");
    EQ(call16("SOUND", "STARTSOUND"), S_SERDVNA);
}

// ---- LZEXPAND ------------------------------------------------------------------------------------
// Straightforward greedy compressor, enough to exercise literals and matches.
static Bytes compress(const Bytes& in, u8 missing) {
    Bytes out = bytes(std::string_view("SZDD\x88\xF0\x27\x33" "A", 9));
    out.push_back(missing);
    for (int i = 0; i < 4; i++) out.push_back(u8(in.size() >> (8 * i)));
    size_t i = 0;
    while (i < in.size()) {
        size_t flagAt = out.size();
        out.push_back(0);
        for (int b = 0; b < 8 && i < in.size(); b++) {
            size_t best = 0, from = 0;
            for (size_t s = i > 4000 ? i - 4000 : 0; s < i; s++) {
                size_t n = 0;
                while (n < 18 && i + n < in.size() && in[s + n] == in[i + n]) n++;
                if (n > best) { best = n; from = s; }
            }
            if (best >= 3) {
                u32 pos = u32(from + 4096 - 16) & 4095;
                out.push_back(u8(pos));
                out.push_back(u8((pos >> 4 & 0xF0) | (best - 3)));
                i += best;
            } else {
                out[flagAt] |= u8(1 << b);
                out.push_back(in[i++]);
            }
        }
    }
    return out;
}
static void testLz(const Guest& g) {
    using namespace win16;
    std::string text;
    for (int i = 0; i < 900; i++) text += "line " + std::to_string(i * 7919 % 1000) + " of the test\r\n";
    Bytes plain = bytes(text), packed = compress(plain, 'T'), back;
    CHECK(packed.size() < plain.size() / 2);
    CHECK(lz::expand(packed, back) && back == plain);
    Bytes cut(packed.begin(), packed.begin() + 500);
    CHECK(!lz::expand(cut, back));
    spit(host("d/readme.tx_"), packed);
    spit(host("d/plain.dat"), plain);
    FarPtr of = g.at(0x100);
    s16 h = s16(call16("LZEXPAND", "LZOPENFILE", A().p(g.str(0, "D:\\README.TXT")).p(of).w(OF_READ)));     // finds README.TX_
    CHECK(h >= 0x400);
    EQ(call16("LZEXPAND", "LZREAD", A().w(u16(h)).p(g.at(0x300)).w(10)), 10);
    EQS(mem::str(g.at(0x300), 10), text.substr(0, 10));
    EQ(call("LZEXPAND", "LZSEEK", A().w(u16(h)).d(u32(-6)).w(2)), plain.size() - 6);
    EQ(call16("LZEXPAND", "LZREAD", A().w(u16(h)).p(g.at(0x300)).w(100)), 6);
    EQS(mem::str(g.at(0x300), 6), text.substr(text.size() - 6));
    s16 out = s16(call16("KERNEL", "_LCREAT", A().p(g.str(0, "D:\\OUT.TXT")).w(0)));
    EQ(call("LZEXPAND", "LZCOPY", A().w(u16(h)).w(u16(out))), plain.size());
    call("LZEXPAND", "LZCLOSE", A().w(u16(h)));
    call("LZEXPAND", "LZCLOSE", A().w(u16(out)));
    CHECK(slurp(host("d/out.txt")) == plain || slurp(host("d/OUT.TXT")) == plain);
    CHECK(!dos::handleOk(out));
    h = s16(call16("LZEXPAND", "LZOPENFILE", A().p(g.str(0, "D:\\PLAIN.DAT")).p(of).w(OF_READ)));
    CHECK(h >= 5 && h < 0x400);
    EQ(call16("LZEXPAND", "LZREAD", A().w(u16(h)).p(g.at(0x300)).w(4)), 4);
    call("LZEXPAND", "LZCLOSE", A().w(u16(h)));
    EQ(call16("LZEXPAND", "GETEXPANDEDNAME", A().p(g.str(0, "D:\\README.TX_")).p(g.at(0x300))), 1);
    EQS(mem::str(g.at(0x300)), "D:\\README.TXT");
    EQ(call16("LZEXPAND", "LZREAD", A().w(0x40F).p(g.at(0x300)).w(4)), LZERROR_BADINHANDLE);
}

// ---- VER -----------------------------------------------------------------------------------------
static void put16(Bytes& b, u16 v) { b.push_back(u8(v)); b.push_back(u8(v >> 8)); }
static void put32(Bytes& b, u32 v) { put16(b, u16(v)); put16(b, u16(v >> 16)); }
static void pad(Bytes& b, size_t to) { while (b.size() % to) b.push_back(0); }
static Bytes node(const std::string& key, const Bytes& value, const std::vector<Bytes>& kids = {}) {
    Bytes b;
    put16(b, 0);
    put16(b, u16(value.size()));
    b.insert(b.end(), key.begin(), key.end());
    b.push_back(0);
    pad(b, 4);
    b.insert(b.end(), value.begin(), value.end());
    for (const Bytes& k : kids) { pad(b, 4); b.insert(b.end(), k.begin(), k.end()); }
    b[0] = u8(b.size()); b[1] = u8(b.size() >> 8);
    return b;
}
static Bytes sz(const std::string& s) { Bytes b(s.begin(), s.end()); b.push_back(0); return b; }
// A 16-bit executable that has nothing but a version resource.
static Bytes dllWithVersion(u32 ms, u32 ls, u16 lang) {
    Bytes fixed;
    for (u32 v : {0xFEEF04BDu, 0x10000u, ms, ls, ms, ls, 0x3Fu, 0u, 0x10001u, 2u, 0u, 0u, 0u}) put32(fixed, v);
    Bytes tr;
    put16(tr, lang); put16(tr, 0x04E4);
    Bytes ver = node("VS_VERSION_INFO", fixed, {
        node("StringFileInfo", {}, {node("040904E4", {}, {node("CompanyName", sz("Acme")), node("FileVersion", sz("1.2.3"))})}),
        node("VarFileInfo", {}, {node("Translation", tr)})});
    Bytes f(0x40, 0);
    f[0] = 'M'; f[1] = 'Z'; f[0x3C] = 0x40;
    Bytes ne(0x40, 0);
    ne[0] = 'N'; ne[1] = 'E';
    Bytes res;
    put16(res, 4);                                    // 16 byte units
    put16(res, 0x8010); put16(res, 1); put32(res, 0);
    put16(res, 0x10); put16(res, u16((ver.size() + 15) / 16)); put16(res, 0x30); put16(res, 0x8001); put32(res, 0);
    put16(res, 0);
    ne[0x24] = 0x40; ne[0x26] = u8(0x40 + res.size());
    f.insert(f.end(), ne.begin(), ne.end());
    f.insert(f.end(), res.begin(), res.end());
    f.resize(0x100, 0);
    f.insert(f.end(), ver.begin(), ver.end());
    pad(f, 16);
    return f;
}
static void testVer(const Guest& g) {
    using namespace win16;
    spit(host("d/tool.dll"), dllWithVersion(0x00010002, 0x00030004, 0x0407));
    FarPtr name = g.str(0, "D:\\TOOL.DLL"), block = g.at(0x1000), ptr = g.at(0x40), len = g.at(0x44);
    auto query = [&](const char* sub) { return call16("VER", "VERQUERYVALUE", A().p(block).p(g.str(0x200, sub)).p(ptr).p(len)); };
    u32 size = call("VER", "GETFILEVERSIONINFOSIZE", A().p(name).p(g.at(0x48)));
    CHECK(size > 150 && size < 400 && mem::rd32(g.at(0x48)) == 0x100);
    EQ(call16("VER", "GETFILEVERSIONINFO", A().p(name).d(0).d(size).p(block)), 1);
    EQ(query("\\"), 1);
    EQ(mem::rd16(len), 52);
    EQ(mem::rd32(mem::rdFar(ptr) + 8), 0x00010002);
    EQ(query("\\VarFileInfo\\Translation"), 1);
    EQ(mem::rd32(mem::rdFar(ptr)), 0x04E40407);
    EQ(query("\\StringFileInfo\\040904e4\\fileversion"), 1);
    EQS(mem::str(mem::rdFar(ptr)), "1.2.3");
    EQ(mem::rd16(len), 6);
    EQ(query("\\StringFileInfo\\040904E4\\Nope"), 0);
    // built-in module without a file
    name = g.str(0, "SHELL.DLL");
    size = call("VER", "GETFILEVERSIONINFOSIZE", A().p(name).p(g.at(0x48)));
    CHECK(size > 200);
    EQ(call16("VER", "GETFILEVERSIONINFO", A().p(name).d(0).d(size).p(block)), 1);
    EQ(query("\\"), 1);
    EQ(mem::rd32(mem::rdFar(ptr) + 8), 0x0003000A);
    EQ(query("\\StringFileInfo\\040904E4\\OriginalFilename"), 1);
    EQS(mem::str(mem::rdFar(ptr)), "SHELL.DLL");
    EQ(query("\\VarFileInfo\\Translation"), 1);
    EQ(mem::rd32(mem::rdFar(ptr)), 0x04E40409);
    EQ(call("VER", "GETFILEVERSIONINFOSIZE", A().p(g.str(0, "NOSUCH.DLL")).p(g.at(0x48))), 0);
    call("VER", "VERLANGUAGENAME", A().w(0x0407).p(g.at(0x300)).w(40));
    EQS(mem::str(g.at(0x300)), "German");
    // resource access
    size = call("VER", "GETFILERESOURCESIZE", A().p(g.str(0, "D:\\TOOL.DLL")).p(FarPtr(0, 16)).p(FarPtr(0, 1)).p(g.at(0x48)));
    CHECK(size && size % 16 == 0 && mem::rd32(g.at(0x48)) == 0x100);
    EQ(call16("VER", "GETFILERESOURCE", A().p(g.at(0)).p(FarPtr(0, 16)).p(FarPtr(0, 1)).d(0x100).d(size).p(block)), 1);
    CHECK(mem::rd16(block) <= size);
    // installation: copy, refuse an older version, force it
    mkdir(host("d/src").c_str(), 0755);
    mkdir(host("d/app").c_str(), 0755);
    spit(host("d/src/tool.dl_"), compress(dllWithVersion(0x00020000, 0, 0x0409), 'L'));
    auto install = [&](u16 flags) {
        mem::wr16(g.at(0x780), 100);
        return call("VER", "VERINSTALLFILE", A().w(flags).p(g.str(0x600, "TOOL.DL_")).p(g.str(0x640, "TOOL.DLL")).p(g.str(0x680, "D:\\SRC"))
                                                 .p(g.str(0x6C0, "D:\\APP")).p(g.str(0x700, "")).p(g.at(0x740)).p(g.at(0x780)));
    };
    mem::wr8(g.at(0x740), 0);
    EQ(install(0), 0);
    Bytes v2 = dllWithVersion(0x00020000, 0, 0x0409);
    CHECK(slurp(host("d/app/TOOL.DLL")) == v2 || slurp(host("d/app/tool.dll")) == v2);
    spit(host("d/src/tool.dl_"), compress(dllWithVersion(0x00010000, 0, 0x0409), 'L'));
    u32 r = install(0);
    CHECK((r & VIF_SRCOLD) && (r & VIF_MISMATCH) && (r & VIF_TEMPFILE));
    std::string tmp = mem::str(g.at(0x740));
    CHECK(!tmp.empty() && dos::exists("D:\\APP\\" + tmp));
    EQ(install(VIFF_FORCEINSTALL), 0);
    CHECK(!dos::exists("D:\\APP\\" + tmp));
    mem::wr16(g.at(0x780), 80); mem::wr16(g.at(0x784), 80);
    EQ(call16("VER", "VERFINDFILE", A().w(0).p(g.str(0x600, "TOOL.DLL")).p(FarPtr()).p(g.str(0x680, "D:\\APP")).p(g.at(0x800)).p(g.at(0x780)).p(g.at(0x900)).p(g.at(0x784))), 0);
    EQS(mem::str(g.at(0x800)), "D:\\APP");
    EQS(mem::str(g.at(0x900)), "D:\\APP");
}

// ---- TOOLHELP ------------------------------------------------------------------------------------
static void testToolhelp(const Guest& g) {
    using namespace win16;
    FarPtr e = g.at(0x100);
    std::memset(mem::ptr(e, 300), 0, 300);
    mem::wr32(e, 275);
    EQ(call16("TOOLHELP", "MODULEFIRST", A().p(e)), 0);              // wrong structure size
    mem::wr32(e, 276);
    std::set<std::string> names;
    for (u16 ok = call16("TOOLHELP", "MODULEFIRST", A().p(e)); ok; ok = call16("TOOLHELP", "MODULENEXT", A().p(e))) names.insert(mem::str(e + 4));
    CHECK(names.count("KERNEL") && names.count("TOOLHELP") && names.count("KEYBOARD"));
    u16 hKernel = call16("TOOLHELP", "MODULEFINDNAME", A().p(e).p(g.str(0, "kernel")));
    CHECK(hKernel && mem::rd16(e + 14) == hKernel);
    EQ(call16("TOOLHELP", "MODULEFINDHANDLE", A().p(e).w(hKernel)), hKernel);
    // global heap
    u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 5000);
    FarPtr p = kernel::globalLock(h);
    FarPtr ge = g.at(0x300);
    mem::wr32(ge, 36);
    int blocks = 0;
    bool found = false, freeSeen = false;
    u32 last = 0;
    bool ordered = true;
    for (u16 ok = call16("TOOLHELP", "GLOBALFIRST", A().p(ge).w(GLOBAL_ALL)); ok && blocks < 20000; ok = call16("TOOLHELP", "GLOBALNEXT", A().p(ge).w(GLOBAL_ALL))) {
        blocks++;
        if (mem::rd16(ge + 24) == GT_FREE) { freeSeen = true; continue; }
        ordered &= mem::rd32(ge + 4) >= last;
        last = mem::rd32(ge + 4);
        if (mem::rd16(ge + 12) == h) found = mem::rd32(ge + 8) >= 5000 && mem::rd16(ge + 14) == 1;
    }
    CHECK(found && freeSeen && ordered);
    mem::wr32(g.at(0x340), 10);
    EQ(call16("TOOLHELP", "GLOBALINFO", A().p(g.at(0x340))), 1);
    EQ(mem::rd16(g.at(0x344)), blocks);
    EQ(call16("TOOLHELP", "GLOBALENTRYHANDLE", A().p(ge).w(h)), 1);
    EQ(call16("TOOLHELP", "GLOBALHANDLETOSEL", A().w(h)), p.sel());
    // local heap in that block
    CHECK(kernel::localInit(p.sel(), 0x20, 0));
    u16 fix = kernel::localAlloc(p.sel(), LMEM_FIXED, 40), mov = kernel::localAlloc(p.sel(), LMEM_MOVEABLE, 60);
    kernel::localLock(p.sel(), mov);
    FarPtr le = g.at(0x380);
    mem::wr32(le, 22);
    bool sawFix = false, sawMov = false, sawFree = false;
    int items = 0;
    for (u16 ok = call16("TOOLHELP", "LOCALFIRST", A().p(le).w(h)); ok && items < 1000; ok = call16("TOOLHELP", "LOCALNEXT", A().p(le))) {
        items++;
        u16 lh = mem::rd16(le + 4), fl = mem::rd16(le + 10), sz = mem::rd16(le + 8);
        if (lh == fix && fl == LF_FIXED) sawFix = sz >= 40;
        if (lh == mov && fl == LF_MOVEABLE) sawMov = sz >= 60 && mem::rd16(le + 12) == 1;
        sawFree |= fl == LF_FREE;
    }
    CHECK(sawFix && sawMov && sawFree);
    kernel::globalUnlock(h);
    kernel::globalFree(h);
    // tasks and stacks
    Task* t = sched::cur();
    FarPtr te = g.at(0x400);
    mem::wr32(te, 40);
    EQ(call16("TOOLHELP", "TASKFINDHANDLE", A().p(te).w(t->h)), 1);
    EQ(mem::rd16(te + 4), t->h);
    EQ(call16("TOOLHELP", "TASKFIRST", A().p(te)), 1);
    u16 code = mem::allocSelectors(1);
    mem::setDescriptor(code, mem::desc(g.sel).base + 0x4000, 0x3FFF, mem::kPresent | mem::kCode);
    FarPtr st = g.at(0x440);
    mem::wr32(st, 20);
    mem::wr16(g.at(0x5000), 0x5011); mem::wr16(g.at(0x5002), 0x0123); mem::wr16(g.at(0x5004), code);        // far frame
    mem::wr16(g.at(0x5010), 0x5020); mem::wr16(g.at(0x5012), 0x0456);                                          // near frame
    mem::wr16(g.at(0x5020), 0);
    EQ(call16("TOOLHELP", "STACKTRACECSIPFIRST", A().p(st).w(g.sel).w(code).w(0x10).w(0x5000)), 1);
    EQ(call16("TOOLHELP", "STACKTRACENEXT", A().p(st)), 1);
    EQ(mem::rd16(st + 12), 0x0123); EQ(mem::rd16(st + 18), FRAME_FAR);
    EQ(call16("TOOLHELP", "STACKTRACENEXT", A().p(st)), 1);
    EQ(mem::rd16(st + 12), 0x0456); EQ(mem::rd16(st + 18), FRAME_NEAR);
    EQ(call16("TOOLHELP", "STACKTRACENEXT", A().p(st)), 0);
    // memory access through a read-only selector
    g.str(0x500, "HELLO");
    EQ(call("TOOLHELP", "MEMORYWRITE", A().w(code).d(0x3FFE).p(g.at(0x500)).d(5)), 2);
    EQ(call("TOOLHELP", "MEMORYREAD", A().w(code).d(0x3FFE).p(g.at(0x510)).d(2)), 2);
    EQ(mem::rd16(g.at(0x510)), 0x4548);
    mem::wr32(g.at(0x520), 42);
    EQ(call16("TOOLHELP", "MEMMANINFO", A().p(g.at(0x520))), 1);
    CHECK(mem::rd32(g.at(0x524)) > 1000000 && mem::rd16(g.at(0x548)) == 4096);
    mem::wr32(g.at(0x560), 12);
    EQ(call16("TOOLHELP", "TIMERCOUNT", A().p(g.at(0x560))), 1);
    EQ(call16("TOOLHELP", "SYSTEMHEAPINFO", A().p(g.at(0x560))), 1);
    // notifications
    static u32 seen = 0;
    FarPtr cb = api::addHostEntry([](Cpu& c) { seen = make32(api::stackArg<u16>(c, 0), api::stackArg<u16>(c, 4)); c.ax(1); api::farReturn(c, 6); }, "notify");
    EQ(call16("TOOLHELP", "NOTIFYREGISTER", A().w(0).p(cb).w(0)), 1);
    EQ(call16("TOOLHELP", "NOTIFYREGISTER", A().w(0).p(cb).w(0)), 0);
    CHECK(toolhelp::notify(NFY_DELMODULE, 0x1234));
    EQ(seen, make32(0x1234, NFY_DELMODULE));
    EQ(call16("TOOLHELP", "NOTIFYUNREGISTER", A().w(0)), 1);
    CHECK(!toolhelp::notify(NFY_DELMODULE, 1));
    // A handler that sees a division by zero and skips the instruction:
    //   push bp / mov bp,sp / mov ax,[bp+8] / mov cs-alias... / add word [bp+0Ch],2 / pop bp / add sp,0Ah / iret
    g.code(0x4100, {0x55, 0x89, 0xE5, 0x1E, 0x50, 0x53, 0xBB, 0, 0, 0x8E, 0xDB, 0x8B, 0x46, 0x08, 0xA3, 0x00, 0x06, 0x5B, 0x58, 0x1F,
                    0x83, 0x46, 0x0C, 0x02, 0x5D, 0x83, 0xC4, 0x0A, 0xCF});
    mem::wr16(g.at(0x4107), g.sel);
    g.code(0x4140, {0x31, 0xC9, 0x31, 0xD2, 0xF7, 0xF1, 0xB8, 0x07, 0x00, 0xCB});              // div by zero, mov ax,7, retf
    mem::wr16(g.at(0x600), 0xFFFF);
    EQ(call16("TOOLHELP", "INTERRUPTREGISTER", A().w(0).p(FarPtr(code, 0x100))), 1);
    EQ(u16(api::callFar(FarPtr(code, 0x140), {})), 7);
    EQ(mem::rd16(g.at(0x600)), INT_DIV0);
    g.code(0x4160, {0xCC, 0x90, 0x90, 0xB8, 0x09, 0x00, 0xCB});                                  // int 3
    EQ(u16(api::callFar(FarPtr(code, 0x160), {})), 9);
    EQ(mem::rd16(g.at(0x600)), INT_3);
    EQ(call16("TOOLHELP", "INTERRUPTUNREGISTER", A().w(0)), 1);
    // A handler that declines (RETF): the fault takes its normal course.
    g.code(0x4180, {0xCB});
    EQ(call16("TOOLHELP", "INTERRUPTREGISTER", A().w(0).p(FarPtr(code, 0x180))), 1);
    bool faulted = false;
    u16 sp = cpu().sp();
    try { api::callFar(FarPtr(code, 0x140), {}); } catch (GuestFault& f) { faulted = f.kind == GuestFault::DivideByZero; }
    CHECK(faulted);
    cpu().sp(sp);
    cpu().loadSeg(S_DS, g.sel);
    call16("TOOLHELP", "INTERRUPTUNREGISTER", A().w(0));
}

// ---- COMM ----------------------------------------------------------------------------------------
static void testComm(const Guest& g) {
    using namespace win16;
    FarPtr dcb = g.at(0x100), stat = g.at(0x140), buf = g.at(0x200);
    EQ(call16("USER", "BUILDCOMMDCB", A().p(g.str(0, "COM1:9600,n,8,1")).p(dcb)), 0);
    EQ(mem::rd16(dcb + 1), 9600);
    CHECK(mem::rd8(dcb) == 0 && mem::rd8(dcb + 3) == 8 && mem::rd8(dcb + 4) == NOPARITY && mem::rd8(dcb + 5) == ONESTOPBIT);
    EQ(call16("USER", "BUILDCOMMDCB", A().p(g.str(0, "com2: baud=24 parity=e data=7 stop=2")).p(dcb)), 0);
    CHECK(mem::rd8(dcb) == 1 && mem::rd16(dcb + 1) == 2400 && mem::rd8(dcb + 3) == 7 && mem::rd8(dcb + 4) == EVENPARITY && mem::rd8(dcb + 5) == TWOSTOPBITS);
    EQ(call16("USER", "BUILDCOMMDCB", A().p(g.str(0, "COM1:abc,n,8,1")).p(dcb)), 0xFFFF);
    EQ(call16("USER", "BUILDCOMMDCB", A().p(g.str(0, "FOO:9600")).p(dcb)), 0xFFFF);
    EQ(call16("USER", "OPENCOMM", A().p(g.str(0, "COM2")).w(256).w(256)), IE_HARDWARE);
    EQ(call16("USER", "OPENCOMM", A().p(g.str(0, "XYZ")).w(256).w(256)), IE_BADID);
    EQ(call("USER", "ESCAPECOMMFUNCTION", A().w(0).w(GETMAXCOM)), 3);

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    fcntl(master, F_SETFL, O_NONBLOCK);
    kernel::writeProfileString("Ports", "COM1", ptsname(master), "MACWIN3.INI");
    u16 id = call16("USER", "OPENCOMM", A().p(g.str(0, "COM1")).w(64).w(64));
    EQ(id, 0);
    if (id) return;
    EQ(call16("USER", "OPENCOMM", A().p(g.str(0, "COM1")).w(64).w(64)), IE_OPEN);
    EQ(call16("USER", "BUILDCOMMDCB", A().p(g.str(0, "COM1:19200,n,8,1")).p(dcb)), 0);
    EQ(call16("USER", "SETCOMMSTATE", A().p(dcb)), 0);
    mem::wr16(dcb + 1, 0);
    EQ(call16("USER", "GETCOMMSTATE", A().w(id).p(dcb)), 0);
    EQ(mem::rd16(dcb + 1), 19200);
    FarPtr ev(call("USER", "SETCOMMEVENTMASK", A().w(id).w(EV_RXCHAR | EV_TXEMPTY)));
    CHECK(ev.sel() && mem::valid(ev, 36));
    EQ(call16("USER", "ENABLECOMMNOTIFICATION", A().w(id).w(0x1234).w(10).w(0xFFFF)), 1);
    CHECK(write(master, "ab\xFF" "cd", 5) == 5);
    auto inQueue = [&] { call("USER", "GETCOMMERROR", A().w(id).p(stat)); return mem::rd16(stat + 1); };
    CHECK(waitFor([&] { return inQueue() == 5; }));
    CHECK(mem::rd16(ev) & EV_RXCHAR);
    CHECK(call16("USER", "GETCOMMEVENTMASK", A().w(id).w(EV_RXCHAR)) & EV_RXCHAR);
    CHECK(!(mem::rd16(ev) & EV_RXCHAR));
    EQ(call16("USER", "UNGETCOMMCHAR", A().w(id).w('!')), 0);
    EQ(call16("USER", "READCOMM", A().w(id).p(buf).w(50)), 6);
    CHECK(std::memcmp(mem::ptr(buf, 6), "!ab\xFF" "cd", 6) == 0);
    CHECK(waitFor([] { return std::any_of(g_posted.begin(), g_posted.end(), [](const Posted& p) { return p.msg == 0x44 && p.lp == CN_EVENT; }); }));
    g_posted.clear();
    CHECK(write(master, "0123456789ABC", 13) == 13);
    CHECK(waitFor([] { return std::any_of(g_posted.begin(), g_posted.end(), [](const Posted& p) { return p.hwnd == 0x1234 && p.lp == CN_RECEIVE; }); }));
    EQ(call16("USER", "FLUSHCOMM", A().w(id).w(1)), 0);
    EQ(inQueue(), 0);
    std::string big(100, 'x');
    CHECK(write(master, big.data(), 100) == 100);                    // more than the queue holds, no flow control
    CHECK(waitFor([&] { return inQueue() == 64; }));
    waitFor([] { return false; }, 100);
    call("USER", "FLUSHCOMM", A().w(id).w(1));
    // sending
    g.str(0x300, "ATDT 5551234\r");
    EQ(call16("USER", "WRITECOMM", A().w(id).p(g.at(0x300)).w(13)), 13);
    std::string got;
    CHECK(waitFor([&] { char b[64]; ssize_t n = read(master, b, sizeof b); if (n > 0) got.append(b, size_t(n)); return got.size() >= 13; }));
    EQS(got, "ATDT 5551234\r");
    EQ(call16("COMM", "SNDCOM", A().w(id).w('Z')), 0);
    CHECK(waitFor([&] { char b[64]; ssize_t n = read(master, b, sizeof b); return n == 1 && b[0] == 'Z'; }));
    EQ(call16("USER", "WRITECOMM", A().w(id).p(g.str(0x300, big)).w(100)), u16(-64));      // queue of 64
    EQ(call16("USER", "GETCOMMERROR", A().w(id).p(FarPtr())), CE_TXFULL);
    EQ(call16("USER", "CLOSECOMM", A().w(id)), 0);
    EQ(call16("USER", "CLOSECOMM", A().w(id)), IE_NOPEN);
    close(master);
}

struct NoPlatform : Platform {
    const char* name() const override { return "none"; }
    void screenSize(int& w, int& h) override { w = 1024; h = 768; }
    Rect workArea() override { return {0, 0, 1024, 768}; }
    int scale() override { return 1; }
    int captionHeight() override { return 20; }
    HostWin createWindow(const HostWindowDesc&, std::shared_ptr<Surface>) override { return 0; }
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

int main() {
    const char* base = getenv("EXT_TEST_DIR");
    std::string t = std::string(base ? base : "/tmp") + "/macwin3-ext-test-XXXXXX";
    if (!mkdtemp(t.data())) { perror("mkdtemp"); return 2; }
    char real[PATH_MAX];
    g_root = realpath(t.c_str(), real) ? real : t;
    mkdir(host("d").c_str(), 0755);
    setenv("HOME", g_root.c_str(), 1);
    setenv("MACWIN3_NOSOUND", "1", 1);
    mem::init();
    kernel::dosInit();
    vfs::init(host("c"));
    vfs::mount('D', host("d"));
    setPlatform(std::make_unique<NoPlatform>());
    kernel::registerApi();
    ext::registerKeyboard();
    ext::registerSystem();
    ext::registerSound();
    ext::registerComm();
    ext::registerToolhelp();
    ext::registerLzexpand();
    ext::registerVer();
    ext::registerWin87em();
    user::registerCommApi(api::module("USER"));
    api::module("SHELL");
    api::finalize(getenv("VERBOSE") != nullptr);
    static bool done = false;                              // an exception of the host ends the task, not the program
    sched::create([](Task& task) {
        Guest stack, tdb;
        task.h = tdb.sel;
        task.cpu.loadSeg(S_SS, stack.sel);
        task.cpu.sp(0xFFF0);
        struct Test { const char* name; void (*fn)(const Guest&); };
        static const Test kTests[] = {{"keyboard", testKeyboard}, {"fpu", testFpu}, {"system", [](const Guest&) { testSystem(); }},
                                      {"sound", [](const Guest&) { testSound(); }}, {"lz", testLz}, {"ver", testVer},
                                      {"toolhelp", testToolhelp}, {"comm", testComm}};
        for (const Test& x : kTests) {
            int before = g_failed;
            Guest g;
            try { x.fn(g); }
            catch (GuestFault& f) { printf("FAILED: guest fault %04x:%04x %s\n", f.sel, f.off, f.what.c_str()); g_failed++; }
            printf("%-9s %s\n", x.name, g_failed == before ? "ok" : "FAILED");
        }
        done = true;
    });
    sched::waitAll();
    if (!done) { printf("FAILED: the tests ended early\n"); g_failed++; }
    printf("%d checks, %d failed\n", g_checks, g_failed);
    std::string cmd = "/bin/rm -rf '" + g_root + "'";
    if (system(cmd.c_str())) {}
    return g_failed != 0;
}

// ---- stand-ins -----------------------------------------------------------------------------------
void hostevents::post(InputEvent e) { std::lock_guard<std::mutex> lk(g_evMu); g_events.push_back(std::move(e)); sched::wakeAll(); }
namespace user {
Wnd* desktop() { static Wnd w; return &w; }
bool postMsg(HWND16 h, u16 msg, u16 wp, u32 lp) { g_posted.push_back({h, msg, wp, lp}); return true; }
void forEachClass(const std::function<void(WndClass&)>&) {}
Wnd* wnd(HWND16) { return nullptr; }
}
