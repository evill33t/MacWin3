#include "kernel/compat.h"

#include <cstring>
#include <map>
#include <set>
#include <string>

#include "kernel/module.h"

namespace compat {
namespace {
struct Default { const char* module; const char* flags; };
constexpr Default kDefaults[] = {
    {"PACKAGER", "menu-height"},
    {"PBRUSHX", "palette-device"},     // cannot save PCX files on a true colour display
    {"WINHELP", "depth-8"},
    {"WRITE", "select-all-keys"},
};

using Flags = std::set<std::string, std::less<>>;
void addFlags(Flags& f, std::string_view list) {
    while (!list.empty()) {
        size_t c = list.find(',');
        std::string_view one = list.substr(0, c);
        while (!one.empty() && one.front() == ' ') one.remove_prefix(1);
        while (!one.empty() && one.back() == ' ') one.remove_suffix(1);
        if (!one.empty() && one.front() == '-') f.erase(std::string(one.substr(1)));
        else if (!one.empty()) f.insert(std::string(one));
        list = c == std::string_view::npos ? std::string_view() : list.substr(c + 1);
    }
}
}  // namespace

bool has(std::string_view flag) { return has(flag, sched::cur()); }
bool has(std::string_view flag, Task* t) {
    if (!t || !t->module) return false;
    static std::map<const Module*, std::pair<std::string, Flags>> cache;   // guarded by the baton
    auto& e = cache[t->module];
    if (e.first != t->module->name) {   // first use, or the address was reused by another module
        e.first = t->module->name;
        e.second.clear();
        for (const Default& d : kDefaults) if (!text::icmp(d.module, t->module->name)) addFlags(e.second, d.flags);
        addFlags(e.second, kernel::profileString("compat", t->module->name, "", "macwin3.ini"));
    }
    return e.second.count(flag) != 0;
}

namespace {
struct Correction {
    const char* module;
    int segment;
    size_t offset, length;
    unsigned long long checksum;       // of the bytes that have to be there, so that no other edition is touched
    std::string_view becomes;
};
constexpr unsigned long long checksumOf(const unsigned char* p, size_t n) {      // FNV-1a
    unsigned long long h = 0xCBF29CE484222325u;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3u;
    return h;
}
using namespace std::string_view_literals;
constexpr Correction kCorrections[] = {
    // CALENDAR shows years with two digits in its Print, Remove and Show Date dialogs, but takes 26 for 1926 and then
    // rejects the date it proposed itself. Its years go from 1980 to 2099, so 00 to 79 can only be 20xx.
    // The room comes from adding [intl] iYearOffset, which counts years of another calendar; MacWin3 never sets it.
    {"CALENDAR", 4, 0x1A7,
     21, 0x58066D6396213BD9u,
     "\x8B\x46\xF8\x83\xF8\x64\x7D\x0D\x3C\x50\x73\x03\x83\xC0\x64\x05\x6C\x07\x89\x46\xF8"sv},
    // The File Manager writes "19" and then the years since 1900 as two digits: 2026 became "19<6". The new code does
    // the same for the 1900s and writes "20" and the last two digits from 2000 on.
    {"WINFILE", 7, 0xD82,
     84, 0x70B6F626EA4AA1CCu,
     "\xBB\x00\x00\xEB\x2A\x90\x90\xBB\x02\x00\xEB\x23\x90\x90\xC4\x5E\x06\x26\x8B\x47\x04"
     "\xB9\x31\x39\x83\xF8\x64\x72\x06\x83\xE8\x64\xB9\x32\x30\x83\x7E\xFC\x04\x75\x0F\x89"
     "\x0D\x47\x47\xEB\x09\x8E\x46\x08\x03\x5E\x06\x26\x8B\x07\xD4\x0A\x05\x30\x30\x86\xC4"
     "\x3C\x30\x75\x06\x83\x7E\xFC\x01\x7E\x06\x89\x05\x47\x47\xEB\x03\x88\x25\x47\xEB\x0F"sv},
    // Paintbrush (module name PbrushX) expects one palette entry in front of the pixels of an embedded picture even
    // if it has 24 bits per pixel. It does not write one itself, so all pixels are read four bytes too late and get
    // coloured edges.
    {"PBRUSHX", 22, 0x15B6, 7, 0x910A1B5294F0BE52u, "\xB8\x00\x00"sv},
};
}  // namespace

void correctSegment(std::string_view module, int segment, unsigned char* bytes, size_t size) {
    for (const Correction& c : kCorrections) {
        if (c.segment != segment || text::icmp(module, c.module) || c.offset + c.length > size) continue;
        if (checksumOf(bytes + c.offset, c.length) == c.checksum) std::memcpy(bytes + c.offset, c.becomes.data(), c.becomes.size());
    }
}
}  // namespace compat
