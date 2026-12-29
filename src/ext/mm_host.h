// Host side of the multimedia services: timing, PCM output with a software mixer, PCM capture and MIDI.
// Nothing here touches guest memory; every callback runs on a host thread and has to use mm::post (see
// mm_guest.h) to get back to the program. With MACWIN3_NOSOUND=1 no audio or MIDI device is opened, but all
// timing stays real: a clock-driven output takes the place of the sound card. MACWIN3_SOUNDFILE=<path.wav>
// additionally writes what would have been heard to a file.
#pragma once
#include <chrono>

#include "common/types.h"

namespace mm {
using Clock = std::chrono::steady_clock;

bool silent();                                     // MACWIN3_NOSOUND is set

// ---- service thread: mm_service.cpp --------------------------------------------------------------
using Job = u64;
// Runs fn on the high-priority service thread at the given time. fn must be quick.
Job at(Clock::time_point when, std::function<void()> fn);
void cancel(Job j);                                // the job may still be running when this returns
void busy(int delta);                              // +1/-1: keeps macOS from throttling the process meanwhile
struct Busy {                                      // the same as a member or local
    Busy() { busy(1); }
    ~Busy() { busy(-1); }
    Busy(const Busy&) = delete;
};

// ---- PCM output: mm_mixer.cpp, device in mm_audio.mm ---------------------------------------------
struct PcmFormat {
    u16 channels = 1, bits = 8;
    u32 rate = 11025;
    u32 frameBytes() const { return u32(channels) * bits / 8; }
    u32 bytesPerSec() const { return rate * frameBytes(); }
    bool supported() const { return (channels == 1 || channels == 2) && (bits == 8 || bits == 16) && rate >= 1000 && rate <= 96000; }
    bool operator==(const PcmFormat&) const = default;
};

struct Stream;
class PcmOut {                                     // all methods are thread-safe
public:
    // onDone runs on the service thread at the moment the last sample of a block has been heard. It must
    // tolerate one late call after the object is gone.
    PcmOut(const PcmFormat& f, std::function<void()> onDone);
    ~PcmOut();                                     // silences the stream
    PcmOut(const PcmOut&) = delete;

    struct Loop { bool begin = false, end = false; u32 count = 1; };
    void write(u32 tag, std::vector<u8> data, Loop loop);
    void write(u32 tag, std::vector<u8> data) { write(tag, std::move(data), Loop()); }
    std::vector<u32> takeDone();                   // tags of finished blocks, in order, each reported once
    std::vector<u32> reset();                      // drops everything; tags not reported yet; position 0
    void pause();
    void resume();
    bool paused() const;
    void breakLoop();
    u64 position() const;                          // sample frames heard since the start or the last reset
    bool idle() const;                             // nothing queued or audible

    void setVolume(float left, float right);       // 0..1
    void setSpeed(double factor);                  // playback rate; keeps the pitch
    void setPitch(double factor);                  // keeps the speed
private:
    std::shared_ptr<Stream> s_;
};

// Volume of the wave device: applies to all streams.
void setWaveVolume(float left, float right);

// Device side of the mixer.
constexpr u32 kMixRate = 48000;
void render(float* left, float* right, u32 frames, Clock::time_point heardAt);   // called by the device
bool deviceStart();                                // mm_audio.mm; false = no usable output
void deviceOpened();                               // called when the attempt to open the output is over
void deviceStop();
// Adds a source mixed into the output while it returns true (the synthesizer). Runs with the mixer lock held.
void setSynthSource(std::function<bool(float* left, float* right, u32 frames)> source);
void wakeMixer();                                  // something may have to be rendered
struct MixerLock { MixerLock(); ~MixerLock(); };

// ---- PCM input: mm_audio.mm ----------------------------------------------------------------------
bool captureAvailable();                           // a microphone exists and is not forbidden
class PcmIn {
public:
    virtual ~PcmIn() = default;
    virtual bool start() = 0;
    virtual void stop() = 0;                       // what was captured so far remains available
    virtual std::vector<u8> take() = 0;
};
// May block while macOS asks the user for permission. nullptr = no access. onData: host thread.
// macOS asks the user once whether the program may listen. answered is called when that is settled, on any thread.
void askForCapture(std::function<void()> answered);
std::shared_ptr<PcmIn> openCapture(const PcmFormat& f, std::function<void()> onData);

// ---- MIDI: mm_midi.mm ----------------------------------------------------------------------------
struct MidiPort {
    virtual ~MidiPort() = default;
    virtual void send(const u8* bytes, size_t n) = 0;            // complete messages, SysEx included
};
void setMidiVolume(u32 leftRight);                 // of the built-in synthesizer; low word left, high word right
std::vector<std::string> midiOutputs();            // UTF-8 names; [0] is the built-in synthesizer
std::shared_ptr<MidiPort> openMidiOut(size_t index);
std::vector<std::string> midiInputs();
using MidiSink = std::function<void(const u8* bytes, size_t n, Clock::time_point when)>;
std::shared_ptr<void> openMidiIn(size_t index, MidiSink sink);   // closed when the pointer is dropped

// ---- audio CDs: mm_cd.mm -------------------------------------------------------------------------
struct CdTrack { std::string path; u32 start = 0, frames = 0; };  // in CD frames (1/75 s), start relative to track 1
struct CdDisc { std::string volume; std::vector<CdTrack> tracks; u32 length = 0; };
std::optional<CdDisc> findAudioCd();
// Reads 44.1 kHz stereo 16-bit samples; returns fewer bytes at the end of the track.
std::vector<u8> readCdAudio(const CdTrack& t, u32 fromFrame, u32 frames);
void ejectCd(const CdDisc& d);

// ---- game controllers: mm_joy.mm -----------------------------------------------------------------
struct JoyState { bool connected = false; u16 x = 0x7FFF, y = 0x7FFF, z = 0x7FFF; u16 buttons = 0; std::string name; };
int joyCount();
JoyState joyState(int index);
}  // namespace mm
