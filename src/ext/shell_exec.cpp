// ShellExecute and FindExecutable: programs, documents through the registration database or the [Extensions]
// section of WIN.INI, DDE commands for programs that are already running, and the Mac for everything else.
#include <algorithm>

#include "common/log.h"
#include "ext/guestutil.h"
#include "ext/shell_private.h"
#include "ext/shell_reg.h"
#include "kernel/dosfs.h"
#include "user/wnd_private.h"

namespace shell {
using namespace win16;
using sched::Clock;
using std::chrono::milliseconds;

namespace {
constexpr u16 kDone = 33;                          // "instance handle" when no Win16 program was started

// ---- names ---------------------------------------------------------------------------------------
std::string trim(std::string_view s) {
    while (!s.empty() && u8(s.front()) <= ' ') s.remove_prefix(1);
    while (!s.empty() && u8(s.back()) <= ' ') s.remove_suffix(1);
    return std::string(s);
}
std::string unquote(std::string_view s) {
    std::string t = trim(s);
    return t.size() >= 2 && t.front() == '"' && t.back() == '"' ? t.substr(1, t.size() - 2) : t;
}
std::string leafOf(std::string_view p) { size_t s = p.find_last_of("\\/:"); return std::string(s == std::string_view::npos ? p : p.substr(s + 1)); }
// ".TXT", or "" without an extension.
std::string extOf(std::string_view p) {
    std::string l = leafOf(p);
    size_t d = l.rfind('.');
    return d == std::string::npos ? std::string() : l.substr(d);
}
bool isUrl(std::string_view s) {
    size_t c = s.find("://");
    if (c != std::string_view::npos && c > 1 && std::all_of(s.begin(), s.begin() + long(c), [](char ch) { return isalnum(u8(ch)) || ch == '+' || ch == '-' || ch == '.'; }))
        return text::icmp(s.substr(0, c), "file") != 0;
    return text::icmp(s.substr(0, 7), "mailto:") == 0;
}
bool isProgram(std::string_view path) {
    std::string e = extOf(path);
    if (e.size() < 2) return false;
    std::string list = " " + kernel::profileString("windows", "Programs", "com exe bat pif") + " ";
    std::replace(list.begin(), list.end(), ',', ' ');
    return text::upperStr(list).find(" " + text::upperStr(e.substr(1)) + " ") != std::string::npos || text::icmp(e, ".SCR") == 0;
}

// Runs with another current directory, as the started program inherits it.
struct DirScope {
    Task* t = sched::cur();
    u8 drive = t->curDrive;
    std::string dir;
    int changed = -1;
    explicit DirScope(const std::string& path) {
        if (path.empty()) return;
        const std::string full = vfs::fullPath(path);
        const int d = full.size() > 1 && full[1] == ':' ? full[0] - 'A' : -1;
        if (d < 0 || d > 25 || !dos::isDir(full)) return;
        dir = t->curDir[d];
        changed = d;
        dos::changeDir(full);
        t->curDrive = u8(d);
    }
    ~DirScope() {
        if (changed < 0) return;
        t->curDir[changed] = dir;
        t->curDrive = drive;
    }
};

std::optional<std::string> locate(const std::string& name) {
    if (auto p = vfs::searchPath(name)) return p;
    if (extOf(name).empty()) for (const char* e : {".exe", ".com", ".bat", ".pif"}) if (auto p = vfs::searchPath(name + e)) return p;
    return std::nullopt;
}

// ---- associations --------------------------------------------------------------------------------
struct Command {
    std::string line;                              // "notepad.exe %1"
    bool found = false;
    std::string key;                               // registry key of the verb, "" for WIN.INI
};
void splitCommand(const std::string& line, std::string& program, std::string& args) {
    std::string s = trim(line);
    size_t e;
    if (!s.empty() && s[0] == '"') {
        e = std::min(s.find('"', 1), s.size());
        program = s.substr(1, e - 1);
        e = std::min(e + 1, s.size());
    } else {
        e = std::min(s.find_first_of(" \t"), s.size());
        program = s.substr(0, e);
    }
    args = trim(std::string_view(s).substr(e));
}
Command findCommand(const std::string& file, const std::string& verb) {
    Command c;
    const std::string ext = extOf(file);
    if (ext.size() < 2) return c;
    if (auto cls = regValue(ext)) {
        for (const std::string& base : {*cls, ext}) {
            if (base.empty()) continue;
            const std::string key = base + "\\shell\\" + verb;
            auto cmd = regValue(key + "\\command");
            if ((cmd && !trim(*cmd).empty()) || regValue(key + "\\ddeexec")) {
                c.found = true;
                c.key = key;
                c.line = cmd ? trim(*cmd) : std::string();
                return c;
            }
        }
    }
    if (text::icmp(verb, "open") != 0) return c;
    std::string ini = trim(kernel::profileString("extensions", ext.substr(1), ""));
    if (ini.empty()) return c;
    // "^" stands for the file name without its extension: "notepad.exe ^.txt".
    c.found = true;
    size_t caret = ini.find('^');
    if (caret == std::string::npos) c.line = ini + " %1";
    else {
        size_t end = std::min(ini.find_first_of(" \t", caret), ini.size());
        c.line = ini.substr(0, caret) + "%1" + ini.substr(end);
    }
    return c;
}
// %1 is the file, %2 and up are the parameters given to ShellExecute, %* all of them.
std::string expand(const std::string& t, const std::string& file, const std::string& params, bool addFile) {
    std::vector<std::string> words;
    for (size_t p = 0; p < params.size();) {
        size_t b = params.find_first_not_of(" \t", p);
        if (b == std::string::npos) break;
        size_t e = std::min(params.find_first_of(" \t", b), params.size());
        words.push_back(params.substr(b, e - b));
        p = e;
    }
    std::string out;
    bool used = false;
    for (size_t i = 0; i < t.size(); i++) {
        if (t[i] != '%' || i + 1 >= t.size()) { out += t[i]; continue; }
        char c = t[++i];
        if (c == '%') out += '%';
        else if (c == '1') { out += file; used = true; }
        else if (c == '*') out += params;
        else if (c >= '2' && c <= '9') { size_t n = size_t(c - '2'); if (n < words.size()) out += words[n]; }
        else { out += '%'; out += c; }
    }
    if (!used && addFile) out = trim(out + " " + file);
    return out;
}

// ---- DDE execute ---------------------------------------------------------------------------------
// One conversation at a time per window; the window procedure is the export HereTharBeTygars.
struct Conversation {
    HWND16 client = 0, server = 0;
    enum { Idle, Waiting, Acked, Busy, Refused, Ended } state = Idle;
};
std::vector<Conversation*> g_conversations;
Conversation* conversationOf(HWND16 h) {
    for (Conversation* c : g_conversations) if (c->client == h) return c;
    return nullptr;
}
bool waitFor(Conversation& c, const std::function<bool()>& done, int ms) {
    const auto until = Clock::now() + milliseconds(ms);
    while (!done()) {
        user::Msg m;
        if (user::peekMsg(m, c.client, 0, 0, true)) { user::dispatchMsg(m); continue; }
        if (Clock::now() >= until || !user::wnd(c.client)) return done();
        sched::wait(std::min(until, Clock::now() + milliseconds(25)));
    }
    return true;
}
u16 ddeExecute(const std::string& app, const std::string& topic, const std::string& command) {
    static bool registered = false;
    if (!registered) {
        registered = true;
        user::registerBuiltinClass("MacWin3 Shell DDE", 0, &HereTharBeTygars, 0, IDC_ARROW);
    }
    user::CreateParams p;
    p.className = "MacWin3 Shell DDE";
    p.style = WS_POPUP;
    Conversation c;
    if (!(c.client = user::createWindow(p))) return SE_ERR_DDEFAIL;
    g_conversations.push_back(&c);
    struct Cleanup {
        Conversation& c;
        ~Cleanup() {
            std::erase(g_conversations, &c);
            try { if (user::wnd(c.client)) user::destroyWindow(c.client); } catch (...) {}   // the task is being torn down
        }
    } cleanup{c};

    const ATOM16 aApp = kernel::globalAddAtom(app), aTopic = kernel::globalAddAtom(topic);
    std::vector<HWND16> tops;
    user::forEachTopLevel([&](user::Wnd* w) { if (w->h != c.client) tops.push_back(w->h); });
    for (HWND16 h : tops) {
        if (!user::wnd(h)) continue;
        user::sendMsg(h, WM_DDE_INITIATE, c.client, make32(aApp, aTopic));
        if (c.server) break;
    }
    kernel::globalDeleteAtom(aApp);
    kernel::globalDeleteAtom(aTopic);
    if (!c.server) return SE_ERR_NOASSOC;          // nobody listens

    const u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, u32(command.size() + 1));
    if (!h) return 0;
    mem::putStr(kernel::globalLock(h), command, command.size() + 1);
    kernel::globalUnlock(h);
    c.state = Conversation::Waiting;
    u16 result = kDone;
    if (!user::postMsg(c.server, WM_DDE_EXECUTE, c.client, make32(0, h))) result = SE_ERR_DDEFAIL;
    else if (!waitFor(c, [&] { return c.state != Conversation::Waiting; }, 30000)) result = SE_ERR_DDETIMEOUT;
    else if (c.state == Conversation::Busy) result = SE_ERR_DDEBUSY;
    else if (c.state == Conversation::Refused) result = SE_ERR_DDEFAIL;
    // After a time-out the server may still read the block.
    if (result != SE_ERR_DDETIMEOUT) kernel::globalFree(h);
    if (c.state != Conversation::Ended && user::postMsg(c.server, WM_DDE_TERMINATE, c.client, 0))
        waitFor(c, [&] { return c.state == Conversation::Ended; }, 2000);
    return result;
}
}  // namespace

u32 HereTharBeTygars(HWND16 h, u16 msg, u16 wp, u32 lp) {
    Conversation* c = conversationOf(h);
    if (!c) return user::defWindowProc(h, msg, wp, lp);
    switch (msg) {
    case WM_DDE_ACK:
        if (!c->server) {                          // answer to WM_DDE_INITIATE; the atoms are ours now
            c->server = wp;
            kernel::globalDeleteAtom(lo16(lp));
            kernel::globalDeleteAtom(hi16(lp));
        } else if (wp != c->server) {
            user::postMsg(wp, WM_DDE_TERMINATE, h, 0);          // a second server
        } else if (c->state == Conversation::Waiting) {
            c->state = lo16(lp) & DDE_FACK ? Conversation::Acked : lo16(lp) & DDE_FBUSY ? Conversation::Busy : Conversation::Refused;
        }
        return 0;
    case WM_DDE_TERMINATE:
        if (wp == c->server) c->state = c->state == Conversation::Waiting ? Conversation::Refused : Conversation::Ended;
        return 0;
    default:
        return user::defWindowProc(h, msg, wp, lp);
    }
}

namespace {
// ---- starting things -----------------------------------------------------------------------------
u16 openWithMac(const std::string& dosFile) {
    auto host = vfs::toHost(dosFile);
    if (!host) return LOADERR_PATH_NOT_FOUND;
    // Windows programs may open documents on the Mac side, not run Mac programs.
    static constexpr const char* kPrograms[] = {".app", ".command", ".tool", ".terminal", ".scpt", ".workflow", ".action", ".jar", ".pkg", ".mpkg", ".fileloc", ".inetloc"};
    std::string e;
    if (size_t s = host->rfind('/'), d = host->rfind('.'); d != std::string::npos && (s == std::string::npos || d > s)) e = host->substr(d);
    for (const char* x : kPrograms) if (text::icmp(e, x) == 0) return LOADERR_CANNOT_LINK_TASK;
    LOG("shell", "opening %s with the Mac", host->c_str());
    return platform().openExternal(*host) ? kDone : u16(SE_ERR_NOASSOC);
}

u16 mergeRegFile(const std::string& path) {
    std::vector<u8> data;
    if (!vfs::readAll(path, data)) return LOADERR_FILE_NOT_FOUND;
    for (auto& [key, value] : parseRegFile(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()))) regSet(key, value);
    return kDone;
}

u16 start(const std::string& program, const std::string& args, u16 show) {
    u16 r = kernel::winExec(program, args, show);
    LOG("shell", "start \"%s\" \"%s\" -> %u", program.c_str(), args.c_str(), r);
    return r;
}

u16 openDocument(HWND16 owner, const std::string& full, const std::string& verb, const std::string& params, u16 show) {
    const Command c = findCommand(full, verb);
    const bool open = text::icmp(verb, "open") == 0;
    if (!c.found) return open ? openWithMac(full) : u16(SE_ERR_NOASSOC);

    std::string program, args;
    splitCommand(c.line, program, args);
    auto exe = program.empty() ? std::nullopt : locate(program);
    if (!c.key.empty()) {
        if (auto dde = regValue(c.key + "\\ddeexec")) {
            std::string app = regValue(c.key + "\\ddeexec\\application").value_or(""), topic = regValue(c.key + "\\ddeexec\\topic").value_or("");
            if (app.empty()) { app = leafOf(program); app = app.substr(0, app.rfind('.')); }
            if (topic.empty()) topic = "System";
            u16 r = ddeExecute(app, topic, expand(*dde, full, params, false));
            if (r != SE_ERR_NOASSOC) return r;
            if (exe) {
                r = start(*exe, expand(args, full, params, false), show);
                if (r <= 32) return r;
                // A separate command may be registered for the case that the program had to be started first.
                const std::string cmd = expand(regValue(c.key + "\\ddeexec\\ifexec").value_or(*dde), full, params, false);
                if (trim(cmd).empty()) return r;
                for (int i = 0; i < 40; i++) {
                    const u16 d = ddeExecute(app, topic, cmd);
                    if (d != SE_ERR_NOASSOC) return d > 32 ? r : d;
                    sched::wait(Clock::now() + milliseconds(100));
                }
                return SE_ERR_DDEFAIL;
            }
        }
    }
    if (exe) return start(*exe, expand(args, full, params, true), show);
    if (text::icmp(extOf(full), ".REG") == 0 && open) return mergeRegFile(full);
    if (!open) return SE_ERR_NOASSOC;
    const u16 r = openWithMac(full);
    return r == SE_ERR_NOASSOC && c.line.empty() ? u16(SE_ERR_ASSOCINCOMPLETE) : r;
}
}  // namespace

u16 shellExecute(HWND16 owner, const std::string& verbIn, const std::string& fileIn, const std::string& params, const std::string& dir, u16 show) {
    const std::string file = unquote(fileIn), verb = verbIn.empty() ? "open" : verbIn;
    if (file.empty()) return LOADERR_FILE_NOT_FOUND;
    if (isUrl(file)) return platform().openExternal(text::toUtf8(file)) ? kDone : u16(SE_ERR_NOASSOC);
    if (!dir.empty() && !dos::isDir(dir)) return LOADERR_PATH_NOT_FOUND;
    DirScope scope(dir);
    if (dos::isDir(file)) {                        // folders open in the Finder
        auto host = vfs::toHost(file);
        return host && platform().openExternal(*host) ? kDone : u16(SE_ERR_NOASSOC);
    }
    auto full = locate(file);
    if (!full) {
        size_t s = file.find_last_of("\\/");
        return s != std::string::npos && s > 0 && !dos::isDir(file.substr(0, file[s - 1] == ':' ? s + 1 : s)) ? LOADERR_PATH_NOT_FOUND : LOADERR_FILE_NOT_FOUND;
    }
    if (isProgram(*full)) return start(*full, params, show);
    return openDocument(owner, *full, verb, params, show);
}

u16 findExecutable(const std::string& fileIn, const std::string& dir, std::string& result) {
    result.clear();
    const std::string file = unquote(fileIn);
    if (file.empty()) return LOADERR_FILE_NOT_FOUND;
    DirScope scope(dir);
    auto full = locate(file);
    if (full && isProgram(*full)) { result = *full; return kDone; }
    if (!full) return LOADERR_FILE_NOT_FOUND;
    const Command c = findCommand(file, "open");
    if (!c.found) return SE_ERR_NOASSOC;
    std::string program, args;
    splitCommand(c.line, program, args);
    if (program.empty()) return SE_ERR_ASSOCINCOMPLETE;
    auto exe = locate(program);
    if (!exe) return LOADERR_FILE_NOT_FOUND;
    result = *exe;
    return kDone;
}

u16 ShellExecute(u16 hwnd, FarPtr op, FarPtr file, FarPtr params, FarPtr dir, s16 show) {
    if (!guest::readable(file)) return LOADERR_FILE_NOT_FOUND;
    return shellExecute(hwnd, guest::str(op), guest::str(file), guest::str(params), guest::str(dir), u16(show));
}
u16 FindExecutable(FarPtr file, FarPtr dir, FarPtr out) {
    if (!guest::readable(file)) return LOADERR_FILE_NOT_FOUND;
    std::string exe;
    const std::string f = guest::str(file), d = guest::str(dir);     // out may be one of the inputs
    const u16 r = findExecutable(f, d, exe);
    if (const u32 cap = guest::room(out, 144)) mem::putStr(out, exe, cap);
    return r;
}
}  // namespace shell
