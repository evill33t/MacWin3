// DefWindowProc: default handling of every message, including frame hit testing, title bar buttons and the
// move/size loop of windows whose frame is drawn here (child windows and borderless popups).
#include <algorithm>

#include "user/wnd_private.h"

using namespace win16;

namespace user {
namespace {

inline Point unpack(u32 lp) { return {s16(lo16(lp)), s16(hi16(lp))}; }
inline u32 pack(Point p) { return make32(u16(s16(p.x)), u16(s16(p.y))); }

void quitAgain(const Msg& m) { callUserApi("POSTQUITMESSAGE", api::Args().w(m.wParam)); }

void showCursorId(u16 idc) { setCursorHandle(loadCursor(0, ResId(idc))); }

// ---- moving and sizing ---------------------------------------------------------------------------
u16 sizeCursor(u16 ht) {
    switch (ht) {
    case HTLEFT: case HTRIGHT: return IDC_SIZEWE;
    case HTTOP: case HTBOTTOM: return IDC_SIZENS;
    case HTTOPLEFT: case HTBOTTOMRIGHT: case HTGROWBOX: return IDC_SIZENWSE;
    case HTTOPRIGHT: case HTBOTTOMLEFT: return IDC_SIZENESW;
    default: return IDC_ARROW;
    }
}

Rect dragRect(const Rect& orig, u16 ht, int dx, int dy, const MinMax& mm) {
    if (ht == HTCAPTION) return orig.offset(dx, dy);
    Rect r = orig;
    const bool l = ht == HTLEFT || ht == HTTOPLEFT || ht == HTBOTTOMLEFT, rt = ht == HTRIGHT || ht == HTTOPRIGHT || ht == HTBOTTOMRIGHT;
    const bool t = ht == HTTOP || ht == HTTOPLEFT || ht == HTTOPRIGHT, b = ht == HTBOTTOM || ht == HTBOTTOMLEFT || ht == HTBOTTOMRIGHT;
    auto fit = [](int v, int lo, int hi) { return std::max(lo, std::min(v, std::max(lo, hi))); };
    if (l) r.left = r.right - fit(orig.w() - dx, mm.minTrack.x, mm.maxTrack.x);
    if (rt) r.right = r.left + fit(orig.w() + dx, mm.minTrack.x, mm.maxTrack.x);
    if (t) r.top = r.bottom - fit(orig.h() - dy, mm.minTrack.y, mm.maxTrack.y);
    if (b) r.bottom = r.top + fit(orig.h() + dy, mm.minTrack.y, mm.maxTrack.y);
    return r;
}

// Live drag of a window whose frame the host does not handle. ht is HTCAPTION for a move, else the edge.
void moveSizeLoop(HWND16 h, u16 ht, Point start, bool keyboard) {
    Wnd* w = wnd(h);
    if (!w || !w->visible() || (w->style & WS_MAXIMIZE)) return;
    const bool top = isTop(w);
    if ((w->style & WS_MINIMIZE) && (top || ht != HTCAPTION)) return;
    if (ht != HTCAPTION && !(w->style & WS_THICKFRAME) && !keyboard) return;
    if (top && hasNativeCaption(w) && keyboard) return;   // the host's own title bar does this
    const Rect orig = w->window;
    if (hasHook(WH_CBT)) {
        api::Scratch s(8);
        mem::wrRect(s, orig);
        if (callHooks(WH_CBT, HCBT_MOVESIZE, h, s.ptr().v) || !(w = wnd(h))) return;
    }
    MinMax mm = queryMinMax(w);
    if (!wnd(h)) return;
    sendMsg(h, WM_ENTERSIZEMOVE, 0, 0);
    if (!(w = wnd(h))) return;
    HWND16 oldCapture = setCapture(h);
    showCursorId(ht == HTCAPTION ? (keyboard ? IDC_SIZE : IDC_ARROW) : sizeCursor(ht));
    const HWND16 topH = topLevel(w)->h;

    int dx = 0, dy = 0;
    bool cancelled = false, moved = false;
    auto apply = [&] {
        Wnd* v = wnd(h);
        if (!v) return false;
        Rect r = dragRect(orig, ht, dx, dy, mm);
        if (r == v->window) return true;
        moved = true;
        Point p = toParent(v, {r.left, r.top});
        setWindowPos(h, 0, p.x, p.y, r.w(), r.h(), SWP_NOZORDER | SWP_NOACTIVATE | (ht == HTCAPTION ? SWP_NOSIZE : 0));
        if (Wnd* t = wnd(topH)) paintPending(t);
        return wnd(h) != nullptr;
    };
    for (;;) {
        Msg m;
        if (!getMsg(m, 0, 0, 0)) { quitAgain(m); cancelled = true; break; }
        if (!wnd(h)) return;
        if (capture() != h) break;   // somebody took the mouse away
        if (m.message == WM_MOUSEMOVE || m.message == WM_NCMOUSEMOVE) {
            Point p = m.pt;
            if (Wnd* v = wnd(h); v && !top && v->parent) {   // keep the grip inside the parent
                const Rect& c = v->parent->client;
                p.x = std::clamp(p.x, c.left, std::max(c.left, c.right - 1));
                p.y = std::clamp(p.y, c.top, std::max(c.top, c.bottom - 1));
            }
            if (keyboard && p == start) continue;
            dx = p.x - start.x;
            dy = p.y - start.y;
            if (!apply()) return;
        } else if (m.message == WM_LBUTTONUP || m.message == WM_NCLBUTTONUP || (keyboard && m.message == WM_LBUTTONDOWN)) {
            break;
        } else if (m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN) {
            const int step = keyState(VK_CONTROL) ? 1 : 8;
            bool go = true;
            switch (m.wParam) {
            case VK_ESCAPE: cancelled = true; break;
            case VK_RETURN: go = false; break;
            case VK_LEFT: dx -= step; break;
            case VK_RIGHT: dx += step; break;
            case VK_UP: dy -= step; break;
            case VK_DOWN: dy += step; break;
            default: continue;
            }
            if (cancelled || !go) break;
            if (!apply()) return;
        } else if (m.message >= WM_KEYFIRST && m.message <= WM_KEYLAST) {
            continue;
        } else if (m.message >= WM_MOUSEFIRST && m.message <= WM_MOUSELAST) {
            continue;
        } else {
            translateMsg(m);
            dispatchMsg(m);
            if (!wnd(h)) return;
        }
    }
    if (cancelled && moved) { dx = dy = 0; if (!apply()) return; }
    if (capture() == h) releaseCapture();
    if (oldCapture && oldCapture != h && wnd(oldCapture)) setCapture(oldCapture);
    w = wnd(h);
    if (w && moved && !cancelled && (w->style & WS_MINIMIZE)) {
        Point p = toParent(w, {w->window.left, w->window.top});
        priv(w).minPos = p;   // the user chose a place for this minimised window
    }
    if (w) sendMsg(h, WM_EXITSIZEMOVE, 0, 0);
}

// Presses a title bar button; true when the mouse was released on it.
bool trackButton(HWND16 h, u16 ht) {
    setCapture(h);
    bool inside = true;
    paintCaption(wnd(h), ht, true);
    for (;;) {
        Msg m;
        if (!getMsg(m, 0, 0, 0)) { quitAgain(m); inside = false; break; }
        Wnd* w = wnd(h);
        if (!w) return false;
        if (capture() != h) { inside = false; break; }
        if (m.message == WM_MOUSEMOVE || m.message == WM_LBUTTONUP) {
            const NcLayout l = ncLayout(w, w->window);
            const Rect& b = ht == HTSYSMENU ? l.closeBox : ht == HTMINBUTTON ? l.minBox : l.zoomBox;
            const bool now = b.contains(m.pt.x, m.pt.y);
            if (now != inside) { inside = now; paintCaption(w, ht, inside); }
            if (m.message == WM_LBUTTONUP) break;
        } else if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE) {
            inside = false;
            break;
        } else if (!(m.message >= WM_MOUSEFIRST && m.message <= WM_MOUSELAST)) {
            dispatchMsg(m);
        }
    }
    if (capture() == h) releaseCapture();
    if (Wnd* w = wnd(h)) paintCaption(w);
    return inside && wnd(h);
}

void popupSystemMenu(HWND16 h, Point at) {
    Wnd* w = wnd(h);
    if (!w || !(w->style & WS_SYSMENU)) return;
    HMENU16 m = systemMenu(w);
    if (m) trackMenu(h, m, m, 0, at, 0);
}

// Alt+letter. The menu bar belongs to the Mac, so the matching menu pops up at the top of the window.
void keyMenu(HWND16 h, u16 ch) {
    Wnd* w = wnd(h);
    if (!w || !ch) return;
    if (ch == ' ') { popupSystemMenu(h, {w->window.left, w->client.top}); return; }
    if (w->isChild()) { if (Wnd* t = topLevel(w); t != w) sendMsg(t->h, WM_SYSCOMMAND, SC_KEYMENU, ch); return; }
    if (!w->menu) { platform().beep(0); return; }
    u16 idx = menuMnemonicBar(w->menu, char(ch));
    if (idx == 0xFFFF) {
        u32 r = sendMsg(h, WM_MENUCHAR, ch, make32(0, w->menu));
        if (hi16(r) == 0) platform().beep(0);   // 1 = close quietly, 2 = item, neither needs more here
        return;
    }
    const HMENU16 bar = w->menu;
    const HMENU16 sub = u16(callUserApi("GETSUBMENU", api::Args().w(bar).w(idx)));
    const Point at{w->client.left + 8, w->client.top};
    if (sub) trackMenu(h, bar, sub, idx, at, 0);
    else {
        u16 id = u16(callUserApi("GETMENUITEMID", api::Args().w(bar).w(idx)));
        if (id && id != 0xFFFF) menuCommandFromAccel(w, bar, id, false);
    }
}

void nextWindow(HWND16 h, bool forward) {   // Alt+Esc order
    std::vector<HWND16> v;
    for (HWND16 x : childList(desktop())) {
        Wnd* c = wnd(x);
        if (c && c->visible() && c->enabled() && !c->owner) v.push_back(x);
    }
    if (v.size() < 2) return;
    auto it = std::find(v.begin(), v.end(), h);
    if (forward) {
        HWND16 n = it != v.end() && it + 1 != v.end() ? *(it + 1) : v.front();
        if (wnd(h)) setWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
        if (wnd(n)) activate(n, false);
    } else activate(v.back(), false);
}

void bringUp(Wnd* w) {
    if (!w) return;
    if (w->style & WS_MINIMIZE) postMsg(w->h, WM_SYSCOMMAND, SC_RESTORE, 0);
    else if (Wnd* p = wnd(w->lastPopup); p && p->visible() && p->enabled()) activate(p->h, false);
    else activate(w->h, false);
}

// "Switch To...", Ctrl+Esc: the program named in SYSTEM.INI, if there is one.
void taskList() {
    std::string file = kernel::profileString("boot", "taskman.exe", "taskman.exe", "system.ini");
    size_t cut = file.find_last_of("\\:") + 1;
    std::string name = text::upperStr(file.substr(cut, file.find('.', cut) - cut));
    for (HWND16 x : childList(desktop())) {
        Wnd* c = wnd(x);
        if (!c || !c->visible() || c->owner || !c->task || !c->task->module) continue;
        if (!text::icmp(c->task->module->name, name)) { bringUp(c); return; }
    }
    kernel::winExec(file, "", SW_SHOWNORMAL);
}

// Alt+F6: between a window and its modeless dialogs, such as Write's document and its Find or Header dialog.
void nextOwnedWindow(HWND16 h, bool forward) {
    auto root = [](Wnd* w) { while (w->owner) w = w->owner; return w; };
    Wnd* top = topLevel(wnd(h));
    if (!top) return;
    std::vector<HWND16> v;
    for (HWND16 x : childList(desktop())) {
        Wnd* c = wnd(x);
        if (c && c->visible() && c->enabled() && root(c) == root(top)) v.push_back(x);
    }
    std::sort(v.begin(), v.end());   // a fixed order: the Z order changes with every step
    auto it = std::find(v.begin(), v.end(), top->h);
    if (v.size() < 2 || it == v.end()) return;
    const size_t i = size_t(it - v.begin()), n = v.size();
    activate(v[(i + (forward ? 1 : n - 1)) % n], false);
}

// ---- WM_SYSCOMMAND -------------------------------------------------------------------------------
u32 sysCommand(HWND16 h, u16 wp, u32 lp) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (hasHook(WH_CBT) && callHooks(WH_CBT, HCBT_SYSCOMMAND, wp, lp)) return 0;
    const u16 low = wp & 0x0F;
    switch (wp & 0xFFF0) {
    case SC_MOVE:
        moveSizeLoop(h, HTCAPTION, low ? unpack(lp) : cursorPos(), !low);
        break;
    case SC_SIZE:
        if (low) moveSizeLoop(h, u16(HTSIZEFIRST + low - 1), unpack(lp), false);
        else moveSizeLoop(h, HTBOTTOMRIGHT, cursorPos(), true);
        break;
    case SC_MINIMIZE: showWindow(h, SW_MINIMIZE); break;
    case SC_MAXIMIZE: showWindow(h, SW_SHOWMAXIMIZED); break;
    case SC_RESTORE: showWindow(h, SW_RESTORE); break;
    case SC_CLOSE: sendMsg(h, WM_CLOSE, 0, 0); break;
    case SC_NEXTWINDOW: if (Wnd* t = topLevel(w)) nextWindow(t->h, true); break;
    case SC_PREVWINDOW: if (Wnd* t = topLevel(w)) nextWindow(t->h, false); break;
    case SC_VSCROLL: trackScrollBar(h, SB_VERT, unpack(lp)); break;
    case SC_HSCROLL: trackScrollBar(h, SB_HORZ, unpack(lp)); break;
    case SC_MOUSEMENU: {
        Point at{w->window.left, isTop(w) ? w->client.top : ncLayout(w, w->window).caption.bottom};
        if (w->isChild() && w->parent) { at.x = std::max(at.x, w->parent->client.left); at.y = std::max(at.y, w->parent->client.top); }   // maximised child
        popupSystemMenu(h, at);
        break;
    }
    case SC_KEYMENU: keyMenu(h, lo16(lp)); break;
    case SC_TASKLIST: taskList(); break;
    case SC_HOTKEY: bringUp(wnd(lo16(lp))); break;
    default: break;   // SC_SCREENSAVE: the Mac has its own
    }
    return 0;
}

// ---- mouse on the frame --------------------------------------------------------------------------
u32 ncButtonDown(HWND16 h, u16 ht, u32 lp, bool dbl) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    const u32 st = w->style;
    if (w->isChild() && (st & WS_CAPTION) == WS_CAPTION && ht != HTCAPTION && ht != HTSYSMENU && ht != HTMINBUTTON && ht != HTMAXBUTTON) {
        setWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);   // activates an MDI child
        if (!wnd(h)) return 0;
    }
    switch (ht) {
    case HTCAPTION:
        if (dbl) {
            if (st & (WS_MINIMIZE | WS_MAXIMIZE)) sendMsg(h, WM_SYSCOMMAND, SC_RESTORE, lp);
            else if (st & WS_MAXIMIZEBOX) sendMsg(h, WM_SYSCOMMAND, SC_MAXIMIZE, lp);
            return 0;
        }
        if (w->isChild()) setWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);
        else activate(h, true);
        if (wnd(h)) sendMsg(h, WM_SYSCOMMAND, SC_MOVE + HTCAPTION, lp);
        break;
    case HTSYSMENU:
        if (trackButton(h, ht)) sendMsg(h, WM_SYSCOMMAND, SC_CLOSE, lp);
        break;
    case HTMINBUTTON:
        if (trackButton(h, ht)) sendMsg(h, WM_SYSCOMMAND, st & WS_MINIMIZE ? SC_RESTORE : SC_MINIMIZE, lp);
        break;
    case HTMAXBUTTON:
        if (trackButton(h, ht)) sendMsg(h, WM_SYSCOMMAND, st & (WS_MINIMIZE | WS_MAXIMIZE) ? SC_RESTORE : SC_MAXIMIZE, lp);
        break;
    case HTVSCROLL: sendMsg(h, WM_SYSCOMMAND, SC_VSCROLL | HTVSCROLL, lp); break;
    case HTHSCROLL: sendMsg(h, WM_SYSCOMMAND, SC_HSCROLL | HTHSCROLL, lp); break;
    case HTGROWBOX: sendMsg(h, WM_SYSCOMMAND, SC_SIZE + (HTBOTTOMRIGHT - HTSIZEFIRST + 1), lp); break;
    default:
        if (ht >= HTSIZEFIRST && ht <= HTSIZELAST) sendMsg(h, WM_SYSCOMMAND, u16(SC_SIZE + (ht - HTSIZEFIRST + 1)), lp);
    }
    return 0;
}

u32 setCursorMsg(HWND16 h, u16 wp, u32 lp) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    const u16 ht = lo16(lp), msg = hi16(lp);
    if (ht != HTERROR && !(ht >= HTSIZEFIRST && ht <= HTSIZELAST) && w->isChild() && w->parent && w->parent != desktop()) {
        if (sendMsg(w->parent->h, WM_SETCURSOR, wp, lp) & 0xFFFF) return 1;   // the parent has chosen a cursor
        if (!(w = wnd(h))) return 0;
    }
    if (wp != h) return 0;
    if (ht == HTERROR) {
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN) platform().beep(0);
        showCursorId(IDC_ARROW);
        return 0;
    }
    if (ht == HTCLIENT) {
        if (w->cls && w->cls->hCursor) setCursorHandle(w->cls->hCursor);
        return 0;
    }
    if ((ht >= HTSIZEFIRST && ht <= HTSIZELAST) || ht == HTGROWBOX) { showCursorId(sizeCursor(ht)); return 1; }
    showCursorId(IDC_ARROW);
    return 0;
}

// Copies the title from CREATESTRUCT. A selector-less value is a resource ordinal, not a string.
std::string createText(FarPtr cs) {
    if (!cs || !mem::valid(cs, kSizeofCreateStruct)) return {};
    FarPtr p = mem::rdFar(cs + 22);
    return p.sel() && mem::valid(p) ? mem::str(p) : std::string();
}

}  // namespace

// The window that was active before the present one. Pressing the keys again goes back.
void switchWindow() {
    Wnd* a = topLevel(wnd(activeWindow()));
    while (a && a->owner) a = a->owner;
    for (HWND16 x : childList(desktop())) {
        Wnd* c = wnd(x);
        if (!c || c == a || c->owner || !c->visible()) continue;
        if (!c->enabled() && !(c->lastPopup && wnd(c->lastPopup))) continue;
        bringUp(c);
        return;
    }
}

void syncSystemMenu(HWND16 h) {
    Wnd* w = wnd(h);
    HMENU16 m = w ? systemMenu(w) : 0;
    if (!m) return;
    const u32 st = w->style;
    const bool mn = st & WS_MINIMIZE, mx = st & WS_MAXIMIZE;
    auto set = [m](u16 id, bool on) { callUserApi("ENABLEMENUITEM", api::Args().w(m).w(id).w(on ? MF_ENABLED : MF_GRAYED)); };
    set(SC_RESTORE, mn || mx);
    set(SC_MOVE, !mx);
    set(SC_SIZE, (st & WS_THICKFRAME) && !mn && !mx);
    set(SC_MINIMIZE, (st & WS_MINIMIZEBOX) && !mn);
    set(SC_MAXIMIZE, (st & WS_MAXIMIZEBOX) && !mx);
}

// Controls on a window of the program match COLOR_WINDOW, as on Windows, also when that window was made from a dialog
// template but has a window procedure of its own (Calculator): the program paints what is behind them. Only what
// DefDlgProc paints has the native window background.
u32 ctlColorDefault(HDC16 dc, u16 type, bool nativeDialog) {
    if (type == CTLCOLOR_SCROLLBAR) return gdi::sysColorBrush(COLOR_SCROLLBAR);
    const bool panel = nativeDialog && type != CTLCOLOR_EDIT && type != CTLCOLOR_LISTBOX;
    gdi::setBkColor(dc, gdi::sysColor(panel ? COLOR_BTNFACE : COLOR_WINDOW));
    gdi::setTextColor(dc, gdi::sysColor(panel ? COLOR_BTNTEXT : COLOR_WINDOWTEXT));
    return gdi::sysColorBrush(panel ? COLOR_BTNFACE : COLOR_WINDOW);
}

u32 defWindowProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    switch (msg) {
    case WM_NCCREATE:
        w->text = createText(FarPtr(lp));
        return 1;
    case WM_NCDESTROY:
        w->text.clear();
        return 0;
    case WM_GETTEXTLENGTH:
        return u32(std::min<size_t>(w->text.size(), 0xFFFE));
    case WM_GETTEXT:
        return wp && lp ? u32(mem::putStr(FarPtr(lp), w->text, wp)) : 0;
    case WM_SETTEXT:
        storeText(w, hi16(lp) ? mem::str(FarPtr(lp)) : std::string());
        if (!isTop(w)) paintCaption(w);
        return 1;

    // --- frame
    case WM_NCCALCSIZE: {
        FarPtr p(lp);
        mem::wrRect(p, calcClient(w, mem::rdRect(p)));
        const u16 cs = w->cls ? w->cls->style : 0;
        return wp ? ((cs & CS_HREDRAW ? WVR_HREDRAW : 0) | (cs & CS_VREDRAW ? WVR_VREDRAW : 0)) : 0;
    }
    case WM_NCHITTEST:
        return hitTest(w, unpack(lp));
    case WM_NCPAINT:
        paintNonClient(w);
        return 0;
    case WM_NCACTIVATE: {
        WndPriv& pv = priv(w);
        const bool on = wp != 0;
        if (pv.ncActive != on) {
            pv.ncActive = on;
            if (!isTop(w) && (w->style & WS_CAPTION) == WS_CAPTION && isVisibleDeep(w)) paintNonClient(w);
        }
        return 1;
    }
    case WM_NCLBUTTONDOWN: return ncButtonDown(h, wp, lp, false);
    case WM_NCLBUTTONDBLCLK: return ncButtonDown(h, wp, lp, true);
    case WM_NCRBUTTONDOWN:
        if (wp == HTCAPTION && !hasNativeCaption(w)) popupSystemMenu(h, unpack(lp));
        return 0;

    // --- painting
    case WM_PAINT: {
        PaintScope ps(h);
        return 0;
    }
    case WM_SYNCPAINT:
        syncErase(w);
        return 0;
    case WM_ERASEBKGND:
    case WM_ICONERASEBKGND:
        if (!classBrush(w)) return 0;
        eraseBackground(w, wp);
        return 1;
    case WM_SETREDRAW: {
        // Switches the visible bit without touching the screen: everything drawn meanwhile is clipped away.
        const u32 was = w->style;
        if (wp) w->style |= WS_VISIBLE; else w->style &= ~u32(WS_VISIBLE);
        if (was != w->style) {
            refreshDCs(topLevel(w));
            if (wp && isTop(w) && !priv(w).hostShown) showWindow(h, SW_SHOWNA);
        }
        return 0;
    }
    case WM_CTLCOLOR: {
        const u32 brush = ctlColorDefault(wp, hi16(lp), false);
        // Asked for its own background: that is what the default WM_ERASEBKGND uses.
        if (hi16(lp) == CTLCOLOR_DLG) if (HGDIOBJ16 b = classBrush(w)) return b;
        return brush;
    }
    case WM_QUERYDRAGICON:
        return w->cls ? (w->cls->hIcon ? w->cls->hIcon : w->cls->hCursor) : 0;

    // --- position and state
    case WM_WINDOWPOSCHANGING: {
        WindowPos p = readWindowPos(FarPtr(lp));
        const bool tiled = !(w->style & (WS_CHILD | WS_POPUP));
        if (!(p.flags & SWP_NOSIZE) && (tiled || (w->style & WS_THICKFRAME)) && !(w->style & WS_MINIMIZE)) {
            MinMax mm = queryMinMax(w);
            p.cx = std::max(mm.minTrack.x, std::min(p.cx, std::max(mm.minTrack.x, mm.maxTrack.x)));
            p.cy = std::max(mm.minTrack.y, std::min(p.cy, std::max(mm.minTrack.y, mm.maxTrack.y)));
            writeWindowPos(FarPtr(lp), p);
        }
        return 0;
    }
    case WM_WINDOWPOSCHANGED: {
        const u16 flags = mem::rd16(FarPtr(lp) + 12);
        if (!(flags & SWP_NOCLIENTMOVE)) {
            sendMsg(h, WM_MOVE, 0, pack(toParent(w, {w->client.left, w->client.top})));
            if (!(w = wnd(h))) return 0;
        }
        if (!(flags & SWP_NOCLIENTSIZE)) {
            const u16 type = w->style & WS_MINIMIZE ? SIZE_MINIMIZED : w->style & WS_MAXIMIZE ? SIZE_MAXIMIZED : SIZE_RESTORED;
            sendMsg(h, WM_SIZE, type, make32(u16(w->client.w()), u16(w->client.h())));
        }
        return 0;
    }
    case WM_SHOWWINDOW:
        // lParam != 0: the owner is being minimised or restored, or ShowOwnedPopups was called.
        if (lp && isTop(w) && bool(wp) != w->visible())
            setWindowPos(h, 0, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | (wp ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        return 0;
    case WM_ACTIVATE:
        if (wp && !(w->style & WS_MINIMIZE)) setFocus(h);
        return 0;
    case WM_MOUSEACTIVATE:
        if (w->isChild() && w->parent && w->parent != desktop())
            if (u32 r = sendMsg(w->parent->h, WM_MOUSEACTIVATE, wp, lp) & 0xFFFF) return r;
        return MA_ACTIVATE;
    case WM_SETCURSOR:
        return setCursorMsg(h, wp, lp);
    case WM_CANCELMODE:
        if (capture() == h) releaseCapture();
        endPopup(h);
        return 0;

    // --- commands
    case WM_SYSCOMMAND: return sysCommand(h, wp, lp);
    case WM_CLOSE:
        destroyWindow(h);
        return 0;
    case WM_QUERYOPEN:
    case WM_QUERYENDSESSION:
        return 1;
    case WM_SETHOTKEY: {
        // Program Manager gives the windows of an item its shortcut key. 2: another window has it as well.
        if (w->isChild()) return 0;
        bool taken = false;
        forEachTopLevel([&](Wnd* o) { taken = taken || (wp && o != w && o->hotKey == wp); });
        w->hotKey = wp;
        return taken ? 2 : 1;
    }
    case WM_GETHOTKEY:
        return w->hotKey;
    case WM_SYSKEYDOWN:
        if (wp == VK_F4 && (hi16(lp) & 0x2000)) {
            Wnd* t = topLevel(w);
            if (t && !(t->cls && (t->cls->style & CS_NOCLOSE))) postMsg(t->h, WM_SYSCOMMAND, SC_CLOSE, 0);
        } else if (wp == VK_F6 && (hi16(lp) & 0x2000)) {
            nextOwnedWindow(h, !keyState(VK_SHIFT));
        }
        return 0;
    case WM_SYSCHAR:
        if (!(hi16(lp) & 0x2000) && lp) return 0;   // F10 style messages carry no Alt
        if (wp == VK_RETURN && (w->style & WS_MINIMIZE)) { postMsg(h, WM_SYSCOMMAND, SC_RESTORE, 0); return 0; }
        if (wp == VK_TAB || wp == VK_ESCAPE || wp == VK_RETURN || wp < ' ') return 0;
        if (wp == ' ' && w->isChild() && w->parent && w->parent != desktop()) return sendMsg(w->parent->h, msg, wp, lp);
        if (Wnd* t = topLevel(w)) sendMsg(t->h, WM_SYSCOMMAND, SC_KEYMENU, wp);
        return 0;
    case WM_VKEYTOITEM:
    case WM_CHARTOITEM:
        return 0xFFFFFFFFu;
    default:
        return 0;
    }
}

static u32 DefWindowProc16(HWND16 h, u16 msg, u16 wp, u32 lp) { return defWindowProc(h, msg, wp, lp); }

void registerDefProcApi(api::ModuleDef& m) {
    m.fn(107, "DEFWINDOWPROC", &DefWindowProc16);
}

}  // namespace user
