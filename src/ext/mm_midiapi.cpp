// midiOutXxx and midiInXxx on top of the host ports of mm_midi.mm.
#include <algorithm>

#include "ext/mm_guest.h"

namespace mm {
namespace {
constexpr u32 kHdr = 28;                           // sizeof(MIDIHDR)

// Programs of the time played music written for two kinds of sound cards at once: the full arrangement on
// channels 1-10 and a reduced one on 13-16 with drums on 16. The MIDI Mapper of Windows let only one of
// them through; the same is done here as soon as the pattern is evident.
class ChannelMapper {
public:
    bool pass(u8 st, u8 note, u8 velocity) {
        const int ch = st & 15;
        if ((st & 0xF0) == 0x90 && velocity) {
            if (ch == 15 && note >= 35 && note <= 81) base_++;
            else if (ch == 9) extended_++;
            else if (ch == 10 || ch == 11) other_ = true;
        }
        const bool dual = !other_ && base_ >= 4 && extended_ >= 4;
        return !(dual && ch >= 12 && (st & 0xF0) == 0x90 && velocity);   // note-offs always pass
    }
private:
    int base_ = 0, extended_ = 0;
    bool other_ = false;
};

struct MidiOut {
    u16 h = 0, id = 0;
    Task* owner = nullptr;
    Callback cb;
    std::shared_ptr<MidiPort> port;
    bool mapped = false;
    ChannelMapper mapper;
    u8 running = 0;
    u16 active = 0;                                // channels that have been used
    std::vector<u16> patches = std::vector<u16>(128), drums = std::vector<u16>(128);
    Busy busy;
};
struct MidiIn {
    u16 h = 0, id = 0;
    Task* owner = nullptr;
    Callback cb;
    std::shared_ptr<void> port;
    std::vector<FarPtr> queue;
    bool started = false;
    Clock::time_point epoch;
    // parser
    u8 running = 0, msg[3] = {};
    int have = 0, need = 0;
    bool inSysex = false;
    Busy busy;
};
std::vector<std::unique_ptr<MidiOut>> g_outs;
std::vector<std::unique_ptr<MidiIn>> g_ins;
u32 g_volume = 0xFFFFFFFF;

template <class T> T* find(const std::vector<std::unique_ptr<T>>& v, u16 h) {
    for (auto& p : v) if (p->h == h) return p.get();
    return nullptr;
}
bool goodHdr(FarPtr p) { return p && mem::valid(p, kHdr, true); }
u32 hdrFlags(FarPtr p) { return mem::rd32(p + 16); }
void setHdrFlags(FarPtr p, u32 f) { mem::wr32(p + 16, f); }
void hdrDone(FarPtr p) { if (goodHdr(p)) setHdrFlags(p, (hdrFlags(p) & ~MHDR_INQUEUE) | MHDR_DONE); }
u8* huge(FarPtr p, u32 len) {
    if (!p || !mem::valid(p)) return nullptr;
    try { return mem::hugePtr(p, std::max<u32>(len, 1)); } catch (GuestFault&) { return nullptr; }
}
u16 prepare(FarPtr hdr) {
    if (!goodHdr(hdr)) return MMSYSERR_INVALPARAM;
    if (hdrFlags(hdr) & MHDR_INQUEUE) return MIDIERR_STILLPLAYING;
    if (!huge(mem::rdFar(hdr), mem::rd32(hdr + 4))) return MMSYSERR_INVALPARAM;
    setHdrFlags(hdr, hdrFlags(hdr) | MHDR_PREPARED);
    return 0;
}
u16 unprepare(FarPtr hdr) {
    if (!goodHdr(hdr)) return MMSYSERR_INVALPARAM;
    if (hdrFlags(hdr) & MHDR_INQUEUE) return MIDIERR_STILLPLAYING;
    if (hdrFlags(hdr) & MHDR_PREPARED) setHdrFlags(hdr, (hdrFlags(hdr) & ~MHDR_PREPARED) | MHDR_DONE);
    return 0;
}

// The list is cached: programs query it in loops and CoreMIDI is slow to answer the first time.
const std::vector<std::string>& ports(bool input) {
    static std::vector<std::string> names[2];
    static Clock::time_point asked[2];
    const auto now = Clock::now();
    if (asked[input] == Clock::time_point() || now - asked[input] > std::chrono::seconds(3)) {
        names[input] = input ? midiInputs() : midiOutputs();
        asked[input] = now;
    }
    return names[input];
}

// ==== output ======================================================================================
u16 midiOutGetNumDevs() { return u16(ports(false).size()); }
bool outDevice(u16 id) { return id == MIDI_MAPPER || id < midiOutGetNumDevs(); }

u16 midiOutGetDevCaps(u16 id, FarPtr p, u16 size) {
    if (MidiOut* o = find(g_outs, id)) id = o->id;
    if (!outDevice(id)) return MMSYSERR_BADDEVICEID;
    const bool mapper = id == MIDI_MAPPER, synth = mapper || id == 0;
    Packer c;
    c.w(MM_MICROSOFT).w(mapper ? MM_MIDI_MAPPER : synth ? MM_SNDBLST_SYNTH : MM_MPU401_MIDIOUT).w(0x0100);
    c.s(mapper ? "MIDI Mapper" : text::fromUtf8(ports(false)[id]), MAXPNAMELEN);
    c.w(mapper ? MOD_MAPPER : synth ? MOD_SYNTH : MOD_MIDIPORT);
    if (synth) c.w(64).w(64).w(0xFFFF).d(MIDICAPS_VOLUME | MIDICAPS_LRVOLUME | MIDICAPS_CACHE);
    else c.w(0).w(0).w(0xFFFF).d(0);
    return putCaps(p, size, c.b);
}

u16 midiOutOpen(FarPtr phandle, u16 id, u32 target, u32 instance, u32 flags) {
    if (!phandle || !mem::valid(phandle, 2, true)) return MMSYSERR_INVALPARAM;
    if (!outDevice(id)) return MMSYSERR_BADDEVICEID;
    Callback cb{target, instance, flags & CALLBACK_TYPEMASK, sched::cur()->hInst};
    if (!validCallback(cb)) return MMSYSERR_INVALPARAM;
    auto o = std::make_unique<MidiOut>();
    o->port = openMidiOut(id == MIDI_MAPPER ? 0 : id);
    if (!o->port) return MMSYSERR_ALLOCATED;
    const u16 h = newHandle(kMidiOut);
    o->h = h;
    o->id = id;
    o->mapped = id == MIDI_MAPPER;
    o->owner = sched::cur();
    o->cb = cb;
    g_outs.push_back(std::move(o));
    mem::wr16(phandle, h);
    LOG("mmsys", "midi out %04x: device %d", h, s16(id));
    notify(cb, MOM_OPEN, h, 0, 0);
    return 0;
}

void allNotesOff(MidiOut& o) {
    for (int ch = 0; ch < 16; ch++) {
        if (!(o.active >> ch & 1)) continue;
        const u8 m[] = {u8(0xB0 | ch), 64, 0, u8(0xB0 | ch), 123, 0, u8(0xB0 | ch), 120, 0};
        o.port->send(m, 6);                        // pedal up, all notes off
        if (o.id == 0 || o.mapped) o.port->send(m + 6, 3);
    }
    o.active = 0;
    o.running = 0;
}

u16 midiOutClose(u16 h) {
    MidiOut* o = find(g_outs, h);
    if (!o) return MMSYSERR_INVALHANDLE;
    allNotesOff(*o);
    Callback cb = o->cb;
    std::erase_if(g_outs, [&](auto& p) { return p->h == h; });
    notify(cb, MOM_CLOSE, h, 0, 0);
    return 0;
}
u16 midiOutPrepareHeader(u16 h, FarPtr hdr, u16) { return find(g_outs, h) ? prepare(hdr) : MMSYSERR_INVALHANDLE; }
u16 midiOutUnprepareHeader(u16 h, FarPtr hdr, u16) { return find(g_outs, h) ? unprepare(hdr) : MMSYSERR_INVALHANDLE; }

u16 midiOutShortMsg(u16 h, u32 msg) {
    MidiOut* o = find(g_outs, h);
    if (!o) return MMSYSERR_INVALHANDLE;
    u8 m[3] = {u8(msg), u8(msg >> 8 & 0x7F), u8(msg >> 16 & 0x7F)};
    if (m[0] < 0x80) {                             // running status
        if (!o->running) return 0;
        m[2] = u8(msg >> 8 & 0x7F);
        m[1] = u8(msg & 0x7F);
        m[0] = o->running;
    } else if (m[0] < 0xF0) {
        o->running = m[0];
    } else if (m[0] < 0xF8) {
        o->running = 0;
        if (m[0] == 0xF0 || m[0] == 0xF7) return MMSYSERR_INVALPARAM;
    }
    const u8 hi = m[0] & 0xF0;
    if (hi < 0xF0) {
        if (o->mapped && !o->mapper.pass(m[0], m[1], m[2])) return 0;
        o->active |= u16(1 << (m[0] & 15));
    }
    const size_t len = hi == 0xC0 || hi == 0xD0 || m[0] == 0xF1 || m[0] == 0xF3 ? 2u : m[0] >= 0xF4 ? 1u : 3u;
    o->port->send(m, len);
    return 0;
}

u16 midiOutLongMsg(u16 h, FarPtr hdr, u16) {
    MidiOut* o = find(g_outs, h);
    if (!o) return MMSYSERR_INVALHANDLE;
    if (!goodHdr(hdr)) return MMSYSERR_INVALPARAM;
    if (!(hdrFlags(hdr) & MHDR_PREPARED)) return MIDIERR_UNPREPARED;
    if (hdrFlags(hdr) & MHDR_INQUEUE) return MIDIERR_STILLPLAYING;
    const u32 len = mem::rd32(hdr + 4);
    const u8* d = huge(mem::rdFar(hdr), len);
    if (!d) return MMSYSERR_INVALPARAM;
    for (u32 i = 0; i < len; i++) if (d[i] >= 0x80 && d[i] < 0xF0) o->active |= u16(1 << (d[i] & 15));
    o->running = 0;
    o->port->send(d, len);
    hdrDone(hdr);
    notify(o->cb, MOM_DONE, h, hdr.v, 0);
    return 0;
}
u16 midiOutReset(u16 h) {
    MidiOut* o = find(g_outs, h);
    if (!o) return MMSYSERR_INVALHANDLE;
    o->active = 0xFFFF;
    allNotesOff(*o);
    return 0;
}
u16 midiOutGetVolume(u16 id, FarPtr p) {
    if (MidiOut* o = find(g_outs, id)) id = o->id;
    if (!outDevice(id)) return MMSYSERR_BADDEVICEID;
    if (id != MIDI_MAPPER && id > 0) return MMSYSERR_NOTSUPPORTED;
    if (!mem::valid(p, 4, true)) return MMSYSERR_INVALPARAM;
    mem::wr32(p, g_volume);
    return 0;
}
u16 midiOutSetVolume(u16 id, u32 v) {
    if (MidiOut* o = find(g_outs, id)) id = o->id;
    if (!outDevice(id)) return MMSYSERR_BADDEVICEID;
    if (id != MIDI_MAPPER && id > 0) return MMSYSERR_NOTSUPPORTED;
    g_volume = v;
    setMidiVolume(v);
    return 0;
}
// All instruments are always available, so the cache only has to answer queries truthfully.
u16 cachePatches(u16 h, FarPtr array, u16 flags, bool drums) {
    MidiOut* o = find(g_outs, h);
    if (!o) return MMSYSERR_INVALHANDLE;
    if (o->id != 0 && !o->mapped) return MMSYSERR_NOTSUPPORTED;
    if (flags < MIDI_CACHE_ALL || flags > MIDI_UNCACHE) return MMSYSERR_INVALFLAG;
    if (!mem::valid(array, 256, true)) return MMSYSERR_INVALPARAM;
    std::vector<u16>& have = drums ? o->drums : o->patches;
    for (int i = 0; i < 128; i++) {
        FarPtr e = array + i * 2;
        if (flags == MIDI_CACHE_QUERY) mem::wr16(e, have[size_t(i)]);
        else if (flags == MIDI_UNCACHE) have[size_t(i)] &= u16(~mem::rd16(e));
        else have[size_t(i)] |= mem::rd16(e);
    }
    return 0;
}
u16 midiOutCachePatches(u16 h, u16, FarPtr array, u16 flags) { return cachePatches(h, array, flags, false); }
u16 midiOutCacheDrumPatches(u16 h, u16, FarPtr array, u16 flags) { return cachePatches(h, array, flags, true); }
u16 midiOutGetID(u16 h, FarPtr p) {
    MidiOut* o = find(g_outs, h);
    if (!o) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(p, 2, true)) return MMSYSERR_INVALPARAM;
    mem::wr16(p, o->id);
    return 0;
}
u32 midiOutMessage(u16 h, u16 msg, u32 p1, u32 p2) {
    if (!find(g_outs, h) && !outDevice(h)) return MMSYSERR_INVALHANDLE;
    switch (msg) {
    case MODM_GETNUMDEVS: return midiOutGetNumDevs();
    case MODM_GETDEVCAPS: return midiOutGetDevCaps(h, FarPtr(p1), u16(p2));
    case MODM_PREPARE: return midiOutPrepareHeader(h, FarPtr(p1), u16(p2));
    case MODM_UNPREPARE: return midiOutUnprepareHeader(h, FarPtr(p1), u16(p2));
    case MODM_DATA: return midiOutShortMsg(h, p1);
    case MODM_LONGDATA: return midiOutLongMsg(h, FarPtr(p1), u16(p2));
    case MODM_RESET: return midiOutReset(h);
    case MODM_GETVOLUME: return midiOutGetVolume(h, FarPtr(p1));
    case MODM_SETVOLUME: return midiOutSetVolume(h, p1);
    case MODM_CACHEPATCHES: return midiOutCachePatches(h, hi16(p2), FarPtr(p1), lo16(p2));
    case MODM_CACHEDRUMPATCHES: return midiOutCacheDrumPatches(h, hi16(p2), FarPtr(p1), lo16(p2));
    }
    return MMSYSERR_NOTSUPPORTED;
}

// ==== input =======================================================================================
// One byte from the port. Channel messages are assembled, SysEx data goes into the queued buffers.
void inputByte(u16 h, u8 b, u32 stamp) {
    MidiIn* m = find(g_ins, h);
    if (!m || !m->started) return;
    auto sysexByte = [&](u8 x, bool end) {
        if (m->queue.empty()) return;
        FarPtr hdr = m->queue.front();
        u32 n = goodHdr(hdr) ? mem::rd32(hdr + 8) : 0, cap = goodHdr(hdr) ? mem::rd32(hdr + 4) : 0;
        if (n < cap) {
            if (u8* d = huge(mem::rdFar(hdr), cap)) d[n] = x;
            mem::wr32(hdr + 8, ++n);
        }
        if (n < cap && !end) return;
        m->queue.erase(m->queue.begin());
        hdrDone(hdr);
        notify(m->cb, MIM_LONGDATA, h, hdr.v, stamp);
    };
    if (b >= 0xF8) { notify(m->cb, MIM_DATA, h, b, stamp); return; }
    if (b == 0xF0) { m->inSysex = true; m->running = 0; sysexByte(b, false); return; }
    if (m->inSysex) {
        if (b < 0x80) { sysexByte(b, false); return; }
        m->inSysex = false;
        sysexByte(0xF7, true);
        if (b == 0xF7) return;
        if (!(m = find(g_ins, h))) return;
    }
    if (b >= 0x80) {
        m->msg[0] = b;
        m->have = 1;
        m->running = b < 0xF0 ? b : 0;
        const u8 hi = b & 0xF0;
        m->need = hi == 0xC0 || hi == 0xD0 || b == 0xF1 || b == 0xF3 ? 2 : b >= 0xF4 ? 1 : 3;
    } else {
        if (!m->have) {
            if (!m->running) return;               // data without a status byte
            m->msg[0] = m->running;
            m->have = 1;
            const u8 hi = m->running & 0xF0;
            m->need = hi == 0xC0 || hi == 0xD0 ? 2 : 3;
        }
        if (m->have < 3) m->msg[m->have++] = b;
    }
    if (m->have < m->need) return;
    const u32 packed = m->msg[0] | (m->need > 1 ? m->msg[1] << 8 : 0) | (m->need > 2 ? m->msg[2] << 16 : 0);
    m->have = 0;
    notify(m->cb, MIM_DATA, h, packed, stamp);
}

u16 midiInGetNumDevs() { return u16(ports(true).size()); }
u16 midiInGetDevCaps(u16 id, FarPtr p, u16 size) {
    if (MidiIn* m = find(g_ins, id)) id = m->id;
    if (id >= midiInGetNumDevs()) return MMSYSERR_BADDEVICEID;
    Packer c;
    c.w(MM_MICROSOFT).w(MM_MPU401_MIDIIN).w(0x0100).s(text::fromUtf8(ports(true)[id]), MAXPNAMELEN);
    return putCaps(p, size, c.b);
}
u16 midiInOpen(FarPtr phandle, u16 id, u32 target, u32 instance, u32 flags) {
    if (!phandle || !mem::valid(phandle, 2, true)) return MMSYSERR_INVALPARAM;
    if (id >= midiInGetNumDevs()) return MMSYSERR_BADDEVICEID;
    Callback cb{target, instance, flags & CALLBACK_TYPEMASK, sched::cur()->hInst};
    if (!validCallback(cb)) return MMSYSERR_INVALPARAM;
    const u16 h = newHandle(kMidiIn);
    Task* owner = sched::cur();
    auto port = openMidiIn(id, [owner, h](const u8* p, size_t n, Clock::time_point when) {
        post(owner, [h, when, bytes = std::vector<u8>(p, p + n)] {
            MidiIn* m = find(g_ins, h);
            if (!m || !m->started) return;
            const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(when - m->epoch).count();
            for (u8 b : bytes) inputByte(h, b, u32(std::max<s64>(since, 0)));
        });
    });
    if (!port) return MMSYSERR_ALLOCATED;
    auto m = std::make_unique<MidiIn>();
    m->h = h;
    m->id = id;
    m->owner = owner;
    m->cb = cb;
    m->port = std::move(port);
    g_ins.push_back(std::move(m));
    mem::wr16(phandle, h);
    notify(cb, MIM_OPEN, h, 0, 0);
    return 0;
}
u16 midiInClose(u16 h) {
    MidiIn* m = find(g_ins, h);
    if (!m) return MMSYSERR_INVALHANDLE;
    if (!m->queue.empty()) return MIDIERR_STILLPLAYING;
    Callback cb = m->cb;
    std::erase_if(g_ins, [&](auto& p) { return p->h == h; });
    notify(cb, MIM_CLOSE, h, 0, 0);
    return 0;
}
u16 midiInPrepareHeader(u16 h, FarPtr hdr, u16) { return find(g_ins, h) ? prepare(hdr) : MMSYSERR_INVALHANDLE; }
u16 midiInUnprepareHeader(u16 h, FarPtr hdr, u16) { return find(g_ins, h) ? unprepare(hdr) : MMSYSERR_INVALHANDLE; }
u16 midiInAddBuffer(u16 h, FarPtr hdr, u16) {
    MidiIn* m = find(g_ins, h);
    if (!m) return MMSYSERR_INVALHANDLE;
    if (!goodHdr(hdr)) return MMSYSERR_INVALPARAM;
    const u32 f = hdrFlags(hdr);
    if (!(f & MHDR_PREPARED)) return MIDIERR_UNPREPARED;
    if (f & MHDR_INQUEUE) return MIDIERR_STILLPLAYING;
    mem::wr32(hdr + 8, 0);
    setHdrFlags(hdr, (f & ~MHDR_DONE) | MHDR_INQUEUE);
    m->queue.push_back(hdr);
    return 0;
}
u16 midiInStart(u16 h) {
    MidiIn* m = find(g_ins, h);
    if (!m) return MMSYSERR_INVALHANDLE;
    if (!m->started) m->epoch = Clock::now();
    m->started = true;
    return 0;
}
u16 midiInStop(u16 h) {
    MidiIn* m = find(g_ins, h);
    if (!m) return MMSYSERR_INVALHANDLE;
    m->started = false;
    m->inSysex = false;
    m->have = 0;
    m->running = 0;
    // A partly received message is handed over as it is.
    if (!m->queue.empty() && goodHdr(m->queue.front()) && mem::rd32(m->queue.front() + 8)) {
        FarPtr hdr = m->queue.front();
        m->queue.erase(m->queue.begin());
        hdrDone(hdr);
        const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - m->epoch).count();
        notify(m->cb, MIM_LONGDATA, h, hdr.v, u32(since));
    }
    return 0;
}
u16 midiInReset(u16 h) {
    MidiIn* m = find(g_ins, h);
    if (!m) return MMSYSERR_INVALHANDLE;
    m->started = m->inSysex = false;
    m->have = 0;
    m->running = 0;
    std::vector<FarPtr> q = std::exchange(m->queue, {});
    for (FarPtr p : q) hdrDone(p);
    Callback cb = m->cb;
    for (FarPtr p : q) notify(cb, MIM_LONGDATA, h, p.v, 0);
    return 0;
}
u16 midiInGetID(u16 h, FarPtr p) {
    MidiIn* m = find(g_ins, h);
    if (!m) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(p, 2, true)) return MMSYSERR_INVALPARAM;
    mem::wr16(p, m->id);
    return 0;
}
u32 midiInMessage(u16 h, u16 msg, u32 p1, u32 p2) {
    if (!find(g_ins, h) && h >= midiInGetNumDevs()) return MMSYSERR_INVALHANDLE;
    switch (msg) {
    case MIDM_GETNUMDEVS: return midiInGetNumDevs();
    case MIDM_GETDEVCAPS: return midiInGetDevCaps(h, FarPtr(p1), u16(p2));
    case MIDM_PREPARE: return midiInPrepareHeader(h, FarPtr(p1), u16(p2));
    case MIDM_UNPREPARE: return midiInUnprepareHeader(h, FarPtr(p1), u16(p2));
    case MIDM_ADDBUFFER: return midiInAddBuffer(h, FarPtr(p1), u16(p2));
    case MIDM_START: return midiInStart(h);
    case MIDM_STOP: return midiInStop(h);
    case MIDM_RESET: return midiInReset(h);
    }
    return MMSYSERR_NOTSUPPORTED;
}
}  // namespace

void midiTaskExit(Task& t) {
    for (auto& o : g_outs) if (o->owner == &t) allNotesOff(*o);
    std::erase_if(g_outs, [&](auto& p) { return p->owner == &t; });
    std::erase_if(g_ins, [&](auto& p) { return p->owner == &t; });
}

void registerMidiApi(api::ModuleDef& m) {
    m.fn(201, "MIDIOUTGETNUMDEVS", &midiOutGetNumDevs);
    m.fn(202, "MIDIOUTGETDEVCAPS", &midiOutGetDevCaps);
    m.fn(203, "MIDIOUTGETERRORTEXT", &getErrorText);
    m.fn(204, "MIDIOUTOPEN", &midiOutOpen);
    m.fn(205, "MIDIOUTCLOSE", &midiOutClose);
    m.fn(206, "MIDIOUTPREPAREHEADER", &midiOutPrepareHeader);
    m.fn(207, "MIDIOUTUNPREPAREHEADER", &midiOutUnprepareHeader);
    m.fn(208, "MIDIOUTSHORTMSG", &midiOutShortMsg);
    m.fn(209, "MIDIOUTLONGMSG", &midiOutLongMsg);
    m.fn(210, "MIDIOUTRESET", &midiOutReset);
    m.fn(211, "MIDIOUTGETVOLUME", &midiOutGetVolume);
    m.fn(212, "MIDIOUTSETVOLUME", &midiOutSetVolume);
    m.fn(213, "MIDIOUTCACHEPATCHES", &midiOutCachePatches);
    m.fn(214, "MIDIOUTCACHEDRUMPATCHES", &midiOutCacheDrumPatches);
    m.fn(215, "MIDIOUTGETID", &midiOutGetID);
    m.fn(216, "MIDIOUTMESSAGE", &midiOutMessage);
    m.fn(301, "MIDIINGETNUMDEVS", &midiInGetNumDevs);
    m.fn(302, "MIDIINGETDEVCAPS", &midiInGetDevCaps);
    m.fn(303, "MIDIINGETERRORTEXT", &getErrorText);
    m.fn(304, "MIDIINOPEN", &midiInOpen);
    m.fn(305, "MIDIINCLOSE", &midiInClose);
    m.fn(306, "MIDIINPREPAREHEADER", &midiInPrepareHeader);
    m.fn(307, "MIDIINUNPREPAREHEADER", &midiInUnprepareHeader);
    m.fn(308, "MIDIINADDBUFFER", &midiInAddBuffer);
    m.fn(309, "MIDIINSTART", &midiInStart);
    m.fn(310, "MIDIINSTOP", &midiInStop);
    m.fn(311, "MIDIINRESET", &midiInReset);
    m.fn(312, "MIDIINGETID", &midiInGetID);
    m.fn(313, "MIDIINMESSAGE", &midiInMessage);
}
}  // namespace mm
