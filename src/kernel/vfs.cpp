// DOS drives, path translation and stable 8.3 names on top of the Mac file system.
//
// Every host directory that is looked at gets a cached listing (validated by its modification time).
// Names that are not legal DOS names receive an alias such as MYLETT~1.TXT. An alias handed out once belongs to
// its long name for the life of the process, even when the file is deleted or renamed: Windows programs save by
// deleting or renaming the old file and creating it again under its DOS name, and the user must get the original
// long name back. Aliases that were used to reach a file are also kept in a table in the container: programs store
// such paths in their recent-file lists, and two apps must not mean different files by the same path.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

#include "common/log.h"
#include "kernel/dosfs.h"
#include "kernel/hostinfo.h"

namespace vfs {
namespace {

constexpr size_t kMaxComfortablePath = 63;     // many programs have 64 bytes for a path with the zero behind it
constexpr size_t kMaxCachedDirs = 512;
constexpr size_t kMaxReserved = 20000;
constexpr const char* kSettings = "MACWIN3.INI";
constexpr const char* kTableName = "/.macwin3-names";      // in the container; the dot hides it from programs

struct DirKey {
    dev_t dev = 0;
    ino_t ino = 0;
    auto operator<=>(const DirKey&) const = default;
};
struct DEntry {
    std::string host;       // bytes as stored on disk
    std::string nfc;        // composed UTF-8, for comparisons
    std::string key;        // equal for spellings of one file; in small letters, except on case-sensitive volumes
    std::string up;         // upper-case cp1252 long name, with '?' for letters that Windows does not have
    std::string dos;        // 8.3 alias
    ino_t ino = 0;
    bool exact = true;      // no letter was lost in up
    bool link = false;
    bool noted = false;     // a program here has got a path with the alias, or has used one
    bool shown = false;     // the alias was in a list for a program
    // Is the alias the name itself?
    bool plain() const { return plain(dos); }
    bool plain(const std::string& alias) const { return exact && alias == up; }
};
// Which long names the first eight characters of the aliases stand for. Names that differ only in the extension
// share them, all others do not, so a program that turns MYLETT~1.TXT into MYLETT~1.BAK means the same document.
struct Bases {
    std::unordered_map<std::string, std::string> owner, of;     // alias -> name, name -> alias; without extensions
};
struct Dir {
    DirKey key;
    timespec mtime{};
    bool readable = false;
    bool stale = false;
    std::vector<DEntry> entries;                 // sorted by host name
    std::unordered_map<std::string, int> byDos, byLong, byKey;
    Bases bases;
    u64 lastUse = 0;
};
// Names a folder does not have any more, or not yet, with the aliases that belong to them.
struct Reserved {
    std::map<std::string, std::string> leaf;                    // alias -> host leaf name
    std::unordered_map<std::string, std::string> alias;         // DEntry::key -> alias
    std::set<std::string> used;                                 // aliases a program here has a path with
    std::set<std::string> chosen;                               // of those: for files that are yet to be made
    Bases bases;
};
struct Drive {
    std::string root, real;     // as mounted, and with symbolic links resolved
    bool automatic = false;     // mounted by toDos for a deep folder
    bool used = false;          // automatic drive referenced in this session
};

std::recursive_mutex& g_mu = mutex();
Drive g_drives[26];
std::map<DirKey, Dir> g_dirs;
std::map<DirKey, Reserved> g_reserved;
std::map<dev_t, bool> g_caseSensitive;
std::string g_container;
u64 g_useClock = 0;

std::string join(const std::string& dir, const std::string& leaf) { return dir == "/" ? "/" + leaf : dir + "/" + leaf; }

bool ascii(std::string_view s) { return std::all_of(s.begin(), s.end(), [](char c) { return u8(c) < 0x80; }); }

// macOS stores what it was given, and many programs hand over decomposed accents.
std::string compose(const std::string& s) { return ascii(s) ? s : hostinfo::composeUtf8(s); }
std::string upperName(const std::string& nfc) { return text::upperStr(text::fromUtf8(nfc)); }
std::string nameKey(const std::string& nfc) {
    if (!ascii(nfc)) return hostinfo::lowerUtf8(nfc);
    std::string o = nfc;
    for (char& c : o) c = char(tolower(u8(c)));
    return o;
}
DEntry describe(const std::string& leaf, dev_t volume) {
    DEntry e;
    e.host = leaf;
    e.nfc = compose(leaf);
    auto s = g_caseSensitive.find(volume);
    e.key = s != g_caseSensitive.end() && s->second ? e.nfc : nameKey(e.nfc);
    const std::string ansi = text::fromUtf8(e.nfc);
    e.up = text::upperStr(ansi);
    e.exact = ascii(e.nfc) || text::toUtf8(ansi) == e.nfc;
    return e;
}

bool isDevice(std::string_view base) {
    static const char* const kNames[] = {"NUL", "CON", "AUX", "PRN", "CLOCK$", "COM1", "COM2", "COM3", "COM4",
                                         "LPT1", "LPT2", "LPT3", "LPT4"};
    return std::any_of(std::begin(kNames), std::end(kNames), [&](const char* n) { return base == n; });
}
bool legalChar(u8 c) {
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= '0' && c <= '9') return true;
    if (c < 0x80) return c && std::strchr("$%'-_@~`!(){}^#&", c);
    // Accented letters must survive the trip through the OEM character set used by INT 21h.
    std::string one(1, char(c));
    std::string oem = text::ansiToOem(one);
    return oem != "_" && text::upperStr(text::oemToAnsi(oem)) == one;
}

// ASCII letter for an accented cp1252 character; aliases are plain ASCII so that every program copes.
char foldAccent(u8 c) {
    static const char kFold[] = "AAAAAAACEEEEIIIIDNOOOOOXOUUUUYTSAAAAAAACEEEEIIIIDNOOOOO_OUUUUYTY";
    if (c >= 0xC0) return kFold[c - 0xC0];
    switch (c) {
        case 0x8A: case 0x9A: return 'S';
        case 0x8C: case 0x9C: return 'O';
        case 0x8E: case 0x9E: return 'Z';
        case 0x9F: return 'Y';
        case 0x83: return 'F';
        default: return '_';
    }
}
// Base and extension an alias is built from: "My long letter.text" -> "MYLONG", "TEX".
std::pair<std::string, std::string> aliasStem(const std::string& up) {
    size_t start = up.find_first_not_of(". ");
    std::string name = start == std::string::npos ? "" : up.substr(start);
    size_t dot = name.rfind('.');
    std::string base = name.substr(0, dot), ext = dot == std::string::npos ? "" : name.substr(dot + 1);
    auto clean = [](const std::string& s, size_t cap) {
        std::string o;
        for (u8 c : s) {
            if (c == ' ' || c == '.') continue;
            if (o.size() == cap) break;
            if (c >= 0x80) o += foldAccent(c);
            else o += legalChar(c) && c != '~' ? char(c) : '_';
        }
        return o;
    };
    base = clean(base, 6);
    if (base.empty()) base = "FILE";
    return {base, clean(ext, 3)};
}
std::string numbered(const std::pair<std::string, std::string>& stem, int n) {
    std::string tail = "~" + std::to_string(n);
    std::string s = stem.first.substr(0, 8 - tail.size()) + tail;
    return stem.second.empty() ? s : s + "." + stem.second;
}

u64 birthTime(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return ~0ull;
    return u64(st.st_birthtimespec.tv_sec) * 1000000000ull + u64(st.st_birthtimespec.tv_nsec);
}

std::string baseOf(const std::string& dos) { return dos.substr(0, dos.find('.')); }
// The part of a name that aliasStem makes the first eight characters from.
std::string longBase(const std::string& key) {
    size_t start = key.find_first_not_of(". ");
    if (start == std::string::npos) return key;
    size_t dot = key.rfind('.');
    return dot == std::string::npos || dot < start ? key : key.substr(0, dot);
}
void claimBase(Bases& b, const std::string& dos, const std::string& key, bool plain) {
    const std::string base = baseOf(dos), name = longBase(key);
    if (base.find('~') == std::string::npos) return;
    b.owner.emplace(base, name);
    if (!plain) b.of.emplace(name, base);
}

const std::string* reservedLeaf(const DirKey& k, const std::string& dos) {
    auto d = g_reserved.find(k);
    if (d == g_reserved.end()) return nullptr;
    auto it = d->second.leaf.find(dos);
    return it == d->second.leaf.end() ? nullptr : &it->second;
}
std::string reservedAlias(const DirKey& k, const std::string& key) {
    auto d = g_reserved.find(k);
    if (d == g_reserved.end()) return {};
    auto it = d->second.alias.find(key);
    return it == d->second.alias.end() ? std::string() : it->second;
}
void reserve(const DirKey& k, const std::string& dos, const std::string& leaf, bool used) {
    Reserved& r = g_reserved[k];
    if (r.leaf.size() > kMaxReserved) r = Reserved{};
    if (used) r.used.insert(dos);
    const DEntry e = describe(leaf, k.dev);
    r.leaf[dos] = leaf;
    r.alias[e.key] = dos;
    claimBase(r.bases, dos, e.key, e.exact && e.up == dos);
}
// The alias is about to get another name.
void release(const DirKey& k, const std::string& dos) {
    const std::string* leaf = reservedLeaf(k, dos);
    if (!leaf) return;
    Reserved& r = g_reserved[k];
    if (auto a = r.alias.find(describe(*leaf, k.dev).key); a != r.alias.end() && a->second == dos) r.alias.erase(a);
    r.leaf.erase(dos);
}
// Does the alias belong to another name, although no file has it now?
bool reservedForOther(const DirKey& k, const std::string& dos, const std::string& key) {
    const std::string* r = reservedLeaf(k, dos);
    return r && describe(*r, k.dev).key != key;
}

// The alias for a name that has none, with the smallest number from num on that is free.
std::string freeAlias(const Dir& d, const DEntry& e, int& num) {
    const auto stem = aliasStem(e.up);
    const std::string name = longBase(e.key);
    auto reserved = g_reserved.find(d.key);
    const Bases* all[] = {&d.bases, reserved == g_reserved.end() ? nullptr : &reserved->second.bases};
    auto ok = [&](const std::string& dos) {
        if (d.byDos.count(dos) || reservedForOther(d.key, dos, e.key)) return false;
        for (const Bases* b : all) if (b) if (auto o = b->owner.find(baseOf(dos)); o != b->owner.end() && o->second != name) return false;
        return true;
    };
    for (const Bases* b : all)
        if (b) if (auto o = b->of.find(name); o != b->of.end()) {
            const std::string dos = stem.second.empty() ? o->second : o->second + "." + stem.second;
            if (ok(dos)) return dos;
        }
    for (;; num++) if (std::string dos = numbered(stem, num); ok(dos)) return dos;
}

// ---- the table of short names --------------------------------------------------------------------
// One line per alias: folder TAB alias TAB long name. It only grows, until it is so long that the older half goes.
// All processes with this container share it. An alias gets a second line, which then counts, only when a program puts
// a document with another name in the place of one that is gone. A name can have several aliases, if two apps gave out
// different ones. Without the table (read-only container, full disk) everything else still works.
using Aliases = std::map<std::string, std::string>;             // alias -> host leaf name
struct Table {
    ino_t ino = 0;
    off_t parsed = 0;
    size_t lines = 0;
    std::unordered_map<std::string, Aliases> folders;
} g_table;
constexpr size_t kMaxTableLines = 20000;

std::string escaped(const std::string& s) {
    std::string o;
    char hex[4];
    for (char c : s) if (u8(c) < 0x20 || c == '%') { snprintf(hex, sizeof hex, "%%%02X", u8(c)); o += hex; } else o += c;
    return o;
}
std::string unescaped(std::string_view s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++)
        if (s[i] == '%' && i + 2 < s.size()) { o += char(strtol(std::string(s.substr(i + 1, 2)).c_str(), nullptr, 16)); i += 2; }
        else o += s[i];
    return o;
}
void readTable() {
    if (g_container.empty()) return;
    const int fd = ::open((g_container + kTableName).c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) == 0 && (st.st_ino != g_table.ino || st.st_size != g_table.parsed)) {
        if (st.st_ino != g_table.ino || st.st_size < g_table.parsed) { g_table = Table{}; g_table.ino = st.st_ino; }
        std::string text(size_t(st.st_size - g_table.parsed), 0);
        const ssize_t n = pread(fd, text.data(), text.size(), g_table.parsed);
        text.resize(n > 0 ? size_t(n) : 0);
        size_t at = 0;
        for (size_t e; (e = text.find('\n', at)) != std::string::npos; at = e + 1) {
            const std::string_view line = std::string_view(text).substr(at, e - at);
            const size_t t1 = line.find('\t'), t2 = t1 == std::string_view::npos ? t1 : line.find('\t', t1 + 1);
            if (t2 == std::string_view::npos) continue;
            g_table.folders[unescaped(line.substr(0, t1))][std::string(line.substr(t1 + 1, t2 - t1 - 1))] = unescaped(line.substr(t2 + 1));
            g_table.lines++;
        }
        g_table.parsed += off_t(at);
    }
    ::close(fd);
}
bool appendTo(int fd, const std::string& s) {
    size_t done = 0;
    while (done < s.size()) {
        const ssize_t n = ::write(fd, s.data() + done, s.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += size_t(n);
    }
    return true;
}
void shortenTable() {
    const std::string path = g_container + kTableName, tmp = path + ".new";
    std::string text;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        char buf[16384];
        for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
        fclose(f);
    }
    const size_t half = text.find('\n', text.size() / 2);
    if (half == std::string::npos) return;
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    const bool ok = appendTo(fd, text.substr(half + 1));
    if (::close(fd) != 0 || !ok || ::rename(tmp.c_str(), path.c_str()) != 0) unlink(tmp.c_str());
}
std::string real(const std::string& path) {
    char buf[PATH_MAX];
    return realpath(path.c_str(), buf) ? std::string(buf) : path;
}
// What the table says about a folder now, or null.
const Aliases* tableOf(const std::string& dir) {
    readTable();
    if (g_table.folders.empty()) return nullptr;
    auto f = g_table.folders.find(real(dir));
    return f == g_table.folders.end() ? nullptr : &f->second;
}
// Does the table give this alias to another name? Then another app, or an earlier session, has used it for that one.
bool taken(const Aliases* table, dev_t volume, const std::string& dos, const std::string& key) {
    if (!table) return false;
    auto t = table->find(dos);
    return t != table->end() && describe(t->second, volume).key != key;
}
// Enters an alias. False: the table gives it to another name; replace takes it away from that one.
bool record(const std::string& dir, const DirKey& k, const std::string& dos, const std::string& leaf, bool replace = false) {
    if (g_container.empty()) return true;
    const std::string key = describe(leaf, k.dev).key;
    enum State { Missing, Known, Taken };
    auto look = [&] {
        const Aliases* t = tableOf(dir);
        return !t || !t->count(dos) ? Missing : taken(t, k.dev, dos, key) ? Taken : Known;
    };
    State s = look();
    if (s == Known || (s == Taken && !replace)) return s == Known;
    FolderLock lock(g_container);
    s = look();
    if (s == Known || (s == Taken && !replace)) return s == Known;
    if (g_table.lines >= kMaxTableLines) shortenTable();
    const int fd = ::open((g_container + kTableName).c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return true;
    const off_t end = lseek(fd, 0, SEEK_END);
    // An app that was killed while it wrote can have left half a line.
    const std::string line = (end != g_table.parsed ? "\n" : "") + escaped(real(dir)) + "\t" + dos + "\t" + escaped(leaf) + "\n";
    if (!appendTo(fd, line) && ftruncate(fd, end) != 0) WARN("vfs", "cannot write the table of short names");
    ::close(fd);
    return true;
}
// Called when a path with this alias has been used, by a program or for one. False: another app uses the alias for
// another file.
bool note(const std::string& dir, const DirKey& k, DEntry& e) {
    if (!e.noted) e.noted = e.plain() || record(dir, k, e.dos, e.host);
    return e.noted;
}
// Reserves what the table knows about a folder and this process does not.
void importTable(const Dir& d, const Aliases* table) {
    if (!table) return;
    for (auto& [dos, leaf] : *table) {
        if (d.byDos.count(dos)) continue;
        const std::string key = describe(leaf, d.key.dev).key;
        if (reservedLeaf(d.key, dos)) {
            // Another app has put another document there. Whoever has the path here may still mean the old one.
            if (!reservedForOther(d.key, dos, key) || g_reserved[d.key].used.count(dos)) continue;
            release(d.key, dos);
        }
        const std::string had = reservedAlias(d.key, key);
        if (d.byLong.count(dos) && !d.byKey.count(key)) continue;    // gone, and now a file is really called so
        reserve(d.key, dos, leaf, false);
        if (!had.empty()) g_reserved[d.key].alias[key] = had;
    }
}

// ---- directories ---------------------------------------------------------------------------------
void assignAliases(Dir& d, const std::string& path, const Dir* old) {
    const int n = int(d.entries.size());
    auto entry = [&](int i) -> DEntry& { return d.entries[size_t(i)]; };
    auto take = [&](int i, const std::string& dos) {
        DEntry& e = entry(i);
        e.dos = dos;
        d.byDos.emplace(dos, i);
        claimBase(d.bases, dos, e.key, e.plain());
    };
    for (int i = 0; i < n; i++) {
        // Only complete names count: all names of six Russian letters are "??????" in Windows.
        if (entry(i).exact) d.byLong.emplace(entry(i).up, i);
        d.byKey.emplace(entry(i).key, i);
    }
    // Names that were there before keep their aliases, and so do names that disappeared: see the top of the file. Only
    // an alias that no program here has seen yet goes to the file that another app uses it for.
    const Aliases* table = tableOf(path);
    if (old) {
        std::unordered_map<std::string, int> now;
        for (int i = 0; i < n; i++) now.emplace(entry(i).host, i);
        auto lost = [&](const DEntry& e) { return !e.noted && !e.shown && !e.plain() && taken(table, d.key.dev, e.dos, e.key); };
        for (const DEntry& e : old->entries)
            if (auto it = now.find(e.host); it != now.end() && !lost(e)) {
                take(it->second, e.dos);
                entry(it->second).noted = e.noted;
                entry(it->second).shown = e.shown;
            }
        for (const DEntry& e : old->entries)
            if (!now.count(e.host) && e.dos != e.host && !d.byDos.count(e.dos) && !lost(e)) reserve(d.key, e.dos, e.host, e.noted);
    }
    importTable(d, table);
    for (int i = 0; i < n; i++)
        if (entry(i).dos.empty())
            if (std::string dos = reservedAlias(d.key, entry(i).key); !dos.empty() && !d.byDos.count(dos)) take(i, dos);
    std::map<std::string, std::vector<int>> open;       // first part of the stem -> entries without alias
    for (int i = 0; i < n; i++) {
        const DEntry& e = entry(i);
        if (!e.dos.empty()) continue;
        if (e.exact && valid83(e.up) && !d.byDos.count(e.up) && !reservedForOther(d.key, e.up, e.key)) take(i, e.up);
        else open[aliasStem(e.up).first].push_back(i);
    }
    for (auto& [stem, list] : open) {
        // Number by age, so that a file added later never steals the alias of an older one.
        if (list.size() > 1) {
            std::vector<std::pair<u64, int>> age;
            for (int i : list) age.emplace_back(birthTime(join(path, entry(i).host)), i);
            std::sort(age.begin(), age.end());
            for (size_t k = 0; k < list.size(); k++) list[k] = age[k].second;
        }
        int num = 1;
        for (int i : list) take(i, freeAlias(d, entry(i), num));
    }
    if (auto r = g_reserved.find(d.key); r != g_reserved.end()) std::erase_if(r->second.chosen, [&](const std::string& dos) { return d.byDos.count(dos) != 0; });
}

Dir* loadDir(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return nullptr;
    DirKey key{st.st_dev, st.st_ino};
    auto it = g_dirs.find(key);
    if (it != g_dirs.end()) {
        Dir& d = it->second;
        d.lastUse = ++g_useClock;
        bool same = d.mtime.tv_sec == st.st_mtimespec.tv_sec && d.mtime.tv_nsec == st.st_mtimespec.tv_nsec;
        // File systems with one or two second time stamps can change again without a new mtime.
        bool coarse = st.st_mtimespec.tv_nsec == 0 && time(nullptr) - st.st_mtimespec.tv_sec < 4;
        if (same && !coarse && !d.stale) return &d;
    }
    if (!g_caseSensitive.count(key.dev)) g_caseSensitive[key.dev] = pathconf(path.c_str(), _PC_CASE_SENSITIVE) == 1;
    Dir fresh;
    fresh.key = key;
    fresh.mtime = st.st_mtimespec;
    fresh.lastUse = ++g_useClock;
    fresh.stale = true;            // what cannot be read now may be readable the next time
    if (DIR* dp = opendir(path.c_str())) {
        fresh.readable = true;
        dirent* de;
        while (errno = 0, de = readdir(dp)) {
            if (de->d_name[0] == '.' || !strcmp(de->d_name, "Icon\r")) continue;
            DEntry e = describe(de->d_name, key.dev);
            e.ino = de->d_ino;
            struct stat self;
            e.link = de->d_type == DT_LNK || (de->d_type == DT_UNKNOWN && lstat(join(path, e.host).c_str(), &self) == 0 && S_ISLNK(self.st_mode));
            fresh.entries.push_back(std::move(e));
        }
        fresh.stale = errno != 0;
        closedir(dp);
        std::sort(fresh.entries.begin(), fresh.entries.end(), [](const DEntry& a, const DEntry& b) { return a.host < b.host; });
    }
    const Dir* old = it != g_dirs.end() ? &it->second : nullptr;
    assignAliases(fresh, path, old);
    if (g_dirs.size() > kMaxCachedDirs && !old) {
        auto victim = std::min_element(g_dirs.begin(), g_dirs.end(), [](auto& a, auto& b) { return a.second.lastUse < b.second.lastUse; });
        // Its aliases must stay valid: a program may still hold such a path.
        for (const DEntry& e : victim->second.entries) if (!e.plain()) reserve(victim->first, e.dos, e.host, e.noted);
        g_dirs.erase(victim);
    }
    Dir& slot = g_dirs[key];
    slot = std::move(fresh);
    return &slot;
}

struct Found { bool exists = false; std::string host, dos; int index = -1; };

bool present(const std::string& path) { struct stat st; return lstat(path.c_str(), &st) == 0; }

// Looks a component up by 8.3 name, by long name, and finally the way DOS would after cutting it to 8.3.
Found lookup(const std::string& dirPath, Dir& d, const std::string& comp) {
    std::string up = text::upperStr(comp);
    auto hit = [&](int i) { return Found{true, d.entries[size_t(i)].host, d.entries[size_t(i)].dos, i}; };
    if (auto it = d.byDos.find(up); it != d.byDos.end()) return hit(it->second);
    // Before the long names: a file that is really called MYLETT~1.TXT may have been put here since.
    if (const std::string* r = reservedLeaf(d.key, up)) return {present(join(dirPath, *r)), *r, up, -1};
    if (auto it = d.byLong.find(up); it != d.byLong.end()) return hit(it->second);
    std::string cut = truncate83(up);
    if (cut != up)
        if (auto it = d.byDos.find(cut); it != d.byDos.end()) return hit(it->second);
    if (const std::string* r = reservedLeaf(d.key, cut)) return {present(join(dirPath, *r)), *r, cut, -1};
    if (!d.readable && valid83(cut)) {
        // Listing refused (macOS privacy protection), but the item itself may be accessible.
        std::string leaf = text::toUtf8(comp);
        if (present(join(dirPath, leaf))) return {true, leaf, cut, -1};
    }
    return {false, {}, cut, -1};
}

// Name on disk for a new file. A sibling of an aliased file inherits the long name, so that a backup of
// "My letter.txt" shows up as "My letter.bak" and not as MYLETT~1.BAK.
std::string creationName(Dir& d, const std::string& comp, const std::string& dos) {
    if (dos.find('~') != std::string::npos) {
        const std::string base = baseOf(dos), ext = dos.size() > base.size() ? dos.substr(base.size() + 1) : "";
        std::string longLeaf;
        bool one = true;           // two different names for these eight characters: then it is nobody's sibling
        auto look = [&](const std::string& alias, const DEntry& e) {
            if (baseOf(alias) != base || (e.exact && e.up == alias)) return;
            if (longLeaf.empty()) longLeaf = e.host;
            else if (longBase(describe(longLeaf, d.key.dev).key) != longBase(e.key)) one = false;
        };
        for (const DEntry& e : d.entries) look(e.dos, e);
        if (longLeaf.empty())
            if (auto r = g_reserved.find(d.key); r != g_reserved.end())
                for (auto& [alias, leaf] : r->second.leaf) if (baseOf(alias) == base) look(alias, describe(leaf, d.key.dev));
        if (one && !longLeaf.empty() && std::all_of(ext.begin(), ext.end(), [](u8 c) { return isalnum(c); })) {
            size_t dot = longLeaf.rfind('.');
            std::string leaf = longLeaf.substr(0, dot == 0 ? std::string::npos : dot);
            if (!ext.empty()) { leaf += '.'; for (char c : ext) leaf += char(tolower(u8(c))); }
            if (!d.byKey.count(describe(leaf, d.key.dev).key) && leaf.size() <= std::max<size_t>(longLeaf.size(), NAME_MAX)) { reserve(d.key, dos, leaf, false); return leaf; }
        }
    }
    std::string typed = text::upperStr(comp) == dos ? comp : dos;
    std::string leaf = text::toUtf8(typed);
    if (typed != dos) reserve(d.key, dos, leaf, false);
    return leaf;
}

struct Parsed { bool ok = false; int drive = -1; std::vector<std::string> comps; };

Parsed parse(std::string_view in) {
    Parsed p;
    size_t a = 0, b = in.size();
    while (a < b && u8(in[a]) <= ' ') a++;
    while (b > a && u8(in[b - 1]) <= ' ') b--;
    in = in.substr(a, b - a);
    Task* t = sched::cur();
    auto slash = [](char c) { return c == '\\' || c == '/'; };
    if (in.size() >= 2 && slash(in[0]) && slash(in[1])) return p;     // UNC: no network provider
    int drive = t ? t->curDrive : 2;
    if (in.size() >= 2 && in[1] == ':') {
        u8 c = text::upper(u8(in[0]));
        if (c < 'A' || c > 'Z') return p;
        drive = c - 'A';
        in.remove_prefix(2);
    }
    p.drive = drive;
    auto add = [&](std::string_view s) {
        while (!s.empty()) {
            size_t n = 0;
            while (n < s.size() && !slash(s[n])) n++;
            std::string_view c = s.substr(0, n);
            s.remove_prefix(std::min(n + 1, s.size()));
            if (c.empty() || c == ".") continue;
            if (c.find_first_not_of('.') == std::string_view::npos) {
                for (size_t up = 1; up < c.size() && !p.comps.empty(); up++) p.comps.pop_back();
                continue;
            }
            while (!c.empty() && (c.back() == '.' || c.back() == ' ')) c.remove_suffix(1);
            if (!c.empty()) p.comps.emplace_back(c);
        }
    };
    if (in.empty() || !slash(in[0])) {
        static const std::string none;
        const std::string& cwd = t && drive < 26 ? t->curDir[drive] : none;
        add(cwd);
    }
    add(in);
    p.ok = true;
    return p;
}

std::string cleanHost(const std::string& in) {
    std::string path = in;
    if (path.empty()) return "/";
    if (path[0] != '/') {
        char cwd[PATH_MAX];
        path = (getcwd(cwd, sizeof cwd) ? std::string(cwd) : std::string()) + "/" + path;
    }
    std::vector<std::string> parts;
    for (size_t i = 0; i < path.size();) {
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        std::string c = path.substr(i, j - i);
        i = j + 1;
        if (c.empty() || c == ".") continue;
        if (c == "..") { if (!parts.empty()) parts.pop_back(); }
        else parts.push_back(c);
    }
    std::string o;
    for (auto& c : parts) o += "/" + c;
    return o.empty() ? "/" : o;
}
// Resolves links in the part of the path that exists.
std::string realPartial(const std::string& path) {
    char buf[PATH_MAX];
    if (realpath(path.c_str(), buf)) return buf;
    size_t s = path.rfind('/');
    if (s == std::string::npos || s == 0) return path;
    return join(realPartial(path.substr(0, s)), path.substr(s + 1));
}
bool below(const std::string& path, const std::string& root, std::string& rel) {
    if (root == "/") { rel = path.substr(1); return true; }
    if (path.size() < root.size() || strncasecmp(path.c_str(), root.c_str(), root.size()) != 0) return false;
    if (path.size() > root.size() && path[root.size()] != '/') return false;
    if (path.compare(0, root.size(), root) != 0) {         // some volumes tell "Letters" from "letters"
        struct stat a, b;
        if (stat(path.substr(0, root.size()).c_str(), &a) != 0 || stat(root.c_str(), &b) != 0 || a.st_ino != b.st_ino || a.st_dev != b.st_dev) return false;
    }
    rel = path.size() > root.size() ? path.substr(root.size() + 1) : std::string();
    return true;
}

// The listed file a name on the Mac means, or -1. Whether two spellings are one file is for the file system to say:
// it depends on the volume, and a wrong guess would save one document over another.
int findEntry(const std::string& dir, const Dir& d, const DEntry& e) {
    for (size_t i = 0; i < d.entries.size(); i++) if (d.entries[i].nfc == e.nfc) return int(i);
    struct stat st;
    if (lstat(join(dir, e.host).c_str(), &st) != 0) return -1;
    int hit = -1;
    for (size_t i = 0; i < d.entries.size(); i++)
        if (d.entries[i].ino == st.st_ino && (hit < 0 || d.entries[i].key == e.key)) hit = int(i);
    if (hit >= 0) return hit;
    // Listings of mount points and of some network volumes have other numbers than the files.
    struct stat listed;
    auto it = d.byKey.find(e.key);
    const bool same = it != d.byKey.end() && lstat(join(dir, d.entries[size_t(it->second)].host).c_str(), &listed) == 0 &&
                      listed.st_ino == st.st_ino && listed.st_dev == st.st_dev;
    return same ? it->second : -1;
}
std::string aliasFor(const std::string& dir, Dir& d, const std::string& leaf) {
    const DEntry e = describe(leaf, d.key.dev);
    int i = findEntry(dir, d, e);
    if (i >= 0 && !note(dir, d.key, d.entries[size_t(i)]) && !d.entries[size_t(i)].shown) {
        d.stale = true;                 // gives the file another alias
        Dir* now = loadDir(dir);
        if (now != &d) return now ? aliasFor(dir, *now, leaf) : truncate83(e.up);
        i = findEntry(dir, d, e);
    }
    if (i >= 0 && note(dir, d.key, d.entries[size_t(i)])) return d.entries[size_t(i)].dos;
    std::string dos;
    auto usable = [&] { return !dos.empty() && !d.byDos.count(dos) && (e.plain(dos) || record(dir, d.key, dos, leaf)); };
    if (i < 0) dos = reservedAlias(d.key, e.key);
    if (i < 0 && !usable()) dos = e.exact && valid83(e.up) && !reservedForOther(d.key, e.up, e.key) ? e.up : std::string();
    if (!usable()) {
        // The program gets this alias before the file exists. Another app may be about to make a new file here, too,
        // and must not choose the same one, or later the path would lead to the wrong document.
        std::optional<FolderLock> lock;
        if (!g_container.empty()) lock.emplace(g_container);
        importTable(d, tableOf(dir));
        dos = reservedAlias(d.key, e.key);
        int num = 1;
        if (!usable()) dos = freeAlias(d, e, num);
        record(dir, d.key, dos, leaf);
    }
    if (i >= 0) {
        // A program has the old alias from a list. It goes on leading here, but only in this process.
        DEntry& there = d.entries[size_t(i)];
        const std::string old = there.dos;
        d.byDos.erase(old);
        reserve(d.key, old, there.host, true);
        there.dos = dos;
        there.noted = true;
        d.byDos.emplace(dos, i);
        claimBase(d.bases, dos, there.key, false);
        return dos;
    }
    if (leaf != dos || reservedLeaf(d.key, dos)) reserve(d.key, dos, leaf, true);
    g_reserved[d.key].chosen.insert(dos);
    return dos;
}

std::string relToDos(int drive, const std::string& rel) {
    std::string dos = std::string(1, char('A' + drive)) + ":\\";
    std::string dir = g_drives[drive].root;
    for (size_t i = 0; i < rel.size();) {
        size_t j = rel.find('/', i);
        if (j == std::string::npos) j = rel.size();
        std::string leaf = rel.substr(i, j - i);
        i = j + 1;
        Dir* d = loadDir(dir);
        std::string alias = d ? aliasFor(dir, *d, leaf) : truncate83(upperName(compose(leaf)));
        if (dos.size() > 3) dos += '\\';
        dos += alias;
        dir = join(dir, leaf);
    }
    return dos;
}

std::string autoKey(int drive) { return std::string(1, char('A' + drive)); }

int automount(const std::string& dir) {
    std::string r = real(dir);
    for (int i = 0; i < 26; i++)
        if (!g_drives[i].root.empty() && g_drives[i].real == r) { g_drives[i].used = true; return i; }
    // Other apps give out letters, too, and programs of all of them store paths in the same INI files. So the list on
    // the disk decides: the letter this folder has there, or one that no other folder has.
    std::optional<FolderLock> lock;
    if (!g_container.empty()) lock.emplace(g_container + "/WINDOWS");
    auto free = [](int i) { return i != 7 && g_drives[i].root.empty(); };
    std::string listed[26];
    for (int i = 4; i <= 24 && !g_container.empty(); i++) listed[i] = kernel::profileString("AutoDrives", autoKey(i), "", kSettings);
    int pick = -1;
    for (int i = 4; i <= 24 && pick < 0; i++) if (free(i) && !listed[i].empty() && real(listed[i]) == r) pick = i;
    for (int i = 4; i <= 24 && pick < 0; i++) if (free(i) && listed[i].empty()) pick = i;
    for (int i = 4; i <= 24 && pick < 0; i++) if (free(i) && !present(listed[i])) pick = i;
    // Out of letters: recycle one remembered from an earlier session that nobody touched in this one.
    for (int i = 4; i <= 24 && pick < 0; i++) if (g_drives[i].automatic && !g_drives[i].used) pick = i;
    for (int i = 4; i <= 24 && pick < 0; i++) if (free(i)) pick = i;
    if (pick < 0) return -1;
    g_drives[pick] = Drive{dir, r, true, true};
    LOG("vfs", "mounted %c: = %s", 'A' + pick, dir.c_str());
    if (!g_container.empty() && listed[pick] != dir) kernel::writeProfileString("AutoDrives", autoKey(pick).c_str(), dir.c_str(), kSettings);
    return pick;
}

// Another app that starts at the same time must see the whole file or none, and so must the next start if the disk
// is full.
void writeNew(const std::string& path, const std::string& content) {
    std::string tmp = path.substr(0, path.rfind('/') + 1) + ".macwin3-new-XXXXXX";
    const int fd = mkstemp(tmp.data());
    if (fd < 0) return;
    bool ok = appendTo(fd, content) && fchmod(fd, 0644) == 0;
    ok = ::close(fd) == 0 && ok;
    if (ok && renamex_np(tmp.c_str(), path.c_str(), RENAME_EXCL) != 0) ok = errno == ENOTSUP && !present(path) && ::rename(tmp.c_str(), path.c_str()) == 0;
    if (!ok) unlink(tmp.c_str());
}

// Locks of this process by folder. flock() knows open files, not processes: a second one would wait for the first.
struct HeldLock { DirKey folder; int fd = -1, depth = 0; };
std::vector<HeldLock> g_locks;
}  // namespace

std::recursive_mutex& mutex() {
    static std::recursive_mutex m;
    return m;
}

FolderLock::FolderLock(const std::string& hostDir) : guard_(mutex()) {
    const int fd = ::open(hostDir.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) { if (fd >= 0) ::close(fd); return; }
    dev_ = st.st_dev;
    ino_ = st.st_ino;
    for (HeldLock& l : g_locks) if (l.folder == DirKey{dev_, ino_}) { l.depth++; ::close(fd); return; }
    g_locks.push_back({{dev_, ino_}, fd, 1});
    for (int wait = 0; flock(fd, LOCK_EX | LOCK_NB) != 0; wait++) {
        if (errno != EWOULDBLOCK && errno != EINTR) break;            // no locks on this volume
        if (wait == 1500) { WARN("vfs", "%s stays locked by another process", hostDir.c_str()); break; }
        usleep(2000);
    }
}
FolderLock::~FolderLock() {
    auto l = std::find_if(g_locks.begin(), g_locks.end(), [&](const HeldLock& x) { return x.folder == DirKey{dev_, ino_}; });
    if (l == g_locks.end() || --l->depth) return;
    ::close(l->fd);
    g_locks.erase(l);
}

bool valid83(std::string_view up) {
    size_t dot = up.find('.');
    std::string_view base = up.substr(0, dot), ext = dot == std::string_view::npos ? std::string_view() : up.substr(dot + 1);
    if (base.empty() || base.size() > 8 || ext.size() > 3 || (dot != std::string_view::npos && ext.empty())) return false;
    for (u8 c : base) if (!legalChar(c)) return false;
    for (u8 c : ext) if (!legalChar(c)) return false;
    return !isDevice(base);
}

std::string truncate83(std::string_view up) {
    size_t dot = up.find('.');
    std::string base(up.substr(0, std::min<size_t>(dot == std::string_view::npos ? up.size() : dot, 8)));
    std::string ext;
    if (dot != std::string_view::npos) {
        std::string_view rest = up.substr(dot + 1);
        ext = std::string(rest.substr(0, std::min<size_t>(rest.find('.'), 3)));
    }
    while (!base.empty() && base.back() == ' ') base.pop_back();
    while (!ext.empty() && ext.back() == ' ') ext.pop_back();
    return ext.empty() ? base : base + "." + ext;
}

std::string deviceName(std::string_view p) {
    while (!p.empty() && (p.back() == ' ' || p.back() == ':')) p.remove_suffix(1);
    size_t s = p.find_last_of("\\/:");
    if (s != std::string_view::npos) p.remove_prefix(s + 1);
    p = p.substr(0, p.find('.'));
    std::string up = text::upperStr(p);
    while (!up.empty() && up.back() == ' ') up.pop_back();
    return isDevice(up) ? up : std::string();
}

bool driveMounted(int d) { std::lock_guard<std::recursive_mutex> lk(g_mu); return d >= 0 && d < 26 && !g_drives[d].root.empty(); }
std::string driveRoot(int d) { std::lock_guard<std::recursive_mutex> lk(g_mu); return d >= 0 && d < 26 ? g_drives[d].root : std::string(); }

void mount(char drive, const std::string& hostDir) {
    int d = text::upper(u8(drive)) - 'A';
    if (d < 0 || d > 25) return;
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    std::string dir = hostDir.empty() ? std::string() : cleanHost(hostDir);
    g_drives[d] = dir.empty() ? Drive{} : Drive{dir, real(dir), false, true};
}

void changed(const std::string& hostDir) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    struct stat st;
    if (stat(hostDir.c_str(), &st) != 0) return;
    auto it = g_dirs.find(DirKey{st.st_dev, st.st_ino});
    if (it != g_dirs.end()) it->second.stale = true;
}

void remember(const Resolved& r, std::string_view dosPath) {
    const DEntry e = describe(r.host.substr(r.host.rfind('/') + 1), 0);
    if (!e.exact || e.up != r.dosLeaf) resolve(dosPath);       // notes the alias of the new file
}

std::vector<Entry> list(const std::string& hostDir, bool shown) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    std::vector<Entry> out;
    Dir* d = loadDir(hostDir);
    if (!d) return out;
    const Aliases* table = tableOf(hostDir);
    if (std::any_of(d->entries.begin(), d->entries.end(), [&](const DEntry& e) {
            return !e.shown && !e.noted && !e.plain() && taken(table, d->key.dev, e.dos, e.key); })) {
        d->stale = true;
        if (!(d = loadDir(hostDir))) return out;
    }
    for (DEntry& e : d->entries) {
        e.shown = e.shown || shown;
        out.push_back({e.host, e.dos, e.link});
    }
    return out;
}

bool hasLongName(const std::string& host, const std::string& dosLeaf) {
    return !describe(host.substr(host.rfind('/') + 1), 0).plain(dosLeaf);
}

std::optional<std::string> carriedName(const Resolved& r, const std::string& source) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    struct stat st;
    if (r.exists || stat(r.hostDir.c_str(), &st) != 0) return std::nullopt;
    auto known = g_reserved.find(DirKey{st.st_dev, st.st_ino});
    if (known != g_reserved.end() && known->second.chosen.count(r.dosLeaf)) return std::nullopt;
    if (const Aliases* table = tableOf(r.hostDir))
        if (auto t = table->find(r.dosLeaf); t != table->end() && present(join(r.hostDir, t->second))) return "";
    if (!source.empty()) {
        const std::string host = join(r.hostDir, source.substr(source.rfind('/') + 1));
        if (host == r.host) return std::nullopt;
        if (!present(host)) return host;
    }
    if (describe(r.host.substr(r.host.rfind('/') + 1), st.st_dev).plain(r.dosLeaf)) return std::nullopt;
    const std::string host = join(r.hostDir, text::toUtf8(r.dosLeaf));
    return present(host) ? std::nullopt : std::optional(host);
}

void carried(const Resolved& r) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    struct stat st;
    if (stat(r.hostDir.c_str(), &st) != 0) return;
    const DirKey k{st.st_dev, st.st_ino};
    const std::string leaf = r.host.substr(r.host.rfind('/') + 1);
    const DEntry e = describe(leaf, k.dev);
    const Aliases* table = tableOf(r.hostDir);
    if (reservedLeaf(k, r.dosLeaf)) release(k, r.dosLeaf);
    else if (e.plain(r.dosLeaf) && !taken(table, k.dev, r.dosLeaf, e.key)) return;
    reserve(k, r.dosLeaf, leaf, true);
    record(r.hostDir, k, r.dosLeaf, leaf, true);
}

Resolved resolve(std::string_view path) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    Resolved r;
    Parsed p = parse(path);
    if (!p.ok) { r.err = dos::kPathNotFound; return r; }
    r.drive = p.drive;
    if (!driveMounted(p.drive)) { r.err = dos::kBadDrive; return r; }
    g_drives[p.drive].used = true;
    r.host = r.hostDir = g_drives[p.drive].root;
    if (p.comps.empty()) { r.root = true; r.exists = present(r.host); return r; }
    for (size_t i = 0; i < p.comps.size(); i++) {
        bool last = i + 1 == p.comps.size();
        Dir* d = loadDir(r.host);
        if (!d) { r.err = dos::kPathNotFound; return r; }
        Found f = lookup(r.host, *d, p.comps[i]);
        if (f.index >= 0 && !note(r.host, d->key, d->entries[size_t(f.index)])) {
            if (DEntry& e = d->entries[size_t(f.index)]; e.shown) e.noted = true;       // here it is this file
            else {
                d->stale = true;
                if (!(d = loadDir(r.host))) { r.err = dos::kPathNotFound; return r; }
                f = lookup(r.host, *d, p.comps[i]);
                if (f.index >= 0) note(r.host, d->key, d->entries[size_t(f.index)]);
            }
        }
        if (!f.exists && !last) { r.err = dos::kPathNotFound; return r; }
        if (f.host.empty()) f.host = creationName(*d, p.comps[i], f.dos);
        r.hostDir = r.host;
        r.host = join(r.host, f.host);
        r.dosLeaf = f.dos;
        r.exists = f.exists;
    }
    return r;
}

std::optional<std::string> toHost(std::string_view dosPath) {
    Resolved r = resolve(dosPath);
    if (r.err) return std::nullopt;
    return r.host;
}

std::string fullPath(std::string_view dosPath) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    Parsed p = parse(dosPath);
    if (!p.ok) return text::upperStr(dosPath);
    std::string out = std::string(1, char('A' + p.drive)) + ":\\";
    std::string dir = driveMounted(p.drive) ? g_drives[p.drive].root : std::string();
    bool walk = !dir.empty() && std::any_of(p.comps.begin(), p.comps.end(), [](const std::string& c) {
        std::string up = text::upperStr(c);
        return !valid83(up) && up.find_first_of("*?") == std::string::npos;
    });
    for (size_t i = 0; i < p.comps.size(); i++) {
        std::string up = text::upperStr(p.comps[i]);
        if (up.find_first_of("*?") == std::string::npos && walk) {
            Dir* d = dir.empty() ? nullptr : loadDir(dir);
            Found f = d ? lookup(dir, *d, p.comps[i]) : Found{};
            dir = f.exists ? join(dir, f.host) : std::string();
            up = f.dos.empty() ? truncate83(up) : f.dos;
        } else {
            up = truncate83(up);
        }
        if (i) out += '\\';
        out += up;
    }
    return out;
}

// Whether programs can work with a path without overrunning their buffers. They also build names of their own from
// it, for temporary and backup files beside a document or for the files of a folder: those have to fit as well.
static bool comfortable(const std::string& dos, bool folder) {
    constexpr size_t kLongestName = 12;
    const size_t name = dos.size() - (dos.rfind('\\') + 1);
    return (folder ? dos.size() + 1 + kLongestName : dos.size() - name + std::max(name, kLongestName)) <= kMaxComfortablePath;
}

std::string toDos(const std::string& hostPath) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    std::string path = cleanHost(hostPath), rpath = realPartial(path), rel, best;
    struct stat self;
    const bool folder = stat(path.c_str(), &self) == 0 && S_ISDIR(self.st_mode);
    int bestDrive = -1;
    static const int kOrder[] = {2, 3, 0, 1, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 7, 25};
    for (int d : kOrder) {
        if (g_drives[d].root.empty()) continue;
        if (!below(path, g_drives[d].root, rel) && !below(rpath, g_drives[d].real, rel)) continue;
        std::string dos = relToDos(d, rel);
        // Files of the container always live on C:, whatever other drive also reaches them.
        if (d == 2 && comfortable(dos, folder)) return dos;
        if (best.empty() || dos.size() < best.size()) { best = dos; bestDrive = d; }
    }
    size_t s = path.rfind('/');
    std::string parent = s == 0 ? "/" : path.substr(0, s), leaf = path.substr(s + 1);
    // Programs put temporary files into the root of a document's drive (TF_FORCEDRIVE) and rename them afterwards.
    // Nobody may write into the root of the Mac file system, so such a document gets a drive of its own.
    const bool lockedRoot = bestDrive >= 0 && access(g_drives[bestDrive].root.c_str(), W_OK) != 0 && access(parent.c_str(), W_OK) == 0;
    if (best.empty() || !comfortable(best, folder) || lockedRoot) {
        struct stat st;
        if (stat(parent.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
            if (int d = automount(parent); d >= 0) return relToDos(d, leaf);
    }
    if (bestDrive >= 0) g_drives[bestDrive].used = true;
    return best;
}

std::string windowsDir() { return "C:\\WINDOWS"; }
std::string systemDir() { return "C:\\WINDOWS\\SYSTEM"; }

std::optional<std::string> searchPath(std::string_view name) {
    auto probe = [](const std::string& p) -> std::optional<std::string> {
        Resolved r = resolve(p);
        struct stat st;
        if (r.err || !r.exists || stat(r.host.c_str(), &st) != 0 || S_ISDIR(st.st_mode)) return std::nullopt;
        return fullPath(p);
    };
    std::string n(name);
    if (n.empty()) return std::nullopt;
    if (n.find_first_of("\\/:") != std::string::npos) return probe(n);
    auto in = [&](std::string dir) { if (!dir.empty() && dir.back() != '\\') dir += '\\'; return probe(dir + n); };
    if (auto r = probe(n)) return r;
    if (auto r = in(windowsDir())) return r;
    if (auto r = in(systemDir())) return r;
    Task* t = sched::cur();
    if (t && t->module) {
        const std::string& mp = t->module->dosPath;
        size_t s = mp.rfind('\\');
        if (s != std::string::npos) if (auto r = in(mp.substr(0, s + 1))) return r;
    }
    std::string path = dos::envVar("PATH");
    if (path.empty()) path = windowsDir() + ";" + systemDir();
    for (size_t i = 0; i < path.size();) {
        size_t j = path.find(';', i);
        if (j == std::string::npos) j = path.size();
        if (j > i) if (auto r = in(path.substr(i, j - i))) return r;
        i = j + 1;
    }
    return std::nullopt;
}

void init(const std::string& containerDir) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    for (Drive& d : g_drives) d = Drive{};
    std::string dir = cleanHost(containerDir);
    std::string partial;
    for (size_t i = 1; i <= dir.size(); i++)
        if (i == dir.size() || dir[i] == '/') { partial = dir.substr(0, i); mkdir(partial.c_str(), 0755); }
    g_container = dir;
    mount('C', dir);
    const char* home = getenv("HOME");
    if (!home || !*home) { passwd* pw = getpwuid(getuid()); home = pw ? pw->pw_dir : "/"; }
    mount('H', home);
    mount('Z', "/");
    for (const char* sub : {"C:\\WINDOWS", "C:\\WINDOWS\\SYSTEM", "C:\\WINDOWS\\TEMP"}) {
        Resolved r = resolve(sub);
        if (!r.err && !r.exists) { mkdir(r.host.c_str(), 0755); changed(r.hostDir); }
    }
    auto file = [](const char* dos, const auto& content) {
        Resolved r = resolve(dos);
        if (!r.err && !r.exists) { writeNew(r.host, content()); changed(r.hostDir); }
    };
    file("C:\\WINDOWS\\WIN.INI", kernel::defaultWinIni);
    file("C:\\WINDOWS\\SYSTEM.INI", kernel::defaultSystemIni);
    file("C:\\WINDOWS\\CONTROL.INI", kernel::defaultControlIni);
    file("C:\\WINDOWS\\SYSTEM\\CONTROL.INF", kernel::defaultControlInf);
    file("C:\\WINDOWS\\SYSTEM\\SETUP.INF", kernel::defaultSetupInf);
    file("C:\\AUTOEXEC.BAT", [] { return "@ECHO OFF\r\nPROMPT $P$G\r\nPATH C:\\WINDOWS;C:\\WINDOWS\\SYSTEM\r\nSET TEMP=C:\\WINDOWS\\TEMP\r\n"; });
    file("C:\\CONFIG.SYS", [] { return "FILES=60\r\nBUFFERS=30\r\nSTACKS=9,256\r\n"; });
    // [Drives] is for the user, [AutoDrives] keeps the letters of deep folders stable between sessions,
    // because programs store such paths in their recent-file lists.
    for (int pass = 0; pass < 2; pass++)
        for (int d = 0; d < 26; d++) {
            if (d == 2 || !g_drives[d].root.empty()) continue;
            std::string p = kernel::profileString(pass ? "AutoDrives" : "Drives", autoKey(d), "", kSettings);
            struct stat st;
            if (p.size() < 2 || p[0] != '/' || stat(p.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            g_drives[d] = Drive{cleanHost(p), real(p), pass == 1, false};
        }
}

}  // namespace vfs
