#include "core/memory.h"

#include <sys/mman.h>

#include <algorithm>
#include <map>
#include <stdexcept>

#include "common/log.h"

namespace mem {

u8* g_arena = nullptr;
Descriptor g_ldt[8192];

namespace {
constexpr u32 kArenaStart = 0x10000;       // keep linear 0 unmapped-looking: 0 means "no block"
// Video memory and ROM keep their real-mode addresses: a selector whose base is set to a hardware address
// must never alias somebody's block. The kernel fills this range, the allocator skips it.
constexpr u32 kAdapterStart = 0xA0000, kAdapterEnd = 0x100000;
std::map<u32, u32> g_used;                 // base -> size
std::map<u32, u32> g_free;                 // base -> size, coalesced
int g_nextSel = 0x20;                      // low selectors are reserved for fixed system segments

constexpr u32 roundUp(u32 n) { return (n + 15) & ~15u; }
}  // namespace

void init() {
    if (g_arena) return;
    // Nothing else of the process may come to lie within reach of a 32-bit base plus a 32-bit offset. All accesses are
    // checked; should a check ever be wrong, this ends the program at that place instead of changing host memory.
    constexpr size_t kBefore = size_t(1) << 32, kReach = size_t(1) << 33;
    void* p = mmap(nullptr, kBefore + kReach, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) throw std::runtime_error("cannot reserve guest memory");
    u8* arena = static_cast<u8*>(p) + kBefore;
    if (mprotect(arena, kArenaSize, PROT_READ | PROT_WRITE) != 0) throw std::runtime_error("cannot use guest memory");
    g_arena = arena;
    g_free[kArenaStart] = kAdapterStart - kArenaStart;
    g_free[kAdapterEnd] = kArenaSize - kAdapterEnd;
}

u16 allocSelectors(int count, bool system) {
    if (count <= 0) return 0;
    const int limit = system ? 8192 : 8192 - 64;
    // Next-fit, so freed selectors are not recycled at once: stale pointers fault instead of aliasing.
    for (int pass = 0; pass < 2; pass++) {
        int start = pass == 0 ? g_nextSel : 0x20;
        int run = 0;
        for (int i = start; i < limit; i++) {
            run = (g_ldt[i].flags == 0 && g_ldt[i].owner == 0) ? run + 1 : 0;
            if (run == count) {
                int first = i - count + 1;
                for (int k = first; k <= i; k++) g_ldt[k] = Descriptor{0, 0, kPresent | kWritable, 0};
                g_nextSel = i + 1 < 8192 ? i + 1 : 0x20;
                return u16(first << 3 | 7);
            }
        }
    }
    WARN("mem", "out of selectors (%d requested)", count);
    return 0;
}

void freeSelectors(u16 first, int count) {
    for (int i = first >> 3, end = std::min(i + count, 8192); i < end; i++) g_ldt[i] = Descriptor{};
}

void setDescriptor(u16 sel, u32 base, u32 limit, u8 flags, u16 owner) {
    if (base >= kArenaSize) {
        limit = 0;
        flags = u8((flags & ~kPresent) | kWritable);        // non-zero, so the selector stays allocated
    } else {
        limit = std::min(limit, kArenaSize - 1 - base);
    }
    g_ldt[sel >> 3] = Descriptor{base, limit, flags, owner};
}

u32 linearAlloc(u32 size) {
    if (size > kArenaSize) return 0;
    size = roundUp(std::max<u32>(size, 16));
    // Best fit keeps large holes available for huge blocks.
    auto best = g_free.end();
    for (auto it = g_free.begin(); it != g_free.end(); ++it)
        if (it->second >= size && (best == g_free.end() || it->second < best->second)) {
            best = it;
            if (it->second == size) break;
        }
    if (best == g_free.end()) return 0;
    u32 base = best->first, have = best->second;
    g_free.erase(best);
    if (have > size) g_free[base + size] = have - size;
    g_used[base] = size;
    std::memset(g_arena + base, 0, size);
    return base;
}

void linearFree(u32 base) {
    auto it = g_used.find(base);
    if (it == g_used.end()) return;
    u32 size = it->second;
    g_used.erase(it);
    auto nxt = g_free.lower_bound(base);
    if (nxt != g_free.begin()) {
        auto prv = std::prev(nxt);
        if (prv->first + prv->second == base) { base = prv->first; size += prv->second; g_free.erase(prv); }
    }
    if (nxt != g_free.end() && base + size == nxt->first) { size += nxt->second; g_free.erase(nxt); }
    g_free[base] = size;
}

u32 linearSize(u32 base) { auto it = g_used.find(base); return it == g_used.end() ? 0 : it->second; }
u32 linearFreeBytes() { u64 n = 0; for (auto& f : g_free) n += f.second; return u32(std::min<u64>(n, 0xFFFFFFFFu)); }
u32 linearLargestFree() { u32 n = 0; for (auto& f : g_free) n = std::max(n, f.second); return n; }

void fault(u16 sel, u32 off, const char* what) {
    GuestFault f;
    f.kind = GuestFault::GP;
    f.sel = sel;
    f.off = off;
    f.what = what;
    throw f;
}

bool valid(FarPtr p, u32 len, bool write) {
    const Descriptor& d = g_ldt[p.sel() >> 3];
    if (!(d.flags & kPresent) || (d.flags & kHost)) return false;
    if (write && !(d.flags & kWritable)) return false;
    return u64(p.off()) + len <= u64(d.limit) + 1;
}

u8* hugePtr(FarPtr p, u32 len) {
    const Descriptor& d = g_ldt[p.sel() >> 3];
    if (!(d.flags & kPresent)) fault(p.sel(), p.off(), "huge access");
    if (u64(p.off()) + len <= u64(d.limit) + 1) return g_arena + d.base + p.off();
    // Walk the tiled selectors: every following one must continue the same linear block. The length comes from the
    // program, so the sum may not fit into 32 bits.
    const u64 base = d.base, need = u64(p.off()) + len;
    const u32 first = p.sel() >> 3;
    if (d.limit < 0xFFFF) fault(p.sel(), d.limit + 1, "huge access past the block");
    for (u64 i = 1, covered = 0x10000; covered < need; covered += 0x10000, i++) {
        const Descriptor* n = first + i < 8192 ? &g_ldt[first + i] : nullptr;
        if (!n || !(n->flags & kPresent) || n->base != base + covered || covered + n->limit + 1 < std::min(need, covered + 0x10000))
            fault(p.sel(), u32(covered), "huge access past the block");
    }
    return g_arena + base + p.off();
}

FarPtr hugeAdd(FarPtr p, u32 n) {
    u32 t = p.off() + n;
    return FarPtr(u16(p.sel() + (t >> 16) * kSelInc), u16(t));
}

size_t strLen(FarPtr p) {
    const Descriptor& d = g_ldt[p.sel() >> 3];
    ptr(p, 1);
    u32 maxLen = d.limit + 1 - p.off();
    const u8* s = g_arena + d.base + p.off();
    const void* e = std::memchr(s, 0, maxLen);
    if (!e) fault(p.sel(), d.limit + 1, "unterminated string");
    return size_t(static_cast<const u8*>(e) - s);
}

std::string str(FarPtr p, size_t max) {
    if (!p) return {};
    const Descriptor& d = g_ldt[p.sel() >> 3];
    const u8* s = ptr(p, 1);
    size_t avail = std::min<size_t>(size_t(d.limit) + 1 - p.off(), max);
    size_t n = 0;
    while (n < avail && s[n]) n++;
    return std::string(reinterpret_cast<const char*>(s), n);
}

size_t putStr(FarPtr p, std::string_view s, size_t cap) {
    if (!cap) return 0;
    size_t n = std::min(s.size(), cap - 1);
    u8* d = ptr(p, u32(n + 1));
    std::memcpy(d, s.data(), n);
    d[n] = 0;
    return n;
}

static s16 clamp16(int v) { return s16(std::clamp(v, -32768, 32767)); }
Rect rdRect(FarPtr p) { return {rds16(p), rds16(p + 2), rds16(p + 4), rds16(p + 6)}; }
void wrRect(FarPtr p, const Rect& r) {
    s16 v[4] = {clamp16(r.left), clamp16(r.top), clamp16(r.right), clamp16(r.bottom)};
    std::memcpy(ptr(p, 8), v, 8);
}
Point rdPoint(FarPtr p) { return {rds16(p), rds16(p + 2)}; }
void wrPoint(FarPtr p, Point pt) { wr<s16>(p, clamp16(pt.x)); wr<s16>(p + 2, clamp16(pt.y)); }

}  // namespace mem
