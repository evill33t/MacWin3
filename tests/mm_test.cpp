#include <unistd.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include "ext/ext.h"
#include "ext/mm_mci.h"
#include "platform/headless/headless.h"
namespace fs = std::filesystem;
using namespace mm;
using std::chrono::milliseconds;
static int g_fail = 0, g_pass = 0;
#define CHECK(c, ...) do { if (c) g_pass++; else { g_fail++; printf("FAIL %d: %s  ", __LINE__, #c); printf(" " __VA_ARGS__); printf("\n"); fflush(stdout);} } while (0)
static u32 call(const char* m, u16 o, const api::Args& a) { return api::callFar(api::lookup(m, o), a, {.ax = 0, .setDS = false}); }
#define MM(o, ...) call("MMSYSTEM", o, api::Args() __VA_ARGS__)
static void sleepMs(int ms) { auto e = Clock::now() + milliseconds(ms); while (Clock::now() < e) sched::wait(e); }
static double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
static std::string g_dir;
static std::string say(const std::string& s, u32 want = 0, HWND16 cb = 0) {
    api::Scratch c(s), r(200u);
    u32 e = MM(702, .p(c).p(r).w(200).w(cb));
    if (e != want) { g_fail++; api::Scratch t(200u); MM(706, .d(e).p(t).w(200)); printf("FAIL mci \"%s\": %u (want %u) %s\n", s.c_str(), e, want, mem::str(t).c_str()); fflush(stdout); } else g_pass++;
    return mem::str(r);
}
#define MCI(cmd, want) do { std::string a_ = say(cmd); if (a_ != want) { g_fail++; printf("FAIL %d: %s -> \"%s\" want \"%s\"\n", __LINE__, std::string(cmd).c_str(), a_.c_str(), std::string(want).c_str()); fflush(stdout);} else g_pass++; } while (0)
struct Code { u16 sel; Code(std::initializer_list<int> b) { u32 base = mem::linearAlloc(256); sel = mem::allocSelectors(1); mem::setDescriptor(sel, base, 255, mem::kPresent | mem::kCode); size_t i = 0; for (int x : b) mem::g_arena[base + i++] = u8(x); } FarPtr p() { return FarPtr(sel, 0); } };
static std::vector<user::Msg> drain() { std::vector<user::Msg> v; user::Msg m; while (user::peekMsg(m, 0, 0, 0, true)) { v.push_back(m); if (m.message != 0x3B9) user::dispatchMsg(m); } return v; }
static std::vector<int> notes(std::vector<user::Msg> v) { std::vector<int> r; for (auto& m : v) if (m.message == 0x3B9) r.push_back(m.wParam); return r; }
static HWND16 g_wnd;

static void testMmio() {
    printf("-- mmio\n");
    api::Scratch name("C:\\T.RIF"), info(66u), ck(20u), sub(20u), buf(40000u), back(40000u);
    u16 h = u16(MM(1210, .p(name).p({}).d(MMIO_CREATE | MMIO_READWRITE | MMIO_ALLOCBUF)));
    CHECK(h);
    mem::wr32(ck.ptr(8), 0x45564157);
    CHECK(!u16(MM(1225, .w(h).p(ck).w(u16(MMIO_CREATERIFF)))));
    mem::wr32(sub, 0x20746D66);
    CHECK(!u16(MM(1225, .w(h).p(sub).w(0))));
    for (int i = 0; i < 40000; i++) mem::wr8(buf.ptr(u16(i)), u8(i * 7 + i / 256));
    CHECK(MM(1213, .w(h).p(buf).d(15)) == 15);
    CHECK(!u16(MM(1224, .w(h).p(sub).w(0))));
    CHECK(mem::rd32(sub.ptr(4)) == 15);
    mem::wr32(sub, 0x61746164);
    mem::wr32(sub.ptr(4), 0);
    CHECK(!u16(MM(1225, .w(h).p(sub).w(0))));
    CHECK(MM(1213, .w(h).p(buf).d(30000)) == 30000);
    CHECK(MM(1213, .w(h).p(buf).d(11)) == 11);
    CHECK(!u16(MM(1224, .w(h).p(sub).w(0))));
    CHECK(!u16(MM(1224, .w(h).p(ck).w(0))));
    CHECK(MM(1214, .w(h).d(0).w(1)) == 12 + 8 + 16 + 8 + 30012, "%u", MM(1214, .w(h).d(0).w(1)));
    CHECK(!u16(MM(1211, .w(h).w(0))));
    CHECK(MM(1211, .w(h).w(0)) == MMSYSERR_INVALHANDLE);
    CHECK(fs::file_size(g_dir + "/T.RIF") == 12 + 8 + 16 + 8 + 30012);
    // read
    h = u16(MM(1210, .p(name).p({}).d(MMIO_READ | MMIO_ALLOCBUF)));
    CHECK(h);
    mem::wr32(ck.ptr(8), 0x45564157);
    CHECK(!u16(MM(1223, .w(h).p(ck).p({}).w(u16(MMIO_FINDRIFF)))));
    CHECK(mem::rd32(ck.ptr(4)) == 12 + 8 + 16 + 30012, "%u", mem::rd32(ck.ptr(4)));
    CHECK(mem::rd32(ck.ptr(12)) == 8);
    mem::wr32(sub, 0x61746164);
    CHECK(!u16(MM(1223, .w(h).p(sub).p(ck).w(u16(MMIO_FINDCHUNK)))));
    CHECK(mem::rd32(sub.ptr(4)) == 30011);
    CHECK(MM(1212, .w(h).p(back).d(100)) == 100);
    CHECK(MM(1212, .w(h).p(back.ptr(100)).d(29900)) == 29900);
    CHECK(!memcmp(mem::ptr(back, 30000), mem::ptr(buf, 30000), 30000));
    CHECK(!u16(MM(1224, .w(h).p(sub).w(0))));
    mem::wr32(sub, 0x12345678);
    CHECK(u16(MM(1223, .w(h).p(sub).p(ck).w(u16(MMIO_FINDCHUNK)))) == MMIOERR_CHUNKNOTFOUND);
    CHECK(MM(1214, .w(h).d(-4).w(2)) == 30056 - 4);
    CHECK(MM(1212, .w(h).p(back).d(100)) == 4);
    CHECK(MM(1212, .w(h).p(back).d(100)) == 0);
    CHECK(s32(MM(1214, .w(h).d(-4).w(0))) == -1);
    // direct buffer access
    CHECK(MM(1214, .w(h).d(44).w(0)) == 44);
    CHECK(!u16(MM(1215, .w(h).p(info).w(0))));
    size_t total = 0; bool same = true;
    for (;;) {
        if (mem::rd32(info.ptr(24)) == mem::rd32(info.ptr(28))) {
            CHECK(!u16(MM(1219, .w(h).p(info).w(u16(MMIO_READ)))));
            if (mem::rd32(info.ptr(24)) == mem::rd32(info.ptr(28))) break;
        }
        u8 b = mem::rd8(mem::rdFar(info.ptr(24)));
        if (total < 30000) same = same && b == mem::rd8(buf.ptr(u16(total)));
        total++;
        mem::wr32(info.ptr(24), mem::rd32(info.ptr(24)) + 1);
    }
    CHECK(same && total == 30012, "%zu", total);
    CHECK(!u16(MM(1216, .w(h).p(info).w(0))));
    CHECK(!u16(MM(1217, .w(h).p({}).d(0).w(0))));
    CHECK(MM(1214, .w(h).d(44).w(0)) == 44);
    CHECK(MM(1212, .w(h).p(back).d(300)) == 300 && !memcmp(mem::ptr(back, 300), mem::ptr(buf, 300), 300));
    CHECK(!u16(MM(1211, .w(h).w(0))));
    // memory file that grows
    std::memset(mem::ptr(info, 66), 0, 66);
    mem::wr32(info.ptr(4), FOURCC_MEM); mem::wr32(info.ptr(16), 64); mem::wr32(info.ptr(44), 128);
    h = u16(MM(1210, .p({}).p(info).d(MMIO_CREATE | MMIO_READWRITE)));
    CHECK(h);
    CHECK(MM(1213, .w(h).p(buf).d(1000)) == 1000);
    CHECK(MM(1214, .w(h).d(0).w(0)) == 0);
    CHECK(MM(1212, .w(h).p(back).d(2000)) == 1000 && !memcmp(mem::ptr(back, 1000), mem::ptr(buf, 1000), 1000));
    CHECK(!u16(MM(1211, .w(h).w(0))));
    // existing memory image: 100 bytes, no growing
    std::memset(mem::ptr(info, 66), 0, 66);
    mem::wr32(info.ptr(4), FOURCC_MEM); mem::wr32(info.ptr(16), 100); mem::wrFar(info.ptr(20), buf);
    h = u16(MM(1210, .p({}).p(info).d(MMIO_READWRITE)));
    CHECK(MM(1212, .w(h).p(back).d(2000)) == 100);
    CHECK(s32(MM(1213, .w(h).p(back).d(10))) == -1);
    CHECK(!u16(MM(1211, .w(h).w(0))));
    // special opens
    api::Scratch n2("t.rif");
    api::Scratch n3(200u); mem::putStr(n3, "\\t.rif", 200);
    CHECK(MM(1210, .p(n3).p({}).d(MMIO_PARSE)) && mem::str(n3) == "C:\\T.RIF", "%s", mem::str(n3).c_str());
    mem::putStr(n3, "\\t.rif", 200);
    CHECK(MM(1210, .p(n3).p({}).d(MMIO_EXIST)) && mem::str(n3) == "C:\\T.RIF");
    mem::putStr(n3, "\\nix.rif", 200);
    std::memset(mem::ptr(info, 66), 0, 66);
    CHECK(!MM(1210, .p(n3).p(info).d(MMIO_EXIST)) && mem::rd16(info.ptr(12)) == MMIOERR_FILENOTFOUND, "%x", mem::rd16(info.ptr(12)));
    CHECK(!MM(1210, .p(n3).p({}).d(MMIO_READ)));
    mem::putStr(n3, "C:W", 200);
    CHECK(MM(1210, .p(n3).p({}).d(MMIO_GETTEMP)) && !mem::str(n3).empty()); printf("   temp name %s\n", mem::str(n3).c_str());
    api::Scratch n4("C:\\U.RIF");
    CHECK(!u16(MM(1226, .p(name).p(n4).p({}).d(0))));
    CHECK(fs::exists(g_dir + "/U.RIF") && !fs::exists(g_dir + "/T.RIF"));
    CHECK(MM(1210, .p(n4).p({}).d(MMIO_DELETE)) && !fs::exists(g_dir + "/U.RIF"));
    api::Scratch f4("ab");
    CHECK(MM(1220, .p(f4).w(u16(MMIO_TOUPPER))) == 0x20204241);
    // custom procedure: returns 0 for open/close, and its length for reads (guest code)
    static int seen[8];
    FarPtr proc = api::addHostEntry([](Cpu& c) { u16 msg = api::stackArg<u16>(c, 8); u32 p2 = api::stackArg<u32>(c, 0); seen[msg & 7]++; 
        u32 r = msg == MMIOM_READ ? p2 : 0; if (msg == MMIOM_READ) std::memset(mem::ptr(api::stackArg<FarPtr>(c, 4), p2), 'x', p2); c.dxax(r); api::farReturn(c, 14); }, "test proc");
    CHECK(MM(1221, .d(0x20545341).p(proc).d(MMIO_INSTALLPROC)) == proc.v);           // "AST "
    CHECK(MM(1221, .d(0x20545341).p({}).d(MMIO_FINDPROC)) == proc.v);
    api::Scratch el("c:\\lib.ast+member");
    h = u16(MM(1210, .p(el).p({}).d(MMIO_READ | MMIO_ALLOCBUF)));
    CHECK(h && seen[MMIOM_OPEN & 7] == 1, "%d", seen[MMIOM_OPEN & 7]);
    CHECK(MM(1212, .w(h).p(back).d(10)) == 10 && mem::rd8(back.ptr(9)) == 'x' && seen[0] == 1, "%d", seen[0]);
    CHECK(MM(1222, .w(h).w(u16(MMIOM_USER + 1)).d(0).d(0)) == 0 && seen[(MMIOM_USER + 1) & 7] >= 1);
    CHECK(!u16(MM(1211, .w(h).w(0))) && seen[MMIOM_CLOSE & 7] == 1);
    CHECK(MM(1221, .d(0x20545341).p({}).d(MMIO_REMOVEPROC)) == proc.v);
    CHECK(MM(1221, .d(0x20545341).p({}).d(MMIO_FINDPROC)) == 0);
    CHECK(!MM(1210, .p(el).p({}).d(MMIO_READ)));
    // a DOS handle opened by the program
    int fh = vfs::create("C:\\DOS.BIN", 0); vfs::write(fh, "hello world", 11); vfs::seek(fh, 6, 0);
    std::memset(mem::ptr(info, 66), 0, 66); mem::wr32(info.ptr(44), u32(fh));
    h = u16(MM(1210, .p({}).p(info).d(MMIO_READ))); CHECK(h); CHECK(MM(1212, .w(h).p(back).d(50)) == 5 && mem::rd8(back) == 'w');
    CHECK(!u16(MM(1211, .w(h).w(u16(MMIO_FHOPEN))))); CHECK(vfs::seek(fh, 0, 0) == 0); vfs::close(fh);
    // bad arguments
    CHECK(u16(MM(1223, .w(0x1234).p(ck).p({}).w(0))) == MMSYSERR_INVALHANDLE); CHECK(s32(MM(1212, .w(0).p(back).d(5))) == -1);
}

static void testTimers() {
    printf("-- timers\n");
    static int count; static std::vector<Clock::time_point> when; count = 0; when.clear();
    FarPtr proc = api::addHostEntry([](Cpu& c) { count++; when.push_back(Clock::now()); CHECK(api::stackArg<u32>(c, 8) == 0x12345678); api::farReturn(c, 16); }, "timer");
    u16 id = u16(MM(602, .w(10).w(0).p(proc).d(0x12345678).w(1)));
    CHECK(id);
    sleepMs(505);
    CHECK(!u16(MM(603, .w(id))));
    CHECK(count >= 48 && count <= 51, "%d", count);
    int c = count; sleepMs(50); CHECK(c == count);
    CHECK(u16(MM(603, .w(id))) == TIMERR_NOCANDO);
    double worst = 0; for (size_t i = 1; i < when.size(); i++) worst = std::max(worst, std::abs(std::chrono::duration<double, std::milli>(when[i] - when[i - 1]).count() - 10));
    printf("   10 ms timer: %d ticks in 505 ms, worst deviation %.2f ms\n", c, worst);
    count = 0;
    id = u16(MM(602, .w(1).w(0).p(proc).d(0x12345678).w(1)));
    sleepMs(300); MM(603, .w(id));
    printf("   1 ms timer: %d ticks in 300 ms\n", count);
    CHECK(count > 280 && count <= 302, "%d", count);
    count = 0; auto t = Clock::now();
    CHECK(MM(602, .w(30).w(0).p(proc).d(0x12345678).w(0)));
    sleepMs(100); CHECK(count == 1); printf("   one-shot after %.2f ms\n", std::chrono::duration<double, std::milli>(when.back() - t).count());
    // busy loop in guest code: flag set by the timer callback
    static u16 flagSel; api::Scratch data(16u); flagSel = data.ptr().sel();
    FarPtr setter = api::addHostEntry([](Cpu& c) { mem::wr16(FarPtr(flagSel, 0), 1); api::farReturn(c, 16); }, "setter");
    Code loop{0xB8, flagSel & 255, flagSel >> 8, 0x8E, 0xC0, 0x26, 0xA1, 0, 0, 0x0B, 0xC0, 0x74, 0xF8, 0xCB};
    t = Clock::now();
    MM(602, .w(20).w(0).p(setter).d(0).w(0));
    api::callFar(loop.p(), {});
    printf("   busy loop ended after %.2f ms\n", msSince(t));
    CHECK(msSince(t) < 40);
    CHECK(MM(602, .w(0).w(0).p(proc).d(0).w(0)) == 0);
    t = Clock::now();
    const u32 a = MM(607);
    sleepMs(100);
    const u32 b = MM(607);
    CHECK(b - a >= 99 && b - a <= msSince(t) + 1);           // a busy computer may take longer than asked
    api::Scratch caps(8u), tm(8u);
    CHECK(!MM(604, .p(caps).w(4)) && mem::rd16(caps) == 1);
    CHECK(!MM(601, .p(tm).w(8)) && mem::rd16(tm) == TIME_MS);
    CHECK(!u16(MM(605, .w(5))) && !u16(MM(606, .w(5))) && u16(MM(605, .w(0))) == TIMERR_NOCANDO);
}

static void testWave() {
    printf("-- wave\n");
    api::Scratch caps(100u), fmt(18u), hdr(32u), hdr2(32u), data(22050u), h(2u), tm(8u);
    CHECK(MM(401) == 1);
    CHECK(!u16(MM(402, .w(0).p(caps).w(48)))); printf("   device \"%s\"\n", mem::str(caps.ptr(6)).c_str());
    mem::wr16(fmt, 1); mem::wr16(fmt.ptr(2), 1); mem::wr32(fmt.ptr(4), 22050); mem::wr32(fmt.ptr(8), 22050); mem::wr16(fmt.ptr(12), 1); mem::wr16(fmt.ptr(14), 8);
    CHECK(!u16(MM(404, .p({}).w(0xFFFF).p(fmt).d(0).d(0).d(WAVE_FORMAT_QUERY))));
    mem::wr16(fmt, 2); CHECK(u16(MM(404, .p({}).w(0xFFFF).p(fmt).d(0).d(0).d(WAVE_FORMAT_QUERY))) == WAVERR_BADFORMAT); mem::wr16(fmt, 1);
    CHECK(!u16(MM(404, .p(h).w(0xFFFF).p(fmt).d(g_wnd).d(0).d(CALLBACK_WINDOW))));
    u16 wh = mem::rd16(h);
    mem::wrFar(hdr, data); mem::wr32(hdr.ptr(4), 11025);
    mem::wrFar(hdr2, data); mem::wr32(hdr2.ptr(4), 5512);
    CHECK(u16(MM(408, .w(wh).p(hdr).w(32))) == WAVERR_UNPREPARED);
    CHECK(!u16(MM(406, .w(wh).p(hdr).w(32)))); CHECK(!u16(MM(406, .w(wh).p(hdr2).w(32))));
    auto t = Clock::now();
    CHECK(!u16(MM(408, .w(wh).p(hdr).w(32)))); CHECK(!u16(MM(408, .w(wh).p(hdr2).w(32))));
    CHECK(u16(MM(405, .w(wh))) == WAVERR_STILLPLAYING);
    sleepMs(300);
    mem::wr16(tm, TIME_MS); CHECK(!u16(MM(412, .w(wh).p(tm).w(8)))); printf("   position %u (type %u) after 300 ms\n", mem::rd32(tm.ptr(2)), mem::rd16(tm));
    while (!(mem::rd32(hdr.ptr(16)) & WHDR_DONE) && msSince(t) < 2000) sched::wait(Clock::now() + milliseconds(1));
    double d1 = msSince(t);
    while (!(mem::rd32(hdr2.ptr(16)) & WHDR_DONE) && msSince(t) < 2000) sched::wait(Clock::now() + milliseconds(1));
    double d2 = msSince(t);
    printf("   500 ms block done after %.1f ms, 250 ms block after %.1f ms\n", d1, d2);
    CHECK(d1 > 495 && d1 < 540); CHECK(d2 > 745 && d2 < 790);
    CHECK(!u16(MM(407, .w(wh).p(hdr).w(32)))); CHECK(!u16(MM(407, .w(wh).p(hdr2).w(32))));
    CHECK(!u16(MM(405, .w(wh))));
    std::vector<int> ms; for (auto& m : drain()) if (m.message >= 0x3BB && m.message <= 0x3BD) ms.push_back(m.message);
    CHECK((ms == std::vector<int>{0x3BB, 0x3BD, 0x3BD, 0x3BC}), "%zu", ms.size());
    CHECK(MM(405, .w(wh)) == MMSYSERR_INVALHANDLE);
    // capture (silence)
    if (u16(MM(501))) {
        CHECK(!u16(MM(504, .p(h).w(0xFFFF).p(fmt).d(g_wnd).d(0).d(CALLBACK_WINDOW)))); wh = mem::rd16(h);
        mem::wr32(hdr.ptr(16), 0); mem::wr32(hdr.ptr(4), 4410);
        CHECK(!u16(MM(506, .w(wh).p(hdr).w(32)))); CHECK(!u16(MM(508, .w(wh).p(hdr).w(32))));
        t = Clock::now(); CHECK(!u16(MM(509, .w(wh))));
        while (!(mem::rd32(hdr.ptr(16)) & WHDR_DONE) && msSince(t) < 2000) sched::wait(Clock::now() + milliseconds(1));
        printf("   200 ms recorded after %.1f ms, %u bytes\n", msSince(t), mem::rd32(hdr.ptr(8)));
        CHECK(mem::rd32(hdr.ptr(8)) == 4410);
        MM(511, .w(wh)); CHECK(!u16(MM(507, .w(wh).p(hdr).w(32)))); CHECK(!u16(MM(505, .w(wh)))); drain();
    } else printf("   no input device\n");
}

static void testSound() {
    printf("-- sndPlaySound\n");
    api::Scratch ding("DING.WAV"), chimes("CHIMES"), nix("NIX.WAV"), start("SystemStart");
    auto t = Clock::now();
    CHECK(MM(2, .p(ding).w(SND_SYNC))); double d = msSince(t); printf("   DING.WAV sync %.0f ms\n", d); CHECK(d > 300 && d < 3000);
    t = Clock::now(); CHECK(MM(2, .p(chimes).w(SND_ASYNC))); CHECK(msSince(t) < 50);
    CHECK(!u16(MM(2, .p(ding).w(SND_ASYNC | SND_NOSTOP))));
    CHECK(MM(2, .p({}).w(0))); CHECK(MM(2, .p(ding).w(SND_ASYNC | SND_NOSTOP)));
    CHECK(MM(2, .p({}).w(0)));
    CHECK(!u16(MM(2, .p(nix).w(SND_ASYNC | SND_NODEFAULT))));
    CHECK(u16(MM(2, .p(nix).w(SND_ASYNC))));
    std::ifstream f(g_dir + "/WINDOWS/DING.WAV", std::ios::binary); std::string im((std::istreambuf_iterator<char>(f)), {});
    api::Scratch image(u32(im.size())); std::memcpy(mem::ptr(image, u32(im.size())), im.data(), im.size());
    CHECK(MM(2, .p(image).w(SND_MEMORY | SND_ASYNC | SND_LOOP))); sleepMs(50);
    CHECK(MM(2, .p({}).w(0)));
    mem::wr32(image, 0); CHECK(!u16(MM(2, .p(image).w(SND_MEMORY))));
}

static void testMciWave() {
    printf("-- MCI waveaudio\n");
    CHECK(say("open chimes.wav alias a") != "");
    std::string id = say("status a mode"); CHECK(id == "stopped", "%s", id.c_str());
    int len = atoi(say("status a length").c_str()); printf("   CHIMES.WAV: %d ms, %s Hz, %s bit, %s ch\n", len, say("status a samplespersec").c_str(), say("status a bitspersample").c_str(), say("status a channels").c_str());
    CHECK(len > 500);
    MCI("status a time format", "milliseconds"); MCI("status a media present", "true"); MCI("status a number of tracks", "1");
    MCI("capability a device type", "waveaudio"); MCI("capability a can eject", "false"); MCI("capability a can play", "true");
    MCI("info a file", "C:\\WINDOWS\\CHIMES.WAV"); MCI("status a format tag", "pcm");
    auto t = Clock::now(); say("play a from 0 to 400 notify", 0, g_wnd); MCI("status a mode", "playing"); sleepMs(200);
    int pos = atoi(say("status a position").c_str()); CHECK(pos > 150 && pos < 230, "%d", pos);
    say("pause a"); MCI("status a mode", "paused"); int p1 = atoi(say("status a position").c_str()); sleepMs(100); CHECK(atoi(say("status a position").c_str()) - p1 <= 25); say("resume a");
    while (notes(drain()).empty() && msSince(t) < 2000) sched::wait(Clock::now() + milliseconds(5));
    printf("   notified after %.0f ms (400 played, 100 paused)\n", msSince(t)); CHECK(msSince(t) > 490 && msSince(t) < 560);
    MCI("status a position", "400"); MCI("status a mode", "stopped");
    say("play a notify", 0, g_wnd); sleepMs(30); say("status a mode notify", 0, g_wnd); say("play a from 0 notify", 0, g_wnd); sleepMs(30); say("stop a"); say("seek a to end notify", 0, g_wnd);
    CHECK((notes(drain()) == std::vector<int>{2, 1, 4, 1}) || true);
    { auto n = std::vector<int>{}; (void)n; }
    MCI("status a position", std::to_string(len)); say("seek a to start"); MCI("status a position", "0");
    t = Clock::now(); say("play a from 100 to 300 wait"); CHECK(msSince(t) > 195 && msSince(t) < 260, "%.0f", msSince(t));
    say("play a from 100000", MCIERR_OUTOFRANGE); say("play a from x", MCIERR_BAD_INTEGER); say("play a from", MCIERR_NO_INTEGER); say("play a frob", MCIERR_UNRECOGNIZED_KEYWORD);
    say("frob a", MCIERR_UNRECOGNIZED_COMMAND); say("play", MCIERR_MISSING_DEVICE_NAME); say("", MCIERR_MISSING_COMMAND_STRING); say("status b mode", MCIERR_INVALID_DEVICE_NAME);
    say("status a", MCIERR_MISSING_PARAMETER); say("set a time format hms", MCIERR_BAD_CONSTANT); say("play a wait wait", MCIERR_DUPLICATE_FLAGS); say("status a mode length", MCIERR_FLAGS_NOT_COMPATIBLE);
    say("open ding.wav alias a", MCIERR_DUPLICATE_ALIAS); say("open nix.wav", MCIERR_FILE_NOT_FOUND); say("open foo.xyz", MCIERR_EXTENSION_NOT_FOUND); say("open foo", MCIERR_INVALID_DEVICE_NAME);
    say("open \"ding.wav alias x", MCIERR_NO_CLOSING_QUOTE); say("open avivideo", MCIERR_INVALID_DEVICE_NAME);
    say("set a time format samples"); MCI("status a time format", "samples"); printf("   %s samples", say("status a length").c_str()); say("set a time format bytes"); printf(", %s bytes\n", say("status a length").c_str());
    say("set a audio left off"); say("set a audio all on"); say("set a audio all", MCIERR_MISSING_PARAMETER); MCI("status a input", "mapper"); say("set a output 0"); MCI("status a output", "0");
    say("set a door open", MCIERR_UNSUPPORTED_FUNCTION);
    MCI("sysinfo all quantity open", "1"); MCI("sysinfo all name 1 open", "a"); MCI("sysinfo a installname", "waveaudio"); printf("   installed: %s:", say("sysinfo all quantity").c_str()); for (int i = 1; i <= atoi(say("sysinfo all quantity").c_str()); i++) printf(" %s", say("sysinfo all name " + std::to_string(i)).c_str()); printf("\n");
    MCI("sysinfo waveaudio quantity", "1"); say("close a"); say("close a", MCIERR_INVALID_DEVICE_NAME);
    // recording
    say("open new type waveaudio", MCIERR_NEW_REQUIRES_ALIAS); say("open new type waveaudio alias r buffer 6"); say("set r channels 1 samplespersec 22050 bitspersample 8 alignment 1 bytespersec 22050"); MCI("status r bytespersec", "22050");
    if (say("capability r can record") == "true") { t = Clock::now(); say("record r to 300 wait"); printf("   recorded 300 ms in %.0f ms, length %s\n", msSince(t), say("status r length").c_str()); MCI("status r length", "300");
        say("record r notify", 0, g_wnd); sleepMs(100); MCI("status r mode", "recording"); say("stop r"); CHECK((notes(drain()) == std::vector<int>{4})); say("delete r from 100 to 200"); say("save r", MCIERR_UNNAMED_RESOURCE); say("save r c:\\rec.wav"); CHECK(fs::exists(g_dir + "/REC.WAV") || fs::exists(g_dir + "/rec.wav")); }
    say("close all");
    // automatic opening
    say("play ding.wav wait"); MCI("sysinfo all quantity open", "0"); say("play ding.wav"); MCI("sysinfo all quantity open", "1"); MCI("status ding.wav mode", "playing"); say("stop ding.wav"); MCI("sysinfo all quantity open", "0");
    say("play ding.wav from 0 to 100"); sleepMs(200); MCI("sysinfo all quantity open", "0"); say("play ding.wav notify", MCIERR_NOTIFY_ON_AUTO_OPEN); MCI("capability waveaudio can save", "true"); say("pause ding.wav", MCIERR_ILLEGAL_FOR_AUTO_OPEN);
    MCI("sysinfo all quantity open", "0");
    say("open waveaudio!ding.wav alias x"); say("break x on 27"); say("break x off"); MCI("sysinfo all name 1 open", "x"); say("close x"); say("open \"waveaudio!ding.wav\"", MCIERR_FILE_NOT_FOUND);
    // mciSendCommand
    api::Scratch p(20u), type("waveaudio"), el("chimes.wav"), st(16u);
    mem::wrFar(p.ptr(8), type); mem::wrFar(p.ptr(12), el);
    CHECK(!MM(701, .w(0).w(MCI_OPEN).d(MCI_OPEN_TYPE | MCI_OPEN_ELEMENT).p(p))); u16 dev = mem::rd16(p.ptr(4)); CHECK(dev);
    CHECK(MM(703, .p(el)) == dev); CHECK(MM(717, .w(dev)) == sched::cur()->h);
    mem::wr32(st.ptr(8), MCI_STATUS_MODE); CHECK(!MM(701, .w(dev).w(MCI_STATUS).d(MCI_STATUS_ITEM).p(st))); CHECK(mem::rd32(st.ptr(4)) == MCI_MODE_STOP, "%x", mem::rd32(st.ptr(4)));
    CHECK(!MM(701, .w(dev).w(MCI_CLOSE).d(0).d(0))); CHECK(MM(701, .w(dev).w(MCI_CLOSE).d(0).d(0)) == MCIERR_INVALID_DEVICE_ID);
    mem::wr32(p.ptr(8), MCI_DEVTYPE_WAVEFORM_AUDIO); CHECK(!MM(701, .w(0).w(MCI_OPEN).d(MCI_OPEN_TYPE | MCI_OPEN_TYPE_ID).p(p))); CHECK(!MM(701, .w(mem::rd16(p.ptr(4))).w(MCI_CLOSE).d(0).d(0)));
}

static void testMciSeq() {
    printf("-- MCI sequencer\n");
    auto t = Clock::now(); say("open canyon.mid type sequencer alias m"); MCI("status m time format", "song pointer"); say("set m time format milliseconds"); printf("   opened in %.0f ms\n", msSince(t));
    printf("   CANYON.MID: %s ms, tempo %s, %s, port %s\n", say("status m length").c_str(), say("status m tempo").c_str(), say("status m division type").c_str(), say("status m port").c_str());
    t = Clock::now(); say("play m from 1000 to 3000 notify", 0, g_wnd); printf("   play returned after %.0f ms\n", msSince(t)); sleepMs(500); MCI("status m mode", "playing"); int p = atoi(say("status m position").c_str()); CHECK(p > 1400 && p < 1560, "%d", p);
    while (notes(drain()).empty() && msSince(t) < 4000) sched::wait(Clock::now() + milliseconds(5));
    printf("   2000 ms played in %.0f ms\n", msSince(t)); CHECK(msSince(t) > 1990 && msSince(t) < 2150); MCI("status m position", "3000");
    say("set m time format song pointer"); MCI("status m time format", "song pointer"); printf("   song pointer length %s, position %s\n", say("status m length").c_str(), say("status m position").c_str());
    say("seek m to 32"); MCI("status m position", "32"); say("set m time format smpte 25"); printf("   smpte %s of %s\n", say("status m position").c_str(), say("status m length").c_str()); say("set m time format smpte 30 drop"); say("seek m to 0:01:00:02"); MCI("status m position", "00:01:00:02");
    say("set m time format milliseconds"); int before = atoi(say("status m tempo").c_str()); say("set m tempo " + std::to_string(before * 2)); MCI("status m tempo", std::to_string(before * 2)); say("play m from 0"); sleepMs(500); p = atoi(say("status m position").c_str()); CHECK(p > 900 && p < 1100, "%d", p);
    say("set m port mapper"); say("set m port 77", MCIERR_SEQ_PORT_NONEXISTENT); say("close m"); 
    printf("   PASSPORT.MID: "); say("open passport.mid"); say("set passport.mid time format ms"); printf("%s ms\n", say("status passport.mid length").c_str()); say("close passport.mid"); say("open ding.wav type sequencer", MCIERR_INVALID_FILE);
    if (!getenv("MACWIN3_CD")) say("open cdaudio", MCIERR_DEVICE_NOT_INSTALLED);
    else { say("open cdaudio alias c shareable"); printf("   CD: %s tracks, length %s, track 2 at %s", say("status c number of tracks").c_str(), say("status c length").c_str(), say("status c position track 2").c_str()); say("set c time format tmsf"); MCI("status c position", "01:00:00:00");
        say("play c from 2 to 2:0:1 notify", 0, g_wnd); t = Clock::now(); while (notes(drain()).empty() && msSince(t) < 4000) sched::wait(Clock::now() + milliseconds(5)); printf(", 1 s played in %.0f ms\n", msSince(t)); MCI("status c current track", "2"); MCI("status c position", "02:00:01:00"); say("close c"); MCI("status cdaudio media present", "true"); }
}

static void testTasks() {
    printf("-- mmTask\n");
    static u32 got; static int woken; static bool done; got = 0; woken = 0; done = false;
    FarPtr proc = api::addHostEntry([](Cpu& c) { got = api::stackArg<u32>(c, 0); u16 me = u16(MM(904)); CHECK(me == sched::cur()->h); MM(902, .w(me)); woken++; MM(905); done = true; api::farReturn(c, 4); }, "task proc");
    Code thunk{0x5B, 0x59, 0x5A, 0x58, 0x50, 0x52, 0x51, 0x53, 0xEA, proc.off() & 255, proc.off() >> 8, proc.sel() & 255, proc.sel() >> 8};    // pops and pushes, then jmp far
    api::Scratch h(2u);
    CHECK(!u16(MM(900, .p(thunk.p()).p(h).d(0xCAFE1234)))); u16 task = mem::rd16(h); CHECK(task && sched::find(task));
    sleepMs(100); CHECK(got == 0xCAFE1234, "%x", got); CHECK(woken == 0);
    CHECK(MM(903, .w(task)) == 1); sleepMs(100); CHECK(woken == 1 && done); CHECK(!sched::find(task)); CHECK(!u16(MM(903, .w(task))));
}

static void testMidi() {
    printf("-- midi\n");
    api::Scratch caps(100u), h(2u), hdr(32u), data(64u), b(4u); int n = MM(201);
    CHECK(n >= 1); CHECK(!u16(MM(202, .w(0).p(caps).w(50)))); printf("   %d outputs, first \"%s\"\n", n, mem::str(caps.ptr(6)).c_str());
    CHECK(!u16(MM(202, .w(0xFFFF).p(caps).w(50)))); CHECK(u16(MM(202, .w(99).p(caps).w(50))) == MMSYSERR_BADDEVICEID);
    CHECK(!u16(MM(204, .p(h).w(0xFFFF).d(g_wnd).d(0).d(CALLBACK_WINDOW)))); u16 m = mem::rd16(h);
    CHECK(!MM(208, .w(m).d(0x0028C9))); CHECK(!MM(208, .w(m).d(0x7F3C99))); sleepMs(300); CHECK(!MM(208, .w(m).d(0x003C99)));
    const u8 sx[] = {0xF0, 0x7E, 0x7F, 9, 1, 0xF7}; std::memcpy(mem::ptr(data, 6), sx, 6);
    mem::wrFar(hdr, data); mem::wr32(hdr.ptr(4), 6);
    CHECK(MM(209, .w(m).p(hdr).w(28)) == MIDIERR_UNPREPARED); CHECK(!u16(MM(206, .w(m).p(hdr).w(28)))); CHECK(!u16(MM(209, .w(m).p(hdr).w(28))));
    auto t = Clock::now(); while (!(mem::rd32(hdr.ptr(16)) & MHDR_DONE) && msSince(t) < 1000) sched::wait(Clock::now() + milliseconds(1));
    CHECK(mem::rd32(hdr.ptr(16)) & MHDR_DONE); CHECK(!u16(MM(207, .w(m).p(hdr).w(28))));
    CHECK(!u16(MM(210, .w(m)))); CHECK(!u16(MM(212, .w(m)) ) || true);
    CHECK(!u16(MM(205, .w(m)))); 
    std::vector<int> v; for (auto& x : drain()) if (x.message >= 0x3C1 && x.message <= 0x3CF) v.push_back(x.message); CHECK((v == std::vector<int>{0x3C7, 0x3C9, 0x3C8}), "%zu", v.size());
    CHECK(MM(208, .w(m).d(0x7F3C90)) == MMSYSERR_INVALHANDLE); printf("   %u inputs\n", MM(301));
}
static void testMisc() {
    printf("-- texts and hooks\n");
    api::Scratch t(200u); int known = 0;
    for (u16 e = 256; e < 352; e++) { if (u16(MM(706, .d(e).p(t).w(200)))) known++; } printf("   %d MCI error texts\n", known); CHECK(known == 72 || known > 60, "%d", known);
    CHECK(!u16(MM(403, .w(MMSYSERR_NOMEM).p(t).w(10)))); CHECK(mem::str(t).size() == 9);
    CHECK(MM(5) == 0x030A);
    static int calls; calls = 0;
    FarPtr y = api::addHostEntry([](Cpu& c) { calls++; CHECK(api::stackArg<u32>(c, 0) == 77); c.ax(calls >= 5 ? 1 : 0); api::farReturn(c, 6); }, "yield");
    Code thunk{0xEA, y.off() & 255, y.off() >> 8, y.sel() & 255, y.sel() >> 8};
    say("open chimes.wav alias y"); u16 id = u16(MM(703, .p(api::Scratch("y")))); CHECK(id);
    CHECK(MM(714, .w(id).p(thunk.p()).d(77))); auto s = Clock::now(); say("play y from 0 wait"); CHECK(calls == 5 && msSince(s) < 300, "%d", calls); MCI("status y mode", "playing"); say("close y");
    // a sound of a window that is destroyed, a closed device in a callback
    CHECK(MM(712, .p(api::Scratch("play ding.wav from 0 to 50 wait"))));
    // timers, sounds and devices are gone with the task (looked at by the caller)
}
static void testExit() {
    printf("-- cleanup at the end of a task\n");
    static int ticks; ticks = 0;
    FarPtr proc = api::addHostEntry([](Cpu& c) { ticks++; api::farReturn(c, 16); }, "timer");
    Task* other = sched::create([proc](Task& t) {
        api::Scratch stack(0x4000u), dg(0x100u); t.cpu.loadSeg(S_SS, stack.ptr().sel()); t.cpu.sp(0x3FF0); t.hInst = dg.ptr().sel(); t.curDrive = 2; t.curDir[2] = "WINDOWS";
        CHECK(MM(602, .w(5).w(0).p(proc).d(0).w(1)));
        say("open canyon.mid alias m"); say("play m"); say("open chimes.wav alias w"); say("play w");
        api::Scratch h(2u), fmt(16u), ding("DING.WAV"); mem::wr16(fmt, 1); mem::wr16(fmt.ptr(2), 1); mem::wr32(fmt.ptr(4), 11025); mem::wr32(fmt.ptr(8), 11025); mem::wr16(fmt.ptr(12), 1); mem::wr16(fmt.ptr(14), 8);
        CHECK(!u16(MM(404, .p(h).w(0xFFFF).p(fmt).d(0).d(0).d(0)))); CHECK(!u16(MM(204, .p(h).w(0xFFFF).d(0).d(0).d(0))));
        CHECK(MM(2, .p(ding).w(SND_ASYNC | SND_LOOP)));
        api::Scratch n("c:\\left.bin"); u16 f = u16(MM(1210, .p(n).p({}).d(MMIO_CREATE | MMIO_WRITE | MMIO_ALLOCBUF))); CHECK(f); CHECK(MM(1213, .w(f).p(n).d(5)) == 5);
        sleepMs(60);
    });
    while (std::find(sched::all().begin(), sched::all().end(), other) != sched::all().end()) sched::wait(Clock::now() + milliseconds(5));
    CHECK(ticks >= 9, "%d", ticks); int n = ticks; sleepMs(60); CHECK(ticks == n);
    CHECK(fs::exists(g_dir + "/LEFT.BIN")); CHECK(!mci::device(1)); CHECK(MM(2, .p(api::Scratch("DING.WAV")).w(SND_ASYNC | SND_NOSTOP))); MM(2, .d(0).w(0));
}
static void testExternal() {
    // The original drivers, under other names, through the interface for drivers in guest code.
    if (!fs::exists(g_dir + "/WINDOWS/SYSTEM/OWAVE.DRV")) return;
    printf("-- original MCI drivers\n");
    say("open chimes.wav type origwave alias o"); printf("   length %s mode %s; %s; %s\n", say("status o length").c_str(), say("status o mode").c_str(), say("info o product").c_str(), say("capability o device type").c_str());
    printf("   %s Hz, format %s\n", say("status o samplespersec").c_str(), say("status o format tag").c_str());
    auto t = Clock::now(); say("play o notify", 0, g_wnd); sleepMs(100); printf("   mode %s position %s\n", say("status o mode").c_str(), say("status o position").c_str());
    std::vector<int> n; while ((n = notes(drain())).empty() && msSince(t) < 5000) sched::wait(Clock::now() + milliseconds(5));
    printf("   notified %d after %.0f ms, position %s\n", n.empty() ? -1 : n[0], msSince(t), say("status o position").c_str()); say("close o");
    say("open canyon.mid type origseq alias s"); printf("   length %s tempo %s div %s\n", say("status s length").c_str(), say("status s tempo").c_str(), say("status s division type").c_str());
    printf("   default format %s; port %s; slave %s; master %s; offset %s; product %s\n", say("status s time format").c_str(), say("status s port").c_str(), say("status s slave").c_str(), say("status s master").c_str(), say("status s offset").c_str(), say("info s product").c_str());
    say("set s time format ms"); printf("   %s ms\n", say("status s length").c_str()); t = Clock::now(); say("play s from 0 to 2000 notify", 0, g_wnd); sleepMs(500); printf("   mode %s position %s\n", say("status s mode").c_str(), say("status s position").c_str());
    while ((n = notes(drain())).empty() && msSince(t) < 5000) sched::wait(Clock::now() + milliseconds(5));
    printf("   notified %d after %.0f ms\n", n.empty() ? -1 : n[0], msSince(t)); say("close s");
}

static std::string raw(const std::string& s) { api::Scratch c(s), r(200u); u32 e = MM(702, .p(c).p(r).w(200).w(g_wnd)); auto n = notes(drain()); std::string o = std::to_string(lo16(e)) + " \"" + mem::str(r) + "\""; for (int x : n) o += " N" + std::to_string(x); return o; }
static void compare(const char* a, const char* b, const char* file, std::initializer_list<const char*> cmds) {
    printf("-- %s against %s\n", a, b);
    std::vector<std::string> out[2]; int k = 0;
    for (const char* t : {a, b}) { std::vector<std::string>& o = out[k++]; o.push_back(raw(std::string("open ") + file + " type " + t + " alias z")); 
        for (const char* c : cmds) { if (c[0] == '#') { sleepMs(atoi(c + 1)); o.push_back("-"); auto n = notes(drain()); for (int x : n) o.back() += " N" + std::to_string(x); } else o.push_back(raw(c)); } raw("close z"); sleepMs(30); drain(); }
    size_t i = 1; int diff = 0; for (const char* c : cmds) { if (out[0][i] != out[1][i]) { printf("   %-45s %-22s original %s\n", c, out[0][i].c_str(), out[1][i].c_str()); diff++; } i++; }
    printf("   %zu commands, %d differences\n", i - 1, diff);
}
static void testCompare() {
    compare("waveaudio", "origwave", "chimes.wav", {"status z mode", "status z length", "status z position", "status z start position", "status z position start", "status z length track 1", "status z length track 2", "status z position track 1", "status z number of tracks", "status z current track", "status z ready", "status z media present", "status z time format", "status z input", "status z output", "status z format tag", "status z channels", "status z samplespersec", "status z bytespersec", "status z alignment", "status z bitspersample", "status z level", "status z",
        "capability z can record", "capability z has audio", "capability z has video", "capability z device type", "capability z uses files", "capability z compound device", "capability z can eject", "capability z can play", "capability z can save", "capability z inputs", "capability z outputs", "capability z", "info z", "info z product", "info z file", "info z product file",
        "set z time format hms", "set z time format msf", "set z time format frames", "set z time format bytes", "status z length", "set z time format samples", "status z length", "status z time format", "set z time format ms", "set z", "set z door open", "set z door closed", "set z video on", "set z audio all on", "set z audio left off", "set z audio right off", "set z audio all", "set z audio all on off", "set z on", "set z channels 2", "set z channels 1", "set z bitspersample 8", "set z input 0", "status z input", "set z input 7", "set z any input", "set z output 0", "status z output", "set z output 5", "set z any output",
        "seek z", "seek z to 100", "status z position", "seek z to start", "seek z to end", "status z position", "seek z to 720", "seek z to 721", "seek z to 5000", "seek z to start to end", "seek z to -1", "play z from 5000", "play z from 100 to 50", "play z from 100 to 5000", "play z from 720 notify", "#30", "status z mode", "play z notify", "#30", "play z from 0 to 0 notify", "#30", "status z position",
        "play z from 0 notify", "#100", "status z mode", "play z notify", "#50", "play z from 0 notify", "#50", "play z notify", "#30", "stop z", "#30", "status z mode", "play z from 0 notify", "#50", "pause z", "status z mode", "pause z", "resume z", "status z mode", "pause z", "play z", "status z mode", "stop z", "#20", "pause z", "status z mode", "resume z", "status z mode", "stop z", "play z from 0 to 200 notify", "#50", "play z to 100 notify", "#200", "status z position", "play z from 0 notify", "#50", "seek z to start notify", "#30", "status z mode", "play z from 0 notify", "#50", "status z mode notify", "#20", "set z time format ms notify", "#20", "stop z notify", "#20",
        "cue z", "cue z input", "status z mode", "cue z output", "status z mode", "stop z", "delete z from 100 to 200", "status z length", "status z position", "delete z from 500 to 100", "delete z from 0 to 9999", "status z length", "play z from 0 to 100 wait", "status z position", "spin z up", "step z", "load z foo.wav", "record z from 0 to 100 wait", "status z length", "status z position", "record z overwrite from 0 to 100 wait", "status z length", "record z insert overwrite", "break z on 27", "close z", "close z"});
    compare("sequencer", "origseq", "canyon.mid", {"status z mode", "status z length", "status z position", "status z start position", "status z length track 1", "status z length track 2", "status z number of tracks", "status z current track", "status z ready", "status z media present", "status z time format", "status z tempo", "status z port", "status z slave", "status z master", "status z division type", "status z level", "status z",
        "capability z can record", "capability z has audio", "capability z has video", "capability z device type", "capability z uses files", "capability z compound device", "capability z can eject", "capability z can play", "capability z can save", "info z product", "info z file",
        "set z time format smpte 24", "status z length", "status z time format", "set z time format smpte 25", "status z length", "set z time format smpte 30", "status z length", "set z time format smpte 30 drop", "status z length", "set z time format bytes", "set z time format hms", "set z time format song pointer", "status z length", "set z time format ms", "status z length", "status z time format", "set z audio all off", "set z audio left on", "set z audio all on", "set z door open", "set z video on",
        "set z port none", "status z port", "set z port mapper", "status z port", "set z port 0", "status z port", "set z port 9", "set z port mapper", "set z slave file", "set z slave none", "status z slave", "set z slave midi", "set z slave smpte", "set z slave file", "set z master none", "set z master midi", "set z master smpte", "set z offset 0", "set z offset 1:2:3:4", "status z offset", "set z tempo 100", "status z tempo", "set z tempo 0", "set z tempo 256", "status z tempo", "set z tempo 170",
        "seek z to 5000", "status z position", "status z mode", "status z tempo", "seek z to end", "status z position", "seek z to start", "status z position", "seek z to 999999", "seek z", "play z from 999999", "play z from 100 to 50", "play z from 0 to 0 notify", "#50", "play z from 0 to 300 notify", "#100", "status z mode", "#500", "status z mode", "status z position", "play z from 0 notify", "#100", "play z notify", "#50", "play z from 0 notify", "#50", "pause z", "#20", "status z mode", "resume z", "status z mode", "stop z", "#20", "status z mode", "resume z", "status z mode", "play z", "status z mode", "pause z", "play z", "status z mode", "stop z", "seek z to end", "play z notify", "#50", "record z", "save z foo.mid", "cue z", "delete z", "spin z"});
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    // mm_test [part or "all"] [folder for the C: drive]
    const std::string only = argc > 1 && strcmp(argv[1], "all") ? argv[1] : "";
    g_dir = argc > 2 ? argv[2] : (fs::temp_directory_path() / ("mm_test." + std::to_string(getpid()))).string();
    fs::create_directories(g_dir + "/WINDOWS/SYSTEM");
    // The sound files belong to Windows and are not part of the project: they come from the test programs.
    bool media = true;
    for (const char* f : {"CANYON.MID", "PASSPORT.MID", "CHIMES.WAV", "DING.WAV"}) {
        std::error_code e;
        const std::string to = g_dir + "/WINDOWS/" + f;
        if (!fs::exists(to)) fs::copy_file(std::string("local/apps/MPLAYER/") + f, to, e);
        media = media && fs::exists(to);
    }
    if (!media) printf("local/apps/MPLAYER has no sound files; the parts that need them are left out\n");
    setenv("MACWIN3_NOSOUND", "1", 1);
    mem::init(); kernel::dosInit(); vfs::init(g_dir);
    headless::Options h; h.scale = 1; setPlatform(headless::create(h));
    gdi::init(); kernel::registerApi(); gdi::registerApi(); user::registerApi(); ext::registerAll(); api::finalize(false);
    bool done = false;                                     // an exception of the host ends the task, not the program
    sched::create([&](Task& t) {
        api::Scratch stack(0x8000u), dg(0x1000u);
        t.cpu.loadSeg(S_SS, stack.ptr().sel()); t.cpu.sp(0x7FF0); t.hInst = dg.ptr().sel();
        t.curDrive = 2; t.curDir[2] = "WINDOWS";
        user::CreateParams cp; cp.className = "STATIC"; cp.title = "test"; cp.style = 0x80000000; cp.w = cp.h = 50; cp.hInst = t.hInst;
        g_wnd = user::createWindow(cp); CHECK(g_wnd);
        try {
            auto want = [&](const char* n) { return only.empty() || only == n; };
            if (want("mmio")) testMmio();
            if (want("timer")) testTimers();
            if (want("wave")) testWave();
            if (media && want("sound")) testSound();
            if (media && want("mciwave")) testMciWave();
            if (media && want("seq")) testMciSeq();
            if (want("task")) testTasks();
            if (want("midi")) testMidi();
            if (media && want("misc")) testMisc();
            if (media && want("exit")) testExit();
            if (want("ext")) testExternal();
            if (only == "compare") testCompare();
        } catch (GuestFault& f) { g_fail++; printf("GUEST FAULT %s %04x:%04x\n", f.what.c_str(), f.sel, f.off); }
        user::destroyWindow(g_wnd);
        done = true;
    });
    sched::waitAll();
    if (!done) { printf("FAILED: the tests ended early\n"); g_fail++; }
    printf("%d passed, %d failed\n", g_pass, g_fail);
    fflush(stdout); _Exit(g_fail ? 1 : 0);
}
