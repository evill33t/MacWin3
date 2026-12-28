// LZEXPAND.DLL: transparent reading of compressed files. Ordinary files pass through unchanged.
#include <algorithm>
#include <array>

#include "common/log.h"
#include "common/win16_consts.h"
#include "ext/ext.h"
#include "ext/lz.h"
#include "kernel/dosfs.h"

namespace lz {
bool parse(const u8* p, size_t n, Header& h) {
    static constexpr u8 kMagic[8] = {'S', 'Z', 'D', 'D', 0x88, 0xF0, 0x27, 0x33};
    if (n < kHeader || std::memcmp(p, kMagic, sizeof kMagic) != 0) return false;
    h.algorithm = p[8];
    h.missing = p[9];
    std::memcpy(&h.size, p + 10, 4);
    return true;
}
bool expand(const std::vector<u8>& in, std::vector<u8>& out) {
    Header h;
    if (!parse(in.data(), in.size(), h) || h.algorithm != 'A' || h.size > (256u << 20)) return false;
    out.clear();
    out.reserve(h.size);
    std::array<u8, 4096> window;
    window.fill(' ');
    u32 at = 4096 - 16;
    size_t i = kHeader;
    auto emit = [&](u8 c) { out.push_back(c); window[at] = c; at = (at + 1) & 4095; };
    while (out.size() < h.size && i < in.size()) {
        u8 flags = in[i++];
        for (int bit = 0; bit < 8 && out.size() < h.size; bit++) {
            if (flags >> bit & 1) {
                if (i >= in.size()) return false;
                emit(in[i++]);
            } else {
                if (i + 1 >= in.size()) return false;
                u32 from = in[i] | (in[i + 1] & 0xF0u) << 4, len = (in[i + 1] & 0x0Fu) + 3;
                i += 2;
                for (; len && out.size() < h.size; len--) emit(window[from++ & 4095]);
            }
        }
    }
    return out.size() == h.size;
}
}  // namespace lz

namespace {
using namespace win16;

constexpr int kFirstHandle = 0x400, kMaxFiles = 16;      // above every DOS handle
struct LzFile { int file = -1; std::vector<u8> data; u32 pos = 0; Task* owner = nullptr; };
std::array<LzFile, kMaxFiles> g_files;

s16 err(u16 code) { return s16(code); }
s32 err32(u16 code) { return s16(code); }
LzFile* lzFile(s16 h) {
    if (h < kFirstHandle || h >= kFirstHandle + kMaxFiles) return nullptr;
    LzFile& f = g_files[size_t(h - kFirstHandle)];
    return f.file >= 0 ? &f : nullptr;
}
bool readWhole(int fh, std::vector<u8>& out) {
    if (vfs::seek(fh, 0, 0) < 0) return false;
    u8 buf[16384];
    for (;;) {
        int n = vfs::read(fh, buf, sizeof buf);
        if (n < 0) return false;
        if (!n) return true;
        out.insert(out.end(), buf, buf + n);
    }
}

// Returns the handle itself for an ordinary file, a library handle for a compressed one.
s16 LZInit(s16 fh) {
    if (!dos::handleOk(fh)) return err(LZERROR_BADINHANDLE);
    u8 head[lz::kHeader];
    if (vfs::seek(fh, 0, 0) < 0) return err(LZERROR_BADINHANDLE);
    int n = vfs::read(fh, head, sizeof head);
    if (n < 0) return err(LZERROR_READ);
    vfs::seek(fh, 0, 0);
    lz::Header h;
    if (!lz::parse(head, size_t(n), h)) return fh;
    if (h.algorithm != 'A') return err(LZERROR_UNKNOWNALG);
    for (int i = 0; i < kMaxFiles; i++) {
        LzFile& f = g_files[size_t(i)];
        if (f.file >= 0) continue;
        std::vector<u8> packed;
        if (!readWhole(fh, packed) || !lz::expand(packed, f.data)) { f.data.clear(); return err(LZERROR_READ); }
        f.file = fh;
        f.pos = 0;
        f.owner = sched::cur();
        return s16(kFirstHandle + i);
    }
    return err(LZERROR_GLOBALLOC);
}
s16 LZOpenFile(FarPtr name, FarPtr of, u16 style) {
    FarPtr openFile = api::lookup("KERNEL", 74);
    auto open = [&](FarPtr n) { return s16(api::callFar(openFile, api::Args().p(n).p(of).w(style))); };
    s16 fh = open(name);
    bool reading = !(style & (OF_CREATE | OF_DELETE | OF_PARSE | OF_REOPEN | 3));
    if (fh < 0 && reading && mem::valid(name)) {
        // SETUP.INI may exist only as SETUP.IN_.
        std::string n = mem::str(name, 260);
        size_t dot = n.find_last_of('.'), slash = n.find_last_of("\\/:");
        if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) n += "._";
        else if (n.size() - dot <= 3) n += '_';
        else n.back() = '_';
        api::Scratch packed(n);
        fh = open(packed);
    }
    if (fh < 0 || !reading || (style & OF_EXIST)) return fh;
    s16 h = LZInit(fh);
    if (h < 0) vfs::close(fh);
    return h;
}
s32 LZSeek(s16 h, s32 off, s16 origin) {
    LzFile* f = lzFile(h);
    if (!f) return h >= kFirstHandle ? err32(LZERROR_BADINHANDLE) : vfs::seek(h, off, origin);
    s64 base = origin == 0 ? 0 : origin == 1 ? s64(f->pos) : origin == 2 ? s64(f->data.size()) : -1;
    s64 to = base + off;
    if (base < 0 || to < 0 || to > 0x7FFFFFFF) return err32(LZERROR_BADVALUE);
    f->pos = u32(to);
    return s32(to);
}
s16 LZRead(s16 h, FarPtr buf, s16 count) {
    if (count < 0) return err(LZERROR_BADVALUE);
    LzFile* f = lzFile(h);
    if (!f) {
        if (h >= kFirstHandle || !dos::handleOk(h)) return err(LZERROR_BADINHANDLE);
        s32 n = s32(dos::readGuest(h, buf, u16(count)));
        return n < 0 ? err(LZERROR_READ) : s16(n);
    }
    u32 n = f->pos < f->data.size() ? std::min<u32>(u16(count), u32(f->data.size()) - f->pos) : 0;
    if (n) std::memcpy(mem::ptr(buf, n), f->data.data() + f->pos, n);
    f->pos += n;
    return s16(n);
}
void LZClose(s16 h) {
    if (LzFile* f = lzFile(h)) {
        vfs::close(f->file);
        *f = LzFile{};
    } else if (h >= 0 && h < kFirstHandle) {
        vfs::close(h);
    }
}
// Writes the expanded contents and gives the copy the date of the original.
s32 LZCopy(s16 src, s16 dst) {
    LzFile* f = lzFile(src);
    int in = f ? f->file : src;
    if (!f && (src >= kFirstHandle || !dos::handleOk(src))) return err32(LZERROR_BADINHANDLE);
    if (!dos::handleOk(dst)) return err32(LZERROR_BADOUTHANDLE);
    std::vector<u8> plain, raw;
    const std::vector<u8>* data = &plain;
    if (f) {
        data = &f->data;
    } else {
        if (!readWhole(in, raw)) return err32(LZERROR_READ);
        lz::Header h;
        if (lz::parse(raw.data(), raw.size(), h)) {
            if (h.algorithm != 'A') return err32(LZERROR_UNKNOWNALG);
            if (!lz::expand(raw, plain)) return err32(LZERROR_READ);
        } else {
            data = &raw;
        }
    }
    for (size_t at = 0; at < data->size();) {
        u32 n = u32(std::min<size_t>(data->size() - at, 0x8000));
        if (vfs::write(dst, data->data() + at, n) != int(n)) return err32(LZERROR_WRITE);
        at += n;
    }
    u16 date, time;
    if (dos::getTime(in, date, time)) dos::setTime(dst, date, time);
    return s32(data->size());
}
s16 GetExpandedName(FarPtr src, FarPtr out) {
    std::string name = mem::str(src, 260);
    int fh = dos::openEx(name, 0);
    if (fh < 0) return err(LZERROR_BADINHANDLE);
    u8 head[lz::kHeader];
    int n = vfs::read(fh, head, sizeof head);
    vfs::close(fh);
    lz::Header h;
    if (n >= 0 && lz::parse(head, size_t(n), h) && h.missing && !name.empty() && name.back() == '_') {
        u8 before = name.size() > 1 ? u8(name[name.size() - 2]) : 0;
        name.back() = char(text::lower(before) == before && text::upper(before) != before ? text::lower(h.missing) : h.missing);
    }
    mem::putStr(out, name, name.size() + 1);
    return 1;
}
s16 LZStart() { return 1; }
void LZDone() {}
void Wep(s16) {}
}  // namespace

void ext::registerLzexpand() {
    api::ModuleDef& m = api::module("LZEXPAND");
    m.fn(1, "LZCOPY", &LZCopy);
    m.fn(2, "LZOPENFILE", &LZOpenFile);
    m.fn(3, "LZINIT", &LZInit);
    m.fn(4, "LZSEEK", &LZSeek);
    m.fn(5, "LZREAD", &LZRead);
    m.fn(6, "LZCLOSE", &LZClose);
    m.fn(7, "LZSTART", &LZStart);
    m.fn(8, "COPYLZFILE", &LZCopy);
    m.fn(9, "LZDONE", &LZDone);
    m.fn(10, "GETEXPANDEDNAME", &GetExpandedName);
    m.fn(11, "WEP", &Wep);
    sched::onTaskExit([](Task& t) { for (LzFile& f : g_files) if (f.owner == &t) f = LzFile{}; });
}
