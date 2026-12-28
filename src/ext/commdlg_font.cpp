// ChooseFont: the Mac font sheet, and a dialog with name, style and size lists for programs that hook it or
// extend its template.
#include <algorithm>
#include <array>
#include <cmath>
#include <set>

#include "ext/commdlg_internal.h"

namespace commdlg {
namespace {
namespace cf {
constexpr int kOwner = 4, kDC = 6, kLogFont = 8, kPoints = 12, kFlags = 14, kColor = 18, kHook = 26, kTemplate = 30, kInst = 34, kStyle = 36, kType = 40,
              kMin = 42, kMax = 44, kSize = 46;
}
namespace lf { constexpr int kHeight = 0, kWeight = 8, kItalic = 10, kUnderline = 11, kStrike = 12, kCharSet = 13, kPitch = 17, kFace = 18, kSize = 50; }
constexpr u16 kGetLogFont = WM_USER + 1;           // WM_CHOOSEFONT_GETLOGFONT
constexpr int kBold = 700, kRegular = 400;

using LogFont = std::array<u8, lf::kSize>;
u16 get16(const LogFont& f, int at) { return u16(f[size_t(at)] | f[size_t(at) + 1] << 8); }
void put16(LogFont& f, int at, int v) { f[size_t(at)] = u8(v); f[size_t(at) + 1] = u8(v >> 8); }
std::string faceOf(const LogFont& f) { const char* s = reinterpret_cast<const char*>(f.data()) + lf::kFace; return std::string(s, strnlen(s, 31)); }

// ---- enumeration through GDI ---------------------------------------------------------------------
struct Face {
    LogFont font{};
    std::string style;                             // TrueType style name
    int points = 0;                                // size of a bitmap font
    u16 type = 0;
    bool weightBold() const { return s16(get16(font, lf::kWeight)) >= 600; }
    bool italic() const { return font[lf::kItalic]; }
};
struct Collector { std::vector<Face> faces; int dpi = 96; };
std::vector<Collector*> g_collectors;              // lParam of the callback = index + 1

s16 collect(FarPtr font, FarPtr tm, u16 type, u32 cookie) {
    if (!cookie || cookie > g_collectors.size() || !mem::valid(font, lf::kSize)) return 1;
    Collector& c = *g_collectors[cookie - 1];
    Face f;
    std::memcpy(f.font.data(), mem::ptr(font, lf::kSize), lf::kSize);
    f.type = type;
    if ((type & TRUETYPE_FONTTYPE) && mem::valid(font, 146)) f.style = mem::str(font + 114, 31);
    if (mem::valid(tm, 31)) f.points = (mem::rds16(tm) - mem::rds16(tm + 6)) * 72;
    f.points = int(std::lround(double(f.points) / c.dpi));
    c.faces.push_back(std::move(f));
    return c.faces.size() < 4000;
}
int dpiOf(HDC16 dc) { const u16 v = u16(guest::call("GDI", "GETDEVICECAPS", api::Args().w(dc).w(LOGPIXELSY))); return v ? v : 96; }
std::vector<Face> enumerate(HDC16 dc, const std::string& family) {
    Collector c;
    c.dpi = dpiOf(dc);
    g_collectors.push_back(&c);
    struct Pop { ~Pop() { g_collectors.pop_back(); } } pop;
    const FarPtr proc = api::lookup("COMMDLG", family.empty() ? kFamilyEnumProc : kStyleEnumProc);
    const u32 cookie = u32(g_collectors.size());
    if (family.empty()) guest::call("GDI", "ENUMFONTFAMILIES", api::Args().w(dc).d(0).p(proc).d(cookie));
    else { api::Scratch s{std::string_view(family)}; guest::call("GDI", "ENUMFONTFAMILIES", api::Args().w(dc).p(s).p(proc).d(cookie)); }
    return std::move(c.faces);
}

// Device contexts the fonts are listed from.
struct Sources {
    HDC16 screen, printer = 0;
    bool ownPrinter = false;
    Sources(u32 flags, HDC16 dc) : screen(user::getDC(0)) {
        if (!(flags & CF_PRINTERFONTS)) return;
        printer = dc;
        if (printer) return;
        api::Scratch driver{std::string_view("MACPRN")}, device{std::string_view("Mac Printer")}, port{std::string_view("PDF:")};
        printer = u16(guest::call("GDI", "CREATEIC", api::Args().p(driver).p(device).p(port).d(0)));
        ownPrinter = printer;
    }
    ~Sources() {
        try {
            if (ownPrinter) guest::call("GDI", "DELETEDC", api::Args().w(printer));
            user::releaseDC(0, screen);
        } catch (...) {}
    }
    Sources(const Sources&) = delete;
};

bool allowed(const Face& f, u32 flags) {
    const bool tt = f.type & TRUETYPE_FONTTYPE, vector = !(f.type & (RASTER_FONTTYPE | TRUETYPE_FONTTYPE | DEVICE_FONTTYPE));
    if ((flags & CF_TTONLY) && !tt) return false;
    if ((flags & CF_SCALABLEONLY) && (f.type & RASTER_FONTTYPE)) return false;
    if ((flags & CF_NOVECTORFONTS) && vector) return false;
    if ((flags & CF_ANSIONLY) && f.font[lf::kCharSet] != ANSI_CHARSET) return false;
    if ((flags & CF_FIXEDPITCHONLY) && (f.font[lf::kPitch] & 3) != FIXED_PITCH) return false;
    return true;
}
int pointsOf(const LogFont& f, HDC16 dc, int dpi) {
    const int h = s16(get16(f, lf::kHeight));
    if (h < 0) return std::max(1, int(std::lround(-h * 72.0 / dpi)));
    if (!h) return 0;
    // A cell height: take the font's internal leading off.
    const HGDIOBJ16 font = gdi::createFontIndirect(h, s16(get16(f, lf::kWeight)), f[lf::kItalic], faceOf(f).c_str(), f[lf::kCharSet], f[lf::kPitch]);
    const HGDIOBJ16 old = gdi::selectObject(dc, font);
    const gdi::FontInfo i = gdi::fontInfo(dc);
    gdi::selectObject(dc, old);
    gdi::deleteObject(font);
    return std::max(1, int(std::lround((i.height - i.internalLeading) * 72.0 / dpi)));
}
bool styleIsBold(std::string s) { s = text::upperStr(s); return s.find("BOLD") != std::string::npos || s.find("BLACK") != std::string::npos || s.find("HEAVY") != std::string::npos; }
bool styleIsItalic(std::string s) { s = text::upperStr(s); return s.find("ITALIC") != std::string::npos || s.find("OBLIQUE") != std::string::npos; }
const char* styleName(bool bold, bool italic) { return bold ? italic ? "Bold Italic" : "Bold" : italic ? "Italic" : "Regular"; }

// ---- the result ----------------------------------------------------------------------------------
struct Choice {
    LogFont font{};                                // charset, pitch and family of the chosen face
    std::string face, style;
    int points = 10;
    bool bold = false, italic = false, underline = false, strike = false;
    u32 color = 0;
    u16 type = 0;
};
void fillLogFont(const Choice& c, int dpi, LogFont& f) {
    f = c.font;
    put16(f, lf::kHeight, -int(std::lround(c.points * dpi / 72.0)));
    put16(f, 2, 0);
    put16(f, 4, 0);
    put16(f, 6, 0);
    const int own = s16(get16(c.font, lf::kWeight));
    put16(f, lf::kWeight, c.bold ? std::max(kBold, own) : own >= 600 || own <= 0 ? kRegular : own);
    f[lf::kItalic] = c.italic;
    f[lf::kUnderline] = c.underline;
    f[lf::kStrike] = c.strike;
    std::fill(f.begin() + lf::kFace, f.end(), u8(0));
    std::copy_n(c.face.begin(), std::min<size_t>(c.face.size(), 31), f.begin() + lf::kFace);
}
void store(FarPtr p, u32 flags, const Choice& c, int dpi) {
    LogFont f;
    fillLogFont(c, dpi, f);
    if (const FarPtr out = mem::rdFar(p + cf::kLogFont); mem::valid(out, lf::kSize, true)) std::memcpy(mem::ptr(out, lf::kSize), f.data(), f.size());
    mem::wr16(p + cf::kPoints, u16(c.points * 10));
    if (flags & CF_EFFECTS) mem::wr32(p + cf::kColor, c.color);
    if (flags & CF_USESTYLE)
        if (const u32 n = guest::room(mem::rdFar(p + cf::kStyle), 32)) mem::putStr(mem::rdFar(p + cf::kStyle), c.style, n);
    mem::wr16(p + cf::kType, u16(c.type | (c.bold ? BOLD_FONTTYPE : 0) | (c.italic ? ITALIC_FONTTYPE : 0) | (!c.bold && !c.italic ? REGULAR_FONTTYPE : 0)));
    mem::wr32(p + cf::kFlags, mem::rd32(p + cf::kFlags) & ~u32(CF_NOFACESEL | CF_NOSTYLESEL | CF_NOSIZESEL));
}
// Attributes of the face from the enumeration, and whether the asked style exists or is simulated.
void describe(Choice& c, const std::vector<Face>& faces, u32 flags) {
    c.type = u16(((flags & CF_SCREENFONTS) ? SCREEN_FONTTYPE : 0) | ((flags & CF_PRINTERFONTS) ? PRINTER_FONTTYPE : 0));
    const Face* best = nullptr;
    for (const Face& f : faces) if (!best || (f.weightBold() == c.bold && f.italic() == c.italic)) best = &f;
    if (!best) {
        c.font[lf::kPitch] = VARIABLE_PITCH;
        return;
    }
    if (best->weightBold() != c.bold || best->italic() != c.italic) c.type |= SIMULATED_FONTTYPE;
    c.font = best->font;
}

struct Initial { Choice c; bool given = false; };
Initial initialChoice(FarPtr p, u32 flags, HDC16 dc, int dpi) {
    Initial i;
    if (flags & CF_INITTOLOGFONTSTRUCT)
        if (const FarPtr in = mem::rdFar(p + cf::kLogFont); mem::valid(in, lf::kFace + 1)) {
            const u32 n = std::min<u32>(lf::kSize, mem::desc(in.sel()).limit + 1 - in.off());
            std::memcpy(i.c.font.data(), mem::ptr(in, n), n);
            i.given = true;
            i.c.face = faceOf(i.c.font);
            i.c.points = pointsOf(i.c.font, dc, dpi);
            i.c.bold = s16(get16(i.c.font, lf::kWeight)) >= 600;
            i.c.italic = i.c.font[lf::kItalic];
            i.c.underline = i.c.font[lf::kUnderline];
            i.c.strike = i.c.font[lf::kStrike];
        }
    if (i.c.points <= 0) i.c.points = 10;
    if (flags & CF_USESTYLE)
        if (const std::string s = guest::str(mem::rdFar(p + cf::kStyle)); !s.empty()) { i.c.style = s; i.c.bold = styleIsBold(s); i.c.italic = styleIsItalic(s); }
    if (i.c.style.empty()) i.c.style = styleName(i.c.bold, i.c.italic);
    i.c.color = flags & CF_EFFECTS ? mem::rd32(p + cf::kColor) & 0xFFFFFF : 0;
    return i;
}

// ---- the emulated dialog -------------------------------------------------------------------------
struct NamedColor { const char* name; u32 rgb; };
constexpr NamedColor kColors[] = {{"Black", 0}, {"Maroon", 0x000080}, {"Green", 0x008000}, {"Olive", 0x008080}, {"Navy", 0x800000}, {"Purple", 0x800080}, {"Teal", 0x808000},
                                  {"Gray", 0x808080}, {"Silver", 0xC0C0C0}, {"Red", 0x0000FF}, {"Lime", 0x00FF00}, {"Yellow", 0x00FFFF}, {"Blue", 0xFF0000},
                                  {"Fuchsia", 0xFF00FF}, {"Aqua", 0xFFFF00}, {"White", 0xFFFFFF}};

class FontDialog : public Dialog, public ControlHost {
public:
    Choice choice;
    std::vector<std::string> families;

    FontDialog(u32 flags, HDC16 dc, int dpi) : flags_(flags), dc_(dc), dpi_(dpi) {}

    bool init() override {
        if (!(flags_ & CF_SHOWHELP)) hide(pshHelp);
        if (!(flags_ & CF_APPLY)) hide(psh3);
        if (!(flags_ & CF_EFFECTS)) for (u16 id : {grp1, chx1, chx2, stc4, cmb4}) hide(id);
        subclass(*this, stc5, kWantArrows);
        // Templates without room for the description leave its static half outside the dialog.
        const user::Wnd *me = user::wnd(h), *about = user::wnd(item(stc6));
        if (me && about && about->window.bottom > me->client.bottom) hide(stc6);
        send(cmb1, WM_SETREDRAW, 0);
        for (const std::string& f : families) sendStr(cmb1, CB_ADDSTRING, 0, f);
        send(cmb1, WM_SETREDRAW, 1);
        send(cmb1, CB_LIMITTEXT, 31);
        send(cmb2, CB_LIMITTEXT, 31);
        send(cmb3, CB_LIMITTEXT, 4);
        for (const NamedColor& c : kColors) sendStr(cmb4, CB_ADDSTRING, 0, c.name);
        size_t color = 0;
        while (color < std::size(kColors) && kColors[color].rgb != choice.color) color++;
        if (color == std::size(kColors)) { extraColor_ = choice.color; sendStr(cmb4, CB_ADDSTRING, 0, "Custom"); }
        send(cmb4, CB_SETCURSEL, u16(color));
        check(chx1, choice.strike);
        check(chx2, choice.underline);

        if (choice.face.empty() || (flags_ & CF_NOFACESEL)) choice.face.clear();
        else select(cmb1, choice.face);
        loadFace();
        if (flags_ & CF_NOSTYLESEL) clearSelection(cmb2);
        if (flags_ & CF_NOSIZESEL) clearSelection(cmb3);
        focusOn(cmb1);
        return true;
    }

    void command(u16 id, u16 code) override {
        switch (id) {
        case cmb1:
            if (code == CBN_SELCHANGE) { choice.face = picked(cmb1); loadFace(); }
            else if (code == CBN_EDITCHANGE) typedFace();
            else if (code == CBN_DBLCLK) ok();
            break;
        case cmb2:
            if (code == CBN_SELCHANGE) setStyle(picked(cmb2));
            else if (code == CBN_EDITCHANGE) { const std::string s = text(cmb2); if (indexOf(cmb2, s) >= 0) setStyle(s); }
            else if (code == CBN_DBLCLK) ok();
            break;
        case cmb3:
            if (code == CBN_SELCHANGE) { choice.points = std::max(1, std::atoi(picked(cmb3).c_str())); updateSample(); }
            else if (code == CBN_EDITCHANGE) { if (const int v = std::atoi(text(cmb3).c_str()); v > 0 && v < 1000) { choice.points = v; updateSample(); } }
            else if (code == CBN_DBLCLK) ok();
            break;
        case cmb4:
            if (code == CBN_SELCHANGE) { const s16 i = s16(send(cmb4, CB_GETCURSEL)); if (i >= 0) choice.color = colorAt(size_t(i)); updateSample(); }
            break;
        case chx1: case chx2:
            choice.strike = checked(chx1);
            choice.underline = checked(chx2);
            updateSample();
            break;
        case IDOK: ok(); break;
        default: break;
        }
    }
    u16 message(u16 msg, u16 wp, u32 lp) override {
        const FarPtr p(lp);
        if (msg == kGetLogFont && mem::valid(p, lf::kSize, true)) {
            LogFont f;
            fillLogFont(choice, dpi_, f);
            std::memcpy(mem::ptr(p, lf::kSize), f.data(), f.size());
            return 1;
        }
        if (msg == WM_MEASUREITEM && mem::valid(p, 14, true)) { mem::wr16(p + 8, 17); return 1; }
        if (msg == WM_DRAWITEM && mem::valid(p, 26)) {
            const u16 i = mem::rd16(p + 4);
            drawEntry(p, nullptr, 0, mem::rd16(p + 2) == cmb4 && i != 0xFFFF ? std::optional<u32>(colorAt(i)) : std::nullopt);
            return 1;
        }
        return 0;
    }
    std::optional<u32> controlMessage(HWND16 ctl, u16 id, u16 msg, u16, u32) override {
        if (id != stc5) return std::nullopt;
        if (msg == WM_ERASEBKGND) return 1;
        if (msg != WM_PAINT) return std::nullopt;
        paintSample(ctl);
        return 0;
    }

private:
    u32 flags_;
    HDC16 dc_;
    int dpi_;
    u32 extraColor_ = 0;
    std::vector<Face> faces_;                      // of the selected family

    u32 colorAt(size_t i) const { return i < std::size(kColors) ? kColors[i].rgb : extraColor_; }
    int indexOf(u16 id, const std::string& s) const { return s.empty() ? -1 : s16(sendStr(id, CB_FINDSTRINGEXACT, 0xFFFF, s)); }
    std::string picked(u16 id) const { const s16 i = s16(send(id, CB_GETCURSEL)); return i >= 0 ? itemText(id, CB_GETLBTEXT, u16(i)) : std::string(); }
    bool select(u16 id, const std::string& s) const {
        const int i = indexOf(id, s);
        if (i >= 0) send(id, CB_SETCURSEL, u16(i));
        else setText(id, s);
        return i >= 0;
    }
    void clearSelection(u16 id) const { send(id, CB_SETCURSEL, 0xFFFF); setText(id, ""); }

    void typedFace() {
        const std::string s = text(cmb1);
        const int i = indexOf(cmb1, s);
        if (i < 0 || text::icmp(s, choice.face) == 0) return;
        choice.face = itemText(cmb1, CB_GETLBTEXT, u16(i));
        loadFace();
    }
    // Styles and sizes of the selected family; the previous choice is kept where possible.
    void loadFace() {
        faces_ = choice.face.empty() ? std::vector<Face>() : enumerate(dc_, choice.face);
        if (!alive()) return;
        std::vector<std::string> styles;
        auto add = [&](const std::string& s) { if (std::none_of(styles.begin(), styles.end(), [&](const std::string& x) { return text::icmp(x, s) == 0; })) styles.push_back(s); };
        for (const Face& f : faces_) add(f.style.empty() ? styleName(f.weightBold(), f.italic()) : f.style);
        if (!(flags_ & CF_NOSIMULATIONS) && !faces_.empty())
            for (int i = 0; i < 4; i++) {
                const bool b = i & 2, it = i & 1;
                if (std::none_of(styles.begin(), styles.end(), [&](const std::string& s) { return styleIsBold(s) == b && styleIsItalic(s) == it; })) add(styleName(b, it));
            }
        send(cmb2, CB_RESETCONTENT);
        for (const std::string& s : styles) sendStr(cmb2, CB_INSERTSTRING, 0xFFFF, s);
        std::string style = choice.style;
        if (indexOf(cmb2, style) < 0) {
            style = styles.empty() ? std::string() : styles[0];
            for (const std::string& s : styles) if (styleIsBold(s) == choice.bold && styleIsItalic(s) == choice.italic) { style = s; break; }
        }
        if (!style.empty()) { select(cmb2, style); applyStyle(style); } else setText(cmb2, choice.style);

        std::set<int> sizes;
        const bool raster = !faces_.empty() && std::all_of(faces_.begin(), faces_.end(), [](const Face& f) { return f.type & RASTER_FONTTYPE; });
        if (raster) for (const Face& f : faces_) sizes.insert(f.points);
        else sizes = {8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72};
        send(cmb3, CB_RESETCONTENT);
        const int lo = mem::rds16(params + cf::kMin), hi = mem::rds16(params + cf::kMax);
        for (int s : sizes) if (s > 0 && (!(flags_ & CF_LIMITSIZE) || (s >= lo && s <= hi))) sendStr(cmb3, CB_INSERTSTRING, 0xFFFF, std::to_string(s));
        select(cmb3, std::to_string(choice.points));

        const char* about = faces_.empty() ? "" : raster ? "Made for the screen, in fixed sizes. On paper a similar font takes its place."
                                                         : (faces_[0].type & TRUETYPE_FONTTYPE) ? "This font looks the same on screen and on paper." : "This is a scalable font.";
        setText(stc6, about);
        updateSample();
    }
    void applyStyle(const std::string& s) {
        choice.style = s;
        choice.bold = styleIsBold(s);
        choice.italic = styleIsItalic(s);
    }
    void setStyle(const std::string& s) { if (!s.empty()) { applyStyle(s); updateSample(); } }
    void updateSample() {
        describe(choice, faces_, flags_);
        if (HWND16 s = item(stc5)) user::invalidate(s, nullptr, true);
    }
    void paintSample(HWND16 ctl) {
        user::PaintScope ps(ctl);
        user::Wnd* w = user::wnd(ctl);
        if (!w) return;
        const Rect r{0, 0, w->client.w(), w->client.h()};
        gdi::fillRect(ps.dc, r, gdi::sysColorBrush(COLOR_BTNFACE));
        if (choice.face.empty()) return;
        LogFont f;
        fillLogFont(choice, dpi_, f);
        api::Scratch s(lf::kSize);
        std::memcpy(mem::ptr(s, lf::kSize), f.data(), f.size());
        const HGDIOBJ16 font = u16(guest::call("GDI", "CREATEFONTINDIRECT", api::Args().p(s)));
        if (!font) return;
        const HGDIOBJ16 old = gdi::selectObject(ps.dc, font);
        const char* sample = f[lf::kCharSet] == SYMBOL_CHARSET ? "ABC abc 123" : "AaBbYyZz";
        int cx = 0, cy = 0;
        gdi::textExtent(ps.dc, sample, cx, cy);
        const int mode = gdi::setBkMode(ps.dc, 1);
        // Black is only the default; on a dark background it follows the window text.
        const u32 color = gdi::setTextColor(ps.dc, choice.color ? choice.color : gdi::sysColor(COLOR_BTNTEXT));
        gdi::textOut(ps.dc, std::max(2, (r.w() - cx) / 2), (r.h() - cy) / 2, sample, &r);
        gdi::setTextColor(ps.dc, color);
        gdi::setBkMode(ps.dc, mode);
        gdi::selectObject(ps.dc, old);
        gdi::deleteObject(font);
    }
    void ok() {
        const std::string face = text(cmb1), size = text(cmb3), style = text(cmb2);
        char* rest = nullptr;
        const long pts = std::strtol(size.c_str(), &rest, 10);
        if (size.empty() || *rest || pts < 1 || pts > 999) { if (!size.empty() || !(flags_ & CF_NOSIZESEL)) { warn("The size must be a number."); if (alive()) focusOn(cmb3); return; } }
        else choice.points = int(pts);
        const int lo = mem::rds16(params + cf::kMin), hi = mem::rds16(params + cf::kMax);
        if ((flags_ & CF_LIMITSIZE) && (choice.points < lo || choice.points > hi)) {
            warn("The size must be between " + std::to_string(lo) + " and " + std::to_string(hi) + " points.");
            if (alive()) focusOn(cmb3);
            return;
        }
        if (indexOf(cmb1, face) < 0) {
            if ((flags_ & CF_FORCEFONTEXIST) || face.empty()) { warn(face.empty() ? "Choose a font first." : "There is no font called " + face + "."); if (alive()) focusOn(cmb1); return; }
            choice.face = face.substr(0, 31);
            faces_ = enumerate(dc_, choice.face);
        } else {
            typedFace();
        }
        if (indexOf(cmb2, style) < 0 && !style.empty()) {
            if (flags_ & CF_FORCEFONTEXIST) { warn("This font has no style called " + style + "."); if (alive()) focusOn(cmb2); return; }
            applyStyle(style);
        }
        describe(choice, faces_, flags_);
        store(params, flags_, choice, dpi_);
        end(1);
    }
};

std::vector<u8> fontTemplate() {
    constexpr u32 kList = CBS_SIMPLE | CBS_AUTOHSCROLL | CBS_DISABLENOSCROLL | WS_VSCROLL | WS_TABSTOP | WS_GROUP;
    user::DlgBuilder b("Font", 0, 0, 280, 182, kDialogStyle);
    b.font(8, "MS Sans Serif")
        .item("STATIC", "&Font:", stc1, 8, 6, 40, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb1, 8, 16, 100, 74, kList | CBS_SORT)
        .item("STATIC", "Font St&yle:", stc2, 116, 6, 44, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb2, 116, 16, 60, 74, kList)
        .item("STATIC", "&Size:", stc3, 184, 6, 30, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb3, 184, 16, 34, 74, kList)
        .item("BUTTON", "Effects", grp1, 8, 96, 100, 62, BS_GROUPBOX | WS_GROUP)
        .item("BUTTON", "Stri&keout", chx1, 14, 108, 60, 11, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "&Underline", chx2, 14, 121, 60, 11, BS_AUTOCHECKBOX | WS_TABSTOP)
        .item("STATIC", "&Color:", stc4, 14, 137, 24, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb4, 40, 135, 62, 100, CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Sample", grp2, 116, 96, 156, 62, BS_GROUPBOX | WS_GROUP)
        .item("STATIC", "", stc5, 121, 107, 146, 47, SS_LEFT | SS_NOPREFIX | WS_GROUP)
        .item("STATIC", "", stc6, 8, 164, 264, 10, SS_LEFT | SS_NOPREFIX | WS_GROUP)
        .item("BUTTON", "OK", IDOK, 226, 8, 46, 14, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Cancel", IDCANCEL, 226, 26, 46, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Apply", psh3, 226, 44, 46, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Help", pshHelp, 226, 62, 46, 14, BS_PUSHBUTTON | WS_TABSTOP);
    return b.build();
}
}  // namespace

s16 FontStyleEnumProc(FarPtr font, FarPtr tm, u16 type, FarPtr param) { return collect(font, tm, type, param.v); }
s16 FontFamilyEnumProc(FarPtr font, FarPtr tm, u16 type, FarPtr param) { return collect(font, tm, type, param.v); }

u16 ChooseFont(FarPtr lp) {
    if (!checkStruct(lp, cf::kSize)) return 0;
    const u32 flags = mem::rd32(lp + cf::kFlags);
    Custom c;
    c.owner = mem::rd16(lp + cf::kOwner);
    c.params = lp;
    c.enableHook = flags & CF_ENABLEHOOK;
    c.byName = flags & CF_ENABLETEMPLATE;
    c.byHandle = flags & CF_ENABLETEMPLATEHANDLE;
    c.hook = mem::rdFar(lp + cf::kHook);
    c.inst = c.templateHandle = mem::rd16(lp + cf::kInst);
    c.templateName = mem::rdFar(lp + cf::kTemplate);
    if (!checkCustom(c)) return 0;
    const int lo = mem::rds16(lp + cf::kMin), hi = mem::rds16(lp + cf::kMax);
    if ((flags & CF_LIMITSIZE) && hi < lo) { setError(CFERR_MAXLESSTHANMIN); return 0; }
    if (!(flags & CF_BOTH)) { setError(CFERR_NOFONTS); return 0; }

    const Sources dcs(flags, mem::rd16(lp + cf::kDC));
    const int dpi = dpiOf(dcs.screen);
    const HDC16 listDC = flags & CF_SCREENFONTS || !dcs.printer ? dcs.screen : dcs.printer;
    Initial start = initialChoice(lp, flags, dcs.screen, dpi);

    if (!c.any()) {
        FontDialogReq r;
        r.face = text::toUtf8(start.c.face);
        r.pointSize = start.c.points;
        r.bold = start.c.bold;
        r.italic = start.c.italic;
        r.underline = start.c.underline;
        r.strike = start.c.strike;
        r.fixedOnly = flags & CF_FIXEDPITCHONLY;
        r.rgb = (start.c.color & 255) << 16 | (start.c.color & 0xFF00) | (start.c.color >> 16 & 255);
        for (;;) {
            r.owner = panelOwner(c.owner);
            if (!platform().fontDialog(r)) break;
            if (!r.ok) return 0;
            Choice out = start.c;
            out.face = text::fromUtf8(r.face).substr(0, 31);
            out.points = std::clamp(int(std::lround(r.pointSize)), 1, 999);
            out.bold = r.bold;
            out.italic = r.italic;
            out.style = styleName(r.bold, r.italic);
            if (flags & CF_EFFECTS) {
                out.underline = r.underline;
                out.strike = r.strike;
                out.color = (r.rgb & 255) << 16 | (r.rgb & 0xFF00) | (r.rgb >> 16 & 255);
            }
            if ((flags & CF_LIMITSIZE) && (out.points < lo || out.points > hi)) {
                user::messageBox(c.owner, "The size must be between " + std::to_string(lo) + " and " + std::to_string(hi) + " points.", "Font", MB_OK | MB_ICONEXCLAMATION);
                r.pointSize = std::clamp(out.points, lo, hi);
                continue;
            }
            describe(out, enumerate(listDC, out.face), flags);
            store(lp, flags, out, dpi);
            return 1;
        }
    }

    auto d = std::make_shared<FontDialog>(flags, listDC, dpi);
    d->choice = start.c;
    const std::vector<Face> screen = flags & CF_SCREENFONTS ? enumerate(dcs.screen, "") : std::vector<Face>(), printer = dcs.printer ? enumerate(dcs.printer, "") : std::vector<Face>();
    auto has = [](const std::vector<Face>& v, const Face& f) { return std::any_of(v.begin(), v.end(), [&](const Face& x) { return text::icmp(faceOf(x.font), faceOf(f.font)) == 0; }); };
    for (const auto* list : {&screen, &printer})
        for (const Face& f : *list) {
            if (!allowed(f, flags)) continue;
            if ((flags & CF_WYSIWYG) && (flags & CF_BOTH) == CF_BOTH && !(has(screen, f) && has(printer, f))) continue;
            const std::string name = faceOf(f.font);
            if (std::none_of(d->families.begin(), d->families.end(), [&](const std::string& x) { return text::icmp(x, name) == 0; })) d->families.push_back(name);
        }
    if (d->families.empty()) { setError(CFERR_NOFONTS); return 0; }
    return runModal(d, c, fontTemplate(), kFontProc) != 0;
}
}  // namespace commdlg
