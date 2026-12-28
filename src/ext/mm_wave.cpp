// waveOutXxx and waveInXxx. Buffers are copied when they are queued; headers are updated and callbacks made
// in guest context after the mixer or the microphone reports progress.
#include <algorithm>
#include <cmath>

#include "ext/mm_guest.h"

namespace mm {
namespace {
constexpr u32 kHdr = 32;                           // sizeof(WAVEHDR)
constexpr u32 kAllFormats = 0xFFF;                 // WAVE_FORMAT_1M08 ... WAVE_FORMAT_4S16
constexpr size_t kMaxOpen = 64;

struct Queued { u32 tag; FarPtr hdr; };
struct WaveOut {
    u16 h = 0;
    Task* owner = nullptr;
    Callback cb;
    PcmFormat fmt;
    std::unique_ptr<PcmOut> out;
    std::vector<Queued> queue;
    u32 nextTag = 1, pitch = 0x10000, rate = 0x10000;
    Busy busy;
};
struct WaveIn {
    u16 h = 0;
    Task* owner = nullptr;
    Callback cb;
    PcmFormat fmt;
    std::shared_ptr<PcmIn> in;
    std::vector<FarPtr> queue;
    u32 filled = 0;                                // bytes stored in queue.front()
    u64 captured = 0;                              // bytes since the start or the last reset
    bool started = false;
    Busy busy;
};
std::vector<std::unique_ptr<WaveOut>> g_outs;
std::vector<std::unique_ptr<WaveIn>> g_ins;
u32 g_volume = 0xFFFFFFFF;

template <class T> T* find(const std::vector<std::unique_ptr<T>>& v, u16 h) {
    for (auto& p : v) if (p->h == h) return p.get();
    return nullptr;
}
bool goodHdr(FarPtr p) { return p && mem::valid(p, kHdr, true); }
u32 hdrFlags(FarPtr p) { return mem::rd32(p + 16); }
void setHdrFlags(FarPtr p, u32 f) { mem::wr32(p + 16, f); }
void hdrDone(FarPtr p) {                           // the program may have freed the header meanwhile
    if (goodHdr(p)) setHdrFlags(p, (hdrFlags(p) & ~WHDR_INQUEUE) | WHDR_DONE);
}
u8* huge(FarPtr p, u32 len) {                      // nullptr instead of a fault
    if (!len) len = 1;
    if (!p || !mem::valid(p)) return nullptr;
    try { return mem::hugePtr(p, len); } catch (GuestFault&) { return nullptr; }
}

u16 readFormat(FarPtr p, PcmFormat& f) {
    if (!p || !mem::valid(p, 14)) return MMSYSERR_INVALPARAM;
    if (mem::rd16(p) != WAVE_FORMAT_PCM || !mem::valid(p, 16)) return WAVERR_BADFORMAT;
    f.channels = mem::rd16(p + 2);
    f.rate = mem::rd32(p + 4);
    f.bits = mem::rd16(p + 14);
    // Some programs leave the sample size out; the block size tells it.
    if (!f.bits && f.channels) f.bits = u16(mem::rd16(p + 12) * 8 / f.channels);
    return f.supported() ? MMSYSERR_NOERROR : WAVERR_BADFORMAT;
}

u16 prepare(FarPtr hdr) {
    if (!goodHdr(hdr)) return MMSYSERR_INVALPARAM;
    if (hdrFlags(hdr) & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    if (!huge(mem::rdFar(hdr), mem::rd32(hdr + 4))) return MMSYSERR_INVALPARAM;
    setHdrFlags(hdr, hdrFlags(hdr) | WHDR_PREPARED);
    return 0;
}
u16 unprepare(FarPtr hdr) {
    if (!goodHdr(hdr)) return MMSYSERR_INVALPARAM;
    if (hdrFlags(hdr) & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    if (hdrFlags(hdr) & WHDR_PREPARED) setHdrFlags(hdr, (hdrFlags(hdr) & ~WHDR_PREPARED) | WHDR_DONE);
    return 0;
}

// Stores a position in the format the caller asked for, or in bytes if that is not possible.
u16 putPosition(FarPtr t, u16 size, u64 frames, const PcmFormat& f) {
    if (!t || !mem::valid(t, std::max<u16>(6, std::min<u16>(size, 8)), true)) return MMSYSERR_INVALPARAM;
    switch (mem::rd16(t)) {
    case TIME_MS: mem::wr32(t + 2, u32(frames * 1000 / f.rate)); break;
    case TIME_SAMPLES: mem::wr32(t + 2, u32(frames)); break;
    default: mem::wr16(t, TIME_BYTES); mem::wr32(t + 2, u32(frames * f.frameBytes())); break;
    }
    return 0;
}

Callback callbackFrom(u32 target, u32 instance, u32 flags) {
    return {target, instance, flags & CALLBACK_TYPEMASK, sched::cur()->hInst};
}

// ==== output ======================================================================================
void drainOut(u16 h) {
    WaveOut* w = find(g_outs, h);
    if (!w) return;
    for (u32 tag : w->out->takeDone()) {
        w = find(g_outs, h);                       // the callback may have closed or reset the device
        if (!w) return;
        auto it = std::find_if(w->queue.begin(), w->queue.end(), [&](auto& q) { return q.tag == tag; });
        if (it == w->queue.end()) continue;
        FarPtr hdr = it->hdr;
        w->queue.erase(it);
        hdrDone(hdr);
        LOG("mmsys", "wave %04x: header %08x done", h, hdr.v);
        notify(w->cb, WOM_DONE, h, hdr.v, 0);
    }
}

u16 waveOutGetNumDevs() { return waveOutDevices(); }
bool outDevice(u16 id) { return id < waveOutDevices() || id == WAVE_MAPPER; }

u16 waveOutGetDevCaps(u16 id, FarPtr p, u16 size) {
    if (WaveOut* w = find(g_outs, id)) { (void)w; id = 0; }
    if (!outDevice(id)) return MMSYSERR_BADDEVICEID;
    Packer c;
    c.w(MM_MICROSOFT).w(MM_WAVE_MAPPER).w(0x0100).s("MacWin3 Sound Output", MAXPNAMELEN).d(kAllFormats).w(2)
        .d(WAVECAPS_PITCH | WAVECAPS_PLAYBACKRATE | WAVECAPS_VOLUME | WAVECAPS_LRVOLUME);
    return putCaps(p, size, c.b);
}

u16 waveOutOpen(FarPtr phandle, u16 id, FarPtr format, u32 target, u32 instance, u32 flags) {
    PcmFormat f;
    if (!outDevice(id)) return MMSYSERR_BADDEVICEID;
    if (u16 e = readFormat(format, f)) return e;
    if (flags & WAVE_FORMAT_QUERY) return 0;
    if (!phandle || !mem::valid(phandle, 2, true)) return MMSYSERR_INVALPARAM;
    Callback cb = callbackFrom(target, instance, flags);
    if (!validCallback(cb)) return MMSYSERR_INVALPARAM;
    if (g_outs.size() >= kMaxOpen) return MMSYSERR_ALLOCATED;
    auto w = std::make_unique<WaveOut>();
    const u16 h = newHandle(kWaveOut);
    Task* owner = sched::cur();
    w->h = h;
    w->owner = owner;
    w->cb = cb;
    w->fmt = f;
    w->out = std::make_unique<PcmOut>(f, [owner, h] { post(owner, [h] { drainOut(h); }); });
    LOG("mmsys", "wave out %04x: %u Hz, %u channel(s), %u bits", h, f.rate, f.channels, f.bits);
    g_outs.push_back(std::move(w));
    mem::wr16(phandle, h);
    wakeMixer();                                   // the hardware needs a moment to start
    notify(cb, WOM_OPEN, h, 0, 0);
    return 0;
}

u16 waveOutClose(u16 h) {
    drainOut(h);
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!w->queue.empty()) return WAVERR_STILLPLAYING;
    Callback cb = w->cb;
    std::erase_if(g_outs, [&](auto& p) { return p->h == h; });
    notify(cb, WOM_CLOSE, h, 0, 0);
    return 0;
}

u16 waveOutPrepareHeader(u16 h, FarPtr hdr, u16) { return find(g_outs, h) ? prepare(hdr) : MMSYSERR_INVALHANDLE; }
u16 waveOutUnprepareHeader(u16 h, FarPtr hdr, u16) { return find(g_outs, h) ? unprepare(hdr) : MMSYSERR_INVALHANDLE; }

u16 waveOutWrite(u16 h, FarPtr hdr, u16) {
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!goodHdr(hdr)) return MMSYSERR_INVALPARAM;
    const u32 f = hdrFlags(hdr);
    if (!(f & WHDR_PREPARED)) return WAVERR_UNPREPARED;
    if (f & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    const u32 len = mem::rd32(hdr + 4);
    const u8* data = huge(mem::rdFar(hdr), len);
    if (!data) return MMSYSERR_INVALPARAM;
    setHdrFlags(hdr, (f & ~WHDR_DONE) | WHDR_INQUEUE);
    const u32 tag = w->nextTag++;
    w->queue.push_back({tag, hdr});
    LOG("mmsys", "wave %04x: write header %08x, %u bytes, flags %x, loops %u", h, hdr.v, len, f, mem::rd32(hdr + 20));
    w->out->write(tag, std::vector<u8>(data, data + len), {(f & WHDR_BEGINLOOP) != 0, (f & WHDR_ENDLOOP) != 0, mem::rd32(hdr + 20)});
    return 0;
}

u16 waveOutPause(u16 h) {
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    w->out->pause();
    return 0;
}
u16 waveOutRestart(u16 h) {
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    w->out->resume();
    return 0;
}
u16 waveOutReset(u16 h) {
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    w->out->reset();
    std::vector<Queued> q = std::exchange(w->queue, {});
    for (auto& x : q) hdrDone(x.hdr);
    Callback cb = w->cb;
    for (auto& x : q) notify(cb, WOM_DONE, h, x.hdr.v, 0);
    return 0;
}
u16 waveOutBreakLoop(u16 h) {
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    w->out->breakLoop();
    return 0;
}
u16 waveOutGetPosition(u16 h, FarPtr t, u16 size) {
    drainOut(h);
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    return putPosition(t, size, w->out->position(), w->fmt);
}

// Pitch, rate and volume accept a handle; volume also a device id.
u16 waveOutGetPitch(u16 h, FarPtr p) {
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(p, 4, true)) return MMSYSERR_INVALPARAM;
    mem::wr32(p, w->pitch);
    return 0;
}
u16 waveOutSetPitch(u16 h, u32 v) {                // 16.16 fixed point
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!v) return MMSYSERR_INVALPARAM;
    w->pitch = v;
    w->out->setPitch(v / 65536.0);
    return 0;
}
u16 waveOutGetPlaybackRate(u16 h, FarPtr p) {
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(p, 4, true)) return MMSYSERR_INVALPARAM;
    mem::wr32(p, w->rate);
    return 0;
}
u16 waveOutSetPlaybackRate(u16 h, u32 v) {
    WaveOut* w = find(g_outs, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!v) return MMSYSERR_INVALPARAM;
    w->rate = v;
    w->out->setSpeed(v / 65536.0);
    return 0;
}
u16 waveOutGetVolume(u16 id, FarPtr p) {
    if (!outDevice(id) && !find(g_outs, id)) return MMSYSERR_BADDEVICEID;
    if (!mem::valid(p, 4, true)) return MMSYSERR_INVALPARAM;
    mem::wr32(p, g_volume);
    return 0;
}
u16 waveOutSetVolume(u16 id, u32 v) {              // low word left, high word right
    if (!outDevice(id) && !find(g_outs, id)) return MMSYSERR_BADDEVICEID;
    g_volume = v;
    setWaveVolume(float(lo16(v)) / 65535.0f, float(hi16(v)) / 65535.0f);
    return 0;
}
u16 waveOutGetID(u16 h, FarPtr p) {
    if (!find(g_outs, h)) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(p, 2, true)) return MMSYSERR_INVALPARAM;
    mem::wr16(p, 0);
    return 0;
}
// Messages for the device driver. Those that have an equivalent function are answered, private ones are not.
u32 waveOutMessage(u16 h, u16 msg, u32 p1, u32 p2) {
    if (!find(g_outs, h) && !outDevice(h)) return MMSYSERR_INVALHANDLE;
    switch (msg) {
    case WODM_GETNUMDEVS: return waveOutGetNumDevs();
    case WODM_GETDEVCAPS: return waveOutGetDevCaps(h, FarPtr(p1), u16(p2));
    case WODM_PREPARE: return waveOutPrepareHeader(h, FarPtr(p1), u16(p2));
    case WODM_UNPREPARE: return waveOutUnprepareHeader(h, FarPtr(p1), u16(p2));
    case WODM_WRITE: return waveOutWrite(h, FarPtr(p1), u16(p2));
    case WODM_PAUSE: return waveOutPause(h);
    case WODM_RESTART: return waveOutRestart(h);
    case WODM_RESET: return waveOutReset(h);
    case WODM_GETPOS: return waveOutGetPosition(h, FarPtr(p1), u16(p2));
    case WODM_GETPITCH: return waveOutGetPitch(h, FarPtr(p1));
    case WODM_SETPITCH: return waveOutSetPitch(h, p1);
    case WODM_GETVOLUME: return waveOutGetVolume(h, FarPtr(p1));
    case WODM_SETVOLUME: return waveOutSetVolume(h, p1);
    case WODM_GETPLAYBACKRATE: return waveOutGetPlaybackRate(h, FarPtr(p1));
    case WODM_SETPLAYBACKRATE: return waveOutSetPlaybackRate(h, p1);
    case WODM_BREAKLOOP: return waveOutBreakLoop(h);
    }
    return MMSYSERR_NOTSUPPORTED;
}

// ==== input =======================================================================================
// Moves captured bytes into the queued buffers. flush returns a partly filled buffer, too.
void drainIn(u16 h, bool flush = false) {
    WaveIn* w = find(g_ins, h);
    if (!w) return;
    const std::vector<u8> data = w->in->take();
    if (!w->started) return;
    w->captured += data.size();
    size_t at = 0;
    for (;;) {
        w = find(g_ins, h);
        if (!w || w->queue.empty()) return;        // no buffer: the sound is lost, as on real hardware
        FarPtr hdr = w->queue.front();
        const u32 cap = goodHdr(hdr) ? mem::rd32(hdr + 4) : 0;
        const u32 n = u32(std::min<size_t>(data.size() - at, cap - std::min(cap, w->filled)));
        if (n) {
            if (u8* d = huge(mem::rdFar(hdr), cap)) std::memcpy(d + w->filled, data.data() + at, n);
            at += n;
            w->filled += n;
            mem::wr32(hdr + 8, w->filled);
        }
        const bool full = w->filled >= cap;
        if (!full && !(flush && at == data.size() && w->filled)) return;
        w->queue.erase(w->queue.begin());
        w->filled = 0;
        hdrDone(hdr);
        LOG("mmsys", "wave in %04x: header %08x done", h, hdr.v);
        notify(w->cb, WIM_DATA, h, hdr.v, 0);
    }
}

u16 waveInGetNumDevs() { return waveInDevices(); }
bool inDevice(u16 id) { const u16 n = waveInDevices(); return id < n || (id == WAVE_MAPPER && n); }

u16 waveInGetDevCaps(u16 id, FarPtr p, u16 size) {
    if (find(g_ins, id)) id = 0;
    if (!inDevice(id)) return MMSYSERR_BADDEVICEID;
    Packer c;
    c.w(MM_MICROSOFT).w(MM_WAVE_MAPPER).w(0x0100).s("MacWin3 Sound Input", MAXPNAMELEN).d(kAllFormats).w(2);
    return putCaps(p, size, c.b);
}
u16 waveInOpen(FarPtr phandle, u16 id, FarPtr format, u32 target, u32 instance, u32 flags) {
    PcmFormat f;
    if (!inDevice(id)) return MMSYSERR_BADDEVICEID;
    if (u16 e = readFormat(format, f)) return e;
    if (flags & WAVE_FORMAT_QUERY) return 0;
    if (!phandle || !mem::valid(phandle, 2, true)) return MMSYSERR_INVALPARAM;
    Callback cb = callbackFrom(target, instance, flags);
    if (!validCallback(cb)) return MMSYSERR_INVALPARAM;
    if (g_ins.size() >= kMaxOpen) return MMSYSERR_ALLOCATED;
    sched::awaitHost(askForCapture);
    if (g_ins.size() >= kMaxOpen) return MMSYSERR_ALLOCATED;       // others went on meanwhile
    const u16 h = newHandle(kWaveIn);
    Task* owner = sched::cur();
    std::shared_ptr<PcmIn> in = openCapture(f, [owner, h] { post(owner, [h] { drainIn(h); }); });
    if (!in) return MMSYSERR_NOTENABLED;
    auto w = std::make_unique<WaveIn>();
    w->h = h;
    w->owner = owner;
    w->cb = cb;
    w->fmt = f;
    w->in = std::move(in);
    g_ins.push_back(std::move(w));
    if (mem::valid(phandle, 2, true)) mem::wr16(phandle, h);
    LOG("mmsys", "wave in %04x: %u Hz, %u channel(s), %u bits", h, f.rate, f.channels, f.bits);
    notify(cb, WIM_OPEN, h, 0, 0);
    return 0;
}
u16 waveInClose(u16 h) {
    WaveIn* w = find(g_ins, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!w->queue.empty()) return WAVERR_STILLPLAYING;
    Callback cb = w->cb;
    w->in->stop();
    std::erase_if(g_ins, [&](auto& p) { return p->h == h; });
    notify(cb, WIM_CLOSE, h, 0, 0);
    return 0;
}
u16 waveInPrepareHeader(u16 h, FarPtr hdr, u16) { return find(g_ins, h) ? prepare(hdr) : MMSYSERR_INVALHANDLE; }
u16 waveInUnprepareHeader(u16 h, FarPtr hdr, u16) { return find(g_ins, h) ? unprepare(hdr) : MMSYSERR_INVALHANDLE; }
u16 waveInAddBuffer(u16 h, FarPtr hdr, u16) {
    WaveIn* w = find(g_ins, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!goodHdr(hdr)) return MMSYSERR_INVALPARAM;
    const u32 f = hdrFlags(hdr);
    if (!(f & WHDR_PREPARED)) return WAVERR_UNPREPARED;
    if (f & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    if (!huge(mem::rdFar(hdr), mem::rd32(hdr + 4))) return MMSYSERR_INVALPARAM;
    mem::wr32(hdr + 8, 0);
    setHdrFlags(hdr, (f & ~WHDR_DONE) | WHDR_INQUEUE);
    w->queue.push_back(hdr);
    return 0;
}
u16 waveInStart(u16 h) {
    WaveIn* w = find(g_ins, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (w->started) return 0;
    w->in->take();
    w->started = true;
    std::shared_ptr<PcmIn> in = w->in;
    bool ok = false;
    sched::blocking([&] { ok = in->start(); });
    if (!ok) { if ((w = find(g_ins, h))) w->started = false; return MMSYSERR_ERROR; }
    return 0;
}
u16 waveInStop(u16 h) {
    WaveIn* w = find(g_ins, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (!w->started) return 0;
    w->in->stop();
    drainIn(h, true);
    if ((w = find(g_ins, h))) w->started = false;
    return 0;
}
u16 waveInReset(u16 h) {
    WaveIn* w = find(g_ins, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (w->started) { w->in->stop(); drainIn(h); }
    if (!(w = find(g_ins, h))) return 0;
    w->started = false;
    w->filled = 0;
    w->captured = 0;
    std::vector<FarPtr> q = std::exchange(w->queue, {});
    for (FarPtr p : q) hdrDone(p);
    Callback cb = w->cb;
    for (FarPtr p : q) notify(cb, WIM_DATA, h, p.v, 0);
    return 0;
}
u16 waveInGetPosition(u16 h, FarPtr t, u16 size) {
    drainIn(h);
    WaveIn* w = find(g_ins, h);
    if (!w) return MMSYSERR_INVALHANDLE;
    return putPosition(t, size, w->captured / w->fmt.frameBytes(), w->fmt);
}
u16 waveInGetID(u16 h, FarPtr p) {
    if (!find(g_ins, h)) return MMSYSERR_INVALHANDLE;
    if (!mem::valid(p, 2, true)) return MMSYSERR_INVALPARAM;
    mem::wr16(p, 0);
    return 0;
}
u32 waveInMessage(u16 h, u16 msg, u32 p1, u32 p2) {
    if (!find(g_ins, h) && !inDevice(h)) return MMSYSERR_INVALHANDLE;
    switch (msg) {
    case WIDM_GETNUMDEVS: return waveInGetNumDevs();
    case WIDM_GETDEVCAPS: return waveInGetDevCaps(h, FarPtr(p1), u16(p2));
    case WIDM_PREPARE: return waveInPrepareHeader(h, FarPtr(p1), u16(p2));
    case WIDM_UNPREPARE: return waveInUnprepareHeader(h, FarPtr(p1), u16(p2));
    case WIDM_ADDBUFFER: return waveInAddBuffer(h, FarPtr(p1), u16(p2));
    case WIDM_START: return waveInStart(h);
    case WIDM_STOP: return waveInStop(h);
    case WIDM_RESET: return waveInReset(h);
    case WIDM_GETPOS: return waveInGetPosition(h, FarPtr(p1), u16(p2));
    }
    return MMSYSERR_NOTSUPPORTED;
}
}  // namespace

u16 waveOutDevices() { return 1; }
u16 waveInDevices() {
    // Asking macOS takes a moment and programs call this in loops.
    static Clock::time_point asked;
    static u16 n = 0;
    const auto now = Clock::now();
    if (asked == Clock::time_point() || now - asked > std::chrono::seconds(2)) { asked = now; n = captureAvailable() ? 1 : 0; }
    return n;
}

// Windows left devices open when a program forgot to close them; here they go away with it.
void waveTaskExit(Task& t) {
    std::erase_if(g_outs, [&](auto& w) { return w->owner == &t; });
    std::erase_if(g_ins, [&](auto& w) { if (w->owner == &t) w->in->stop(); return w->owner == &t; });
}

void registerWaveApi(api::ModuleDef& m) {
    m.fn(401, "WAVEOUTGETNUMDEVS", &waveOutGetNumDevs);
    m.fn(402, "WAVEOUTGETDEVCAPS", &waveOutGetDevCaps);
    m.fn(403, "WAVEOUTGETERRORTEXT", &getErrorText);
    m.fn(404, "WAVEOUTOPEN", &waveOutOpen);
    m.fn(405, "WAVEOUTCLOSE", &waveOutClose);
    m.fn(406, "WAVEOUTPREPAREHEADER", &waveOutPrepareHeader);
    m.fn(407, "WAVEOUTUNPREPAREHEADER", &waveOutUnprepareHeader);
    m.fn(408, "WAVEOUTWRITE", &waveOutWrite);
    m.fn(409, "WAVEOUTPAUSE", &waveOutPause);
    m.fn(410, "WAVEOUTRESTART", &waveOutRestart);
    m.fn(411, "WAVEOUTRESET", &waveOutReset);
    m.fn(412, "WAVEOUTGETPOSITION", &waveOutGetPosition);
    m.fn(413, "WAVEOUTGETPITCH", &waveOutGetPitch);
    m.fn(414, "WAVEOUTSETPITCH", &waveOutSetPitch);
    m.fn(415, "WAVEOUTGETVOLUME", &waveOutGetVolume);
    m.fn(416, "WAVEOUTSETVOLUME", &waveOutSetVolume);
    m.fn(417, "WAVEOUTGETPLAYBACKRATE", &waveOutGetPlaybackRate);
    m.fn(418, "WAVEOUTSETPLAYBACKRATE", &waveOutSetPlaybackRate);
    m.fn(419, "WAVEOUTBREAKLOOP", &waveOutBreakLoop);
    m.fn(420, "WAVEOUTGETID", &waveOutGetID);
    m.fn(421, "WAVEOUTMESSAGE", &waveOutMessage);
    m.fn(501, "WAVEINGETNUMDEVS", &waveInGetNumDevs);
    m.fn(502, "WAVEINGETDEVCAPS", &waveInGetDevCaps);
    m.fn(503, "WAVEINGETERRORTEXT", &getErrorText);
    m.fn(504, "WAVEINOPEN", &waveInOpen);
    m.fn(505, "WAVEINCLOSE", &waveInClose);
    m.fn(506, "WAVEINPREPAREHEADER", &waveInPrepareHeader);
    m.fn(507, "WAVEINUNPREPAREHEADER", &waveInUnprepareHeader);
    m.fn(508, "WAVEINADDBUFFER", &waveInAddBuffer);
    m.fn(509, "WAVEINSTART", &waveInStart);
    m.fn(510, "WAVEINSTOP", &waveInStop);
    m.fn(511, "WAVEINRESET", &waveInReset);
    m.fn(512, "WAVEINGETPOSITION", &waveInGetPosition);
    m.fn(513, "WAVEINGETID", &waveInGetID);
    m.fn(514, "WAVEINMESSAGE", &waveInMessage);
}
}  // namespace mm
