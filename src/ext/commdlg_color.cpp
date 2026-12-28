// ChooseColor: the Mac colour panel, and a dialog with colour boxes and a hue/saturation field for programs
// that hook it, extend its template or start with the custom colour part.
#include <algorithm>
#include <array>
#include <cmath>

#include "ext/commdlg_internal.h"

namespace commdlg {
namespace {
namespace cc { constexpr int kOwner = 4, kInst = 6, kResult = 8, kCustom = 12, kFlags = 16, kHook = 24, kTemplate = 28, kSize = 32; }

// Control ids of the colour dialog template (COLORDLG.H of the SDK).
constexpr u16 kLumScroll = 702, kHue = 703, kSat = 704, kLum = 705, kRed = 706, kGreen = 707, kBlue = 708,
              kCurrent = 709, kRainbow = 710, kAdd = 712, kSolid = 713, kMix = 719, kBasicBox = 720, kCustomBox = 721,
              kHueLabel = 723, kSatLabel = 724, kLumLabel = 725, kRedLabel = 726, kGreenLabel = 727, kBlueLabel = 728;
constexpr int kCustomCount = 16, kColumns = 8;

constexpr u32 rgb(int r, int g, int b) { return u32(r) | u32(g) << 8 | u32(b) << 16; }
constexpr int red(u32 c) { return int(c & 255); }
constexpr int green(u32 c) { return int(c >> 8 & 255); }
constexpr int blue(u32 c) { return int(c >> 16 & 255); }

// 48 colours in six rows: tints at the top, then pure hues getting darker, greys at the end of the rows.
const std::array<u32, 48>& basicColors() {
    static const std::array<u32, 48> table = [] {
        std::array<u32, 48> t{};
        struct Hue { int r, g, b; };
        constexpr Hue hues[7] = {{255, 0, 0}, {255, 128, 0}, {255, 255, 0}, {0, 255, 0}, {0, 255, 255}, {0, 0, 255}, {255, 0, 255}};
        constexpr int greys[6] = {255, 224, 192, 160, 128, 0};
        for (int row = 0; row < 6; row++) {
            for (int i = 0; i < 7; i++) {
                const Hue& h = hues[i];
                auto mix = [&](int v) {
                    switch (row) {
                    case 0: return v + (255 - v) * 3 / 4;
                    case 1: return v + (255 - v) / 2;
                    case 2: return v;
                    case 3: return v * 3 / 4;
                    case 4: return v / 2;
                    default: return v / 4;
                    }
                };
                t[size_t(row * kColumns + i)] = rgb(mix(h.r), mix(h.g), mix(h.b));
            }
            t[size_t(row * kColumns + 7)] = rgb(greys[row], greys[row], greys[row]);
        }
        return t;
    }();
    return table;
}

// Hue 0..239, saturation and luminosity 0..240.
struct Hsl { int h = 160, s = 0, l = 0; };
Hsl toHsl(u32 c) {
    const double r = red(c) / 255.0, g = green(c) / 255.0, b = blue(c) / 255.0;
    const double hi = std::max({r, g, b}), lo = std::min({r, g, b}), d = hi - lo, l = (hi + lo) / 2;
    Hsl o;
    o.l = int(std::lround(l * 240));
    if (d <= 0) return o;
    o.s = int(std::lround(d / (l <= 0.5 ? hi + lo : 2 - hi - lo) * 240));
    double h = hi == r ? (g - b) / d : hi == g ? 2 + (b - r) / d : 4 + (r - g) / d;
    if (h < 0) h += 6;
    o.h = int(std::lround(h * 40)) % 240;
    return o;
}
u32 fromHsl(const Hsl& v) {
    const double h = v.h / 40.0, s = v.s / 240.0, l = v.l / 240.0;
    const double c = (1 - std::fabs(2 * l - 1)) * s, x = c * (1 - std::fabs(std::fmod(h, 2) - 1)), m = l - c / 2;
    double r = 0, g = 0, b = 0;
    switch (int(h) % 6) {
    case 0: r = c; g = x; break;
    case 1: r = x; g = c; break;
    case 2: g = c; b = x; break;
    case 3: g = x; b = c; break;
    case 4: r = x; b = c; break;
    default: r = c; b = x; break;
    }
    auto q = [&](double y) { return std::clamp(int(std::lround((y + m) * 255)), 0, 255); };
    return rgb(q(r), q(g), q(b));
}
u32 argb(u32 c) { return 0xFF000000u | u32(red(c)) << 16 | u32(green(c)) << 8 | u32(blue(c)); }

class ColorDialog : public Dialog, public ControlHost {
public:
    std::array<u32, kCustomCount> custom{};

    explicit ColorDialog(u32 flags, u32 start) : flags_(flags), color_(start), hsl_(toHsl(start)) {}

    bool init() override {
        if (!(flags_ & CC_SHOWHELP)) hide(pshHelp);
        for (u16 id : {kBasicBox, kCustomBox, kRainbow, kLumScroll, kCurrent}) subclass(*this, id, kWantArrows);
        for (u16 id : {kHue, kSat, kLum, kRed, kGreen, kBlue}) send(id, EM_LIMITTEXT, 3);
        for (u16 id : {kHue, kSat, kLum, kRed, kGreen, kBlue}) subclass(*this, id, kEditIntegerOnly);
        hide(kSolid);                              // every colour is solid on this display
        measureFull();
        if (flags_ & CC_FULLOPEN) enable(kMix, false); else if (wideWidth_) setWide(false);
        if (flags_ & CC_PREVENTFULLOPEN) enable(kMix, false);
        const auto& basic = basicColors();
        const auto b = std::find(basic.begin(), basic.end(), color_);
        const auto c = std::find(custom.begin(), custom.end(), color_);
        if (b != basic.end()) { basicSel_ = int(b - basic.begin()); activeBox_ = kBasicBox; }
        else if (c != custom.end()) { customSel_ = int(c - custom.begin()); activeBox_ = kCustomBox; }
        showNumbers(0);
        return true;
    }

    void command(u16 id, u16 code) override {
        switch (id) {
        case IDOK:
            mem::wr32(params + cc::kResult, color_);
            storeCustom();
            if (hook && lo16(callHook(registered("commdlg_ColorOK"), 0, params.v))) return;
            if (alive()) end(1);
            return;
        case kMix:
            setWide(true);
            enable(kMix, false);
            focusOn(kHue);
            return;
        case kAdd: {
            custom[size_t(customSel_)] = color_;
            customSel_ = (customSel_ + 1) % kCustomCount;
            redraw(kCustomBox);
            return;
        }
        case kHue: case kSat: case kLum: case kRed: case kGreen: case kBlue:
            if (code == EN_CHANGE && !setting_) numberTyped(id);
            else if (code == EN_KILLFOCUS) showNumbers(0);
            return;
        case kHueLabel: case kSatLabel: case kLumLabel: case kRedLabel: case kGreenLabel: case kBlueLabel: return;
        default: return;
        }
    }
    u16 message(u16 msg, u16 wp, u32 lp) override {
        if (msg == registered("commdlg_SetRGBColor")) { setColor(lp & 0xFFFFFF, 0); return 1; }
        return 0;
    }
    void storeCustom() const {
        const FarPtr p = mem::rdFar(params + cc::kCustom);
        if (mem::valid(p, kCustomCount * 4, true)) for (int i = 0; i < kCustomCount; i++) mem::wr32(p + i * 4, custom[size_t(i)]);
    }

    std::optional<u32> controlMessage(HWND16 ctl, u16 id, u16 msg, u16 wp, u32 lp) override {
        if (id == kHue || id == kSat || id == kLum || id == kRed || id == kGreen || id == kBlue) return std::nullopt;
        switch (msg) {
        case WM_GETDLGCODE: return id == kCurrent ? DLGC_STATIC : DLGC_WANTARROWS;
        case WM_NCHITTEST: return HTCLIENT;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: paintControl(ctl, id); return 0;
        case WM_SETFOCUS: case WM_KILLFOCUS: user::invalidate(ctl, nullptr, false); return 0;
        case WM_ENABLE: user::invalidate(ctl, nullptr, false); return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (id != kCurrent) { user::setFocus(ctl); if (id == kRainbow || id == kLumScroll) user::setCapture(ctl); }
            pick(id, ctl, s16(lo16(lp)), s16(hi16(lp)));
            if (msg == WM_LBUTTONDBLCLK && (id == kBasicBox || id == kCustomBox) && alive()) user::postMsg(h, WM_COMMAND, IDOK, make32(item(IDOK), BN_CLICKED));
            return 0;
        case WM_MOUSEMOVE:
            if (user::capture() == ctl) pick(id, ctl, s16(lo16(lp)), s16(hi16(lp)));
            return 0;
        case WM_LBUTTONUP:
            if (user::capture() == ctl) user::releaseCapture();
            return 0;
        case WM_KEYDOWN: return key(id, wp) ? std::optional<u32>(0) : std::nullopt;
        default: return std::nullopt;
        }
    }

private:
    u32 flags_, color_;
    Hsl hsl_;
    int basicSel_ = 0, customSel_ = 0;
    u16 activeBox_ = 0;                            // box whose selection is the current colour
    bool setting_ = false;
    int wideWidth_ = 0, narrowWidth_ = 0;

    void redraw(u16 id) const { if (HWND16 c = item(id)) user::invalidate(c, nullptr, false); }

    // ---- the custom colour half
    void measureFull() {
        user::Wnd* w = user::wnd(h);
        if (!w) return;
        wideWidth_ = w->window.w();
        // The narrow form ends before the leftmost control of the right half.
        int left = 0;
        for (u16 id : {kRainbow, kCurrent, kHue, kHueLabel}) if (user::Wnd* c = user::wnd(item(id))) left = left ? std::min(left, c->window.left) : c->window.left;
        if (!left || left - w->window.left < 80) { wideWidth_ = 0; return; }
        narrowWidth_ = left - w->window.left - 2;
    }
    void setWide(bool wide) {
        user::Wnd* w = user::wnd(h);
        if (!w || !wideWidth_) return;
        for (HWND16 c : user::childList(w)) {
            user::Wnd* x = user::wnd(c);
            if (!x || x->window.left < w->window.left + narrowWidth_) continue;
            if (x->id == kSolid) continue;
            user::enableWindow(c, wide);
        }
        const Rect r = user::wnd(h)->window;
        // Stay centred where the dialog was opened.
        const int nw = wide ? wideWidth_ : narrowWidth_, x = r.left + (r.w() - nw) / 2;
        const Rect area = platform().workArea();
        user::setWindowPos(h, 0, std::clamp(x, area.left, std::max(area.left, area.right - nw)), r.top, nw, r.h(), SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // ---- values
    void setColor(u32 c, u16 except) {
        color_ = c;
        hsl_ = toHsl(c);
        if (!hsl_.s) hsl_.h = 160;
        activeBox_ = 0;
        refresh(except);
    }
    void setHsl(const Hsl& v, u16 except) {
        hsl_ = v;
        color_ = fromHsl(v);
        activeBox_ = 0;
        refresh(except);
    }
    void refresh(u16 except) {
        showNumbers(except);
        for (u16 id : {kRainbow, kLumScroll, kCurrent, kBasicBox, kCustomBox}) redraw(id);
    }
    void showNumbers(u16 except) {
        setting_ = true;
        const std::pair<u16, int> all[] = {{kHue, hsl_.h}, {kSat, hsl_.s}, {kLum, hsl_.l}, {kRed, red(color_)}, {kGreen, green(color_)}, {kBlue, blue(color_)}};
        for (const auto& [id, v] : all) if (id != except && text(id) != std::to_string(v)) setText(id, std::to_string(v));
        setting_ = false;
    }
    void numberTyped(u16 id) {
        const std::string s = text(id);
        if (s.empty()) return;
        const int v = std::atoi(s.c_str());
        if (id == kHue || id == kSat || id == kLum) {
            Hsl n = hsl_;
            (id == kHue ? n.h : id == kSat ? n.s : n.l) = std::clamp(v, 0, id == kHue ? 239 : 240);
            setHsl(n, id);
        } else {
            int c[3] = {red(color_), green(color_), blue(color_)};
            c[id - kRed] = std::clamp(v, 0, 255);
            setColor(rgb(c[0], c[1], c[2]), id);
        }
    }
    void choose(u16 box, int i) {
        (box == kBasicBox ? basicSel_ : customSel_) = i;
        setColor(box == kBasicBox ? basicColors()[size_t(i)] : custom[size_t(i)], 0);
        activeBox_ = box;
    }

    // ---- geometry and input
    static Rect cell(const Rect& box, u16 id, int i) {
        const int rows = id == kBasicBox ? 6 : 2, cw = box.w() / kColumns, ch = box.h() / rows, col = i % kColumns, row = i / kColumns;
        return {box.left + col * cw, box.top + row * ch, box.left + (col + 1) * cw, box.top + (row + 1) * ch};
    }
    static Rect client(HWND16 c) { user::Wnd* w = user::wnd(c); return w ? Rect{0, 0, w->client.w(), w->client.h()} : Rect{}; }
    static constexpr int kFrame = 3;               // room for the marker around the fields
    void pick(u16 id, HWND16 ctl, int x, int y) {
        const Rect r = client(ctl);
        if (r.w() <= 2 * kFrame || r.h() <= 2 * kFrame) return;
        const int iw = r.w() - 2 * kFrame - 1, ih = r.h() - 2 * kFrame - 1;
        x = std::clamp(x - kFrame, 0, iw);
        y = std::clamp(y - kFrame, 0, ih);
        if (id == kBasicBox || id == kCustomBox) {
            for (int i = 0; i < (id == kBasicBox ? 48 : kCustomCount); i++) if (cell(r, id, i).contains(x + kFrame, y + kFrame)) { choose(id, i); return; }
        } else if (id == kRainbow) {
            Hsl n = hsl_;
            n.h = x * 239 / std::max(1, iw);
            n.s = 240 - y * 240 / std::max(1, ih);
            if (!n.l || n.l == 240) n.l = 120;     // black and white have no hue to pick
            setHsl(n, 0);
        } else if (id == kLumScroll) {
            Hsl n = hsl_;
            n.l = 240 - y * 240 / std::max(1, ih);
            setHsl(n, 0);
        }
    }
    bool key(u16 id, u16 vk) {
        const int dx = vk == VK_LEFT ? -1 : vk == VK_RIGHT ? 1 : 0, dy = vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : 0;
        if (id == kBasicBox || id == kCustomBox) {
            const int n = id == kBasicBox ? 48 : kCustomCount, sel = id == kBasicBox ? basicSel_ : customSel_;
            if (vk == VK_SPACE) { choose(id, sel); return true; }
            const int to = sel + dx + dy * kColumns;
            if (!dx && !dy) return false;
            if (to >= 0 && to < n) choose(id, to);
            return true;
        }
        if (id != kRainbow && id != kLumScroll) return false;
        Hsl n = hsl_;
        if (id == kRainbow && (dx || dy)) { n.h = std::clamp(n.h + dx * 4, 0, 239); n.s = std::clamp(n.s - dy * 4, 0, 240); }
        else if (id == kLumScroll && dy) n.l = std::clamp(n.l - dy * 4, 0, 240);
        else if (id == kLumScroll && (vk == VK_PRIOR || vk == VK_NEXT)) n.l = std::clamp(n.l + (vk == VK_PRIOR ? 24 : -24), 0, 240);
        else return false;
        setHsl(n, 0);
        return true;
    }

    // ---- painting
    void paintControl(HWND16 ctl, u16 id) {
        user::PaintScope ps(ctl);
        const Rect r = client(ctl);
        const int scale = std::max(1, platform().scale());
        gdi::saveLayer(ps.dc);
        gdi::fillRect(ps.dc, r, gdi::sysColorBrush(COLOR_BTNFACE));
        const bool on = user::wnd(ctl) && user::wnd(ctl)->enabled(), focused = user::focus() == ctl;
        const u32 mark = gdi::sysColor(COLOR_HIGHLIGHT), line = gdi::sysColor(COLOR_GRAYTEXT);
        auto swatch = [&](Rect c, u32 color, bool selected, bool active) {
            HostImage img;                          // rounded swatch with a hairline
            img.w = c.w() * scale;
            img.h = c.h() * scale;
            if (img.w <= 0 || img.h <= 0) return;
            img.px.assign(size_t(img.w) * size_t(img.h), 0);
            auto shape = [&](double inset, double radius, u32 fill) {
                const double x0 = inset * scale, y0 = inset * scale, x1 = img.w - x0, y1 = img.h - y0, rad = radius * scale;
                for (int y = 0; y < img.h; y++)
                    for (int x = 0; x < img.w; x++) {
                        const double px = x + 0.5, py = y + 0.5;
                        const double qx = std::max({x0 + rad - px, px - (x1 - rad), 0.0}), qy = std::max({y0 + rad - py, py - (y1 - rad), 0.0});
                        double a = std::clamp(rad - std::hypot(qx, qy) + 0.5, 0.0, 1.0);
                        if (px < x0 || px > x1 || py < y0 || py > y1) a = 0;
                        if (a <= 0) continue;
                        u32& d = img.px[size_t(y) * size_t(img.w) + size_t(x)];
                        u32 out = 0;
                        for (int s = 0; s < 32; s += 8) out |= u32(std::lround((fill >> s & 255) * a + (d >> s & 255) * (1 - a))) << s;
                        d = out;
                    }
            };
            if (selected) { shape(0, 5, argb(active ? mark : line)); shape(2, 3, argb(gdi::sysColor(COLOR_BTNFACE))); }
            shape(3, 3, argb(line));
            shape(3.5, 2.5, argb(color));
            gdi::drawImage(ps.dc, c.left, c.top, c.w(), c.h(), img);
        };
        if (id == kBasicBox || id == kCustomBox) {
            const int n = id == kBasicBox ? 48 : kCustomCount, sel = id == kBasicBox ? basicSel_ : customSel_;
            for (int i = 0; i < n; i++) swatch(cell(r, id, i), id == kBasicBox ? basicColors()[size_t(i)] : custom[size_t(i)], i == sel && (activeBox_ == id || focused || id == kCustomBox), activeBox_ == id);
        } else if (id == kCurrent) {
            swatch(r, color_, false, false);
        } else {
            HostImage img;
            const Rect in{kFrame, kFrame, r.right - kFrame, r.bottom - kFrame};
            if (in.empty()) { gdi::restoreLayer(ps.dc); return; }
            img.w = in.w();
            img.h = in.h();
            img.px.resize(size_t(img.w) * size_t(img.h));
            for (int y = 0; y < img.h; y++)
                for (int x = 0; x < img.w; x++) {
                    const int v = 240 - y * 240 / std::max(1, img.h - 1);
                    Hsl c = id == kRainbow ? Hsl{x * 239 / std::max(1, img.w - 1), v, 120} : Hsl{hsl_.h, hsl_.s, v};
                    if (!on) c.s = c.s / 4;
                    img.px[size_t(y * img.w + x)] = argb(fromHsl(c));
                }
            gdi::drawImage(ps.dc, in.left, in.top, in.w(), in.h(), img);
            gdi::frameRect(ps.dc, {in.left - 1, in.top - 1, in.right + 1, in.bottom + 1}, gdi::sysColorBrush(focused ? COLOR_HIGHLIGHT : COLOR_BTNSHADOW));
            // Marker: a cross on the field, a bar on the luminosity strip.
            const int my = in.top + (240 - (id == kRainbow ? hsl_.s : hsl_.l)) * (img.h - 1) / 240;
            if (id == kRainbow) {
                const int mx = in.left + hsl_.h * (img.w - 1) / 239;
                gdi::fillRectColor(ps.dc, Rect{mx - 5, my - 1, mx + 6, my + 2}.intersect(in), 0xFFFFFF);
                gdi::fillRectColor(ps.dc, Rect{mx - 1, my - 5, mx + 2, my + 6}.intersect(in), 0xFFFFFF);
                gdi::fillRectColor(ps.dc, Rect{mx - 4, my, mx + 5, my + 1}.intersect(in), 0);
                gdi::fillRectColor(ps.dc, Rect{mx, my - 4, mx + 1, my + 5}.intersect(in), 0);
            } else {
                gdi::fillRectColor(ps.dc, {r.left, my - 1, r.right, my + 2}, 0xFFFFFF);
                gdi::fillRectColor(ps.dc, {r.left, my, r.right, my + 1}, 0);
            }
        }
        gdi::restoreLayer(ps.dc);
    }
};

std::vector<u8> colorTemplate() {
    constexpr u32 kField = SS_LEFT | SS_NOPREFIX | WS_TABSTOP | WS_GROUP, kNum = ES_LEFT | WS_BORDER | WS_TABSTOP | WS_GROUP;
    user::DlgBuilder b("Color", 0, 0, 312, 180, kDialogStyle);
    b.font(8, "MS Sans Serif")
        .item("STATIC", "&Basic Colors:", 0xFFFF, 8, 6, 140, 9, SS_LEFT | WS_GROUP)
        .item("STATIC", "", kBasicBox, 6, 16, 144, 78, kField)
        .item("STATIC", "&Custom Colors:", 0xFFFF, 8, 99, 140, 9, SS_LEFT | WS_GROUP)
        .item("STATIC", "", kCustomBox, 6, 109, 144, 26, kField)
        .item("BUTTON", "&Define Custom Colors >>", kMix, 8, 140, 140, 14, BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "OK", IDOK, 8, 159, 44, 14, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Cancel", IDCANCEL, 56, 159, 44, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Help", pshHelp, 104, 159, 44, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("STATIC", "", kRainbow, 162, 8, 122, 94, kField)
        .item("STATIC", "", kLumScroll, 291, 8, 13, 94, kField)
        .item("STATIC", "", kCurrent, 162, 108, 34, 32, SS_LEFT | WS_GROUP)
        .item("STATIC", "Color", kSolid, 162, 142, 34, 9, SS_CENTER | WS_GROUP)
        .item("STATIC", "Hu&e:", kHueLabel, 200, 110, 24, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", kHue, 227, 108, 22, 12, kNum)
        .item("STATIC", "&Sat:", kSatLabel, 200, 125, 24, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", kSat, 227, 123, 22, 12, kNum)
        .item("STATIC", "&Lum:", kLumLabel, 200, 140, 24, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", kLum, 227, 138, 22, 12, kNum)
        .item("STATIC", "&Red:", kRedLabel, 252, 110, 26, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", kRed, 281, 108, 22, 12, kNum)
        .item("STATIC", "&Green:", kGreenLabel, 252, 125, 26, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", kGreen, 281, 123, 22, 12, kNum)
        .item("STATIC", "Bl&ue:", kBlueLabel, 252, 140, 26, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", kBlue, 281, 138, 22, 12, kNum)
        .item("BUTTON", "&Add to Custom Colors", kAdd, 162, 159, 142, 14, BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP);
    return b.build();
}
}  // namespace

u16 ChooseColor(FarPtr lp) {
    if (!checkStruct(lp, cc::kSize)) return 0;
    const u32 flags = mem::rd32(lp + cc::kFlags);
    Custom c;
    c.owner = mem::rd16(lp + cc::kOwner);
    c.params = lp;
    c.enableHook = flags & CC_ENABLEHOOK;
    c.byName = flags & CC_ENABLETEMPLATE;
    c.byHandle = flags & CC_ENABLETEMPLATEHANDLE;
    c.hook = mem::rdFar(lp + cc::kHook);
    c.inst = c.templateHandle = mem::rd16(lp + cc::kInst);
    c.templateName = mem::rdFar(lp + cc::kTemplate);
    if (!checkCustom(c)) return 0;
    const FarPtr customPtr = mem::rdFar(lp + cc::kCustom);
    const bool haveCustom = mem::valid(customPtr, kCustomCount * 4, true);
    const u32 start = flags & CC_RGBINIT ? mem::rd32(lp + cc::kResult) & 0xFFFFFF : 0;

    if (!c.any()) {
        ColorDialogReq r;
        r.owner = panelOwner(c.owner);
        r.rgb = argb(start) & 0xFFFFFF;
        if (platform().colorDialog(r)) {
            if (!r.ok) return 0;
            const u32 color = rgb(int(r.rgb >> 16 & 255), int(r.rgb >> 8 & 255), int(r.rgb & 255));
            mem::wr32(lp + cc::kResult, color);
            // Programs keep the custom colours; record a new one in the first free (black or white) place.
            const auto& basic = basicColors();
            if (haveCustom && std::find(basic.begin(), basic.end(), color) == basic.end()) {
                int free = -1;
                bool known = false;
                for (int i = 0; i < kCustomCount; i++) {
                    const u32 v = mem::rd32(customPtr + i * 4) & 0xFFFFFF;
                    known |= v == color;
                    if (free < 0 && (v == 0xFFFFFF || v == 0)) free = i;
                }
                if (!known && free >= 0) mem::wr32(customPtr + free * 4, color);
            }
            return 1;
        }
    }
    auto d = std::make_shared<ColorDialog>(flags, start);
    if (haveCustom) for (int i = 0; i < kCustomCount; i++) d->custom[size_t(i)] = mem::rd32(customPtr + i * 4) & 0xFFFFFF;
    else d->custom.fill(0xFFFFFF);
    return runModal(d, c, colorTemplate(), kColorProc) != 0;
}
}  // namespace commdlg
