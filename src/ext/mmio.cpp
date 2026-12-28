// Multimedia file I/O: buffered files on top of I/O procedures, memory files and RIFF chunks. The state of
// an open file is its MMIOINFO in guest memory, because I/O procedures and programs with direct buffer
// access work on it; only what must not be tampered with is kept on the host side.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#include "ext/mm_guest.h"
#include "kernel/dosfs.h"

namespace mm {
namespace {
constexpr u32 kInfoSize = 66;
constexpr u32 kDefaultBuffer = 8192;
enum : int {   // offsets in MMIOINFO
    oFlags = 0, oFcc = 4, oProc = 8, oError = 12, oTask = 14, oSize = 16, oBuffer = 20, oNext = 24, oEndRead = 28,
    oEndWrite = 32, oBufOffset = 36, oDiskOffset = 40, oInfo = 44, oHandle = 64
};
enum : int { kSet = 0, kCur = 1, kEnd = 2 };       // seek origins

struct File {
    u16 h = 0;                                     // also the selector of the MMIOINFO
    Task* owner = nullptr;
    HINST16 ds = 0;
    FarPtr proc;                                   // null for memory files
    bool memory = false;
    u16 ownBuffer = 0;                             // global handle of a buffer allocated here

    FarPtr at(int off) const { return FarPtr(h, u16(off)); }
    u32 flags() const { return mem::rd32(at(oFlags)); }
    void flags(u32 f) { mem::wr32(at(oFlags), f); }
    FarPtr buffer() const { return mem::rdFar(at(oBuffer)); }
    u32 size() const { return mem::rd32(at(oSize)); }
    u32 next() const { return offsetOf(oNext); }                   // positions relative to the buffer
    u32 endRead() const { return offsetOf(oEndRead); }
    u32 endWrite() const { return offsetOf(oEndWrite); }
    void next(u32 n) { mem::wrFar(at(oNext), mem::hugeAdd(buffer(), n)); }
    void endRead(u32 n) { mem::wrFar(at(oEndRead), mem::hugeAdd(buffer(), n)); }
    void endWrite(u32 n) { mem::wrFar(at(oEndWrite), mem::hugeAdd(buffer(), n)); }
    s32 bufOffset() const { return s32(mem::rd32(at(oBufOffset))); }
    void bufOffset(s32 v) { mem::wr32(at(oBufOffset), u32(v)); }
    s32 diskOffset() const { return s32(mem::rd32(at(oDiskOffset))); }
    bool buffered() const { return bool(buffer()) || memory; }
    s32 position() const { return buffered() ? s32(u32(bufOffset()) + next()) : diskOffset(); }
private:
    // The guest may have moved the pointer by hand; anything outside the buffer is clamped.
    u32 offsetOf(int field) const {
        FarPtr b = buffer(), p = mem::rdFar(at(field));
        if (!b) return 0;
        s32 d = s32((s32(p.sel()) - s32(b.sel())) / mem::kSelInc) * 65536 + p.off() - b.off();
        return u32(std::clamp<s32>(d, 0, std::max(s32(size()), 0)));
    }
};
std::map<u16, File> g_files;
// An I/O procedure may close the very file it is called for, while the functions below still hold a pointer to it. Such
// a File stays here until no procedure is running any more. Its memory is gone, so using it is a clean fault.
std::vector<std::map<u16, File>::node_type> g_closed;
int g_procDepth = 0;
void forget(u16 h) {
    if (!g_procDepth) g_closed.clear();
    if (auto n = g_files.extract(h)) g_closed.push_back(std::move(n));
}

struct Installed { u32 fcc; FarPtr proc; Task* owner; bool global; };
std::vector<Installed> g_procs;
FarPtr g_dosProc, g_memProc;

File* find(u16 h) {
    auto it = g_files.find(h);
    return it != g_files.end() && mem::valid(FarPtr(h, 0), kInfoSize, true) ? &it->second : nullptr;
}
u8* huge(FarPtr p, u32 n) {
    if (!n) n = 1;
    if (!p || !mem::valid(p)) return nullptr;
    try { return mem::hugePtr(p, n); } catch (GuestFault&) { return nullptr; }
}

// ==== the DOS I/O procedure =======================================================================
std::string existing(const std::string& name) {    // full path; also looks where OpenFile does
    std::string full = vfs::fullPath(name);
    auto host = vfs::toHost(full);
    struct stat st;
    if (host && !stat(host->c_str(), &st)) return S_ISDIR(st.st_mode) ? std::string() : full;
    auto found = vfs::searchPath(name);
    return found ? *found : std::string();
}

u32 dosOpen(FarPtr info, FarPtr namePtr) {
    const u32 f = mem::rd32(info);
    mem::wr32(info + oDiskOffset, 0);
    if (!namePtr) {                                // the caller has opened a DOS handle itself
        s32 pos = vfs::seek(int(mem::rd32(info + oInfo)), 0, kCur);
        if (pos < 0) return MMIOERR_CANNOTOPEN;
        mem::wr32(info + oDiskOffset, u32(pos));
        return 0;
    }
    if (!mem::valid(namePtr)) return MMIOERR_CANNOTOPEN;
    const std::string name = mem::str(namePtr);
    auto putName = [&](const std::string& s) {
        if (mem::valid(namePtr, u32(s.size()) + 1, true)) mem::putStr(namePtr, s, 0x100);
    };
    if (f & MMIO_GETTEMP) {
        // The name may give a drive and the first letters: "C:F".
        std::string n = name;
        u16 drive = 0;
        if (n.size() >= 2 && n[1] == ':') { drive = u16(u8(n[0]) | 0x80); n = n.substr(2); }
        api::Scratch prefix(n), out(144u);
        FarPtr p = api::lookup("KERNEL", u16(97));         // GetTempFileName
        if (!p || !api::callFar(p, api::Args().w(drive).p(prefix).w(0).p(out), {.ax = 0, .setDS = false})) return MMIOERR_CANNOTOPEN;
        putName(mem::str(out));
        return 0;
    }
    if (f & MMIO_PARSE) { putName(vfs::fullPath(name)); return 0; }
    if (f & MMIO_EXIST) {
        std::string e = existing(name);
        if (e.empty()) return MMIOERR_FILENOTFOUND;
        putName(e);
        return 0;
    }
    if (f & MMIO_DELETE) {
        return dos::remove(name) ? 0 : MMIOERR_FILENOTFOUND;
    }
    int fh;
    if (f & MMIO_CREATE) {
        fh = vfs::create(name, 0);
        if (fh < 0) return MMIOERR_CANNOTOPEN;
    } else {
        std::string e = existing(name);
        if (e.empty()) return MMIOERR_FILENOTFOUND;
        fh = vfs::open(e, int(f & (MMIO_RWMODE | MMIO_SHAREMODE)));
        if (fh < 0) return MMIOERR_CANNOTOPEN;
    }
    mem::wr32(info + oInfo, u32(fh));
    return 0;
}

u32 dosProc(FarPtr info, u16 msg, u32 p1, u32 p2) {
    if (!mem::valid(info, kInfoSize, true)) return 0;
    const int fh = int(u16(mem::rd32(info + oInfo)));
    auto moved = [&](s32 n) { mem::wr32(info + oDiskOffset, mem::rd32(info + oDiskOffset) + u32(n)); return u32(n); };
    switch (msg) {
    case MMIOM_OPEN: return dosOpen(info, FarPtr(p1));
    case MMIOM_CLOSE: return p1 & MMIO_FHOPEN ? 0u : vfs::close(fh) ? 0u : MMIOERR_CANNOTCLOSE;
    case MMIOM_READ: {
        u8* d = huge(FarPtr(p1), p2);
        if (!d) return u32(-1);
        int n = vfs::read(fh, d, p2);
        return n < 0 ? u32(-1) : moved(n);
    }
    case MMIOM_WRITE: case MMIOM_WRITEFLUSH: {
        u8* s = huge(FarPtr(p1), p2);
        if (!s) return u32(-1);
        int n = p2 ? vfs::write(fh, s, p2) : 0;    // a zero-length DOS write would cut the file off
        return n < 0 ? u32(-1) : moved(n);
    }
    case MMIOM_SEEK: {
        s32 pos = vfs::seek(fh, s32(p1), int(p2));
        if (pos >= 0) mem::wr32(info + oDiskOffset, u32(pos));
        return u32(pos);
    }
    case MMIOM_RENAME: {
        if (!mem::valid(FarPtr(p1)) || !mem::valid(FarPtr(p2))) return MMIOERR_FILENOTFOUND;
        const std::string from = mem::str(FarPtr(p1)), to = mem::str(FarPtr(p2));
        if (!dos::exists(from)) return MMIOERR_FILENOTFOUND;
        return dos::rename(from, to) ? 0 : MMIOERR_CANNOTOPEN;
    }
    }
    return 0;
}
u32 memProc(FarPtr, u16 msg, u32, u32) { return msg == MMIOM_OPEN || msg == MMIOM_CLOSE ? 0 : u32(-1); }

FarPtr hostProc(u32 (*f)(FarPtr, u16, u32, u32), const char* name) {
    return api::addHostEntry([f](Cpu& c) { api::invokePascal(c, f, std::make_index_sequence<4>{}); }, name);
}

u32 callIoProc(FarPtr proc, FarPtr info, HINST16 ds, u16 msg, u32 p1, u32 p2) {
    if (proc == g_dosProc) return dosProc(info, msg, p1, p2);
    struct Depth { Depth() { g_procDepth++; } ~Depth() { g_procDepth--; } } depth;
    return api::callFar(proc, api::Args().p(info).w(msg).d(p1).d(p2), {.ax = ds});
}
u32 send(File& f, u16 msg, u32 p1, u32 p2) { return f.proc ? callIoProc(f.proc, f.at(0), f.ds, msg, p1, p2) : 0; }

FarPtr lookupProc(u32 fcc) {
    Task* me = sched::cur();
    for (auto it = g_procs.rbegin(); it != g_procs.rend(); ++it) if (it->fcc == fcc && it->owner == me) return it->proc;
    for (auto it = g_procs.rbegin(); it != g_procs.rend(); ++it) if (it->fcc == fcc && it->global) return it->proc;
    return fcc == FOURCC_DOS ? g_dosProc : fcc == FOURCC_MEM ? g_memProc : FarPtr();
}
// "archive.ext+element" selects the procedure installed for "EXT ".
u32 fccForName(FarPtr name) {
    if (!name || !mem::valid(name)) return FOURCC_DOS;
    const std::string s = mem::str(name);
    const size_t plus = s.rfind(char(CFSEPCHAR));
    if (plus == std::string::npos) return FOURCC_DOS;
    const size_t dot = s.rfind('.', plus);
    if (dot == std::string::npos || s.find_first_of("\\/:", dot) < plus) return FOURCC_DOS;
    u8 c[4] = {' ', ' ', ' ', ' '};
    for (size_t i = 0; i < 4 && dot + 1 + i < plus; i++) c[i] = text::upper(u8(s[dot + 1 + i]));
    u32 fcc;
    std::memcpy(&fcc, c, 4);
    return lookupProc(fcc) ? fcc : FOURCC_DOS;
}

// ==== buffers =====================================================================================
void useBuffer(File& f, FarPtr p, u32 size) {
    mem::wrFar(f.at(oBuffer), p);
    mem::wr32(f.at(oSize), size);
    f.next(0);
    f.endRead(0);
    f.endWrite(size);
}
bool allocBuffer(File& f, u32 size) {
    u16 g = kernel::globalAlloc(GMEM_FIXED | GMEM_SHARE | GMEM_ZEROINIT, size);
    FarPtr p = g ? kernel::globalLock(g) : FarPtr();
    if (!p) return false;
    f.ownBuffer = g;
    f.flags(f.flags() | MMIO_ALLOCBUF);
    useBuffer(f, p, size);
    return true;
}
void freeBuffer(File& f) {
    if (f.ownBuffer) { kernel::globalUnlock(f.ownBuffer); kernel::globalFree(f.ownBuffer); }
    f.ownBuffer = 0;
    f.flags(f.flags() & ~MMIO_ALLOCBUF);
}
// Memory files grow in steps of adwInfo[0].
u16 grow(File& f, u32 atLeast) {
    const u32 step = mem::rd32(f.at(oInfo));
    if (!step || (f.buffer() && !f.ownBuffer)) return MMIOERR_CANNOTEXPAND;
    const u32 next = f.next(), end = f.endRead(), size = f.size() + (std::max(atLeast, 1u) + step - 1) / step * step;
    if (!f.ownBuffer) return allocBuffer(f, size) ? 0 : MMIOERR_OUTOFMEMORY;
    kernel::globalUnlock(f.ownBuffer);
    u16 g = kernel::globalReAlloc(f.ownBuffer, size, GMEM_MOVEABLE | GMEM_ZEROINIT);
    if (!g) { kernel::globalLock(f.ownBuffer); return MMIOERR_OUTOFMEMORY; }
    f.ownBuffer = g;
    useBuffer(f, kernel::globalLock(g), size);
    f.endRead(end);
    f.next(next);
    return 0;
}

u16 seekDisk(File& f, s32 pos) {
    if (f.diskOffset() == pos) return 0;
    return s32(send(f, u16(MMIOM_SEEK), u32(pos), kSet)) == pos ? 0 : MMIOERR_CANNOTSEEK;
}
// Writes changed data to the file. The buffer keeps its contents.
u16 flush(File& f) {
    if (f.memory || !f.buffer() || !(f.flags() & MMIO_DIRTY)) return 0;
    const u32 n = std::max(f.endRead(), f.next());
    if (n) {
        if (u16 e = seekDisk(f, f.bufOffset())) return e;
        if (send(f, u16(MMIOM_WRITE), f.buffer().v, n) != n) return MMIOERR_CANNOTWRITE;
        f.endRead(n);
    }
    f.flags(f.flags() & ~MMIO_DIRTY);
    return 0;
}
// Makes the buffer start at the current position; fill loads data from there.
u16 advance(File& f, bool fill) {
    if (!f.buffer()) return MMIOERR_UNBUFFERED;
    if (u16 e = flush(f)) return e;
    const s32 pos = f.position();
    f.bufOffset(pos);
    f.next(0);
    f.endRead(0);
    f.endWrite(f.size());
    if (!fill) return 0;
    if (u16 e = seekDisk(f, pos)) return e;
    const s32 n = s32(send(f, u16(MMIOM_READ), f.buffer().v, f.size()));
    if (n < 0) return MMIOERR_CANNOTREAD;
    f.endRead(u32(n));
    return 0;
}

// ==== reading, writing, seeking ===================================================================
s32 readFile(u16 h, FarPtr dst, s32 want) {
    File* f = find(h);
    if (!f || want < 0) return -1;
    if (!want) return 0;
    if (!f->buffered()) return huge(dst, u32(want)) ? s32(send(*f, u16(MMIOM_READ), dst.v, u32(want))) : -1;
    s32 done = 0;
    while (done < want) {
        u32 avail = f->endRead() - std::min(f->endRead(), f->next());
        if (!avail) {
            if (f->memory) break;
            // Large requests go straight to the destination.
            if (u32(want - done) >= f->size()) {
                if (advance(*f, false) || seekDisk(*f, f->position())) return -1;
                FarPtr to = mem::hugeAdd(dst, u32(done));
                if (!huge(to, u32(want - done))) return -1;
                const s32 n = s32(send(*f, u16(MMIOM_READ), to.v, u32(want - done)));
                if (n < 0 || !(f = find(h))) return -1;
                f->bufOffset(f->bufOffset() + n);
                return done + n;
            }
            if (advance(*f, true)) return -1;
            if (!(f = find(h))) return -1;
            if (!(avail = f->endRead())) break;    // end of file
        }
        const u32 n = std::min(avail, u32(want - done));
        const u8* s = huge(mem::hugeAdd(f->buffer(), f->next()), n);
        u8* d = huge(mem::hugeAdd(dst, u32(done)), n);
        if (!s || !d) return -1;
        std::memmove(d, s, n);
        f->next(f->next() + n);
        done += s32(n);
    }
    return done;
}

s32 writeFile(u16 h, FarPtr src, s32 want) {
    File* f = find(h);
    if (!f || want < 0) return -1;
    if (!want) return 0;
    if (!f->buffered()) return huge(src, u32(want)) ? s32(send(*f, u16(MMIOM_WRITE), src.v, u32(want))) : -1;
    s32 done = 0;
    while (done < want) {
        u32 room = f->endWrite() - std::min(f->endWrite(), f->next());
        if (!room) {
            if (f->memory ? grow(*f, u32(want - done)) : advance(*f, false)) return -1;
            if (!(f = find(h))) return -1;
            room = f->endWrite() - std::min(f->endWrite(), f->next());
            if (!room) return -1;
        }
        const u32 n = std::min(room, u32(want - done));
        u8* d = huge(mem::hugeAdd(f->buffer(), f->next()), n);
        const u8* s = huge(mem::hugeAdd(src, u32(done)), n);
        if (!s || !d) return -1;
        std::memmove(d, s, n);
        const u32 at = f->next() + n;
        f->next(at);
        if (at > f->endRead()) f->endRead(at);
        f->flags(f->flags() | MMIO_DIRTY);
        done += s32(n);
    }
    return done;
}

s32 seekFile(u16 h, s32 off, int origin) {
    File* f = find(h);
    if (!f || origin < kSet || origin > kEnd) return -1;
    if (!f->buffered()) return s32(send(*f, u16(MMIOM_SEEK), u32(off), u32(origin)));
    s32 pos;
    if (origin == kEnd && !f->memory) {
        if (flush(*f)) return -1;
        pos = s32(send(*f, u16(MMIOM_SEEK), u32(off), kEnd));
        if (pos < 0 || !(f = find(h))) return -1;
    } else {
        const s64 base = origin == kSet ? 0 : origin == kCur ? f->position() : s32(f->endRead());
        const s64 p = base + off;
        if (p < 0 || p > 0x7FFFFFFF) return -1;
        pos = s32(p);
    }
    const s64 rel = s64(pos) - f->bufOffset();
    if (rel >= 0 && rel <= s64(f->endRead()) && (f->memory || f->endRead() || !rel)) {
        f->next(u32(rel));
        return pos;
    }
    if (f->memory) return -1;
    if (flush(*f)) return -1;
    f->bufOffset(pos);
    f->next(0);
    f->endRead(0);
    f->endWrite(f->size());
    return pos;
}

// ==== API =========================================================================================
u16 mmioOpen(FarPtr name, FarPtr params, u32 flags) {
    if (params && !mem::valid(params, kInfoSize, true)) return 0;
    auto failed = [&](u16 e) { if (params) mem::wr16(params + oError, e); return u16(0); };
    if (params) mem::wr16(params + oError, 0);
    u32 fcc = params ? mem::rd32(params + oFcc) : 0;
    FarPtr proc = params ? mem::rdFar(params + oProc) : FarPtr();
    if (!proc) {
        if (!fcc) fcc = fccForName(name);
        proc = lookupProc(fcc);
        if (!proc) return failed(MMIOERR_CANNOTOPEN);
    } else if (!mem::valid(proc) && !api::isHostEntry(proc)) {
        return failed(MMIOERR_CANNOTOPEN);
    }
    const u16 h = kernel::globalAlloc(GMEM_FIXED | GMEM_SHARE | GMEM_ZEROINIT, kInfoSize + 6);
    if (!h || !mem::valid(FarPtr(h, 0), kInfoSize, true)) return failed(MMIOERR_OUTOFMEMORY);
    File& f = g_files[h];
    f = File{};
    f.h = h;
    f.owner = sched::cur();
    f.ds = f.owner->hInst;
    f.memory = proc == g_memProc;
    if (!f.memory) f.proc = proc;
    auto drop = [&](u16 e) {
        if (File* x = find(h)) freeBuffer(*x);
        forget(h);
        kernel::globalFree(h);
        return failed(e);
    };
    f.flags(flags & ~(MMIO_ALLOCBUF | MMIO_DIRTY));
    mem::wr32(f.at(oFcc), fcc);
    mem::wrFar(f.at(oProc), proc);
    mem::wr16(f.at(oTask), f.owner->h);
    mem::wr16(f.at(oHandle), h);
    if (params) for (int i = 0; i < 12; i += 4) mem::wr32(f.at(oInfo + i), mem::rd32(params + (oInfo + i)));

    const u32 special = flags & (MMIO_PARSE | MMIO_EXIST | MMIO_DELETE | MMIO_GETTEMP);
    if (!special) {
        u32 size = params ? mem::rd32(params + oSize) : 0;
        FarPtr buf = params ? mem::rdFar(params + oBuffer) : FarPtr();
        if (s32(size) < 0) size = 0;
        if (buf) {
            if (!huge(buf, size)) return drop(MMIOERR_OUTOFMEMORY);
            useBuffer(f, buf, size);
        } else if (size || ((flags & MMIO_ALLOCBUF) && !f.memory)) {
            if (!allocBuffer(f, size ? size : kDefaultBuffer)) return drop(MMIOERR_OUTOFMEMORY);
        }
        // An existing memory file is as long as its buffer, a new one is empty.
        if (f.memory && f.buffer() && !(flags & MMIO_CREATE) && buf) f.endRead(f.size());
    }
    if (!f.memory) {
        const u32 r = send(f, u16(MMIOM_OPEN), name.v, 0);
        if (r) return drop(r < 0x10000 ? u16(r) : u16(MMIOERR_CANNOTOPEN));
    }
    File* x = find(h);
    if (!x) return 0;
    if (special) { drop(0); return 1; }
    x->bufOffset(x->memory ? 0 : x->diskOffset());
    LOG("mmio", "open %s -> %04x", name && mem::valid(name) ? mem::str(name).c_str() : "(null)", h);
    return h;
}

u16 closeFile(u16 h, u16 flags) {
    File* f = find(h);
    if (!f) return MMSYSERR_INVALHANDLE;
    u16 e = flush(*f);
    if (!(f = find(h))) return e;
    const u16 c = u16(send(*f, u16(MMIOM_CLOSE), flags, 0));
    if (!e) e = c;
    if (!(f = find(h))) return e;
    freeBuffer(*f);
    forget(h);
    kernel::globalFree(h);
    return e;
}
u16 mmioClose(u16 h, u16 flags) { return closeFile(h, flags & MMIO_FHOPEN); }
s32 mmioRead(u16 h, FarPtr p, s32 n) { return readFile(h, p, n); }
s32 mmioWrite(u16 h, FarPtr p, s32 n) { return writeFile(h, p, n); }
s32 mmioSeek(u16 h, s32 off, s16 origin) { return seekFile(h, off, origin); }

u16 mmioGetInfo(u16 h, FarPtr p, u16) {
    File* f = find(h);
    if (!f) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(p, kInfoSize, true)) return MMSYSERR_INVALPARAM;
    std::memcpy(mem::ptr(p, kInfoSize), mem::ptr(f->at(0), kInfoSize), kInfoSize);
    return 0;
}
void takeInfo(File& f, FarPtr p) {                 // what a program may change during direct buffer access
    for (int off : {oNext, oEndRead, oEndWrite}) mem::wr32(f.at(off), mem::rd32(p + off));
    f.next(f.next());                              // clamp and normalise
    f.endRead(f.endRead());
    f.endWrite(f.endWrite());
    f.flags((f.flags() & ~MMIO_DIRTY) | (mem::rd32(p) & MMIO_DIRTY));
}
u16 mmioSetInfo(u16 h, FarPtr p, u16) {
    File* f = find(h);
    if (!f) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(p, kInfoSize)) return MMSYSERR_INVALPARAM;
    takeInfo(*f, p);
    return 0;
}
u16 mmioSetBuffer(u16 h, FarPtr buf, s32 size, u16) {
    File* f = find(h);
    if (!f) return MMSYSERR_INVALHANDLE;
    if (size < 0) return MMSYSERR_INVALPARAM;
    if (f->memory) {
        if (buf) {
            if (!huge(buf, u32(size))) return MMSYSERR_INVALPARAM;
            freeBuffer(*f);
            useBuffer(*f, buf, u32(size));
            f->endRead(u32(size));
            return 0;
        }
        if (!f->ownBuffer) return f->buffer() ? MMIOERR_CANNOTEXPAND : allocBuffer(*f, u32(size)) ? 0 : MMIOERR_OUTOFMEMORY;
        const u32 next = f->next(), end = f->endRead();
        kernel::globalUnlock(f->ownBuffer);
        u16 g = kernel::globalReAlloc(f->ownBuffer, u32(std::max(size, 1)), GMEM_MOVEABLE | GMEM_ZEROINIT);
        if (!g) { kernel::globalLock(f->ownBuffer); return MMIOERR_OUTOFMEMORY; }
        f->ownBuffer = g;
        useBuffer(*f, kernel::globalLock(g), u32(size));
        f->endRead(std::min(end, u32(size)));
        f->next(std::min(next, u32(size)));
        return 0;
    }
    if (buf && !huge(buf, u32(size))) return MMSYSERR_INVALPARAM;
    if (u16 e = flush(*f)) return e;
    if (!(f = find(h))) return MMSYSERR_INVALHANDLE;
    const s32 pos = f->position();
    freeBuffer(*f);
    if (buf && size) useBuffer(*f, buf, u32(size));
    else if (size) { useBuffer(*f, {}, 0); if (!allocBuffer(*f, u32(size))) return MMIOERR_OUTOFMEMORY; }
    else useBuffer(*f, {}, 0);
    f->bufOffset(pos);
    return f->buffer() ? 0 : seekDisk(*f, pos);
}
u16 mmioFlush(u16 h, u16 flags) {
    File* f = find(h);
    if (!f) return MMSYSERR_INVALHANDLE;
    if (f->memory) return 0;
    if (!f->buffer()) return MMIOERR_UNBUFFERED;
    if (flags & MMIO_EMPTYBUF) return advance(*f, false);
    return flush(*f);
}
u16 mmioAdvance(u16 h, FarPtr p, u16 flags) {
    File* f = find(h);
    if (!f) return MMSYSERR_INVALHANDLE;
    if (p && !mem::valid(p, kInfoSize, true)) return MMSYSERR_INVALPARAM;
    if (!f->buffered()) return MMIOERR_UNBUFFERED;
    if (p) takeInfo(*f, p);
    u16 e = 0;
    if (f->memory) { if (flags & MMIO_WRITE) e = grow(*f, 1); }
    else e = advance(*f, !(flags & MMIO_WRITE));
    if (p && (f = find(h))) std::memcpy(mem::ptr(p, kInfoSize), mem::ptr(f->at(0), kInfoSize), kInfoSize);
    return e;
}

u32 mmioStringToFOURCC(FarPtr s, u16 flags) {
    u8 c[4] = {' ', ' ', ' ', ' '};
    if (mem::valid(s)) {
        const std::string t = mem::str(s, 4);
        for (size_t i = 0; i < t.size(); i++) c[i] = flags & MMIO_TOUPPER ? text::upper(u8(t[i])) : u8(t[i]);
    }
    u32 v;
    std::memcpy(&v, c, 4);
    return v;
}
FarPtr mmioInstallIOProc(u32 fcc, FarPtr proc, u32 flags) {
    Task* me = sched::cur();
    if (flags & MMIO_FINDPROC) return lookupProc(fcc);
    if (flags & MMIO_REMOVEPROC) {
        for (auto it = g_procs.rbegin(); it != g_procs.rend(); ++it) {
            if (it->fcc != fcc || (it->owner != me && !it->global)) continue;
            FarPtr p = it->proc;
            g_procs.erase(std::next(it).base());
            return p;
        }
        return {};
    }
    if (!(flags & MMIO_INSTALLPROC) || (!mem::valid(proc) && !api::isHostEntry(proc))) return {};
    g_procs.push_back({fcc, proc, me, (flags & MMIO_GLOBALPROC) != 0});
    return proc;
}
u32 mmioSendMessage(u16 h, u16 msg, u32 p1, u32 p2) {
    File* f = find(h);
    if (!f) return MMSYSERR_INVALHANDLE;
    return f->memory ? 0 : send(*f, msg, p1, p2);
}
u16 mmioRename(FarPtr from, FarPtr to, FarPtr params, u32) {
    if (!mem::valid(from) || !mem::valid(to)) return MMIOERR_FILENOTFOUND;
    if (params && !mem::valid(params, kInfoSize)) return MMSYSERR_INVALPARAM;
    api::Scratch info(kInfoSize);
    if (params) std::memcpy(mem::ptr(info, kInfoSize), mem::ptr(params, kInfoSize), kInfoSize);
    FarPtr proc = params ? mem::rdFar(params + oProc) : FarPtr();
    u32 fcc = params ? mem::rd32(params + oFcc) : 0;
    if (!proc) proc = lookupProc(fcc ? fcc : fccForName(from));
    if (!proc || proc == g_memProc) return MMIOERR_FILENOTFOUND;
    return u16(callIoProc(proc, info, sched::cur()->hInst, u16(MMIOM_RENAME), from.v, to.v));
}

// ==== RIFF ========================================================================================
enum : int { cId = 0, cSize = 4, cType = 8, cData = 12, cFlags = 16 };   // offsets in MMCKINFO
constexpr u32 kChunkInfo = 20;
bool container(u32 id) { return id == FOURCC_RIFF || id == FOURCC_LIST; }

u16 mmioDescend(u16 h, FarPtr ck, FarPtr parent, u16 flags) {
    if (!find(h)) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(ck, kChunkInfo, true) || (parent && !mem::valid(parent, kChunkInfo))) return MMSYSERR_INVALPARAM;
    u32 wantId = 0, wantType = 0;
    if (flags & MMIO_FINDCHUNK) wantId = mem::rd32(ck + cId);
    else if (flags & MMIO_FINDRIFF) { wantId = FOURCC_RIFF; wantType = mem::rd32(ck + cType); }
    else if (flags & MMIO_FINDLIST) { wantId = FOURCC_LIST; wantType = mem::rd32(ck + cType); }
    s64 limit = INT64_MAX;
    if (parent) limit = s64(mem::rd32(parent + cData)) + mem::rd32(parent + cSize);
    api::Scratch hdr(12u);
    s32 pos = seekFile(h, 0, kCur);
    if (pos < 0) return MMIOERR_CANNOTSEEK;
    for (;;) {
        if (s64(pos) + 8 > limit || readFile(h, hdr, 8) != 8) return MMIOERR_CHUNKNOTFOUND;
        const u32 id = mem::rd32(hdr), size = mem::rd32(hdr.ptr(4));
        u32 type = 0;
        const s32 data = pos + 8;
        if (container(id)) {
            if (readFile(h, hdr.ptr(8), 4) != 4) return MMIOERR_CHUNKNOTFOUND;
            type = mem::rd32(hdr.ptr(8));
        }
        if ((!wantId || id == wantId) && (!wantType || type == wantType)) {
            mem::wr32(ck + cId, id);
            mem::wr32(ck + cSize, size);
            mem::wr32(ck + cType, type);
            mem::wr32(ck + cData, u32(data));
            mem::wr32(ck + cFlags, 0);
            return 0;
        }
        const s64 next = s64(data) + size + (size & 1);
        if (next > 0x7FFFFFFF || next <= pos || seekFile(h, s32(next), kSet) < 0) return MMIOERR_CHUNKNOTFOUND;
        pos = s32(next);
    }
}

u16 mmioAscend(u16 h, FarPtr ck, u16) {
    if (!find(h)) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(ck, kChunkInfo, true)) return MMSYSERR_INVALPARAM;
    const s32 data = s32(mem::rd32(ck + cData));
    if (mem::rd32(ck + cFlags) & MMIO_DIRTY) {
        // The chunk was created here: its size is what has been written, padded to an even length.
        const s32 pos = seekFile(h, 0, kCur);
        if (pos < 0) return MMIOERR_CANNOTSEEK;
        const u32 size = u32(std::clamp<s64>(s64(pos) - data, 0, 0x7FFFFFFF));
        api::Scratch b(4u);
        if ((size & 1) && writeFile(h, b, 1) != 1) return MMIOERR_CANNOTWRITE;
        if (size != mem::rd32(ck + cSize)) {
            mem::wr32(b, size);
            if (data < 4 || seekFile(h, data - 4, kSet) < 0) return MMIOERR_CANNOTSEEK;
            if (writeFile(h, b, 4) != 4) return MMIOERR_CANNOTWRITE;
            mem::wr32(ck + cSize, size);
        }
        mem::wr32(ck + cFlags, mem::rd32(ck + cFlags) & ~MMIO_DIRTY);
    }
    const u32 size = mem::rd32(ck + cSize);
    return seekFile(h, s32(u32(data) + size + (size & 1)), kSet) < 0 ? MMIOERR_CANNOTSEEK : 0;
}

u16 mmioCreateChunk(u16 h, FarPtr ck, u16 flags) {
    if (!find(h)) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(ck, kChunkInfo, true)) return MMSYSERR_INVALPARAM;
    if (flags & MMIO_CREATERIFF) mem::wr32(ck + cId, FOURCC_RIFF);
    else if (flags & MMIO_CREATELIST) mem::wr32(ck + cId, FOURCC_LIST);
    const s32 pos = seekFile(h, 0, kCur);
    if (pos < 0) return MMIOERR_CANNOTSEEK;
    const s32 n = flags & (MMIO_CREATERIFF | MMIO_CREATELIST) ? 12 : 8;
    mem::wr32(ck + cData, u32(pos + 8));
    mem::wr32(ck + cFlags, MMIO_DIRTY);
    api::Scratch hdr(12u);
    std::memcpy(mem::ptr(hdr, 12), mem::ptr(ck, 12), 12);          // id, size, type in file order
    return writeFile(h, hdr, n) == n ? 0 : MMIOERR_CANNOTWRITE;
}
}  // namespace

void mmioTaskExit(Task& t) {
    std::vector<u16> v;
    for (auto& [h, f] : g_files) if (f.owner == &t) v.push_back(h);
    for (u16 h : v) closeFile(h, 0);
    std::erase_if(g_procs, [&](const Installed& p) { return p.owner == &t; });
}

void registerMmioApi(api::ModuleDef& m) {
    g_dosProc = hostProc(dosProc, "MMSYSTEM DOS I/O procedure");
    g_memProc = hostProc(memProc, "MMSYSTEM memory I/O procedure");
    m.fn(1210, "MMIOOPEN", &mmioOpen);
    m.fn(1211, "MMIOCLOSE", &mmioClose);
    m.fn(1212, "MMIOREAD", &mmioRead);
    m.fn(1213, "MMIOWRITE", &mmioWrite);
    m.fn(1214, "MMIOSEEK", &mmioSeek);
    m.fn(1215, "MMIOGETINFO", &mmioGetInfo);
    m.fn(1216, "MMIOSETINFO", &mmioSetInfo);
    m.fn(1217, "MMIOSETBUFFER", &mmioSetBuffer);
    m.fn(1218, "MMIOFLUSH", &mmioFlush);
    m.fn(1219, "MMIOADVANCE", &mmioAdvance);
    m.fn(1220, "MMIOSTRINGTOFOURCC", &mmioStringToFOURCC);
    m.fn(1221, "MMIOINSTALLIOPROC", &mmioInstallIOProc);
    m.fn(1222, "MMIOSENDMESSAGE", &mmioSendMessage);
    m.fn(1223, "MMIODESCEND", &mmioDescend);
    m.fn(1224, "MMIOASCEND", &mmioAscend);
    m.fn(1225, "MMIOCREATECHUNK", &mmioCreateChunk);
    m.fn(1226, "MMIORENAME", &mmioRename);
}
}  // namespace mm
