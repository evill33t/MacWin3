// Shared services of the built-in controls, and the BUTTON and STATIC classes.
#include "user/controls.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

#include "platform/mac/theme.h"

namespace user {
// ---- control state -------------------------------------------------------------------------------
namespace {
// Wnd::ctl is untyped and other window classes use it too; only addresses in here are ours.
std::unordered_set<const void*>& liveCtls() {
    static std::unordered_set<const void*> s;
    return s;
}
bool g_cues = false;
}  // namespace

Ctl::Ctl(Kind k, HWND16 hw) : kind(k), h(hw) { liveCtls().insert(static_cast<const void*>(this)); }
Ctl::~Ctl() { liveCtls().erase(static_cast<const void*>(this)); }

Wnd* Ctl::self() const {
    Wnd* w = wnd(h);
    return w && w->ctl.get() == static_cast<const void*>(this) ? w : nullptr;
}
Rect Ctl::clientRect() const {
    Wnd* w = self();
    return w ? Rect{0, 0, w->client.w(), w->client.h()} : Rect{};
}
bool Ctl::shown() const { Wnd* w = self(); return w && isVisibleDeep(w); }
bool Ctl::windowActive() const {
    Wnd* w = self();
    Wnd* top = w ? topLevel(w) : nullptr;
    if (!top) return false;
    HWND16 a = activeWindow();
    return !a ? false : top->h == a || top->owner == wnd(a);
}
void Ctl::repaint(bool now) {
    if (!alive()) return;
    invalidate(h, nullptr, false);
    if (now) updateWindow(h);
}

std::shared_ptr<Ctl> ctlPtr(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w || !w->ctl || !liveCtls().count(w->ctl.get())) return nullptr;
    return std::shared_ptr<Ctl>(w->ctl, static_cast<Ctl*>(w->ctl.get()));
}
void ctlAttach(HWND16 h, std::shared_ptr<Ctl> c) {
    if (Wnd* w = wnd(h)) w->ctl = std::shared_ptr<void>(c, static_cast<void*>(c.get()));
}

// ---- messages ------------------------------------------------------------------------------------
Wnd* ctlParent(Wnd* w) {
    if (!w) return nullptr;
    if (HWND16 c = listCombo(w->h)) return wnd(c);  // a dropped list is a popup but reports to its combo box
    if (w->isChild()) return w->parent && w->parent != desktop() ? w->parent : nullptr;
    return w->owner ? w->owner : (w->parent && w->parent != desktop() ? w->parent : nullptr);
}
u32 sendParent(HWND16 ctl, u16 msg, u16 wp, u32 lp) {
    Wnd* p = ctlParent(wnd(ctl));
    return p ? sendMsg(p->h, msg, wp, lp) : 0;
}
void notifyParent(HWND16 ctl, u16 code) {
    Wnd* w = wnd(ctl);
    if (w) sendParent(ctl, WM_COMMAND, w->id, make32(ctl, code));
}
HGDIOBJ16 ctlColor(HWND16 ctl, HDC16 dc, u16 type) {
    Wnd* w = wnd(ctl);
    if (!w) return 0;
    Wnd* p = ctlParent(w);
    u16 br = 0;
    if (p) br = u16(sendMsg(p->h, WM_CTLCOLOR, dc, make32(ctl, type)));
    if (!br) {
        // Nobody answered. A standard dialog is painted by DefDlgProc whatever its procedure does with this message.
        p = ctlParent(wnd(ctl));
        br = u16(ctlColorDefault(dc, type, p && p->cls && p->cls->name == "#32770"));
    }
    return br;
}
u32 callNumbered(u16 ord, const api::Args& a) {
    FarPtr p = api::lookup("USER", ord);
    return p ? api::callFar(p, a) : 0;
}
void requeueQuit(u16 code) { callNumbered(6, api::Args().w(code)); }

bool filterMessage(const Msg& m, int code) {
    const bool sys = hasHook(WH_SYSMSGFILTER), local = hasHook(-1);
    if (!sys && !local) return false;
    api::Scratch s(18u);
    writeMsg(s, m);
    // The answer is a BOOL in AX. Hooks declared as int leave whatever they like in DX (File Manager's does).
    if (sys && u16(callHooks(WH_SYSMSGFILTER, code, 0, s.ptr().v))) return true;
    return local && u16(callHooks(-1, code, 0, s.ptr().v)) != 0;
}

void sendDrawItem(HWND16 to, const DrawItem& d) {
    if (!wnd(to)) return;
    api::Scratch s(26u);
    FarPtr p = s;
    mem::wr16(p, d.ctlType);
    mem::wr16(p + 2, d.ctlId);
    mem::wr16(p + 4, d.itemId);
    mem::wr16(p + 6, d.action);
    mem::wr16(p + 8, d.state);
    mem::wr16(p + 10, d.item);
    mem::wr16(p + 12, d.dc);
    mem::wrRect(p + 14, d.rc);
    mem::wr32(p + 22, d.data);
    sendMsg(to, WM_DRAWITEM, d.ctlId, p.v);
}
u32 dlgCode(HWND16 h) { return wnd(h) ? sendMsg(h, WM_GETDLGCODE, 0, 0) : 0; }

// ---- drawing helpers -----------------------------------------------------------------------------
HGDIOBJ16 fontOrSystem(HGDIOBJ16 f) { return f ? f : gdi::stock(SYSTEM_FONT); }

CtlDC::CtlDC(HWND16 hw, HGDIOBJ16 font) : h(hw), dc(getDC(hw)) {
    if (!dc) return;
    gdi::saveLayer(dc);
    gdi::selectObject(dc, fontOrSystem(font));
}
CtlDC::~CtlDC() {
    if (!dc) return;
    gdi::selectObject(dc, gdi::stock(SYSTEM_FONT));
    gdi::restoreLayer(dc);
    releaseDC(h, dc);
}
CtlPaint::CtlPaint(HWND16 h, u16 wParam) {
    if (!wParam) {
        own_.emplace(h);
        dc = own_->dc;
        rcPaint = own_->rcPaint;
        return;
    }
    dc = wParam;
    saved_ = gdi::saveDC(dc);
    Wnd* w = wnd(h);
    const Rect c = w ? Rect{0, 0, w->client.w(), w->client.h()} : Rect{};
    rcPaint = gdi::dcClip(dc).bounds().intersect(c);
}
CtlPaint::~CtlPaint() {
    if (!own_ && dc) gdi::restoreDC(dc, saved_);
}

ClipScope::ClipScope(HDC16 d, const Region& r) : dc(d), old(gdi::dcClip(d)) { gdi::setVisRgn(dc, old.intersect(r)); }
ClipScope::~ClipScope() { gdi::setVisRgn(dc, old); }

bool defaultWindowBrush(HGDIOBJ16 b) { return !b || b == gdi::sysColorBrush(COLOR_WINDOW); }
static bool defaultButtonBrush(HGDIOBJ16 b) { return defaultWindowBrush(b) || b == gdi::sysColorBrush(COLOR_BTNFACE); }

namespace {
int luma(u32 c) { return (int(c & 0xFF) * 3 + int((c >> 8) & 0xFF) * 6 + int((c >> 16) & 0xFF)) / 10; }
u32 mix(u32 a, u32 b, int percentA) {
    u32 r = 0;
    for (int s = 0; s <= 16; s += 8) {
        int v = (int((a >> s) & 0xFF) * percentA + int((b >> s) & 0xFF) * (100 - percentA) + 50) / 100;
        r |= u32(v) << s;
    }
    return r;
}
}  // namespace
bool darkColors() { return luma(gdi::sysColor(COLOR_WINDOW)) < 110; }
u32 textSelectionColor(bool focused) {
    // The native text selection is a pale tint of the accent colour that keeps the text colour.
    const u32 bg = gdi::sysColor(COLOR_WINDOW);
    if (!focused) return mix(gdi::sysColor(COLOR_WINDOWTEXT), bg, darkColors() ? 28 : 15);
    return mix(gdi::sysColor(COLOR_HIGHLIGHT), bg, darkColors() ? 55 : 30);
}

static bool isCombo(const Wnd* w) {
    return w && w->ctl && liveCtls().count(w->ctl.get()) && static_cast<const Ctl*>(w->ctl.get())->kind == Ctl::Kind::Combo;
}
HGDIOBJ16 backdropBrush(HWND16 h, HDC16 dc) {
    Wnd* w = wnd(h);
    Wnd* p = w ? w->parent : nullptr;
    if (!p || p == desktop()) return gdi::sysColorBrush(COLOR_WINDOW);
    if (isCombo(p)) return backdropBrush(p->h, dc);          // a combo box is only the sum of its parts
    if (p->dlg) {
        // DefDlgProc paints dialogs with this brush, which programs override for coloured dialogs.
        u16 b = u16(sendMsg(p->h, WM_CTLCOLOR, dc, make32(p->h, CTLCOLOR_DLG)));
        if (b) return b;
        return gdi::sysColorBrush(COLOR_WINDOW);
    }
    HGDIOBJ16 b = classBrush(p);
    return b ? b : gdi::sysColorBrush(COLOR_WINDOW);
}

HGDIOBJ16 scaledFont(HGDIOBJ16 font, int percent) {
    api::Scratch lf(50u);  // LOGFONT
    if (!callGdiApi("GETOBJECT", api::Args().w(fontOrSystem(font)).w(50).p(lf))) return 0;
    const int height = mem::rds16(lf), weight = mem::rds16(lf.ptr(8));
    std::string face = mem::str(lf.ptr(18), 32);
    if (!text::icmp(face, "System")) face = "MS Sans Serif";    // System has a single size
    int smaller = int(std::lround(height * percent / 100.0));
    if (!height || smaller == height) return 0;
    return gdi::createFontIndirect(smaller, weight, mem::rd8(lf.ptr(10)), face.c_str(), mem::rd8(lf.ptr(13)), mem::rd8(lf.ptr(17)));
}

std::string ellipsize(HDC16 dc, std::string_view s, int width) {
    int w = 0, hh = 0;
    gdi::textExtent(dc, s, w, hh);
    if (w <= width) return std::string(s);
    int dots = 0;
    gdi::textExtent(dc, "\x85", dots, hh);
    std::vector<int> pos = gdi::caretPositions(dc, s);
    size_t n = s.size();
    while (n > 0 && (n >= pos.size() || pos[n] + dots > width)) n--;
    while (n > 0 && s[n - 1] == ' ') n--;
    return std::string(s.substr(0, n)) + "\x85";
}

Rect drawLabel(HDC16 dc, HGDIOBJ16 font, std::string_view text, const Rect& r, u16 align) {
    if (r.empty() || text.empty()) return {r.left, r.top, r.left, r.top};
    const u16 fmt = u16(align | DT_SINGLELINE);
    auto measure = [&](std::string_view s) {
        Rect m{0, 0, 0, 0};
        gdi::drawText(dc, s, m, u16(fmt | DT_CALCRECT));
        return m;
    };
    auto put = [&](std::string_view s) {
        Rect m = measure(s);
        const int w = std::min(m.w(), r.w());
        int x = r.left;
        if (align & DT_CENTER) x += (r.w() - w) / 2;
        else if (align & DT_RIGHT) x = r.right - w;
        const int y = r.top + (r.h() - m.h()) / 2;
        Rect at{x, y, x + m.w(), y + m.h()};
        ClipScope clip(dc, r);
        gdi::drawText(dc, s, at, u16((align & DT_NOPREFIX) | DT_SINGLELINE | DT_NOCLIP));
        return at.intersect(r);
    };
    if (measure(text).w() <= r.w()) return put(text);
    for (int pct : {93, 86, 80}) {
        HGDIOBJ16 f = scaledFont(font, pct);
        if (!f) continue;
        HGDIOBJ16 old = gdi::selectObject(dc, f);
        const bool fits = measure(text).w() <= r.w();
        Rect res;
        if (fits) res = put(text);
        gdi::selectObject(dc, old ? old : fontOrSystem(font));
        gdi::deleteObject(f);
        if (fits) return res;
    }
    // Shorten the visible text; the prefix characters would only confuse the measurement.
    std::string plain;
    if (align & DT_NOPREFIX) plain = text;
    else for (size_t i = 0; i < text.size(); i++) { if (text[i] == '&' && i + 1 < text.size()) i++; plain += text[i]; }
    align |= DT_NOPREFIX;
    return put(ellipsize(dc, plain, r.w()));
}

u16 dialogUnitX(HDC16 dc) {
    static const char kAlphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    int w = 0, hh = 0;
    gdi::textExtent(dc, std::string_view(kAlphabet, 52), w, hh);
    return u16(std::max(1, (w / 26 + 1) / 2));
}

bool nativeFramed(const Wnd* w) {
    if (!w || !(w->style & WS_BORDER) || !w->isChild()) return false;
    const auto* c = w->ctl && liveCtls().count(w->ctl.get()) ? static_cast<const Ctl*>(w->ctl.get()) : nullptr;
    if (!c || (c->kind != Ctl::Kind::Edit && c->kind != Ctl::Kind::ListBox)) return false;
    // Controls that fill their parent (Notepad's edit window) are content, not fields. The parts of a combo box fill
    // it by design.
    const Wnd* p = w->parent;
    return !(p && !isCombo(p) && w->window.left <= p->client.left && w->window.right >= p->client.right && w->window.h() > 40);
}
gdi::Part frameParts(const Wnd* w) {
    const auto* c = static_cast<const Ctl*>(w->ctl.get());
    const bool single = c->kind == Ctl::Kind::Edit && !(w->style & ES_MULTILINE);
    return single ? gdi::Part::TextField : gdi::Part::ListFrame;
}

Rect fieldInner(const Wnd* w) {
    Rect c{0, 0, w->client.w(), w->client.h()};
    if (!nativeFramed(w)) return c;
    const Rect outer = w->window.offset(-w->client.left, -w->client.top);
    return c.intersect({outer.left + 2, outer.top + 2, outer.right - 2, outer.bottom - 2});
}

// Everything inside the rounded outline but the outline itself.
static Region frameInterior(const Rect& outer) {
    static const int inset[] = {4, 2, 2, 1};
    std::vector<Rect> rows;
    const int n = std::min(4, outer.h() / 2 - 1);
    for (int i = 0; i < n; i++) {
        rows.push_back({outer.left + 1 + inset[i], outer.top + 1 + i, outer.right - 1 - inset[i], outer.top + 2 + i});
        rows.push_back({outer.left + 1 + inset[i], outer.bottom - 2 - i, outer.right - 1 - inset[i], outer.bottom - 1 - i});
    }
    rows.push_back({outer.left + 1, outer.top + 1 + n, outer.right - 1, outer.bottom - 1 - n});
    std::erase_if(rows, [](const Rect& r) { return r.empty(); });
    return Region::fromRects(rows);
}

// The same with the focus ring on, which is twice as wide.
static Region ringInterior(const Rect& outer) {
    static const int inset[] = {4, 3};
    std::vector<Rect> rows;
    const int n = std::clamp(outer.h() / 2 - 2, 0, 2);
    for (int i = 0; i < n; i++) {
        rows.push_back({outer.left + inset[i], outer.top + 2 + i, outer.right - inset[i], outer.top + 3 + i});
        rows.push_back({outer.left + inset[i], outer.bottom - 3 - i, outer.right - inset[i], outer.bottom - 2 - i});
    }
    rows.push_back({outer.left + 2, outer.top + 2 + n, outer.right - 2, outer.bottom - 2 - n});
    std::erase_if(rows, [](const Rect& r) { return r.empty(); });
    return Region::fromRects(rows);
}
Region fieldOpening(const Wnd* w, const Rect& outer, bool focused) {
    if (!nativeFramed(w)) return Region(outer);
    return focused && w->enabled() ? ringInterior(outer) : frameInterior(outer);
}

// Draws corners, frame and default interior of a field; `outer` is its window rect in DC coordinates.
static void drawFieldFrame(HWND16 h, HDC16 dc, const Rect& outer, bool focused) {
    HGDIOBJ16 back = backdropBrush(h, dc);
    Wnd* w = wnd(h);
    if (!w) return;
    gdi::fillRect(dc, outer, back);      // the outline is translucent
    gdi::PartState st;
    st.focused = focused && w->enabled();
    st.disabled = !w->enabled();
    gdi::drawPart(dc, frameParts(w), st, outer);
}

void paintFrameNc(HWND16 h, bool focused) {
    Wnd* w = wnd(h);
    if (!w || !isVisibleDeep(w)) return;
    if (!nativeFramed(w)) { paintNonClient(w); return; }
    HDC16 dc = getWindowDC(h);
    if (!dc) return;
    gdi::saveLayer(dc);
    const Rect outer{0, 0, w->window.w(), w->window.h()};
    {
        ClipScope clip(dc, Region(outer).subtract(Region(w->client.offset(-w->window.left, -w->window.top))));
        drawFieldFrame(h, dc, outer, focused);
        w = wnd(h);
        if (w) {
            Wnd* top = topLevel(w);
            const bool active = top && top->h == activeWindow();
            ClipScope inside(dc, fieldOpening(w, outer, focused));
            for (int bar : {int(SB_HORZ), int(SB_VERT)}) {
                if (!(w->style & (bar == SB_HORZ ? WS_HSCROLL : WS_VSCROLL))) continue;
                drawScrollBar(dc, scrollBarRect(h, bar), bar == SB_VERT, w->sb[bar], 0, active);
            }
        }
    }
    gdi::restoreLayer(dc);
    releaseDC(h, dc);
}

void paintFieldBack(HWND16 h, HDC16 dc, bool focused, HGDIOBJ16 brush, const Rect& area) {
    Wnd* w = wnd(h);
    if (!w) return;
    if (!nativeFramed(w)) { gdi::fillRect(dc, area, brush); return; }
    const Rect outer = w->window.offset(-w->client.left, -w->client.top);
    const Rect inner = fieldInner(w);
    const bool touchesFrame = area.intersect(inner) != area;
    ClipScope clip(dc, area);
    if (touchesFrame) {
        drawFieldFrame(h, dc, outer, focused);
        if (!defaultWindowBrush(brush)) {
            // A coloured field: fill the inside but leave the outline and the focus ring alone.
            ClipScope inside(dc, focused ? Region(inner) : frameInterior(outer));
            gdi::fillRect(dc, area, brush);
        }
    } else {
        gdi::fillRect(dc, area, brush);
    }
}

void redrawFrame(HWND16 h, bool focused) {
    Wnd* w = wnd(h);
    if (!w || !nativeFramed(w) || !isVisibleDeep(w)) return;
    paintFrameNc(h, focused);
    if (!(w = wnd(h))) return;
    // The focus ring is wider than the outline, most of all in the corners.
    const Rect c{0, 0, w->client.w(), w->client.h()};
    const Region keep = Region(Rect{c.left + 4, c.top + 8, c.right - 4, c.bottom - 8}).unite(Region(Rect{c.left + 8, c.top + 4, c.right - 8, c.bottom - 4}));
    invalidateRegion(w, Region(c).subtract(keep), false, false);
}

bool keyboardCues() { return g_cues; }
void setKeyboardCues(bool on) {
    if (g_cues == on) return;
    g_cues = on;
    HWND16 f = focus();
    auto c = ctlPtr(f);
    if (c && (c->kind == Ctl::Kind::Button || c->kind == Ctl::Kind::Scroll)) c->repaint(false);
}

// ---- BUTTON --------------------------------------------------------------------------------------
namespace {
constexpr int kGlyph = 14;         // check box and radio glyph
constexpr int kGlyphX = 2;         // leaves room for the focus ring
constexpr int kGlyphGap = 6;

class Button : public Ctl {
public:
    static constexpr Kind kKind = Kind::Button;
    explicit Button(HWND16 hw) : Ctl(kKind, hw) {}
    u32 proc(u16 msg, u16 wp, u32 lp);

private:
    u16 check_ = 0;
    bool hilite_ = false, focused_ = false;
    bool mouse_ = false;          // pressed with the mouse, capture is ours
    bool space_ = false;          // pressed with the space bar

    u16 type() const { return u16(style() & 0x0F); }
    bool isPush() const { u16 t = type(); return t == BS_PUSHBUTTON || t == BS_DEFPUSHBUTTON || t == BS_PUSHBOX; }
    bool isRadio() const { return type() == BS_RADIOBUTTON || type() == BS_AUTORADIOBUTTON; }
    bool isCheck() const { u16 t = type(); return t == BS_CHECKBOX || t == BS_AUTOCHECKBOX || t == BS_3STATE || t == BS_AUTO3STATE; }

    void setHilite(bool on) { if (alive()) sendMsg(h, BM_SETSTATE, on, 0); }
    void click();
    void autoRadio();
    void release(bool doClick);
    void paint(HDC16 dc);
    void paintPush(HDC16 dc, const Rect& r);
    void paintGlyph(HDC16 dc, const Rect& r);
    void paintGroup(HDC16 dc, const Rect& r);
    void ownerDraw(HDC16 dc, u16 action);
    void ownerDrawNow(u16 action) { if (shown()) { CtlDC dc(h, font); if (dc) ownerDraw(dc, action); } }
    void stateChanged(u16 action);
};

void Button::ownerDraw(HDC16 dc, u16 action) {
    Wnd* w = self();
    if (!w) return;
    Wnd* p = ctlParent(w);
    if (!p) return;
    DrawItem d;
    d.ctlType = ODT_BUTTON;
    d.ctlId = w->id;
    d.action = action;
    d.state = u16((hilite_ ? ODS_SELECTED : 0) | (w->enabled() ? 0 : ODS_DISABLED) | (focused_ ? ODS_FOCUS : 0));
    d.item = h;
    d.dc = dc;
    d.rc = clientRect();
    ClipScope clip(dc, d.rc);
    sendDrawItem(p->h, d);
}

void Button::stateChanged(u16 action) {
    if (type() == BS_OWNERDRAW) ownerDrawNow(action);
    else repaint();
}

void Button::autoRadio() {
    Wnd* w = self();
    Wnd* p = w ? w->parent : nullptr;
    if (!p) return;
    // Every automatic radio button of the group, starting after this one.
    const HWND16 dlg = p->h;
    std::vector<HWND16> group;
    HWND16 x = h;
    for (int guard = 0; guard < 1000; guard++) {
        x = u16(callNumbered(227, api::Args().w(dlg).w(x).w(0)));  // GetNextDlgGroupItem
        if (!x || x == h) break;
        if (std::find(group.begin(), group.end(), x) != group.end()) break;
        group.push_back(x);
    }
    sendMsg(h, BM_SETCHECK, 1, 0);
    for (HWND16 g : group) {
        auto b = ctlAs<Button>(g);
        if (b ? b->type() == BS_AUTORADIOBUTTON : (dlgCode(g) & DLGC_RADIOBUTTON) != 0) sendMsg(g, BM_SETCHECK, 0, 0);
    }
}

void Button::click() {
    switch (type()) {
    case BS_AUTOCHECKBOX: sendMsg(h, BM_SETCHECK, check_ ? 0 : 1, 0); break;
    case BS_AUTO3STATE: sendMsg(h, BM_SETCHECK, u16((check_ + 1) % 3), 0); break;
    case BS_AUTORADIOBUTTON: autoRadio(); break;
    default: break;
    }
    if (alive()) notifyParent(h, BN_CLICKED);
}

void Button::release(bool doClick) {
    const bool was = hilite_;
    const bool hadMouse = mouse_;
    mouse_ = space_ = false;
    if (was) setHilite(false);
    if (hadMouse && capture() == h) releaseCapture();
    if (!alive() || !doClick || !was) return;
    click();
}

void Button::paint(HDC16 dc) {
    const Rect r = clientRect();
    const u16 t = type();
    if (t == BS_OWNERDRAW) { ownerDraw(dc, ODA_DRAWENTIRE); return; }
    if (t == BS_USERBUTTON) {
        HGDIOBJ16 b = ctlColor(h, dc, CTLCOLOR_BTN);
        gdi::fillRect(dc, r, b);
        paintPush(dc, r);
        if (alive()) notifyParent(h, BN_PAINT);
    } else if (t == BS_GROUPBOX) {
        paintGroup(dc, r);
    } else if (isPush()) {
        paintPush(dc, r);
    } else {
        paintGlyph(dc, r);
    }
}

void Button::paintPush(HDC16 dc, const Rect& r) {
    HGDIOBJ16 brush = ctlColor(h, dc, CTLCOLOR_BTN);
    Wnd* w = self();
    if (!w) return;
    gdi::fillRect(dc, r, brush);
    Rect b = r;
    // Slightly taller than a native button: keep the native height and centre it.
    constexpr int kNative = 24;
    if (b.h() > kNative && b.h() <= 30) {
        b.top += (b.h() - kNative) / 2;
        b.bottom = b.top + kNative;
    }
    gdi::PartState st;
    st.pressed = hilite_;
    st.disabled = !w->enabled();
    st.windowActive = windowActive();
    st.focused = focused_ && keyboardCues();
    st.plate = !defaultButtonBrush(brush);
    const bool def = type() == BS_DEFPUSHBUTTON;
    gdi::drawPart(dc, def ? gdi::Part::DefaultButton : gdi::Part::PushButton, st, b);
    const bool accent = def && w->enabled() && st.windowActive;
    gdi::setBkMode(dc, 1);
    gdi::setTextColor(dc, gdi::sysColor(!w->enabled() ? COLOR_GRAYTEXT : accent ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT));
    const std::string text = w->text;
    // Programs leave room for the text plus the 3D border of the classic button, not for the native inset.
    Rect need{0, 0, 0, 0};
    gdi::drawText(dc, text, need, DT_CALCRECT | DT_SINGLELINE);
    const int pad = b.w() < 40 ? 2 : need.w() + 10 > b.w() ? 3 : 5;
    drawLabel(dc, font, text, {b.left + pad, b.top, b.right - pad, b.bottom}, DT_CENTER);
}

void Button::paintGlyph(HDC16 dc, const Rect& r) {
    HGDIOBJ16 brush = ctlColor(h, dc, CTLCOLOR_BTN);
    Wnd* w = self();
    if (!w) return;
    gdi::fillRect(dc, r, brush);
    const bool leftText = w->style & BS_LEFTTEXT;
    const int size = std::min({kGlyph, r.w(), r.h()});
    int x = leftText ? r.right - size - kGlyphX : r.left + kGlyphX;
    x = std::clamp(x, r.left, std::max(r.left, r.right - size));
    const Rect g{x, r.top + (r.h() - size) / 2, x + size, r.top + (r.h() - size) / 2 + size};
    gdi::PartState st;
    st.pressed = hilite_;
    st.disabled = !w->enabled();
    st.windowActive = windowActive();
    st.checked = check_ == 1;
    st.mixed = check_ == 2;
    st.plate = !defaultButtonBrush(brush);         // the dark box is a light veil, which nobody can see on white
    gdi::drawPart(dc, isRadio() ? gdi::Part::Radio : gdi::Part::Checkbox, st, g);
    if (focused_ && keyboardCues() && w->enabled()) {
        gdi::PartState ring;
        ring.mixed = isRadio();  // round variant
        // The ring normally lies outside the box; small controls leave less room, so it moves inwards.
        const int m = std::clamp(std::min(g.top - r.top, leftText ? r.right - g.right : g.left - r.left), 1, 4);
        gdi::drawPart(dc, gdi::Part::FocusRing, ring, {g.left - m, g.top - m, g.right + m, g.bottom + m});
    }
    const std::string text = w->text;
    if (text.empty()) return;
    Rect t = leftText ? Rect{r.left, r.top, g.left - kGlyphGap, r.bottom} : Rect{g.right + kGlyphGap - 1, r.top, r.right, r.bottom};
    if (gdi::setBkMode(dc, 1) == 2 && brush == gdi::stock(NULL_BRUSH)) gdi::setBkMode(dc, 2);
    if (!w->enabled()) gdi::setTextColor(dc, gdi::sysColor(COLOR_GRAYTEXT));
    // Tall boxes may hold a caption that was meant to wrap.
    Rect one{0, 0, 0, 0}, many{0, 0, t.w(), 0};
    gdi::drawText(dc, text, one, DT_SINGLELINE | DT_CALCRECT);
    if (one.w() > t.w() && t.h() >= 2 * one.h() - 2) {
        gdi::drawText(dc, text, many, DT_WORDBREAK | DT_CALCRECT);
        if (many.h() > one.h() && many.h() <= t.h() + 2) {
            Rect at{t.left, t.top + (t.h() - many.h()) / 2, t.right, t.bottom};
            gdi::drawText(dc, text, at, DT_WORDBREAK);
            return;
        }
    }
    drawLabel(dc, font, text, t, DT_LEFT);
}

// gdi::Part::GroupBox is the filled native box; the theme also has the hairline variant.
void drawGroupOutline(HDC16 dc, const Rect& box) {
    auto t = theme::render(theme::Part::GroupBoxOutline, {}, box.w(), box.h(), std::max(1, platform().scale()));
    if (!t || t->px.empty()) return;
    HostImage img;
    img.w = t->w;
    img.h = t->h;
    img.px = t->px;
    gdi::drawImage(dc, box.left, box.top, box.w(), box.h(), img);
}

void Button::paintGroup(HDC16 dc, const Rect& r) {
    HGDIOBJ16 brush = ctlColor(h, dc, CTLCOLOR_BTN);
    Wnd* w = self();
    if (!w) return;
    const std::string text = w->text;
    const gdi::FontInfo fi = gdi::fontInfo(dc);
    // The caption sits on the top line as in Windows, because dialogs are laid out for it. The
    // interior is never filled: programs draw previews inside group boxes.
    Rect box = r;
    box.top += fi.height / 2;
    // A window may only paint what it covers itself, not the controls inside the group.
    Region paint{r};
    if (w->parent)
        for (Wnd* c = w->parent->firstChild; c; c = c->next) {
            if (c == w || !c->visible() || !c->window.intersect(w->window).w()) continue;
            auto b = ctlAs<Button>(c->h);
            if (b && b->type() == BS_GROUPBOX) continue;
            paint = paint.subtract(Region(c->window.offset(-w->client.left, -w->client.top)));
        }
    ClipScope clip(dc, paint);
    if (box.w() > 4 && box.h() > 4) drawGroupOutline(dc, box);
    if (text.empty()) return;
    gdi::setBkMode(dc, 1);
    if (!w->enabled()) gdi::setTextColor(dc, gdi::sysColor(COLOR_GRAYTEXT));
    Rect m{0, 0, 0, 0};
    gdi::drawText(dc, text, m, DT_SINGLELINE | DT_CALCRECT);
    Rect t{r.left + 9, r.top, std::min(r.left + 9 + m.w(), r.right - 6), r.top + std::max(m.h(), fi.height)};
    if (t.empty()) return;
    gdi::fillRect(dc, {t.left - 4, t.top, t.right + 4, t.bottom}, brush);
    drawLabel(dc, font, text, t, DT_LEFT);
}

u32 Button::proc(u16 msg, u16 wp, u32 lp) {
    Wnd* w = self();
    switch (msg) {
    case WM_NCDESTROY:
        w->ctl.reset();
        return defWindowProc(h, msg, wp, lp);
    case WM_CREATE:
        return 0;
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
    case WM_NCHITTEST:
        // Group boxes must not steal clicks from the controls they surround.
        if (type() == BS_GROUPBOX) return u32(s32(-1));  // HTTRANSPARENT
        return defWindowProc(h, msg, wp, lp);
    case WM_GETDLGCODE:
        switch (type()) {
        case BS_DEFPUSHBUTTON: return DLGC_BUTTON | DLGC_DEFPUSHBUTTON;
        case BS_PUSHBUTTON: case BS_PUSHBOX: case BS_USERBUTTON: return DLGC_BUTTON | DLGC_UNDEFPUSHBUTTON;
        case BS_RADIOBUTTON: case BS_AUTORADIOBUTTON: return DLGC_BUTTON | DLGC_RADIOBUTTON;
        case BS_GROUPBOX: return DLGC_STATIC;
        default: return DLGC_BUTTON;
        }
    case WM_LBUTTONDBLCLK:
        // These types report a double click at once; it is not a second press. For all others it is.
        if (type() == BS_USERBUTTON || type() == BS_RADIOBUTTON || type() == BS_OWNERDRAW) {
            notifyParent(h, BN_DOUBLECLICKED);
            return 0;
        }
        [[fallthrough]];
    case WM_LBUTTONDOWN:
        if (type() == BS_GROUPBOX) return defWindowProc(h, msg, wp, lp);
        mouse_ = true;
        setKeyboardCues(false);
        setCapture(h);
        if (focus() != h) setFocus(h);
        if (alive() && mouse_) setHilite(true);
        return 0;
    case WM_MOUSEMOVE:
        if (mouse_) {
            const bool in = clientRect().contains(s16(lo16(lp)), s16(hi16(lp)));
            if (in != hilite_) setHilite(in);
        }
        return 0;
    case WM_LBUTTONUP:
        if (mouse_) release(clientRect().contains(s16(lo16(lp)), s16(hi16(lp))));
        return 0;
    case WM_CANCELMODE:
        if (mouse_ || space_) release(false);
        return alive() ? defWindowProc(h, msg, wp, lp) : 0;
    case WM_KEYDOWN:
        if (wp == VK_SPACE) {
            if (!space_ && !mouse_ && type() != BS_GROUPBOX) {
                space_ = true;
                setHilite(true);
            }
            return 0;
        }
        if (space_) release(false);
        return alive() ? defWindowProc(h, msg, wp, lp) : 0;
    case WM_KEYUP:
        if (wp == VK_SPACE && space_) { release(true); return 0; }
        return defWindowProc(h, msg, wp, lp);
    case WM_CHAR:
        if (isCheck() && (wp == '+' || wp == '=' || wp == '-') && (type() == BS_CHECKBOX || type() == BS_AUTOCHECKBOX)) {
            const u16 want = wp == '-' ? 0 : 1;
            if (check_ != want) {
                if (type() == BS_AUTOCHECKBOX) sendMsg(h, BM_SETCHECK, want, 0);
                if (alive()) notifyParent(h, BN_CLICKED);
            }
            return 0;
        }
        return 0;
    case WM_SETFOCUS:
        focused_ = true;
        stateChanged(ODA_FOCUS);
        // Moving to a radio button with the keyboard selects it.
        if (alive() && isRadio() && !mouse_ && !check_) click();
        return 0;
    case WM_KILLFOCUS:
        focused_ = false;
        if (mouse_ || space_) release(false);
        if (alive()) stateChanged(ODA_FOCUS);
        return 0;
    case WM_ENABLE:
        if (!w->enabled() && (mouse_ || space_)) release(false);
        if (alive()) {
            if (type() == BS_USERBUTTON && !w->enabled()) notifyParent(h, BN_DISABLE);
            repaint(false);
        }
        return 0;
    case WM_SETTEXT: {
        const std::string old = w->text;
        u32 r = defWindowProc(h, msg, wp, lp);
        if ((w = self()) && w->text != old) {
            // A group caption has no background of its own: let the parent clean up below it.
            if (type() == BS_GROUPBOX && w->parent) {
                Rect t{0, 0, w->client.w(), 0};
                { CtlDC dc(h, font); if (dc) t.bottom = gdi::fontInfo(dc).height; }
                Rect inParent = t.offset(w->client.left - w->parent->client.left, w->client.top - w->parent->client.top);
                invalidate(w->parent->h, &inParent, true);
            }
            repaint();
        }
        return r;
    }
    case WM_SETFONT:
        font = wp;
        if (lo16(lp)) repaint();
        return 0;
    case WM_GETFONT:
        return font;
    case BM_GETCHECK:
        return check_;
    case BM_SETCHECK: {
        if (!isRadio() && !isCheck()) return 0;
        const bool three = type() == BS_3STATE || type() == BS_AUTO3STATE;
        const u16 v = three ? std::min<u16>(wp, 2) : wp ? 1 : 0;
        // Tab reaches the selected radio button of a group.
        if (isRadio()) { if (v) w->style |= WS_TABSTOP; else w->style &= ~WS_TABSTOP; }
        if (v != check_) { check_ = v; repaint(); }
        return 0;
    }
    case BM_GETSTATE:
        return u32(check_ | (hilite_ ? 4 : 0) | (focused_ ? 8 : 0));
    case BM_SETSTATE: {
        const bool on = wp != 0;
        if (on == hilite_) return 0;
        hilite_ = on;
        stateChanged(ODA_SELECT);
        if (alive() && type() == BS_USERBUTTON) notifyParent(h, on ? BN_HILITE : BN_UNHILITE);
        return 0;
    }
    case BM_SETSTYLE: {
        const u32 st = (w->style & 0xFFFF0000u) | wp;
        if (st != w->style) {
            w->style = st;
            if (lp) repaint();
        }
        return 0;
    }
    default:
        return defWindowProc(h, msg, wp, lp);
    }
}

u32 buttonProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    auto c = ctlEnsure<Button>(h);
    return c ? c->proc(msg, wp, lp) : defWindowProc(h, msg, wp, lp);
}

// ---- STATIC --------------------------------------------------------------------------------------
class Static : public Ctl {
public:
    static constexpr Kind kKind = Kind::Static;
    explicit Static(HWND16 hw) : Ctl(kKind, hw) {}
    u32 proc(u16 msg, u16 wp, u32 lp);

private:
    u16 icon_ = 0;
    bool ownIcon_ = false;
    u16 type() const { return u16(style() & 0x0F); }
    bool isText() const { u16 t = type(); return t <= SS_RIGHT || t == SS_SIMPLE || t == SS_LEFTNOWORDWRAP; }
    void setIcon(u16 hIcon) { icon_ = hIcon; fitIcon(); }
    void fitIcon();
    void paint(HDC16 dc);
    void paintText(HDC16 dc, const Rect& r, HGDIOBJ16 brush);
};

// The control takes the size of its icon, whatever the template asked for. Needs a valid client area, so
// not before WM_CREATE.
void Static::fitIcon() {
    IconObj* o = icon_ ? iconObj(icon_) : nullptr;
    if (o && o->img.w > 0) {
        Wnd* w = self();
        if (w && (w->client.w() != o->img.w || w->client.h() != o->img.h))
            setWindowPos(h, 0, 0, 0, o->img.w + (w->window.w() - w->client.w()), o->img.h + (w->window.h() - w->client.h()),
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void Static::paintText(HDC16 dc, const Rect& r, HGDIOBJ16 brush) {
    Wnd* w = self();
    if (!w) return;
    const std::string text = w->text;
    if (text.empty()) return;
    const u16 t = type();
    if (gdi::setBkMode(dc, 1) == 2 && brush == gdi::stock(NULL_BRUSH)) gdi::setBkMode(dc, 2);
    if (!w->enabled()) gdi::setTextColor(dc, gdi::sysColor(COLOR_GRAYTEXT));
    if (t == SS_SIMPLE) { gdi::textOut(dc, r.left, r.top, text, &r); return; }
    const u16 prefix = (w->style & SS_NOPREFIX) ? DT_NOPREFIX : 0;
    const u16 align = t == SS_CENTER ? DT_CENTER : t == SS_RIGHT ? DT_RIGHT : DT_LEFT;
    const u16 fmt = u16(align | prefix | DT_EXPANDTABS | (t == SS_LEFTNOWORDWRAP ? 0 : DT_WORDBREAK));
    auto fits = [&] {
        Rect m{0, 0, r.w(), 0};
        gdi::drawText(dc, text, m, u16(fmt | DT_CALCRECT));
        return m.h() <= r.h() + 3 && m.w() <= r.w();
    };
    HGDIOBJ16 small = 0, old = 0;
    if (!fits()) {
        // Labels are measured for the narrow fonts of 1992. Rather than losing the last word, go down
        // one step in size.
        for (int pct : {93, 86}) {
            HGDIOBJ16 f = scaledFont(font, pct);
            if (!f) continue;
            HGDIOBJ16 prev = gdi::selectObject(dc, f);
            if (!old) old = prev;
            if (small) gdi::deleteObject(small);
            small = f;
            if (fits()) break;
        }
        if (small && !fits()) {
            gdi::selectObject(dc, old);
            gdi::deleteObject(small);
            small = 0;
        }
    }
    Rect at = r;
    {
        ClipScope clip(dc, r);
        gdi::drawText(dc, text, at, fmt);
    }
    if (small) {
        gdi::selectObject(dc, old);
        gdi::deleteObject(small);
    }
}

void Static::paint(HDC16 dc) {
    const Rect r = clientRect();
    switch (type()) {
    case SS_BLACKRECT:  // thin ones are separator lines
        gdi::fillRectColor(dc, r, gdi::sysColor(std::min(r.w(), r.h()) > 4 ? COLOR_WINDOWTEXT : COLOR_WINDOWFRAME));
        return;
    case SS_GRAYRECT: gdi::fillRectColor(dc, r, gdi::sysColor(COLOR_BTNSHADOW)); return;
    case SS_WHITERECT: gdi::fillRectColor(dc, r, gdi::sysColor(COLOR_WINDOW)); return;
    case SS_BLACKFRAME: gdi::frameRect(dc, r, gdi::sysColorBrush(COLOR_WINDOWFRAME)); return;
    case SS_GRAYFRAME: gdi::frameRect(dc, r, gdi::sysColorBrush(COLOR_BTNSHADOW)); return;
    case SS_WHITEFRAME: gdi::frameRect(dc, r, gdi::sysColorBrush(COLOR_WINDOW)); return;
    case SS_ICON: {
        HGDIOBJ16 b = ctlColor(h, dc, CTLCOLOR_STATIC);
        if (!alive()) return;
        gdi::fillRect(dc, r, b);
        if (icon_) drawIcon(dc, 0, 0, icon_);
        return;
    }
    default:
        if (isText()) {
            HGDIOBJ16 b = ctlColor(h, dc, CTLCOLOR_STATIC);
            if (!alive()) return;
            gdi::fillRect(dc, r, b);
            paintText(dc, r, b);
        }
    }
}

u32 Static::proc(u16 msg, u16 wp, u32 lp) {
    Wnd* w = self();
    switch (msg) {
    case WM_NCDESTROY:
        if (ownIcon_ && icon_) callNumbered(457, api::Args().w(icon_));  // DestroyIcon
        w->ctl.reset();
        return defWindowProc(h, msg, wp, lp);
    case WM_NCCREATE: {
        u32 r = defWindowProc(h, msg, wp, lp);
        // For SS_ICON the text names an icon resource of the creating module.
        if (r && (w = self()) && type() == SS_ICON) {
            FarPtr cs(lp);
            ResId id;
            if (cs && mem::valid(cs, kSizeofCreateStruct)) {
                FarPtr name = mem::rdFar(cs + 22);  // CREATESTRUCT.lpszName
                if (name && (!name.sel() || mem::valid(name, 1))) {
                    const std::string s = name.sel() ? mem::str(name, 255) : std::string();
                    // Dialog templates encode ordinals as FF id id.
                    if (s.size() >= 1 && u8(s[0]) == 0xFF && mem::valid(name, 3)) id = ResId(mem::rd16(name + 1));
                    else id = ResId::fromGuest(name);
                }
            }
            if (id == ResId() && !w->text.empty()) id = ResId(text::upperStr(w->text));
            w->text.clear();
            if (!(id == ResId())) {
                u16 ic = loadIcon(w->hInst, id);
                if (!ic) ic = loadIcon(0, id);
                icon_ = ic;  // sized in WM_CREATE
            }
        }
        return r;
    }
    case WM_CREATE:
        if (type() == SS_ICON) fitIcon();
        return 0;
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
    case WM_NCHITTEST:
        return u32(s32(-1));  // HTTRANSPARENT: clicks belong to the parent
    case WM_GETDLGCODE:
        return DLGC_STATIC;
    case WM_ENABLE:
        repaint(false);
        return 0;
    case WM_SETTEXT:
        if (type() == SS_ICON) {
            FarPtr p(lp);
            if (!p) return 0;
            u16 ic = loadIcon(w->hInst, ResId::fromGuest(p));
            if (ic) { setIcon(ic); repaint(); }
            return ic != 0;
        } else {
            const std::string old = w->text;
            u32 r = defWindowProc(h, msg, wp, lp);
            if ((w = self()) && w->text != old) repaint();
            return r;
        }
    case WM_SETFONT:
        font = wp;
        if (lo16(lp)) repaint();
        return 0;
    case WM_GETFONT:
        return font;
    case STM_GETICON:
        return icon_;
    case STM_SETICON: {
        if (type() != SS_ICON || !wp) return 0;
        const u16 old = icon_;
        setIcon(wp);
        repaint();
        return old;
    }
    default:
        return defWindowProc(h, msg, wp, lp);
    }
}

u32 staticProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    auto c = ctlEnsure<Static>(h);
    return c ? c->proc(msg, wp, lp) : defWindowProc(h, msg, wp, lp);
}
}  // namespace

void registerControls(api::ModuleDef& m) {
    registerBuiltinClass("BUTTON", CS_VREDRAW | CS_HREDRAW | CS_DBLCLKS | CS_GLOBALCLASS, buttonProc, 4, IDC_ARROW);
    registerBuiltinClass("STATIC", CS_VREDRAW | CS_HREDRAW | CS_DBLCLKS | CS_GLOBALCLASS, staticProc, 6, IDC_ARROW);
    registerEditClass();
    registerListClasses();
    registerComboClass();
    registerScrollClass(m);
    // The edit window procedure is exported; some programs subclass through it.
    m.fn(301, "BOZOSLIVEHERE", editProc);
}
}  // namespace user
