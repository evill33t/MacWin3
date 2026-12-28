// Private to the interpreter (cpu.cpp, fpu.cpp): checked guest memory access through the segment caches.
#pragma once
#include "core/cpu.h"

namespace cpudetail {

#define MW_AI inline __attribute__((always_inline))

// Raises the exception an access through segment s at off causes (null selector, read-only segment,
// limit violation). SS faults are reported as stack faults, everything else as #GP.
[[noreturn]] void segFault(const Cpu& c, int s, u32 off, u32 size, bool write);
[[noreturn]] void raise(GuestFault::Kind k, u16 sel, u32 off, const char* what);

// "present" is bit 0, so limit + (flags & 1) is the number of accessible bytes: 0 for a null cache.
static_assert(mem::kPresent == 1);
MW_AI bool canRead(const Cpu& c, int s, u32 off, u32 size) {
    const Cpu::SegCache& g = c.seg[s];
    return u64(off) + size <= u64(g.limit) + (g.flags & 1u);
}
MW_AI bool canWrite(const Cpu& c, int s, u32 off, u32 size) {
    const Cpu::SegCache& g = c.seg[s];
    return u64(off) + size <= u64(g.limit) + (g.flags & 1u) && (g.flags & mem::kWritable);
}
MW_AI u8* readPtr(const Cpu& c, int s, u32 off, u32 size) {
    if (!canRead(c, s, off, size)) [[unlikely]] segFault(c, s, off, size, false);
    return mem::g_arena + c.seg[s].base + off;
}
MW_AI u8* writePtr(const Cpu& c, int s, u32 off, u32 size) {
    if (!canWrite(c, s, off, size)) [[unlikely]] segFault(c, s, off, size, true);
    return mem::g_arena + c.seg[s].base + off;
}
template <class T> MW_AI T load(const Cpu& c, int s, u32 off) {
    T v;
    std::memcpy(&v, readPtr(c, s, off, sizeof(T)), sizeof(T));
    return v;
}
template <class T> MW_AI void store(const Cpu& c, int s, u32 off, T v) {
    std::memcpy(writePtr(c, s, off, sizeof(T)), &v, sizeof(T));
}

}  // namespace cpudetail

// Optional observer for guest exceptions. Called by run()/step() with CS:IP on the faulting instruction
// before the GuestFault leaves the interpreter. Returning true means the hook redirected the guest (for
// example into an INT 0 handler the program installed) and execution continues at the current CS:IP.
using CpuFaultHook = bool (*)(Cpu& c, const GuestFault& f);
extern CpuFaultHook g_cpuFaultHook;
