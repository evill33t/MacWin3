// Guest memory: one linear arena plus an LDT of 8192 descriptors. The guest runs in 16-bit protected
// mode, so every guest pointer is selector:offset; bounds violations raise GuestFault.
#pragma once
#include "common/types.h"

struct GuestFault {
    enum Kind { GP, NotPresent, Stack, InvalidOpcode, DivideByZero, Bound } kind = GP;
    u16 sel = 0;
    u32 off = 0;
    std::string what;
};

namespace mem {

constexpr u32 kArenaSize = 512u << 20;  // reserved address space; pages are touched lazily
// Every descriptor that is marked present lies inside the arena; all accesses rely on that. Change base, limit or
// flags on behalf of a program only through setDescriptor(), which sees to it.

enum DescFlags : u8 {
    kPresent = 1,
    kCode = 2,
    kWritable = 4,
    kBig = 8,      // 32-bit default operand/address size
    kHost = 16,    // the API thunk segment
    kFreeSel = 0,
};

struct Descriptor {
    u32 base = 0;
    u32 limit = 0;  // last valid offset
    u8 flags = 0;
    u16 owner = 0;  // global handle that owns the selector (0 = none)
};

extern u8* g_arena;
extern Descriptor g_ldt[8192];

void init();

// Selectors look like Windows LDT selectors: (index << 3) | 7.
constexpr u16 kSelInc = 8;
// Consecutive; returns the first, 0 on failure. The last few are kept for the system: cleaning up after a program that
// has used up all others needs a stack and strings, too.
u16 allocSelectors(int count, bool system = false);
void freeSelectors(u16 first, int count);
inline Descriptor& desc(u16 sel) { return g_ldt[sel >> 3]; }
// Cuts off what lies outside the arena. A segment that begins there stays allocated, but is not present.
void setDescriptor(u16 sel, u32 base, u32 limit, u8 flags, u16 owner = 0);

// Linear arena allocator (16-byte aligned). Returned blocks are zeroed. 0 = out of memory.
u32 linearAlloc(u32 size);
void linearFree(u32 base);
u32 linearSize(u32 base);
u32 linearFreeBytes();
u32 linearLargestFree();

// Checked access. ptr() returns a host pointer valid for len bytes, or throws GuestFault.
[[noreturn]] void fault(u16 sel, u32 off, const char* what);
inline u8* ptr(FarPtr p, u32 len = 1) {
    const Descriptor& d = g_ldt[p.sel() >> 3];
    if (!(d.flags & kPresent) || u64(p.off()) + len > u64(d.limit) + 1) [[unlikely]]
        fault(p.sel(), p.off(), "native access");
    return g_arena + d.base + p.off();
}
// A whole segment for code that checks its offsets itself. No bytes when the segment is not present: a program can turn
// any selector it knows into such a one, also those of its own segments.
struct SegBytes { u8* p = nullptr; u32 size = 0; };
inline SegBytes segment(u16 sel) {
    const Descriptor& d = g_ldt[sel >> 3];
    return d.flags & kPresent ? SegBytes{g_arena + d.base, d.limit + 1} : SegBytes{};
}
// Huge pointer access: may run past 64K when the block spans consecutive selectors (they alias one
// linear block, so the first selector's base + offset + len is contiguous).
u8* hugePtr(FarPtr p, u32 len);
FarPtr hugeAdd(FarPtr p, u32 n);
bool valid(FarPtr p, u32 len = 1, bool write = false);  // never throws

template <class T> inline T rd(FarPtr p) { T t; std::memcpy(&t, ptr(p, sizeof(T)), sizeof(T)); return t; }
template <class T> inline void wr(FarPtr p, T t) { std::memcpy(ptr(p, sizeof(T)), &t, sizeof(T)); }
inline u8 rd8(FarPtr p) { return rd<u8>(p); }
inline u16 rd16(FarPtr p) { return rd<u16>(p); }
inline s16 rds16(FarPtr p) { return rd<s16>(p); }
inline u32 rd32(FarPtr p) { return rd<u32>(p); }
inline FarPtr rdFar(FarPtr p) { return FarPtr(rd<u32>(p)); }
inline void wr8(FarPtr p, u8 v) { wr<u8>(p, v); }
inline void wr16(FarPtr p, u16 v) { wr<u16>(p, v); }
inline void wr32(FarPtr p, u32 v) { wr<u32>(p, v); }
inline void wrFar(FarPtr p, FarPtr v) { wr<u32>(p, v.v); }

// Strings are raw guest bytes (Windows-1252). Convert with text::toUtf8 only at the platform edge.
std::string str(FarPtr p, size_t max = 65535);
size_t strLen(FarPtr p);
// Copies at most cap-1 bytes + NUL; returns the number of characters copied (without NUL).
size_t putStr(FarPtr p, std::string_view s, size_t cap);

Rect rdRect(FarPtr p);
void wrRect(FarPtr p, const Rect& r);  // clamps to s16
Point rdPoint(FarPtr p);
void wrPoint(FarPtr p, Point pt);

}  // namespace mem

namespace text {
std::string toUtf8(std::string_view cp1252);
std::string fromUtf8(std::string_view utf8);       // unmappable -> '?', best-fit for quotes/dashes
std::string oemToAnsi(std::string_view cp437);
std::string ansiToOem(std::string_view cp1252);
u8 upper(u8 c);  // cp1252 aware
u8 lower(u8 c);
std::string upperStr(std::string_view s);
int icmp(std::string_view a, std::string_view b);
}
