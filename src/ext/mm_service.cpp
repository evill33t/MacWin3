// The multimedia service thread. It runs timed host jobs with sub-millisecond accuracy and carries work to
// the guest: closures queued with mm::post are executed by sched's interrupt mechanism, i.e. on the owning
// task when it waits, or in the middle of whatever guest code is running, like a hardware interrupt.
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#include "core/fpu.h"
#include "ext/mm_guest.h"

namespace mm {
namespace {
using std::chrono::microseconds;
using std::chrono::milliseconds;

struct Item { Task* owner; Clock::time_point queued; std::function<void()> fn; };
struct JobEntry { Job id; std::function<void()> fn; };

std::mutex g_mu;
std::condition_variable g_cv;
std::multimap<Clock::time_point, JobEntry> g_jobs;
std::deque<Item> g_items;
Job g_nextJob = 1;
bool g_started = false;
bool g_helper = false;                             // a stand-in task exists

thread_local int tl_depth = 0;                     // callbacks running on this task

// The owner of an item is busy with a native panel or another blocking call when nobody took the item for
// this long; any other task may then run it.
constexpr auto kStale = milliseconds(15);
constexpr auto kHelperAfter = milliseconds(45);
constexpr auto kRaiseEvery = milliseconds(1);
// Guest code gets the processor back after this much uninterrupted callback work.
constexpr auto kMaxBurst = milliseconds(6);

void realtime() {
    pthread_setname_np("mm service");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    auto ticks = [&](double ms) { return uint32_t(ms * 1e6 * tb.denom / tb.numer); };
    thread_time_constraint_policy_data_t p{ticks(1), ticks(0.2), ticks(0.6), 1};
    thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, reinterpret_cast<thread_policy_t>(&p),
                      THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

bool alive(Task* t) { return std::find(sched::all().begin(), sched::all().end(), t) != sched::all().end(); }

// Runs an item on the current task. The program it belongs to may be another one (`stranger`), and the callback may
// do anything: fault, end its program, Throw to a frame that only the stack of its own task has. None of that is the
// business of the task that was interrupted. It gets its registers back, and the owner is ended.
void run(Item& it, bool stranger) {
    Task* me = sched::cur();
    const api::SavedRegs regs;
    struct Depth { Depth() { tl_depth++; } ~Depth() { tl_depth--; } } depth;
    try {
        it.fn();
        return;
    } catch (TaskExit& e) {
        if (!stranger || me->terminating) throw;       // the second: it is the current task that has to end
        if (it.owner) it.owner->exitCode = e.code;
    } catch (GuestFault& f) {
        if (!stranger) throw;
        WARN("mmsys", "fault in a multimedia callback of another program: %s", f.what.c_str());
    } catch (api::GuestThrow&) {
        if (!stranger) throw;
        WARN("mmsys", "Throw out of a multimedia callback");
    } catch (std::exception& e) {
        if (!stranger) throw;
        WARN("mmsys", "multimedia callback of another program: %s", e.what());
    }
    regs.restore();
    if (it.owner) sched::terminate(it.owner);
}

// Every task is stuck in host calls (an open panel, for instance) while music or timers have to go on: a
// short-lived task without a program lends its processor state.
void helperTask(Task& t) {
    // Also when it is ended from outside. What it borrowed from a program must be off by the time the clean-up of the
    // task runs, which would give the program's memory back.
    struct Gone {
        Task& t;
        ~Gone() {
            t.hInst = t.psp = 0;
            t.cpu.sel[S_SS] = t.cpu.sel[S_DS] = 0;
            t.cpu.refreshSegs();
            std::lock_guard<std::mutex> lk(g_mu);
            g_helper = false;
        }
    } gone{t};
    {
        api::Scratch stack(0x4000u);
        t.cpu.loadSeg(S_SS, stack.ptr().sel());
        t.cpu.sp(0x3FF0);
        for (int idle = 0; idle < 40; idle++) {
            Item it;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (!g_items.empty() && Clock::now() - g_items.front().queued > kStale) {
                    it = std::move(g_items.front());
                    g_items.pop_front();
                }
            }
            if (!it.fn) { sched::wait(Clock::now() + milliseconds(4)); continue; }
            idle = 0;
            if (it.owner && !alive(it.owner)) continue;
            if (it.owner) { t.hInst = it.owner->hInst; t.psp = it.owner->psp; }
            run(it, true);
        }
        t.cpu.sel[S_SS] = t.cpu.sel[S_DS] = 0;         // before the memory goes
    }
}

void serviceMain() {
    realtime();
    std::unique_lock<std::mutex> lk(g_mu);
    for (;;) {
        auto now = Clock::now();
        if (!g_jobs.empty() && g_jobs.begin()->first <= now) {
            JobEntry j = std::move(g_jobs.begin()->second);
            g_jobs.erase(g_jobs.begin());
            lk.unlock();
            j.fn();
            j.fn = nullptr;
            lk.lock();
            continue;
        }
        std::optional<Clock::time_point> next;
        if (!g_jobs.empty()) next = g_jobs.begin()->first;
        if (!g_items.empty()) {
            // Somebody has to look at the queue; ask again until it has been emptied.
            Task* owner = g_items.front().owner;
            bool stuck = now - g_items.front().queued > kHelperAfter;
            lk.unlock();
            bool any = sched::anyAlive();
            if (any) sched::raiseInterrupt(owner);
            bool create = false;
            lk.lock();
            if (!any) {
                // Destroyed without the lock: what they hold may want to cancel a job.
                std::deque<Item> dead;
                dead.swap(g_items);
                lk.unlock();
                dead.clear();
                lk.lock();
                continue;
            }
            if (stuck && !g_helper && !g_items.empty()) create = g_helper = true;
            if (create) {
                lk.unlock();
                Task* t = sched::create(helperTask);
                lk.lock();
                if (!t) g_helper = false;
            }
            auto again = Clock::now() + kRaiseEvery;
            if (!next || again < *next) next = again;
        }
        if (next) g_cv.wait_until(lk, *next); else g_cv.wait(lk);
    }
}

void startLocked() {
    if (g_started) return;
    g_started = true;
    std::thread(serviceMain).detach();
}

// The handler for sched::onInterrupt.
void serve(bool inGuestCode) {
    Task* me = sched::cur();
    if (!me || tl_depth || !me->cpu.sel[S_SS]) return;
    if (inGuestCode && !me->cpu.iflag) return;     // the program has disabled interrupts
    const auto began = Clock::now();
    for (;;) {
        Item it;
        Task* other = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            const auto now = Clock::now();
            if (now - began > kMaxBurst) return;
            for (auto i = g_items.begin(); i != g_items.end(); ++i) {
                if (i->owner && i->owner != me && !inGuestCode && now - i->queued < kStale && alive(i->owner)) {
                    if (!other) other = i->owner;
                    continue;
                }
                it = std::move(*i);
                g_items.erase(i);
                break;
            }
        }
        if (!it.fn) {
            if (other) sched::wake(other);
            return;
        }
        if (it.owner && !alive(it.owner)) continue;
        // An interrupt leaves no trace: callFar restores the registers, the rest is done here.
        Cpu& c = me->cpu;
        const u32 flags = c.flags();
        const Fpu fpu = *c.fpu;
        c.iflag = true;
        c.tf = false;
        try {
            run(it, it.owner && it.owner != me);
        } catch (GuestFault&) {
            c.setFlags(flags);
            throw;
        }
        c.setFlags(flags);
        *c.fpu = fpu;
    }
}
}  // namespace

bool silent() {
    static const bool s = [] { const char* e = getenv("MACWIN3_NOSOUND"); return e && *e && *e != '0'; }();
    return s;
}

Job at(Clock::time_point when, std::function<void()> fn) {
    std::lock_guard<std::mutex> lk(g_mu);
    startLocked();
    Job id = g_nextJob++;
    auto it = g_jobs.emplace(when, JobEntry{id, std::move(fn)});
    if (it == g_jobs.begin()) g_cv.notify_one();
    return id;
}
void cancel(Job j) {
    if (!j) return;
    std::function<void()> dead;                    // destroyed after the lock is released
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto it = g_jobs.begin(); it != g_jobs.end(); ++it)
        if (it->second.id == j) { dead = std::move(it->second.fn); g_jobs.erase(it); return; }
}

void post(Task* owner, std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        startLocked();
        g_items.push_back({owner, Clock::now(), std::move(fn)});
        g_cv.notify_one();
    }
    sched::raiseInterrupt(owner);
}

bool inCallback() { return tl_depth > 0; }

void initService() { sched::onInterrupt(serve); }

// ---- calling the program -------------------------------------------------------------------------
u32 callGuest(FarPtr proc, const api::Args& args, HINST16 ds) {
    if (!proc) return 0;
    if (!mem::valid(proc) && !api::isHostEntry(proc)) {
        WARN("mmsys", "callback address %04x:%04x is not valid any more", proc.sel(), proc.off());
        return 0;
    }
    Cpu& c = cpu();
    api::CallOpts o;
    o.ax = ds;
    if (c.sp() >= 0x300 && mem::valid(FarPtr(c.ss(), u16(c.sp() - 0x300)), 0x300, true)) return api::callFar(proc, args, o);
    // The interrupted program is short of stack space (or has just switched stacks): lend it some.
    const u16 ss = c.ss();
    const u32 sp = c.gpr[R_SP];
    struct Restore { Cpu& c; u16 ss; u32 sp; ~Restore() { c.sel[S_SS] = ss; c.gpr[R_SP] = sp; c.refreshSegs(); } };
    api::Scratch stack(0x2000u);
    Restore r{c, ss, sp};
    c.loadSeg(S_SS, stack.ptr().sel());
    c.sp(0x1FF0);
    return api::callFar(proc, args, o);
}

bool notify(const Callback& cb, u16 msg, u16 device, u32 p1, u32 p2) {
    switch (cb.flags & CALLBACK_TYPEMASK) {
    case CALLBACK_WINDOW: return user::postMsg(u16(cb.target), msg, device, p1);
    case CALLBACK_TASK: {
        FarPtr post = api::lookup("USER", u16(116));              // PostAppMessage
        return post && api::callFar(post, api::Args().w(u16(cb.target)).w(msg).w(device).d(p1), {.ax = 0, .setDS = false});
    }
    case CALLBACK_FUNCTION:
        callGuest(FarPtr(cb.target), api::Args().w(device).w(msg).d(cb.instance).d(p1).d(p2), cb.ds);
        return true;
    default: return true;
    }
}
bool validCallback(const Callback& cb) {
    switch (cb.flags & CALLBACK_TYPEMASK) {
    case CALLBACK_NULL: return true;
    case CALLBACK_WINDOW: return !u16(cb.target) || user::wnd(u16(cb.target)) != nullptr;
    case CALLBACK_TASK: return sched::find(u16(cb.target)) != nullptr;
    case CALLBACK_FUNCTION: return mem::valid(FarPtr(cb.target)) || api::isHostEntry(FarPtr(cb.target));
    }
    return false;
}

u16 newHandle(u16 kind) {
    // Handles are unlike device ids (small numbers, 0xFFFF) and unlike each other, so mixing them up is noticed.
    static u16 n = 0;
    n = u16((n + 1) & 0x3FF);
    return u16(kind | n << 2);
}
}  // namespace mm
