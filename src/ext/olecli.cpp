// OLECLI.DLL: the OLE 1.0 client library.
//
// A program that can hold objects made by others (WRITE, CARDFILE ...) opens a client document and gets
// OLEOBJECTs in it: static pictures, embedded objects (native data plus a picture) and links to files.
// The library draws, stores and copies them by itself. For everything else it talks to the program that
// made the object, the server, over DDE (see olesvr.cpp for the other side):
//
//   conversation class | "OLEsystem"       commands such as [StdNewDocument("class","document")]
//   conversation class | document or file  data, change notifications, [StdDoVerbItem(...)]
//
// None of that blocks the program. A method which needs the server returns OLE_WAIT_FOR_RELEASE; the
// program goes on fetching messages, which lets our hidden windows carry out the steps of the operation one
// by one, and is told about the end through its CallBack function with OLE_RELEASE.
//
// The program calls methods with OleXxx functions or through the method table at the start of an OLEOBJECT.
// Object handlers, DLLs named in the registration database, may create objects of their own or replace the
// table of ours, so the OleXxx functions go through the table whenever it is not our own.
#include <algorithm>
#include <deque>
#include <map>
#include <memory>

#include "ext/dde_util.h"
#include "ext/ext.h"
#include "gdi/gdi_internal.h"

namespace ext {
namespace {
using namespace dde;
using sched::Clock;
using std::chrono::milliseconds;

constexpr u16 kAckPos = 0x8000, kAckBusy = 0x4000;                               // DDEACK
constexpr u16 kDataAckReq = 0x8000, kDataRelease = 0x2000, kDataRequested = 0x1000;   // DDEDATA
constexpr u32 kStreamVersion = 0x0501;
constexpr u16 kPict = 0xFFFF;                       // in a step: the format of the object's picture
constexpr u16 kTimer = 1, kTimerMs = 500;
constexpr u16 UM_SAVED = WM_USER + 1;
constexpr const char* kLinkClass = "OLECLI Conversation";
constexpr const char *kStatic = "Static", *kEditing = "StdFileEditing", *kRenameItem = "StdDocumentName";

enum Vt : u16 {
    VtQueryProtocol = 0, VtRelease = 4, VtShow = 8, VtDoVerb = 12, VtGetData = 16, VtSetData = 20, VtSetTargetDevice = 24,
    VtSetBounds = 28, VtEnumFormats = 32, VtSetColorScheme = 36, VtDelete = 40, VtSetHostNames = 44, VtSaveToStream = 48,
    VtClone = 52, VtCopyFromLink = 56, VtEqual = 60, VtCopyToClipboard = 64, VtDraw = 68, VtActivate = 72, VtExecute = 76,
    VtClose = 80, VtUpdate = 84, VtReconnect = 88, VtObjectConvert = 92, VtGetLinkUpdateOptions = 96, VtSetLinkUpdateOptions = 100,
    VtRename = 104, VtQueryName = 108, VtQueryType = 112, VtQueryBounds = 116, VtQuerySize = 120, VtQueryOpen = 124,
    VtQueryOutOfDate = 128, VtQueryReleaseStatus = 132, VtQueryReleaseError = 136, VtQueryReleaseMethod = 140, VtRequestData = 144,
    VtObjectLong = 148, VtChangeData = 152, VtSize = 156
};

enum class Kind : u8 { Link = OT_LINK, Embedded = OT_EMBEDDED, Static = OT_STATIC };

struct Object;
using ObjRef = std::shared_ptr<Object>;

// One DDE conversation. It outlives the object while it waits for the partner's farewell.
struct Link {
    HWND16 me = 0, peer = 0;
    bool connecting = false, closing = false;
    std::weak_ptr<Object> obj;
    bool isDoc = false;
    u32 lock = 0;                                   // LHSERVER of OleLockServer
    Task* task = nullptr;
};
using LinkRef = std::shared_ptr<Link>;

struct Picture {                                    // presentation data in clipboard form
    u16 fmt = 0, h = 0;
    s32 cx = 0, cy = 0;                             // MM_HIMETRIC
};

// A step of an operation. Steps with err == OLE_OK may fail without consequences; a fatal one ends the
// operation and the connection.
struct Step {
    enum Kind : u8 { Exec, Poke, Request, Advise, Unadvise, HangUp, AwaitClose, Call } kind;
    bool onDoc = true;
    std::string text;                               // command, or name of the item
    u16 fmt = 0;
    Bytes data;
    u16 err = OLE_OK;
    bool fatal = false;
    std::function<u16(const ObjRef&)> fn;
};
struct Op {
    u16 method = OLE_NONE, err = OLE_OK;
    bool waiting = false, waited = false, changed = false, destroy = false, resend = false;
    std::deque<Step> steps;
    Step cur{};
    u16 block = 0, tries = 0;                       // memory that travels with the current message
    Clock::time_point since;
};
using OpRef = std::shared_ptr<Op>;

struct ClientDoc {
    u32 h = 0;
    Task* task = nullptr;
    std::string cls, name;
    std::vector<ObjRef> objs;
};
using DocRef = std::shared_ptr<ClientDoc>;

struct Object {
    FarPtr p;                                       // the guest OLEOBJECT
    u16 mem = 0;
    Kind kind = Kind::Embedded;
    std::string name;
    FarPtr client;
    std::weak_ptr<ClientDoc> doc;
    std::string cls, topic, item;                   // topic: file of a link, invented name of an embedded document
    u16 update = oleupdate_always;
    u16 render = olerender_draw;
    u16 native = 0;
    Picture pict;
    u16 extraFmt = 0, extra = 0;                    // last data fetched in another format
    u16 linkBlock = 0;                              // OwnerLink or ObjectLink data given out
    u32 userLong[2] = {};
    std::optional<std::pair<std::string, std::string>> hostNames;
    std::optional<std::pair<s32, s32>> bounds;
    Bytes targetDevice, colors;
    LinkRef srvLink, docLink;
    bool launched = false;                          // we started the server for this object
    bool savePending = false, dead = false;
    OpRef op;
    u16 lastMethod = OLE_NONE, lastErr = OLE_OK;
};

std::vector<ObjRef> g_objs;
std::vector<DocRef> g_docs;
std::map<HWND16, LinkRef> g_links;
u32 g_nextHandle = 0x00010001;
u32 g_docCounter = 0;
FarPtr g_vtbl;

struct Formats { u16 native, ownerLink, objectLink, binary; };
const Formats& cf() {
    static const Formats f{clipFormat("Native"), clipFormat("OwnerLink"), clipFormat("ObjectLink"), clipFormat("Binary")};
    return f;
}
bool same(std::string_view a, std::string_view b) { return text::icmp(a, b) == 0; }
u16 wordAt(const Bytes& b, size_t i) { return i + 1 < b.size() ? u16(b[i] | b[i + 1] << 8) : u16(0); }
u32 dwordAt(const Bytes& b, size_t i) { return u32(wordAt(b, i)) | u32(wordAt(b, i + 2)) << 16; }
void putWord(Bytes& b, u16 v) { b.push_back(u8(v)); b.push_back(u8(v >> 8)); }
void putDword(Bytes& b, u32 v) { putWord(b, u16(v)); putWord(b, u16(v >> 16)); }
void setWord(Bytes& b, size_t i, u16 v) { b[i] = u8(v); b[i + 1] = u8(v >> 8); }

ObjRef find(FarPtr p) {
    if (!p) return nullptr;
    for (auto& o : g_objs) if (o->p == p && !o->dead) return o;
    return nullptr;
}
DocRef findDoc(u32 h) {
    for (auto& d : g_docs) if (d->h == h) return d;
    return nullptr;
}
u32 guestCall(FarPtr proc, const api::Args& a) {
    api::CallOpts o;
    if (Task* t = sched::cur()) o.ax = t->hInst;
    return api::callFar(proc, a, o);
}
// Client's CallBack function. The object may be gone when it returns.
s16 notify(const ObjRef& o, u16 code) {
    if (!o->client || !mem::valid(o->client, 4)) return 0;
    FarPtr table = mem::rdFar(o->client);
    if (!table || !mem::valid(table, 4)) return 0;
    FarPtr proc = mem::rdFar(table);
    if (!proc || !mem::valid(proc)) return 0;
    return s16(guestCall(proc, api::Args().p(o->client).w(code).p(o->p)));
}

// ==== presentation data ===========================================================================
constexpr const char* kMetaName = "METAFILEPICT";
u16 deviceDpi() { return 96; }
s32 scaleDiv(s64 v, s64 num, s64 den) { return den ? s32((v * num + (v < 0 ? -den : den) / 2) / den) : 0; }

void freePicture(Picture& p) { if (p.h) freeClipData(p.fmt, p.h); p.h = 0; p.cx = p.cy = 0; }
struct DibInfo { s32 w = 0, h = 0; u16 bpp = 0; u32 bits = 0; s32 ppmX = 0, ppmY = 0; bool core = false; };
bool dibInfo(const u8* d, size_t n, DibInfo& i) {
    if (n < 12) return false;
    Bytes b(d, d + std::min<size_t>(n, 40));
    const u32 size = dwordAt(b, 0);
    u32 colors;
    if (size == 12) {
        i.core = true;
        i.w = wordAt(b, 4); i.h = wordAt(b, 6); i.bpp = wordAt(b, 10);
        colors = i.bpp <= 8 ? 1u << i.bpp : 0;
        i.bits = 12 + colors * 3;
    } else {
        if (size < 40 || n < 40 || size > n) return false;
        i.w = s32(dwordAt(b, 4)); i.h = s32(dwordAt(b, 8)); i.bpp = wordAt(b, 14);
        i.ppmX = s32(dwordAt(b, 24)); i.ppmY = s32(dwordAt(b, 28));
        colors = dwordAt(b, 32);
        if (!colors && i.bpp <= 8) colors = 1u << i.bpp;
        i.bits = size + std::min<u32>(colors, 256) * 4;
    }
    return i.w > 0 && i.h && i.h != INT32_MIN && i.bits <= n && (i.bpp == 1 || i.bpp == 4 || i.bpp == 8 || i.bpp == 24);
}
void dibExtent(const u8* d, size_t n, s32& cx, s32& cy) {
    DibInfo i;
    cx = cy = 0;
    if (!dibInfo(d, n, i)) return;
    const s64 dflt = scaleDiv(deviceDpi(), 10000, 254);
    cx = s32(s64(i.w) * 100000 / (i.ppmX > 0 ? i.ppmX : dflt));
    cy = s32(std::abs(s64(i.h)) * 100000 / (i.ppmY > 0 ? i.ppmY : dflt));
}
void measure(Picture& p) {
    p.cx = p.cy = 0;
    if (!p.h) return;
    if (isMetaFormat(p.fmt)) {
        const Bytes b = blockBytes(p.h);
        const s16 x = s16(wordAt(b, 2)), y = s16(wordAt(b, 4));
        s64 num = 1, den = 1;
        switch (wordAt(b, 0)) {
        case MM_TEXT: num = 2540; den = deviceDpi(); break;
        case MM_LOMETRIC: num = 10; break;
        case MM_LOENGLISH: num = 254; den = 10; break;
        case MM_HIENGLISH: num = 254; den = 100; break;
        case MM_TWIPS: num = 2540; den = 1440; break;
        default: break;                             // MM_HIMETRIC, and the unit used with MM_ANISOTROPIC
        }
        p.cx = std::abs(scaleDiv(x, num, den));
        p.cy = std::abs(scaleDiv(y, num, den));
    } else if (p.fmt == CF_BITMAP) {
        int w = 0, h = 0;
        gdi::bitmapSize(p.h, w, h);
        p.cx = scaleDiv(w, 2540, deviceDpi());
        p.cy = scaleDiv(h, 2540, deviceDpi());
    } else if (p.fmt == CF_DIB) {
        const Bytes b = blockBytes(p.h);
        dibExtent(b.data(), b.size(), p.cx, p.cy);
    }
}
void setPicture(Picture& p, u16 fmt, u16 h) {       // takes over h
    if (p.h && p.h != h) freeClipData(p.fmt, p.h);
    p.fmt = fmt;
    p.h = h;
    keepClipData(fmt, h);
    measure(p);
}
bool copyPicture(const Picture& from, Picture& to) {
    if (!from.h) { to.fmt = from.fmt; return true; }
    u16 h = dupClipData(from.fmt, from.h);
    if (!h) return false;
    setPicture(to, from.fmt, h);
    return true;
}
u16 newMetafilePict(u16 mm, s16 x, s16 y, u16 hmf) {
    Bytes b;
    putWord(b, mm); putWord(b, u16(x)); putWord(b, u16(y)); putWord(b, hmf);
    return newBlock(b);
}
u16 metafileFromBits(const u8* d, size_t n) {
    u16 bits = newTaskBlock(d, u32(n));
    if (!bits) return 0;
    u16 h = u16(call("GDI", 160, api::Args().w(bits)));                         // SetMetaFileBits takes the block
    if (!h) freeBlock(bits);
    return h;
}

// Pictures of Paintbrush objects are not stored: their native data is a .BMP file.
bool drawsNative(const Object& o) { return o.kind == Kind::Embedded && o.render != olerender_format && same(o.cls, "PBrush"); }
Bytes nativeDib(const Object& o) {
    const Bytes b = blockBytes(o.native);
    DibInfo i;
    if (b.size() < 14 + 12 || b[0] != 'B' || b[1] != 'M' || !dibInfo(b.data() + 14, b.size() - 14, i)) return {};
    Bytes d(b.begin() + 14, b.end());
    // The pixels need not follow the colour table directly in a file, but have to in a DIB.
    const u32 off = dwordAt(b, 10);
    if (off >= 14 + i.bits && off < b.size() && off != 14 + i.bits) d.erase(d.begin() + i.bits, d.begin() + (off - 14));
    return d;
}
u16 pictureFormat(const Object& o) { return drawsNative(o) ? u16(CF_METAFILEPICT) : o.pict.fmt; }
bool isPictureFormat(u16 f) { return f == CF_METAFILEPICT || f == CF_DIB || f == CF_BITMAP; }

// ---- drawing
struct DcState {                                    // SaveDC ... RestoreDC
    HDC16 dc;
    explicit DcState(HDC16 d) : dc(d) { gdi::saveDC(dc); }
    ~DcState() { gdi::restoreDC(dc); }
};
bool drawDib(HDC16 dc, const Bytes& d, const Rect& r) {
    DibInfo i;
    if (!dibInfo(d.data(), d.size(), i)) return false;
    u16 h = newTaskBlock(d.data(), u32(d.size()));
    if (!h) return false;
    FarPtr p = kernel::globalLock(h);
    const u16 old = u16(callGdi("SETSTRETCHBLTMODE", api::Args().w(dc).w(COLORONCOLOR)));
    // StretchDIBits(dc, dest rect, source rect, bits, info, usage, rop)
    const u16 lines = u16(callGdi("STRETCHDIBITS", api::Args().w(dc).w(u16(r.left)).w(u16(r.top)).w(u16(r.right - r.left)).w(u16(r.bottom - r.top))
        .w(0).w(0).w(u16(i.w)).w(u16(std::abs(i.h))).p(mem::hugeAdd(p, i.bits)).p(p).w(DIB_RGB_COLORS).d(SRCCOPY)));
    if (old) callGdi("SETSTRETCHBLTMODE", api::Args().w(dc).w(old));
    kernel::globalUnlock(h);
    freeBlock(h);
    return lines != 0;
}
bool drawBitmap(HDC16 dc, u16 bmp, const Rect& r) {
    int w = 0, h = 0;
    gdi::bitmapSize(bmp, w, h);
    if (!w || !h) return false;
    const HDC16 src = u16(callGdi("CREATECOMPATIBLEDC", api::Args().w(dc)));
    if (!src) return false;
    const u16 old = gdi::selectObject(src, bmp);
    const u16 ok = old ? u16(callGdi("STRETCHBLT", api::Args().w(dc).w(u16(r.left)).w(u16(r.top)).w(u16(r.right - r.left)).w(u16(r.bottom - r.top))
        .w(src).w(0).w(0).w(u16(w)).w(u16(h)).d(SRCCOPY))) : u16(0);
    if (old) gdi::selectObject(src, old);
    gdi::deleteDC(src);
    return ok != 0;
}
// A metafile played into another one cannot use the viewport, which belongs to whoever plays the outer one.
// Instead its window is enlarged so that the part it draws in falls on rectangle r of the outer window w.
Bytes nestMetafile(const Bytes& mf, u16 mm, s16 extX, s16 extY, const Rect& r, const Rect& w) {
    const s64 rw = r.right - r.left, rh = r.bottom - r.top, ww = w.right - w.left, wh = w.bottom - w.top;
    if (mf.size() < 18 || !rw || !rh) return {};
    s64 orgX = 0, orgY = 0, cx = std::max<s64>(std::abs(s64(extX)), 1), cy = std::max<s64>(std::abs(s64(extY)), 1);
    if (mm != MM_ANISOTROPIC && mm != MM_ISOTROPIC && mm != MM_TEXT) cy = -cy;    // y grows upwards in these modes
    // Set*Ext and Set*Org of the inner metafile are replaced by one window before the first drawing record.
    Bytes out(mf.begin(), mf.begin() + 18), body;
    for (size_t at = 18; at + 6 <= mf.size();) {
        const u32 words = dwordAt(mf, at);
        const u16 fn = wordAt(mf, at + 4);
        if (words < 3 || words > (mf.size() - at) / 2) break;
        if (fn == META_SETWINDOWORG && words >= 5) { orgY = s16(wordAt(mf, at + 6)); orgX = s16(wordAt(mf, at + 8)); }
        else if (fn == META_SETWINDOWEXT && words >= 5) { cy = s16(wordAt(mf, at + 6)); cx = s16(wordAt(mf, at + 8)); }
        const bool window = fn == META_SETWINDOWORG || fn == META_SETWINDOWEXT;
        if (window && cx && cy) {
            const s64 ox = orgX - (r.left - w.left) * cx / rw, oy = orgY - (r.top - w.top) * cy / rh, ex = ww * cx / rw, ey = wh * cy / rh;
            auto rec = [&](u16 f, s64 y, s64 x) {
                putDword(body, 5); putWord(body, f);
                putWord(body, u16(std::clamp<s64>(y, -32768, 32767))); putWord(body, u16(std::clamp<s64>(x, -32768, 32767)));
            };
            rec(META_SETWINDOWORG, oy, ox);
            rec(META_SETWINDOWEXT, ey, ex);
        } else if (fn != META_SETMAPMODE && fn != META_SETVIEWPORTORG && fn != META_SETVIEWPORTEXT && fn != META_OFFSETVIEWPORTORG &&
                   fn != META_SCALEVIEWPORTEXT && !window)
            body.insert(body.end(), mf.begin() + s64(at), mf.begin() + s64(at + words * 2));
        at += words * 2;
        if (!fn) break;
    }
    out.insert(out.end(), body.begin(), body.end());
    const u32 size = u32(out.size() / 2);
    setWord(out, 6, u16(size)); setWord(out, 8, u16(size >> 16));
    return out;
}
u16 drawMetafile(const ObjRef& o, HDC16 dc, u16 hPict, const Rect& r, const Rect* outer) {
    const Bytes mp = blockBytes(hPict);
    const u16 mm = wordAt(mp, 0), hmf = wordAt(mp, 6);
    const s16 x = s16(wordAt(mp, 2)), y = s16(wordAt(mp, 4));
    if (!hmf) return OLE_ERROR_METAFILE;
    // A long drawing may be given up: that is the client's decision.
    constexpr size_t kLongDrawing = 0x8000;
    const Bytes bits = metafileBits(hmf);
    if (bits.size() > kLongDrawing && !notify(o, OLE_QUERY_PAINT)) return OLE_ERROR_ABORT;
    if (o->dead) return OLE_ERROR_ABORT;
    DcState keep(dc);
    if (outer) {
        const Bytes nested = nestMetafile(bits, mm, x, y, r, *outer);
        const u16 h = nested.empty() ? u16(0) : metafileFromBits(nested.data(), nested.size());
        if (!h) return OLE_ERROR_METAFILE;
        const u16 ok = u16(call("GDI", 123, api::Args().w(dc).w(h)));            // PlayMetaFile
        call("GDI", 127, api::Args().w(h));                                      // DeleteMetaFile
        return ok ? OLE_OK : OLE_ERROR_DRAW;
    }
    api::Scratch pts(8u);
    mem::wrRect(pts, r);
    callGdi("LPTODP", api::Args().w(dc).p(pts).w(2));
    const Rect dev = mem::rdRect(pts);
    callGdi("SETMAPMODE", api::Args().w(dc).w(mm ? mm : u16(MM_ANISOTROPIC)));
    callGdi("SETWINDOWORG", api::Args().w(dc).w(0).w(0));
    callGdi("SETVIEWPORTORG", api::Args().w(dc).w(u16(dev.left)).w(u16(dev.top)));
    if (mm == MM_ANISOTROPIC || mm == MM_ISOTROPIC || !mm) {
        if (x > 0 && y > 0) callGdi("SETWINDOWEXT", api::Args().w(dc).w(u16(x)).w(u16(y)));
        callGdi("SETVIEWPORTEXT", api::Args().w(dc).w(u16(dev.right - dev.left)).w(u16(dev.bottom - dev.top)));
    }
    return u16(call("GDI", 123, api::Args().w(dc).w(hmf))) ? OLE_OK : OLE_ERROR_DRAW;
}
// The picture of a Paintbrush object as a metafile, for programs that ask for the data.
u16 nativeMetafilePict(const Object& o) {
    const Bytes d = nativeDib(o);
    DibInfo i;
    if (d.empty() || !dibInfo(d.data(), d.size(), i)) return 0;
    s32 cx, cy;
    dibExtent(d.data(), d.size(), cx, cy);
    const HDC16 dc = u16(call("GDI", 125, api::Args().p({})));                    // CreateMetaFile
    if (!dc) return 0;
    const s32 w = i.w, h = std::abs(i.h);
    callGdi("SETWINDOWORG", api::Args().w(dc).w(0).w(0));
    callGdi("SETWINDOWEXT", api::Args().w(dc).w(u16(w)).w(u16(h)));
    drawDib(dc, d, Rect(0, 0, w, h));
    const u16 hmf = u16(call("GDI", 126, api::Args().w(dc)));                     // CloseMetaFile
    return hmf ? newMetafilePict(MM_ANISOTROPIC, s16(std::min(cx, 32767)), s16(std::min(cy, 32767)), hmf) : 0;
}

// ==== streams =====================================================================================
class Stream {
public:
    explicit Stream(FarPtr p) : p_(p) { bad_ = !p || !mem::valid(p, 4) || !mem::valid(mem::rdFar(p), 8); }
    bool bad() const { return bad_; }
    bool get(void* d, u32 n) { return run(0, static_cast<u8*>(d), n); }
    bool put(const Bytes& b) { return run(4, const_cast<u8*>(b.data()), u32(b.size())); }
    bool dword(u32& v) {
        u8 b[4];
        if (!get(b, 4)) return false;
        v = u32(b[0]) | u32(b[1]) << 8 | u32(b[2]) << 16 | u32(b[3]) << 24;
        return true;
    }
    bool bytes(Bytes& b, u32 n) {                   // n comes from a file: do not allocate it blindly
        b.clear();
        while (b.size() < n && !bad_) {
            const size_t at = b.size(), part = std::min<size_t>(n - at, 0x40000);
            b.resize(at + part);
            if (!get(b.data() + at, u32(part))) return false;
        }
        return !bad_;
    }
    bool string(std::string& s) {
        u32 n = 0;
        Bytes b;
        if (!dword(n) || n > 0xFFFF || !bytes(b, n)) return false;
        s.assign(b.begin(), std::find(b.begin(), b.end(), 0));
        return true;
    }
private:
    bool run(u16 method, u8* d, u32 n) {
        constexpr u32 kPart = 0x8000;
        while (n && !bad_) {
            const u32 part = std::min(n, kPart);
            api::Scratch buf(part);
            if (method) std::memcpy(mem::ptr(buf, part), d, part);
            FarPtr proc = mem::rdFar(mem::rdFar(p_) + method);
            if (!proc || guestCall(proc, api::Args().p(p_).p(buf).d(part)) != part) { bad_ = true; break; }
            if (!method) std::memcpy(d, mem::ptr(buf, part), part);
            d += part;
            n -= part;
        }
        return !bad_;
    }
    FarPtr p_;
    bool bad_ = false;
};
void putString(Bytes& b, const std::string& s) {
    if (s.empty()) { putDword(b, 0); return; }
    putDword(b, u32(s.size() + 1));
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}
void putSized(std::vector<Bytes>& out, Bytes head, const Bytes& data) {
    putDword(head, u32(data.size()));
    out.push_back(std::move(head));
    if (!data.empty()) out.push_back(data);
}
// Presentation part of a stream, without the version and type words in front of it.
bool storePicture(std::vector<Bytes>& out, Bytes head, const Object& o) {
    const Picture& p = o.pict;
    Bytes data;
    if (isPictureFormat(p.fmt)) {
        if (p.fmt == CF_METAFILEPICT) {
            data = blockBytes(p.h);
            if (data.size() < 8) return false;
            data.resize(8);
            const Bytes bits = metafileBits(wordAt(data, 6));
            if (bits.empty()) return false;
            data.insert(data.end(), bits.begin(), bits.end());
        } else if (p.fmt == CF_DIB) data = blockBytes(p.h);
        else {
            api::Scratch bm(14u);
            if (u16(call("GDI", 82, api::Args().w(p.h).w(14).p(bm))) < 14) return false;          // GetObject
            const u8* b = mem::ptr(bm, 14);
            data.assign(b, b + 14);
            const u32 size = u32(wordAt(data, 6)) * wordAt(data, 4) * data[8];
            const u16 tmp = newBlock(nullptr, size);
            if (!tmp) return false;
            call("GDI", 74, api::Args().w(p.h).d(size).p(kernel::globalLock(tmp)));               // GetBitmapBits
            const Bytes bits = blockBytes(tmp);
            data.insert(data.end(), bits.begin(), bits.begin() + std::min<s64>(size, s64(bits.size())));
            freeBlock(tmp);
        }
        putString(head, p.fmt == CF_METAFILEPICT ? kMetaName : p.fmt == CF_DIB ? "DIB" : "BITMAP");
        putDword(head, u32(p.cx));
        putDword(head, u32(-p.cy));
    } else {
        putString(head, o.cls);
        if (p.fmt >= 0xC000) { putDword(head, 0); putString(head, clipFormatName(p.fmt)); }
        else putDword(head, p.fmt);
        data = blockBytes(p.h);
    }
    putSized(out, std::move(head), data);
    return true;
}
u16 loadPicture(Stream& s, const std::string& name, Picture& p) {
    u32 w, h, size;
    Bytes d;
    const u16 fmt = same(name, kMetaName) ? CF_METAFILEPICT : same(name, "DIB") ? CF_DIB : same(name, "BITMAP") ? CF_BITMAP : 0;
    if (!fmt) {
        u32 id;
        std::string fn;
        if (!s.dword(id) || (!id && !s.string(fn)) || !s.dword(size) || !s.bytes(d, size)) return OLE_ERROR_STREAM;
        const u16 f = id ? u16(id) : fn.empty() ? u16(0) : clipFormat(fn.c_str());
        if (!f || isHandleFormat(f)) return OLE_ERROR_FORMAT;
        setPicture(p, f, newBlock(d));
        return p.h ? OLE_OK : OLE_ERROR_MEMORY;
    }
    if (!s.dword(w) || !s.dword(h) || !s.dword(size) || !s.bytes(d, size)) return OLE_ERROR_STREAM;
    u16 res = 0;
    if (fmt == CF_DIB) {
        DibInfo i;
        if (dibInfo(d.data(), d.size(), i)) res = newBlock(d);
    } else if (fmt == CF_METAFILEPICT) {
        if (d.size() < 8 + 18) return OLE_ERROR_METAFILE;
        const u16 hmf = metafileFromBits(d.data() + 8, d.size() - 8);
        if (!hmf) return OLE_ERROR_METAFILE;
        res = newMetafilePict(wordAt(d, 0), s16(wordAt(d, 2)), s16(wordAt(d, 4)), hmf);
    } else if (d.size() > 14) {
        const u16 bw = wordAt(d, 2), bh = wordAt(d, 4);
        res = u16(call("GDI", 48, api::Args().w(bw).w(bh).w(d[8]).w(d[9]).p({})));                // CreateBitmap
        if (res) {
            const u16 tmp = newBlock(d.data() + 14, u32(d.size() - 14));
            call("GDI", 106, api::Args().w(res).d(u32(d.size() - 14)).p(kernel::globalLock(tmp)));    // SetBitmapBits
            freeBlock(tmp);
        }
    }
    if (!res) return OLE_ERROR_MEMORY;
    setPicture(p, fmt, res);
    return OLE_OK;
}
// The whole object as it goes to a stream, in the pieces in which it is written.
u16 serialize(const Object& o, std::vector<Bytes>& out) {
    Bytes head;
    putDword(head, kStreamVersion);
    if (o.kind == Kind::Static) {
        if (!o.pict.h) return OLE_ERROR_BLANK;
        putDword(head, OT_STATIC);
        return storePicture(out, std::move(head), o) ? OLE_OK : OLE_ERROR_MEMORY;
    }
    putDword(head, u32(o.kind));
    putString(head, o.cls);
    if (o.kind == Kind::Embedded) {
        if (!o.native) return OLE_ERROR_BLANK;
        putDword(head, 0);                          // the document's name is invented anew each time
        putString(head, o.item);
        putSized(out, std::move(head), blockBytes(o.native));
    } else {
        putString(head, o.topic);
        putString(head, o.item);
        putDword(head, 0);                          // network name
        putDword(head, 0);                          // network type and driver version
        putDword(head, o.update);
        out.push_back(std::move(head));
    }
    Bytes pres;
    putDword(pres, kStreamVersion);
    const bool has = o.pict.h && !drawsNative(o);
    putDword(pres, has ? 5 : 0);
    if (!has) { out.push_back(std::move(pres)); return OLE_OK; }
    return storePicture(out, std::move(pres), o) ? OLE_OK : OLE_ERROR_MEMORY;
}

// ==== registration of classes =====================================================================
std::string editingKey(const std::string& cls) { return cls + "\\protocol\\StdFileEditing"; }
// A class that registers its verbs, in which case there is always number 0, understands StdDoVerbItem.
bool hasVerbs(const std::string& cls) { return regExists(editingKey(cls) + "\\verb\\0"); }
bool knownClass(const std::string& cls) { return !cls.empty() && regExists(editingKey(cls) + "\\server"); }
std::string classOfFile(const std::string& file) {
    const size_t dot = file.rfind('.');
    return dot == std::string::npos || file.find_first_of("\\/:", dot) != std::string::npos ? std::string() : regQuery(file.substr(dot));
}

// ==== conversations ===============================================================================
void run(const ObjRef& o);
void reply(const ObjRef& o, bool ok, bool busy = false);

void forgetLink(const LinkRef& l) {                 // no more messages for this side
    g_links.erase(l->me);
    if (ObjRef o = l->obj.lock()) {
        if (o->docLink == l) o->docLink = nullptr;
        if (o->srvLink == l) o->srvLink = nullptr;
    }
    if (user::wnd(l->me)) user::destroyWindow(l->me);
}
void hangUp(const LinkRef& l) {
    if (l->closing) return;
    l->closing = true;
    if (!postDde(l->peer, l->me, WM_DDE_TERMINATE, 0, 0)) forgetLink(l);
}
// Lets a conversation end by itself; the object is free for a new one at once.
void leave(LinkRef& l) {
    LinkRef x = std::exchange(l, nullptr);
    if (!x) return;
    x->obj.reset();
    hangUp(x);
}
LinkRef connect(const std::string& app, const std::string& topic) {
    if (app.empty() || topic.empty() || topic.size() > 255) return nullptr;
    user::CreateParams p;
    p.className = kLinkClass;
    p.style = WS_POPUP;
    auto l = std::make_shared<Link>();
    l->me = user::createWindow(p);
    if (!l->me) return nullptr;
    l->connecting = true;
    l->task = sched::cur();
    g_links[l->me] = l;
    const ATOM16 a = sendAtom(app), t = sendAtom(topic);
    user::sendMsg(HWND_BROADCAST, WM_DDE_INITIATE, l->me, make32(a, t));
    dropAtom(a);
    dropAtom(t);
    l->connecting = false;
    if (l->peer && user::wnd(l->peer)) {
        user::setTimer(l->me, kTimer, kTimerMs, {});
        return l;
    }
    forgetLink(l);
    return nullptr;
}
LinkRef connectSystem(const std::string& cls) {
    LinkRef l = connect(cls, "OLEsystem");
    return l ? l : connect(cls, "System");
}
void attach(const ObjRef& o, const LinkRef& l, bool isDoc) {
    l->obj = o;
    l->isDoc = isDoc;
    (isDoc ? o->docLink : o->srvLink) = l;
}
// Starts the server program and waits until ready() says that it can be reached.
u16 launch(const std::string& cls, const std::string& file, bool show, const std::function<bool()>& ready) {
    const std::string exe = regQuery(editingKey(cls) + "\\server");
    if (exe.empty()) return OLE_ERROR_CLASS;
    // The blank at the end belongs there: some servers look for the word together with it.
    const std::string line = exe + " -Embedding " + file;
    LOG("ole", "launch '%s' show %d", line.c_str(), show);
    api::Scratch s{std::string_view(line)};
    if (u16(call("KERNEL", 166, api::Args().p(s).w(show ? SW_SHOWNORMAL : SW_HIDE))) < 32) return OLE_ERROR_LAUNCH;   // WinExec
    // Normally the program has registered itself by now. Some do so only after their first messages.
    const auto end = Clock::now() + milliseconds(5000);
    while (!ready()) {
        if (Clock::now() >= end) return OLE_ERROR_COMM;
        sched::wait(Clock::now() + milliseconds(30));
        user::Msg m;
        user::peekMsg(m, 0, WM_NULL, WM_NULL, false);            // lets others reach our windows meanwhile
    }
    return OLE_OK;
}
// Conversation with the server program, which is started when necessary.
u16 needServer(const ObjRef& o, bool show) {
    if (o->srvLink) return OLE_OK;
    if (!knownClass(o->cls)) return OLE_ERROR_CLASS;
    LinkRef l = connectSystem(o->cls);
    if (!l) {
        if (u16 e = launch(o->cls, {}, show, [&] { return (l = connectSystem(o->cls)) != nullptr; })) return e;
        o->launched = true;
    }
    attach(o, l, false);
    return OLE_OK;
}
bool connectDocument(const ObjRef& o, const std::string& topic) {
    if (LinkRef l = connect(o->cls, topic)) { attach(o, l, true); return true; }
    return false;
}

// ==== operations ==================================================================================
std::string quoted(const std::string& s) {
    std::string r = "\"";
    for (char c : s) { r += c; if (c == '"') r += '"'; }
    return r + "\"";
}
Step execStep(bool onDoc, std::string cmd, u16 err, bool fatal = false) { return {.kind = Step::Exec, .onDoc = onDoc, .text = std::move(cmd), .err = err, .fatal = fatal}; }
Step itemStep(Step::Kind k, std::string item, u16 fmt, u16 err, bool fatal = false) { return {.kind = k, .text = std::move(item), .fmt = fmt, .err = err, .fatal = fatal}; }
Step pokeStep(std::string item, u16 fmt, Bytes data, u16 err, bool fatal = false) {
    return {.kind = Step::Poke, .text = std::move(item), .fmt = fmt, .data = std::move(data), .err = err, .fatal = fatal};
}
Step hangUpStep(bool onDoc) { return {.kind = Step::HangUp, .onDoc = onDoc}; }
Step callStep(std::function<u16(const ObjRef&)> fn, u16 err, bool fatal = false) { return {.kind = Step::Call, .err = err, .fatal = fatal, .fn = std::move(fn)}; }

// Steps that end the connection. A server that was started for hidden work is told to exit.
std::deque<Step> closingSteps(const Object& o, bool exitServer) {
    std::deque<Step> s;
    if (o.kind == Kind::Embedded && !o.launched) exitServer = false;
    if (o.docLink || o.op) {
        if (o.kind == Kind::Embedded) {
            s.push_back(execStep(true, "[StdCloseDocument]", OLE_OK));
            s.push_back({.kind = Step::AwaitClose});
        } else s.push_back(hangUpStep(true));
    }
    if (exitServer && o.launched) s.push_back(execStep(false, "[StdExit]", OLE_OK));
    s.push_back(hangUpStep(false));
    return s;
}
void append(Op& op, std::deque<Step> s) { std::move(s.begin(), s.end(), std::back_inserter(op.steps)); }

void destroy(const ObjRef& o) {
    if (std::exchange(o->dead, true)) return;
    o->op = nullptr;
    leave(o->docLink);
    leave(o->srvLink);
    freePicture(o->pict);
    freeBlock(o->native);
    freeBlock(o->linkBlock);
    if (o->extra) freeClipData(o->extraFmt, o->extra);
    if (DocRef d = o->doc.lock()) std::erase(d->objs, o);
    std::erase(g_objs, o);
    kernel::globalFree(o->mem);
}
void finish(const ObjRef& o) {
    OpRef op = std::exchange(o->op, nullptr);
    if (!o->docLink && !o->srvLink) o->launched = false;
    if (op->changed) notify(o, OLE_CHANGED);
    if (o->dead) return;
    if (!op->waited) {                              // the caller is still there to get the result
        if (op->destroy) destroy(o);
        return;
    }
    o->lastMethod = op->method;
    o->lastErr = op->err;
    LOG("ole", "%s: operation %d ends with %d", o->name.c_str(), op->method, op->err);
    notify(o, OLE_RELEASE);
    if (o->dead) return;
    if (!o->op) { o->lastMethod = OLE_NONE; o->lastErr = OLE_OK; }
    if (op->destroy) destroy(o);
}
void stepFailed(const ObjRef& o, u16 why) {
    Op& op = *o->op;
    if (op.cur.err == OLE_OK) return;
    if (!op.err) op.err = why == OLE_ERROR_CLASS || why == OLE_ERROR_LAUNCH ? why : op.cur.err;
    if (!op.cur.fatal) return;
    op.steps.clear();
    append(op, closingSteps(*o, true));
}
// Presentation format of the data exchange with the server, 0 for none.
u16 wireFormat(const Object& o) {
    if (o.render == olerender_none || drawsNative(o) || o.pict.fmt == cf().native || o.pict.fmt == cf().ownerLink) return 0;
    return o.pict.fmt;
}
bool postItem(const LinkRef& l, u16 msg, u16 lo, const std::string& item) {
    const ATOM16 a = sendAtom(item);
    if (postDde(l->peer, l->me, msg, lo, a)) return true;
    dropAtom(a);
    return false;
}
enum class Did { Done, Wait, Failed };
Did perform(const ObjRef& o, u16& why) {
    OpRef op = o->op;
    Step& s = op->cur;
    LinkRef l = s.onDoc ? o->docLink : o->srvLink;
    why = OLE_ERROR_COMM;
    if (s.kind == Step::Call) { why = s.fn(o); return why == OLE_OK ? Did::Done : Did::Failed; }
    if (!l) return s.kind == Step::HangUp || s.kind == Step::AwaitClose ? Did::Done : Did::Failed;
    const u16 fmt = s.fmt == kPict ? wireFormat(*o) : s.fmt;
    if (s.fmt == kPict && !fmt) return Did::Done;
    if (l->closing && s.kind != Step::HangUp && s.kind != Step::AwaitClose) return Did::Failed;
    bool ok = true;
    switch (s.kind) {
    case Step::Exec:
        op->block = newBlock(s.text.c_str(), u32(s.text.size() + 1));
        ok = op->block && postDde(l->peer, l->me, WM_DDE_EXECUTE, 0, op->block);
        break;
    case Step::Poke:
        op->block = newDataBlock(0, fmt, s.data.data(), u32(s.data.size()));
        ok = op->block && postItem(l, WM_DDE_POKE, op->block, s.text);
        break;
    case Step::Advise:
        op->block = newDataBlock(kDataAckReq, fmt, nullptr, 0);
        ok = op->block && postItem(l, WM_DDE_ADVISE, op->block, s.text);
        break;
    case Step::Unadvise: ok = postItem(l, WM_DDE_UNADVISE, fmt, s.text); break;
    case Step::Request: ok = postItem(l, WM_DDE_REQUEST, fmt, s.text); break;
    case Step::HangUp:
        hangUp(l);
        if (!g_links.contains(l->me)) return Did::Done;
        break;
    case Step::AwaitClose: case Step::Call: break;
    }
    if (ok) return Did::Wait;
    if (op->block) freeBlock(std::exchange(op->block, u16(0)));
    return Did::Failed;
}
// Carries out steps until one has to wait for the server.
void run(const ObjRef& o) {
    while (!o->dead && o->op && !o->op->waiting) {
        OpRef op = o->op;
        if (op->steps.empty()) { finish(o); return; }
        op->cur = std::move(op->steps.front());
        op->steps.pop_front();
        op->tries = 0;
        op->waiting = true;                         // messages may arrive while the step is being taken
        op->since = Clock::now();
        u16 why = OLE_OK;
        const Did d = perform(o, why);
        if (o->dead || o->op != op) return;
        if (d == Did::Wait) { op->waited = true; return; }
        op->waiting = false;
        if (d == Did::Failed) stepFailed(o, why);
    }
}
u16 start(const ObjRef& o, const OpRef& op) {
    o->op = op;
    run(o);
    return op->waited ? u16(OLE_WAIT_FOR_RELEASE) : op->err;
}
// The current step was answered.
void reply(const ObjRef& o, bool ok, bool busy) {
    OpRef op = o->op;
    if (!op || !op->waiting) return;
    if (!ok && busy && op->cur.kind != Step::HangUp) {
        // The server has no time now. The client decides how long to go on asking.
        if (notify(o, OLE_QUERY_RETRY) && !o->dead && o->op == op) {
            if (op->block) freeBlock(std::exchange(op->block, u16(0)));
            op->resend = true;                      // by the timer of the conversation
            op->since = Clock::now();
            return;
        }
        if (o->dead || o->op != op) return;
    }
    // A server takes over the options of an ADVISE that it accepts. Everything else stays ours.
    if (op->block) {
        const u16 b = std::exchange(op->block, u16(0));
        if (!(ok && op->cur.kind == Step::Advise)) freeBlock(b);
    }
    op->waiting = false;
    if (!ok && op->cur.fmt == kPict && op->cur.kind != Step::Unadvise && o->render == olerender_draw && op->tries < 2 && !o->pict.h) {
        // Not every server can make a metafile. As long as there is no picture any other kind will do.
        static constexpr u16 kNext[] = {CF_DIB, CF_BITMAP};
        const u16 tries = op->tries;
        o->pict.fmt = kNext[tries];
        op->tries = u16(tries + 1);
        op->waiting = true;
        op->since = Clock::now();
        u16 why = OLE_OK;
        if (perform(o, why) == Did::Wait) return;
        op->waiting = false;
    }
    if (!ok && op->tries) o->pict.fmt = CF_METAFILEPICT;       // none of them: start over the next time
    if (!ok) stepFailed(o, OLE_ERROR_COMM);
    run(o);
}

// ---- data from the server
void storeData(const ObjRef& o, u16 fmt, const Bytes& d, bool takeHandle) {
    if (isHandleFormat(fmt)) {
        // A DIB normally comes as a handle, but some programs put it into the message like other data.
        DibInfo i;
        u16 h;
        if (fmt == CF_DIB && dibInfo(d.data(), d.size(), i)) h = newBlock(d);
        else h = takeHandle ? wordAt(d, 0) : dupClipData(fmt, wordAt(d, 0));
        if (!h) return;
        if (fmt == o->pict.fmt) setPicture(o->pict, fmt, h);
        else {
            if (o->extra) freeClipData(o->extraFmt, o->extra);
            o->extraFmt = fmt;
            o->extra = h;
            keepClipData(fmt, h);
        }
        return;
    }
    u16 h = newBlock(d);
    if (!h) return;
    if (fmt == cf().native && o->kind == Kind::Embedded) {
        freeBlock(o->native);
        o->native = h;
    } else if (fmt == o->pict.fmt) setPicture(o->pict, fmt, h);
    else {
        if (o->extra) freeClipData(o->extraFmt, o->extra);
        o->extraFmt = fmt;
        o->extra = h;
    }
}
void onData(const LinkRef& l, u16 hData, ATOM16 aItem) {
    const std::string text = atomName(aItem);
    const Bytes b = blockBytes(hData);
    const u16 flags = wordAt(b, 0), fmt = wordAt(b, 2);
    if (flags & kDataAckReq) postItem(l, WM_DDE_ACK, kAckPos, text);
    dropAtom(aItem);
    ObjRef o = l->obj.lock();
    if (!o || o->dead || b.size() < 4) {
        if (flags & kDataRelease) freeDataBlock(hData);
        return;
    }
    const Bytes d(b.begin() + 4, b.end());
    const bool rename = same(text, kRenameItem);
    if (!rename) storeData(o, fmt, d, flags & kDataRelease);
    if (flags & kDataRelease) freeBlock(hData);
    const bool pictured = fmt == o->pict.fmt || (fmt == cf().native && o->kind == Kind::Embedded);
    if (OpRef op = o->op; flags & kDataRequested && op && op->waiting && op->cur.kind == Step::Request && same(op->cur.text, text)) {
        if (pictured) op->changed = true;
        reply(o, true);
        return;
    }
    if (rename) {
        const std::string name(d.begin(), std::find(d.begin(), d.end(), 0));
        if (!name.empty() && o->kind == Kind::Link) { o->topic = name; notify(o, OLE_RENAMED); }
        return;
    }
    const size_t slash = text.rfind('/');
    const std::string when = slash == std::string::npos ? std::string() : text.substr(slash + 1);
    if (same(when, "Save")) {
        // Native data and picture come in two messages, but the client is told once.
        if (fmt == cf().native && wireFormat(*o)) {
            if (!std::exchange(o->savePending, true)) user::postMsg(l->me, UM_SAVED, 0, 0);
        } else { o->savePending = false; notify(o, OLE_SAVED); }
    } else if (same(when, "Close")) {
        if (fmt != cf().native || !wireFormat(*o)) notify(o, OLE_CHANGED);
    } else notify(o, OLE_CHANGED);
}
// The partner said goodbye, or its program is gone.
void onHangUp(const LinkRef& l) {
    ObjRef o = l->obj.lock();
    const bool ours = l->closing, isDoc = l->isDoc;
    if (!ours && user::wnd(l->peer)) postDde(l->peer, l->me, WM_DDE_TERMINATE, 0, 0);
    if (l->lock) l->lock = 0;
    forgetLink(l);
    if (!o || o->dead) return;
    if (OpRef op = o->op) {
        if (op->waiting && op->cur.kind != Step::Call && op->cur.onDoc == isDoc) reply(o, op->cur.kind == Step::HangUp || op->cur.kind == Step::AwaitClose);
        if (o->dead || o->op || ours || op->method == OLE_CLOSE || op->destroy) return;
    }
    if (!ours && isDoc) {
        leave(o->srvLink);
        o->launched = false;
        if (o->kind == Kind::Embedded) notify(o, OLE_CLOSED);
    }
}
void onAck(const LinkRef& l, u16 flags, u16 hi) {
    ObjRef o = l->obj.lock();
    OpRef op = o ? o->op : nullptr;
    const bool pending = op && op->waiting && (op->cur.onDoc ? o->docLink : o->srvLink) == l;
    if (pending && op->cur.kind == Step::Exec) {
        if (hi == op->block) reply(o, flags & kAckPos, flags & kAckBusy);
        return;
    }
    const std::string item = atomName(hi);
    dropAtom(hi);
    if (!pending || op->resend || op->cur.kind == Step::HangUp || op->cur.kind == Step::AwaitClose || op->cur.kind == Step::Call || !same(item, op->cur.text)) return;
    if (op->cur.kind == Step::Request && flags & kAckPos) return;              // the data is still to come
    reply(o, flags & kAckPos, flags & kAckBusy);
}
void onTimer(const LinkRef& l) {
    if (!user::wnd(l->peer)) { l->closing ? forgetLink(l) : void(0); if (g_links.contains(l->me)) onHangUp(l); return; }
    ObjRef o = l->obj.lock();
    OpRef op = o ? o->op : nullptr;
    if (!op || !op->waiting || (op->cur.onDoc ? o->docLink : o->srvLink) != l) return;
    const auto age = Clock::now() - op->since;
    if (op->resend && age > milliseconds(900)) {
        op->resend = op->waiting = false;
        op->steps.push_front(op->cur);
        run(o);
    } else if (op->cur.kind == Step::AwaitClose && age > milliseconds(3000)) hangUp(l);   // it accepted StdCloseDocument
}
u32 linkProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    const auto it = g_links.find(h);
    LinkRef l = it == g_links.end() ? nullptr : it->second;
    if (msg >= WM_DDE_FIRST && msg <= WM_DDE_LAST) {
        const u16 lo = lo16(lp), hi = hi16(lp);
        if (l && l->connecting && msg == WM_DDE_ACK) {
            dropAtom(lo);
            dropAtom(hi);
            if (!l->peer) l->peer = wp;
            else if (l->peer != wp) postDde(wp, h, WM_DDE_TERMINATE, 0, 0);     // one server is enough
            return 0;
        }
        if (!l || wp != l->peer) {
            if (msg == WM_DDE_DATA) { if (lo && wordAt(blockBytes(lo), 0) & kDataRelease) freeDataBlock(lo); dropAtom(hi); }
            return 0;
        }
        if (msg == WM_DDE_TERMINATE) onHangUp(l);
        else if (msg == WM_DDE_ACK) onAck(l, lo, hi);
        else if (msg == WM_DDE_DATA) { if (lo) onData(l, lo, hi); else dropAtom(hi); }
        return 0;
    }
    if (l && msg == WM_TIMER && wp == kTimer) { onTimer(l); return 0; }
    if (l && msg == UM_SAVED) {
        if (ObjRef o = l->obj.lock(); o && std::exchange(o->savePending, false)) notify(o, OLE_SAVED);
        return 0;
    }
    return user::defWindowProc(h, msg, wp, lp);
}

// ---- typical sequences
void addEnvironment(Op& op, const Object& o) {
    if (o.hostNames) {
        Bytes b;
        putWord(b, 0);
        putWord(b, u16(o.hostNames->first.size() + 1));
        for (const std::string* s : {&o.hostNames->first, &o.hostNames->second}) { b.insert(b.end(), s->begin(), s->end()); b.push_back(0); }
        op.steps.push_back(pokeStep("StdHostNames", cf().binary, std::move(b), OLE_OK));
    }
    if (!o.targetDevice.empty()) op.steps.push_back(pokeStep("StdTargetDevice", cf().binary, o.targetDevice, OLE_OK));
    if (o.bounds) {
        Bytes b;
        for (int i = 0; i < 2; i++) { putWord(b, u16(o.bounds->first)); putWord(b, u16(o.bounds->second)); }
        op.steps.push_back(pokeStep("StdDocDimensions", cf().binary, std::move(b), OLE_OK));
    }
    if (!o.colors.empty()) op.steps.push_back(pokeStep("StdColorScheme", cf().binary, o.colors, OLE_OK));
}
// Creates or opens the document of an embedded object with a command to the server.
void addOpenEmbedded(Op& op, const Object& o, std::string cmd, u16 err, bool haveData) {
    op.steps.push_back(execStep(false, std::move(cmd), err, true));
    op.steps.push_back(callStep([](const ObjRef& x) { return connectDocument(x, x->topic) ? u16(OLE_OK) : u16(OLE_ERROR_COMM); }, OLE_ERROR_COMM, true));
    if (haveData && o.native) op.steps.push_back(pokeStep(o.item, cf().native, blockBytes(o.native), OLE_ERROR_POKE_NATIVE, true));
    addEnvironment(op, o);
}
void addAdviseEmbedded(Op& op, const Object& o) {
    for (const char* when : {"/Save", "/Close"}) {
        op.steps.push_back(itemStep(Step::Advise, o.item + when, cf().native, OLE_ERROR_ADVISE_NATIVE, true));
        op.steps.push_back(itemStep(Step::Advise, o.item + when, kPict, OLE_ERROR_ADVISE_PICT, true));
    }
}
void addAdviseLink(Op& op, const Object& o) {
    if (o.update != oleupdate_oncall)
        op.steps.push_back(itemStep(Step::Advise, o.item + (o.update == oleupdate_onsave ? "/Save" : ""), kPict, OLE_ERROR_ADVISE_PICT, true));
    op.steps.push_back(itemStep(Step::Advise, kRenameItem, cf().binary, OLE_OK));
}
std::string editCommand(const Object& o) { return "[StdEditDocument(" + quoted(o.topic) + ")]"; }
// Reaches the document "file" of a link, or for creating an object from a file. Adds a step that opens it when
// the server is running but does not have it.
u16 reachFile(const ObjRef& o, Op& op, const std::string& file, bool show) {
    if (o->docLink || connectDocument(o, file)) return OLE_OK;
    if (!knownClass(o->cls)) return OLE_ERROR_CLASS;
    if (LinkRef l = connectSystem(o->cls)) attach(o, l, false);
    else {
        bool opened = false;
        const u16 e = launch(o->cls, file, show, [&] {
            if ((opened = connectDocument(o, file))) return true;
            LinkRef s = connectSystem(o->cls);
            if (s) attach(o, s, false);
            return s != nullptr;
        });
        if (e) return e;
        o->launched = true;
        if (opened) return OLE_OK;
    }
    op.steps.push_back(execStep(false, "[StdOpenDocument(" + quoted(file) + ")]", OLE_ERROR_OPEN, true));
    op.steps.push_back(callStep([file](const ObjRef& x) { return connectDocument(x, file) ? u16(OLE_OK) : u16(OLE_ERROR_COMM); }, OLE_ERROR_OPEN, true));
    return OLE_OK;
}
void addShow(Op& op, const Object& o, bool focus) {
    op.steps.push_back(execStep(true, "[StdShowItem(" + quoted(o.item) + (focus ? ")]" : ",TRUE)]"), OLE_ERROR_SHOW));
}
OpRef newOp(u16 method) { auto op = std::make_shared<Op>(); op->method = method; return op; }

bool isOpen(const Object& o) {
    const LinkRef& l = o.docLink;
    return l && !l->closing && user::wnd(l->peer);
}
// A server that ended without a word is noticed here at the latest.
void refresh(const ObjRef& o) {
    if (o->op) return;
    if (o->docLink && !user::wnd(o->docLink->peer)) { LinkRef l = o->docLink; onHangUp(l); }
}

// ==== creating objects ============================================================================
std::string baseName(const std::string& path) {
    const size_t i = path.find_last_of("\\/:");
    return i == std::string::npos ? path : path.substr(i + 1);
}
// Name of the document in which a server edits an embedded object. It has to be unique in the system.
void nameDocument(Object& o) {
    char n[16];
    std::snprintf(n, sizeof n, "#%03u", ++g_docCounter);
    DocRef d = o.doc.lock();
    std::string s = d ? d->cls + "%" + baseName(d->name) + "%" + o.name : o.name;
    if (s.size() > 240) s.resize(240);              // it becomes an atom
    o.topic = s + n;
}
FarPtr methodTable();

struct NewArgs { FarPtr client; u32 doc; FarPtr name, out; };
u16 makeObject(const NewArgs& a, Kind kind, ObjRef& o) {
    if (!mem::valid(a.out, 4, true) || !a.client || !mem::valid(a.client, 4)) return OLE_ERROR_ADDRESS;
    mem::wr32(a.out, 0);
    DocRef d = findDoc(a.doc);
    if (!d) return OLE_ERROR_HANDLE;
    auto name = argString(a.name);
    if (!name || name->empty()) return OLE_ERROR_NAME;
    auto x = std::make_shared<Object>();
    x->mem = newBlock(nullptr, 16);
    x->p = x->mem ? kernel::globalLock(x->mem) : FarPtr();
    if (!x->p || !methodTable()) { freeBlock(x->mem); return OLE_ERROR_MEMORY; }
    mem::wrFar(x->p, methodTable());
    x->kind = kind;
    x->name = *name;
    x->client = a.client;
    x->doc = d;
    g_objs.push_back(x);
    d->objs.push_back(x);
    o = x;
    return OLE_OK;
}
// Hands a new object to the caller, or throws it away when it could not even be started.
u16 deliverObject(const NewArgs& a, const ObjRef& o, u16 r) {
    if (r != OLE_OK && r != OLE_WAIT_FOR_RELEASE) { destroy(o); return r; }
    if (o->dead) return OLE_ERROR_OBJECT;
    mem::wrFar(a.out, o->p);
    return r;
}
u16 setRender(Object& o, u16 render, u16 fmt) {
    if (render > olerender_format) return OLE_ERROR_OPTION;
    if (render == olerender_format && !fmt) return OLE_ERROR_FORMAT;
    o.render = render;
    o.pict.fmt = render == olerender_draw ? u16(CF_METAFILEPICT) : render == olerender_format ? fmt : u16(0);
    return OLE_OK;
}
// Checks shared by the functions that create an object with a server's help.
u16 beginNew(FarPtr protocol, const NewArgs& a, Kind kind, const std::string& cls, u16 render, u16 fmt, ObjRef& o) {
    auto proto = argString(protocol);
    if (!proto) return OLE_ERROR_ADDRESS;
    if (!same(*proto, kEditing)) return OLE_ERROR_PROTOCOL;
    if (!knownClass(cls)) return OLE_ERROR_CLASS;
    if (u16 e = makeObject(a, kind, o)) return e;
    o->cls = cls;
    if (u16 e = setRender(*o, render, fmt)) { destroy(o); return e; }
    if (kind == Kind::Embedded) nameDocument(*o);
    return OLE_OK;
}
u16 createEmbedded(FarPtr protocol, const NewArgs& a, const std::string& cls, const std::string* tmpl, u16 render, u16 fmt, bool show, bool activate, u16 method) {
    ObjRef o;
    if (u16 e = beginNew(protocol, a, Kind::Embedded, cls, render, fmt, o)) return e;
    if (!activate) return deliverObject(a, o, OLE_OK);
    if (u16 e = needServer(o, true)) return deliverObject(a, o, e);     // started visibly even for hidden work
    OpRef op = newOp(method);
    if (tmpl) addOpenEmbedded(*op, *o, "[StdNewFromTemplate(" + quoted(cls) + "," + quoted(o->topic) + "," + quoted(*tmpl) + ")]", OLE_ERROR_TEMPLATE, false);
    else addOpenEmbedded(*op, *o, "[StdNewDocument(" + quoted(cls) + "," + quoted(o->topic) + ")]", OLE_ERROR_NEW, false);
    addAdviseEmbedded(*op, *o);
    if (show) addShow(*op, *o, true);
    return deliverObject(a, o, start(o, op));
}
u16 defCreate(FarPtr proto, FarPtr client, FarPtr cls, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt) {
    auto c = argString(cls);
    return c ? createEmbedded(proto, {client, doc, name, out}, *c, nullptr, render, fmt, true, true, OLE_CREATE) : u16(OLE_ERROR_ADDRESS);
}
u16 defCreateInvisible(FarPtr proto, FarPtr client, FarPtr cls, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt, u16 activate) {
    auto c = argString(cls);
    return c ? createEmbedded(proto, {client, doc, name, out}, *c, nullptr, render, fmt, false, activate, OLE_CREATEINVISIBLE) : u16(OLE_ERROR_ADDRESS);
}
u16 defCreateFromTemplate(FarPtr proto, FarPtr client, FarPtr tmpl, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt) {
    auto t = argString(tmpl);
    return t ? createEmbedded(proto, {client, doc, name, out}, classOfFile(*t), &*t, render, fmt, true, true, OLE_CREATEFROMTEMPLATE) : u16(OLE_ERROR_ADDRESS);
}
void addFetch(Op& op, const Object& o, const std::string& item) {
    if (o.kind == Kind::Embedded) op.steps.push_back(itemStep(Step::Request, item, cf().native, OLE_ERROR_REQUEST_NATIVE, true));
    op.steps.push_back(itemStep(Step::Request, item, kPict, OLE_ERROR_REQUEST_PICT, true));
}
// Ends a visit to somebody else's file: just hangs up, the document stays as it is.
void addLeaveFile(Op& op) {
    op.steps.push_back(hangUpStep(true));
    op.steps.push_back(callStep([](const ObjRef& x) {
        if (x->launched && x->srvLink) x->op->steps.push_front(execStep(false, "[StdExit]", OLE_OK));
        return u16(OLE_OK);
    }, OLE_OK));
    op.steps.push_back(hangUpStep(false));
}
u16 defCreateFromFile(FarPtr proto, FarPtr client, FarPtr cls, FarPtr file, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt) {
    auto c = argString(cls, true), f = argString(file);
    if (!c || !f || f->empty()) return OLE_ERROR_ADDRESS;
    const NewArgs a{client, doc, name, out};
    ObjRef o;
    if (u16 e = beginNew(proto, a, Kind::Embedded, c->empty() ? classOfFile(*f) : *c, render, fmt, o)) return e;
    OpRef op = newOp(OLE_CREATEFROMFILE);
    if (u16 e = reachFile(o, *op, *f, false)) return deliverObject(a, o, e);
    addFetch(*op, *o, {});
    addLeaveFile(*op);
    return deliverObject(a, o, start(o, op));
}
u16 defCreateLinkFromFile(FarPtr proto, FarPtr client, FarPtr cls, FarPtr file, FarPtr item, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt) {
    auto c = argString(cls, true), f = argString(file), i = argString(item, true);
    if (!c || !f || !i || f->empty()) return OLE_ERROR_ADDRESS;
    const NewArgs a{client, doc, name, out};
    ObjRef o;
    if (u16 e = beginNew(proto, a, Kind::Link, c->empty() ? classOfFile(*f) : *c, render, fmt, o)) return e;
    o->topic = *f;
    o->item = *i;
    OpRef op = newOp(OLE_CREATELINKFROMFILE);
    if (u16 e = reachFile(o, *op, *f, false)) return deliverObject(a, o, e);
    addAdviseLink(*op, *o);
    addFetch(*op, *o, o->item);
    addLeaveFile(*op);
    return deliverObject(a, o, start(o, op));
}

// ---- clipboard
bool onClipboard(u16 fmt) { return u16(call("USER", 193, api::Args().w(fmt))) != 0; }      // IsClipboardFormatAvailable
u16 clipboardCopy(u16 fmt) {                                                             // needs an open clipboard
    const u16 h = u16(call("USER", 142, api::Args().w(fmt)));
    return h ? dupClipData(fmt, h) : u16(0);
}
Bytes clipboardBytes(u16 fmt) { return blockBytes(u16(call("USER", 142, api::Args().w(fmt)))); }
// The picture that suits olerender_draw best. Without an open clipboard the order of the formats is unknown.
u16 clipboardPicture() {
    if (onClipboard(CF_METAFILEPICT)) return CF_METAFILEPICT;
    for (u16 f = 0, n = 0; n < 500 && (f = u16(call("USER", 144, api::Args().w(f)))); n++) if (isPictureFormat(f)) return f;   // EnumClipboardFormats
    return onClipboard(CF_DIB) ? CF_DIB : onClipboard(CF_BITMAP) ? CF_BITMAP : 0;
}
bool splitLink(const Bytes& b, std::string& cls, std::string& topic, std::string& item) {    // class, topic, item
    auto at = b.begin();
    for (std::string* s : {&cls, &topic, &item}) {
        auto end = std::find(at, b.end(), 0);
        s->assign(at, end);
        at = end == b.end() ? end : end + 1;
    }
    return !cls.empty();
}
bool wantedOnClipboard(u16 render, u16 fmt) {
    if (render == olerender_none) return true;
    if (render == olerender_draw) return onClipboard(CF_METAFILEPICT) || onClipboard(CF_DIB) || onClipboard(CF_BITMAP);
    return render == olerender_format && fmt && onClipboard(fmt);
}
u16 OleQueryCreateFromClip(FarPtr protocol, u16 render, u16 fmt) {
    auto p = argString(protocol);
    if (!p) return OLE_ERROR_ADDRESS;
    if (same(*p, kStatic)) return wantedOnClipboard(render, fmt) && render != olerender_none && (render != olerender_format || isPictureFormat(fmt)) ? OLE_OK : OLE_ERROR_FORMAT;
    if (!same(*p, kEditing)) return OLE_ERROR_PROTOCOL;
    const bool object = (onClipboard(cf().native) && onClipboard(cf().ownerLink)) || onClipboard(cf().ownerLink) || onClipboard(cf().objectLink);
    return object && wantedOnClipboard(render, fmt) ? OLE_OK : OLE_ERROR_FORMAT;
}
u16 OleQueryLinkFromClip(FarPtr protocol, u16 render, u16 fmt) {
    auto p = argString(protocol);
    if (!p) return OLE_ERROR_ADDRESS;
    if (!same(*p, kEditing)) return OLE_ERROR_PROTOCOL;
    return onClipboard(cf().objectLink) && wantedOnClipboard(render, fmt) ? OLE_OK : OLE_ERROR_FORMAT;
}
// Fills in the picture of an object that is being pasted.
u16 pastePicture(Object& o) {
    const u16 f = o.render == olerender_draw ? clipboardPicture() : o.pict.fmt;
    if (!f || !onClipboard(f)) return OLE_ERROR_OPTION;
    const u16 h = clipboardCopy(f);
    if (!h) return OLE_ERROR_CLIPBOARD;
    setPicture(o.pict, f, h);
    return OLE_OK;
}
u16 pasteLink(FarPtr client, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt, u16 source) {
    const NewArgs a{client, doc, name, out};
    ObjRef o;
    if (u16 e = makeObject(a, Kind::Link, o)) return e;
    if (u16 e = setRender(*o, render, fmt)) return deliverObject(a, o, e);
    if (!splitLink(clipboardBytes(source), o->cls, o->topic, o->item)) return deliverObject(a, o, OLE_ERROR_CLIPBOARD);
    const u16 pic = render == olerender_none ? u16(OLE_OK) : pastePicture(*o);
    // Data that is open right now keeps the link up to date from the start.
    if (connectDocument(o, o->topic)) {
        OpRef op = newOp(OLE_LNKPASTE);
        addAdviseLink(*op, *o);
        addFetch(*op, *o, o->item);
        return deliverObject(a, o, start(o, op));
    }
    return deliverObject(a, o, pic);
}
u16 defCreateLinkFromClip(FarPtr protocol, FarPtr client, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt) {
    auto p = argString(protocol);
    if (!p) return OLE_ERROR_ADDRESS;
    if (!same(*p, kEditing)) return OLE_ERROR_PROTOCOL;
    if (!onClipboard(cf().objectLink)) return OLE_ERROR_CLIPBOARD;
    return pasteLink(client, doc, name, out, render, fmt, cf().objectLink);
}
u16 createFromClip(FarPtr protocol, FarPtr client, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt) {
    auto p = argString(protocol);
    if (!p) return OLE_ERROR_ADDRESS;
    const NewArgs a{client, doc, name, out};
    ObjRef o;
    if (same(*p, kStatic)) {
        if (render == olerender_none || !wantedOnClipboard(render, fmt) || (render == olerender_format && !isPictureFormat(fmt))) return OLE_ERROR_FORMAT;
        if (u16 e = makeObject(a, Kind::Static, o)) return e;
        if (u16 e = setRender(*o, render, fmt)) return deliverObject(a, o, e);
        return deliverObject(a, o, pastePicture(*o));
    }
    if (!same(*p, kEditing)) return OLE_ERROR_PROTOCOL;
    if (!onClipboard(cf().native) || !onClipboard(cf().ownerLink)) {
        // A copied link has no native data; pasting it gives another link.
        const u16 link = onClipboard(cf().objectLink) ? cf().objectLink : onClipboard(cf().ownerLink) ? cf().ownerLink : u16(0);
        return link ? pasteLink(client, doc, name, out, render, fmt, link) : u16(OLE_ERROR_CLIPBOARD);
    }
    if (u16 e = makeObject(a, Kind::Embedded, o)) return e;
    if (u16 e = setRender(*o, render, fmt)) return deliverObject(a, o, e);
    std::string topic;
    const Bytes data = clipboardBytes(cf().native);
    if (data.empty() || !splitLink(clipboardBytes(cf().ownerLink), o->cls, topic, o->item)) return deliverObject(a, o, OLE_ERROR_CLIPBOARD);
    o->native = newBlock(data);
    nameDocument(*o);
    if (wireFormat(*o)) if (u16 e = pastePicture(*o)) return deliverObject(a, o, e);
    return deliverObject(a, o, o->native ? OLE_OK : OLE_ERROR_MEMORY);
}
u16 defCreateFromClip(FarPtr p, FarPtr client, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt, u32) {
    return createFromClip(p, client, doc, name, out, render, fmt);
}

// ---- streams
// The version, type and class words have been read already.
u16 defLoadFromStream(FarPtr stream, FarPtr protocol, FarPtr client, u32 doc, FarPtr name, FarPtr out, u32 type, u16 cls, u16) {
    auto p = argString(protocol);
    if (!p) return OLE_ERROR_ADDRESS;
    if (type < OT_LINK || type > OT_STATIC) return OLE_ERROR_STREAM;
    const Kind kind = Kind(type);
    if (!same(*p, kind == Kind::Static ? kStatic : kEditing)) return OLE_ERROR_PROTOCOL;
    Stream s(stream);
    if (s.bad()) return OLE_ERROR_ADDRESS;
    const NewArgs a{client, doc, name, out};
    ObjRef o;
    if (u16 e = makeObject(a, kind, o)) return e;
    o->cls = atomName(cls);
    if (kind == Kind::Static) { const std::string f = std::exchange(o->cls, {}); return deliverObject(a, o, loadPicture(s, f, o->pict)); }
    std::string topic, net;
    u32 n, update = 0;
    if (!s.string(topic) || !s.string(o->item)) return deliverObject(a, o, OLE_ERROR_STREAM);
    if (kind == Kind::Embedded) {
        Bytes d;
        if (!s.dword(n) || !s.bytes(d, n)) return deliverObject(a, o, OLE_ERROR_STREAM);
        o->native = newBlock(d);
        if (!o->native) return deliverObject(a, o, OLE_ERROR_MEMORY);
        nameDocument(*o);
    } else {
        o->topic = topic;
        if (!s.string(net) || !s.dword(n) || !s.dword(update)) return deliverObject(a, o, OLE_ERROR_STREAM);
        o->update = u16(update) <= oleupdate_oncall ? u16(update) : u16(oleupdate_always);     // the high word repeats it
    }
    u32 version, present;
    std::string fmtName;
    if (!s.dword(version) || !s.dword(present)) return deliverObject(a, o, OLE_ERROR_STREAM);
    if (!present) {
        // Nothing to draw was stored, or the native data is the picture. The next update brings the usual one.
        o->render = drawsNative(*o) ? olerender_draw : olerender_none;
        if (o->render == olerender_draw) o->pict.fmt = CF_METAFILEPICT;
    } else {
        if (!s.string(fmtName)) return deliverObject(a, o, OLE_ERROR_STREAM);
        if (u16 e = loadPicture(s, fmtName, o->pict)) return deliverObject(a, o, e);
        o->render = isPictureFormat(o->pict.fmt) ? olerender_draw : olerender_format;
        if (drawsNative(*o)) o->render = olerender_format;                                      // draw what is stored
    }
    if (kind == Kind::Link && o->update != oleupdate_oncall && connectDocument(o, o->topic)) {
        OpRef op = newOp(OLE_LOADFROMSTREAM);
        addAdviseLink(*op, *o);
        return deliverObject(a, o, start(o, op));
    }
    return deliverObject(a, o, OLE_OK);
}

// ==== object handlers =============================================================================
// Class of a DLL that wants to create the objects of this class itself.
FarPtr handlerProc(const std::string& cls, const char* proc) {
    if (cls.empty()) return {};
    const std::string dll = regQuery(editingKey(cls) + "\\handler");
    if (dll.empty()) return {};
    HINST16 inst = 0;
    Module* m = kernel::loadModule(dll, &inst, nullptr);
    return m ? kernel::procAddress(m, std::string_view(proc)) : FarPtr();
}
u16 OleLoadFromStream(FarPtr stream, FarPtr protocol, FarPtr client, u32 doc, FarPtr name, FarPtr out) {
    Stream s(stream);
    if (s.bad() || !mem::valid(out, 4, true)) return OLE_ERROR_ADDRESS;
    mem::wr32(out, 0);
    auto p = argString(protocol);
    u32 version, type;
    if (!p) return OLE_ERROR_ADDRESS;
    if (!s.dword(version)) return OLE_ERROR_STREAM;
    if (u16(version) != kStreamVersion) return OLE_ERROR_FORMAT;
    if (!s.dword(type)) return OLE_ERROR_STREAM;
    if (type < OT_LINK || type > OT_STATIC) return OLE_ERROR_STREAM;
    if (!same(*p, type == OT_STATIC ? kStatic : kEditing)) return OLE_ERROR_PROTOCOL;
    std::string cls;
    if (!s.string(cls) || cls.empty()) return OLE_ERROR_STREAM;
    const ATOM16 a = kernel::globalAddAtom(cls);
    u16 r;
    if (FarPtr h = type == OT_STATIC ? FarPtr() : handlerProc(cls, "DLLLOADFROMSTREAM"))
        r = u16(guestCall(h, api::Args().p(stream).p(protocol).p(client).d(doc).p(name).p(out).d(type).w(a).w(0)));
    else r = defLoadFromStream(stream, protocol, client, doc, name, out, type, a, 0);
    dropAtom(a);
    return r;
}
void push(api::Args& a, u16 v) { a.w(v); }
void push(api::Args& a, u32 v) { a.d(v); }
void push(api::Args& a, FarPtr v) { a.p(v); }
// Lets a handler of the class do the work, if there is one.
template <class... A> u16 create(const std::string& cls, const char* proc, u16 (*dflt)(A...), A... args) {
    if (FarPtr h = handlerProc(cls, proc)) {
        api::Args a;
        (push(a, args), ...);
        return u16(guestCall(h, a));
    }
    return dflt(args...);
}
std::string classOnClipboard(u16 fmt) {
    std::string c, t, i;
    return onClipboard(fmt) && splitLink(clipboardBytes(fmt), c, t, i) ? c : std::string();
}
std::string classArg(FarPtr cls, FarPtr file) {
    const std::string c = argString(cls, true).value_or("");
    return c.empty() ? classOfFile(argString(file, true).value_or("")) : c;
}
u16 OleCreate(FarPtr p, FarPtr c, FarPtr cls, u32 d, FarPtr n, FarPtr o, u16 r, u16 f) { return create(argString(cls).value_or(""), "DLLCREATE", defCreate, p, c, cls, d, n, o, r, f); }
u16 OleCreateInvisible(FarPtr p, FarPtr c, FarPtr cls, u32 d, FarPtr n, FarPtr o, u16 r, u16 f, u16 act) {
    return create(argString(cls).value_or(""), "DLLCREATEINVISIBLE", defCreateInvisible, p, c, cls, d, n, o, r, f, act);
}
u16 OleCreateFromTemplate(FarPtr p, FarPtr c, FarPtr t, u32 d, FarPtr n, FarPtr o, u16 r, u16 f) { return create(classArg({}, t), "DLLCREATEFROMTEMPLATE", defCreateFromTemplate, p, c, t, d, n, o, r, f); }
u16 OleCreateFromFile(FarPtr p, FarPtr c, FarPtr cls, FarPtr file, u32 d, FarPtr n, FarPtr o, u16 r, u16 f) {
    return create(classArg(cls, file), "DLLCREATEFROMFILE", defCreateFromFile, p, c, cls, file, d, n, o, r, f);
}
u16 OleCreateLinkFromFile(FarPtr p, FarPtr c, FarPtr cls, FarPtr file, FarPtr item, u32 d, FarPtr n, FarPtr o, u16 r, u16 f) {
    return create(classArg(cls, file), "DLLCREATELINKFROMFILE", defCreateLinkFromFile, p, c, cls, file, item, d, n, o, r, f);
}
u16 OleCreateLinkFromClip(FarPtr p, FarPtr c, u32 d, FarPtr n, FarPtr o, u16 r, u16 f) {
    return create(classOnClipboard(cf().objectLink), "DLLCREATELINKFROMCLIP", defCreateLinkFromClip, p, c, d, n, o, r, f);
}
u16 OleCreateFromClip(FarPtr p, FarPtr c, u32 d, FarPtr n, FarPtr o, u16 r, u16 f) {
    const bool editing = same(argString(p).value_or(""), kEditing);
    return create(editing ? classOnClipboard(cf().ownerLink) : std::string(), "DLLCREATEFROMCLIP", defCreateFromClip, p, c, d, n, o, r, f, u32(editing ? OT_EMBEDDED : OT_STATIC));
}

// ==== methods =====================================================================================
#define OBJECT_OR_FAIL(o, p) ObjRef o = find(p); if (!o) return OLE_ERROR_OBJECT
#define NOT_STATIC(o) if (o->kind == Kind::Static) return OLE_ERROR_STATIC
#define NOT_BUSY(o) refresh(o); if (o->dead) return OLE_ERROR_OBJECT; if (o->op) return OLE_BUSY

u32 objQueryProtocol(FarPtr p, FarPtr name) {
    ObjRef o = find(p);
    auto n = argString(name);
    if (!o || !n) return 0;
    return o->kind != Kind::Static && same(*n, kEditing) ? p.v : 0;
}
u16 objRelease(FarPtr p) {
    OBJECT_OR_FAIL(o, p);
    NOT_BUSY(o);
    if (!o->docLink && !o->srvLink) { destroy(o); return OLE_OK; }
    OpRef op = newOp(OLE_DELETE);
    op->destroy = true;
    append(*op, closingSteps(*o, false));
    return start(o, op);
}
// Connects a closed object with its server so that further steps can follow.
u16 openObject(const ObjRef& o, Op& op, bool show, bool stay) {
    if (o->kind == Kind::Link) {
        const bool fresh = !o->docLink;
        if (u16 e = reachFile(o, op, o->topic, show)) return e;
        if (!o->targetDevice.empty()) op.steps.push_back(pokeStep("StdTargetDevice", cf().binary, o->targetDevice, OLE_OK));
        if (stay && fresh) {
            addAdviseLink(op, *o);
            if (o->update != oleupdate_oncall) addFetch(op, *o, o->item);
        }
        return OLE_OK;
    }
    if (u16 e = needServer(o, show)) return e;
    addOpenEmbedded(op, *o, editCommand(*o), OLE_ERROR_EDIT, true);
    if (stay) addAdviseEmbedded(op, *o);
    return OLE_OK;
}
u16 failOpen(const ObjRef& o, u16 e) { leave(o->docLink); leave(o->srvLink); o->launched = false; return e; }
u16 objActivate(FarPtr p, u16 verb, u16 show, u16 focus, u16, FarPtr) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    NOT_BUSY(o);
    const bool open = isOpen(*o);
    OpRef op = newOp(open ? OLE_RUN : OLE_ACTIVATE);
    // A server that is started for a verb may show itself; whether it does is up to the command below.
    if (!open) if (u16 e = openObject(o, *op, true, true)) return failOpen(o, e);
    auto flag = [](bool b) { return b ? "TRUE" : "FALSE"; };
    if (hasVerbs(o->cls))
        op->steps.push_back(execStep(true, "[StdDoVerbItem(" + quoted(o->item) + "," + std::to_string(verb) + "," + flag(show) + "," + flag(!focus) + ")]", OLE_ERROR_DOVERB));
    else if (show) addShow(*op, *o, focus);
    return start(o, op);
}
u16 objShow(FarPtr p, u16 focus) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    NOT_BUSY(o);
    if (!isOpen(*o)) return OLE_ERROR_NOT_OPEN;
    OpRef op = newOp(OLE_SHOW);
    addShow(*op, *o, focus);
    return start(o, op);
}
u16 objDoVerb(FarPtr p, u16 verb, u16 show, u16 focus) { return objActivate(p, verb, show, focus, 0, {}); }
u16 objUpdate(FarPtr p) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    NOT_BUSY(o);
    const bool open = isOpen(*o);
    OpRef op = newOp(OLE_UPDATE);
    if (!open) if (u16 e = openObject(o, *op, false, false)) return failOpen(o, e);
    if (o->render == olerender_none && o->kind == Kind::Embedded && !drawsNative(*o)) {}      // native data only
    addFetch(*op, *o, o->item);
    if (open) for (Step& s : op->steps) s.fatal = false;
    else if (o->kind == Kind::Link) addLeaveFile(*op);
    else { o->op = op; auto c = closingSteps(*o, true); o->op = nullptr; append(*op, std::move(c)); }
    return start(o, op);
}
u16 objClose(FarPtr p) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    NOT_BUSY(o);
    if (!o->docLink && !o->srvLink) return OLE_OK;
    OpRef op = newOp(OLE_CLOSE);
    append(*op, closingSteps(*o, false));
    return start(o, op);
}
u16 objReconnect(FarPtr p) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    if (o->kind != Kind::Link) return OLE_ERROR_NOT_LINK;
    NOT_BUSY(o);
    if (isOpen(*o) || !connectDocument(o, o->topic)) return OLE_OK;
    OpRef op = newOp(OLE_RECONNECT);
    addAdviseLink(*op, *o);
    return start(o, op);
}
u16 objGetData(FarPtr p, u16 fmt, FarPtr out) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(out, 2, true)) return OLE_ERROR_ADDRESS;
    mem::wr16(out, 0);
    if (!fmt) return OLE_ERROR_FORMAT;
    u16 h = 0;
    if (fmt == cf().native && o->kind == Kind::Embedded) h = o->native;
    else if (o->kind != Kind::Static && fmt == (o->kind == Kind::Link ? cf().objectLink : cf().ownerLink)) {
        const std::string s = o->cls + '\0' + o->topic + '\0' + o->item + '\0' + '\0';
        freeBlock(o->linkBlock);
        h = o->linkBlock = newBlock(s.data(), u32(s.size()));
        if (!h) return OLE_ERROR_MEMORY;
    } else if (drawsNative(*o) && fmt == CF_METAFILEPICT) {
        // Made for this call only, so it is the caller's.
        if (!(h = nativeMetafilePict(*o))) return o->native ? OLE_ERROR_MEMORY : OLE_ERROR_BLANK;
        mem::wr16(out, h);
        return OLE_WARN_DELETE_DATA;
    } else if (fmt == o->pict.fmt) {
        if (!(h = o->pict.h)) return OLE_ERROR_BLANK;
    } else if (o->extra && fmt == o->extraFmt) h = o->extra;
    if (!h) return OLE_ERROR_FORMAT;
    mem::wr16(out, h);
    return OLE_OK;
}
u16 objSetData(FarPtr p, u16 fmt, u16 h) {
    OBJECT_OR_FAIL(o, p);
    if (!h || (!isGdiFormat(fmt) && !isBlock(h))) return OLE_ERROR_MEMORY;
    NOT_STATIC(o);
    NOT_BUSY(o);
    const bool open = isOpen(*o);
    if (fmt == cf().objectLink || fmt == cf().ownerLink) {
        if (o->kind != Kind::Link) return OLE_OK;             // where an embedded object came from is of no interest
        if (fmt != cf().objectLink) return OLE_ERROR_BLANK;
        std::string cls, topic, item;
        if (!splitLink(blockBytes(h), cls, topic, item) || topic.empty()) return OLE_ERROR_FORMAT;
        o->cls = cls; o->topic = topic; o->item = item;
        if (!o->docLink && !o->srvLink) return OLE_OK;
        OpRef op = newOp(OLE_SETDATA);
        op->changed = true;
        append(*op, closingSteps(*o, false));
        return start(o, op);
    }
    const Bytes data = isHandleFormat(fmt) ? Bytes{} : blockBytes(h);
    if (fmt == cf().native) {
        if (o->kind == Kind::Link) return OLE_ERROR_MEMORY;
        const u16 n = newBlock(data);
        if (!n) return OLE_ERROR_MEMORY;
        freeBlock(o->native);
        o->native = n;
        notify(o, OLE_CHANGED);
        if (o->dead) return OLE_ERROR_OBJECT;
        if (!open || o->op) return OLE_OK;
    } else if (!open) return OLE_ERROR_NOT_OPEN;
    OpRef op = newOp(OLE_SETDATA);
    if (isHandleFormat(fmt)) {
        const u16 dup = dupClipData(fmt, h);
        if (!dup) return OLE_ERROR_MEMORY;
        keepClipData(fmt, dup);
        Bytes b;
        putWord(b, dup);
        op->steps.push_back(pokeStep(o->item, fmt, std::move(b), OLE_ERROR_COMM));
    } else op->steps.push_back(pokeStep(o->item, fmt, data, fmt == cf().native ? OLE_ERROR_POKE_NATIVE : OLE_ERROR_COMM));
    return start(o, op);
}
u16 objRequestData(FarPtr p, u16 fmt) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    NOT_BUSY(o);
    if (!isOpen(*o)) return OLE_ERROR_NOT_OPEN;
    if (!fmt) return OLE_ERROR_FORMAT;
    OpRef op = newOp(OLE_REQUESTDATA);
    op->steps.push_back(itemStep(Step::Request, o->item, fmt, fmt == cf().native ? OLE_ERROR_REQUEST_NATIVE : OLE_ERROR_REQUEST_PICT));
    return start(o, op);
}
u16 objEnumFormats(FarPtr p, u16 fmt) {
    ObjRef o = find(p);
    if (!o) return 0;
    std::vector<u16> f;
    if (o->kind == Kind::Embedded) f = {cf().native, cf().ownerLink};
    else if (o->kind == Kind::Link) f = {cf().objectLink};
    if (const u16 pf = pictureFormat(*o); pf && std::find(f.begin(), f.end(), pf) == f.end()) f.push_back(pf);
    if (!fmt) return f.empty() ? u16(0) : f[0];
    for (size_t i = 0; i + 1 < f.size(); i++) if (f[i] == fmt) return f[i + 1];
    return 0;
}
// What the server should know about its surroundings: remembered, and passed on when it is running.
u16 tellServer(const ObjRef& o, std::function<void(Object&)> set) {
    set(*o);
    if (!isOpen(*o)) return OLE_OK;
    // Sends only the entry that was set.
    Object only;
    set(only);
    OpRef op = newOp(OLE_OTHER);
    addEnvironment(*op, only);
    for (Step& s : op->steps) s.err = OLE_ERROR_COMM;
    return start(o, op);
}
u16 objSetHostNames(FarPtr p, FarPtr client, FarPtr object) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    if (o->kind == Kind::Link) return OLE_ERROR_OBJECT;
    auto c = argString(client, true), n = argString(object, true);
    if (!c || !n) return OLE_ERROR_ADDRESS;
    NOT_BUSY(o);
    return tellServer(o, [&](Object& x) { x.hostNames = {*c, *n}; });
}
u16 objSetTargetDevice(FarPtr p, u16 h) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    NOT_BUSY(o);
    const Bytes b = blockBytes(h);
    if (h && b.empty()) return OLE_ERROR_MEMORY;
    if (!h) { o->targetDevice.clear(); return OLE_OK; }
    return tellServer(o, [&](Object& x) { x.targetDevice = b; });
}
u16 objSetBounds(FarPtr p, FarPtr rect) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(rect, 8)) return OLE_ERROR_ADDRESS;
    if (o->kind == Kind::Static) return OLE_ERROR_MEMORY;     // as the original library says
    if (o->kind == Kind::Link) return OLE_ERROR_OBJECT;
    NOT_BUSY(o);
    const Rect r = mem::rdRect(rect);
    return tellServer(o, [&](Object& x) { x.bounds = {std::abs(r.right - r.left), std::abs(r.bottom - r.top)}; });
}
u16 objSetColorScheme(FarPtr p, FarPtr pal) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    if (o->kind == Kind::Link) return OLE_ERROR_OBJECT;
    if (!pal || !mem::valid(pal, 4)) return OLE_ERROR_ADDRESS;
    NOT_BUSY(o);
    const u32 n = 4 + u32(mem::rd16(pal + 2)) * 4;
    if (mem::rd16(pal) != 0x300 || !mem::valid(pal, n)) return OLE_ERROR_PALETTE;
    const u8* d = mem::ptr(pal, n);
    const Bytes b(d, d + n);
    return tellServer(o, [&](Object& x) { x.colors = b; });
}
u16 objSaveToStream(FarPtr p, FarPtr stream) {
    OBJECT_OR_FAIL(o, p);
    Stream s(stream);
    if (s.bad()) return OLE_ERROR_ADDRESS;
    std::vector<Bytes> parts;
    if (u16 e = serialize(*o, parts)) return e;
    for (const Bytes& b : parts) if (!s.put(b)) return OLE_ERROR_STREAM;
    return OLE_OK;
}
u16 objQuerySize(FarPtr p, FarPtr out) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(out, 4, true)) return OLE_ERROR_ADDRESS;
    mem::wr32(out, 0);
    std::vector<Bytes> parts;
    if (u16 e = serialize(*o, parts)) return e;
    size_t n = 0;
    for (const Bytes& b : parts) n += b.size();
    mem::wr32(out, u32(n));
    return OLE_OK;
}
u16 objClone(FarPtr p, FarPtr client, u32 doc, FarPtr name, FarPtr out) {
    OBJECT_OR_FAIL(o, p);
    const NewArgs a{client, doc, name, out};
    ObjRef c;
    if (u16 e = makeObject(a, o->kind, c)) return e;
    c->cls = o->cls; c->topic = o->topic; c->item = o->item;
    c->update = o->update; c->render = o->render;
    c->hostNames = o->hostNames; c->bounds = o->bounds; c->targetDevice = o->targetDevice; c->colors = o->colors;
    if (o->kind == Kind::Embedded) nameDocument(*c);
    if ((o->native && !(c->native = newBlock(blockBytes(o->native)))) || !copyPicture(o->pict, c->pict)) return deliverObject(a, c, OLE_ERROR_MEMORY);
    return deliverObject(a, c, OLE_OK);
}
u16 objCopyFromLink(FarPtr p, FarPtr client, u32 doc, FarPtr name, FarPtr out) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    if (o->kind != Kind::Link) return OLE_ERROR_NOT_LINK;
    NOT_BUSY(o);
    const NewArgs a{client, doc, name, out};
    ObjRef c;
    if (u16 e = makeObject(a, Kind::Embedded, c)) return e;
    c->cls = o->cls;
    c->render = o->render;
    c->pict.fmt = o->pict.fmt;
    nameDocument(*c);
    OpRef op = newOp(OLE_COPYFROMLNK);
    if (u16 e = reachFile(c, *op, o->topic, false)) return deliverObject(a, c, e);
    addFetch(*op, *c, o->item);
    addLeaveFile(*op);
    return deliverObject(a, c, start(c, op));
}
u16 objEqual(FarPtr p, FarPtr q) {
    OBJECT_OR_FAIL(o, p);
    OBJECT_OR_FAIL(x, q);
    if (o == x) return OLE_OK;
    bool eq = o->kind == x->kind && same(o->cls, x->cls);
    if (eq && o->kind == Kind::Link) eq = same(o->topic, x->topic) && o->item == x->item;
    else if (eq && o->kind == Kind::Embedded) eq = o->item == x->item && blockBytes(o->native) == blockBytes(x->native);
    else if (eq) eq = o->pict.fmt == x->pict.fmt && sameClipData(o->pict.fmt, o->pict.h, x->pict.h);
    return eq ? OLE_OK : OLE_ERROR_NOT_EQUAL;
}
u16 objCopyToClipboard(FarPtr p) {                                              // the program has opened the clipboard
    OBJECT_OR_FAIL(o, p);
    auto put = [](u16 fmt, u16 h) {
        if (!h) return false;
        if (u16(call("USER", 141, api::Args().w(fmt).w(h)))) return true;        // SetClipboardData takes the handle
        freeClipData(fmt, h);
        return false;
    };
    if (o->kind == Kind::Embedded && !o->native) return OLE_ERROR_BLANK;
    if (o->kind == Kind::Embedded && !put(cf().native, newBlock(blockBytes(o->native)))) return OLE_ERROR_CLIPBOARD;
    if (o->kind != Kind::Static) {
        const std::string s = o->cls + '\0' + o->topic + '\0' + o->item + '\0' + '\0';
        if (!put(cf().ownerLink, newBlock(s.data(), u32(s.size())))) return OLE_ERROR_CLIPBOARD;
    }
    if (drawsNative(*o)) return put(CF_METAFILEPICT, nativeMetafilePict(*o)) ? OLE_OK : OLE_ERROR_MEMORY;
    if (o->pict.h && !put(o->pict.fmt, dupClipData(o->pict.fmt, o->pict.h))) return OLE_ERROR_CLIPBOARD;
    return OLE_OK;
}
u16 objQueryBounds(FarPtr p, FarPtr rect) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(rect, 8, true)) return OLE_ERROR_ADDRESS;
    mem::wrRect(rect, Rect());
    s32 cx = o->pict.cx, cy = o->pict.cy;
    if (drawsNative(*o)) {
        const Bytes d = nativeDib(*o);
        if (d.empty()) return OLE_ERROR_BLANK;
        dibExtent(d.data(), d.size(), cx, cy);
    } else if (o->pict.fmt && !isPictureFormat(o->pict.fmt)) return OLE_ERROR_GENERIC;
    else if (!o->pict.h) return OLE_ERROR_BLANK;
    mem::wrRect(rect, Rect(0, 0, std::min(cx, 32767), -std::min(cy, 32767)));       // MM_HIMETRIC
    return OLE_OK;
}
u16 objDraw(FarPtr p, u16 hdc, FarPtr bounds, FarPtr wbounds, u16) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(bounds, 8)) return OLE_ERROR_ADDRESS;
    gdi::Dc* dc = gdi::dcPtr(hdc);
    if (!dc) return OLE_ERROR_DRAW;
    const Rect r = mem::rdRect(bounds);
    if (drawsNative(*o)) {
        if (!o->native) return OLE_ERROR_BLANK;
        const Bytes d = nativeDib(*o);
        DcState keep(hdc);
        return !d.empty() && drawDib(hdc, d, r) ? OLE_OK : OLE_ERROR_DRAW;
    }
    if (!o->pict.h) return OLE_ERROR_BLANK;
    if (o->pict.fmt == CF_METAFILEPICT) {
        // In a metafile the second rectangle is the window of that metafile: origin and extents.
        std::optional<Rect> outer;
        if (gdi::isMeta(*dc)) {
            outer = r;
            if (wbounds && mem::valid(wbounds, 8)) {
                const Rect w = mem::rdRect(wbounds);
                if (w.right != w.left && w.bottom != w.top) outer = w;
            }
        }
        return drawMetafile(o, hdc, o->pict.h, r, outer ? &*outer : nullptr);
    }
    DcState keep(hdc);
    if (o->pict.fmt == CF_DIB) return drawDib(hdc, blockBytes(o->pict.h), r) ? OLE_OK : OLE_ERROR_DRAW;
    if (o->pict.fmt == CF_BITMAP) return drawBitmap(hdc, o->pict.h, r) ? OLE_OK : OLE_ERROR_DRAW;
    return OLE_ERROR_GENERIC;
}
u16 objExecute(FarPtr p, u16 hCmds, u16) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    NOT_BUSY(o);
    if (!regExists(o->cls + "\\protocol\\StdExecute\\server")) return OLE_ERROR_PROTOCOL;
    if (!isBlock(hCmds)) return OLE_ERROR_MEMORY;
    if (!isOpen(*o)) return OLE_ERROR_NOT_OPEN;
    OpRef op = newOp(OLE_OTHER);
    op->steps.push_back(execStep(true, blockString(hCmds), OLE_ERROR_COMMAND));
    return start(o, op);
}
u16 objConvert(FarPtr p, FarPtr protocol, FarPtr client, u32 doc, FarPtr name, FarPtr out) {
    OBJECT_OR_FAIL(o, p);
    auto n = argString(protocol);
    if (!n) return OLE_ERROR_ADDRESS;
    NOT_STATIC(o);
    if (!same(*n, kStatic)) return OLE_ERROR_PROTOCOL;
    NOT_BUSY(o);
    if (!drawsNative(*o) && !o->pict.h) return OLE_ERROR_BLANK;
    if (!isPictureFormat(pictureFormat(*o))) return OLE_ERROR_FORMAT;
    const NewArgs a{client, doc, name, out};
    ObjRef c;
    if (u16 e = makeObject(a, Kind::Static, c)) return e;
    if (drawsNative(*o)) {
        const u16 h = nativeMetafilePict(*o);
        if (h) setPicture(c->pict, CF_METAFILEPICT, h);
        return deliverObject(a, c, h ? OLE_OK : OLE_ERROR_MEMORY);
    }
    return deliverObject(a, c, copyPicture(o->pict, c->pict) ? OLE_OK : OLE_ERROR_MEMORY);
}
u16 objGetUpdateOptions(FarPtr p, FarPtr out) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    if (o->kind != Kind::Link) return OLE_ERROR_OBJECT;
    if (!mem::valid(out, 2, true)) return OLE_ERROR_ADDRESS;
    mem::wr16(out, o->update);
    return OLE_OK;
}
u16 objSetUpdateOptions(FarPtr p, u16 opt) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    if (o->kind != Kind::Link) return OLE_ERROR_OBJECT;
    if (opt > oleupdate_oncall) return OLE_ERROR_OPTION;
    NOT_BUSY(o);
    const u16 old = std::exchange(o->update, opt);
    if (!isOpen(*o) || old == opt) return OLE_OK;
    auto item = [&](u16 u) { return o->item + (u == oleupdate_onsave ? "/Save" : ""); };
    OpRef op = newOp(OLE_SETUPDATEOPTIONS);
    if (old != oleupdate_oncall) op->steps.push_back(itemStep(Step::Unadvise, item(old), 0, OLE_OK));
    if (opt != oleupdate_oncall) op->steps.push_back(itemStep(Step::Advise, item(opt), kPict, OLE_ERROR_ADVISE_PICT));
    return start(o, op);
}
u16 objRename(FarPtr p, FarPtr name) {
    OBJECT_OR_FAIL(o, p);
    auto n = argString(name);
    if (!n || n->empty()) return OLE_ERROR_NAME;
    o->name = *n;
    return OLE_OK;
}
u16 objQueryName(FarPtr p, FarPtr buf, FarPtr size) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(size, 2, true)) return OLE_ERROR_ADDRESS;
    const u16 cap = mem::rd16(size);
    if (!cap || !mem::valid(buf, cap, true)) return OLE_ERROR_ADDRESS;
    mem::wr16(size, u16(mem::putStr(buf, o->name, cap)));
    return OLE_OK;
}
u16 objQueryType(FarPtr p, FarPtr out) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(out, 4, true)) return OLE_ERROR_ADDRESS;
    mem::wr32(out, u32(o->kind));
    return OLE_OK;
}
u16 objQueryOpen(FarPtr p) {
    OBJECT_OR_FAIL(o, p);
    NOT_STATIC(o);
    refresh(o);
    return !o->dead && isOpen(*o) ? OLE_OK : OLE_ERROR_NOT_OPEN;
}
u16 objQueryOutOfDate(FarPtr p) { return find(p) ? OLE_OK : OLE_ERROR_OBJECT; }
u16 objQueryReleaseStatus(FarPtr p) {
    OBJECT_OR_FAIL(o, p);
    return o->op ? OLE_BUSY : OLE_OK;
}
u16 objQueryReleaseError(FarPtr p) {
    OBJECT_OR_FAIL(o, p);
    return o->lastErr;
}
u16 objQueryReleaseMethod(FarPtr p) {
    ObjRef o = find(p);
    return !o ? u16(OLE_ERROR_OBJECT) : o->op ? o->op->method : o->lastMethod;
}
// Private words that a handler keeps with an object: one for it, one for its client.
u16 objObjectLong(FarPtr p, u16 flags, FarPtr value) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(value, 4, true)) return OLE_ERROR_ADDRESS;
    u32& v = o->userLong[flags & OF_HANDLER ? 1 : 0];
    const u32 old = v;
    if (flags & OF_SET) v = mem::rd32(value);
    if (flags & OF_GET) mem::wr32(value, old);
    return OLE_OK;
}
// Replaces the native data without telling the server. With keep == 0 the block itself is taken over.
u16 objChangeData(FarPtr p, u16 h, FarPtr client, u16 del) {
    OBJECT_OR_FAIL(o, p);
    if (!isBlock(h)) return OLE_ERROR_MEMORY;
    if (client) o->client = client;
    const u16 n = newBlock(blockBytes(h));
    if (!n) return OLE_ERROR_MEMORY;
    if (del) freeBlock(h);
    if (o->kind == Kind::Embedded) { freeBlock(o->native); o->native = n; }
    else setPicture(o->pict, o->pict.fmt, n);
    return OLE_OK;
}

FarPtr methodTable() {
    if (g_vtbl) return g_vtbl;
    const u16 h = newBlock(nullptr, VtSize);
    if (!h) return {};
    FarPtr t = kernel::globalLock(h);
    static constexpr std::pair<u16, u16> kSlots[] = {   // slot, ordinal of the export that implements it
        {VtQueryProtocol, 221}, {VtRelease, 200}, {VtShow, 201}, {VtGetData, 202}, {VtSetData, 203}, {VtSetTargetDevice, 205},
        {VtSetBounds, 206}, {VtEnumFormats, 220}, {VtDelete, 200}, {VtSetHostNames, 204}, {VtSaveToStream, 207}, {VtClone, 208},
        {VtCopyFromLink, 209}, {VtEqual, 210}, {VtCopyToClipboard, 211}, {VtDraw, 214}, {VtActivate, 216}, {VtExecute, 228},
        {VtClose, 225}, {VtUpdate, 218}, {VtReconnect, 219}, {VtObjectConvert, 223}, {VtGetLinkUpdateOptions, 226},
        {VtSetLinkUpdateOptions, 227}, {VtRename, 911}, {VtQueryName, 910}, {VtQueryType, 212}, {VtQueryBounds, 213},
        {VtQuerySize, 913}, {VtQueryOpen, 215}, {VtQueryOutOfDate, 222}, {VtObjectLong, 229}};
    for (auto [slot, ord] : kSlots) mem::wrFar(t + slot, api::lookup("OLECLI", ord));
    // The rest has no export of its own.
    auto host = [&](u16 slot, const char* name, auto fn) {
        mem::wrFar(t + slot, api::addHostEntry([fn](Cpu& c) {
            [&]<class R, class... A>(R (*f)(A...)) { api::invokePascal(c, f, std::index_sequence_for<A...>{}); }(fn);
        }, std::string("OLECLI.") + name));
    };
    host(VtDoVerb, "DoVerb", &objDoVerb);
    host(VtSetColorScheme, "SetColorScheme", &objSetColorScheme);
    host(VtQueryReleaseStatus, "QueryReleaseStatus", &objQueryReleaseStatus);
    host(VtQueryReleaseError, "QueryReleaseError", &objQueryReleaseError);
    host(VtQueryReleaseMethod, "QueryReleaseMethod", &objQueryReleaseMethod);
    host(VtRequestData, "RequestData", &objRequestData);
    mem::wrFar(t + VtChangeData, api::lookup("OLECLI", u16(224)));
    return g_vtbl = t;
}

// OleXxx functions: through the method table when it is not ours, see the top of this file.
FarPtr foreignMethod(FarPtr p, u16 slot) {
    if (!p || !mem::valid(p, 4)) return {};
    FarPtr t = mem::rdFar(p);
    if (!t || t == g_vtbl || !mem::valid(t, VtSize)) return {};
    FarPtr proc = mem::rdFar(t + slot);
    return proc && mem::valid(proc) ? proc : FarPtr();
}
template <u16 Slot, auto Fn> struct Via;
template <u16 Slot, class R, class... A, R (*Fn)(FarPtr, A...)> struct Via<Slot, Fn> {
    static R call(FarPtr p, A... args) {
        if (FarPtr proc = foreignMethod(p, Slot)) {
            api::Args a;
            a.p(p);
            (push(a, args), ...);
            return R(guestCall(proc, a));
        }
        return Fn(p, args...);
    }
};
u16 OleCopyFromLink(FarPtr p, FarPtr protocol, FarPtr client, u32 doc, FarPtr name, FarPtr out) {
    auto n = argString(protocol);
    if (!n) return OLE_ERROR_ADDRESS;
    if (!same(*n, kEditing)) return OLE_ERROR_PROTOCOL;
    return Via<VtCopyFromLink, &objCopyFromLink>::call(p, client, doc, name, out);
}

// ==== client documents ============================================================================
u16 OleRegisterClientDoc(FarPtr cls, FarPtr name, u32, FarPtr out) {
    auto c = argString(cls), n = argString(name);
    if (!c || !n || !mem::valid(out, 4, true)) return OLE_ERROR_ADDRESS;
    mem::wr32(out, 0);
    if (c->empty() || n->empty()) return OLE_ERROR_NAME;
    auto d = std::make_shared<ClientDoc>();
    d->h = g_nextHandle++;
    d->task = sched::cur();
    d->cls = *c;
    d->name = *n;
    g_docs.push_back(d);
    mem::wr32(out, d->h);
    return OLE_OK;
}
u16 OleRevokeClientDoc(u32 h) {
    DocRef d = findDoc(h);
    if (!d) return OLE_ERROR_HANDLE;
    if (!d->objs.empty()) return OLE_ERROR_NOT_EMPTY;
    std::erase(g_docs, d);
    return OLE_OK;
}
u16 OleRenameClientDoc(u32 h, FarPtr name) {
    DocRef d = findDoc(h);
    if (!d) return OLE_ERROR_HANDLE;
    auto n = argString(name);
    if (!n) return OLE_ERROR_ADDRESS;
    if (n->empty()) return OLE_ERROR_NAME;
    d->name = *n;
    return OLE_OK;
}
u16 OleRevertClientDoc(u32 h) { return findDoc(h) ? OLE_OK : OLE_ERROR_HANDLE; }
u16 OleSavedClientDoc(u32 h) { return findDoc(h) ? OLE_OK : OLE_ERROR_HANDLE; }
u16 OleEnumObjects(u32 h, FarPtr pp) {              // *pp: NULL for the first object, then the one before
    DocRef d = findDoc(h);
    if (!d) return OLE_ERROR_HANDLE;
    if (!mem::valid(pp, 4, true)) return OLE_ERROR_ADDRESS;
    const FarPtr prev = mem::rdFar(pp);
    size_t i = 0;
    if (prev) {
        while (i < d->objs.size() && d->objs[i]->p != prev) i++;
        if (i == d->objs.size()) return OLE_ERROR_OBJECT;
        i++;
    }
    mem::wrFar(pp, i < d->objs.size() ? d->objs[i]->p : FarPtr());
    return OLE_OK;
}

// Keeps a server in memory by holding a conversation with it.
u16 OleLockServer(FarPtr p, FarPtr out) {
    OBJECT_OR_FAIL(o, p);
    if (!mem::valid(out, 4, true)) return OLE_ERROR_ADDRESS;
    mem::wr32(out, 0);
    NOT_STATIC(o);
    if (!knownClass(o->cls)) return OLE_ERROR_CLASS;
    LinkRef l = connectSystem(o->cls);
    if (!l) if (u16 e = launch(o->cls, {}, false, [&] { return (l = connectSystem(o->cls)) != nullptr; })) return e;
    l->lock = g_nextHandle++;
    mem::wr32(out, l->lock);
    return OLE_OK;
}
u16 OleUnlockServer(u32 h) {
    for (auto& [w, l] : g_links) {
        if (!h || l->lock != h) continue;
        LinkRef keep = l;
        keep->lock = 0;
        hangUp(keep);
        return OLE_WAIT_FOR_RELEASE;
    }
    return OLE_ERROR_HANDLE;
}
u32 OleQueryClientVersion() { return 0x1001; }
u16 OleIsDcMeta(u16 hdc) {
    const gdi::Dc* dc = gdi::dcPtr(hdc);
    return dc && gdi::isMeta(*dc);
}

// ==== exports without callers outside the original library =========================================
u32 WndProc(u16 h, u16 msg, u16 wp, u32 lp) { return linkProc(h, msg, wp, lp); }
s16 MfCallbackFunc(u16 hdc, FarPtr table, FarPtr rec, s16 count, FarPtr) {
    call("GDI", 176, api::Args().w(hdc).p(table).p(rec).w(u16(count)));                            // PlayMetaFileRecord
    return 1;
}
u16 leCreateInvisible(FarPtr client, FarPtr cls, u32 doc, FarPtr name, FarPtr out, u16 render, u16 fmt, u16 activate) {
    auto c = argString(cls);
    api::Scratch proto{std::string_view(kEditing)};
    return c ? createEmbedded(proto, {client, doc, name, out}, *c, nullptr, render, fmt, false, activate, OLE_CREATEINVISIBLE) : u16(OLE_ERROR_ADDRESS);
}
// Network drives of links: the drives of this system never change, so there is nothing to look up.
s16 ConnectDlgProc(u16, u16, u16, u32) { return 0; }
u16 SetNetName(FarPtr) { return OLE_OK; }
u16 CheckNetDrive(FarPtr, u16) { return OLE_OK; }
u16 SetNextNetDrive(FarPtr, FarPtr, FarPtr) { return OLE_ERROR_DRIVE; }
u16 GetTaskVisibleWindow(u16 task, FarPtr out) {
    if (!mem::valid(out, 2, true)) return 0;
    HWND16 found = 0;
    user::forEachTopLevel([&](user::Wnd* w) { if (!found && w->task && w->task->h == task && user::isVisibleDeep(w)) found = w->h; });
    mem::wr16(out, found);
    return found != 0;
}
s16 Wep(s16) { return 1; }

void taskExit(Task& t) {
    for (size_t i = 0; i < g_docs.size();) {
        DocRef d = g_docs[i];
        if (d->task != &t) { i++; continue; }
        while (!d->objs.empty()) { ObjRef o = d->objs.back(); destroy(o); if (!d->objs.empty() && d->objs.back() == o) d->objs.pop_back(); }
        std::erase(g_docs, d);
    }
    std::vector<LinkRef> mine;
    for (auto& [w, l] : g_links) if (l->task == &t) mine.push_back(l);
    for (const LinkRef& l : mine) { hangUp(l); g_links.erase(l->me); }
}
}  // namespace

void registerOlecli() {
    user::registerBuiltinClass(kLinkClass, 0, &linkProc, 0, 0);
    api::ModuleDef& m = api::module("OLECLI");
    m.fn(1, "WEP", &Wep);
    m.fn(2, "OLEDELETE", &Via<VtDelete, &objRelease>::call);
    m.fn(3, "OLESAVETOSTREAM", &Via<VtSaveToStream, &objSaveToStream>::call);
    m.fn(4, "OLELOADFROMSTREAM", &OleLoadFromStream);
    m.fn(6, "OLECLONE", &Via<VtClone, &objClone>::call);
    m.fn(7, "OLECOPYFROMLINK", &OleCopyFromLink);
    m.fn(8, "OLEEQUAL", &Via<VtEqual, &objEqual>::call);
    m.fn(9, "OLEQUERYLINKFROMCLIP", &OleQueryLinkFromClip);
    m.fn(10, "OLEQUERYCREATEFROMCLIP", &OleQueryCreateFromClip);
    m.fn(11, "OLECREATELINKFROMCLIP", &OleCreateLinkFromClip);
    m.fn(12, "OLECREATEFROMCLIP", &OleCreateFromClip);
    m.fn(13, "OLECOPYTOCLIPBOARD", &Via<VtCopyToClipboard, &objCopyToClipboard>::call);
    m.fn(14, "OLEQUERYTYPE", &Via<VtQueryType, &objQueryType>::call);
    m.fn(15, "OLESETHOSTNAMES", &Via<VtSetHostNames, &objSetHostNames>::call);
    m.fn(16, "OLESETTARGETDEVICE", &Via<VtSetTargetDevice, &objSetTargetDevice>::call);
    m.fn(17, "OLESETBOUNDS", &Via<VtSetBounds, &objSetBounds>::call);
    m.fn(18, "OLEQUERYBOUNDS", &Via<VtQueryBounds, &objQueryBounds>::call);
    m.fn(19, "OLEDRAW", &Via<VtDraw, &objDraw>::call);
    m.fn(20, "OLEQUERYOPEN", &Via<VtQueryOpen, &objQueryOpen>::call);
    m.fn(21, "OLEACTIVATE", &Via<VtActivate, &objActivate>::call);
    m.fn(22, "OLEUPDATE", &Via<VtUpdate, &objUpdate>::call);
    m.fn(23, "OLERECONNECT", &Via<VtReconnect, &objReconnect>::call);
    m.fn(24, "OLEGETLINKUPDATEOPTIONS", &Via<VtGetLinkUpdateOptions, &objGetUpdateOptions>::call);
    m.fn(25, "OLESETLINKUPDATEOPTIONS", &Via<VtSetLinkUpdateOptions, &objSetUpdateOptions>::call);
    m.fn(26, "OLEENUMFORMATS", &Via<VtEnumFormats, &objEnumFormats>::call);
    m.fn(27, "OLECLOSE", &Via<VtClose, &objClose>::call);
    m.fn(28, "OLEGETDATA", &Via<VtGetData, &objGetData>::call);
    m.fn(29, "OLESETDATA", &Via<VtSetData, &objSetData>::call);
    m.fn(30, "OLEQUERYPROTOCOL", &Via<VtQueryProtocol, &objQueryProtocol>::call);
    m.fn(31, "OLEQUERYOUTOFDATE", &Via<VtQueryOutOfDate, &objQueryOutOfDate>::call);
    m.fn(32, "OLEOBJECTCONVERT", &Via<VtObjectConvert, &objConvert>::call);
    m.fn(33, "OLECREATEFROMTEMPLATE", &OleCreateFromTemplate);
    m.fn(34, "OLECREATE", &OleCreate);
    m.fn(35, "OLEQUERYRELEASESTATUS", &Via<VtQueryReleaseStatus, &objQueryReleaseStatus>::call);
    m.fn(36, "OLEQUERYRELEASEERROR", &Via<VtQueryReleaseError, &objQueryReleaseError>::call);
    m.fn(37, "OLEQUERYRELEASEMETHOD", &Via<VtQueryReleaseMethod, &objQueryReleaseMethod>::call);
    m.fn(38, "OLECREATEFROMFILE", &OleCreateFromFile);
    m.fn(39, "OLECREATELINKFROMFILE", &OleCreateLinkFromFile);
    m.fn(40, "OLERELEASE", &Via<VtRelease, &objRelease>::call);
    m.fn(41, "OLEREGISTERCLIENTDOC", &OleRegisterClientDoc);
    m.fn(42, "OLEREVOKECLIENTDOC", &OleRevokeClientDoc);
    m.fn(43, "OLERENAMECLIENTDOC", &OleRenameClientDoc);
    m.fn(44, "OLEREVERTCLIENTDOC", &OleRevertClientDoc);
    m.fn(45, "OLESAVEDCLIENTDOC", &OleSavedClientDoc);
    m.fn(46, "OLERENAME", &Via<VtRename, &objRename>::call);
    m.fn(47, "OLEENUMOBJECTS", &OleEnumObjects);
    m.fn(48, "OLEQUERYNAME", &Via<VtQueryName, &objQueryName>::call);
    m.fn(49, "OLESETCOLORSCHEME", &Via<VtSetColorScheme, &objSetColorScheme>::call);
    m.fn(50, "OLEREQUESTDATA", &Via<VtRequestData, &objRequestData>::call);
    m.fn(54, "OLELOCKSERVER", &OleLockServer);
    m.fn(55, "OLEUNLOCKSERVER", &OleUnlockServer);
    m.fn(56, "OLEQUERYSIZE", &Via<VtQuerySize, &objQuerySize>::call);
    m.fn(57, "OLEEXECUTE", &Via<VtExecute, &objExecute>::call);
    m.fn(58, "OLECREATEINVISIBLE", &OleCreateInvisible);
    m.fn(59, "OLEQUERYCLIENTVERSION", &OleQueryClientVersion);
    m.fn(60, "OLEISDCMETA", &OleIsDcMeta);
    m.fn(100, "DOCWNDPROC", &WndProc);
    m.fn(101, "SRVRWNDPROC", &WndProc);
    m.fn(102, "MFCALLBACKFUNC", &MfCallbackFunc);

    // What an object handler calls to get the standard behaviour.
    m.fn(110, "DEFLOADFROMSTREAM", &defLoadFromStream);
    m.fn(111, "DEFCREATEFROMCLIP", &defCreateFromClip);
    m.fn(112, "DEFCREATELINKFROMCLIP", &defCreateLinkFromClip);
    m.fn(113, "DEFCREATEFROMTEMPLATE", &defCreateFromTemplate);
    m.fn(114, "DEFCREATE", &defCreate);
    m.fn(115, "DEFCREATEFROMFILE", &defCreateFromFile);
    m.fn(116, "DEFCREATELINKFROMFILE", &defCreateLinkFromFile);
    m.fn(117, "DEFCREATEINVISIBLE", &defCreateInvisible);

    // The original keeps a set of methods for each kind of object and data. Here they are the same functions,
    // which look at the object; the names stay because they are exports.
    m.fn(200, "LERELEASE", &objRelease);
    m.fn(201, "LESHOW", &objShow);
    m.fn(202, "LEGETDATA", &objGetData);
    m.fn(203, "LESETDATA", &objSetData);
    m.fn(204, "LESETHOSTNAMES", &objSetHostNames);
    m.fn(205, "LESETTARGETDEVICE", &objSetTargetDevice);
    m.fn(206, "LESETBOUNDS", &objSetBounds);
    m.fn(207, "LESAVETOSTREAM", &objSaveToStream);
    m.fn(208, "LECLONE", &objClone);
    m.fn(209, "LECOPYFROMLINK", &objCopyFromLink);
    m.fn(210, "LEEQUAL", &objEqual);
    m.fn(211, "LECOPY", &objCopyToClipboard);
    m.fn(212, "LEQUERYTYPE", &objQueryType);
    m.fn(213, "LEQUERYBOUNDS", &objQueryBounds);
    m.fn(214, "LEDRAW", &objDraw);
    m.fn(215, "LEQUERYOPEN", &objQueryOpen);
    m.fn(216, "LEACTIVATE", &objActivate);
    m.fn(218, "LEUPDATE", &objUpdate);
    m.fn(219, "LERECONNECT", &objReconnect);
    m.fn(220, "LEENUMFORMAT", &objEnumFormats);
    m.fn(221, "LEQUERYPROTOCOL", &objQueryProtocol);
    m.fn(222, "LEQUERYOUTOFDATE", &objQueryOutOfDate);
    m.fn(223, "LEOBJECTCONVERT", &objConvert);
    m.fn(224, "LECHANGEDATA", &objChangeData);
    m.fn(225, "LECLOSE", &objClose);
    m.fn(226, "LEGETUPDATEOPTIONS", &objGetUpdateOptions);
    m.fn(227, "LESETUPDATEOPTIONS", &objSetUpdateOptions);
    m.fn(228, "LEEXECUTE", &objExecute);
    m.fn(229, "LEOBJECTLONG", &objObjectLong);
    m.fn(230, "LECREATEINVISIBLE", &leCreateInvisible);
    struct Set { u16 base; const char *release, *get, *save, *clone, *equal, *copy, *bounds, *draw, *formats, *change; };
    static constexpr Set kSets[] = {
        {300, "MFRELEASE", "MFGETDATA", "MFSAVETOSTREAM", "MFCLONE", "MFEQUAL", "MFCOPY", "MFQUERYBOUNDS", "MFDRAW", "MFENUMFORMAT", "MFCHANGEDATA"},
        {400, "BMRELEASE", "BMGETDATA", "BMSAVETOSTREAM", "BMCLONE", "BMEQUAL", "BMCOPY", "BMQUERYBOUNDS", "BMDRAW", "BMENUMFORMAT", "BMCHANGEDATA"},
        {500, "DIBRELEASE", "DIBGETDATA", "DIBSAVETOSTREAM", "DIBCLONE", "DIBEQUAL", "DIBCOPY", "DIBQUERYBOUNDS", "DIBDRAW", "DIBENUMFORMAT", "DIBCHANGEDATA"},
        {600, "GENRELEASE", "GENGETDATA", "GENSAVETOSTREAM", "GENCLONE", "GENEQUAL", "GENCOPY", "GENQUERYBOUNDS", "GENDRAW", "GENENUMFORMAT", "GENCHANGEDATA"}};
    for (const Set& s : kSets) {
        const u16 n = s.base, late = u16(s.base == 600 ? 1 : 0);                 // GENSETDATA comes in between
        m.fn(n, s.release, &objRelease);
        m.fn(u16(n + 1), s.get, &objGetData);
        m.fn(u16(n + 2 + late), s.save, &objSaveToStream);
        m.fn(u16(n + 3 + late), s.clone, &objClone);
        m.fn(u16(n + 4 + late), s.equal, &objEqual);
        m.fn(u16(n + 5 + late), s.copy, &objCopyToClipboard);
        m.fn(u16(n + 7 + late), s.bounds, &objQueryBounds);
        m.fn(u16(n + 8 + late), s.draw, &objDraw);
        m.fn(u16(n + 9 + late), s.formats, &objEnumFormats);
        m.fn(u16(n + 10 + late), s.change, &objChangeData);
    }
    m.fn(602, "GENSETDATA", &objSetData);
    m.fn(701, "ERRSHOW", &objShow);
    m.fn(702, "ERRSETDATA", &objSetData);
    m.fn(703, "ERRSETHOSTNAMES", &objSetHostNames);
    m.fn(704, "ERRSETTARGETDEVICE", &objSetTargetDevice);
    m.fn(705, "ERRSETBOUNDS", &objSetBounds);
    m.fn(706, "ERRCOPYFROMLINK", &objCopyFromLink);
    m.fn(707, "ERRQUERYOPEN", &objQueryOpen);
    m.fn(708, "ERRACTIVATE", &objActivate);
    m.fn(709, "ERRCLOSE", &objClose);
    m.fn(710, "ERRUPDATE", &objUpdate);
    m.fn(711, "ERRRECONNECT", &objReconnect);
    m.fn(712, "ERRQUERYPROTOCOL", &objQueryProtocol);
    m.fn(713, "ERRQUERYOUTOFDATE", &objQueryOutOfDate);
    m.fn(714, "ERROBJECTCONVERT", &objConvert);
    m.fn(715, "ERRGETUPDATEOPTIONS", &objGetUpdateOptions);
    m.fn(716, "ERRSETUPDATEOPTIONS", &objSetUpdateOptions);
    m.fn(717, "ERREXECUTE", &objExecute);
    m.fn(718, "ERROBJECTLONG", &objObjectLong);
    m.fn(800, "PBLOADFROMSTREAM", &defLoadFromStream);
    m.fn(801, "PBCREATEFROMCLIP", &defCreateFromClip);
    m.fn(802, "PBCREATELINKFROMCLIP", &defCreateLinkFromClip);
    m.fn(803, "PBCREATEFROMTEMPLATE", &defCreateFromTemplate);
    m.fn(804, "PBCREATE", &defCreate);
    m.fn(805, "PBDRAW", &objDraw);
    m.fn(806, "PBQUERYBOUNDS", &objQueryBounds);
    m.fn(807, "PBCOPYTOCLIPBOARD", &objCopyToClipboard);
    m.fn(808, "PBCREATEFROMFILE", &defCreateFromFile);
    m.fn(809, "PBCREATELINKFROMFILE", &defCreateLinkFromFile);
    m.fn(810, "PBENUMFORMATS", &objEnumFormats);
    m.fn(811, "PBGETDATA", &objGetData);
    m.fn(812, "PBCREATEINVISIBLE", &defCreateInvisible);
    m.fn(910, "OBJQUERYNAME", &objQueryName);
    m.fn(911, "OBJRENAME", &objRename);
    m.fn(912, "OBJQUERYTYPE", &objQueryType);
    m.fn(913, "OBJQUERYSIZE", &objQuerySize);
    m.fn(950, "CONNECTDLGPROC", &ConnectDlgProc);
    m.fn(951, "SETNETNAME", &SetNetName);
    m.fn(952, "CHECKNETDRIVE", &CheckNetDrive);
    m.fn(953, "SETNEXTNETDRIVE", &SetNextNetDrive);
    m.fn(954, "GETTASKVISIBLEWINDOW", &GetTaskVisibleWindow);
    sched::onTaskExit(taskExit);
}
}  // namespace ext
