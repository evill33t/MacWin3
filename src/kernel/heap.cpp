// Global heap, selector functions, pointer validation and the local heap.
#include <chrono>
#include <thread>

#include "common/guestclock.h"
#include "kernel/dosfs.h"
#include "kernel/kernel_internal.h"

using namespace win16;

namespace kernel {
namespace {

// ==================================================================================================
// Global heap
// ==================================================================================================
constexpr u32 kGrain = 32;                    // enhanced mode arena granularity; programs see it in GlobalSize
constexpr u32 kMaxGlobal = 0x00FF0000;        // 16 MB - 64 KB, the documented enhanced mode limit
constexpr u32 kPretendRam = 0x01000000;       // what GetFreeSpace is based on; larger values overflow old code

std::unique_ptr<GBlock> g_blk[8192];
u32 g_usedBytes = 0;

u32 roundSize(u32 n) { return (n + kGrain - 1) & ~(kGrain - 1); }
int tilesFor(u32 size) { return size > 0x10000 ? int((size + 0xFFFF) >> 16) : 1; }
bool ldtFree(int i) { return i < 8192 && mem::g_ldt[i].flags == 0 && mem::g_ldt[i].owner == 0; }

void writeTiles(const GBlock& b) {
    if (b.discarded) {
        // flags 0 makes every access fault; the owner keeps the selector reserved.
        mem::setDescriptor(b.sel, 0, 0, 0, b.handle);
        return;
    }
    // Like Windows, every selector's limit covers the rest of the block, so 32-bit code can address all of
    // it through the first one.
    for (int i = 0; i < b.tiles; i++) {
        u32 off = u32(i) << 16;
        mem::setDescriptor(u16(b.sel + i * mem::kSelInc), b.base + off, b.size - off - 1, b.desc, b.handle);
    }
}

void freeLinear(GBlock& b) {
    if (!b.base) return;
    if (b.dosMem) dos::dosMemFree(b.base); else mem::linearFree(b.base);
    b.base = 0;
}

u32 allocLinear(u32 size) {
    u32 base = mem::linearAlloc(size);
    if (!base) { releaseCachedResources(); base = mem::linearAlloc(size); }
    return base;
}

// Selectors made with AllocSelector or AllocDStoCSAlias keep naming the same bytes when a block moves.
void moveAliases(const GBlock& b, u32 oldBase, u32 oldSize) {
    for (int i = 0x20; i < 8192; i++) {
        const mem::Descriptor d = mem::g_ldt[i];
        if (!(d.flags & mem::kPresent) || d.owner == b.handle || (d.flags & mem::kHost)) continue;
        if (d.base < oldBase || d.base >= oldBase + oldSize) continue;
        const u16 s = u16(i << 3 | 7);
        mem::setDescriptor(s, b.base + (d.base - oldBase), d.limit, d.flags, d.owner);
        selectorsChanged(s, 1);
    }
}

void discardBlock(GBlock& b) {
    if (b.discarded) return;
    freeLinear(b);
    g_usedBytes -= b.size;
    if (b.tiles > 1) mem::freeSelectors(u16(b.sel + mem::kSelInc), b.tiles - 1);
    b.tiles = 1;
    b.size = 0;
    b.discarded = true;
    writeTiles(b);
    selectorsChanged(b.sel, 1);
}

u16 modifyBlock(GBlock& b, u16 flags) {
    if (flags & GMEM_SHARE) {
        b.flags |= GMEM_SHARE;
        Module* m = callerModule();
        if (m) b.owner = m->h;
    }
    if (b.pinned) return b.handle;
    if (flags & GMEM_DISCARDABLE) b.flags |= GMEM_DISCARDABLE;
    else b.flags &= u16(~GMEM_DISCARDABLE);
    if ((flags & (GMEM_MOVEABLE | GMEM_DISCARDABLE)) && !b.movable) {
        b.movable = true;
        b.handle = u16(b.sel & ~1);
        writeTiles(b);
    } else if (!(flags & (GMEM_MOVEABLE | GMEM_DISCARDABLE)) && b.movable && !b.discarded && flags == GMEM_MODIFY) {
        b.movable = false;
        b.handle = b.sel;
        writeTiles(b);
    }
    return b.handle;
}

}  // namespace

void selectorsChanged(u16 first, int count) {
    int lo = first >> 3, hi = lo + count;
    for (Task* t : sched::all())
        for (u16 s : t->cpu.sel) {
            int i = s >> 3;
            if (i >= lo && i < hi) { t->cpu.refreshSegs(); break; }
        }
}

// Windows clears data segment registers that still hold a selector being freed; otherwise a later
// "pop es" would fault.
static void clearFromRegisters(u16 first, int count) {
    int lo = first >> 3, hi = lo + count;
    for (Task* t : sched::all())
        for (int r : {S_ES, S_DS, S_FS, S_GS}) {
            int i = t->cpu.sel[r] >> 3;
            if (i >= lo && i < hi) t->cpu.sel[r] = 0;
        }
    selectorsChanged(0, 1);
    selectorsChanged(first, count);
}

GBlock* blockFrom(u16 h) {
    if ((h & 6) != 6) return nullptr;
    return g_blk[h >> 3].get();
}

void forEachBlock(const std::function<void(GBlock&)>& f) {
    for (int i = 0; i < 8192; i++) if (g_blk[i]) f(*g_blk[i]);
}

u16 currentOwner() {
    Task* t = sched::cur();
    return t && t->h ? t->h : kSystemOwner;
}

void setBlockOwner(u16 h, u16 owner) { if (GBlock* b = blockFrom(h)) b->owner = owner; }

u16 globalAllocEx(u16 flags, u32 size, u16 owner, u8 desc, u32 reserve) {
    if (size > kMaxGlobal) return 0;
    auto b = std::make_unique<GBlock>();
    b->flags = u16(flags & (GMEM_MOVEABLE | GMEM_DISCARDABLE | GMEM_SHARE | GMEM_NOTIFY));
    b->movable = flags & (GMEM_MOVEABLE | GMEM_DISCARDABLE);
    b->owner = owner;
    b->desc = desc;
    if (!size) {
        if (!b->movable) return 0;
        b->discarded = true;
    } else {
        b->size = roundSize(size);
        b->tiles = tilesFor(b->size);
        b->base = allocLinear(std::max(b->size, reserve));
        if (!b->base) { WARN("heap", "out of memory allocating %u bytes", size); return 0; }
    }
    b->sel = mem::allocSelectors(b->tiles);
    if (!b->sel) {
        releaseCachedResources();
        b->sel = mem::allocSelectors(b->tiles);
        if (!b->sel) { mem::linearFree(b->base); return 0; }
    }
    b->handle = b->movable ? u16(b->sel & ~1) : b->sel;
    g_usedBytes += b->size;
    writeTiles(*b);
    u16 h = b->handle;
    g_blk[b->sel >> 3] = std::move(b);
    return h;
}

u16 globalAlloc(u16 flags, u32 size, u16 owner) {
    return globalAllocEx(flags, size, owner ? owner : currentOwner(), mem::kPresent | mem::kWritable);
}

u16 globalReAlloc(u16 h, u32 size, u16 flags) {
    GBlock* b = blockFrom(h);
    if (!b) return 0;
    if (flags & GMEM_MODIFY) return modifyBlock(*b, flags);
    if (size > kMaxGlobal) return 0;
    if (!size) {
        if (b->pinned) return b->handle;
        if (b->locks || !(b->movable || (flags & GMEM_MOVEABLE))) return 0;
        discardBlock(*b);
        return b->handle;
    }
    if (flags & GMEM_DISCARDABLE && b->movable) b->flags |= GMEM_DISCARDABLE;
    if (flags & GMEM_SHARE) b->flags |= GMEM_SHARE;

    const u32 want = roundSize(size);
    if (want == b->size && !b->discarded) return b->handle;
    const u32 oldBase = b->base, oldSize = b->size;
    const int oldTiles = b->tiles, tiles = tilesFor(want);

    // Find room for the extra selectors first; it is the only step that can force a new handle.
    const u16 ownSel = b->sel;
    u16 newSel = ownSel;
    bool extend = false;
    if (tiles > oldTiles) {
        extend = true;
        for (int i = oldTiles; i < tiles; i++) if (!ldtFree((b->sel >> 3) + i)) { extend = false; break; }
        if (!extend) {
            newSel = mem::allocSelectors(tiles);
            if (!newSel) return 0;
        }
    }

    u32 cap = !oldBase || b->dosMem ? oldSize : mem::linearSize(oldBase);
    bool wasteful = want < cap / 4 && cap > 0x20000;
    if (!oldBase || want > cap || wasteful) {
        // Growing blocks usually keep growing, so leave slack once they are large.
        u32 room = want > oldSize && want > 0x8000 && !b->discarded ? want + want / 4 : want;
        u32 nb = allocLinear(room);
        if (!nb && room != want) nb = allocLinear(want);
        // Making room throws out resources nobody uses, and this block may have been one of them.
        const bool gone = blockFrom(h) != b;
        if (!nb || gone) {
            mem::linearFree(nb);
            if (newSel != ownSel) mem::freeSelectors(newSel, tiles);
            return 0;
        }
        std::memcpy(mem::g_arena + nb, mem::g_arena + oldBase, oldBase ? std::min(oldSize, want) : 0);
        freeLinear(*b);
        b->dosMem = false;
        b->base = nb;
    } else if (want > oldSize) {
        std::memset(mem::g_arena + b->base + oldSize, 0, want - oldSize);
    }
    g_usedBytes += want - oldSize;
    b->size = want;
    b->tiles = tiles;
    bool wasDiscarded = b->discarded;
    b->discarded = false;

    if (newSel != b->sel) {
        u16 oldSel = b->sel;
        std::unique_ptr<GBlock> own = std::move(g_blk[oldSel >> 3]);
        mem::freeSelectors(oldSel, oldTiles);
        b->sel = newSel;
        b->handle = b->movable ? u16(newSel & ~1) : newSel;
        g_blk[newSel >> 3] = std::move(own);
        writeTiles(*b);
        selectorsChanged(oldSel, oldTiles);
    } else {
        if (tiles < oldTiles) mem::freeSelectors(u16(b->sel + tiles * mem::kSelInc), oldTiles - tiles);
        writeTiles(*b);
        selectorsChanged(b->sel, std::max(tiles, oldTiles));
    }
    if (!wasDiscarded && b->base != oldBase) moveAliases(*b, oldBase, oldSize);
    return b->handle;
}

u16 globalFreeEx(u16 h, bool force) {
    if (!h) return 0;
    GBlock* b = blockFrom(h);
    if (!b) return h;
    if (b->pinned && !force) {
        WARN("heap", "GlobalFree(%04x): the block belongs to a loaded module", h);
        return h;
    }
    freeLinear(*b);
    g_usedBytes -= b->size;
    u16 sel = b->sel;
    int tiles = b->tiles;
    dropLocalAtoms(sel);
    mem::freeSelectors(sel, tiles);
    g_blk[sel >> 3].reset();
    clearFromRegisters(sel, tiles);
    return 0;
}
u16 globalFree(u16 h) { return globalFreeEx(h, false); }

FarPtr globalLock(u16 h) {
    GBlock* b = blockFrom(h);
    if (!b) {
        // A selector that is not a heap block (an alias, say) is its own address.
        return (h & 1) && mem::valid(FarPtr(h, 0)) ? FarPtr(h, 0) : FarPtr();
    }
    if (b->discarded) return {};
    if (b->movable && b->locks < 0xFF) b->locks++;
    return FarPtr(b->sel, 0);
}
bool globalUnlock(u16 h) {
    GBlock* b = blockFrom(h);
    if (!b || !b->movable || !b->locks) return false;
    if (b->locks != 0xFF) b->locks--;   // 255 is sticky, as in Windows
    return b->locks != 0;
}
u32 globalSize(u16 h) { GBlock* b = blockFrom(h); return b ? b->size : 0; }
u16 globalFlags(u16 h) {
    GBlock* b = blockFrom(h);
    if (!b) return 0;
    return u16(b->locks | (b->flags & (GMEM_DISCARDABLE | GMEM_SHARE)) | (b->discarded ? GMEM_DISCARDED : 0));
}
u16 globalHandle(u16 s) {
    if (GBlock* b = blockFrom(s)) return b->handle;
    // An inner selector of a huge block.
    u16 owner = (s & 4) ? mem::desc(s).owner : 0;
    GBlock* b = owner ? blockFrom(owner) : nullptr;
    return b && (s >> 3) < (b->sel >> 3) + b->tiles && (s >> 3) >= (b->sel >> 3) ? b->handle : 0;
}
void globalFreeOwner(u16 owner) {
    if (!owner) return;
    for (int i = 0; i < 8192; i++)
        if (g_blk[i] && g_blk[i]->owner == owner) globalFreeEx(g_blk[i]->sel, true);
}

// ==================================================================================================
// BIOS data area, ROM and video memory
// ==================================================================================================
namespace {
u32 biosTicks() {
    timespec now = guestclock::now();
    struct tm lt;
    localtime_r(&now.tv_sec, &lt);
    double sec = lt.tm_hour * 3600.0 + lt.tm_min * 60.0 + lt.tm_sec + double(now.tv_nsec) / 1e9;
    return u32(sec * 18.20648);
}
void writeTicks() { __atomic_store_n(reinterpret_cast<u32*>(mem::g_arena + 0x46C), biosTicks(), __ATOMIC_RELAXED); }
}  // namespace

void biosClockNeeded() {
    static bool started = false;
    if (started) return;
    started = true;
    writeTicks();
    // Programs spin on the counter, so it has to move without their help.
    std::thread([] {
        pthread_setname_np("bios clock");
        for (;;) { std::this_thread::sleep_for(std::chrono::microseconds(27460)); writeTicks(); }
    }).detach();
}

void initLowMemory(Exports& x) {
    u8* a = mem::g_arena;
    // Interrupt vectors point at an IRET in the ROM.
    for (int i = 0; i < 256; i++) { u16 v[2] = {0xFF53, 0xF000}; std::memcpy(a + i * 4, v, 4); }
    auto w16 = [&](u32 at, u16 v) { std::memcpy(a + at, &v, 2); };
    w16(0x400, 0x3F8); w16(0x402, 0x2F8);       // serial ports
    w16(0x408, 0x378);                          // parallel port
    w16(0x410, 0x4463);                         // equipment: FPU, colour text, 2 serial, 1 parallel, floppy
    w16(0x413, 640);
    w16(0x449, 3); w16(0x44A, 80); w16(0x44C, 0x1000); w16(0x463, 0x3D4);
    a[0x475] = 1; a[0x484] = 24; w16(0x485, 16);
    a[0x496] = 0x10;                            // 101-key keyboard
    writeTicks();
    a[0xFFF53] = 0xCF;
    std::memcpy(a + 0xFFFF0, "\xEA\x5B\xE0\x00\xF0", 5);
    std::memcpy(a + 0xFFFF5, "04/01/92", 8);
    a[0xFFFFE] = 0xFC;                          // AT class machine

    // Windows keeps the literal selector 40h working for programs with a hard-coded 0040:006C.
    mem::setDescriptor(0x40, 0x400, 0xFBFF, mem::kPresent | mem::kWritable, kSystemOwner);
    auto window = [&](u32 base, u32 limit) -> u16 {
        u16 s = mem::allocSelectors(1);
        if (s) mem::setDescriptor(s, base, limit, mem::kPresent | mem::kWritable, kSystemOwner);
        return s;
    };
    x.equate(193, "__0040H", 0x40);
    x.equate(183, "__0000H", window(0, 0xFFFF));
    x.equate(174, "__A000H", window(0xA0000, 0xFFFF));
    x.equate(181, "__B000H", window(0xB0000, 0xFFFF));
    x.equate(182, "__B800H", window(0xB8000, 0x7FFF));
    x.equate(195, "__C000H", window(0xC0000, 0xFFFF));
    x.equate(179, "__D000H", window(0xD0000, 0xFFFF));
    x.equate(190, "__E000H", window(0xE0000, 0xFFFF));
    u16 rom = window(0xF0000, 0xFFFF);
    x.equate(194, "__F000H", rom);
    x.equate(173, "__ROMBIOS", rom);
}

// ==================================================================================================
// Local heap
// ==================================================================================================
// The heap lives in the guest's data segment and uses the layout that Windows 3.1 tools know: every
// block starts with {previous | type, next}; movable blocks also carry their handle in front of the
// data, and a handle is the address of a table entry {address, flags, lock count}. Because of the header
// sizes handles are 2 mod 4 and pointers to fixed blocks are 0 mod 4, which is how the functions tell
// them apart.
namespace {

struct HeapCorrupt { u16 at; };

class LocalHeap {
public:
    enum : u16 { kFree = 0, kFixed = 1, kMovable = 3 };
    // Offsets in the heap information block; DS:[6] points to it.
    enum : u16 { iItems = 0x04, iFirst = 0x06, iLast = 0x0A, iCompactions = 0x0E, iHandleTable = 0x14, iFreeHandle = 0x16,
                 iHandleDelta = 0x18, iNotify = 0x1E, iLock = 0x22, iExtra = 0x24, iMinSize = 0x26, iMagic = 0x28,
                 iPrivate = 0x2A, kInfoSize = 0x2C };
    static constexpr u16 kMagic = 0x484C, kPtrToInfo = 6;
    static constexpr u16 kAtSegmentEnd = 1;          // iPrivate: the heap may grow with the segment
    static constexpr u32 kMinBlock = 12;
    static constexpr u32 kMaxSegment = 0x10000 - 16;
    static constexpr u8 kDiscardMask = 0x0F, kDiscarded = 0x40;

    explicit LocalHeap(u16 seg) : seg_(seg) {
        map();
        if (size_ < 0x40) return;
        info_ = rd(kPtrToInfo);
        ok_ = info_ && u32(info_) + kInfoSize <= size_ && rd(info_ + iMagic) == kMagic;
    }
    bool ok() const { return ok_; }

    static bool init(u16 seg, u16 start, u16 end) {
        const mem::Descriptor& d = mem::desc(seg);
        if (!(d.flags & mem::kPresent) || !(d.flags & mem::kWritable) || (d.flags & mem::kHost)) return false;
        u32 size = std::min<u32>(d.limit + 1, 0x10000);
        u32 lo, hi;
        if (!start) {               // end is the heap size; the heap goes to the end of the segment
            hi = size;
            lo = end && end < size ? size - end : 0x10;
        } else {
            lo = start;
            hi = end && u32(end) + 1 < size ? u32(end) + 1 : size;
        }
        bool atEnd = hi + kGrain >= size;
        lo = (std::max<u32>(lo, 0x10) + 3) & ~3u;
        hi = std::min<u32>(hi & ~3u, 0xFFFC);
        if (hi < lo + 4 + kInfoSize + kMinBlock + 4) return false;
        u8* p = mem::g_arena + d.base;
        auto put = [p](u32 at, u16 v) { std::memcpy(p + at, &v, 2); };
        u16 first = u16(lo), info = u16(lo + 4), body = u16(lo + 4 + kInfoSize), last = u16(hi - 4);
        std::memset(p + lo, 0, kInfoSize + 4);
        put(first, first | kFixed);     put(first + 2, body);
        put(body, first | kFree);       put(body + 2, last);
        put(body + 4, u16(last - body));
        put(last, body | kFixed);       put(last + 2, last);
        put(info + iItems, 3);
        put(info + iFirst, first);
        put(info + iLast, last);
        put(info + iHandleDelta, 0x20);
        put(info + iExtra, 0x200);
        put(info + iMinSize, u16(std::min<u32>(hi - lo, 0xFFFF)));
        put(info + iMagic, kMagic);
        put(info + iPrivate, atEnd ? kAtSegmentEnd : 0);
        put(kPtrToInfo, info);
        return true;
    }

    // ---- handles and pointers
    // Resolves a handle or a pointer to its block header. Returns 0 when it is neither.
    struct Ref { u16 block = 0, handle = 0, data = 0; bool discarded = false; explicit operator bool() const { return block || discarded; } };
    Ref ref(u16 h) {
        Ref r;
        if (h < 0x10 || u32(h) + 4 > size_) return r;
        if ((h & 3) == 2) {
            u16 data = rd(h);
            if (isEntry(h)) {
                if (!data) { r.handle = h; r.discarded = true; return r; }
                if ((data & 3) == 2 && inHeap(data - 6) && rd(data - 2) == h && saneBlock(data - 6, kMovable)) {
                    r = {u16(data - 6), h, data, false};
                    return r;
                }
            }
            // Not a handle; perhaps the pointer that LocalLock returned.
            if (inHeap(h - 6) && saneBlock(h - 6, kMovable)) {
                u16 owner = rd(h - 2);
                if (isEntry(owner) && rd(owner) == h) r = {u16(h - 6), owner, h, false};
            }
            return r;
        }
        if ((h & 3) == 0 && inHeap(h - 4) && saneBlock(h - 4, kFixed) && h != info_) r = {u16(h - 4), 0, h, false};
        return r;
    }

    u16 alloc(u16 flags, u32 size) {
        bool movable = flags & (LMEM_MOVEABLE | LMEM_DISCARDABLE);
        if (size > 0xFFF0) return 0;
        u16 h = 0;
        if (movable) {
            h = newHandle(flags);
            if (!h) return 0;
            if (!size) { wr(h, 0); wr8(h + 2, u8((flags >> 8) & kDiscardMask) | kDiscarded); return h; }
        }
        u16 a = claim(bytesFor(size, movable), movable ? kMovable : kFixed, flags);
        if (!a) { if (h) dropHandle(h); return 0; }
        u16 data = u16(a + (movable ? 6 : 4));
        if (flags & LMEM_ZEROINIT) zero(data, next(a));
        if (!movable) return data;
        wr(a + 4, h);
        wr(h, data);
        return h;
    }

    u16 release(u16 h) {
        Ref r = ref(h);
        if (!r) return h;
        if (r.block) freeBlock(r.block);
        if (r.handle) dropHandle(r.handle);
        return 0;
    }

    u16 lock(u16 h) {
        Ref r = ref(h);
        if (!r) return 0;
        if (r.discarded) return 0;
        if (r.handle && r.handle == h && rd8(h + 3) < 0xFF) wr8(h + 3, u8(rd8(h + 3) + 1));
        return r.data;
    }
    bool unlock(u16 h) {
        Ref r = ref(h);
        if (!r || !r.handle || r.discarded) return false;
        u8 n = rd8(r.handle + 3);
        if (!n) return false;
        if (n != 0xFF) wr8(r.handle + 3, --n);
        return n != 0;
    }
    u16 sizeOf(u16 h) {
        Ref r = ref(h);
        return r && r.block ? u16(next(r.block) - r.data) : 0;
    }
    u16 flagsOf(u16 h) {
        Ref r = ref(h);
        if (!r || !r.handle) return 0;
        u8 f = rd8(r.handle + 2);
        return u16(rd8(r.handle + 3) | ((f & kDiscardMask) << 8) | (r.discarded ? LMEM_DISCARDED : 0));
    }
    u16 handleOf(u16 ptr) {
        Ref r = ref(ptr);
        return r ? (r.handle ? r.handle : r.data) : 0;
    }

    u16 realloc(u16 h, u32 size, u16 flags) {
        Ref r = ref(h);
        if (!r || size > 0xFFF0) return 0;
        const bool movable = r.handle != 0;
        const u16 keep = movable ? r.handle : r.data;
        if (flags & LMEM_MODIFY) {
            if (movable) wr8(r.handle + 2, u8((rd8(r.handle + 2) & ~kDiscardMask) | ((flags >> 8) & kDiscardMask)));
            return keep;
        }
        const u8 locks = movable && !r.discarded ? rd8(r.handle + 3) : 0;
        if (!size) {
            if (r.discarded) return keep;
            if (!movable) {
                if (flags & LMEM_MOVEABLE) return 0;
                freeBlock(r.block);
                return 0;
            }
            if (locks) return 0;
            if (hasNotify()) {
                notify(LNOTIFY_DISCARD, r.handle, 1);
                r = ref(h);
                if (!r || !r.block) return keep;
            }
            freeBlock(r.block);
            wr(r.handle, 0);
            wr8(r.handle + 2, rd8(r.handle + 2) | kDiscarded);
            return keep;
        }
        if (r.discarded) {
            u16 a = claim(bytesFor(size, true), kMovable, flags);
            if (!a) return 0;
            zero(a + 6, next(a));
            wr(a + 4, h);
            wr(h, u16(a + 6));
            wr8(h + 2, u8(rd8(h + 2) & ~kDiscarded));
            wr8(h + 3, 0);
            return h;
        }
        const u32 need = bytesFor(size, movable);
        const u32 end = next(r.block), had = end > r.data ? end - r.data : 0;
        if (resizeInPlace(r.block, need)) {
            if ((flags & LMEM_ZEROINIT) && next(r.block) > r.data + had) zero(r.data + had, next(r.block));
            return keep;
        }
        // Moving a locked or fixed block needs the caller's explicit consent.
        if ((!movable || locks) && !(flags & LMEM_MOVEABLE)) return 0;
        u16 a = claim(need, movable ? kMovable : kFixed, u16(flags | LMEM_NODISCARD));
        if (!a) return 0;
        r = ref(keep);                              // claim() may have compacted the heap
        if (!r || !r.block) { freeBlock(a); return 0; }
        u16 data = u16(a + (movable ? 6 : 4));
        u32 room = next(a) - data;
        move(data, r.data, std::min(had, room));
        if ((flags & LMEM_ZEROINIT) && room > had) zero(data + had, next(a));
        freeBlock(r.block);
        if (!movable) return data;
        wr(a + 4, r.handle);
        wr(r.handle, data);
        return r.handle;
    }

    // Moves unlocked blocks together and returns the size of the largest free area.
    u32 compact(u32 wanted, bool mayDiscard) {
        slide();
        if (mayDiscard && largest() < wanted && discardSome()) slide();
        return largest();
    }
    u32 largest() {
        u32 best = 0;
        walk([&](u16 a, u16 type) { if (type == kFree) best = std::max<u32>(best, next(a) - a); });
        return best > 4 ? best - 4 : 0;
    }
    // Largest block that could be allocated if the segment grew to its maximum.
    u32 potential() {
        u32 room = headroom();
        if (room <= kMinBlock) return largest();
        u16 last = rd(info_ + iLast), p = prev(last);
        u32 tail = typeOf(p) == kFree ? last - p : 0;
        return std::max(largest(), tail + room - 8);
    }
    // Bytes the heap can still gain by growing its segment.
    u32 headroom() {
        if (!(rd(info_ + iPrivate) & kAtSegmentEnd) || !blockFrom(seg_)) return 0;
        u32 end = u32(rd(info_ + iLast)) + 4;
        return kMaxSegment > end ? kMaxSegment - end : 0;
    }
    u32 totalFree() {
        u32 n = 0;
        walk([&](u16 a, u16 type) { if (type == kFree) n += next(a) - a - 4; });
        return n;
    }
    u32 heapSize() { return rd(info_ + iLast) + 4u - rd(info_ + iFirst); }

    u32 shrink(u32 target) {
        slide();
        u16 last = rd(info_ + iLast), p = prev(last);
        if (typeOf(p) != kFree || !(rd(info_ + iPrivate) & kAtSegmentEnd)) return heapSize();
        u32 first = rd(info_ + iFirst);
        u32 end = std::max<u32>(first + std::max<u32>(target, rd(info_ + iMinSize)), u32(p) + kMinBlock + 4);
        end = (end + kGrain - 1) & ~(kGrain - 1);
        if (end + 4 >= u32(last)) return heapSize();
        u16 nl = u16(end - 4);
        wr(p + 2, nl);
        wr(p + 4, u16(nl - p));
        wr(nl, p | kFixed);
        wr(nl + 2, nl);
        wr(info_ + iLast, nl);
        globalReAlloc(seg_, end, 0);
        map();
        return heapSize();
    }

    FarPtr setNotify(FarPtr proc) {
        FarPtr old(make32(rd(info_ + iNotify), rd(info_ + iNotify + 2)));
        wr(info_ + iNotify, proc.off());
        wr(info_ + iNotify + 2, proc.sel());
        return old;
    }
    u16 handleDelta(u16 n) {
        u16 old = rd(info_ + iHandleDelta);
        if (n) wr(info_ + iHandleDelta, std::min<u16>(n, 0x400));
        return old;
    }
    void addLock(int d) { u16 n = rd(info_ + iLock); if (d > 0 || n) wr(info_ + iLock, u16(n + d)); }

private:
    u16 seg_ = 0, info_ = 0;
    u8* p_ = nullptr;
    u32 size_ = 0;
    bool ok_ = false;

    void map() {
        const mem::Descriptor& d = mem::desc(seg_);
        bool usable = (d.flags & mem::kPresent) && (d.flags & mem::kWritable) && !(d.flags & mem::kHost);
        p_ = mem::g_arena + d.base;
        size_ = usable ? std::min<u32>(d.limit + 1, 0x10000) : 0;
    }
    u16 rd(u32 at) const { if (at + 2 > size_) throw HeapCorrupt{u16(at)}; u16 v; std::memcpy(&v, p_ + at, 2); return v; }
    void wr(u32 at, u16 v) { if (at + 2 > size_) throw HeapCorrupt{u16(at)}; std::memcpy(p_ + at, &v, 2); }
    u8 rd8(u32 at) const { if (at >= size_) throw HeapCorrupt{u16(at)}; return p_[at]; }
    void wr8(u32 at, u8 v) { if (at >= size_) throw HeapCorrupt{u16(at)}; p_[at] = v; }
    // The block headers belong to the program, so their addresses may be nonsense.
    void zero(u32 from, u32 to) { if (from > to || to > size_) throw HeapCorrupt{u16(from)}; std::memset(p_ + from, 0, to - from); }
    void move(u32 to, u32 from, u32 n) {
        if (u64(std::max(to, from)) + n > size_) throw HeapCorrupt{u16(from)};
        std::memmove(p_ + to, p_ + from, n);
    }

    u16 next(u16 a) const { return rd(a + 2); }
    u16 prev(u16 a) const { return u16(rd(a) & ~3); }
    u16 typeOf(u16 a) const { return rd(a) & 3; }
    void setPrev(u16 a, u16 p) { wr(a, u16(p | (rd(a) & 3))); }
    void setType(u16 a, u16 t) { wr(a, u16((rd(a) & ~3) | t)); }
    static u32 bytesFor(u32 size, bool movable) { return std::max<u32>(kMinBlock, (size + (movable ? 6 : 4) + 3) & ~3u); }
    bool inHeap(int a) const { return a >= rd(info_ + iFirst) && a < rd(info_ + iLast); }
    bool saneBlock(int a, u16 type) const {
        if (typeOf(u16(a)) != type) return false;
        u16 n = next(u16(a)), pr = prev(u16(a));
        return n > a && n <= rd(info_ + iLast) && prev(n) == a && (pr == a || (pr < a && pr >= rd(info_ + iFirst) && next(pr) == a));
    }
    template <class F> void walk(F f) {
        u16 last = rd(info_ + iLast);
        for (u16 a = rd(info_ + iFirst); a != last;) {
            u16 n = next(a);
            if (n <= a || n > last) throw HeapCorrupt{a};
            f(a, typeOf(a));
            a = n;
        }
    }

    // ---- blocks
    void split(u16 a, u32 need) {                    // the tail of block a becomes free
        u16 n = next(a);
        if (n - a < s32(need + kMinBlock)) return;
        u16 b = u16(a + need);
        wr(b, a | kFree);
        wr(b + 2, n);
        wr(b + 4, u16(n - b));
        setPrev(n, b);
        wr(a + 2, b);
        wr(info_ + iItems, u16(rd(info_ + iItems) + 1));
        mergeNext(b);
    }
    void mergeNext(u16 a) {                          // a is free
        u16 n = next(a);
        if (n != rd(info_ + iLast) && typeOf(n) == kFree) {
            u16 nn = next(n);
            wr(a + 2, nn);
            setPrev(nn, a);
            wr(info_ + iItems, u16(rd(info_ + iItems) - 1));
        }
        wr(a + 4, u16(next(a) - a));
    }
    void freeBlock(u16 a) {
        setType(a, kFree);
        mergeNext(a);
        u16 p = prev(a);
        if (p != a && typeOf(p) == kFree) mergeNext(p);
    }
    u16 firstFit(u32 need) {
        u16 found = 0;
        u16 last = rd(info_ + iLast);
        for (u16 a = rd(info_ + iFirst); a != last;) {
            u16 n = next(a);
            if (n <= a || n > last) throw HeapCorrupt{a};
            if (typeOf(a) == kFree && u32(n - a) >= need) { found = a; break; }
            a = n;
        }
        return found;
    }
    u16 claim(u32 need, u16 type, u16 flags) {
        for (int round = 0; round < 3; round++) {
            u16 a = firstFit(need);
            if (!a && grow(need)) a = firstFit(need);
            if (!a && !(flags & LMEM_NOCOMPACT)) {
                slide();
                a = firstFit(need);
                if (!a && !(flags & LMEM_NODISCARD) && discardSome()) { slide(); a = firstFit(need); }
            }
            if (a) {
                split(a, need);
                setType(a, type);
                return a;
            }
            // The program's own handler may free something.
            if (!notify(LNOTIFY_OUTOFMEM, 0, u16(need))) break;
        }
        return 0;
    }
    bool resizeInPlace(u16 a, u32 need) {
        for (int round = 0; round < 2; round++) {
            u16 n = next(a), last = rd(info_ + iLast);
            u32 have = n - a;
            if (have >= need) { split(a, need); return true; }
            bool nextFree = n != last && typeOf(n) == kFree;
            if (nextFree && u32(next(n) - a) >= need) {
                u16 nn = next(n);
                wr(a + 2, nn);
                setPrev(nn, a);
                wr(info_ + iItems, u16(rd(info_ + iItems) - 1));
                split(a, need);
                return true;
            }
            bool atTail = n == last || (nextFree && next(n) == last);
            if (round || !atTail || !grow(need - have)) return false;
        }
        return false;
    }
    // Extends the segment so that at least extra more bytes become free at the end.
    bool grow(u32 extra) {
        if (!(rd(info_ + iPrivate) & kAtSegmentEnd)) return false;
        GBlock* b = blockFrom(seg_);
        if (!b || b->discarded) return false;
        u16 last = rd(info_ + iLast);
        u32 want = std::min(u32(last) + 4 + extra + std::max<u32>(rd(info_ + iExtra), 0x40), kMaxSegment);
        if (want < u32(last) + 4 + kMinBlock) return false;
        if (want > size_) {
            if (!globalReAlloc(seg_, want, 0)) return false;
            map();
        }
        u16 nl = u16((std::min(size_, kMaxSegment) & ~3u) - 4);
        if (nl < last + kMinBlock) return false;
        // The old end marker turns into the header of the new free block.
        wr(nl, last | kFixed);
        wr(nl + 2, nl);
        setType(last, kFree);
        wr(last + 2, nl);
        wr(info_ + iLast, nl);
        wr(info_ + iItems, u16(rd(info_ + iItems) + 1));
        wr(last + 4, u16(nl - last));
        u16 p = prev(last);
        if (p != last && typeOf(p) == kFree) mergeNext(p);
        LOG("heap", "local heap %04x grew to %u bytes", seg_, size_);
        return true;
    }
    // Moves unlocked movable blocks down into the free areas in front of them.
    void slide() {
        std::vector<std::pair<u16, u16>> moved;     // handle, old address
        u16 last = rd(info_ + iLast);
        for (u16 a = rd(info_ + iFirst); a != last;) {
            u16 n = next(a);
            if (n <= a || n > last) throw HeapCorrupt{a};
            if (typeOf(a) == kFree && n != last && typeOf(n) == kMovable) {
                u16 h = rd(n + 4);
                if (isEntry(h) && rd(h) == n + 6 && !rd8(h + 3)) {
                    u16 nn = next(n), len = u16(nn - n), pr = prev(a), hole = u16(n - a);
                    move(a, n, len);
                    wr(a, u16(pr | kMovable));
                    u16 f = u16(a + len);
                    wr(a + 2, f);
                    wr(f, u16(a | kFree));
                    wr(f + 2, nn);
                    wr(f + 4, hole);
                    setPrev(nn, f);
                    wr(h, u16(a + 6));
                    moved.push_back({h, u16(n + 6)});
                    mergeNext(f);
                    last = rd(info_ + iLast);
                    a = f;
                    continue;
                }
            }
            a = n;
        }
        if (moved.empty()) return;
        wr8(info_ + iCompactions, u8(rd8(info_ + iCompactions) + 1));
        if (hasNotify()) for (auto [h, old] : moved) notify(LNOTIFY_MOVE, h, old);
    }
    bool discardSome() {
        std::vector<u16> victims;
        walk([&](u16 a, u16 type) {
            if (type != kMovable) return;
            u16 h = rd(a + 4);
            if (isEntry(h) && rd(h) == a + 6 && !rd8(h + 3) && (rd8(h + 2) & kDiscardMask)) victims.push_back(h);
        });
        bool any = false;
        for (u16 h : victims) {
            if (hasNotify() && !notify(LNOTIFY_DISCARD, h, 0)) continue;
            Ref r = ref(h);
            if (!r || !r.block) continue;
            freeBlock(r.block);
            wr(h, 0);
            wr8(h + 2, rd8(h + 2) | kDiscarded);
            any = true;
        }
        return any;
    }

    // ---- handle tables: {count, entries..., address of the next table}
    bool isEntry(u16 h) const {
        if ((h & 3) != 2) return false;
        int guard = 0;
        for (u16 t = rd(info_ + iHandleTable); t && guard < 0x4000; guard++) {
            u16 n = rd(t);
            if (h > t && h < t + 2 + n * 4) return rd(h + 2) != 0xFFFF;
            t = rd(t + 2 + n * 4);
        }
        return false;
    }
    u16 newHandle(u16 flags) {
        u16 h = rd(info_ + iFreeHandle);
        if (!h) {
            u16 n = std::max<u16>(rd(info_ + iHandleDelta), 4);
            u16 a = claim(bytesFor(2 + n * 4 + 2, false), kFixed, flags);
            if (!a) {
                n = 4;
                a = claim(bytesFor(2 + n * 4 + 2, false), kFixed, flags);
                if (!a) return 0;
            }
            u16 t = u16(a + 4);
            wr(t, n);
            for (int i = 0; i < n; i++) {
                u16 e = u16(t + 2 + i * 4);
                wr(e, i + 1 < n ? u16(e + 4) : 0);
                wr(e + 2, 0xFFFF);
            }
            wr(t + 2 + n * 4, rd(info_ + iHandleTable));
            wr(info_ + iHandleTable, t);
            h = u16(t + 2);
        }
        wr(info_ + iFreeHandle, rd(h));
        wr(h, 0);
        wr8(h + 2, u8((flags >> 8) & kDiscardMask));
        wr8(h + 3, 0);
        return h;
    }
    void dropHandle(u16 h) {
        wr(h, rd(info_ + iFreeHandle));
        wr(h + 2, 0xFFFF);
        wr(info_ + iFreeHandle, h);
    }

    bool hasNotify() const { return rd(info_ + iNotify) || rd(info_ + iNotify + 2); }
    u32 notify(u16 code, u16 h, u16 arg) {
        if (!hasNotify() || !sched::cur()) return 0;
        FarPtr proc(make32(rd(info_ + iNotify), rd(info_ + iNotify + 2)));
        api::CallOpts o;
        o.ax = u16(seg_ | 1);
        u32 r = api::callFar(proc, api::Args().w(code).w(h).w(arg), o);
        map();
        info_ = rd(kPtrToInfo);
        return u16(r);
    }
};

// Runs f on the heap of a segment; a missing or damaged heap yields fail.
template <class R, class F> R withHeap(u16 seg, R fail, F f) {
    if (!(seg & ~7)) return fail;
    LocalHeap lh(seg);
    if (!lh.ok()) return fail;
    try {
        return f(lh);
    } catch (HeapCorrupt& c) {
        WARN("heap", "local heap of %04x is damaged near %04x", seg, c.at);
        return fail;
    }
}
}  // namespace

bool localInit(u16 seg, u16 start, u16 end) { return LocalHeap::init(seg, start, end); }
u16 localAlloc(u16 seg, u16 flags, u16 size) {
    return withHeap<u16>(seg, 0, [&](LocalHeap& h) { return h.alloc(flags, size); });
}
u16 localReAlloc(u16 seg, u16 h, u16 size, u16 flags) {
    return withHeap<u16>(seg, 0, [&](LocalHeap& lh) { return lh.realloc(h, size, flags); });
}
u16 localFree(u16 seg, u16 h) {
    if (!h) return 0;
    return withHeap<u16>(seg, h, [&](LocalHeap& lh) { return lh.release(h); });
}
u16 localLock(u16 seg, u16 h) { return withHeap<u16>(seg, 0, [&](LocalHeap& lh) { return lh.lock(h); }); }
bool localUnlock(u16 seg, u16 h) { return withHeap<bool>(seg, false, [&](LocalHeap& lh) { return lh.unlock(h); }); }
u16 localSize(u16 seg, u16 h) { return withHeap<u16>(seg, 0, [&](LocalHeap& lh) { return lh.sizeOf(h); }); }
u16 localHandle(u16 seg, u16 p) { return withHeap<u16>(seg, 0, [&](LocalHeap& lh) { return lh.handleOf(p); }); }

bool localHeapSpace(u16 seg, LocalHeapSpace& out) {
    return withHeap<bool>(seg, false, [&](LocalHeap& lh) {
        out.size = lh.heapSize();
        out.freeNow = lh.totalFree();
        out.freeMax = out.freeNow + lh.headroom();
        return true;
    });
}

// ==================================================================================================
// Exported functions
// ==================================================================================================
namespace {

// ---- global heap
u16 GlobalAlloc(u16 flags, u32 size) {
    u16 owner = 0;
    // Shared memory belongs to the module whose code allocates it and survives the task.
    if (flags & GMEM_SHARE) if (Module* m = callerModule()) owner = m->h;
    return globalAlloc(flags, size, owner);
}
u16 GlobalReAlloc(u16 h, u32 size, u16 flags) { return globalReAlloc(h, size, flags); }
u16 GlobalFree(u16 h) {
    if (GBlock* b = blockFrom(h); b && b->pinned) {
        // Programs free resource handles with GlobalFree; both functions are one in Windows.
        FarPtr fr = api::lookup("KERNEL", u16(63));
        return fr && segmentOf(b->sel).seg == 0 ? u16(api::callFar(fr, api::Args().w(h))) : h;
    }
    return globalFree(h);
}
FarPtr GlobalLock(u16 h) { return globalLock(h); }
u16 GlobalUnlock(u16 h) { return globalUnlock(h); }
u32 GlobalSize(u16 h) { return globalSize(h); }
u32 GlobalHandle(u16 s) {
    u16 h = globalHandle(s);
    return h ? make32(h, blockFrom(h)->sel) : 0;
}
u16 GlobalFlags(u16 h) { return globalFlags(h); }
u32 freeBytes() {
    u32 used = std::min<u32>(g_usedBytes, kPretendRam - 0x400000);
    return std::min(kPretendRam - used, mem::linearFreeBytes()) & ~(kGrain - 1);
}
u32 GlobalCompact(u32) { return std::min(freeBytes(), std::min(mem::linearLargestFree(), kMaxGlobal)); }
u32 GetFreeSpace(u16) { return freeBytes(); }
u16 GlobalFreeAll(u16 pdb) {
    for (Task* t : sched::all()) if (t->psp == pdb || t->h == pdb) { globalFreeOwner(t->h); return 1; }
    return 0;
}
FarPtr GlobalWire(u16 h) { return globalLock(h); }
u16 GlobalUnwire(u16 h) { return globalUnlock(h); }
void GlobalFix(u16 h) { if (GBlock* b = blockFrom(h)) if (b->locks < 0xFF) b->locks++; }
void GlobalUnfix(u16 h) { if (GBlock* b = blockFrom(h)) if (b->locks && b->locks != 0xFF) b->locks--; }
u16 GlobalPageLock(u16 h) {
    GBlock* b = blockFrom(h);
    if (!b) return 0;
    if (b->pageLocks < 0xFF) b->pageLocks++;
    return b->pageLocks;
}
u16 GlobalPageUnlock(u16 h) {
    GBlock* b = blockFrom(h);
    if (!b || !b->pageLocks) return 0;
    return --b->pageLocks;
}
u16 GlobalLRUOldest(u16 h) { GBlock* b = blockFrom(h); return b ? b->handle : 0; }
u16 LockSegment(u16 s) {
    if (s == 0xFFFF) s = cpu().ds();
    GBlock* b = blockFrom(s);
    if (!b || b->discarded) return 0;
    if (b->locks < 0xFF) b->locks++;
    return b->sel;
}
void UnlockSegment(u16 s) {
    if (s == 0xFFFF) s = cpu().ds();
    GBlock* b = blockFrom(s);
    if (b && b->locks && b->locks != 0xFF) b->locks--;
}
FarPtr g_globalNotify;
void GlobalNotify(FarPtr proc) { g_globalNotify = proc; }   // blocks are never discarded behind the program's back
u32 GlobalMasterHandle() { return 0; }
}  // namespace
u16 globalDosAllocEx(u32 size, u16 owner) {
    u32 bytes = roundSize(size);
    u32 base = dos::dosMemAlloc(bytes);
    if (!base) return 0;
    auto b = std::make_unique<GBlock>();
    b->size = bytes;
    b->tiles = tilesFor(bytes);
    b->base = base;
    b->owner = owner;
    b->desc = mem::kPresent | mem::kWritable;
    b->dosMem = true;
    b->sel = b->handle = mem::allocSelectors(b->tiles);
    if (!b->sel) { dos::dosMemFree(base); return 0; }
    std::memset(mem::g_arena + base, 0, bytes);
    g_usedBytes += bytes;
    writeTiles(*b);
    u16 sel = b->sel;
    g_blk[sel >> 3] = std::move(b);
    return sel;
}
namespace {
u32 GlobalDosAlloc(u32 size) {
    u16 sel = size && size <= 0xA0000 ? globalDosAllocEx(size, currentOwner()) : u16(0);
    return sel ? make32(sel, u16(mem::desc(sel).base >> 4)) : 0;
}
u16 GlobalDosFree(u16 sel) {
    GBlock* b = blockFrom(sel);
    if (!b || !b->dosMem) return sel;
    return globalFree(sel);
}
u16 IsSharedSelector(u16 sel) {
    GBlock* b = blockFrom(globalHandle(sel));
    if (!b) return 0;
    Module* m = moduleFrom(b->owner);
    return m && m->h == b->owner && m->isDll;
}
void FarSetOwner(u16 h, u16 owner) { setBlockOwner(h, owner); }
u16 FarGetOwner(u16 h) { GBlock* b = blockFrom(h); return b ? b->owner : 0; }
u32 GetFreeMemInfo() {
    u16 pages = u16(freeBytes() >> 12);
    return make32(pages, pages);
}
u32 MemoryFreed(u16) { return freeBytes() >> 4; }
u32 SetSwapAreaSize(u16 n) { return make32(n ? n : 0x1000, 0x1000); }
u16 GlobalHandleDelta(u16 h) { return h; }

// ---- selectors
bool userSelector(u16 s) {        // one the program may free or change
    int i = s >> 3;
    return (s & 4) && i >= 0x20 && (mem::g_ldt[i].flags || mem::g_ldt[i].owner) && !(mem::g_ldt[i].flags & mem::kHost);
}
void setBaseLimit(u16 s, u32 base, u32 limit) {
    const mem::Descriptor d = mem::desc(s);
    mem::setDescriptor(s, base, limit, u8(d.flags | mem::kPresent), d.owner);
    if (base < 0x500) biosClockNeeded();
    selectorsChanged(s, 1);
}
u16 AllocSelector(u16 src) {
    if (!src) {
        u16 s = mem::allocSelectors(1);
        if (s) mem::setDescriptor(s, 0, 0, mem::kPresent | mem::kWritable);
        return s;
    }
    const mem::Descriptor d = mem::desc(src);
    if (!(d.flags & mem::kPresent) || (d.flags & mem::kHost)) return 0;
    int n = tilesFor(d.limit + 1);
    u16 s = mem::allocSelectors(n);
    if (!s) return 0;
    for (int i = 0; i < n; i++) {
        u32 off = u32(i) << 16;
        mem::setDescriptor(u16(s + i * mem::kSelInc), d.base + off, d.limit - off, d.flags);
    }
    return s;
}
u16 AllocSelectorArray(u16 n) {
    if (!n || n > 0x1000) return 0;
    return mem::allocSelectors(n);
}
u16 FreeSelector(u16 s) {
    if (!userSelector(s) || mem::desc(s).owner) return s;
    mem::freeSelectors(s, 1);
    clearFromRegisters(s, 1);
    return 0;
}
u16 aliasAs(u16 src, bool code) {
    const mem::Descriptor d = mem::desc(src);
    if (!(d.flags & mem::kPresent) || (d.flags & mem::kHost)) return 0;
    u16 s = mem::allocSelectors(1);
    if (!s) return 0;
    u8 keep = d.flags & mem::kBig;
    mem::setDescriptor(s, d.base, std::min<u32>(d.limit, 0xFFFF), u8(mem::kPresent | keep | (code ? mem::kCode : mem::kWritable)));
    return s;
}
u16 AllocDStoCSAlias(u16 s) { return aliasAs(s, true); }
u16 AllocCStoDSAlias(u16 s) { return aliasAs(s, false); }
u16 AllocAlias(u16 s) { return aliasAs(s, false); }
u16 PrestoChangoSelector(u16 src, u16 dst) {
    const mem::Descriptor s = mem::desc(src);
    if (!(s.flags & mem::kPresent) || (s.flags & mem::kHost) || !userSelector(dst)) return 0;
    mem::setDescriptor(dst, s.base, s.limit, u8(mem::kPresent | (s.flags & mem::kBig) | ((s.flags & mem::kCode) ? mem::kWritable : mem::kCode)),
                       mem::desc(dst).owner);
    selectorsChanged(dst, 1);
    return dst;
}
u32 GetSelectorBase(u16 s) { return mem::desc(s).base; }
u16 SetSelectorBase(u16 s, u32 base) {
    if (!userSelector(s)) return 0;
    setBaseLimit(s, base, mem::desc(s).limit);
    return s;
}
u32 GetSelectorLimit(u16 s) { return mem::desc(s).limit; }
u16 SetSelectorLimit(u16 s, u32 limit) {
    if (userSelector(s)) setBaseLimit(s, mem::desc(s).base, limit);
    return 0;
}
u16 SelectorAccessRights(u16 s, u16 op, u16 rights) {
    const mem::Descriptor d = mem::desc(s);
    if (op == 0) {
        if (!d.flags && !d.owner) return 0;
        u16 r = 0x71;                               // DPL 3, segment, accessed
        if (d.flags & mem::kPresent) r |= 0x80;
        if (d.flags & mem::kCode) r |= 0x0A; else if (d.flags & mem::kWritable) r |= 0x02;
        if (d.flags & mem::kBig) r |= 0x4000;
        if (d.limit > 0xFFFFF) r |= 0x8000;
        return r;
    }
    if (!userSelector(s)) return 0;
    u8 f = 0;
    if (rights & 0x80) f |= mem::kPresent;
    if (rights & 0x08) f |= mem::kCode; else if (rights & 0x02) f |= mem::kWritable;
    if (rights & 0x4000) f |= mem::kBig;
    mem::setDescriptor(s, d.base, d.limit, f ? f : u8(mem::kWritable), d.owner);
    selectorsChanged(s, 1);
    return 0;
}
FarPtr LongPtrAdd(FarPtr p, u32 n) { return mem::hugeAdd(p, n); }

// ---- pointer validation (non-zero = bad)
bool okRange(FarPtr p, u32 len, bool write) {
    if (!len) return true;
    if (mem::valid(p, len, write)) return true;
    if (u32(p.off()) + len <= 0x10000 || !p.sel()) return false;
    try { mem::hugePtr(p, len); } catch (GuestFault&) { return false; }
    return !write || (mem::desc(p.sel()).flags & mem::kWritable);
}
u16 IsBadReadPtr(FarPtr p, u16 n) { return n && !mem::valid(p, n); }
u16 IsBadWritePtr(FarPtr p, u16 n) { return n && !mem::valid(p, n, true); }
u16 IsBadHugeReadPtr(FarPtr p, u32 n) { return !okRange(p, n, false); }
u16 IsBadHugeWritePtr(FarPtr p, u32 n) { return !okRange(p, n, true); }
u16 IsBadCodePtr(FarPtr p) {
    const mem::Descriptor& d = mem::desc(p.sel());
    return !((d.flags & mem::kPresent) && (d.flags & mem::kCode) && p.off() <= d.limit);
}
u16 IsBadStringPtr(FarPtr p, u16 maxLen) {
    if (!maxLen) return 0;
    if (!mem::valid(p)) return 1;
    u32 avail = std::min<u32>(mem::desc(p.sel()).limit + 1 - p.off(), 0x10000u - p.off());
    if (avail >= maxLen) return 0;
    return !std::memchr(mem::ptr(p, avail), 0, avail);
}

// ---- local heap; the caller's DS selects it
u16 ds() { return cpu().ds(); }
u16 LocalInit(u16 seg, u16 start, u16 end) {
    if (!seg) seg = ds();
    if (GBlock* b = blockFrom(seg)) {
        if (b->discarded) return 0;
        if (b->locks < 0xFF) b->locks++;            // documented side effect, undone with UnlockSegment
        seg = b->sel;
    }
    return localInit(seg, start, end);
}
u16 LocalAlloc(u16 flags, u16 size) { return localAlloc(ds(), flags, size); }
u16 LocalReAlloc(u16 h, u16 size, u16 flags) { return localReAlloc(ds(), h, size, flags); }
u16 LocalFree(u16 h) { return localFree(ds(), h); }
u16 LocalLock(u16 h) { return localLock(ds(), h); }
u16 LocalUnlock(u16 h) { return localUnlock(ds(), h); }
u16 LocalSize(u16 h) { return localSize(ds(), h); }
u16 LocalHandle(u16 p) { return localHandle(ds(), p); }
u16 LocalFlags(u16 h) { return withHeap<u16>(ds(), 0, [&](LocalHeap& lh) { return lh.flagsOf(h); }); }
u16 LocalCompact(u16 wanted) {
    return withHeap<u16>(ds(), 0, [&](LocalHeap& lh) {
        if (wanted) lh.compact(wanted, true);
        // The segment grows on demand, so what it can still gain counts as available.
        return u16(std::min<u32>(lh.potential(), 0xFFF0) & ~3u);
    });
}
u32 LocalNotify(FarPtr proc) { return withHeap<u32>(ds(), 0, [&](LocalHeap& lh) { return lh.setNotify(proc).v; }); }
u16 LocalShrink(u16 seg, u16 size) {
    if (!seg) seg = ds();
    if (GBlock* b = blockFrom(seg)) seg = b->sel;
    return withHeap<u16>(seg, 0, [&](LocalHeap& lh) { return u16(std::min<u32>(lh.shrink(size), 0xFFFF)); });
}
u16 LocalHandleDelta(u16 n) { return withHeap<u16>(ds(), 0, [&](LocalHeap& lh) { return lh.handleDelta(n); }); }
u16 LocalCountFree() { LocalHeapSpace s; return localHeapSpace(ds(), s) ? u16(s.freeNow) : 0; }
u16 LocalHeapSize() { LocalHeapSpace s; return localHeapSpace(ds(), s) ? u16(s.size) : 0; }
u16 DefineHandleTable(u16) { return 1; }

void GetHeapSpaces(Cpu& c) {
    u16 h = api::stackArg<u16>(c, 0);
    Module* m = moduleFrom(h);
    LocalHeapSpace s;
    if (m && !m->builtin && m->dgroup && localHeapSpace(m->dgroup, s)) {
        c.ax(u16(std::min<u32>(s.freeMax, 0xFFFF)));
        c.cx(u16(s.freeNow));
        c.dx(u16(std::min<u32>(s.size, 0xFFFF)));
    } else if (m) {
        // System modules have no guest heap; report the comfortable values of a fresh Windows session.
        c.ax(0xD800);
        c.cx(0x2000);
        c.dx(0xFE00);
    } else {
        c.dxax(0);
        c.cx(0);
    }
}
}  // namespace

void registerHeapApi(Exports& x) {
    x.fn(15, "GLOBALALLOC", &GlobalAlloc);
    x.fn(16, "GLOBALREALLOC", &GlobalReAlloc);
    x.fn(17, "GLOBALFREE", &GlobalFree);
    x.fn(18, "GLOBALLOCK", &GlobalLock);
    x.fn(19, "GLOBALUNLOCK", &GlobalUnlock);
    x.fn(20, "GLOBALSIZE", &GlobalSize);
    x.fn(21, "GLOBALHANDLE", &GlobalHandle);
    x.fn(22, "GLOBALFLAGS", &GlobalFlags);
    x.fn(23, "LOCKSEGMENT", &LockSegment);
    x.fn(24, "UNLOCKSEGMENT", &UnlockSegment);
    x.fn(25, "GLOBALCOMPACT", &GlobalCompact);
    x.fn(26, "GLOBALFREEALL", &GlobalFreeAll);
    x.fn(28, "GLOBALMASTERHANDLE", &GlobalMasterHandle);
    x.fn(106, "SETSWAPAREASIZE", &SetSwapAreaSize);
    x.fn(111, "GLOBALWIRE", &GlobalWire);
    x.fn(112, "GLOBALUNWIRE", &GlobalUnwire);
    x.fn(126, "MEMORYFREED", &MemoryFreed);
    x.fn(154, "GLOBALNOTIFY", &GlobalNotify);
    x.fn(159, "GLOBALHANDLENORIP", &GlobalHandle);
    x.fn(163, "GLOBALLRUOLDEST", &GlobalLRUOldest);
    x.fn(164, "GLOBALLRUNEWEST", &GlobalHandleDelta);
    x.fn(169, "GETFREESPACE", &GetFreeSpace);
    x.fn(170, "ALLOCCSTODSALIAS", &AllocCStoDSAlias);
    x.fn(171, "ALLOCDSTOCSALIAS", &AllocDStoCSAlias);
    x.fn(172, "ALLOCALIAS", &AllocAlias);
    x.fn(175, "ALLOCSELECTOR", &AllocSelector);
    x.fn(176, "FREESELECTOR", &FreeSelector);
    x.fn(177, "PRESTOCHANGOSELECTOR", &PrestoChangoSelector);
    x.fn(180, "LONGPTRADD", &LongPtrAdd);
    x.fn(184, "GLOBALDOSALLOC", &GlobalDosAlloc);
    x.fn(185, "GLOBALDOSFREE", &GlobalDosFree);
    x.fn(186, "GETSELECTORBASE", &GetSelectorBase);
    x.fn(187, "SETSELECTORBASE", &SetSelectorBase);
    x.fn(188, "GETSELECTORLIMIT", &GetSelectorLimit);
    x.fn(189, "SETSELECTORLIMIT", &SetSelectorLimit);
    x.fn(191, "GLOBALPAGELOCK", &GlobalPageLock);
    x.fn(192, "GLOBALPAGEUNLOCK", &GlobalPageUnlock);
    x.fn(196, "SELECTORACCESSRIGHTS", &SelectorAccessRights);
    x.fn(197, "GLOBALFIX", &GlobalFix);
    x.fn(198, "GLOBALUNFIX", &GlobalUnfix);
    x.fn(206, "ALLOCSELECTORARRAY", &AllocSelectorArray);
    x.fn(316, "GETFREEMEMINFO", &GetFreeMemInfo);
    x.fn(334, "ISBADREADPTR", &IsBadReadPtr);
    x.fn(335, "ISBADWRITEPTR", &IsBadWritePtr);
    x.fn(336, "ISBADCODEPTR", &IsBadCodePtr);
    x.fn(337, "ISBADSTRINGPTR", &IsBadStringPtr);
    x.fn(345, "ISSHAREDSELECTOR", &IsSharedSelector);
    x.fn(346, "ISBADHUGEREADPTR", &IsBadHugeReadPtr);
    x.fn(347, "ISBADHUGEWRITEPTR", &IsBadHugeWritePtr);
    x.fn(403, "K403", &FarSetOwner);
    x.fn(404, "K404", &FarGetOwner);
}

void registerLocalApi(Exports& x) {
    x.fn(4, "LOCALINIT", &LocalInit);
    x.fn(5, "LOCALALLOC", &LocalAlloc);
    x.fn(6, "LOCALREALLOC", &LocalReAlloc);
    x.fn(7, "LOCALFREE", &LocalFree);
    x.fn(8, "LOCALLOCK", &LocalLock);
    x.fn(9, "LOCALUNLOCK", &LocalUnlock);
    x.fn(10, "LOCALSIZE", &LocalSize);
    x.fn(11, "LOCALHANDLE", &LocalHandle);
    x.fn(12, "LOCALFLAGS", &LocalFlags);
    x.fn(13, "LOCALCOMPACT", &LocalCompact);
    x.fn(14, "LOCALNOTIFY", &LocalNotify);
    x.fn(94, "DEFINEHANDLETABLE", &DefineHandleTable);
    x.fn(121, "LOCALSHRINK", &LocalShrink);
    x.raw(138, "GETHEAPSPACES", 2, &GetHeapSpaces);
    x.fn(161, "LOCALCOUNTFREE", &LocalCountFree);
    x.fn(162, "LOCALHEAPSIZE", &LocalHeapSize);
    x.fn(310, "LOCALHANDLEDELTA", &LocalHandleDelta);
}

}  // namespace kernel
