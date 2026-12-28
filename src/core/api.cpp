#include "core/api.h"

#include <pthread.h>

#include <cstring>
#include <deque>
#include <map>
#include <stdexcept>
#include <unordered_map>

#include "common/log.h"
#include "core/task.h"

// Generated from src/spec/*.spec by tools/genspec.py.
struct SpecEntry { uint16_t ordinal; const char* name; uint8_t conv; uint8_t ret; uint16_t argBytes; const char* args; int32_t equ; };
struct SpecModule { const char* name; const SpecEntry* entries; int count; };
#if __has_include("spec_tables.inc")
#include "spec_tables.inc"
#define HAVE_SPEC 1
#endif

Cpu& cpu() { return sched::cur()->cpu; }

namespace api {
namespace {

struct HostEntry { RawFn fn; std::string name; };
std::deque<HostEntry> g_entries;            // not a vector: a function may add entries (load a library) while it runs
u16 g_hostSel = 0;
u32 g_hostBase = 0;
std::map<std::string, std::unique_ptr<ModuleDef>, std::less<>> g_modules;
int g_unimplHits = 0;

void ensureHostSegment() {
    if (g_hostSel) return;
    g_hostSel = mem::allocSelectors(1);
    g_hostBase = mem::linearAlloc(0x10000);
    mem::setDescriptor(g_hostSel, g_hostBase, 0xFFFF, mem::kPresent | mem::kCode | mem::kHost, 0);
    g_entries.push_back({nullptr, "<return>"});
    static const u8 trap[4] = {0xF1, 0, 0, 0x90};
    std::memcpy(mem::g_arena + g_hostBase, trap, 4);
}

struct DepthScope {
    Task* t;
    explicit DepthScope(Task* t_) : t(t_) { t->callDepth++; }
    ~DepthScope() { t->callDepth--; }
};
}  // namespace

FarPtr addHostEntry(RawFn fn, std::string debugName) {
    ensureHostSegment();
    u16 idx = u16(g_entries.size());
    if (g_entries.size() >= 0x3FFF) throw std::runtime_error("host entry segment full");
    g_entries.push_back({std::move(fn), std::move(debugName)});
    u8* p = mem::g_arena + g_hostBase + idx * 4;
    p[0] = 0xF1; p[1] = u8(idx); p[2] = u8(idx >> 8); p[3] = 0x90;
    return FarPtr(g_hostSel, u16(idx * 4));
}
bool isHostEntry(FarPtr p) { return g_hostSel && p.sel() == g_hostSel && p.off() / 4 < int(g_entries.size()); }
const std::string& hostEntryName(FarPtr p) {
    static const std::string none = "?";
    return isHostEntry(p) ? g_entries[p.off() / 4].name : none;
}
FarPtr returnTrap() { ensureHostSegment(); return FarPtr(g_hostSel, 0); }

void farReturn(Cpu& c, u16 popArgs) {
    u16 ip = c.pop16();
    u16 cs = c.pop16();
    c.sp(u16(c.sp() + popArgs));
    if (cs != c.sel[S_CS]) c.loadSeg(S_CS, cs);
    c.eip = ip;
}

// ---- modules -------------------------------------------------------------------------------------
void ModuleDef::define(u16 ord, const char* nm, u16 argBytes, RawFn wrapped) {
    Export e;
    e.ordinal = ord;
    e.name = nm ? nm : "";
    e.argBytes = argBytes;
    e.implemented = true;
    std::string dbg = name + "." + std::to_string(ord) + " " + e.name;
    if (mwlog::enabled("api")) {
        e.addr = addHostEntry([w = std::move(wrapped), dbg, argBytes](Cpu& c) {
            std::string args;
            char b[8];
            for (int i = argBytes - 2; i >= 0; i -= 2) { snprintf(b, sizeof b, " %04x", stackArg<u16>(c, i)); args += b; }
            u16 rcs = mem::rd16(c.ssPtr(2)), rip = mem::rd16(c.ssPtr(0));
            mwlog::write("api", "%*s%s(%s ) from %04x:%04x", callDepth() * 2, "", dbg.c_str(), args.c_str(), rcs, rip);
            w(c);
            mwlog::write("api", "%*s-> %04x:%04x %s", callDepth() * 2, "", c.dx(), c.ax(), dbg.c_str());
        }, dbg);
    } else {
        e.addr = addHostEntry(std::move(wrapped), dbg);
    }
    for (Export& x : exports) if (x.ordinal == ord) { WARN("api", "%s defined twice", dbg.c_str()); x = e; return; }
    exports.push_back(std::move(e));
}
void ModuleDef::raw(u16 ord, const char* nm, u16 popArgs, RawFn f) {
    define(ord, nm, popArgs, [f = std::move(f), popArgs](Cpu& c) { f(c); farReturn(c, popArgs); });
}
void ModuleDef::equate(u16 ord, const char* nm, u16 value) {
    Export e; e.ordinal = ord; e.name = nm; e.isEquate = true; e.implemented = true; e.addr = FarPtr(0, value);
    exports.push_back(std::move(e));
}
void ModuleDef::address(u16 ord, const char* nm, FarPtr p) {
    Export e; e.ordinal = ord; e.name = nm; e.implemented = true; e.addr = p;
    exports.push_back(std::move(e));
}

ModuleDef& module(const char* name) {
    auto it = g_modules.find(std::string_view(name));
    if (it == g_modules.end()) {
        auto m = std::make_unique<ModuleDef>();
        m->name = name;
        it = g_modules.emplace(name, std::move(m)).first;
    }
    return *it->second;
}
ModuleDef* findModule(std::string_view name) {
    auto it = g_modules.find(name);
    return it == g_modules.end() ? nullptr : it->second.get();
}
FarPtr lookup(std::string_view mod, u16 ordinal) {
    if (ModuleDef* m = findModule(mod))
        for (Export& e : m->exports) if (e.ordinal == ordinal) return e.addr;
    return {};
}
FarPtr lookup(std::string_view mod, std::string_view nm) {
    if (ModuleDef* m = findModule(mod))
        for (Export& e : m->exports) if (e.name == nm) return e.addr;
    return {};
}
int unimplementedHits() { return g_unimplHits; }

void finalize([[maybe_unused]] bool verbose) {
#ifdef HAVE_SPEC
    for (const SpecModule& sm : g_specModules) {
        ModuleDef& m = module(sm.name);
        std::unordered_map<u16, Export*> have;
        for (Export& e : m.exports) have[e.ordinal] = &e;
        std::vector<Export> add;
        int done = 0;
        for (int i = 0; i < sm.count; i++) {
            const SpecEntry& s = sm.entries[i];
            auto it = have.find(s.ordinal);
            if (it != have.end()) {
                done++;
                Export& e = *it->second;
                if (e.name.empty()) e.name = s.name;
                else if (e.name != s.name && verbose) WARN("api", "%s.%d is %s in the spec but %s in code", sm.name, s.ordinal, s.name, e.name.c_str());
                if (s.conv == 0 && !e.isEquate && api::isHostEntry(e.addr) && e.argBytes != s.argBytes)
                    WARN("api", "%s.%d %s pops %d bytes, spec says %d", sm.name, s.ordinal, s.name, e.argBytes, s.argBytes);
                continue;
            }
            Export e;
            e.ordinal = s.ordinal;
            e.name = s.name;
            e.argBytes = s.conv == 0 ? s.argBytes : 0;
            if (s.conv == 3) {
                e.isEquate = true;
                e.addr = FarPtr(0, u16(s.equ));
            } else {
                std::string dbg = m.name + "." + std::to_string(s.ordinal) + " " + s.name;
                u16 pop = e.argBytes;
                bool isVoid = s.ret == 0;
                e.addr = addHostEntry([dbg, pop, isVoid, seen = false](Cpu& c) mutable {
                    if (!seen) { seen = true; g_unimplHits++; WARN("stub", "unimplemented %s called", dbg.c_str()); }
                    if (!isVoid) c.dxax(0);
                    farReturn(c, pop);
                }, dbg);
            }
            add.push_back(std::move(e));
        }
        for (Export& e : add) m.exports.push_back(std::move(e));
        if (verbose) fprintf(stderr, "%-9s %3d of %3d exports implemented\n", sm.name, done, sm.count);
    }
#endif
}

// ---- guest calls ---------------------------------------------------------------------------------
int callDepth() { Task* t = sched::cur(); return t ? t->callDepth : 0; }

// Procedures that call each other without end normally use up the program's stack. But a program can give every level
// a stack of its own, and then ours would be the first to overflow.
static void checkHostStack() {
    constexpr size_t kReserve = 2u << 20;             // for native code below the last call and for the crash report
    static thread_local const char* const limit = [] {
        const pthread_t self = pthread_self();
        return static_cast<const char*>(pthread_get_stackaddr_np(self)) - pthread_get_stacksize_np(self) + kReserve;
    }();
    if (static_cast<const char*>(__builtin_frame_address(0)) >= limit) [[likely]] return;
    GuestFault f;
    f.kind = GuestFault::Stack;
    f.sel = cpu().ss();
    f.off = cpu().sp();
    f.what = "procedures nested too deeply";
    throw f;
}

void runGuest() {
    Task* t = sched::cur();
    DepthScope scope(t);
    int depth = t->callDepth;
    for (;;) {
        try {
            t->cpu.run();
            return;
        } catch (GuestThrow& g) {
            if (g.depth != depth) throw;  // belongs to an outer frame; Throw already set the registers
        }
    }
}

SavedRegs::SavedRegs() {
    const Cpu& c = cpu();
    std::memcpy(gpr_, c.gpr, sizeof gpr_);
    std::memcpy(sel_, c.sel, sizeof sel_);
    eip_ = c.eip;
    df_ = c.df;
}
void SavedRegs::restore() const {
    Cpu& c = cpu();
    std::memcpy(c.gpr, gpr_, sizeof gpr_);
    std::memcpy(c.sel, sel_, sizeof sel_);
    c.eip = eip_;
    c.df = df_;
    c.refreshSegs();
}

u32 callFar(FarPtr proc, const Args& args, const CallOpts& o) {
    checkHostStack();
    Cpu& c = cpu();
    const SavedRegs before;

    for (u16 w : args.words) c.push16(w);
    FarPtr trap = returnTrap();
    c.push16(trap.sel());
    c.push16(trap.off());
    c.df = false;
    c.ax(o.ax);
    if (o.bx) c.bx(*o.bx);
    if (o.cx) c.cx(*o.cx);
    if (o.dx) c.dx(*o.dx);
    if (o.si) c.si(*o.si);
    if (o.di) c.di(*o.di);
    if (o.es) c.loadSeg(S_ES, *o.es);
    if (o.setDS && o.ax && mem::valid(FarPtr(o.ax, 0))) c.loadSeg(S_DS, o.ax);

    if (isHostEntry(proc) && proc.off() / 4) {
        DepthScope scope(sched::cur());
        c.loadSeg(S_CS, proc.sel());
        c.eip = proc.off();
        g_entries[proc.off() / 4].fn(c);
        // The handler returned to the trap. If it instead tail-jumped into guest code, finish that.
        if (!(c.sel[S_CS] == trap.sel() && c.eip == trap.off())) runGuest();
    } else {
        if (!proc) mem::fault(0, 0, "call through a null function pointer");
        c.loadSeg(S_CS, proc.sel());
        c.eip = proc.off();
        runGuest();
    }
    u32 result = make32(c.ax(), c.dx());
    before.restore();                           // also drops cdecl arguments
    return result;
}

// Every task runs on a thread of its own, so this is the newest stack block of the running task.
static thread_local Scratch* t_topBlock = nullptr;

bool Scratch::takeFromStack(u32 size) {
    constexpr u32 kLargest = 256, kHeadroom = 0x600;
    if (size > kLargest || !sched::cur()) return false;
    Cpu& c = cpu();
    const u16 need = u16((size + 1) & ~1u), sp = c.sp();
    // The word at SS:000A is the end of the stack in a segment that the start-up code of Windows has set up.
    u16 end = mem::valid(FarPtr(c.ss(), 0x0A), 2) ? mem::rd16(FarPtr(c.ss(), 0x0A)) : u16(0);
    if (end >= sp) end = 0;
    if ((sp & 1) || sp < end + need + kHeadroom || !mem::valid(FarPtr(c.ss(), u16(sp - need)), need, true)) return false;
    sel_ = c.ss();
    off_ = u16(sp - need);
    restore_ = sp;
    below_ = t_topBlock;
    t_topBlock = this;
    c.sp(off_);
    std::memset(mem::ptr(ptr(), need), 0, need);
    return true;
}
Scratch::Scratch(u32 size) {
    if (size > 0x10000) size = 0x10000;
    if (!size) size = 1;
    if (takeFromStack(size)) return;
    base_ = mem::linearAlloc(size);
    sel_ = mem::allocSelectors(1, true);
    if (!base_ || !sel_) {
        mem::linearFree(base_);
        mem::freeSelectors(sel_, 1);
        throw std::runtime_error("guest scratch memory exhausted");
    }
    mem::setDescriptor(sel_, base_, size - 1, mem::kPresent | mem::kWritable, 0);
}
Scratch::Scratch(std::string_view s) : Scratch(u32(s.size() + 1)) { mem::putStr(ptr(), s, 0x10000); }
Scratch::~Scratch() {
    if (!base_) {
        if (t_topBlock == this) {
            t_topBlock = below_;
            // Throw has already moved SP to where Catch was called.
            Cpu& c = cpu();
            if (c.ss() == sel_ && c.sp() == off_) c.sp(restore_);
        } else {                                       // not the newest one: that takes care of this space, too
            for (Scratch* s = t_topBlock; s; s = s->below_)
                if (s->below_ == this) { s->below_ = below_; if (s->sel_ == sel_) s->restore_ = restore_; break; }
        }
        return;
    }
    mem::freeSelectors(sel_, 1);
    mem::linearFree(base_);
}

}  // namespace api

// ---- interpreter hooks ---------------------------------------------------------------------------
void cpuHostCall(Cpu& c, u16 index) {
    if (index == 0 || index >= api::g_entries.size()) mem::fault(c.cs(), c.eip, "bad host call");
    api::g_entries[index].fn(c);
}

static IntHandler g_int[256];
void setIntHandler(u8 n, IntHandler h) { g_int[n] = std::move(h); }
void cpuInterrupt(Cpu& c, u8 n) {
    if (g_int[n] && g_int[n](c)) return;
    static bool warned[256];
    if (!warned[n]) { warned[n] = true; WARN("int", "unhandled INT %02X AX=%04X at %04X:%04X", n, c.ax(), c.cs(), c.eip); }
}
void cpuPoll(Cpu& c) {
    // An exchange, because the processor may delay a plain store past the look at "terminating" below, where it would
    // wipe out the request of a terminate() that came in between.
    c.poll.exchange(false);
    Task* t = sched::cur();
    if (t && t->terminating) throw TaskExit{t->exitCode};
    sched::serviceInterrupts(true);
}
