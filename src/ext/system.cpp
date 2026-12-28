// SYSTEM.DRV (timers, coprocessor state), MOUSE.DRV and the parts of DISPLAY.DRV that GDI does not define.
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "common/log.h"
#include "core/api.h"
#include "core/task.h"
#include "ext/ext.h"
#include "ext/fpustate.h"
#include "kernel/module.h"
#include "platform/platform.h"
#include "user/user.h"

namespace {
u16 Wep(u16) { return 1; }

// ---- system timers -------------------------------------------------------------------------------
// The driver calls back at interrupt time with the timer's handle in AX. Here a clock thread queues the
// call to the program that created the timer, which runs it the next time it looks for input.
struct SysTimer { u16 handle; u32 period; FarPtr proc; HTASK16 task; std::chrono::steady_clock::time_point due; bool queued; };
std::mutex g_mu;
std::condition_variable g_cv;
std::vector<SysTimer> g_timers;
bool g_enabled = true;

void fire(u16 handle) {
    FarPtr proc;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (SysTimer& t : g_timers) if (t.handle == handle) { t.queued = false; if (g_enabled) proc = t.proc; }
    }
    if (!proc || !(mem::valid(proc) || api::isHostEntry(proc))) return;
    api::CallOpts o;
    o.ax = handle;
    o.setDS = false;
    api::callFar(proc, {}, o);
}
void clockThread() {
    std::unique_lock<std::mutex> lk(g_mu);
    for (;;) {
        if (g_timers.empty()) { g_cv.wait(lk); continue; }
        auto next = std::min_element(g_timers.begin(), g_timers.end(), [](auto& a, auto& b) { return a.due < b.due; })->due;
        if (g_cv.wait_until(lk, next) != std::cv_status::timeout) continue;
        auto now = std::chrono::steady_clock::now();
        std::vector<u16> ready;
        for (SysTimer& t : g_timers) {
            if (t.due > now) continue;
            t.due = std::max(t.due + std::chrono::milliseconds(t.period), now);
            if (t.queued || !g_enabled) continue;
            t.queued = true;
            ready.push_back(t.handle);
        }
        lk.unlock();
        for (u16 h : ready) {
            InputEvent e;
            e.type = InputEvent::Call;
            e.call = [h] { fire(h); };
            hostevents::post(std::move(e));
        }
        lk.lock();
    }
}
u16 CreateSystemTimer(u16 period, FarPtr proc) {
    if (!proc.sel()) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_timers.size() >= 8) return 0;                      // the driver's table is that small too
    static u16 next = 1;
    static bool started = false;
    if (!started) { started = true; std::thread(clockThread).detach(); }
    u32 ms = std::max<u32>(period, 55);                      // no faster than the tick InquireSystem reports
    Task* t = sched::cur();
    g_timers.push_back({next, ms, proc, t ? t->h : HTASK16(0), std::chrono::steady_clock::now() + std::chrono::milliseconds(ms), false});
    g_cv.notify_all();
    u16 handle = next;
    next = next == 0xFFFF ? 1 : u16(next + 1);
    return handle;
}
u16 KillSystemTimer(u16 handle) {
    std::lock_guard<std::mutex> lk(g_mu);
    return std::erase_if(g_timers, [&](const SysTimer& t) { return t.handle == handle; }) ? 0 : handle;
}
void EnableSystemTimers() { std::lock_guard<std::mutex> lk(g_mu); g_enabled = true; }
void DisableSystemTimers() { std::lock_guard<std::mutex> lk(g_mu); g_enabled = false; }

u32 GetSystemMsecCount() { return sched::ticks(); }
u32 InquireSystem(u16 what, u16 arg) {
    if (what == 0) return 54925;                             // timer resolution in microseconds
    if (what == 1) {                                         // drive type and the drive it stands for
        u32 type = api::callFar(api::lookup("KERNEL", "GETDRIVETYPE"), api::Args().w(arg));
        return make32(u16(type), arg);
    }
    return 0;
}
u16 Get80x87SaveSize() { return fpustate::kSize; }
void Save80x87State(FarPtr p) {
    fpustate::save(*cpu().fpu, mem::ptr(p, fpustate::kSize));
    cpu().fpu->reset();
}
void Restore80x87State(FarPtr p) { fpustate::restore(*cpu().fpu, mem::ptr(p, fpustate::kSize)); }
u16 A20Proc(u16) { return 1; }                               // the line is always open

// ---- mouse ---------------------------------------------------------------------------------------
u16 MouseInquire(FarPtr info) {
    // present, relative motion, buttons, event rate, reserved, reserved, threshold x, threshold y
    static constexpr u8 kInfo[14] = {1, 1, 2, 0, 60, 0};
    if (!mem::valid(info, sizeof kInfo, true)) return 0;
    std::memcpy(mem::ptr(info, sizeof kInfo), kInfo, sizeof kInfo);
    return sizeof kInfo;
}
void MouseEnable(FarPtr) {}                                  // events come from the platform, never from here
void MouseDisable() {}
u16 MouseGetIntVect() { return 0xFFFF; }
u16 GetSetMouseData(FarPtr, u32) { return 0; }
u32 CplApplet(u16, u16, u32, u32) { return 0; }              // "not a control panel applet"
u16 PowerEventProc(u16, u32) { return 0; }

// ---- display -------------------------------------------------------------------------------------
u16 DisplayInquire(FarPtr info) {                            // mouse steps per pixel, x and y
    if (!mem::valid(info, 4, true)) return 0;
    mem::wr16(info, 1);
    mem::wr16(info + 2, 1);
    return 4;
}
void DisplaySetCursor(FarPtr cursor) { if (!cursor) platform().setCursor({CursorShape::None, {}, 0, 0}); }
void DisplayMoveCursor(u16, u16) {}                          // the pointer follows the Mac's own
void DisplayCheckCursor() {}
u16 GetDriverResourceId(u16 id, FarPtr) { return id; }
void UserRepaintDisable(u16) {}
}  // namespace

void ext::registerSystem() {
    api::ModuleDef& s = api::module("SYSTEM");
    s.fn(1, "INQUIRESYSTEM", &InquireSystem);
    s.fn(2, "CREATESYSTEMTIMER", &CreateSystemTimer);
    s.fn(3, "KILLSYSTEMTIMER", &KillSystemTimer);
    s.fn(4, "ENABLESYSTEMTIMERS", &EnableSystemTimers);
    s.fn(5, "DISABLESYSTEMTIMERS", &DisableSystemTimers);
    s.fn(6, "GETSYSTEMMSECCOUNT", &GetSystemMsecCount);
    s.fn(7, "GET80X87SAVESIZE", &Get80x87SaveSize);
    s.fn(8, "SAVE80X87STATE", &Save80x87State);
    s.fn(9, "RESTORE80X87STATE", &Restore80x87State);
    s.fn(10, "WEP", &Wep);
    s.fn(20, "A20_PROC", &A20Proc);

    api::ModuleDef& m = api::module("MOUSE");
    m.fn(1, "INQUIRE", &MouseInquire);
    m.fn(2, "ENABLE", &MouseEnable);
    m.fn(3, "DISABLE", &MouseDisable);
    m.fn(4, "MOUSEGETINTVECT", &MouseGetIntVect);
    m.fn(5, "GETSETMOUSEDATA", &GetSetMouseData);
    m.fn(6, "CPLAPPLET", &CplApplet);
    m.fn(7, "POWEREVENTPROC", &PowerEventProc);
    m.fn(8, "WEP", &Wep);

    // GDI owns the drawing entries of DISPLAY and may already have registered some of these.
    api::ModuleDef& d = api::module("DISPLAY");
    auto missing = [&](u16 ord) { return std::none_of(d.exports.begin(), d.exports.end(), [&](const api::Export& e) { return e.ordinal == ord; }); };
    if (missing(101)) d.fn(101, "INQUIRE", &DisplayInquire);
    if (missing(102)) d.fn(102, "SETCURSOR", &DisplaySetCursor);
    if (missing(103)) d.fn(103, "MOVECURSOR", &DisplayMoveCursor);
    if (missing(104)) d.fn(104, "CHECKCURSOR", &DisplayCheckCursor);
    if (missing(450)) d.fn(450, "GETDRIVERRESOURCEID", &GetDriverResourceId);
    if (missing(500)) d.fn(500, "USERREPAINTDISABLE", &UserRepaintDisable);

    sched::onTaskExit([](Task& t) {
        std::lock_guard<std::mutex> lk(g_mu);
        std::erase_if(g_timers, [&](const SysTimer& x) { return x.task == t.h; });
    });
}
