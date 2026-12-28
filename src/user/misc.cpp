// The odds and ends USER exports: WinHelp, installable drivers, global atoms, the network interface (there
// is none) and a few undocumented calls. Everything here is rarely used but must fail politely.
#include <algorithm>
#include <map>

#include "user/res_private.h"
#include "user/wnd_private.h"

namespace user {
namespace {

// ==== WinHelp =====================================================================================
// WINHELP.EXE is a program of its own. It is started once and then told what to show with a registered
// message whose lParam is a shared memory block.
Wnd* helpWindow() {
    Wnd* found = nullptr;
    forEachTopLevel([&](Wnd* w) { if (!found && w->cls && text::icmp(w->cls->name, "MS_WINHELP") == 0) found = w; });
    return found;
}

// Bytes of the structure or string dwData points to, depending on the command.
bool helpData(u16 cmd, FarPtr p, std::vector<u8>& out) {
    switch (cmd) {
    case HELP_KEY: case HELP_PARTIALKEY: case HELP_COMMAND: {
        std::string s = p ? mem::str(p) : std::string();
        out.assign(s.c_str(), s.c_str() + s.size() + 1);
        return true;
    }
    case HELP_MULTIKEY: case HELP_SETWINPOS: {        // both start with their size
        if (!mem::valid(p, 2)) return false;
        const u16 n = mem::rd16(p);
        if (!n || !mem::valid(p, n)) return false;
        const u8* d = mem::ptr(p, n);
        out.assign(d, d + n);
        return true;
    }
    default: return true;
    }
}

u16 aWinHelp(u16 hwnd, FarPtr file, u16 cmd, u32 data) {
    if (file && !mem::valid(file)) return 0;
    static const u16 msg = registerString("WM_WINHELP");
    Wnd* help = helpWindow();
    if (!help) {
        if (cmd == HELP_QUIT) return 1;
        std::optional<std::string> exe = vfs::searchPath("WINHELP.EXE");
        if (!exe) {
            WARN("user", "WinHelp: WINHELP.EXE not found");
            // Told that it failed, most programs would blame a lack of memory.
            messageBox(hwnd, "Help needs the program WINHELP.EXE, a part of Windows 3.1.\n\nCopy it into the folder WINDOWS of drive C:. "
                             "The button in Settings shows that folder in the Finder.", "Windows Help", MB_OK | MB_ICONASTERISK);
            return 1;
        }
        const u16 r = kernel::winExec(*exe, "-x", SW_SHOWNORMAL);
        if (r < 32) { WARN("user", "WinHelp: WINHELP.EXE did not start (%u)", r); return 0; }
        // It makes its window before it waits for messages for the first time.
        for (int i = 0; i < 200 && !(help = helpWindow()); i++) sched::wait(sched::Clock::now() + std::chrono::milliseconds(10));
        if (!help) return 0;
    }
    std::vector<u8> extra;
    if (!helpData(cmd, FarPtr(data), extra)) return 0;
    const std::string name = file ? mem::str(file, 260) : std::string();
    std::vector<u8> b(16, 0);
    auto put16 = [&](size_t o, u16 v) { b[o] = u8(v); b[o + 1] = u8(v >> 8); };
    if (!name.empty()) {
        put16(12, u16(b.size()));
        b.insert(b.end(), name.c_str(), name.c_str() + name.size() + 1);
    }
    if (!extra.empty()) {
        put16(14, u16(b.size()));
        b.insert(b.end(), extra.begin(), extra.end());
    } else {
        put16(4, lo16(data));
        put16(6, hi16(data));
    }
    put16(0, u16(b.size()));
    put16(2, cmd);
    const u16 h = newBlock(b.data(), u32(b.size()));
    if (!h) return 0;
    const HWND16 target = help->h;
    sendMsg(target, msg, hwnd, h);
    kernel::globalFree(h);
    return 1;
}

// ==== installable drivers =========================================================================
struct Driver {
    Module* module = nullptr;
    FarPtr proc;
    u32 id = 0;                                       // what DRV_OPEN returned
    std::string alias;
};
std::map<u16, Driver> g_drivers;                      // HDRVR -> driver, oldest first
u16 g_nextDriver = 0x3004;

u32 callDriver(const Driver& d, u16 h, u16 msg, u32 l1, u32 l2) {
    return api::callFar(d.proc, api::Args().d(d.id).w(h).w(msg).d(l1).d(l2), {.ax = d.module->dgroup});
}
bool firstInstance(u16 h, const Driver& d) {
    for (auto& [x, y] : g_drivers) if (y.module == d.module) return x == h;
    return true;
}

u16 aOpenDriver(FarPtr name, FarPtr section, u32 lp2) {
    if (!name || !mem::valid(name)) return 0;
    const std::string alias = mem::str(name, 127), sect = section && mem::valid(section) ? mem::str(section, 127) : "drivers";
    // "alias=FILE.DRV parameters" in SYSTEM.INI, or the file itself.
    std::string line = kernel::profileString(sect, alias, "", "SYSTEM.INI");
    if (line.empty()) line = alias;
    const size_t sp = line.find(' ');
    const std::string file = line.substr(0, sp), args = sp == std::string::npos ? "" : line.substr(line.find_first_not_of(' ', sp) == std::string::npos ? line.size() : line.find_first_not_of(' ', sp));
    HINST16 inst = 0;
    kernel::LoadError err{};
    Module* m = kernel::loadModule(file, &inst, &err);
    if (!m) return 0;
    Driver d;
    d.module = m;
    d.alias = alias;
    d.proc = kernel::procAddress(m, "DRIVERPROC");
    if (!d.proc) { kernel::freeModule(m); return 0; }
    u16 h = g_nextDriver;
    while (g_drivers.count(h)) h = u16(h + 4);
    g_nextDriver = h >= 0x3FF0 ? 0x3004 : u16(h + 4);
    g_drivers[h] = d;
    const bool first = firstInstance(h, d);
    auto fail = [&] { g_drivers.erase(h); kernel::freeModule(m); return u16(0); };
    if (first) {
        if (!callDriver(d, h, DRV_LOAD, 0, 0)) return fail();
        callDriver(d, h, DRV_ENABLE, 0, 0);
    }
    api::Scratch params(args);
    const u32 id = callDriver(d, h, DRV_OPEN, params.ptr().v, lp2);
    if (!id) {
        if (first) { callDriver(d, h, DRV_DISABLE, 0, 0); callDriver(d, h, DRV_FREE, 0, 0); }
        return fail();
    }
    if (auto it = g_drivers.find(h); it != g_drivers.end()) it->second.id = id;
    return h;
}
u32 aSendDriverMessage(u16 h, u16 msg, u32 l1, u32 l2) {
    auto it = g_drivers.find(h);
    if (it == g_drivers.end()) return 0;
    const Driver d = it->second;
    return callDriver(d, h, msg, l1, l2);
}
u32 aCloseDriver(u16 h, u32 l1, u32 l2) {
    auto it = g_drivers.find(h);
    if (it == g_drivers.end()) return 0;
    const Driver d = it->second;
    const u32 r = callDriver(d, h, DRV_CLOSE, l1, l2);
    if (!r) return 0;                                 // it wants to stay
    if (!g_drivers.erase(h)) return r;
    if (std::none_of(g_drivers.begin(), g_drivers.end(), [&](const auto& x) { return x.second.module == d.module; })) {
        callDriver(d, h, DRV_DISABLE, 0, 0);
        callDriver(d, h, DRV_FREE, 0, 0);
    }
    kernel::freeModule(d.module);
    return r;
}
u16 aGetDriverModuleHandle(u16 h) { auto it = g_drivers.find(h); return it == g_drivers.end() ? 0 : it->second.module->h; }
u32 aDefDriverProc(u32, u16, u16 msg, u32, u32) {
    switch (msg) {
    case DRV_LOAD: case DRV_ENABLE: case DRV_DISABLE: case DRV_FREE: return 1;
    case DRV_INSTALL: return DRV_OK;
    default: return 0;
    }
}
u16 aGetDriverInfo(u16 h, FarPtr p) {
    auto it = g_drivers.find(h);
    if (it == g_drivers.end() || !mem::valid(p, 134) || mem::rd16(p) != 134) return 0;
    mem::wr16(p + 2, h);
    mem::wr16(p + 4, it->second.module->h);
    mem::putStr(p + 6, it->second.alias, 128);
    return 1;
}
u16 aGetNextDriver(u16 h, u32 flags) {
    std::vector<u16> v;
    for (auto& [x, d] : g_drivers) if (!(flags & GND_FIRSTINSTANCEONLY) || firstInstance(x, d)) v.push_back(x);
    if (flags & GND_REVERSE) std::reverse(v.begin(), v.end());
    if (!h) return v.empty() ? 0 : v.front();
    auto it = std::find(v.begin(), v.end(), h);
    return it == v.end() || it + 1 == v.end() ? 0 : *(it + 1);
}

// ==== global atoms ================================================================================
std::string atomArg(FarPtr p) { return p.sel() ? (mem::valid(p) ? mem::str(p, 255) : std::string()) : "#" + std::to_string(p.off()); }
u16 aGlobalAddAtom(FarPtr s) { std::string n = atomArg(s); return n.empty() ? 0 : kernel::globalAddAtom(n); }
u16 aGlobalDeleteAtom(u16 a) { return kernel::globalDeleteAtom(a); }
u16 aGlobalFindAtom(FarPtr s) { std::string n = atomArg(s); return n.empty() ? 0 : kernel::globalFindAtom(n); }
u16 aGlobalGetAtomName(u16 a, FarPtr buf, s16 cap) {
    if (cap <= 0 || !buf) return 0;
    return u16(mem::putStr(buf, kernel::globalAtomName(a), size_t(cap)));
}

// ==== network =====================================================================================
// What a Windows without network driver answers. Drives of the Mac are not redirected ones.
template <class... A> u16 noNet(A...) { return WN_NOT_SUPPORTED; }
u16 aWNetGetCaps(u16) { return 0; }
u16 aWNetGetConnection(FarPtr, FarPtr, FarPtr) { return WN_NOT_CONNECTED; }
u16 aWNetCancelConnection(FarPtr, u16) { return WN_NOT_CONNECTED; }
u16 aWNetGetError(FarPtr p) { if (p) mem::wr16(p, 0); return WN_SUCCESS; }
u16 aWNetErrorText(u16, FarPtr buf, u16 cap) {
    return cap && buf ? u16(mem::putStr(buf, "The network is not available.", cap)) : 0;
}
u16 aWNetGetErrorText(u16 code, FarPtr buf, FarPtr size) {
    if (!buf || !size) return WN_BAD_POINTER;
    mem::wr16(size, aWNetErrorText(code, buf, mem::rd16(size)));
    return WN_SUCCESS;
}

// ==== leftovers ===================================================================================
u32 aGetDialogBaseUnits() { return make32(8, 16); }
u16 aGetLastActivePopup(u16 h) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    Wnd* p = wnd(w->lastPopup);
    return p && p->visible() ? p->h : h;
}
u32 aGetSystemDebugState() { return 0; }
u32 aUserSeeUserDo(u16, u16, u32) { return 0; }
u32 aWinOldAppHackomatic(u32) { return 0; }
u16 aOne() { return 1; }
void aNothing() {}
void aNothing4(u32) {}
u16 aWep(u16) { return 1; }
u16 aDcHook(u16, u16, u32, u32) { return 1; }
u16 aZero2(u16) { return 0; }
s16 aGetFilePortName(FarPtr) { return 0; }            // cancelled
}  // namespace

void miscTaskExit(Task&) {
    // Drivers stay open, as in Windows, but not those whose code is gone.
    const auto& mods = kernel::modules();
    std::erase_if(g_drivers, [&](const auto& d) { return std::find(mods.begin(), mods.end(), d.second.module) == mods.end(); });
}

void registerMiscApi(api::ModuleDef& m) {
    m.fn(8, "WEP", &aWep);
    m.fn(171, "WINHELP", &aWinHelp);
    m.fn(216, "USERSEEUSERDO", &aUserSeeUserDo);
    m.fn(231, "GETSYSTEMDEBUGSTATE", &aGetSystemDebugState);
    m.fn(243, "GETDIALOGBASEUNITS", &aGetDialogBaseUnits);
    m.fn(251, "SENDDRIVERMESSAGE", &aSendDriverMessage);
    m.fn(252, "OPENDRIVER", &aOpenDriver);
    m.fn(253, "CLOSEDRIVER", &aCloseDriver);
    m.fn(254, "GETDRIVERMODULEHANDLE", &aGetDriverModuleHandle);
    m.fn(255, "DEFDRIVERPROC", &aDefDriverProc);
    m.fn(256, "GETDRIVERINFO", &aGetDriverInfo);
    m.fn(257, "GETNEXTDRIVER", &aGetNextDriver);
    m.fn(268, "GLOBALADDATOM", &aGlobalAddAtom);
    m.fn(269, "GLOBALDELETEATOM", &aGlobalDeleteAtom);
    m.fn(270, "GLOBALFINDATOM", &aGlobalFindAtom);
    m.fn(271, "GLOBALGETATOMNAME", &aGlobalGetAtomName);
    m.fn(279, "OLDSETDESKPATTERN", &aOne);
    m.fn(285, "BEAR285", &aNothing4);
    m.fn(322, "WINOLDAPPHACKOMATIC", &aWinOldAppHackomatic);
    m.fn(343, "GETFILEPORTNAME", &aGetFilePortName);
    m.fn(362, "DCHOOK", &aDcHook);
    m.fn(400, "FINALUSERINIT", &aNothing);
    m.fn(480, "GETUSERLOCALOBJTYPE", &aZero2);
    m.fn(287, "GETLASTACTIVEPOPUP", &aGetLastActivePopup);
    m.raw(341, "_FFFE_FARFRAME", 0, [](Cpu&) {});

    if (FarPtr gp = api::lookup("KERNEL", 342)) m.address(484, "__GP", gp);   // both tables are empty

    using P = FarPtr;
    m.fn(499, "WNETERRORTEXT", &aWNetErrorText);
    m.fn(501, "WNETOPENJOB", &noNet<P, P, u16, P>);
    m.fn(502, "WNETCLOSEJOB", &noNet<u16, P, P>);
    m.fn(503, "WNETABORTJOB", &noNet<P, u16>);
    m.fn(504, "WNETHOLDJOB", &noNet<P, u16>);
    m.fn(505, "WNETRELEASEJOB", &noNet<P, u16>);
    m.fn(506, "WNETCANCELJOB", &noNet<P, u16>);
    m.fn(507, "WNETSETJOBCOPIES", &noNet<P, u16, u16>);
    m.fn(508, "WNETWATCHQUEUE", &noNet<u16, P, P, u16>);
    m.fn(509, "WNETUNWATCHQUEUE", &noNet<P>);
    m.fn(510, "WNETLOCKQUEUEDATA", &noNet<P, P, P>);
    m.fn(511, "WNETUNLOCKQUEUEDATA", &noNet<P>);
    m.fn(512, "WNETGETCONNECTION", &aWNetGetConnection);
    m.fn(513, "WNETGETCAPS", &aWNetGetCaps);
    m.fn(514, "WNETDEVICEMODE", &noNet<u16>);
    m.fn(515, "WNETBROWSEDIALOG", &noNet<u16, u16, P>);
    m.fn(516, "WNETGETUSER", &noNet<P, P>);
    m.fn(517, "WNETADDCONNECTION", &noNet<P, P, P>);
    m.fn(518, "WNETCANCELCONNECTION", &aWNetCancelConnection);
    m.fn(519, "WNETGETERROR", &aWNetGetError);
    m.fn(520, "WNETGETERRORTEXT", &aWNetGetErrorText);
    m.fn(521, "WNETENABLE", &noNet<>);
    m.fn(522, "WNETDISABLE", &noNet<>);
    m.fn(523, "WNETRESTORECONNECTION", &noNet<u16, P>);
    m.fn(524, "WNETWRITEJOB", &noNet<u16, P, P>);
    m.fn(525, "WNETCONNECTDIALOG", &noNet<u16, u16>);
    m.fn(526, "WNETDISCONNECTDIALOG", &noNet<u16, u16>);
    m.fn(527, "WNETCONNECTIONDIALOG", &noNet<u16, u16>);
    m.fn(528, "WNETVIEWQUEUEDIALOG", &noNet<u16, P>);
    m.fn(529, "WNETPROPERTYDIALOG", &noNet<u16, u16, u16, P, u16>);
    m.fn(530, "WNETGETDIRECTORYTYPE", &noNet<P, P>);
    m.fn(531, "WNETDIRECTORYNOTIFY", &noNet<u16, P, u16>);
    m.fn(532, "WNETGETPROPERTYTEXT", &noNet<u16, u16, P, P, u16, u16>);
}
}  // namespace user
