// NE modules, resources, global/local heaps. Implemented in src/kernel; used by USER, GDI and ext.
#pragma once
#include "core/api.h"
#include "core/task.h"

struct ResId {  // integer id or upper-case name
    u16 id = 0;
    std::string name;
    ResId() = default;
    ResId(u16 i) : id(i) {}
    ResId(std::string n) : name(std::move(n)) {}
    // Decodes MAKEINTRESOURCE / string / "#123".
    static ResId fromGuest(FarPtr p);
    bool isInt() const { return name.empty(); }
    bool operator==(const ResId&) const = default;
    std::string debug() const;
};
enum ResType : u16 { RT_CURSOR = 1, RT_BITMAP, RT_ICON, RT_MENU, RT_DIALOG, RT_STRING, RT_FONTDIR,
                     RT_FONT, RT_ACCELERATOR, RT_RCDATA, RT_GROUP_CURSOR = 12, RT_GROUP_ICON = 14, RT_VERSION = 16 };

struct NeSegment {
    u16 flags = 0;          // NE segment flags (1 = data, 0x10 moveable, 0x100 relocs, 0x1000 discardable)
    u32 fileOff = 0, fileLen = 0, minAlloc = 0;
    u16 sel = 0;            // 0 while not loaded
};
struct NeEntry { u8 flags = 0; u8 seg = 0; u16 off = 0; };   // seg 0xFE = constant
struct NeResource { ResId type, name; u32 fileOff = 0, size = 0; u16 flags = 0; u16 handle = 0; };

struct Module {
    HMODULE16 h = 0;                   // selector of the guest-visible module database
    std::string name;                  // upper case module name
    std::string description;
    std::string dosPath;               // full DOS path, upper case
    std::string hostPath;              // UTF-8
    bool builtin = false;              // implemented natively (USER, GDI ...)
    bool isDll = false;
    int usage = 0;
    u16 neFlags = 0, expVer = 0x0300, autoDataSeg = 0;
    HINST16 dgroup = 0;                // last instance's data segment (DLL: the only one)
    u16 heapSize = 0, stackSize = 0, csSeg = 0, ipOff = 0, ssSeg = 0, spOff = 0;
    std::vector<NeSegment> segs;       // index 0 = segment 1
    std::vector<NeEntry> entries;      // index 0 = ordinal 1; seg 0 = unused
    std::vector<std::pair<std::string, u16>> names;  // export name -> ordinal
    std::vector<std::string> imports;
    std::vector<NeResource> resources;
    std::vector<u8> image;             // whole file
};

namespace kernel {
void registerApi();                    // KERNEL + small system modules; src/kernel/kernel.cpp
void dosInit();                        // INT 21h etc.

// --- modules
struct LoadError { u16 code; std::string detail; };         // code < 32, as WinExec/LoadLibrary return
Module* findModule(std::string_view nameOrPath);
Module* moduleFrom(u16 hModuleOrInstance);                   // accepts HMODULE, HINSTANCE, any segment sel
Module* loadModule(const std::string& dosOrName, HINST16* outInst, LoadError* err);
void freeModule(Module* m);
FarPtr procAddress(Module* m, std::string_view name);
FarPtr procAddress(Module* m, u16 ordinal);
const std::vector<Module*>& modules();
// Starts a program: returns the new hInstance (>=32) or an error code. cmdLine without program name.
u16 winExec(const std::string& dosPath, const std::string& cmdLine, u16 cmdShow, bool waitForInit = true);

// --- resources (raw access without guest allocation). data points into Module::image.
struct ResView { const u8* data = nullptr; u32 size = 0; explicit operator bool() const { return data; } };
ResView findResource(HINST16 hInst, const ResId& type, const ResId& name);
std::string loadString(HINST16 hInst, u16 id);               // cp1252, empty if missing

// --- global heap (GMEM_* flags as in the SDK)
u16 globalAlloc(u16 flags, u32 size, u16 owner = 0);          // owner: module or task; 0 = current task
u16 globalReAlloc(u16 h, u32 size, u16 flags);
u16 globalFree(u16 h);                                        // 0 on success
FarPtr globalLock(u16 h);
bool globalUnlock(u16 h);
u32 globalSize(u16 h);
u16 globalFlags(u16 h);
u16 globalHandle(u16 selOrHandle);                            // handle that owns a selector, 0 if none
void globalFreeOwner(u16 owner);

// --- local heap inside any data segment (DS-relative near handles)
bool localInit(u16 seg, u16 start, u16 end);
u16 localAlloc(u16 seg, u16 flags, u16 size);
u16 localReAlloc(u16 seg, u16 h, u16 size, u16 flags);
u16 localFree(u16 seg, u16 h);
u16 localLock(u16 seg, u16 h);                                // near pointer or 0
bool localUnlock(u16 seg, u16 h);
u16 localSize(u16 seg, u16 h);
u16 localHandle(u16 seg, u16 nearPtr);

// --- atoms
ATOM16 globalAddAtom(std::string_view s);
ATOM16 globalFindAtom(std::string_view s);
std::string globalAtomName(ATOM16 a);                         // "" when missing; integer atoms "#n"
ATOM16 globalDeleteAtom(ATOM16 a);

// --- profile files (WIN.INI when file is empty)
std::string profileString(std::string_view section, std::string_view key, std::string_view def, std::string_view file = {});
int profileInt(std::string_view section, std::string_view key, int def, std::string_view file = {});
bool writeProfileString(std::string_view section, const char* key, const char* value, std::string_view file = {});
}  // namespace kernel

namespace vfs {  // DOS paths <-> host paths (src/kernel/vfs.cpp)
// Drives: C: = the MacWin3 container (C:\WINDOWS, C:\WINDOWS\SYSTEM, C:\WINDOWS\TEMP), D: = folder of the
// program being run, H: = user's home folder, Z: = "/". More may be mounted at run time.
void init(const std::string& containerDir);
void mount(char drive, const std::string& hostDir);
// Absolute upper-case DOS path relative to the current task's drive and directory.
std::string fullPath(std::string_view dosPath);
// Host path for a DOS path; components are matched case-insensitively and by 8.3 alias. When the last
// component does not exist, returns the path to create (long names registered by toDos are honoured).
std::optional<std::string> toHost(std::string_view dosPath);
// Shortest DOS path for a host path (may not exist yet - then a long-name alias is reserved so that
// creating it through the DOS name yields the long name on disk).
std::string toDos(const std::string& hostPath);
std::string windowsDir();   // "C:\\WINDOWS"
std::string systemDir();    // "C:\\WINDOWS\\SYSTEM"
// Program / library search order: cwd, windows, system, module dir, PATH. Returns a full DOS path.
std::optional<std::string> searchPath(std::string_view name);

int open(std::string_view dosPath, int mode);          // guest file handle or -1 (error in Task)
int create(std::string_view dosPath, u16 attr);
int read(int fh, void* buf, u32 n);
int write(int fh, const void* buf, u32 n);
s32 seek(int fh, s32 off, int whence);
bool close(int fh);
bool readAll(std::string_view dosPath, std::vector<u8>& out);
}
