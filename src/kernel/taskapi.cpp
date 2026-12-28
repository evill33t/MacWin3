// Tasks: program start and exit, the task functions of KERNEL, procedure instances, Catch/Throw and the
// report for programs that fault.
#include <atomic>
#include <condition_variable>
#include <mutex>

#include "core/disasm.h"
#include "kernel/kernel_internal.h"
#include "platform/mainwait.h"
#include "platform/platform.h"

using namespace win16;

namespace kernel {
namespace {

std::map<Task*, KTask> g_ktasks;

// ==================================================================================================
// Procedure instances
// ==================================================================================================
// A thunk is "mov ax, DGROUP / jmp far procedure"; exported functions then load DS from AX.
struct Thunk { FarPtr proc; HINST16 inst = 0; int refs = 0; };
constexpr u32 kThunkSize = 8, kThunksPerSegment = 512;
std::map<u32, Thunk> g_thunks;                    // by thunk address
std::deque<u32> g_freeThunks;                     // reused oldest first, so late calls still hit the old code

FarPtr newThunk() {
    if (g_freeThunks.size() < 64) {
        u16 h = globalAllocEx(GMEM_FIXED, kThunkSize * kThunksPerSegment, kSystemOwner, mem::kPresent | mem::kCode);
        if (GBlock* b = blockFrom(h)) {
            b->pinned = true;
            for (u32 i = 0; i < kThunksPerSegment; i++) g_freeThunks.push_back(FarPtr(b->sel, u16(i * kThunkSize)).v);
        }
    }
    if (g_freeThunks.empty()) return {};
    FarPtr p(g_freeThunks.front());
    g_freeThunks.pop_front();
    return p;
}

}  // namespace

FarPtr makeProcInstance(FarPtr proc, HINST16 hInst) {
    if (!proc.sel()) return proc;
    if (api::isHostEntry(proc) || g_thunks.count(proc.v)) return proc;
    if (!hInst) hInst = cpu().ds();
    // Functions of a library load their own data segment; the thunk would add nothing.
    Module* m = moduleFrom(hInst);
    if (m && m->isDll && segmentOf(proc.sel()).module == m) return proc;
    if (GBlock* b = blockFrom(hInst)) hInst = b->sel;
    for (auto& [at, t] : g_thunks) if (t.proc == proc && t.inst == hInst) { t.refs++; return FarPtr(at); }
    FarPtr p = newThunk();
    if (!p || !mem::valid(p, kThunkSize)) return {};
    u8* c = mem::ptr(p, kThunkSize);
    c[0] = 0xB8; c[1] = u8(hInst); c[2] = u8(hInst >> 8);
    c[3] = 0xEA; std::memcpy(c + 4, &proc.v, 4);
    g_thunks[p.v] = {proc, hInst, 1};
    return p;
}
void freeProcInstance(FarPtr p) {
    auto it = g_thunks.find(p.v);
    if (it == g_thunks.end() || --it->second.refs > 0) return;
    g_thunks.erase(it);
    g_freeThunks.push_back(p.v);
}
void freeProcInstances(HINST16 inst) {
    for (auto it = g_thunks.begin(); it != g_thunks.end();) {
        if (it->second.inst == inst) { g_freeThunks.push_back(it->first); it = g_thunks.erase(it); }
        else ++it;
    }
}

// ==================================================================================================
// Start and end of a program
// ==================================================================================================
KTask& ktask(Task* t) {
    KTask& k = g_ktasks[t];
    k.task = t;
    return k;
}

void terminateTask(u16 code) { throw TaskExit{code}; }

void taskMessage(const std::string& title, const std::string& body) {
    Task* t = sched::cur();
    if (t && (t->errorMode & SEM_NOOPENFILEERRORBOX)) {
        LOG("task", "suppressed message: %s: %s", title.c_str(), body.c_str());
        return;
    }
    MessageBoxReq r;
    r.title = text::toUtf8(title);
    r.text = text::toUtf8(body);
    r.type = MB_OK | MB_ICONHAND | MB_SYSTEMMODAL;
    if (platform().messageBox(r)) return;
    // The platform has no panel of its own (scripted runs): use the emulated one if it can work.
    FarPtr mb = api::lookup("USER", u16(1));
    if (t && mb && mem::valid(FarPtr(t->cpu.ss(), 0), 2, true) && t->cpu.sp() > 0x200) {
        api::Scratch a(body), b(title);
        api::callFar(mb, api::Args().w(0).p(a).p(b).w(r.type));
    } else {
        WARN("task", "%s: %s", title.c_str(), body.c_str());
    }
}

namespace {

constexpr u16 kPspOffset = 0x100, kPspSize = 0x200;   // the PSP follows the TDB; room for long command lines
constexpr u16 kCmdMax = kPspSize - 0x81 - 2;

// The parent may be terminated while its child is still loading.
bool alive(const Task* t) {
    for (const Task* o : sched::all()) if (o == t) return true;
    return false;
}

struct StartInfo {
    std::string path, args;
    u16 show = 1, env = 0;
    bool waitForInit = true;
    Task* parent = nullptr;
    u16 result = 0;
    std::atomic<bool> done{false};
    std::mutex mu;
    std::condition_variable cv;

    void finish(u16 r) {
        if (done) return;
        result = r;
        { std::lock_guard<std::mutex> lk(mu); done = true; }
        cv.notify_all();
        mainexecWake();
        if (parent && alive(parent)) sched::wake(parent);
    }
};

std::string defaultEnvironment() {
    const std::string win = vfs::windowsDir(), sys = vfs::systemDir();
    std::string e;
    for (const std::string& s : std::vector<std::string>{"COMSPEC=C:\\COMMAND.COM", "PATH=" + win + ";" + sys, "PROMPT=$P$G",
                                                         "TEMP=" + win + "\\TEMP", "TMP=" + win + "\\TEMP", "windir=" + win}) {
        e += s;
        e += '\0';
    }
    return e;
}
std::string environmentOf(u16 sel) {               // "A=1\0B=2\0"
    std::string e;
    if (!mem::valid(FarPtr(sel, 0))) return e;
    const u32 limit = mem::desc(sel).limit;
    const char* p = reinterpret_cast<const char*>(mem::g_arena + mem::desc(sel).base);
    for (u32 at = 0; at <= limit && p[at];) {
        size_t n = strnlen(p + at, limit + 1 - at);
        e.append(p + at, n);
        e += '\0';
        at += u32(n) + 1;
    }
    return e;
}

void setEnvironment(Task& t, std::string vars) {
    std::string prog = t.module ? t.module->dosPath : "";
    if (vars.empty()) vars += '\0';
    vars += '\0';
    vars += '\1';
    vars += '\0';
    vars += prog;
    vars += '\0';
    if (vars.size() > 0xFFF0) vars.resize(0xFFF0);
    u16 h = globalAllocEx(GMEM_FIXED, u32(vars.size()), t.h, mem::kPresent | mem::kWritable);
    if (!h) return;
    std::memcpy(mem::g_arena + mem::desc(h).base, vars.data(), vars.size());
    t.env = h;
    if (t.psp) mem::wr16(FarPtr(t.psp, 0x2C), h);
}

// Task database and program segment prefix, laid out as in Windows 3.1 (the PSP is part of the TDB).
bool createTdb(Task& t, KTask& k) {
    // Below 1 MB like in Windows: tools find the owner of an open file by the paragraph of its PSP.
    u16 h = globalDosAllocEx(kPspOffset + kPspSize, kSystemOwner);
    if (!h) h = globalAllocEx(GMEM_FIXED, kPspOffset + kPspSize, kSystemOwner, mem::kPresent | mem::kWritable);
    if (!h) return false;
    GBlock* b = blockFrom(h);
    b->owner = h;
    b->pinned = true;
    t.h = h;
    t.psp = mem::allocSelectors(1);
    if (!t.psp) return false;
    k.ownedSelectors.push_back(t.psp);
    mem::setDescriptor(t.psp, b->base + kPspOffset, kPspSize - 1, mem::kPresent | mem::kWritable);

    FarPtr d(h, 0), p(t.psp, 0);
    mem::wr16(d + 0x06, 1);                        // the start event
    mem::wr16(d + 0x0C, h);
    mem::wr16(d + 0x14, 0);
    mem::wr16(d + 0x60, t.psp);
    mem::wrFar(d + 0x62, FarPtr(t.psp, 0x80));
    mem::wr16(d + 0xFA, 0x4454);                   // "TD"
    t.dta = FarPtr(t.psp, 0x80);

    mem::wr16(p, 0x20CD);                          // INT 20h
    mem::wr16(p + 0x02, 0xA000);                   // end of memory, in paragraphs
    static const u8 kDispatch[] = {0x9A, 0xF0, 0xFE, 0x1D, 0xF0};
    std::memcpy(mem::ptr(p + 0x05, 5), kDispatch, 5);
    mem::wr16(p + 0x16, t.parent && sched::find(t.parent) ? sched::find(t.parent)->psp : t.psp);
    std::memset(mem::ptr(p + 0x18, 20), 0xFF, 20);
    mem::wr16(p + 0x32, 20);
    mem::wrFar(p + 0x34, FarPtr(t.psp, 0x18));
    mem::wr32(p + 0x38, 0xFFFFFFFF);
    static const u8 kInt21[] = {0xCD, 0x21, 0xCB};
    std::memcpy(mem::ptr(p + 0x50, 3), kInt21, 3);
    std::memset(mem::ptr(p + 0x5D, 11), ' ', 11);
    std::memset(mem::ptr(p + 0x6D, 11), ' ', 11);
    return true;
}

void completeTdb(Task& t, const KTask& k) {
    FarPtr d(t.h, 0), p(t.psp, 0);
    mem::wr16(d + 0x02, k.sp);
    mem::wr16(d + 0x04, k.ss);
    mem::wr16(d + 0x0E, t.hPrev);
    mem::wr16(d + 0x16, t.errorMode);
    mem::wr16(d + 0x18, t.expWinVer);
    mem::wr16(d + 0x1C, t.hInst);
    mem::wr16(d + 0x1E, t.module->h);
    mem::wr16(d + 0x20, k.queue);
    mem::wr16(d + 0x22, t.parent);
    mem::wr8(d + 0x66, u8(0x80 | t.curDrive));
    std::string dir = "\\" + t.curDir[t.curDrive];
    mem::putStr(d + 0x67, dir, 65);
    mem::wr16(d + 0xA8, t.cmdShow);
    char nm[8] = {};
    std::memcpy(nm, t.module->name.data(), std::min<size_t>(8, t.module->name.size()));
    std::memcpy(mem::ptr(d + 0xF2, 8), nm, 8);

    // Command tail: count, text, terminator. Windows programs read it as a C string, DOS run-time
    // libraries up to the carriage return.
    std::string tail = t.cmdLine.substr(0, kCmdMax);
    mem::wr8(p + 0x80, u8(std::min<size_t>(tail.size(), 126)));
    std::memcpy(mem::ptr(p + 0x81, u32(tail.size() + 2)), (tail + '\0' + '\r').data(), tail.size() + 2);
    FarPtr prev;
    for (Task* o : sched::all()) if (o != &t && o->h && mem::valid(FarPtr(o->h, 0), 2)) prev = FarPtr(o->h, 0);
    if (prev) mem::wr16(prev, t.h);
}

std::optional<std::string> locateProgram(const std::string& name) {
    std::string n = name;
    if (extension(n).empty()) n += ".EXE";
    return vfs::searchPath(n);
}

u16 firstStack(Module* mp, KTask& k, HINST16 hInst) {
    Mod& m = *mod(mp);
    const bool inDgroup = m.autoDataSeg && (!m.ssSeg || m.ssSeg == m.autoDataSeg);
    if (inDgroup) {
        k.ss = hInst;
        u32 sp = m.ssSeg && m.spOff ? m.spOff : u32(m.staticSize) + m.stackSize;
        k.sp = u16(std::min<u32>(sp, 0xFFFE) & ~1u);
        k.heapStart = std::max<u16>(k.sp, m.staticSize);
    } else {
        if (!m.ssSeg) return 11;
        k.ss = m.segs[m.ssSeg - 1].sel;
        u32 size = std::min<u32>(mem::desc(k.ss).limit + 1, 0xFFFE);
        k.sp = u16((m.spOff ? std::min<u32>(m.spOff, size) : size) & ~1u);
        k.heapStart = m.staticSize;
    }
    k.stackSize = std::min<u16>(m.stackSize ? m.stackSize : u16(0x1000), k.sp);
    k.heapSize = m.heapSize;
    return 0;
}

void loadProgramInto(Task& t, KTask& k, StartInfo& si, std::string& problem) {
    if (!createTdb(t, k)) return si.finish(8);
    std::optional<std::string> path = locateProgram(si.path);
    if (!path) return si.finish(2);
    const std::string dir = dirName(*path);
    if (!si.parent && dir.size() >= 2 && dir[1] == ':') {
        // The first program starts in its own folder, like an icon in Program Manager.
        t.curDrive = u8(text::upper(u8(dir[0])) - 'A');
        if (t.curDrive < 26) t.curDir[t.curDrive] = dir.size() > 3 ? dir.substr(3) : "";
        else t.curDrive = 2;
    }
    LoadError err{0, ""};
    Module* m = loadProgram(*path, err);
    if (!m) {
        t.module = nullptr;
        problem = err.code == 2 ? "Cannot find " + err.detail + ", which " + baseName(*path) + " needs to run." : err.detail;
        return si.finish(err.code);
    }
    t.module = m;
    t.expWinVer = m->expVer;
    HINST16 prev = 0;
    HINST16 inst = m->csSeg ? addInstance(m, prev, err) : u16(0);
    u16 bad = !inst ? (err.code ? err.code : u16(11)) : firstStack(m, k, inst);
    if (bad) {
        t.module = nullptr;
        freeModule(m);
        return si.finish(bad);
    }
    t.hInst = inst;
    t.hPrev = prev;
    std::string vars = si.env ? environmentOf(si.env) : si.parent && alive(si.parent) && si.parent->env ? environmentOf(si.parent->env) : defaultEnvironment();
    setEnvironment(t, vars);
    completeTdb(t, k);
    LOG("task", "task %04x: %s hInst=%04x hPrev=%04x stack %04x:%04x cmd \"%s\"", t.h, m->dosPath.c_str(), inst, prev, k.ss, k.sp, t.cmdLine.c_str());
    si.finish(inst);
}

void taskMain(Task& t, StartInfo& si) {
    struct Finally { StartInfo& s; ~Finally() { s.finish(8); } } guard{si};   // never leave the caller waiting
    KTask& k = ktask(&t);
    t.cmdLine = si.args;
    t.cmdShow = si.show;
    std::string problem;
    loadProgramInto(t, k, si, problem);
    Cpu& c = t.cpu;
    if (!t.hInst) {
        LOG("task", "%s: error %u %s", si.path.c_str(), si.result, problem.c_str());
        if (!problem.empty()) taskMessage("Cannot Start Program", problem);
        return;
    }
    if (!si.waitForInit) sched::yield();

    c.loadSeg(S_SS, k.ss);
    c.sp(k.sp);
    const HINST16 dg = mem::valid(FarPtr(t.hInst, 0)) ? t.hInst : k.ss;
    c.loadSeg(S_DS, dg);
    LoadError err{0, ""};
    if (!runInits(t.module, err)) {
        taskMessage("Cannot Start Program", err.detail + " could not be initialised. " + baseName(t.module->dosPath) + " needs it to run.");
        t.exitCode = 0xFF;
        return;
    }
    if (t.module->csSeg) notify(NFY_STARTTASK, FarPtr(t.module->segs[t.module->csSeg - 1].sel, t.module->ipOff).v);
    // Register contents that the start-up code hands to InitTask.
    c.loadSeg(S_SS, k.ss);
    c.sp(k.sp);
    c.loadSeg(S_DS, dg);
    c.loadSeg(S_ES, t.psp);
    c.ax(0); c.dx(0); c.bp(0);
    c.bx(k.stackSize);
    c.cx(k.heapSize);
    c.si(t.hPrev);
    c.di(t.hInst);
    c.df = c.cf = false;
    FarPtr trap = api::returnTrap();
    c.push16(trap.sel());
    c.push16(trap.off());
    c.loadSeg(S_CS, t.module->segs[t.module->csSeg - 1].sel);
    c.eip = t.module->ipOff;
    api::runGuest();
    t.exitCode = c.ax();
}

// First cleanup step: USER and the libraries may still call into the program, so give them a stack.
void resetStack(Task& t) {
    auto it = g_ktasks.find(&t);
    if (it == g_ktasks.end() || !it->second.ss) return;
    KTask& k = it->second;
    if (!mem::valid(FarPtr(k.ss, 0), k.sp, true)) {
        // The program has freed or shrunk the segment of its stack.
        k.spareStack = globalAllocEx(GMEM_FIXED, 0x8000, kSystemOwner, mem::kPresent | mem::kWritable, 0x8000);
        if (!k.spareStack) return;
        k.ss = k.spareStack;
        k.sp = 0x7FF0;
    }
    t.cpu.loadSeg(S_SS, k.ss);
    t.cpu.sp(k.sp);
    t.cpu.bp(0);
    t.cpu.df = false;
    if (t.hInst && mem::valid(FarPtr(t.hInst, 0))) t.cpu.loadSeg(S_DS, t.hInst);
}

// Last cleanup step, after every other module has let go of the task.
void releaseTask(Task& t) {
    auto it = g_ktasks.find(&t);
    if (it == g_ktasks.end()) return;
    LOG("task", "task %04x ends with code %u", t.h, t.exitCode);
    {
        // The program's stack goes away with its data segment, but exit procedures of libraries need one.
        api::Scratch stack(0x8000u);
        t.cpu.loadSeg(S_SS, stack.ptr().sel());
        t.cpu.sp(0x7FF0);
        if (Module* m = t.module) {
            freeProcInstances(t.hInst);
            removeInstance(m, t.hInst);
            // They may end the program once more or fault; the memory of the task has to go all the same.
            sched::cleanupStep("the exit procedures of libraries", [&] { freeModule(m); });
        }
        t.cpu.sel[S_SS] = 0;
    }
    globalFreeOwner(t.h);
    if (it->second.spareStack) globalFreeEx(it->second.spareStack, true);
    for (u16 s : it->second.ownedSelectors) mem::freeSelectors(s, 1);
    t.cpu.refreshSegs();
    g_ktasks.erase(it);
}

u16 startProgram(const std::string& path, const std::string& args, u16 show, bool waitForInit, u16 env) {
    // Registered this late so that it runs after the hooks of all other modules.
    static bool hooked = false;
    if (!hooked) { hooked = true; sched::onTaskExit(releaseTask); }

    auto si = std::make_shared<StartInfo>();
    Task* me = sched::cur();
    si->path = path;
    si->args = args;
    si->show = show;
    si->env = env;
    si->waitForInit = waitForInit;
    si->parent = me;
    Task* t = sched::create([si](Task& nt) {
        if (Task* p = si->parent; p && alive(p)) {
            nt.parent = p->h;
            nt.errorMode = p->errorMode;
            nt.curDrive = p->curDrive;
            for (int i = 0; i < 26; i++) nt.curDir[i] = p->curDir[i];
        }
        taskMain(nt, *si);
    });
    if (!t) return 0;
    if (me) {
        // The new task keeps the baton until it waits for a message, so the caller continues once the
        // program has put up its window, as in Windows.
        while (!si->done) sched::wait();
        return si->result;
    }
    // Loading never needs the user interface, but tasks that are already running may.
    if (mainexec::isMain()) {
        mainexecDrainUntil(sched::Clock::now() + std::chrono::seconds(60), [&] { return si->done.load(); });
    } else {
        std::unique_lock<std::mutex> lk(si->mu);
        si->cv.wait_for(lk, std::chrono::seconds(60), [&] { return si->done.load(); });
    }
    return si->done ? si->result : u16(0);
}

}  // namespace

u16 winExec(const std::string& dosPath, const std::string& cmdLine, u16 cmdShow, bool waitForInit) {
    return startProgram(dosPath, cmdLine, cmdShow, waitForInit, 0);
}

// ==================================================================================================
// Crash report
// ==================================================================================================
namespace {

const char* faultName(GuestFault::Kind k) {
    switch (k) {
        case GuestFault::GP: return "general protection fault";
        case GuestFault::NotPresent: return "segment not present";
        case GuestFault::Stack: return "stack fault";
        case GuestFault::InvalidOpcode: return "invalid instruction";
        case GuestFault::DivideByZero: return "division by zero";
        case GuestFault::Bound: return "array bounds exceeded";
    }
    return "fault";
}

void line(std::string& out, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void line(std::string& out, const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    out += b;
    out += '\n';
}

// Is there a far call right before this address? Used to recognise return addresses.
bool afterFarCall(FarPtr p) {
    const mem::Descriptor& d = mem::desc(p.sel());
    if (!(d.flags & mem::kPresent) || !(d.flags & mem::kCode) || p.off() > d.limit) return false;
    if (d.flags & mem::kHost) return true;
    const u8* c = mem::g_arena + d.base + p.off();
    if (p.off() >= 5 && c[-5] == 0x9A) return true;
    for (int n = 2; n <= 5; n++) if (p.off() >= n && c[-n] == 0xFF && (c[-n + 1] & 0x38) == 0x18) return true;
    return p.off() >= 4 && c[-4] == 0x0E && c[-3] == 0xE8;       // push cs / call near
}

void walkStack(std::string& out, const Cpu& c, FarPtr first) {
    line(out, "Call stack:");
    line(out, "  %s", describeAddress(first).c_str());
    u16 bp = c.bp(), cs = first.sel();
    const u16 ss = c.ss();
    if (api::isHostEntry(first)) {
        // The fault happened in a system function: its caller is on top of the stack.
        FarPtr at(ss, c.sp());
        if (!mem::valid(at, 4)) return;
        FarPtr ret = mem::rdFar(at);
        line(out, "  %s", describeAddress(ret).c_str());
        cs = ret.sel();
    }
    for (int depth = 0; depth < 24; depth++) {
        bp &= u16(~1);
        FarPtr f(ss, bp);
        if (!bp || !mem::valid(f, 6)) break;
        const u16 saved = mem::rd16(f), ip = mem::rd16(f + 2), seg = mem::rd16(f + 4);
        // Windows prologues mark far frames by saving BP+1; other compilers do not bother.
        const bool far = (saved & 1) || afterFarCall(FarPtr(seg, ip));
        if (api::isHostEntry(FarPtr(seg, ip)) && !ip) {
            line(out, "  (called by the system)");           // CS stays: the frame below belongs to a program again
        } else {
            if (far) cs = seg;
            if (!mem::valid(FarPtr(cs, ip)) && !api::isHostEntry(FarPtr(cs, ip))) break;
            line(out, "  %s", describeAddress(FarPtr(cs, ip)).c_str());
        }
        if ((saved & ~1) <= bp) break;
        bp = saved;
    }
}

std::string faultReport(Task& t, const GuestFault& f) {
    const Cpu& c = t.cpu;
    std::string out;
    FarPtr at(c.cs(), u16(c.eip));
    line(out, "%s: %s at %s", t.module ? t.module->name.c_str() : "?", faultName(f.kind), describeAddress(at).c_str());
    if (t.module) line(out, "Program: %s (Windows %u.%u)", t.module->dosPath.c_str(), t.module->expVer >> 8, t.module->expVer & 0xFF);
    line(out, "Cause: %s (%04X:%04X)", f.what.c_str(), f.sel, f.off);
    if (api::isHostEntry(at)) {
        FarPtr sp(c.ss(), c.sp());
        if (mem::valid(sp, 4)) line(out, "Called from: %s", describeAddress(mem::rdFar(sp)).c_str());
    }
    line(out, "%s", "");
    line(out, "AX=%04X BX=%04X CX=%04X DX=%04X SI=%04X DI=%04X BP=%04X SP=%04X", c.ax(), c.bx(), c.cx(), c.dx(), c.si(), c.di(), c.bp(), c.sp());
    line(out, "CS=%04X DS=%04X ES=%04X SS=%04X FS=%04X GS=%04X IP=%04X FL=%04X", c.cs(), c.ds(), c.es(), c.ss(), c.sel[S_FS], c.sel[S_GS],
         u16(c.eip), u16(c.flags()));
    for (auto [nm, s] : {std::pair<const char*, u16>{"CS", c.cs()}, {"DS", c.ds()}, {"ES", c.es()}, {"SS", c.ss()}}) {
        const mem::Descriptor& d = mem::desc(s);
        SegRef r = segmentOf(s);
        std::string who = r.module ? r.module->name + (r.seg ? " segment " + std::to_string(r.seg) : std::string(" module database")) : "";
        if (d.flags & mem::kPresent) line(out, "  %s: limit %05X %s %s", nm, d.limit, d.flags & mem::kCode ? "code" : "data", who.c_str());
        else line(out, "  %s: %s", nm, s ? "invalid" : "null");
    }
    if (!api::isHostEntry(at) && mem::valid(at)) {
        line(out, "%s", "");
        FarPtr p = at;
        for (int i = 0; i < 6; i++) {
            int len = 0;
            std::string ins = disassemble(p, &len);
            if (len <= 0) break;
            std::string bytes;
            char b[4];
            for (int k = 0; k < len && k < 8; k++) { snprintf(b, sizeof b, "%02X ", mem::rd8(p + k)); bytes += b; }
            line(out, "%s %04X:%04X  %-24s %s", i ? " " : ">", p.sel(), p.off(), bytes.c_str(), ins.c_str());
            p = p + len;
        }
    }
    line(out, "%s", "");
    walkStack(out, c, at);
    FarPtr sp(c.ss(), c.sp());
    std::string words;
    char b[8];
    for (int i = 0; i < 32 && mem::valid(sp + i * 2, 2) && u32(sp.off()) + i * 2 < 0xFFFE; i++) {
        snprintf(b, sizeof b, "%04X%s", mem::rd16(sp + i * 2), i % 16 == 15 ? "\n" : " ");
        words += b;
    }
    if (!words.empty()) line(out, "Stack: %s", words.c_str());
    return out;
}

void onFault(Task& t, const GuestFault& f) {
    std::string report = faultReport(t, f);
    WARN("fault", "%s", report.c_str());
    if (t.errorMode & SEM_NOGPFAULTERRORBOX) return;
    std::string name = t.module ? (t.module->description.empty() ? t.module->name : t.module->description) : "Program";
    platform().appCrashed(text::toUtf8(name), text::toUtf8(report));
}

// ==================================================================================================
// Exported functions
// ==================================================================================================
u16 psegWord(FarPtr p) { return mem::rd16(p); }

void InitTask(Cpu& c) {
    Task* t = sched::cur();
    KTask& k = ktask(t);
    const u16 ds = c.ds();
    if (!t->module || !mem::valid(FarPtr(ds, 0), 0x10, true)) { c.ax(0); return; }
    const u16 stack = c.bx() ? c.bx() : k.stackSize, heap = c.cx();
    const u16 bottom = k.sp, limit = bottom > stack ? u16(bottom - stack) : u16(0);
    // Task header words at the start of DGROUP, read by run-time libraries and stack checking code.
    FarPtr h(ds, 0);
    mem::wr16(h, 0);
    mem::wr32(h + 0x02, 0);
    mem::wr16(h + 0x0A, limit);
    mem::wr16(h + 0x0C, bottom);
    mem::wr16(h + 0x0E, bottom);
    if (heap && ds == t->hInst) {
        if (!localInit(ds, std::max<u16>(k.heapStart, 0x10), 0)) WARN("task", "%s: no room for the local heap", t->module->name.c_str());
    }
    c.loadSeg(S_ES, t->psp);
    // WinMain's lpCmdLine starts at the first argument: programs launched with a leading blank compare it
    // with "-Embedding" and the like.
    u16 cmd = 0x81;
    while (mem::rd8(FarPtr(t->psp, cmd)) == ' ') cmd++;
    c.bx(cmd);
    c.cx(limit);
    c.dx(t->cmdShow);
    c.si(t->hPrev);
    c.di(t->hInst);
    c.ax(t->psp);
}
void InitTask1(FarPtr) {}
void InitLib(Cpu& c) {
    u16 ds = c.ds();
    if (c.cx() && !localInit(ds, 0, c.cx())) c.cx(0);
    c.loadSeg(S_ES, sched::cur()->psp);
    c.si(0x7E);                                    // zero bytes in front of the command tail
    mem::wr16(FarPtr(c.es(), 0x7E), 0);
    c.ax(c.cx());
}

u16 WaitEvent(u16 h) {
    Task* t = h ? sched::find(h) : sched::cur();
    if (!t || t != sched::cur()) return 0;
    if (ktask(t).events > 0) { ktask(t).events--; return 0; }
    while (ktask(t).events <= 0) {
        if (t->ending) return 0;           // an exit procedure: nobody posts events to a program that has ended
        sched::wait();
    }
    ktask(t).events--;
    return 1;
}
u16 PostEvent(u16 h) {
    Task* t = h ? sched::find(h) : sched::cur();
    if (!t) return 0;
    ktask(t).events++;
    sched::wake(t);
    return 1;
}
void Yield() { sched::yield(); }
void DirectedYield(u16 h) {
    if (Task* t = sched::find(h)) sched::yieldTo(t); else sched::yield();
}
s16 SetPriority(u16 h, s16 delta) {
    Task* t = h ? sched::find(h) : sched::cur();
    if (!t) return 0;
    KTask& k = ktask(t);
    k.priority = u16(std::clamp<int>(s16(k.priority) + delta, -32, 15));
    return s16(k.priority);
}
u16 LockCurrentTask(u16 lock) { ktask(sched::cur()).locked = lock != 0; return lock; }
u16 IsTaskLocked() { return ktask(sched::cur()).locked ? sched::cur()->h : 0; }
u16 SetTaskQueue(u16 h, u16 q) {
    Task* t = h ? sched::find(h) : sched::cur();
    if (!t) return 0;
    u16 old = std::exchange(ktask(t).queue, q);
    mem::wr16(FarPtr(t->h, 0x20), q);
    return old;
}
u16 GetTaskQueue(u16 h) {
    Task* t = h ? sched::find(h) : sched::cur();
    return t ? ktask(t).queue : 0;
}
void GetCurrentTask(Cpu& c) {
    c.ax(sched::cur()->h);
    c.dx(0);
    for (Task* t : sched::all()) if (t->h) { c.dx(t->h); break; }   // undocumented: first task in the list
}
void GetCurrentPDB(Cpu& c) { c.ax(sched::cur()->psp); c.dx(sched::cur()->psp); }
u32 SetTaskSignalProc(u16 h, FarPtr proc) {
    Task* t = h ? sched::find(h) : sched::cur();
    return t ? std::exchange(ktask(t).signalProc, proc).v : 0;
}
u16 SetSigHandler(FarPtr proc, FarPtr oldProc, FarPtr oldAction, u16 action, u16) {
    KTask& k = ktask(sched::cur());
    if (oldProc && mem::valid(oldProc, 4, true)) mem::wrFar(oldProc, k.sigHandler);
    if (oldAction && mem::valid(oldAction, 2, true)) mem::wr16(oldAction, k.sigAction);
    k.sigHandler = proc;
    k.sigAction = action;
    return 0;
}
u16 GetNumTasks() {
    // Counts a shell that is always there. Program Manager and File Manager take a result of 1 to mean that
    // they are the Windows shell and would "end the Windows session" when closed.
    u16 n = 1;
    for (Task* t : sched::all()) n += t->h != 0;
    return n;
}
u16 IsTask(u16 h) { return h && sched::find(h) != nullptr; }
u32 GetTaskDS() { u16 s = sched::cur()->hInst; return make32(s, s); }
u16 SetErrorMode(u16 mode) {
    Task* t = sched::cur();
    if (t->h) mem::wr16(FarPtr(t->h, 0x16), mode);
    return std::exchange(t->errorMode, mode);
}
FarPtr GetDOSEnvironment() { return FarPtr(sched::cur()->env, 0); }
s16 GetInstanceData(u16 hInst, u16 at, s16 n) {
    if (n <= 0) return 0;
    GBlock* b = blockFrom(hInst);
    if (!b) return 0;
    FarPtr from(b->sel, at), to(cpu().ds(), at);
    if (!mem::valid(from, u32(n)) || !mem::valid(to, u32(n), true)) return 0;
    std::memmove(mem::ptr(to, u32(n)), mem::ptr(from, u32(n)), size_t(n));
    return n;
}

FarPtr MakeProcInstance(FarPtr proc, u16 hInst) { return makeProcInstance(proc, hInst); }
void FreeProcInstance(FarPtr p) { freeProcInstance(p); }
void CallProcInstance(Cpu& c) {                    // jumps; the procedure returns to our caller
    FarPtr p(c.es(), c.bx());
    u16 inst = mem::rd16(p);
    FarPtr proc = mem::rdFar(p + 2);
    c.ax(inst ? inst : c.ds());
    c.loadSeg(S_CS, proc.sel());
    c.eip = proc.off();
}

// ---- Catch and Throw: CATCHBUF = IP, CS, SP, BP, SI, DI, DS, call depth, SS
s16 Catch(FarPtr buf) {
    Cpu& c = cpu();
    if (!mem::valid(buf, 18, true)) return 0;
    const u16 words[9] = {psegWord(c.ssPtr(0)), psegWord(c.ssPtr(2)), u16(c.sp() + 8), c.bp(), c.si(), c.di(), c.ds(),
                          u16(api::callDepth()), c.ss()};
    std::memcpy(mem::ptr(buf, 18), words, 18);
    return 0;
}
void Throw(FarPtr buf, s16 value) {
    Cpu& c = cpu();
    u16 w[9];
    std::memcpy(w, mem::ptr(buf, 18), 18);
    int depth = w[7];
    if (depth < 1 || depth > api::callDepth()) {
        WARN("task", "Throw to a frame that has returned");
        depth = api::callDepth();
    }
    c.loadSeg(S_SS, w[8]);
    c.sp(w[2]);
    c.bp(w[3]);
    c.si(w[4]);
    c.di(w[5]);
    c.loadSeg(S_DS, w[6]);
    c.loadSeg(S_CS, w[1]);
    c.eip = w[0];
    c.ax(u16(value));
    throw api::GuestThrow{depth};
}

// ---- starting programs
u16 WinExec(FarPtr cmd, u16 show) {
    if (!mem::valid(cmd)) return 2;
    std::string s = mem::str(cmd);
    size_t i = s.find_first_not_of(" \t");
    if (i == std::string::npos) return 2;
    std::string prog, args;
    if (s[i] == '"') {
        size_t j = s.find('"', i + 1);
        prog = s.substr(i + 1, j == std::string::npos ? j : j - i - 1);
        args = j == std::string::npos ? "" : s.substr(j + 1);
    } else {
        size_t j = s.find_first_of(" \t", i);
        prog = s.substr(i, j == std::string::npos ? j : j - i);
        args = j == std::string::npos ? "" : s.substr(j);
    }
    // Exactly one separator belongs to the command, the rest to the program.
    if (!args.empty()) args.erase(0, 1);
    u16 r = startProgram(prog, args, show, true, 0);
    if (r == 2 && !locateProgram(prog)) {
        // Installers love to show "NOTEPAD README.TXT"; without that program the Mac's editor does it.
        std::string base = stem(prog);
        if (base == "NOTEPAD" || base == "WRITE") {
            size_t b = args.find_first_not_of(" \t"), e = args.find_last_not_of(" \t");
            std::string doc = b == std::string::npos ? "" : args.substr(b, e - b + 1);
            std::optional<std::string> path = doc.empty() ? std::nullopt : vfs::searchPath(doc);
            std::optional<std::string> host = path ? vfs::toHost(*path) : std::nullopt;
            if (host && platform().openExternal(*host)) return 33;
        }
    }
    return r;
}

u16 LoadModule(FarPtr name, FarPtr block) {
    if (!mem::valid(name)) return 2;
    std::string n = mem::str(name);
    if (block.v == 0xFFFFFFFF) {
        HINST16 inst = 0;
        LoadError err{0, ""};
        return kernel::loadModule(n, &inst, &err) ? inst : err.code;
    }
    if (!mem::valid(block, 14)) return 0;
    const u16 env = mem::rd16(block);
    const FarPtr cmd = mem::rdFar(block + 2), show = mem::rdFar(block + 6);
    std::string args;
    if (cmd && mem::valid(cmd)) {
        // Documented as a DOS command tail: a count byte, then the text. Some callers pass a plain string.
        args = mem::str(cmd);
        if (!args.empty() && (u8(args[0]) < ' ' || u8(args[0]) == args.size() - 1)) args = args.substr(1, u8(args[0]));
        args = args.substr(0, args.find('\r'));
    }
    u16 sw = 1;
    if (show && mem::valid(show, 4)) sw = mem::rd16(show + 2);
    return startProgram(n, args, sw, true, env);
}

// ---- stack switching for libraries with their own stack
void SwitchStackTo(Cpu& c) {
    const u16 top = api::stackArg<u16>(c, 0), sp = api::stackArg<u16>(c, 2), ss = api::stackArg<u16>(c, 4);
    KTask& k = ktask(sched::cur());
    const u16 ip = psegWord(c.ssPtr(0)), cs = psegWord(c.ssPtr(2));
    if (!mem::valid(FarPtr(ss, 0), 0x10, true)) return;
    k.savedStacks.push_back({c.ss(), u16(c.sp() + 10)});
    mem::wr16(FarPtr(ss, 0x0A), top);
    mem::wr16(FarPtr(ss, 0x0C), sp);
    mem::wr16(FarPtr(ss, 0x0E), sp);
    c.loadSeg(S_SS, ss);
    c.sp(sp);
    // The common return path pops the arguments, so put place holders on the new stack.
    c.push16(0); c.push16(0); c.push16(0);
    c.push16(cs);
    c.push16(ip);
}
void SwitchStackBack(Cpu& c) {
    KTask& k = ktask(sched::cur());
    if (k.savedStacks.empty()) return;
    const u16 ip = psegWord(c.ssPtr(0)), cs = psegWord(c.ssPtr(2));
    auto [ss, sp] = k.savedStacks.back();
    k.savedStacks.pop_back();
    c.loadSeg(S_SS, ss);
    c.sp(sp);
    c.push16(cs);
    c.push16(ip);
}

// ---- giving up
void FatalAppExit(u16, FarPtr msg) {
    Task* t = sched::cur();
    // C run-times put the number and the meaning of an error in lines of their own; Windows shows one line.
    std::string s;
    for (char ch : mem::valid(msg) ? mem::str(msg) : "") {
        if (ch != '\r' && ch != '\n') s += ch;
        else if (!s.empty() && s.back() != ' ') s += ' ';
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    t->errorMode = 0;
    taskMessage(t->module ? t->module->name : "Application Error", s);
    terminateTask(0xFF);
}
void FatalExit(s16 code) {
    WARN("task", "FatalExit(%d) by %s", code, sched::cur()->module ? sched::cur()->module->name.c_str() : "?");
    Cpu& c = cpu();
    FarPtr from = mem::rdFar(c.ssPtr());
    notifyWords(NFY_RIP, {from.off(), from.sel(), c.ss(), c.bp(), u16(code)});
    terminateTask(0xFF);
}
void ExitKernel(s16 code) {
    for (Task* t : std::vector<Task*>(sched::all())) if (t != sched::cur()) sched::terminate(t);
    terminateTask(u16(code));
}

}  // namespace

void registerTaskApi(Exports& x) {
    x.fn(1, "FATALEXIT", &FatalExit);
    x.fn(2, "EXITKERNEL", &ExitKernel);
    x.fn(29, "YIELD", &Yield);
    x.fn(30, "WAITEVENT", &WaitEvent);
    x.fn(31, "POSTEVENT", &PostEvent);
    x.fn(32, "SETPRIORITY", &SetPriority);
    x.fn(33, "LOCKCURRENTTASK", &LockCurrentTask);
    x.fn(34, "SETTASKQUEUE", &SetTaskQueue);
    x.fn(35, "GETTASKQUEUE", &GetTaskQueue);
    x.raw(36, "GETCURRENTTASK", 0, &GetCurrentTask);
    x.raw(37, "GETCURRENTPDB", 0, &GetCurrentPDB);
    x.fn(38, "SETTASKSIGNALPROC", &SetTaskSignalProc);
    x.fn(45, "LOADMODULE", &LoadModule);
    x.fn(51, "MAKEPROCINSTANCE", &MakeProcInstance);
    x.fn(52, "FREEPROCINSTANCE", &FreeProcInstance);
    x.address(53, "CALLPROCINSTANCE", api::addHostEntry(&CallProcInstance, "KERNEL.53 CALLPROCINSTANCE"));
    x.fn(54, "GETINSTANCEDATA", &GetInstanceData);
    x.fn(55, "CATCH", &Catch);
    x.fn(56, "THROW", &Throw);
    x.raw(91, "INITTASK", 0, &InitTask);
    x.fn(107, "SETERRORMODE", &SetErrorMode);
    x.raw(108, "SWITCHSTACKTO", 6, &SwitchStackTo);
    x.raw(109, "SWITCHSTACKBACK", 0, &SwitchStackBack);
    x.raw(116, "INITLIB", 0, &InitLib);
    x.fn(117, "OLDYIELD", &Yield);
    x.raw(118, "GETTASKQUEUEDS", 0, [](Cpu& c) { c.loadSeg(S_DS, GetTaskQueue(0)); });
    x.raw(119, "GETTASKQUEUEES", 0, [](Cpu& c) { c.loadSeg(S_ES, GetTaskQueue(0)); });
    x.fn(122, "ISTASKLOCKED", &IsTaskLocked);
    x.fn(131, "GETDOSENVIRONMENT", &GetDOSEnvironment);
    x.fn(137, "FATALAPPEXIT", &FatalAppExit);
    x.fn(140, "SETSIGHANDLER", &SetSigHandler);
    x.fn(141, "INITTASK1", &InitTask1);
    x.fn(150, "DIRECTEDYIELD", &DirectedYield);
    x.fn(152, "GETNUMTASKS", &GetNumTasks);
    x.fn(155, "GETTASKDS", &GetTaskDS);
    x.fn(166, "WINEXEC", &WinExec);
    x.fn(320, "ISTASK", &IsTask);
    sched::onTaskExit(resetStack);
    sched::onTaskFault(onFault);
}

}  // namespace kernel
