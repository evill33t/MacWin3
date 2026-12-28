#include "core/task.h"

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "common/log.h"

namespace {
struct TaskThread {
    std::condition_variable cv;
    bool signaled = false;
    bool inReady = false;
    bool asleep = false;                 // in wait(), without the baton: it can be handed over directly
    pthread_t thread{};
    std::function<void(Task&)> body;
};

std::mutex g_mu;
Task* g_owner = nullptr;                 // holder of the baton
std::deque<Task*> g_ready;               // waiting for the baton, FIFO
// Changed with g_mu held and only by the holder of the baton, or while nobody has it: the holder reads the list
// without a lock. Other threads that create tasks (multimedia service, main thread) leave them in g_newborn.
std::vector<Task*> g_tasks;
std::vector<Task*> g_newborn;
std::condition_variable g_doneCv;
std::vector<std::function<void(Task&)>> g_exitHooks;
std::function<void(Task&, const GuestFault&)> g_faultHook;
std::function<void(bool)> g_irqHandler;
std::function<void(bool)> g_switchHook;  // used and changed with the baton held
std::function<void()> g_awaitHook;
std::atomic<bool> g_irqPending{false};   // set with g_mu held
thread_local Task* tl_cur = nullptr;
// "Windows start". GetTickCount never begins near 0, nor at the same value twice: games seed their random
// numbers with it.
const auto g_start = sched::Clock::now() - std::chrono::minutes(7) -
    std::chrono::milliseconds(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() % 3600000);

TaskThread& ts(Task* t) { return *static_cast<TaskThread*>(t->threadState.get()); }

// Gives a free baton to the first in line.
// Every new task is in g_ready, so g_newborn has something in it only while somebody holds the baton; the task gets
// its turn from here and nowhere else, and is in the list by then. That also means that functions which walk
// through g_tasks may call signalLocked: a free baton with tasks still to be adopted does not exist.
void dispatchLocked() {
    if (g_owner) return;
    g_tasks.insert(g_tasks.end(), g_newborn.begin(), g_newborn.end());
    g_newborn.clear();
    if (g_ready.empty()) return;
    g_owner = g_ready.front();
    g_ready.pop_front();
    ts(g_owner).inReady = false;
    ts(g_owner).cv.notify_all();
}
bool aliveLocked(Task* t) {
    auto in = [&](const std::vector<Task*>& v) { return std::find(v.begin(), v.end(), t) != v.end(); };
    return in(g_tasks) || in(g_newborn);
}
void enqueueLocked(Task* t, bool front = false) {
    if (ts(t).inReady) return;
    ts(t).inReady = true;
    if (front) g_ready.push_front(t); else g_ready.push_back(t);
}
// A sleeping task joins the ready queue here, not when its thread gets round to it: a Yield right after
// PostAppMessage must find it there and give it its turn.
void signalLocked(Task* t) {
    ts(t).signaled = true;
    // Not twice: the owner in the queue would hand the baton to itself when it goes to sleep next.
    if (ts(t).asleep && g_owner != t) { enqueueLocked(t); dispatchLocked(); }
    ts(t).cv.notify_all();
}
void acquireLocked(std::unique_lock<std::mutex>& lk, Task* t) {
    if (g_owner == t) return;            // handed over while it slept
    enqueueLocked(t);
    dispatchLocked();
    ts(t).cv.wait(lk, [&] { return g_owner == t; });
}
void releaseLocked() { g_owner = nullptr; dispatchLocked(); }

// Runs fn on the thread of t without the baton. t gets it back even when fn throws: whoever handles that goes on
// with guest state. A wake-up that comes meanwhile is not lost, t is not asleep: signalLocked then only sets
// `signaled`, which the next wait() finds. For the same reason nobody else puts t into the ready queue or hands
// it the baton before it asks for it here, so it cannot be there twice.
void withoutBaton(Task* t, const std::function<void()>& fn) {
    struct Back {
        Task* t;
        ~Back() { std::unique_lock<std::mutex> lk(g_mu); acquireLocked(lk, t); }
    } back{t};
    { std::lock_guard<std::mutex> lk(g_mu); releaseLocked(); }
    fn();
}

void runTask(Task* t) {
    try {
        ts(t).body(*t);
    } catch (TaskExit& e) {
        t->exitCode = e.code;
    } catch (GuestFault& f) {
        if (g_faultHook) { try { g_faultHook(*t, f); } catch (...) {} }
        else WARN("task", "guest fault %04x:%04x %s", f.sel, f.off, f.what.c_str());
        t->exitCode = 0xFFFF;
    } catch (api::GuestThrow&) {
        WARN("task", "Throw to a frame that no longer exists");
        t->exitCode = 0xFFFF;
    } catch (std::exception& e) {
        WARN("task", "internal error: %s", e.what());
        t->exitCode = 0xFFFF;
    }
    {
        // The hooks may run guest code and wait for other tasks. Neither must be cut short, or the rest of the hook
        // would not happen: from here on terminate() has no effect either.
        std::lock_guard<std::mutex> lk(g_mu);
        t->ending = true;
        t->terminating = false;
    }
    for (auto& h : g_exitHooks) sched::cleanupStep("exit hook", [&] { h(*t); });
}

void* threadMain(void* arg) {
    Task* t = static_cast<Task*>(arg);
    tl_cur = t;
    pthread_setname_np("win16 task");
    {
        std::unique_lock<std::mutex> lk(g_mu);
        ts(t).cv.wait(lk, [&] { return g_owner == t; });
    }
    runTask(t);
    std::unique_lock<std::mutex> lk(g_mu);
    std::erase(g_tasks, t);
    releaseLocked();
    for (Task* o : g_tasks) signalLocked(o);  // peers may be waiting on us
    g_doneCv.notify_all();
    // The Task object is leaked on purpose: other code may still hold a pointer for diagnostics.
    return nullptr;
}
}  // namespace

namespace sched {

Task* cur() { return tl_cur; }
const std::vector<Task*>& all() { return g_tasks; }
Task* find(HTASK16 h) {
    for (Task* t : g_tasks) if (t->h == h) return t;
    return nullptr;
}

Task* create(std::function<void(Task&)> body) {
    Task* t = new Task();
    auto st = std::make_shared<TaskThread>();
    st->body = std::move(body);
    t->threadState = st;
    std::unique_lock<std::mutex> lk(g_mu);       // the new thread stops at it until everything is in place
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 64u << 20);  // window procedures nest through the interpreter
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&st->thread, &a, threadMain, t) != 0) {
        pthread_attr_destroy(&a);
        return nullptr;
    }
    pthread_attr_destroy(&a);
    (g_owner && g_owner == tl_cur ? g_tasks : g_newborn).push_back(t);
    enqueueLocked(t);
    dispatchLocked();
    return t;
}

void waitAll() { std::unique_lock<std::mutex> lk(g_mu); g_doneCv.wait(lk, [] { return g_tasks.empty(); }); }
bool anyAlive() { std::lock_guard<std::mutex> lk(g_mu); return !g_tasks.empty(); }
bool resting() { std::lock_guard<std::mutex> lk(g_mu); return !g_owner && g_ready.empty(); }

static void checkTerminate(Task* t) { if (t->terminating) throw TaskExit{t->exitCode}; }
void onSwitch(std::function<void(bool)> handler) { g_switchHook = std::move(handler); }
static void switching(bool in) { if (g_switchHook) { auto hook = g_switchHook; hook(in); } }

void yield() {
    Task* t = tl_cur;
    if (!t) return;
    checkTerminate(t);
    serviceInterrupts(false);
    { std::lock_guard<std::mutex> lk(g_mu); if (g_ready.empty()) return; }
    switching(false);
    {
        std::unique_lock<std::mutex> lk(g_mu);
        enqueueLocked(t);
        g_owner = nullptr;
        dispatchLocked();
        ts(t).cv.wait(lk, [&] { return g_owner == t; });
    }
    switching(true);
}

void yieldTo(Task* other) {
    Task* t = tl_cur;
    if (!t || !other || other == t) return;
    checkTerminate(t);
    serviceInterrupts(false);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (std::find(g_tasks.begin(), g_tasks.end(), other) == g_tasks.end()) return;
        ts(other).signaled = true;
        if (!ts(other).inReady && !ts(other).asleep) other = nullptr;      // busy with something on the host
    }
    if (!other) { yield(); return; }
    switching(false);
    {
        // Nobody else gets a turn in between: a program that lists windows and asks each for its title counts on
        // the order staying the same.
        std::unique_lock<std::mutex> lk(g_mu);
        TaskThread& o = ts(other);
        if (o.inReady) { std::erase(g_ready, other); o.inReady = false; }
        else if (!o.asleep) other = nullptr;
        enqueueLocked(t);
        g_owner = other;
        if (other) o.cv.notify_all();
        else dispatchLocked();
        ts(t).cv.wait(lk, [&] { return g_owner == t; });
    }
    switching(true);
}

bool wait(std::optional<Clock::time_point> deadline) {
    Task* t = tl_cur;
    checkTerminate(t);
    serviceInterrupts(false);
    switching(false);
    TaskThread& s = ts(t);
    std::unique_lock<std::mutex> lk(g_mu);
    bool ok = true;
    if (!s.signaled && !g_irqPending) {
        releaseLocked();
        s.asleep = true;
        if (deadline) ok = s.cv.wait_until(lk, *deadline, [&] { return s.signaled; });
        else s.cv.wait(lk, [&] { return s.signaled; });
        s.asleep = s.signaled = false;
        acquireLocked(lk, t);
    } else {
        s.signaled = false;
        if (!g_ready.empty()) { enqueueLocked(t); releaseLocked(); s.cv.wait(lk, [&] { return g_owner == t; }); }
    }
    lk.unlock();
    checkTerminate(t);
    switching(true);
    serviceInterrupts(false);
    return ok;
}

void onInterrupt(std::function<void(bool)> handler) { g_irqHandler = std::move(handler); }
void raiseInterrupt(Task* t) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_tasks.empty()) return;
    g_irqPending = true;
    if (g_owner) g_owner->cpu.poll = true;
    if (std::find(g_tasks.begin(), g_tasks.end(), t) == g_tasks.end()) t = g_tasks.front();
    if (t != g_owner) signalLocked(t);
}
void serviceInterrupts(bool inGuestCode) {
    if (!g_irqPending.exchange(false)) return;
    if (g_irqHandler) g_irqHandler(inGuestCode);
}

void wake(Task* t) {
    if (!t) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (aliveLocked(t)) signalLocked(t);
}
void wakeAll() {
    std::lock_guard<std::mutex> lk(g_mu);
    for (Task* t : g_tasks) signalLocked(t);
}

void blocking(const std::function<void()>& fn) {
    Task* t = tl_cur;
    if (!t) { fn(); return; }
    withoutBaton(t, fn);
    checkTerminate(t);
}

void onAwait(std::function<void()> answer) { g_awaitHook = std::move(answer); }
void awaitHost(const std::function<void(std::function<void()>)>& start, const Serve& serve, const std::function<void()>& cancel) {
    Task* t = tl_cur;
    struct Answer { std::mutex mu; std::condition_variable cv; bool there = false; };
    auto a = std::make_shared<Answer>();         // finish may still be on its way out when we are gone
    start([a, t] {
        { std::lock_guard<std::mutex> lk(a->mu); a->there = true; a->cv.notify_all(); }
        wake(t);
    });
    auto there = [&] { std::lock_guard<std::mutex> lk(a->mu); return a->there; };
    auto sleep = [&] { std::unique_lock<std::mutex> lk(a->mu); a->cv.wait(lk, [&] { return a->there; }); };
    if (!t) { sleep(); return; }
    std::exception_ptr left;
    try {
        // `there` is set before wake(), and looked at after everything that may have used up a wake-up (the answers
        // wait themselves). So either it is seen here, or the wake-up is still to come or noted, and wait() returns.
        while (!there()) {
            std::optional<Clock::time_point> until;
            if (serve) { if (serve(until)) continue; }
            else if (g_awaitHook) g_awaitHook();
            if (!there()) wait(until);
        }
    } catch (...) {
        left = std::current_exception();
    }
    if (!left) return;
    if (cancel) cancel();
    withoutBaton(t, sleep);
    std::rethrow_exception(left);
}

void onTaskExit(std::function<void(Task&)> cb) { g_exitHooks.push_back(std::move(cb)); }
bool cleanupStep(const char* what, const std::function<void()>& step) {
    // The steps after this one call program code as well, and a stack overflow, for example, has left them no stack.
    std::optional<api::SavedRegs> regs;
    if (tl_cur) regs.emplace();
    try { step(); return true; }
    catch (TaskExit&) {}
    catch (GuestFault& f) { WARN("task", "fault in %s: %s", what, f.what.c_str()); }
    catch (api::GuestThrow&) { WARN("task", "Throw in %s to a frame that no longer exists", what); }
    catch (std::exception& e) { WARN("task", "%s: %s", what, e.what()); }
    if (regs) regs->restore();
    return false;
}
void onTaskFault(std::function<void(Task&, const GuestFault&)> cb) { g_faultHook = std::move(cb); }
void terminate(Task* t) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!aliveLocked(t) || t->ending) return;
    t->terminating = true;
    t->cpu.poll = true;
    signalLocked(t);
}
u32 ticks() { return u32(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_start).count()); }

}  // namespace sched

namespace mainexec {
static Runner g_runner;
static std::thread::id g_mainId = std::this_thread::get_id();
bool isMain() { return std::this_thread::get_id() == g_mainId; }
void install(Runner r) { g_runner = std::move(r); }
void run(const std::function<void()>& fn) { if (!g_runner || isMain()) fn(); else g_runner(fn, true); }
void post(std::function<void()> fn) { if (!g_runner) fn(); else g_runner(std::move(fn), false); }
}  // namespace mainexec
