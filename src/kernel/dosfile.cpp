// DOS file handles, file operations and directory searches over host files.
#include <copyfile.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/acl.h>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>
#include <xattr_flags.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <map>
#include <unordered_map>

#include "common/log.h"
#include "kernel/dosfs.h"

namespace dos {
namespace {

constexpr int kMaxHandles = 255;
constexpr const char* kAttrName = "macwin3.dosattr";   // system bit and a cleared archive bit

int g_locks = 0;                  // byte range locks held anywhere; skips the check in the common case

struct OpenFile {
    enum Kind { Disk, Nul, Con, Aux, Printer, Serial } kind = Disk;
    int fd = -1;
    std::string host, path;       // path = full DOS path or device name
    bool canRead = true, canWrite = true, written = false;
    u8 access = 0, share = 0;     // DOS open mode fields
    dev_t dev = 0;
    ino_t ino = 0;
    std::vector<std::pair<u32, u32>> locks;
    std::optional<std::chrono::steady_clock::time_point> made;      // when a program created it by opening it here
    OpenFile() = default;
    OpenFile(const OpenFile&) = delete;
    ~OpenFile();
};
using FileRef = std::shared_ptr<OpenFile>;

struct TaskFiles {
    std::array<FileRef, kMaxHandles> h;
    int count = 20;
};

std::unordered_map<Task*, std::unique_ptr<TaskFiles>> g_tables;   // key nullptr: host code outside tasks
std::vector<std::weak_ptr<OpenFile>> g_open;                      // every open disk file, for sharing checks
u16 g_hostError = 0;

FileRef device(OpenFile::Kind k, const char* name) {
    auto f = std::make_shared<OpenFile>();
    f->kind = k;
    f->path = name;
    return f;
}

// Programs with their own run-time libraries look at the job file table in the PSP.
void mirrorToPsp(Task* t, int fh, bool open) {
    if (!t || !t->psp || fh >= 20 || !mem::valid(FarPtr(t->psp, 0x18), 20, true)) return;
    mem::wr8(FarPtr(t->psp, u16(0x18 + fh)), open ? u8(fh) : 0xFF);
}

TaskFiles& table() {
    Task* t = sched::cur();
    auto& slot = g_tables[t];
    if (!slot) {
        slot = std::make_unique<TaskFiles>();
        FileRef con = device(OpenFile::Con, "CON");
        slot->h[0] = slot->h[1] = slot->h[2] = con;
        slot->h[3] = device(OpenFile::Aux, "AUX");
        slot->h[4] = device(OpenFile::Printer, "PRN");
        for (int i = 0; i < 20; i++) mirrorToPsp(t, i, i < 5);
    }
    return *slot;
}
FileRef get(int fh) {
    if (fh < 0 || fh >= kMaxHandles) return nullptr;
    return table().h[size_t(fh)];
}
int attach(FileRef f) {
    TaskFiles& t = table();
    for (int i = 0; i < kMaxHandles; i++)
        if (!t.h[size_t(i)]) {
            t.h[size_t(i)] = std::move(f);
            mirrorToPsp(sched::cur(), i, true);
            return i;
        }
    fail(kTooManyOpen);
    return -1;
}

// access: 0 read, 1 write, 2 both. share: 0 compatibility, 1 exclusive, 2 deny write, 3 deny read, 4 deny none.
bool permits(u8 share, u8 access) {
    switch (share) {
        case 1: return false;
        case 2: return access == 0;
        case 3: return access == 1;
        default: return true;
    }
}
bool shareConflict(dev_t dev, ino_t ino, u8 access, u8 share) {
    std::erase_if(g_open, [](const std::weak_ptr<OpenFile>& w) { return w.expired(); });
    for (auto& w : g_open) {
        FileRef o = w.lock();
        if (!o || o->dev != dev || o->ino != ino) continue;
        if (!permits(o->share, access) || !permits(share, o->access)) return true;
    }
    return false;
}

// The same rules between processes: every MacWin3 app is one. What a program does with a file and what it denies to
// others are locks on bytes that lie behind everything DOS can address. All are read locks, which do not get in each
// other's way; whoever opens a file sets its own first and then looks for one that forbids it. Two that open a
// file in the same moment may both fail, but never both succeed.
bool claimShare(int fd, u8 access, u8 share) {
    enum { Reads, Writes, NoReaders, NoWriters };
    struct flock fl = {};
    fl.l_len = 1;
    fl.l_whence = SEEK_SET;
    auto call = [&](int what, short type, int command) {
        fl.l_start = (off_t(1) << 40) + what;
        fl.l_type = type;
        return fcntl(fd, command, &fl) == 0;
    };
    const bool does[] = {access != 1, access != 0, share == 1 || share == 3, share == 1 || share == 2};
    static const int kAgainst[] = {NoReaders, NoWriters, Reads, Writes};
    for (int i = 0; i < 4; i++) if (does[i] && !call(i, F_RDLCK, F_OFD_SETLK)) return true;     // no locks on this volume
    for (int i = 0; i < 4; i++) if (does[i] && call(kAgainst[i], F_WRLCK, F_OFD_GETLK) && fl.l_type != F_UNLCK) return false;
    return true;
}

bool overlaps(u32 a, u32 al, u32 b, u32 bl) { return u64(a) < u64(b) + bl && u64(b) < u64(a) + al; }
bool lockedByOther(const OpenFile& f, u32 off, u32 len) {
    if (!g_locks || !len) return false;
    for (auto& w : g_open) {
        FileRef o = w.lock();
        if (!o || o.get() == &f || o->dev != f.dev || o->ino != f.ino) continue;
        for (auto& [a, n] : o->locks) if (overlaps(off, len, a, n)) return true;
    }
    return false;
}

// ---- documents that are replaced
// Programs save by writing a new file and giving it the name of the old one, which they delete or rename before. For
// the user this is still the same document. So a new file under a name that has just become free takes over the
// permissions, tags, comments and the date of creation. Windows NT does the same for the names and dates of files,
// for 15 seconds, too. If the name was a symbolic link, the file behind it is the one that gets replaced, but only if
// its old text is kept as a backup or the new file was there before the link was deleted. In all other cases the user
// may have deleted the link, and the new file has nothing to do with it.
struct Departed {
    std::string host;                 // the path that became free
    std::string movedTo;              // where the file is now, if it was renamed
    std::string link, target;         // the text of a symbolic link and the path of the file it leads to
    Metadata meta;
    std::chrono::steady_clock::time_point at;
    // Is the old version still there under another name, and is that name the symbolic link?
    bool keptAsLink() const {
        char buf[PATH_MAX];
        const ssize_t n = movedTo.empty() ? -1 : readlink(movedTo.c_str(), buf, sizeof buf);
        return n > 0 && !link.empty() && link == std::string_view(buf, size_t(n));
    }
};
std::deque<Departed> g_departed;      // latest last
// Files that programs created here, and when; only those can be a new version.
std::map<std::pair<dev_t, ino_t>, std::chrono::steady_clock::time_point> g_made;

OpenFile::~OpenFile() {
    g_locks -= int(locks.size());
    struct stat st;
    // Only now: on FAT volumes a file gets another number when the first bytes are written.
    if (made && fstat(fd, &st) == 0) {
        if (g_made.size() > 4096) g_made.clear();
        g_made[{st.st_dev, st.st_ino}] = *made;
    }
    if (fd >= 0) ::close(fd);
}
Departed departing(const std::string& host) {
    Departed d;
    d.host = host;
    d.meta = readMetadata(host);
    struct stat self, st;
    char buf[PATH_MAX];
    if (lstat(host.c_str(), &self) == 0 && S_ISLNK(self.st_mode) && stat(host.c_str(), &st) == 0 && S_ISREG(st.st_mode))
        if (const ssize_t n = readlink(host.c_str(), buf, sizeof buf); n > 0) {
            d.link.assign(buf, size_t(n));
            if (realpath(host.c_str(), buf)) d.target = buf;
        }
    return d;
}
// Programs do not care about small and capital letters.
bool sameName(const std::string& a, const std::string& b) { return strcasecmp(a.c_str(), b.c_str()) == 0; }
void departed(Departed d) {
    d.at = std::chrono::steady_clock::now();
    std::erase_if(g_departed, [&](const Departed& x) { return sameName(x.host, d.host) || d.at - x.at > std::chrono::seconds(15); });
    if (g_departed.size() >= 16) g_departed.pop_front();
    g_departed.push_back(std::move(d));
}
std::optional<Departed> predecessor(const std::string& host) {
    for (const Departed& d : g_departed)
        if (sameName(d.host, host) && std::chrono::steady_clock::now() - d.at <= std::chrono::seconds(15)) return d;
    return std::nullopt;
}

std::string parentOf(const std::string& path) { return path.substr(0, std::max<size_t>(path.rfind('/'), 1)); }

// Like rename() over an existing file, also from one volume to another.
bool replaceFile(const std::string& from, const std::string& to) {
    if (::rename(from.c_str(), to.c_str()) == 0) return true;
    if (errno != EXDEV) return false;
    std::string tmp = parentOf(to) + "/.macwin3-save-XXXXXX";
    const int fd = mkstemp(tmp.data());
    if (fd < 0) return false;
    const int in = ::open(from.c_str(), O_RDONLY | O_CLOEXEC);
    bool ok = in >= 0 && fcopyfile(in, fd, nullptr, COPYFILE_DATA) == 0;
    if (ok) fcopyfile(in, fd, nullptr, COPYFILE_METADATA);       // as far as the other volume can keep it
    ok = ok && fsync(fd) == 0;
    if (in >= 0) ::close(in);
    ok = ::close(fd) == 0 && ok && ::rename(tmp.c_str(), to.c_str()) == 0;
    ::unlink(ok ? from.c_str() : tmp.c_str());
    return ok;
}
// Puts a symbolic link back whose name a program is about to use again. False: nothing was changed.
bool restoreLink(const std::string& name, const Departed& old) {
    if (old.target.empty() || access(parentOf(old.target).c_str(), W_OK) != 0) return false;
    if (symlink(old.link.c_str(), name.c_str()) != 0) return false;
    // If the old version was kept under another name, that is the link now. It must become the old document itself, or
    // the backup would show the new text.
    if (old.keptAsLink() && !replaceFile(old.target, old.movedTo)) { ::unlink(name.c_str()); return false; }
    LOG("file", "%s is a link to %s", name.c_str(), old.target.c_str());
    vfs::changed(parentOf(old.target));
    return true;
}
void undoRestoreLink(const std::string& name, const Departed& old, bool backup) {
    if (backup && replaceFile(old.movedTo, old.target)) symlink(old.link.c_str(), old.movedTo.c_str());
    ::unlink(name.c_str());
}
// The last step of saving where name was a symbolic link: the new file takes the place of the old document.
bool saveThroughLink(const std::string& from, const std::string& name, const Departed& old) {
    const bool backup = old.keptAsLink();
    if (!restoreLink(name, old)) return false;
    if (replaceFile(from, old.target)) return true;
    undoRestoreLink(name, old, backup);
    return false;
}

// A name a program may give to a new file or directory. One without letters before the point would be invisible.
bool newNameOk(const vfs::Resolved& r) {
    return !r.dosLeaf.empty() && r.dosLeaf[0] != '.' && r.dosLeaf.find_first_of("*?\"<>|") == std::string::npos;
}

int openDevice(const std::string& name) {
    if (name == "NUL") return attach(device(OpenFile::Nul, "NUL"));
    if (name == "CON" || name == "CLOCK$") return attach(device(OpenFile::Con, "CON"));
    if (name == "PRN" || name.compare(0, 3, "LPT") == 0) return attach(device(OpenFile::Printer, name == "PRN" ? "LPT1" : name.c_str()));
    FileRef f = device(OpenFile::Aux, name.c_str());
    std::string port = kernel::profileString("Ports", name == "AUX" ? "COM1" : name, "", "MACWIN3.INI");
    if (!port.empty() && port[0] == '/') {
        f->fd = ::open(port.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (f->fd >= 0) f->kind = OpenFile::Serial;
    }
    return attach(std::move(f));
}
// "C:\DIR\NUL" is the classic test for the existence of a directory.
bool deviceDirOk(std::string_view path) {
    size_t s = path.find_last_of("\\/");
    if (s == std::string_view::npos) return true;
    std::string dir(path.substr(0, s + 1));
    vfs::Resolved r = vfs::resolve(dir);
    return !r.err && r.exists;
}

// flags beyond the access mode: O_CREAT, O_EXCL and O_TRUNC, which waits until nobody else objects.
int openHost(const vfs::Resolved& r, std::string_view dosPath, int flags, u8 access, u8 share) {
    static const int kAccess[] = {O_RDONLY, O_WRONLY, O_RDWR};
    const int more = (flags & ~O_TRUNC) | O_CLOEXEC;
    int fd = ::open(r.host.c_str(), more | (access == 1 ? O_RDWR : kAccess[access]), 0644);     // locks need read access
    if (fd < 0 && access == 1) fd = ::open(r.host.c_str(), more | O_WRONLY, 0644);
    if (fd < 0) { fail(fromErrno(errno)); return -1; }
    struct stat st;
    if (fstat(fd, &st) != 0 || S_ISDIR(st.st_mode)) { ::close(fd); fail(kAccessDenied); return -1; }
    if (!claimShare(fd, access, share)) { ::close(fd); fail(share == 0 && !(flags & O_CREAT) ? kAccessDenied : kShareViolation); return -1; }
    if ((flags & O_TRUNC) && st.st_size && ftruncate(fd, 0) != 0) { const int e = errno; ::close(fd); fail(fromErrno(e)); return -1; }
    auto f = std::make_shared<OpenFile>();
    if (flags & O_EXCL) f->made = std::chrono::steady_clock::now();
    f->fd = fd;
    f->host = r.host;
    f->path = vfs::fullPath(dosPath);
    f->access = access;
    f->share = share;
    f->canRead = access != 1;
    f->canWrite = access != 0;
    f->dev = st.st_dev;
    f->ino = st.st_ino;
    g_open.push_back(f);
    int h = attach(f);
    LOG("file", "open %s -> %s mode %d share %d = %d", f->path.c_str(), r.host.c_str(), access, share, h);
    return h;
}

void console(int fh, const u8* p, u32 n) {
    std::string s;
    for (u32 i = 0; i < n; i++) if (p[i] != '\r' && p[i] != 0x1A) s += char(p[i]);
    s = text::toUtf8(text::oemToAnsi(s));
    FILE* out = fh == 2 ? stderr : stdout;
    fwrite(s.data(), 1, s.size(), out);
    fflush(out);
}
bool openSpool(OpenFile& f) {
    if (f.fd >= 0) return true;
    std::string name = f.path == "PRN" ? "LPT1" : f.path;
    vfs::Resolved r = vfs::resolve("C:\\WINDOWS\\TEMP\\" + name + ".PRN");
    if (r.err) return false;
    f.fd = ::open(r.host.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    vfs::changed(r.hostDir);
    WARN("file", "raw printer output for %s goes to %s", name.c_str(), r.host.c_str());
    return f.fd >= 0;
}

void closeTable(Task& t) {
    kernel::flushProfiles();
    g_tables.erase(&t);
}

std::string baseLabel(int drive) {
    if (drive == 2) return "MACWIN3";
    std::string root = vfs::driveRoot(drive);
    std::string leaf = root == "/" ? "MACINTOSHHD" : root.substr(root.rfind('/') + 1);
    std::string o;
    for (u8 c : text::upperStr(text::fromUtf8(leaf))) if (o.size() < 11 && c > ' ' && c < 0x7F && !std::strchr(".*?\\/:;,=+<>|\"[]", c)) o += char(c);
    return o;
}

// --- searches
struct Snapshot { u16 id = 0; std::string dir; std::vector<vfs::Entry> entries; };
std::deque<Snapshot> g_snaps;                 // most recent last
u16 g_nextSnap = 1;
struct SearchDir { int drive; std::string host; bool root; };
std::vector<SearchDir> g_searchDirs;          // FindState::dirId - 1
std::unordered_map<std::string, u16> g_searchIds;

u16 internDir(int drive, const std::string& host, bool root) {
    std::string key = std::string(1, char('A' + drive)) + host;
    auto it = g_searchIds.find(key);
    if (it != g_searchIds.end()) return it->second;
    if (g_searchDirs.size() >= 0xFFFE) { g_searchDirs.clear(); g_searchIds.clear(); }
    g_searchDirs.push_back({drive, host, root});
    return g_searchIds[key] = u16(g_searchDirs.size());
}
Snapshot& snapshot(FindState& st, const SearchDir& d) {
    for (Snapshot& s : g_snaps) if (s.id == st.snapshot && s.dir == d.host) return s;
    if (g_snaps.size() >= 64) g_snaps.pop_front();
    Snapshot s;
    s.id = g_nextSnap++;
    if (!g_nextSnap) g_nextSnap = 1;
    s.dir = d.host;
    if (!d.root) { s.entries.push_back({".", "."}); s.entries.push_back({"..", ".."}); }
    const bool wild = std::memchr(st.tmpl, '?', sizeof st.tmpl);
    for (vfs::Entry& e : vfs::list(d.host, wild)) s.entries.push_back(std::move(e));
    st.snapshot = s.id;
    g_snaps.push_back(std::move(s));
    return g_snaps.back();
}
}  // namespace

// ---- errors --------------------------------------------------------------------------------------
void setError(u16 e) { if (Task* t = sched::cur()) t->lastDosError = e; else g_hostError = e; }
u16 lastError() { Task* t = sched::cur(); return t ? t->lastDosError : g_hostError; }
bool fail(u16 e) { setError(e); return false; }
u16 fromErrno(int e) {
    switch (e) {
        case 0: return kNone;
        case ENOENT: return kFileNotFound;
        case ENOTDIR: case ENAMETOOLONG: case ELOOP: return kPathNotFound;
        case EMFILE: case ENFILE: return kTooManyOpen;
        case EBADF: return kBadHandle;
        case ENOMEM: return kNoMemory;
        case EXDEV: return kNotSameDevice;
        case EEXIST: return kFileExists;
        case ENXIO: case ENODEV: return kNotReady;
        case EIO: case ENOSPC: case EDQUOT: return kGeneralFailure;
        case EAGAIN: return kLockViolation;
        default: return kAccessDenied;
    }
}

// ---- file attributes -----------------------------------------------------------------------------
void packTime(time_t t, u16& date, u16& time) {
    struct tm tm;
    if (!localtime_r(&t, &tm) || tm.tm_year < 80) { date = 0x21; time = 0; return; }
    int year = std::min(tm.tm_year - 80, 127);
    date = u16(year << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday);
    time = u16(tm.tm_hour << 11 | tm.tm_min << 5 | std::min(tm.tm_sec, 59) / 2);
}
time_t unpackTime(u16 date, u16 time) {
    struct tm tm = {};
    tm.tm_year = 80 + (date >> 9);
    tm.tm_mon = std::max((date >> 5 & 15) - 1, 0);
    tm.tm_mday = std::max(date & 31, 1);
    tm.tm_hour = time >> 11;
    tm.tm_min = time >> 5 & 63;
    tm.tm_sec = (time & 31) * 2;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

FileInfo infoFromStat(const std::string& host, const struct stat& st) {
    FileInfo i;
    packTime(st.st_mtime, i.date, i.time);
    if (st.st_flags & UF_HIDDEN) i.attr |= kHidden;
    if (S_ISDIR(st.st_mode)) { i.attr |= kDirectory; return i; }
    i.size = u32(std::min<s64>(st.st_size, 0x7FFFFFFF));
    if (!(st.st_mode & 0222) || (st.st_flags & (UF_IMMUTABLE | SF_IMMUTABLE))) i.attr |= kReadOnly;
    u8 extra = kArchive;
    getxattr(host.c_str(), kAttrName, &extra, 1, 0, 0);
    i.attr |= extra & (kArchive | kSystem);
    return i;
}

// ---- what belongs to a file besides its contents
Metadata readMetadata(const std::string& host) {
    Metadata m;
    struct stat st;
    if (stat(host.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return m;
    m.valid = true;
    m.mode = st.st_mode & 0777;
    m.group = st.st_gid;
    m.born = st.st_birthtimespec;
    errno = 0;
    if (acl_t acl = acl_get_file(host.c_str(), ACL_TYPE_EXTENDED)) m.acl = std::shared_ptr<void>(acl, [](void* p) { acl_free(p); });
    else m.noAcl = errno == ENOENT;
    std::string names(size_t(std::max<ssize_t>(listxattr(host.c_str(), nullptr, 0, 0), 0)), 0);
    names.resize(size_t(std::max<ssize_t>(listxattr(host.c_str(), names.data(), names.size(), 0), 0)));
    constexpr ssize_t kMaxValue = 16 << 20;
    for (size_t p = 0; p < names.size();) {
        const std::string name = names.c_str() + p;
        p += name.size() + 1;
        // The system's list says what describes the document and what only its present contents. Labels and icons
        // the Finder keeps are not about the contents for any program here. The DOS bits do not survive in DOS either.
        const bool finder = name == XATTR_FINDERINFO_NAME || name == XATTR_RESOURCEFORK_NAME;
        if (name == kAttrName || name == "com.apple.provenance" || (!finder && !xattr_preserve_for_intent(name.c_str(), XATTR_OPERATION_INTENT_SAVE))) continue;
        const ssize_t size = getxattr(host.c_str(), name.c_str(), nullptr, 0, 0, 0);
        if (size < 0 || size > kMaxValue) continue;
        std::string value(size_t(size), 0);
        if (getxattr(host.c_str(), name.c_str(), value.data(), value.size(), 0, 0) == size) m.attrs.emplace_back(name, std::move(value));
    }
    return m;
}
static void removeAcl(const std::string& host) {
    acl_t acl = acl_get_file(host.c_str(), ACL_TYPE_EXTENDED);
    if (!acl) return;
    acl_free(acl);
    if (filesec_t fs = filesec_init()) {
        if (filesec_set_property(fs, FILESEC_ACL, _FILESEC_REMOVE_ACL) == 0) chmodx_np(host.c_str(), fs);
        filesec_free(fs);
    }
}
// Nothing here may spoil the file for the program: whatever a volume or the rights of the user do not allow is left out.
void writeMetadata(const std::string& host, const Metadata& m) {
    if (!m.valid) return;
    for (auto& [name, value] : m.attrs) setxattr(host.c_str(), name.c_str(), value.data(), value.size(), 0, 0);
    struct stat st;
    mode_t mode = m.mode | 0600;
    // What the old group was allowed to do is not for another one.
    if (stat(host.c_str(), &st) == 0 && st.st_gid != m.group && chown(host.c_str(), uid_t(-1), m.group) != 0)
        mode = (mode & 0707) | (mode & 07) << 3;
    chmod(host.c_str(), mode);
    if (m.acl) acl_set_file(host.c_str(), ACL_TYPE_EXTENDED, static_cast<acl_t>(m.acl.get()));
    if ((m.acl && access(host.c_str(), R_OK | W_OK) != 0) || m.noAcl) removeAcl(host);   // not the list of its folder either
    attrlist what = {};
    what.bitmapcount = ATTR_BIT_MAP_COUNT;
    what.commonattr = ATTR_CMN_CRTIME;
    timespec born = m.born;
    setattrlist(host.c_str(), &what, &born, sizeof born, 0);
}

static bool statPath(std::string_view path, vfs::Resolved& r, struct stat& st) {
    r = vfs::resolve(path);
    if (r.err) return fail(r.err == kBadDrive ? u16(kPathNotFound) : r.err);
    if (!r.exists || stat(r.host.c_str(), &st) != 0) return fail(kFileNotFound);
    return true;
}
bool getInfo(std::string_view path, FileInfo& out) {
    if (!vfs::deviceName(path).empty()) {
        if (!deviceDirOk(path)) return fail(kPathNotFound);
        out = FileInfo{};
        packTime(::time(nullptr), out.date, out.time);
        return true;
    }
    vfs::Resolved r;
    struct stat st;
    if (!statPath(path, r, st)) return false;
    out = infoFromStat(r.host, st);
    return true;
}
bool exists(std::string_view path) { vfs::Resolved r; struct stat st; return statPath(path, r, st) && !S_ISDIR(st.st_mode); }
bool isDir(std::string_view path) { vfs::Resolved r; struct stat st; return statPath(path, r, st) && S_ISDIR(st.st_mode); }

bool setAttr(std::string_view path, u8 attr) {
    vfs::Resolved r;
    struct stat st;
    if (!statPath(path, r, st)) return false;
    if (attr & (kLabel | (S_ISDIR(st.st_mode) ? 0 : kDirectory))) return fail(kAccessDenied);
    if (!S_ISDIR(st.st_mode)) {
        // The extra bits live in an extended attribute, which can only be changed while the file is writable.
        bool locked = !(st.st_mode & 0222);
        if (locked && chmod(r.host.c_str(), (st.st_mode | 0200) & 07777) != 0) return fail(kAccessDenied);
        u8 extra = attr & (kArchive | kSystem);
        if (extra == kArchive) removexattr(r.host.c_str(), kAttrName, 0);
        else setxattr(r.host.c_str(), kAttrName, &extra, 1, 0, 0);
        if ((attr & kReadOnly) && chmod(r.host.c_str(), st.st_mode & 07777 & ~0222) != 0) return fail(kAccessDenied);
    }
    u32 flags = attr & kHidden ? st.st_flags | UF_HIDDEN : st.st_flags & ~u32(UF_HIDDEN);
    if (flags != st.st_flags) chflags(r.host.c_str(), flags);
    notifyChange(0x4301, path);
    return true;
}

bool remove(std::string_view path) {
    if (path.find_first_of("*?") != std::string_view::npos) return fail(kPathNotFound);
    vfs::Resolved r;
    struct stat st;
    if (!vfs::deviceName(path).empty()) return fail(kAccessDenied);
    if (!statPath(path, r, st)) return false;
    if (S_ISDIR(st.st_mode) || !(st.st_mode & 0222)) return fail(kAccessDenied);
    LOG("file", "delete %s", r.host.c_str());
    const std::string full = vfs::fullPath(path);
    Departed old = departing(r.host);
    if (unlink(r.host.c_str()) != 0) return fail(fromErrno(errno));
    departed(std::move(old));
    vfs::changed(r.hostDir);
    notifyChange(0x4100, full);
    return true;
}

bool rename(std::string_view from, std::string_view to) {
    vfs::Resolved a, b;
    struct stat st, st2;
    if (!statPath(from, a, st)) return false;
    b = vfs::resolve(to);
    if (b.err) return fail(kPathNotFound);
    if (a.drive != b.drive) return fail(kNotSameDevice);
    if (a.root || b.root || !vfs::deviceName(to).empty()) return fail(kAccessDenied);
    if (b.exists) {
        const bool itself = a.host == b.host || (lstat(a.host.c_str(), &st) == 0 && lstat(b.host.c_str(), &st2) == 0 && st.st_nlink == 1 &&
                                                 st2.st_ino == st.st_ino && st2.st_dev == st.st_dev);
        return itself || fail(kAccessDenied);
    }
    if (!newNameOk(b)) return fail(kPathNotFound);
    LOG("file", "rename %s -> %s", a.host.c_str(), b.host.c_str());
    bool carried = false;
    // A finished temporary file takes the place of the document that was just removed, but a document with a long name
    // of its own does not.
    if (a.dosLeaf == b.dosLeaf && a.hostDir != b.hostDir && (vfs::hasLongName(a.host, a.dosLeaf) || !predecessor(b.host)))
        if (auto name = vfs::carriedName(b, a.host)) {
            if (name->empty()) return fail(kAccessDenied);
            b.host = *name;
            carried = true;
        }
    Departed old;
    std::optional<Departed> before;
    bool throughLink = false;
    if (!S_ISDIR(st.st_mode)) {
        old = departing(a.host);
        auto made = g_made.find({st.st_dev, st.st_ino});
        if (made != g_made.end()) before = predecessor(b.host);
        if (before) throughLink = (made->second <= before->at || before->keptAsLink()) && saveThroughLink(a.host, b.host, *before);
    }
    if (!throughLink) {
        // Never over a file that has appeared this very moment, or that is not listed.
        int r = renamex_np(a.host.c_str(), b.host.c_str(), RENAME_EXCL);
        if (r != 0 && errno == ENOTSUP) r = lstat(b.host.c_str(), &st2) == 0 ? (errno = EEXIST, -1) : ::rename(a.host.c_str(), b.host.c_str());
        if (r != 0) return fail(errno == EEXIST ? u16(kAccessDenied) : fromErrno(errno));
        old.movedTo = b.host;
    }
    if (before) writeMetadata(b.host, before->meta);
    if (!old.host.empty()) departed(std::move(old));
    vfs::changed(a.hostDir);
    vfs::changed(b.hostDir);
    if (carried) vfs::carried(b);
    vfs::remember(b, to);
    notifyChange(0x5600, from, to);
    return true;
}

bool makeDir(std::string_view path) {
    vfs::Resolved r = vfs::resolve(path);
    if (r.err) return fail(kPathNotFound);
    if (r.exists || r.root || !vfs::deviceName(path).empty()) return fail(kAccessDenied);
    if (!newNameOk(r)) return fail(kPathNotFound);
    // A copy of a folder: nobody says of which, but a wrong name would be worse than a short one.
    const auto name = vfs::carriedName(r, "");
    if (name && name->empty()) return fail(kAccessDenied);
    if (name) r.host = *name;
    if (mkdir(r.host.c_str(), 0755) != 0) return fail(fromErrno(errno));
    vfs::changed(r.hostDir);
    if (name) vfs::carried(r);
    vfs::remember(r, path);
    notifyChange(0x3900, path);
    return true;
}

// Removes a directory that is empty for programs. What they cannot see goes with it where nothing is lost: files the
// Finder leaves behind, and symbolic links that lead nowhere or to folders (see findFirst), never what is behind them.
// Anything else keeps the directory, and then nothing at all is touched.
static bool removeEmptyDir(const std::string& host) {
    struct stat st;
    DIR* dp = opendir(host.c_str());
    if (!dp) return false;
    std::vector<std::string> rest;
    bool empty = true;
    while (dirent* de = readdir(dp)) {
        const std::string name = de->d_name, path = host + "/" + name;
        if (name == "." || name == "..") continue;
        // "._NAME" holds the attributes of NAME on volumes without any; alone it is a leftover.
        const bool finder = name == ".DS_Store" || name == ".localized" || name == "Icon\r" || name.starts_with("._");
        const bool link = name[0] != '.' && lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode) && (stat(path.c_str(), &st) != 0 || S_ISDIR(st.st_mode));
        if (finder || link) rest.push_back(path);
        else empty = false;
    }
    closedir(dp);
    if (!empty || access(parentOf(host).c_str(), W_OK) != 0) return false;
    if (lstat(host.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) return ::unlink(host.c_str()) == 0;
    for (const std::string& path : rest) ::unlink(path.c_str());
    return rmdir(host.c_str()) == 0;
}
bool removeDir(std::string_view path) {
    vfs::Resolved r;
    struct stat st;
    if (!statPath(path, r, st) || !S_ISDIR(st.st_mode)) return fail(kPathNotFound);
    if (r.root) return fail(kAccessDenied);
    std::string full = vfs::fullPath(path);
    for (Task* t : sched::all()) if (r.drive == t->curDrive && t->curDir[r.drive] == full.substr(3)) return fail(kCurrentDir);
    if (!removeEmptyDir(r.host)) return fail(kAccessDenied);
    vfs::changed(r.hostDir);
    notifyChange(0x3A00, full);
    return true;
}

bool changeDir(std::string_view path) {
    vfs::Resolved r;
    struct stat st;
    if (!statPath(path, r, st) || !S_ISDIR(st.st_mode)) return fail(kPathNotFound);
    if (Task* t = sched::cur()) t->curDir[r.drive] = vfs::fullPath(path).substr(3);
    return true;
}

// ---- open and create -----------------------------------------------------------------------------
int openEx(std::string_view path, u8 mode) {
    u8 access = mode & 7, share = mode >> 4 & 7;
    if (access > 2 || share > 4) { fail(kBadAccess); return -1; }
    if (path.empty()) { fail(kFileNotFound); return -1; }
    if (std::string dev = vfs::deviceName(path); !dev.empty()) {
        if (!deviceDirOk(path)) { fail(kPathNotFound); return -1; }
        return openDevice(dev);
    }
    vfs::Resolved r;
    struct stat st;
    if (!statPath(path, r, st)) {
        LOG("file", "open %.*s failed: %d", int(path.size()), path.data(), lastError());
        return -1;
    }
    if (S_ISDIR(st.st_mode) || (access && !(st.st_mode & 0222))) { fail(kAccessDenied); return -1; }
    if (shareConflict(st.st_dev, st.st_ino, access, share)) { fail(share == 0 ? kAccessDenied : kShareViolation); return -1; }
    return openHost(r, path, O_NONBLOCK, access, share);
}

// The file a program is about to copy: it has one open to read that has the same name in another folder.
static std::string copySource(const vfs::Resolved& to) {
    for (const FileRef& f : table().h)
        if (f && f->kind == OpenFile::Disk && f->canRead && parentOf(f->host) != to.hostDir && f->path.substr(f->path.rfind('\\') + 1) == to.dosLeaf) return f->host;
    return {};
}

int createEx(std::string_view path, u16 attr, bool mustNotExist) {
    if (path.empty()) { fail(kPathNotFound); return -1; }
    if (std::string dev = vfs::deviceName(path); !dev.empty()) {
        if (!deviceDirOk(path)) { fail(kPathNotFound); return -1; }
        return openDevice(dev);
    }
    vfs::Resolved r = vfs::resolve(path);
    if (r.err) { fail(kPathNotFound); return -1; }
    if (r.root || (attr & (kDirectory | kLabel)) || r.dosLeaf.empty()) { fail(kAccessDenied); return -1; }
    if (!r.exists && !newNameOk(r)) { fail(kPathNotFound); return -1; }
    struct stat st;
    if (r.exists && stat(r.host.c_str(), &st) == 0) {
        if (mustNotExist) { fail(kFileExists); return -1; }
        if (S_ISDIR(st.st_mode) || !(st.st_mode & 0222)) { fail(kAccessDenied); return -1; }
        if (shareConflict(st.st_dev, st.st_ino, 2, 0)) { fail(kShareViolation); return -1; }
    }
    std::optional<Departed> before;
    if (!r.exists) before = predecessor(r.host);
    std::string source = r.exists ? std::string() : copySource(r);
    if (before && !vfs::hasLongName(source, r.dosLeaf)) source.clear();         // see rename
    const auto name = source.empty() ? std::nullopt : vfs::carriedName(r, source);
    if (name && name->empty()) { fail(kAccessDenied); return -1; }
    if (name) { r.host = *name; before = predecessor(r.host); }
    int h = -1;
    if (before && before->keptAsLink() && restoreLink(r.host, *before)) {
        h = openHost(r, path, O_CREAT, 2, 0);                    // makes the file the link leads to
        if (h < 0) undoRestoreLink(r.host, *before, true);
    }
    // A new file must really be new: one that has just appeared, or that is not listed, is not ours to empty.
    if (h < 0) h = openHost(r, path, r.exists ? O_CREAT | O_TRUNC : O_CREAT | O_EXCL, 2, 0);
    if (h < 0) {
        if (!r.exists && lastError() == kFileExists) { vfs::changed(r.hostDir); if (!mustNotExist) fail(kAccessDenied); }
        return h;
    }
    if (before) writeMetadata(r.host, before->meta);
    // The copy of a private document is private, too. It never gets more rights than any new file.
    if (struct stat made; !source.empty() && stat(source.c_str(), &st) == 0 && stat(r.host.c_str(), &made) == 0)
        chmod(r.host.c_str(), (made.st_mode & st.st_mode & 0777) | (made.st_mode & 0600));
    vfs::changed(r.hostDir);
    if (name) vfs::carried(r);
    vfs::remember(r, path);
    if (attr & (kReadOnly | kHidden | kSystem)) setAttr(path, u8(attr | kArchive));
    else notifyChange(mustNotExist ? 0x5B00 : 0x3C00, path);
    return h;
}

std::string createTemp(std::string_view dir, int& handle) {
    std::string base(dir);
    if (!base.empty() && base.back() != '\\' && base.back() != '/' && base.back() != ':') base += '\\';
    u32 seed = u32(::time(nullptr)) ^ u32(getpid()) << 16;
    for (int i = 0; i < 1000; i++) {
        char name[16];
        snprintf(name, sizeof name, "%08X", seed + u32(i) * 0x9E3779B1u);
        handle = createEx(base + name, 0, true);
        if (handle >= 0) return base + name;
        if (lastError() != kFileExists) break;
    }
    return {};
}

int dup(int fh) {
    FileRef f = get(fh);
    if (!f) { fail(kBadHandle); return -1; }
    return attach(f);
}
bool dupTo(int fh, int target) {
    FileRef f = get(fh);
    if (!f || target < 0 || target >= kMaxHandles) return fail(kBadHandle);
    table().h[size_t(target)] = f;
    mirrorToPsp(sched::cur(), target, true);
    return true;
}
bool commit(int fh) {
    FileRef f = get(fh);
    if (!f) return fail(kBadHandle);
    if (f->kind == OpenFile::Disk && f->written) fsync(f->fd);
    return true;
}

bool lockRange(int fh, u32 off, u32 len, bool lock) {
    FileRef f = get(fh);
    if (!f) return fail(kBadHandle);
    if (f->kind != OpenFile::Disk) return fail(kBadFunction);
    // Open-file-description locks reach other MacWin3 processes as well.
    struct flock fl = {};
    fl.l_start = off;
    fl.l_len = len;
    fl.l_whence = SEEK_SET;
    auto mine = std::find(f->locks.begin(), f->locks.end(), std::pair<u32, u32>(off, len));
    if (!lock) {
        if (mine == f->locks.end()) return fail(kLockViolation);
        f->locks.erase(mine);
        g_locks--;
        fl.l_type = F_UNLCK;
        fcntl(f->fd, F_OFD_SETLK, &fl);
        return true;
    }
    for (auto& [a, n] : f->locks) if (overlaps(off, len, a, n)) return fail(kLockViolation);
    g_locks++;     // make lockedByOther look
    bool busy = lockedByOther(*f, off, len);
    if (!busy && len) {
        fl.l_type = f->canWrite ? F_WRLCK : F_RDLCK;
        busy = fcntl(f->fd, F_OFD_SETLK, &fl) != 0 && (errno == EAGAIN || errno == EACCES);
    }
    if (busy) { g_locks--; return fail(kLockViolation); }
    f->locks.emplace_back(off, len);
    return true;
}

bool getTime(int fh, u16& date, u16& time) {
    FileRef f = get(fh);
    if (!f) return fail(kBadHandle);
    struct stat st;
    time_t t = ::time(nullptr);
    if (f->kind == OpenFile::Disk && fstat(f->fd, &st) == 0) t = st.st_mtime;
    packTime(t, date, time);
    return true;
}
bool setTime(int fh, u16 date, u16 time) {
    FileRef f = get(fh);
    if (!f) return fail(kBadHandle);
    if (f->kind != OpenFile::Disk) return true;
    timeval tv[2];
    tv[0].tv_sec = tv[1].tv_sec = unpackTime(date, time);
    tv[0].tv_usec = tv[1].tv_usec = 0;
    futimes(f->fd, tv);
    return true;
}

bool setHandleCount(int n) {
    if (n < 1 || n > kMaxHandles) return fail(kTooManyOpen);
    table().count = std::max(n, 20);
    return true;
}
int handleCount() { return table().count; }
bool handleOk(int fh) { return get(fh) != nullptr; }

bool truncateHere(int fh) {
    FileRef f = get(fh);
    if (!f) return fail(kBadHandle);
    if (f->kind != OpenFile::Disk) return true;
    if (!f->canWrite) return fail(kAccessDenied);
    off_t pos = lseek(f->fd, 0, SEEK_CUR);
    f->written = true;
    if (pos < 0 || ftruncate(f->fd, pos) != 0) return fail(fromErrno(errno));
    return true;
}

static u16 deviceInfo(const OpenFile& f) {
    switch (f.kind) {
        case OpenFile::Disk: {
            int drive = f.path.size() > 1 && f.path[1] == ':' ? f.path[0] - 'A' : 2;
            return u16((drive & 0x3F) | (f.written ? 0 : 0x40));
        }
        case OpenFile::Nul: return 0x80C4;
        case OpenFile::Con: return 0x80D3;
        case OpenFile::Printer: return 0xA8C0;
        default: return 0x80C0;
    }
}
u16 deviceInfo(int fh) { FileRef f = get(fh); return f ? deviceInfo(*f) : u16(0); }

std::vector<OpenFileInfo> openFiles() {
    std::vector<OpenFileInfo> out;
    std::unordered_map<const OpenFile*, size_t> seen;
    for (Task* t : sched::all()) {
        auto it = g_tables.find(t);
        if (it == g_tables.end()) continue;
        for (const FileRef& f : it->second->h) {
            if (!f) continue;
            auto [known, fresh] = seen.try_emplace(f.get(), out.size());
            if (!fresh) { out[known->second].refs++; continue; }
            OpenFileInfo i;
            i.leaf = f->path.substr(f->path.find_last_of('\\') + 1);
            i.mode = u16(f->access | f->share << 4);
            i.devInfo = deviceInfo(*f);
            i.owner = t;
            struct stat st;
            if (f->kind == OpenFile::Disk && fstat(f->fd, &st) == 0) {
                FileInfo fi = infoFromStat(f->host, st);
                i.attr = fi.attr; i.time = fi.time; i.date = fi.date; i.size = fi.size;
                i.pos = u32(std::max<off_t>(lseek(f->fd, 0, SEEK_CUR), 0));
            }
            out.push_back(std::move(i));
        }
    }
    return out;
}
s64 bytesLeft(int fh) {
    FileRef f = get(fh);
    if (!f || f->kind != OpenFile::Disk) return 0;
    struct stat st;
    off_t pos = lseek(f->fd, 0, SEEK_CUR);
    if (pos < 0 || fstat(f->fd, &st) != 0) return 0;
    return std::max<s64>(st.st_size - pos, 0);
}
bool atEof(int fh) { return bytesLeft(fh) == 0; }
std::string handlePath(int fh) { FileRef f = get(fh); return f ? f->path : std::string(); }

u8* guestBuf(FarPtr p, u32 len, bool write) {
    if (!p.sel() || !mem::valid(p, len ? 1 : 0, write)) return nullptr;
    try { return mem::hugePtr(p, len); } catch (GuestFault&) { return nullptr; }
}

s32 readGuest(int fh, FarPtr buf, u32 n) {
    if (!handleOk(fh)) { fail(kBadHandle); return -1; }
    // Only the bytes really delivered must fit: programs ask for 64K to "read everything".
    FileRef f = get(fh);
    if (f->kind == OpenFile::Disk) {
        if (!f->canRead) { fail(kAccessDenied); return -1; }
        n = u32(std::min<s64>(n, bytesLeft(fh)));
    }
    if (!n) return 0;
    if (f->kind == OpenFile::Serial) n = std::min<u32>(n, 4096);
    u8* p = guestBuf(buf, n, true);
    if (!p) { fail(kAccessDenied); return -1; }
    return vfs::read(fh, p, n);
}
s32 writeGuest(int fh, FarPtr buf, u32 n) {
    if (!handleOk(fh)) { fail(kBadHandle); return -1; }
    if (!n) return truncateHere(fh) ? 0 : -1;
    u8* p = guestBuf(buf, n, false);
    if (!p) { fail(kAccessDenied); return -1; }
    return vfs::write(fh, p, n);
}

// ---- searches ------------------------------------------------------------------------------------
void makeTemplate(std::string_view pat, char out[11]) {
    std::memset(out, ' ', 11);
    std::string up = text::upperStr(pat);
    if (up == "." || up == "..") { std::memcpy(out, up.data(), up.size()); return; }
    size_t dot = up.find('.');
    auto fill = [&](std::string_view s, int at, int len) {
        for (int i = 0; i < len && size_t(i) < s.size(); i++) {
            if (s[size_t(i)] == '*') { std::memset(out + at + i, '?', size_t(len - i)); return; }
            out[at + i] = s[size_t(i)];
        }
    };
    std::string_view v = up;
    fill(v.substr(0, dot), 0, 8);
    if (dot != std::string::npos) fill(v.substr(dot + 1, v.find('.', dot + 1) - dot - 1), 8, 3);
}
bool matchTemplate(const char tmpl[11], std::string_view name) {
    char fcb[11];
    std::memset(fcb, ' ', 11);
    size_t dot = name == "." || name == ".." ? std::string_view::npos : name.find('.');
    std::string_view base = name.substr(0, dot), ext = dot == std::string_view::npos ? std::string_view() : name.substr(dot + 1);
    std::memcpy(fcb, base.data(), std::min<size_t>(base.size(), 8));
    std::memcpy(fcb + 8, ext.data(), std::min<size_t>(ext.size(), 3));
    for (int i = 0; i < 11; i++) if (tmpl[i] != '?' && tmpl[i] != fcb[i]) return false;
    return true;
}

std::string volumeLabel(int drive) { return vfs::driveMounted(drive) ? baseLabel(drive) : std::string(); }
u32 volumeSerial(int drive) {
    u32 h = 0x811C9DC5u;     // FNV-1a over the mount point
    for (u8 c : vfs::driveRoot(drive)) h = (h ^ c) * 0x01000193u;
    return h;
}

bool findNext(FindState& st, FindData& out) {
    if (!st.dirId || st.dirId > g_searchDirs.size()) return fail(kNoMoreFiles);
    SearchDir d = g_searchDirs[st.dirId - 1u];
    Snapshot& s = snapshot(st, d);
    while (st.index < s.entries.size()) {
        const vfs::Entry& e = s.entries[st.index++];
        if (!matchTemplate(st.tmpl, e.dos)) continue;
        std::string host = d.host == "/" ? "/" + e.host : d.host + "/" + e.host;
        struct stat sb;
        if (stat(host.c_str(), &sb) != 0) continue;       // deleted meanwhile, or a dangling link
        if (e.link && S_ISDIR(sb.st_mode) && !(st.attr & kLinks) && std::memchr(st.tmpl, '?', sizeof st.tmpl)) continue;
        FileInfo i = infoFromStat(host, sb);
        if (i.attr & ~st.attr & (kHidden | kSystem | kDirectory)) continue;
        out.info = i;
        out.name = e.dos;
        return true;
    }
    std::erase_if(g_snaps, [&](const Snapshot& x) { return x.id == st.snapshot; });
    return fail(kNoMoreFiles);
}

bool findFirst(std::string_view pattern, u8 attr, FindState& st, FindData& out) {
    st = FindState{};
    st.attr = attr;
    std::string p(pattern);
    if (std::string dev = vfs::deviceName(p); !dev.empty()) {
        if (!deviceDirOk(p)) return fail(kPathNotFound);
        out = FindData{};
        out.info.attr = 0x40;
        packTime(::time(nullptr), out.info.date, out.info.time);
        out.name = dev;
        return true;
    }
    size_t cut = p.find_last_of("\\/:");
    std::string dir = cut == std::string::npos ? "" : p.substr(0, cut + 1), leaf = cut == std::string::npos ? p : p.substr(cut + 1);
    vfs::Resolved r = vfs::resolve(dir.empty() ? "." : dir);
    if (r.err || !r.exists) return fail(kPathNotFound);
    if ((attr & 0x3F) == kLabel) {
        out = FindData{};
        std::string label = volumeLabel(r.drive);
        if (label.empty() || !r.root) return fail(kNoMoreFiles);
        out.name = label.size() > 8 ? label.substr(0, 8) + "." + label.substr(8) : label;
        out.info.attr = kLabel;
        packTime(::time(nullptr), out.info.date, out.info.time);
        return true;
    }
    if (leaf.empty()) return fail(kNoMoreFiles);
    if (leaf.find_first_of("*?") == std::string::npos && leaf != "." && leaf != "..") {
        // Without wildcards a long name works as well; report it under its alias.
        std::string full = vfs::fullPath(p);
        leaf = full.substr(full.rfind('\\') + 1);
    }
    st.dirId = internDir(r.drive, r.host, r.root);
    makeTemplate(leaf, st.tmpl);
    return findNext(st, out);
}

bool diskSpace(int drive, DiskSpace& out) {
    if (!vfs::driveMounted(drive)) return fail(kBadDrive);
    struct statvfs vs;
    if (statvfs(vfs::driveRoot(drive).c_str(), &vs) != 0) return fail(kNotReady);
    // Reported as at most 2 GB: programs multiply the three numbers in signed 32-bit arithmetic.
    u64 cluster = u64(out.secPerCluster) * out.bytesPerSec;
    u64 total = u64(vs.f_blocks) * vs.f_frsize / cluster, avail = u64(vs.f_bavail) * vs.f_frsize / cluster;
    out.clusters = u16(std::min<u64>(total, 0xFFF0));
    out.freeClusters = u16(std::min<u64>(avail, 0xF000));
    return true;
}

std::string pathFromOem(std::string_view s) {
    if (std::all_of(s.begin(), s.end(), [](char c) { return u8(c) < 0x80; })) return std::string(s);
    std::string conv = text::oemToAnsi(s), raw(s);
    if (raw.find_first_of("*?") != std::string::npos) return conv;
    vfs::Resolved a = vfs::resolve(conv);
    if (!a.err && a.exists) return conv;
    vfs::Resolved b = vfs::resolve(raw);
    if (!b.err && b.exists) return raw;
    // Neither exists: a string with letters that have no place in OEM names was meant as Windows text.
    return conv.find('?') != std::string::npos || (a.err && !b.err) ? raw : conv;
}

void installTaskCleanup() { sched::onTaskExit([](Task& t) { closeTable(t); }); }
}  // namespace dos

// ---- the contract API (module.h) -----------------------------------------------------------------
namespace vfs {
int open(std::string_view p, int mode) { return dos::openEx(p, u8(mode)); }
int create(std::string_view p, u16 attr) { return dos::createEx(p, attr, false); }

int read(int fh, void* buf, u32 n) {
    using dos::OpenFile;
    dos::FileRef f = dos::get(fh);
    if (!f) { dos::fail(dos::kBadHandle); return -1; }
    if (f->kind == OpenFile::Disk) {
        if (!f->canRead) { dos::fail(dos::kAccessDenied); return -1; }
        if (dos::g_locks) {
            off_t pos = lseek(f->fd, 0, SEEK_CUR);
            if (dos::lockedByOther(*f, u32(pos), n)) { dos::fail(dos::kLockViolation); return -1; }
        }
    } else if (f->kind != OpenFile::Serial) {
        return 0;
    }
    u32 done = 0;
    while (done < n) {
        ssize_t k = ::read(f->fd, static_cast<u8*>(buf) + done, std::min<u32>(n - done, 1u << 30));
        if (k < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || done) break;
            dos::fail(dos::fromErrno(errno));
            return -1;
        }
        if (k == 0) break;
        done += u32(k);
        if (f->kind == OpenFile::Serial) break;
    }
    return int(done);
}

int write(int fh, const void* buf, u32 n) {
    using dos::OpenFile;
    dos::FileRef f = dos::get(fh);
    if (!f) { dos::fail(dos::kBadHandle); return -1; }
    switch (f->kind) {
        case OpenFile::Nul: case OpenFile::Aux: return int(n);
        case OpenFile::Con: dos::console(fh, static_cast<const u8*>(buf), n); return int(n);
        case OpenFile::Printer: if (!dos::openSpool(*f)) return int(n); break;
        default: break;
    }
    if (f->kind == OpenFile::Disk) {
        if (!f->canWrite) { dos::fail(dos::kAccessDenied); return -1; }
        if (dos::g_locks) {
            off_t pos = lseek(f->fd, 0, SEEK_CUR);
            if (dos::lockedByOther(*f, u32(pos), n)) { dos::fail(dos::kLockViolation); return -1; }
        }
    }
    f->written = true;
    u32 done = 0;
    while (done < n) {
        ssize_t k = ::write(f->fd, static_cast<const u8*>(buf) + done, std::min<u32>(n - done, 1u << 30));
        if (k < 0) {
            if (errno == EINTR) continue;
            // A full disk is not an error for DOS: the byte count is just short.
            if (errno == ENOSPC || errno == EDQUOT || errno == EAGAIN || done) break;
            dos::fail(dos::fromErrno(errno));
            return -1;
        }
        done += u32(k);
    }
    return int(done);
}

s32 seek(int fh, s32 off, int whence) {
    dos::FileRef f = dos::get(fh);
    if (!f) { dos::fail(dos::kBadHandle); return -1; }
    if (whence < 0 || whence > 2) { dos::fail(dos::kBadFunction); return -1; }
    if (f->kind != dos::OpenFile::Disk) return 0;
    s64 base = 0;
    struct stat st;
    if (whence == 1) base = lseek(f->fd, 0, SEEK_CUR);
    if (whence == 2) base = fstat(f->fd, &st) == 0 ? s64(st.st_size) : 0;
    s64 pos = base + (whence == 0 ? s64(u32(off)) : s64(off));
    if (pos < 0 || pos > 0x7FFFFFFF || lseek(f->fd, pos, SEEK_SET) < 0) { dos::fail(0x19); return -1; }
    return s32(pos);
}

bool close(int fh) {
    dos::FileRef f = dos::get(fh);
    if (!f) return dos::fail(dos::kBadHandle);
    dos::table().h[size_t(fh)] = nullptr;
    dos::mirrorToPsp(sched::cur(), fh, false);
    LOG("file", "close %d %s", fh, f->path.c_str());
    return true;
}

bool readAll(std::string_view dosPath, std::vector<u8>& out) {
    out.clear();
    Resolved r = resolve(dosPath);
    if (r.err || !r.exists) return dos::fail(r.err ? dos::kPathNotFound : dos::kFileNotFound);
    int fd = ::open(r.host.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return dos::fail(dos::fromErrno(errno));
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= 0x7FFFFFFF;
    if (ok) {
        out.resize(size_t(st.st_size));
        size_t done = 0;
        while (done < out.size()) {
            ssize_t k = ::read(fd, out.data() + done, out.size() - done);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) break;
            done += size_t(k);
        }
        out.resize(done);
    }
    ::close(fd);
    return ok || dos::fail(dos::kAccessDenied);
}
}  // namespace vfs
