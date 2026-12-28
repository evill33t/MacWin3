// SOUND.DRV: the one-voice music interface of Windows 2 and 3.0, played as a quiet square wave. Notes are
// queued by the program and rendered by tonegen on its own thread.
#include <algorithm>
#include <cmath>
#include <mutex>

#include "common/log.h"
#include "common/win16_consts.h"
#include "core/api.h"
#include "core/task.h"
#include "ext/ext.h"
#include "ext/tonegen.h"
#include "platform/platform.h"

namespace {
using namespace win16;
using Clock = std::chrono::steady_clock;

constexpr int kNoteBytes = 6, kDefaultQueue = 192;
constexpr double kTickMs = 65536.0 * 1000 / 1193182;     // durations are given in clock ticks

struct Voice {
    std::mutex mu;                       // shared with the player's completion callback
    Task* owner = nullptr;
    std::vector<tonegen::Tone> waiting;  // queued, not handed to the player yet
    std::vector<Clock::time_point> ends; // when each note being played is over
    bool running = false;
    u32 batch = 0;                       // number of the batch being played; outdated completions are ignored
    int queueBytes = kDefaultQueue, threshold = 0;
    int tempo = 120, volume = 128, mode = S_NORMAL, pitch = 0;
    bool below = false;                  // threshold crossed since the last query
    u8* event = nullptr;                 // guest word set to 1 when that happens
} g;
FarPtr g_event;

s16 err(u16 code) { return s16(code); }
bool mine() { Task* t = sched::cur(); return t && g.owner == t; }

int remainingLocked() {
    auto now = Clock::now();
    return int(g.waiting.size()) + int(std::count_if(g.ends.begin(), g.ends.end(), [&](auto t) { return t > now; }));
}
void playLocked();
void finished(u32 batch) {
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (batch != g.batch) return;
        g.ends.clear();
        if (!g.waiting.empty() && g.running) { playLocked(); return; }
        g.running = false;
        g.below = true;
        if (g.event) { u16 one = 1; std::memcpy(g.event, &one, 2); }
    }
    sched::wakeAll();
}
void playLocked() {
    auto t = Clock::now();
    for (const tonegen::Tone& n : g.waiting) g.ends.push_back(t += std::chrono::milliseconds(n.soundMs + n.gapMs));
    tonegen::play(std::move(g.waiting), [n = ++g.batch] { finished(n); });
    g.waiting.clear();
}
void resetLocked() {
    g.batch++;
    tonegen::stop();
    g.waiting.clear();
    g.ends.clear();
    g.running = false;
    g.queueBytes = kDefaultQueue;
    g.threshold = 0;
    g.tempo = 120; g.volume = 128; g.mode = S_NORMAL; g.pitch = 0;
    g.below = false;
}
// A square wave carries far at full level, so even the loudest setting stays moderate.
float gain(int volume) { return float(std::clamp(volume, 0, 255)) / 255.0f; }

s16 enqueue(const tonegen::Tone& t) {
    std::lock_guard<std::mutex> lk(g.mu);
    if ((remainingLocked() + 1) * kNoteBytes > g.queueBytes) return err(S_SERQFUL);
    g.waiting.push_back(t);
    return 0;
}

s16 OpenSound() {
    Task* t = sched::cur();
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.owner && g.owner != t) return err(S_SERDVNA);
    resetLocked();
    g.owner = t;
    return 1;                            // number of voices
}
void CloseSound() {
    if (!mine()) return;
    std::lock_guard<std::mutex> lk(g.mu);
    resetLocked();
    g.owner = nullptr;
}
s16 SetVoiceQueueSize(s16 voice, s16 bytes) {
    if (!mine() || voice != 1) return err(S_SERDVNA);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.running) return err(S_SERMACT);
    if (bytes < kNoteBytes) return err(S_SEROFM);
    g.queueBytes = bytes;
    return 0;
}
s16 SetVoiceNote(s16 voice, s16 value, s16 length, s16 dots) {
    if (!mine() || voice != 1) return err(S_SERDVNA);
    if (value < 0 || value > 84) return err(S_SERBDNT);
    if (length < 1 || length > 128) return err(S_SERDLN);
    double ms = 240000.0 / g.tempo / length * std::pow(1.5, std::clamp<int>(dots, 0, 4));
    tonegen::Tone t;
    double part = g.mode == S_LEGATO ? 1.0 : g.mode == S_STACCATO ? 0.75 : 0.875;
    t.soundMs = int(ms * part);
    t.gapMs = int(ms) - t.soundMs;
    if (value) t.hz = 440.0 * std::pow(2.0, ((value - 1 + g.pitch) % 84 + 1 - 34) / 12.0);
    t.volume = gain(g.volume);
    return enqueue(t);
}
s16 SetVoiceAccent(s16 voice, s16 tempo, s16 volume, s16 mode, s16 pitch) {
    if (!mine() || voice != 1) return err(S_SERDVNA);
    if (tempo < 32 || tempo > 255) return err(S_SERDTP);
    if (volume < 0 || volume > 255) return err(S_SERDVL);
    if (mode < S_NORMAL || mode > S_STACCATO) return err(S_SERDMD);
    if (pitch < 0 || pitch > 83) return err(S_SERDPT);
    g.tempo = tempo; g.volume = volume; g.mode = mode; g.pitch = pitch;
    return 0;
}
s16 SetVoiceEnvelope(s16 voice, s16, s16) { return !mine() || voice != 1 ? err(S_SERDVNA) : 0; }
s16 SetSoundNoise(s16 source, s16 duration) {
    if (!mine()) return err(S_SERDVNA);
    if (source < S_PERIOD512 || source > S_WHITEVOICE) return err(S_SERDSR);
    tonegen::Tone t;
    t.soundMs = int(u16(duration) * kTickMs);
    t.volume = gain(g.volume);
    static constexpr double kPeriod[4] = {512, 1024, 2048, 1024};
    if (source >= S_WHITE512) t.noise = true;
    else t.hz = 111860.8 / kPeriod[source];
    return enqueue(t);
}
s16 SetVoiceSound(s16 voice, u32 frequency, s16 duration) {
    if (!mine() || voice != 1) return err(S_SERDVNA);
    double hz = hi16(frequency) + lo16(frequency) / 65536.0;
    if (hz > 20000) return err(S_SERDFQ);
    tonegen::Tone t;
    t.hz = hz < 20 ? 0 : hz;
    t.soundMs = int(u16(duration) * kTickMs);
    t.volume = gain(g.volume);
    return enqueue(t);
}
s16 StartSound() {
    if (!mine()) return err(S_SERDVNA);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.waiting.empty() || g.running) return 0;        // later notes follow the ones being played
    g.running = true;
    g.below = false;
    if (g_event) mem::wr16(g_event, 0);
    playLocked();
    return 0;
}
s16 StopSound() {
    if (!mine()) return err(S_SERDVNA);
    std::lock_guard<std::mutex> lk(g.mu);
    g.batch++;
    tonegen::stop();
    g.waiting.clear();
    g.ends.clear();
    g.running = false;
    return 0;
}
s16 WaitSoundState(s16 state) {
    if (state < S_QUEUEEMPTY || state > S_ALLTHRESHOLD) return err(S_SERDST);
    if (!mine()) return err(S_SERDVNA);
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(g.mu);
            if (!g.running || (state != S_QUEUEEMPTY && remainingLocked() <= g.threshold)) return 0;
        }
        sched::wait(Clock::now() + std::chrono::milliseconds(20));
    }
}
s16 SyncAllVoices() { return mine() ? 0 : err(S_SERDVNA); }
s16 CountVoiceNotes(s16 voice) {
    if (voice != 1) return 0;
    std::lock_guard<std::mutex> lk(g.mu);
    return s16(remainingLocked());
}
FarPtr GetThresholdEvent() {
    if (!g_event) {                                      // one word that stays valid for ever
        u16 sel = mem::allocSelectors(1);
        u32 base = sel ? mem::linearAlloc(16) : 0;
        if (!base) return {};
        mem::setDescriptor(sel, base, 15, mem::kPresent | mem::kWritable);
        std::lock_guard<std::mutex> lk(g.mu);
        g_event = FarPtr(sel, 0);
        g.event = mem::ptr(g_event, 2);
    }
    return g_event;
}
s16 GetThresholdStatus() {
    std::lock_guard<std::mutex> lk(g.mu);
    bool b = g.below || (g.running && remainingLocked() < g.threshold);
    g.below = false;
    if (g_event) mem::wr16(g_event, 0);
    return b ? 1 : 0;                                    // one bit per voice
}
s16 SetVoiceThreshold(s16 voice, s16 notes) {
    if (!mine() || voice != 1) return 1;
    std::lock_guard<std::mutex> lk(g.mu);
    if (notes < 0 || notes * kNoteBytes > g.queueBytes) return 1;
    g.threshold = notes;
    return 0;
}
void DoBeep(u16 type) { platform().beep(type); }
u16 Wep(u16) { return 1; }
}  // namespace

void ext::registerSound() {
    api::ModuleDef& m = api::module("SOUND");
    m.fn(1, "OPENSOUND", &OpenSound);
    m.fn(2, "CLOSESOUND", &CloseSound);
    m.fn(3, "SETVOICEQUEUESIZE", &SetVoiceQueueSize);
    m.fn(4, "SETVOICENOTE", &SetVoiceNote);
    m.fn(5, "SETVOICEACCENT", &SetVoiceAccent);
    m.fn(6, "SETVOICEENVELOPE", &SetVoiceEnvelope);
    m.fn(7, "SETSOUNDNOISE", &SetSoundNoise);
    m.fn(8, "SETVOICESOUND", &SetVoiceSound);
    m.fn(9, "STARTSOUND", &StartSound);
    m.fn(10, "STOPSOUND", &StopSound);
    m.fn(11, "WAITSOUNDSTATE", &WaitSoundState);
    m.fn(12, "SYNCALLVOICES", &SyncAllVoices);
    m.fn(13, "COUNTVOICENOTES", &CountVoiceNotes);
    m.fn(14, "GETTHRESHOLDEVENT", &GetThresholdEvent);
    m.fn(15, "GETTHRESHOLDSTATUS", &GetThresholdStatus);
    m.fn(16, "SETVOICETHRESHOLD", &SetVoiceThreshold);
    m.fn(17, "DOBEEP", &DoBeep);
    m.fn(18, "MYOPENSOUND", &OpenSound);
    m.fn(19, "WEP", &Wep);
    sched::onTaskExit([](Task&) { CloseSound(); });
}
