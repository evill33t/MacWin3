// Private interface between kernel.cpp, ne.cpp, heap.cpp, resource.cpp, atom.cpp and taskapi.cpp.
// Everything here runs with the guest baton held.
#pragma once
#include <algorithm>
#include <list>
#include <map>
#include <unordered_map>
#include <utility>

#include "common/log.h"
#include "common/win16_consts.h"
#include "kernel/module.h"

namespace kernel {

// Registers a handler unless kernel-b (registerFileApi) already provided that ordinal.
class Exports {
public:
    explicit Exports(api::ModuleDef& m) : m_(m) {
        for (const api::Export& e : m.exports) taken_.push_back(e.ordinal);
        std::sort(taken_.begin(), taken_.end());
    }
    bool free(u16 ord) const { return !std::binary_search(taken_.begin(), taken_.end(), ord); }
    template <class F> void fn(u16 ord, const char* name, F f) { if (free(ord)) m_.fn(ord, name, f); }
    void raw(u16 ord, const char* name, u16 popArgs, api::RawFn f) { if (free(ord)) m_.raw(ord, name, popArgs, std::move(f)); }
    void equate(u16 ord, const char* name, u16 v) { if (free(ord)) m_.equate(ord, name, v); }
    void address(u16 ord, const char* name, FarPtr p) { if (free(ord)) m_.address(ord, name, p); }
private:
    api::ModuleDef& m_;
    std::vector<u16> taken_;
};
void registerHeapApi(Exports& x);       // heap.cpp: global heap, selectors, pointer validation
void registerLocalApi(Exports& x);      // heap.cpp: local heap
void registerModuleApi(Exports& x);     // ne.cpp
void registerResourceApi(Exports& x);   // resource.cpp
void registerAtomApi(Exports& x);       // atom.cpp
void registerTaskApi(Exports& x);       // taskapi.cpp

// ---- modules -------------------------------------------------------------------------------------
// Every Module is allocated by ne.cpp as a Mod, so the cast in mod() is always valid.
struct Mod : Module {
    std::unordered_map<std::string, u16> nameIndex;   // upper-case export name -> ordinal
    std::vector<Module*> deps;                        // implicitly linked libraries, one usage each
    std::vector<Module*> importMods;                  // by module reference index; nullptr = missing
    std::vector<HINST16> instances;                   // live DGROUPs, oldest first
    std::vector<u16> resOff;                          // HRSRC of resources[i]
    std::vector<int> resRefs;                         // LoadResource count of resources[i]
    std::vector<Module*> inits;                       // libraries loaded along with this module, LibMain pending
    std::map<u16, FarPtr> resHandlers;                // SetResourceHandler, by integer type
    std::map<std::string, FarPtr> resHandlersNamed;
    u16 staticSize = 0;                               // initialised data + bss of DGROUP
    u16 dbSegTable = 0;                               // offset of the segment table in the module database
    bool initPending = false;                         // LibMain has not run yet
    bool unloading = false;
    bool selfLoading = false;
    bool dgroupUsed = false;                          // a program has run in the current DGROUP
    int selfLoadFile = -1;
};
inline Mod* mod(Module* m) { return static_cast<Mod*>(m); }

struct SegRef { Module* module = nullptr; int seg = 0; };  // seg is 1-based, 0 = not a module segment
SegRef segmentOf(u16 sel);
std::string describeAddress(FarPtr p);                    // "SOL 1:0A3C (WNDPROC+1C)"
Module* callerModule();                                   // module of the code that called the current API
void ensureBuiltins();

// Program start, used by winExec: maps the file, runs no guest code except the loader of self-loading
// programs. The caller owns one usage of the module.
Module* loadProgram(const std::string& dosPath, LoadError& err);
// Data segment for one more running copy. The first copy uses the segment created by the loader.
HINST16 addInstance(Module* m, HINST16& prev, LoadError& err);
void removeInstance(Module* m, HINST16 hInst);
// Runs the LibMain functions queued while root was loaded, dependencies first. False when one refused.
bool runInits(Module* root, LoadError& err);
FarPtr entryAddress(Mod& m, u16 ordinal);

FarPtr makeProcInstance(FarPtr proc, HINST16 hInst);
void freeProcInstance(FarPtr thunk);
void freeProcInstances(HINST16 hInst);
void biosClockNeeded();                                   // starts the 18.2 Hz counter at 0040:006C
void initLowMemory(Exports& x);                           // BIOS data area, ROM and video selectors

// ---- debugger notifications ------------------------------------------------------------------------
// Set by TOOLHELP while a program listens (NotifyRegister), null otherwise. id is an NFY_ code; true means
// that a listener claimed the event. It may be called at any time a task runs, even before it has a stack.
extern bool (*g_notify)(u16 id, u32 data);
inline bool notify(u16 id, u32 data) { return g_notify && g_notify(id, data); }
void notifyWords(u16 id, std::initializer_list<u16> words);   // data = structure of these words behind dwSize

// ---- heap ----------------------------------------------------------------------------------------
struct GBlock {
    u16 sel = 0;          // first selector
    u16 handle = 0;       // sel for fixed blocks, sel & ~1 for movable ones
    u32 base = 0, size = 0;
    int tiles = 1;        // selectors in use, one per started 64K
    u16 flags = 0;        // GMEM_* as given
    u16 owner = 0;        // task or module handle
    u8 desc = 0;          // mem::DescFlags
    u8 locks = 0, pageLocks = 0;
    bool movable = false, discarded = false;
    bool pinned = false;  // module segments and resources: never discarded or freed by the guest
    bool dosMem = false;  // below 1 MB
};
constexpr u16 kSystemOwner = 0xFFFF;
GBlock* blockFrom(u16 handleOrSel);
// desc = descriptor flags; reserve = linear bytes kept so that the block can grow without moving.
u16 globalAllocEx(u16 flags, u32 size, u16 owner, u8 desc, u32 reserve = 0);
u16 globalDosAllocEx(u32 size, u16 owner);                // fixed block below 1 MB, 0 when there is no room
u16 globalFreeEx(u16 h, bool force);
void setBlockOwner(u16 h, u16 owner);
u16 currentOwner();
void forEachBlock(const std::function<void(GBlock&)>& f);
// Call after changing descriptors that running or suspended tasks may have cached.
void selectorsChanged(u16 first, int count);

struct LocalHeapSpace { u32 size = 0, freeNow = 0, freeMax = 0; };  // freeMax: if DGROUP grew to 64K
bool localHeapSpace(u16 seg, LocalHeapSpace& out);

// ---- resources and atoms ---------------------------------------------------------------------------
void resourceBlockGone(u16 owner);                        // module unloaded
void releaseCachedResources();                            // memory is short: drop resources with count 0
void dropLocalAtoms(u16 seg);

// ---- tasks -----------------------------------------------------------------------------------------
struct KTask {
    Task* task = nullptr;
    int events = 1;                                       // the start event
    u16 stackSize = 0, heapSize = 0;
    u16 ss = 0, sp = 0;                                   // initial stack
    u16 heapStart = 0;                                    // first DGROUP byte after data (and stack)
    u16 queue = 0;                                        // GetTaskQueue
    FarPtr signalProc, sigHandler;
    u16 sigAction = 0;
    std::vector<std::pair<u16, u16>> savedStacks;         // SwitchStackTo
    u16 spareStack = 0;                                   // for the clean-up of a program that has lost its own
    std::vector<u16> ownedSelectors;                      // PSP alias, environment
    u16 priority = 0;
    bool locked = false;
};
KTask& ktask(Task* t);
void taskMessage(const std::string& title, const std::string& text);  // honours SetErrorMode
void terminateTask(u16 code);                                          // throws TaskExit

std::string baseName(std::string_view path);                           // "C:\\A\\B.EXE" -> "B.EXE"
std::string stem(std::string_view path);                               // -> "B"
std::string extension(std::string_view path);                          // -> ".EXE", "" if none
std::string dirName(std::string_view path);                            // -> "C:\\A"

}  // namespace kernel
