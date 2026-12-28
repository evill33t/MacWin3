// Multiple document interface: the MDICLIENT class, DefFrameProc, DefMDIChildProc and the tiling and
// client scrolling helpers. Document windows stay inside their frame; a maximised one merges with the
// frame: its title joins the native title bar and its window commands become a menu.
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

#include "user/wnd_private.h"

using namespace win16;

namespace user {
namespace {

constexpr u16 WM_CALCSCROLL_ = 0x003F;   // posted to the client: scroll bars need a new range

struct Mdi {
    HWND16 active = 0;
    HMENU16 windowMenu = 0;      // popup with the document list
    u16 firstId = 0;
    int created = 0;             // for the cascade of default positions
    u16 bars = 0;                // scroll bar styles the client was created with
    bool calcPosted = false;
    // document list as last written into windowMenu
    HMENU16 listMenu = 0;
    std::vector<std::string> listed;
    u16 listedActive = 0;
    // a maximised child's window menu at position 0 of the frame menu
    HMENU16 hostMenu = 0, hostPopup = 0;
    // title merging
    bool merged = false;
    std::string frameTitle, mergedTitle;
};
std::map<HWND16, std::unique_ptr<Mdi>> g_mdi;

Mdi* mdi(HWND16 client) {
    auto it = g_mdi.find(client);
    return it != g_mdi.end() && wnd(client) ? it->second.get() : nullptr;
}
Mdi* mdiOfChild(HWND16 child) {
    Wnd* c = wnd(child);
    return c && c->parent ? mdi(c->parent->h) : nullptr;
}
Wnd* frameOf(HWND16 client) {
    Wnd* c = wnd(client);
    return c && c->parent && c->parent != desktop() ? c->parent : nullptr;
}
bool ownChild(HWND16 client, HWND16 child) {
    Wnd* c = wnd(child);
    return c && c->parent && c->parent->h == client && !c->owner;
}
bool selectable(const Wnd* c) { return c && c->visible() && c->enabled() && !c->destroying && !c->owner; }

// ---- menus (through the public entry points of menu.cpp) -----------------------------------------
bool isMenu(HMENU16 m) { return m && (callUserApi("ISMENU", api::Args().w(m)) & 0xFFFF); }
int itemCount(HMENU16 m) { return s16(callUserApi("GETMENUITEMCOUNT", api::Args().w(m))); }
u16 itemId(HMENU16 m, int pos) { return u16(callUserApi("GETMENUITEMID", api::Args().w(m).w(u16(pos)))); }
HMENU16 itemPopup(HMENU16 m, int pos) { return u16(callUserApi("GETSUBMENU", api::Args().w(m).w(u16(pos)))); }
u16 itemState(HMENU16 m, u16 item, u16 how) { return u16(callUserApi("GETMENUSTATE", api::Args().w(m).w(item).w(how))); }
void deleteItem(HMENU16 m, int pos) { callUserApi("DELETEMENU", api::Args().w(m).w(u16(pos)).w(MF_BYPOSITION)); }
void insertItem(HMENU16 m, u16 pos, u16 flags, u16 id, const std::string& text) {
    api::Scratch s(text);
    callUserApi("INSERTMENU", api::Args().w(m).w(pos).w(flags | MF_BYPOSITION).w(id).p(s.ptr()));
}

// ---- document list in the window menu ------------------------------------------------------------
void removeList(HWND16 client) {
    Mdi* s = mdi(client);
    if (!s || !s->listMenu) return;
    const HMENU16 m = s->listMenu;
    const u16 first = s->firstId;
    s->listMenu = 0;
    s->listed.clear();
    if (!isMenu(m)) return;
    for (int i = itemCount(m) - 1; i >= 0; i--) {
        const u16 id = itemId(m, i);
        if (id == 0xFFFF || id < first || id - first >= 1024) continue;
        deleteItem(m, i);
        // the list goes together with the separator in front of it
        const bool more = i > 0 && itemId(m, i - 1) != 0xFFFF && itemId(m, i - 1) >= first && itemId(m, i - 1) - first < 1024;
        if (!more && i > 0 && i == itemCount(m) && itemId(m, i - 1) == 0 && (itemState(m, u16(i - 1), MF_BYPOSITION) & MF_SEPARATOR)) deleteItem(m, i - 1);
    }
}

void updateList(HWND16 client, bool force = false) {
    Mdi* s = mdi(client);
    if (!s) return;
    if (!s->firstId || !isMenu(s->windowMenu)) { s->listMenu = 0; s->listed.clear(); return; }
    std::vector<std::pair<u16, std::string>> docs;
    for (HWND16 h : childList(wnd(client))) {
        Wnd* c = wnd(h);
        if (c && c->visible() && !c->destroying && !c->owner && c->id >= s->firstId) docs.push_back({c->id, c->text});
    }
    std::sort(docs.begin(), docs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string> names;
    for (auto& [id, text] : docs) names.push_back(std::to_string(id) + ' ' + text);
    Wnd* a = wnd(s->active);
    const u16 activeId = a ? a->id : u16(0);
    const bool present = docs.empty() || itemState(s->windowMenu, docs[0].first, MF_BYCOMMAND) != 0xFFFF;
    if (!force && s->listMenu == s->windowMenu && names == s->listed && present) {
        if (activeId != s->listedActive) {
            callUserApi("CHECKMENUITEM", api::Args().w(s->windowMenu).w(s->listedActive).w(MF_UNCHECKED));
            callUserApi("CHECKMENUITEM", api::Args().w(s->windowMenu).w(activeId).w(MF_CHECKED));
            s->listedActive = activeId;
        }
        return;
    }
    removeList(client);
    s->listMenu = s->windowMenu;
    s->listed = std::move(names);
    s->listedActive = activeId;
    if (docs.empty()) return;
    const HMENU16 m = s->windowMenu;
    if (itemCount(m) > 0) insertItem(m, 0xFFFF, MF_SEPARATOR, 0, "");
    int n = 1;
    for (auto& [id, text] : docs) {
        std::string label = (n < 10 ? "&" : "") + std::to_string(n) + " ";
        for (char c : text) { label += c == '\t' ? ' ' : c; if (c == '&') label += '&'; }
        insertItem(m, 0xFFFF, id == activeId ? MF_CHECKED : 0, id, label);
        n++;
    }
}

// ---- merging a maximised child with the frame ----------------------------------------------------
void updateTitle(HWND16 client) {
    Mdi* s = mdi(client);
    Wnd* f = frameOf(client);
    if (!s || !f) return;
    Wnd* a = wnd(s->active);
    const bool want = a && (a->style & WS_MAXIMIZE) && a->visible() && !a->text.empty() && !a->destroying;
    if (!s->merged || f->text != s->mergedTitle) s->frameTitle = f->text;   // changed without DefFrameProc
    std::string t = s->frameTitle;
    if (want) t = t.empty() ? a->text : t + " - [" + a->text + "]";
    s->merged = want;
    s->mergedTitle = t;
    storeText(f, t);
    if ((f = frameOf(client)) && !isTop(f)) paintCaption(f);
}

// Programs built for 3.1 skip position 0 of the menu bar while a document is maximised, so the child's
// window menu has to be there.
void updateMenuBar(HWND16 client) {
    Mdi* s = mdi(client);
    Wnd* f = frameOf(client);
    if (!s || !f) return;
    Wnd* a = wnd(s->active);
    const bool max = a && (a->style & WS_MAXIMIZE) && a->visible() && !a->destroying;
    const HMENU16 bar = f->isChild() ? HMENU16(0) : f->menu;
    const HMENU16 popup = max && bar && isMenu(bar) ? systemMenu(a) : HMENU16(0);
    if (s->hostPopup && (s->hostMenu != bar || s->hostPopup != popup)) {
        if (isMenu(s->hostMenu) && itemPopup(s->hostMenu, 0) == s->hostPopup)
            callUserApi("REMOVEMENU", api::Args().w(s->hostMenu).w(0).w(MF_BYPOSITION));   // keeps the popup alive
        if (!(s = mdi(client))) return;
        s->hostMenu = s->hostPopup = 0;
    }
    if (popup && (!s->hostPopup || itemPopup(bar, 0) != popup)) {
        insertItem(bar, 0, MF_POPUP, popup, "Document");
        s->hostMenu = bar;
        s->hostPopup = popup;
        syncSystemMenu(a->h);
    }
}
void updateFrame(HWND16 client) {
    updateMenuBar(client);
    updateTitle(client);
}

// Window rectangle (client coordinates) that puts the frame of a maximised child out of sight.
Rect maximisedRect(const Wnd* client, const Wnd* child) {
    Rect full = client->client.offset(-client->client.left, -client->client.top);
    if (client->style & WS_VSCROLL) full.right += kScrollSize;    // the bars disappear with a maximised child
    if (client->style & WS_HSCROLL) full.bottom += kScrollSize;
    adjustRect(full, child->style, false, child->exStyle);
    return full;
}

void postCalc(HWND16 client) {
    Mdi* s = mdi(client);
    if (s && s->bars && !s->calcPosted) s->calcPosted = postMsg(client, WM_CALCSCROLL_, 0, 0);
}

// ---- activation ----------------------------------------------------------------------------------
// h = 0: no document is active any more. closing: the active one is about to be destroyed.
void activateChild(HWND16 client, HWND16 h, bool closing = false) {
    Mdi* s = mdi(client);
    if (!s || (h && (!ownChild(client, h) || wnd(h)->destroying))) return;
    const HWND16 old = wnd(s->active) ? s->active : HWND16(0);
    auto frameActive = [&] { Wnd* t = topLevel(wnd(client)); return t && activeWindow() == t->h; };
    auto focusInside = [&] { Wnd *c = wnd(h), *f = wnd(focus()); return c && f && isDescendant(f, c); };
    if (old != h) {
        const bool oldMax = old && (wnd(old)->style & WS_MAXIMIZE);
        // The next document inherits the maximised state, but closing one does not blow up an icon.
        const bool keepMax = oldMax && h && (wnd(h)->style & WS_MAXIMIZEBOX) && !(closing && (wnd(h)->style & WS_MINIMIZE));
        if (old) {
            sendMsg(old, WM_NCACTIVATE, 0, 0);
            if (wnd(old)) sendMsg(old, WM_MDIACTIVATE, 0, make32(h, old));
            if (!(s = mdi(client)) || (s->active && s->active != old)) return;   // the program activated another one
        }
        if (h && (!wnd(h) || wnd(h)->destroying)) h = 0;
        s->active = h;
        if (h) {
            if (keepMax && !(wnd(h)->style & WS_MAXIMIZE)) {
                HoldPresent hold;
                setWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOREDRAW);
                showWindow(h, SW_SHOWMAXIMIZED);
            }
            if (!(s = mdi(client)) || s->active != h) return;
        }
        if (oldMax && !closing && h && wnd(old) && (wnd(old)->style & WS_MAXIMIZE)) {
            HoldPresent hold;
            showWindow(old, SW_SHOWNORMAL);
            if (!(s = mdi(client)) || s->active != h) return;
        }
    }
    if (h && wnd(h)) {
        setWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
        if (old != h && wnd(h) && frameActive()) sendMsg(h, WM_NCACTIVATE, 1, 0);
        if (old != h && wnd(h)) sendMsg(h, WM_MDIACTIVATE, 1, make32(h, wnd(old) ? old : HWND16(0)));
        if (!(s = mdi(client)) || s->active != h) return;
    }
    updateFrame(client);
    updateList(client);
    if (frameActive()) {
        Wnd* c = wnd(h);
        if (c && !(c->style & WS_MINIMIZE)) { if (!focusInside()) setFocus(h); }
        else if (Wnd* f = wnd(focus()); f && old && wnd(old) && isDescendant(f, wnd(old))) setFocus(client);
    }
    postCalc(client);
}

// The document that follows h in Z order; ones still open are preferred to minimised ones.
HWND16 successor(HWND16 client, HWND16 h) {
    HWND16 icon = 0;
    for (HWND16 x : childList(wnd(client))) {
        Wnd* c = wnd(x);
        if (x == h || !selectable(c)) continue;
        if (!(c->style & WS_MINIMIZE)) return x;
        if (!icon) icon = x;
    }
    return icon;
}

void nextChild(HWND16 client, HWND16 h, bool previous) {
    Mdi* s = mdi(client);
    if (!s) return;
    if (!h) h = s->active;
    std::vector<HWND16> v;
    for (HWND16 x : childList(wnd(client))) if (x == h || selectable(wnd(x))) v.push_back(x);
    auto it = std::find(v.begin(), v.end(), h);
    if (v.empty() || (v.size() == 1 && it != v.end())) return;
    if (previous) { activateChild(client, v.back() == h ? v.front() : v.back()); return; }
    const HWND16 n = it == v.end() || it + 1 == v.end() ? v.front() : *(it + 1);
    HoldPresent hold;
    activateChild(client, n);
    // The window left behind goes to the bottom, so repeated use visits every document.
    if (wnd(h) && (s = mdi(client)) && s->active == n) setWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
}

// WM_DESTROY of a child, whoever destroys it: ids stay contiguous, another document takes over.
void childGoing(HWND16 client, HWND16 h) {
    Mdi* s = mdi(client);
    Wnd* dying = wnd(h);
    if (!s || !dying || dying->parent != wnd(client)) return;
    const u16 gone = dying->id;
    if (s->active == h) {
        const HWND16 n = successor(client, h);
        activateChild(client, n, true);
        if (!(s = mdi(client))) return;
        if (s->active == h) { s->active = 0; updateFrame(client); }
    }
    removeList(client);
    for (HWND16 x : childList(wnd(client))) if (Wnd* c = wnd(x); c && x != h && c->id > gone && c->id >= s->firstId) c->id--;
    updateList(client, true);
    postCalc(client);
}

// ---- arranging -----------------------------------------------------------------------------------
int cascadeStep() { return captionHeight() + 2; }

// Children that take part, topmost first. Maximised ones are restored.
std::vector<HWND16> arrangeable(HWND16 parent, u16 flags, int& icons) {
    std::vector<HWND16> v;
    icons = 0;
    const bool top = wnd(parent) == desktop();
    for (HWND16 h : childList(wnd(parent))) {
        Wnd* c = wnd(h);
        if (!c || !c->visible() || c->owner || ((flags & MDITILE_SKIPDISABLED) && !c->enabled())) continue;
        if (top && !hasNativeCaption(c)) continue;
        if (c->style & WS_MINIMIZE) { icons++; continue; }
        if (c->style & WS_MAXIMIZE) { showWindow(h, SW_SHOWNORMAL); if (!wnd(h)) continue; }
        v.push_back(h);
    }
    return v;
}
Rect arrangeArea(HWND16 parent, int icons) {
    Wnd* p = wnd(parent);
    if (p == desktop()) return platform().workArea();
    Rect r = p->client.offset(-p->client.left, -p->client.top);
    if (p->style & WS_VSCROLL) r.right += kScrollSize;      // they go once everything fits
    if (p->style & WS_HSCROLL) r.bottom += kScrollSize;
    if (icons) {
        const int perRow = std::max(1, r.w() / kIconBarW), rows = (icons + perRow - 1) / perRow, need = rows * iconBarHeight();
        if (r.h() - need > 3 * captionHeight()) r.bottom -= need;
    }
    return r;
}
void place(HWND16 h, const Rect& r) {
    Wnd* c = wnd(h);
    if (!c) return;
    const u16 keep = c->style & WS_THICKFRAME ? 0 : SWP_NOSIZE;
    setWindowPos(h, 0, r.left, r.top, r.w(), r.h(), SWP_NOZORDER | SWP_NOACTIVATE | keep);
}

void tile(HWND16 parent, u16 flags) {
    if (!wnd(parent)) return;
    HoldPresent hold;
    int icons;
    const std::vector<HWND16> v = arrangeable(parent, flags, icons);
    if (!wnd(parent)) return;
    const Rect area = arrangeArea(parent, icons);
    const int n = int(v.size());
    if (n) {
        const bool horz = flags & MDITILE_HORIZONTAL;
        const int root = std::max(1, int(std::sqrt(double(n))));
        // Vertical tiling prefers columns, horizontal tiling rows; the last columns take the remainder.
        const int cols = horz ? root : n / root, base = n / cols, extra = n % cols;
        int k = 0;
        for (int c = 0; c < cols; c++) {
            const int rows = base + (c >= cols - extra ? 1 : 0);
            const int x0 = area.left + area.w() * c / cols, x1 = area.left + area.w() * (c + 1) / cols;
            for (int r = 0; r < rows && k < n; r++, k++) {
                place(v[size_t(k)], {x0, area.top + area.h() * r / rows, x1, area.top + area.h() * (r + 1) / rows});
                if (!wnd(parent)) return;
            }
        }
    }
    if (icons) arrangeIcons(wnd(parent));
}

Rect cascadeRect(const Rect& area, int index) {
    const int step = cascadeStep(), cw = std::max(area.w() * 3 / 4, 120), ch = std::max(area.h() * 3 / 4, 60);
    const int fit = std::max(1, std::min((area.h() - ch) / step + 1, (area.w() - cw) / step + 1));
    const int o = (index % fit) * step;
    return {area.left + o, area.top + o, area.left + o + cw, area.top + o + ch};
}

void cascade(HWND16 parent, u16 flags) {
    if (!wnd(parent)) return;
    HoldPresent hold;
    int icons;
    const std::vector<HWND16> v = arrangeable(parent, flags, icons);
    if (!wnd(parent)) return;
    const Rect area = arrangeArea(parent, icons);
    int k = 0;
    for (auto it = v.rbegin(); it != v.rend(); ++it) {   // bottom window first, the active one ends in front
        place(*it, cascadeRect(area, k++));
        if (!wnd(parent)) return;
    }
    if (icons) arrangeIcons(wnd(parent));
    if (Mdi* s = mdi(parent)) s->created = k;
}

// ---- creation ------------------------------------------------------------------------------------
HWND16 createChild(HWND16 client, FarPtr p) {
    Mdi* s = mdi(client);
    Wnd* w = wnd(client);
    if (!s || !w || !mem::valid(p, 26)) return 0;
    const FarPtr cls = mem::rdFar(p), title = mem::rdFar(p + 4);
    const u16 inst = mem::rd16(p + 8);
    int x = s16(mem::rd16(p + 10)), y = s16(mem::rd16(p + 12)), cx = s16(mem::rd16(p + 14)), cy = s16(mem::rd16(p + 16));
    u32 style = mem::rd32(p + 18);
    if (w->style & MDIS_ALLCHILDSTYLES) {
        style = (style | WS_CHILD | WS_CLIPSIBLINGS) & ~u32(WS_POPUP);
    } else {
        style &= WS_MINIMIZE | WS_MAXIMIZE | WS_HSCROLL | WS_VSCROLL;
        style |= WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    }
    const Rect def = cascadeRect(w->client.offset(-w->client.left, -w->client.top), s->created);
    constexpr int useDefault = s16(0x8000);
    if (x == useDefault || y == useDefault) { x = def.left; y = def.top; s->created++; }
    if (cx == useDefault || cy == useDefault || (!cx && !cy)) { cx = def.w(); cy = def.h(); }
    u16 id = s->firstId;
    for (HWND16 c : childList(w)) if (Wnd* cw = wnd(c); cw && !cw->owner && cw->id >= id && cw->id - s->firstId < 1024) id = u16(cw->id + 1);

    const bool wantMax = style & WS_MAXIMIZE;
    style &= ~u32(WS_MAXIMIZE);   // maximised through the normal path below, which also remembers a restored size
    HWND16 h = u16(callUserApi("CREATEWINDOWEX", api::Args().d(0).p(cls).p(title).d(style).w(u16(x)).w(u16(y)).w(u16(cx)).w(u16(cy))
                                                     .w(client).w(id).w(inst).p(p)));
    if (!(s = mdi(client)) || !wnd(h)) return 0;
    Wnd* c = wnd(h);
    if (c->visible()) {
        if (!(c->style & WS_MINIMIZE) || !s->active) activateChild(client, h);
        if (wantMax && wnd(h) && !(wnd(h)->style & WS_MAXIMIZE)) showWindow(h, SW_SHOWMAXIMIZED);
    }
    if (!mdi(client)) return 0;
    updateFrame(client);
    updateList(client);
    postCalc(client);
    return wnd(h) ? h : HWND16(0);
}

u32 setMenu(HWND16 client, HMENU16 frameMenu, HMENU16 windowMenu) {
    Mdi* s = mdi(client);
    Wnd* f = frameOf(client);
    if (!s || !f) return 0;
    const HMENU16 old = f->isChild() ? HMENU16(0) : f->menu;
    if ((windowMenu && windowMenu != s->windowMenu) || (frameMenu && frameMenu != old)) removeList(client);
    if (windowMenu) s->windowMenu = windowMenu;
    if (frameMenu && frameMenu != old && !f->isChild()) {
        // The outgoing menu must not keep the popup of the maximised child.
        if (s->hostPopup && isMenu(s->hostMenu) && itemPopup(s->hostMenu, 0) == s->hostPopup)
            callUserApi("REMOVEMENU", api::Args().w(s->hostMenu).w(0).w(MF_BYPOSITION));
        s->hostMenu = s->hostPopup = 0;
        callUserApi("SETMENU", api::Args().w(f->h).w(frameMenu));
    }
    updateFrame(client);
    updateList(client, true);
    return old;
}

// ---- MDICLIENT -----------------------------------------------------------------------------------
u32 clientProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (msg == WM_NCCREATE) {
        auto s = std::make_unique<Mdi>();
        const FarPtr cc = mem::rdFar(FarPtr(lp));
        if (cc.sel() && mem::valid(cc, 4)) { s->windowMenu = mem::rd16(cc); s->firstId = mem::rd16(cc + 2); }
        w->style |= WS_CLIPCHILDREN;
        s->bars = (w->style & WS_HSCROLL ? 1 : 0) | (w->style & WS_VSCROLL ? 2 : 0);
        w->style &= ~u32(WS_HSCROLL | WS_VSCROLL);   // they appear when a document leaves the visible area
        g_mdi[h] = std::move(s);
        return defWindowProc(h, msg, wp, lp);
    }
    Mdi* s = mdi(h);
    if (!s) return defWindowProc(h, msg, wp, lp);
    switch (msg) {
    case WM_CREATE:
        return 0;
    case WM_DESTROY:
        s->active = 0;
        updateMenuBar(h);
        removeList(h);
        return 0;
    case WM_NCDESTROY:
        g_mdi.erase(h);
        return defWindowProc(h, msg, wp, lp);
    case WM_MDICREATE:
        return createChild(h, FarPtr(lp));
    case WM_MDIDESTROY:
        if (!ownChild(h, wp) || wnd(wp)->destroying) return 0;
        if (s->active == wp) activateChild(h, successor(h, wp), true);
        destroyWindow(wp);
        return 0;
    case WM_MDIACTIVATE:
        if (ownChild(h, wp)) activateChild(h, wp);
        return 0;
    case WM_MDINEXT:
        nextChild(h, wp, lp != 0);
        return 0;
    case WM_MDIMAXIMIZE:
    case WM_MDIRESTORE:
        if (ownChild(h, wp)) showWindow(wp, msg == WM_MDIMAXIMIZE ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
        return 0;
    case WM_MDITILE:
        tile(h, wp);
        postCalc(h);
        return 0;
    case WM_MDICASCADE:
        cascade(h, wp);
        postCalc(h);
        return 0;
    case WM_MDIICONARRANGE:
        arrangeIcons(w);
        postCalc(h);
        return 0;
    case WM_MDIGETACTIVE: {
        Wnd* a = wnd(s->active);
        return a ? make32(s->active, a->style & WS_MAXIMIZE ? 1 : 0) : 0;
    }
    case WM_MDISETMENU:
        if (wp) { updateFrame(h); updateList(h, true); Wnd* f = frameOf(h); return f && !f->isChild() ? f->menu : 0; }
        return setMenu(h, lo16(lp), hi16(lp));
    case WM_SETFOCUS:
        if (Wnd* a = wnd(s->active); a && !(a->style & WS_MINIMIZE)) setFocus(s->active);
        return 0;
    case WM_CHILDACTIVATE:
        return 0;
    case WM_PARENTNOTIFY:
        if (wp == WM_DESTROY) childGoing(h, lo16(lp));
        else if (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN || wp == WM_MBUTTONDOWN) {
            // A click anywhere in a document activates it.
            const Point p = clientToScreen(w, {s16(lo16(lp)), s16(hi16(lp))});
            for (HWND16 c : childList(w)) {
                Wnd* x = wnd(c);
                if (!x || !x->visible() || !x->window.contains(p.x, p.y)) continue;
                if (x->enabled() && c != s->active) activateChild(h, c);
                break;
            }
        }
        return 0;
    case WM_SIZE: {
        const u32 r = defWindowProc(h, msg, wp, lp);
        if (!(s = mdi(h))) return r;
        arrangeIcons(w);
        if (!(s = mdi(h)) || !(w = wnd(h))) return r;
        if (Wnd* a = wnd(s->active); a && (a->style & WS_MAXIMIZE)) {
            const Rect m = maximisedRect(w, a);
            setWindowPos(a->h, 0, m.left, m.top, m.w(), m.h(), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        postCalc(h);
        return r;
    }
    case WM_CALCSCROLL_:
        s->calcPosted = false;
        if (s->bars) calcChildScroll(h, s->bars == 3 ? u16(SB_BOTH) : s->bars == 1 ? u16(SB_HORZ) : u16(SB_VERT));
        return 0;
    case WM_HSCROLL:
    case WM_VSCROLL:
        scrollChildren(h, msg, wp, lp);
        postCalc(h);
        return 0;
    default:
        return defWindowProc(h, msg, wp, lp);
    }
}

// ---- DefFrameProc --------------------------------------------------------------------------------
u32 defFrameProc(HWND16 h, HWND16 client, u16 msg, u16 wp, u32 lp) {
    Mdi* s = mdi(client);
    if (!s || !wnd(h)) return defWindowProc(h, msg, wp, lp);
    switch (msg) {
    case WM_COMMAND: {
        if (hi16(lp) && lo16(lp)) break;       // from a control
        for (HWND16 c : childList(wnd(client))) {
            Wnd* x = wnd(c);
            if (!x || !s->firstId || wp < s->firstId || x->owner || x->id != wp) continue;
            const Wnd* a = wnd(s->active);
            const bool max = a && (a->style & WS_MAXIMIZE);
            sendMsg(client, WM_MDIACTIVATE, c, 0);
            if ((x = wnd(c)) && (x->style & WS_MINIMIZE)) showWindow(c, max && (x->style & WS_MAXIMIZEBOX) ? SW_SHOWMAXIMIZED : SW_RESTORE);
            if (wnd(c) && (s = mdi(client)) && s->active == c) activateChild(client, c);   // focus after restoring
            return 0;
        }
        if (wp >= 0xF000 && wp < 0xF200) {     // window menu of the maximised document
            Wnd* a = wnd(s->active);
            if (a && (a->style & WS_MAXIMIZE)) { sendMsg(a->h, WM_SYSCOMMAND, wp, lp); return 0; }
        }
        break;
    }
    case WM_NCACTIVATE:
        if (wnd(s->active)) sendMsg(s->active, WM_NCACTIVATE, wp, lp);
        break;
    case WM_SETTEXT: {
        const std::string t = hi16(lp) ? mem::str(FarPtr(lp)) : std::string();
        if (s->merged) {
            s->frameTitle = t;
            s->mergedTitle = wnd(h)->text;     // still the old text: updateTitle keeps frameTitle
            updateTitle(client);
        } else defWindowProc(h, msg, wp, lp);
        return 1;
    }
    case WM_SETFOCUS:
        setFocus(client);
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) moveWindow(client, 0, 0, lo16(lp), hi16(lp), true);
        break;
    case WM_INITMENUPOPUP:
        if (s->hostPopup && wp == s->hostPopup) syncSystemMenu(s->active);
        break;
    case WM_MENUCHAR:
        if (wp == '-' && wnd(s->active)) {     // Alt+Hyphen
            postMsg(s->active, WM_SYSCOMMAND, SC_MOUSEMENU, 0);
            return make32(0, 1);
        }
        break;
    default:
        break;
    }
    return defWindowProc(h, msg, wp, lp);
}

// ---- DefMDIChildProc -----------------------------------------------------------------------------
u32 defMdiChildProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    Wnd* w = wnd(h);
    Mdi* s = mdiOfChild(h);
    if (!w || !s) return defWindowProc(h, msg, wp, lp);
    const HWND16 client = w->parent->h;
    switch (msg) {
    case WM_SETTEXT: {
        const u32 r = defWindowProc(h, msg, wp, lp);
        updateList(client);
        if ((s = mdi(client)) && s->active == h) updateTitle(client);
        return r;
    }
    case WM_CLOSE:
        sendMsg(client, WM_MDIDESTROY, h, 0);
        return 0;
    case WM_SETFOCUS:
    case WM_CHILDACTIVATE:
        if (s->active != h && !w->destroying && w->visible()) sendMsg(client, WM_MDIACTIVATE, h, 0);
        return 0;
    case WM_GETMINMAXINFO: {
        const FarPtr p(lp);
        const Rect r = maximisedRect(w->parent, w);
        mem::wrPoint(p + 4, {r.w(), r.h()});
        mem::wrPoint(p + 8, {r.left, r.top});
        const Point t = mem::rdPoint(p + 16);
        mem::wrPoint(p + 16, {std::max(t.x, r.w()), std::max(t.y, r.h())});
        return 0;
    }
    case WM_SYSCOMMAND:
        switch (wp & 0xFFF0) {
        case SC_MOVE:
        case SC_SIZE:
            if (w->style & WS_MAXIMIZE) return 0;
            break;
        case SC_MAXIMIZE:
            if (w->style & WS_MAXIMIZE) return 0;
            break;
        case SC_NEXTWINDOW:
            sendMsg(client, WM_MDINEXT, h, 0);
            return 0;
        case SC_PREVWINDOW:
            sendMsg(client, WM_MDINEXT, h, 1);
            return 0;
        default:
            break;
        }
        break;
    case WM_MOVE:
        postCalc(client);
        break;
    case WM_SIZE:
        if (wp == SIZE_MAXIMIZED && s->active != h && w->visible()) sendMsg(client, WM_MDIACTIVATE, h, 0);
        if ((s = mdi(client)) && s->active == h) {
            updateFrame(client);
            if (wp != SIZE_MINIMIZED && wnd(h) && focus() == client) setFocus(h);   // back from being minimised
        }
        postCalc(client);
        break;
    case WM_WINDOWPOSCHANGED: {
        const u16 flags = mem::rd16(FarPtr(lp) + 12);
        const u32 r = defWindowProc(h, msg, wp, lp);
        if (!wnd(h) || !(s = mdi(client))) return r;
        if (flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)) updateList(client);
        if ((s = mdi(client)) && s->active == h && !(flags & SWP_NOCLIENTSIZE)) updateFrame(client);
        postCalc(client);
        return r;
    }
    default:
        break;
    }
    return defWindowProc(h, msg, wp, lp);
}

// Ctrl+F4 closes the active document, Ctrl+F6 and Ctrl+Tab walk through them.
bool translateAccel(HWND16 client, u16 msg, u16 vk) {
    Mdi* s = mdi(client);
    if (!s || !wnd(s->active) || (msg != WM_KEYDOWN && msg != WM_SYSKEYDOWN)) return false;
    if (!keyState(VK_CONTROL) || keyState(VK_MENU)) return false;
    u16 cmd;
    if (vk == VK_F4) cmd = SC_CLOSE;
    else if (vk == VK_F6 || vk == VK_TAB) cmd = keyState(VK_SHIFT) ? SC_PREVWINDOW : SC_NEXTWINDOW;
    else return false;
    if (cmd == SC_CLOSE) {
        const HMENU16 m = systemMenu(wnd(s->active));
        const u16 st = m ? itemState(m, SC_CLOSE, MF_BYCOMMAND) : u16(0);
        if (st == 0xFFFF || (st & (MF_GRAYED | MF_DISABLED))) return true;   // cannot be closed
    }
    sendMsg(s->active, WM_SYSCOMMAND, cmd, make32(vk, 0));
    return true;
}

}  // namespace

// ==== scrolling a client area full of child windows ===============================================
void calcChildScroll(HWND16 h, u16 bars) {
    Wnd* w = wnd(h);
    if (!w || bars > SB_BOTH || bars == SB_CTL || (w->style & WS_MINIMIZE)) return;
    const bool horz = bars == SB_HORZ || bars == SB_BOTH, vert = bars == SB_VERT || bars == SB_BOTH;
    Rect box, view = w->client.offset(-w->client.left, -w->client.top);
    if (horz && (w->style & WS_HSCROLL)) view.bottom += kScrollSize;
    if (vert && (w->style & WS_VSCROLL)) view.right += kScrollSize;
    bool any = false, max = false;
    for (Wnd* c = w->firstChild; c; c = c->next) {
        if (!c->visible() || c->owner || c->destroying) continue;
        if (c->style & WS_MAXIMIZE) { max = true; break; }
        const Rect r = c->window.offset(-w->client.left, -w->client.top);
        box = any ? box.unite(r) : r;
        any = true;
    }
    bool nh = false, nv = false;
    if (any && !max) {
        for (int i = 0; i < 2; i++) {   // one bar can make the other necessary
            if (!nh && horz && (box.left < view.left || box.right > view.right)) { nh = true; view.bottom -= kScrollSize; }
            if (!nv && vert && (box.top < view.top || box.bottom > view.bottom)) { nv = true; view.right -= kScrollSize; }
        }
    }
    auto apply = [&](int bar, bool need, int lo, int hi, int viewLen) {
        if (!need) { setScrollRange(h, bar, 0, 0, true); return; }
        // Position 0 is the leftmost point of content or view, whichever comes first.
        const int first = std::min(lo, 0), last = std::max(hi, viewLen);
        if (ScrollState* st = scrollState(h, bar)) st->page = viewLen;
        setScrollRange(h, bar, 0, std::max(1, last - first - viewLen), false);
        if (wnd(h)) setScrollPos(h, bar, -first, true);
    };
    if (horz) apply(SB_HORZ, nh, box.left, box.right, view.w());
    if (vert && wnd(h)) apply(SB_VERT, nv, box.top, box.bottom, view.h());
}

void scrollChildren(HWND16 h, u16 msg, u16 wp, u32 lp) {
    Wnd* w = wnd(h);
    if (!w || (msg != WM_HSCROLL && msg != WM_VSCROLL)) return;
    const bool vertical = msg == WM_VSCROLL;
    const int bar = vertical ? SB_VERT : SB_HORZ;
    ScrollState* st = scrollState(h, bar);
    if (!st) return;
    const int view = vertical ? w->client.h() : w->client.w(), line = captionHeight();
    int pos = st->pos;
    switch (wp) {
    case SB_LINEUP: pos -= line; break;
    case SB_LINEDOWN: pos += line; break;
    case SB_PAGEUP: pos -= view * 3 / 4; break;
    case SB_PAGEDOWN: pos += view * 3 / 4; break;
    case SB_THUMBPOSITION:
    case SB_THUMBTRACK: pos = s16(lo16(lp)); break;
    case SB_TOP: pos = st->min; break;
    case SB_BOTTOM: pos = st->max; break;
    default: return;
    }
    pos = std::clamp(pos, st->min, st->max);
    const int delta = st->pos - pos;
    if (!delta) return;
    setScrollPos(h, bar, pos, true);
    scrollWindow(h, vertical ? 0 : delta, vertical ? delta : 0, nullptr, nullptr, nullptr, true, true);
    if (wnd(h)) updateWindow(h);
}

// ==== API =========================================================================================
static u32 DefFrameProc16(HWND16 h, HWND16 client, u16 msg, u16 wp, u32 lp) { return defFrameProc(h, client, msg, wp, lp); }
static u32 DefMDIChildProc16(HWND16 h, u16 msg, u16 wp, u32 lp) { return defMdiChildProc(h, msg, wp, lp); }
static u16 TranslateMDISysAccel16(HWND16 client, FarPtr msg) {
    const Msg m = readMsg(msg);
    return translateAccel(client, m.message, m.wParam);
}
static u16 CascadeChildWindows16(HWND16 parent, u16 flags) {
    if (!parent) parent = desktop()->h;
    if (!wnd(parent)) return 0;
    cascade(parent, flags);
    return 1;
}
static u16 TileChildWindows16(HWND16 parent, u16 flags) {
    if (!parent) parent = desktop()->h;
    if (!wnd(parent)) return 0;
    tile(parent, flags);
    return 1;
}
static void CalcChildScroll16(HWND16 h, u16 bars) { calcChildScroll(h, bars); }
static void ScrollChildren16(HWND16 h, u16 msg, u16 wp, u32 lp) { scrollChildren(h, msg, wp, lp); }

void registerMdiApi(api::ModuleDef& m) {
    if (WndClass* c = registerBuiltinClass("MDICLIENT", 0, &clientProc, 0, IDC_ARROW)) c->hbrBackground = COLOR_APPWORKSPACE + 1;
    m.fn(198, "CASCADECHILDWINDOWS", &CascadeChildWindows16);
    m.fn(199, "TILECHILDWINDOWS", &TileChildWindows16);
    m.fn(445, "DEFFRAMEPROC", &DefFrameProc16);
    m.fn(447, "DEFMDICHILDPROC", &DefMDIChildProc16);
    m.fn(451, "TRANSLATEMDISYSACCEL", &TranslateMDISysAccel16);
    m.fn(462, "CALCCHILDSCROLL", &CalcChildScroll16);
    m.fn(463, "SCROLLCHILDREN", &ScrollChildren16);
}

}  // namespace user
