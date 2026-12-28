// LISTBOX and ComboLBox, and the directory list helpers (LB_DIR, DlgDirList ...).
#include "user/listbox.h"

#include <algorithm>

#include "kernel/dosfs.h"

namespace user {
namespace {
constexpr u16 kScrollTimer = 0x7E01;
constexpr u32 kErr = 0xFFFFFFFFu;
constexpr int kMaxItems = 0x7FFF;
constexpr int kTextX = 5;          // text inset inside a row

// Collation class: end < punctuation < digits < letters.
int weight(u8 c) {
    c = text::upper(c);
    if (c >= '0' && c <= '9') return 0x200 + c;
    if ((c >= 'A' && c <= 'Z')) return 0x400 + c * 4;
    if (c >= 0xC0 && c != 0xD7) {
        // Accented letters sort right after their base letter.
        static const char base[] = "AAAAAAACEEEEIIIIDNOOOOO OUUUUYTS";
        return 0x400 + u8(base[c & 0x1F]) * 4 + 1;
    }
    return 0x100 + c;
}
}  // namespace

int listCompare(std::string_view a, std::string_view b) {
    const size_t n = std::min(a.size(), b.size());
    int tie = 0;
    for (size_t i = 0; i < n; i++) {
        const int wa = weight(u8(a[i])), wb = weight(u8(b[i]));
        if ((wa & ~1) != (wb & ~1)) return wa < wb ? -1 : 1;
        if (!tie && wa != wb) tie = wa < wb ? -1 : 1;
    }
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    return tie;
}

bool listPrefixMatch(std::string_view item, std::string_view key) {
    auto starts = [&](std::string_view s) { return s.size() >= key.size() && text::icmp(s.substr(0, key.size()), key) == 0; };
    if (starts(item)) return true;
    // "[dir]" and "[-c-]" are found by their name as well.
    if (item.empty() || item[0] != '[' || key.empty() || key[0] == '[') return false;
    item.remove_prefix(1);
    if (starts(item)) return true;
    return !item.empty() && item[0] == '-' && starts(item.substr(1));
}

// ---- geometry ------------------------------------------------------------------------------------
int ListBox::heightOf(int i) const {
    if (!variable()) return itemH_;
    const LbItem* it = item(i);
    return it && it->height > 0 ? it->height : itemH_;
}
int ListBox::totalHeight(int maxItems) const {
    int hgt = 0;
    for (int i = 0; i < count() && i < maxItems; i++) hgt += heightOf(i);
    return hgt;
}
int ListBox::perColumn() const { return std::max(1, clientRect().h() / std::max(1, itemH_)); }
int ListBox::columnWidth() const { return colW_ > 0 ? colW_ : std::max(1, clientRect().w()); }

int ListBox::visibleCount() const {
    const Rect c = clientRect();
    if (columns()) return perColumn() * std::max(1, c.w() / columnWidth());
    if (!variable()) return std::max(1, c.h() / itemH_);
    int used = 0, n = 0;
    for (int i = top_; i < count(); i++, n++) if ((used += heightOf(i)) > c.h()) break;
    return std::max(1, n);
}
int ListBox::maxTop() const {
    if (columns()) {
        const int per = perColumn(), cols = std::max(1, clientRect().w() / columnWidth());
        const int total = (count() + per - 1) / per;
        return std::max(0, total - cols) * per;
    }
    if (!variable()) return std::max(0, count() - std::max(1, clientRect().h() / itemH_));
    int used = 0, i = count();
    const int hgt = clientRect().h();
    while (i > 0 && used + heightOf(i - 1) <= hgt) used += heightOf(--i);
    return std::min(i, std::max(0, count() - 1));
}
Rect ListBox::itemRect(int i) const {
    const Rect c = clientRect();
    if (columns()) {
        const int per = perColumn(), col = i / per - top_ / per, row = i % per;
        return {col * columnWidth(), row * itemH_, (col + 1) * columnWidth(), (row + 1) * itemH_};
    }
    int y = 0;
    if (!variable()) y = (i - top_) * itemH_;
    else if (i >= top_) for (int k = top_; k < i; k++) y += heightOf(k);
    else for (int k = i; k < top_; k++) y -= heightOf(k);
    return {-xoff_, y, std::max(c.right, extent_ - xoff_), y + heightOf(i)};
}
int ListBox::itemAt(Point p) const {
    const Rect c = clientRect();
    if (!c.contains(p.x, p.y)) return -1;
    if (columns()) {
        const int per = perColumn(), row = p.y / itemH_;
        if (row >= per) return -1;
        const int i = top_ + p.x / columnWidth() * per + row;
        return i < count() ? i : -1;
    }
    if (!variable()) {
        const int i = top_ + p.y / itemH_;
        return i < count() ? i : -1;
    }
    int y = 0;
    for (int i = top_; i < count(); i++) if (p.y < (y += heightOf(i))) return i;
    return -1;
}

// ---- owner messages ------------------------------------------------------------------------------
HWND16 ListBox::owner() const {
    Wnd* p = ctlParent(wnd(combo ? combo : h));
    return p ? p->h : 0;
}
void ListBox::ownerIds(u16& type, u16& id, HWND16& hwnd) const {
    hwnd = combo ? combo : h;
    type = combo ? ODT_COMBOBOX : ODT_LISTBOX;
    Wnd* w = wnd(hwnd);
    id = w ? w->id : 0;
}
u16 ListBox::measureItem(int index, u32 data, int def) {
    u16 type, id;
    HWND16 hw;
    ownerIds(type, id, hw);
    HWND16 o = owner();
    if (!o) return u16(def);
    api::Scratch s(14u);
    mem::wr16(s.ptr(0), type);
    mem::wr16(s.ptr(2), id);
    mem::wr16(s.ptr(4), u16(index));
    mem::wr16(s.ptr(6), u16(clientRect().w()));
    mem::wr16(s.ptr(8), u16(def));
    mem::wr32(s.ptr(10), data);
    sendMsg(o, WM_MEASUREITEM, id, s.ptr().v);
    const u16 v = mem::rd16(s.ptr(8)) & 0xFF;
    return v ? v : u16(def);
}
int ListBox::compareItems(const LbItem& a, int ia, const LbItem& b, int ib) {
    if (hasStrings()) return listCompare(a.text, b.text);
    HWND16 o = owner();
    if (!o) return a.data < b.data ? -1 : a.data > b.data;
    u16 type, id;
    HWND16 hw;
    ownerIds(type, id, hw);
    api::Scratch s(18u);
    mem::wr16(s.ptr(0), type);
    mem::wr16(s.ptr(2), id);
    mem::wr16(s.ptr(4), hw);
    mem::wr16(s.ptr(6), u16(ia));
    mem::wr32(s.ptr(8), a.data);
    mem::wr16(s.ptr(12), u16(ib));
    mem::wr32(s.ptr(14), b.data);
    return s16(sendMsg(o, WM_COMPAREITEM, id, s.ptr().v));
}
void ListBox::deleteNotify(int i) {
    const LbItem* it = item(i);
    if (!it || !ownerDraw()) return;
    // Programs that keep a pointer in the item data free it here.
    HWND16 o = owner();
    if (!o) return;
    u16 type, id;
    HWND16 hw;
    ownerIds(type, id, hw);
    api::Scratch s(12u);
    mem::wr16(s.ptr(0), type);
    mem::wr16(s.ptr(2), id);
    mem::wr16(s.ptr(4), u16(i));
    mem::wr16(s.ptr(6), hw);
    mem::wr32(s.ptr(8), it->data);
    sendMsg(o, WM_DELETEITEM, id, s.ptr().v);
}
void ListBox::notify(u16 code) {
    if (alive() && (style() & LBS_NOTIFY)) notifyParent(h, code);
}
void ListBox::measureFixed() {
    CtlDC dc(h, font);
    if (dc) itemH_ = std::max(1, gdi::fontInfo(dc).height);
}

// ---- contents ------------------------------------------------------------------------------------
int ListBox::sortedPlace(const LbItem& it) {
    int lo = 0, hi = count();
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        const int c = compareItems(it, -1, items_[size_t(mid)], mid);
        if (!alive()) return -1;
        hi = std::min(hi, count());
        if (c < 0) hi = std::min(mid, hi); else lo = mid + 1;
    }
    return std::min(lo, count());
}
int ListBox::insertAt(int index, LbItem it) {
    if (count() >= kMaxItems) { notify(u16(LBN_ERRSPACE)); return -2; }
    index = std::clamp(index, 0, count());
    if (variable()) {
        it.height = measureItem(index, it.data, itemH_);
        if (!alive()) return -1;
        index = std::min(index, count());
    }
    items_.insert(items_.begin() + index, std::move(it));
    if (cur_ >= index) cur_++;
    if (count() > 1) {
        if (caret_ >= index) caret_++;
        if (anchor_ >= index) anchor_++;
    }
    if (!redraw_ || (style() & LBS_NOREDRAW)) { dirty_ = true; return index; }
    updateScroll();
    if (!alive()) return index;
    // Only what lies below the new item moves.
    if (columns()) { invalidate(h, nullptr, false); return index; }
    Rect r = itemRect(std::max(index, top_));
    r.bottom = clientRect().bottom;
    r.left = 0;
    if (r.top < r.bottom) invalidate(h, &r, false);
    return index;
}
int ListBox::add(FarPtr p, u32 data) {
    LbItem it;
    if (hasStrings()) it.text = p ? mem::str(p) : std::string();
    else it.data = data;
    const int at = sorted() ? sortedPlace(it) : count();
    return at < 0 ? at : insertAt(at, std::move(it));
}
int ListBox::remove(int i) {
    if (!item(i)) return -1;
    deleteNotify(i);
    if (!alive() || !item(i)) return -1;
    items_.erase(items_.begin() + i);
    if (cur_ == i) cur_ = -1; else if (cur_ > i) cur_--;
    const int last = std::max(0, count() - 1);
    if (caret_ > i) caret_--;
    if (anchor_ > i) anchor_--;
    caret_ = std::min(caret_, last);
    anchor_ = std::min(anchor_, last);
    if (top_ > i) top_--;
    changed();
    return count();
}
void ListBox::reset() {
    if (ownerDraw())
        for (int i = count() - 1; i >= 0 && alive(); i--) if (i < count()) deleteNotify(i);
    items_.clear();
    cur_ = -1;
    caret_ = anchor_ = top_ = xoff_ = 0;
    typed_.clear();
    changed();
}
int ListBox::findString(int after, std::string_view key, bool exact) {
    if (key.empty() && !exact) return -1;
    const int n = count();
    if (after < -1 || after >= n) after = -1;
    for (int k = 1; k <= n; k++) {
        const int i = (after + k) % n;
        const std::string& s = items_[size_t(i)].text;
        if (exact ? (s.size() == key.size() && text::icmp(s, key) == 0) : listPrefixMatch(s, key)) return i;
    }
    return -1;
}

// ---- scrolling -----------------------------------------------------------------------------------
void ListBox::changed() {
    if (!alive()) return;
    if (!redraw_ || (style() & LBS_NOREDRAW)) { dirty_ = true; return; }
    updateScroll();
    if (alive()) invalidate(h, nullptr, false);
}
void ListBox::updateScroll() {
    if (sizing_ || !redraw_) return;
    Wnd* w = self();
    if (!w) return;
    sizing_ = true;
    auto bar = [&](int which, bool wanted, int maximum, int page, int pos) {
        Wnd* x = self();
        if (!x || !wanted) return;
        ScrollState& s = x->sb[which];
        const ScrollState old = s;
        s.min = 0;
        s.max = std::max(0, maximum);
        s.page = page;
        s.pos = std::clamp(pos, 0, s.max);
        const bool show = s.max > 0 || (style() & LBS_DISABLENOSCROLL);
        const u32 bit = which == SB_VERT ? WS_VSCROLL : WS_HSCROLL;
        if (show != bool(x->style & bit)) showScrollBar(h, which, show);
        else if (show && (old.max != s.max || old.pos != s.pos || old.page != s.page)) redrawScrollBar(h, which);
    };
    if (columns()) {
        const int per = perColumn();
        bar(SB_HORZ, wantH_, maxTop() / per, std::max(1, clientRect().w() / columnWidth()), top_ / per);
    } else {
        // Showing the vertical bar changes the client width, never its height; the horizontal one does.
        bar(SB_HORZ, wantH_ && extent_ > 0, extent_ - clientRect().w(), clientRect().w(), xoff_);
        bar(SB_VERT, wantV_, maxTop(), visibleCount(), top_);
    }
    sizing_ = false;
    if (!alive()) return;
    const int mt = maxTop();
    if (top_ > mt) {
        top_ = mt;
        if (Wnd* x = self()) x->sb[columns() ? SB_HORZ : SB_VERT].pos = columns() ? mt / perColumn() : mt;
        invalidate(h, nullptr, false);
    }
}
void ListBox::setTop(int t) {
    t = std::clamp(t, 0, maxTop());
    if (columns()) t -= t % perColumn();
    if (t == top_) return;
    top_ = t;
    updateScroll();
    if (redraw_) repaint();
}
void ListBox::ensureVisible(int i) {
    if (!item(i)) return;
    if (i < top_) { setTop(i); return; }
    if (columns()) {
        const int per = perColumn(), cols = std::max(1, clientRect().w() / columnWidth());
        if (i / per >= top_ / per + cols) setTop((i / per - cols + 1) * per);
        return;
    }
    const int hgt = clientRect().h();
    int t = i, used = heightOf(i);
    while (t > 0 && used + heightOf(t - 1) <= hgt) used += heightOf(--t);
    if (t > top_) setTop(t);
}
void ListBox::onScroll(bool vertical, u16 code, int pos) {
    if (!vertical && !columns()) {
        const int page = std::max(1, clientRect().w() * 3 / 4), maxX = std::max(0, extent_ - clientRect().w());
        int x = xoff_;
        switch (code) {
        case SB_LINEUP: x -= 10; break;
        case SB_LINEDOWN: x += 10; break;
        case SB_PAGEUP: x -= page; break;
        case SB_PAGEDOWN: x += page; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: x = pos; break;
        case SB_TOP: x = 0; break;
        case SB_BOTTOM: x = maxX; break;
        default: return;
        }
        x = std::clamp(x, 0, maxX);
        if (x != xoff_) { xoff_ = x; updateScroll(); repaint(); }
        return;
    }
    const int unit = columns() ? perColumn() : 1;
    const int page = columns() ? unit * std::max(1, clientRect().w() / columnWidth()) : std::max(1, visibleCount() - 1);
    switch (code) {
    case SB_LINEUP: setTop(top_ - unit); break;
    case SB_LINEDOWN: setTop(top_ + unit); break;
    case SB_PAGEUP: setTop(top_ - page); break;
    case SB_PAGEDOWN: setTop(top_ + page); break;
    case SB_THUMBTRACK: case SB_THUMBPOSITION: setTop(pos * unit); break;
    case SB_TOP: setTop(0); break;
    case SB_BOTTOM: setTop(count()); break;
    default: break;
    }
}
void ListBox::fitHeight() {
    // Without LBS_NOINTEGRALHEIGHT the box shrinks until no item is cut off.
    if ((style() & (LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWVARIABLE)) || combo || sizing_) return;
    Wnd* w = self();
    if (!w) return;
    const int hgt = w->client.h(), cut = hgt >= itemH_ ? hgt % itemH_ : 0;
    if (!cut) return;
    sizing_ = true;
    setWindowPos(h, 0, 0, 0, w->window.w(), w->window.h() - cut, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    sizing_ = false;
}

// ---- painting ------------------------------------------------------------------------------------
void ListBox::drawText(HDC16 dc, const std::string& s, int x, int y, const Rect& clip) {
    if (s.find('\t') == std::string::npos || !(style() & LBS_USETABSTOPS)) { gdi::textOut(dc, x, y, s, &clip); return; }
    const int origin = x;
    size_t from = 0;
    for (;;) {
        const size_t tab = s.find('\t', from);
        const std::string_view seg = std::string_view(s).substr(from, tab == std::string::npos ? std::string::npos : tab - from);
        int w = 0, hh = 0;
        if (!seg.empty()) {
            gdi::textOut(dc, x, y, seg, &clip);
            gdi::textExtent(dc, seg, w, hh);
        }
        if (tab == std::string::npos) return;
        x += w;
        const int rel = x - origin;
        int next = -1;
        if (tabs_.size() > 1) {
            for (int t : tabs_) if (t > rel) { next = t; break; }
        }
        if (next < 0) {
            const int step = tabs_.size() == 1 ? tabs_[0] : 8 * dialogUnitX(dc);
            next = (rel / std::max(1, step) + 1) * std::max(1, step);
        }
        x = origin + next;
        from = tab + 1;
    }
}

Region ListBox::opening() const {
    Wnd* w = self();
    return w ? fieldOpening(w, w->window.offset(-w->client.left, -w->client.top), ring_) : Region();
}

// WM_DRAWITEM. i = -1 stands for the place of the first item of an empty list: the owner shows the focus there.
void ListBox::askOwner(HDC16 dc, int i, u16 action, const Rect& r) {
    Wnd* w = self();
    const HWND16 o = owner();
    if (!w || !o) return;
    const LbItem* it = item(i);
    DrawItem d;
    ownerIds(d.ctlType, d.ctlId, d.item);
    d.itemId = u16(i);
    d.action = action;
    d.state = u16((it && isSelected(i) ? ODS_SELECTED : 0) | (focused_ && (!it || i == caret_) ? ODS_FOCUS : 0) |
                  (w->enabled() ? 0 : ODS_DISABLED));
    d.dc = dc;
    d.rc = r;
    d.data = it ? it->data : 0;
    {
        // The program fills the whole rectangle; the frame and the focus ring around the list stay.
        ClipScope inside(dc, opening());
        sendDrawItem(o, d);
    }
    gdi::selectObject(dc, fontOrSystem(font));
}

void ListBox::drawOne(HDC16 dc, int i, u16 action, HGDIOBJ16 brush, u32 textColor) {
    const Rect r = itemRect(i), c = clientRect();
    const Rect vis = r.intersect(c);
    if (vis.empty()) return;
    Wnd* w = self();
    if (!w) return;
    const bool sel = isSelected(i), foc = focused_ && i == caret_;
    if (ownerDraw()) {
        if (!owner()) return;
        ClipScope clip(dc, vis);
        if (action & ODA_DRAWENTIRE) paintFieldBack(h, dc, ring_, brush, vis);
        gdi::setTextColor(dc, textColor);
        askOwner(dc, i, action, r);
        return;
    }
    if (action == ODA_FOCUS && !multi() && cur_ >= 0) return;  // the selection already shows the focus
    ClipScope clip(dc, vis);
    if (action != ODA_DRAWENTIRE || popup) paintFieldBack(h, dc, ring_, brush, vis);
    u32 color = textColor;
    if (!w->enabled()) color = gdi::sysColor(COLOR_GRAYTEXT);
    if (sel) {
        Rect row{std::max(r.left, c.left) + 2, r.top, std::min(r.right, c.right) - 2, r.bottom};
        if (columns()) row = {r.left + 2, r.top, r.right - 2, r.bottom};
        // Neighbouring selected rows join into one block: let the round ends fall outside the clip.
        if (!columns()) {
            if (isSelected(i - 1)) row.top -= 8;
            if (isSelected(i + 1)) row.bottom += 8;
        }
        // The first and the last row reach below the frame of the list.
        const Rect in = fieldInner(w);
        if (columns() || !isSelected(i - 1)) row.top = std::max(row.top, in.top);
        if (columns() || !isSelected(i + 1)) row.bottom = std::min(row.bottom, in.bottom);
        ClipScope inside(dc, opening());
        gdi::PartState st;
        st.focused = active();
        st.windowActive = active() && (popup || windowActive());
        st.disabled = !w->enabled();
        gdi::drawPart(dc, popup ? gdi::Part::MenuSelection : gdi::Part::SelectionRow, st, row);
        if (w->enabled()) color = gdi::sysColor(st.windowActive ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
    }
    gdi::setBkMode(dc, 1);
    gdi::setTextColor(dc, color);
    const int fh = gdi::fontInfo(dc).height;
    const LbItem* it = item(i);
    if (!it) return;                                           // the parent gave the colours, and may have emptied the list
    ClipScope inside(dc, opening());                           // the letters of a row that is cut off end at the frame
    drawText(dc, std::string(it->text), r.left + kTextX, r.top + (r.h() - fh) / 2, vis);
    gdi::setTextColor(dc, textColor);
    if (foc && !sel && !popup && keyboardCues() && (multi() || cur_ < 0))      // all four sides of it, also around the first and the last row
        gdi::drawFocusRect(dc, Rect{vis.left + 1, r.top, vis.right - 1, r.bottom}.intersect(fieldInner(w)));
}

void ListBox::paint(HDC16 dc, const Rect& area) {
    HGDIOBJ16 brush = ctlColor(h, dc, CTLCOLOR_LISTBOX);
    if (!alive()) return;
    const u32 textColor = gdi::setTextColor(dc, 0);
    gdi::setTextColor(dc, textColor);
    paintFieldBack(h, dc, ring_, brush, area);
    if (!count() && ownerDraw() && focused_) {
        ClipScope clip(dc, area);
        askOwner(dc, -1, ODA_FOCUS, itemRect(0));
        return;
    }
    for (int i = top_; i < count(); i++) {
        const Rect r = itemRect(i);
        if (columns() ? r.left >= clientRect().right : r.top >= clientRect().bottom) break;
        if (r.intersect(area).empty()) continue;
        drawOne(dc, i, ODA_DRAWENTIRE, brush, textColor);
        if (!alive()) return;
    }
}
void ListBox::redrawItem(int i, u16 action) {
    // An empty owner-drawn list has something to say about the focus as well.
    const bool empty = !count() && ownerDraw() && action == ODA_FOCUS;
    if ((!item(i) && !empty) || !redraw_ || !shown()) return;
    if (empty) i = 0;
    const Rect vis = itemRect(i).intersect(clientRect());
    if (vis.empty()) return;
    // An item that waits for WM_PAINT is drawn then, with its final state.
    if (Wnd* w = self(); w && w->update.intersects(vis)) { invalidate(h, &vis, false); return; }
    CtlDC dc(h, font);
    if (!dc) return;
    HGDIOBJ16 brush = ctlColor(h, dc, CTLCOLOR_LISTBOX);
    if (!alive() || (!item(i) && !empty)) return;
    const u32 textColor = gdi::setTextColor(dc, 0);
    gdi::setTextColor(dc, textColor);
    if (empty) { ClipScope clip(dc, vis); askOwner(dc, -1, action, itemRect(0)); }
    else drawOne(dc, i, action, brush, textColor);
}

// ---- selection -----------------------------------------------------------------------------------
void ListBox::moveCaret(int i, bool scroll) {
    if (i == caret_) { if (scroll) ensureVisible(i); return; }
    const int old = caret_;
    if (focused_ && (ownerDraw() || multi())) {
        // Take the focus mark off the old item first: owner-drawn marks are often XORed.
        focused_ = false;
        redrawItem(old, ODA_FOCUS);
        if (!alive()) return;
        focused_ = true;
    }
    caret_ = i;
    if (scroll) ensureVisible(i);
    if (alive() && focused_ && (ownerDraw() || multi())) redrawItem(caret_, ODA_FOCUS);
}
void ListBox::select(int i, bool scroll) {
    if (multi()) return;
    if (!item(i)) i = -1;
    const int old = cur_;
    if (i != old) {
        const bool hadFocus = focused_;
        const int oldCaret = caret_;
        if (hadFocus && ownerDraw() && oldCaret != i) {
            focused_ = false;
            redrawItem(oldCaret, ODA_FOCUS);
            if (!alive()) return;
        }
        cur_ = i;
        if (item(old)) redrawItem(old, ODA_SELECT);
        if (!alive()) return;
        focused_ = hadFocus && !ownerDraw();
        if (i >= 0) {
            caret_ = anchor_ = i;
            if (scroll) ensureVisible(i);
            if (alive()) redrawItem(i, ODA_SELECT);
        }
        if (!alive()) return;
        focused_ = hadFocus;
        if (hadFocus && ownerDraw() && oldCaret != i) redrawItem(caret_, ODA_FOCUS);
    } else if (i >= 0) {
        caret_ = anchor_ = i;
        if (scroll) ensureVisible(i);
    }
}
void ListBox::selectRange(int a, int b, bool on) {
    if (a > b) std::swap(a, b);
    a = std::max(a, 0);
    b = std::min(b, count() - 1);
    for (int i = a; i <= b; i++) {
        if (i >= count()) return;
        LbItem& it = items_[size_t(i)];
        if (it.sel == on) continue;
        it.sel = on;
        redrawItem(i, ODA_SELECT);
        if (!alive()) return;
    }
}
u32 ListBox::setSel(u16 on, int index) {
    if (!multi()) return kErr;
    if (index == -1) { selectRange(0, count() - 1, on); return 0; }
    if (!item(index)) return kErr;
    selectRange(index, index, on);
    if (alive() && on) { moveCaret(index, false); if (alive()) { anchor_ = index; ensureVisible(index); } }
    return 0;
}

// ---- keyboard ------------------------------------------------------------------------------------
void ListBox::onKey(u16 vk) {
    if (style() & LBS_WANTKEYBOARDINPUT) {
        const s16 r = s16(sendParent(h, WM_VKEYTOITEM, vk, make32(h, u16(caret_))));
        if (!alive() || r == -2) return;
        if (r >= 0) {
            if (multi()) { selectRange(0, count() - 1, false); if (alive()) selectRange(r, r, true); if (alive()) moveCaret(r, true); }
            else select(r, true);
            notify(LBN_SELCHANGE);
            return;
        }
    }
    const int n = count();
    if (!n) return;
    const int per = columns() ? perColumn() : 1;
    const int page = std::max(1, visibleCount() - 1);
    const int from = multi() ? caret_ : (cur_ >= 0 ? cur_ : -1);
    int to;
    switch (vk) {
    case VK_UP: to = from < 0 ? n - 1 : from - 1; break;
    case VK_DOWN: to = from < 0 ? caret_ : from + 1; break;
    case VK_LEFT: if (!columns()) { if (wantH_) { onScroll(false, SB_LINEUP, 0); return; } to = from - 1; } else to = from - per < 0 ? from : from - per; break;
    case VK_RIGHT: if (!columns()) { if (wantH_) { onScroll(false, SB_LINEDOWN, 0); return; } to = from + 1; } else to = from + per >= n ? from : from + per; break;
    case VK_PRIOR: to = from > top_ ? top_ : from - page; break;
    case VK_NEXT: {
        const int lastVisible = top_ + visibleCount() - 1;
        to = from < lastVisible ? lastVisible : from + page;
        break;
    }
    case VK_HOME: to = 0; break;
    case VK_END: to = n - 1; break;
    case VK_SPACE:
        if (!multi()) return;
        if (extended() && !keyState(VK_CONTROL)) {
            selectRange(0, caret_ - 1, false);
            if (alive()) selectRange(caret_ + 1, count() - 1, false);
            if (alive()) selectRange(caret_, caret_, true);
        } else if (item(caret_)) {
            const bool on = !items_[size_t(caret_)].sel;
            selectRange(caret_, caret_, on);
        }
        anchor_ = caret_;
        notify(LBN_SELCHANGE);
        return;
    default: return;
    }
    to = std::clamp(to, 0, n - 1);
    if (!multi()) {
        const int old = cur_;
        select(to, true);
        if (alive() && cur_ != old) notify(LBN_SELCHANGE);
        return;
    }
    const bool shift = keyState(VK_SHIFT), ctrl = keyState(VK_CONTROL);
    if (to == caret_ && !shift) {
        // At the end of the list the caret stays, but its item still becomes the only selected one.
        if (!extended() || ctrl) return;
        bool only = true;
        for (int i = 0; i < n && only; i++) only = items_[size_t(i)].sel == (i == to);
        if (only) return;
    }
    if (extended() && !ctrl) {
        const int a = shift ? anchor_ : to;
        const int lo = std::min(a, to), hi = std::max(a, to);
        selectRange(0, lo - 1, false);
        if (alive()) selectRange(hi + 1, count() - 1, false);
        if (alive()) selectRange(lo, hi, true);
        if (!alive()) return;
        moveCaret(to, true);
        if (!alive()) return;
        if (!shift) anchor_ = to;
        notify(LBN_SELCHANGE);
    } else {
        moveCaret(to, true);
    }
}
void ListBox::onChar(u8 ch) {
    if (!hasStrings()) {
        if (!(style() & LBS_WANTKEYBOARDINPUT)) return;
        const s16 r = s16(sendParent(h, WM_CHARTOITEM, ch, make32(h, u16(caret_))));
        if (!alive() || r < 0) return;
        if (multi()) { selectRange(r, r, true); if (alive()) moveCaret(r, true); } else select(r, true);
        notify(LBN_SELCHANGE);
        return;
    }
    if (ch < 0x20 || (ch == ' ' && (typed_.empty() || multi()))) return;
    // Type-ahead: quickly typed letters extend the search, a pause starts a new one. Repeating one
    // letter steps through the items as in Windows.
    const u32 now = sched::ticks();
    if (now - typedAt_ > 800) typed_.clear();
    typedAt_ = now;
    typed_ += char(ch);
    const int from = multi() ? caret_ : cur_;
    int i = typed_.size() > 1 ? findString(from - 1, typed_, false) : findString(from, typed_, false);
    if (i < 0 && typed_.size() > 1) {
        typed_.assign(1, char(ch));
        i = findString(from, typed_, false);
    }
    if (i < 0) return;
    if (multi()) {
        if (extended()) { selectRange(0, count() - 1, false); if (alive()) selectRange(i, i, true); }
        if (alive()) { moveCaret(i, true); anchor_ = i; }
        if (alive() && extended()) notify(LBN_SELCHANGE);
    } else {
        const int old = cur_;
        select(i, true);
        if (alive() && cur_ != old) notify(LBN_SELCHANGE);
    }
}

// ---- mouse ---------------------------------------------------------------------------------------
void ListBox::hover(Point p) {
    const int i = itemAt(p);
    if (i >= 0 && i != cur_) select(i, false);
}
void ListBox::onButtonDown(Point p, u16 keys, bool dbl) {
    setKeyboardCues(false);
    if (popup) {
        // The dropped list holds the capture: clicks may be anywhere.
        Wnd* w = self();
        if (!w) return;
        const Point sp = clientToScreen(w, p);
        if (clientRect().contains(p.x, p.y)) { pressedInside_ = true; hover(p); return; }
        const Rect bar = scrollBarRect(h, SB_VERT).offset(w->window.left, w->window.top);
        if ((w->style & WS_VSCROLL) && bar.contains(sp.x, sp.y)) {
            trackScrollBar(h, SB_VERT, sp);
            if (shown()) setCapture(h);
            return;
        }
        comboListCancel(combo);
        return;
    }
    if (focus() != h) {
        if (combo) setFocus(combo); else setFocus(h);
        if (!alive()) return;
    }
    const int i = itemAt(p);
    // The File Manager starts drag and drop from this undocumented question to the parent.
    if (i >= 0 && !dbl && !combo) {
        const u16 r = u16(sendParent(h, WM_LBTRACKPOINT, u16(i), make32(u16(p.x), u16(p.y))));
        if (!alive() || r == 1 || !item(i)) return;    // the parent may have emptied or filled the list anew
        if (r == 2) {
            if (multi()) {
                selectRange(0, count() - 1, false);
                if (alive()) selectRange(i, i, true);
                if (alive()) moveCaret(i, true);
                anchor_ = i;
            } else select(i, true);
            notify(LBN_SELCHANGE);
            return;
        }
    }
    if (dbl) {
        if (i < 0) return;
        if (!multi()) select(i, true);
        else if (!extended()) {
            // The first click already toggled the item.
            moveCaret(i, true);
        }
        if (alive()) notify(LBN_DBLCLK);
        return;
    }
    if (i < 0) return;
    selAtDown_ = cur_;
    capture_ = true;
    setCapture(h);
    if (!multi()) { select(i, true); return; }
    const bool shift = (keys & MK_SHIFT) != 0, ctrl = (keys & MK_CONTROL) != 0;
    if (!extended()) {
        dragSelect_ = false;
        const bool on = !items_[size_t(i)].sel;
        moveCaret(i, false);
        if (alive() && item(i)) selectRange(i, i, on);
        anchor_ = i;
    } else {
        dragSelect_ = true;
        dragTurnsOn_ = true;
        if (shift) {
            const int lo = std::min(anchor_, i), hi = std::max(anchor_, i);
            if (!ctrl) {
                selectRange(0, lo - 1, false);
                if (alive()) selectRange(hi + 1, count() - 1, false);
            }
            if (alive()) selectRange(lo, hi, true);
        } else if (ctrl) {
            dragTurnsOn_ = !items_[size_t(i)].sel;
            selectRange(i, i, dragTurnsOn_);
            anchor_ = i;
        } else {
            selectRange(0, i - 1, false);
            if (alive()) selectRange(i + 1, count() - 1, false);
            if (alive()) selectRange(i, i, true);
            anchor_ = i;
        }
        dragFrom_ = i;
        if (alive()) moveCaret(i, false);
    }
}
void ListBox::onDrag(Point p) {
    const Rect c = clientRect();
    int i = itemAt(p);
    const bool outside = columns() ? (p.x < 0 || p.x >= c.right) : (p.y < 0 || p.y >= c.bottom);
    if (outside) {
        if (!timer_) timer_ = setTimer(h, kScrollTimer, 60, FarPtr());
        const int step = columns() ? perColumn() : 1;
        const bool back = columns() ? p.x < 0 : p.y < 0;
        setTop(top_ + (back ? -step : step));
        if (!alive()) return;
        if (columns()) i = itemAt({std::clamp(p.x, 0, c.right - 1), std::clamp(p.y, 0, c.bottom - 1)});
        else i = back ? top_ : std::min(count() - 1, top_ + visibleCount() - 1);
    } else if (timer_) {
        killTimer(h, timer_);
        timer_ = 0;
    }
    if (i < 0) i = itemAt({std::clamp(p.x, 0, std::max(0, c.right - 1)), std::clamp(p.y, 0, std::max(0, c.bottom - 1))});
    if (i < 0) return;
    if (!multi()) { select(i, !outside); return; }
    if (!extended() || !dragSelect_ || i == caret_) return;
    const int prev = caret_;
    const int lo = std::min(dragFrom_, i), hi = std::max(dragFrom_, i);
    selectRange(std::min(prev, lo), lo - 1, false);
    if (alive()) selectRange(hi + 1, std::max(prev, hi), false);
    if (alive()) selectRange(lo, hi, dragTurnsOn_);
    if (alive()) moveCaret(i, false);
}
void ListBox::onButtonUp(Point p) {
    if (popup) {
        const int i = itemAt(p);
        // A press on the combo box itself may be dragged into the list and released there.
        if (i >= 0) { select(i, false); if (alive()) comboListPicked(combo); }
        else if (pressedInside_) pressedInside_ = false;
        return;
    }
    if (!capture_) return;
    capture_ = false;
    if (timer_) { killTimer(h, timer_); timer_ = 0; }
    if (capture() == h) releaseCapture();
    if (!alive()) return;
    if (!multi() && cur_ >= 0) ensureVisible(cur_);
    notify(LBN_SELCHANGE);
}

// ---- messages ------------------------------------------------------------------------------------
u32 ListBox::proc(u16 msg, u16 wp, u32 lp) {
    Wnd* w = self();
    const s16 idx = s16(wp);
    switch (msg) {
    case WM_NCCREATE: {
        wantV_ = w->style & WS_VSCROLL;
        wantH_ = w->style & WS_HSCROLL;
        if (columns()) wantV_ = false;
        w->sb[0] = w->sb[1] = {};
        // The bars appear when there is something to scroll.
        if (!(w->style & LBS_DISABLENOSCROLL)) w->style &= ~(WS_VSCROLL | WS_HSCROLL);
        else if (!wantV_) w->style &= ~WS_VSCROLL;
        return defWindowProc(h, msg, wp, lp);
    }
    case WM_CREATE:
        measureFixed();
        if (ownerDraw() && !variable() && !combo) itemH_ = measureItem(0, 0, itemH_);
        if (alive()) { updateScroll(); fitHeight(); }
        return 0;
    case WM_DESTROY:
        if (ownerDraw()) reset();
        return 0;
    case WM_NCDESTROY:
        if (timer_) killTimer(h, timer_);
        w->ctl.reset();
        return defWindowProc(h, msg, wp, lp);
    case WM_ERASEBKGND:
        return 1;
    case WM_NCPAINT:
        if (!nativeFramed(w)) return defWindowProc(h, msg, wp, lp);
        paintFrameNc(h, ring_);
        return 0;
    case WM_PAINT: {
        CtlPaint ps(h, wp);
        if (!redraw_) { dirty_ = true; return 0; }
        gdi::saveLayer(ps.dc);
        gdi::selectObject(ps.dc, fontOrSystem(font));
        paint(ps.dc, ps.rcPaint);
        gdi::selectObject(ps.dc, gdi::stock(SYSTEM_FONT));
        gdi::restoreLayer(ps.dc);
        return 0;
    }
    case WM_SIZE:
        if (!sizing_) {
            fitHeight();
            if (!alive()) return 0;
            updateScroll();
        }
        if (alive()) invalidate(h, nullptr, false);
        return 0;
    case WM_SETREDRAW:
        if (wp && !redraw_) {
            redraw_ = true;
            // As in Windows this does not repaint by itself, but the scroll bars become right again.
            updateScroll();
            if (dirty_ && alive()) { dirty_ = false; invalidate(h, nullptr, false); }
        } else if (!wp) {
            redraw_ = false;
        }
        return 0;
    case WM_ENABLE:
        repaint(false);
        return 0;
    case WM_SETFONT:
        font = wp;
        if (!ownerDraw()) {
            measureFixed();
            fitHeight();
            if (alive()) updateScroll();
        }
        if (alive() && lo16(lp)) repaint(false);
        return 0;
    case WM_GETFONT:
        return font;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_MOUSEACTIVATE:
        if (popup) return MA_NOACTIVATE;
        return defWindowProc(h, msg, wp, lp);
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        focused_ = ring_ = msg == WM_SETFOCUS;
        if (!focused_ && capture_) { capture_ = false; if (capture() == h) releaseCapture(); }
        if (!alive()) return 0;
        redrawFrame(h, focused_);
        if (ownerDraw()) redrawItem(caret_, ODA_FOCUS);
        else {
            // The selection changes between the active and the grey colour.
            for (int i = top_; i < count() && alive(); i++) {
                if (itemRect(i).top >= clientRect().bottom && !columns()) break;
                if (isSelected(i) || i == caret_) redrawItem(i, ODA_SELECT);
            }
        }
        if (alive()) notify(focused_ ? LBN_SETFOCUS : LBN_KILLFOCUS);
        return 0;
    case WM_VSCROLL:
    case WM_HSCROLL:
        onScroll(msg == WM_VSCROLL, wp, s16(lo16(lp)));
        return 0;
    case WM_KEYDOWN:
        onKey(wp);
        return 0;
    case WM_CHAR:
        onChar(u8(wp));
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        onButtonDown({s16(lo16(lp)), s16(hi16(lp))}, wp, msg == WM_LBUTTONDBLCLK);
        return 0;
    case WM_MOUSEMOVE:
        if (popup) {
            Point p{s16(lo16(lp)), s16(hi16(lp))};
            const Rect c = clientRect();
            if (c.contains(p.x, p.y)) { hover(p); if (timer_) { killTimer(h, timer_); timer_ = 0; } }
            else if (pressedInside_ && (wp & MK_LBUTTON) && !timer_ && (p.y < 0 || p.y >= c.bottom)) timer_ = setTimer(h, kScrollTimer, 60, FarPtr());
        } else if (capture_) onDrag({s16(lo16(lp)), s16(hi16(lp))});
        return 0;
    case WM_TIMER:
        if (wp != kScrollTimer) return defWindowProc(h, msg, wp, lp);
        if (popup || capture_) {
            const Point p = screenToClient(w, cursorPos());
            if (popup) {
                if (p.y < 0) { setTop(top_ - 1); if (alive()) select(top_, false); }
                else if (p.y >= clientRect().bottom) { setTop(top_ + 1); if (alive()) select(std::min(count() - 1, top_ + visibleCount() - 1), false); }
                else if (timer_) { killTimer(h, timer_); timer_ = 0; }
            } else onDrag(p);
        } else if (timer_) { killTimer(h, timer_); timer_ = 0; }
        return 0;
    case WM_LBUTTONUP:
        if (timer_) { killTimer(h, timer_); timer_ = 0; }
        onButtonUp({s16(lo16(lp)), s16(hi16(lp))});
        return 0;
    case WM_QUERYDROPOBJECT:
    case WM_DROPOBJECT:
    case WM_DRAGSELECT:
    case WM_DRAGMOVE: {
        // The owner decides about a drop. It learns the item under the pointer from the control data.
        const FarPtr ds(lp);
        if (popup || !w->parent || !mem::valid(ds, 18, true)) return defWindowProc(h, msg, wp, lp);
        mem::wr32(ds + 14, u32(itemAt({s16(mem::rd16(ds + 10)), s16(mem::rd16(ds + 12))})));
        return sendMsg(w->parent->h, msg, wp, lp);
    }
    case WM_CANCELMODE:
        if (popup) comboListCancel(combo);
        else if (capture_) { capture_ = false; releaseCapture(); notify(LBN_SELCANCEL); }
        return 0;

    case LB_ADDSTRING:
        return u32(s32(add(FarPtr(lp), lp)));
    case LB_INSERTSTRING: {
        if (idx < -1 || idx > count()) return kErr;
        LbItem it;
        if (hasStrings()) it.text = lp ? mem::str(FarPtr(lp)) : std::string(); else it.data = lp;
        return u32(s32(insertAt(idx == -1 ? count() : idx, std::move(it))));
    }
    case LB_DELETESTRING:
        return u32(s32(remove(idx)));
    case LB_RESETCONTENT:
        reset();
        return 0;
    case LB_GETCOUNT:
        return u32(count());
    case LB_SETSEL:
        return setSel(wp, s16(lo16(lp)));
    case LB_SELITEMRANGE:
        if (!multi()) return kErr;
        selectRange(lo16(lp), hi16(lp), wp);
        return 0;
    case LB_GETSEL:
        if (!item(idx)) return kErr;
        return isSelected(idx);
    case LB_SETCURSEL:
        if (multi()) return kErr;
        if (idx == -1) { select(-1, false); return kErr; }
        if (!item(idx)) return kErr;
        select(idx, true);
        return u32(idx);
    case LB_GETCURSEL:
        return u32(s32(multi() ? (count() ? caret_ : -1) : cur_));
    case LB_GETTEXT: {
        const LbItem* it = item(idx);
        if (!it || !lp) return kErr;
        if (!hasStrings()) { mem::wr32(FarPtr(lp), it->data); return 4; }
        return u32(mem::putStr(FarPtr(lp), it->text, it->text.size() + 1));
    }
    case LB_GETTEXTLEN: {
        const LbItem* it = item(idx);
        return !it ? kErr : hasStrings() ? u32(it->text.size()) : 4;
    }
    case LB_SELECTSTRING:
    case LB_FINDSTRING:
    case LB_FINDSTRINGEXACT: {
        int i = -1;
        if (hasStrings()) i = lp ? findString(idx, mem::str(FarPtr(lp)), msg == LB_FINDSTRINGEXACT) : -1;
        else {
            const int n = count();
            LbItem key;
            key.data = lp;
            const int after = idx < -1 || idx >= n ? -1 : idx;
            for (int k = 1; k <= n && i < 0 && alive(); k++) {
                const int c = (after + k) % n;
                if (!item(c)) break;             // gone since: the parent compares, and may change the list
                if (sorted() ? compareItems(items_[size_t(c)], c, key, -1) == 0 : items_[size_t(c)].data == lp) i = c;
            }
        }
        if (i < 0 || !alive()) return kErr;
        if (msg == LB_SELECTSTRING) { if (multi()) { selectRange(i, i, true); if (alive()) moveCaret(i, true); } else select(i, true); }
        return u32(i);
    }
    case LB_DIR:
        return lp ? u32(s32(listDirectory(h, wp, mem::str(FarPtr(lp)), false))) : kErr;
    case LB_ADDFILE:
        return lp ? u32(s32(listDirectory(h, DDL_HIDDEN | DDL_SYSTEM | DDL_READONLY, mem::str(FarPtr(lp)), false))) : kErr;
    case LB_GETTOPINDEX:
        return u32(top_);
    case LB_SETTOPINDEX:
        if (idx < 0 || (idx && idx >= count())) return kErr;
        setTop(idx);
        return 0;
    case LB_GETSELCOUNT:
        if (!multi()) return kErr;
        return u32(std::count_if(items_.begin(), items_.end(), [](const LbItem& i) { return i.sel; }));
    case LB_GETSELITEMS: {
        if (!multi()) return kErr;
        u16 n = 0;
        for (int i = 0; i < count() && n < wp; i++)
            if (items_[size_t(i)].sel) mem::wr16(FarPtr(lp) + 2 * n++, u16(i));
        return n;
    }
    case LB_SETTABSTOPS: {
        tabs_.clear();
        CtlDC dc(h, font);
        const int unit = dc ? dialogUnitX(dc) : 8;
        for (u16 i = 0; i < wp && lp; i++) tabs_.push_back(mem::rd16(FarPtr(lp) + i * 2) * unit / 4);
        invalidate(h, nullptr, false);
        return 1;
    }
    case LB_GETHORIZONTALEXTENT:
        return u32(extent_);
    case LB_SETHORIZONTALEXTENT:
        extent_ = wp;
        xoff_ = std::clamp(xoff_, 0, std::max(0, extent_ - clientRect().w()));
        if (!wp && wantH_ && !columns() && (w->style & WS_HSCROLL) && !(w->style & LBS_DISABLENOSCROLL)) showScrollBar(h, SB_HORZ, false);
        changed();
        return 0;
    case LB_SETCOLUMNWIDTH:
        colW_ = wp;
        changed();
        return 0;
    case LB_GETITEMRECT: {
        if (!lp || idx < 0 || (idx >= count() && !(idx == 0 && !count()))) return kErr;
        Rect r = itemRect(idx);
        r.left = std::max(r.left, columns() ? r.left : 0);
        if (!columns()) r.right = clientRect().right;
        mem::wrRect(FarPtr(lp), r);
        return 1;
    }
    case LB_GETITEMDATA:
        return item(idx) ? items_[size_t(idx)].data : kErr;
    case LB_SETITEMDATA:
        if (!item(idx)) return kErr;
        items_[size_t(idx)].data = lp;
        return 0;
    case LB_SETANCHORINDEX:
        anchor_ = std::clamp<int>(idx, 0, std::max(0, count() - 1));
        return 0;
    case LB_GETANCHORINDEX:
        return u32(anchor_);
    case LB_SETCARETINDEX:
        if (!item(idx)) return kErr;
        if (multi()) moveCaret(idx, !lo16(lp) || idx < top_ || idx > top_ + visibleCount());
        return 0;
    case LB_GETCARETINDEX:
        return u32(caret_);
    case LB_SETITEMHEIGHT: {
        const int v = lo16(lp) & 0xFF;
        if (!v) return kErr;
        if (variable()) { if (!item(idx)) return kErr; items_[size_t(idx)].height = v; }
        else itemH_ = v;
        changed();
        return 0;
    }
    case LB_GETITEMHEIGHT:
        if (variable() && !item(idx) && !(idx == 0 && !count())) return kErr;
        return u32(heightOf(idx));
    case LBCB_CARETON:
    case LBCB_CARETOFF:
        return 0;
    case WM_GETTEXTLENGTH:
    case WM_GETTEXT:
    case WM_SETTEXT:
    default:
        return defWindowProc(h, msg, wp, lp);
    }
}

namespace {
u32 listProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    auto c = ctlEnsure<ListBox>(h);
    return c ? c->proc(msg, wp, lp) : defWindowProc(h, msg, wp, lp);
}
u32 comboListProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    auto c = ctlEnsure<ListBox>(h);
    if (!c) return defWindowProc(h, msg, wp, lp);
    if (msg == WM_NCCREATE && lp) {
        const u32 p = mem::rd32(FarPtr(lp));  // CREATESTRUCT.lpCreateParams
        c->combo = lo16(p);
        c->popup = hi16(p) != 0;
    }
    return c->proc(msg, wp, lp);
}
}  // namespace

HWND16 listCombo(HWND16 list) {
    auto l = ctlAs<ListBox>(list);
    return l ? l->combo : 0;
}

HWND16 createComboList(HWND16 combo, u32 lbStyle, bool dropped, u16 id, const Rect& rc) {
    Wnd* c = wnd(combo);
    if (!c) return 0;
    CreateParams p;
    p.className = "ComboLBox";
    p.style = lbStyle;
    p.x = rc.left;
    p.y = rc.top;
    p.w = rc.w();
    p.h = rc.h();
    p.parent = combo;
    p.idOrMenu = dropped ? u16(0) : id;
    p.hInst = c->hInst;
    p.lpParam = FarPtr(make32(combo, dropped));
    return createWindow(p);
}

void registerListClasses() {
    registerBuiltinClass("LISTBOX", CS_DBLCLKS | CS_GLOBALCLASS, listProc, 2, IDC_ARROW);
    registerBuiltinClass("ComboLBox", CS_DBLCLKS | CS_GLOBALCLASS | CS_SAVEBITS, comboListProc, 2, IDC_ARROW);
}

// ---- directory lists -----------------------------------------------------------------------------
namespace {
std::string lowerStr(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = char(text::lower(u8(c)));
    return r;
}
// Position behind the last ':' or '\\'.
size_t leafPos(std::string_view s) {
    const size_t p = s.find_last_of("\\/:");
    return p == std::string_view::npos ? 0 : p + 1;
}
struct DirRequest {
    std::string dir, pattern;    // dir ends in a separator, or is empty
};
DirRequest splitSpec(std::string_view spec) {
    const size_t p = leafPos(spec);
    return {std::string(spec.substr(0, p)), std::string(spec.substr(p))};
}
}  // namespace

int listDirectory(HWND16 list, u16 attrs, std::string_view spec, bool combo) {
    const u16 add = combo ? CB_ADDSTRING : LB_ADDSTRING;
    int last = -1;
    bool any = false;
    auto put = [&](const std::string& s) {
        const u32 r = sendMsgStr(list, add, 0, s);
        if (s32(r) >= 0) last = s32(r);
        any = true;
    };
    const DirRequest q = splitSpec(spec);
    const u8 mask = u8(attrs & (DDL_READONLY | DDL_HIDDEN | DDL_SYSTEM | DDL_ARCHIVE));
    const bool exclusive = attrs & DDL_EXCLUSIVE;
    dos::FindState st;
    dos::FindData fd;
    if (!q.pattern.empty() || !(attrs & (DDL_DIRECTORY | DDL_DRIVES))) {
        const std::string pat = q.pattern.empty() ? "*.*" : q.pattern;
        if (!exclusive || (attrs & (DDL_READONLY | DDL_HIDDEN | DDL_SYSTEM | DDL_ARCHIVE)))
            for (bool ok = dos::findFirst(q.dir + pat, dos::kHidden | dos::kSystem | dos::kReadOnly, st, fd); ok; ok = dos::findNext(st, fd)) {
                const u8 a = fd.info.attr;
                if (a & (dos::kDirectory | dos::kLabel)) continue;
                if ((a & (dos::kHidden | dos::kSystem)) & ~mask) continue;
                if (exclusive && !(a & mask)) continue;
                put(lowerStr(fd.name));
                if (!wnd(list)) return -1;
            }
    }
    if (attrs & DDL_DIRECTORY) {
        for (bool ok = dos::findFirst(q.dir + "*.*", dos::kDirectory | dos::kLinks | (attrs & DDL_HIDDEN ? dos::kHidden : 0) | (attrs & DDL_SYSTEM ? dos::kSystem : 0), st, fd);
             ok; ok = dos::findNext(st, fd)) {
            if (!(fd.info.attr & dos::kDirectory) || fd.name == ".") continue;
            put("[" + lowerStr(fd.name) + "]");
            if (!wnd(list)) return -1;
        }
    }
    if (attrs & DDL_DRIVES)
        for (int d = 0; d < 26; d++)
            if (vfs::driveMounted(d)) {
                put(std::string("[-") + char('a' + d) + "-]");
                if (!wnd(list)) return -1;
            }
    return any ? last : -1;
}

int dlgDirList(HWND16 dlg, FarPtr pathSpec, u16 listId, u16 staticId, u16 attrs, bool combo) {
    Wnd* d = wnd(dlg);
    if (!d) return 0;
    std::string spec = pathSpec ? mem::str(pathSpec) : std::string();
    // Split "c:\dir\*.txt" into the directory to change to and the pattern. A name without wildcards
    // that is a directory is one.
    auto hasWild = [](std::string_view s) { return s.find_first_of("*?") != std::string_view::npos; };
    DirRequest q = splitSpec(spec);
    if (!q.pattern.empty() && !hasWild(q.pattern)) {
        // Any other name is no search path. Programs tell from the 0 that a file name was typed.
        if (q.pattern != "." && q.pattern != ".." && !dos::isDir(spec)) return 0;
        q = {spec + "\\", ""};
    }
    if (q.pattern.empty()) q.pattern = "*.*";
    if (!q.dir.empty()) {
        std::string dir = q.dir;
        Task* t = sched::cur();
        if (dir.size() >= 2 && dir[1] == ':') {
            const int drive = (dir[0] | 0x20) - 'a';
            if (drive < 0 || drive > 25 || !vfs::driveMounted(drive)) return 0;
            if (t) t->curDrive = u8(drive);
        }
        if (dir.size() > 2 || (dir.size() == 1)) {
            const size_t root = dir.size() >= 3 && dir[1] == ':' ? 3 : 1;
            if (dir.size() > root && (dir.back() == '\\' || dir.back() == '/')) dir.pop_back();
            if (!dos::changeDir(dir)) return 0;
        }
    }
    if (listId) {
        Wnd* l = childFromId(d, listId);
        if (l) {
            const HWND16 lh = l->h;
            sendMsg(lh, WM_SETREDRAW, 0, 0);
            sendMsg(lh, combo ? CB_RESETCONTENT : LB_RESETCONTENT, 0, 0);
            if (wnd(lh)) sendMsgStr(lh, combo ? CB_DIR : LB_DIR, u16(attrs & ~DDL_POSTMSGS), q.pattern);
            if (wnd(lh)) sendMsg(lh, WM_SETREDRAW, 1, 0);
            if (wnd(lh)) invalidate(lh, nullptr, true);
        }
    }
    if (staticId && (d = wnd(dlg))) {
        Task* t = sched::cur();
        std::string cwd;
        if (t) cwd = std::string(1, char('A' + t->curDrive)) + ":\\" + t->curDir[t->curDrive % 26];
        if (Wnd* s = childFromId(d, staticId)) setWindowText(s->h, lowerStr(cwd));
    }
    // The caller's buffer keeps only the pattern.
    if (pathSpec && mem::valid(pathSpec, u32(q.pattern.size() + 1), true)) mem::putStr(pathSpec, q.pattern, q.pattern.size() + 1);
    return 1;
}

bool dlgDirSelect(HWND16 dlg, FarPtr out, u16 cap, u16 listId, bool combo) {
    Wnd* d = wnd(dlg);
    Wnd* l = d ? childFromId(d, listId) : nullptr;
    if (!l || !out) return false;
    const HWND16 lh = l->h;
    const u32 sel = sendMsg(lh, combo ? CB_GETCURSEL : LB_GETCURSEL, 0, 0);
    std::string s;
    if (s32(sel) >= 0) {
        const u32 len = sendMsg(lh, combo ? CB_GETLBTEXTLEN : LB_GETTEXTLEN, u16(sel), 0);
        if (s32(len) >= 0) {
            api::Scratch buf(len + 2);
            sendMsg(lh, combo ? CB_GETLBTEXT : LB_GETTEXT, u16(sel), buf.ptr().v);
            s = mem::str(buf);
        }
    }
    bool dir = false;
    if (s.size() > 2 && s.front() == '[' && s.back() == ']') {
        dir = true;
        s = s.substr(1, s.size() - 2);
        if (s.size() == 3 && s[0] == '-' && s[2] == '-') s = std::string(1, s[1]) + ":";
        else s += "\\";
    }
    mem::putStr(out, s, cap ? std::min<size_t>(cap, s.size() + 1) : s.size() + 1);
    return dir;
}
}  // namespace user
