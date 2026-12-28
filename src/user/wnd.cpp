// Window classes, the window tree, creation and destruction, position and state, properties,
// enumeration, and the mapping of top-level windows to host windows.
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>

#include "user/wnd_private.h"

using namespace win16;

namespace user {

thread_local bool g_hostMove = false;

namespace {

constexpr u32 kMinMaxBits = WS_MINIMIZE | WS_MAXIMIZE;
constexpr int kUseDefault = -32768;

// ---- handle table --------------------------------------------------------------------------------
// Handles are multiples of 4 and are recycled as late as possible, so a stale HWND is reported as
// invalid instead of naming a new window.
constexpr int kFirstSlot = 0x100, kSlots = 0x3C00;
Wnd* g_table[kSlots];
int g_nextSlot = kFirstSlot;
Wnd* g_desktop = nullptr;
std::unordered_map<const Wnd*, WndPriv> g_priv;
// Freed windows stay allocated for a while: a native caller that forgot to look a Wnd* up again after a
// callback then sees an empty, unlinked window instead of recycled memory.
std::deque<std::unique_ptr<Wnd>> g_graveyard;

std::vector<std::unique_ptr<WndClass>> g_classes;
std::map<std::string, ATOM16> g_classAtoms;   // upper-case name -> atom
std::map<ATOM16, std::string> g_atomNames;
ATOM16 g_nextClassAtom = 0xE000;              // clear of the global atoms, which grow from C000h

std::map<NativeProc, FarPtr> g_nativeProcs;
std::unordered_map<u32, NativeProc> g_nativeByAddr;

Task* curTask() { return sched::cur(); }

Wnd* allocWnd() {
    for (int n = 0; n < kSlots - kFirstSlot; n++) {
        int i = g_nextSlot++;
        if (g_nextSlot >= kSlots) g_nextSlot = kFirstSlot;
        if (g_table[i]) continue;
        auto* w = new Wnd();
        w->h = HWND16(i << 2);
        g_table[i] = w;
        g_priv[w];
        return w;
    }
    WARN("user", "out of window handles");
    return nullptr;
}

ATOM16 classAtom(const std::string& name) {
    std::string up = text::upperStr(name);
    if (up.size() > 1 && up[0] == '#') {
        int n = atoi(up.c_str() + 1);
        if (n > 0 && n < 0xC000) return ATOM16(n);
    }
    auto it = g_classAtoms.find(up);
    if (it != g_classAtoms.end()) return it->second;
    ATOM16 a = g_nextClassAtom++;
    g_classAtoms[up] = a;
    g_atomNames[a] = name;
    return a;
}

// Class names may be strings or atoms (selector 0).
std::string classNameArg(FarPtr p) {
    if (!p) return {};
    if (p.sel()) return mem::str(p, 255);
    auto it = g_atomNames.find(p.off());
    if (it != g_atomNames.end()) return it->second;
    if (p.off() >= 0xC000) return kernel::globalAtomName(p.off());
    return "#" + std::to_string(p.off());
}

std::string propKey(FarPtr p) {
    if (!p) return {};
    if (p.sel()) return mem::str(p, 255);
    std::string s = p.off() >= 0xC000 ? kernel::globalAtomName(p.off()) : std::string();
    return s.empty() ? "#" + std::to_string(p.off()) : s;
}

bool moduleAlive(const Module* m) {
    for (const Module* x : kernel::modules()) if (x == m) return true;
    return false;
}

// Classes of a DLL that has been unloaded in the meantime point to code that is gone.
void purgeDeadClasses() {
    std::erase_if(g_classes, [](const std::unique_ptr<WndClass>& c) {
        return !c->builtin && c->refs == 0 && c->module && !moduleAlive(c->module);
    });
}

void unlink(Wnd* w) {
    if (!w->parent) return;
    for (Wnd** pp = &w->parent->firstChild; *pp; pp = &(*pp)->next)
        if (*pp == w) { *pp = w->next; break; }
    w->next = nullptr;
}
void linkAfter(Wnd* w, Wnd* prev) {   // prev = nullptr: top
    Wnd** pp = prev ? &prev->next : &w->parent->firstChild;
    w->next = *pp;
    *pp = w;
}
Wnd* prevSibling(const Wnd* w) {
    if (!w->parent) return nullptr;
    Wnd* p = nullptr;
    for (Wnd* s = w->parent->firstChild; s && s != w; s = s->next) p = s;
    return p;
}
Wnd* lastChild(const Wnd* w) {
    Wnd* c = w->firstChild;
    while (c && c->next) c = c->next;
    return c;
}
bool topmost(const Wnd* w) { return w->exStyle & WS_EX_TOPMOST; }

// Last topmost sibling, i.e. what an ordinary top-level window goes below when it is raised.
Wnd* lastTopmost(const Wnd* w) {
    Wnd* r = nullptr;
    for (Wnd* s = w->parent->firstChild; s; s = s->next)
        if (s != w && topmost(s)) r = s;
    return r;
}

// Moves w in the Z order. Returns true when the order changed.
bool restack(Wnd* w, HWND16 after) {
    if (after == w->h) return false;
    Wnd* prevOld = prevSibling(w);
    bool top = isTop(w);
    if (top && after == HWND_TOPMOST) w->exStyle |= WS_EX_TOPMOST;
    if (top && (after == HWND_NOTOPMOST || after == HWND_BOTTOM)) w->exStyle &= ~u32(WS_EX_TOPMOST);
    Wnd* prev = nullptr;
    if (after == HWND_BOTTOM) {
        unlink(w);
        prev = lastChild(w->parent);
    } else if (after == HWND_TOP || after == HWND_TOPMOST || after == HWND_NOTOPMOST) {
        prev = top && !topmost(w) ? lastTopmost(w) : nullptr;
        unlink(w);
    } else {
        Wnd* a = wnd(after);
        if (!a || a->parent != w->parent) return false;
        if (top && topmost(a) && !topmost(w)) a = lastTopmost(w);
        unlink(w);
        prev = a;
    }
    linkAfter(w, prev);
    return prevSibling(w) != prevOld;
}

// Keeps owned windows above their owner after w moved. A topmost window takes them along.
void restackOwned(Wnd* w) {
    std::vector<HWND16> owned;
    for (Wnd* s = g_desktop->firstChild; s; s = s->next) if (s->owner == w && s != w) owned.push_back(s->h);
    for (HWND16 h : owned) {
        Wnd* o = wnd(h);
        if (!o || (topmost(o) && !topmost(w))) continue;
        if (topmost(w) && !topmost(o)) {
            o->exStyle |= WS_EX_TOPMOST;
            syncHostWindow(o);
        }
        bool above = false;
        for (Wnd* s = o->next; s; s = s->next) if (s == w) { above = true; break; }
        if (!above) {
            Wnd* before = prevSibling(w);
            unlink(o);
            linkAfter(o, before);
        }
        restackOwned(o);
    }
}

// ---- host windows --------------------------------------------------------------------------------
Rect surfaceRectOf(const Wnd* w) {
    Rect r = w->window;
    if (hasNativeCaption(w)) r.top = std::min(r.top + captionHeight(), r.bottom);
    return r;
}

HostWin ownerHost(const Wnd* w) {
    for (const Wnd* o = w->owner; o; o = o->owner)
        if (o->host) return o->host;
    return 0;
}

bool closeAllowed(Wnd* w) {
    if (!(w->style & WS_SYSMENU) || (w->cls && (w->cls->style & CS_NOCLOSE))) return false;
    if (!w->sysMenu) return true;
    u16 st = u16(callUserApi("GETMENUSTATE", api::Args().w(w->sysMenu).w(SC_CLOSE).w(MF_BYCOMMAND)));
    return st == 0xFFFF ? false : !(st & (MF_GRAYED | MF_DISABLED));
}

// The screen shows through whatever a pop-up does not paint (WinHelp's pop-up topics leave out the corners
// beside their shadow).
bool seeThrough(const Wnd* w) { return isTop(w) && !hasNativeCaption(w) && w->cls && !w->cls->builtin; }

HostWindowDesc describe(Wnd* w) {
    HostWindowDesc d;
    d.hwnd = w->h;
    d.owner = ownerHost(w);
    d.frame = w->window;
    d.title = text::toUtf8(w->text);
    d.hasCaption = hasNativeCaption(w);
    d.resizable = w->style & WS_THICKFRAME;
    d.minimizable = d.hasCaption && (w->style & WS_MINIMIZEBOX);
    d.maximizable = d.hasCaption && (w->style & WS_MAXIMIZEBOX);
    d.closable = d.hasCaption && closeAllowed(w);
    d.dialog = isDialogClass(w) || (w->exStyle & WS_EX_DLGMODALFRAME);
    d.popup = !d.hasCaption;
    d.topmost = topmost(w);
    d.seeThrough = seeThrough(w);
    return d;
}

// Colour a fresh surface starts with, so a window never flashes white before its first erase.
u32 startPixel(const Wnd* w) {
    u16 b = w->cls ? w->cls->hbrBackground : 0;
    u32 c = b >= 1 && b <= COLOR_ENDCOLORS + 1 ? gdi::sysColor(b - 1) : 0xFFFFFF;
    return 0xFF000000u | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
}

// Makes the surface match the window rect; keeps the client pixels. oldClient = client origin relative
// to the old surface. Returns true when a new surface was made.
bool fitSurface(Wnd* w, Point oldClient) {
    Rect sr = surfaceRectOf(w);
    int cw = std::max(1, sr.w()), ch = std::max(1, sr.h()), scale = std::max(1, platform().scale());
    if (w->surface && w->surface->w == cw && w->surface->h == ch && w->surface->scale == scale && w->surface->seeThrough == seeThrough(w)) {
        w->surfaceRect = sr;
        return false;
    }
    auto ns = std::make_shared<Surface>(cw, ch, scale);
    ns->seeThrough = seeThrough(w);
    std::fill(ns->px.begin(), ns->px.end(), ns->seeThrough ? 0u : startPixel(w));
    if (w->surface && w->surface->scale == scale) {
        Surface& os = *w->surface;
        std::scoped_lock lk(os.mu);
        int nx = w->client.left - sr.left, ny = w->client.top - sr.top;
        int sx = std::max(0, oldClient.x), sy = std::max(0, oldClient.y);
        int cols = std::min(os.w - sx, cw - nx), rows = std::min(os.h - sy, ch - ny);
        if (cols > 0 && rows > 0 && nx >= 0 && ny >= 0)
            for (int y = 0; y < rows * scale; y++)
                std::memcpy(&ns->px[size_t(ny * scale + y) * size_t(ns->pw()) + size_t(nx * scale)],
                            &os.px[size_t(sy * scale + y) * size_t(os.pw()) + size_t(sx * scale)],
                            size_t(cols * scale) * 4);
    }
    w->surface = std::move(ns);
    w->surfaceRect = sr;
    return true;
}

// A top-level window has all its pixels in memory. Sizes may come from a damaged file (a dialog of 32767 by 32767
// units would take 70 GB), so nothing gets larger than the largest screens.
Rect limitSize(const Wnd* w, Rect r) {
    if (!isTop(w)) return r;
    constexpr int kMaxSide = 8192;
    constexpr int kMaxPoints = 1 << 25;
    r.right = std::min(r.right, r.left + kMaxSide);
    r.bottom = std::min(r.bottom, r.top + std::min(kMaxSide, kMaxPoints / std::max(1, r.w())));
    return r;
}

// The Mac menu bar covers the top of the screen and AppKit refuses titled windows underneath it, so
// the guest gets the corrected position right away instead of a surprise move.
Rect constrainTop(const Wnd* w, Rect r) {
    if (!isTop(w) || !hasNativeCaption(w) || (w->style & WS_MINIMIZE)) return r;
    const Rect wa = platform().workArea();
    if (r.top < wa.top) r = r.offset(0, wa.top - r.top);
    // Sized to the whole screen: the menu bar has taken its share of it.
    int sw = 0, sh = 0;
    platform().screenSize(sw, sh);
    if ((w->style & WS_THICKFRAME) && r.h() >= sh - wa.top && r.h() > wa.h() && r.bottom > wa.bottom) r.bottom = std::max(wa.bottom, r.top + captionHeight());
    return r;
}

// Title patterns "NOTEPAD - FOO.TXT", "FOO.TXT - Notepad", "App - [C:\DIR\FOO.TXT]": returns the host path of an
// existing document, for the proxy icon.
std::string documentFromTitle(const std::string& title) {
    std::vector<std::string> parts;
    size_t from = 0, dash;
    while ((dash = title.find(" - ", from)) != std::string::npos) {
        parts.push_back(title.substr(from, dash - from));
        from = dash + 3;
    }
    parts.push_back(title.substr(from));
    if (parts.size() < 2) return {};
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        std::string s = *it;
        size_t a = s.find_first_not_of(" [\"'"), b = s.find_last_not_of(" ]\"'*");
        if (a == std::string::npos || b == std::string::npos || b < a) continue;
        s = s.substr(a, b - a + 1);
        if (s.find('.') == std::string::npos || s.find_first_of("*?<>|/") != std::string::npos || s.size() > 127) continue;
        auto host = vfs::toHost(s);
        struct stat st;
        if (host && ::stat(host->c_str(), &st) == 0 && S_ISREG(st.st_mode)) return *host;
    }
    return {};
}

void pushDocument(Wnd* w) {
    if (!w->host || !hasNativeCaption(w)) return;
    std::string doc = documentFromTitle(w->text);
    WndPriv& pv = priv(w);
    if (doc == pv.docPath) return;
    pv.docPath = doc;
    platform().setDocumentPath(w->host, doc);
}

void raiseHost(Wnd* w) {
    if (!w->host || !priv(w).hostShown) return;
    HostWin above = 0;
    for (Wnd* s = w->parent->firstChild; s && s != w; s = s->next)
        if (s->host && priv(s).hostShown && s->visible()) above = s->host;
    platform().raise(w->host, above);
}

Rect iconRect(Wnd* w) {
    WndPriv& pv = priv(w);
    if (isTop(w)) {
        Rect wa = platform().workArea();
        int slot = 0;
        for (Wnd* s = g_desktop->firstChild; s; s = s->next) if (s != w && (s->style & WS_MINIMIZE)) slot++;
        Point p = pv.minPos.value_or(Point{wa.left + 16 + (slot % 16) * 76, wa.bottom - 52});
        return {p.x, p.y, p.x + 36, p.y + 36};
    }
    int bh = iconBarHeight();
    Rect pc = w->parent->client.offset(-w->parent->client.left, -w->parent->client.top);
    if (pv.minPos) return Rect{pv.minPos->x, pv.minPos->y, pv.minPos->x + kIconBarW, pv.minPos->y + bh}.offset(w->parent->client.left, w->parent->client.top);
    int perRow = std::max(1, pc.w() / kIconBarW);
    for (int slot = 0; slot < 4096; slot++) {   // first free place, bottom row first
        int x = (slot % perRow) * kIconBarW, y = pc.bottom - (slot / perRow + 1) * bh;
        Rect r{x, y, x + kIconBarW, y + bh};
        Rect scr = r.offset(w->parent->client.left, w->parent->client.top);
        bool used = false;
        for (Wnd* s = w->parent->firstChild; s; s = s->next)
            if (s != w && (s->style & WS_MINIMIZE) && s->visible() && !s->window.intersect(scr).empty()) { used = true; break; }
        if (!used) return scr;
    }
    return {};
}

// ---- WM_NCCALCSIZE -------------------------------------------------------------------------------
// Rectangles travel in the coordinates the program knows: parent client area for children, screen else.
Rect askClient(HWND16 h, const Rect& nw, const WindowPos* wp, u32& wvr) {
    Wnd* w = wnd(h);
    wvr = 0;
    if (!w) return nw;
    Point o = toParent(w, {0, 0});
    api::Scratch s(kSizeofNcCalc + kSizeofWindowPos);
    mem::wrRect(s.ptr(0), nw.offset(o.x, o.y));
    if (wp) {
        mem::wrRect(s.ptr(8), w->window.offset(o.x, o.y));
        mem::wrRect(s.ptr(16), w->client.offset(o.x, o.y));
        mem::wrFar(s.ptr(24), s.ptr(kSizeofNcCalc));
        writeWindowPos(s.ptr(kSizeofNcCalc), *wp);
    }
    wvr = sendMsg(h, WM_NCCALCSIZE, wp ? 1 : 0, s.ptr().v);
    Rect c = mem::rdRect(s.ptr(0)).offset(-o.x, -o.y);
    if (c.right < c.left) c.right = c.left;
    if (c.bottom < c.top) c.bottom = c.top;
    return c;
}

u32 sizeParam(const Wnd* w) { return make32(u16(w->client.w()), u16(w->client.h())); }
u32 moveParam(const Wnd* w) {
    Point p = toParent(w, {w->client.left, w->client.top});
    return make32(u16(s16(p.x)), u16(s16(p.y)));
}
u16 sizeType(const Wnd* w) {
    return w->style & WS_MINIMIZE ? SIZE_MINIMIZED : w->style & WS_MAXIMIZE ? SIZE_MAXIMIZED : SIZE_RESTORED;
}

void focusLeaves(HWND16 h) {   // the subtree of h stopped being able to hold the focus
    Wnd* w = wnd(h);
    Wnd* f = wnd(focus());
    if (!w || !f || !isDescendant(f, w)) return;
    if (isTop(w)) return;   // activation takes care of it
    Wnd* p = w->parent;
    setFocus(p && p != g_desktop && p->enabled() ? p->h : HWND16(0));
}

void activationLeaves(HWND16 h) {   // top-level window h was hidden, minimised or is about to die
    Wnd* w = wnd(h);
    if (!w || !isTop(w)) return;
    if (activeWindow() != h) {
        Wnd* f = wnd(focus());
        if (f && isDescendant(f, w)) setFocus(0);
        return;
    }
    HWND16 n = nextActivatable(w);
    if (n && activate(n, false)) return;
    if (wnd(h)) activate(0, false);
    // Nobody takes over. A dying window hears about it now (windowDied() forgets it afterwards); for one
    // that stays, the regular "application lost the keyboard" path does the whole protocol.
    if ((w = wnd(h)) && activeWindow() == h) {
        if (w->destroying) {
            const u32 lp = make32(0, w->style & WS_MINIMIZE ? 1 : 0);
            sendMsg(h, WM_NCACTIVATE, 0, lp);
            if (wnd(h)) sendMsg(h, WM_ACTIVATE, WA_INACTIVE, lp);
            if (wnd(h)) sendMsg(h, WM_ACTIVATEAPP, 0, 0);
        } else if (w->host) {
            InputEvent e{};
            e.type = InputEvent::Deactivate;
            e.win = w->host;
            hostevents::post(std::move(e));
        }
    }
    Wnd* f = wnd(focus());
    w = wnd(h);
    if (f && w && isDescendant(f, w)) setFocus(0);
}

// ---- the heart: applying a new position, size, Z order and visibility -----------------------------
struct Apply {
    WindowPos wp;                 // parent-relative, flags already normalised by the caller's message
    bool stateChanged = false;    // minimised/maximised/normal switched: always recalculate and report
    bool hostMove = false;
};

bool applyPos(HWND16 h, Apply a) {
    Wnd* w = wnd(h);
    if (!w || w == g_desktop) return false;
    WindowPos& wp = a.wp;
    const bool top = isTop(w);
    const bool noRedraw = wp.flags & SWP_NOREDRAW;
    WndPriv* pv = &priv(w);

    bool show = (wp.flags & SWP_SHOWWINDOW) && (!w->visible() || (top && !pv->hostShown));
    bool hide = (wp.flags & SWP_HIDEWINDOW) && (w->visible() || (top && pv->hostShown));
    if (show && hide) hide = false;

    // Moving a minimised host window makes no sense; remember the wish for when it is restored.
    if (top && (w->style & WS_MINIMIZE) && !a.stateChanged) {
        if (!(wp.flags & SWP_NOSIZE)) { w->restored.right = w->restored.left + wp.cx; w->restored.bottom = w->restored.top + wp.cy; }
        if (!(wp.flags & SWP_NOMOVE)) w->restored = w->restored.offset(wp.x - w->restored.left, wp.y - w->restored.top);
        wp.flags |= SWP_NOSIZE | SWP_NOMOVE;
    }

    Rect nw = w->window;
    if (!(wp.flags & SWP_NOMOVE)) { Point p = fromParent(w, {wp.x, wp.y}); nw = nw.offset(p.x - nw.left, p.y - nw.top); }
    if (!(wp.flags & SWP_NOSIZE)) { nw.right = nw.left + std::max(0, wp.cx); nw.bottom = nw.top + std::max(0, wp.cy); }
    nw = limitSize(w, nw);
    const Rect asked = nw;
    if (!a.hostMove) nw = constrainTop(w, nw);
    bool moved = nw.left != w->window.left || nw.top != w->window.top;
    bool sized = nw.w() != w->window.w() || nw.h() != w->window.h();
    if (!moved) wp.flags |= SWP_NOMOVE; else wp.flags &= ~SWP_NOMOVE;
    if (!sized) wp.flags |= SWP_NOSIZE; else wp.flags &= ~SWP_NOSIZE;
    { Point p = toParent(w, {nw.left, nw.top}); wp.x = p.x; wp.y = p.y; wp.cx = nw.w(); wp.cy = nw.h(); }

    const bool frame = sized || (wp.flags & SWP_FRAMECHANGED) || a.stateChanged;
    u32 wvr = 0;
    Rect nc = w->client.offset(nw.left - w->window.left, nw.top - w->window.top);
    if (frame) {
        nc = askClient(h, nw, &wp, wvr);
        if (!(w = wnd(h))) return false;
        pv = &priv(w);
    }
    if (hide && capture()) {
        Wnd* c = wnd(capture());
        if (c && isDescendant(c, w)) { releaseCapture(); if (!(w = wnd(h))) return false; pv = &priv(w); }
    }

    HoldPresent hold;
    const Rect oldCli = w->client;
    const bool wasVisible = isVisibleDeep(w) && !anyIconicAncestor(w);
    Region oldVis;
    if (!top && wasVisible) oldVis = visibleRegion(w, {.window = true});

    bool zChanged = false;
    if (!(wp.flags & SWP_NOZORDER)) {
        const bool wasTopmost = topmost(w);
        zChanged = restack(w, wp.after);
        if (top && wasTopmost && !topmost(w))
            for (Wnd* s = g_desktop->firstChild; s; s = s->next)
                if (s->owner == w && topmost(s)) { s->exStyle &= ~u32(WS_EX_TOPMOST); syncHostWindow(s); }
        if (top) restackOwned(w);
        if (!zChanged) wp.flags |= SWP_NOZORDER;
    }

    const int dx = nc.left - oldCli.left, dy = nc.top - oldCli.top;
    if (dx || dy)
        for (Wnd* c = w->firstChild; c; c = c->next) offsetTree(c, dx, dy);
    w->window = nw;
    w->client = nc;
    if (show) w->style |= WS_VISIBLE;
    if (hide) w->style &= ~u32(WS_VISIBLE);
    const bool cliMoved = dx || dy, cliSized = nc.w() != oldCli.w() || nc.h() != oldCli.h();
    if (cliSized) w->update = w->update.intersect(Region(Rect{0, 0, nc.w(), nc.h()}));

    const u16 cs = w->cls ? w->cls->style : 0;
    bool redrawAll = (wp.flags & SWP_NOCOPYBITS) || a.stateChanged || show ||
                     (nc.w() != oldCli.w() && ((cs & CS_HREDRAW) || (wvr & WVR_HREDRAW))) ||
                     (nc.h() != oldCli.h() && ((cs & CS_VREDRAW) || (wvr & WVR_VREDRAW))) ||
                     ((wvr & WVR_ALIGNRIGHT) && nc.w() != oldCli.w()) || ((wvr & WVR_ALIGNBOTTOM) && nc.h() != oldCli.h());
    const Rect all{0, 0, nc.w(), nc.h()};
    Wnd* eraseRoot = nullptr;

    if (top) {
        bool newSurface = false;
        if (w->host && !(w->style & WS_MINIMIZE)) {
            Point oc{oldCli.left - w->surfaceRect.left, oldCli.top - w->surfaceRect.top};
            newSurface = fitSurface(w, oc);
            if (newSurface || ((moved || sized || (wp.flags & SWP_FRAMECHANGED) || a.stateChanged) && (!a.hostMove || nw != asked)))
                platform().updateWindow(w->host, describe(w), w->surface);
        }
        if (show) {
            ensureHost(w);                    // asks the program for the sizes of owner-drawn menu items
            if (!(w = wnd(h))) return true;
            pv = &priv(w);
        }
        if (cliMoved || frame || show || hide || newSurface) refreshDCs(w);
        if (w->visible() && !(w->style & WS_MINIMIZE)) {
            if (show || a.stateChanged) invalidateAll(w);
            else if (!noRedraw) {
                if (frame) invalidateFrame(w);
                if (redrawAll && (cliSized || (wp.flags & SWP_NOCOPYBITS))) invalidateRegion(w, Region(all), true);
                else if (cliSized) {
                    // A program that adds up its window size from SM_CXBORDER believes the last two columns and
                    // rows to be the frame, which native windows do not have. It never paints them.
                    const int b = (w->style & WS_BORDER) && !(w->style & WS_THICKFRAME) ? 2 : 0;
                    const Rect kept{0, 0, std::min(oldCli.w(), nc.w() - b), std::min(oldCli.h(), nc.h() - b)};
                    invalidateRegion(w, Region(all).subtract(Region(kept)), true);
                }
            }
            eraseRoot = w;
        }
        if (zChanged && !show && !hide) raiseHost(w);
    } else {
        Wnd* tl = topLevel(w);
        refreshDCs(tl);
        const bool nowVisible = isVisibleDeep(w) && !anyIconicAncestor(w);
        if (!noRedraw && (wasVisible || nowVisible) && tl->surface) {
            Region nowVis = nowVisible ? visibleRegion(w, {.window = true}) : Region();
            if (show && nowVisible) {
                invalidateAll(w);
            } else if (nowVisible) {
                Region cliVis = nowVis.intersect(Region(nc)), copied;
                if (wasVisible && !redrawAll) {
                    if (!frame) {
                        copied = oldVis;
                        copied.offset(dx, dy);
                        copied = copied.intersect(nowVis);
                    } else {
                        copied = oldVis.intersect(Region(oldCli));
                        copied.offset(dx, dy);
                        copied = copied.intersect(cliVis);
                    }
                    if ((dx || dy) && !copied.empty()) {
                        Region dst = copied;
                        dst.offset(-tl->surfaceRect.left, -tl->surfaceRect.top);
                        if (copySurface(*tl->surface, dst, dx, dy)) hostDirty(tl->h, dst.bounds());
                    }
                }
                Region inval = nowVis.subtract(copied);
                if (frame || !inval.subtract(cliVis).empty()) invalidateFrame(w);
                Region ci = inval.intersect(cliVis);
                ci.offset(-nc.left, -nc.top);
                invalidateRegion(w, ci, true);
            }
            Region exposed = oldVis.subtract(nowVis);
            if (!exposed.empty() && w->parent) {
                exposed.offset(-w->parent->client.left, -w->parent->client.top);
                invalidateRegion(w->parent, exposed, true);
            }
            eraseRoot = w->parent == g_desktop ? w : w->parent;
        }
    }
    const HWND16 eraseH = eraseRoot ? eraseRoot->h : HWND16(0);

    if (eraseH && !noRedraw && !(wp.flags & SWP_DEFERERASE)) {
        syncErase(wnd(eraseH));
        if (!(w = wnd(h))) return true;
        pv = &priv(w);
    }
    if (top && w->host && (show || hide || a.stateChanged)) {
        const bool act = !(wp.flags & SWP_NOACTIVATE), vis = w->visible();
        const bool mn = w->style & WS_MINIMIZE, mx = w->style & WS_MAXIMIZE;
        if (vis != pv->hostShown || (vis && (mn != pv->hostMin || mx != pv->hostMax))) {
            pv->hostShown = vis; pv->hostMin = mn; pv->hostMax = mx;
            if (vis) flushPresents();
            if (!a.hostMove || !vis) platform().showWindow(w->host, vis, act && vis, mn, mx);
            if (vis) raiseHost(w);
        }
    }
    if (top && hide) justHidden(h);
    if (hide) {
        if (top) activationLeaves(h); else focusLeaves(h);
        if (!(w = wnd(h))) return true;
    } else if (!(wp.flags & SWP_NOACTIVATE)) {
        if (!top) sendMsg(h, WM_CHILDACTIVATE, 0, 0);
        else if (w->visible()) activate(h, false);
        if (!(w = wnd(h))) return true;
    }

    // WM_WINDOWPOSCHANGED only when something happened.
    if (!cliMoved) wp.flags |= SWP_NOCLIENTMOVE;
    if (!cliSized && !a.stateChanged) wp.flags |= SWP_NOCLIENTSIZE;
    if (show || hide || moved || sized || zChanged || cliMoved || cliSized || a.stateChanged || (wp.flags & SWP_FRAMECHANGED)) {
        if (!show) wp.flags &= ~SWP_SHOWWINDOW;
        if (!hide) wp.flags &= ~SWP_HIDEWINDOW;
        api::Scratch s(kSizeofWindowPos);
        writeWindowPos(s, wp);
        sendMsg(h, WM_WINDOWPOSCHANGED, 0, s.ptr().v);
    }
    return true;
}

// Lets the program (and DefWindowProc) see and change what is about to happen.
bool askChanging(HWND16 h, WindowPos& wp) {
    if (wp.flags & SWP_NOSENDCHANGING) return true;
    Wnd* w = wnd(h);
    if (!w) return false;
    // All members are valid whatever the flags say.
    Point o = toParent(w, {w->window.left, w->window.top});
    if (wp.flags & SWP_NOMOVE) { wp.x = o.x; wp.y = o.y; }
    if (wp.flags & SWP_NOSIZE) { wp.cx = w->window.w(); wp.cy = w->window.h(); }
    api::Scratch s(kSizeofWindowPos);
    writeWindowPos(s, wp);
    sendMsg(h, WM_WINDOWPOSCHANGING, 0, s.ptr().v);
    if (!wnd(h)) return false;
    wp = readWindowPos(s);
    wp.h = h;
    return true;
}

// Switches between normal, minimised and maximised. extraFlags are SWP_* bits for the visibility part.
bool changeState(HWND16 h, u16 target /* SW_SHOWNORMAL, SW_SHOWMINIMIZED, SW_SHOWMAXIMIZED */, u16 extraFlags, HWND16 after, bool hostMove) {
    Wnd* w = wnd(h);
    if (!w) return false;
    const u32 want = target == SW_SHOWMINIMIZED ? WS_MINIMIZE : target == SW_SHOWMAXIMIZED ? WS_MAXIMIZE : 0;
    const u32 have = w->style & WS_MINIMIZE ? WS_MINIMIZE : w->style & WS_MAXIMIZE;
    Apply a;
    a.hostMove = hostMove;
    a.wp = {h, after, 0, 0, 0, 0, u16(extraFlags | SWP_NOSIZE | SWP_NOMOVE)};
    if (want == have) return askChanging(h, a.wp) && applyPos(h, a);

    if (hasHook(WH_CBT) && callHooks(WH_CBT, HCBT_MINMAX, h, make32(target, 0))) return false;
    if (have == WS_MINIMIZE && !sendMsg(h, WM_QUERYOPEN, 0, 0)) {
        // The program wants to stay an icon, but the host has already opened the window.
        if ((w = wnd(h)) && w->host) platform().showWindow(w->host, true, false, true, false);
        return false;
    }
    if (!(w = wnd(h))) return false;
    if (!have) { w->restored = w->window; priv(w).havePlacement = true; }

    Rect nr;
    if (want == WS_MAXIMIZE) {
        MinMax mm = queryMinMax(w);
        if (!(w = wnd(h))) return false;
        Point p = fromParent(w, mm.maxPos);
        nr = {p.x, p.y, p.x + mm.maxSize.x, p.y + mm.maxSize.y};
        if (hostMove) nr = w->window;   // the native zoom already chose a frame, reported separately
    } else if (want == WS_MINIMIZE) {
        priv(w).maxOnRestore = have == WS_MAXIMIZE;
        nr = iconRect(w);
    } else {
        nr = w->restored;
    }
    if (want == WS_MINIMIZE && isTop(w)) {
        showOwnedPopups(h, false);
        if (!(w = wnd(h))) return false;
    }
    w->style = (w->style & ~kMinMaxBits) | want;
    Point p = toParent(w, {nr.left, nr.top});
    a.wp = {h, after, p.x, p.y, nr.w(), nr.h(), u16((extraFlags & ~(SWP_NOSIZE | SWP_NOMOVE)) | SWP_FRAMECHANGED)};
    a.stateChanged = true;
    bool ok = askChanging(h, a.wp) && applyPos(h, a);
    if (have == WS_MINIMIZE && (w = wnd(h)) && isTop(w)) showOwnedPopups(h, true);
    if (want == WS_MINIMIZE && (w = wnd(h)) && !isTop(w)) focusLeaves(h);   // no typing into something invisible
    return ok;
}

// ---- creation and destruction --------------------------------------------------------------------
void parentNotify(HWND16 h, u16 event) {
    Wnd* w = wnd(h);
    if (!w || !w->isChild() || (w->exStyle & WS_EX_NOPARENTNOTIFY)) return;
    const u32 lp = make32(h, w->id);
    HWND16 p = w->parent ? w->parent->h : HWND16(0);
    while (Wnd* pw = wnd(p)) {
        if (pw == g_desktop) break;
        bool up = pw->isChild() && !(pw->exStyle & WS_EX_NOPARENTNOTIFY) && pw->parent;
        HWND16 nextUp = up ? pw->parent->h : HWND16(0);
        sendMsg(p, WM_PARENTNOTIFY, event, lp);
        p = nextUp;
    }
}

// Marks a window that is being destroyed. The program's code runs meanwhile; when that ends the program, faults or
// Throws, the window is still there and somebody has to be able to destroy it: the clean-up of the task, at the latest.
struct Destroying {
    const HWND16 h;
    Wnd* const w;
    explicit Destroying(Wnd* x) : h(x->h), w(x) { w->destroying = true; }
    ~Destroying() { if (wnd(h) == w) w->destroying = false; }
};

void sendDestroy(HWND16 h) {   // parent first
    if (Wnd* w = wnd(h); !w || priv(w).ncDestroyed) return;
    sendMsg(h, WM_DESTROY, 0, 0);
    if (Wnd* w = wnd(h))
        for (HWND16 c : childList(w)) if (wnd(c)) sendDestroy(c);
}

// Children first. forced: at the end of its program the window goes whatever happens. A hook that faults at every
// message would otherwise cut this short again and again.
void freeWindow(HWND16 h, bool forced = false) {
    Wnd* w = wnd(h);
    if (!w) return;
    auto tell = [&](const std::function<void()>& f) { if (forced) sched::cleanupStep("the end of a window", f); else f(); };
    for (HWND16 c : childList(w)) freeWindow(c, forced);
    if (wnd(h) != w) return;
    Destroying mark(w);        // a child has no mark yet, and from here on nobody may begin with it once more
    if (!std::exchange(priv(w).ncDestroyed, true)) tell([&] { sendMsg(h, WM_NCDESTROY, 0, 0); });
    if (wnd(h) != w) return;

    if (capture() == h) releaseCapture();
    // Gives the focus away, and a window that gets it may answer by destroying the parent of this one, which takes
    // this one along. (The same Wnd is never used again soon, see g_graveyard; the handle might be.)
    tell([&] { windowDied(h); });
    if (wnd(h) != w) return;
    caretWindowDied(h);
    queueRemoveWindow(h);
    dropDCs(h);
    if (!w->isChild() && w->menu) destroyMenu(w->menu);
    if (w->sysMenu) destroyMenu(w->sysMenu);
    w->menu = w->sysMenu = 0;
    if (w->host) { platform().destroyWindow(w->host); w->host = 0; }
    while (w->firstChild) { Wnd* c = w->firstChild; unlink(c); c->parent = g_desktop; linkAfter(c, nullptr); }
    unlink(w);
    // Not only the windows on the desktop: SetParent leaves the owner of a window as it is.
    for (Wnd* x : g_table) if (x) { if (x->owner == w) x->owner = nullptr; if (x->lastPopup == h) x->lastPopup = 0; if (x->savedFocus == h) x->savedFocus = 0; }
    if (w->cls) w->cls->refs--;
    g_table[h >> 2] = nullptr;
    g_priv.erase(w);
    w->h = 0; w->parent = w->owner = w->next = nullptr;
    w->surface.reset(); w->ctl.reset(); w->dlg.reset();
    w->style &= ~u32(WS_VISIBLE);
    g_graveyard.emplace_back(w);
    if (g_graveyard.size() > 256) g_graveyard.pop_front();
}

Rect defaultPlacement() {
    static int n = 0;
    Rect wa = platform().workArea();
    int cx = std::min(wa.w() * 3 / 4, 760), cy = std::min(wa.h() * 3 / 4, 560);
    int step = std::max(20, captionHeight());
    int steps = std::max(1, std::min((wa.w() - cx) / step, (wa.h() - cy) / step));
    int k = n++ % steps;
    int x = wa.left + std::min(60, (wa.w() - cx) / 2) + k * step, y = wa.top + std::min(24, (wa.h() - cy) / 2) + k * step;
    return {x, y, x + cx, y + cy};
}

// Mac windows come back where the user left them. Only windows that ask for a default position take part:
// programs that choose their own keep a position themselves or mean the one they give.
constexpr char kPlacesFile[] = "MACWIN3.INI", kPlacesSection[] = "Window Positions";
std::string placeKeyFor(const WndClass* cls) {
    std::string k = (curTask()->module ? curTask()->module->name : "PROGRAM") + "." + cls->name;
    for (char& c : k) if (c == '=' || c == ';' || c == '[' || u8(c) < 0x20) c = '_';
    return k;
}
std::optional<Rect> rememberedPlace(const std::string& key) {
    int x, y, cx, cy;
    if (sscanf(kernel::profileString(kPlacesSection, key, "", kPlacesFile).c_str(), "%d,%d,%d,%d", &x, &y, &cx, &cy) != 4 || cx < 40 || cy < 20) return {};
    for (int tries = 0; tries < 20; tries++) {      // a second window must not hide the first one
        bool taken = false;
        for (Wnd* w = g_desktop->firstChild; w; w = w->next) taken |= w->window.left == x && w->window.top == y;
        if (!taken) break;
        x += captionHeight(); y += captionHeight();
    }
    return Rect{x, y, x + cx, y + cy};
}
void rememberPlace(const Wnd* w) {
    const WndPriv& pv = priv(w);
    if (pv.placeKey.empty() || !pv.movedByUser) return;
    const Rect& r = w->style & kMinMaxBits ? w->restored : w->window;
    if (r.empty()) return;
    std::string v = std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.w()) + "," + std::to_string(r.h());
    kernel::writeProfileString(kPlacesSection, pv.placeKey.c_str(), v.c_str(), kPlacesFile);
}

int clampS16(int v) { return std::clamp(v, -32768, 32767); }

void destroyTaskWindows(Task& t) {
    // The program's code must not run any more: route its windows to the built-in procedures first.
    std::vector<HWND16> tops, all;
    for (Wnd* w : g_table)
        if (w && w != g_desktop && w->task == &t) {
            all.push_back(w->h);
            if (!nativeProcOf(w->proc)) w->proc = w->cls && w->cls->builtin ? w->cls->proc : defWindowProcPtr();
        }
    // Other programs run meanwhile, so a handle may mean something new by the time it has its turn.
    auto mine = [&](HWND16 h) { Wnd* w = wnd(h); return w && w->task == &t ? w : nullptr; };
    for (HWND16 h : all) { Wnd* w = wnd(h); if (w && isTop(w)) tops.push_back(h); }
    for (const auto& list : {tops, all}) for (HWND16 h : list) {
        Wnd* w = mine(h);
        if (!w) continue;
        w->destroying = false;           // another program is in the middle of it: it will find the window gone
        sched::cleanupStep("the end of a window", [&] { destroyWindow(h); });
    }
    // What is left was refused by a hook or cut short by a fault in one. It has to go all the same: a window without
    // a program can neither be closed nor used.
    for (HWND16 h : all) if (mine(h)) freeWindow(h, true);
    // Classes belong to the module and go with its last instance.
    for (Task* o : sched::all()) if (o != &t && o->module == t.module) return;
    std::erase_if(g_classes, [&](const std::unique_ptr<WndClass>& c) {
        return !c->builtin && c->module && c->module == t.module && !c->module->isDll && c->refs == 0;
    });
}

Wnd* firstTopLevel() { return desktop()->firstChild; }

u32 desktopProc(HWND16 h, u16 msg, u16 wp, u32 lp) { return defWindowProc(h, msg, wp, lp); }

}  // namespace

// ==== shared helpers ==============================================================================
WndPriv& priv(const Wnd* w) { return g_priv[w]; }

Wnd* wnd(HWND16 h) {
    if (h & 3) return nullptr;
    int i = h >> 2;
    return i >= kFirstSlot && i < kSlots ? g_table[i] : nullptr;
}

Wnd* desktop() {
    static sched::Clock::time_point checked;
    const auto now = sched::Clock::now();
    if (g_desktop && now - checked < std::chrono::milliseconds(500)) return g_desktop;
    checked = now;   // the display configuration may change at any time
    if (!g_desktop) {
        g_desktop = allocWnd();
        g_desktop->style = WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS;
        g_desktop->cls = registerBuiltinClass("#32769", CS_DBLCLKS, desktopProc, 0, IDC_ARROW);
        g_desktop->cls->hbrBackground = COLOR_BACKGROUND + 1;
        g_desktop->cls->refs++;
        g_desktop->proc = g_desktop->cls->proc;
    }
    int sw = 0, sh = 0;
    platform().screenSize(sw, sh);
    g_desktop->window = g_desktop->client = {0, 0, sw, sh};
    return g_desktop;
}

bool isTop(const Wnd* w) { return w && w->parent && w->parent == g_desktop; }
Wnd* topLevel(Wnd* w) {
    while (w && w->parent && w->parent != g_desktop) w = w->parent;
    return w;
}
bool isDescendant(const Wnd* w, const Wnd* anc) {
    for (; w; w = w->parent) if (w == anc) return true;
    return false;
}
// Whether the way from w through parents and owners leads to other. Nothing may lead back to itself: many loops
// follow it to its end.
static bool belongsTo(Wnd* w, const Wnd* other) {
    std::set<const Wnd*> seen;
    std::vector<Wnd*> todo{w};
    while (!todo.empty()) {
        Wnd* x = todo.back();
        todo.pop_back();
        if (!x || !seen.insert(x).second) continue;
        if (x == other) return true;
        todo.push_back(x->parent);
        todo.push_back(x->owner);
    }
    return false;
}
bool isVisibleDeep(Wnd* w) {
    for (; w; w = w->parent) if (!w->visible()) return false;
    return true;
}
bool anyIconicAncestor(const Wnd* w) {
    for (w = w ? w->parent : nullptr; w; w = w->parent) if (w->style & WS_MINIMIZE) return true;
    return false;
}
bool isDialogClass(const Wnd* w) { return w && ((w->cls && w->cls->name == "#32770") || w->dlg); }
bool hasNativeCaption(const Wnd* w) { return isTop(w) && (w->style & WS_CAPTION) == WS_CAPTION; }
std::vector<HWND16> childList(const Wnd* w) {
    std::vector<HWND16> v;
    if (w) for (Wnd* c = w->firstChild; c; c = c->next) v.push_back(c->h);
    return v;
}
void offsetTree(Wnd* w, int dx, int dy) {
    w->window = w->window.offset(dx, dy);
    w->client = w->client.offset(dx, dy);
    for (Wnd* c = w->firstChild; c; c = c->next) offsetTree(c, dx, dy);
}
Point toParent(const Wnd* w, Point p) {
    if (isTop(w) || !w->parent) return p;
    return {p.x - w->parent->client.left, p.y - w->parent->client.top};
}
Point fromParent(const Wnd* w, Point p) {
    if (isTop(w) || !w->parent) return p;
    return {p.x + w->parent->client.left, p.y + w->parent->client.top};
}
Point screenToClient(Wnd* w, Point p) { return w ? Point{p.x - w->client.left, p.y - w->client.top} : p; }
Point clientToScreen(Wnd* w, Point p) { return w ? Point{p.x + w->client.left, p.y + w->client.top} : p; }

int captionHeight() { return platform().captionHeight(); }
int iconBarHeight() { return captionHeight() + 2; }

WindowPos readWindowPos(FarPtr p) {
    return {mem::rd16(p), mem::rd16(p + 2), mem::rds16(p + 4), mem::rds16(p + 6), mem::rds16(p + 8), mem::rds16(p + 10), mem::rd16(p + 12)};
}
void writeWindowPos(FarPtr p, const WindowPos& v) {
    const u16 f[7] = {v.h, v.after, u16(s16(clampS16(v.x))), u16(s16(clampS16(v.y))), u16(s16(clampS16(v.cx))), u16(s16(clampS16(v.cy))), v.flags};
    for (int i = 0; i < 7; i++) mem::wr16(p + i * 2, f[i]);
}

static u32 callApi(const char* mod, const char* name, const api::Args& a) {
    static std::map<std::string, FarPtr, std::less<>> cache;
    auto it = cache.find(std::string_view(name));
    if (it == cache.end()) {
        FarPtr p = api::lookup(mod, std::string_view(name));
        if (!p) return 0;
        it = cache.emplace(name, p).first;
    }
    return api::callFar(it->second, a, {.setDS = false});
}
u32 callUserApi(const char* name, const api::Args& a) { return callApi("USER", name, a); }
u32 callGdiApi(const char* name, const api::Args& a) { return callApi("GDI", name, a); }

// ==== classes =====================================================================================
FarPtr nativeProc(NativeProc p) {
    auto it = g_nativeProcs.find(p);
    if (it != g_nativeProcs.end()) return it->second;
    FarPtr f = api::addHostEntry([p](Cpu& c) {
        api::invokePascal(c, p, std::index_sequence_for<HWND16, u16, u16, u32>{});
    }, "native window procedure");
    g_nativeProcs[p] = f;
    g_nativeByAddr[f.v] = p;
    return f;
}
NativeProc nativeProcOf(FarPtr p) {
    auto it = g_nativeByAddr.find(p.v);
    return it == g_nativeByAddr.end() ? nullptr : it->second;
}
FarPtr defWindowProcPtr() { return nativeProc(&defWindowProc); }

WndClass* registerBuiltinClass(const char* name, u16 style, NativeProc proc, u16 wndExtra, u16 cursorId) {
    for (auto& c : g_classes) if (c->builtin && !text::icmp(c->name, name)) return c.get();
    auto c = std::make_unique<WndClass>();
    c->name = name;
    c->atom = classAtom(name);
    c->style = style | CS_GLOBALCLASS;
    c->proc = nativeProc(proc);
    c->wndExtraBytes = wndExtra;
    c->global = c->builtin = true;
    if (cursorId) c->hCursor = loadCursor(0, ResId(cursorId));
    g_classes.push_back(std::move(c));
    return g_classes.back().get();
}

void forEachClass(const std::function<void(WndClass&)>& f) { for (auto& c : g_classes) f(*c); }
WndClass* findClass(std::string_view name, HINST16 hInst) {
    if (name.empty()) return nullptr;
    purgeDeadClasses();
    Module* m = hInst ? kernel::moduleFrom(hInst) : nullptr;
    auto priv_ = [&](Module* mod) -> WndClass* {
        if (mod) for (auto& c : g_classes) if (!c->global && c->module == mod && !text::icmp(c->name, name)) return c.get();
        return nullptr;
    };
    if (WndClass* c = priv_(m)) return c;
    for (auto& c : g_classes) if (c->global && !c->builtin && !text::icmp(c->name, name)) return c.get();
    for (auto& c : g_classes) if (c->builtin && !text::icmp(c->name, name)) return c.get();
    // Programs written for 3.0 sometimes pass a wrong or null instance; look at the caller's own classes.
    return curTask() ? priv_(curTask()->module) : nullptr;
}

static u16 RegisterClass16(FarPtr p) {
    const u16 style = mem::rd16(p);
    const FarPtr proc = mem::rdFar(p + 2);
    HINST16 inst = mem::rd16(p + 10);
    const FarPtr menu = mem::rdFar(p + 18), namePtr = mem::rdFar(p + 22);
    std::string name = classNameArg(namePtr);
    if (name.empty() || !proc) return 0;
    if (!inst && curTask()) inst = curTask()->hInst;
    purgeDeadClasses();
    Module* m = kernel::moduleFrom(inst);
    if (!m && curTask()) m = curTask()->module;
    const bool global = style & CS_GLOBALCLASS;
    for (auto& c : g_classes) {
        if (c->builtin || text::icmp(c->name, name)) continue;
        if (global ? c->global : (!c->global && c->module == m)) {
            LOG("user", "RegisterClass %s: already registered", name.c_str());
            return 0;
        }
    }
    auto c = std::make_unique<WndClass>();
    c->name = name;
    c->atom = classAtom(name);
    c->style = style;
    c->proc = proc;
    c->clsExtraBytes = u16(std::clamp<int>(mem::rds16(p + 6), 0, 0x4000));
    c->wndExtraBytes = u16(std::clamp<int>(mem::rds16(p + 8), 0, 0x4000));
    c->hInst = inst;
    c->module = m;
    c->hIcon = mem::rd16(p + 12);
    c->hCursor = mem::rd16(p + 14);
    c->hbrBackground = mem::rd16(p + 16);
    c->menuNamePtr = menu;
    if (menu) { c->menuName = ResId::fromGuest(menu); c->hasMenu = true; }
    c->extra.assign(c->clsExtraBytes, 0);
    c->global = global;
    LOG("user", "class %s style %04x proc %04x:%04x extra %d/%d", name.c_str(), style, proc.sel(), proc.off(), c->clsExtraBytes, c->wndExtraBytes);
    g_classes.push_back(std::move(c));
    return g_classes.back()->atom;
}

static u16 UnregisterClass16(FarPtr namePtr, HINST16 inst) {
    WndClass* c = findClass(classNameArg(namePtr), inst);
    if (!c || c->builtin || c->refs > 0) return 0;
    if (c->classDC) gdi::deleteDC(c->classDC);
    std::erase_if(g_classes, [c](const std::unique_ptr<WndClass>& x) { return x.get() == c; });
    return 1;
}

static u16 GetClassInfo16(HINST16 inst, FarPtr namePtr, FarPtr out) {
    std::string name = classNameArg(namePtr);
    WndClass* c = nullptr;
    if (inst) c = findClass(name, inst);
    else for (auto& x : g_classes) if (x->builtin && !text::icmp(x->name, name)) { c = x.get(); break; }
    if (!c) return 0;
    mem::ptr(out, kSizeofWndClass);
    mem::wr16(out, c->style & ~(c->builtin ? CS_GLOBALCLASS : 0));
    mem::wrFar(out + 2, c->proc);
    mem::wr16(out + 6, c->clsExtraBytes);
    mem::wr16(out + 8, c->wndExtraBytes);
    mem::wr16(out + 10, c->hInst);
    mem::wr16(out + 12, c->hIcon);
    mem::wr16(out + 14, c->hCursor);
    mem::wr16(out + 16, c->hbrBackground);
    mem::wrFar(out + 18, c->menuNamePtr);
    mem::wrFar(out + 22, namePtr);
    return 1;
}

static s16 GetClassName16(HWND16 h, FarPtr buf, s16 cap) {
    Wnd* w = wnd(h);
    if (!w || !w->cls || cap <= 0 || !buf) return 0;
    return s16(mem::putStr(buf, w->cls->name, size_t(cap)));
}

// Class and window words share the scheme "negative = predefined, else offset into the extra bytes".
static u8* extraAt(std::vector<u8>& v, s16 off, int size) {
    return off >= 0 && size_t(off) + size_t(size) <= v.size() ? v.data() + off : nullptr;
}

static u16 GetClassWord16(HWND16 h, s16 idx) {
    Wnd* w = wnd(h);
    if (!w || !w->cls) return 0;
    WndClass& c = *w->cls;
    switch (u16(idx)) {
    case GCW_HBRBACKGROUND: return c.hbrBackground;
    case GCW_HCURSOR: return c.hCursor;
    case GCW_HICON: return c.hIcon;
    case GCW_HMODULE: return c.module ? c.module->h : c.hInst;
    case GCW_CBWNDEXTRA: return c.wndExtraBytes;
    case GCW_CBCLSEXTRA: return c.clsExtraBytes;
    case GCW_STYLE: return c.style;
    case GCW_ATOM: return c.atom;
    case GCL_WNDPROC: return c.proc.off();
    case GCL_MENUNAME: return c.menuNamePtr.off();
    default:
        if (u8* p = extraAt(c.extra, idx, 2)) { u16 v; std::memcpy(&v, p, 2); return v; }
        return 0;
    }
}
static u16 SetClassWord16(HWND16 h, s16 idx, u16 v) {
    u16 old = GetClassWord16(h, idx);
    Wnd* w = wnd(h);
    if (!w || !w->cls) return 0;
    WndClass& c = *w->cls;
    switch (u16(idx)) {
    case GCW_HBRBACKGROUND: c.hbrBackground = v; break;
    case GCW_HCURSOR: c.hCursor = v; break;
    case GCW_HICON:
        c.hIcon = v;
        for (Wnd* t : g_table) if (t && t->cls == &c && t->host) updateHostIcon(t);
        break;
    case GCW_CBWNDEXTRA: c.wndExtraBytes = std::min<u16>(v, 0x4000); break;
    case GCW_STYLE: c.style = v; break;
    case GCW_HMODULE: case GCW_CBCLSEXTRA: case GCW_ATOM: break;
    default: if (u8* p = extraAt(c.extra, idx, 2)) std::memcpy(p, &v, 2);
    }
    return old;
}
static u32 GetClassLong16(HWND16 h, s16 idx) {
    Wnd* w = wnd(h);
    if (!w || !w->cls) return 0;
    switch (u16(idx)) {
    case GCL_WNDPROC: return w->cls->proc.v;
    case GCL_MENUNAME: return w->cls->menuNamePtr.v;
    default:
        if (u8* p = extraAt(w->cls->extra, idx, 4)) { u32 v; std::memcpy(&v, p, 4); return v; }
        return idx < 0 ? GetClassWord16(h, idx) : 0;
    }
}
static u32 SetClassLong16(HWND16 h, s16 idx, u32 v) {
    u32 old = GetClassLong16(h, idx);
    Wnd* w = wnd(h);
    if (!w || !w->cls) return 0;
    switch (u16(idx)) {
    case GCL_WNDPROC: w->cls->proc = FarPtr(v); break;
    case GCL_MENUNAME:
        w->cls->menuNamePtr = FarPtr(v);
        w->cls->hasMenu = v != 0;
        w->cls->menuName = v ? ResId::fromGuest(FarPtr(v)) : ResId();
        break;
    default:
        if (u8* p = extraAt(w->cls->extra, idx, 4)) std::memcpy(p, &v, 4);
        else if (idx < 0) SetClassWord16(h, idx, u16(v));
    }
    return old;
}

// ==== host windows ================================================================================
void ensureHost(Wnd* w) {
    if (!isTop(w) || w->host) return;
    if (!(w->style & WS_MINIMIZE)) fitSurface(w, {0, 0});
    else if (!w->surface) {   // created minimised: the Dock wants something to show
        Rect keep = w->window;
        w->window = w->restored = limitSize(w, w->restored);
        fitSurface(w, {0, 0});
        w->window = keep;
    }
    HostWindowDesc d = describe(w);
    if (w->style & WS_MINIMIZE) d.frame = w->restored;
    w->host = platform().createWindow(d, w->surface);
    if (!w->host) { WARN("user", "platform refused a window for hwnd %04x", w->h); return; }
    priv(w).hostIcon = 0;
    updateHostIcon(w);
    pushDocument(w);
    if (!w->enabled()) platform().enable(w->host, false);
    if (w->menu) attachMenu(w);
}

void updateHostIcon(Wnd* w) {
    if (!w->host || !w->cls) return;
    WndPriv& pv = priv(w);
    u16 icon = w->cls->hIcon;
    if (icon == pv.hostIcon) return;
    pv.hostIcon = icon;
    if (IconObj* o = icon ? iconObj(icon) : nullptr) platform().setWindowIcon(w->host, o->img.img);
}

void syncHostWindow(Wnd* w) {
    if (!w || !w->host) return;
    if (!(w->style & WS_MINIMIZE) &&
        fitSurface(w, {w->client.left - w->surfaceRect.left, w->client.top - w->surfaceRect.top})) {
        refreshDCs(w);
        invalidateAll(w);
    }
    HostWindowDesc d = describe(w);
    if (w->style & WS_MINIMIZE) d.frame = w->restored;
    platform().updateWindow(w->host, d, w->surface);
    updateHostIcon(w);
}

Wnd* wndFromHost(HostWin hw) {
    if (!hw || !g_desktop) return nullptr;
    for (Wnd* w = g_desktop->firstChild; w; w = w->next) if (w->host == hw) return w;
    return nullptr;
}

void storeText(Wnd* w, std::string s) {
    if (w->text == s) return;
    w->text = std::move(s);
    if (w->host) {
        syncHostWindow(w);
        pushDocument(w);
    }
}

// ==== geometry of frames ==========================================================================
static int borderOf(u32 style, bool top) {
    if (top) return (style & WS_CAPTION) == WS_BORDER ? 1 : 0;
    return style & (WS_BORDER | WS_DLGFRAME | WS_THICKFRAME) ? 1 : 0;
}

void adjustRect(Rect& r, u32 style, bool /*menu: lives in the menu bar*/, u32 /*exStyle*/) {
    const bool top = (style & (WS_CHILD | WS_POPUP)) != WS_CHILD;
    int b = borderOf(style, top);
    r.left -= b; r.top -= b; r.right += b; r.bottom += b;
    if ((style & WS_CAPTION) == WS_CAPTION) r.top -= captionHeight();
}

void placeTitleButtons(const Wnd* w, NcLayout& l) {
    // Traffic light geometry of a native title bar: 14 pt discs, 23 pt apart.
    constexpr int d = 14, step = 23;
    int x = l.caption.left + 9, y = l.caption.top + (l.caption.h() - d) / 2;
    if (w->style & WS_SYSMENU) { l.closeBox = {x, y, x + d, y + d}; x += step; }
    if (w->style & (WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) {
        l.minBox = {x, y, x + d, y + d}; x += step;
        l.zoomBox = {x, y, x + d, y + d};
    }
    if (!l.zoomBox.empty() && l.zoomBox.right > l.caption.right) l.zoomBox = {};
    if (!l.minBox.empty() && l.minBox.right > l.caption.right) l.minBox = {};
    if (!l.closeBox.empty() && l.closeBox.right > l.caption.right) l.closeBox = {};
}
NcLayout ncLayout(const Wnd* w, const Rect& window) {
    NcLayout l;
    const bool top = isTop(w), cap = (w->style & WS_CAPTION) == WS_CAPTION;
    if (top && (w->style & WS_MINIMIZE)) { l.client = window; return l; }
    l.border = borderOf(w->style, top);
    Rect in{window.left + l.border, window.top + l.border, window.right - l.border, window.bottom - l.border};
    if (in.right < in.left) in.right = in.left = window.left;
    if (in.bottom < in.top) in.bottom = in.top = window.top;
    if (cap) {
        l.caption = {in.left, in.top, in.right, std::min(in.bottom, in.top + captionHeight())};
        in.top = l.caption.bottom;
        if (!top) placeTitleButtons(w, l);
    }
    if (w->style & WS_MINIMIZE) { l.client = {in.left, in.top, in.left, in.top}; return l; }
    const bool v = (w->style & WS_VSCROLL) && in.w() >= kScrollSize, hz = (w->style & WS_HSCROLL) && in.h() >= kScrollSize;
    if (v) { l.vbar = {in.right - kScrollSize, in.top, in.right, in.bottom}; }
    if (hz) { l.hbar = {in.left, in.bottom - kScrollSize, in.right, in.bottom}; }
    if (v) in.right -= kScrollSize;
    if (hz) in.bottom -= kScrollSize;
    if (v && hz) {
        l.grip = {l.vbar.left, l.hbar.top, l.vbar.right, l.hbar.bottom};
        l.vbar.bottom = l.grip.top;
        l.hbar.right = l.grip.left;
    }
    l.client = in;
    return l;
}
Rect calcClient(const Wnd* w, const Rect& window) { return ncLayout(w, window).client; }

Rect windowScrollRect(const Wnd* w, bool vertical) {
    NcLayout l = ncLayout(w, Rect{0, 0, w->window.w(), w->window.h()});
    return vertical ? l.vbar : l.hbar;
}

u16 hitTest(Wnd* w, Point p) {
    if (!w || !w->window.contains(p.x, p.y)) return HTNOWHERE;
    const Rect& r = w->window;
    const bool native = hasNativeCaption(w);
    if (native && p.y < surfaceRectOf(w).top) return HTCAPTION;
    if (!native && (w->style & WS_THICKFRAME) && !(w->style & kMinMaxBits)) {
        const int z = kResizeZone, c = 14;   // corners reach further along the edge
        const bool l = p.x < r.left + z, rt = p.x >= r.right - z, t = p.y < r.top + z, b = p.y >= r.bottom - z;
        if (l || rt || t || b) {
            const bool nl = p.x < r.left + c, nr = p.x >= r.right - c, nt = p.y < r.top + c, nb = p.y >= r.bottom - c;
            if (nt && nl) return HTTOPLEFT;
            if (nt && nr) return HTTOPRIGHT;
            if (nb && nl) return HTBOTTOMLEFT;
            if (nb && nr) return HTBOTTOMRIGHT;
            return l ? HTLEFT : rt ? HTRIGHT : t ? HTTOP : HTBOTTOM;
        }
    }
    if (w->client.contains(p.x, p.y)) return HTCLIENT;
    NcLayout n = ncLayout(w, r);
    if (n.closeBox.contains(p.x, p.y)) return HTSYSMENU;
    if (n.minBox.contains(p.x, p.y) && (w->style & WS_MINIMIZEBOX)) return HTMINBUTTON;
    if (n.zoomBox.contains(p.x, p.y) && (w->style & WS_MAXIMIZEBOX)) return HTMAXBUTTON;
    if (n.caption.contains(p.x, p.y)) return HTCAPTION;
    if (n.vbar.contains(p.x, p.y)) return HTVSCROLL;
    if (n.hbar.contains(p.x, p.y)) return HTHSCROLL;
    if (n.grip.contains(p.x, p.y)) return w->style & WS_THICKFRAME ? HTGROWBOX : HTBORDER;
    return HTBORDER;
}

// ==== lookup by position ==========================================================================
HWND16 windowFromPointIn(Wnd* top, Point p, bool forInput) {
    if (!top || !top->visible() || !top->window.contains(p.x, p.y)) return 0;
    HWND16 cur = top->h;
    for (;;) {
        Wnd* w = wnd(cur);
        if (!w || (w->style & WS_MINIMIZE) || !w->client.contains(p.x, p.y)) return cur;
        // The edge of a sizable child window belongs to its frame, even above its own children.
        if (forInput && !hasNativeCaption(w) && (w->style & WS_THICKFRAME)) {
            u16 ht = hitTest(w, p);
            if (ht >= HTSIZEFIRST && ht <= HTSIZELAST) return cur;
        }
        HWND16 found = 0;
        for (HWND16 ch : childList(w)) {
            Wnd* c = wnd(ch);
            if (!c || !c->visible() || !c->window.contains(p.x, p.y)) continue;
            if (!c->enabled()) continue;   // the parent gets the input of a disabled child
            // Static controls and group boxes answer HTTRANSPARENT. Only windows of the running task are
            // asked; the others would need a task switch in the middle of input processing.
            const u32 lp = make32(u16(s16(p.x)), u16(s16(p.y)));
            u16 ht = HTCLIENT;
            if (NativeProc np = nativeProcOf(c->proc)) ht = u16(np(ch, WM_NCHITTEST, 0, lp));
            else if (c->task == curTask()) ht = u16(sendMsg(ch, WM_NCHITTEST, 0, lp));
            if (ht == HTTRANSPARENT || !wnd(ch)) continue;
            found = ch;
            break;
        }
        if (!found) return wnd(cur) ? cur : HWND16(0);
        cur = found;
    }
}
HWND16 windowFromPoint(Point p, bool forInput) {
    for (HWND16 h : childList(desktop())) {
        Wnd* w = wnd(h);
        if (!w || !w->visible() || (w->style & WS_MINIMIZE) || !w->window.contains(p.x, p.y)) continue;
        if (!forInput && !w->enabled()) continue;
        if (HWND16 r = windowFromPointIn(w, p, forInput)) return r;
    }
    return 0;
}

static u16 WindowFromPoint16(u32 pt) {
    HWND16 h = windowFromPoint({s16(lo16(pt)), s16(hi16(pt))}, false);
    return h ? h : desktop()->h;
}
static u16 ChildWindowFromPoint16(HWND16 h, u32 pt) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    Point p = clientToScreen(w, {s16(lo16(pt)), s16(hi16(pt))});
    if (!w->client.contains(p.x, p.y)) return 0;
    for (Wnd* c = w->firstChild; c; c = c->next) if (c->window.contains(p.x, p.y)) return c->h;
    return h;
}

// ==== creation ====================================================================================
MinMax defaultMinMax(Wnd* w) {
    MinMax m;
    int sw = 0, sh = 0;
    platform().screenSize(sw, sh);
    if (isTop(w) || !w->parent) {
        Rect wa = platform().workArea();
        m.maxPos = {wa.left, wa.top};
        m.maxSize = {wa.w(), wa.h()};
        if (priv(w).maxPos) m.maxPos = *priv(w).maxPos;
    } else {
        m.maxSize = {w->parent->client.w(), w->parent->client.h()};
        if (priv(w).maxPos) m.maxPos = *priv(w).maxPos;
    }
    const bool cap = (w->style & WS_CAPTION) == WS_CAPTION;
    m.minTrack = {std::max(cap ? 100 : 1, systemMetric(SM_CXMINTRACK)), std::max(cap ? captionHeight() : 1, cap ? systemMetric(SM_CYMINTRACK) : 1)};
    if (!cap) m.minTrack.x = 1;
    m.maxTrack = {std::max(sw, m.maxSize.x) + 64, std::max(sh, m.maxSize.y) + 64};
    m.reserved = m.maxSize;
    return m;
}
MinMax queryMinMax(Wnd* w) {
    MinMax m = defaultMinMax(w);
    api::Scratch s(kSizeofMinMaxInfo);
    const Point in[5] = {m.reserved, m.maxSize, m.maxPos, m.minTrack, m.maxTrack};
    for (int i = 0; i < 5; i++) mem::wrPoint(s.ptr(u16(i * 4)), in[i]);
    sendMsg(w->h, WM_GETMINMAXINFO, 0, s.ptr().v);
    m.maxSize = mem::rdPoint(s.ptr(4));
    m.maxPos = mem::rdPoint(s.ptr(8));
    m.minTrack = mem::rdPoint(s.ptr(12));
    m.maxTrack = mem::rdPoint(s.ptr(16));
    return m;
}

HWND16 createWindow(const CreateParams& p) {
    Wnd* desk = desktop();
    // The windows of this program are being destroyed or already gone. Its dialog procedures, hooks and libraries still
    // run, but a new window would stay for good: nobody is left to close it.
    if (const Task* t = curTask(); t && t->ending) return 0;
    WndClass* cls = findClass(p.className, p.hInst);
    if (!cls) {
        WARN("user", "CreateWindow: unknown class '%s'", p.className.c_str());
        return 0;
    }
    Wnd* par = p.parent ? wnd(p.parent) : nullptr;
    if (p.parent && !par) { LOG("user", "CreateWindow %s: bad parent %04x", p.className.c_str(), p.parent); return 0; }
    u32 style = p.style;
    const bool child = (style & (WS_CHILD | WS_POPUP)) == WS_CHILD, tiled = !(style & (WS_CHILD | WS_POPUP));
    if (child && !par) return 0;
    if (par == desk && !child) par = nullptr;
    if (tiled) style |= WS_CAPTION | WS_CLIPSIBLINGS;
    if (style & WS_POPUP) style |= WS_CLIPSIBLINGS;

    // CW_USEDEFAULT is honoured for overlapped windows only; y then carries the show command.
    int x = p.x, y = p.y, cx = p.w, cy = p.h;
    auto isDef = [](int v) { return v == kUseDefault || v == int(CW_USEDEFAULT); };
    u16 showCmd = SW_SHOW;
    std::string placeKey;
    bool remembered = false;
    if (tiled) {
        Rect def = isDef(x) || isDef(cx) ? defaultPlacement() : Rect{};
        if (isDef(x) && !par) {
            placeKey = placeKeyFor(cls);
            if (auto r = rememberedPlace(placeKey)) { def = *r; remembered = true; }
        }
        if (isDef(x)) {
            if (!isDef(y)) showCmd = u16(y);
            x = def.left; y = def.top;
        }
        if (isDef(cx)) {
            Rect wa = platform().workArea();
            cx = remembered ? def.w() : std::max(120, std::min(def.w(), wa.right - x));
            cy = remembered ? def.h() : std::max(80, std::min(def.h(), wa.bottom - y));
        } else if (isDef(cy)) cy = def.h() ? def.h() : 400;
    } else {
        if (isDef(x)) x = y = 0;
        if (isDef(y)) y = 0;
        if (isDef(cx)) cx = cy = 0;
        if (isDef(cy)) cy = 0;
    }

    Wnd* w = allocWnd();
    if (!w) return 0;
    const HWND16 h = w->h;
    w->task = curTask();
    w->cls = cls;
    cls->refs++;
    w->proc = cls->proc;
    w->style = style & ~(WS_VISIBLE | kMinMaxBits);
    w->exStyle = p.exStyle & ~u32(WS_EX_TOPMOST);
    w->hInst = p.hInst;
    w->parent = child ? par : desk;
    w->owner = !child && par ? topLevel(par) : nullptr;
    w->extra.assign(cls->wndExtraBytes, 0);
    for (ScrollState& s : w->sb) s.max = 100;
    if (child) w->id = p.idOrMenu;
    priv(w).placeKey = std::move(placeKey);
    // New children go to the bottom, so the first control created is first in the tab order.
    linkAfter(w, child ? lastChild(par) : lastTopmost(w));
    if ((p.exStyle & WS_EX_TOPMOST) || (!child && w->owner && topmost(w->owner))) restack(w, HWND_TOPMOST);
    cx = std::max(0, cx); cy = std::max(0, cy);
    auto place = [&](Wnd* v) {
        Point o = fromParent(v, {x, y});
        v->window = limitSize(v, {o.x, o.y, o.x + cx, o.y + cy});
        if (!remembered) v->window = constrainTop(v, v->window);   // may lie on a second screen above the main one
        Point q = toParent(v, {v->window.left, v->window.top});
        x = q.x; y = q.y;
        v->client = {v->window.left, v->window.top, v->window.left, v->window.top};
    };
    place(w);
    LOG("user", "create %04x class %s \"%s\" style %08x ex %x (%d,%d %dx%d) parent %04x", h, cls->name.c_str(), p.title.c_str(), style, p.exStyle, x, y, cx, cy, p.parent);

    HMENU16 menu = child ? HMENU16(0) : p.idOrMenu;
    if (!child && !menu && cls->hasMenu) menu = loadMenu(cls->hInst ? cls->hInst : p.hInst, cls->menuName);
    if (!child) w->menu = menu;

    // CREATESTRUCT lives in guest memory for WM_NCCREATE and WM_CREATE.
    api::Scratch cs(kSizeofCreateStruct);
    std::optional<api::Scratch> titleCopy, classCopy;
    FarPtr titlePtr = p.titlePtr, classPtr = p.classNamePtr;
    if (!titlePtr && !p.title.empty()) { titleCopy.emplace(std::string_view(p.title)); titlePtr = titleCopy->ptr(); }
    if (!classPtr) { classCopy.emplace(std::string_view(cls->name)); classPtr = classCopy->ptr(); }
    auto fill = [&] {
        mem::wrFar(cs.ptr(0), p.lpParam);
        mem::wr16(cs.ptr(4), p.hInst);
        mem::wr16(cs.ptr(6), child ? p.idOrMenu : menu);
        mem::wr16(cs.ptr(8), p.parent);
        mem::wr16(cs.ptr(10), u16(s16(clampS16(cy))));
        mem::wr16(cs.ptr(12), u16(s16(clampS16(cx))));
        mem::wr16(cs.ptr(14), u16(s16(clampS16(y))));
        mem::wr16(cs.ptr(16), u16(s16(clampS16(x))));
        mem::wr32(cs.ptr(18), style);
        mem::wrFar(cs.ptr(22), titlePtr);
        mem::wrFar(cs.ptr(26), classPtr);
        mem::wr32(cs.ptr(30), p.exStyle);
    };
    auto discard = [&] {   // creation failed before WM_CREATE: only WM_NCDESTROY is sent
        if (Wnd* v = wnd(h)) { v->destroying = true; freeWindow(h); }
        return HWND16(0);
    };

    if (hasHook(WH_CBT)) {
        fill();
        api::Scratch cb(6);
        mem::wrFar(cb.ptr(0), cs);
        mem::wr16(cb.ptr(4), HWND_TOP);
        if (callHooks(WH_CBT, HCBT_CREATEWND, h, cb.ptr().v)) return discard();
        if (!(w = wnd(h))) return 0;
        x = mem::rds16(cs.ptr(16)); y = mem::rds16(cs.ptr(14)); cx = mem::rds16(cs.ptr(12)); cy = mem::rds16(cs.ptr(10));
        place(w);
    }
    if (tiled || (style & WS_THICKFRAME)) {
        MinMax mm = queryMinMax(w);
        if (!(w = wnd(h))) return 0;
        cx = std::max(mm.minTrack.x, std::min(cx, std::max(mm.maxTrack.x, mm.minTrack.x)));
        cy = std::max(mm.minTrack.y, std::min(cy, std::max(mm.maxTrack.y, mm.minTrack.y)));
        place(w);
    }
    fill();
    if (!sendMsg(h, WM_NCCREATE, 0, cs.ptr().v)) { LOG("user", "WM_NCCREATE refused by %04x", h); return discard(); }
    if (!(w = wnd(h))) return 0;
    u32 wvr;
    Rect cli = askClient(h, w->window, nullptr, wvr);
    if (!(w = wnd(h))) return 0;
    for (Wnd* c = w->firstChild; c; c = c->next) offsetTree(c, cli.left - w->client.left, cli.top - w->client.top);
    w->client = cli;
    if (s32(sendMsg(h, WM_CREATE, 0, cs.ptr().v)) == -1) {
        LOG("user", "WM_CREATE failed for %04x", h);
        if (wnd(h)) destroyWindow(h);
        return 0;
    }
    if (!(w = wnd(h))) return 0;
    if (tiled) priv(w).sizePending = true;   // delivered by the first ShowWindow
    else {
        sendMsg(h, WM_SIZE, SIZE_RESTORED, sizeParam(w));
        if (!(w = wnd(h))) return 0;
        sendMsg(h, WM_MOVE, 0, moveParam(w));
        if (!(w = wnd(h))) return 0;
    }
    if (child) {
        parentNotify(h, WM_CREATE);
        if (!(w = wnd(h))) return 0;
    }
    if (style & kMinMaxBits) {
        u16 t = style & WS_MINIMIZE ? SW_SHOWMINIMIZED : SW_SHOWMAXIMIZED;
        if (style & WS_VISIBLE) showCmd = t == SW_SHOWMINIMIZED ? SW_SHOWMINNOACTIVE : SW_SHOWMAXIMIZED;
        else changeState(h, t, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW, 0, false);
        if (!wnd(h)) return 0;
    }
    if (style & WS_VISIBLE) showWindow(h, showCmd);
    if (!(w = wnd(h))) return 0;
    if (!child && !w->owner && hasHook(WH_SHELL)) callHooks(WH_SHELL, HSHELL_WINDOWCREATED, h, 0);
    return wnd(h) ? h : HWND16(0);
}

static u16 CreateWindowEx16(u32 ex, FarPtr cls, FarPtr title, u32 style, s16 x, s16 y, s16 cx, s16 cy, HWND16 parent, u16 menu, HINST16 inst, FarPtr param) {
    CreateParams p;
    p.className = classNameArg(cls);
    p.classNamePtr = cls;
    if (title.sel()) p.title = mem::str(title);
    p.titlePtr = title;
    p.style = style; p.exStyle = ex & 0x3F;
    p.x = x; p.y = y; p.w = cx; p.h = cy;
    p.parent = parent; p.idOrMenu = menu;
    p.hInst = inst ? inst : curTask()->hInst;
    p.lpParam = param;
    return createWindow(p);
}
static u16 CreateWindow16(FarPtr cls, FarPtr title, u32 style, s16 x, s16 y, s16 cx, s16 cy, HWND16 parent, u16 menu, HINST16 inst, FarPtr param) {
    return CreateWindowEx16(0, cls, title, style, x, y, cx, cy, parent, menu, inst, param);
}

HWND16 nextActivatable(const Wnd* w) {
    auto ok = [&](const Wnd* c) { return c && c != w && c->visible() && c->enabled() && !(c->style & WS_MINIMIZE) && !c->destroying; };
    if (w && ok(w->owner)) return w->owner->h;
    for (Wnd* c = firstTopLevel(); c; c = c->next) if (ok(c) && w && c->task == w->task) return c->h;
    return 0;
}

bool destroyWindow(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w || w == g_desktop || w->destroying) return false;
    if (hasHook(WH_CBT) && callHooks(WH_CBT, HCBT_DESTROYWND, h, 0)) return false;
    if (!(w = wnd(h))) return true;
    const bool child = w->isChild();
    if (!child && !w->owner && hasHook(WH_SHELL)) callHooks(WH_SHELL, HSHELL_WINDOWDESTROYED, h, 0);
    if (!(w = wnd(h)) || w->destroying) return true;
    Destroying mark(w);
    LOG("user", "destroy %04x", h);
    rememberPlace(w);
    if (w->dlg) {
        dialogGoing(h);
        if (!(w = wnd(h))) return true;
    }
    if (child) {
        parentNotify(h, WM_DESTROY);
        if (!(w = wnd(h))) return true;
    }
    if (w->visible() || (w->host && priv(w).hostShown)) {
        Apply a;
        a.wp = {h, 0, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE};
        applyPos(h, a);
    } else if (isTop(w)) activationLeaves(h);
    if (!(w = wnd(h))) return true;
    if (!child) {
        std::vector<HWND16> owned;
        for (Wnd* s = firstTopLevel(); s; s = s->next) if (s->owner == w) owned.push_back(s->h);
        for (HWND16 o : owned) if (wnd(o)) destroyWindow(o);
        if (!wnd(h)) return true;
    }
    sendDestroy(h);
    freeWindow(h);
    return true;
}
static u16 DestroyWindow16(HWND16 h) { return destroyWindow(h); }

// ==== showing =====================================================================================
bool showWindow(HWND16 h, u16 cmd) {
    Wnd* w = wnd(h);
    if (!w || w == g_desktop) return false;
    const bool hostMove = g_hostMove && isTop(w);
    GuestMoveScope guest;
    const bool was = w->visible(), top = isTop(w);
    if (cmd == 10 /* "use the start-up command" */) cmd = curTask() ? curTask()->cmdShow : u16(SW_SHOWNORMAL);
    bool activateIt = true, state = false;
    u16 target = 0;
    switch (cmd) {
    case SW_HIDE: break;
    case SW_SHOWNOACTIVATE: activateIt = false; target = SW_SHOWNORMAL; state = true; break;
    case SW_SHOWNORMAL: case SW_RESTORE: target = SW_SHOWNORMAL; state = true; break;
    case SW_SHOWMINNOACTIVE: case SW_MINIMIZE: activateIt = false; target = SW_SHOWMINIMIZED; state = true; break;
    case SW_SHOWMINIMIZED: target = SW_SHOWMINIMIZED; state = true; break;
    case SW_SHOWMAXIMIZED: target = SW_SHOWMAXIMIZED; state = true; break;
    case SW_SHOWNA: activateIt = false; break;
    case SW_SHOW: break;
    default: cmd = SW_SHOW; break;
    }
    if (cmd == SW_RESTORE && (w->style & WS_MINIMIZE) && priv(w).maxOnRestore) target = SW_SHOWMAXIMIZED;
    if (cmd == SW_SHOWNOACTIVATE && !(w->style & kMinMaxBits)) state = false;

    if (cmd == SW_HIDE) {
        if (!was && !(top && priv(w).hostShown)) return false;
        sendMsg(h, WM_SHOWWINDOW, 0, 0);
        if (!wnd(h)) return was;
        Apply a;
        a.wp = {h, 0, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER};
        if (askChanging(h, a.wp)) applyPos(h, a);
        return was;
    }

    u16 flags = SWP_SHOWWINDOW;
    if (!activateIt) flags |= SWP_NOACTIVATE | SWP_NOZORDER;
    if (!top) flags |= SWP_NOACTIVATE | SWP_NOZORDER;
    if (!was) {
        sendMsg(h, WM_SHOWWINDOW, 1, 0);
        if (!(w = wnd(h))) return was;
        priv(w).hiddenByOwner = false;
    }
    const bool hadActive = activeWindow() == h, wasIcon = w->style & WS_MINIMIZE;
    if (state) changeState(h, target, flags, HWND_TOP, hostMove);
    else {
        Apply a;
        a.hostMove = hostMove;
        a.wp = {h, HWND_TOP, 0, 0, 0, 0, u16(flags | SWP_NOSIZE | SWP_NOMOVE)};
        if (askChanging(h, a.wp)) applyPos(h, a);
    }
    if (!(w = wnd(h))) return was;
    if (priv(w).sizePending) {
        priv(w).sizePending = false;
        sendMsg(h, WM_SIZE, sizeType(w), sizeParam(w));
        if (!(w = wnd(h))) return was;
        sendMsg(h, WM_MOVE, 0, moveParam(w));
        if (!(w = wnd(h))) return was;
    }
    if (top && hadActive && cmd == SW_MINIMIZE) activationLeaves(h);
    // A window that became active as an icon has no focus yet, and typing would go nowhere: it is told once more,
    // now that it is open.
    auto unfocused = [&] {
        Wnd* f = wnd(focus());
        return (w = wnd(h)) && !(w->style & WS_MINIMIZE) && activeWindow() == h && (!f || topLevel(f) != w);
    };
    if (top && wasIcon && unfocused()) {
        sendMsg(h, WM_ACTIVATE, WA_ACTIVE, 0);
        if (unfocused()) setFocus(h);
    }
    return was;
}
static u16 ShowWindow16(HWND16 h, s16 cmd) { return showWindow(h, u16(cmd)); }
static void CloseWindow16(HWND16 h) { showWindow(h, SW_MINIMIZE); }
static u16 OpenIcon16(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (w->style & WS_MINIMIZE) showWindow(h, SW_RESTORE);
    return 1;
}

void showOwnedPopups(HWND16 owner, bool show) {
    Wnd* o = wnd(owner);
    if (!o) return;
    std::vector<HWND16> v;
    for (Wnd* s = firstTopLevel(); s; s = s->next)
        if (s->owner == o && (show ? priv(s).hiddenByOwner : s->visible())) v.push_back(s->h);
    for (HWND16 h : v) {
        Wnd* w = wnd(h);
        if (!w) continue;
        // DefWindowProc does the work, so a program can keep its popup on screen by not passing this on.
        if (!show) priv(w).hiddenByOwner = true;
        sendMsg(h, WM_SHOWWINDOW, show, show ? SW_PARENTOPENING : SW_PARENTCLOSING);
        if ((w = wnd(h))) priv(w).hiddenByOwner = !w->visible();
    }
}
static void ShowOwnedPopups16(HWND16 h, u16 show) { showOwnedPopups(h, show); }

bool enableWindow(HWND16 h, bool on) {
    Wnd* w = wnd(h);
    if (!w) return false;
    const bool wasDisabled = !w->enabled();
    if (on == !wasDisabled) return wasDisabled;
    if (on) w->style &= ~u32(WS_DISABLED);
    else {
        w->style |= WS_DISABLED;
        if (capture() && wnd(capture()) && isDescendant(wnd(capture()), w)) { sendMsg(capture(), WM_CANCELMODE, 0, 0); if (!(w = wnd(h))) return wasDisabled; }
        if (popupWindow() == h) { sendMsg(h, WM_CANCELMODE, 0, 0); if (!(w = wnd(h))) return wasDisabled; }
        Wnd* f = wnd(focus());
        if (f && isDescendant(f, w)) setFocus(0);
        if (!(w = wnd(h))) return wasDisabled;
    }
    if (w->host) platform().enable(w->host, on);
    sendMsg(h, WM_ENABLE, on, 0);
    return wasDisabled;
}
static u16 EnableWindow16(HWND16 h, u16 on) { return enableWindow(h, on); }

// ==== position ====================================================================================
bool setWindowPos(HWND16 h, HWND16 after, int x, int y, int cx, int cy, u16 flags) {
    Wnd* w = wnd(h);
    if (!w || w == g_desktop) return false;
    const bool hostMove = g_hostMove && isTop(w);
    GuestMoveScope guest;
    if (!(flags & SWP_NOZORDER) && after != HWND_TOP && after != HWND_BOTTOM && after != HWND_TOPMOST && after != HWND_NOTOPMOST) {
        Wnd* a = wnd(after);
        if (!a || a->parent != w->parent) return false;
        if (a == w) flags |= SWP_NOZORDER;
    }
    Apply a;
    a.hostMove = hostMove;
    a.wp = {h, after, x, y, cx, cy, u16(flags & ~(SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE))};
    a.wp.cx = std::max(0, a.wp.cx);
    a.wp.cy = std::max(0, a.wp.cy);
    return askChanging(h, a.wp) && applyPos(h, a);
}
static u16 SetWindowPos16(HWND16 h, HWND16 after, s16 x, s16 y, s16 cx, s16 cy, u16 flags) {
    return setWindowPos(h, after, x, y, cx, cy, flags & SWP_VALID);
}

bool moveWindow(HWND16 h, int x, int y, int cx, int cy, bool repaint) {
    return setWindowPos(h, 0, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE | (repaint ? 0 : SWP_NOREDRAW));
}
static u16 MoveWindow16(HWND16 h, s16 x, s16 y, s16 cx, s16 cy, u16 repaint) {
    if (!wnd(h)) return 0;
    bool ok = moveWindow(h, x, y, cx, cy, repaint);
    if (repaint && wnd(h)) updateWindow(h);
    return ok;
}

static std::map<u16, std::vector<WindowPos>> g_defer;
static u16 BeginDeferWindowPos16(s16 n) {
    static u16 next = 0;
    if (n < 0) return 0;
    do { next = next >= 0x7F00 ? 0x0102 : u16(std::max<int>(next, 0x0100) + 2); } while (g_defer.count(next));
    g_defer[next].reserve(size_t(n));
    return next;
}
static u16 DeferWindowPos16(u16 hdwp, HWND16 h, HWND16 after, s16 x, s16 y, s16 cx, s16 cy, u16 flags) {
    auto it = g_defer.find(hdwp);
    if (it == g_defer.end()) return 0;
    Wnd* w = wnd(h);
    if (!w || w == g_desktop) { g_defer.erase(it); return 0; }
    for (WindowPos& p : it->second) {
        if (p.h != h) continue;   // second request for the same window: merge
        if (!(flags & SWP_NOMOVE)) { p.x = x; p.y = y; p.flags &= ~SWP_NOMOVE; }
        if (!(flags & SWP_NOSIZE)) { p.cx = cx; p.cy = cy; p.flags &= ~SWP_NOSIZE; }
        if (!(flags & SWP_NOZORDER)) { p.after = after; p.flags &= ~SWP_NOZORDER; }
        p.flags |= flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW | SWP_FRAMECHANGED);
        return hdwp;
    }
    it->second.push_back({h, after, x, y, cx, cy, u16(flags & SWP_VALID)});
    return hdwp;
}
static u16 EndDeferWindowPos16(u16 hdwp) {
    auto it = g_defer.find(hdwp);
    if (it == g_defer.end()) return 0;
    std::vector<WindowPos> v = std::move(it->second);
    g_defer.erase(it);
    HoldPresent hold;
    // Backgrounds are erased once at the end, when every window has its final place.
    std::set<HWND16> parents;
    for (const WindowPos& p : v) {
        if (!wnd(p.h)) continue;
        setWindowPos(p.h, p.after, p.x, p.y, p.cx, p.cy, p.flags | SWP_DEFERERASE);
        if (Wnd* w = wnd(p.h); w && !(p.flags & SWP_DEFERERASE)) parents.insert(isTop(w) || !w->parent ? w->h : w->parent->h);
    }
    for (HWND16 h : parents) if (Wnd* w = wnd(h)) syncErase(w);
    return 1;
}

static u16 BringWindowToTop16(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    return setWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);
}

void arrangeIcons(Wnd* parent) {
    if (!parent) return;
    const HWND16 p = parent->h;
    const int bh = iconBarHeight(), perRow = std::max(1, parent->client.w() / kIconBarW);
    int slot = 0;
    for (HWND16 h : childList(parent)) {
        Wnd* c = wnd(h);
        if (!c || !c->visible() || !(c->style & WS_MINIMIZE)) continue;
        int x = (slot % perRow) * kIconBarW, y = parent->client.h() - (slot / perRow + 1) * bh;
        slot++;
        priv(c).minPos.reset();
        setWindowPos(h, 0, x, y, kIconBarW, bh, SWP_NOZORDER | SWP_NOACTIVATE);
        if (!wnd(p)) return;
    }
}
static u16 ArrangeIconicWindows16(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w || w == g_desktop) return 0;   // minimised top-level windows live in the Dock
    arrangeIcons(w);
    return u16(iconBarHeight());
}

static u16 GetWindowPlacement16(HWND16 h, FarPtr p) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    WndPriv& pv = priv(w);
    const bool iconic = w->style & WS_MINIMIZE, zoomed = w->style & WS_MAXIMIZE;
    u16 show = iconic ? SW_SHOWMINIMIZED : zoomed ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    Rect n = iconic || zoomed ? w->restored : w->window;
    Point o = toParent(w, {0, 0});
    mem::ptr(p, kSizeofPlacement);
    mem::wr16(p, kSizeofPlacement);
    mem::wr16(p + 2, (pv.minPos ? WPF_SETMINPOSITION : 0) | (iconic && pv.maxOnRestore ? WPF_RESTORETOMAXIMIZED : 0));
    mem::wr16(p + 4, show);
    mem::wrPoint(p + 6, pv.minPos.value_or(Point{-1, -1}));
    mem::wrPoint(p + 10, pv.maxPos.value_or(Point{-1, -1}));
    mem::wrRect(p + 14, n.offset(o.x, o.y));
    return 1;
}
static u16 setPlacement(HWND16 h, u16 show, u16 flags, Point mn, Point mx, const Rect* normal) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    WndPriv& pv = priv(w);
    if ((flags & WPF_SETMINPOSITION) && mn != Point{-1, -1}) pv.minPos = mn;
    if (mx != Point{-1, -1} && !isTop(w)) pv.maxPos = mx;
    if (normal && !normal->empty()) {
        Point o = fromParent(w, {0, 0});
        Rect r = normal->offset(o.x, o.y);
        if (isTop(w)) {
            // A position saved on another display must not lose the title bar.
            Rect wa = platform().workArea();
            if (r.left > wa.right - 40 || r.right < wa.left + 40) r = r.offset(wa.left + 20 - r.left, 0);
            if (r.top > wa.bottom - 40) r = r.offset(0, wa.top + 20 - r.top);
        }
        if (w->style & kMinMaxBits) w->restored = constrainTop(w, r);
        else {
            Point q = toParent(w, {r.left, r.top});
            setWindowPos(h, 0, q.x, q.y, r.w(), r.h(), SWP_NOZORDER | SWP_NOACTIVATE);
            if (!wnd(h)) return 0;
        }
    }
    showWindow(h, show);
    if ((w = wnd(h)) && (flags & WPF_RESTORETOMAXIMIZED) && (w->style & WS_MINIMIZE)) priv(w).maxOnRestore = true;
    return 1;
}
static u16 SetWindowPlacement16(HWND16 h, FarPtr p) {
    Rect n = mem::rdRect(p + 14);
    return setPlacement(h, mem::rd16(p + 4), mem::rd16(p + 2), mem::rdPoint(p + 6), mem::rdPoint(p + 10), &n);
}
static u16 GetInternalWindowPos16(HWND16 h, FarPtr rc, FarPtr pt) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    const bool iconic = w->style & WS_MINIMIZE, zoomed = w->style & WS_MAXIMIZE;
    Point o = toParent(w, {0, 0});
    if (rc) mem::wrRect(rc, (iconic || zoomed ? w->restored : w->window).offset(o.x, o.y));
    if (pt) mem::wrPoint(pt, priv(w).minPos.value_or(Point{-1, -1}));
    return iconic ? SW_SHOWMINIMIZED : zoomed ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
}
static u16 SetInternalWindowPos16(HWND16 h, u16 show, FarPtr rc, FarPtr pt) {
    Rect n = rc ? mem::rdRect(rc) : Rect{};
    Point mn = pt ? mem::rdPoint(pt) : Point{-1, -1};
    return setPlacement(h, show, pt ? WPF_SETMINPOSITION : 0, mn, {-1, -1}, rc ? &n : nullptr);
}

static u16 SetParent16(HWND16 h, HWND16 newParent) {
    Wnd* w = wnd(h);
    Wnd* np = newParent ? wnd(newParent) : desktop();
    if (!w || !np || w == g_desktop || belongsTo(np, w)) return 0;
    HWND16 old = w->parent ? w->parent->h : HWND16(0);
    if (w->parent == np) return old;
    const bool vis = w->visible();
    if (vis) {
        Apply a;
        a.wp = {h, 0, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE};
        applyPos(h, a);
        if (!(w = wnd(h)) || !(np = newParent ? wnd(newParent) : g_desktop) || belongsTo(np, w)) return 0;
    }
    Point rel = toParent(w, {w->window.left, w->window.top});
    if (w->host) {
        platform().destroyWindow(w->host);
        w->host = 0;
        w->surface.reset();
        WndPriv& pv = priv(w);
        pv.hostShown = pv.hostMin = pv.hostMax = false;
        pv.docPath.clear();
    }
    unlink(w);
    w->parent = np;
    linkAfter(w, isTop(w) ? lastTopmost(w) : nullptr);
    Point abs = fromParent(w, rel);
    offsetTree(w, abs.x - w->window.left, abs.y - w->window.top);
    // The frame differs between host and drawn windows.
    Rect cli = calcClient(w, w->window);
    for (Wnd* c = w->firstChild; c; c = c->next) offsetTree(c, cli.left - w->client.left, cli.top - w->client.top);
    w->client = cli;
    if (vis) {
        Apply a;
        a.wp = {h, HWND_TOP, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_FRAMECHANGED | SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE};
        applyPos(h, a);
    }
    return old;
}

static u16 FlashWindow16(HWND16 h, u16 invert) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    const bool active = isTop(w) ? activeWindow() == h : priv(w).ncActive;
    if (!isTop(w) || !w->host) {
        sendMsg(h, WM_NCACTIVATE, invert ? !priv(w).ncActive : active, 0);
    }
    return active;
}

// ==== text ========================================================================================
void setWindowText(HWND16 h, std::string_view s) { sendMsgStr(h, WM_SETTEXT, 0, s); }
std::string windowText(HWND16 h) {
    if (!wnd(h)) return {};
    u32 n = sendMsg(h, WM_GETTEXTLENGTH, 0, 0) & 0xFFFF;
    if (!wnd(h) || !n) return {};
    n = std::min<u32>(n + 2, 0xFFF0);
    api::Scratch buf(n);
    sendMsg(h, WM_GETTEXT, u16(n), buf.ptr().v);
    return mem::str(buf, n - 1);
}
static void SetWindowText16(HWND16 h, FarPtr s) {
    if (!wnd(h)) return;
    if (s) sendMsg(h, WM_SETTEXT, 0, s.v);
    else setWindowText(h, "");
}
static s16 GetWindowText16(HWND16 h, FarPtr buf, s16 cap) {
    if (!buf || cap <= 0) return 0;
    mem::wr8(buf, 0);
    if (!wnd(h)) return 0;
    sendMsg(h, WM_GETTEXT, u16(cap), buf.v);
    return s16(mem::strLen(buf));   // some window procedures return nonsense
}
static s16 GetWindowTextLength16(HWND16 h) { return wnd(h) ? s16(sendMsg(h, WM_GETTEXTLENGTH, 0, 0)) : s16(0); }

// ==== window words ================================================================================
static HWND16 parentHandle(const Wnd* w) {   // GetParent semantics
    if (w->isChild()) return w->parent && w->parent != g_desktop ? w->parent->h : HWND16(0);
    return w->owner ? w->owner->h : HWND16(0);
}
static u16 GetWindowWord16(HWND16 h, s16 idx) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (idx >= 0) {
        u8* p = extraAt(w->extra, idx, 2);
        u16 v = 0;
        if (p) std::memcpy(&v, p, 2);
        else LOG("user", "GetWindowWord(%04x, %d): out of range", h, idx);
        return v;
    }
    switch (idx) {
    case -4: return w->proc.off();
    case -2: return w->proc.sel();
    case -6: return w->hInst;
    case -8: return parentHandle(w);
    case -12: return w->isChild() ? w->id : w->menu;
    case -16: return lo16(w->style);
    case -14: return hi16(w->style);
    case -20: return lo16(w->exStyle);
    case -18: return hi16(w->exStyle);
    default: return 0;
    }
}
static void styleChanged(Wnd* w, u32 old) {
    if (!w->host) return;
    // Frame metrics only change with SetWindowPos(SWP_FRAMECHANGED), as on Windows; buttons at once.
    if ((old & WS_CAPTION) == (w->style & WS_CAPTION)) syncHostWindow(w);
}
static u32 SetWindowLong16(HWND16 h, s16 idx, u32 v);
static u16 SetWindowWord16(HWND16 h, s16 idx, u16 v) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    u16 old = GetWindowWord16(h, idx);
    if (idx >= 0) {
        if (u8* p = extraAt(w->extra, idx, 2)) std::memcpy(p, &v, 2);
        else { LOG("user", "SetWindowWord(%04x, %d): out of range", h, idx); return 0; }
        return old;
    }
    switch (idx) {
    case -6: w->hInst = v; break;
    case -8:
        if (w->isChild()) SetParent16(h, v);
        else {
            Wnd* o = v ? wnd(v) : nullptr;
            w->owner = o && o != g_desktop && !belongsTo(topLevel(o), w) ? topLevel(o) : nullptr;
            if (w->host) syncHostWindow(w);
        }
        break;
    case -12:
        if (w->isChild()) w->id = v;
        else { w->menu = v; attachMenu(w); }
        break;
    case -16: SetWindowLong16(h, -16, make32(v, hi16(w->style))); break;
    case -14: SetWindowLong16(h, -16, make32(lo16(w->style), v)); break;
    case -4: w->proc = FarPtr(w->proc.sel(), v); break;
    case -2: w->proc = FarPtr(v, w->proc.off()); break;
    default: break;
    }
    return old;
}
static u32 GetWindowLong16(HWND16 h, s16 idx) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (idx >= 0) {
        u8* p = extraAt(w->extra, idx, 4);
        u32 v = 0;
        if (p) std::memcpy(&v, p, 4);
        else LOG("user", "GetWindowLong(%04x, %d): out of range", h, idx);
        return v;
    }
    switch (idx) {
    case -4: return w->proc.v;
    case -16: return w->style;
    case -20: return w->exStyle;
    case -8: return make32(parentHandle(w), w->hInst);
    default: return GetWindowWord16(h, idx);
    }
}
static u32 SetWindowLong16(HWND16 h, s16 idx, u32 v) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    u32 old = GetWindowLong16(h, idx);
    if (idx >= 0) {
        if (u8* p = extraAt(w->extra, idx, 4)) std::memcpy(p, &v, 4);
        else { LOG("user", "SetWindowLong(%04x, %d): out of range", h, idx); return 0; }
        return old;
    }
    switch (idx) {
    case -4: w->proc = FarPtr(v); break;
    case -16: {
        // The minimise and maximise bits mirror real state here; programs only mean to pass them along.
        u32 was = w->style;
        w->style = (v & ~kMinMaxBits) | (was & kMinMaxBits);
        styleChanged(w, was);
        break;
    }
    case -20: {
        u32 was = w->exStyle;
        w->exStyle = v;
        if (was != v && w->host) syncHostWindow(w);
        break;
    }
    default: SetWindowWord16(h, idx, u16(v));
    }
    return old;
}

// ==== tree queries ================================================================================
static u16 GetParent16(HWND16 h) { Wnd* w = wnd(h); return w ? parentHandle(w) : HWND16(0); }
static u16 GetTopWindow16(HWND16 h) {
    Wnd* w = h ? wnd(h) : desktop();
    return w && w->firstChild ? w->firstChild->h : HWND16(0);
}
static u16 GetWindow16(HWND16 h, u16 cmd) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    Wnd* r = nullptr;
    switch (cmd) {
    case GW_HWNDFIRST: r = w->parent ? w->parent->firstChild : nullptr; break;
    case GW_HWNDLAST: r = w->parent ? lastChild(w->parent) : nullptr; break;
    case GW_HWNDNEXT: r = w->next; break;
    case GW_HWNDPREV: r = prevSibling(w); break;
    case GW_OWNER: r = w->owner; break;
    case GW_CHILD: r = w->firstChild; break;
    default: break;
    }
    return r ? r->h : HWND16(0);
}
static u16 IsWindow16(HWND16 h) { return wnd(h) != nullptr; }
static u16 IsChild16(HWND16 p, HWND16 h) {
    Wnd *a = wnd(p), *w = wnd(h);
    return a && w && a != w && isDescendant(w, a) && (a != g_desktop || w->isChild());
}
static u16 IsWindowVisible16(HWND16 h) { Wnd* w = wnd(h); return w && isVisibleDeep(w); }
static u16 IsWindowEnabled16(HWND16 h) { Wnd* w = wnd(h); return w && w->enabled(); }
static u16 IsIconic16(HWND16 h) { Wnd* w = wnd(h); return w && (w->style & WS_MINIMIZE); }
static u16 IsZoomed16(HWND16 h) { Wnd* w = wnd(h); return w && (w->style & WS_MAXIMIZE); }
static u16 AnyPopup16() {
    for (Wnd* w = firstTopLevel(); w; w = w->next) if (w->owner && w->visible()) return 1;
    return 0;
}
static u16 GetDesktopWindow16() { return desktop()->h; }
static u16 GetWindowTask16(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    return w->task ? w->task->h : curTask()->h;
}
Wnd* childFromId(Wnd* parent, u16 id) {
    if (parent) for (Wnd* c = parent->firstChild; c; c = c->next) if (c->id == id) return c;
    return nullptr;
}

static u16 FindWindow16(FarPtr cls, FarPtr title) {
    std::string cn = classNameArg(cls), tn = title.sel() ? mem::str(title) : std::string();
    for (HWND16 h : childList(desktop())) {
        Wnd* w = wnd(h);
        if (!w || w->destroying) continue;
        if (cls && (!w->cls || text::icmp(w->cls->name, cn))) continue;
        if (title && text::icmp(w->text, tn)) continue;
        return h;
    }
    return 0;
}

static bool callEnum(FarPtr proc, HWND16 h, u32 lp) {
    return api::callFar(proc, api::Args().w(h).d(lp), {.ax = curTask()->hInst}) & 0xFFFF;
}
static u16 EnumWindows16(FarPtr proc, u32 lp) {
    if (!proc) return 0;
    for (HWND16 h : childList(desktop())) if (wnd(h) && !callEnum(proc, h, lp)) return 0;
    return 1;
}
static void collect(const Wnd* w, std::vector<HWND16>& v) {
    for (Wnd* c = w->firstChild; c; c = c->next) { v.push_back(c->h); collect(c, v); }
}
static u16 EnumChildWindows16(HWND16 parent, FarPtr proc, u32 lp) {
    if (!proc) return 0;
    if (!parent || parent == desktop()->h) return EnumWindows16(proc, lp);
    Wnd* w = wnd(parent);
    if (!w) return 0;
    std::vector<HWND16> v;
    collect(w, v);
    for (HWND16 h : v) if (wnd(h) && !callEnum(proc, h, lp)) return 0;
    return 1;
}
static u16 EnumTaskWindows16(HTASK16 task, FarPtr proc, u32 lp) {
    if (!proc) return 0;
    if (!task) task = curTask()->h;
    for (HWND16 h : childList(desktop())) {
        Wnd* w = wnd(h);
        if (w && w->task && w->task->h == task && !callEnum(proc, h, lp)) return 0;
    }
    return 1;
}
void forEachTopLevel(const std::function<void(Wnd*)>& f) {
    for (HWND16 h : childList(desktop())) if (Wnd* w = wnd(h)) f(w);
}
void broadcastSysChange(u16 msg, u16 wp, u32 lp) {
    for (HWND16 h : childList(desktop())) if (wnd(h)) sendMsg(h, msg, wp, lp);
}

// ==== properties ==================================================================================
bool PropLess::operator()(const std::string& a, const std::string& b) const { return text::upperStr(a) < text::upperStr(b); }
static u16 SetProp16(HWND16 h, FarPtr key, u16 value) {
    Wnd* w = wnd(h);
    std::string k = propKey(key);
    if (!w || k.empty()) return 0;
    w->props[k] = value;
    return 1;
}
static u16 GetProp16(HWND16 h, FarPtr key) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    auto it = w->props.find(propKey(key));
    return it == w->props.end() ? u16(0) : it->second;
}
static u16 RemoveProp16(HWND16 h, FarPtr key) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    auto it = w->props.find(propKey(key));
    if (it == w->props.end()) return 0;
    u16 v = it->second;
    w->props.erase(it);
    return v;
}
static s16 EnumProps16(HWND16 h, FarPtr proc) {
    Wnd* w = wnd(h);
    if (!w || !proc || w->props.empty()) return -1;
    auto snap = w->props;
    s16 r = -1;
    for (auto& [k, v] : snap) {
        if (!wnd(h)) break;
        if (k[0] == '#' && atoi(k.c_str() + 1) > 0) {
            r = s16(api::callFar(proc, api::Args().w(h).p(FarPtr(0, u16(atoi(k.c_str() + 1)))).w(v), {.ax = curTask()->hInst}));
        } else {
            api::Scratch s{std::string_view(k)};
            r = s16(api::callFar(proc, api::Args().w(h).p(s).w(v), {.ax = curTask()->hInst}));
        }
        if (!r) break;
    }
    return r;
}

// ==== coordinates =================================================================================
static void GetWindowRect16(HWND16 h, FarPtr p) { if (Wnd* w = h ? wnd(h) : desktop()) mem::wrRect(p, w->window); }
static void GetClientRect16(HWND16 h, FarPtr p) {
    Wnd* w = h ? wnd(h) : desktop();
    if (w) mem::wrRect(p, {0, 0, w->client.w(), w->client.h()});
}
static void ClientToScreen16(HWND16 h, FarPtr p) { if (Wnd* w = wnd(h)) mem::wrPoint(p, clientToScreen(w, mem::rdPoint(p))); }
static void ScreenToClient16(HWND16 h, FarPtr p) { if (Wnd* w = wnd(h)) mem::wrPoint(p, screenToClient(w, mem::rdPoint(p))); }
static void MapWindowPoints16(HWND16 from, HWND16 to, FarPtr p, u16 n) {
    Wnd *f = from ? wnd(from) : desktop(), *t = to ? wnd(to) : desktop();
    if (!f || !t) return;
    const int dx = f->client.left - t->client.left, dy = f->client.top - t->client.top;
    for (u32 i = 0; i < n; i++) {
        FarPtr q = mem::hugeAdd(p, i * 4);
        Point v = mem::rdPoint(q);
        mem::wrPoint(q, {v.x + dx, v.y + dy});
    }
}
static void AdjustWindowRectEx16(FarPtr p, u32 style, u16 menu, u32 ex) {
    Rect r = mem::rdRect(p);
    adjustRect(r, style, menu, ex);
    mem::wrRect(p, r);
}
static void AdjustWindowRect16(FarPtr p, u32 style, u16 menu) { AdjustWindowRectEx16(p, style, menu, 0); }

static void SwitchToThisWindow16(HWND16 h, u16) {
    Wnd* w = topLevel(wnd(h));
    if (!w || w == g_desktop) return;
    if (w->style & WS_MINIMIZE) showWindow(w->h, SW_RESTORE);
    else activate(w->h, false);
}

// ==== registration ================================================================================
void registerWndApi(api::ModuleDef& m) {
    registerBuiltinClass("#32768", CS_DBLCLKS, &defWindowProc, 2, IDC_ARROW);   // menus
    registerBuiltinClass("#32771", 0, &defWindowProc, 0, IDC_ARROW);            // task switch window
    registerBuiltinClass("#32772", 0, &defWindowProc, 0, IDC_ARROW);            // icon titles
    desktop();
    sched::onTaskExit(destroyTaskWindows);

    m.fn(24, "REMOVEPROP", &RemoveProp16);
    m.fn(25, "GETPROP", &GetProp16);
    m.fn(26, "SETPROP", &SetProp16);
    m.fn(27, "ENUMPROPS", &EnumProps16);
    m.fn(28, "CLIENTTOSCREEN", &ClientToScreen16);
    m.fn(29, "SCREENTOCLIENT", &ScreenToClient16);
    m.fn(30, "WINDOWFROMPOINT", &WindowFromPoint16);
    m.fn(31, "ISICONIC", &IsIconic16);
    m.fn(32, "GETWINDOWRECT", &GetWindowRect16);
    m.fn(33, "GETCLIENTRECT", &GetClientRect16);
    m.fn(34, "ENABLEWINDOW", &EnableWindow16);
    m.fn(35, "ISWINDOWENABLED", &IsWindowEnabled16);
    m.fn(36, "GETWINDOWTEXT", &GetWindowText16);
    m.fn(37, "SETWINDOWTEXT", &SetWindowText16);
    m.fn(38, "GETWINDOWTEXTLENGTH", &GetWindowTextLength16);
    m.fn(41, "CREATEWINDOW", &CreateWindow16);
    m.fn(42, "SHOWWINDOW", &ShowWindow16);
    m.fn(43, "CLOSEWINDOW", &CloseWindow16);
    m.fn(44, "OPENICON", &OpenIcon16);
    m.fn(45, "BRINGWINDOWTOTOP", &BringWindowToTop16);
    m.fn(46, "GETPARENT", &GetParent16);
    m.fn(47, "ISWINDOW", &IsWindow16);
    m.fn(48, "ISCHILD", &IsChild16);
    m.fn(49, "ISWINDOWVISIBLE", &IsWindowVisible16);
    m.fn(50, "FINDWINDOW", &FindWindow16);
    m.fn(52, "ANYPOPUP", &AnyPopup16);
    m.fn(53, "DESTROYWINDOW", &DestroyWindow16);
    m.fn(54, "ENUMWINDOWS", &EnumWindows16);
    m.fn(55, "ENUMCHILDWINDOWS", &EnumChildWindows16);
    m.fn(56, "MOVEWINDOW", &MoveWindow16);
    m.fn(57, "REGISTERCLASS", &RegisterClass16);
    m.fn(58, "GETCLASSNAME", &GetClassName16);
    m.fn(102, "ADJUSTWINDOWRECT", &AdjustWindowRect16);
    m.fn(105, "FLASHWINDOW", &FlashWindow16);
    m.fn(129, "GETCLASSWORD", &GetClassWord16);
    m.fn(130, "SETCLASSWORD", &SetClassWord16);
    m.fn(131, "GETCLASSLONG", &GetClassLong16);
    m.fn(132, "SETCLASSLONG", &SetClassLong16);
    m.fn(133, "GETWINDOWWORD", &GetWindowWord16);
    m.fn(134, "SETWINDOWWORD", &SetWindowWord16);
    m.fn(135, "GETWINDOWLONG", &GetWindowLong16);
    m.fn(136, "SETWINDOWLONG", &SetWindowLong16);
    m.fn(170, "ARRANGEICONICWINDOWS", &ArrangeIconicWindows16);
    m.fn(172, "SWITCHTOTHISWINDOW", &SwitchToThisWindow16);
    m.fn(191, "CHILDWINDOWFROMPOINT", &ChildWindowFromPoint16);
    m.fn(224, "GETWINDOWTASK", &GetWindowTask16);
    m.fn(225, "ENUMTASKWINDOWS", &EnumTaskWindows16);
    m.fn(229, "GETTOPWINDOW", &GetTopWindow16);
    m.fn(230, "GETNEXTWINDOW", &GetWindow16);
    m.fn(232, "SETWINDOWPOS", &SetWindowPos16);
    m.fn(233, "SETPARENT", &SetParent16);
    m.fn(258, "MAPWINDOWPOINTS", &MapWindowPoints16);
    m.fn(259, "BEGINDEFERWINDOWPOS", &BeginDeferWindowPos16);
    m.fn(260, "DEFERWINDOWPOS", &DeferWindowPos16);
    m.fn(261, "ENDDEFERWINDOWPOS", &EndDeferWindowPos16);
    m.fn(262, "GETWINDOW", &GetWindow16);
    m.fn(265, "SHOWOWNEDPOPUPS", &ShowOwnedPopups16);
    m.fn(272, "ISZOOMED", &IsZoomed16);
    m.fn(278, "GETDESKTOPHWND", &GetDesktopWindow16);
    m.fn(286, "GETDESKTOPWINDOW", &GetDesktopWindow16);
    m.fn(370, "GETWINDOWPLACEMENT", &GetWindowPlacement16);
    m.fn(371, "SETWINDOWPLACEMENT", &SetWindowPlacement16);
    m.fn(403, "UNREGISTERCLASS", &UnregisterClass16);
    m.fn(404, "GETCLASSINFO", &GetClassInfo16);
    m.fn(452, "CREATEWINDOWEX", &CreateWindowEx16);
    m.fn(454, "ADJUSTWINDOWRECTEX", &AdjustWindowRectEx16);
    m.fn(460, "GETINTERNALWINDOWPOS", &GetInternalWindowPos16);
    m.fn(461, "SETINTERNALWINDOWPOS", &SetInternalWindowPos16);
    registerDefProcApi(m);
}

}  // namespace user
