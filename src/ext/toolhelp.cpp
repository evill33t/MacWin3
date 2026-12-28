// TOOLHELP.DLL: inspection of heaps, modules, tasks, stacks and window classes, plus fault interception for
// debuggers and system utilities.
#include "ext/toolhelp.h"

#include <algorithm>
#include <map>

#include "common/log.h"
#include "common/win16_consts.h"
#include "ext/ext.h"
#include "kernel/dosfs.h"
#include "kernel/kernel_internal.h"
#include "user/user.h"

namespace {
using namespace win16;
using kernel::GBlock;

// Every structure starts with its size, which the caller must have filled in.
bool sized(FarPtr p, u32 size) { return p.sel() && mem::valid(p, size, true) && mem::rd32(p) == size; }
// The owner of a routine may have been unloaded.
bool callable(FarPtr p) { return api::isHostEntry(p) || mem::valid(p); }
void putName(FarPtr p, const std::string& s, size_t cap) { mem::putStr(p, s, cap); }

// ---- global heap ---------------------------------------------------------------------------------
// GLOBALENTRY: walks go by linear address, so the cursor is the address and handle of the last block and
// a walk survives blocks being added or freed on the way.
enum : u16 { geAddress = 4, geSize = 8, geBlock = 12, geLock = 14, gePageLock = 16, geFlags = 18, geHeap = 20, geOwner = 22,
             geType = 24, geData = 26, geNext = 28, geNextAlt = 32, geStruct = 36 };
constexpr u32 kFreeMark = 0xFFFFFFFF;        // the entry for the free space has been returned

Module* moduleByHandle(u16 h) {
    for (Module* m : kernel::modules()) if (m->h == h) return m;
    return nullptr;
}
u16 resourceData(u16 type) {                 // GD_ values equal the resource types, except the ones below
    switch (type) {
    case ::RT_CURSOR: return GD_CURSORCOMPONENT;
    case ::RT_ICON: return GD_ICONCOMPONENT;
    case ::RT_GROUP_CURSOR: return GD_CURSOR;
    case ::RT_GROUP_ICON: return GD_ICON;
    default: return type <= GD_MAX_RESOURCE ? type : u16(GD_USERDEFINED);
    }
}
void classify(const GBlock& b, u16& type, u16& data) {
    type = GT_UNKNOWN;
    data = 0;
    for (Task* t : sched::all()) {
        if (t->h && (t->h | 1) == (b.sel | 1)) { type = GT_TASK; return; }
        if (t->hInst && (t->hInst | 1) == (b.sel | 1)) { type = GT_DGROUP; data = t->module ? t->module->autoDataSeg : 0; return; }
    }
    if (Module* m = moduleByHandle(b.sel); m || (m = moduleByHandle(b.handle))) { type = GT_MODULE; return; }
    kernel::SegRef s = kernel::segmentOf(b.sel);
    if (s.module && s.seg > 0) {
        data = u16(s.seg);
        type = b.desc & mem::kCode ? GT_CODE : s.seg == s.module->autoDataSeg ? GT_DGROUP : GT_DATA;
        return;
    }
    if (Module* m = moduleByHandle(b.owner)) {
        for (const NeResource& r : m->resources)
            if (r.handle && (r.handle | 1) == (b.sel | 1)) {
                type = GT_RESOURCE;
                data = r.type.isInt() ? resourceData(r.type.id) : u16(GD_USERDEFINED);
                return;
            }
    }
}
void fillGlobal(FarPtr p, const GBlock& b) {
    u16 type, data;
    classify(b, type, data);
    kernel::LocalHeapSpace space;
    bool pdb = std::any_of(sched::all().begin(), sched::all().end(), [&](Task* t) { return t->h == b.owner; });
    mem::wr32(p + geAddress, b.base);
    mem::wr32(p + geSize, b.size);
    mem::wr16(p + geBlock, b.handle);
    mem::wr16(p + geLock, b.locks);
    mem::wr16(p + gePageLock, b.pageLocks);
    mem::wr16(p + geFlags, pdb ? GF_PDB_OWNER : 0);
    mem::wr16(p + geHeap, !b.discarded && !(b.desc & mem::kCode) && kernel::localHeapSpace(b.sel, space));
    mem::wr16(p + geOwner, b.owner);
    mem::wr16(p + geType, type);
    mem::wr16(p + geData, data);
    mem::wr32(p + geNext, b.base);
    mem::wr32(p + geNextAlt, b.sel);
}
bool inLruList(const GBlock& b) { return (b.flags & GMEM_DISCARDABLE) && !b.discarded; }

u16 globalStep(FarPtr p, u16 which, bool first) {
    if (!sized(p, geStruct) || which > GLOBAL_FREE) return 0;
    u32 base = first ? 0 : mem::rd32(p + geNext), sel = first ? 0 : mem::rd32(p + geNextAlt);
    if (!first && base == kFreeMark) return 0;
    if (which != GLOBAL_FREE) {
        const GBlock* best = nullptr;
        auto after = [](const GBlock& b, u32 ba, u32 se) { return b.base != ba ? b.base > ba : b.sel > se; };
        kernel::forEachBlock([&](GBlock& b) {
            if (which == GLOBAL_LRU && !inLruList(b)) return;
            if (!after(b, base, sel)) return;
            if (!best || !after(b, best->base, best->sel)) best = &b;
        });
        if (best) { fillGlobal(p, *best); return 1; }
        if (which == GLOBAL_LRU) return 0;
    }
    std::memset(mem::ptr(p + 4, geStruct - 4), 0, geStruct - 4);     // all free memory as one block
    mem::wr32(p + geSize, mem::linearLargestFree());
    mem::wr16(p + geType, GT_FREE);
    mem::wr32(p + geNext, kFreeMark);
    return 1;
}
u16 GlobalFirst(FarPtr p, u16 which) { return globalStep(p, which, true); }
u16 GlobalNext(FarPtr p, u16 which) { return globalStep(p, which, false); }
u16 GlobalInfo(FarPtr p) {
    if (!sized(p, 10)) return 0;
    int items = 0, lru = 0;
    kernel::forEachBlock([&](GBlock& b) { items++; lru += inLruList(b); });
    mem::wr16(p + 4, u16(items + 1));
    mem::wr16(p + 6, 1);
    mem::wr16(p + 8, u16(lru));
    return 1;
}
u16 GlobalEntryHandle(FarPtr p, u16 h) {
    GBlock* b = sized(p, geStruct) ? kernel::blockFrom(h) : nullptr;
    if (!b) return 0;
    fillGlobal(p, *b);
    return 1;
}
u16 GlobalEntryModule(FarPtr p, u16 hModule, u16 seg) {
    Module* m = moduleByHandle(hModule);
    if (!m || !seg || seg > m->segs.size() || !m->segs[seg - 1u].sel) return 0;
    return GlobalEntryHandle(p, m->segs[seg - 1u].sel);
}
u16 GlobalHandleToSel(u16 h) {
    GBlock* b = kernel::blockFrom(h);
    return b ? b->sel : 0;
}

// ---- local heap ----------------------------------------------------------------------------------
// The arena layout is the one heap.cpp writes: DS:[6] -> heap information, blocks chained by address.
enum : u16 { leHandle = 4, leAddress = 6, leSize = 8, leFlags = 10, leLock = 12, leType = 14, leHeap = 16, leHeapType = 18, leNext = 20, leStruct = 22 };
enum : u16 { hiItems = 4, hiFirst = 6, hiLast = 10 };

struct LocalWalk {
    u16 seg = 0, info = 0;
    bool open(u16 h) {
        GBlock* b = kernel::blockFrom(h);
        seg = b ? b->sel : h;
        kernel::LocalHeapSpace space;
        if (!mem::valid(FarPtr(seg, 0), 8) || !kernel::localHeapSpace(seg, space)) return false;
        info = mem::rd16(FarPtr(seg, 6));
        return true;
    }
    u16 rd(u16 off) const { return mem::rd16(FarPtr(seg, off)); }
};
u16 localEntry(FarPtr p, const LocalWalk& w, u16 block) {
    if (!block || !mem::valid(FarPtr(w.seg, block), 4)) return 0;
    u16 kind = w.rd(block) & 3, next = w.rd(u16(block + 2));
    if (next <= block && next) return 0;                          // damaged chain or end marker
    u16 handle = 0, locks = 0, flags, data = u16(block + 4);
    if (kind == 3) {
        flags = LF_MOVEABLE;
        handle = w.rd(data);
        data = u16(data + 2);
        if (mem::valid(FarPtr(w.seg, handle), 4)) locks = mem::rd8(FarPtr(w.seg, u16(handle + 3)));
    } else if (kind == 1) {
        flags = LF_FIXED;
        handle = data;
    } else {
        flags = LF_FREE;
    }
    mem::wr16(p + leHandle, handle);
    mem::wr16(p + leAddress, data);
    mem::wr16(p + leSize, next > data ? u16(next - data) : u16(0));
    mem::wr16(p + leFlags, flags);
    mem::wr16(p + leLock, locks);
    mem::wr16(p + leType, kind & 1 ? LT_NORMAL : LT_FREE);
    mem::wr16(p + leHeap, w.seg);
    mem::wr16(p + leHeapType, NORMAL_HEAP);
    mem::wr16(p + leNext, next);
    return 1;
}
u16 LocalInfo(FarPtr p, u16 h) {
    LocalWalk w;
    if (!sized(p, 6) || !w.open(h)) return 0;
    mem::wr16(p + 4, w.rd(u16(w.info + hiItems)));
    return 1;
}
u16 LocalFirst(FarPtr p, u16 h) {
    LocalWalk w;
    return sized(p, leStruct) && w.open(h) ? localEntry(p, w, w.rd(u16(w.info + hiFirst))) : 0;
}
u16 LocalNext(FarPtr p) {
    LocalWalk w;
    if (!sized(p, leStruct) || !w.open(mem::rd16(p + leHeap))) return 0;
    u16 next = mem::rd16(p + leNext);
    return next ? localEntry(p, w, next) : u16(0);
}

// ---- modules -------------------------------------------------------------------------------------
enum : u16 { meName = 4, meModule = 14, meUsage = 16, mePath = 18, meNext = 274, meStruct = 276 };
u16 fillModule(FarPtr p, Module* m) {
    if (!m) return 0;
    const auto& all = kernel::modules();
    auto it = std::find(all.begin(), all.end(), m);
    Module* next = it != all.end() && it + 1 != all.end() ? *(it + 1) : nullptr;
    putName(p + meName, m->name, 9);
    mem::wr16(p + meModule, m->h);
    mem::wr16(p + meUsage, u16(std::max(m->usage, 1)));
    putName(p + mePath, m->dosPath, 256);
    mem::wr16(p + meNext, next ? next->h : 0);
    return m->h;
}
u16 ModuleFirst(FarPtr p) {
    const auto& all = kernel::modules();
    return sized(p, meStruct) && !all.empty() && fillModule(p, all.front());
}
u16 ModuleNext(FarPtr p) { return sized(p, meStruct) && fillModule(p, moduleByHandle(mem::rd16(p + meNext))); }
u16 ModuleFindName(FarPtr p, FarPtr name) {
    if (!sized(p, meStruct) || !mem::valid(name)) return 0;
    std::string n = mem::str(name, 64);
    for (Module* m : kernel::modules()) if (text::icmp(m->name, n) == 0) return fillModule(p, m);
    return 0;
}
u16 ModuleFindHandle(FarPtr p, u16 h) { return sized(p, meStruct) ? fillModule(p, moduleByHandle(h)) : u16(0); }

// ---- tasks ---------------------------------------------------------------------------------------
enum : u16 { teTask = 4, teParent = 6, teInst = 8, teModule = 10, teSS = 12, teSP = 14, teTop = 16, teMin = 18, teBottom = 20,
             teEvents = 22, teQueue = 24, teName = 26, tePsp = 36, teNext = 38, teStruct = 40 };
u16 fillTask(FarPtr p, Task* t) {
    if (!t || !t->h) return 0;
    const auto& all = sched::all();
    size_t i = size_t(std::find(all.begin(), all.end(), t) - all.begin());
    u16 next = 0;
    while (++i < all.size() && !next) next = all[i]->h;
    const kernel::KTask& k = kernel::ktask(t);
    u16 top = k.sp > k.stackSize ? u16(k.sp - k.stackSize) : u16(0), low = t->cpu.sp(), bottom = k.sp;
    if (k.ss && k.ss == t->hInst && mem::valid(FarPtr(k.ss, 0), 16) && mem::rd16(FarPtr(k.ss, 0x0E))) {
        top = mem::rd16(FarPtr(k.ss, 0x0A));                       // the instance data keeps the limits
        low = std::min(mem::rd16(FarPtr(k.ss, 0x0C)), low);
        bottom = mem::rd16(FarPtr(k.ss, 0x0E));
    }
    mem::wr16(p + teTask, t->h);
    mem::wr16(p + teParent, t->parent);
    mem::wr16(p + teInst, t->hInst);
    mem::wr16(p + teModule, t->module ? t->module->h : 0);
    mem::wr16(p + teSS, t->cpu.ss());
    mem::wr16(p + teSP, t->cpu.sp());
    mem::wr16(p + teTop, top);
    mem::wr16(p + teMin, low);
    mem::wr16(p + teBottom, bottom);
    mem::wr16(p + teEvents, u16(std::max(k.events, 0)));
    mem::wr16(p + teQueue, k.queue);
    putName(p + teName, t->module ? t->module->name : std::string(), 9);
    mem::wr16(p + tePsp, t->psp);
    mem::wr16(p + teNext, next);
    return 1;
}
u16 TaskFirst(FarPtr p) {
    if (!sized(p, teStruct)) return 0;
    for (Task* t : sched::all()) if (t->h) return fillTask(p, t);
    return 0;
}
u16 TaskNext(FarPtr p) { return sized(p, teStruct) ? fillTask(p, sched::find(mem::rd16(p + teNext))) : u16(0); }
u16 TaskFindHandle(FarPtr p, u16 h) { return sized(p, teStruct) && h ? fillTask(p, sched::find(h)) : u16(0); }

// A suspended task usually sits inside an API call; its own next instruction is then the return address
// on its stack.
FarPtr returnSlot(Task* t) {
    if (!(mem::desc(t->cpu.cs()).flags & mem::kHost)) return {};
    FarPtr p = t->cpu.ssPtr();
    return mem::valid(p, 4, true) ? p : FarPtr();
}
u32 TaskGetCSIP(u16 h) {
    Task* t = sched::find(h);
    if (!t || !h || t == sched::cur()) return 0;
    FarPtr slot = returnSlot(t);
    return slot ? mem::rd32(slot) : FarPtr(t->cpu.cs(), u16(t->cpu.eip)).v;
}
u32 TaskSetCSIP(u16 h, u16 cs, u16 ip) {
    Task* t = sched::find(h);
    if (!t || !h || t == sched::cur() || !(mem::desc(cs).flags & mem::kCode) || !mem::valid(FarPtr(cs, ip))) return 0;
    u32 old = TaskGetCSIP(h);
    if (FarPtr slot = returnSlot(t)) mem::wrFar(slot, FarPtr(cs, ip));
    else { t->cpu.loadSeg(S_CS, cs); t->cpu.eip = ip; }
    return old;
}
u16 TaskSwitch(u16 h, u32 csip) {
    Task* t = sched::find(h);
    if (!t || !h || t == sched::cur()) return 0;
    if (csip && !TaskSetCSIP(h, hi16(csip), lo16(csip))) return 0;
    sched::yieldTo(t);
    return 1;
}
void TerminateApp(u16 h, u16 flags) {
    Task* t = h ? sched::find(h) : sched::cur();
    if (!t) return;
    if (flags != NO_UAE_BOX) WARN("toolhelp", "%s was ended by TerminateApp", t->module ? t->module->name.c_str() : "task");
    if (t == sched::cur()) kernel::terminateTask(0xFF);
    t->exitCode = 0xFF;
    sched::terminate(t);
}

// ---- stacks --------------------------------------------------------------------------------------
enum : u16 { seTask = 4, seSS = 6, seBP = 8, seCS = 10, seIP = 12, seModule = 14, seSegment = 16, seFlags = 18, seStruct = 20 };
u16 fillFrame(FarPtr p, u16 task, u16 ss, u16 bp, u16 cs, u16 ip, u16 kind) {
    if (!mem::valid(FarPtr(cs, ip)) || !(mem::desc(cs).flags & mem::kCode)) return 0;
    kernel::SegRef s = kernel::segmentOf(cs);
    mem::wr16(p + seTask, task);
    mem::wr16(p + seSS, ss);
    mem::wr16(p + seBP, bp);
    mem::wr16(p + seCS, cs);
    mem::wr16(p + seIP, ip);
    mem::wr16(p + seModule, s.module ? s.module->h : 0);
    mem::wr16(p + seSegment, u16(s.seg));
    mem::wr16(p + seFlags, kind);
    return 1;
}
u16 StackTraceCSIPFirst(FarPtr p, u16 ss, u16 cs, u16 ip, u16 bp) {
    Task* t = sched::cur();
    return sized(p, seStruct) ? fillFrame(p, t ? t->h : HTASK16(0), ss, bp, cs, ip, FRAME_FAR) : u16(0);
}
u16 StackTraceFirst(FarPtr p, u16 h) {
    Task* t = h ? sched::find(h) : sched::cur();
    if (!t || !sized(p, seStruct)) return 0;
    FarPtr at(t->cpu.cs(), u16(t->cpu.eip));
    if (FarPtr slot = returnSlot(t)) at = mem::rdFar(slot);
    return fillFrame(p, t->h, t->cpu.ss(), t->cpu.bp(), at.sel(), at.off(), FRAME_FAR);
}
// Far procedures of Windows programs save BP+1, so an odd saved value marks a far return address.
u16 StackTraceNext(FarPtr p) {
    if (!sized(p, seStruct)) return 0;
    u16 ss = mem::rd16(p + seSS), bp = mem::rd16(p + seBP), cs = mem::rd16(p + seCS);
    FarPtr frame(ss, bp);
    if (!bp || (bp & 1) || bp > 0xFFF8 || !mem::valid(frame, 6)) return 0;
    u16 saved = mem::rd16(frame), ip = mem::rd16(frame + 2);
    bool far = saved & 1;
    saved &= 0xFFFE;
    if (!saved || saved <= bp) return 0;
    if (far) cs = mem::rd16(frame + 4);
    return fillFrame(p, mem::rd16(p + seTask), ss, saved, cs, ip, far ? FRAME_FAR : FRAME_NEAR);
}

// ---- window classes ------------------------------------------------------------------------------
std::vector<user::WndClass*> usedClasses() {
    std::vector<user::WndClass*> out;
    user::forEachClass([&](user::WndClass& c) { out.push_back(&c); });
    return out;
}

u16 classStep(FarPtr p, u16 index) {
    if (!sized(p, 264)) return 0;
    std::vector<user::WndClass*> all = usedClasses();
    if (index >= all.size()) return 0;
    const user::WndClass& c = *all[index];
    Module* owner = c.builtin ? kernel::findModule("USER") : nullptr;
    mem::wr16(p + 4, owner ? owner->h : c.hInst);
    putName(p + 6, c.name, 256);
    mem::wr16(p + 262, u16(index + 1));
    return 1;
}
u16 ClassFirst(FarPtr p) { return classStep(p, 0); }
u16 ClassNext(FarPtr p) { return sized(p, 264) ? classStep(p, mem::rd16(p + 262)) : u16(0); }

// ---- system --------------------------------------------------------------------------------------
u16 SystemHeapInfo(FarPtr p) {
    if (!sized(p, 12)) return 0;
    auto percent = [](u16 which) -> u16 {
        FarPtr f = api::lookup("USER", "GETFREESYSTEMRESOURCES");
        u16 v = f ? u16(api::callFar(f, api::Args().w(which))) : u16(0);
        return v ? std::min<u16>(v, 100) : u16(80);
    };
    auto segment = [](const char* name) -> u16 {
        Module* m = kernel::findModule(name);
        return m ? (m->dgroup ? m->dgroup : m->h) : u16(0);
    };
    mem::wr16(p + 4, percent(GFSR_USERRESOURCES));
    mem::wr16(p + 6, percent(GFSR_GDIRESOURCES));
    mem::wr16(p + 8, segment("USER"));
    mem::wr16(p + 10, segment("GDI"));
    return 1;
}
u16 MemManInfo(FarPtr p) {
    if (!sized(p, 42)) return 0;
    // Shown as a well equipped machine of the time: programs do 32-bit signed arithmetic on these.
    constexpr u32 kPage = 4096, kTotal = (64u << 20) / kPage;
    u32 freePages = std::min(mem::linearFreeBytes() / kPage, kTotal - 512);
    mem::wr32(p + 4, std::min(mem::linearLargestFree(), freePages * kPage));
    mem::wr32(p + 8, freePages);
    mem::wr32(p + 12, freePages);
    mem::wr32(p + 16, kTotal);
    mem::wr32(p + 20, kTotal);
    mem::wr32(p + 24, freePages);
    mem::wr32(p + 28, kTotal);
    mem::wr32(p + 32, freePages);
    mem::wr32(p + 36, 0);
    mem::wr16(p + 40, u16(kPage));
    return 1;
}
u16 TimerCount(FarPtr p) {
    if (!sized(p, 12)) return 0;
    mem::wr32(p + 4, sched::ticks());
    mem::wr32(p + 8, sched::ticks());
    return 1;
}
// Copies up to the end of the segment, whatever its access rights.
u32 copySegment(u16 sel, u32 off, FarPtr buf, u32 n, bool write) {
    const mem::Descriptor& d = mem::desc(sel);
    if (!(sel & ~7) || !(d.flags & mem::kPresent) || (d.flags & mem::kHost) || off > d.limit) return 0;
    n = std::min(n, d.limit - off + 1);
    if (!n) return 0;
    u8 *guest = mem::hugePtr(buf, n), *seg = mem::g_arena + d.base + off;
    if (write) std::memmove(seg, guest, n); else std::memmove(guest, seg, n);
    return n;
}
u32 MemoryRead(u16 sel, u32 off, FarPtr buf, u32 n) { return copySegment(sel, off, buf, n, false); }
u32 MemoryWrite(u16 sel, u32 off, FarPtr buf, u32 n) { return copySegment(sel, off, buf, n, true); }

// ---- notifications -------------------------------------------------------------------------------
struct Notify { Task* task; FarPtr proc; u16 flags; };
std::vector<Notify> g_notify;
std::vector<Task*> g_inNotify;           // tasks running a notification routine: it gets no events of its own
Task* taskArg(u16 h) { return h ? sched::find(h) : sched::cur(); }

// Call after every change of g_notify.
void listenersChanged() {
    kernel::g_notify = g_notify.empty() ? nullptr : &toolhelp::notify;
    bool switches = std::any_of(g_notify.begin(), g_notify.end(), [](const Notify& n) { return n.flags & NF_TASKSWITCH; });
    sched::onSwitch(switches ? [](bool in) { toolhelp::notify(in ? NFY_TASKIN : NFY_TASKOUT, 0); } : std::function<void(bool)>());
}

u16 NotifyRegister(u16 h, FarPtr proc, u16 flags) {
    Task* t = taskArg(h);
    if (!t || !callable(proc)) return 0;
    for (const Notify& n : g_notify) if (n.task == t) return 0;
    g_notify.push_back({t, proc, flags});
    listenersChanged();
    return 1;
}
u16 NotifyUnRegister(u16 h) {
    Task* t = taskArg(h);
    bool found = std::erase_if(g_notify, [&](const Notify& n) { return n.task == t; }) != 0;
    listenersChanged();
    return found;
}

// ---- interrupts ----------------------------------------------------------------------------------
// A handler is entered with this on the stack: far return address into chainNext, AX, exception number,
// handle, then an interrupt frame. RETF passes the fault on; removing five words and IRET resumes.
struct Handler { Task* task; FarPtr proc; u16 id; };
std::vector<Handler> g_handlers;
u16 g_nextHandler = 1;
std::map<Task*, FarPtr> g_declined;      // fault nobody handled: taken by the default action when it recurs

void chainNext(Cpu& c);
void enterHandler(Cpu& c, const Handler& h, u16 exc) {
    static const FarPtr back = api::addHostEntry(chainNext, "TOOLHELP chain");
    c.push16(h.id);
    c.push16(exc);
    c.push16(c.ax());
    c.push16(back.sel());
    c.push16(back.off());
    c.loadSeg(S_CS, h.proc.sel());
    c.eip = h.proc.off();
}
bool startHandlers(Cpu& c, u16 exc) {
    std::erase_if(g_handlers, [](const Handler& h) { return !callable(h.proc); });
    if (g_handlers.empty()) return false;
    c.push16(u16(c.flags()));
    c.push16(c.cs());
    c.push16(u16(c.eip));
    enterHandler(c, g_handlers.back(), exc);
    return true;
}
void chainNext(Cpu& c) {                 // the handler returned with RETF: SP is at the saved AX
    u16 ax = c.pop16(), exc = c.pop16(), id = c.pop16();
    c.ax(ax);
    for (size_t i = g_handlers.size(); i-- > 0;)
        if (g_handlers[i].id < id) { enterHandler(c, g_handlers[i], exc); return; }
    u16 ip = c.pop16(), cs = c.pop16(), fl = c.pop16();
    c.setFlags(fl);
    c.loadSeg(S_CS, cs);
    c.eip = ip;
    if (exc != INT_3 && exc != INT_1) g_declined[sched::cur()] = FarPtr(cs, ip);   // run into it once more
}
bool faultFilter(Cpu& c, const GuestFault& f) {
    if (g_handlers.empty()) return false;
    auto it = g_declined.find(sched::cur());
    if (it != g_declined.end()) {
        bool same = it->second == FarPtr(c.cs(), u16(c.eip));
        g_declined.erase(it);
        if (same) return false;
    }
    switch (f.kind) {
    case GuestFault::DivideByZero: return startHandlers(c, INT_DIV0);
    case GuestFault::InvalidOpcode: return startHandlers(c, INT_UDINSTR);
    case GuestFault::Stack: return startHandlers(c, INT_STKFAULT);
    default: return startHandlers(c, INT_GPFAULT);
    }
}
u16 InterruptRegister(u16 h, FarPtr proc) {
    Task* t = taskArg(h);
    if (!t || !callable(proc)) return 0;
    for (const Handler& x : g_handlers) if (x.task == t) return 0;
    g_handlers.push_back({t, proc, g_nextHandler++});
    static bool installed = false;
    if (!installed) {
        installed = true;
        dos::setFaultFilter(faultFilter);
        setIntHandler(3, [](Cpu& c) { return startHandlers(c, INT_3); });
        setIntHandler(1, [](Cpu& c) { return startHandlers(c, INT_1); });
    }
    return 1;
}
u16 InterruptUnRegister(u16 h) {
    Task* t = taskArg(h);
    return std::erase_if(g_handlers, [&](const Handler& x) { return x.task == t; }) != 0;
}
u16 Wep(s16) { return 1; }
}  // namespace

bool toolhelp::wantsNotify() { return !g_notify.empty(); }
bool toolhelp::notify(u16 id, u32 data) {
    Task* t = sched::cur();
    if (!t || g_notify.empty() || std::count(g_inNotify.begin(), g_inNotify.end(), t)) return false;
    struct Inside {
        Task* t;
        explicit Inside(Task* x) : t(x) { g_inNotify.push_back(x); }
        ~Inside() { std::erase(g_inNotify, t); }
    } inside(t);
    // A task that is being loaded has no stack of its own yet.
    Cpu& c = t->cpu;
    std::optional<api::Scratch> stack;
    const u16 oldSS = c.ss(), oldSP = c.sp();
    if (!mem::valid(FarPtr(oldSS, 0), 2, true) || oldSP < 0x200) {
        stack.emplace(0x4000u);
        c.loadSeg(S_SS, stack->ptr().sel());
        c.sp(0x3FF0);
    }
    struct Restore { Cpu& c; u16 ss, sp; bool lent; ~Restore() { if (lent) { c.sel[S_SS] = ss; c.sp(sp); c.refreshSegs(); } } }
        restore{c, oldSS, oldSP, stack.has_value()};
    const u16 need = id == NFY_TASKIN || id == NFY_TASKOUT ? NF_TASKSWITCH : id == NFY_RIP ? NF_RIP : 0;
    std::vector<Notify> list = g_notify;                 // callbacks may register and unregister
    for (size_t i = list.size(); i-- > 0;) {
        if (!callable(list[i].proc) || (list[i].flags & need) != need) continue;
        api::CallOpts o;
        o.ax = list[i].task->hInst;
        if (api::callFar(list[i].proc, api::Args().w(id).d(data), o) & 0xFFFF) return true;
    }
    return false;
}

void ext::registerToolhelp() {
    api::ModuleDef& m = api::module("TOOLHELP");
    m.fn(1, "WEP", &Wep);
    m.fn(50, "GLOBALHANDLETOSEL", &GlobalHandleToSel);
    m.fn(51, "GLOBALFIRST", &GlobalFirst);
    m.fn(52, "GLOBALNEXT", &GlobalNext);
    m.fn(53, "GLOBALINFO", &GlobalInfo);
    m.fn(54, "GLOBALENTRYHANDLE", &GlobalEntryHandle);
    m.fn(55, "GLOBALENTRYMODULE", &GlobalEntryModule);
    m.fn(56, "LOCALINFO", &LocalInfo);
    m.fn(57, "LOCALFIRST", &LocalFirst);
    m.fn(58, "LOCALNEXT", &LocalNext);
    m.fn(59, "MODULEFIRST", &ModuleFirst);
    m.fn(60, "MODULENEXT", &ModuleNext);
    m.fn(61, "MODULEFINDNAME", &ModuleFindName);
    m.fn(62, "MODULEFINDHANDLE", &ModuleFindHandle);
    m.fn(63, "TASKFIRST", &TaskFirst);
    m.fn(64, "TASKNEXT", &TaskNext);
    m.fn(65, "TASKFINDHANDLE", &TaskFindHandle);
    m.fn(66, "STACKTRACEFIRST", &StackTraceFirst);
    m.fn(67, "STACKTRACECSIPFIRST", &StackTraceCSIPFirst);
    m.fn(68, "STACKTRACENEXT", &StackTraceNext);
    m.fn(69, "CLASSFIRST", &ClassFirst);
    m.fn(70, "CLASSNEXT", &ClassNext);
    m.fn(71, "SYSTEMHEAPINFO", &SystemHeapInfo);
    m.fn(72, "MEMMANINFO", &MemManInfo);
    m.fn(73, "NOTIFYREGISTER", &NotifyRegister);
    m.fn(74, "NOTIFYUNREGISTER", &NotifyUnRegister);
    m.fn(75, "INTERRUPTREGISTER", &InterruptRegister);
    m.fn(76, "INTERRUPTUNREGISTER", &InterruptUnRegister);
    m.fn(77, "TERMINATEAPP", &TerminateApp);
    m.fn(78, "MEMORYREAD", &MemoryRead);
    m.fn(79, "MEMORYWRITE", &MemoryWrite);
    m.fn(80, "TIMERCOUNT", &TimerCount);
    m.fn(81, "TASKSETCSIP", &TaskSetCSIP);
    m.fn(82, "TASKGETCSIP", &TaskGetCSIP);
    m.fn(83, "TASKSWITCH", &TaskSwitch);
    sched::onTaskExit([](Task& t) {
        std::erase_if(g_notify, [&](const Notify& n) { return n.task == &t; });
        listenersChanged();
        std::erase_if(g_handlers, [&](const Handler& h) { return h.task == &t; });
        g_declined.erase(&t);
        if (toolhelp::wantsNotify()) toolhelp::notify(NFY_EXITTASK, t.exitCode & 0xFF);
    });
}
