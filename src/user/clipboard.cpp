// Clipboard. Windows side: a list of formats with handles, delayed rendering and the viewer chain.
// Mac side: text, pictures and RTF are exchanged with the pasteboard. What another Mac program copied is
// noticed by its serial number whenever the guest looks at the clipboard and converted when it is asked
// for; what the guest copied goes out a moment after CloseClipboard, when its program is idle again and
// can render delayed formats.
#include <algorithm>
#include <cmath>

#include "user/msgq.h"

namespace user {
// ---- shared with res.cpp -------------------------------------------------------------------------
namespace {
u16 keeper() { static Module* m = kernel::findModule("USER"); return m ? m->h : 0; }
}  // namespace
u16 newBlock(const void* data, u32 size) {
    u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_SHARE, std::max<u32>(size, 1), keeper());
    if (!h) return 0;
    FarPtr p = kernel::globalLock(h);
    if (size) std::memcpy(mem::hugePtr(p, size), data, size);
    kernel::globalUnlock(h);
    return h;
}
std::vector<u8> blockBytes(u16 h) {
    u32 n = h ? kernel::globalSize(h) : 0;
    if (!n) return {};
    FarPtr p = kernel::globalLock(h);
    if (!p) return {};
    const u8* d = mem::hugePtr(p, n);
    std::vector<u8> r(d, d + n);
    kernel::globalUnlock(h);
    return r;
}
std::vector<u8> imageToDib(const HostImage& img) {
    int stride = (img.w * 3 + 3) & ~3;
    std::vector<u8> d(size_t(40 + stride * img.h), 0);
    auto put32 = [&](size_t o, u32 v) { std::memcpy(&d[o], &v, 4); };
    put32(0, 40); put32(4, u32(img.w)); put32(8, u32(img.h));
    d[12] = 1; d[14] = 24;
    put32(20, u32(stride * img.h));
    for (int y = 0; y < img.h; y++) {
        u8* row = &d[size_t(40 + stride * (img.h - 1 - y))];
        for (int x = 0; x < img.w; x++) {
            u32 p = img.px[size_t(y) * size_t(img.w) + size_t(x)];
            u32 a = p >> 24;                         // premultiplied: add what shines through from white
            for (int c = 0; c < 3; c++) row[x * 3 + c] = u8(std::min<u32>(255, ((p >> (8 * c)) & 0xFF) + 255 - a));
        }
    }
    return d;
}

namespace {

struct Entry {
    u16 fmt = 0;
    u16 h = 0;                 // 0: rendered on demand, by the owner or from host data
    bool host = false;         // content waits in g_host
    bool fresh = false;        // set since OpenClipboard, still the program's memory block
};
std::vector<Entry> g_entries;
bool g_open = false;
Task* g_openTask = nullptr;
HWND16 g_openWnd = 0, g_owner = 0, g_viewer = 0;
bool g_changed = false, g_export = false;
// Owners answering WM_RENDERFORMAT or WM_RENDERALLFORMATS may set data without opening. There can be several: one
// that is asked while its program ends, for instance, and another one that a program waits for.
std::vector<HWND16> g_rendering;
struct Rendering {
    const HWND16 h;
    explicit Rendering(HWND16 owner) : h(owner) { g_rendering.push_back(h); }
    ~Rendering() { g_rendering.erase(std::find(g_rendering.begin(), g_rendering.end(), h)); }
};
u32 g_hostSerial = 0;
bool g_hostKnown = false;
sched::Clock::time_point g_hostSince, g_hostLooked;         // of g_hostSerial: first seen, last read
ClipboardData g_host;

u16 rtfFormat() { static const u16 f = registerString("Rich Text Format"); return f; }

enum class Kind { Global, Gdi, Metafile, Foreign };
Kind kindOf(u16 fmt) {
    if (fmt == CF_BITMAP || fmt == CF_PALETTE || fmt == CF_DSPBITMAP || (fmt >= CF_GDIOBJFIRST && fmt <= CF_GDIOBJLAST)) return Kind::Gdi;
    if (fmt == CF_METAFILEPICT || fmt == CF_DSPMETAFILEPICT) return Kind::Metafile;
    if (fmt == CF_OWNERDISPLAY || (fmt >= CF_PRIVATEFIRST && fmt <= CF_PRIVATELAST)) return Kind::Foreign;
    return Kind::Global;
}
Entry* entry(u16 fmt) {
    for (Entry& e : g_entries) if (e.fmt == fmt) return &e;
    return nullptr;
}

std::string blockText(u16 h) {
    std::vector<u8> b = blockBytes(h);
    return {b.begin(), std::find(b.begin(), b.end(), 0)};
}
u16 textBlock(const std::string& s) { return newBlock(s.c_str(), u32(s.size() + 1)); }

void freeHandle(u16 fmt, u16 h) {
    if (!h) return;
    switch (kindOf(fmt)) {
    case Kind::Gdi: gdi::deleteObject(h); break;
    case Kind::Metafile: {
        std::vector<u8> b = blockBytes(h);
        if (b.size() >= 8) callApi("GDI", 127, api::Args().w(u16(b[6] | b[7] << 8)));   // DeleteMetaFile
        kernel::globalFree(h);
        break;
    }
    case Kind::Global: kernel::globalFree(h); break;
    case Kind::Foreign: break;                       // the owner cleans up in WM_DESTROYCLIPBOARD
    }
}
void clearEntries() {
    std::vector<Entry> old;
    old.swap(g_entries);
    for (const Entry& e : old) freeHandle(e.fmt, e.h);
}

// Gives the clipboard its own copy, so that the end of the program cannot take the data away.
void adopt(Entry& e) {
    if (!e.fresh) return;
    e.fresh = false;
    if (!e.h) return;
    switch (kindOf(e.fmt)) {
    case Kind::Gdi: gdi::setObjectOwner(e.h, 0); break;
    case Kind::Metafile: {
        std::vector<u8> b = blockBytes(e.h);
        if (b.size() >= 8) gdi::setObjectOwner(u16(b[6] | b[7] << 8), 0);
        [[fallthrough]];
    }
    case Kind::Global: {
        std::vector<u8> b = blockBytes(e.h);
        u16 copy = b.empty() ? 0 : newBlock(b.data(), u32(b.size()));
        if (copy) { kernel::globalFree(e.h); e.h = copy; }
        break;
    }
    case Kind::Foreign: break;
    }
}

// ---- pictures ------------------------------------------------------------------------------------
HostImage metafileImage(u16 h) {
    std::vector<u8> b = blockBytes(h);
    if (b.size() < 8) return {};
    auto word = [&](size_t o) { return s16(b[o] | b[o + 1] << 8); };
    int mm = word(0), xe = std::abs(word(2)), ye = std::abs(word(4));
    double unit = 96.0 / 2540;                       // MM_ISOTROPIC, MM_ANISOTROPIC, MM_HIMETRIC: 0.01 mm
    if (mm == MM_TEXT) unit = 1;
    else if (mm == MM_LOMETRIC) unit *= 10;
    else if (mm == MM_LOENGLISH) unit = 0.96;
    else if (mm == MM_HIENGLISH) unit = 0.096;
    else if (mm == MM_TWIPS) unit = 96.0 / 1440;
    int w = int(std::lround(xe * unit)), hgt = int(std::lround(ye * unit));
    if (w <= 0 || hgt <= 0) { w = 320; hgt = 240; }
    w = std::min(w, 2000); hgt = std::min(hgt, 2000);
    u16 copy = u16(callApi("GDI", 151, api::Args().w(u16(word(6))).p({})));      // CopyMetaFile to memory
    u16 bits = copy ? u16(callApi("GDI", 159, api::Args().w(copy))) : 0;         // GetMetaFileBits
    std::vector<u8> data = blockBytes(bits);
    if (bits) kernel::globalFree(bits);
    if (data.empty()) return {};
    auto surf = std::make_shared<Surface>(w, hgt, 1);
    HDC16 dc = gdi::createWindowDC(0);
    gdi::bindWindowDC(dc, surf, 0, 0, w, hgt, Region(Rect{0, 0, w, hgt}), [](Rect) {});
    Rect vp{0, 0, w, hgt};
    bool ok = gdi::playMetafile(dc, data.data(), u32(data.size()), &vp);
    gdi::unbindWindowDC(dc);
    gdi::deleteDC(dc);
    HostImage img;
    if (ok) { img.w = w; img.h = hgt; img.px = surf->px; }
    return img;
}

// ---- host ----------------------------------------------------------------------------------------
void notifyViewer() {
    if (wnd(g_viewer)) sendMsg(g_viewer, WM_DRAWCLIPBOARD, wnd(g_owner) ? g_owner : 0, 0);
}

// Another Mac program copied something: its data replaces ours.
//
// Another program first empties the clipboard and then fills it, and only the first step changes the serial number. So
// one that was found empty is looked at again for a while. Returns true when there is something new.
bool syncFromHost() {
    if (g_open) return false;
    const u32 serial = platform().clipboardSerial();
    const auto now = sched::Clock::now();
    if (g_hostKnown && serial == g_hostSerial) {
        using namespace std::chrono_literals;
        if (g_export || !g_host.empty() || !g_entries.empty() || now - g_hostSince > 3s || now - g_hostLooked < 50ms) return false;
        g_hostLooked = now;
        if (platform().getClipboard().empty()) return false;
    }
    if (g_export && g_hostKnown) g_export = false;   // the newer copy wins
    bool first = !g_hostKnown;
    g_hostKnown = true;
    if (first || serial != g_hostSerial) g_hostSince = now;
    g_hostLooked = now;
    g_hostSerial = serial;
    ClipboardData d = platform().getClipboard();
    if (first && d.empty()) return false;
    HWND16 owner = g_owner;
    g_owner = 0;
    if (wnd(owner)) sendMsg(owner, WM_DESTROYCLIPBOARD, 0, 0);
    clearEntries();
    g_host = std::move(d);
    auto add = [](u16 f) { Entry e; e.fmt = f; e.host = true; g_entries.push_back(e); };
    if (g_host.rtf) add(rtfFormat());
    if (g_host.textUtf8) add(CF_TEXT);
    if (g_host.image) { add(CF_BITMAP); add(CF_DIB); }
    notifyViewer();
    return true;
}

u16 fromHostData(u16 fmt) {
    if (fmt == CF_TEXT && g_host.textUtf8) {
        std::string s = text::fromUtf8(*g_host.textUtf8), out;
        out.reserve(s.size() + 64);
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == '\r') { out += "\r\n"; if (i + 1 < s.size() && s[i + 1] == '\n') i++; }
            else if (s[i] == '\n') out += "\r\n";
            else if (s[i]) out += s[i];
        }
        if (out.size() > 0xFFFE) out.resize(0xFFFE);  // one segment is all a 16-bit program expects
        return textBlock(out);
    }
    if (fmt == rtfFormat() && g_host.rtf) return textBlock(*g_host.rtf);
    if ((fmt == CF_DIB || fmt == CF_BITMAP) && g_host.image) {
        std::vector<u8> dib = imageToDib(g_host.image);
        if (fmt == CF_DIB) return newBlock(dib.data(), u32(dib.size()));
        HGDIOBJ16 b = gdi::dibToBitmap(dib.data(), u32(dib.size()));
        if (b) gdi::setObjectOwner(b, 0);
        return b;
    }
    return 0;
}

// Handle of a format that is really on the clipboard, rendering it if necessary.
u16 realize(u16 fmt) {
    Entry* e = entry(fmt);
    if (!e) return 0;
    if (e->h || fmt == CF_OWNERDISPLAY) return e->h;
    if (e->host) {
        u16 h = fromHostData(fmt);
        if ((e = entry(fmt))) { e->h = h; e->host = false; }
        return h;
    }
    if (!wnd(g_owner)) return 0;
    {
        Rendering owner(g_owner);
        sendMsg(owner.h, WM_RENDERFORMAT, fmt, 0);
    }
    e = entry(fmt);
    if (!e) return 0;
    if (!g_open) adopt(*e);
    return e->h;
}

// Formats Windows derives from others.
u16 sourceOf(u16 fmt) {
    if (entry(fmt)) return fmt;
    if (fmt == CF_TEXT && entry(CF_OEMTEXT)) return CF_OEMTEXT;
    if (fmt == CF_OEMTEXT && entry(CF_TEXT)) return CF_TEXT;
    if (fmt == CF_BITMAP && entry(CF_DIB)) return CF_DIB;
    if (fmt == CF_DIB && entry(CF_BITMAP)) return CF_BITMAP;
    return 0;
}
u16 fetch(u16 fmt) {
    u16 src = sourceOf(fmt);
    if (!src) return 0;
    u16 h = realize(src);
    if (src == fmt || !h) return h;
    u16 r = 0;
    if (fmt == CF_TEXT) r = textBlock(text::oemToAnsi(blockText(h)));
    else if (fmt == CF_OEMTEXT) r = textBlock(text::ansiToOem(blockText(h)));
    else if (fmt == CF_BITMAP) {
        std::vector<u8> d = blockBytes(h);
        r = gdi::dibToBitmap(d.data(), u32(d.size()));
        if (r) gdi::setObjectOwner(r, 0);
    } else if (fmt == CF_DIB) {
        std::vector<u8> d = gdi::bitmapToDib(h);
        if (!d.empty()) r = newBlock(d.data(), u32(d.size()));
    }
    if (r) { Entry e; e.fmt = fmt; e.h = r; g_entries.push_back(e); }
    return r;
}
std::vector<u16> formats() {
    std::vector<u16> f;
    for (const Entry& e : g_entries) f.push_back(e.fmt);
    for (u16 x : {CF_TEXT, CF_OEMTEXT, CF_BITMAP, CF_DIB})
        if (!entry(x) && sourceOf(x)) f.push_back(x);
    return f;
}

void exportToHost(bool render) {
    g_export = false;
    ClipboardData d;
    auto get = [&](u16 fmt) -> u16 {
        Entry* e = entry(fmt);
        return !e ? 0 : e->h || render ? realize(fmt) : e->h;
    };
    if (u16 h = get(CF_TEXT)) d.textUtf8 = blockText(h);
    else if (u16 o = get(CF_OEMTEXT)) d.textUtf8 = text::oemToAnsi(blockText(o));
    if (d.textUtf8) {
        std::string s = text::toUtf8(*d.textUtf8), out;
        for (size_t i = 0; i < s.size(); i++) if (!(s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n')) out += s[i];
        d.textUtf8 = std::move(out);
    }
    if (u16 h = get(rtfFormat())) d.rtf = blockText(h);
    if (u16 h = get(CF_BITMAP)) d.image = gdi::bitmapToImage(h);
    else if (u16 b = get(CF_DIB)) {
        std::vector<u8> bytes = blockBytes(b);
        if (HGDIOBJ16 bmp = gdi::dibToBitmap(bytes.data(), u32(bytes.size()))) {
            d.image = gdi::bitmapToImage(bmp);
            gdi::deleteObject(bmp);
        }
    } else if (u16 m = get(CF_METAFILEPICT)) {
        d.image = metafileImage(m);
    }
    if (!d.textUtf8 && !d.rtf && !d.image && !g_entries.empty()) return;   // nothing a Mac program could use
    platform().setClipboard(d);
    g_hostSerial = platform().clipboardSerial();
    g_hostKnown = true;
}

void releaseOwner() {
    HWND16 o = g_owner;
    if (wnd(o)) sendMsg(o, WM_DESTROYCLIPBOARD, 0, 0);
}

void closeNow() {
    g_open = false;
    g_openTask = nullptr;
    g_openWnd = 0;
    if (!g_changed) return;
    g_changed = false;
    for (Entry& e : g_entries) adopt(e);
    g_export = true;
    notifyViewer();
}

// The owner goes away: it must turn promises into data now.
void renderAll(HWND16 owner) {
    bool pending = std::any_of(g_entries.begin(), g_entries.end(), [](const Entry& e) { return !e.h && !e.host && e.fmt != CF_OWNERDISPLAY; });
    if (pending && wnd(owner)) {
        {
            Rendering rendering(owner);
            sendMsg(owner, WM_RENDERALLFORMATS, 0, 0);
        }
        if (g_open && g_openTask == sched::cur()) closeNow();
        for (Entry& e : g_entries) adopt(e);
    }
    std::erase_if(g_entries, [](const Entry& e) { return !e.h && !e.host; });
    if (g_export) exportToHost(false);
}
}  // namespace

// ---- called by msg.cpp ---------------------------------------------------------------------------
void clipboardIdle(Task* t) {
    if (!g_export || g_open) return;
    Wnd* o = wnd(g_owner);
    if (o && o->task && o->task != t) return;
    if (platform().clipboardSerial() != g_hostSerial && g_hostKnown) { g_export = false; return; }
    exportToHost(true);
}
// Nobody tells us about copies made by other Mac programs, so the program that shows the clipboard looks
// for them while it is idle. Returns true when there was something new.
static bool viewerOf(Task* t) {
    Wnd* v = wnd(g_viewer);
    return v && v->task == t;
}
bool clipboardPoll(Task* t) {
    if (g_open || !viewerOf(t)) return false;
    return syncFromHost();
}
std::optional<sched::Clock::time_point> clipboardDeadline(Task* t) {
    if (!viewerOf(t)) return {};
    return sched::Clock::now() + std::chrono::milliseconds(500);
}
void clipboardOwnerClosing(HWND16 h) { if (h && h == g_owner) renderAll(h); }
void clipboardWindowDied(HWND16 h) {
    if (g_owner == h) { renderAll(0); g_owner = 0; }
    if (g_openWnd == h) g_openWnd = 0;
    if (g_viewer == h) g_viewer = 0;
}
void clipboardTaskExit(Task& t) {
    if (g_open && g_openTask == &t) closeNow();
    if (Wnd* o = wnd(g_owner); !o || o->task == &t) {
        if (g_owner) renderAll(g_owner);
        g_owner = 0;
    }
    if (g_export) exportToHost(false);
}

// ---- for controls and ext ------------------------------------------------------------------------
void clipboardSetText(HWND16 owner, std::string_view s) {
    if (g_open && g_openTask != sched::cur()) return;
    releaseOwner();
    clearEntries();
    g_owner = owner;
    Entry e;
    e.fmt = CF_TEXT;
    e.h = textBlock(std::string(s));
    g_entries.push_back(e);
    if (g_open) { g_changed = true; return; }
    exportToHost(false);
    notifyViewer();
}
std::optional<std::string> clipboardGetText() {
    syncFromHost();
    u16 h = fetch(CF_TEXT);
    if (!h) return {};
    return blockText(h);
}

// ==== API =========================================================================================
namespace {
u16 aOpenClipboard(u16 h) {
    if (h && !wnd(h)) return 0;
    if (g_open) return 0;
    syncFromHost();
    g_open = true;
    g_openWnd = h;
    g_openTask = sched::cur();
    g_changed = false;
    return 1;
}
u16 aCloseClipboard() {
    if (!g_open || g_openTask != sched::cur()) return 0;
    closeNow();
    return 1;
}
u16 aEmptyClipboard() {
    if (!g_open || g_openTask != sched::cur()) return 0;
    releaseOwner();
    clearEntries();
    g_owner = g_openWnd;
    g_changed = true;
    return 1;
}
u16 aGetClipboardOwner() { return wnd(g_owner) ? g_owner : 0; }
u16 aSetClipboardData(u16 fmt, u16 h) {
    const bool rendering = std::any_of(g_rendering.begin(), g_rendering.end(), [](HWND16 h) { return wnd(h) && wnd(h)->task == sched::cur(); });
    if (!fmt || (!rendering && (!g_open || g_openTask != sched::cur()))) return 0;
    Entry* e = entry(fmt);
    if (e) {
        if (e->h && e->h != h) freeHandle(fmt, e->h);
    } else {
        g_entries.push_back({});
        e = &g_entries.back();
        e->fmt = fmt;
    }
    e->h = h;
    e->host = false;
    e->fresh = true;
    if (!rendering) g_changed = true;
    return h;
}
u16 aGetClipboardData(u16 fmt) {
    if (!g_open || g_openTask != sched::cur()) return 0;
    return fetch(fmt);
}
s16 aCountClipboardFormats() { syncFromHost(); return s16(formats().size()); }
u16 aEnumClipboardFormats(u16 fmt) {
    if (!g_open) return 0;
    std::vector<u16> f = formats();
    if (!fmt) return f.empty() ? 0 : f.front();
    auto it = std::find(f.begin(), f.end(), fmt);
    return it == f.end() || it + 1 == f.end() ? 0 : *(it + 1);
}
u16 aIsClipboardFormatAvailable(u16 fmt) { syncFromHost(); return sourceOf(fmt) != 0; }
s16 aGetPriorityClipboardFormat(FarPtr list, s16 n) {
    syncFromHost();
    if (g_entries.empty()) return 0;
    for (int i = 0; i < n; i++) {
        u16 f = mem::rd16(list + i * 2);
        if (sourceOf(f)) return s16(f);
    }
    return -1;
}
u16 aRegisterClipboardFormat(FarPtr name) { return registerString(mem::str(name, 255)); }
s16 aGetClipboardFormatName(u16 fmt, FarPtr buf, s16 cap) {
    std::string s = registeredString(fmt);
    if (s.empty() || cap <= 0) return 0;
    return s16(mem::putStr(buf, s, size_t(cap)));
}
u16 aSetClipboardViewer(u16 h) {
    if (!wnd(h)) return 0;
    HWND16 old = wnd(g_viewer) ? g_viewer : 0;
    g_viewer = h;
    syncFromHost();
    sendMsg(h, WM_DRAWCLIPBOARD, wnd(g_owner) ? g_owner : 0, 0);
    return old;
}
u16 aGetClipboardViewer() { return wnd(g_viewer) ? g_viewer : 0; }
u16 aChangeClipboardChain(u16 h, u16 next) {
    if (h == g_viewer) { g_viewer = wnd(next) ? next : 0; return 1; }
    if (!wnd(g_viewer)) return 0;
    return u16(sendMsg(g_viewer, WM_CHANGECBCHAIN, h, make32(next, 0)));
}
u16 aGetOpenClipboardWindow() { return g_open && wnd(g_openWnd) ? g_openWnd : 0; }
}  // namespace

void registerClipboardApi(api::ModuleDef& m) {
    m.fn(137, "OPENCLIPBOARD", &aOpenClipboard);
    m.fn(138, "CLOSECLIPBOARD", &aCloseClipboard);
    m.fn(139, "EMPTYCLIPBOARD", &aEmptyClipboard);
    m.fn(140, "GETCLIPBOARDOWNER", &aGetClipboardOwner);
    m.fn(141, "SETCLIPBOARDDATA", &aSetClipboardData);
    m.fn(142, "GETCLIPBOARDDATA", &aGetClipboardData);
    m.fn(143, "COUNTCLIPBOARDFORMATS", &aCountClipboardFormats);
    m.fn(144, "ENUMCLIPBOARDFORMATS", &aEnumClipboardFormats);
    m.fn(145, "REGISTERCLIPBOARDFORMAT", &aRegisterClipboardFormat);
    m.fn(146, "GETCLIPBOARDFORMATNAME", &aGetClipboardFormatName);
    m.fn(147, "SETCLIPBOARDVIEWER", &aSetClipboardViewer);
    m.fn(148, "GETCLIPBOARDVIEWER", &aGetClipboardViewer);
    m.fn(149, "CHANGECLIPBOARDCHAIN", &aChangeClipboardChain);
    m.fn(193, "ISCLIPBOARDFORMATAVAILABLE", &aIsClipboardFormatAvailable);
    m.fn(248, "GETOPENCLIPBOARDWINDOW", &aGetOpenClipboardWindow);
    m.fn(402, "GETPRIORITYCLIPBOARDFORMAT", &aGetPriorityClipboardFormat);
}
}  // namespace user
