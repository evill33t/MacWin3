// Painting: visible regions, window DCs, update regions, BeginPaint/EndPaint, scrolling, the drawn part of
// window frames and the hand-over of finished pixels to the platform.
#include <algorithm>

#include "user/msgq.h"
#include "user/wnd_private.h"

using namespace win16;

namespace user {
namespace {

// ---- window DCs in use ---------------------------------------------------------------------------
struct DcInfo {
    HWND16 hwnd = 0;
    VisOpts vis;
    bool persistent = false;      // CS_OWNDC / CS_CLASSDC: survives ReleaseDC with its attributes
    bool paint = false;           // between BeginPaint and EndPaint
    Task* holder = nullptr;       // the task whose Queue::holds counts this paint
    bool ignoreLock = false;      // DCX_LOCKWINDOWUPDATE
    Region paintRgn;              // client coordinates
    int extraMode = 0;            // 1 = intersect, 2 = exclude
    Region extra;                 // DCX_xxxRGN in screen coordinates
};
std::map<HDC16, DcInfo> g_dcs;

HWND16 g_locked = 0;              // LockWindowUpdate
std::shared_ptr<Surface> g_screen;

std::set<HWND16> g_dirty;         // top-level windows with pixels waiting for present()
constexpr auto kMaxHold = std::chrono::milliseconds(60);

constexpr u16 kErrorRgn = 0, kNullRgn = 1, kSimpleRgn = 2, kComplexRgn = 3;
u16 regionType(const Region& r) { return r.empty() ? kNullRgn : r.isRect() ? kSimpleRgn : kComplexRgn; }

bool lockedOut(const Wnd* w) {
    Wnd* l = g_locked ? wnd(g_locked) : nullptr;
    return l && isDescendant(w, l);
}

bool drawable(Wnd* w) {           // could anything of the client area be on screen
    return w && w != desktop() && isVisibleDeep(w) && !(w->style & WS_MINIMIZE) && !anyIconicAncestor(w);
}
bool needsPaint(Wnd* w) { return (!w->update.empty() || w->internalPaint) && drawable(w); }

bool pendingIn(Wnd* w, const Task* t) {
    if (!w->visible() || (w->style & WS_MINIMIZE)) return false;
    if (w->task == t && (!w->update.empty() || w->internalPaint)) return true;
    for (Wnd* c = w->firstChild; c; c = c->next) if (pendingIn(c, t)) return true;
    return false;
}

void presentNow(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return;
    WndPriv& pv = priv(w);
    Rect r = pv.dirty;
    pv.dirty = {};
    if (w->host && !r.empty()) platform().present(w->host, r);
}

// Shows what is complete: a window that still waits for WM_PAINT keeps its half-drawn state to itself for a
// moment, which removes the flicker between erasing and painting.
bool holding(Task* t) { return t && t->user && queueOf(t).holds > 0; }
void flushReady() {
    const auto now = sched::Clock::now();
    for (auto it = g_dirty.begin(); it != g_dirty.end();) {
        Wnd* w = wnd(*it);
        if (w && w->task != sched::cur() && holding(w->task)) { ++it; continue; }
        if (w && pendingIn(w, sched::cur()) && now - priv(w).dirtySince < kMaxHold) { ++it; continue; }
        HWND16 h = *it;
        it = g_dirty.erase(it);
        presentNow(h);
    }
}
// Holds belong to a task (see HoldPresent), so those of a program that has ended are gone with it.
Task* hold() {
    Task* t = sched::cur();
    if (t) queueOf(t).holds++;
    return t;
}
void unhold(Task* t) {
    if (!t) return;
    queueOf(t).holds--;
    if (!holding(t) && !g_dirty.empty()) flushReady();
}

void drawCaption(Wnd* w, HDC16 dc, const NcLayout& l, u16 pressed, bool inside);

// ---- the screen DC -------------------------------------------------------------------------------
// Copies what the user sees of a top-level window, title bar included, to a surface that shows `area` of the screen.
void copyWindowPicture(Wnd* w, const std::shared_ptr<Surface>& to, const Rect& area, const Region& clip, std::function<void(Rect)> onDirty) {
    const int scale = to->scale;
    if (!w->surface || w->surface->scale != scale) return;
    if (hasNativeCaption(w)) {
        HDC16 dc = gdi::createWindowDC(0);
        gdi::bindWindowDC(dc, to, -area.left, -area.top, area.right, area.bottom, clip, onDirty);
        NcLayout l = ncLayout(w, w->window);
        placeTitleButtons(w, l);
        drawCaption(w, dc, l, 0, false);
        gdi::deleteDC(dc);
    }
    const Region seen = clip.intersect(Region(w->surfaceRect.intersect(area)));
    for (Rect r : seen.rects()) {
        {
            Surface& s = *w->surface;
            std::scoped_lock lk(to->mu, s.mu);
            const int ox = (r.left - w->surfaceRect.left) * scale, oy = (r.top - w->surfaceRect.top) * scale;
            const int cols = std::min(r.w() * scale, s.pw() - ox), rows = std::min(r.h() * scale, s.ph() - oy);
            for (int y = 0; cols > 0 && y < rows; y++) {
                u32* out = &to->px[size_t((r.top - area.top) * scale + y) * size_t(to->pw()) + size_t((r.left - area.left) * scale)];
                const u32* from = &s.px[size_t(oy + y) * size_t(s.pw()) + size_t(ox)];
                if (!s.seeThrough) std::memcpy(out, from, size_t(cols) * 4);
                else for (int x = 0; x < cols; x++) if (from[x] >> 24) out[x] = from[x];
            }
        }
        r.offset(-area.left, -area.top);
        if (onDirty) onDirty(r);
    }
}

// GetDC(0) draws on a private picture of the screen: tracking rectangles do no harm there, and reading
// back shows the emulated windows. What a program has drawn on it stays until one of the windows changes.
u32 g_screenSeen = 0;             // drawSerial() of the windows in the picture
void composeScreen(bool current) {
    static std::vector<std::pair<HWND16, Rect>> shown;
    Wnd* d = desktop();
    const int scale = std::max(1, platform().scale());
    const int w = std::max(1, d->window.w()), h = std::max(1, d->window.h());
    if (!g_screen || g_screen->w != w || g_screen->h != h || g_screen->scale != scale) {
        g_screen = std::make_shared<Surface>(w, h, scale);
        shown.clear();
        g_screenSeen = 0;
    }
    if (!current) return;
    std::vector<Wnd*> tops;
    for (Wnd* t = d->firstChild; t; t = t->next)
        if (t->visible() && !(t->style & WS_MINIMIZE) && t->surface && t->surface->scale == scale) tops.push_back(t);
    std::vector<std::pair<HWND16, Rect>> now;
    for (Wnd* t : tops) now.push_back({t->h, t->window});
    if (g_screenSeen && g_screenSeen == drawSerial() && now == shown) return;
    g_screenSeen = drawSerial();
    shown = std::move(now);
    const Rect all{0, 0, w, h};
    HDC16 dc = gdi::createWindowDC(0);
    gdi::bindWindowDC(dc, g_screen, 0, 0, w, h, Region(all), nullptr);
    gdi::fillRectColor(dc, all, gdi::sysColor(COLOR_BACKGROUND));
    gdi::deleteDC(dc);
    for (auto it = tops.rbegin(); it != tops.rend(); ++it) copyWindowPicture(*it, g_screen, all, Region(all), nullptr);
}

// A DC on a window that has no pixels yet (never shown) still needs a surface of the right scale, so that
// compatible bitmaps made from it match.
std::shared_ptr<Surface> nullSurface() {
    static std::shared_ptr<Surface> s;
    const int scale = std::max(1, platform().scale());
    if (!s || s->scale != scale) s = std::make_shared<Surface>(1, 1, scale);
    return s;
}

void bind(HDC16 dc, DcInfo& i) {
    Wnd* w = wnd(i.hwnd);
    if (!w) { gdi::unbindWindowDC(dc); return; }
    if (w == desktop()) {
        composeScreen(false);
        Rect r{0, 0, g_screen->w, g_screen->h};
        gdi::bindWindowDC(dc, g_screen, 0, 0, r.w(), r.h(), Region(r), nullptr);
        return;
    }
    Wnd* t = topLevel(w);
    const Rect base = i.vis.window ? w->window : w->client;
    if (!t->surface) {
        gdi::bindWindowDC(dc, nullSurface(), 0, 0, base.w(), base.h(), Region(), nullptr);
        return;
    }
    Region vis;
    if (i.ignoreLock || !lockedOut(w)) {
        vis = visibleRegion(w, i.vis);
        if (i.paint) {
            Region p = i.paintRgn;
            p.offset(w->client.left, w->client.top);
            vis = vis.intersect(p);
        }
        if (i.extraMode == 1) vis = vis.intersect(i.extra);
        if (i.extraMode == 2) vis = vis.subtract(i.extra);
    }
    vis.offset(-base.left, -base.top);
    gdi::bindWindowDC(dc, t->surface, base.left - t->surfaceRect.left, base.top - t->surfaceRect.top, base.w(), base.h(), vis,
                      [h = t->h](Rect r) { hostDirty(h, r); });
}

void freeDc(HDC16 dc) {
    auto it = g_dcs.find(dc);
    if (it == g_dcs.end()) return;
    Task* holder = it->second.holder;
    g_dcs.erase(it);
    gdi::unbindWindowDC(dc);
    gdi::deleteDC(dc);
    unhold(holder);
}

VisOpts clientOpts(const Wnd* w) {
    VisOpts o;
    o.clipChildren = w->style & WS_CLIPCHILDREN;
    o.clipSiblings = w->style & WS_CLIPSIBLINGS;
    // CS_PARENTDC lets a child draw over its parent, unless the parent protects its children's area.
    o.parentClip = w->cls && (w->cls->style & CS_PARENTDC) && !isTop(w) && w->parent && !(w->parent->style & WS_CLIPCHILDREN);
    return o;
}

// The DC GetDC and BeginPaint hand out: the window's own, the class's, or a fresh one.
HDC16 acquire(Wnd* w, DcInfo i) {
    HDC16* keep = nullptr;
    if (!i.vis.window && w->cls) {
        if (w->cls->style & CS_OWNDC) keep = &w->ownDC;
        else if (w->cls->style & CS_CLASSDC) keep = &w->cls->classDC;
    }
    i.hwnd = w->h;
    if (keep) {
        i.persistent = true;
        if (!*keep) *keep = gdi::createWindowDC(w->h);
        HDC16 dc = *keep;
        if (!dc) return 0;
        DcInfo& slot = g_dcs[dc];
        Task* before = slot.holder;        // an earlier BeginPaint never reached its EndPaint
        slot = std::move(i);
        bind(dc, slot);
        unhold(before);
        return dc;
    }
    HDC16 dc = gdi::createWindowDC(w->h);
    if (!dc) return 0;
    DcInfo& slot = g_dcs[dc];
    slot = std::move(i);
    bind(dc, slot);
    return dc;
}

bool logicalDC(const Wnd* w) { return w->cls && (w->cls->style & (CS_OWNDC | CS_CLASSDC)); }

// Programs with a private DC and a mapping mode get rectangles in logical units.
Rect toLogical(const Wnd* w, HDC16 dc, const Rect& r) {
    if (!logicalDC(w) || !dc || r.empty()) return r;
    api::Scratch s(8);
    mem::wrRect(s, r);
    callGdiApi("DPTOLP", api::Args().w(dc).p(s).w(2));
    Rect l = mem::rdRect(s);
    if (l.left > l.right) std::swap(l.left, l.right);
    return l;
}
Rect fromLogical(const Wnd* w, const Rect& r) {
    if (!logicalDC(w)) return r;
    HDC16 dc = w->cls->style & CS_OWNDC ? w->ownDC : w->cls->classDC;
    if (!dc) return r;
    api::Scratch s(8);
    mem::wrRect(s, r);
    callGdiApi("LPTODP", api::Args().w(dc).p(s).w(2));
    Rect d = mem::rdRect(s);
    if (d.left > d.right) std::swap(d.left, d.right);
    if (d.top > d.bottom) std::swap(d.top, d.bottom);
    return d;
}

// Drawing over children that are not clipped spoils them; they have to follow.
void spoilChildren(Wnd* w, const Region& r) {
    if ((w->style & WS_CLIPCHILDREN) || r.empty()) return;
    for (HWND16 h : childList(w)) {
        Wnd* c = wnd(h);
        if (!c || !c->visible()) continue;
        Rect cr = c->window.offset(-w->client.left, -w->client.top);
        if (!r.intersects(cr)) continue;
        Region cl = r;
        cl.offset(w->client.left - c->client.left, w->client.top - c->client.top);
        c->ncPending = true;
        invalidateRegion(c, cl, true);
    }
}

void endPaint(HWND16 h, HDC16 dc);
HDC16 beginPaint(HWND16 h, Rect& rc, bool& erase) {
    rc = {};
    erase = false;
    Wnd* w = wnd(h);
    if (!w) return 0;
    priv(w).paintBegun = true;
    // Undone here when the paint does not come about. The program's code runs in between: the window may be gone
    // afterwards, or that code ends the program or leaves with Throw.
    struct Begin {
        HWND16 h;
        Task* holder = hold();                // until the DC has it
        HDC16 dc = 0;
        bool begun = false;
        explicit Begin(HWND16 h_) : h(h_) { caretSuspend(h); }
        ~Begin() {
            if (begun) return;
            if (dc) endPaint(h, dc);
            else { unhold(holder); caretResume(h); }
        }
    } begin(h);
    if (w->ncPending) {
        w->ncPending = false;
        sendMsg(h, WM_NCPAINT, 1, 0);
        if (!(w = wnd(h))) return 0;
    }
    DcInfo i;
    i.vis = clientOpts(w);
    i.paint = true;
    i.holder = begin.holder;
    i.paintRgn = std::move(w->update);
    w->update = {};
    w->internalPaint = false;
    const bool er = w->erasePending;
    w->erasePending = false;
    const Region upd = i.paintRgn;
    HDC16 dc = acquire(w, std::move(i));
    if (!dc) return 0;
    begin.dc = dc;
    spoilChildren(w, upd);
    w->inPaint = true;
    if (er && !upd.empty()) {
        erase = !sendMsg(h, WM_ERASEBKGND, dc, 0);
        if (!(w = wnd(h))) return 0;          // dropDCs has released the DC already
    }
    rc = toLogical(w, dc, gdi::dcClip(dc).bounds());
    begin.begun = true;
    return dc;
}

void endPaint(HWND16 h, HDC16 dc) {
    if (Wnd* w = wnd(h)) w->inPaint = false;
    auto it = g_dcs.find(dc);
    if (it != g_dcs.end() && it->second.paint) {
        if (it->second.persistent) {
            DcInfo& i = it->second;
            i.paint = false;
            i.paintRgn = {};
            Task* holder = std::exchange(i.holder, nullptr);
            bind(dc, i);
            unhold(holder);
        } else freeDc(dc);
    }
    caretResume(h);
}

// ---- update regions ------------------------------------------------------------------------------
void markAll(Wnd* w) {
    if (!w->visible()) return;
    w->ncPending = true;
    if (w->style & WS_MINIMIZE) return;
    w->update = Region(Rect{0, 0, w->client.w(), w->client.h()});
    w->erasePending = true;
    if (w->task != sched::cur()) sched::wake(w->task);
    for (Wnd* c = w->firstChild; c; c = c->next) markAll(c);
}

void collectErase(Wnd* w, std::vector<HWND16>& v) {
    if (!w->visible()) return;
    if (w->task == sched::cur() && (w->ncPending || (w->erasePending && !w->update.empty()))) v.push_back(w->h);
    if (w->style & WS_MINIMIZE) return;
    for (Wnd* c = w->firstChild; c; c = c->next) collectErase(c, v);
}

Wnd* findPaint(Wnd* w, const Task* t, Wnd** transparent) {
    if (!w->visible() || (w->style & WS_MINIMIZE)) return nullptr;
    if (w->task == t && (!w->update.empty() || w->internalPaint)) {
        if (!(w->exStyle & WS_EX_TRANSPARENT)) return w;
        if (!*transparent) *transparent = w;   // after everything it lies over
    }
    for (Wnd* c = w->firstChild; c; c = c->next) if (Wnd* r = findPaint(c, t, transparent)) return r;
    return nullptr;
}
Wnd* findPaint(Wnd* root, const Task* t) {
    Wnd* tr = nullptr;
    Wnd* r = findPaint(root, t, &tr);
    return r ? r : tr;
}

void sendPaint(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return;
    priv(w).paintBegun = false;
    sendMsg(h, WM_PAINT, 0, 0);
    paintDispatched(h);
}

// UpdateWindow: 0 = children unless clipped, 1 = all children, -1 = none.
void updateTree(HWND16 h, int children) {
    Wnd* w = wnd(h);
    if (!w || !drawable(w)) return;
    if (w->ncPending && w->update.empty()) {
        w->ncPending = false;
        sendMsg(h, WM_NCPAINT, 1, 0);
        if (!(w = wnd(h))) return;
    }
    if (needsPaint(w)) sendPaint(h);
    w = wnd(h);
    if (!w || children < 0 || (children == 0 && (w->style & WS_CLIPCHILDREN))) return;
    for (HWND16 c : childList(w)) updateTree(c, children);
}

void validateRegion(Wnd* w, const Region* r) {
    if (r) w->update = w->update.subtract(*r);
    else w->update = {};
    if (w->update.empty()) w->erasePending = false;
}

// ---- drawn frames --------------------------------------------------------------------------------
u32 mixColor(u32 a, u32 b, int percentB) {
    u32 r = 0;
    for (int s = 0; s < 24; s += 8) r |= u32((int((a >> s) & 255) * (100 - percentB) + int((b >> s) & 255) * percentB) / 100) << s;
    return r;
}
u32 borderColor() { return mixColor(gdi::sysColor(COLOR_BTNFACE), gdi::sysColor(COLOR_BTNTEXT), 22); }

HGDIOBJ16 captionFont() {
    static HGDIOBJ16 f = 0;
    if (!f) {
        f = gdi::createFontIndirect(-13, 700, false, "MS Sans Serif");
        gdi::setObjectOwner(f, 0);
    }
    return f;
}

void drawBorder(HDC16 dc, const Rect& r, u32 color) {
    gdi::fillRectColor(dc, {r.left, r.top, r.right, r.top + 1}, color);
    gdi::fillRectColor(dc, {r.left, r.bottom - 1, r.right, r.bottom}, color);
    gdi::fillRectColor(dc, {r.left, r.top + 1, r.left + 1, r.bottom - 1}, color);
    gdi::fillRectColor(dc, {r.right - 1, r.top + 1, r.right, r.bottom - 1}, color);
}

bool frameActive(Wnd* w) {
    Wnd* t = topLevel(w);
    return t && t->h == activeWindow() && (w == t || priv(w).ncActive || !w->isChild());
}

constexpr int kCornerPatch = 10;

void drawCaption(Wnd* w, HDC16 dc, const NcLayout& l, u16 pressed, bool inside) {
    const bool act = frameActive(w);
    gdi::PartState bar;
    bar.windowActive = act;
    // The bar has round top corners and brings its own outline; what shows outside belongs to the parent.
    const Rect full{l.caption.left - l.border, l.caption.top - l.border, l.caption.right + l.border, l.caption.bottom};
    const int r = std::min(kCornerPatch, full.w() / 2);
    const HGDIOBJ16 back = w->parent ? classBrush(w->parent) : HGDIOBJ16(0);
    if (!isTop(w)) for (const Rect& c : {Rect{full.left, full.top, full.left + r, full.top + r}, Rect{full.right - r, full.top, full.right, full.top + r}}) {
        if (back) gdi::fillRect(dc, c, back);
        else gdi::fillRectColor(dc, c, gdi::sysColor(COLOR_APPWORKSPACE));
    }
    gdi::drawPart(dc, gdi::Part::MdiTitlebar, bar, full);
    auto button = [&](gdi::Part p, const Rect& r, bool enabled, u16 hit) {
        if (r.empty()) return;
        gdi::PartState s;
        s.windowActive = act || pressed;
        s.disabled = !enabled;
        s.pressed = pressed == hit && inside;
        s.hot = pressed != 0;
        gdi::drawPart(dc, p, s, r);
    };
    button(gdi::Part::TitleClose, l.closeBox, !(w->cls && (w->cls->style & CS_NOCLOSE)), HTSYSMENU);
    button(gdi::Part::TitleMinimize, l.minBox, w->style & WS_MINIMIZEBOX, HTMINBUTTON);
    button(gdi::Part::TitleZoom, l.zoomBox, w->style & WS_MAXIMIZEBOX, HTMAXBUTTON);

    HGDIOBJ16 oldFont = gdi::selectObject(dc, captionFont());
    int tw = 0, th = 0;
    gdi::textExtent(dc, w->text, tw, th);
    const int leftUsed = std::max({l.closeBox.right, l.minBox.right, l.zoomBox.right, l.caption.left}) + 8;
    Rect t = l.caption;
    const int centred = (l.caption.left + l.caption.right - tw) / 2;
    if (centred >= leftUsed) { t.left = centred; t.right = centred + tw + 1; }
    else { t.left = leftUsed; t.right -= 8; }
    if (!t.empty()) {
        std::string s = w->text;
        if (tw > t.w()) {   // shorten with an ellipsis, like a native title
            int ew = 0;
            while (!s.empty()) {
                s.pop_back();
                gdi::textExtent(dc, s + "\x85", ew, th);
                if (ew <= t.w()) break;
            }
            s += '\x85';
        }
        const int mode = gdi::setBkMode(dc, 1);
        const u32 old = gdi::setTextColor(dc, act ? gdi::sysColor(COLOR_BTNTEXT) : mixColor(gdi::sysColor(COLOR_BTNFACE), gdi::sysColor(COLOR_BTNTEXT), 45));
        gdi::textOut(dc, t.left, l.caption.top + (l.caption.h() - th) / 2, s, &t);
        gdi::setTextColor(dc, old);
        gdi::setBkMode(dc, mode);
    }
    gdi::selectObject(dc, oldFont);
}

}  // namespace

// ==== visible regions =============================================================================
Region visibleRegion(Wnd* w, const VisOpts& o) {
    if (!w || w == desktop() || !isVisibleDeep(w) || anyIconicAncestor(w)) return {};
    Wnd* t = topLevel(w);
    if ((w->style & WS_MINIMIZE) && (w == t || !o.window)) return {};
    Rect r = o.window ? w->window : w->client;
    if (o.parentClip && w != t) r = w->parent->client;
    for (Wnd* p = w; p != t; p = p->parent) r = r.intersect(p->parent->client);
    r = r.intersect(t->surfaceRect);
    if (r.empty()) return {};
    std::vector<Rect> cut;
    for (Wnd* n = w; n != t; n = n->parent) {
        if (!(n == w ? o.clipSiblings : bool(n->style & WS_CLIPSIBLINGS))) continue;
        for (Wnd* s = n->parent->firstChild; s && s != n; s = s->next)
            if (s->visible() && !(s->exStyle & WS_EX_TRANSPARENT)) {
                Rect x = s->window.intersect(r);
                if (!x.empty()) cut.push_back(x);
            }
    }
    if (o.clipChildren)
        for (Wnd* c = w->firstChild; c; c = c->next)
            if (c->visible() && !(c->exStyle & WS_EX_TRANSPARENT)) {
                Rect x = c->window.intersect(w->client).intersect(r);
                if (!x.empty()) cut.push_back(x);
            }
    Region vis(r);
    return cut.empty() ? vis : vis.subtract(Region::fromRects(std::move(cut)));
}

// ==== DCs =========================================================================================
void refreshDCs(Wnd* top) {
    if (!top) return;
    for (auto& [dc, i] : g_dcs) {
        Wnd* w = wnd(i.hwnd);
        if (w && w != desktop() && topLevel(w) == top) bind(dc, i);
    }
}

void dropDCs(HWND16 h) {
    std::vector<HDC16> v;
    for (auto& [dc, i] : g_dcs) if (i.hwnd == h) v.push_back(dc);
    Wnd* w = wnd(h);
    for (HDC16 dc : v) {
        if (w && w->cls && w->cls->classDC == dc) {   // shared with the other windows of the class
            DcInfo& i = g_dcs[dc];
            unhold(std::exchange(i.holder, nullptr));
            i.paint = false;
            i.hwnd = 0;
            gdi::unbindWindowDC(dc);
        } else freeDc(dc);
    }
    if (w) w->ownDC = 0;
    g_dirty.erase(h);
    if (g_locked == h) g_locked = 0;
}

HDC16 getDC(HWND16 h) {
    Wnd* w = h ? wnd(h) : desktop();
    if (!w) return 0;
    DcInfo i;
    if (w != desktop()) i.vis = clientOpts(w);
    // A private DC keeps the clipping BeginPaint gave it until EndPaint.
    if (w->cls && (w->cls->style & CS_OWNDC) && w->ownDC) {
        auto it = g_dcs.find(w->ownDC);
        if (it != g_dcs.end() && it->second.paint) return w->ownDC;
    }
    return acquire(w, std::move(i));
}
HDC16 getWindowDC(HWND16 h) {
    Wnd* w = h ? wnd(h) : desktop();
    if (!w) return 0;
    DcInfo i;
    i.vis.window = true;
    i.vis.clipSiblings = w->style & WS_CLIPSIBLINGS;
    return acquire(w, std::move(i));
}
int releaseDC(HWND16, HDC16 dc) {
    auto it = g_dcs.find(dc);
    if (it == g_dcs.end()) return 0;
    if (it->second.persistent || it->second.paint) return 1;   // EndPaint frees the paint DC
    freeDc(dc);
    return 1;
}

static u16 GetDCEx16(HWND16 h, u16 hrgn, u32 flags) {
    Wnd* w = h ? wnd(h) : desktop();
    if (!w) return 0;
    if (w == desktop()) return getDC(0);
    DcInfo i;
    if (flags & DCX_USESTYLE) {
        i.vis = clientOpts(w);
        i.vis.window = flags & DCX_WINDOW;
        if (i.vis.window) i.vis.clipChildren = i.vis.parentClip = false;
    } else {
        i.vis.window = flags & DCX_WINDOW;
        i.vis.clipChildren = flags & DCX_CLIPCHILDREN;
        i.vis.clipSiblings = flags & (DCX_CLIPSIBLINGS | DCX_WINDOW);
        i.vis.parentClip = (flags & DCX_PARENTCLIP) && !isTop(w);
    }
    if (flags & DCX_NOCLIPCHILDREN) i.vis.clipChildren = false;
    i.ignoreLock = flags & DCX_LOCKWINDOWUPDATE;
    if (flags & (DCX_INTERSECTRGN | DCX_EXCLUDERGN)) {
        i.extraMode = flags & DCX_INTERSECTRGN ? 1 : 2;
        if (hrgn > 1) gdi::getRegion(hrgn, i.extra);
        else if (i.extraMode == 1) i.extra = Region(w->window);   // 0 and 1 mean "everything"
    } else if (flags & (DCX_INTERSECTUPDATE | DCX_EXCLUDEUPDATE)) {
        i.extraMode = flags & DCX_INTERSECTUPDATE ? 1 : 2;
        i.extra = w->update;
        i.extra.offset(w->client.left, w->client.top);
    }
    const bool useKeep = !(flags & DCX_CACHE) && !i.vis.window && w->cls && (w->cls->style & (CS_OWNDC | CS_CLASSDC));
    HDC16 dc = 0;
    if (useKeep) dc = acquire(w, std::move(i));
    else {
        dc = gdi::createWindowDC(w->h);
        if (!dc) return 0;
        i.hwnd = w->h;
        DcInfo& slot = g_dcs[dc];
        slot = std::move(i);
        bind(dc, slot);
    }
    if ((flags & (DCX_INTERSECTRGN | DCX_EXCLUDERGN)) && hrgn > 1 && !(flags & DCX_NODELETERGN)) gdi::deleteObject(hrgn);
    if ((flags & DCX_VALIDATE) && (w = wnd(h))) validateRegion(w, nullptr);
    return dc;
}

// ==== presenting ==================================================================================
HoldPresent::HoldPresent() { hold(); }
HoldPresent::~HoldPresent() { unhold(sched::cur()); }

static u32 g_drawSerial = 0;
u32 drawSerial() { return g_drawSerial; }
static std::shared_ptr<Surface> screenPicture(bool current) {
    composeScreen(current);
    return g_screen;
}
// A program drew on the screen itself (the Tutorial asks that way whether to leave it): the windows there show it.
static void screenDrawn(Rect r) {
    const bool current = g_screenSeen == g_drawSerial;
    std::vector<HWND16> tops;
    for (Wnd* t = desktop()->firstChild; t; t = t->next)
        if (t->visible() && !(t->style & WS_MINIMIZE) && t->surface && t->surface->scale == g_screen->scale) tops.push_back(t->h);
    Region left(r);
    for (HWND16 h : tops) {
        Wnd* t = wnd(h);
        if (!t) continue;
        const Region part = left.intersect(Region(t->surfaceRect));
        left = left.subtract(Region(t->window));
        if (part.empty()) continue;
        {
            Surface &s = *t->surface, &from = *g_screen;
            std::scoped_lock lk(s.mu, from.mu);
            for (Rect p : part.rects()) {
                p = p.intersect({0, 0, from.w, from.h});
                const int x = (p.left - t->surfaceRect.left) * s.scale, y = (p.top - t->surfaceRect.top) * s.scale;
                for (int i = 0; !p.empty() && i < p.h() * s.scale; i++) {
                    const u32* in = &from.px[size_t(p.top * s.scale + i) * size_t(from.pw()) + size_t(p.left * s.scale)];
                    u32* out = &s.px[size_t(y + i) * size_t(s.pw()) + size_t(x)];
                    for (int k = 0; k < p.w() * s.scale; k++) if (!s.seeThrough || out[k] >> 24) out[k] = in[k];
                }
            }
        }
        hostDirty(h, part.bounds().offset(-t->surfaceRect.left, -t->surfaceRect.top));
    }
    if (current) g_screenSeen = g_drawSerial;              // the picture already has what the windows got
}

void hostDirty(HWND16 top, Rect r) {
    Wnd* w = wnd(top);
    if (!w || r.empty()) return;
    g_drawSerial++;
    WndPriv& pv = priv(w);
    if (pv.dirty.empty()) pv.dirtySince = sched::Clock::now();
    pv.dirty = pv.dirty.unite(r);
    // The task of the window counts as well: others may draw into a window that is being painted.
    if (holding(sched::cur()) || holding(w->task)) g_dirty.insert(top);
    else { g_dirty.erase(top); presentNow(top); }
}
void flushPresents() {
    if (g_dirty.empty()) return;
    std::set<HWND16> v;
    v.swap(g_dirty);
    for (HWND16 h : v) presentNow(h);
}

// ==== BeginPaint and friends ======================================================================
PaintScope::PaintScope(HWND16 h) : h_(h) { dc = beginPaint(h, rcPaint, erase); }
PaintScope::~PaintScope() { if (dc) endPaint(h_, dc); }

static u16 BeginPaint16(HWND16 h, FarPtr ps) {
    mem::ptr(ps, kSizeofPaintStruct);
    Rect rc;
    bool erase;
    HDC16 dc = beginPaint(h, rc, erase);
    std::memset(mem::ptr(ps, kSizeofPaintStruct), 0, kSizeofPaintStruct);
    mem::wr16(ps, dc);
    mem::wr16(ps + 2, erase);
    mem::wrRect(ps + 4, rc);
    return dc;
}
static void EndPaint16(HWND16 h, FarPtr ps) { if (HDC16 dc = mem::rd16(ps)) endPaint(h, dc); }
static u16 GetDC16(HWND16 h) { return getDC(h); }
static u16 GetWindowDC16(HWND16 h) { return getWindowDC(h); }
static s16 ReleaseDC16(HWND16 h, HDC16 dc) { return s16(releaseDC(h, dc)); }

void paintDispatched(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return;
    WndPriv& pv = priv(w);
    if (pv.paintBegun) return;
    // The program looked at WM_PAINT without BeginPaint; Windows then considers the window painted.
    pv.paintBegun = true;
    w->internalPaint = false;
    validateRegion(w, nullptr);
}

void paintAbandoned(HWND16 h) {
    std::vector<HDC16> v;
    for (auto& [dc, i] : g_dcs) if (i.hwnd == h && i.paint && i.holder == sched::cur()) v.push_back(dc);
    for (HDC16 dc : v) endPaint(h, dc);
}

Wnd* nextPaintWindow(Task* t) {
    for (HWND16 h : childList(desktop())) {
        Wnd* top = wnd(h);
        if (!top || !top->visible()) continue;
        Wnd* w = findPaint(top, t);
        if (!w) {
            // Frames without client damage need no WM_PAINT.
            std::vector<HWND16> v;
            if (t == sched::cur()) collectErase(top, v);
            if (!v.empty()) { syncErase(top); if (!(top = wnd(h))) continue; w = findPaint(top, t); }
        }
        if (w) {
            priv(w).paintBegun = false;
            return w;
        }
    }
    flushPresents();
    return nullptr;
}

void updateWindow(HWND16 h) { updateTree(h, 0); }

void paintPending(Wnd* top) {
    if (!top) return;
    const HWND16 h = top->h;
    for (int guard = 0; guard < 2000; guard++) {
        if (!(top = wnd(h))) return;
        Wnd* w = drawable(top) ? findPaint(top, sched::cur()) : nullptr;
        if (!w) break;
        sendPaint(w->h);
    }
    flushPresents();
}

void syncErase(Wnd* root) {
    if (!root) return;
    if (root == desktop()) { for (HWND16 h : childList(root)) if (Wnd* t = wnd(h)) syncErase(t); return; }
    if (!isVisibleDeep(root) || anyIconicAncestor(root)) return;
    std::vector<HWND16> v;
    collectErase(root, v);
    if (v.empty()) return;
    HoldPresent hold;
    for (HWND16 h : v) {
        Wnd* w = wnd(h);
        if (!w || !isVisibleDeep(w)) continue;
        if (w->ncPending) {
            w->ncPending = false;
            sendMsg(h, WM_NCPAINT, 1, 0);
            if (!(w = wnd(h))) continue;
        }
        if (!w->erasePending || w->update.empty() || (w->style & WS_MINIMIZE)) continue;
        DcInfo i;
        i.vis = clientOpts(w);
        i.paint = true;
        i.paintRgn = w->update;
        if (w->ownDC && g_dcs.count(w->ownDC) && g_dcs[w->ownDC].paint) continue;   // inside BeginPaint already
        w->erasePending = false;
        const Region upd = w->update;
        HDC16 dc = acquire(w, std::move(i));
        if (!dc) continue;
        bool erased = sendMsg(h, WM_ERASEBKGND, dc, 0) & 0xFFFF;
        auto it = g_dcs.find(dc);
        if (it != g_dcs.end()) {
            if (it->second.persistent) { it->second.paint = false; it->second.paintRgn = {}; bind(dc, it->second); }
            else freeDc(dc);
        }
        if (!(w = wnd(h))) continue;
        if (!erased) w->erasePending = true;   // BeginPaint asks again and reports it in fErase
        else spoilChildren(w, upd);
    }
}

HGDIOBJ16 classBrush(const Wnd* w) {
    u16 b = w && w->cls ? w->cls->hbrBackground : 0;
    return b >= 1 && b <= COLOR_ENDCOLORS + 1 ? gdi::sysColorBrush(b - 1) : b;
}

// Runs f with device units on a DC that may carry a mapping mode of the program.
template <class F> static void inDeviceUnits(HDC16 dc, bool careful, F f) {
    if (!careful) { f(); return; }
    callGdiApi("SAVEDC", api::Args().w(dc));
    callGdiApi("SETMAPMODE", api::Args().w(dc).w(1));
    callGdiApi("SETWINDOWORG", api::Args().w(dc).w(0).w(0));
    callGdiApi("SETVIEWPORTORG", api::Args().w(dc).w(0).w(0));
    f();
    callGdiApi("RESTOREDC", api::Args().w(dc).w(0xFFFF));
}

void eraseBackground(Wnd* w, HDC16 dc) {
    HGDIOBJ16 b = classBrush(w);
    if (!b || !dc) return;
    Rect r{0, 0, w->client.w(), w->client.h()};
    // DCs from this file with default attributes need no protection.
    auto it = g_dcs.find(dc);
    inDeviceUnits(dc, it == g_dcs.end() || it->second.persistent, [&] { gdi::fillRect(dc, r, b); });
}

// ==== invalidation ================================================================================
void invalidateAll(Wnd* w) {
    if (!w) return;
    if (w == desktop()) { for (Wnd* t = w->firstChild; t; t = t->next) markAll(t); return; }
    if (isVisibleDeep(w) && !anyIconicAncestor(w)) markAll(w);
}
void invalidateFrame(Wnd* w) {
    if (!w || !isVisibleDeep(w)) return;
    w->ncPending = true;
    if (w->task != sched::cur()) sched::wake(w->task);
}

void invalidateRegion(Wnd* w, const Region& r, bool erase, bool children) {
    if (!w || r.empty()) return;
    if (w == desktop()) { invalidateAll(w); return; }
    if (!drawable(w)) return;
    Region c = r.intersect(Region(Rect{0, 0, w->client.w(), w->client.h()}));
    if (!c.empty()) {
        Region vis = visibleRegion(w, {.clipSiblings = bool(w->style & WS_CLIPSIBLINGS)});
        vis.offset(-w->client.left, -w->client.top);
        c = c.intersect(vis);
    }
    if (!c.empty()) {
        w->update = w->update.unite(c);
        if (erase) w->erasePending = true;
        if (w->task != sched::cur()) sched::wake(w->task);
    }
    if (!children) return;
    for (Wnd* k = w->firstChild; k; k = k->next) {
        if (!k->visible()) continue;
        Rect kr = k->window.offset(-w->client.left, -w->client.top);
        if (!r.intersects(kr)) continue;
        Region kc = r;
        kc.offset(w->client.left - k->client.left, w->client.top - k->client.top);
        const Rect cli{0, 0, k->client.w(), k->client.h()};
        // The frame needs work only when the damage reaches outside the client area.
        Region outside = kc.intersect(Region(k->window.offset(-k->client.left, -k->client.top))).subtract(Region(cli));
        if (!outside.empty()) { k->ncPending = true; if (k->task != sched::cur()) sched::wake(k->task); }
        invalidateRegion(k, kc, erase, true);
    }
}

void invalidate(HWND16 h, const Rect* rc, bool erase) {
    Wnd* w = h ? wnd(h) : desktop();
    if (!w) return;
    if (w == desktop()) { invalidateAll(w); return; }
    Rect r = rc ? *rc : Rect{0, 0, w->client.w(), w->client.h()};
    invalidateRegion(w, Region(r), erase, !(w->style & WS_CLIPCHILDREN));
}
// The image of a window stays on the screen after it was hidden, until something is painted there. A program that
// declares the place valid at once wants to keep it: the Tutorial replaces windows with pictures of them that way.
static HWND16 g_justHidden = 0;
static u32 g_hiddenAt = 0;                                 // drawSerial(): after any drawing the place belongs to that
void justHidden(HWND16 h) { g_justHidden = h; g_hiddenAt = g_drawSerial; }
static void keepHiddenPicture(Wnd* w, const Region* valid) {
    Wnd *gone = wnd(g_justHidden), *t = topLevel(w);
    if (!gone || g_hiddenAt != g_drawSerial || gone->visible() || gone == t || gone->task != w->task || !t->surface || !drawable(w)) return;
    g_justHidden = 0;
    Region keep = visibleRegion(w, {.clipChildren = true}).intersect(Region(gone->window));
    if (valid) {
        Region v = *valid;
        v.offset(w->client.left, w->client.top);
        keep = keep.intersect(v);
    }
    if (!keep.empty()) copyWindowPicture(gone, t->surface, t->surfaceRect, keep, [h = t->h](Rect r) { hostDirty(h, r); });
}
void validate(HWND16 h, const Rect* rc) {
    Wnd* w = wnd(h);
    if (!w) return;
    if (rc) { Region r(*rc); validateRegion(w, &r); }
    else { validateRegion(w, nullptr); w->internalPaint = false; }
}

static std::optional<Rect> rectArg(Wnd* w, FarPtr p) {
    if (!p) return {};
    Rect r = mem::rdRect(p);
    return w ? fromLogical(w, r) : r;
}
static void InvalidateRect16(HWND16 h, FarPtr rc, u16 erase) {
    auto r = rectArg(wnd(h), rc);
    invalidate(h, r ? &*r : nullptr, erase);
}
static void InvalidateRgn16(HWND16 h, u16 hrgn, u16 erase) {
    Wnd* w = wnd(h);
    Region r;
    if (!hrgn) invalidate(h, nullptr, erase);
    else if (w && gdi::getRegion(hrgn, r)) invalidateRegion(w, r, erase, !(w->style & WS_CLIPCHILDREN));
}
static void ValidateRect16(HWND16 h, FarPtr rc) {
    if (!h) { forEachTopLevel([](Wnd* w) { if (w->task == sched::cur()) validate(w->h, nullptr); }); return; }
    auto r = rectArg(wnd(h), rc);
    if (Wnd* w = wnd(h)) { Region v(r ? *r : Rect{}); keepHiddenPicture(w, r ? &v : nullptr); }
    validate(h, r ? &*r : nullptr);
}
static void ValidateRgn16(HWND16 h, u16 hrgn) {
    Wnd* w = wnd(h);
    Region r;
    if (!w || (hrgn && !gdi::getRegion(hrgn, r))) return;
    keepHiddenPicture(w, hrgn ? &r : nullptr);
    if (!hrgn) validate(h, nullptr);
    else validateRegion(w, &r);
}
static void UpdateWindow16(HWND16 h) { updateWindow(h); }

// Update region as programs see it: clipped to what is visible.
static Region currentUpdate(Wnd* w, bool erase) {
    const HWND16 h = w->h;
    if (erase && !w->update.empty() && (w->erasePending || w->ncPending)) {
        syncErase(w);
        if (!(w = wnd(h))) return {};
    }
    return drawable(w) ? w->update : Region();
}
static u16 GetUpdateRect16(HWND16 h, FarPtr out, u16 erase) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    Region r = currentUpdate(w, erase);
    if (!(w = wnd(h))) return 0;
    if (out) mem::wrRect(out, toLogical(w, w->ownDC, r.bounds()));
    return !r.empty();
}
static s16 GetUpdateRgn16(HWND16 h, u16 hrgn, u16 erase) {
    Wnd* w = wnd(h);
    if (!w) return kErrorRgn;
    Region r = currentUpdate(w, erase);
    return gdi::setRegion(hrgn, r) ? s16(regionType(r)) : s16(kErrorRgn);
}
static s16 ExcludeUpdateRgn16(HDC16 dc, HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return kErrorRgn;
    s16 t = s16(regionType(gdi::dcClip(dc)));
    for (const Rect& r : std::vector<Rect>(w->update.rects()))
        t = s16(callGdiApi("EXCLUDECLIPRECT", api::Args().w(dc).w(u16(r.left)).w(u16(r.top)).w(u16(r.right)).w(u16(r.bottom))));
    return t;
}

static void redrawTree(Wnd* w, const Region& rg /* client */, u16 flags) {
    const bool kids = (flags & RDW_ALLCHILDREN) || (!(flags & RDW_NOCHILDREN) && !(w->style & WS_CLIPCHILDREN));
    if (flags & RDW_INVALIDATE) {
        invalidateRegion(w, rg, flags & RDW_ERASE, false);
        if ((flags & RDW_FRAME) && drawable(w)) {
            Rect cli{0, 0, w->client.w(), w->client.h()};
            Region frame = Region(w->window.offset(-w->client.left, -w->client.top)).subtract(Region(cli));
            if (!frame.intersect(rg).empty()) w->ncPending = true;
        }
    } else if (flags & RDW_VALIDATE) {
        validateRegion(w, &rg);
        if (flags & RDW_NOFRAME) w->ncPending = false;
        if (flags & RDW_NOERASE) w->erasePending = false;
    }
    if (flags & RDW_INTERNALPAINT) { w->internalPaint = true; if (w->task != sched::cur()) sched::wake(w->task); }
    else if (flags & RDW_NOINTERNALPAINT) w->internalPaint = false;
    if (!kids) return;
    for (Wnd* c = w->firstChild; c; c = c->next) {
        if (!c->visible() || !rg.intersects(c->window.offset(-w->client.left, -w->client.top))) continue;
        Region k = rg;
        k.offset(w->client.left - c->client.left, w->client.top - c->client.top);
        redrawTree(c, k, flags & RDW_ALLCHILDREN ? flags : u16(flags & ~RDW_NOCHILDREN));
    }
}

static u16 RedrawWindow16(HWND16 h, FarPtr rc, u16 hrgn, u16 flags) {
    Wnd* w = h ? wnd(h) : desktop();
    if (!w) return 0;
    if (w == desktop()) {
        if (flags & (RDW_INVALIDATE | RDW_ERASE | RDW_FRAME)) {
            if (flags & RDW_ALLCHILDREN) invalidateAll(w);
            else for (HWND16 t : childList(w)) invalidate(t, nullptr, flags & RDW_ERASE);
        }
        if (flags & (RDW_UPDATENOW | RDW_ERASENOW)) for (HWND16 t : childList(w)) if (Wnd* x = wnd(t); x && x->task == sched::cur()) updateTree(t, 1);
        return 1;
    }
    Region r(w->window.offset(-w->client.left, -w->client.top));   // default: everything including the frame
    if (hrgn) { if (!gdi::getRegion(hrgn, r)) return 0; }
    else if (rc) r = Region(*rectArg(w, rc));
    redrawTree(w, r, flags);
    const int kids = flags & RDW_ALLCHILDREN ? 1 : flags & RDW_NOCHILDREN ? -1 : 0;
    if (flags & RDW_UPDATENOW) updateTree(h, kids);
    else if (flags & RDW_ERASENOW) syncErase(w);
    return 1;
}

static u16 LockWindowUpdate16(HWND16 h) {
    if (h) {
        Wnd* w = wnd(h);
        if (!w || g_locked) return 0;
        g_locked = h;
        refreshDCs(topLevel(w));
        return 1;
    }
    Wnd* w = wnd(g_locked);
    g_locked = 0;
    if (w) {
        refreshDCs(topLevel(w));
        invalidateAll(w);
    }
    return 1;
}
static void RepaintScreen16() { invalidateAll(desktop()); }

// ==== scrolling ===================================================================================
bool copySurface(Surface& s, const Region& dst, int dx, int dy) {
    std::scoped_lock lk(s.mu);
    const int sc = s.scale, stride = s.pw();
    std::vector<Rect> rs;
    for (Rect r : dst.rects()) {
        r = r.intersect({0, 0, s.w, s.h}).intersect(Rect{dx, dy, s.w + dx, s.h + dy});
        if (!r.empty()) rs.push_back(r);
    }
    if (rs.empty()) return false;
    auto at = [&](int x, int y) { return &s.px[size_t(y) * size_t(stride) + size_t(x)]; };
    if (rs.size() == 1 || dx == 0 || dy == 0) {
        // In place: walk against the direction of the move. Bands are sorted top to bottom, left to right.
        if (dy > 0 || (dy == 0 && dx > 0)) std::reverse(rs.begin(), rs.end());
        for (const Rect& r : rs) {
            const int rows = r.h() * sc;
            const size_t bytes = size_t(r.w() * sc) * 4;
            for (int i = 0; i < rows; i++) {
                const int y = r.top * sc + (dy > 0 ? rows - 1 - i : i);
                std::memmove(at(r.left * sc, y), at((r.left - dx) * sc, y - dy * sc), bytes);
            }
        }
        return true;
    }
    std::vector<u32> tmp;
    for (const Rect& r : rs)
        for (int y = r.top * sc; y < r.bottom * sc; y++) {
            const u32* p = at((r.left - dx) * sc, y - dy * sc);
            tmp.insert(tmp.end(), p, p + r.w() * sc);
        }
    size_t o = 0;
    for (const Rect& r : rs)
        for (int y = r.top * sc; y < r.bottom * sc; y++) {
            std::memcpy(at(r.left * sc, y), &tmp[o], size_t(r.w() * sc) * 4);
            o += size_t(r.w() * sc);
        }
    return true;
}

void scrollWindow(HWND16 h, int dx, int dy, const Rect* scroll, const Rect* clip, Region* outUpdate, bool invalidateUncovered, bool moveChildren) {
    if (outUpdate) *outUpdate = {};
    Wnd* w = wnd(h);
    if (!w || (!dx && !dy) || w == desktop()) return;
    const Rect cli{0, 0, w->client.w(), w->client.h()};
    const Rect clipR = clip ? clip->intersect(cli) : cli;
    const Rect area = (scroll ? scroll->intersect(cli) : cli).intersect(clipR);
    const bool shown = drawable(w) && topLevel(w)->surface && !lockedOut(w);
    HoldPresent hold;
    if (shown && !area.empty()) {
        caretSuspend(h);
        Wnd* t = topLevel(w);
        VisOpts o;
        o.clipSiblings = true;
        o.clipChildren = !moveChildren && (w->style & WS_CLIPCHILDREN);
        Region vis = visibleRegion(w, o);
        vis.offset(-w->client.left, -w->client.top);
        const Region limit = vis.intersect(Region(clipR));
        const Region src = Region(area).intersect(vis);
        // Pixels that were already invalid stay invalid at their new place.
        Region stale = w->update.intersect(Region(area));
        Region dst = src;
        dst.offset(dx, dy);
        dst = dst.intersect(limit);
        if (!dst.empty()) {
            Region sd = dst;
            sd.offset(w->client.left - t->surfaceRect.left, w->client.top - t->surfaceRect.top);
            if (copySurface(*t->surface, sd, dx, dy)) hostDirty(t->h, sd.bounds());
        }
        Region touched = Region(area).unite(Region(area.offset(dx, dy))).intersect(limit);
        Region open = touched.subtract(dst);
        if (!stale.empty()) {
            const bool er = w->erasePending;
            w->update = w->update.subtract(Region(area));
            stale.offset(dx, dy);
            stale = stale.intersect(limit);
            w->update = w->update.unite(stale);
            w->erasePending = er;
        }
        if (moveChildren) {
            for (Wnd* c = w->firstChild; c; c = c->next) {
                Rect cr = c->window.offset(-w->client.left, -w->client.top);
                if (scroll && cr.intersect(*scroll).empty()) continue;
                offsetTree(c, dx, dy);
            }
            refreshDCs(t);
        }
        if (outUpdate) *outUpdate = open;
        if (invalidateUncovered) invalidateRegion(w, open, true, true);
        caretResume(h);
    } else if (moveChildren) {
        for (Wnd* c = w->firstChild; c; c = c->next) {
            Rect cr = c->window.offset(-w->client.left, -w->client.top);
            if (!scroll || !cr.intersect(*scroll).empty()) offsetTree(c, dx, dy);
        }
        refreshDCs(topLevel(w));
    }
    if (moveChildren) {
        for (HWND16 c : childList(w)) {
            Wnd* k = wnd(c);
            if (!k) continue;
            Point p = toParent(k, {k->client.left, k->client.top});
            sendMsg(c, WM_MOVE, 0, make32(u16(s16(p.x)), u16(s16(p.y))));
        }
    }
}

static void ScrollWindow16(HWND16 h, s16 dx, s16 dy, FarPtr rcScroll, FarPtr rcClip) {
    Rect s, c;
    if (rcScroll) s = mem::rdRect(rcScroll);
    if (rcClip) c = mem::rdRect(rcClip);
    // Without a scroll rectangle the child windows travel with the contents.
    scrollWindow(h, dx, dy, rcScroll ? &s : nullptr, rcClip ? &c : nullptr, nullptr, true, !rcScroll);
}
static s16 ScrollWindowEx16(HWND16 h, s16 dx, s16 dy, FarPtr rcScroll, FarPtr rcClip, u16 hrgn, FarPtr rcUpdate, u16 flags) {
    if (!wnd(h)) return kErrorRgn;
    Rect s, c;
    if (rcScroll) s = mem::rdRect(rcScroll);
    if (rcClip) c = mem::rdRect(rcClip);
    Region open;
    scrollWindow(h, dx, dy, rcScroll ? &s : nullptr, rcClip ? &c : nullptr, &open, flags & SW_INVALIDATE, flags & SW_SCROLLCHILDREN);
    if (hrgn) gdi::setRegion(hrgn, open);
    if (rcUpdate) mem::wrRect(rcUpdate, open.bounds());
    if (Wnd* w = wnd(h)) {
        if ((flags & SW_INVALIDATE) && !(flags & SW_ERASE) && !open.empty()) w->erasePending = w->erasePending && !w->update.subtract(open).empty();
        if ((flags & SW_INVALIDATE) && (flags & SW_ERASE)) syncErase(w);
    }
    return s16(regionType(open));
}
static u16 ScrollDC16(HDC16 dc, s16 dx, s16 dy, FarPtr rcScroll, FarPtr rcClip, u16 hrgn, FarPtr rcUpdate) {
    const Rect all = gdi::dcClip(dc).bounds();
    Rect s = rcScroll ? mem::rdRect(rcScroll) : all, c = rcClip ? mem::rdRect(rcClip) : all;
    Region open;
    gdi::scroll(dc, s, c, dx, dy, &open);
    if (hrgn) gdi::setRegion(hrgn, open);
    if (rcUpdate) mem::wrRect(rcUpdate, open.bounds());
    return 1;
}

// ==== drawn window frames =========================================================================
void paintNonClient(Wnd* w) {
    if (!w || !w->visible()) return;
    const bool top = isTop(w);
    const NcLayout l = ncLayout(w, Rect{0, 0, w->window.w(), w->window.h()});
    const bool cap = !top && !l.caption.empty();
    if (!l.border && !cap && l.vbar.empty() && l.hbar.empty()) return;
    HoldPresent hold;
    HDC16 dc = getWindowDC(w->h);
    if (!dc) return;
    const Rect all{0, 0, w->window.w(), w->window.h()};
    const bool act = frameActive(w) || topLevel(w)->h == activeWindow();
    if (cap) {
        drawCaption(w, dc, l, 0, false);
        if (l.border) {
            const u32 line = frameActive(w) ? mixColor(borderColor(), gdi::sysColor(COLOR_BTNTEXT), 12) : borderColor();
            const int y = std::min(l.caption.bottom, all.bottom);
            gdi::fillRectColor(dc, {0, y, 1, all.bottom}, line);
            gdi::fillRectColor(dc, {all.right - 1, y, all.right, all.bottom}, line);
            gdi::fillRectColor(dc, {0, all.bottom - 1, all.right, all.bottom}, line);
        }
    } else if (l.border) drawBorder(dc, all, borderColor());
    if (!l.vbar.empty()) drawScrollBar(dc, l.vbar, true, w->sb[SB_VERT], 0, act);
    if (!l.hbar.empty()) drawScrollBar(dc, l.hbar, false, w->sb[SB_HORZ], 0, act);
    if (!l.grip.empty()) {
        gdi::PartState s;
        s.windowActive = act;
        s.disabled = !(w->style & WS_THICKFRAME);
        gdi::drawPart(dc, gdi::Part::SizeGrip, s, l.grip);
    }
    releaseDC(w->h, dc);
}

void paintCaption(Wnd* w, u16 pressedHit, bool inside) {
    if (!w || isTop(w) || !isVisibleDeep(w)) return;
    const NcLayout l = ncLayout(w, Rect{0, 0, w->window.w(), w->window.h()});
    if (l.caption.empty()) return;
    HoldPresent hold;
    HDC16 dc = getWindowDC(w->h);
    if (!dc) return;
    drawCaption(w, dc, l, pressedHit, inside);
    releaseDC(w->h, dc);
}

// ==== undocumented fill helpers ===================================================================
static HGDIOBJ16 resolveBrush(HWND16 parent, HWND16 h, HDC16 dc, u16 brush) {
    if (brush > CTLCOLOR_MAX) return brush;   // small numbers are CTLCOLOR_* types
    HWND16 to = wnd(parent) ? parent : h;
    HGDIOBJ16 b = u16(sendMsg(to, WM_CTLCOLOR, dc, make32(h, brush)));
    return b ? b : gdi::sysColorBrush(COLOR_WINDOW);
}
static u16 GetControlBrush16(HWND16 h, HDC16 dc, u16 type) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    HWND16 p = w->isChild() && w->parent ? w->parent->h : w->owner ? w->owner->h : h;
    return resolveBrush(p, h, dc, type);
}
static void PaintRect16(HWND16 parent, HWND16 h, HDC16 dc, u16 brush, FarPtr rc) {
    if (!brush || !rc) return;
    Rect r = mem::rdRect(rc);
    HGDIOBJ16 b = resolveBrush(parent, h, dc, brush);
    // Patterns continue across the border between parent and child.
    if (Wnd *p = wnd(parent), *w = wnd(h); p && w && p != w)
        callGdiApi("SETBRUSHORG", api::Args().w(dc).w(u16(p->client.left - w->client.left)).w(u16(p->client.top - w->client.top)));
    gdi::fillRect(dc, r, b);
}
static void FillWindow16(HWND16 parent, HWND16 h, HDC16 dc, u16 brush) {
    Wnd* w = wnd(h);
    if (!w || !brush) return;
    api::Scratch s(8);
    mem::wrRect(s, toLogical(w, dc, {0, 0, w->client.w(), w->client.h()}));
    PaintRect16(parent, h, dc, brush, s);
}

void registerPaintApi(api::ModuleDef& m) {
    gdi::setScreenPicture(&screenPicture, &screenDrawn);
    m.fn(39, "BEGINPAINT", &BeginPaint16);
    m.fn(40, "ENDPAINT", &EndPaint16);
    m.fn(61, "SCROLLWINDOW", &ScrollWindow16);
    m.fn(66, "GETDC", &GetDC16);
    m.fn(67, "GETWINDOWDC", &GetWindowDC16);
    m.fn(68, "RELEASEDC", &ReleaseDC16);
    m.fn(124, "UPDATEWINDOW", &UpdateWindow16);
    m.fn(125, "INVALIDATERECT", &InvalidateRect16);
    m.fn(126, "INVALIDATERGN", &InvalidateRgn16);
    m.fn(127, "VALIDATERECT", &ValidateRect16);
    m.fn(128, "VALIDATERGN", &ValidateRgn16);
    m.fn(190, "GETUPDATERECT", &GetUpdateRect16);
    m.fn(221, "SCROLLDC", &ScrollDC16);
    m.fn(237, "GETUPDATERGN", &GetUpdateRgn16);
    m.fn(238, "EXCLUDEUPDATERGN", &ExcludeUpdateRgn16);
    m.fn(275, "REPAINTSCREEN", &RepaintScreen16);
    m.fn(290, "REDRAWWINDOW", &RedrawWindow16);
    m.fn(294, "LOCKWINDOWUPDATE", &LockWindowUpdate16);
    m.fn(319, "SCROLLWINDOWEX", &ScrollWindowEx16);
    m.fn(324, "FILLWINDOW", &FillWindow16);
    m.fn(325, "PAINTRECT", &PaintRect16);
    m.fn(326, "GETCONTROLBRUSH", &GetControlBrush16);
    m.fn(359, "GETDCEX", &GetDCEx16);
}

}  // namespace user
