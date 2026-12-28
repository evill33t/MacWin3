#include "platform/mac/cocoa.h"

#include "app/bundle.h"

#include <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>

#include "app/nefile.h"
#include "core/memory.h"
#include "platform/mac/imaging.h"

namespace fs = std::filesystem;

namespace bundle {

const char kVersion[] = "1.0";

namespace {

const char kIdPrefix[] = "org.macwin3.app.";
const char kProgramDir[] = "Contents/Resources/Program";

NSString* ns(const std::string& s) { NSString* r = [NSString stringWithUTF8String:s.c_str()]; return r ? r : @""; }
std::string lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }

// Which documents classic programs own, as WIN.INI lists them after a Windows 3.1 setup.
struct Known { const char* exe; const char* exts; const char* type; };
constexpr Known kKnown[] = {
    {"notepad", "txt,ini,log", "Text Document"}, {"write", "wri", "Write Document"}, {"pbrush", "bmp,pcx,msp,dib", "Bitmap Image"},
    {"cardfile", "crd", "Cardfile"}, {"calendar", "cal", "Calendar"}, {"terminal", "trm", "Terminal Settings"}, {"recorder", "rec", "Recorder Macros"},
    {"winhelp", "hlp", "Windows Help"}, {"soundrec", "wav", "Waveform Audio"}, {"mplayer", "wav,mid,rmi", "Media File"}, {"clipbrd", "clp", "Clipboard Picture"},
    {"winword", "doc,dot,rtf", "Word Document"}, {"excel", "xls,xlt,xlm,xlc,xlw", "Excel Document"}, {"powerpnt", "ppt", "PowerPoint Presentation"},
    {"winproj", "mpp", "Project"}, {"msaccess", "mdb", "Access Database"}, {"shed", "shg", "Hypergraphic"},
};

std::vector<std::string> iniExtensions(const std::string& containerDir, const std::string& exe) {
    std::vector<std::string> v;
    if (containerDir.empty()) return v;
    NSString* ini = [NSString stringWithContentsOfFile:ns(containerDir + "/WINDOWS/WIN.INI") encoding:NSWindowsCP1252StringEncoding error:nil];
    bool in = false;
    for (NSString* raw in [ini componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        std::string l = lower([raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet].UTF8String);
        if (l.starts_with("[")) { in = l.starts_with("[extensions]"); continue; }
        size_t eq = l.find('=');
        if (!in || eq == std::string::npos || eq == 0) continue;
        std::string cmd = l.substr(eq + 1);
        cmd = cmd.substr(0, cmd.find(' '));
        size_t slash = cmd.find_last_of("\\/");
        if (slash != std::string::npos) cmd = cmd.substr(slash + 1);
        if (cmd == exe || cmd == exe + ".exe") v.push_back(l.substr(0, l.find_last_not_of(' ', eq - 1) + 1));
    }
    return v;
}

bool fail(const std::string& why) { fprintf(stderr, "macwin3: %s\n", why.c_str()); return false; }

std::string hex(const u8* p, size_t n) {
    std::string s;
    for (size_t i = 0; i < n; ++i) { s += "0123456789abcdef"[p[i] >> 4]; s += "0123456789abcdef"[p[i] & 15]; }
    return s;
}

// SHA-256 of what is in a file; empty when it cannot be read.
std::string fileHash(const fs::path& p) {
    int fd = open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    CC_SHA256_CTX c;
    CC_SHA256_Init(&c);
    std::vector<u8> buf(1 << 20);
    ssize_t n;
    while ((n = read(fd, buf.data(), buf.size())) > 0) CC_SHA256_Update(&c, buf.data(), CC_LONG(n));
    close(fd);
    u8 sum[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(sum, &c);
    return n < 0 ? std::string() : hex(sum, sizeof sum);
}

// The files of a program folder: path below it -> hash of the contents, "" for a folder. An app carries the list
// of what it brings, and its data folder the list of what has arrived there.
using FileList = std::map<std::string, std::string>;

NSDictionary* toPlist(const FileList& files) {
    NSMutableDictionary* d = [NSMutableDictionary dictionary];
    for (auto& [path, hash] : files) d[ns(path)] = ns(hash);
    return d;
}
FileList fromPlist(id d) {
    FileList files;
    if ([d isKindOfClass:NSDictionary.class])
        for (id k in d) if ([k isKindOfClass:NSString.class] && [d[k] isKindOfClass:NSString.class]) files[[k UTF8String]] = [d[k] UTF8String];
    return files;
}
NSDictionary* loadPlist(const fs::path& p) { return [NSDictionary dictionaryWithContentsOfURL:[NSURL fileURLWithPath:ns(p.string())] error:nil]; }
bool savePlist(NSDictionary* d, const fs::path& p, std::string& error) {
    NSError* e = nil;
    NSData* data = [NSPropertyListSerialization dataWithPropertyList:d format:NSPropertyListXMLFormat_v1_0 options:0 error:&e];
    if ([data writeToURL:[NSURL fileURLWithPath:ns(p.string())] options:NSDataWritingAtomic error:&e]) return true;
    error = "cannot write " + p.string() + ": " + (e.localizedDescription.UTF8String ?: "");
    return false;
}

// Is p the folder dir or something in it? Both are canonical.
bool within(const fs::path& p, const fs::path& dir) { return std::mismatch(dir.begin(), dir.end(), p.begin(), p.end()).first == dir.end(); }

// ---- what goes into the app ---------------------------------------------------------------------------------
struct Item { fs::path from; std::string to; bool dir; };
struct Contents {
    fs::path outDir;                   // not part of the program when only apps are in it
    u64 limit = 0;                     // listing stops when there is more than this
    std::vector<Item> items;
    std::vector<std::string> left;     // what cannot be copied
    size_t apps = 0;                   // Mac apps that were passed over
    u64 bytes = 0;
};
constexpr u64 kOwnFolderLimit = 700u << 20;

// Files the emulated DOS does not show to programs either: .DS_Store, custom folder icons.
bool hidden(const std::string& name) { return name.starts_with(".") || name == "Icon\r"; }

bool sortedEntries(const fs::path& dir, std::vector<fs::path>& v, std::string& error) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) if (!hidden(it->path().filename().string())) v.push_back(it->path());
    if (ec) { error = "cannot read the folder " + dir.string() + ": " + ec.message(); return false; }
    std::sort(v.begin(), v.end());
    return true;
}

// Lists all files of a folder. Links count as what they lead to, because the app has to work without the
// original. around: the folders that are being listed.
bool listFolder(const fs::path& dir, const std::string& rel, std::vector<fs::path> around, Contents& c, std::string& error) {
    std::vector<fs::path> entries;
    if (!sortedEntries(dir, entries, error)) return false;
    for (const fs::path& p : entries) {
        std::string to = rel + p.filename().string();
        std::error_code ec;
        fs::file_status st = fs::status(p, ec);
        if (fs::is_directory(st)) {
            // Apps made here earlier, perhaps the one that is about to be replaced.
            if (lower(p.extension().string()) == ".app" && fs::exists(p / "Contents", ec)) { ++c.apps; continue; }
            fs::path real = fs::canonical(p, ec);
            if (ec) { error = "cannot read " + p.string() + ": " + ec.message(); return false; }
            if (std::any_of(around.begin(), around.end(), [&](const fs::path& a) { return within(a, real); })) {
                c.left.push_back(to + " (a link to a folder that contains it)");
                continue;
            }
            const size_t at = c.items.size(), apps = c.apps;
            if (real == c.outDir) ++c.apps;
            c.items.push_back({p, to, true});
            std::vector<fs::path> inner = around;
            inner.push_back(real);
            if (!listFolder(p, to + "/", std::move(inner), c, error)) return false;
            // A folder that is only there for the finished apps.
            if (c.items.size() == at + 1 && c.apps > apps) c.items.pop_back();
        } else if (fs::is_regular_file(st)) {
            c.items.push_back({p, to, false});
            c.bytes += fs::file_size(p, ec);
        } else if (st.type() == fs::file_type::not_found) {
            c.left.push_back(to + " (a link to nothing)");
        } else if (st.type() == fs::file_type::none || st.type() == fs::file_type::unknown) {
            error = "cannot read " + p.string() + ": " + ec.message();
            return false;
        } else {
            c.left.push_back(to + " (neither a file nor a folder)");
        }
        if (c.bytes > c.limit) break;
    }
    return true;
}

// Is this folder just the place where the .EXE happens to lie?
bool generalFolder(const fs::path& dir) {
    std::set<fs::path> general = {"/", "/Applications", "/Users", "/Users/Shared", "/private/tmp"};
    std::error_code ec;
    if (const char* h = getenv("HOME")) for (const char* s : {"", "Desktop", "Downloads", "Documents", "Applications"}) general.insert(fs::weakly_canonical(fs::path(h) / s, ec));
    return general.count(dir);
}

// Finds out what belongs to the program. bundled: its folder is the one inside an app, which is its own by nature.
bool chooseFiles(const fs::path& exe, const NeInfo& info, bool programOnly, bool bundled, Contents& c, std::string& error) {
    const fs::path dir = exe.parent_path();
    std::string why;
    if (!programOnly && generalFolder(dir)) why = " is a folder for everything";
    else if (!programOnly) {
        c.limit = bundled ? ~0ull : kOwnFolderLimit;
        if (!listFolder(dir, "", {dir}, c, error)) return false;
        if (c.bytes <= c.limit) return true;
        why = " holds more than 700 MB";
        c = {.outDir = c.outDir};
    }
    std::vector<fs::path> entries;
    if (!sortedEntries(dir, entries, error)) return false;
    const std::string stem = lower(exe.stem().string());
    for (const fs::path& p : entries) {
        std::string s = lower(p.stem().string()), ext = lower(p.extension().string());
        bool library = ext == ".dll" || std::any_of(info.imports.begin(), info.imports.end(), [&](const std::string& i) { return lower(i) == s; });
        std::error_code ec;
        if ((s == stem || library) && fs::is_regular_file(p, ec)) c.items.push_back({p, p.filename().string(), false});
    }
    if (!why.empty()) printf("note: copied only the program, files with its name and its libraries, because %s%s\n", dir.c_str(), why.c_str());
    return true;
}

// Names the libraries that neither MacWin3 nor the app nor the Windows folder of drive C: has. The app is made all
// the same, since they can be put into C:\WINDOWS\SYSTEM later, but nobody should have to find out by starting it.
void reportMissingLibraries(const NeInfo& program, const fs::path& dir, const std::string& containerDir) {
    std::set<std::string> seen = {text::upperStr(program.moduleName)};
    std::vector<std::string> todo = program.imports;
    while (!todo.empty()) {
        std::string name = text::upperStr(todo.back());
        todo.pop_back();
        if (!seen.insert(name).second || std::find(builtinModules().begin(), builtinModules().end(), name) != builtinModules().end()) continue;
        fs::path found;
        std::error_code ec;
        for (const fs::path& d : {dir, fs::path(containerDir) / "WINDOWS", fs::path(containerDir) / "WINDOWS/SYSTEM"})
            for (const char* ext : {".DLL", ".EXE", ".DRV"})
                for (const std::string& file : {name + ext, lower(name + ext)}) if (found.empty() && fs::exists(d / file, ec)) found = d / file;
        if (found.empty()) fprintf(stderr, "macwin3: warning: %s.DLL is missing; the program will not start without it\n", name.c_str());
        else for (const std::string& i : NeInfo::load(found.string()).imports) todo.push_back(i);
    }
}

// ---- making the app -----------------------------------------------------------------------------------------
bool run(NSString* tool, NSArray<NSString*>* args) {
    NSTask* t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:tool];
    t.arguments = args;
    NSPipe* err = [NSPipe pipe];
    t.standardError = err;
    t.standardOutput = NSFileHandle.fileHandleWithNullDevice;
    NSError* e = nil;
    if (![t launchAndReturnError:&e]) return fail(e.localizedDescription.UTF8String);
    NSData* d = [err.fileHandleForReading readDataToEndOfFile];
    [t waitUntilExit];
    if (t.terminationStatus) fprintf(stderr, "%.*s", int(d.length), static_cast<const char*>(d.bytes));
    return t.terminationStatus == 0;
}

std::string selfPath() {
    char buf[4096];
    u32 n = sizeof buf;
    if (_NSGetExecutablePath(buf, &n)) return {};
    std::error_code ec;
    return fs::canonical(buf, ec).string();
}

// Ctrl+C and the like only leave a mark while an app is made, so that the unfinished one can be removed.
volatile sig_atomic_t g_signal = 0;
class Interrupts {
public:
    Interrupts() {
        g_signal = 0;
        struct sigaction a{};
        a.sa_handler = [](int s) { g_signal = s; };
        for (size_t i = 0; i < 3; ++i) {
            sigaction(kSignals[i], nullptr, &old_[i]);
            if (old_[i].sa_handler != SIG_IGN) sigaction(kSignals[i], &a, nullptr);
        }
    }
    ~Interrupts() { for (size_t i = 0; i < 3; ++i) sigaction(kSignals[i], &old_[i], nullptr); }
private:
    static constexpr int kSignals[3] = {SIGINT, SIGTERM, SIGHUP};
    struct sigaction old_[3];
};

// The new app is made in a hidden folder beside its place, named after this process. Its end, also that of one
// left behind by a process that was killed: an old app that had to make room and has no successor goes back.
bool endWork(const fs::path& work) {
    std::error_code ec, none;
    for (fs::directory_iterator it(work / "old", none), end; !none && it != end; it.increment(none)) {
        fs::path app = work.parent_path() / it->path().filename();
        if (!fs::exists(fs::symlink_status(app, ec))) fs::rename(it->path(), app, ec);
        if (ec) return fail("the previous app is in " + it->path().string() + ": " + ec.message());
    }
    fs::remove_all(work, ec);
    return ec ? fail("cannot remove " + work.string() + ": " + ec.message()) : true;
}
const char kWorkPrefix[] = ".macwin3-";
void sweep(const fs::path& outDir) {
    std::vector<fs::path> dead;
    std::error_code ec;
    for (fs::directory_iterator it(outDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::string name = it->path().filename().string();
        if (!name.starts_with(kWorkPrefix)) continue;
        pid_t pid = atoi(name.c_str() + strlen(kWorkPrefix));
        if (pid > 0 && name == kWorkPrefix + std::to_string(pid) && (pid == getpid() || (kill(pid, 0) != 0 && errno == ESRCH))) dead.push_back(it->path());
    }
    for (const fs::path& d : dead) endWork(d);
}

// Tells whether anything in an app has changed since, without reading the files. The Finder's own do not count.
std::string stateOf(const fs::path& app) {
    std::vector<std::string> lines;
    auto add = [&](const fs::path& p) {
        struct stat st;
        if (p.filename() == ".DS_Store" || lstat(p.c_str(), &st) != 0) return;
        std::string s = p.lexically_relative(app).string() + "\t" + std::to_string(st.st_mode);
        if (!S_ISDIR(st.st_mode)) s += " " + std::to_string(st.st_size) + " " + std::to_string(st.st_mtimespec.tv_sec) + "." + std::to_string(st.st_mtimespec.tv_nsec);
        lines.push_back(s);
    };
    add(app);
    std::error_code ec;
    if (!fs::is_symlink(app, ec))
        for (fs::recursive_directory_iterator it(app, ec), end; !ec && it != end; it.increment(ec)) add(it->path());
    std::sort(lines.begin(), lines.end());
    std::string all;
    for (const std::string& s : lines) all += s + "\n";
    return all;
}

// Puts the finished app in its place in one step, so that there is a complete app at every moment. checked is the
// state of the old app when it was found to be one that may go. Making the new one takes a while, and what somebody
// has put there meanwhile must not go: only after the exchange, when nobody else reaches it, can that be told.
bool putInPlace(const fs::path& made, const fs::path& app, const fs::path& work, bool replace, const std::string& checked) {
    const std::string changed = app.string() + " was changed while the new one was being made";
    // Also when the power fails now: the contents have to be on the disk before the name leads to them.
    std::error_code none;
    int last = -1;
    for (fs::recursive_directory_iterator it(made, none), end; !none && it != end; it.increment(none)) {
        int fd = open(it->path().c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        fsync(fd);
        if (last >= 0) close(last);
        last = fd;
    }
    if (last >= 0) { fcntl(last, F_FULLFSYNC); close(last); }
    if (renamex_np(made.c_str(), app.c_str(), replace ? RENAME_SWAP : RENAME_EXCL) == 0) {
        if (!replace || stateOf(made) == checked) return true;
        if (renamex_np(made.c_str(), app.c_str(), RENAME_SWAP) == 0) return fail(changed);
        std::error_code ec;                     // endWork must not delete it
        const fs::path aside = work.parent_path() / (app.stem().string() + " (previous " + std::to_string(getpid()) + ").app");
        fs::rename(made, aside, ec);
        return fail(changed + (ec ? "" : "; what was there is in " + aside.string()));
    }
    if (errno == ENOTSUP || errno == EINVAL) {
        // Memory sticks and network volumes may not have that. endWork puts the old app back if this goes wrong.
        std::error_code ec;
        if (replace) fs::create_directory(work / "old", ec);
        const fs::path old = work / "old" / app.filename();
        if (!replace || (!ec && rename(app.c_str(), old.c_str()) == 0)) {
            if (replace && stateOf(old) != checked) return fail(changed);
            if (rename(made.c_str(), app.c_str()) == 0) return true;
        }
    }
    return fail(std::string("cannot ") + (replace ? "replace " : "create ") + app.string() + ": " + strerror(errno));
}

// The Info.plist of an app that was made from this program, else nil. An app without its program counts: older
// versions could make such apps, and making it again is the cure.
NSDictionary* madeFrom(const fs::path& app, const fs::path& exe, const NeInfo& info) {
    std::error_code ec;
    if (fs::is_symlink(app, ec)) return nil;
    NSDictionary* d = loadPlist(app / "Contents/Info.plist");
    NSString* rel = d[@"MacWin3Program"];
    if (![rel isKindOfClass:NSString.class] || ![d[@"CFBundleIdentifier"] isKindOfClass:NSString.class]) return nil;
    if (lower(fs::path(rel.UTF8String).filename().string()) != lower(exe.filename().string())) return nil;
    NeInfo old = NeInfo::load((app / "Contents/Resources" / rel.UTF8String).string());
    return !old.ok || text::icmp(old.moduleName, info.moduleName) == 0 ? d : nil;
}

std::string shortHash(const std::string& s) {
    u8 sum[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(s.data(), CC_LONG(s.size()), sum);
    return hex(sum, 6);
}

// Every app has a data folder and settings of its own under this name. The name of the program alone would not do:
// it can be the same for two programs, and only plain letters are allowed.
std::string identifier(const std::string& name, const fs::path& exe) {
    std::string slug;
    for (char c : lower(name)) if (isalnum(u8(c)) && u8(c) < 128) slug += c; else if (!slug.empty() && slug.back() != '-') slug += '-';
    slug.resize(std::min<size_t>(slug.size(), 60));
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    std::string key = name + '\n' + exe.string();
    return kIdPrefix + (slug.empty() ? "program" : slug) + "-" + shortHash(key);
}
bool hasOwnIdentifier(NSString* s) { return [s rangeOfString:@"-[0-9a-f]{12}$" options:NSRegularExpressionSearch].location != NSNotFound; }

// Is everything that an app brings also in this folder, unchanged? Then the folder was moved or copied.
bool sameFiles(const fs::path& app, const fs::path& dir) {
    const FileList files = fromPlist(loadPlist(app / "Contents/Resources/Files.plist"));
    std::error_code ec;
    return !files.empty() && std::all_of(files.begin(), files.end(), [&](const auto& f) {
        return f.second.empty() ? fs::is_directory(dir / f.first, ec) : fileHash(dir / f.first) == f.second; });
}

// The first file in an app that make() did not put there and would not take over into the next one.
std::string strangeFile(const fs::path& app) {
    static const std::set<std::string> ours = {"Contents", "Contents/Info.plist", "Contents/PkgInfo", "Contents/MacOS", "Contents/MacOS/macwin3",
        "Contents/Resources", "Contents/Resources/AppIcon.icns", "Contents/Resources/Files.plist", kProgramDir, "Contents/_CodeSignature", "Contents/_CodeSignature/CodeResources"};
    std::error_code ec, none;
    for (fs::recursive_directory_iterator it(app, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string rel = it->path().lexically_relative(app).string(), leaf = it->path().filename().string();
        if (ours.count(rel) || leaf == ".DS_Store" || leaf == "Icon\r" || leaf.starts_with("._")) continue;
        const bool program = rel.starts_with(std::string(kProgramDir) + "/") && !hidden(leaf);
        if (!program || (lower(it->path().extension().string()) == ".app" && fs::exists(it->path() / "Contents", none))) return rel;
    }
    return {};
}

// The name of the app's folder.
std::string fileName(std::string name) {
    std::replace(name.begin(), name.end(), '/', '-');
    std::replace(name.begin(), name.end(), ':', '-');
    return name + ".app";
}

NSArray* documentExtensions(const Options& o, const std::string& exeKey, std::string& typeName) {
    std::vector<std::string> exts = o.extensions;
    for (const Known& k : kKnown)
        if (exeKey == k.exe) {
            typeName = k.type;
            std::string s = k.exts;
            for (size_t p = 0; p <= s.size();) { size_t c = std::min(s.find(',', p), s.size()); exts.push_back(s.substr(p, c - p)); p = c + 1; }
        }
    for (const std::string& e : iniExtensions(o.containerDir, exeKey)) exts.push_back(e);
    NSMutableArray* v = [NSMutableArray array];
    for (std::string e : exts) {
        e = lower(e);
        if (!e.empty() && e[0] == '.') e = e.substr(1);
        if (!e.empty() && ![v containsObject:ns(e)]) [v addObject:ns(e)];
    }
    return v;
}

// "3.10.103", "3, 1, 0, 0": keeps the leading numbers.
NSString* programVersion(const NeInfo& info) {
    NSMutableArray* parts = [NSMutableArray array];
    if (auto v = info.version.find("FileVersion"); v != info.version.end())
        for (size_t i = 0; i < v->second.size() && parts.count < 3;) {
            if (!isdigit(u8(v->second[i]))) { if (parts.count == 0) break; ++i; continue; }
            [parts addObject:[NSString stringWithFormat:@"%d", atoi(v->second.c_str() + i)]];
            while (i < v->second.size() && isdigit(u8(v->second[i]))) ++i;
        }
    return parts.count ? [parts componentsJoinedByString:@"."] : ns(kVersion);
}

// Writes the whole app to a folder where nothing is yet.
bool build(const Options& o, const fs::path& app, const std::string& exeName, const NeInfo& info, const Contents& files, NSDictionary* plist) {
    std::error_code ec;
    const fs::path contents = app / "Contents", prog = app / kProgramDir;
    fs::create_directories(contents / "MacOS", ec);
    if (!ec) fs::create_directories(prog, ec);
    if (ec) return fail("cannot create " + app.string() + ": " + ec.message());
    std::string runtime = o.runtime.empty() ? selfPath() : o.runtime;
    fs::copy_file(runtime, contents / "MacOS/macwin3", ec);
    if (ec) return fail("cannot copy the runtime " + runtime + ": " + ec.message());
    chmod((contents / "MacOS/macwin3").c_str(), 0755);

    FileList list;
    for (const Item& i : files.items) {
        if (g_signal) return false;
        fs::path to = prog / i.to;
        if (i.dir) { fs::create_directory(to, ec); if (!ec) list[i.to] = ""; }
        else fs::copy_file(i.from, to, ec);
        // Files from old media are often read-only, which would make the app hard to replace or delete.
        if (!ec && !i.dir) fs::permissions(to, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::add, ec);
        if (ec) return fail("cannot copy " + i.to + ": " + ec.message());
        if (!i.dir && (list[i.to] = fileHash(to)).empty()) return fail("cannot read the copy of " + i.to);
    }
    if (!NeInfo::load((prog / exeName).string()).ok) return fail("the app has no usable copy of " + exeName);

    std::string error;
    const HostImage* icon = info.appIcon();
    if (!imaging::writeIcns(icon ? *icon : HostImage{}, (contents / "Resources/AppIcon.icns").string())) return fail("cannot write the icon");
    if (!savePlist(toPlist(list), contents / "Resources/Files.plist", error) || !savePlist(plist, contents / "Info.plist", error)) return fail(error);
    if (![@"APPL????" writeToFile:ns((contents / "PkgInfo").string()) atomically:YES encoding:NSASCIIStringEncoding error:nil]) return fail("cannot write PkgInfo");
    // Provenance and quarantine attributes on copied files are not allowed in a signed bundle.
    run(@"/usr/bin/xattr", @[ @"-cr", ns(app.string()) ]);
    if (!run(@"/usr/bin/codesign", @[ @"--force", @"--sign", @"-", @"--timestamp=none", ns(app.string()) ])) return fail("signing failed");
    if (!run(@"/usr/bin/codesign", @[ @"--verify", @"--deep", @"--strict", ns(app.string()) ])) return fail("the new app is damaged");
    return run(ns((contents / "MacOS/macwin3").string()), @[ @"--version" ]) || fail("the new app does not start");
}
}  // namespace

int make(const Options& o) {
    @autoreleasepool {
        std::error_code ec;
        // The real file: a link stands for the program in its own folder, with all that belongs to it.
        const fs::path exe = fs::canonical(o.program, ec);
        if (ec || access(exe.c_str(), R_OK) != 0) { fail("cannot open " + o.program + ": " + (ec ? ec.message() : strerror(errno))); return kFailed; }
        NeInfo info = NeInfo::load(exe.string());
        if (!info.ok) { fail(o.program + ": " + info.error); return kNotAProgram; }
        if (info.isDll) { fail(o.program + " is a library, not a program"); return kNotAProgram; }

        const fs::path outDir = fs::weakly_canonical(fs::absolute(o.outDir, ec), ec);
        for (fs::path p = outDir; p.has_relative_path(); p = p.parent_path())
            if (lower(p.extension().string()) == ".app" && fs::exists(p / "Contents", ec)) {
                fail(outDir.string() + " is inside another app, which would be damaged; choose a folder with -o");
                return kFailed;
            }
        sweep(outDir);

        // The program can be the one inside an app, which is the natural way to give the app a new runtime. Then the
        // app is still the same, also when it was renamed.
        const fs::path dir = exe.parent_path(), host = dir.parent_path().parent_path().parent_path();
        const bool bundled = dir == host / kProgramDir && fs::exists(host / "Contents/Info.plist", ec);
        NSDictionary* origin = bundled ? madeFrom(host, exe, info) : nil;
        std::string name = o.name.empty() ? info.displayName(exe.string()) : o.name;
        if (NSString* title = origin[@"CFBundleName"]; o.name.empty() && [title isKindOfClass:NSString.class])
            name = fileName(title.UTF8String) == host.filename() ? std::string(title.UTF8String) : host.stem().string();
        else if (![title isEqual:ns(name)]) origin = nil;

        // An app says from which place its program came, but not in words, since it may be given to others.
        const NSString* source = origin ? origin[@"MacWin3Source"] : ns(shortHash(lower(exe.string())));
        // Many programs are called SETUP.EXE or PROJECT1.EXE inside and outside. One from another place is another
        // program unless all files are the same: a wrong guess would throw one away and run the other on its data.
        auto successor = [&](NSDictionary* d, const fs::path& at) {
            NSString* id = d[@"CFBundleIdentifier"], *from = d[@"MacWin3Source"], *title = d[@"CFBundleName"];
            if (o.replace || within(exe, fs::canonical(at, ec)) || [id isEqual:origin[@"CFBundleIdentifier"]]) return true;
            if ([from isKindOfClass:NSString.class] ? [from isEqual:source] : !hasOwnIdentifier(id)) return true;
            if (!from && [title isKindOfClass:NSString.class] && [id isEqual:ns(identifier(title.UTF8String, exe))]) return true;
            return sameFiles(at, dir);
        };

        // Two programs can have the same title. Only the app of this very program is replaced.
        fs::path app;
        NSDictionary* old = nil;
        bool replace = false;
        std::string checked;
        for (int round = 0;; ++round) {
            app = outDir / fileName(name);
            replace = fs::exists(fs::symlink_status(app, ec));
            checked = replace ? stateOf(app) : "";          // before the checks, so that they cover all of it
            old = replace ? madeFrom(app, exe, info) : nil;
            const bool elsewhere = old && !successor(old, app);
            if (elsewhere) old = nil;
            if (!replace || old) break;
            const std::string why = elsewhere ? " was made from a program in another folder" : " was not made from this program";
            const std::string hint = elsewhere ? "; if this is a newer version of it, use --replace" : "";
            if (round || !o.name.empty()) { fail(app.string() + " already exists and" + why + "; use --name or -o" + hint); return kFailed; }
            printf("note: %s%s and stays as it is%s\n", app.c_str(), why.c_str(), hint.c_str());
            name += " (" + exe.stem().string() + ")";
        }

        const bool renew = replace && bundled && fs::equivalent(host, app, ec);
        if (replace && !renew) {
            if (within(exe, fs::canonical(app, ec))) { fail(o.program + " is inside " + app.string() + ", which would be replaced"); return kFailed; }
            // Files that were added or changed in there since would be lost.
            if (!run(@"/usr/bin/codesign", @[ @"--verify", ns(app.string()) ])) {
                fail(app.string() + " was changed after it was made; move it away or use --name");
                return kFailed;
            }
        }
        if (std::string strange = renew ? strangeFile(app) : ""; !strange.empty()) {
            fail(app.string() + " contains " + strange + ", which is not part of it and would be lost; move that file away first");
            return kFailed;
        }
        if (renew && o.programOnly) printf("note: --program-only is ignored, because the other files exist only in the app itself\n");

        Contents files{.outDir = outDir};
        std::string error;
        if (!chooseFiles(exe, info, o.programOnly && !renew, bundled, files, error)) { fail(error); return kFailed; }
        for (const std::string& s : files.left) printf("note: left out %s\n", s.c_str());

        // A new version of an app keeps its data, and so does one that is made elsewhere from the program inside it.
        NSDictionary* same = old ?: origin;
        NSString* ident = same[@"CFBundleIdentifier"];
        NSString* previous = same[@"MacWin3PreviousIdentifier"];
        // Older versions gave several apps the same identifier.
        if (ident && !hasOwnIdentifier(ident)) { previous = ident; ident = nil; }
        if (!ident) ident = ns(identifier(name, exe));

        std::string typeName = name + " Document";
        NSArray* extensions = documentExtensions(o, lower(exe.stem().string()), typeName);
        NSMutableDictionary* plist = [@{
            @"CFBundleDevelopmentRegion" : @"en",
            @"CFBundleExecutable" : @"macwin3",
            @"CFBundleIconFile" : @"AppIcon",
            @"CFBundleIdentifier" : ident,
            @"CFBundleInfoDictionaryVersion" : @"6.0",
            @"NSMicrophoneUsageDescription" : @"Windows programs such as Sound Recorder record from the microphone.",
            @"CFBundleName" : ns(name),
            @"CFBundleDisplayName" : ns(name),
            @"CFBundlePackageType" : @"APPL",
            @"CFBundleShortVersionString" : programVersion(info),
            @"CFBundleVersion" : ns(kVersion),
            @"LSMinimumSystemVersion" : @"14.0",
            @"LSApplicationCategoryType" : @"public.app-category.utilities",
            @"NSHighResolutionCapable" : @YES,
            @"NSPrincipalClass" : @"NSApplication",
            @"NSSupportsAutomaticTermination" : @NO,
            @"NSSupportsSuddenTermination" : @NO,
            @"MacWin3Program" : ns("Program/" + exe.filename().string()),
        } mutableCopy];
        plist[@"MacWin3PreviousIdentifier"] = previous;
        plist[@"MacWin3Source"] = source;
        plist[@"MacWin3Arguments"] = old[@"MacWin3Arguments"];      // only ever added by hand
        if (extensions.count)
            plist[@"CFBundleDocumentTypes"] = @[ @{
                @"CFBundleTypeName" : ns(typeName), @"CFBundleTypeRole" : @"Editor", @"LSHandlerRank" : @"Alternate", @"CFBundleTypeExtensions" : extensions,
            } ];

        Interrupts interrupts;
        const fs::path work = outDir / (kWorkPrefix + std::to_string(getpid())), made = work / app.filename();
        fs::create_directories(work, ec);
        bool ok = !ec || fail("cannot write to " + outDir.string() + ": " + ec.message());
        ok = ok && build(o, made, exe.filename().string(), info, files, plist);
        ok = ok && !g_signal && putInPlace(made, app, work, replace, checked);
        endWork(work);
        if (!ok) {
            if (replace) fprintf(stderr, "macwin3: %s stays as it is\n", app.c_str());
            return g_signal ? 128 + g_signal : kFailed;
        }
        reportMissingLibraries(info, app / kProgramDir, o.containerDir);
        printf("%s\n", app.c_str());
        return 0;
    }
}

// ---- starting a made app ------------------------------------------------------------------------------------
Launch launchInfo() {
    Launch l;
    NSBundle* b = NSBundle.mainBundle;
    NSString* rel = [b objectForInfoDictionaryKey:@"MacWin3Program"];
    if (![rel isKindOfClass:NSString.class] || !rel.length || !b.bundleIdentifier) return l;
    l.program = (fs::path(b.resourcePath.UTF8String) / rel.UTF8String).string();
    for (id a in [b objectForInfoDictionaryKey:@"MacWin3Arguments"]) if ([a isKindOfClass:NSString.class]) l.args.push_back([a UTF8String]);
    return l;
}

namespace {
// Through a second name, so that a running program never sees half a file and a full disk leaves no torso.
bool copyWhole(const fs::path& from, const fs::path& to, std::string& error) {
    std::error_code ec, none;
    const fs::path part = to.parent_path() / ".macwin3-part";
    fs::remove(part, none);
    fs::create_directories(to.parent_path(), ec);
    if (!ec) fs::copy_file(from, part, ec);
    if (!ec) fs::rename(part, to, ec);
    if (!ec) return true;
    fs::remove(part, none);
    error = "cannot copy " + to.filename().string() + " to " + to.parent_path().string() + ": " + ec.message();
    return false;
}
}  // namespace

bool prepare(Launch& l, const std::string& containerDir, std::string& error) {
    @autoreleasepool {
        NSBundle* b = NSBundle.mainBundle;
        const fs::path inside = fs::path(l.program).parent_path(), exe = fs::path(l.program).filename();
        const fs::path programs = fs::path(containerDir).parent_path() / "Programs", data = programs / b.bundleIdentifier.UTF8String;
        const fs::path recordPath = data / ".macwin3.plist";
        std::error_code ec;
        fs::create_directories(data, ec);
        // A second start of the same app waits until the first one has copied everything.
        const int lock = open(data.c_str(), O_RDONLY | O_CLOEXEC);
        if (ec || lock < 0) { error = "cannot create the folder " + data.string() + ": " + (ec ? ec.message() : strerror(errno)); return false; }
        flock(lock, LOCK_EX);
        struct Closer { int fd; ~Closer() { close(fd); } } closer{lock};

        const FileList brought = fromPlist(loadPlist(inside.parent_path() / "Files.plist"));
        NSDictionary* record = loadPlist(recordPath);
        const FileList arrived = fromPlist(record[@"Files"]);
        FileList before;                       // in small letters: a newer version may spell its files differently
        for (auto& [path, hash] : arrived) before[lower(path)] = hash;
        l.program = (data / exe).string();
        if (record && brought == arrived && fs::exists(l.program, ec)) return true;

        // Before the first start with an identifier of its own, the data was in a folder that several apps could share.
        if (NSString* previous = [b objectForInfoDictionaryKey:@"MacWin3PreviousIdentifier"]; !record && [previous isKindOfClass:NSString.class]) {
            const fs::path from = programs / fs::path(previous.UTF8String).filename();
            for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
                const fs::path to = data / it->path().lexically_relative(from);
                std::error_code e2;
                if (it->is_directory(e2)) fs::create_directories(to, e2);
                else if (it->is_regular_file(e2) && !fs::exists(to, e2) && !copyWhole(it->path(), to, error)) return false;
            }
            if (std::error_code e2; ec && fs::exists(from, e2)) { error = "cannot read the folder " + from.string() + ": " + ec.message(); return false; }
        }
        // What the program or the user changed or deleted stays that way; the rest follows the app when that is updated.
        for (auto& [path, hash] : brought) {
            const fs::path from = inside / path, to = data / path;
            const auto had = before.find(lower(path));
            const bool known = had != before.end(), there = fs::exists(to, ec);
            if (hash.empty()) { if (!known && !there) fs::create_directories(to, ec); continue; }
            bool take;
            if (!there) take = !known || path == exe;            // without its .EXE there is nothing to start
            else if (known) take = had->second != hash && fileHash(to) == had->second;
            else {
                // A folder from an older version, which kept programs and libraries of the same size as they were.
                std::string ext = lower(to.extension().string());
                take = !record && (ext == ".exe" || ext == ".dll") && fs::file_size(to, ec) != fs::file_size(from, ec);
            }
            if (take && !copyWhole(from, to, error)) return false;
        }
        return savePlist(@{ @"Name" : [b objectForInfoDictionaryKey:@"CFBundleName"] ?: @"", @"Program" : ns(exe.string()), @"Files" : toPlist(brought) }, recordPath, error);
    }
}

}  // namespace bundle
