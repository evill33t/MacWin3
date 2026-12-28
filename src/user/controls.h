// Private to the built-in controls and the dialog manager: controls.cpp, edit.cpp, listbox.cpp,
// combobox.cpp, scroll.cpp, dialog.cpp.
#pragma once
#include "user/wnd_private.h"

namespace user {
using namespace win16;

// Base of the private state of every built-in control, kept in Wnd::ctl. Window procedures hold a
// shared_ptr while they run, so the state survives when a notification destroys the window; after every
// message sent to somebody else they must check alive().
class Ctl {
public:
    enum class Kind : u8 { Button, Static, Edit, ListBox, Combo, Scroll };
    const Kind kind;
    const HWND16 h;
    HGDIOBJ16 font = 0;          // 0 = system font

    Ctl(Kind k, HWND16 hw);
    virtual ~Ctl();
    Ctl(const Ctl&) = delete;
    Ctl& operator=(const Ctl&) = delete;

    Wnd* self() const;           // nullptr once the window is gone
    bool alive() const { return self() != nullptr; }
    u32 style() const { Wnd* w = self(); return w ? w->style : 0; }
    Rect clientRect() const;     // origin 0,0
    bool shown() const;          // visible with all ancestors
    bool windowActive() const;   // its top-level window is the active one
    void repaint(bool now = true);
};
std::shared_ptr<Ctl> ctlPtr(HWND16 h);
void ctlAttach(HWND16 h, std::shared_ptr<Ctl> c);
template <class T> std::shared_ptr<T> ctlAs(HWND16 h) {
    auto p = ctlPtr(h);
    return p && p->kind == T::kKind ? std::static_pointer_cast<T>(p) : nullptr;
}
// State of a control window, created on the first message it sees.
template <class T> std::shared_ptr<T> ctlEnsure(HWND16 h) {
    if (auto p = ctlAs<T>(h)) return p;
    Wnd* w = wnd(h);
    if (!w || w->destroying) return nullptr;
    auto p = std::make_shared<T>(h);
    ctlAttach(h, p);
    return p;
}

// ---- drawing helpers -----------------------------------------------------------------------------
HGDIOBJ16 fontOrSystem(HGDIOBJ16 f);
struct CtlDC {                   // client DC with the control's font; coalesces presents
    CtlDC(HWND16 h, HGDIOBJ16 font);
    ~CtlDC();
    CtlDC(const CtlDC&) = delete;
    operator HDC16() const { return dc; }
    HWND16 h;
    HDC16 dc;
};
// WM_PAINT of a control. As in Windows 3.1 a program may pass its own DC in wParam (Cardfile and many
// custom frames do); otherwise this is BeginPaint/EndPaint.
struct CtlPaint {
    CtlPaint(HWND16 h, u16 wParam);
    ~CtlPaint();
    CtlPaint(const CtlPaint&) = delete;
    HDC16 dc = 0;
    Rect rcPaint;
private:
    std::optional<PaintScope> own_;
    u16 saved_ = 0;
};
struct ClipScope {               // restricts drawing to r (device coordinates)
    ClipScope(HDC16 d, const Rect& r) : ClipScope(d, Region(r)) {}
    ClipScope(HDC16 d, const Region& r);
    ~ClipScope();
    ClipScope(const ClipScope&) = delete;
    HDC16 dc;
    Region old;
};
// Colour of whatever lies behind a child control (for the corners of rounded parts).
HGDIOBJ16 backdropBrush(HWND16 h, HDC16 dc);
bool defaultWindowBrush(HGDIOBJ16 brush);          // plain COLOR_WINDOW background, nothing the program chose
u32 textSelectionColor(bool focused);              // background of selected text, COLORREF
bool darkColors();
// One line of label text inside r, vertically centred. align = DT_LEFT/CENTER/RIGHT, optionally
// DT_NOPREFIX. Too long text is first set slightly smaller, then shortened with an ellipsis.
// Returns the rectangle the text covers.
Rect drawLabel(HDC16 dc, HGDIOBJ16 font, std::string_view text, const Rect& r, u16 align);
HGDIOBJ16 scaledFont(HGDIOBJ16 font, int percent);  // caller deletes
std::string ellipsize(HDC16 dc, std::string_view s, int width);

// Text field and list look: a rounded native frame for child windows with WS_BORDER. The window
// rectangle and the 1 point border of the client area stay as in Windows.
bool nativeFramed(const Wnd* w);
gdi::Part frameParts(const Wnd* w);                // TextField or ListFrame
void paintFrameNc(HWND16 h, bool focused);         // whole WM_NCPAINT, including scroll bars
// Client part of the frame plus background. `inner` receives the area contents may be drawn in.
void paintFieldBack(HWND16 h, HDC16 dc, bool focused, HGDIOBJ16 brush, const Rect& area);
Rect fieldInner(const Wnd* w);                     // client area inside the frame's rounding, client coords
// What scroll bars and items may cover without touching the outline or the focus ring; all of `outer` without a
// native frame. `outer` is the window rectangle in the coordinates wanted.
Region fieldOpening(const Wnd* w, const Rect& outer, bool focused);
void redrawFrame(HWND16 h, bool focused);          // frame only, after a focus change

// ---- keyboard cues -------------------------------------------------------------------------------
// Like the native UI, buttons show a focus ring only while the user navigates with the keyboard.
bool keyboardCues();
void setKeyboardCues(bool on);

// ---- messages ------------------------------------------------------------------------------------
Wnd* ctlParent(Wnd* w);                            // receiver of notifications; may be null
u32 sendParent(HWND16 ctl, u16 msg, u16 wp, u32 lp);
u32 callNumbered(u16 userOrdinal, const api::Args& a);
void requeueQuit(u16 code);                        // a modal loop swallowed WM_QUIT
bool filterMessage(const Msg& m, int code);        // WH_MSGFILTER / WH_SYSMSGFILTER; true = eaten
struct DrawItem {
    u16 ctlType = 0, ctlId = 0, itemId = 0, action = 0, state = 0;
    HWND16 item = 0;
    HDC16 dc = 0;
    Rect rc;
    u32 data = 0;
};
void sendDrawItem(HWND16 to, const DrawItem& d);
u16 dialogUnitX(HDC16 dc);                         // horizontal dialog base unit of the selected font
u32 dlgCode(HWND16 h);                             // WM_GETDLGCODE

// ---- class registration --------------------------------------------------------------------------
void registerEditClass();
void registerListClasses();
void registerComboClass();
void registerScrollClass(api::ModuleDef& m);       // class + scroll bar API
u32 editProc(HWND16 h, u16 msg, u16 wp, u32 lp);

// ---- cooperation between a combo box and its children --------------------------------------------
// The children notify the combo box with WM_COMMAND like any control; these cover the rest.
bool comboEditKey(HWND16 combo, u16 msg, u16 vk);  // true when the combo box consumed the key
bool comboDropped(HWND16 combo);
void editSetCombo(HWND16 edit, HWND16 combo);
HWND16 listCombo(HWND16 list);                     // combo box owning a ComboLBox, or 0
void comboListCancel(HWND16 combo);                // clicked outside the dropped list
void comboListPicked(HWND16 combo);                // mouse released over an item

// ---- directory lists (listbox.cpp) ---------------------------------------------------------------
int listDirectory(HWND16 list, u16 attrs, std::string_view spec, bool combo);  // LB_DIR / CB_DIR
int dlgDirList(HWND16 dlg, FarPtr pathSpec, u16 listId, u16 staticId, u16 attrs, bool combo);
bool dlgDirSelect(HWND16 dlg, FarPtr out, u16 cap, u16 listId, bool combo);

// ---- scroll bars ---------------------------------------------------------------------------------
constexpr int kPageAll = 1 << 20;                  // ScrollState::page: everything is visible, no knob
Rect scrollBarRect(HWND16 h, int bar);             // window relative (SB_HORZ/SB_VERT) or client (SB_CTL)
void redrawScrollBar(HWND16 h, int bar);
}  // namespace user
