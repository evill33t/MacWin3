// 80386 user-mode interpreter for 16-bit protected-mode code (32-bit operand/address prefixes and
// 32-bit code segments supported) with an x87 FPU.
#pragma once
#include <atomic>

#include "core/memory.h"

enum { R_AX, R_CX, R_DX, R_BX, R_SP, R_BP, R_SI, R_DI };
enum { S_ES, S_CS, S_SS, S_DS, S_FS, S_GS };

struct Fpu;

struct Cpu {
    u32 gpr[8] = {};
    u32 eip = 0;
    u16 sel[6] = {};
    struct SegCache { u32 base = 0, limit = 0; u8 flags = 0; } seg[6];

    // Lazy-ish flags: ZF/SF/PF derive from flagRes (sign-extended result); others are explicit bits.
    u32 flagRes = 1;   // ZF = (flagRes == 0), SF = bit 31, PF from low byte via flagPar
    u8 flagPar = 1;    // byte whose parity gives PF
    bool cf = false, of = false, af = false, df = false, iflag = true, tf = false;
    u32 otherFlags = 0x0002;

    std::unique_ptr<Fpu> fpu;
    u64 icount = 0;

    Cpu();
    ~Cpu();
    Cpu(const Cpu&) = delete;

    u16 r16(int i) const { return u16(gpr[i]); }
    void set16(int i, u16 v) { gpr[i] = (gpr[i] & 0xFFFF0000u) | v; }
    u16 ax() const { return r16(R_AX); }   void ax(u16 v) { set16(R_AX, v); }
    u16 bx() const { return r16(R_BX); }   void bx(u16 v) { set16(R_BX, v); }
    u16 cx() const { return r16(R_CX); }   void cx(u16 v) { set16(R_CX, v); }
    u16 dx() const { return r16(R_DX); }   void dx(u16 v) { set16(R_DX, v); }
    u16 si() const { return r16(R_SI); }   void si(u16 v) { set16(R_SI, v); }
    u16 di() const { return r16(R_DI); }   void di(u16 v) { set16(R_DI, v); }
    u16 bp() const { return r16(R_BP); }   void bp(u16 v) { set16(R_BP, v); }
    u16 sp() const { return r16(R_SP); }   void sp(u16 v) { set16(R_SP, v); }
    u8 al() const { return u8(gpr[R_AX]); }        void al(u8 v) { gpr[R_AX] = (gpr[R_AX] & ~0xFFu) | v; }
    u8 ah() const { return u8(gpr[R_AX] >> 8); }   void ah(u8 v) { gpr[R_AX] = (gpr[R_AX] & ~0xFF00u) | (u32(v) << 8); }
    u8 bl() const { return u8(gpr[R_BX]); }        u8 bh() const { return u8(gpr[R_BX] >> 8); }
    u8 cl() const { return u8(gpr[R_CX]); }        u8 ch() const { return u8(gpr[R_CX] >> 8); }
    u8 dl() const { return u8(gpr[R_DX]); }        u8 dh() const { return u8(gpr[R_DX] >> 8); }
    u16 cs() const { return sel[S_CS]; }
    u16 ds() const { return sel[S_DS]; }
    u16 es() const { return sel[S_ES]; }
    u16 ss() const { return sel[S_SS]; }
    void dxax(u32 v) { ax(u16(v)); dx(u16(v >> 16)); }

    // Loads a segment register and its cache; throws GuestFault for an invalid selector.
    // A null selector may be loaded into DS/ES/FS/GS; using it then faults.
    void loadSeg(int s, u16 selector);
    // Re-reads all caches; call after any descriptor changed (heap moved a block). Selectors that
    // became invalid turn into null caches.
    void refreshSegs();

    u32 flags() const;
    void setFlags(u32 f);

    void push16(u16 v);
    void push32(u32 v);
    u16 pop16();
    u32 pop32();
    FarPtr ssPtr(int delta = 0) const { return FarPtr(sel[S_SS], u16(sp() + delta)); }

    // Executes until the host-return trap (thunk index 0) is reached.
    void run();
    // Executes at most n instructions (tests). Returns false when the return trap was hit.
    bool step(u64 n);
    // Set from another thread to make run() call cpuPoll() soon. The interpreter only glances at it; cpuPoll takes it
    // back with an exchange, so that it sees what the other thread had written before.
    std::atomic<bool> poll{false};
};

// Implemented in core/api.cpp, called by the interpreter:
//  - opcode F1 imm16 inside the kHost segment: host call. Never seen elsewhere (else #UD).
//  - INT n
void cpuHostCall(Cpu& c, u16 index);
void cpuInterrupt(Cpu& c, u8 n);
void cpuPoll(Cpu& c);
