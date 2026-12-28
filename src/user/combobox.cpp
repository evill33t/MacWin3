// COMBOBOX: an edit field or a pop-up button combined with a list.
#include <algorithm>

#include "user/listbox.h"

namespace user {
namespace {
constexpr u16 kEditId = 1001, kListId = 1000;
constexpr u32 kErr = 0xFFFFFFFFu;

class Combo : public Ctl {
public:
    static constexpr Kind kKind = Kind::Combo;
    explicit Combo(HWND16 hw) : Ctl(kKind, hw) {}
    u32 proc(u16 msg, u16 wp, u32 lp);
    bool key(u16 vk, bool alt);           // true when consumed
    void hide(bool accepted);
    void picked();
    bool dropped() const { return dropped_; }

private:
    HWND16 edit_ = 0, list_ = 0;
    u16 type_ = CBS_SIMPLE;
    u32 created_ = 0;                      // creation style including the bits given to the list
    bool dropped_ = false, focused_ = false, extended_ = false;
    bool mute_ = false;                    // the combo box itself changes the edit text
    bool keyboard_ = false;                // selection change caused by a key
    bool sizing_ = false;
    int fieldH_ = 24, totalH_ = 0;         // closed height, height including the dropped list
    int customField_ = 0;                  // CB_SETITEMHEIGHT(-1) or WM_MEASUREITEM
    int known_ = -1;                       // selection the program has been told about

    bool noEdit() const { return type_ == CBS_DROPDOWNLIST; }
    bool drops() const { return type_ != CBS_SIMPLE; }
    bool ownerDraw() const { return created_ & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE); }
    std::shared_ptr<ListBox> list() const { return ctlAs<ListBox>(list_); }
    void create();
    void computeField();
    void measureOwner();
    void layout();
    void resizeClosed();
    void show();
    void updateEdit();
    void followText(bool selectMatch);
    void onCommand(u16 code, HWND16 from);
    void paint(HDC16 dc);
    std::string itemText(int i) const { auto l = list(); const LbItem* it = l && l->hasStrings() ? l->item(i) : nullptr; return it ? it->text : std::string(); }
    int cur() const { auto l = list(); return l ? l->cur() : -1; }
    Rect buttonRect() const { Rect c = clientRect(); const int bw = std::min(c.h(), c.w() / 2); return {c.right - bw, 0, c.right, c.h()}; }
    u32 toList(u16 msg, u16 wp, u32 lp) { return wnd(list_) ? sendMsg(list_, msg, wp, lp) : kErr; }
    void setCurrent(int i);
};

void Combo::computeField() {
    int fh = 16;
    { CtlDC dc(h, font); if (dc) fh = gdi::fontInfo(dc).height; }
    // 1.5 text lines is what Windows uses; dialog templates reserve 12 units for it.
    fieldH_ = customField_ ? customField_ + 6 : std::max(fh + fh / 2, fh + 6);
}
void Combo::measureOwner() {
    if (!ownerDraw()) return;
    Wnd* p = ctlParent(self());
    if (!p) return;
    int fh = 16;
    { CtlDC dc(h, font); if (dc) fh = gdi::fontInfo(dc).height; }
    api::Scratch s(14u);
    mem::wr16(s.ptr(0), ODT_COMBOBOX);
    mem::wr16(s.ptr(2), self()->id);
    mem::wr16(s.ptr(4), (created_ & CBS_OWNERDRAWVARIABLE) ? 0xFFFF : 0);
    mem::wr16(s.ptr(6), u16(clientRect().w()));
    mem::wr16(s.ptr(8), u16(fh));
    mem::wr32(s.ptr(10), 0);
    sendMsg(p->h, WM_MEASUREITEM, self()->id, s.ptr().v);
    if (!alive()) return;
    const int v = mem::rd16(s.ptr(8)) & 0xFF;
    customField_ = v ? v : fh;
    if (auto l = list()) l->setItemHeight(customField_);
}

void Combo::create() {
    Wnd* w = self();
    totalH_ = w->window.h();
    measureOwner();
    if (!(w = self())) return;
    computeField();
    if (type_ != CBS_DROPDOWNLIST) {
        CreateParams p;
        p.className = "EDIT";
        p.style = WS_CHILD | WS_VISIBLE | ES_LEFT;
        if (type_ == CBS_SIMPLE) p.style |= WS_BORDER;
        if (created_ & CBS_AUTOHSCROLL) p.style |= ES_AUTOHSCROLL;
        if (created_ & CBS_OEMCONVERT) p.style |= ES_OEMCONVERT;
        if (!w->enabled()) p.style |= WS_DISABLED;
        p.parent = h;
        p.idOrMenu = kEditId;
        p.hInst = w->hInst;
        edit_ = createWindow(p);
        editSetCombo(edit_, h);
        if (!(w = self())) return;
    }
    u32 ls = LBS_NOTIFY | LBS_NOINTEGRALHEIGHT;
    if (created_ & CBS_SORT) ls |= LBS_SORT;
    if (created_ & CBS_HASSTRINGS) ls |= LBS_HASSTRINGS;
    if (created_ & CBS_OWNERDRAWFIXED) ls |= LBS_OWNERDRAWFIXED;
    if (created_ & CBS_OWNERDRAWVARIABLE) ls |= LBS_OWNERDRAWVARIABLE;
    if (created_ & CBS_DISABLENOSCROLL) ls |= LBS_DISABLENOSCROLL;
    ls |= created_ & (WS_VSCROLL | WS_HSCROLL);
    ls |= WS_BORDER | (drops() ? WS_POPUP : WS_CHILD | WS_VISIBLE);
    if (!drops() && !w->enabled()) ls |= WS_DISABLED;
    list_ = createComboList(h, ls, drops(), kListId, {0, 0, std::max(1, w->window.w()), std::max(1, totalH_ - fieldH_)});
    if (auto l = list()) if (customField_) l->setItemHeight(customField_);
    resizeClosed();
    layout();
}

void Combo::resizeClosed() {
    Wnd* w = self();
    if (!w || !drops() || w->window.h() == fieldH_) return;
    sizing_ = true;
    setWindowPos(h, 0, 0, 0, w->window.w(), fieldH_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    sizing_ = false;
}
void Combo::layout() {
    Wnd* w = self();
    if (!w) return;
    const Rect c = clientRect();
    if (type_ == CBS_SIMPLE) {
        const int eh = std::min(fieldH_, c.h()), lt = eh + 2;
        if (wnd(edit_)) setWindowPos(edit_, 0, 0, 0, c.w(), eh, SWP_NOZORDER | SWP_NOACTIVATE);
        // The list ends with a whole item, like a list box of its own does.
        int lh = std::max(0, c.h() - lt);
        const int border = 2, item = list() ? list()->itemHeight() : 0;
        if (item > 0 && lh - border >= item && !(created_ & (CBS_NOINTEGRALHEIGHT | CBS_OWNERDRAWVARIABLE))) lh -= (lh - border) % item;
        if (wnd(list_)) setWindowPos(list_, 0, 0, lt, c.w(), lh, SWP_NOZORDER | SWP_NOACTIVATE);
    } else if (type_ == CBS_DROPDOWN && wnd(edit_)) {
        int fh = 16;
        { CtlDC dc(h, font); if (dc) fh = gdi::fontInfo(dc).height; }
        const int eh = std::min(fh, c.h() - 2), y = (c.h() - eh) / 2;
        setWindowPos(edit_, 0, 6, y, std::max(4, buttonRect().left - 6 - 1), eh, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (alive()) invalidate(h, nullptr, false);
}

void Combo::updateEdit() {
    if (noEdit()) { repaint(); return; }
    if (!wnd(edit_)) return;
    auto l = list();
    if (l && !l->hasStrings()) return;
    mute_ = true;
    const std::string s = itemText(cur());
    setWindowText(edit_, s);
    if (alive() && focused_ && wnd(edit_)) sendMsg(edit_, WM_USER + 1 /* EM_SETSEL */, 0, make32(0, 0xFFFF));
    mute_ = false;
}
// The list follows what is typed: it scrolls to the first match but selects it only when it drops.
void Combo::followText(bool selectMatch) {
    auto l = list();
    if (!l || noEdit() || !l->hasStrings()) return;
    const std::string t = windowText(edit_);
    if (!alive()) return;
    int i = t.empty() ? -1 : l->findString(-1, t, true);
    if (i < 0 && !t.empty()) i = l->findString(-1, t, false);
    l->select(selectMatch ? i : -1, false);
    if (i >= 0 && alive() && l->alive()) sendMsg(list_, LB_SETTOPINDEX, u16(i), 0);
}
void Combo::setCurrent(int i) {
    if (auto l = list()) l->select(i, true);
    known_ = cur();
    if (alive()) updateEdit();
}

void Combo::show() {
    if (dropped_ || !drops() || !wnd(list_)) return;
    notifyParent(h, CBN_DROPDOWN);
    Wnd* w = self();
    auto l = list();
    if (!w || !l || dropped_) return;
    known_ = l->cur();
    if (l->cur() < 0) followText(true);
    if (!(w = self()) || !l->alive() || dropped_) return;
    const int border = 2, avail = std::max(totalH_ - fieldH_, l->itemHeight() + border);
    int fit = l->totalHeight(200) + border;
    if (!l->count()) fit = l->itemHeight() + border;
    int hgt = std::min(fit, avail);
    if (!(created_ & (CBS_NOINTEGRALHEIGHT | CBS_OWNERDRAWVARIABLE))) hgt -= std::max(0, (hgt - border) % l->itemHeight());
    const Rect r = w->window, area = platform().workArea();
    int x = std::clamp(r.left, std::min(area.left, r.left), std::max(area.left, area.right - r.w()));
    int y = r.bottom + 1;
    if (y + hgt > area.bottom && r.top - 1 - hgt >= area.top) y = r.top - 1 - hgt;
    dropped_ = true;
    setWindowPos(list_, 0, x, y, r.w(), hgt, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    if (!alive() || !dropped_) return;
    if (l->alive() && l->cur() >= 0) l->ensureVisible(l->cur());
    if (!alive()) return;
    showWindow(list_, SW_SHOWNOACTIVATE);
    if (!alive() || !dropped_) return;
    l->beginPopupTracking();
    setCapture(list_);
    repaint();
    if (wnd(list_)) updateWindow(list_);
}
void Combo::hide(bool accepted) {
    if (!dropped_) return;
    dropped_ = false;
    if (capture() == list_) releaseCapture();
    if (!accepted) if (auto l = list()) l->select(known_, false);
    if (alive()) notifyParent(h, accepted ? CBN_SELENDOK : CBN_SELENDCANCEL);
    if (wnd(list_)) showWindow(list_, SW_HIDE);
    if (alive()) repaint();
    if (alive()) notifyParent(h, CBN_CLOSEUP);
}
void Combo::picked() {
    if (!dropped_) return;
    hide(true);
    if (!alive()) return;
    known_ = cur();
    notifyParent(h, CBN_SELCHANGE);
    if (alive()) updateEdit();
}

bool Combo::key(u16 vk, bool alt) {
    if (!drops() && (alt || vk == VK_F4)) return false;
    if (alt) {
        if (vk != VK_DOWN && vk != VK_UP) return false;
        if (dropped_) { hide(true); if (alive()) updateEdit(); } else show();
        return true;
    }
    switch (vk) {
    case VK_F4:
        if (extended_ && !dropped_) return false;
        if (dropped_) { hide(true); if (alive()) updateEdit(); } else show();
        return true;
    case VK_RETURN:
        if (!dropped_) return false;
        hide(true);
        if (alive() && cur() >= 0) updateEdit();
        return true;
    case VK_ESCAPE:
        if (!dropped_) return false;
        hide(false);
        return true;
    case VK_HOME: case VK_END: case VK_LEFT: case VK_RIGHT:
        if (!noEdit()) return false;
        break;
    case VK_DOWN:
        if (extended_ && !dropped_ && drops()) { show(); return true; }
        break;
    case VK_UP: case VK_PRIOR: case VK_NEXT:
        if (extended_ && !dropped_ && drops() && vk != VK_UP) return true;
        break;
    default:
        return false;
    }
    if (dropped_ && known_ < 0 && cur() < 0) followText(true);
    keyboard_ = true;
    toList(WM_KEYDOWN, vk == VK_LEFT ? VK_UP : vk == VK_RIGHT ? VK_DOWN : vk, 0);
    keyboard_ = false;
    return true;
}

void Combo::onCommand(u16 code, HWND16 from) {
    if (from == edit_ && edit_) {
        switch (code) {
        case EN_SETFOCUS:
            if (focused_) return;
            focused_ = true;
            repaint(false);
            notifyParent(h, CBN_SETFOCUS);
            return;
        case EN_KILLFOCUS:
            if (!focused_) return;
            focused_ = false;
            hide(false);
            if (alive()) { repaint(false); notifyParent(h, CBN_KILLFOCUS); }
            return;
        case EN_UPDATE:
            if (!mute_) notifyParent(h, CBN_EDITUPDATE);
            return;
        case EN_CHANGE:
            if (mute_) return;
            followText(false);
            known_ = -1;
            if (alive()) notifyParent(h, CBN_EDITCHANGE);
            return;
        case EN_ERRSPACE:
            notifyParent(h, CBN_ERRSPACE);
            return;
        default: return;
        }
    }
    if (from != list_ || !list_) return;
    switch (code) {
    case LBN_SELCHANGE:
        if (dropped_ && !keyboard_) { picked(); return; }
        if (!dropped_) notifyParent(h, CBN_SELENDOK);
        if (!alive()) return;
        known_ = cur();
        notifyParent(h, CBN_SELCHANGE);
        if (alive()) updateEdit();
        return;
    case LBN_DBLCLK:
        if (!drops()) notifyParent(h, CBN_DBLCLK);
        return;
    case LBN_ERRSPACE:
        notifyParent(h, CBN_ERRSPACE);
        return;
    default: return;
    }
}

void Combo::paint(HDC16 dc) {
    const Rect r = clientRect();
    gdi::fillRect(dc, r, backdropBrush(h, dc));
    Wnd* w = self();
    if (!w || !drops()) return;
    gdi::PartState st;
    st.disabled = !w->enabled();
    st.windowActive = windowActive();
    if (noEdit() && !ownerDraw()) {
        st.pressed = dropped_;
        st.focused = focused_ && keyboardCues();
        gdi::drawPart(dc, gdi::Part::PopUpButton, st, r);
        const std::string s = itemText(cur());
        gdi::setBkMode(dc, 1);
        gdi::setTextColor(dc, gdi::sysColor(w->enabled() ? COLOR_BTNTEXT : COLOR_GRAYTEXT));
        const int right = r.right - (r.h() >= 18 ? 21 : 18);
        drawLabel(dc, font, s, {r.left + 8, r.top, std::max(r.left + 10, right), r.bottom}, DT_LEFT | DT_NOPREFIX);
        return;
    }
    st.focused = noEdit() ? focused_ && keyboardCues() : focused_;
    gdi::drawPart(dc, gdi::Part::TextField, st, r);
    gdi::PartState bs;
    bs.disabled = st.disabled;
    bs.pressed = dropped_;
    gdi::drawPart(dc, gdi::Part::ComboButton, bs, buttonRect());
    if (!noEdit()) return;
    // Owner-drawn item in the closed field.
    Wnd* p = ctlParent(w);
    if (!p) return;
    const HWND16 parent = p->h;
    HGDIOBJ16 brush = ctlColor(h, dc, CTLCOLOR_LISTBOX);
    if (!(w = self())) return;
    auto l = list();
    const Rect in{r.left + 4, r.top + 3, buttonRect().left, r.bottom - 3};
    if (in.empty()) return;
    if (!defaultWindowBrush(brush)) gdi::fillRect(dc, in, brush);
    const LbItem* it = l ? l->item(l->cur()) : nullptr;
    DrawItem d;
    d.ctlType = ODT_COMBOBOX;
    d.ctlId = w->id;
    d.itemId = it ? u16(l->cur()) : 0xFFFF;
    d.action = ODA_DRAWENTIRE;
    d.state = u16((w->enabled() ? 0 : ODS_DISABLED) | (focused_ && !dropped_ && keyboardCues() ? ODS_FOCUS : 0));
    d.item = h;
    d.dc = dc;
    d.rc = in;
    d.data = it ? it->data : 0;
    ClipScope clip(dc, in);
    sendDrawItem(parent, d);             // without a selection too: itemID is -1 then and the owner shows only the focus
}

u32 Combo::proc(u16 msg, u16 wp, u32 lp) {
    Wnd* w = self();
    switch (msg) {
    case WM_NCCREATE:
        created_ = w->style;
        type_ = u16(w->style & 3);
        if (!type_) type_ = CBS_SIMPLE;
        w->style &= ~(WS_VSCROLL | WS_HSCROLL | WS_BORDER);
        w->sb[0] = w->sb[1] = {};
        return defWindowProc(h, msg, wp, lp);
    case WM_CREATE:
        create();
        return alive() && wnd(list_) ? 0 : kErr;
    case WM_DESTROY:
        dropped_ = false;
        if (capture() == list_ && list_) releaseCapture();
        if (drops() && wnd(list_)) destroyWindow(list_);
        list_ = 0;
        return 0;
    case WM_NCDESTROY:
        w->ctl.reset();
        return defWindowProc(h, msg, wp, lp);
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        CtlPaint ps(h, wp);
        gdi::saveLayer(ps.dc);
        gdi::selectObject(ps.dc, fontOrSystem(font));
        paint(ps.dc);
        gdi::selectObject(ps.dc, gdi::stock(SYSTEM_FONT));
        gdi::restoreLayer(ps.dc);
        return 0;
    }
    case WM_SIZE:
        if (sizing_ || !list_) return 0;
        if (drops() && w->window.h() != fieldH_) {
            // The program sizes the box including its dropped list.
            if (w->window.h() > fieldH_) totalH_ = w->window.h();
            resizeClosed();
        }
        layout();
        return 0;
    case WM_GETDLGCODE: {
        u32 c = DLGC_WANTCHARS | DLGC_WANTARROWS;
        if (dropped_ && (wp == VK_RETURN || wp == VK_ESCAPE || !wp)) c |= DLGC_WANTALLKEYS;
        return c;
    }
    case WM_CTLCOLOR:
        return sendParent(h, msg, wp, lp);
    case WM_DRAWITEM: case WM_MEASUREITEM: case WM_DELETEITEM: case WM_COMPAREITEM:
        return sendParent(h, msg, w->id, lp);
    case WM_SETFONT:
        font = wp;
        if (wnd(edit_)) sendMsg(edit_, WM_SETFONT, wp, 0);
        if (wnd(list_)) sendMsg(list_, WM_SETFONT, wp, 0);
        if (!alive()) return 0;
        computeField();
        resizeClosed();
        if (alive()) layout();
        if (alive() && lo16(lp)) repaint(false);
        return 0;
    case WM_GETFONT:
        return font;
    case WM_ENABLE:
        if (dropped_) hide(false);
        for (HWND16 c : {edit_, type_ == CBS_SIMPLE ? list_ : HWND16(0)})
            if (wnd(c)) callNumbered(34, api::Args().w(c).w(wp));  // EnableWindow
        repaint(false);
        return 0;
    case WM_SETFOCUS:
        if (!noEdit() && wnd(edit_)) {
            const HWND16 e = edit_;
            sendMsg(e, WM_USER + 1 /* EM_SETSEL */, 1, make32(0, 0xFFFF));
            setFocus(e);
            return 0;
        }
        if (focused_) return 0;
        focused_ = true;
        repaint(false);
        notifyParent(h, CBN_SETFOCUS);
        return 0;
    case WM_KILLFOCUS:
        if (!focused_ || (edit_ && wp == edit_)) return 0;
        focused_ = false;
        hide(false);
        if (alive()) { repaint(false); notifyParent(h, CBN_KILLFOCUS); }
        return 0;
    case WM_CANCELMODE:
        hide(false);
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        if (!drops()) return 0;
        setKeyboardCues(false);
        if (!focused_) setFocus(h);
        if (!alive()) return 0;
        const Point p{s16(lo16(lp)), s16(hi16(lp))};
        if (dropped_) hide(false);
        else if (noEdit() || p.x >= buttonRect().left) show();
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (key(wp, msg == WM_SYSKEYDOWN)) return 0;
        if (alive() && noEdit() && msg == WM_KEYDOWN && wp == VK_SPACE && !dropped_ && !keyState(VK_CONTROL)) { show(); return 0; }
        return alive() ? defWindowProc(h, msg, wp, lp) : 0;
    case WM_CHAR:
        if (!noEdit()) return wnd(edit_) ? sendMsg(edit_, msg, wp, lp) : 0;
        if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || wp == VK_SPACE) return 0;
        keyboard_ = true;
        toList(WM_CHAR, wp, lp);
        keyboard_ = false;
        return 0;
    case WM_COMMAND:
        onCommand(hi16(lp), lo16(lp));
        return 0;
    case WM_SETTEXT:
        if (wnd(edit_)) {
            const u32 r = sendMsg(edit_, msg, wp, lp);
            return r;
        }
        return kErr;
    case WM_GETTEXT: {
        if (wnd(edit_)) return sendMsg(edit_, msg, wp, lp);
        if (!wp || !lp) return 0;
        return u32(mem::putStr(FarPtr(lp), itemText(cur()), wp));
    }
    case WM_GETTEXTLENGTH:
        if (wnd(edit_)) return sendMsg(edit_, msg, wp, lp);
        return u32(itemText(cur()).size());
    case WM_CUT: case WM_COPY: case WM_PASTE: case WM_CLEAR: case WM_UNDO:
        return wnd(edit_) ? sendMsg(edit_, msg, wp, lp) : 0;
    case WM_SETREDRAW:
        if (wnd(list_)) sendMsg(list_, msg, wp, lp);
        return 0;

    case CB_ADDSTRING: return toList(LB_ADDSTRING, 0, lp);
    case CB_INSERTSTRING: return toList(LB_INSERTSTRING, wp, lp);
    case CB_DELETESTRING: {
        const int before = cur();
        const u32 r = toList(LB_DELETESTRING, wp, 0);
        if (alive() && before >= 0 && cur() < 0) { known_ = -1; if (noEdit()) repaint(false); }
        return r;
    }
    case CB_RESETCONTENT:
        toList(LB_RESETCONTENT, 0, 0);
        known_ = -1;
        if (alive()) updateEdit();
        return 0;
    case CB_DIR: return lp ? u32(s32(listDirectory(h, wp, mem::str(FarPtr(lp)), true))) : kErr;
    case CB_GETCOUNT: return toList(LB_GETCOUNT, 0, 0);
    case CB_GETCURSEL: return u32(s32(cur()));
    case CB_SETCURSEL: {
        auto l = list();
        const s16 i = s16(wp);
        if (!l) return kErr;
        setCurrent(l->item(i) ? i : -1);
        return u32(s32(cur()));
    }
    case CB_GETLBTEXT: return toList(LB_GETTEXT, wp, lp);
    case CB_GETLBTEXTLEN: return toList(LB_GETTEXTLEN, wp, lp);
    case CB_FINDSTRING: return toList(LB_FINDSTRING, wp, lp);
    case CB_FINDSTRINGEXACT: return toList(LB_FINDSTRINGEXACT, wp, lp);
    case CB_SELECTSTRING: {
        const u32 r = toList(LB_SELECTSTRING, wp, lp);
        if (r != kErr && alive()) { known_ = cur(); updateEdit(); }
        return r;
    }
    case CB_GETITEMDATA: return toList(LB_GETITEMDATA, wp, lp);
    case CB_SETITEMDATA: return toList(LB_SETITEMDATA, wp, lp);
    case CB_GETEDITSEL: return wnd(edit_) ? sendMsg(edit_, EM_GETSEL, 0, 0) : kErr;
    case CB_SETEDITSEL: return wnd(edit_) ? sendMsg(edit_, EM_SETSEL, 0, lp) : kErr;
    case CB_LIMITTEXT: return wnd(edit_) ? (sendMsg(edit_, EM_LIMITTEXT, wp, 0), 1u) : kErr;
    case CB_SHOWDROPDOWN:
        if (wp) show(); else hide(false);
        return 1;
    case CB_GETDROPPEDSTATE: return dropped_;
    case CB_GETDROPPEDCONTROLRECT: {
        Rect r = w->window;
        if (Wnd* lw = wnd(list_); dropped_ && lw) r = r.unite(lw->window);
        else r.bottom = r.top + std::max(totalH_, fieldH_);
        if (lp) mem::wrRect(FarPtr(lp), r);
        return 1;
    }
    case CB_SETITEMHEIGHT:
        if (!lo16(lp)) return kErr;
        if (s16(wp) == -1) {
            customField_ = lo16(lp) & 0xFF;
            computeField();
            resizeClosed();
            if (alive()) layout();
            return 0;
        }
        return toList(LB_SETITEMHEIGHT, wp, lp);
    case CB_GETITEMHEIGHT:
        if (s16(wp) == -1) return u32(fieldH_ - 6);
        return toList(LB_GETITEMHEIGHT, wp, lp);
    case CB_SETEXTENDEDUI:
        if (!drops()) return kErr;
        extended_ = wp;
        return 0;
    case CB_GETEXTENDEDUI:
        return extended_;
    default:
        return defWindowProc(h, msg, wp, lp);
    }
}

u32 comboProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    auto c = ctlEnsure<Combo>(h);
    return c ? c->proc(msg, wp, lp) : defWindowProc(h, msg, wp, lp);
}
}  // namespace

bool comboEditKey(HWND16 combo, u16 msg, u16 vk) {
    auto c = ctlAs<Combo>(combo);
    return c && c->key(vk, msg == WM_SYSKEYDOWN);
}
bool comboDropped(HWND16 combo) {
    auto c = ctlAs<Combo>(combo);
    return c && c->dropped();
}
void comboListCancel(HWND16 combo) { if (auto c = ctlAs<Combo>(combo)) c->hide(false); }
void comboListPicked(HWND16 combo) { if (auto c = ctlAs<Combo>(combo)) c->picked(); }

void registerComboClass() {
    registerBuiltinClass("COMBOBOX", CS_VREDRAW | CS_HREDRAW | CS_DBLCLKS | CS_GLOBALCLASS, comboProc, 2, IDC_ARROW);
}
}  // namespace user
