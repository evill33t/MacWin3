// Shared by DDEML, OLECLI and OLESVR: DDE memory blocks, clipboard style handles, registry look-ups and
// calls into other built-in modules. Implemented in ole.cpp. Runs on a guest thread holding the baton.
#pragma once
#include "common/log.h"
#include "common/win16_consts.h"
#include "core/api.h"
#include "core/task.h"
#include "gdi/gdi.h"
#include "kernel/module.h"
#include "user/user.h"

namespace ext::dde {
using namespace win16;   // RT_* also exists in kernel/module.h

using Bytes = std::vector<u8>;

// Exports of other built-in modules that have no C++ entry point in the shared headers.
u32 call(const char* module, u16 ordinal, const api::Args& a);
u32 callGdi(const char* name, const api::Args& a);     // by upper-case export name
u16 clipFormat(const char* name);                       // RegisterClipboardFormat
std::string clipFormatName(u16 fmt);                    // "" for the predefined formats

// ---- global memory. Blocks handed to other programs belong to the library, so that they survive the
// program that made them, like GMEM_DDESHARE memory in Windows.
u16 newBlock(const void* data, u32 size);
inline u16 newBlock(const Bytes& b) { return newBlock(b.data(), u32(b.size())); }
u16 newTaskBlock(const void* data, u32 size);           // for data the current program is expected to free
void adoptBlock(u16 h);                                 // makes the library the owner of an existing block
Bytes blockBytes(u16 h, u32 offset = 0);                // empty when h is not a memory handle
bool isBlock(u16 h);
std::string blockString(u16 h, u32 offset = 0);         // up to the first NUL
void freeBlock(u16 h);                                  // ignores bad handles

// ---- data in clipboard form: a memory handle, or a GDI handle for some formats -------------------
bool isGdiFormat(u16 fmt);                              // CF_BITMAP, CF_PALETTE ...
bool isMetaFormat(u16 fmt);                             // CF_METAFILEPICT, CF_DSPMETAFILEPICT
// Formats whose DDE data block contains a handle instead of the data.
bool isHandleFormat(u16 fmt);
Bytes metafileBits(u16 hmf);                            // METAHEADER and records; the handle stays valid
void freeClipData(u16 fmt, u16 h);
u16 dupClipData(u16 fmt, u16 h);                        // deep copy, 0 on failure
bool sameClipData(u16 fmt, u16 a, u16 b);
u32 clipDataSize(u16 fmt, u16 h);                       // bytes occupied, including what handles refer to
void keepClipData(u16 fmt, u16 h);                      // no longer freed with the current program

// ---- DDEDATA and DDEPOKE blocks: flag word, format word, data
u16 newDataBlock(u16 flags, u16 fmt, const void* data, u32 size);
u16 wrapClipData(u16 flags, u16 fmt, u16 h);            // takes over h, in clipboard form
void freeDataBlock(u16 h);                              // also the handle inside, for handle formats

// ---- messages
bool postDde(HWND16 to, HWND16 from, u16 msg, u16 lo, u16 hi);
// Adds a reference that the receiver of the message gives up.
inline ATOM16 sendAtom(std::string_view s) { return s.empty() ? ATOM16(0) : kernel::globalAddAtom(s); }
ATOM16 holdAtom(ATOM16 a);                              // one more reference to an existing atom
inline void dropAtom(ATOM16 a) { if (a) kernel::globalDeleteAtom(a); }
inline std::string atomName(ATOM16 a) { return a ? kernel::globalAtomName(a) : std::string(); }

// ---- registration database
std::string regQuery(const std::string& key);           // value below HKEY_CLASSES_ROOT, "" when missing
bool regExists(const std::string& key);

// Copies a guest string argument; nullopt for a bad pointer. A null pointer gives "" when allowed.
std::optional<std::string> argString(FarPtr p, bool nullOk = false, size_t max = 65535);
// A string for a method of a guest program. Programs that search a name from its end look at the byte before the
// first one as well; in the original it was part of the DDE message, so there has to be something to read.
class GuestText {
public:
    explicit GuestText(const std::string& s) : text_(u32(kMargin + s.size() + 1)) {
        u8* p = mem::ptr(text_, u32(kMargin + s.size() + 1));
        std::memset(p, 0, kMargin);
        std::memcpy(p + kMargin, s.c_str(), s.size() + 1);
    }
    operator FarPtr() const { return text_.ptr(kMargin); }
private:
    static constexpr u16 kMargin = 16;
    api::Scratch text_;
};
}  // namespace ext::dde

namespace ext {
void registerOlecli();     // olecli.cpp
void registerOlesvr();     // olesvr.cpp
}
