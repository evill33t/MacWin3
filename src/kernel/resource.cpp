// Resources: lookup in the module's table, guest copies with a use count, string tables.
#include "kernel/kernel_internal.h"

using namespace win16;

namespace kernel {
namespace {

constexpr u16 kNameTable = 15;                    // maps resource names to integer ids (Windows 3.0 tools)
constexpr u32 kCacheLimit = 4u << 20;

// Resources whose use count dropped to zero stay in memory for a while, like discardable segments do:
// programs that keep using a pointer after FreeResource survived on Windows.
struct Cached { Mod* m; size_t index; };
std::list<Cached> g_cache;                        // oldest first
u32 g_cacheBytes = 0;

void uncache(Mod* m, size_t i) {
    for (auto it = g_cache.begin(); it != g_cache.end(); ++it)
        if (it->m == m && it->index == i) {
            g_cacheBytes -= globalSize(m->resources[i].handle);
            g_cache.erase(it);
            return;
        }
}
void evictOldest() {
    Cached c = g_cache.front();
    u16& h = c.m->resources[c.index].handle;
    g_cacheBytes -= globalSize(h);
    g_cache.pop_front();
    globalFreeEx(h, true);
    h = 0;
}

ResId resolveType(FarPtr p) { return ResId::fromGuest(p); }

int indexOf(const Mod& m, const ResId& type, const ResId& name) {
    for (size_t i = 0; i < m.resources.size(); i++)
        if (m.resources[i].name == name && m.resources[i].type == type) return int(i);
    return -1;
}

// Name table entries: {length, type | 8000h, id | 8000h, type name, resource name}.
int viaNameTable(const Mod& m, const ResId& type, const ResId& name) {
    if (type.isInt() && name.isInt()) return -1;
    for (const NeResource& r : m.resources) {
        if (!r.type.isInt() || r.type.id != kNameTable) continue;
        const u8* d = m.image.data() + r.fileOff;
        for (u32 at = 0; at + 6 <= r.size;) {
            u16 len = u16(d[at] | d[at + 1] << 8);
            if (len < 6 || at + len > r.size) break;
            u16 typeId = u16((d[at + 2] | d[at + 3] << 8) & 0x7FFF), nameId = u16((d[at + 4] | d[at + 5] << 8) & 0x7FFF);
            std::string_view text(reinterpret_cast<const char*>(d + at + 6), len - 6u);
            std::string typeName = text::upperStr(text.substr(0, text.find('\0')));
            size_t rest = text.find('\0');
            std::string resName = rest == std::string_view::npos ? "" : text::upperStr(text.substr(rest + 1, text.find('\0', rest + 1) - rest - 1));
            bool typeOk = type.isInt() ? type.id == typeId : !typeName.empty() && typeName == type.name;
            bool nameOk = name.isInt() ? name.id == nameId : resName == name.name;
            if (typeOk && nameOk) return indexOf(m, ResId(typeId), ResId(nameId));
            at += len;
        }
    }
    return -1;
}

int find(Module* mp, const ResId& type, const ResId& name) {
    if (!mp) return -1;
    const Mod& m = *mod(mp);
    int i = indexOf(m, type, name);
    return i >= 0 ? i : viaNameTable(m, type, name);
}

int fromHrsrc(const Mod& m, u16 hRes) {
    for (size_t i = 0; i < m.resOff.size(); i++) if (m.resOff[i] == hRes) return int(i);
    return -1;
}

// Finds the resource that a global block was loaded from.
bool ofBlock(u16 h, Mod*& m, size_t& index) {
    GBlock* b = blockFrom(h);
    if (!b) return false;
    Module* owner = moduleFrom(b->owner);
    if (!owner || owner->h != b->owner) return false;
    m = mod(owner);
    for (size_t i = 0; i < m->resources.size(); i++)
        if (m->resources[i].handle && m->resources[i].handle == b->handle) { index = i; return true; }
    return false;
}

void copyIn(const Mod& m, const NeResource& r, u16 h) {
    const GBlock* b = blockFrom(h);                 // not the descriptor, which the program may have changed
    if (!b || b->discarded || b->size < r.size) return;
    u8* p = mem::g_arena + b->base;
    std::memcpy(p, m.image.data() + r.fileOff, r.size);
    std::memset(p + r.size, 0, b->size - r.size);
}

}  // namespace

// ---- public interface ----------------------------------------------------------------------------
void releaseCachedResources() { while (!g_cache.empty()) evictOldest(); }

void resourceBlockGone(u16 owner) {
    for (auto it = g_cache.begin(); it != g_cache.end();) {
        if (it->m->h == owner) {
            g_cacheBytes -= globalSize(it->m->resources[it->index].handle);
            it = g_cache.erase(it);
        } else ++it;
    }
}

ResView findResource(HINST16 hInst, const ResId& type, const ResId& name) {
    Module* m = moduleFrom(hInst);
    int i = find(m, type, name);
    if (i < 0) return {};
    const NeResource& r = m->resources[size_t(i)];
    return {m->image.data() + r.fileOff, r.size};
}

std::string loadString(HINST16 hInst, u16 id) {
    ResView v = findResource(hInst, ResId(::RT_STRING), ResId(u16((id >> 4) + 1)));
    if (!v) return {};
    u32 at = 0;
    for (int i = id & 15; i > 0 && at < v.size; i--) at += 1u + v.data[at];
    if (at >= v.size || at + 1 + v.data[at] > v.size) return {};
    return std::string(reinterpret_cast<const char*>(v.data + at + 1), v.data[at]);
}

// ==================================================================================================
// Exported functions
// ==================================================================================================
namespace {

u16 FindResource(u16 hInst, FarPtr name, FarPtr type) {
    if ((name.sel() && !mem::valid(name)) || (type.sel() && !mem::valid(type))) return 0;
    Module* m = moduleFrom(hInst);
    ResId t = resolveType(type), n = ResId::fromGuest(name);
    int i = find(m, t, n);
    if (i < 0) {
        LOG("res", "FindResource(%s, %s, %s) not found", m ? m->name.c_str() : "?", n.debug().c_str(), t.debug().c_str());
        return 0;
    }
    return mod(m)->resOff[size_t(i)];
}

u16 LoadResource(u16 hInst, u16 hRes) {
    Module* mp = moduleFrom(hInst);
    if (!mp || !hRes) return 0;
    Mod& m = *mod(mp);
    int found = fromHrsrc(m, hRes);
    if (found < 0) return 0;
    const size_t i = size_t(found);
    NeResource& r = m.resources[i];
    if (r.handle && blockFrom(r.handle)) {
        if (!m.resRefs[i]) {                      // revived from the cache: programs may have scribbled on it
            uncache(&m, i);
            copyIn(m, r, r.handle);
        }
        m.resRefs[i]++;
        return r.handle;
    }
    r.handle = 0;

    FarPtr handler;
    if (r.type.isInt()) { auto it = m.resHandlers.find(r.type.id); if (it != m.resHandlers.end()) handler = it->second; }
    else { auto it = m.resHandlersNamed.find(r.type.name); if (it != m.resHandlersNamed.end()) handler = it->second; }
    u16 h = 0;
    if (handler) {
        api::CallOpts o;
        o.ax = m.dgroup ? m.dgroup : m.h;
        h = u16(api::callFar(handler, api::Args().w(0).w(hInst).w(hRes), o));
        if (!h || i >= m.resources.size()) return 0;            // the handler may even have freed the module
        if (GBlock* b = blockFrom(h)) { b->owner = m.h; h = b->handle; }
    } else {
        h = globalAllocEx(GMEM_MOVEABLE | GMEM_DISCARDABLE, std::max<u32>(r.size, 1), m.h, mem::kPresent | mem::kWritable);
        if (!h) return 0;
        blockFrom(h)->pinned = true;
        copyIn(m, r, h);
    }
    m.resources[i].handle = h;
    m.resRefs[i] = 1;
    return h;
}

FarPtr LockResource(u16 h) { return globalLock(h); }

u16 FreeResource(u16 h) {
    Mod* m = nullptr;
    size_t i = 0;
    if (!ofBlock(h, m, i)) return blockFrom(h) ? globalFree(h) : h;
    if (m->resRefs[i] <= 0) return 0;
    if (--m->resRefs[i] > 0) return 1;
    u16 handle = m->resources[i].handle;
    if (GBlock* b = blockFrom(handle)) b->locks = 0;
    g_cache.push_back({m, i});
    g_cacheBytes += globalSize(handle);
    while (g_cacheBytes > kCacheLimit && g_cache.size() > 1) evictOldest();
    return 0;
}

s16 AccessResource(u16 hInst, u16 hRes) {
    Module* m = moduleFrom(hInst);
    int i = m ? fromHrsrc(*mod(m), hRes) : -1;
    if (i < 0) return -1;
    int fh = vfs::open(m->dosPath, OF_READ);
    if (fh < 0) return -1;
    vfs::seek(fh, s32(m->resources[size_t(i)].fileOff), 0);
    return s16(fh);
}

u32 SizeofResource(u16 hInst, u16 hRes) {
    Module* m = moduleFrom(hInst);
    int i = m ? fromHrsrc(*mod(m), hRes) : -1;
    return i < 0 ? 0 : m->resources[size_t(i)].size;
}

u16 AllocResource(u16 hInst, u16 hRes, u32 size) {
    Module* m = moduleFrom(hInst);
    int i = m ? fromHrsrc(*mod(m), hRes) : -1;
    if (i < 0) return 0;
    if (!size) size = m->resources[size_t(i)].size;
    return globalAlloc(GMEM_MOVEABLE | GMEM_DISCARDABLE, std::max<u32>(size, 1), m->h);
}

FarPtr SetResourceHandler(u16 hInst, FarPtr type, FarPtr proc) {
    Module* mp = moduleFrom(hInst);
    if (!mp || (type.sel() && !mem::valid(type))) return {};
    ResId t = resolveType(type);
    FarPtr& slot = t.isInt() ? mod(mp)->resHandlers[t.id] : mod(mp)->resHandlersNamed[t.name];
    // The default handler is reported as something that can be called, because programs chain to it.
    static FarPtr dflt;
    if (!dflt) {
        dflt = api::addHostEntry([](Cpu& c) {
            u16 hRes = api::stackArg<u16>(c, 0), inst = api::stackArg<u16>(c, 2), mem16 = api::stackArg<u16>(c, 4);
            Module* mm = moduleFrom(inst);
            int i = mm ? fromHrsrc(*mod(mm), hRes) : -1;
            u16 h = 0;
            if (i >= 0) {
                const NeResource& r = mm->resources[size_t(i)];
                h = mem16 ? globalReAlloc(mem16, std::max<u32>(r.size, 1), 0)
                          : globalAlloc(GMEM_MOVEABLE | GMEM_DISCARDABLE, std::max<u32>(r.size, 1), mm->h);
                if (h) copyIn(*mod(mm), r, h);
            }
            c.dxax(h);
            api::farReturn(c, 6);
        }, "DefaultResourceHandler");
    }
    FarPtr old = slot ? slot : dflt;
    slot = proc == dflt ? FarPtr() : proc;
    return old;
}

// Allocates an icon, cursor or bitmap object for USER in real Windows; nothing outside calls it.
u16 DirectResAlloc(u16 hInst, u16, u16 size) {
    Module* m = moduleFrom(hInst);
    return globalAlloc(GMEM_MOVEABLE, std::max<u16>(size, 1), m ? m->h : 0);
}

}  // namespace

void registerResourceApi(Exports& x) {
    x.fn(60, "FINDRESOURCE", &FindResource);
    x.fn(61, "LOADRESOURCE", &LoadResource);
    x.fn(62, "LOCKRESOURCE", &LockResource);
    x.fn(63, "FREERESOURCE", &FreeResource);
    x.fn(64, "ACCESSRESOURCE", &AccessResource);
    x.fn(65, "SIZEOFRESOURCE", &SizeofResource);
    x.fn(66, "ALLOCRESOURCE", &AllocResource);
    x.fn(67, "SETRESOURCEHANDLER", &SetResourceHandler);
    x.fn(168, "DIRECTRESALLOC", &DirectResAlloc);
}

}  // namespace kernel

// ---- resource identifiers (contract types) -------------------------------------------------------
ResId ResId::fromGuest(FarPtr p) {
    if (!p.sel()) return ResId(p.off());
    std::string s = mem::str(p);
    if (!s.empty() && s[0] == '#') return ResId(u16(atoi(s.c_str() + 1)));
    return ResId(text::upperStr(s));
}
std::string ResId::debug() const { return isInt() ? "#" + std::to_string(id) : "\"" + name + "\""; }
