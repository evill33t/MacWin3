// Registration of OLECLI and OLESVR and the helpers they share with DDEML (dde_util.h).
#include "ext/dde_util.h"

#include <algorithm>
#include <utility>

#include "ext/ext.h"
#include "ext/shell.h"

namespace ext::dde {

u32 callGdi(const char* name, const api::Args& a) {
    FarPtr p = api::lookup("GDI", std::string_view(name));
    return p ? api::callFar(p, a, {.setDS = false}) : 0;
}
u32 call(const char* module, u16 ordinal, const api::Args& a) {
    FarPtr p = api::lookup(module, ordinal);
    return p ? api::callFar(p, a, {.setDS = false}) : 0;
}
u16 clipFormat(const char* name) {
    api::Scratch s{std::string_view(name)};
    return u16(call("USER", 145, api::Args().p(s)));            // RegisterClipboardFormat
}
std::string clipFormatName(u16 fmt) {
    if (fmt < 0xC000) return {};
    api::Scratch s(256u);
    return u16(call("USER", 146, api::Args().w(fmt).p(s).w(256))) ? mem::str(s, 255) : std::string();   // GetClipboardFormatName
}

// ---- global memory -------------------------------------------------------------------------------
static u16 libraryOwner() {
    static Module* m = kernel::findModule("USER");
    return m ? m->h : 0;
}
u16 newBlock(const void* data, u32 size) {
    u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE | GMEM_ZEROINIT, std::max<u32>(size, 1), libraryOwner());
    if (!h || !data || !size) return h;
    FarPtr p = kernel::globalLock(h);
    std::memcpy(mem::hugePtr(p, size), data, size);
    kernel::globalUnlock(h);
    return h;
}
bool isBlock(u16 h) { return h && kernel::globalSize(h) != 0; }
Bytes blockBytes(u16 h, u32 offset) {
    u32 n = h ? kernel::globalSize(h) : 0;
    if (n <= offset) return {};
    FarPtr p = kernel::globalLock(h);
    if (!p) return {};
    const u8* d = mem::hugePtr(p, n);
    Bytes b(d + offset, d + n);
    kernel::globalUnlock(h);
    return b;
}
std::string blockString(u16 h, u32 offset) {
    Bytes b = blockBytes(h, offset);
    return {b.begin(), std::find(b.begin(), b.end(), 0)};
}
u16 newTaskBlock(const void* data, u32 size) {
    u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE | GMEM_ZEROINIT, std::max<u32>(size, 1));
    if (!h || !data || !size) return h;
    FarPtr p = kernel::globalLock(h);
    std::memcpy(mem::hugePtr(p, size), data, size);
    kernel::globalUnlock(h);
    return h;
}
void adoptBlock(u16 h) { if (isBlock(h)) call("KERNEL", 403, api::Args().w(h).w(libraryOwner())); }   // FarSetOwner
void freeBlock(u16 h) { if (isBlock(h)) kernel::globalFree(h); }

// ---- clipboard data ------------------------------------------------------------------------------
bool isGdiFormat(u16 f) {
    return f == CF_BITMAP || f == CF_PALETTE || f == CF_DSPBITMAP || (f >= CF_GDIOBJFIRST && f <= CF_GDIOBJLAST);
}
bool isMetaFormat(u16 f) { return f == CF_METAFILEPICT || f == CF_DSPMETAFILEPICT; }
bool isHandleFormat(u16 f) { return isGdiFormat(f) || isMetaFormat(f) || f == CF_DIB; }

static u16 metafileOf(u16 pict) {
    Bytes b = blockBytes(pict);
    return b.size() < 8 ? 0 : u16(b[6] | b[7] << 8);
}
void freeClipData(u16 fmt, u16 h) {
    if (!h) return;
    if (isGdiFormat(fmt)) { gdi::deleteObject(h); return; }
    if (isMetaFormat(fmt)) if (u16 mf = metafileOf(h)) call("GDI", 127, api::Args().w(mf));   // DeleteMetaFile
    freeBlock(h);
}
Bytes metafileBits(u16 hmf) {
    // GetMetaFileBits consumes its argument, so give it a copy.
    u16 copy = u16(call("GDI", 151, api::Args().w(hmf).p({})));      // CopyMetaFile
    if (!copy) return {};
    u16 bits = u16(call("GDI", 159, api::Args().w(copy)));
    Bytes b = blockBytes(bits);
    if (bits) kernel::globalFree(bits);
    return b;
}
u16 dupClipData(u16 fmt, u16 h) {
    if (!h) return 0;
    if (fmt == CF_PALETTE) {
        api::Scratch n(2u);
        if (!u16(call("GDI", 82, api::Args().w(h).w(2).p(n)))) return 0;     // GetObject: number of entries
        const u16 count = mem::rd16(n);
        api::Scratch pal(u32(4 + 4 * count));
        mem::wr16(pal, 0x300);
        mem::wr16(pal.ptr(2), count);
        call("GDI", 363, api::Args().w(h).w(0).w(count).p(pal.ptr(4)));      // GetPaletteEntries
        return u16(call("GDI", 360, api::Args().p(pal)));                    // CreatePalette
    }
    if (isGdiFormat(fmt)) {
        // A copy made by BitBlt would lose the format, so go through the bits.
        api::Scratch bm(14u);
        if (u16(call("GDI", 82, api::Args().w(h).w(14).p(bm))) < 14) return 0;
        u16 w = mem::rd16(bm.ptr(2)), hgt = mem::rd16(bm.ptr(4)), stride = mem::rd16(bm.ptr(6));
        u16 planes = mem::rd8(bm.ptr(8)), bpp = mem::rd8(bm.ptr(9));
        u32 size = u32(stride) * hgt * planes;
        if (!size) return 0;
        u16 tmp = newBlock(nullptr, size);
        if (!tmp) return 0;
        FarPtr p = kernel::globalLock(tmp);
        call("GDI", 74, api::Args().w(h).d(size).p(p));                      // GetBitmapBits
        u16 n = u16(call("GDI", 48, api::Args().w(w).w(hgt).w(planes).w(bpp).p({})));   // CreateBitmap
        if (n) call("GDI", 106, api::Args().w(n).d(size).p(p));              // SetBitmapBits
        kernel::globalUnlock(tmp);
        kernel::globalFree(tmp);
        return n;
    }
    Bytes b = blockBytes(h);
    if (b.empty()) return 0;
    if (isMetaFormat(fmt)) {
        if (b.size() < 8) return 0;
        u16 mf = u16(call("GDI", 151, api::Args().w(u16(b[6] | b[7] << 8)).p({})));
        if (!mf) return 0;
        b[6] = u8(mf); b[7] = u8(mf >> 8);
        b.resize(8);
        u16 r = newBlock(b);
        if (!r) call("GDI", 127, api::Args().w(mf));
        return r;
    }
    return newBlock(b);
}
static Bytes clipBytes(u16 fmt, u16 h) {
    if (isGdiFormat(fmt)) return fmt == CF_PALETTE ? Bytes{} : gdi::bitmapToDib(h);
    Bytes b = blockBytes(h);
    if (!isMetaFormat(fmt) || b.size() < 8) return b;
    Bytes bits = metafileBits(u16(b[6] | b[7] << 8));
    b.resize(6);
    b.insert(b.end(), bits.begin(), bits.end());
    return b;
}
bool sameClipData(u16 fmt, u16 a, u16 b) { return a == b || (a && b && clipBytes(fmt, a) == clipBytes(fmt, b)); }
u32 clipDataSize(u16 fmt, u16 h) {
    if (!h) return 0;
    if (isGdiFormat(fmt) || isMetaFormat(fmt)) return u32(clipBytes(fmt, h).size());
    return kernel::globalSize(h);
}
void keepClipData(u16 fmt, u16 h) {
    if (!h) return;
    if (isGdiFormat(fmt)) { gdi::setObjectOwner(h, 0); return; }
    if (isMetaFormat(fmt)) adoptBlock(metafileOf(h));
    adoptBlock(h);
}
u16 wrapClipData(u16 flags, u16 fmt, u16 h) {
    if (isHandleFormat(fmt)) {
        keepClipData(fmt, h);
        return newDataBlock(flags, fmt, &h, 2);
    }
    Bytes b = blockBytes(h);
    freeBlock(h);
    return newDataBlock(flags, fmt, b.data(), u32(b.size()));
}

// ---- DDE blocks ----------------------------------------------------------------------------------
u16 newDataBlock(u16 flags, u16 fmt, const void* data, u32 size) {
    if (size > 0xFFFFFFFFu - 4) return 0;
    u16 h = newBlock(nullptr, size + 4);
    if (!h) return 0;
    FarPtr p = kernel::globalLock(h);
    mem::wr16(p, flags);
    mem::wr16(p + 2, fmt);
    if (data && size) std::memcpy(mem::hugePtr(p, size + 4) + 4, data, size);
    kernel::globalUnlock(h);
    return h;
}
void freeDataBlock(u16 h) {
    Bytes b = blockBytes(h);
    if (b.size() >= 6) {
        u16 fmt = u16(b[2] | b[3] << 8);
        if (isHandleFormat(fmt)) freeClipData(fmt, u16(b[4] | b[5] << 8));
    }
    freeBlock(h);
}

// ---- messages, atoms -----------------------------------------------------------------------------
bool postDde(HWND16 to, HWND16 from, u16 msg, u16 lo, u16 hi) {
    LOG("dde", "post %04x -> %04x msg %03x lo %04x hi %04x '%s'", from, to, msg, lo, hi, msg == WM_DDE_EXECUTE ? blockString(hi).c_str() : atomName(hi).c_str());
    return user::wnd(to) && user::postMsg(to, msg, from, make32(lo, hi));
}
ATOM16 holdAtom(ATOM16 a) {
    if (!a) return 0;
    std::string s = kernel::globalAtomName(a);
    return s.empty() ? 0 : kernel::globalAddAtom(s);
}

// ---- registry ------------------------------------------------------------------------------------
std::string regQuery(const std::string& key) {
    return shell::regValue(key).value_or(std::string());
}
bool regExists(const std::string& key) {
    return shell::regValue(key).has_value();
}

std::optional<std::string> argString(FarPtr p, bool nullOk, size_t max) {
    if (!p) return nullOk ? std::optional<std::string>(std::string()) : std::nullopt;
    if (!mem::valid(p)) return std::nullopt;
    return mem::str(p, max);
}
}  // namespace ext::dde

namespace ext {
void registerOle() {
    registerOlecli();
    registerOlesvr();
}
}
