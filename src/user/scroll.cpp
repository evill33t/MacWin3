// Scroll bars: layout and drawing, the tracking loop, the SCROLLBAR class and the scroll bar API.
#include <algorithm>
#include <exception>
#include <optional>

#include "user/controls.h"

namespace user {
namespace {

// Parts of a bar, in the numbering used for drawScrollBar's pressedPart.
enum Part : u16 { kNone = 0, kUp = 1, kPageUp = 2, kPageDown = 3, kDown = 4, kKnob = 5 };

constexpr int kMinKnob = 18;
constexpr u16 kFirstRepeat = 350, kRepeat = 50;

// The bar being operated right now. There is one mouse, so one is enough.
struct Track {
    const ScrollState* state = nullptr;
    u16 part = kNone;
    bool over = false;     // pointer is on the part
    int pos = 0;           // position shown while the knob is dragged
};
Track g_track;

struct ScrollCtl : Ctl {
    static constexpr Kind kKind = Kind::Scroll;
    ScrollState s;
    bool focused = false;
    explicit ScrollCtl(HWND16 hw) : Ctl(kKind, hw) {}
    bool vertical() const { return style() & SBS_VERT; }
};

bool isVertical(HWND16 h, int bar) {
    if (bar != SB_CTL) return bar == SB_VERT;
    auto c = ctlAs<ScrollCtl>(h);
    return c && c->vertical();
}

u16 partAt(const Rect& bar, bool vertical, const ScrollState& s, Point p) {
    if (!bar.contains(p.x, p.y)) return kNone;
    ScrollLayout l = scrollLayout(bar, vertical, s);
    if (l.upArrow.contains(p.x, p.y)) return kUp;
    if (l.downArrow.contains(p.x, p.y)) return kDown;
    if (!l.hasKnob) return kNone;
    int at = vertical ? p.y : p.x, a = vertical ? l.knob.top : l.knob.left, b = vertical ? l.knob.bottom : l.knob.right;
    return at < a ? kPageUp : at >= b ? kPageDown : kKnob;
}

void paintCtl(ScrollCtl& c, HDC16 dc) {
    Wnd* w = c.self();
    if (!w) return;
    Rect r = c.clientRect();
    HGDIOBJ16 brush = ctlColor(c.h, dc, CTLCOLOR_SCROLLBAR);
    w = c.self();
    if (!w) return;
    if (w->style & SBS_SIZEBOX) {
        gdi::fillRect(dc, r, backdropBrush(c.h, dc));
        gdi::drawPart(dc, gdi::Part::SizeGrip, {}, r);
        return;
    }
    ScrollState s = c.s;
    if (!w->enabled()) s.disabledUp = s.disabledDown = true;
    const bool tracking = g_track.state == &c.s;
    const u16 pressed = tracking && g_track.over ? g_track.part : u16(c.focused && keyboardCues() ? kKnob : kNone);
    if (tracking && g_track.part == kKnob) s.pos = g_track.pos;
    const bool vert = c.vertical();
    // A brush of the program's own (coloured sliders) replaces the native track.
    if (brush && brush != gdi::sysColorBrush(COLOR_SCROLLBAR) && !defaultWindowBrush(brush)) {
        ScrollLayout l = scrollLayout(r, vert, s);
        gdi::PartState up, down, knob;
        up.disabled = s.disabledUp;
        down.disabled = s.disabledDown;
        up.pressed = pressed == kUp;
        down.pressed = pressed == kDown;
        knob.hot = knob.pressed = pressed == kKnob;
        gdi::drawPart(dc, vert ? gdi::Part::ScrollArrowUp : gdi::Part::ScrollArrowLeft, up, l.upArrow);
        gdi::drawPart(dc, vert ? gdi::Part::ScrollArrowDown : gdi::Part::ScrollArrowRight, down, l.downArrow);
        gdi::fillRect(dc, l.track, brush);
        if (l.hasKnob) gdi::drawPart(dc, vert ? gdi::Part::ScrollKnobV : gdi::Part::ScrollKnobH, knob, l.knob);
        return;
    }
    drawScrollBar(dc, r, vert, s, pressed, c.windowActive());
}

void setCtlEnable(ScrollState& s, u16 flags) {
    s.disabledUp = flags & ESB_DISABLE_UP;
    s.disabledDown = flags & ESB_DISABLE_DOWN;
}

// SCROLLBAR controls take their API calls as messages, so that subclassed or replaced controls see them.
constexpr u16 SBM_SETPOS_ = WM_USER, SBM_GETPOS_ = WM_USER + 1, SBM_SETRANGE_ = WM_USER + 2, SBM_GETRANGE_ = WM_USER + 3,
              SBM_ENABLE_ = WM_USER + 4;

void alignCtl(ScrollCtl& c) {
    Wnd* w = c.self();
    if (!w) return;
    Rect r = w->window;
    Point o = toParent(w, {r.left, r.top});
    const u32 st = w->style;
    int x = o.x, y = o.y, cx = r.w(), cy = r.h();
    if (st & SBS_SIZEBOX) {
        if (st & SBS_SIZEBOXBOTTOMRIGHTALIGN) { x += cx - kScrollSize; y += cy - kScrollSize; }
        else if (!(st & SBS_SIZEBOXTOPLEFTALIGN)) return;
        cx = cy = kScrollSize;
    } else if (st & SBS_VERT) {
        if (st & SBS_RIGHTALIGN) x += cx - kScrollSize;
        else if (!(st & SBS_LEFTALIGN)) return;
        cx = kScrollSize;
    } else {
        if (st & SBS_BOTTOMALIGN) y += cy - kScrollSize;
        else if (!(st & SBS_TOPALIGN)) return;
        cy = kScrollSize;
    }
    setWindowPos(c.h, 0, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

u32 scrollBarProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    auto c = ctlEnsure<ScrollCtl>(h);
    if (!c) return defWindowProc(h, msg, wp, lp);
    Wnd* w = wnd(h);
    switch (msg) {
    case WM_NCCREATE:
        // Cardfile passes WS_HSCROLL as well. Taken literally the control would get a window scroll bar inside
        // itself, which talks to the control instead of the parent.
        w->style &= ~u32(WS_HSCROLL | WS_VSCROLL);
        return defWindowProc(h, msg, wp, lp);
    case WM_CREATE:
        alignCtl(*c);
        return 0;
    case WM_NCDESTROY:
        if (g_track.state == &c->s) g_track = {};
        w->ctl.reset();
        return defWindowProc(h, msg, wp, lp);
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        CtlPaint ps(h, wp);
        gdi::saveLayer(ps.dc);
        paintCtl(*c, ps.dc);
        gdi::restoreLayer(ps.dc);
        return 0;
    }
    case WM_ENABLE:
        c->repaint(false);
        return 0;
    case WM_SIZE:
        c->repaint(false);
        return 0;
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONDOWN: {
        if (w->style & SBS_SIZEBOX) {
            Wnd* top = topLevel(w);
            if (top && top != w) {
                Point p = clientToScreen(w, {s16(lo16(lp)), s16(hi16(lp))});
                sendMsg(top->h, WM_SYSCOMMAND, SC_SIZE + (HTBOTTOMRIGHT - HTSIZEFIRST + 1), make32(u16(p.x), u16(p.y)));
            }
            return 0;
        }
        Point p = clientToScreen(w, {s16(lo16(lp)), s16(hi16(lp))});
        setKeyboardCues(false);
        if (w->style & WS_TABSTOP) setFocus(h);
        if (c->alive()) trackScrollBar(h, SB_CTL, p);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_KEYUP: {
        u16 code;
        switch (wp) {
        case VK_LEFT: case VK_UP: code = SB_LINEUP; break;
        case VK_RIGHT: case VK_DOWN: code = SB_LINEDOWN; break;
        case VK_PRIOR: code = SB_PAGEUP; break;
        case VK_NEXT: code = SB_PAGEDOWN; break;
        case VK_HOME: code = SB_TOP; break;
        case VK_END: code = SB_BOTTOM; break;
        default: return defWindowProc(h, msg, wp, lp);
        }
        if (msg == WM_KEYUP) code = SB_ENDSCROLL;
        sendParent(h, c->vertical() ? WM_VSCROLL : WM_HSCROLL, code, make32(0, h));
        return 0;
    }
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        c->focused = msg == WM_SETFOCUS;
        c->repaint(false);
        return 0;
    case WM_MOUSEACTIVATE:
    case WM_NCHITTEST:
        return defWindowProc(h, msg, wp, lp);
    case SBM_SETPOS_: {
        int old = c->s.pos;
        c->s.pos = std::clamp<int>(s16(wp), std::min(c->s.min, c->s.max), std::max(c->s.min, c->s.max));
        if (lp && c->s.pos != old) c->repaint();
        return u32(u16(old));
    }
    case SBM_GETPOS_:
        return u32(u16(c->s.pos));
    case SBM_SETRANGE_: {
        ScrollState old = c->s;
        c->s.min = s16(lo16(lp));
        c->s.max = s16(hi16(lp));
        if (c->s.max < c->s.min) c->s.max = c->s.min;
        c->s.pos = std::clamp(c->s.pos, c->s.min, c->s.max);
        if (wp && (old.min != c->s.min || old.max != c->s.max || old.pos != c->s.pos)) c->repaint();
        return 0;
    }
    case SBM_GETRANGE_:
        return make32(u16(c->s.min), u16(c->s.max));
    case SBM_ENABLE_: {
        bool u = c->s.disabledUp, d = c->s.disabledDown;
        setCtlEnable(c->s, wp);
        if (u == c->s.disabledUp && d == c->s.disabledDown) return 0;
        c->repaint();
        return 1;
    }
    default:
        return defWindowProc(h, msg, wp, lp);
    }
}
}  // namespace

// ---- shared services -----------------------------------------------------------------------------
Rect scrollBarRect(HWND16 h, int bar) {
    Wnd* w = wnd(h);
    if (!w) return {};
    if (bar == SB_CTL) return {0, 0, w->client.w(), w->client.h()};
    Rect r = windowScrollRect(w, bar == SB_VERT);
    // Keep the square corners of the bar inside the rounded frame.
    if (!r.empty() && nativeFramed(w)) {
        if (bar == SB_VERT) { r.top += 1; r.bottom -= (w->style & WS_HSCROLL) ? 0 : 1; }
        else { r.left += 1; r.right -= (w->style & WS_VSCROLL) ? 0 : 1; }
    }
    return r;
}

ScrollLayout scrollLayout(const Rect& bar, bool vertical, const ScrollState& s) {
    ScrollLayout l;
    const int along = vertical ? bar.h() : bar.w();
    if (along <= 0) return l;
    const int arrow = std::min(kScrollSize, along / 2);
    if (vertical) {
        l.upArrow = {bar.left, bar.top, bar.right, bar.top + arrow};
        l.downArrow = {bar.left, bar.bottom - arrow, bar.right, bar.bottom};
        l.track = {bar.left, bar.top + arrow, bar.right, bar.bottom - arrow};
    } else {
        l.upArrow = {bar.left, bar.top, bar.left + arrow, bar.bottom};
        l.downArrow = {bar.right - arrow, bar.top, bar.right, bar.bottom};
        l.track = {bar.left + arrow, bar.top, bar.right - arrow, bar.bottom};
    }
    const int track = along - 2 * arrow, range = s.max - s.min;
    if (range <= 0 || (s.disabledUp && s.disabledDown) || track < 10 || s.page >= kPageAll) return l;
    // With a known page the knob is proportional; programs written for 3.1 never tell, so guess a
    // size that reads as a knob and leaves room to page.
    int knob = s.page > 0 ? int(s64(track) * s.page / (range + s.page)) : std::clamp(track / 5, kMinKnob, 48);
    knob = std::clamp(knob, std::min(kMinKnob, track / 2), std::max(track - 2, 1));
    const int pos = std::clamp(s.pos, s.min, s.max) - s.min;
    const int off = int((s64(track - knob) * pos + range / 2) / range);
    l.knob = l.track;
    if (vertical) { l.knob.top += off; l.knob.bottom = l.knob.top + knob; }
    else { l.knob.left += off; l.knob.right = l.knob.left + knob; }
    l.hasKnob = true;
    return l;
}

void drawScrollBar(HDC16 dc, const Rect& bar, bool vertical, const ScrollState& st, u16 pressedPart, bool active) {
    if (bar.empty()) return;
    ScrollState s = st;
    if (g_track.state == &st) {
        if (g_track.over || g_track.part == kKnob) pressedPart = g_track.part;
        if (g_track.part == kKnob) s.pos = g_track.pos;
    }
    ScrollLayout l = scrollLayout(bar, vertical, s);
    // Arrows of an empty range stay alive: controls start that way and serve as spin buttons (Calendar's days).
    const bool dead = s.page >= kPageAll;
    gdi::PartState up, down, knob;
    up.windowActive = down.windowActive = knob.windowActive = active;
    up.disabled = s.disabledUp || dead;
    down.disabled = s.disabledDown || dead;
    up.pressed = pressedPart == kUp && !up.disabled;
    down.pressed = pressedPart == kDown && !down.disabled;
    knob.hot = pressedPart != kNone;
    knob.pressed = pressedPart == kKnob;
    gdi::saveLayer(dc);
    if (!l.track.empty()) gdi::drawPart(dc, vertical ? gdi::Part::ScrollTrackV : gdi::Part::ScrollTrackH, {}, l.track);
    gdi::drawPart(dc, vertical ? gdi::Part::ScrollArrowUp : gdi::Part::ScrollArrowLeft, up, l.upArrow);
    gdi::drawPart(dc, vertical ? gdi::Part::ScrollArrowDown : gdi::Part::ScrollArrowRight, down, l.downArrow);
    if (l.hasKnob) gdi::drawPart(dc, vertical ? gdi::Part::ScrollKnobV : gdi::Part::ScrollKnobH, knob, l.knob);
    gdi::restoreLayer(dc);
}

ScrollState* scrollState(HWND16 h, int bar) {
    Wnd* w = wnd(h);
    if (!w) return nullptr;
    if (bar == SB_CTL) {
        auto c = ctlAs<ScrollCtl>(h);
        return c ? &c->s : nullptr;
    }
    return bar == SB_HORZ || bar == SB_VERT ? &w->sb[bar] : nullptr;
}

void redrawScrollBar(HWND16 h, int bar) {
    Wnd* w = wnd(h);
    if (!w || !isVisibleDeep(w)) return;
    if (bar == SB_CTL) {
        if (auto c = ctlAs<ScrollCtl>(h)) {
            CtlDC dc(h, 0);
            if (dc) paintCtl(*c, dc);
        }
        return;
    }
    Rect r = scrollBarRect(h, bar);
    if (r.empty()) return;
    HDC16 dc = getWindowDC(h);
    if (!dc) return;
    Wnd* top = topLevel(w);
    {
        ClipScope inside(dc, fieldOpening(w, {0, 0, w->window.w(), w->window.h()}, focus() == h));
        drawScrollBar(dc, r, bar == SB_VERT, w->sb[bar], kNone, top && top->h == activeWindow());
    }
    releaseDC(h, dc);
}

int setScrollPos(HWND16 h, int bar, int pos, bool redraw) {
    if (bar == SB_CTL) return s16(sendMsg(h, SBM_SETPOS_, u16(pos), redraw));
    ScrollState* s = scrollState(h, bar);
    if (!s) return 0;
    const int old = s->pos;
    s->pos = std::clamp(pos, s->min, s->max);
    if (redraw && s->pos != old) redrawScrollBar(h, bar);
    return old;
}

void showScrollBar(HWND16 h, int bar, bool show) {
    Wnd* w = wnd(h);
    if (!w) return;
    if (bar == SB_CTL) { showWindow(h, show ? SW_SHOW : SW_HIDE); return; }
    u32 bits = bar == SB_HORZ ? WS_HSCROLL : bar == SB_VERT ? WS_VSCROLL : bar == SB_BOTH ? WS_HSCROLL | WS_VSCROLL : 0;
    const u32 want = show ? w->style | bits : w->style & ~bits;
    if (want == w->style) return;
    w->style = want;
    setWindowPos(h, 0, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void setScrollRange(HWND16 h, int bar, int lo, int hi, bool redraw) {
    if (bar == SB_CTL) { sendMsg(h, SBM_SETRANGE_, redraw, make32(u16(lo), u16(hi))); return; }
    ScrollState* s = scrollState(h, bar);
    if (!s) return;
    if (hi < lo) hi = lo;
    hi = std::min(hi, lo + 0x7FFF);
    const bool changed = s->min != lo || s->max != hi;
    const int old = s->pos;
    s->min = lo;
    s->max = hi;
    s->pos = std::clamp(s->pos, lo, hi);
    // An empty range removes a window scroll bar, a real one brings it (back).
    const u32 bit = bar == SB_HORZ ? WS_HSCROLL : WS_VSCROLL;
    Wnd* w = wnd(h);
    if (bool(w->style & bit) != (lo != hi)) showScrollBar(h, bar, lo != hi);
    else if (redraw && (changed || s->pos != old)) redrawScrollBar(h, bar);
}

// ---- tracking ------------------------------------------------------------------------------------
void trackScrollBar(HWND16 h, int bar, Point pt) {
    ScrollState* s = scrollState(h, bar);
    Wnd* w = wnd(h);
    if (!s || !w || g_track.state) return;
    const bool vert = isVertical(h, bar);
    auto barOnScreen = [&]() -> Rect {
        Wnd* x = wnd(h);
        if (!x) return {};
        const Rect& base = bar == SB_CTL ? x->client : x->window;
        return scrollBarRect(h, bar).offset(base.left, base.top);
    };
    auto partUnder = [&](Point p) -> u16 {
        ScrollState* st = scrollState(h, bar);
        return st ? partAt(barOnScreen(), vert, *st, p) : u16(kNone);
    };
    const u16 part = partUnder(pt);
    if (part == kNone || !w->enabled()) return;
    if ((part == kUp && s->disabledUp) || (part == kDown && s->disabledDown)) return;

    Wnd* parent = ctlParent(w);
    const HWND16 target = bar == SB_CTL ? (parent ? parent->h : 0) : h;
    const u16 message = vert ? WM_VSCROLL : WM_HSCROLL, ctl = bar == SB_CTL ? h : 0;
    auto send = [&](u16 code, int pos) {
        if (target) sendMsg(target, message, code, make32(u16(pos), ctl));
        return scrollState(h, bar) != nullptr;
    };
    auto stateAlive = [&] { return scrollState(h, bar) == s; };

    // The program gets messages all the time. If one of them ends it, faults or Throws, the next click must find
    // everything as it was before, in this program and in the others.
    struct Tracking {
        HWND16 h;
        int bar;
        const ScrollState* s;
        u16 timer = 0;
        int thrown = std::uncaught_exceptions();
        Tracking(HWND16 h_, int bar_, const ScrollState* s_) : h(h_), bar(bar_), s(s_) {}
        void repeatAfter(u16 ms) { stopTimer(); timer = setTimer(0, 0, ms, FarPtr()); }
        void stopTimer() { if (timer) killTimer(0, std::exchange(timer, u16(0))); }
        ~Tracking() {
            stopTimer();
            if (capture() == h) releaseCapture();
            if (g_track.state == s) g_track = {};    // a control that died meanwhile has let go already
            // Not redrawScrollBar: that asks the program for its colours.
            if (bar == SB_CTL && std::uncaught_exceptions() > thrown && wnd(h)) invalidate(h, nullptr, false);
        }
    };
    std::optional<Tracking> track;
    track.emplace(h, bar, s);
    const int startPos = s->pos;
    const u16 lineCode = part == kUp ? SB_LINEUP : part == kDown ? SB_LINEDOWN : part == kPageUp ? SB_PAGEUP : SB_PAGEDOWN;
    g_track = {s, part, true, s->pos};
    ScrollLayout l0 = scrollLayout(barOnScreen(), vert, *s);
    const int grab = vert ? pt.y - l0.knob.top : pt.x - l0.knob.left;

    setCapture(h);
    bool aborted = false;
    redrawScrollBar(h, bar);
    if (part != kKnob) {
        if (send(lineCode, 0)) track->repeatAfter(kFirstRepeat);
    }
    bool fast = false;
    int sent = startPos;
    while (stateAlive() && capture() == h) {
        Msg m;
        if (!getMsg(m, 0, 0, 0)) { requeueQuit(m.wParam); aborted = true; break; }
        if (filterMessage(m, MSGF_SCROLLBAR)) continue;
        const bool mouse = m.message >= WM_MOUSEFIRST && m.message <= WM_MOUSELAST;
        if (m.message == WM_TIMER && track->timer && !m.hwnd && m.wParam == track->timer) {
            if (!fast) { track->repeatAfter(kRepeat); fast = true; }
            // Paging stops by itself once the knob has reached the pointer.
            if (partUnder(cursorPos()) == part && !send(lineCode, 0)) break;
        } else if (mouse) {
            const u16 under = partUnder(m.pt);
            if (part == kKnob) {
                Rect r = barOnScreen();
                ScrollState cur = *s;
                cur.pos = g_track.pos;
                ScrollLayout l = scrollLayout(r, vert, cur);
                const int free = vert ? l.track.h() - l.knob.h() : l.track.w() - l.knob.w();
                int off = (vert ? m.pt.y - l.track.top : m.pt.x - l.track.left) - grab;
                off = std::clamp(off, 0, std::max(free, 0));
                int pos = free > 0 ? s->min + int((s64(off) * (s->max - s->min) + free / 2) / free) : s->min;
                if (l.hasKnob && pos != g_track.pos) {
                    g_track.pos = pos;
                    redrawScrollBar(h, bar);
                }
                if (g_track.pos != sent) {
                    sent = g_track.pos;
                    if (!send(SB_THUMBTRACK, sent)) break;
                }
            } else if ((under == part) != g_track.over) {
                g_track.over = under == part;
                redrawScrollBar(h, bar);
            }
            if (m.message == WM_LBUTTONUP) break;
        } else if (m.message >= WM_KEYFIRST && m.message <= WM_KEYLAST) {
            if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE) { aborted = true; break; }
        } else {
            translateMsg(m);
            dispatchMsg(m);
        }
    }
    const int finalPos = aborted ? startPos : g_track.pos;
    const bool stillThere = stateAlive();
    track.reset();
    if (part == kKnob && stillThere) send(SB_THUMBPOSITION, finalPos);
    if (wnd(h)) {
        send(SB_ENDSCROLL, 0);
        redrawScrollBar(h, bar);
    }
}

// ---- API -----------------------------------------------------------------------------------------
namespace {
s16 SetScrollPos16(u16 h, s16 bar, s16 pos, u16 redraw) { return wnd(h) ? s16(setScrollPos(h, bar, pos, redraw)) : s16(0); }
s16 GetScrollPos16(u16 h, s16 bar) {
    if (!wnd(h)) return 0;
    if (bar == SB_CTL) return s16(sendMsg(h, SBM_GETPOS_, 0, 0));
    ScrollState* s = scrollState(h, bar);
    return s ? s16(s->pos) : s16(0);
}
void SetScrollRange16(u16 h, s16 bar, s16 lo, s16 hi, u16 redraw) { if (wnd(h)) setScrollRange(h, bar, lo, hi, redraw); }
void GetScrollRange16(u16 h, s16 bar, FarPtr lo, FarPtr hi) {
    u32 r = 0;
    if (wnd(h)) {
        if (bar == SB_CTL) r = sendMsg(h, SBM_GETRANGE_, 0, 0);
        else if (ScrollState* s = scrollState(h, bar)) r = make32(u16(s->min), u16(s->max));
    }
    if (lo) mem::wr16(lo, lo16(r));
    if (hi) mem::wr16(hi, hi16(r));
}
void ShowScrollBar16(u16 h, s16 bar, u16 show) { showScrollBar(h, bar, show); }
u16 EnableScrollBar16(u16 h, s16 bar, u16 flags) {
    Wnd* w = wnd(h);
    if (!w || flags > ESB_DISABLE_BOTH) return 0;
    if (bar == SB_CTL) return u16(sendMsg(h, SBM_ENABLE_, flags, 0));
    bool changed = false;
    for (int b : {int(SB_HORZ), int(SB_VERT)}) {
        if (bar != b && bar != SB_BOTH) continue;
        ScrollState& s = w->sb[b];
        const bool u = s.disabledUp, d = s.disabledDown;
        setCtlEnable(s, flags);
        if (u != s.disabledUp || d != s.disabledDown) {
            changed = true;
            redrawScrollBar(h, b);
            if (!(w = wnd(h))) break;
        }
    }
    return changed;
}
}  // namespace

void registerScrollClass(api::ModuleDef& m) {
    registerBuiltinClass("SCROLLBAR", CS_VREDRAW | CS_HREDRAW | CS_DBLCLKS | CS_GLOBALCLASS, scrollBarProc, 0, IDC_ARROW);
    m.fn(62, "SETSCROLLPOS", SetScrollPos16);
    m.fn(63, "GETSCROLLPOS", GetScrollPos16);
    m.fn(64, "SETSCROLLRANGE", SetScrollRange16);
    m.fn(65, "GETSCROLLRANGE", GetScrollRange16);
    m.fn(267, "SHOWSCROLLBAR", ShowScrollBar16);
    m.fn(482, "ENABLESCROLLBAR", EnableScrollBar16);
}
}  // namespace user
