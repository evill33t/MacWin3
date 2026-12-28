// SHELL and COMMDLG tests that need no Windows program. Everything is called through the 16-bit entry points;
// hooks are guest-callable functions, so the parameter order and the hook protocol are covered. Windows live
// on the headless platform.
//
//   shell_commdlg_test [-v]                      all checks
//   shell_commdlg_test --show NAME OUT.png       opens one emulated dialog and takes a picture
#include "platform/mac/cocoa.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>

#include "common/log.h"
#include "ext/ext.h"
#include "ext/guestutil.h"
#include "ext/shell.h"
#include "ext/shell_reg.h"
#include "gdi/print.h"
#include "kernel/dosfs.h"
#include "platform/headless/headless_internal.h"
#include "platform/mac/theme.h"
#include "platform/mainwait.h"
#include "user/wnd_private.h"

using namespace win16;
using api::Args;
namespace fs = std::filesystem;
u16 shellMakeDrop(const std::vector<std::string>& hostPaths, Point clientPt);

static FarPtr operator+(const api::Scratch& s, int n) { return s.ptr() + n; }

static int g_checks = 0, g_failed = 0;
static std::string g_dir;                          // private directory with drive C: and documents
static void report(bool ok, const char* what, int line, const std::string& detail) {
    g_checks++;
    if (!ok) { g_failed++; printf("  FAILED line %d: %s%s\n", line, what, detail.c_str()); }
}
#define CHECK(c) report(bool(c), #c, __LINE__, "")
#define EQ(a, b) do { const long long x_ = (long long)(a), y_ = (long long)(b); report(x_ == y_, #a " == " #b, __LINE__, " (" + std::to_string(x_) + ", expected " + std::to_string(y_) + ")"); } while (0)
#define EQS(a, b) do { const std::string x_ = (a), y_ = (b); report(x_ == y_, #a, __LINE__, " = \"" + x_ + "\", expected \"" + y_ + "\""); } while (0)

static headless::HeadlessPlatform& hp() { return static_cast<headless::HeadlessPlatform&>(platform()); }
static u32 shellCall(const char* n, const Args& a) { return guest::call("SHELL", n, a); }
static u32 dlgCall(const char* n, const Args& a) { return guest::call("COMMDLG", n, a); }
static u32 lastError() { return dlgCall("COMMDLGEXTENDEDERROR", {}); }
static void answer(const std::string& a) { hp().answers.push_back(a); }
static void spit(const std::string& p, const std::string& s) { fs::create_directories(fs::path(p).parent_path()); std::ofstream(p, std::ios::binary) << s; }

// ---- hooks ---------------------------------------------------------------------------------------
struct Seen { HWND16 h; u16 msg, wp; u32 lp; };
using HookFn = std::function<u16(const Seen&)>;
static HookFn g_hook;
static std::vector<Seen> g_seen;
static FarPtr hookProc() {
    static FarPtr p = api::addHostEntry([](Cpu& c) {
        const Seen s{api::stackArg<u16>(c, 8), api::stackArg<u16>(c, 6), api::stackArg<u16>(c, 4), api::stackArg<u32>(c, 0)};
        if (g_seen.size() < 5000) g_seen.push_back(s);
        const u16 r = g_hook ? g_hook(s) : u16(0);
        c.ax(r);
        api::farReturn(c, 10);
    }, "test hook");
    return p;
}
static u16 regMsg(const char* n) { api::Scratch s{std::string_view(n)}; return u16(guest::call("USER", "REGISTERWINDOWMESSAGE", Args().p(s))); }
static HWND16 ctl(HWND16 dlg, u16 id) { user::Wnd* w = user::wnd(dlg); user::Wnd* c = w ? user::childFromId(w, id) : nullptr; return c ? c->h : 0; }
static void setText(HWND16 dlg, u16 id, std::string_view s) { user::setWindowText(ctl(dlg, id), s); }
static std::string itemText(HWND16 dlg, u16 id) { return user::windowText(ctl(dlg, id)); }
static void push(HWND16 dlg, u16 id) { user::postMsg(dlg, WM_COMMAND, id, make32(ctl(dlg, id), BN_CLICKED)); }
static void notify(HWND16 dlg, u16 id, u16 code) { user::sendMsg(dlg, WM_COMMAND, id, make32(ctl(dlg, id), code)); }
static std::function<void(const Seen&)> g_owner;
static u32 ownerProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (g_owner) g_owner({h, msg, wp, lp});
    return user::defWindowProc(h, msg, wp, lp);
}
static HWND16 g_main = 0;
static void drain(int ms = 30) {
    const auto end = sched::Clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        user::Msg m;
        while (user::peekMsg(m, 0, 0, 0, true)) user::dispatchMsg(m);
        if (sched::Clock::now() >= end) return;
        sched::wait(std::min(end, sched::Clock::now() + std::chrono::milliseconds(5)));
    }
}

// ---- SHELL ---------------------------------------------------------------------------------------
static void testRegistry() {
    printf("registry\n");
    api::Scratch key(4), buf(300), len(4);
    api::Scratch txt(".txt"), foo("Foo.Doc"), sub("shell\\open\\command"), val("foo.exe %1"), deep("Foo.Doc\\shell\\open\\command"), title("Foo document");
    EQ(shellCall("REGOPENKEY", Args().d(1).p(txt).p(key)), 0);
    const u32 h = mem::rd32(key);
    CHECK(h != 0);
    mem::wr32(len, 300);
    EQ(shellCall("REGQUERYVALUE", Args().d(h).d(0).p(buf).p(len)), 0);
    EQS(mem::str(buf), "PlainText");
    EQ(mem::rd32(len), 10);
    EQ(shellCall("REGCLOSEKEY", Args().d(h)), 0);
    // create, set through a subkey path, read back in another case
    EQ(shellCall("REGCREATEKEY", Args().d(1).p(foo).p(key)), 0);
    const u32 f = mem::rd32(key);
    EQ(shellCall("REGSETVALUE", Args().d(f).d(0).d(1).p(title).d(12)), 0);
    EQ(shellCall("REGSETVALUE", Args().d(f).p(sub).d(1).p(val).d(10)), 0);
    api::Scratch upper("FOO.DOC\\SHELL\\OPEN\\COMMAND");
    mem::wr32(len, 300);
    EQ(shellCall("REGQUERYVALUE", Args().d(1).p(upper).p(buf).p(len)), 0);
    EQS(mem::str(buf), "foo.exe %1");
    // enumeration
    EQ(shellCall("REGENUMKEY", Args().d(f).d(0).p(buf).d(300)), 0);
    EQS(mem::str(buf), "shell");
    CHECK(shellCall("REGENUMKEY", Args().d(f).d(1).p(buf).d(300)) != 0);
    int n = 0;
    while (n < 500 && !shellCall("REGENUMKEY", Args().d(1).d(u32(n)).p(buf).d(300))) n++;
    CHECK(n > 10 && n < 500);
    CHECK(shell::regValue("foo.doc") == std::optional<std::string>("Foo document"));
    // on disk and still there when read again
    std::ifstream in(g_dir + "/c/WINDOWS/REG.DAT", std::ios::binary);
    std::string all((std::istreambuf_iterator<char>(in)), {});
    CHECK(all.find("Foo.Doc\\shell\\open\\command") != std::string::npos);
    api::Scratch missing("no such key");
    CHECK(shellCall("REGOPENKEY", Args().d(1).p(missing).p(key)) != 0);
    EQ(shellCall("REGCLOSEKEY", Args().d(0x12345)), 0);                       // checked with the original DLL, like all that follows
    api::Scratch trail("trail\\"), blank("a b"), newest("newest");
    EQ(shellCall("REGCREATEKEY", Args().d(1).p(trail).p(key)), 2);
    EQ(shellCall("REGCREATEKEY", Args().d(1).p(blank).p(key)), 2);
    EQ(shellCall("REGCREATEKEY", Args().d(1).p(newest).p(key)), 0);
    EQ(shellCall("REGENUMKEY", Args().d(1).d(0).p(buf).d(4)), 0);              // newest first, cut to fit
    EQS(mem::str(buf), "new");
    EQ(shellCall("REGDELETEKEY", Args().d(1).p(newest)), 0);
    mem::wr32(len, 5);
    EQ(shellCall("REGQUERYVALUE", Args().d(1).p(foo).p(buf).p(len)), 0);
    EQS(mem::str(buf), "Foo ");
    EQ(mem::rd32(len), 5);
    EQ(shellCall("REGDELETEKEY", Args().d(1).p(foo)), 0);
    CHECK(!shell::regValue("Foo.Doc\\shell"));
    CHECK(shellCall("REGDELETEKEY", Args().d(1).p(foo)) != 0);
    CHECK(shellCall("REGOPENKEY", Args().d(1).p(txt).d(0)) != 0);           // NULL result pointer
}

static std::string findExe(const char* file, u16* code = nullptr) {
    api::Scratch f{std::string_view(file)}, out(200);
    const u16 r = u16(shellCall("FINDEXECUTABLE", Args().p(f).d(0).p(out)));
    if (code) *code = r;
    return mem::str(out);
}
static u16 execute(const char* op, const std::string& file, const char* params = nullptr, const char* dir = nullptr) {
    api::Scratch o{std::string_view(op ? op : "")}, f{std::string_view(file)}, p{std::string_view(params ? params : "")}, d{std::string_view(dir ? dir : "")};
    Args a;
    a.w(g_main).p(op ? o.ptr() : FarPtr()).p(f).p(params ? p.ptr() : FarPtr()).p(dir ? d.ptr() : FarPtr()).w(1);
    return u16(shellCall("SHELLEXECUTE", a));
}
static size_t logged(const std::string& s) { size_t n = 0; for (const std::string& l : hp().log) n += l.find(s) != std::string::npos; return n; }
static void testExecute() {
    printf("programs and documents\n");
    spit(g_dir + "/c/WINDOWS/FOOEDIT.EXE", "MZ");
    spit(g_dir + "/e/docs/a.foo", "x");
    spit(g_dir + "/e/docs/A long name.txt", "x");
    spit(g_dir + "/e/docs/b.zzz", "x");
    spit(g_dir + "/e/docs/evil.command", "x");
    const std::string docs = vfs::toDos(g_dir + "/e/docs");
    kernel::writeProfileString("extensions", "foo", "fooedit.exe ^.foo");
    u16 code = 0;
    EQS(findExe((docs + "\\a.foo").c_str(), &code), "C:\\WINDOWS\\FOOEDIT.EXE");
    CHECK(code > 32);
    findExe((docs + "\\b.zzz").c_str(), &code);
    EQ(code, SE_ERR_NOASSOC);
    findExe("nothere.exe", &code);
    EQ(code, 2);
    EQS(findExe("fooedit.exe", &code), "C:\\WINDOWS\\FOOEDIT.EXE");
    // Notepad is not installed here, so the Mac opens the text
    const size_t before = logged("OPEN ");
    CHECK(execute("open", vfs::toDos(g_dir + "/e/docs/A long name.txt")) > 32);
    EQ(logged("e/docs/A long name.txt"), 1);
    CHECK(execute(nullptr, docs + "\\b.zzz") > 32);
    CHECK(execute(nullptr, "http://localhost/x") > 32);
    CHECK(execute(nullptr, docs) > 32);
    EQ(logged("OPEN "), before + 4);
    CHECK(execute(nullptr, vfs::toDos(g_dir + "/e/docs/evil.command")) <= 32);
    EQ(execute(nullptr, "nothere.exe"), 2);
    EQ(execute(nullptr, "c:\\nothere.txt"), 2);
    EQ(execute(nullptr, "c:\\nodir\\nothere.txt"), 3);
    EQ(execute("print", docs + "\\b.zzz"), SE_ERR_NOASSOC);
    CHECK(execute(nullptr, "fooedit.exe") <= 32);                            // not a real program
    spit(g_dir + "/e/docs/merge.reg", "REGEDIT\r\nHKEY_CLASSES_ROOT\\.bar = BarFile\r\nHKEY_CLASSES_ROOT\\BarFile\\shell\\open\\command = bar.exe %1\r\n");
    CHECK(execute(nullptr, docs + "\\merge.reg") > 32);
    CHECK(shell::regValue("BarFile\\shell\\open\\command") == std::optional<std::string>("bar.exe %1"));
}

static void testDrop() {
    printf("drag and drop\n");
    CHECK(user::wnd(g_main));
    shellCall("DRAGACCEPTFILES", Args().w(g_main).w(1));
    CHECK(user::wnd(g_main)->exStyle & WS_EX_ACCEPTFILES);
    shellCall("DRAGACCEPTFILES", Args().w(g_main).w(0));
    CHECK(!(user::wnd(g_main)->exStyle & WS_EX_ACCEPTFILES));
    const u16 h = shellMakeDrop({g_dir + "/e/docs/a.foo", g_dir + "/e/docs/A long name.txt"}, {12, 34});
    CHECK(h != 0);
    api::Scratch buf(200), pt(4);
    EQ(shellCall("DRAGQUERYFILE", Args().w(h).w(0xFFFF).d(0).w(0)) & 0xFFFF, 2);
    const u16 n = u16(shellCall("DRAGQUERYFILE", Args().w(h).w(1).d(0).w(0)));
    EQ(shellCall("DRAGQUERYFILE", Args().w(h).w(1).p(buf).w(200)) & 0xFFFF, n);
    EQS(mem::str(buf), vfs::toDos(g_dir + "/e/docs/A long name.txt"));
    EQ(mem::str(buf).size(), n);
    EQ(shellCall("DRAGQUERYFILE", Args().w(h).w(0).p(buf).w(4)) & 0xFFFF, 3);
    EQ(shellCall("DRAGQUERYFILE", Args().w(h).w(2).p(buf).w(200)) & 0xFFFF, 0);
    EQ(shellCall("DRAGQUERYPOINT", Args().w(h).p(pt)) & 0xFFFF, 1);
    EQ(mem::rd16(pt), 12);
    EQ(mem::rd16(pt + 2), 34);
    shellCall("DRAGFINISH", Args().w(h));
    EQ(kernel::globalSize(h), 0);
    EQ(shellCall("DRAGQUERYFILE", Args().w(0).w(0xFFFF).d(0).w(0)) & 0xFFFF, 0);
}

static void testIcons(const std::string& apps) {
    printf("icons\n");
    api::Scratch dll("shell.dll"), idx(2), path(200);
    if (fs::exists(apps + "/NOTEPAD/NOTEPAD.EXE")) {
        api::Scratch exe{std::string_view(vfs::toDos(apps + "/NOTEPAD/NOTEPAD.EXE"))}, more{std::string_view(vfs::toDos(apps + "/PROGMAN/PROGMAN.EXE"))};
        EQ(shellCall("EXTRACTICON", Args().w(0).p(exe).w(0xFFFF)) & 0xFFFF, 1);
        const u16 h = u16(shellCall("EXTRACTICON", Args().w(0).p(exe).w(0)));
        CHECK(h > 1 && user::iconObj(h));
        if (user::IconObj* o = user::iconObj(h)) { EQ(o->img.w, 32); EQ(o->img.h, 32); }
        EQ(shellCall("EXTRACTICON", Args().w(0).p(exe).w(7)) & 0xFFFF, 0);
        const u16 count = u16(shellCall("EXTRACTICON", Args().w(0).p(more).w(0xFFFF)));
        CHECK(count > 20);
        const u16 block = u16(shellCall("INTERNALEXTRACTICON", Args().w(0).p(more).w(0).w(4)));
        CHECK(block != 0);
        const FarPtr p = kernel::globalLock(block);
        for (int i = 0; i < 4; i++) CHECK(user::iconObj(mem::rd16(p + i * 2)));
        kernel::globalFree(block);
        // Far more icons than the file has.
        const u16 many = u16(shellCall("INTERNALEXTRACTICON", Args().w(0).p(exe).w(0).w(60000)));
        CHECK(kernel::globalSize(many) >= 120000);
        const FarPtr q = kernel::globalLock(many);
        CHECK(user::iconObj(mem::rd16(q)));
        EQ(mem::rd16(q + 2), 0);
        kernel::globalFree(many);
    } else printf("  (no local apps: icon files skipped)\n");
    api::Scratch text{std::string_view(vfs::toDos(g_dir + "/e/docs/b.zzz"))};
    EQ(shellCall("EXTRACTICON", Args().w(0).p(text).w(0)) & 0xFFFF, 1);        // not an icon file
    mem::putStr(path, vfs::toDos(g_dir + "/e/docs/b.zzz"), 200);
    mem::wr16(idx, 0);
    api::Scratch gone("c:\\gone.exe");
    EQ(shellCall("EXTRACTICON", Args().w(0).p(gone).w(0)) & 0xFFFF, 0);
    {   // the file is looked for once, not for every icon
        api::Scratch nowhere("nosuch");
        const auto t0 = std::chrono::steady_clock::now();
        const u16 none = u16(shellCall("INTERNALEXTRACTICON", Args().w(0).p(nowhere).w(0).w(65000)));
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));
        CHECK(kernel::globalSize(none) >= 130000);
        kernel::globalFree(none);
    }
    const u16 a = u16(shellCall("EXTRACTASSOCIATEDICON", Args().w(0).p(path).p(idx)));
    CHECK(user::iconObj(a));                                                   // the Finder's document icon
}

static void testEnvironment() {
    printf("environment\n");
    api::Scratch s(100), name("temp");
    const u32 v = shellCall("FINDENVIRONMENTSTRING", Args().p(name));
    CHECK(v != 0);
    if (v) EQS(mem::str(FarPtr(v)), "C:\\WINDOWS\\TEMP");
    mem::putStr(s, "x %TEMP%\\a %NOPE% 5%", 100);
    u32 r = shellCall("DOENVIRONMENTSUBST", Args().p(s).w(100));
    EQS(mem::str(s), "x C:\\WINDOWS\\TEMP\\a %NOPE% 5%");
    CHECK(hi16(r) != 0);
    EQ(lo16(r), mem::str(s).size());
    mem::putStr(s, "%TEMP%%TEMP%", 100);
    r = shellCall("DOENVIRONMENTSUBST", Args().p(s).w(20));
    EQ(r, 12);
    EQS(mem::str(s), "%TEMP%%TEMP%");
    mem::putStr(s, "50%%", 100);
    EQ(shellCall("DOENVIRONMENTSUBST", Args().p(s).w(100)), make32(3, 1));
    EQS(mem::str(s), "50%");
}

// ---- GetFileTitle --------------------------------------------------------------------------------
static void testFileTitle() {
    printf("file titles\n");
    api::Scratch out(40);
    auto title = [&](const char* s, u16 cap) { api::Scratch f{std::string_view(s)}; return s16(dlgCall("GETFILETITLE", Args().p(f).p(out).w(cap))); };
    EQ(title("C:\\DIR\\NAME.TXT", 40), 0);
    EQS(mem::str(out), "NAME.TXT");
    EQ(title("C:\\DIR\\NAME.TXT", 5), 9);
    CHECK(title("C:\\DIR\\*.TXT", 40) < 0);
    CHECK(title("C:\\DIR\\", 40) < 0);
    CHECK(title("", 40) < 0);
}

// ---- file dialogs --------------------------------------------------------------------------------
struct Ofn {
    api::Scratch s{72}, file{600}, title{40}, custom{80}, filter{200}, init{200}, defExt{8}, caption{40};
    explicit Ofn(u32 flags, const char* def = nullptr) {
        mem::wr32(s, 72);
        mem::wr16(s + 4, g_main);
        static constexpr char kFilter[] = "Text (*.TXT)\0*.TXT\0Foo or Bar\0*.FOO;*.BAR\0All\0*.*\0";
        std::memcpy(mem::ptr(filter, sizeof kFilter), kFilter, sizeof kFilter);
        mem::wrFar(s + 8, filter);
        mem::wr32(s + 20, 1);
        mem::wrFar(s + 24, file);
        mem::wr32(s + 28, 600);
        mem::wrFar(s + 32, title);
        mem::wr32(s + 36, 40);
        mem::putStr(init, vfs::toDos(g_dir + "/e/docs"), 200);
        mem::wrFar(s + 40, init);
        mem::wr32(s + 48, flags);
        if (def) { mem::putStr(defExt, def, 8); mem::wrFar(s + 56, defExt); }
    }
    void hook(HookFn f) { g_hook = std::move(f); g_seen.clear(); mem::wr32(s + 48, flags() | OFN_ENABLEHOOK); mem::wrFar(s + 64, hookProc()); }
    void name(std::string_view n) { mem::putStr(file, n, 600); }
    u32 flags() const { return mem::rd32(s + 48); }
    std::string path() const { return mem::str(file); }
    u16 open() { return u16(dlgCall("GETOPENFILENAME", Args().p(s))); }
    u16 save() { return u16(dlgCall("GETSAVEFILENAME", Args().p(s))); }
};
static std::string docs(const std::string& leaf = {}) { return vfs::toDos(g_dir + "/e/docs") + (leaf.empty() ? "" : "\\" + leaf); }

static void testFileErrors() {
    printf("file dialog errors\n");
    { Ofn o(0); mem::wr32(o.s, 70); EQ(o.open(), 0); EQ(lastError(), CDERR_STRUCTSIZE); }
    { Ofn o(OFN_ENABLEHOOK); EQ(o.open(), 0); EQ(lastError(), CDERR_NOHOOK); }
    { Ofn o(OFN_ENABLETEMPLATE); EQ(o.open(), 0); EQ(lastError(), CDERR_NOTEMPLATE); }
    { Ofn o(OFN_ENABLETEMPLATE); mem::wrFar(o.s + 68, o.caption); EQ(o.open(), 0); EQ(lastError(), CDERR_NOHINSTANCE); }
    { Ofn o(OFN_ENABLETEMPLATE); mem::putStr(o.caption, "NOSUCH", 40); mem::wrFar(o.s + 68, o.caption); mem::wr16(o.s + 6, sched::cur()->hInst); EQ(o.open(), 0); EQ(lastError(), CDERR_FINDRESFAILURE); }
    { Ofn o(0); mem::wr16(o.s + 4, 0x7FF0); EQ(o.open(), 0); EQ(lastError(), CDERR_DIALOGFAILURE); }
    { Ofn o(0); mem::wrFar(o.s + 24, FarPtr(0x7777, 0)); EQ(o.open(), 0); EQ(lastError(), CDERR_INITIALIZATION); }
    { Ofn o(0); mem::wrFar(o.s + 24, FarPtr()); answer("a.foo"); EQ(o.open(), 1); EQS(mem::str(o.title), "A.FOO"); sched::cur()->curDrive = 2; }
    { Ofn o(0); o.name("a<b"); EQ(o.open(), 0); EQ(lastError(), FNERR_INVALIDFILENAME); }
    EQ(dlgCall("GETOPENFILENAME", Args().d(0)) & 0xFFFF, 0);
}
static void testNativeFile() {
    printf("Mac file panels\n");
    vfs::fullPath(".");
    sched::cur()->curDrive = 2;
    sched::cur()->curDir[2] = "WINDOWS";
    { Ofn o(OFN_NOCHANGEDIR); answer("cancel"); EQ(o.open(), 0); EQ(lastError(), 0); }
    {
        Ofn o(OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST);
        answer("A long name.txt");
        EQ(o.open(), 1);
        EQS(o.path(), vfs::toDos(g_dir + "/e/docs/A long name.txt"));
        EQ(mem::rd16(o.s + 52), docs().size() + 1);
        EQS(mem::str(o.file + mem::rd16(o.s + 54)), "TXT");
        EQS(mem::str(o.title), o.path().substr(docs().size() + 1));
        EQ(sched::cur()->curDrive, 2);
        EQS(sched::cur()->curDir[2], "WINDOWS");
        CHECK(!(o.flags() & OFN_READONLY));
    }
    {   // default extension and directory change
        Ofn o(OFN_OVERWRITEPROMPT, "txt");
        answer("New thing");
        EQ(o.save(), 1);
        EQS(*vfs::toHost(o.path()), g_dir + "/e/docs/New thing.txt");
        EQS(vfs::fullPath("."), docs());
        sched::cur()->curDrive = 2;
    }
    {   // extension appended after the panel: the program's side asks about replacing
        Ofn o(OFN_OVERWRITEPROMPT, "foo");
        answer("a"); answer("no"); answer("other.xyz");
        EQ(o.save(), 1);
        EQS(o.path(), docs("OTHER.XYZ"));
        CHECK(o.flags() & OFN_EXTENSIONDIFFERENT);
        sched::cur()->curDrive = 2;
    }
    {   // buffer too small
        Ofn o(0);
        mem::wr32(o.s + 28, 5);
        answer("a.foo");
        EQ(o.open(), 0);
        EQ(lastError(), FNERR_BUFFERTOOSMALL);
        EQ(mem::rd16(o.file), docs("A.FOO").size() + 1);
    }
}

static void testHookedFile() {
    printf("hooked file dialogs\n");
    const u16 msgOk = regMsg("commdlg_FileNameOK"), msgSel = regMsg("commdlg_LBSelChangedNotify"), msgShare = regMsg("commdlg_ShareViolation"), msgHelp = regMsg("commdlg_help");
    int step = 0;
    {
        Ofn o(OFN_NOCHANGEDIR | OFN_SHOWHELP, "foo");
        mem::wr32(o.s + 60, 0xCAFE1234);
        mem::wr32(o.s + 20, 2);
        HWND16 dlg = 0;
        bool helped = false;
        g_owner = [&](const Seen& s) { if (s.msg == msgHelp) { helped = s.wp == dlg && s.lp == o.s.ptr().v; } };
        o.hook([&](const Seen& s) -> u16 {
            if (s.msg == WM_INITDIALOG) {
                dlg = s.h;
                EQ(s.lp, o.s.ptr().v);
                EQ(mem::rd32(FarPtr(s.lp) + 60), 0xCAFE1234);
                EQS(itemText(s.h, edt1), "*.foo;*.bar");
                EQ(user::sendMsg(ctl(s.h, lst1), LB_GETCOUNT, 0, 0), 1);
                EQ(user::sendMsg(ctl(s.h, cmb1), CB_GETCOUNT, 0, 0), 3);
                EQ(user::sendMsg(ctl(s.h, cmb1), CB_GETCURSEL, 0, 0), 1);
                EQS(vfs::fullPath("."), docs());                               // the dialog's directory is current
                user::sendMsg(ctl(s.h, lst1), LB_SETCURSEL, 0, 0);
                notify(s.h, lst1, LBN_SELCHANGE);
                EQS(itemText(s.h, edt1), "a.foo");
                push(s.h, pshHelp);
                push(s.h, IDOK);
                return 1;
            }
            if (s.msg == msgOk) {
                EQS(o.path(), docs("A.FOO"));
                if (++step == 1) { setText(s.h, edt1, "a"); push(s.h, IDOK); return 1; }   // not yet
            }
            return 0;
        });
        EQ(o.open(), 1);
        EQ(step, 2);
        EQS(o.path(), docs("A.FOO"));
        CHECK(helped);
        CHECK(std::any_of(g_seen.begin(), g_seen.end(), [&](const Seen& s) { return s.msg == msgSel && s.wp == lst1 && s.lp == make32(0, CD_LBSELCHANGE); }));
        CHECK(g_seen.size() > 2); EQ(g_seen[0].msg, WM_SETFONT); CHECK(g_seen[1].msg == WM_INITDIALOG || g_seen[1].msg == WM_MEASUREITEM);
        EQ(mem::rd32(o.s + 20), 2);
        EQS(sched::cur()->curDir[2], "WINDOWS");
        EQ(sched::cur()->curDrive, 2);
        g_owner = nullptr;
    }
    {   // the hook ends the dialog itself
        Ofn o(0);
        o.hook([&](const Seen& s) -> u16 { if (s.msg == WM_INITDIALOG) { user::postMsg(s.h, WM_COMMAND, IDABORT, 1); } return 0; });
        EQ(o.open(), 1);
        o.hook([&](const Seen& s) -> u16 { if (s.msg == WM_INITDIALOG) { user::postMsg(s.h, WM_COMMAND, IDABORT, 0); } return 0; });
        EQ(o.open(), 0);
        EQ(lastError(), 0);
    }
    {   // patterns, directories, missing files, prompts
        fs::create_directories(g_dir + "/e/docs/sub/deeper");
        spit(g_dir + "/e/docs/sub/x.txt", "x");
        Ofn o(OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR);
        static constexpr char kCustom[] = "Mine\0*.zzz\0";
        std::memcpy(mem::ptr(o.custom, sizeof kCustom), kCustom, sizeof kCustom);
        mem::wrFar(o.s + 12, o.custom);
        mem::wr32(o.s + 16, 80);
        mem::wr32(o.s + 20, 0);
        o.hook([&](const Seen& s) -> u16 {
            if (s.msg != WM_INITDIALOG) return 0;
            EQS(itemText(s.h, edt1), "*.zzz");
            EQ(user::sendMsg(ctl(s.h, cmb1), CB_GETCOUNT, 0, 0), 4);
            setText(s.h, edt1, "sub");
            notify(s.h, IDOK, BN_CLICKED);
            EQS(vfs::fullPath("."), docs("SUB"));
            EQS(itemText(s.h, edt1), "*.zzz");
            EQ(user::sendMsg(ctl(s.h, lst1), LB_GETCOUNT, 0, 0), 0);
            setText(s.h, edt1, "*.t*");
            notify(s.h, IDOK, BN_CLICKED);
            EQ(user::sendMsg(ctl(s.h, lst1), LB_GETCOUNT, 0, 0), 1);
            answer("ok");
            const size_t boxes = logged("cannot be found");
            setText(s.h, edt1, "gone.txt");
            notify(s.h, IDOK, BN_CLICKED);
            EQ(logged("cannot be found"), boxes + 1);
            // the folder list: root, ..., docs, sub, then deeper
            const u16 n = u16(user::sendMsg(ctl(s.h, lst2), LB_GETCOUNT, 0, 0));
            user::sendMsg(ctl(s.h, lst2), LB_SETCURSEL, u16(n - 1), 0);
            notify(s.h, lst2, LBN_DBLCLK);
            EQS(vfs::fullPath("."), docs("SUB\\DEEPER"));
            setText(s.h, edt1, "..\\x.txt");
            push(s.h, IDOK);
            return 0;
        });
        EQ(o.open(), 1);
        EQS(o.path(), docs("SUB\\X.TXT"));
        EQ(mem::rd32(o.s + 20), 0);
        EQS(mem::str(o.custom + 5), "*.T*");
    }
    {   // several files
        spit(g_dir + "/e/docs/one.bar", "1");
        Ofn o(OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR);
        mem::wr32(o.s + 20, 2);
        o.hook([&](const Seen& s) -> u16 {
            if (s.msg != WM_INITDIALOG) return 0;
            EQ(user::sendMsg(ctl(s.h, lst1), LB_GETCOUNT, 0, 0), 2);
            user::sendMsg(ctl(s.h, lst1), LB_SETSEL, 1, make32(0xFFFF, 0xFFFF));
            notify(s.h, lst1, LBN_SELCHANGE);
            EQS(itemText(s.h, edt1), "a.foo one.bar");
            push(s.h, IDOK);
            return 0;
        });
        EQ(o.open(), 1);
        EQS(o.path(), docs() + " a.foo one.bar");
        EQ(mem::rd16(o.s + 52), docs().size() + 1);
    }
    {   // a file another program keeps to itself
        const int fh = dos::openEx(docs("ONE.BAR"), 0x12);
        CHECK(fh >= 0);
        int asked = 0;
        Ofn o(OFN_NOCHANGEDIR);
        o.hook([&](const Seen& s) -> u16 {
            if (s.msg == WM_INITDIALOG) { setText(s.h, edt1, "one.bar"); push(s.h, IDOK); }
            if (s.msg == msgShare) {
                EQS(mem::str(FarPtr(s.lp)), docs("ONE.BAR"));
                if (++asked == 1) { push(s.h, IDOK); return u16(OFN_SHARENOWARN); }
                return u16(OFN_SHAREFALLTHROUGH);
            }
            return 0;
        });
        const u16 r = o.open();
        if (asked) { EQ(r, 1); EQ(asked, 2); } else printf("  (no share violation within one task)\n");
        vfs::close(fh);
    }
    {   // the program's own template, given as a memory handle, with controls missing and one added
        user::DlgBuilder b("Mine", 0, 0, 150, 80, WS_POPUP | WS_CAPTION | WS_VISIBLE | DS_MODALFRAME);
        b.font(8, "MS Sans Serif").item("EDIT", "", edt1, 5, 5, 60, 12, WS_BORDER | WS_TABSTOP).item("BUTTON", "OK", IDOK, 80, 5, 40, 14, BS_DEFPUSHBUTTON | WS_TABSTOP)
            .item("BUTTON", "Extra", 999, 80, 25, 40, 14, BS_AUTOCHECKBOX | WS_TABSTOP);
        const auto t = b.build();
        const u16 h = kernel::globalAlloc(GMEM_MOVEABLE, u32(t.size()));
        std::memcpy(mem::ptr(kernel::globalLock(h), u32(t.size())), t.data(), t.size());
        kernel::globalUnlock(h);
        Ofn o(OFN_ENABLETEMPLATEHANDLE | OFN_NOCHANGEDIR, "txt");
        mem::wr16(o.s + 6, h);
        o.name("keep.me");
        o.hook([&](const Seen& s) -> u16 {
            if (s.msg == WM_INITDIALOG) { CHECK(ctl(s.h, 999)); CHECK(!ctl(s.h, lst1)); EQS(itemText(s.h, edt1), "keep.me"); setText(s.h, edt1, "fresh"); push(s.h, IDOK); }
            return 0;
        });
        EQ(o.save(), 1);
        EQS(o.path(), docs("FRESH.TXT"));
        kernel::globalFree(h);
    }
    g_hook = nullptr;
}

// ---- colour --------------------------------------------------------------------------------------
static void testColor() {
    printf("colours\n");
    api::Scratch s(32), custom(64);
    mem::wr32(s, 32);
    mem::wr16(s + 4, g_main);
    mem::wrFar(s + 12, custom);
    for (int i = 0; i < 16; i++) mem::wr32(custom + i * 4, 0xFFFFFF);
    mem::wr32(s + 8, 0x0000FF);
    mem::wr32(s + 16, CC_RGBINIT);
    answer("#123456");
    EQ(dlgCall("CHOOSECOLOR", Args().p(s)) & 0xFFFF, 1);
    EQ(mem::rd32(s + 8), 0x563412);
    EQ(mem::rd32(custom), 0x563412);
    CHECK(logged("COLORDLG #FF0000") == 1);
    answer("cancel");
    EQ(dlgCall("CHOOSECOLOR", Args().p(s)) & 0xFFFF, 0);
    // hooked
    const u16 msgOk = regMsg("commdlg_ColorOK"), msgSet = regMsg("commdlg_SetRGBColor");
    int oks = 0;
    mem::wr32(s + 16, CC_RGBINIT | CC_ENABLEHOOK | CC_FULLOPEN);
    mem::wrFar(s + 24, hookProc());
    mem::wr32(s + 8, 0x0000FF);
    g_hook = [&](const Seen& m) -> u16 {
        if (m.msg == WM_INITDIALOG) {
            EQS(itemText(m.h, 706), "255");
            EQS(itemText(m.h, 703), "0");
            EQS(itemText(m.h, 704), "240");
            EQS(itemText(m.h, 705), "120");
            setText(m.h, 707, "128");                                          // green -> orange
            EQS(itemText(m.h, 703), "20");
            user::sendMsg(m.h, msgSet, 0, 0x00FF00);
            EQS(itemText(m.h, 706), "0");
            EQS(itemText(m.h, 707), "255");
            notify(m.h, 712, BN_CLICKED);                                      // Add to Custom Colors
            push(m.h, IDOK);
        }
        if (m.msg == msgOk && ++oks == 1) { EQ(mem::rd32(FarPtr(m.lp) + 8), 0x00FF00); user::sendMsg(m.h, msgSet, 0, 0x0A0B0C); push(m.h, IDOK); return 1; }
        return 0;
    };
    EQ(dlgCall("CHOOSECOLOR", Args().p(s)) & 0xFFFF, 1);
    EQ(oks, 2);
    EQ(mem::rd32(s + 8), 0x0A0B0C);
    EQ(mem::rd32(custom), 0x00FF00);
    g_hook = nullptr;
}

// ---- fonts ---------------------------------------------------------------------------------------
static void testFont() {
    printf("fonts\n");
    api::Scratch s(46), lf(50), style(32);
    auto fresh = [&](u32 flags) {
        mem::wr32(s, 46);
        mem::wr16(s + 4, g_main);
        mem::wrFar(s + 8, lf);
        mem::wr32(s + 14, flags);
        mem::wrFar(s + 26, hookProc());
        mem::wrFar(s + 36, style);
    };
    fresh(0);
    EQ(dlgCall("CHOOSEFONT", Args().p(s)) & 0xFFFF, 0);
    EQ(lastError(), CFERR_NOFONTS);
    fresh(CF_SCREENFONTS | CF_LIMITSIZE);
    mem::wr16(s + 42, 20);
    mem::wr16(s + 44, 10);
    EQ(dlgCall("CHOOSEFONT", Args().p(s)) & 0xFFFF, 0);
    EQ(lastError(), CFERR_MAXLESSTHANMIN);
    fresh(CF_SCREENFONTS | CF_EFFECTS | CF_USESTYLE);
    answer("Arial,24,bold");
    EQ(dlgCall("CHOOSEFONT", Args().p(s)) & 0xFFFF, 1);
    EQS(mem::str(lf + 18), "Arial");
    EQ(mem::rds16(lf), -32);
    EQ(mem::rd16(lf + 8), 700);
    EQ(mem::rd16(s + 12), 240);
    EQS(mem::str(style), "Bold");
    CHECK(mem::rd16(s + 40) & BOLD_FONTTYPE);
    EQ(mem::rd8(lf + 17) & 0xF0, FF_SWISS);
    // hooked, starting from the previous result
    fresh(CF_SCREENFONTS | CF_EFFECTS | CF_USESTYLE | CF_INITTOLOGFONTSTRUCT | CF_ENABLEHOOK | CF_LIMITSIZE);
    mem::wr16(s + 42, 8);
    mem::wr16(s + 44, 30);
    int phase = 0;
    g_hook = [&](const Seen& m) -> u16 {
        if (m.msg != WM_INITDIALOG) return 0;
        phase = 1;
        EQS(itemText(m.h, cmb1), "Arial");
        EQS(itemText(m.h, cmb2), "Bold");
        EQS(itemText(m.h, cmb3), "24");
        CHECK(user::sendMsg(ctl(m.h, cmb1), CB_GETCOUNT, 0, 0) > 8);
        const u16 i = u16(user::sendMsgStr(ctl(m.h, cmb1), CB_FINDSTRINGEXACT, 0xFFFF, "Times New Roman"));
        user::sendMsg(ctl(m.h, cmb1), CB_SETCURSEL, i, 0);
        notify(m.h, cmb1, CBN_SELCHANGE);
        EQS(itemText(m.h, cmb2), "Bold");                                          // kept
        const u16 it = u16(user::sendMsgStr(ctl(m.h, cmb2), CB_FINDSTRINGEXACT, 0xFFFF, "Italic"));
        CHECK(s16(it) >= 0);
        user::sendMsg(ctl(m.h, cmb2), CB_SETCURSEL, it, 0);
        notify(m.h, cmb2, CBN_SELCHANGE);
        setText(m.h, cmb3, "99");
        const size_t before = logged("between 8 and 30");
        notify(m.h, IDOK, BN_CLICKED);
        EQ(logged("between 8 and 30"), before + 1);
        setText(m.h, cmb3, "18");
        notify(m.h, cmb3, CBN_EDITCHANGE);
        api::Scratch cur(50);
        user::sendMsg(m.h, WM_USER + 1, 0, cur.ptr().v);
        EQS(mem::str(cur + 18), "Times New Roman");
        EQ(mem::rds16(cur), -24);
        push(m.h, IDOK);
        return 0;
    };
    EQ(dlgCall("CHOOSEFONT", Args().p(s)) & 0xFFFF, 1);
    EQ(phase, 1);
    EQS(mem::str(lf + 18), "Times New Roman");
    EQ(mem::rd8(lf + 10) != 0, 1);
    EQ(mem::rd16(s + 12), 180);
    EQS(mem::str(style), "Italic");
    g_hook = nullptr;
}

// ---- find and replace ----------------------------------------------------------------------------
static void testFind() {
    printf("find and replace\n");
    const u16 msg = regMsg("commdlg_FindReplace");
    api::Scratch s(36), what(80), with(80);
    mem::wr32(s, 36);
    mem::wr16(s + 4, g_main);
    mem::wr32(s + 8, FR_DOWN | FR_MATCHCASE | FR_HIDEWHOLEWORD);
    mem::wrFar(s + 12, what);
    mem::wrFar(s + 16, with);
    EQ(dlgCall("FINDTEXT", Args().p(s)) & 0xFFFF, 0);
    EQ(lastError(), FRERR_BUFFERLENGTHZERO);
    mem::wr16(s + 20, 80);
    mem::wr16(s + 22, 80);
    std::vector<std::pair<u32, std::string>> got;
    g_owner = [&](const Seen& m) { if (m.msg == msg) { EQ(m.lp, s.ptr().v); got.push_back({mem::rd32(s + 8), mem::str(what) + "|" + mem::str(with)}); } };
    HWND16 h = u16(dlgCall("FINDTEXT", Args().p(s)));
    CHECK(user::wnd(h));
    CHECK(user::wnd(h)->visible());
    CHECK(user::wnd(g_main)->enabled());
    CHECK(!user::wnd(ctl(h, IDOK))->enabled());                                // nothing to look for yet
    CHECK(!user::wnd(ctl(h, chx1))->visible());
    setText(h, edt1, "needle");
    CHECK(user::wnd(ctl(h, IDOK))->enabled());
    notify(h, IDOK, BN_CLICKED);
    EQ(got.size(), 1);
    if (!got.empty()) { EQ(got[0].first, FR_DOWN | FR_MATCHCASE | FR_HIDEWHOLEWORD | FR_FINDNEXT); EQS(got[0].second, "needle|"); }
    user::sendMsg(h, WM_CLOSE, 0, 0);
    drain();
    EQ(got.size(), 2);
    if (got.size() == 2) CHECK((got[1].first & FR_DIALOGTERM) && !(got[1].first & FR_FINDNEXT));
    CHECK(!user::wnd(h));
    // replace, with a hook that sees everything and swallows one click
    got.clear();
    bool swallow = false, init = false;
    mem::wr32(s + 8, FR_ENABLEHOOK);
    mem::wrFar(s + 28, hookProc());
    g_hook = [&](const Seen& m) -> u16 {
        if (m.msg == WM_INITDIALOG) { init = m.lp == s.ptr().v; return 1; }
        return swallow && m.msg == WM_COMMAND && m.wp == psh2;
    };
    h = u16(dlgCall("REPLACETEXT", Args().p(s)));
    CHECK(user::wnd(h) && init);
    setText(h, edt2, "thread");
    notify(h, psh1, BN_CLICKED);
    swallow = true;
    notify(h, psh2, BN_CLICKED);
    swallow = false;
    notify(h, psh2, BN_CLICKED);
    EQ(got.size(), 2);
    if (got.size() == 2) { CHECK(got[0].first & FR_REPLACE); CHECK(got[1].first & FR_REPLACEALL); EQS(got[1].second, "needle|thread"); }
    notify(h, IDCANCEL, BN_CLICKED);
    CHECK(!user::wnd(h));
    g_hook = nullptr;
    g_owner = nullptr;
}

// ---- printing ------------------------------------------------------------------------------------
static void testPrint() {
    printf("printing\n");
    api::Scratch s(52);
    auto fresh = [&](u32 flags) {
        std::memset(mem::ptr(s, 52), 0, 52);
        mem::wr32(s, 52);
        mem::wr16(s + 4, g_main);
        mem::wr32(s + 12, flags);
        mem::wr16(s + 16, 0xFFFF);
        mem::wr16(s + 18, 0xFFFF);
        mem::wr16(s + 20, 1);
        mem::wr16(s + 22, 20);
        mem::wr16(s + 24, 1);
        mem::wrFar(s + 32, hookProc());
    };
    auto dispose = [&] { for (int at : {6, 8}) if (const u16 h = mem::rd16(s + at)) kernel::globalFree(h); if (const u16 dc = mem::rd16(s + 10)) guest::call("GDI", "DELETEDC", Args().w(dc)); };
    fresh(PD_RETURNDEFAULT | PD_RETURNDC);
    EQ(dlgCall("PRINTDLG", Args().p(s)) & 0xFFFF, 1);
    const u16 names = mem::rd16(s + 8), mode = mem::rd16(s + 6);
    CHECK(names && mode);
    FarPtr p = kernel::globalLock(names);
    EQS(mem::str(p + mem::rd16(p)), "MACPRN");
    EQS(mem::str(p + mem::rd16(p + 2)), "Mac Printer");
    EQS(mem::str(p + mem::rd16(p + 4)), "PDF:");
    EQ(mem::rd16(p + 6), DN_DEFAULTPRN);
    p = kernel::globalLock(mode);
    EQS(mem::str(p), "Mac Printer");
    EQ(mem::rd16(p + 36), 68);
    const u16 dc = mem::rd16(s + 10);
    CHECK(dc != 0);
    EQ(guest::call("GDI", "GETDEVICECAPS", Args().w(dc).w(TECHNOLOGY)) & 0xFFFF, DT_RASPRINTER);
    EQ(dlgCall("PRINTDLG", Args().p(s)) & 0xFFFF, 0);                            // handles must be NULL
    EQ(lastError(), PDERR_RETDEFFAILURE);
    mem::wr16(s + 10, dc);
    dispose();

    fresh(PD_RETURNIC | PD_USEDEVMODECOPIES);
    answer("ok");
    EQ(dlgCall("PRINTDLG", Args().p(s)) & 0xFFFF, 1);
    CHECK(mem::rd16(s + 10) != 0);
    EQ(mem::rd16(s + 24), 1);
    CHECK(gdi::printSetup().confirmed);
    dispose();
    fresh(0);
    answer("cancel");
    EQ(dlgCall("PRINTDLG", Args().p(s)) & 0xFFFF, 0);
    EQ(lastError(), 0);
    fresh(PD_PAGENUMS);
    mem::wr16(s + 16, 50);
    EQ(dlgCall("PRINTDLG", Args().p(s)) & 0xFFFF, 0);
    EQ(lastError(), PDERR_INITFAILURE);

    // hooked: a page range outside the limits is refused, then accepted; three copies through DEVMODE
    fresh(PD_ENABLEPRINTHOOK | PD_USEDEVMODECOPIES);
    g_hook = [&](const Seen& m) -> u16 {
        if (m.msg != WM_INITDIALOG) return 0;
        CHECK(user::sendMsg(ctl(m.h, rad1), BM_GETCHECK, 0, 0));
        EQS(itemText(m.h, edt1), "");
        user::sendMsg(ctl(m.h, rad1), BM_SETCHECK, 0, 0);
        user::sendMsg(ctl(m.h, rad3), BM_SETCHECK, 1, 0);
        setText(m.h, edt1, "3");
        setText(m.h, edt2, "40");
        const size_t before = logged("between 1 and 20");
        notify(m.h, IDOK, BN_CLICKED);
        EQ(logged("between 1 and 20"), before + 1);
        setText(m.h, edt2, "7");
        setText(m.h, edt3, "3");
        user::sendMsg(ctl(m.h, edt3), WM_CHAR, 'x', 1);                          // EditIntegerOnly
        EQS(itemText(m.h, edt3), "3");
        push(m.h, IDOK);
        return 0;
    };
    EQ(dlgCall("PRINTDLG", Args().p(s)) & 0xFFFF, 1);
    CHECK(mem::rd32(s + 12) & PD_PAGENUMS);
    EQ(mem::rd16(s + 16), 3);
    EQ(mem::rd16(s + 18), 7);
    EQ(mem::rd16(s + 24), 1);
    EQ(mem::rd16(kernel::globalLock(mem::rd16(s + 6)) + 54), 3);
    dispose();

    // print setup: landscape A4, then a second call starts from the returned DEVMODE
    fresh(PD_PRINTSETUP | PD_ENABLESETUPHOOK);
    mem::wrFar(s + 36, hookProc());
    int round = 0;
    g_hook = [&](const Seen& m) -> u16 {
        if (m.msg != WM_INITDIALOG) return 0;
        if (++round == 1) {
            const u16 i = u16(user::sendMsgStr(ctl(m.h, cmb2), CB_FINDSTRING, 0xFFFF, "A4"));
            user::sendMsg(ctl(m.h, cmb2), CB_SETCURSEL, i, 0);
            notify(m.h, cmb2, CBN_SELCHANGE);
            user::sendMsg(ctl(m.h, rad1), BM_SETCHECK, 0, 0);
            user::sendMsg(ctl(m.h, rad2), BM_SETCHECK, 1, 0);
        } else {
            CHECK(user::sendMsg(ctl(m.h, rad2), BM_GETCHECK, 0, 0));
            EQS(itemText(m.h, cmb2).substr(0, 2), "A4");
        }
        push(m.h, IDOK);
        return 0;
    };
    EQ(dlgCall("PRINTDLG", Args().p(s)) & 0xFFFF, 1);
    p = kernel::globalLock(mem::rd16(s + 6));
    EQ(mem::rd16(p + 44), DMORIENT_LANDSCAPE);
    EQ(mem::rd16(p + 46), DMPAPER_A4);
    kernel::globalUnlock(mem::rd16(s + 6));
    gdi::printSetup() = {};
    EQ(dlgCall("PRINTDLG", Args().p(s)) & 0xFFFF, 1);
    EQ(round, 2);
    dispose();
    g_hook = nullptr;
}

// ---- pictures ------------------------------------------------------------------------------------
static void show(const std::string& what) {
    hp().emulateDialogs = true;
    fs::create_directories(g_dir + "/e/docs/Letters");
    fs::create_directories(g_dir + "/e/docs/Older");
    for (const char* n : {"alpha.txt", "beta.txt", "gamma.txt", "notes.txt"}) spit(g_dir + "/e/docs/" + n, "x");
    api::Scratch s(80), a(80), b(80);
    mem::wr16(s + 4, g_main);
    if (what == "open" || what == "multi") { Ofn o(OFN_SHOWHELP | (what == "multi" ? OFN_ALLOWMULTISELECT : 0u)); o.open(); }
    else if (what == "color" || what == "colorfull") {
        api::Scratch c(64);
        for (int i = 0; i < 16; i++) mem::wr32(c + i * 4, i < 3 ? 0x40u << (i * 8) | 0x808080u : 0xFFFFFFu);
        mem::wr32(s, 32); mem::wr32(s + 8, 0x3060C0); mem::wrFar(s + 12, c); mem::wr32(s + 16, CC_RGBINIT | (what == "color" ? 0u : CC_FULLOPEN));
        dlgCall("CHOOSECOLOR", Args().p(s));
    } else if (what == "font") {
        api::Scratch lf(50);
        mem::wr16(lf, u16(-19)); mem::wr16(lf + 8, 700); mem::putStr(lf + 18, "Times New Roman", 32);
        mem::wr32(s, 46); mem::wrFar(s + 8, lf); mem::wr32(s + 14, CF_SCREENFONTS | CF_EFFECTS | CF_INITTOLOGFONTSTRUCT); mem::wr32(s + 18, 0x800000);
        dlgCall("CHOOSEFONT", Args().p(s));
    } else if (what == "print") {
        mem::wr32(s, 52); mem::wr16(s + 16, 2); mem::wr16(s + 18, 5); mem::wr16(s + 20, 1); mem::wr16(s + 22, 9); mem::wr16(s + 24, 1);
        dlgCall("PRINTDLG", Args().p(s));
    } else if (what == "replace") {
        mem::wr32(s, 36); mem::wr32(s + 8, FR_DOWN); mem::putStr(a, "needle", 80); mem::wrFar(s + 12, a); mem::wrFar(s + 16, b); mem::wr16(s + 20, 80); mem::wr16(s + 22, 80);
        const HWND16 h = u16(dlgCall("REPLACETEXT", Args().p(s)));
        while (user::wnd(h)) {
            user::Msg m;
            if (!user::getMsg(m, 0, 0, 0)) break;
            if (!user::isDialogMessage(h, m)) user::dispatchMsg(m);
        }
    } else if (what == "about") {
        api::Scratch app("Windows Things#Things"), extra("Version 2.0\nMade by nobody in particular, for looking at.");
        shellCall("SHELLABOUT", Args().w(g_main).p(app).p(extra).w(0));
    }
}

static void setup(Task& t) {
    const u16 h = kernel::globalAlloc(GMEM_ZEROINIT, 0x8000, 1), sel = kernel::globalLock(h).sel();
    t.cpu.loadSeg(S_SS, sel);
    t.cpu.loadSeg(S_DS, sel);
    t.cpu.sp(0x7000);
    t.hInst = t.h = sel;
    t.module = kernel::findModule("USER");
    static constexpr char kEnv[] = "PATH=C:\\WINDOWS\0TEMP=C:\\WINDOWS\\TEMP\0";
    const u16 e = kernel::globalAlloc(GMEM_ZEROINIT, 256, 1);
    std::memcpy(mem::ptr(kernel::globalLock(e), sizeof kEnv), kEnv, sizeof kEnv);
    t.env = kernel::globalLock(e).sel();
}

int main(int argc, char** argv) {
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IONBF, 0);
        const std::string mode = argc > 1 ? argv[1] : "", what = argc > 2 ? argv[2] : "", out = argc > 3 ? argv[3] : "";
        const std::string apps = fs::absolute("local/apps").string();
        std::error_code ec;
        g_dir = fs::weakly_canonical(fs::temp_directory_path() / ("mw-shell-test-" + std::to_string(getpid()))).string();
        fs::create_directories(g_dir + "/e/docs");
        mem::init();
        kernel::dosInit();
        vfs::init(g_dir + "/c");
        vfs::mount('E', g_dir + "/e");
        headless::Options o;
        o.scale = 2;
        o.verbose = mode == "-v";
        if (mode == "--show") {
            o.script = g_dir + "/script.txt";
            std::ofstream(o.script) << "idle\nwindow @active\nscreenshot \"" << out << "\" window\nkey escape\nidle\n";
        }
        setPlatform(headless::create(o));
        theme::prewarm(o.scale);
        gdi::init();
        kernel::registerApi();
        gdi::registerApi();
        user::registerApi();
        ext::registerAll();
        api::finalize(false);

        bool done = false;                                 // an exception of the host ends the task, not the program
        sched::create([&](Task& t) {
            setup(t);
            try {
                user::registerBuiltinClass("TestOwner", 0, ownerProc, 0, IDC_ARROW);
                user::CreateParams p;
                p.className = "TestOwner"; p.title = "Owner"; p.style = WS_OVERLAPPEDWINDOW | WS_VISIBLE; p.x = 40; p.y = 40; p.w = 700; p.h = 500; p.hInst = t.hInst;
                g_main = user::createWindow(p);
                drain();
                if (mode == "--show") show(what);
                else {
                    testRegistry();
                    testExecute();
                    testDrop();
                    testIcons(apps);
                    testEnvironment();
                    testFileTitle();
                    testFileErrors();
                    testNativeFile();
                    testHookedFile();
                    testColor();
                    testFont();
                    testFind();
                    testPrint();
                }
                user::destroyWindow(g_main);
            } catch (const GuestFault& f) {
                printf("  FAULT %04x:%04x %s\n", f.sel, f.off, f.what.c_str());
                g_failed++;
            }
            done = true;
        });
        if (mode == "--show") headless::run();
        else {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (sched::anyAlive() && std::chrono::steady_clock::now() < end)
                mainexecDrainUntil(std::chrono::steady_clock::now() + std::chrono::milliseconds(20), [] { return !sched::anyAlive(); });
            if (sched::anyAlive()) { printf("  FAILED: a dialog is still open\n"); g_failed++; }
            if (!done) { printf("  FAILED: the tests ended early\n"); g_failed++; }
            printf("%d checks, %d failed\n", g_checks, g_failed);
        }
        fs::remove_all(g_dir, ec);
        fflush(stdout);
        _exit(g_failed ? 1 : 0);
    }
}
