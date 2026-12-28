// Native look: control parts and system colours, taken from the theme renderer.
#include "platform/mac/theme.h"

#include <algorithm>
#include <cstdio>

#include "gdi/raster_internal.h"
// MacTypes.h already has a typedef of this name.
#define ResType Win16ResType
#include "kernel/module.h"
#undef ResType

namespace gdi {
using namespace win16;

namespace {

constexpr int kColors = COLOR_ENDCOLORS + 1;
std::optional<u32> g_override[kColors];
HGDIOBJ16 g_brush[kColors];

theme::Part themePart(Part p) {
    switch (p) {
    case Part::PushButton: return theme::Part::PushButton;
    case Part::DefaultButton: return theme::Part::DefaultButton;
    case Part::Checkbox: return theme::Part::Checkbox;
    case Part::Radio: return theme::Part::Radio;
    case Part::TextField: return theme::Part::TextField;
    case Part::PopUpButton: return theme::Part::PopUpButton;
    case Part::ComboButton: return theme::Part::ComboButton;
    case Part::ListFrame: return theme::Part::ListFrame;
    case Part::GroupBox: return theme::Part::GroupBox;
    case Part::ScrollTrackV: return theme::Part::ScrollTrackV;
    case Part::ScrollTrackH: return theme::Part::ScrollTrackH;
    case Part::ScrollKnobV: return theme::Part::ScrollKnobV;
    case Part::ScrollKnobH: return theme::Part::ScrollKnobH;
    case Part::ScrollArrowUp: return theme::Part::ScrollArrowUp;
    case Part::ScrollArrowDown: return theme::Part::ScrollArrowDown;
    case Part::ScrollArrowLeft: return theme::Part::ScrollArrowLeft;
    case Part::ScrollArrowRight: return theme::Part::ScrollArrowRight;
    case Part::TitleClose: return theme::Part::TitleClose;
    case Part::TitleMinimize: return theme::Part::TitleMinimize;
    case Part::TitleZoom: return theme::Part::TitleZoom;
    case Part::MdiTitlebar: return theme::Part::MdiTitlebar;
    case Part::SelectionRow: return theme::Part::SelectionRow;
    case Part::FocusRing: return theme::Part::FocusRing;
    case Part::SizeGrip: return theme::Part::SizeGrip;
    case Part::MenuSelection: return theme::Part::MenuSelection;
    }
    return theme::Part::PushButton;
}

u32 mix(u32 a, u32 b, int percentB) {
    u32 out = 0xFF000000u;
    for (int s = 0; s < 24; s += 8) out |= ((a >> s & 0xFF) * u32(100 - percentB) + (b >> s & 0xFF) * u32(percentB) + 50) / 100 << s;
    return out;
}

// The classic palette expressed in current macOS colours, 0xFFRRGGBB.
u32 nativeColor(int index) {
    const theme::Metrics& m = theme::metrics();
    constexpr u32 black = 0xFF000000u, white = 0xFFFFFFFFu;
    const bool dark = ((m.windowBg >> 8) & 0xFF) < 128;
    switch (index) {
    case COLOR_SCROLLBAR: return m.scrollTrack;
    case COLOR_BACKGROUND: return m.appWorkspace;
    // Native title bars do not use the caption colours. Programs do, to show which icon is the chosen one
    // (Program Manager, Control Panel), so these have to stand out like a selection.
    case COLOR_ACTIVECAPTION: return m.selection;
    case COLOR_INACTIVECAPTION: return mix(m.windowBg, dark ? white : black, 8);
    case COLOR_MENU: return m.controlBg;
    case COLOR_WINDOW: return m.controlBg;
    // Also a background for white text (the page number in Write), so it is darker than a plain hairline.
    case COLOR_WINDOWFRAME: return mix(m.windowBg, m.controlText, dark ? 40 : 56);
    case COLOR_MENUTEXT: return m.controlText;
    case COLOR_WINDOWTEXT: return m.controlText;
    case COLOR_CAPTIONTEXT: return m.selText;
    case COLOR_ACTIVEBORDER: return m.windowBg;
    case COLOR_INACTIVEBORDER: return m.windowBg;
    case COLOR_APPWORKSPACE: return m.appWorkspace;
    case COLOR_HIGHLIGHT: return m.selection;
    case COLOR_HIGHLIGHTTEXT: return m.selText;
    case COLOR_BTNFACE: return m.windowBg;
    // On a dark window a darker line cannot be seen, and neither can the disabled symbols drawn in this colour.
    case COLOR_BTNSHADOW: return dark ? mix(m.windowBg, white, 20) : mix(m.windowBg, black, 32);
    // Never exactly LTGRAY, which it nearly is: text that a program draws in RGB(192,192,192) on the same grey is meant to
    // vanish, disabled text is not. inkFor() tells them apart by the colour.
    case COLOR_GRAYTEXT: return m.disabledText == 0xFFC0C0C0u ? 0xFFC1C1C1u : m.disabledText;
    case COLOR_BTNTEXT: return m.controlText;
    case COLOR_INACTIVECAPTIONTEXT: return m.secondaryText;
    // The lit edge of 3D frames has to stand out from the face, and recent systems have a white one.
    case COLOR_BTNHIGHLIGHT: return dark ? mix(m.windowBg, white, 36) : (m.windowBg & 0xFF) > 0xF4 ? mix(m.windowBg, black, 12) : white;
    default: return black;
    }
}

// Native push buttons are a translucent veil over the window background. On another backdrop (WinHelp's dark
// button bar) they would vanish, so the face colour goes underneath, in the shape the veil itself has.
theme::Image withPlate(const theme::Image& in) {
    theme::Image out = in;
    const u32 face = colorFromPixel(sysColor(COLOR_BTNFACE));    // 0xRRGGBB, the swap works both ways
    const u32 full = in.px[size_t(in.h / 2) * size_t(in.w) + size_t(in.w / 2)] >> 24;
    if (!full) return out;
    for (u32& p : out.px) {
        const u32 a = p >> 24, cover = std::min(255u, a * 255 / full), under = cover * (255 - a) / 255;
        u32 q = (a + under) << 24;
        for (int s = 0; s < 24; s += 8) q |= std::min(255u, (p >> s & 0xFF) + (face >> s & 0xFF) * under / 255) << s;
        p = q;
    }
    return out;
}

}  // namespace

void drawPart(HDC16 hdc, Part p, const PartState& st, const Rect& r) {
    Dc* dc = dcPtr(hdc);
    if (!dc || isMeta(*dc)) return;
    const Rect d = lpToDp(*dc, r);
    if (d.empty() || !clipOf(*dc).intersects(d)) return;
    int scale = 1;
    if (dc->kind == DcKind::Window) scale = dc->surface ? dc->surface->scale : 1;
    else if (const Bitmap* b = bitmapPtr(dc->s.bitmap); b && dc->kind == DcKind::Memory) scale = b->scale;
    theme::State s;
    s.pressed = st.pressed;
    s.disabled = st.disabled;
    s.focused = st.focused;
    s.checked = st.checked;
    s.mixed = st.mixed;
    s.windowActive = st.windowActive;
    s.hot = st.hot;
    // Rendering may have to visit the main thread, which may be waiting for this surface: no lock yet.
    std::shared_ptr<const theme::Image> img = theme::render(themePart(p), s, d.w(), d.h(), scale);
    if (!img || img->px.empty()) return;
    theme::Image solid;
    const theme::Image* src = img.get();
    if (st.plate) { solid = withPlate(*img); src = &solid; }
    Canvas cv(*dc);
    if (!cv) return;
    const int x = (d.left + cv.orgX) * cv.scale, y = (d.top + cv.orgY) * cv.scale;
    for (const Rect& c : cv.clip.rects()) {
        const Rect q = c.intersect(d);
        if (q.empty()) continue;
        const int clip[4] = {(q.left + cv.orgX) * cv.scale, (q.top + cv.orgY) * cv.scale, (q.right + cv.orgX) * cv.scale, (q.bottom + cv.orgY) * cv.scale};
        theme::composite(cv.px, cv.pw, cv.ph, cv.stride, *src, x, y, clip);
        for (int py = clip[1]; py < clip[3]; py++) {
            u32* row = cv.px + size_t(py) * size_t(cv.stride);
            if (cv.mono) for (int px = clip[0]; px < clip[2]; px++) row[px] = ((row[px] >> 8) & 0xFF) >= 128 ? 0xFFFFFFFFu : 0xFF000000u;
            else for (int px = clip[0]; px < clip[2]; px++) row[px] |= 0xFF000000u;
        }
    }
    cv.touch(d);
}

u32 sysColor(int index) {
    if (index < 0 || index >= kColors) return 0;
    return g_override[index] ? *g_override[index] : colorFromPixel(nativeColor(index));
}
// The brush handle of a colour never changes; its colour follows SetSysColors and the system theme.
HGDIOBJ16 sysColorBrush(int index) {
    if (index < 0 || index >= kColors) return 0;
    if (!brushPtr(g_brush[index])) {
        g_brush[index] = createSolidBrush(0);
        if (Obj* o = obj(g_brush[index])) { o->owner = 0; o->stock = true; }
    }
    if (Brush* b = brushPtr(g_brush[index])) b->color = sysColor(index);
    return g_brush[index];
}
void setSysColor(int index, u32 colorref) {
    if (index < 0 || index >= kColors) return;
    // Going back to the native colour ends the override, so that it follows the appearance of the Mac again.
    if ((colorref & 0xFFFFFF) == colorFromPixel(nativeColor(index))) g_override[index].reset();
    else g_override[index] = colorref & 0xFFFFFF;
    if (Brush* b = brushPtr(g_brush[index])) b->color = sysColor(index);
}

// Control Panel keeps the chosen colours in WIN.INI and its schemes in CONTROL.INI.
void colorsInit() {
    static constexpr const char* kKeys[] = {
        "Scrollbar", "Background", "ActiveTitle", "InactiveTitle", "Menu", "Window", "WindowFrame", "MenuText", "WindowText",
        "TitleText", "ActiveBorder", "InactiveBorder", "AppWorkspace", "Hilight", "HilightText", "ButtonFace", "ButtonShadow",
        "GrayText", "ButtonText", "InactiveTitleText", "ButtonHilight"};
    for (int i = 0; i < int(std::size(kKeys)); i++) {
        unsigned r = 0, g = 0, b = 0;
        if (sscanf(kernel::profileString("colors", kKeys[i], "").c_str(), "%u%u%u", &r, &g, &b) == 3)
            setSysColor(i, (r & 0xFF) | (g & 0xFF) << 8 | (b & 0xFF) << 16);
    }
    // The scheme that leads back to the look of the Mac has to know the present colours.
    static constexpr int kSchemeOrder[] = {
        COLOR_BACKGROUND, COLOR_APPWORKSPACE, COLOR_WINDOW, COLOR_WINDOWTEXT, COLOR_MENU, COLOR_MENUTEXT, COLOR_ACTIVECAPTION,
        COLOR_INACTIVECAPTION, COLOR_CAPTIONTEXT, COLOR_ACTIVEBORDER, COLOR_INACTIVEBORDER, COLOR_WINDOWFRAME, COLOR_SCROLLBAR,
        COLOR_BTNFACE, COLOR_BTNSHADOW, COLOR_BTNTEXT, COLOR_GRAYTEXT, COLOR_HIGHLIGHT, COLOR_HIGHLIGHTTEXT,
        COLOR_INACTIVECAPTIONTEXT, COLOR_BTNHIGHLIGHT};
    std::string scheme;
    for (int i : kSchemeOrder) {
        char hex[12];
        snprintf(hex, sizeof hex, "%s%X", scheme.empty() ? "" : ",", colorFromPixel(nativeColor(i)));
        scheme += hex;
    }
    if (kernel::profileString("color schemes", "Windows Default", "", "CONTROL.INI") != scheme)
        kernel::writeProfileString("color schemes", "Windows Default", scheme.c_str(), "CONTROL.INI");
}
}  // namespace gdi
