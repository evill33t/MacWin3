// Private interface between the MMSYSTEM source files that run in guest context (baton held).
#pragma once
#include <list>
#include <map>

#include "common/log.h"
#include "common/win16_consts.h"
#include "ext/mm_host.h"
#include "user/user.h"

namespace mm {
using namespace win16;

// ---- interrupts and callbacks: mm_service.cpp ----------------------------------------------------
// Runs fn soon in guest context (any thread). fn is dropped when owner has ended; null = any task will do.
// Timer and driver callbacks of the program run this way: on the owning task when it waits or yields, or in
// the middle of the running guest code at its next branch, as Windows did at interrupt time. They never nest.
void post(Task* owner, std::function<void()> fn);
bool inCallback();
void initService();
// Calls a guest callback with AX = DS = ds, on the current stack if it has room.
u32 callGuest(FarPtr proc, const api::Args& args, HINST16 ds);

struct Callback { u32 target = 0, instance = 0; u32 flags = 0; HINST16 ds = 0; };  // CALLBACK_*
bool notify(const Callback& cb, u16 msg, u16 device, u32 p1, u32 p2);
bool validCallback(const Callback& cb);

enum : u16 { kWaveOut = 0x1000, kWaveIn = 0x2000, kMidiOut = 0x3000, kMidiIn = 0x4000 };
u16 newHandle(u16 kind);

// ---- shared helpers: mmsystem.cpp ----------------------------------------------------------------
std::string errorText(u16 error);                  // MMSYSERR_*, WAVERR_*, MIDIERR_*; empty if unknown
u16 getErrorText(u16 error, FarPtr buf, u16 size); // body of the three xxxGetErrorText functions
u16 putCaps(FarPtr p, u16 size, const std::vector<u8>& caps);   // copies min(size, all) bytes; MMSYSERR_*
class Packer {                                     // builds packed guest structures
public:
    Packer& w(u16 x) { b.push_back(u8(x)); b.push_back(u8(x >> 8)); return *this; }
    Packer& d(u32 x) { return w(u16(x)).w(u16(x >> 16)); }
    Packer& s(std::string_view x, size_t field) {
        x = x.substr(0, field - 1);
        b.insert(b.end(), x.begin(), x.end());
        b.resize(b.size() + field - x.size());
        return *this;
    }
    std::vector<u8> b;
};

struct WaveFile {                                  // a parsed RIFF WAVE image
    PcmFormat fmt;
    u16 tag = 0;                                   // format tag; only WAVE_FORMAT_PCM can be played
    size_t dataOff = 0, dataLen = 0;
};
std::optional<WaveFile> parseWave(const u8* p, size_t n);
bool playSound(std::string name, u16 flags);       // sndPlaySound with a name
bool playSoundImage(const u8* p, size_t n, u16 flags);
void stopSound();

// Tasks that a driver starts with mmTaskCreate while tag is set belong to that tag (an open device).
// awaitDriverTasks gives them the time to end, before the driver they run in is unloaded.
u32 setDriverTag(u32 tag);                         // for the running task; returns the one before
void awaitDriverTasks(u32 tag);

// ---- registration, one per file ------------------------------------------------------------------
void registerWaveApi(api::ModuleDef& m);           // mm_wave.cpp
void registerMidiApi(api::ModuleDef& m);           // mm_midiapi.cpp
void registerMciApi(api::ModuleDef& m);            // mm_mci.cpp
void registerMmioApi(api::ModuleDef& m);           // mmio.cpp
void waveTaskExit(Task& t);
void midiTaskExit(Task& t);
void mciTaskExit(Task& t);
void mmioTaskExit(Task& t);

void setCdVolume(float left, float right);         // mm_mci.cpp
u16 waveOutDevices();
u16 waveInDevices();
}  // namespace mm

