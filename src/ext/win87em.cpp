// WIN87EM: the floating point library every Microsoft C program with floating point code links to. The
// processor always has an FPU here, so only its control interface is needed, not the emulator.
#include <algorithm>
#include <map>

#include "common/log.h"
#include "core/api.h"
#include "core/task.h"
#include "ext/ext.h"
#include "ext/fpustate.h"
#include "kernel/module.h"

namespace {
std::map<Task*, FarPtr> g_handler;       // exception routine of the C run-time library, per program

// Code passed to the handler in AL, as _FPE_xxx in the C headers.
u8 exceptionCode(const Fpu& f) {
    u16 sw = u16(f.status() & ~f.cw);
    if (sw & Fpu::IE) {
        if (f.status() & Fpu::SF) return f.status() & Fpu::C1 ? 0x8A : 0x8B;     // stack overflow, underflow
        return 0x81;
    }
    if (sw & Fpu::ZE) return 0x83;
    if (sw & Fpu::DE) return 0x82;
    if (sw & Fpu::OE) return 0x84;
    if (sw & Fpu::UE) return 0x85;
    if (sw & Fpu::PE) return 0x86;
    return 0;
}
void clearExceptions(Fpu& f) {
    f.setStatus(f.status() & 0x7F00);
    f.irq = false;
}
// The coprocessor reports unmasked exceptions through INT 75h.
bool fpuInterrupt(Cpu& c) {
    u8 code = exceptionCode(*c.fpu);
    clearExceptions(*c.fpu);
    auto it = g_handler.find(sched::cur());
    if (!code || it == g_handler.end() || !(mem::valid(it->second) || api::isHostEntry(it->second))) return true;
    api::CallOpts o;
    o.ax = code;
    o.setDS = false;
    Task* t = sched::cur();
    if (Module* m = kernel::moduleFrom(it->second.sel()); m && m->isDll && m->dgroup) c.loadSeg(S_DS, m->dgroup);
    else if (t && t->hInst) c.loadSeg(S_DS, t->hInst);
    LOG("fpu", "floating point exception %02X", code);
    api::callFar(it->second, {}, o);
    return true;
}
void execute(Cpu& c, u16 op) { fpuExecute(c, op, S_DS, 0, false, c.eip); }

void fpMath(Cpu& c) {
    Fpu& f = *c.fpu;
    Task* t = sched::cur();
    switch (c.bx()) {
    case 0:                              // attach
        f.reset();
        c.ax(0);
        c.cf = false;
        break;
    case 1:                              // reset
        f.reset();
        f.irq = false;
        break;
    case 2:                              // detach
        g_handler.erase(t);
        clearExceptions(f);
        break;
    case 3: {                            // exception handler in DX:AX
        FarPtr p(c.dx(), c.ax());
        if (p.sel()) g_handler[t] = p; else g_handler.erase(t);
        break;
    }
    case 4: f.setControl(c.ax()); break;
    case 5: c.ax(f.cw); break;
    case 6: {                            // round ST(0) with the rounding mode of the control word in AX
        u16 cw = f.cw;
        f.cw = u16((cw & ~0x0C00) | (c.ax() & 0x0C00));
        execute(c, 0x1FC);               // FRNDINT
        f.cw = cw;
        break;
    }
    case 7: {                            // pop ST(0) into DX:AX
        execute(c, 0x1FC);
        double d = f.popDouble();
        bool fits = d >= -2147483648.0 && d <= 2147483647.0;
        if (!fits) f.raise(Fpu::IE);
        c.dxax(fits ? u32(s32(d)) : 0x80000000u);
        break;
    }
    case 8: c.ax(f.status()); break;
    case 9: clearExceptions(f); break;
    case 10: {                           // registers in use
        int n = 0;
        for (int i = 0; i < 8; i++) n += !f.isEmpty(i);
        c.ax(u16(n));
        break;
    }
    case 11: c.dxax(1); break;           // a coprocessor is present
    default:
        LOG("fpu", "__FPMATH function %d", c.bx());
        c.dxax(0);
        break;
    }
}

u16 Info(FarPtr p, u16 size) {           // version, save area size, data and code segment, coprocessor flag, 0
    static const FarPtr self = api::lookup("WIN87EM", 1);
    u16 info[6] = {0x0600, fpustate::kSize, 0, self.sel(), 1, 0};
    size = std::min<u16>(size, sizeof info);
    std::memcpy(mem::ptr(p, size), info, size);
    return 0;
}
u16 Save(FarPtr p, u16 size) {
    if (size < fpustate::kSize) return 1;
    fpustate::save(*cpu().fpu, mem::ptr(p, fpustate::kSize));
    cpu().fpu->reset();
    return 0;
}
u16 Restore(FarPtr p, u16 size) {
    if (size < fpustate::kSize) return 1;
    fpustate::restore(*cpu().fpu, mem::ptr(p, fpustate::kSize));
    return 0;
}
s16 Wep(s16) { return 1; }
}  // namespace

void ext::registerWin87em() {
    api::ModuleDef& m = api::module("WIN87EM");
    m.raw(1, "__FPMATH", 0, fpMath);
    m.fn(2, "WEP", &Wep);
    m.fn(3, "__WINEM87INFO", &Info);
    m.fn(4, "__WINEM87RESTORE", &Restore);
    m.fn(5, "__WINEM87SAVE", &Save);
    setIntHandler(0x75, fpuInterrupt);
    sched::onTaskExit([](Task& t) { g_handler.erase(&t); });
}
