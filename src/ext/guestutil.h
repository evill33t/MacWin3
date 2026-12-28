// Small helpers for buffers and calls shared by SHELL and COMMDLG.
#pragma once
#include <algorithm>

#include "core/api.h"
#include "core/task.h"

namespace guest {
// Writable bytes at p, at most want. Programs often pass sizes larger than their buffers.
inline u32 room(FarPtr p, u32 want) {
    if (!p.sel() || !want || !mem::valid(p, 1, true)) return 0;
    const u32 limit = mem::desc(p.sel()).limit + 1;
    return std::min({want, limit - p.off(), 0x10000u - p.off()});
}
inline bool readable(FarPtr p) { return p.sel() && mem::valid(p); }
// "" for NULL, invalid pointers and MAKEINTRESOURCE values.
inline std::string str(FarPtr p) { return readable(p) ? mem::str(p) : std::string(); }

// Calls an exported system function by name. DS stays the caller's.
inline u32 call(const char* module, const char* name, const api::Args& a) {
    FarPtr f = api::lookup(module, name);
    return f.sel() ? api::callFar(f, a) : 0;
}
// Calls a procedure of the running program the way USER does (AX = its data segment).
inline u32 callback(FarPtr proc, const api::Args& a) {
    api::CallOpts o;
    if (Task* t = sched::cur()) o.ax = t->hInst;
    return api::callFar(proc, a, o);
}
}  // namespace guest
