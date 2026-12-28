// COMMDLG.DLL: exports, extended errors and GetFileTitle.
#include <map>

#include "ext/commdlg_internal.h"
#include "ext/ext.h"

namespace commdlg {
namespace {
std::map<HTASK16, u32> g_errors;
}
void setError(u32 e) { if (Task* t = sched::cur()) g_errors[t->h] = e; }
u32 lastError() { Task* t = sched::cur(); auto it = t ? g_errors.find(t->h) : g_errors.end(); return it == g_errors.end() ? 0 : it->second; }

namespace {
s16 Wep(s16) { return 1; }
u32 CommDlgExtendedError() { return lastError(); }

// Name without the directory. Positive result = buffer size needed, negative = not a file name.
s16 GetFileTitle(FarPtr file, FarPtr out, u16 cap) {
    const std::string s = guest::str(file);
    if (s.empty() || s.find_first_of("*?[]") != std::string::npos) return -1;
    const size_t cut = s.find_last_of("\\/:");
    std::string t = cut == std::string::npos ? s : s.substr(cut + 1);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    if (t.empty()) return -1;
    if (cap <= t.size() || guest::room(out, u32(t.size() + 1)) <= t.size()) return s16(t.size() + 1);
    mem::putStr(out, t, t.size() + 1);
    return 0;
}
// Our dialogs draw their pictures themselves, so there are no bitmaps to recolour.
u16 LoadAlterBitmap(s16, u32, u32) { return 0; }

// Number fields accept digits and editing keys only; everything else is the control's own business.
u32 EditIntegerOnly(u16 h, u16 msg, u16 wp, u32 lp) {
    if (msg == WM_CHAR && wp >= ' ' && (wp < '0' || wp > '9')) { platform().beep(0); return 0; }
    return subclassProc(h, msg, wp, lp);
}
}  // namespace
}  // namespace commdlg

namespace ext {
void registerCommdlg() {
    using namespace commdlg;
    sched::onTaskExit([](Task& t) { g_errors.erase(t.h); });
    api::ModuleDef& m = api::module("COMMDLG");
    m.fn(1, "GETOPENFILENAME", &GetOpenFileName);
    m.fn(2, "GETSAVEFILENAME", &GetSaveFileName);
    m.fn(5, "CHOOSECOLOR", &ChooseColor);
    // The dialog procedures take their dialog from the window, so one function serves them all.
    m.fn(6, "FILEOPENDLGPROC", &dialogProc);
    m.fn(7, "FILESAVEDLGPROC", &dialogProc);
    m.fn(8, "COLORDLGPROC", &dialogProc);
    m.fn(9, "LOADALTERBITMAP", &LoadAlterBitmap);
    m.fn(11, "FINDTEXT", &FindText);
    m.fn(12, "REPLACETEXT", &ReplaceText);
    m.fn(13, "FINDTEXTDLGPROC", &dialogProc);
    m.fn(14, "REPLACETEXTDLGPROC", &dialogProc);
    m.fn(15, "CHOOSEFONT", &ChooseFont);
    m.fn(16, "FORMATCHARDLGPROC", &dialogProc);
    m.fn(18, "FONTSTYLEENUMPROC", &FontStyleEnumProc);
    m.fn(19, "FONTFAMILYENUMPROC", &FontFamilyEnumProc);
    m.fn(20, "PRINTDLG", &PrintDlg);
    m.fn(21, "PRINTDLGPROC", &dialogProc);
    m.fn(22, "PRINTSETUPDLGPROC", &dialogProc);
    m.fn(23, "EDITINTEGERONLY", &EditIntegerOnly);
    m.fn(25, "WANTARROWS", &subclassProc);
    m.fn(26, "COMMDLGEXTENDEDERROR", &CommDlgExtendedError);
    m.fn(27, "GETFILETITLE", &GetFileTitle);
    m.fn(28, "WEP", &Wep);
    m.fn(29, "DWLBSUBCLASS", &subclassProc);
    m.fn(30, "DWUPARROWHACK", &subclassProc);
    m.fn(31, "DWOKSUBCLASS", &subclassProc);
}
}  // namespace ext
