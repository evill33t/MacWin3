// x87 FPU (80387 behaviour). Registers are true 80-bit extended values handled by an integer soft-float,
// because arm64 has no 80-bit long double and 64-bit integers must survive FILD/FISTP unchanged.
#pragma once
#include "core/cpu.h"

// Same layout as an m80 operand: significand with explicit integer bit, then sign and biased exponent.
struct F80 {
    u64 m = 0;
    u16 se = 0;
    bool sign() const { return se >> 15; }
    int exp() const { return se & 0x7FFF; }
    bool operator==(const F80&) const = default;

    static F80 fromDouble(double d);  // exact
    static F80 fromInt(s64 v);        // exact
    double toDouble() const;          // rounded to nearest; no FPU status side effects
};

struct Fpu {
    enum Status : u16 {
        IE = 0x01, DE = 0x02, ZE = 0x04, OE = 0x08, UE = 0x10, PE = 0x20,
        SF = 0x40, ES = 0x80, C0 = 0x100, C1 = 0x200, C2 = 0x400, C3 = 0x4000, BUSY = 0x8000,
        CC = C0 | C1 | C2 | C3,
    };

    F80 reg[8];          // physical registers; ST(i) is reg[(top + i) & 7]
    u8 emptyMask = 0xFF; // bit n set: physical register n is tagged empty
    u8 top = 0;
    u16 cw = 0x037F;
    u16 sw = 0;          // without the TOP field; use status()
    u16 opcode = 0;      // last non-control instruction: 11 opcode bits, its address, its operand
    u32 ip = 0, dp = 0;
    u16 cs = 0, ds = 0;
    // An unmasked exception became pending. The AT raises IRQ 13 for it; the interpreter delivers that as
    // INT 75h before the next waiting FPU instruction. Results are always the masked responses.
    bool irq = false;

    void reset();                       // FNINIT
    u16 status() const { return u16(sw | top << 11); }
    void setStatus(u16 v);
    void setControl(u16 v);
    u16 tagWord() const;
    void setTagWord(u16 tw);

    // Convenience for native code that shares the FPU with the guest (WIN87EM, printf-like helpers).
    bool isEmpty(int i = 0) const { return emptyMask >> ((top + i) & 7) & 1; }
    F80& st(int i = 0) { return reg[(top + i) & 7]; }
    const F80& st(int i = 0) const { return reg[(top + i) & 7]; }
    void push(F80 v);                   // with stack overflow detection
    void push(double v) { push(F80::fromDouble(v)); }
    void drop();                        // pops ST(0)
    double popDouble() { double d = st().toDouble(); drop(); return d; }

    void raise(u16 exceptions);         // sets sticky flags, ES/B and irq as the control word demands
};

// Executes one ESC instruction. op = (first byte & 7) << 8 | modrm. For memory forms seg/off locate the
// operand; o32 selects the 32-bit layouts of FSTENV and friends. ip is the instruction's own offset.
// Throws GuestFault (memory faults, undefined encodings) before any state was changed.
void fpuExecute(Cpu& c, u32 op, int seg, u32 off, bool o32, u32 ip);
// True for control instructions that do not wait for pending exceptions (FNINIT, FNSTSW ...).
bool fpuIsNoWait(u32 op);
