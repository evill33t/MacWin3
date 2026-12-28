// macwin3 - command line, start-up order and the connection between Finder documents and the guest.
#include "platform/mac/cocoa.h"

#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <thread>

#include "app/bundle.h"
#include "app/nefile.h"
#include "common/log.h"
#include "core/api.h"
#include "core/task.h"
#include "ext/ext.h"
#include "gdi/gdi.h"
#include "kernel/module.h"
#include "platform/headless/headless.h"
#include "platform/mac/mac_app.h"
#include "platform/mac/theme.h"
#include "user/user.h"

namespace fs = std::filesystem;

namespace {

struct Options {
    bool headless = false, listExports = false, verbose = false, dark = false, programOnly = false, replace = false, help = false, version = false;
    std::string script, shotDir, container, logs, selfTest, makeApp, outDir = ".", name;
    std::vector<std::pair<char, std::string>> drives;
    std::vector<std::string> extensions;
    int scale = 0, width = 1280, height = 800;
    std::string program;                       // host or DOS path
    std::vector<std::string> args;             // for the program
};

std::string defaultContainer() {
    NSString* s = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
    return std::string(s.UTF8String) + "/MacWin3/drive_c";
}

const char kUsage[] =
    "usage: macwin3 [options] PROGRAM.EXE [arguments]\n"
    "       macwin3 --make-app PROGRAM.EXE [-o DIR] [--name NAME] [--doc-types txt,wri] [--program-only]\n"
    "                [--replace]\n"
    "\n"
    "  --container DIR        folder used as drive C: (default ~/Library/Application Support/MacWin3/drive_c)\n"
    "  --drive X=DIR          make a Mac folder available as another drive\n"
    "  --scale 1|2            pixels per point (default: what the display has)\n"
    "  --dark                 dark controls and system colours\n"
    "  --name NAME            application name in the menu bar and the Dock\n"
    "  --log CHANNELS         comma separated log channels, or \"all\"\n"
    "  --list-exports         print the built-in Windows API and leave\n"
    "  --verbose              more messages\n"
    "  --version              print the version of MacWin3 and leave\n"
    "\n"
    "Automated tests (no windows on the desktop), see docs/USAGE.md:\n"
    "  --headless             run on a virtual screen\n"
    "  --script FILE          commands to run, \"-\" for standard input\n"
    "  --size WxH             size of the virtual screen (default 1280x800)\n"
    "  --screenshot-dir DIR   where relative screenshot paths go\n"
    "  --mac-selftest DIR     check the Mac user interface code, or how PROGRAM.EXE runs in it, with\n"
    "                         invisible windows; writes pictures to DIR. --script FILE says what to do\n";

[[noreturn]] void usageError(const std::string& why) {
    fprintf(stderr, "macwin3: %s\nTry macwin3 --help.\n", why.c_str());
    exit(64);
}

std::vector<std::string> splitList(const std::string& s) {
    std::vector<std::string> v;
    for (size_t p = 0; p <= s.size();) {
        size_t c = std::min(s.find(',', p), s.size());
        if (c > p) v.push_back(s.substr(p, c - p));
        p = c + 1;
    }
    return v;
}

// haveProgram: arguments stored in an app bundle or passed to it; the first plain word is not a program there.
void parse(const std::vector<std::string>& in, Options& o, bool haveProgram) {
    for (size_t i = 0; i < in.size(); ++i) {
        std::string a = in[i];
        // An app can make apps as well: then everything is meant for macwin3 again.
        const bool forProgram = haveProgram && o.makeApp.empty() && !a.starts_with("--");
        if (forProgram || !o.program.empty()) { o.args.push_back(a); continue; }
        std::string inlineValue;
        bool hasInline = false;
        if (size_t eq = a.find('='); a.starts_with("--") && eq != std::string::npos) { inlineValue = a.substr(eq + 1); a.resize(eq); hasInline = true; }
        auto value = [&]() -> std::string {
            if (hasInline) return inlineValue;
            if (i + 1 >= in.size()) usageError(a + " needs a value");
            return in[++i];
        };
        if (a == "--headless") o.headless = true;
        else if (a == "--script") o.script = value();
        else if (a == "--screenshot-dir") o.shotDir = value();
        else if (a == "--container") o.container = value();
        else if (a == "--drive") {
            std::string v = value();
            if (v.size() < 3 || v[1] != '=' || !isalpha(u8(v[0]))) usageError("--drive expects X=DIR");
            if (!fs::is_directory(v.substr(2))) usageError("no folder " + v.substr(2));
            o.drives.push_back({char(toupper(v[0])), fs::absolute(v.substr(2)).string()});
        } else if (a == "--scale") { o.scale = atoi(value().c_str()); if (o.scale < 1 || o.scale > 2) usageError("--scale is 1 or 2"); }
        else if (a == "--size") {
            if (sscanf(value().c_str(), "%dx%d", &o.width, &o.height) != 2 || o.width < 320 || o.height < 200 || o.width > 8000 || o.height > 8000)
                usageError("--size expects WIDTHxHEIGHT");
        } else if (a == "--log") o.logs = value();
        else if (a == "--list-exports") o.listExports = true;
        else if (a == "--verbose" || a == "-v") o.verbose = true;
        else if (a == "--dark") o.dark = true;
        else if (a == "--mac-selftest") o.selfTest = value();
        else if (a == "--make-app") o.makeApp = value();
        else if (a == "-o") o.outDir = value();
        else if (a == "--name") o.name = value();
        else if (a == "--doc-types") o.extensions = splitList(value());
        else if (a == "--program-only") o.programOnly = true;
        else if (a == "--replace") o.replace = true;
        else if (a == "--help" || a == "-h") o.help = true;
        else if (a == "--version") o.version = true;
        else if (a.starts_with("-psn_")) continue;   // added by old versions of the Finder
        else if (a == "--") { if (i + 1 < in.size()) o.program = in[++i]; }
        else if (a.size() > 1 && a[0] == '-') usageError("unknown option " + a);
        else if (!o.makeApp.empty()) usageError("unexpected argument " + a);
        else o.program = a;
    }
}

void listExports() {
    int total = 0, done = 0;
    for (const std::string& name : builtinModules()) {
        api::ModuleDef* m = api::findModule(name);
        if (!m) { printf("%s: not present\n", name.c_str()); continue; }
        std::vector<api::Export> e = m->exports;
        std::sort(e.begin(), e.end(), [](const api::Export& a, const api::Export& b) { return a.ordinal < b.ordinal; });
        for (const api::Export& x : e) {
            printf("%-9s %5u %-32s %s\n", name.c_str(), x.ordinal, x.name.c_str(), x.isEquate ? "value" : x.implemented ? "ok" : "stub");
            ++total;
            done += x.implemented || x.isEquate;
        }
    }
    printf("%d exports, %d implemented\n", total, done);
}

const char* loadErrorText(u16 code) {
    switch (code) {
    case 0: case 8: return "there is not enough memory";
    case 2: return "the file was not found";
    case 3: return "the path was not found";
    case 5: return "access was denied";
    case 10: return "it needs a different version of Windows";
    case 11: return "the program file is invalid";
    case 12: return "it was written for another operating system";
    case 20: return "a library file is damaged";
    case 21: return "it is a 32-bit program";
    default: return "it could not be loaded";
    }
}

std::string g_mainProgram;                     // DOS path of the first program
std::atomic<int> g_exitCode{0};
std::atomic<bool> g_haveExit{false};

void complain(const Options& o, const std::string& text) {
    fprintf(stderr, "macwin3: %s\n", text.c_str());
    if (o.headless || !o.selfTest.empty() || isatty(2)) return;
    // Started from the Finder: nobody sees stderr.
    [NSApplication sharedApplication];
    NSAlert* a = [NSAlert new];
    a.messageText = @"The program cannot be started";
    a.informativeText = [NSString stringWithUTF8String:text.c_str()];
    [NSApp activateIgnoringOtherApps:YES];
    [a runModal];
}

// Arguments that name Mac files reach the program as DOS paths.
std::string guestArg(const std::string& a) {
    std::error_code ec;
    if ((a.starts_with("/") && a.find('/', 1) != std::string::npos) || a.starts_with("./") || a.starts_with("../") || (a.find('/') != std::string::npos && fs::exists(a, ec)))
        if (fs::exists(a, ec) || fs::exists(fs::path(a).parent_path(), ec)) return vfs::toDos(fs::absolute(a, ec).lexically_normal().string());
    if (fs::is_regular_file(a, ec)) return vfs::toDos(fs::absolute(a, ec).lexically_normal().string());
    return text::fromUtf8(a);
}
std::string commandLine(const std::vector<std::string>& args) {
    std::string s;
    for (const std::string& a : args) s += (s.empty() ? "" : " ") + guestArg(a);
    return s;
}

bool startProgram(const Options& o, const std::vector<std::string>& files) {
    std::vector<std::string> args = o.args;
    args.insert(args.end(), files.begin(), files.end());
    u16 r = kernel::winExec(g_mainProgram, commandLine(args), 1);
    if (r >= 32) return true;
    g_haveExit = true;
    g_exitCode = 1;
    fprintf(stderr, "macwin3: cannot start %s: %s (error %u)\n", o.program.c_str(), loadErrorText(r), r);
    return false;
}

// OLE containers (Write, Cardfile) put a file that is dropped on them into the open document as an object.
bool embedsDroppedFiles(const user::Wnd* w) {
    const Module* m = kernel::moduleFrom(w->hInst);
    return m && std::any_of(m->imports.begin(), m->imports.end(),
                            [](const std::string& s) { return text::icmp(s, "OLECLI") == 0; });
}

// A document from the Finder while the program runs: programs that open dropped files get it that way,
// others are started once more with the document on the command line, like in the Windows File Manager.
void openDocuments(HostWin win, std::vector<std::string> files) {
    InputEvent e{};
    e.type = InputEvent::Call;
    e.win = win;
    e.call = [win, files] {
        user::Wnd* w = user::wndFromHost(win);
        while (w && w->owner) w = user::topLevel(w->owner);
        if (w && (w->exStyle & 0x10 /* WS_EX_ACCEPTFILES */) && w->enabled() && w->host &&
            !embedsDroppedFiles(w)) {
            InputEvent d{};
            d.type = InputEvent::DropFiles;
            d.win = w->host;
            d.x = (w->client.left + w->client.right) / 2;
            d.y = (w->client.top + w->client.bottom) / 2;
            d.paths = files;
            hostevents::post(std::move(d));
            user::activate(w->h, false);
            return;
        }
        for (const std::string& f : files) kernel::winExec(g_mainProgram, vfs::toDos(f), 1);
    };
    hostevents::post(std::move(e));
}

int runGuest(Options& o) {
    // Which program?
    std::string appName = o.name;
    HostImage icon;
    std::string programDir;
    const bool dosPath = o.program.size() > 2 && o.program[1] == ':' && !fs::exists(o.program);
    if (!dosPath) {
        std::error_code ec;
        if (!fs::exists(o.program, ec) && fs::exists(o.program + ".EXE", ec)) o.program += ".EXE";
        o.program = fs::absolute(o.program, ec).lexically_normal().string();
        programDir = fs::path(o.program).parent_path().string();
    }

    mem::init();
    kernel::dosInit();
    vfs::init(o.container);
    for (auto& [letter, dir] : o.drives) vfs::mount(letter, dir);
    if (!programDir.empty()) vfs::mount('D', programDir);
    if (dosPath) {
        auto host = vfs::toHost(text::fromUtf8(o.program));
        g_mainProgram = text::fromUtf8(o.program);
        if (host) o.program = *host;
    } else {
        g_mainProgram = vfs::toDos(o.program);
    }

    NeInfo info = NeInfo::load(o.program);
    if (appName.empty() && info.ok) appName = info.displayName(o.program);
    if (info.appIcon()) icon = *info.appIcon();

    if (o.headless) {
        headless::Options h;
        h.width = o.width;
        h.height = o.height;
        h.scale = o.scale ? o.scale : 2;
        h.script = o.script;
        h.screenshotDir = o.shotDir;
        h.verbose = o.verbose;
        h.openFiles = openDocuments;
        theme::setDarkMode(o.dark);
        setPlatform(headless::create(h));
    } else {
        setPlatform(macapp::create({appName, o.scale, o.container, !o.selfTest.empty(), o.dark}));
    }
    if (!info.ok) {
        complain(o, fs::path(o.program).filename().string() + ": " + info.error);
        return 1;
    }
    // On the desktop the artwork is made when it is needed, and the rest of it once the first window is up.
    if (o.headless) theme::prewarm(std::max(1, platform().scale()));

    gdi::init();
    kernel::registerApi();
    gdi::registerApi();
    user::registerApi();
    ext::registerAll();
    api::finalize(o.verbose);
    platform().setAppIdentity(appName, icon);

    sched::onTaskExit([](Task& t) {
        if (g_haveExit || !t.module || text::icmp(t.module->dosPath, g_mainProgram) != 0) return;
        g_haveExit = true;
        g_exitCode = t.exitCode & 0xFF;
    });
    theme::setOnChange([] {
        InputEvent e{};
        e.type = InputEvent::Call;
        e.call = [] { user::broadcastSysChange(0x0015 /* WM_SYSCOLORCHANGE */, 0, 0); };
        hostevents::post(std::move(e));
    });

    if (o.headless) {
        bool ok = startProgram(o, {});
        int r = headless::run();
        if (!ok) return 1;
        return r ? r : g_exitCode.load();
    }
    macapp::Hooks hooks;
    hooks.launched = [&o](std::vector<std::string> files) {
        std::error_code ec;
        for (const std::string& f : files) macapp::noteDocument(f);
        for (const std::string& a : o.args) if (fs::is_regular_file(a, ec)) macapp::noteDocument(fs::absolute(a, ec).lexically_normal().string());
        bool ok = startProgram(o, files);
        if (ok && !o.selfTest.empty()) macapp::watchGuest(o.selfTest, o.script);
        // Also after a failed start: KERNEL may be explaining the problem in a message box.
        std::thread([] { sched::waitAll(); macapp::stop(); }).detach();
    };
    hooks.openFiles = [](std::vector<std::string> files) {
        for (const std::string& f : files) macapp::noteDocument(f);
        openDocuments(macapp::focusedWindow(), std::move(files));
    };
    macapp::run(std::move(hooks));
    if (!o.selfTest.empty()) return macapp::guestFailures(g_exitCode) ? 1 : 0;
    return g_exitCode;
}

}  // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        Options o;
        std::vector<std::string> av(argv + 1, argv + argc);
        bundle::Launch packed = bundle::launchInfo();
        if (!packed.program.empty()) {
            parse(packed.args, o, true);
            parse(av, o, true);
            o.program = packed.program;
        } else {
            parse(av, o, false);
        }
        if (!o.script.empty() && o.selfTest.empty()) o.headless = true;
        if (o.help) { fputs(kUsage, stdout); return 0; }
        if (o.version) { printf("MacWin3 %s\n", bundle::kVersion); return 0; }
        if (!o.logs.empty()) setenv("MACWIN3_LOG", o.logs.c_str(), 1);
        o.container = o.container.empty() ? defaultContainer() : fs::absolute(o.container).lexically_normal().string();
        while (o.container.size() > 1 && o.container.back() == '/') o.container.pop_back();     // its parent matters, too

        if (!o.makeApp.empty()) {
            bundle::Options b;
            b.program = o.makeApp;
            b.outDir = o.outDir;
            b.name = o.name;
            b.containerDir = o.container;
            b.extensions = o.extensions;
            b.programOnly = o.programOnly;
            b.replace = o.replace;
            return bundle::make(b);
        }
        if (!o.selfTest.empty()) fs::create_directories(o.selfTest);
        if (!o.selfTest.empty() && o.program.empty()) {
            macapp::Options m;
            m.appName = "Self Test";
            m.scale = o.scale;
            m.background = true;
            m.dark = o.dark;
            setPlatform(macapp::create(m));
            int bad = macapp::selfTest(o.selfTest, o.dark);
            fflush(stdout);
            _exit(bad ? 1 : 0);
        }
        if (o.listExports) {
            mem::init();
            kernel::dosInit();
            vfs::init((fs::temp_directory_path() / "macwin3-list").string());
            headless::Options h;
            setPlatform(headless::create(h));
            gdi::init();
            kernel::registerApi();
            gdi::registerApi();
            user::registerApi();
            ext::registerAll();
            api::finalize(o.verbose);
            listExports();
            return 0;
        }
        if (o.program.empty()) { fputs(kUsage, stderr); return 64; }
        if (!packed.program.empty()) {
            std::string error;
            if (!bundle::prepare(packed, o.container, error)) { complain(o, error); return 1; }
            o.program = packed.program;
        }
        int code = runGuest(o);
        fflush(stdout);
        [NSUserDefaults.standardUserDefaults synchronize];
        // Guest threads and the emulated devices need no orderly shutdown; everything on disk is written.
        _exit(code);
    }
}
