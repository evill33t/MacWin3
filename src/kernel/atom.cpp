// Atom tables: one per data segment (InitAtomTable, AddAtom ...) and the global table behind
// GlobalAddAtom. Values are kept on the host side; programs only ever see the 16-bit numbers.
#include "kernel/kernel_internal.h"

namespace kernel {
namespace {

constexpr ATOM16 kFirst = 0xC000;                 // smaller values are integer atoms

class AtomTable {
public:
    ATOM16 add(std::string_view s) {
        if (ATOM16 n = integer(s)) return n;
        if (s.empty() || s.size() > 255) return 0;
        std::string key = text::upperStr(s);
        auto it = byName_.find(key);
        if (it != byName_.end()) {
            Entry& e = atoms_[it->second];
            if (e.refs < 0xFFFF) e.refs++;
            return it->second;
        }
        if (atoms_.size() >= 0x3FFF) return 0;
        // Recently deleted numbers are not reused at once: DDE partners may still quote them.
        while (atoms_.count(next_)) bump();
        ATOM16 a = next_;
        bump();
        atoms_[a] = {std::string(s), 1};
        byName_[key] = a;
        return a;
    }
    ATOM16 find(std::string_view s) const {
        if (ATOM16 n = integer(s)) return n;
        auto it = byName_.find(text::upperStr(s));
        return it == byName_.end() ? 0 : it->second;
    }
    ATOM16 remove(ATOM16 a) {                     // 0 on success, like the API
        if (a < kFirst) return 0;
        auto it = atoms_.find(a);
        if (it == atoms_.end()) return a;
        if (--it->second.refs > 0) return 0;
        byName_.erase(text::upperStr(it->second.text));
        atoms_.erase(it);
        return 0;
    }
    std::string name(ATOM16 a) const {
        if (!a) return {};
        if (a < kFirst) return "#" + std::to_string(a);
        auto it = atoms_.find(a);
        return it == atoms_.end() ? std::string() : it->second.text;
    }

private:
    struct Entry { std::string text; int refs = 0; };
    std::map<ATOM16, Entry> atoms_;
    std::unordered_map<std::string, ATOM16> byName_;
    ATOM16 next_ = kFirst + 1;

    void bump() { next_ = next_ == 0xFFFF ? ATOM16(kFirst + 1) : ATOM16(next_ + 1); }
    // "#123" stands for the integer atom 123.
    static ATOM16 integer(std::string_view s) {
        if (s.size() < 2 || s[0] != '#') return 0;
        u32 v = 0;
        for (char c : s.substr(1)) {
            if (c < '0' || c > '9') return 0;
            v = v * 10 + u32(c - '0');
            if (v >= kFirst) return 0;
        }
        return ATOM16(v);
    }
};

AtomTable g_global;
std::map<u16, AtomTable> g_local;                 // by data segment selector

AtomTable& localTable() { return g_local[u16(cpu().ds() | 7)]; }

ATOM16 AddAtom(FarPtr s) {
    if (!s.sel()) return s.off() < kFirst ? s.off() : 0;
    return mem::valid(s) ? localTable().add(mem::str(s)) : 0;
}
ATOM16 FindAtom(FarPtr s) {
    if (!s.sel()) return s.off() < kFirst ? s.off() : 0;
    return mem::valid(s) ? localTable().find(mem::str(s)) : 0;
}
ATOM16 DeleteAtom(ATOM16 a) { return localTable().remove(a); }
u16 GetAtomName(ATOM16 a, FarPtr buf, s16 size) {
    if (size <= 0 || !mem::valid(buf, 1, true)) return 0;
    std::string n = localTable().name(a);
    return u16(mem::putStr(buf, n, size_t(size)));
}
u16 InitAtomTable(s16) { localTable(); return 1; }
// The handle of the local memory block behind an atom; there is none here.
u16 GetAtomHandle(u16) { return 0; }

}  // namespace

void dropLocalAtoms(u16 seg) { g_local.erase(u16(seg | 7)); }

ATOM16 globalAddAtom(std::string_view s) { return g_global.add(s); }
ATOM16 globalFindAtom(std::string_view s) { return g_global.find(s); }
std::string globalAtomName(ATOM16 a) { return g_global.name(a); }
ATOM16 globalDeleteAtom(ATOM16 a) { return g_global.remove(a); }

void registerAtomApi(Exports& x) {
    x.fn(68, "INITATOMTABLE", &InitAtomTable);
    x.fn(69, "FINDATOM", &FindAtom);
    x.fn(70, "ADDATOM", &AddAtom);
    x.fn(71, "DELETEATOM", &DeleteAtom);
    x.fn(72, "GETATOMNAME", &GetAtomName);
    x.fn(73, "GETATOMHANDLE", &GetAtomHandle);
}

}  // namespace kernel
