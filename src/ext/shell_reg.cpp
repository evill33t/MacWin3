// The registration database of Windows 3.1: a tree of keys below HKEY_CLASSES_ROOT with one string value each.
//
// It lives in C:\WINDOWS\REG.DAT as text in a format of our own, one "path TAB value" line per key. Programs
// started from the Finder run in separate processes that share the file, so every change is a locked
// read-modify-write cycle and readers reload the file when somebody else replaced it.
#include "ext/shell_reg.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>

#include "common/log.h"
#include "common/win16_consts.h"
#include "ext/guestutil.h"
#include "kernel/dosfs.h"

namespace shell {
using namespace win16;

namespace {
constexpr std::string_view kMagic = "MacWin3 registration database 1";
constexpr u32 kFirstHandle = 0x00010001;
constexpr u32 kWin32ClassesRoot = 0x80000000;     // programs compiled with Win32 headers

RegKey g_root;
bool g_loaded = false;
struct Stamp {
    ino_t ino = 0; off_t size = -1; timespec mtime{};
    bool operator==(const Stamp& o) const { return ino == o.ino && size == o.size && mtime.tv_sec == o.mtime.tv_sec && mtime.tv_nsec == o.mtime.tv_nsec; }
} g_stamp;
std::map<u32, std::string> g_open;                // HKEY -> path
u32 g_nextHandle = kFirstHandle;

// ---- paths ---------------------------------------------------------------------------------------
std::vector<std::string_view> split(std::string_view path) {
    std::vector<std::string_view> v;
    for (size_t p = 0; p <= path.size();) {
        size_t e = std::min(path.find('\\', p), path.size());
        if (e > p) v.push_back(path.substr(p, e - p));
        p = e + 1;
    }
    return v;
}
RegKey* child(RegKey& k, std::string_view name) {
    for (auto& c : k.kids) if (text::icmp(c->name, name) == 0) return c.get();
    return nullptr;
}
RegKey* find(RegKey& root, std::string_view path) {
    RegKey* k = &root;
    for (std::string_view n : split(path)) if (!(k = child(*k, n))) return nullptr;
    return k;
}
RegKey& make(RegKey& root, std::string_view path) {
    RegKey* k = &root;
    for (std::string_view n : split(path)) {
        RegKey* c = child(*k, n);
        if (!c) {
            k->kids.push_back(std::make_unique<RegKey>());
            c = k->kids.back().get();
            c->name = n;
        }
        k = c;
    }
    return *k;
}

// ---- file format ---------------------------------------------------------------------------------
// Control characters would break the line structure: they are written as 01h followed by a letter.
void escape(std::string& out, std::string_view s) {
    for (char c : s) {
        if (u8(c) < 0x20) { out += '\x01'; out += char(c + 0x40); }
        else out += c;
    }
}
std::string unescape(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\x01' && i + 1 < s.size()) out += char(s[++i] - 0x40);
        else out += s[i];
    }
    return out;
}
void serialize(const RegKey& k, const std::string& path, std::string& out) {
    for (const auto& c : k.kids) {
        std::string p = path;
        p += '\\';
        escape(p, c->name);
        // Keys that only group others are implied by their children.
        if (c->hasValue || c->kids.empty()) {
            out += p;
            if (c->hasValue) { out += '\t'; escape(out, c->value); }
            out += "\r\n";
        }
        serialize(*c, p, out);
    }
}

// ---- persistence ---------------------------------------------------------------------------------
std::string hostPath() {
    auto h = vfs::toHost(vfs::windowsDir() + "\\REG.DAT");
    return h ? *h : std::string();
}
bool stampOf(const std::string& path, Stamp& s) {
    struct stat st;
    if (path.empty() || stat(path.c_str(), &st) != 0) return false;
    s.ino = st.st_ino; s.size = st.st_size; s.mtime = st.st_mtimespec;
    return true;
}
bool readFile(const std::string& path, std::string& out) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[16384];
    ssize_t n;
    while ((n = ::read(fd, buf, sizeof buf)) > 0) out.append(buf, size_t(n));
    ::close(fd);
    return n == 0;
}
// False when the file is there but cannot be read. What this process knows must not replace it then.
bool refresh() {
    const std::string path = hostPath();
    Stamp s;
    const bool there = stampOf(path, s);
    if (g_loaded && (!there || s == g_stamp)) return true;
    if (!there) { regSeed(g_root); g_loaded = true; return true; }
    std::string content;
    RegKey fresh;
    if (!readFile(path, content)) {
        WARN("shell", "REG.DAT cannot be read");
        if (!g_loaded) regSeed(g_root);
        g_loaded = true;
        return false;
    }
    if (regParse(content, fresh)) {
        g_root = std::move(fresh);
    } else {
        // Probably copied from a real Windows installation. Keep it for the user and start over.
        WARN("shell", "REG.DAT is not in MacWin3 format; kept as REG.OLD");
        rename(path.c_str(), (path.substr(0, path.rfind('/') + 1) + "REG.OLD").c_str());
        vfs::changed(path.substr(0, path.rfind('/')));
        g_root = RegKey{};
        regSeed(g_root);
    }
    g_stamp = s;
    g_loaded = true;
    return true;
}
bool save() {
    const std::string path = hostPath();
    if (path.empty()) return false;
    const std::string dir = path.substr(0, path.rfind('/')), tmp = path + "." + std::to_string(getpid());
    const std::string content = regSerialize(g_root);
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    bool ok = true;
    for (size_t done = 0; ok && done < content.size();) {
        ssize_t n = ::write(fd, content.data() + done, content.size() - done);
        if (n <= 0) ok = false; else done += size_t(n);
    }
    ok = ::close(fd) == 0 && ok;
    ok = ok && rename(tmp.c_str(), path.c_str()) == 0;
    if (!ok) { unlink(tmp.c_str()); return false; }
    stampOf(path, g_stamp);
    vfs::changed(dir);
    return true;
}
// Runs a modification with the file locked against other MacWin3 processes. change returns false when
// there was nothing to do.
u32 modify(const std::function<bool()>& change) {
    const std::string path = hostPath();
    vfs::FolderLock lock(path.substr(0, path.rfind('/')));
    const bool readable = refresh();
    return !change() || (readable && save()) ? u32(ERROR_SUCCESS) : u32(ERROR_CANTWRITE);
}

// ---- API -----------------------------------------------------------------------------------------
bool isRoot(u32 h) { return !h || h == HKEY_CLASSES_ROOT || h == kWin32ClassesRoot; }
// SHELL accepts neither empty components (leading, trailing or doubled backslash) nor blanks in key names.
bool goodPath(const std::string& s) {
    if (s.empty()) return true;
    if (s.front() == '\\' || s.back() == '\\' || s.find("\\\\") != std::string::npos) return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return u8(c) > ' '; });
}
// Full path of (hKey, subkey); nullopt for a handle that is not open or a malformed name.
std::optional<std::string> resolve(u32 h, FarPtr sub) {
    std::string base;
    if (!isRoot(h)) {
        auto it = g_open.find(h);
        if (it == g_open.end()) return std::nullopt;
        base = it->second;
    }
    std::string s = sub ? mem::str(sub) : std::string();
    if (!goodPath(s)) return std::nullopt;
    if (base.empty()) return s;
    return s.empty() ? base : base + "\\" + s;
}
bool goodString(FarPtr p) { return !p || (p.sel() && mem::valid(p)); }

u32 openKey(u32 h, FarPtr sub, FarPtr out, bool create) {
    if (!goodString(sub) || !mem::valid(out, 4, true)) return ERROR_INVALID_PARAMETER;
    mem::wr32(out, 0);
    auto path = resolve(h, sub);
    if (!path) return ERROR_BADKEY;
    if (create) {
        u32 e = modify([&] { if (find(g_root, *path)) return false; make(g_root, *path); return true; });
        if (e) return e;
    } else {
        refresh();
        if (!find(g_root, *path)) return ERROR_BADKEY;
    }
    if (split(*path).empty()) { mem::wr32(out, HKEY_CLASSES_ROOT); return ERROR_SUCCESS; }
    while (isRoot(g_nextHandle) || g_open.count(g_nextHandle) || !g_nextHandle) g_nextHandle++;
    g_open[g_nextHandle] = *path;
    mem::wr32(out, g_nextHandle++);
    return ERROR_SUCCESS;
}
u32 RegOpenKey(u32 h, FarPtr sub, FarPtr out) { return openKey(h, sub, out, false); }
u32 RegCreateKey(u32 h, FarPtr sub, FarPtr out) { return openKey(h, sub, out, true); }
u32 RegCloseKey(u32 h) { if (!isRoot(h)) g_open.erase(h); return ERROR_SUCCESS; }

u32 RegDeleteKey(u32 h, FarPtr sub) {
    if (!goodString(sub)) return ERROR_INVALID_PARAMETER;
    auto path = resolve(h, sub);
    if (!path) return ERROR_BADKEY;
    if (!sub || split(mem::str(sub)).empty()) return ERROR_BADKEY;      // a key cannot delete itself
    bool found = false;
    u32 e = modify([&] {
        const std::string& p = *path;
        size_t s = p.rfind('\\');
        RegKey* parent = s == std::string::npos ? &g_root : find(g_root, p.substr(0, s));
        RegKey* k = parent ? child(*parent, s == std::string::npos ? p : p.substr(s + 1)) : nullptr;
        if (!k) return false;
        found = true;
        std::erase_if(parent->kids, [&](const auto& c) { return c.get() == k; });
        return true;
    });
    return found ? e : u32(ERROR_BADKEY);
}

u32 RegSetValue(u32 h, FarPtr sub, u32 type, FarPtr value, u32) {
    if (!goodString(sub) || type != REG_SZ || !goodString(value)) return ERROR_INVALID_PARAMETER;
    auto path = resolve(h, sub);
    if (!path) return ERROR_BADKEY;
    const std::string v = value ? mem::str(value) : std::string();
    return modify([&] {
        RegKey* k = find(g_root, *path);
        if (k && k->hasValue && k->value == v) return false;
        if (!k) k = &make(g_root, *path);
        k->value = v;
        k->hasValue = true;
        return true;
    });
}

u32 RegQueryValue(u32 h, FarPtr sub, FarPtr out, FarPtr lpcb) {
    if (!goodString(sub) || !mem::valid(lpcb, 4, true)) return ERROR_INVALID_PARAMETER;
    auto path = resolve(h, sub);
    if (!path) return ERROR_BADKEY;
    refresh();
    RegKey* k = find(g_root, *path);
    if (!k) return ERROR_BADKEY;
    const u32 need = u32(k->value.size() + 1);
    if (!out) { mem::wr32(lpcb, need); return ERROR_SUCCESS; }
    // The count is a LONG; programs that forgot to set it pass garbage.
    const u32 cap = s32(mem::rd32(lpcb)) < 0 ? 0 : guest::room(out, mem::rd32(lpcb));
    // SHELL cuts the text to fit and calls that a success; the count says how much arrived.
    if (cap) mem::putStr(out, k->value, cap);
    mem::wr32(lpcb, cap ? std::min(cap, need) : need);
    return ERROR_SUCCESS;
}

// The newest key comes first, and long names are cut without an error, as in Windows 3.1.
u32 RegEnumKey(u32 h, u32 index, FarPtr out, u32 cb) {
    if (cb && !mem::valid(out, 1, true)) return ERROR_INVALID_PARAMETER;
    auto path = resolve(h, {});
    if (!path) return ERROR_BADKEY;
    refresh();
    RegKey* k = find(g_root, *path);
    if (!k || index >= k->kids.size()) return ERROR_BADKEY;
    if (const u32 cap = cb ? guest::room(out, cb) : 0) mem::putStr(out, k->kids[k->kids.size() - 1 - index]->name, cap);
    return ERROR_SUCCESS;
}
}  // namespace

// ---- shared with other modules ----------------------------------------------------------------------
std::string regSerialize(const RegKey& root) {
    std::string out(kMagic);
    out += "\r\n";
    serialize(root, "", out);
    return out;
}
bool regParse(std::string_view t, RegKey& root) {
    bool first = true;
    for (size_t p = 0; p < t.size() || first;) {
        size_t e = std::min(t.find('\n', p), t.size());
        std::string_view line = t.substr(p, e - p);
        p = e + 1;
        while (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (first) { if (line != kMagic) return false; first = false; continue; }
        if (line.empty() || line[0] != '\\') continue;
        size_t tab = line.find('\t');
        RegKey& k = make(root, unescape(line.substr(0, tab)));
        if (tab != std::string_view::npos) { k.value = unescape(line.substr(tab + 1)); k.hasValue = true; }
    }
    return true;
}
void regSeed(RegKey& root) {
    struct Assoc { const char *exts, *cls, *title, *open, *print; };
    // The names PBrush, SoundRec, MPlayer and cardfile and their titles are known to programs: OLE objects in documents
    // carry them, and "Insert Object" lists them. The other classes are ours; programs find them through the extension.
    static constexpr Assoc kAssoc[] = {
        {".txt .ini", "PlainText", "Plain text", "notepad.exe %1", "notepad.exe /p %1"},
        {".wri", "WriteText", "Formatted text", "write.exe %1", "write.exe /p %1"},
        {".bmp .pcx .msp", "PBrush", "Paintbrush Picture", "pbrush.exe %1", "pbrush.exe /p %1"},
        {".crd", "cardfile", "Index cards", "cardfile.exe %1", "cardfile.exe /p %1"},
        {".cal", "Appointments", "Appointments", "calendar.exe %1", "calendar.exe /p %1"},
        {".trm", "Connection", "Connection for Terminal", "terminal.exe %1", nullptr},
        {".rec", "RecordedInput", "Recorded input", "recorder.exe %1", nullptr},
        {".hlp", "HelpBook", "Help book", "winhelp.exe %1", nullptr},
        {".wav", "SoundRec", "Sound", "soundrec.exe %1", nullptr},
        {".mid .rmi", "MPlayer", "Media Clip", "mplayer.exe %1", nullptr},
        {".reg", "regedit", "Entries for the registry", "regedit.exe %1", nullptr},
    };
    auto set = [&](const std::string& path, std::string_view v) { RegKey& k = make(root, path); k.value = v; k.hasValue = true; };
    // Object classes for OLE 1.0, as Windows Setup registers them.
    struct Server { const char *cls, *title, *server, *verb0, *verb1; };
    static constexpr Server kServers[] = {
        {"PBrush", "Paintbrush Picture", "pbrush.exe", "Edit", nullptr},
        {"SoundRec", "Sound", "soundrec.exe", "Play", "Edit"},
        {"Package", "Package", "packager.exe", "Activate Contents", "Edit Package"},
    };
    for (const Server& c : kServers) {
        const std::string base = std::string(c.cls) + "\\protocol\\StdFileEditing";
        set(c.cls, c.title);
        set(base + "\\server", c.server);
        set(base + "\\verb\\0", c.verb0);
        if (c.verb1) set(base + "\\verb\\1", c.verb1);
    }
    for (const Assoc& a : kAssoc) {
        for (std::string_view e = a.exts; !e.empty();) {
            size_t s = std::min(e.find(' '), e.size());
            set(std::string(e.substr(0, s)), a.cls);
            e.remove_prefix(std::min(s + 1, e.size()));
        }
        set(a.cls, a.title);
        set(std::string(a.cls) + "\\shell\\open\\command", a.open);
        if (a.print) set(std::string(a.cls) + "\\shell\\print\\command", a.print);
    }
}

std::vector<std::pair<std::string, std::string>> parseRegFile(std::string_view t) {
    std::vector<std::pair<std::string, std::string>> out;
    constexpr std::string_view kRoot = "HKEY_CLASSES_ROOT";
    auto trim = [](std::string_view s) {
        while (!s.empty() && u8(s.front()) <= ' ') s.remove_prefix(1);
        while (!s.empty() && u8(s.back()) <= ' ') s.remove_suffix(1);
        return s;
    };
    bool first = true;
    for (size_t p = 0; p < t.size();) {
        size_t e = std::min(t.find('\n', p), t.size());
        std::string_view line = trim(t.substr(p, e - p));
        p = e + 1;
        if (line.empty()) continue;
        if (first) { if (text::icmp(line, "REGEDIT") != 0) return out; first = false; continue; }
        if (text::icmp(line.substr(0, kRoot.size()), kRoot) != 0) continue;      // comment
        line.remove_prefix(kRoot.size());
        size_t eq = line.find('=');
        std::string_view key = trim(line.substr(0, eq)), value = eq == std::string_view::npos ? std::string_view() : trim(line.substr(eq + 1));
        while (!key.empty() && key.front() == '\\') key.remove_prefix(1);
        if (!key.empty()) out.emplace_back(key, value);
    }
    return out;
}

std::optional<std::string> regValue(std::string_view path) {
    refresh();
    RegKey* k = find(g_root, path);
    if (!k) return std::nullopt;
    return k->value;
}
std::vector<std::string> regKeys(std::string_view path) {
    refresh();
    std::vector<std::string> v;
    if (RegKey* k = find(g_root, path)) for (auto& c : k->kids) v.push_back(c->name);
    return v;
}
bool regSet(std::string_view path, std::string_view value) {
    return modify([&] {
        RegKey& k = make(g_root, path);
        if (k.hasValue && k.value == value) return false;
        k.value = value;
        k.hasValue = true;
        return true;
    }) == ERROR_SUCCESS;
}
bool regDelete(std::string_view path) {
    std::string p(path);
    size_t s = p.rfind('\\');
    bool found = false;
    u32 e = modify([&] {
        RegKey* parent = s == std::string::npos ? &g_root : find(g_root, p.substr(0, s));
        RegKey* k = parent ? child(*parent, s == std::string::npos ? p : p.substr(s + 1)) : nullptr;
        if (!k) return false;
        found = true;
        std::erase_if(parent->kids, [&](const auto& c) { return c.get() == k; });
        return true;
    });
    return found && e == ERROR_SUCCESS;
}

void registerRegApi(api::ModuleDef& m) {
    m.fn(1, "REGOPENKEY", &RegOpenKey);
    m.fn(2, "REGCREATEKEY", &RegCreateKey);
    m.fn(3, "REGCLOSEKEY", &RegCloseKey);
    m.fn(4, "REGDELETEKEY", &RegDeleteKey);
    m.fn(5, "REGSETVALUE", &RegSetValue);
    m.fn(6, "REGQUERYVALUE", &RegQueryValue);
    m.fn(7, "REGENUMKEY", &RegEnumKey);
}
}  // namespace shell
