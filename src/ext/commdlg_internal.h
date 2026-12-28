// Shared by the files that make up COMMDLG:
//   commdlg.cpp          exports, errors, GetFileTitle
//   commdlg_dialogs.cpp  running emulated dialogs with hooks and templates; Find and Replace
//   commdlg_file.cpp, commdlg_color.cpp, commdlg_font.cpp, commdlg_print.cpp
// Every dialog has two forms: the Mac panel of platform(), and a dialog made of ordinary controls with the
// documented control ids for programs that install a hook or bring their own template.
#pragma once
#include "common/win16_consts.h"
#include "ext/guestutil.h"
#include "user/controls.h"
#include "user/wnd_private.h"

namespace commdlg {
using namespace win16;

// ---- extended error, per task --------------------------------------------------------------------
void setError(u32 e);
u32 lastError();

// ---- what the caller wants changed about a dialog ------------------------------------------------
struct Custom {
    HWND16 owner = 0;
    FarPtr params;                       // the caller's structure
    bool enableHook = false, byName = false, byHandle = false;
    FarPtr hook;
    HINST16 inst = 0;                    // module of the template
    FarPtr templateName;
    u16 templateHandle = 0;
    bool any() const { return enableHook || byName || byHandle; }
};
// Checks everything that has its own error code; false = the call fails with lastError() set.
bool checkCustom(const Custom& c);
// Checks the structure pointer and lStructSize.
bool checkStruct(FarPtr p, u32 size);

// ---- emulated dialogs ----------------------------------------------------------------------------
class Dialog {
public:
    virtual ~Dialog() = default;
    HWND16 h = 0, owner = 0;
    FarPtr params, hook;
    bool ready = false;                  // init() is done; the hook sees WM_INITDIALOG and everything after it
    bool hookShows = false;              // the hook answered WM_INITDIALOG with FALSE: it shows a modeless dialog itself

    virtual bool init() { return true; }                        // false: init() set the focus itself
    virtual u16 message(u16 msg, u16 wp, u32 lp) { return 0; }  // like a dialog procedure
    virtual void command(u16 id, u16 code) {}                   // WM_COMMAND except IDCANCEL, IDABORT and Help
    virtual void cancel() { end(0); }
    virtual void end(s16 result) { user::endDialog(h, result); }

    bool alive() const { return user::wnd(h) != nullptr; }
    u32 callHook(u16 msg, u16 wp, u32 lp) { return hook ? guest::callback(hook, api::Args().w(h).w(msg).w(wp).d(lp)) : 0; }
    // Controls may be missing from a program's template: everything below tolerates that.
    HWND16 item(u16 id) const;
    u32 send(u16 id, u16 msg, u16 wp = 0, u32 lp = 0) const { HWND16 c = item(id); return c ? user::sendMsg(c, msg, wp, lp) : 0; }
    u32 sendStr(u16 id, u16 msg, u16 wp, std::string_view s) const { HWND16 c = item(id); return c ? user::sendMsgStr(c, msg, wp, s) : 0; }
    std::string text(u16 id) const { HWND16 c = item(id); return c ? user::windowText(c) : std::string(); }
    void setText(u16 id, std::string_view s) const { if (HWND16 c = item(id)) user::setWindowText(c, s); }
    std::string itemText(u16 id, u16 getTextMsg, u16 index) const;     // LB_GETTEXT / CB_GETLBTEXT
    bool checked(u16 id) const { return send(id, BM_GETCHECK) & 3; }
    void check(u16 id, bool on) const { send(id, BM_SETCHECK, on); }
    void checkRadio(u16 first, u16 last, u16 id) const { for (u16 i = first; i <= last; i++) check(i, i == id); }
    void enable(u16 id, bool on) const { if (HWND16 c = item(id)) user::enableWindow(c, on); }
    void hide(u16 id) const;             // hidden controls cannot be reached with the keyboard either
    void focusOn(u16 id) const;          // with the text selected
    void warn(const std::string& text) const;
    // Answers WM_DRAWITEM for lists and combo boxes with strings: optional icon or colour swatch, then text.
    void drawEntry(FarPtr drawItem, const HostImage* icon = nullptr, int indent = 0, std::optional<u32> swatch = {}) const;
};

// Template given by the caller, else ours. nullopt: lastError() is set.
struct Template { std::vector<u8> bytes; HINST16 inst = 0; };
std::optional<Template> chooseTemplate(const Custom& c, const std::vector<u8>& standard);
// Runs a modal dialog whose dialog procedure is COMMDLG.<procOrdinal>. Returns what ended it, 0 on failure.
u16 runModal(std::shared_ptr<Dialog> d, const Custom& c, const std::vector<u8>& standard, u16 procOrdinal);
HWND16 openModeless(std::shared_ptr<Dialog> d, const Custom& c, const std::vector<u8>& standard, u16 procOrdinal);
u16 dialogProc(u16 h, u16 msg, u16 wp, u32 lp);                 // FileOpenDlgProc and its siblings
Dialog* dialogOf(HWND16 h);
u16 registered(const char* name);           // number of a registered message

// Gets the program's windows ready for a Mac panel (pending painting done, mouse capture released).
// Returns the window it belongs to, 0 = none.
HostWin panelOwner(HWND16 owner);

// ---- subclassed controls -------------------------------------------------------------------------
// Replaces the window procedure of a control with COMMDLG.<ordinal>, which calls the dialog's
// controlMessage() first. nullopt = go on with the control's own procedure.
void subclass(const Dialog& d, u16 id, u16 procOrdinal);
u32 subclassProc(u16 h, u16 msg, u16 wp, u32 lp);
class ControlHost {
public:
    virtual ~ControlHost() = default;
    virtual std::optional<u32> controlMessage(HWND16 ctl, u16 id, u16 msg, u16 wp, u32 lp) = 0;
};

// ---- the dialogs. Arguments and results are those of the exported functions. ---------------------
u16 GetOpenFileName(FarPtr lp);
u16 GetSaveFileName(FarPtr lp);
u16 ChooseColor(FarPtr lp);
u16 ChooseFont(FarPtr lp);
s16 FontStyleEnumProc(FarPtr lf, FarPtr tm, u16 type, FarPtr param);
s16 FontFamilyEnumProc(FarPtr lf, FarPtr tm, u16 type, FarPtr param);
u16 PrintDlg(FarPtr lp);
u16 FindText(FarPtr lp);
u16 ReplaceText(FarPtr lp);

// Export numbers used as dialog and control procedures.
constexpr u16 kFileOpenProc = 6, kFileSaveProc = 7, kColorProc = 8, kFindProc = 13, kReplaceProc = 14, kFontProc = 16,
              kStyleEnumProc = 18, kFamilyEnumProc = 19, kPrintProc = 21, kSetupProc = 22, kEditIntegerOnly = 23, kWantArrows = 25;
constexpr u32 kDialogStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | DS_MODALFRAME;
}  // namespace commdlg
