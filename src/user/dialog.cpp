// Dialog manager: templates, modal loop, keyboard interface, DefDlgProc, message boxes.
#include "user/dialog.h"

#include <algorithm>
#include <cmath>

namespace user {
namespace {
constexpr const char* kDialogClass = "#32770";
constexpr int kDlgExtra = 30;                 // DLGWINDOWEXTRA
constexpr int kDefault = -32768;              // CW_USEDEFAULT as a signed word

struct DlgState {
    HWND16 h = 0;
    u16 defId = IDOK;
    s16 result = 0;
    bool ended = false, inited = false, modal = false;
    HWND16 owner = 0;                         // window disabled while this one is modal; 0 if it already was
    HWND16 savedFocus = 0;
    HGDIOBJ16 font = 0;                       // what WM_GETFONT reports
    HGDIOBJ16 ownFont = 0;                    // created from DS_SETFONT
    DlgUnits units;
    u16 editSeg = 0;                          // global handle: data segment for multi line edit controls
    NativeDlgProc native;
    ~DlgState() {
        if (ownFont) gdi::deleteObject(ownFont);
        if (editSeg) kernel::globalFree(editSeg);
    }
};
using StatePtr = std::shared_ptr<DlgState>;

// Gives the owner of a modal dialog back to the user, once.
void enableOwner(DlgState& st) {
    const HWND16 owner = std::exchange(st.owner, HWND16(0));
    if (wnd(owner)) enableWindow(owner, true);
}

StatePtr findState(HWND16 h) {
    Wnd* w = wnd(h);
    return w ? std::static_pointer_cast<DlgState>(w->dlg) : nullptr;
}
// Programs may also create dialog class windows with CreateWindow, or call DefDlgProc from their own class.
StatePtr ensureState(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return nullptr;
    if (!w->dlg) {
        auto s = std::make_shared<DlgState>();
        s->h = h;
        s->inited = true;
        w->dlg = s;
        if (w->extra.size() < size_t(kDlgExtra)) w->extra.resize(size_t(kDlgExtra), 0);
    }
    return std::static_pointer_cast<DlgState>(w->dlg);
}

u32 extraDword(const Wnd* w, size_t off) {
    u32 v = 0;
    if (w && w->extra.size() >= off + 4) std::memcpy(&v, w->extra.data() + off, 4);
    return v;
}
void setExtraDword(Wnd* w, size_t off, u32 v) {
    if (w && w->extra.size() >= off + 4) std::memcpy(w->extra.data() + off, &v, 4);
}

u32 codeOf(HWND16 h, u16 vk = 0) { return wnd(h) ? sendMsg(h, WM_GETDLGCODE, vk, 0) : 0; }
bool usable(const Wnd* w) { return w && w->visible() && w->enabled(); }

// The direct child of dlg that contains h.
Wnd* directChild(Wnd* dlg, HWND16 h) {
    Wnd* w = wnd(h);
    while (w && w->parent != dlg) w = w->parent;
    return w;
}
std::string controlText(HWND16 h) { return wnd(h) ? windowText(h) : std::string(); }

HWND16 nextTabItem(HWND16 dlg, HWND16 ctl, bool prev) {
    Wnd* d = wnd(dlg);
    if (!d) return 0;
    const std::vector<HWND16> list = childList(d);
    if (list.empty()) return 0;
    const int n = int(list.size());
    int i = prev ? 0 : n - 1;                 // before the first or after the last
    if (Wnd* c = ctl ? directChild(d, ctl) : nullptr) i = int(std::find(list.begin(), list.end(), c->h) - list.begin());
    for (int k = 0; k < n; k++) {
        i = prev ? (i + n - 1) % n : (i + 1) % n;
        Wnd* c = wnd(list[size_t(i)]);
        if (c && (c->style & WS_TABSTOP) && usable(c)) return c->h;
    }
    return ctl;
}

HWND16 nextGroupItem(HWND16 dlg, HWND16 ctl, bool prev) {
    Wnd* d = wnd(dlg);
    if (!d) return 0;
    const std::vector<HWND16> list = childList(d);
    if (list.empty()) return 0;
    const int n = int(list.size());
    int at = 0;
    if (Wnd* c = ctl ? directChild(d, ctl) : nullptr) at = int(std::find(list.begin(), list.end(), c->h) - list.begin());
    if (at >= n) at = 0;
    auto starts = [&](int i) { Wnd* c = wnd(list[size_t(i)]); return c && (c->style & WS_GROUP); };
    int a = at, b = at + 1;
    while (a > 0 && !starts(a)) a--;
    while (b < n && !starts(b)) b++;
    int i = at;
    for (int k = a; k < b; k++) {
        i = prev ? (i > a ? i - 1 : b - 1) : (i + 1 < b ? i + 1 : a);
        const HWND16 h = list[size_t(i)];
        if (usable(wnd(h)) && !(codeOf(h) & DLGC_STATIC) && wnd(h)) return h;
        if (!wnd(dlg)) return 0;
    }
    return ctl ? ctl : list[size_t(at)];
}

void focusControl(HWND16 ctl) {
    if (!wnd(ctl)) return;
    if (codeOf(ctl) & DLGC_HASSETSEL) sendMsg(ctl, EM_SETSEL, 1, make32(0, 0xFFFF));
    if (wnd(ctl)) setFocus(ctl);
}

// The button that Enter would press is drawn as the default button: the focused push button, otherwise
// the one named by DM_SETDEFID.
void updateDefault(HWND16 dlg, HWND16 focused) {
    Wnd* d = wnd(dlg);
    StatePtr st = findState(dlg);
    if (!d || !st) return;
    HWND16 target = 0;
    Wnd* f = focused ? wnd(focused) : nullptr;
    if (f && isDescendant(f, d) && (codeOf(focused) & (DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON))) target = focused;
    d = wnd(dlg);
    if (!target && d) if (Wnd* c = childFromId(d, st->defId)) target = c->h;
    if (!(d = wnd(dlg))) return;
    for (HWND16 c : childList(d)) {
        const u32 code = codeOf(c);
        if (c != target && (code & DLGC_DEFPUSHBUTTON)) sendMsg(c, BM_SETSTYLE, BS_PUSHBUTTON, 1);
        else if (c == target && (code & DLGC_UNDEFPUSHBUTTON)) sendMsg(c, BM_SETSTYLE, BS_DEFPUSHBUTTON, 1);
    }
    if (target && wnd(target) && wnd(dlg) && wnd(target)->parent != wnd(dlg) && (codeOf(target) & DLGC_UNDEFPUSHBUTTON))
        sendMsg(target, BM_SETSTYLE, BS_DEFPUSHBUTTON, 1);
}

void moveFocus(HWND16 dlg, HWND16 to) {
    focusControl(to);
    if (wnd(dlg)) updateDefault(dlg, focus());
}

void saveFocus(HWND16 h, DlgState& s) {
    Wnd* f = wnd(focus());
    Wnd* d = wnd(h);
    if (f && d && f != d && isDescendant(f, d)) s.savedFocus = f->h;
}
bool restoreFocus(HWND16 h, DlgState& s) {
    Wnd* d = wnd(h);
    Wnd* now = wnd(focus());
    if (now && d && now != d && isDescendant(now, d)) return true;
    for (HWND16 c : {s.savedFocus, d ? d->savedFocus : HWND16(0)}) {
        Wnd* f = wnd(c);
        if (f && f != d && isDescendant(f, d) && usable(f)) { setFocus(f->h); return true; }
    }
    return false;
}

void pressButton(HWND16 dlg, u16 id) {
    Wnd* d = wnd(dlg);
    Wnd* b = d ? childFromId(d, id) : nullptr;
    if (b && !b->enabled()) { platform().beep(0); return; }
    if (d) sendMsg(dlg, WM_COMMAND, id, make32(b ? b->h : u16(0), BN_CLICKED));
}

// ---- mnemonics -----------------------------------------------------------------------------------
u8 mnemonicOf(std::string_view s) {
    for (size_t i = 0; i + 1 < s.size(); i++) {
        if (s[i] != '&') continue;
        if (s[i + 1] == '&') { i++; continue; }
        return text::upper(u8(s[i + 1]));
    }
    return 0;
}
bool hasMnemonic(HWND16 h, u8 ch) {
    Wnd* w = wnd(h);
    if (!usable(w)) return false;
    const u32 style = w->style;
    const u32 code = codeOf(h);
    if (!(code & (DLGC_STATIC | DLGC_BUTTON))) return false;
    if ((code & DLGC_STATIC) && !(code & DLGC_BUTTON) && (style & SS_NOPREFIX) && (style & 15) != BS_GROUPBOX) return false;
    return mnemonicOf(controlText(h)) == ch;
}
bool doMnemonic(HWND16 dlg, HWND16 from, u8 ch) {
    ch = text::upper(ch);
    Wnd* d = wnd(dlg);
    if (!d || ch <= ' ') return false;
    const std::vector<HWND16> list = childList(d);
    const int n = int(list.size());
    int at = -1;
    if (Wnd* c = directChild(d, from)) at = int(std::find(list.begin(), list.end(), c->h) - list.begin());
    int hit = -1, hits = 0;
    for (int k = 1; k <= n; k++) {
        const int i = (at + k + n) % n;
        if (!hasMnemonic(list[size_t(i)], ch)) continue;
        if (hit < 0) hit = i;
        hits++;
    }
    if (hit < 0 || !wnd(dlg)) return false;
    HWND16 h = list[size_t(hit)];
    u32 code = codeOf(h);
    if (code & DLGC_STATIC) {
        // A label or group box stands for the next control that is not a label.
        HWND16 next = 0;
        for (int i = hit + 1; i < n; i++) {
            const HWND16 c = list[size_t(i)];
            if (usable(wnd(c)) && !(codeOf(c) & DLGC_STATIC)) { next = c; break; }
        }
        if (!next) return true;
        h = next;
        code = codeOf(h);
        // Entering a radio group goes to the chosen one.
        if (code & DLGC_RADIOBUTTON) {
            HWND16 r = h;
            for (int guard = 0; guard < n; guard++) {
                if (sendMsg(r, BM_GETCHECK, 0, 0)) { h = r; break; }
                r = nextGroupItem(dlg, r, false);
                if (r == h || !r) break;
            }
        }
        moveFocus(dlg, h);
        return true;
    }
    moveFocus(dlg, h);
    if (hits == 1 && wnd(h) && (code & DLGC_BUTTON)) {
        Wnd* w = wnd(h);
        const u32 center = make32(u16(w->client.w() / 2), u16(w->client.h() / 2));
        sendMsg(h, WM_LBUTTONDOWN, MK_LBUTTON, center);
        if (wnd(h)) sendMsg(h, WM_LBUTTONUP, 0, center);
    }
    return true;
}

bool isDialogMessageCore(HWND16 dlg, const Msg& m) {
    Wnd* d = wnd(dlg);
    Wnd* w = wnd(m.hwnd);
    if (!d || !w || !isDescendant(w, d)) return false;
    const HWND16 before = focus();
    switch (m.message) {
    case WM_KEYDOWN: {
        const bool shift = keyState(VK_SHIFT), ctrl = keyState(VK_CONTROL);
        const u32 code = codeOf(m.hwnd, m.wParam);
        if (!wnd(dlg)) return true;
        switch (m.wParam) {
        case VK_TAB:
            if (code & (DLGC_WANTTAB | DLGC_WANTALLKEYS)) {
                // Multi line fields keep Tab only outside dialogs; Ctrl+Tab inserts one.
                auto c = ctlPtr(m.hwnd);
                if (!c || c->kind != Ctl::Kind::Edit || ctrl) break;
            }
            setKeyboardCues(true);
            sendMsg(dlg, WM_NEXTDLGCTL, shift, 0);
            return true;
        case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN: {
            if (code & (DLGC_WANTARROWS | DLGC_WANTALLKEYS)) break;
            setKeyboardCues(true);
            const HWND16 to = nextGroupItem(dlg, m.hwnd, m.wParam == VK_LEFT || m.wParam == VK_UP);
            if (to && to != m.hwnd && wnd(to)) moveFocus(dlg, to);
            return true;
        }
        case VK_RETURN:
        case VK_EXECUTE: {
            if (code & DLGC_WANTALLKEYS) break;
            u16 id = IDOK;
            const HWND16 f = focus();
            Wnd* fw = wnd(f);
            if (fw && isDescendant(fw, wnd(dlg)) && (codeOf(f) & DLGC_DEFPUSHBUTTON) && wnd(f)) {
                id = wnd(f)->id;
            } else {
                const u32 def = sendMsg(dlg, DM_GETDEFID, 0, 0);
                if (hi16(def) == DC_HASDEFID) id = lo16(def);
            }
            pressButton(dlg, id);
            return true;
        }
        case VK_ESCAPE:
        case VK_CANCEL:
            if (code & DLGC_WANTALLKEYS) break;
            pressButton(dlg, IDCANCEL);
            return true;
        default: break;
        }
        break;
    }
    case WM_CHAR: {
        const u32 code = codeOf(m.hwnd, m.wParam);
        if (code & (DLGC_WANTCHARS | DLGC_WANTALLKEYS)) break;
        if (!wnd(dlg)) return true;
        if (m.wParam == VK_TAB || m.wParam == VK_RETURN || m.wParam == VK_ESCAPE) return true;
        if (doMnemonic(dlg, m.hwnd, u8(m.wParam))) { setKeyboardCues(true); return true; }
        if (m.wParam > ' ' && !(code & DLGC_BUTTON)) break;
        if (m.wParam > ' ') { platform().beep(0); return true; }
        break;
    }
    case WM_SYSCHAR:
        if (doMnemonic(dlg, m.hwnd, u8(m.wParam))) { setKeyboardCues(true); return true; }
        break;
    default: break;
    }
    translateMsg(m);
    dispatchMsg(m);
    // Clicking a control moves the default button like tabbing to it.
    const HWND16 after = focus();
    if (after != before && wnd(dlg) && wnd(after) && isDescendant(wnd(after), wnd(dlg)) && after != dlg) updateDefault(dlg, after);
    return true;
}

// ---- dialog window procedure ---------------------------------------------------------------------
u32 dialogDefault(HWND16 h, u16 msg, u16 wp, u32 lp) {
    StatePtr st = ensureState(h);
    Wnd* w = wnd(h);
    if (!w || !st) return 0;
    switch (msg) {
    case WM_ERASEBKGND: {
        const u16 br = u16(sendMsg(h, WM_CTLCOLOR, wp, make32(h, CTLCOLOR_DLG)));
        if (!(w = wnd(h))) return 1;
        gdi::fillRect(wp, {0, 0, w->client.w(), w->client.h()}, br ? br : gdi::sysColorBrush(COLOR_BTNFACE));
        return 1;
    }
    case WM_CTLCOLOR:
        return ctlColorDefault(wp, hi16(lp), true);
    case WM_INITDIALOG:
        return 0;
    case WM_SETFONT:
        st->font = wp;
        return 0;
    case WM_GETFONT:
        return st->font;
    case WM_SHOWWINDOW:
        if (!wp) saveFocus(h, *st);
        return defWindowProc(h, msg, wp, lp);
    case WM_ACTIVATE:
        if (Wnd* b = childFromId(w, st->defId)) invalidate(b->h, nullptr, false);   // accent colour follows activation
        if (!wp) { saveFocus(h, *st); return 0; }
        if (w->style & WS_MINIMIZE) return 0;
        if (st->inited && restoreFocus(h, *st)) return 0;
        return defWindowProc(h, msg, wp, lp);
    case WM_SETFOCUS:
        if (!st->inited || st->ended || restoreFocus(h, *st)) return 0;
        if (const HWND16 first = nextTabItem(h, 0, false)) moveFocus(h, first);
        return 0;
    case WM_CLOSE: {
        Wnd* b = childFromId(w, IDCANCEL);
        if (b && !b->enabled()) platform().beep(0);
        else postMsg(h, WM_COMMAND, IDCANCEL, make32(b ? b->h : u16(0), BN_CLICKED));
        return 0;
    }
    case WM_NEXTDLGCTL: {
        const HWND16 to = lo16(lp) ? HWND16(wp) : nextTabItem(h, focus(), wp != 0);
        if (to && wnd(to)) moveFocus(h, to);
        return 1;
    }
    case DM_GETDEFID:
        return st->defId ? make32(st->defId, DC_HASDEFID) : 0;
    case DM_SETDEFID:
        st->defId = wp;
        updateDefault(h, focus());
        return 1;
    case WM_LBUTTONDOWN:
    case WM_NCLBUTTONDOWN:
        setKeyboardCues(false);
        return defWindowProc(h, msg, wp, lp);
    default:
        return defWindowProc(h, msg, wp, lp);
    }
}

u32 defDlgProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    StatePtr st = ensureState(h);
    Wnd* w = wnd(h);
    if (!w || !st) return 0;
    setExtraDword(w, DWL_MSGRESULT, 0);
    const FarPtr proc(extraDword(w, DWL_DLGPROC));
    bool handled = false;
    u32 value = 0, nativeResult = 0;
    if (st->native) {
        handled = st->native(h, msg, wp, lp, nativeResult);
        value = handled;
    } else if (proc) {
        value = lo16(callProc(proc, h, msg, wp, lp));
        handled = value != 0;
    }
    if (!(w = wnd(h))) return nativeResult;
    if (!handled) return dialogDefault(h, msg, wp, lp);
    switch (msg) {
    case WM_CTLCOLOR: case WM_COMPAREITEM: case WM_VKEYTOITEM: case WM_CHARTOITEM: case WM_QUERYDRAGICON: case WM_INITDIALOG:
        // The answer is the return value of the dialog procedure itself.
        return st->native ? (msg == WM_INITDIALOG ? 1u : nativeResult) : u32(s32(s16(value)));
    default:
        return st->native ? nativeResult : extraDword(w, DWL_MSGRESULT);
    }
}

// ---- creation ------------------------------------------------------------------------------------
struct Request {
    HINST16 inst = 0;
    FarPtr base;                    // template in guest memory
    HWND16 owner = 0;
    FarPtr proc;
    NativeDlgProc native;
    u32 param = 0;
};

DlgUnits measureUnits(HGDIOBJ16 font) {
    DlgUnits u;
    Wnd* d = desktop();
    CtlDC dc(d ? d->h : HWND16(0), font);
    if (dc) { u.x = dialogUnitX(dc); u.y = std::max(1, gdi::fontInfo(dc).height); }
    return u;
}

Rect dialogPlace(const DlgTemplate& t, const DlgUnits& u, HWND16 owner, const Rect& outer) {
    const Rect area = platform().workArea();
    Wnd* o = wnd(owner);
    if (t.style & WS_CHILD) return Rect{0, 0, outer.w(), outer.h()}.offset(dlgScale(t.x, u.x, 4) + outer.left, dlgScale(t.y, u.y, 8) + outer.top);
    Point p;
    if (t.defaultX || (!t.x && !t.y)) {
        Wnd* top = o ? topLevel(o) : nullptr;
        const Rect over = top && top->visible() && !(top->style & WS_MINIMIZE) ? top->window : area;
        p.x = over.left + (over.w() - outer.w()) / 2;
        // Alerts and dialogs sit above the middle on the Mac.
        p.y = over.top + (over.h() - outer.h()) * 2 / 5;
    } else {
        p = {dlgScale(t.x, u.x, 4) + outer.left, dlgScale(t.y, u.y, 8) + outer.top};
        if (!(t.style & DS_ABSALIGN) && o) { p.x += o->client.left; p.y += o->client.top; }
    }
    p.x = std::max(area.left, std::min(p.x, area.right - outer.w()));
    p.y = std::max(area.top, std::min(p.y, area.bottom - outer.h()));
    return Rect{0, 0, outer.w(), outer.h()}.offset(p.x, p.y);
}

u16 editSegment(DlgState& s) {
    if (!s.editSeg) {
        s.editSeg = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 0xFFF0);
        const FarPtr p = s.editSeg ? kernel::globalLock(s.editSeg) : FarPtr();
        if (!p || !kernel::localInit(p.sel(), 16, 0xFFEE)) {
            if (s.editSeg) kernel::globalFree(s.editSeg);
            s.editSeg = 0;
            return 0;
        }
    }
    const FarPtr p = kernel::globalLock(s.editSeg);
    kernel::globalUnlock(s.editSeg);
    return p.sel();
}

HWND16 buildDialog(const Request& r, const DlgTemplate& t, bool modal, StatePtr* out) {
    if (r.owner && !wnd(r.owner)) return 0;
    auto st = std::make_shared<DlgState>();
    st->modal = modal;
    st->native = r.native;
    if (t.pt || (t.style & DS_SETFONT)) {
        const int px = std::max(1, (std::max(1, t.pt) * 96 + 36) / 72);
        st->ownFont = st->font = gdi::createFontIndirect(-px, 400, false, t.face.c_str());
        st->units = classicUnits(t.pt, t.face);
    }

    HMENU16 menu = 0;
    if (t.menu.isId || !t.menu.s.empty()) menu = loadMenu(r.inst, t.menu.isId ? ResId(t.menu.id) : ResId(text::upperStr(t.menu.s)));

    CreateParams p;
    p.className = t.cls.empty() ? kDialogClass : t.cls;
    p.title = t.title.s;
    p.style = t.style & ~WS_VISIBLE;
    p.exStyle = WS_EX_NOPARENTNOTIFY;
    if (t.style & DS_MODALFRAME) p.exStyle |= WS_EX_DLGMODALFRAME;
    p.hInst = r.inst;
    p.parent = r.owner;
    p.idOrMenu = menu;
    Rect outer{0, 0, dlgScale(t.cx, st->units.x, 4), dlgScale(t.cy, st->units.y, 8)};
    u32 frame = p.style;
    if (!(frame & (WS_CHILD | WS_POPUP))) frame |= WS_CAPTION;
    adjustRect(outer, frame, menu != 0, p.exStyle);
    const Rect at = dialogPlace(t, st->units, r.owner, outer);
    p.x = at.left;
    p.y = at.top;
    p.w = at.w();
    p.h = at.h();
    const HWND16 h = createWindow(p);
    Wnd* w = wnd(h);
    if (!w) {
        if (menu) destroyMenu(menu);
        return 0;
    }
    st->h = h;
    w->dlg = st;
    if (w->extra.size() < size_t(kDlgExtra)) w->extra.resize(size_t(kDlgExtra), 0);
    setExtraDword(w, DWL_DLGPROC, r.proc.v);
    if (st->font) sendMsg(h, WM_SETFONT, st->font, 0);
    if (t.style & DS_SYSMODAL) setWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    for (const DlgItemDef& d : t.items) {
        if (!wnd(h)) return 0;
        CreateParams c;
        const char* known = d.clsOrd ? dialogClassName(d.clsOrd) : nullptr;
        c.className = known ? known : d.cls;
        if (!d.clsOrd) c.classNamePtr = r.base + int(d.clsOff);
        if (!d.text.isId) c.title = d.text.s;
        if (d.text.isId || !d.text.s.empty()) c.titlePtr = r.base + int(d.text.off);
        c.style = d.style;
        if (!(c.style & WS_POPUP)) c.style |= WS_CHILD;
        c.exStyle = WS_EX_NOPARENTNOTIFY;
        c.x = dlgScale(d.x, st->units.x, 4);
        c.y = dlgScale(d.y, st->units.y, 8);
        c.w = dlgScale(d.cx, st->units.x, 4);
        c.h = dlgScale(d.cy, st->units.y, 8);
        c.parent = h;
        c.idOrMenu = d.id;
        c.hInst = r.inst;
        c.lpParam = r.base + int(d.dataOff);
        if (d.clsOrd == 0x81 || !text::icmp(c.className, "EDIT"))
            if ((d.style & ES_MULTILINE) && !(t.style & DS_LOCALEDIT)) if (const u16 seg = editSegment(*st)) c.hInst = seg;
        const HWND16 ctl = createWindow(c);
        if (!wnd(ctl)) {
            WARN("user", "dialog \"%s\": control class '%s' (id %u) could not be created", t.title.s.c_str(), c.className.c_str(), d.id);
            if (wnd(h)) destroyWindow(h);
            return 0;
        }
        if (st->font) sendMsg(ctl, WM_SETFONT, st->font, 0);
        if (codeOf(ctl) & DLGC_DEFPUSHBUTTON) st->defId = d.id;
    }
    if (!wnd(h)) return 0;

    // The program answers WM_INITDIALOG with TRUE when it left the focus to the dialog manager.
    const u32 want = sendMsg(h, WM_INITDIALOG, nextTabItem(h, 0, false), r.param);
    if (!wnd(h)) return 0;
    st->inited = true;
    if (out) *out = st;
    if (st->ended) return h;
    if (want) {
        const HWND16 first = nextTabItem(h, 0, false);
        if (first && wnd(first)) focusControl(first);
        else if (!((wnd(h)->style) & WS_CHILD)) setFocus(h);
    }
    if (!wnd(h)) return 0;
    updateDefault(h, focus());
    if (!wnd(h) || st->ended) return wnd(h) ? h : HWND16(0);
    if (t.style & WS_VISIBLE) {
        showWindow(h, SW_SHOW);
        if (wnd(h)) updateWindow(h);
    }
    return wnd(h) ? h : HWND16(0);
}

s16 runModal(HWND16 h, const StatePtr& st, u32 templateStyle) {
    Wnd* w = wnd(h);
    if (!w) return -1;
    HWND16 owner = w->owner ? w->owner->h : HWND16(0);
    if (owner && !st->ended && w->owner->enabled()) {
        st->owner = owner;                    // first: the program may end while it handles WM_ENABLE
        enableWindow(owner, false);
    }
    bool shown = (w = wnd(h)) && w->visible();
    while (!st->ended && wnd(h)) {
        Msg m;
        const bool got = peekMsg(m, 0, 0, 0, true);
        if (!got && (st->ended || !wnd(h))) break;
        // A dialog without WS_VISIBLE appears once its start-up messages are done. Paints and timers do
        // not count: a program that keeps them coming would never show it.
        if (!shown && (!got || m.message == WM_PAINT || m.message == WM_TIMER || m.message == WM_SYSTIMER)) {
            shown = true;
            showWindow(h, SW_SHOW);
            if (wnd(h)) updateWindow(h);
            if (!got) continue;
        }
        if (!got) {
            if (!(templateStyle & DS_NOIDLEMSG) && wnd(owner)) {
                sendMsg(owner, WM_ENTERIDLE, MSGF_DIALOGBOX, h);
                if (st->ended || !wnd(h)) break;
            }
            if (!getMsg(m, 0, 0, 0)) { requeueQuit(m.wParam); break; }
        } else if (m.message == WM_QUIT) {
            requeueQuit(m.wParam);
            break;
        }
        if (filterMessage(m, MSGF_DIALOGBOX)) continue;
        if (!isDialogMessageCore(h, m)) {
            translateMsg(m);
            dispatchMsg(m);
        }
    }
    enableOwner(*st);
    if (wnd(h)) destroyWindow(h);
    return st->ended ? st->result : s16(0);
}

s16 modalDialog(const Request& r, const u8* data, u32 size) {
    DlgTemplate t;
    if (!parseDialogTemplate(data, size, t)) return -1;
    if (r.owner && !wnd(r.owner)) return 0;
    cancelModes();
    StatePtr st;
    const HWND16 h = buildDialog(r, t, true, &st);
    if (!h || !st) return st && st->ended ? st->result : s16(-1);
    return runModal(h, st, t.style);
}
HWND16 modelessDialog(const Request& r, const u8* data, u32 size) {
    DlgTemplate t;
    return parseDialogTemplate(data, size, t) ? buildDialog(r, t, false, nullptr) : HWND16(0);
}

HINST16 instanceOr(HINST16 inst) { return inst ? inst : sched::cur() ? sched::cur()->hInst : HINST16(0); }

// Templates that live natively are copied, because programs get pointers into them (creation data).
template <class F> auto withGuestCopy(const u8* data, u32 size, F f) {
    size = std::min<u32>(size, 0xFFF0);
    api::Scratch copy(std::max<u32>(size, 1));
    std::memcpy(mem::ptr(copy, std::max<u32>(size, 1)), data, size);
    return f(copy.ptr());
}

// Template in guest memory; its size is what is left of the segment.
struct GuestTemplate {
    FarPtr p;
    const u8* data = nullptr;
    u32 size = 0;
    explicit GuestTemplate(FarPtr q) : p(q) {
        if (!q || !mem::valid(q, 18)) return;
        size = mem::desc(q.sel()).limit + 1 - q.off();
        size = std::min<u32>(size, 0x10000u - q.off());
        data = mem::ptr(q, size);
    }
};

// ---- message box ---------------------------------------------------------------------------------
struct BoxButton { u16 id; const char* label; };
const std::vector<BoxButton>& boxButtons(u16 type) {
    static const BoxButton ok{IDOK, "OK"}, cancel{IDCANCEL, "Cancel"}, abort{IDABORT, "&Abort"}, retry{IDRETRY, "&Retry"}, ignore{IDIGNORE, "&Ignore"},
        yes{IDYES, "&Yes"}, no{IDNO, "&No"};
    static const std::vector<BoxButton> sets[] = {{ok}, {ok, cancel}, {abort, retry, ignore}, {yes, no, cancel}, {yes, no}, {retry, cancel}};
    const u16 t = type & MB_TYPEMASK;
    return sets[t < 6 ? t : 0];
}

// Message box made of ordinary controls, for platforms without a native one and for SysErrorBox.
s16 emulatedBox(HWND16 owner, const std::string& text, const std::string& title, u16 icon, const std::vector<BoxButton>& buttons, size_t def, bool topmost) {
    constexpr u16 kIcon = 20, kText = 0xFFFF;
    constexpr int kMargin = 20, kGap = 12, kMinButton = 78, kButtonH = 28;
    if (def >= buttons.size()) def = 0;
    DlgBuilder b(title, 0, 0, 100, 60, WS_POPUP | WS_CAPTION | WS_VISIBLE | DS_MODALFRAME | (topmost ? DS_SYSMODAL : 0u) | (buttons.size() == 1 || std::any_of(buttons.begin(), buttons.end(), [](const BoxButton& x) { return x.id == IDCANCEL; }) ? WS_SYSMENU : 0u));
    b.font(8, "MS Sans Serif");
    if (icon) b.item("STATIC", "", kIcon, 0, 0, 10, 10, SS_ICON | WS_GROUP);
    b.item("STATIC", "", kText, 0, 0, 10, 10, SS_LEFT | SS_NOPREFIX | WS_GROUP);
    for (size_t i = 0; i < buttons.size(); i++)
        b.item("BUTTON", buttons[i].label, buttons[i].id, 0, 0, 10, 10, (i == def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON) | WS_TABSTOP | (i ? 0u : WS_GROUP));
    const bool hasCancel = std::any_of(buttons.begin(), buttons.end(), [](const BoxButton& x) { return x.id == IDCANCEL; });
    return dialogBoxNative(b.build(), owner, [&](HWND16 dlg, u16 msg, u16 wp, u32, u32&) {
        if (msg == WM_INITDIALOG) {
            Wnd* w = wnd(dlg);
            const StatePtr st = findState(dlg);
            Rect tr{0, 0, 380, 0};
            std::vector<int> widths;
            {
                CtlDC dc(dlg, st->font);
                gdi::drawText(dc, text, tr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
                for (const BoxButton& x : buttons) {
                    int tw = 0, th = 0;
                    gdi::textExtent(dc, x.label, tw, th);
                    widths.push_back(std::max(kMinButton, tw + 32));
                }
            }
            int bw = kGap * int(widths.size() - 1);
            for (int x : widths) bw += x;
            const int left = kMargin + (icon ? 32 + 14 : 0);
            const int cw = std::max({left + tr.w() + kMargin, bw + 2 * kMargin, 240});
            const int bodyH = std::max(tr.h(), icon ? 32 : 0), ch = kMargin + bodyH + 18 + kButtonH + 16;
            if (Wnd* c = icon ? childFromId(w, kIcon) : nullptr) {
                const HWND16 hc = c->h;
                sendMsg(hc, STM_SETICON, loadIcon(0, ResId(icon)), 0);
                setWindowPos(hc, 0, kMargin, kMargin, 32, 32, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (Wnd* c = childFromId(wnd(dlg), kText)) {
                const HWND16 hc = c->h;
                setWindowPos(hc, 0, left, kMargin + (bodyH - tr.h()) / 2, tr.w() + 4, tr.h(), SWP_NOZORDER | SWP_NOACTIVATE);
                setWindowText(hc, text);
            }
            // The default action stands at the right end, Cancel next to it.
            std::vector<size_t> order;
            for (size_t i = 0; i < buttons.size(); i++) if (i != def) order.push_back(i);
            std::stable_partition(order.begin(), order.end(), [&](size_t i) { return buttons[i].id != IDCANCEL; });
            order.push_back(def);
            int x = cw - kMargin - bw;
            for (size_t i : order) {
                if (Wnd* c = childFromId(wnd(dlg), buttons[i].id)) setWindowPos(c->h, 0, x, ch - 16 - kButtonH, widths[i], kButtonH, SWP_NOZORDER | SWP_NOACTIVATE);
                x += widths[i] + kGap;
            }
            w = wnd(dlg);
            Rect outer{0, 0, cw, ch};
            adjustRect(outer, w->style, false, w->exStyle);
            DlgTemplate t;
            t.style = w->style;
            const Rect at = dialogPlace(t, st->units, owner, outer);
            setWindowPos(dlg, 0, at.left, at.top, at.w(), at.h(), SWP_NOZORDER | SWP_NOACTIVATE);
            if (Wnd* c = childFromId(wnd(dlg), buttons[def].id)) focusControl(c->h);
            return false;
        }
        if (msg == WM_COMMAND) {
            u16 id = wp;
            if (id == IDCANCEL && !hasCancel) {
                if (buttons.size() != 1) return true;
                id = buttons[0].id;
            }
            if (id == IDOK && !std::any_of(buttons.begin(), buttons.end(), [](const BoxButton& x) { return x.id == IDOK; })) return true;
            for (const BoxButton& x : buttons) if (x.id == id) endDialog(dlg, s16(id));
            return true;
        }
        return false;
    });
}
}  // namespace

// ---- templates -----------------------------------------------------------------------------------
const char* dialogClassName(u8 ordinal) {
    static const char* const names[] = {"BUTTON", "EDIT", "STATIC", "LISTBOX", "SCROLLBAR", "COMBOBOX"};
    return ordinal >= 0x80 && ordinal <= 0x85 ? names[ordinal - 0x80] : nullptr;
}

bool parseDialogTemplate(const u8* data, u32 size, DlgTemplate& t) {
    if (!data || size < 16) return false;
    u32 pos = 0;
    bool ok = true;
    auto need = [&](u32 n) { if (pos + n > size) { ok = false; return false; } return true; };
    auto b8 = [&]() -> u8 { return need(1) ? data[pos++] : u8(0); };
    auto b16 = [&]() -> u16 { if (!need(2)) return 0; const u16 v = u16(data[pos] | data[pos + 1] << 8); pos += 2; return v; };
    auto b32 = [&]() -> u32 { const u32 lo = b16(); return lo | u32(b16()) << 16; };
    auto sz = [&]() {
        const void* e = std::memchr(data + pos, 0, size - pos);
        if (!e) { ok = false; pos = size; return std::string(); }
        std::string s(reinterpret_cast<const char*>(data + pos));
        pos += u32(s.size()) + 1;
        return s;
    };
    auto name = [&]() {
        DlgText n;
        n.off = pos;
        if (pos < size && data[pos] == 0xFF) { pos++; n.isId = true; n.id = b16(); }
        else n.s = sz();
        return n;
    };
    t = {};
    t.style = b32();
    const int count = b8();
    t.x = s16(b16());
    t.y = s16(b16());
    t.cx = s16(b16());
    t.cy = s16(b16());
    t.defaultX = t.x == kDefault;
    t.defaultCx = t.cx == kDefault;
    if (t.defaultX) t.x = t.y = 0;
    if (t.defaultCx) t.cx = t.cy = 0;
    if (t.y == kDefault) t.y = 0;
    t.menu = name();
    t.clsOff = pos;
    t.cls = sz();
    t.title = name();
    if (t.style & DS_SETFONT) { t.pt = s16(b16()); t.face = sz(); }
    for (int i = 0; ok && i < count; i++) {
        DlgItemDef d;
        d.x = s16(b16());
        d.y = s16(b16());
        d.cx = s16(b16());
        d.cy = s16(b16());
        d.id = b16();
        d.style = b32();
        d.clsOff = pos;
        if (pos < size && (data[pos] & 0x80)) d.clsOrd = b8();
        else d.cls = sz();
        d.text = name();
        const u8 extra = b8();
        d.dataOff = pos;
        pos += extra;
        if (pos > size) ok = false;
        if (ok) t.items.push_back(std::move(d));
    }
    return ok;
}

int dlgScale(int v, int base, int div) {
    const int p = v * base, half = div / 2;
    return p >= 0 ? (p + half) / div : -((-p + half) / div);
}

DlgUnits classicUnits(int pt, const std::string& face) {
    // Layouts were drawn for bold bitmap fonts at 96 dpi. The sans serif sizes used by nearly every
    // program have well known metrics; anything else is measured.
    const std::string f = text::upperStr(face);
    if (f == "HELV" || f == "MS SANS SERIF" || f == "MS SHELL DLG")
        switch (pt) {
        case 8: return {7, 13};
        case 10: return {8, 16};
        case 12: return {10, 20};
        case 14: return {12, 24};
        default: break;
        }
    if (f == "SYSTEM") return {8, 16};
    const HGDIOBJ16 bold = gdi::createFontIndirect(-std::max(1, (std::max(1, pt) * 96 + 36) / 72), 700, false, face.c_str());
    const DlgUnits u = measureUnits(bold);
    if (bold) gdi::deleteObject(bold);
    return u;
}

DlgBuilder::DlgBuilder(std::string title, int x, int y, int w, int h, u32 style) : title_(std::move(title)), x_(x), y_(y), w_(w), h_(h), style_(style) {}
DlgBuilder& DlgBuilder::font(int pt, std::string face) { pt_ = pt; face_ = std::move(face); return *this; }
DlgBuilder& DlgBuilder::item(std::string cls, std::string text, u16 id, int x, int y, int w, int h, u32 style) {
    items_.push_back({std::move(cls), std::move(text), id, x, y, w, h, style | WS_CHILD | WS_VISIBLE});
    return *this;
}
std::vector<u8> DlgBuilder::build() const {
    std::vector<u8> o;
    auto w8 = [&](int v) { o.push_back(u8(v)); };
    auto w16 = [&](int v) { w8(v & 0xFF); w8((v >> 8) & 0xFF); };
    auto w32 = [&](u32 v) { w16(int(v & 0xFFFF)); w16(int(v >> 16)); };
    auto str = [&](const std::string& s) { o.insert(o.end(), s.begin(), s.end()); w8(0); };
    w32(pt_ ? style_ | DS_SETFONT : style_ & ~DS_SETFONT);
    w8(int(std::min<size_t>(items_.size(), 255)));
    w16(x_); w16(y_); w16(w_); w16(h_);
    w8(0);                                    // no menu
    w8(0);                                    // standard class
    str(title_);
    if (pt_) { w16(pt_); str(face_); }
    for (size_t i = 0; i < std::min<size_t>(items_.size(), 255); i++) {
        const It& it = items_[i];
        w16(it.x); w16(it.y); w16(it.w); w16(it.h);
        w16(it.id);
        w32(it.style);
        u8 ord = 0;
        for (u8 c = 0x80; c <= 0x85; c++) if (!text::icmp(dialogClassName(c), it.cls)) ord = c;
        if (ord) w8(ord); else str(it.cls);
        str(it.text);
        w8(0);
    }
    return o;
}

// ---- interface for other modules -----------------------------------------------------------------
bool isDialogMessage(HWND16 dlg, const Msg& m) {
    Wnd* d = wnd(dlg);
    Wnd* w = wnd(m.hwnd);
    if (!d || !w || !isDescendant(w, d)) return false;
    if (filterMessage(m, MSGF_DIALOGBOX)) return true;
    return isDialogMessageCore(dlg, m);
}

HWND16 createDialog(HINST16 inst, const u8* tmpl, u32 size, HWND16 owner, FarPtr dlgProc, u32 initParam) {
    if (!tmpl || !size) return 0;
    return withGuestCopy(tmpl, size, [&](FarPtr base) { return modelessDialog({instanceOr(inst), base, owner, dlgProc, {}, initParam}, tmpl, size); });
}
s16 dialogBox(HINST16 inst, const u8* tmpl, u32 size, HWND16 owner, FarPtr dlgProc, u32 initParam) {
    if (!tmpl || !size) return -1;
    return withGuestCopy(tmpl, size, [&](FarPtr base) { return modalDialog({instanceOr(inst), base, owner, dlgProc, {}, initParam}, tmpl, size); });
}
s16 dialogBoxNative(const std::vector<u8>& tmpl, HWND16 owner, NativeDlgProc proc) {
    if (tmpl.empty()) return -1;
    // The procedure uses variables of the caller. A fault or a Throw in a message filter leaves the caller while the
    // window is still there, and the window goes on to receive messages.
    const auto live = std::make_shared<NativeDlgProc>(std::move(proc));
    struct Forget { NativeDlgProc& p; ~Forget() { p = nullptr; } } forget{*live};
    const NativeDlgProc whileOpen = [live](HWND16 dlg, u16 msg, u16 wp, u32 lp, u32& result) { return *live && (*live)(dlg, msg, wp, lp, result); };
    return withGuestCopy(tmpl.data(), u32(tmpl.size()), [&](FarPtr base) {
        return modalDialog({instanceOr(0), base, owner, FarPtr(), whileOpen, 0}, tmpl.data(), u32(tmpl.size()));
    });
}

void dialogGoing(HWND16 h) {
    const StatePtr st = findState(h);
    const Wnd* owner = st ? wnd(st->owner) : nullptr;
    // The normal way is EndDialog. This is for a program that ends inside its dialog, or has left it with Throw. The
    // windows of a task that ends go as well and need not become active in between.
    if (owner && !(owner->task && owner->task->ending)) enableOwner(*st);
}

void endDialog(HWND16 dlg, s16 result) {
    Wnd* w = wnd(dlg);
    StatePtr st = findState(dlg);
    if (!w || !st) return;
    st->result = result;
    if (st->ended) return;
    st->ended = true;
    // The owner must be able to take the activation before the dialog goes away.
    enableOwner(*st);
    if (wnd(dlg)) showWindow(dlg, SW_HIDE);
    if ((w = wnd(dlg)) && w->task != sched::cur()) postMsg(dlg, WM_NULL, 0, 0);
}

s16 messageBox(HWND16 owner, std::string_view text, std::string_view title, u16 type) {
    if (owner && !wnd(owner)) return 0;
    cancelModes();
    // On Windows the box's own message loop paints whatever is still pending behind it.
    Task* me = sched::cur();
    forEachTopLevel([&](Wnd* t) { if (t->task == me && t->visible()) paintPending(t); });
    flushPresents();
    Wnd* o = wnd(owner);
    Wnd* top = o ? topLevel(o) : nullptr;
    MessageBoxReq r;
    r.owner = top && top->visible() ? top->host : 0;
    r.title = text::toUtf8(title);
    r.text = text::toUtf8(text);
    r.type = type;
    if (platform().messageBox(r)) return s16(r.result);
    static constexpr u16 kIcons[] = {0, IDI_HAND, IDI_QUESTION, IDI_EXCLAMATION, IDI_ASTERISK};
    const size_t icon = (type & MB_ICONMASK) >> 4;
    if (type & MB_ICONMASK) platform().beep(type & MB_ICONMASK);
    const s16 res = emulatedBox(owner, std::string(text), std::string(title), icon < 5 ? kIcons[icon] : u16(0), boxButtons(type),
                                (type & MB_DEFMASK) >> 8, (type & MB_MODEMASK) == MB_SYSTEMMODAL);
    return res < 0 ? s16(0) : res;
}

// ---- exported functions --------------------------------------------------------------------------
namespace {
std::string strArg(FarPtr p) { return p ? mem::str(p) : std::string(); }
Wnd* dlgItem(HWND16 dlg, s16 id) { Wnd* d = wnd(dlg); return d ? childFromId(d, u16(id)) : nullptr; }

s16 MessageBox16(HWND16 owner, FarPtr text, FarPtr title, u16 type) {
    return messageBox(owner, strArg(text), title ? mem::str(title) : std::string("Error"), type);
}

s16 DialogBoxParam16(HINST16 inst, FarPtr name, HWND16 owner, FarPtr proc, u32 param) {
    const ResId id = ResId::fromGuest(name);
    const kernel::ResView v = kernel::findResource(inst, ::RT_DIALOG, id);
    if (!v) { WARN("user", "DialogBox: template %s not found", id.debug().c_str()); return -1; }
    return dialogBox(inst, v.data, v.size, owner, proc, param);
}
s16 DialogBox16(HINST16 inst, FarPtr name, HWND16 owner, FarPtr proc) { return DialogBoxParam16(inst, name, owner, proc, 0); }
u16 CreateDialogParam16(HINST16 inst, FarPtr name, HWND16 owner, FarPtr proc, u32 param) {
    const ResId id = ResId::fromGuest(name);
    const kernel::ResView v = kernel::findResource(inst, ::RT_DIALOG, id);
    if (!v) { WARN("user", "CreateDialog: template %s not found", id.debug().c_str()); return 0; }
    return createDialog(inst, v.data, v.size, owner, proc, param);
}
u16 CreateDialog16(HINST16 inst, FarPtr name, HWND16 owner, FarPtr proc) { return CreateDialogParam16(inst, name, owner, proc, 0); }
u16 CreateDialogIndirectParam16(HINST16 inst, FarPtr tmpl, HWND16 owner, FarPtr proc, u32 param) {
    const GuestTemplate t(tmpl);
    return t.data ? modelessDialog({instanceOr(inst), t.p, owner, proc, {}, param}, t.data, t.size) : HWND16(0);
}
u16 CreateDialogIndirect16(HINST16 inst, FarPtr tmpl, HWND16 owner, FarPtr proc) { return CreateDialogIndirectParam16(inst, tmpl, owner, proc, 0); }
s16 DialogBoxIndirectParam16(HINST16 inst, u16 hTmpl, HWND16 owner, FarPtr proc, u32 param) {
    const FarPtr p = kernel::globalLock(hTmpl);
    if (!p) return -1;
    const GuestTemplate t(p);
    const s16 r = t.data ? modalDialog({instanceOr(inst), t.p, owner, proc, {}, param}, t.data, t.size) : s16(-1);
    kernel::globalUnlock(hTmpl);
    return r;
}
s16 DialogBoxIndirect16(HINST16 inst, u16 hTmpl, HWND16 owner, FarPtr proc) { return DialogBoxIndirectParam16(inst, hTmpl, owner, proc, 0); }
void EndDialog16(HWND16 dlg, s16 result) { endDialog(dlg, result); }
u16 IsDialogMessage16(HWND16 dlg, FarPtr msg) { return msg && wnd(dlg) && isDialogMessage(dlg, readMsg(msg)); }
u32 DefDlgProc16(HWND16 h, u16 msg, u16 wp, u32 lp) { return defDlgProc(h, msg, wp, lp); }

u16 GetDlgItem16(HWND16 dlg, s16 id) { Wnd* c = dlgItem(dlg, id); return c ? c->h : u16(0); }
u16 GetDlgCtrlID16(HWND16 h) { Wnd* w = wnd(h); return w && w->isChild() ? w->id : u16(0); }
void SetDlgItemText16(HWND16 dlg, s16 id, FarPtr s) { if (Wnd* c = dlgItem(dlg, id)) sendMsg(c->h, WM_SETTEXT, 0, s.v); }
s16 GetDlgItemText16(HWND16 dlg, s16 id, FarPtr buf, s16 cap) {
    if (!buf || cap <= 0) return 0;
    if (Wnd* c = dlgItem(dlg, id)) return s16(sendMsg(c->h, WM_GETTEXT, u16(cap), buf.v));
    mem::wr8(buf, 0);
    return 0;
}
void SetDlgItemInt16(HWND16 dlg, s16 id, u16 value, u16 isSigned) {
    if (Wnd* c = dlgItem(dlg, id)) setWindowText(c->h, std::to_string(isSigned ? int(s16(value)) : int(value)));
}
u16 GetDlgItemInt16(HWND16 dlg, s16 id, FarPtr translated, u16 isSigned) {
    if (translated) mem::wr16(translated, 0);
    Wnd* c = dlgItem(dlg, id);
    if (!c) return 0;
    const std::string s = windowText(c->h);
    size_t i = s.find_first_not_of(" \t");
    if (i == std::string::npos) return 0;
    bool neg = false;
    if (isSigned && s[i] == '-') { neg = true; i++; }
    if (i >= s.size()) return 0;
    // Translation stops at the first character that is no digit ("12 pt"). That counts as an error, but the value up to
    // there is returned: programs that pass no flag get their 12.
    long v = 0;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; i++) {
        v = v * 10 + (s[i] - '0');
        if (v > (isSigned ? (neg ? 32768 : 32767) : 65535)) return 0;
    }
    if (translated && i == s.size()) mem::wr16(translated, 1);
    return u16(neg ? -v : v);
}
u32 SendDlgItemMessage16(HWND16 dlg, s16 id, u16 msg, u16 wp, u32 lp) { Wnd* c = dlgItem(dlg, id); return c ? sendMsg(c->h, msg, wp, lp) : 0; }
void CheckDlgButton16(HWND16 dlg, s16 id, u16 check) { if (Wnd* c = dlgItem(dlg, id)) sendMsg(c->h, BM_SETCHECK, check, 0); }
u16 IsDlgButtonChecked16(HWND16 dlg, s16 id) { Wnd* c = dlgItem(dlg, id); return c ? u16(sendMsg(c->h, BM_GETCHECK, 0, 0)) : u16(0); }
void CheckRadioButton16(HWND16 dlg, s16 first, s16 last, s16 check) {
    Wnd* d = wnd(dlg);
    if (!d) return;
    for (HWND16 h : childList(d)) {
        Wnd* c = wnd(h);
        if (!c || c->id < u16(first) || c->id > u16(last)) continue;
        sendMsg(h, BM_SETCHECK, c->id == u16(check), 0);
    }
}
u16 GetNextDlgGroupItem16(HWND16 dlg, HWND16 ctl, u16 prev) { return nextGroupItem(dlg, ctl, prev != 0); }
u16 GetNextDlgTabItem16(HWND16 dlg, HWND16 ctl, u16 prev) { return nextTabItem(dlg, ctl, prev != 0); }
void MapDialogRect16(HWND16 dlg, FarPtr rc) {
    if (!rc) return;
    const StatePtr st = findState(dlg);
    const DlgUnits u = st ? st->units : DlgUnits{};
    const Rect r = mem::rdRect(rc);
    mem::wrRect(rc, {dlgScale(r.left, u.x, 4), dlgScale(r.top, u.y, 8), dlgScale(r.right, u.x, 4), dlgScale(r.bottom, u.y, 8)});
}

s16 DlgDirList16(HWND16 dlg, FarPtr spec, s16 list, s16 stat, u16 attrs) { return s16(dlgDirList(dlg, spec, u16(list), u16(stat), attrs, false)); }
s16 DlgDirListCombo16(HWND16 dlg, FarPtr spec, s16 list, s16 stat, u16 attrs) { return s16(dlgDirList(dlg, spec, u16(list), u16(stat), attrs, true)); }
u16 DlgDirSelect16(HWND16 dlg, FarPtr out, s16 list) { return dlgDirSelect(dlg, out, 128, u16(list), false); }
u16 DlgDirSelectCombo16(HWND16 dlg, FarPtr out, s16 list) { return dlgDirSelect(dlg, out, 128, u16(list), true); }
u16 DlgDirSelectEx16(HWND16 dlg, FarPtr out, s16 cap, s16 list) { return cap > 0 && dlgDirSelect(dlg, out, u16(cap), u16(list), false); }
u16 DlgDirSelectComboEx16(HWND16 dlg, FarPtr out, s16 cap, s16 list) { return cap > 0 && dlgDirSelect(dlg, out, u16(cap), u16(list), true); }

s16 SysErrorBox16(FarPtr text, FarPtr title, u16 b1, u16 b2, u16 b3) {
    // SEB_* button numbers in the order OK, Cancel, Yes, No, Retry, Abort, Ignore, Close.
    static constexpr BoxButton kAll[] = {{0, ""}, {IDOK, "OK"}, {IDCANCEL, "Cancel"}, {IDYES, "&Yes"}, {IDNO, "&No"}, {IDRETRY, "&Retry"}, {IDABORT, "&Abort"}, {IDIGNORE, "&Ignore"},
                                         {8, "&Close"}};
    std::vector<BoxButton> buttons;
    std::vector<s16> position;
    size_t def = 0;
    const u16 given[] = {b1, b2, b3};
    for (s16 i = 0; i < 3; i++) {
        const u16 n = given[i] & 0xFF;
        if (!n || n >= std::size(kAll)) continue;
        if (given[i] & 0x8000) def = buttons.size();
        buttons.push_back(kAll[n]);
        position.push_back(s16(i + 1));
    }
    if (buttons.empty()) return 0;
    const std::string t = strArg(text), c = strArg(title);
    s16 id = 0;
    for (u16 type = 0; type < 6 && !id; type++) {
        const auto& set = boxButtons(type);
        if (set.size() == buttons.size() && std::equal(set.begin(), set.end(), buttons.begin(), [](const BoxButton& a, const BoxButton& b) { return a.id == b.id; }))
            id = messageBox(0, t, c, u16(type | MB_ICONHAND | MB_SYSTEMMODAL | (def << 8)));
    }
    if (!id) id = emulatedBox(0, t, c, IDI_HAND, buttons, def, true);
    for (size_t i = 0; i < buttons.size(); i++) if (buttons[i].id == u16(id)) return position[i];
    return 0;
}
}  // namespace

void registerDialogApi(api::ModuleDef& m) {
    registerBuiltinClass(kDialogClass, CS_DBLCLKS | CS_SAVEBITS | CS_GLOBALCLASS, defDlgProc, kDlgExtra, IDC_ARROW);
    m.fn(1, "MESSAGEBOX", MessageBox16);
    m.fn(87, "DIALOGBOX", DialogBox16);
    m.fn(88, "ENDDIALOG", EndDialog16);
    m.fn(89, "CREATEDIALOG", CreateDialog16);
    m.fn(90, "ISDIALOGMESSAGE", IsDialogMessage16);
    m.fn(91, "GETDLGITEM", GetDlgItem16);
    m.fn(92, "SETDLGITEMTEXT", SetDlgItemText16);
    m.fn(93, "GETDLGITEMTEXT", GetDlgItemText16);
    m.fn(94, "SETDLGITEMINT", SetDlgItemInt16);
    m.fn(95, "GETDLGITEMINT", GetDlgItemInt16);
    m.fn(96, "CHECKRADIOBUTTON", CheckRadioButton16);
    m.fn(97, "CHECKDLGBUTTON", CheckDlgButton16);
    m.fn(98, "ISDLGBUTTONCHECKED", IsDlgButtonChecked16);
    m.fn(99, "DLGDIRSELECT", DlgDirSelect16);
    m.fn(100, "DLGDIRLIST", DlgDirList16);
    m.fn(101, "SENDDLGITEMMESSAGE", SendDlgItemMessage16);
    m.fn(103, "MAPDIALOGRECT", MapDialogRect16);
    m.fn(194, "DLGDIRSELECTCOMBOBOX", DlgDirSelectCombo16);
    m.fn(195, "DLGDIRLISTCOMBOBOX", DlgDirListCombo16);
    m.fn(218, "DIALOGBOXINDIRECT", DialogBoxIndirect16);
    m.fn(219, "CREATEDIALOGINDIRECT", CreateDialogIndirect16);
    m.fn(227, "GETNEXTDLGGROUPITEM", GetNextDlgGroupItem16);
    m.fn(228, "GETNEXTDLGTABITEM", GetNextDlgTabItem16);
    m.fn(239, "DIALOGBOXPARAM", DialogBoxParam16);
    m.fn(240, "DIALOGBOXINDIRECTPARAM", DialogBoxIndirectParam16);
    m.fn(241, "CREATEDIALOGPARAM", CreateDialogParam16);
    m.fn(242, "CREATEDIALOGINDIRECTPARAM", CreateDialogIndirectParam16);
    m.fn(277, "GETDLGCTRLID", GetDlgCtrlID16);
    m.fn(308, "DEFDLGPROC", DefDlgProc16);
    m.fn(320, "SYSERRORBOX", SysErrorBox16);
    m.fn(422, "DLGDIRSELECTEX", DlgDirSelectEx16);
    m.fn(423, "DLGDIRSELECTCOMBOBOXEX", DlgDirSelectComboEx16);
}
}  // namespace user
