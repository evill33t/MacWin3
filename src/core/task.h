// Cooperative Win16 tasks. Each task has its own host thread, but only the thread holding the single
// "guest baton" may run guest code or touch KERNEL/USER/GDI state, so none of that state needs locks.
// The AppKit main thread never holds the baton: it talks to the guest through input queues
// (platform.h: hostevents) and the guest talks to it through mainexec.
#pragma once
#include <atomic>
#include <chrono>
#include <deque>
#include <exception>

#include "core/api.h"

struct Module;

struct Task {
    HTASK16 h = 0;            // selector of the guest-visible TDB
    HINST16 hInst = 0;        // DGROUP selector
    HINST16 hPrev = 0;
    Module* module = nullptr;
    u16 psp = 0;              // PSP selector; command tail at 80h, environment selector at 2Ch
    u16 env = 0;
    std::string cmdLine;      // cp1252
    u16 cmdShow = 1;
    HTASK16 parent = 0;
    Cpu cpu;

    // DOS state
    u8 curDrive = 2;                      // 0=A
    std::string curDir[26];               // "WINDOWS\\SYSTEM" (no leading slash)
    FarPtr dta;
    u16 errorMode = 0;
    u16 lastDosError = 0;

    int callDepth = 0;
    std::shared_ptr<void> user;           // USER per-task data (message queue), owned by src/user
    std::atomic<bool> terminating{false};
    bool ending = false;                  // the clean-up after its end has begun: there is nothing left to terminate
    u16 exitCode = 0;
    u16 expWinVer = 0x030A;
    std::shared_ptr<void> threadState;    // owned by task.cpp
};

// Unwinds the task thread to its base; thrown by FatalExit/INT 21h AH=4Ch/task death.
struct TaskExit { u16 code = 0; };

namespace sched {
using Clock = std::chrono::steady_clock;

Task* cur();                              // running task (nullptr on the main thread)
// The list of tasks. Like all guest state it is only for the holder of the baton, and it stays as it is until
// that task waits, yields or creates a task itself: copy it to do one of these for every task.
Task* find(HTASK16 h);
const std::vector<Task*>& all();

// Creates a task suspended in "ready" state; body runs on the new thread while holding the baton.
Task* create(std::function<void(Task&)> body);
// Blocks the calling (main or test) thread until every task has ended.
void waitAll();
bool anyAlive();
// No task runs or wants to run: all of them sleep. Any thread.
bool resting();

// Give other ready tasks a turn; returns quickly if there are none.
void yield();
// Releases the baton and sleeps until wake(task)/wakeAll() or the deadline. Spurious wakeups are
// allowed: callers loop and re-check. Returns false on timeout.
bool wait(std::optional<Clock::time_point> deadline = {});
void wake(Task* t);                       // any thread
void wakeAll();                           // any thread
// Directed handoff used by inter-task SendMessage: make t run next.
void yieldTo(Task* t);
// Runs a short blocking host operation with the baton released. The task has it again afterwards, also when fn
// throws. Nothing sent to the task is answered meanwhile, so other programs may hang until fn is done.
void blocking(const std::function<void()>& fn);
// The same for operations that last until the user has done something: a panel, a message box, a menu. start sets
// it going and returns; the operation calls finish at its end, from any thread, as the last thing it does. Until
// then the task sleeps, but it answers the messages other programs send it, as it would in the message loop of a
// Windows dialog box. When the task is ended meanwhile, or Throws out of such a message, that takes effect after
// finish: the operation may use what lives on the stack of the caller.
//
// serve makes the task do more than that meanwhile. It handles one thing and returns true, or returns false when there
// is nothing to do; until is then the time to ask again if nothing wakes the task earlier. cancel asks the operation
// to come to its end early, because the task has to leave.
using Serve = std::function<bool(std::optional<Clock::time_point>& until)>;
void awaitHost(const std::function<void(std::function<void()> finish)>& start, const Serve& serve = {},
               const std::function<void()>& cancel = {});
void onAwait(std::function<void()> answer);       // what a task in awaitHost without serve does whenever it is woken

// "Interrupts": work that host threads (multimedia timers, audio) want done in guest context. raiseInterrupt
// makes the handler run soon with the baton held: on t if it is waiting, otherwise on the next task that
// waits, yields or, in guest code, takes a branch (cpu.poll; inGuestCode = true). The handler may call guest
// code; it must tolerate nesting.
void onInterrupt(std::function<void(bool inGuestCode)> handler);
void raiseInterrupt(Task* t);             // any thread; t may be stale or null
void serviceInterrupts(bool inGuestCode); // used by cpuPoll

// Runs on the task that is about to release the baton (in = false) and again when it has it back. Null
// removes it. The handler may call guest code.
void onSwitch(std::function<void(bool in)> handler);

// Cleanup hooks, run on the dying task with the baton, in the order they were registered. One that throws is cut
// short, the others still run. terminate() leaves a task alone that has got this far.
void onTaskExit(std::function<void(Task&)> cb);
// One step of such a hook that may run code of a program or driver: what it throws is logged and does not keep the
// steps after it from running; they find the registers as this one did. Returns false in that case.
bool cleanupStep(const char* what, const std::function<void()>& step);
// Called on the faulting task (baton held) before it is torn down.
void onTaskFault(std::function<void(Task&, const GuestFault&)> cb);
void terminate(Task* t);                          // any thread: ends t at its next poll/wait
u32 ticks();                                      // GetTickCount: ms since "Windows start"
}  // namespace sched

// Work that must run on the AppKit main thread. In headless mode it runs inline.
namespace mainexec {
void run(const std::function<void()>& fn);        // sync; safe while main waits for the guest
void post(std::function<void()> fn);              // async, ordered
bool isMain();
using Runner = std::function<void(std::function<void()>, bool sync)>;
void install(Runner r);                           // by the mac platform
}
