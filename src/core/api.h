// API registry and marshalling between 16-bit guest code and native C++ handlers.
#pragma once
#include <initializer_list>
#include <type_traits>
#include <utility>

#include "core/cpu.h"

// The CPU of the running task. Valid only while the caller holds the guest baton (see core/task.h).
Cpu& cpu();

namespace api {

using RawFn = std::function<void(Cpu&)>;

// Host entry points live in one kHost code segment; entry i is at offset i*4.
FarPtr addHostEntry(RawFn fn, std::string debugName);  // far-callable; handler must do its own return
bool isHostEntry(FarPtr p);
const std::string& hostEntryName(FarPtr p);

// --- argument marshalling -------------------------------------------------------------------------
template <class T> constexpr u16 argSize() {
    static_assert(std::is_same_v<T, u16> || std::is_same_v<T, s16> || std::is_same_v<T, u32> ||
                  std::is_same_v<T, s32> || std::is_same_v<T, FarPtr>, "handler args must be u16/s16/u32/s32/FarPtr");
    return sizeof(T) <= 2 ? 2 : 4;
}
template <class T> T fetchArg(Cpu& c, u16 off) {
    FarPtr p(c.ss(), u16(c.sp() + off));
    if constexpr (std::is_same_v<T, FarPtr>) return mem::rdFar(p);
    else return mem::rd<T>(p);
}
template <class R> void setResult(Cpu& c, R r) {
    if constexpr (std::is_same_v<R, FarPtr>) c.dxax(r.v);
    else if constexpr (sizeof(R) == 4) c.dxax(u32(r));
    else c.ax(u16(r));
}
// Pops the far return address plus popArgs bytes and resumes the caller.
void farReturn(Cpu& c, u16 popArgs);

template <class R, class... A, size_t... I>
void invokePascal(Cpu& c, R (*fn)(A...), std::index_sequence<I...>) {
    constexpr u16 total = (u16(0) + ... + argSize<A>());
    constexpr size_t n = sizeof...(A);
    // Pascal pushes left to right: the last argument is nearest the return address.
    [[maybe_unused]] u16 offs[n + 1] = {};
    [[maybe_unused]] constexpr u16 sizes[n + 1] = {argSize<A>()..., 0};
    u16 o = 4;
    for (size_t i = n; i-- > 0;) { offs[i] = o; o = u16(o + sizes[i]); }
    if constexpr (std::is_void_v<R>) { fn(fetchArg<A>(c, offs[I])...); }
    else { R r = fn(fetchArg<A>(c, offs[I])...); setResult(c, r); }
    farReturn(c, total);
}

// --- module definitions ---------------------------------------------------------------------------
struct Export {
    u16 ordinal = 0;
    std::string name;       // upper case
    FarPtr addr;            // thunk address; for equates only off() is meaningful
    bool isEquate = false;
    u16 argBytes = 0;
    bool implemented = false;
};

class ModuleDef {
public:
    std::string name;
    std::vector<Export> exports;

    // Pascal function with typed args, e.g. m.fn(57, "REGISTERCLASS", &RegisterClass).
    template <class R, class... A> void fn(u16 ord, const char* nm, R (*f)(A...)) {
        constexpr u16 total = (u16(0) + ... + argSize<A>());
        define(ord, nm, total, [f](Cpu& c) { invokePascal(c, f, std::index_sequence_for<A...>{}); });
    }
    // Register-based or cdecl function: handler reads c, and popArgs bytes are removed afterwards
    // (0 for cdecl). Use api::stackArg for stack parameters.
    void raw(u16 ord, const char* nm, u16 popArgs, RawFn f);
    // Absolute value export (__AHINCR and friends).
    void equate(u16 ord, const char* nm, u16 value);
    // Guest data or code address exported as is.
    void address(u16 ord, const char* nm, FarPtr p);

private:
    void define(u16 ord, const char* nm, u16 argBytes, RawFn wrapped);
};

template <class T> T stackArg(Cpu& c, int byteOffset) { return fetchArg<T>(c, u16(4 + byteOffset)); }

// Get or create a built-in module definition (USER, GDI, KERNEL...).
ModuleDef& module(const char* name);
ModuleDef* findModule(std::string_view name);
// Adds logging stubs for every spec export without a handler and reports argBytes mismatches between
// handler signatures and spec files. Called once after all registerXxx().
void finalize(bool verbose);
FarPtr lookup(std::string_view module, u16 ordinal);
FarPtr lookup(std::string_view module, std::string_view exportName);
int unimplementedHits();  // number of distinct stubs called so far

// --- calling guest code ---------------------------------------------------------------------------
struct Args {  // pushed left to right (pascal)
    std::vector<u16> words;
    Args& w(u16 v) { words.push_back(v); return *this; }
    Args& d(u32 v) { words.push_back(hi16(v)); words.push_back(lo16(v)); return *this; }
    Args& p(FarPtr v) { return d(v.v); }
};
struct CallOpts {
    u16 ax = 0;          // initial AX; exported prologues copy it to DS (pass the hInstance/DGROUP)
    bool setDS = true;   // also load DS from ax when it is a valid selector
    bool cdecl_ = false; // caller pops
    std::optional<u16> bx, cx, dx, si, di, es;
};
// Calls proc on the current task's stack and returns DX:AX. All other registers are preserved.
// Also works when proc is a host entry. Exceptions (task exit, Throw) propagate.
u32 callFar(FarPtr proc, const Args& args, const CallOpts& o = {});

// The registers of the running task, for whoever catches an exception out of program code and goes on: callFar leaves
// them as they were at that moment, because the crash report shows them and Throw has set them itself. The stack
// pointer may be anywhere then.
class SavedRegs {
public:
    SavedRegs();
    void restore() const;
private:
    u32 gpr_[8], eip_;
    u16 sel_[6];
    bool df_;
};

// Temporary guest memory for passing native data to guest code, zeroed; freed on destruction. Small blocks lie
// on the task's stack like the structures of the real system: programs whose stack is in their data segment get
// away with using the lParam of WM_CREATE and others as a near pointer. Larger ones have a selector of their own.
class Scratch {
public:
    explicit Scratch(u32 size);
    explicit Scratch(std::string_view s);  // NUL-terminated copy
    ~Scratch();
    Scratch(const Scratch&) = delete;
    FarPtr ptr(u16 off = 0) const { return FarPtr(sel_, u16(off_ + off)); }
    operator FarPtr() const { return ptr(); }
private:
    bool takeFromStack(u32 size);
    u16 sel_ = 0, off_ = 0;
    u32 base_ = 0;              // 0: on the stack
    u16 restore_ = 0;           // SP when the block goes away
    Scratch* below_ = nullptr;  // the block taken from this stack before
};

// Runs guest code from the current CS:IP until the host-return trap, resuming after a GuestThrow aimed
// at this depth. Pushes nothing; the task start-up code uses it directly.
void runGuest();
FarPtr returnTrap();  // guest address that ends the innermost runGuest()

// CATCH/THROW support: Throw raises this; the run loop at the matching depth resumes the guest.
struct GuestThrow { int depth; };
int callDepth();

}  // namespace api

// Interrupt handlers (INT 21h, 2Fh, 31h ...). Return true when handled.
using IntHandler = std::function<bool(Cpu&)>;
void setIntHandler(u8 n, IntHandler h);
