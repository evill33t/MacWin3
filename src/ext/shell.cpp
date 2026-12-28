// SHELL.DLL: drag and drop, icons, the About box, environment strings and the shell hook. Program launching
// is in shell_exec.cpp, the registration database in shell_reg.cpp.
#include "ext/shell.h"

#include <algorithm>

#include "common/log.h"
#include "ext/ext.h"
#include "ext/guestutil.h"
#include "ext/shell_private.h"
#include "ext/shell_reg.h"
#include "kernel/dosfs.h"
#include "user/controls.h"
#include "user/wnd_private.h"

// Block behind the wParam of WM_DROPFILES; called by USER when files are dropped on a window.
u16 shellMakeDrop(const std::vector<std::string>& hostPaths, Point clientPt) {
    constexpr u16 kHeader = 8;                     // name offset, point, non-client flag
    std::string names;
    for (const std::string& p : hostPaths) {
        std::string dos = vfs::toDos(p);
        if (dos.empty() || names.size() + dos.size() > 60000) continue;
        names += dos;
        names += '\0';
    }
    if (names.empty()) return 0;
    names += '\0';
    const u16 h = kernel::globalAlloc(win16::GMEM_MOVEABLE | win16::GMEM_DDESHARE | win16::GMEM_ZEROINIT, u32(kHeader + names.size()));
    if (!h) return 0;
    const FarPtr p = kernel::globalLock(h);
    mem::wr16(p, kHeader);
    mem::wrPoint(p + 2, clientPt);
    std::memcpy(mem::ptr(p + kHeader, u32(names.size())), names.data(), names.size());
    kernel::globalUnlock(h);
    return h;
}

namespace shell {
using namespace win16;

namespace {
u16 Wep(s16) { return 1; }

// ---- drag and drop -------------------------------------------------------------------------------
void DragAcceptFiles(u16 h, u16 accept) {
    user::Wnd* w = user::wnd(h);
    if (!w) return;
    if (accept) w->exStyle |= WS_EX_ACCEPTFILES; else w->exStyle &= ~u32(WS_EX_ACCEPTFILES);
}
struct DropBlock {
    FarPtr p;
    u32 size = 0;
    u16 h = 0;
    explicit DropBlock(u16 handle) {
        if (!handle || !(p = kernel::globalLock(handle))) return;
        h = handle;
        size = std::min<u32>(kernel::globalSize(handle), 0x10000);
        if (size < 8 || mem::rd16(p) >= size) { kernel::globalUnlock(h); h = 0; }
    }
    ~DropBlock() { if (h) kernel::globalUnlock(h); }
    DropBlock(const DropBlock&) = delete;
};
u16 DragQueryFile(u16 hDrop, u16 index, FarPtr out, u16 cb) {
    DropBlock d(hDrop);
    if (!d.h) return 0;
    u16 n = 0;
    for (u32 at = mem::rd16(d.p); at < d.size; n++) {
        const u8* s = mem::ptr(d.p + int(at), d.size - at);
        const u32 len = u32(strnlen(reinterpret_cast<const char*>(s), d.size - at));
        if (!len) break;
        if (n == index) {
            if (!out) return u16(len);
            const u32 cap = guest::room(out, cb);
            return cap ? u16(mem::putStr(out, std::string(reinterpret_cast<const char*>(s), len), cap)) : 0;
        }
        at += len + 1;
    }
    return index == 0xFFFF ? n : 0;
}
u16 DragQueryPoint(u16 hDrop, FarPtr out) {
    DropBlock d(hDrop);
    if (!d.h || !mem::valid(out, 4, true)) return 0;
    mem::wr32(out, mem::rd32(d.p + 2));
    return !mem::rd16(d.p + 6);
}
void DragFinish(u16 hDrop) { if (hDrop) kernel::globalFree(hDrop); }

// ---- icons ---------------------------------------------------------------------------------------
constexpr int kIcon = 32;

u16 makeIcon(gdi::IconImage img) {
    if (!img.img) return 0;
    // Programs reserve 32 x 32 for an icon, whatever the file contains.
    img.w = img.h = kIcon;
    user::IconObj o;
    o.img = std::move(img);
    return user::createIconObj(std::move(o));
}
u16 iconFromImage(HostImage img) {
    if (!img) return 0;
    gdi::IconImage i;
    i.andMask.assign(size_t(kIcon) * kIcon, 0);
    i.xorMono.assign(size_t(kIcon) * kIcon, 0);
    for (int y = 0; y < kIcon; y++)
        for (int x = 0; x < kIcon; x++)
            i.andMask[size_t(y * kIcon + x)] = (img.px[size_t(y * img.h / kIcon) * size_t(img.w) + size_t(x * img.w / kIcon)] >> 24) < 128;
    i.img = std::move(img);
    return makeIcon(std::move(i));
}
std::string iconFile(FarPtr p) {
    const std::string name = guest::str(p);
    if (name.empty()) return name;
    if (auto found = vfs::searchPath(name)) return *found;
    return name.find('.') == std::string::npos ? vfs::searchPath(name + ".exe").value_or(name) : name;
}
u16 ExtractIcon(u16, FarPtr file, u16 index) {
    const std::string path = iconFile(file);
    if (path.empty()) return index == 0xFFFF ? 0 : 1;
    const auto n = iconCount(path);
    if (index == 0xFFFF) return n ? u16(*n) : 0;
    if (!n) return dos::exists(path) ? 1 : 0;      // 1: "not an executable or icon file"
    return makeIcon(iconFromFile(path, index, kIcon));
}
// Global block with one icon handle per word. Index 0xFFFF asks for the number of icons instead.
u16 InternalExtractIcon(u16 inst, FarPtr file, u16 index, u16 count) {
    if (!count && index != 0xFFFF) return 0;
    std::vector<u16> v;
    if (index == 0xFFFF) {
        v.push_back(ExtractIcon(inst, file, index));
    } else {
        const u32 have = ExtractIcon(inst, file, 0xFFFF);    // reading the file once more for every missing icon takes minutes
        for (u32 i = 0; i < count && (!i || index + i < have); i++) {
            v.push_back(ExtractIcon(inst, file, u16(index + i)));
            if (v.back() == 1) break;
        }
        v.resize(count, 0);
    }
    const u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, u32(v.size() * 2));
    if (!h) return 0;
    std::memcpy(mem::ptr(kernel::globalLock(h), u32(v.size() * 2)), v.data(), v.size() * 2);
    kernel::globalUnlock(h);
    return h;
}
u16 ExtractAssociatedIcon(u16, FarPtr path, FarPtr index) {
    const std::string file = guest::str(path);
    if (file.empty()) return 0;
    u16 at = mem::valid(index, 2) ? mem::rd16(index) : 0;
    auto put = [&](const std::string& p, u16 i) {
        if (const u32 cap = guest::room(path, 128)) mem::putStr(path, p, cap);
        if (mem::valid(index, 2, true)) mem::wr16(index, i);
    };
    std::string full = vfs::searchPath(file).value_or(file);
    auto from = [&](const std::string& p, u16 i) -> u16 {
        const auto n = iconCount(p);
        if (!n || !*n) return 0;
        if (i >= *n) i = 0;
        const u16 h = makeIcon(iconFromFile(p, i, kIcon));
        if (h) put(p, i);
        return h;
    };
    if (const u16 h = from(full, at)) return h;
    std::string exe;
    if (!iconCount(full) && findExecutable(file, "", exe) > 32)
        if (const u16 h = from(exe, at)) return h;
    // No Windows program knows this file: show what the Finder shows.
    if (auto host = vfs::toHost(full)) if (const u16 h = iconFromImage(macFileIcon(*host, kIcon * 2))) return h;
    return user::loadIcon(0, ResId(IDI_APPLICATION));
}

// ---- environment ---------------------------------------------------------------------------------
FarPtr environment() {
    Task* t = sched::cur();
    if (t->env && mem::valid(FarPtr(t->env, 0))) return FarPtr(t->env, 0);
    return FarPtr(guest::call("KERNEL", "GETDOSENVIRONMENT", {}));
}
u32 findEnv(std::string_view name) {
    FarPtr e = environment();
    if (!e || name.empty()) return 0;
    const u32 limit = mem::desc(e.sel()).limit;
    for (u32 at = e.off(); at < limit && mem::rd8(FarPtr(e.sel(), u16(at)));) {
        const std::string s = mem::str(FarPtr(e.sel(), u16(at)));
        size_t eq = s.find('=');
        if (eq != std::string::npos && text::icmp(std::string_view(s).substr(0, eq), name) == 0) return FarPtr(e.sel(), u16(at + eq + 1)).v;
        at += u32(s.size()) + 1;
    }
    return 0;
}
u32 FindEnvironmentString(FarPtr name) { return findEnv(guest::str(name)); }
u32 DoEnvironmentSubst(FarPtr p, u16 cb) {
    if (!guest::readable(p)) return 0;
    const std::string s = mem::str(p);
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        size_t e = s[i] == '%' ? s.find('%', i + 1) : std::string::npos;
        if (e == i + 1) { out += '%'; i = e; continue; }
        const u32 value = e != std::string::npos ? findEnv(std::string_view(s).substr(i + 1, e - i - 1)) : 0;
        if (!value) { out += s[i]; continue; }     // unknown names stay as they are
        out += mem::str(FarPtr(value));
        i = e;
    }
    if (out.size() + 1 > cb || guest::room(p, u32(out.size() + 1)) <= out.size()) return make32(u16(s.size()), 0);
    mem::putStr(p, out, out.size() + 1);
    return make32(u16(out.size()), 1);
}

// ---- shell hook ----------------------------------------------------------------------------------
// Program Manager and its replacements register a window that is told about top-level windows with registered
// messages, one for each hook code; wParam is the window. Program Manager gives the windows of an item its
// shortcut key that way.
std::vector<HWND16> g_hookWindows;
u32 g_hookHandle = 0;

u16 hookMessage(s16 code) {
    static const char* const kNames[] = {"OTHERWINDOWCREATED", "OTHERWINDOWDESTROYED", "ACTIVATESHELLWINDOW"};
    static u16 msgs[3] = {};
    if (code < HSHELL_WINDOWCREATED || code > HSHELL_ACTIVATESHELLWINDOW) return 0;
    u16& msg = msgs[code - 1];
    if (!msg) { api::Scratch s(kNames[code - 1]); msg = u16(guest::call("USER", "REGISTERWINDOWMESSAGE", api::Args().p(s))); }
    return msg;
}
u32 ShellHookProc(s16 code, u16 wp, u32 lp) {
    std::erase_if(g_hookWindows, [](HWND16 h) { return !user::wnd(h); });
    if (u16 msg = hookMessage(code))
        for (HWND16 h : std::vector<HWND16>(g_hookWindows)) if (h != wp && user::wnd(h)) user::postMsg(h, msg, wp, lp);
    return guest::call("USER", "CALLNEXTHOOKEX", api::Args().d(g_hookHandle).w(u16(code)).w(wp).d(lp));
}
u16 RegisterShellHook(u16 h, u16 action) {
    std::erase_if(g_hookWindows, [&](HWND16 x) { return x == h || !user::wnd(x); });
    if (action && !user::wnd(h)) return 0;
    if (action) g_hookWindows.push_back(h);
    if (!g_hookWindows.empty() && !g_hookHandle)
        g_hookHandle = guest::call("USER", "SETWINDOWSHOOKEX", api::Args().w(WH_SHELL).p(api::lookup("SHELL", 103)).w(0).w(0));
    else if (g_hookWindows.empty() && g_hookHandle) {
        guest::call("USER", "UNHOOKWINDOWSHOOKEX", api::Args().d(g_hookHandle));
        g_hookHandle = 0;
    }
    return 1;
}

// ---- About box -----------------------------------------------------------------------------------
constexpr u16 kTitle = 100, kSystem = 101, kText = 102, kMemory = 103;

std::string grouped(u32 n) {
    std::string s = std::to_string(n), sep = kernel::profileString("intl", "sThousand", ",").substr(0, 1);
    for (size_t i = s.size(); i > 3;) s.insert(i -= 3, sep);
    return s;
}

// Secondary label colour: the text colour at 60 % over the dialog background.
u32 secondaryText() {
    const u32 a = gdi::sysColor(COLOR_BTNTEXT), b = gdi::sysColor(COLOR_BTNFACE);
    u32 out = 0;
    for (int i = 0; i < 24; i += 8) out |= (((a >> i & 255) * 6 + (b >> i & 255) * 4) / 10) << i;
    return out;
}

s16 aboutBox(HWND16 owner, const std::string& caption, const std::string& name, const std::string& extra, const HostImage& icon) {
    constexpr int kWidth = 320, kMargin = 24, kTile = 72, kButtonW = 92, kButtonH = 28;
    const u32 freeKb = guest::call("KERNEL", "GETFREESPACE", api::Args().w(0)) / 1024;
    const u16 res = u16(guest::call("USER", "GETFREESYSTEMRESOURCES", api::Args().w(0)));
    const std::string memory = grouped(freeKb) + " KB memory free, " + std::to_string(res) + "% system resources free";
    struct Line { u16 id; std::string text; int size, weight, gap; bool dim; HGDIOBJ16 font = 0; };
    std::vector<Line> lines = {{kTitle, name, 17, 700, 2, false},
                               {kSystem, "Windows 3.1 program running in MacWin3 1.0", 11, 400, 10, true}};
    if (!extra.empty()) lines.push_back({kText, extra, 12, 400, 10, false});
    lines.push_back({kMemory, memory, 11, 400, 0, true});

    user::DlgBuilder b(caption, 0, 0, 100, 100, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | DS_MODALFRAME);
    b.font(8, "MS Sans Serif");
    for (const Line& l : lines) b.item("STATIC", "", l.id, 0, 0, 10, 10, SS_CENTER | SS_NOPREFIX | WS_GROUP);
    b.item("BUTTON", "OK", IDOK, 0, 0, 10, 10, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP);

    HostImage tile;
    const s16 result = user::dialogBoxNative(b.build(), owner, [&](HWND16 dlg, u16 msg, u16 wp, u32 lp, u32& r) {
        switch (msg) {
        case WM_INITDIALOG: {
            int y = kMargin + kTile + 4;
            for (Line& l : lines) {
                user::Wnd* c = user::childFromId(user::wnd(dlg), l.id);
                if (!c) continue;
                const HWND16 h = c->h;
                l.font = gdi::createFontIndirect(-l.size, l.weight, false, "MS Sans Serif");
                Rect rc{0, 0, kWidth - 2 * kMargin, 0};
                { user::CtlDC dc(dlg, l.font); gdi::drawText(dc, l.text, rc, DT_CALCRECT | DT_WORDBREAK | DT_CENTER | DT_NOPREFIX); }
                user::sendMsg(h, WM_SETFONT, l.font, 0);
                user::setWindowText(h, l.text);
                user::setWindowPos(h, 0, kMargin, y, kWidth - 2 * kMargin, rc.h(), SWP_NOZORDER | SWP_NOACTIVATE);
                y += rc.h() + l.gap;
            }
            y += 16;
            if (user::Wnd* ok = user::childFromId(user::wnd(dlg), IDOK))
                user::setWindowPos(ok->h, 0, (kWidth - kButtonW) / 2, y, kButtonW, kButtonH, SWP_NOZORDER | SWP_NOACTIVATE);
            y += kButtonH + 20;
            user::Wnd* w = user::wnd(dlg);
            if (!w) return true;
            Rect outer{0, 0, kWidth, y};
            user::adjustRect(outer, w->style, false, w->exStyle);
            // Centred over the program, a little above the middle.
            user::Wnd* o = user::wnd(owner);
            user::Wnd* top = o ? user::topLevel(o) : nullptr;
            const Rect area = platform().workArea(), over = top && top->visible() ? top->window : area;
            int x = over.left + (over.w() - outer.w()) / 2, t = over.top + (over.h() - outer.h()) * 2 / 5;
            x = std::max(area.left, std::min(x, area.right - outer.w()));
            t = std::max(area.top, std::min(t, area.bottom - outer.h()));
            user::setWindowPos(dlg, 0, x, t, outer.w(), outer.h(), SWP_NOZORDER | SWP_NOACTIVATE);
            tile = macAppTile(icon, kTile * platform().scale());
            return true;
        }
        case WM_PAINT: {
            user::PaintScope ps(dlg);
            gdi::drawImage(ps.dc, (kWidth - kTile) / 2, kMargin - 4, kTile, kTile, tile);
            return true;
        }
        case WM_CTLCOLOR: {
            user::Wnd* c = user::wnd(lo16(lp));
            if (hi16(lp) != CTLCOLOR_STATIC || !c) return false;
            const bool dim = std::any_of(lines.begin(), lines.end(), [&](const Line& l) { return l.id == c->id && l.dim; });
            gdi::setTextColor(wp, dim ? secondaryText() : gdi::sysColor(COLOR_BTNTEXT));
            gdi::setBkColor(wp, gdi::sysColor(COLOR_BTNFACE));
            r = gdi::sysColorBrush(COLOR_BTNFACE);
            return true;
        }
        case WM_COMMAND:
            if (wp == IDOK || wp == IDCANCEL) { user::endDialog(dlg, 1); return true; }
            return false;
        default: return false;
        }
    });
    for (const Line& l : lines) if (l.font) gdi::deleteObject(l.font);
    return result;
}

s16 ShellAbout(u16 hwnd, FarPtr app, FarPtr other, u16 hIcon) {
    if (hwnd && !user::wnd(hwnd)) hwnd = 0;
    std::string name = guest::str(app), caption;
    const std::string extra = guest::str(other);
    Task* t = sched::cur();
    if (name.empty() && t->module) name = t->module->name;
    // "Caption#Name" separates the window title from the name in the box.
    if (size_t hash = name.find('#'); hash != std::string::npos) { caption = name.substr(0, hash); name = name.substr(hash + 1); }
    if (name.empty()) name = caption;
    if (caption.empty()) caption = name;
    if (text::icmp(std::string_view(caption).substr(0, 6), "About ") != 0) caption = "About " + caption;
    HostImage icon;
    if (user::IconObj* o = user::iconObj(hIcon)) icon = o->img.img;
    if (!icon) icon = user::bestIconImage(t->module, nullptr);
    return aboutBox(hwnd, caption, name, extra, icon);
}

// Window and dialog procedures that SHELL exports for its own windows. Programs have no use for them, but
// they behave when somebody creates a dialog with them.
s16 AboutDlgProc(u16 dlg, u16 msg, u16 wp, u32) {
    if (msg == WM_INITDIALOG) return 1;
    if (msg != WM_COMMAND || (wp != IDOK && wp != IDCANCEL)) return 0;
    user::endDialog(dlg, 1);
    return 1;
}
u32 Wci(u16 h, u16 msg, u16 wp, u32 lp) { return user::defWindowProc(h, msg, wp, lp); }
u16 FindExeDlgProc(u16 dlg, u16 msg, u16 wp, u32) {
    if (msg == WM_INITDIALOG) return 1;
    if (msg != WM_COMMAND || (wp != IDOK && wp != IDCANCEL)) return 0;
    user::endDialog(dlg, wp == IDOK);
    return 1;
}
}  // namespace
}  // namespace shell

namespace ext {
void registerShell() {
    using namespace shell;
    api::ModuleDef& m = api::module("SHELL");
    registerRegApi(m);
    m.fn(8, "WEP", &Wep);
    m.fn(9, "DRAGACCEPTFILES", &DragAcceptFiles);
    m.fn(11, "DRAGQUERYFILE", &DragQueryFile);
    m.fn(12, "DRAGFINISH", &DragFinish);
    m.fn(13, "DRAGQUERYPOINT", &DragQueryPoint);
    m.fn(20, "SHELLEXECUTE", &ShellExecute);
    m.fn(21, "FINDEXECUTABLE", &FindExecutable);
    m.fn(22, "SHELLABOUT", &ShellAbout);
    m.fn(32, "WCI", &Wci);
    m.fn(33, "ABOUTDLGPROC", &AboutDlgProc);
    m.fn(34, "EXTRACTICON", &ExtractIcon);
    m.fn(36, "EXTRACTASSOCIATEDICON", &ExtractAssociatedIcon);
    m.fn(37, "DOENVIRONMENTSUBST", &DoEnvironmentSubst);
    m.fn(38, "FINDENVIRONMENTSTRING", &FindEnvironmentString);
    m.fn(39, "INTERNALEXTRACTICON", &InternalExtractIcon);
    m.fn(100, "HERETHARBETYGARS", &HereTharBeTygars);
    m.fn(101, "FINDEXEDLGPROC", &FindExeDlgProc);
    m.fn(102, "REGISTERSHELLHOOK", &RegisterShellHook);
    m.fn(103, "SHELLHOOKPROC", &ShellHookProc);
}
}  // namespace ext
