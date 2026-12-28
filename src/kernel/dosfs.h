// Private interface between vfs.cpp (paths), dosfile.cpp (handles, directory search), dos.cpp
// (interrupts), profile.cpp and fileapi.cpp. Everything runs with the baton held. Path arguments are
// Windows-1252 DOS paths unless the name says "host" (UTF-8).
#pragma once
#include <sys/stat.h>

#include <mutex>

#include "kernel/module.h"

namespace dos {

enum Err : u16 {
    kNone = 0, kBadFunction = 1, kFileNotFound = 2, kPathNotFound = 3, kTooManyOpen = 4, kAccessDenied = 5,
    kBadHandle = 6, kNoMemory = 8, kBadBlock = 9, kBadEnv = 10, kBadFormat = 11, kBadAccess = 12, kBadData = 13,
    kBadDrive = 15, kCurrentDir = 16, kNotSameDevice = 17, kNoMoreFiles = 18, kWriteProtect = 19, kNotReady = 21,
    kGeneralFailure = 31, kShareViolation = 32, kLockViolation = 33, kFileExists = 80, kCannotMake = 82,
};

// Remembers e as the task's last DOS error (INT 21h AH=59h). The bool form always returns false.
void setError(u16 e);
u16 lastError();
bool fail(u16 e);
u16 fromErrno(int e);

enum Attr : u8 { kReadOnly = 1, kHidden = 2, kSystem = 4, kLabel = 8, kDirectory = 16, kArchive = 32,
                 kLinks = 128 };                         // findFirst only: see there

struct FileInfo {
    u8 attr = 0;
    u16 time = 0, date = 0;
    u32 size = 0;
};
FileInfo infoFromStat(const std::string& host, const struct stat& st);
// What belongs to a document besides its contents and survives when a program saves it by writing a new file.
struct Metadata {
    bool valid = false;
    mode_t mode = 0;
    gid_t group = 0;
    timespec born{};
    std::vector<std::pair<std::string, std::string>> attrs;     // extended attributes: tags, comments, icons
    std::shared_ptr<void> acl;
    bool noAcl = false;                                         // known to have none
};
Metadata readMetadata(const std::string& host);
void writeMetadata(const std::string& host, const Metadata& m);
void packTime(time_t t, u16& date, u16& time);
time_t unpackTime(u16 date, u16 time);

// --- path level operations; false/-1 on error with setError()
bool getInfo(std::string_view path, FileInfo& out);
bool exists(std::string_view path);                      // file (not directory)
bool isDir(std::string_view path);
bool setAttr(std::string_view path, u8 attr);
bool remove(std::string_view path);
bool rename(std::string_view from, std::string_view to);
bool makeDir(std::string_view path);
bool removeDir(std::string_view path);
bool changeDir(std::string_view path);                   // of the drive named in path (or the current one)

// Tells the shell (KERNEL.FileCDR) about a change that has been made. function is the INT 21h code << 8;
// other is the new name for a rename.
void notifyChange(u16 function, std::string_view path, std::string_view other = {});

// --- handles (per task)
int openEx(std::string_view path, u8 mode);              // mode: DOS access + sharing bits
int createEx(std::string_view path, u16 attr, bool mustNotExist);
std::string createTemp(std::string_view dir, int& handle);   // INT 21h AH=5Ah
int dup(int fh);
bool dupTo(int fh, int target);
bool commit(int fh);
bool lockRange(int fh, u32 off, u32 len, bool lock);
bool getTime(int fh, u16& date, u16& time);
bool setTime(int fh, u16 date, u16 time);
bool setHandleCount(int n);
int handleCount();
bool handleOk(int fh);
bool truncateHere(int fh);                               // write of zero bytes
u16 deviceInfo(int fh);                                  // IOCTL 4400h word
bool atEof(int fh);
s64 bytesLeft(int fh);                                   // from the file pointer to the end; 0 for devices
std::string handlePath(int fh);                          // full DOS path

// Snapshot of everything that is open in any task, for the DOS system file table.
struct OpenFileInfo {
    std::string leaf;        // 8.3 name or device name
    u16 refs = 1, mode = 0, devInfo = 0, time = 0, date = 0;
    u8 attr = 0;
    u32 size = 0, pos = 0;
    Task* owner = nullptr;
};
std::vector<OpenFileInfo> openFiles();

// Guest buffer access that never throws: nullptr when any byte is invalid.
u8* guestBuf(FarPtr p, u32 len, bool write);
// Reads/writes a guest buffer; returns the count or -1 with setError().
s32 readGuest(int fh, FarPtr buf, u32 n);
s32 writeGuest(int fh, FarPtr buf, u32 n);

// --- directory search
struct FindData {
    FileInfo info;
    std::string name;      // 8.3, cp1252
};
struct FindState {         // what survives in the 21 reserved bytes of a DTA
    u16 dirId = 0;         // interned host directory + drive
    u16 snapshot = 0;      // cached listing, may have been evicted
    u16 index = 0;
    u8 attr = 0;
    char tmpl[11] = {};    // FCB style pattern
};
// Symbolic links to folders are left out of a search with wildcards. Windows programs know no links: one that deletes
// or moves a folder with all it contains would empty the place the link leads to, and a link to a parent folder would
// keep a search busy for ever. Under its name such a folder is found. attr | kLinks shows them all the same; it is for
// lists the user picks a folder from.
bool findFirst(std::string_view pattern, u8 attr, FindState& st, FindData& out);
bool findNext(FindState& st, FindData& out);
void makeTemplate(std::string_view pattern, char out[11]);
bool matchTemplate(const char tmpl[11], std::string_view name);
std::string volumeLabel(int drive);
u32 volumeSerial(int drive);
struct DiskSpace { u16 secPerCluster = 64, bytesPerSec = 512, clusters = 0, freeClusters = 0; };
bool diskSpace(int drive, DiskSpace& out);

// --- conventional memory: a block of arena below 1 MB, so that real mode segments exist (DPMI 0100h,
// GlobalDosAlloc). Returns the linear address (paragraph aligned) or 0.
u32 dosMemAlloc(u32 size);
bool dosMemFree(u32 base);
u32 dosMemLargest();

void installTaskCleanup();                               // closes a dying task's files; called by dosInit

// Selector for a real mode paragraph (DPMI 0002h; also right for __0040H, __B800H ...). Permanent, one per
// paragraph. Asking for 0x40 starts the BIOS tick counter at 40:6C.
u16 segmentSelector(u16 paragraph);

// Lets TOOLHELP see CPU faults before the default handling. Returns true when it redirected the guest.
using FaultFilter = bool (*)(Cpu& c, const GuestFault& f);
void setFaultFilter(FaultFilter f);

// OEM text from INT 21h -> cp1252. Falls back to the raw bytes when only those name an existing file,
// because many C programs pass Windows strings straight to DOS.
std::string pathFromOem(std::string_view s);

std::string envVar(std::string_view name);               // from the task's environment, "" if missing

// [intl] settings used by INT 21h AH=38h/65h.
struct Country {
    u16 code = 1, codePage = 437, dateFormat = 0;
    std::string currency = "$", thousand = ",", decimal = ".", dateSep = "/", timeSep = ":", list = ",";
    u8 currencyFormat = 0, currencyDigits = 2, timeFormat = 0;
};
Country country();
}  // namespace dos

namespace vfs {
struct Resolved {
    u16 err = 0;            // 0, or kPathNotFound / kBadDrive
    int drive = -1;
    bool exists = false;
    bool root = false;
    std::string host;       // path of the object, or the path to create
    std::string hostDir;    // parent (== host for the root)
    std::string dosLeaf;    // 8.3 upper-case last component
};
Resolved resolve(std::string_view dosPath);
struct Entry { std::string host, dos; bool link = false; };   // leaf names; link: a symbolic link
// Hidden dotfiles skipped, sorted. shown: a program gets the names and may use them later.
std::vector<Entry> list(const std::string& hostDir, bool shown);
bool driveMounted(int drive);
std::string driveRoot(int drive);
void changed(const std::string& hostDir);                // our own modification: drop the cached listing
void remember(const Resolved& r, std::string_view dosPath);   // after a file was created under this path
// A program that moves or copies a file to another folder gives it the alias it had. There the alias may belong to a
// document that is gone, whose long name the file must not get. carriedName is the path with the name of source, or
// with just the alias if that name is not free or source is not known (""), and nothing if r.host is right already or a
// program here chose the name for this alias. It is "" if another app has a document under this alias there, which
// this process does not know by it: then the file must not come. carried makes the alias lead to r.host, after the file is there.
std::optional<std::string> carriedName(const Resolved& r, const std::string& source);
void carried(const Resolved& r);
bool hasLongName(const std::string& host, const std::string& dosLeaf);  // or is the alias the name itself?
// Upper-case device name ("NUL", "LPT1") when the last component names a character device, else "".
std::string deviceName(std::string_view dosPath);
bool valid83(std::string_view upperName);
std::string truncate83(std::string_view upperName);      // what DOS makes of an over-long name

// Guards the tables of the DOS layer, INI files included: the main thread converts paths and reads settings, too.
std::recursive_mutex& mutex();
// Keeps other MacWin3 processes away while a file they share is read, changed and written back: INI files, REG.DAT,
// the table of short names. Can be nested. Waits three seconds at most, so that a process that hangs does not stop
// all the others.
class FolderLock {
public:
    explicit FolderLock(const std::string& hostDir);
    ~FolderLock();
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
private:
    std::unique_lock<std::recursive_mutex> guard_;
    dev_t dev_ = 0;
    ino_t ino_ = 0;
};
}  // namespace vfs

namespace kernel {
bool int21(Cpu& c);
void registerFileApi(api::ModuleDef& m);
// Profile access with the NULL semantics of the API. key == nullptr lists the keys ("a\0b\0"),
// section == nullptr lists the sections; found tells an empty value from a missing one.
std::string profileQuery(const char* section, const char* key, std::string_view file, bool& found);
void flushProfiles();
std::string profilePath(std::string_view file);          // DOS path of the INI file
std::string defaultWinIni();                             // initial files of a new container (CRLF text)
std::string defaultSystemIni();
std::string defaultControlIni();
std::string defaultControlInf();
std::string defaultSetupInf();
}  // namespace kernel
