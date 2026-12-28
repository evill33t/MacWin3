// MIDI devices: Apple's DLS synthesizer with the General MIDI sounds of macOS, rendered through the mixer,
// and the ports known to CoreMIDI.
#include "platform/mac/cocoa.h"

#import <AudioToolbox/AudioToolbox.h>
#import <CoreMIDI/CoreMIDI.h>
#include <mach/mach_time.h>

#include <mutex>

#include "common/log.h"
#include "ext/mm_host.h"

namespace mm {
namespace {
std::string toStd(CFStringRef s) {
    NSString* n = (__bridge NSString*)s;
    return n.UTF8String ? std::string(n.UTF8String) : std::string();
}

// Splits a byte stream into messages: calls f(status, data1, data2) or sysex(bytes).
template <class F, class S> void split(const u8* p, size_t n, u8& running, F f, S sysex) {
    for (size_t i = 0; i < n;) {
        u8 st = p[i];
        if (st == 0xF0 || st == 0xF7) {
            size_t e = i + 1;
            while (e < n && p[e] < 0x80) e++;
            if (e < n && p[e] == 0xF7) e++;
            sysex(p + i, e - i);
            i = e;
            running = 0;
            continue;
        }
        if (st >= 0xF8) { f(st, 0, 0); i++; continue; }
        if (st >= 0x80) { i++; running = st < 0xF0 ? st : 0; } else { st = running; }
        if (st < 0x80) { i++; continue; }
        size_t len = st < 0xC0 || (st >= 0xE0 && st < 0xF0) || st == 0xF2 ? 2 : st < 0xE0 || st == 0xF1 || st == 0xF3 ? 1 : 0;
        if (i + len > n) return;
        f(st, len > 0 ? p[i] : u8(0), len > 1 ? p[i + 1] : u8(0));
        i += len;
    }
}

// ---- synthesizer ---------------------------------------------------------------------------------
// One instance is shared by all ports; channels are those of the last sender, like on a real card.
class Synth {
public:
    static Synth& get() { static Synth s; return s; }
    void addUser() {
        std::lock_guard<std::mutex> lk(mu_);
        if (users_++ || unit_ || !wanted()) return;
        AudioComponentDescription d{kAudioUnitType_MusicDevice, kAudioUnitSubType_DLSSynth, kAudioUnitManufacturer_Apple, 0, 0};
        AudioComponent c = AudioComponentFindNext(nullptr, &d);
        AudioUnit u = nullptr;
        if (!c || AudioComponentInstanceNew(c, &u)) { WARN("mmsys", "%s", "the DLS synthesizer is not available"); return; }
        AudioStreamBasicDescription f{};
        f.mSampleRate = kMixRate;
        f.mFormatID = kAudioFormatLinearPCM;
        f.mFormatFlags = AudioFormatFlags(kAudioFormatFlagsNativeFloatPacked) | AudioFormatFlags(kAudioFormatFlagIsNonInterleaved);
        f.mBytesPerPacket = f.mBytesPerFrame = 4;
        f.mFramesPerPacket = 1;
        f.mChannelsPerFrame = 2;
        f.mBitsPerChannel = 32;
        UInt32 slice = kSlice;
        OSStatus e = AudioUnitSetProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &f, sizeof f);
        if (!e) e = AudioUnitSetProperty(u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &slice, sizeof slice);
        if (!e) e = AudioUnitInitialize(u);
        if (e) {
            WARN("mmsys", "the DLS synthesizer failed to start (error %d)", int(e));
            AudioComponentInstanceDispose(u);
            return;
        }
        unit_ = u;
        left_.resize(kSlice);
        right_.resize(kSlice);
        setSynthSource([this](float* l, float* r, u32 n) { return render(l, r, n); });
    }
    void dropUser() { std::lock_guard<std::mutex> lk(mu_); users_--; }   // the unit stays loaded for the next one

    void event(u8 st, u8 a, u8 b) {
        if (!unit_) return;
        {
            MixerLock lk;
            MusicDeviceMIDIEvent(unit_, st, a, b, 0);
            quietAt_ = Clock::now() + std::chrono::seconds(8);
        }
        if ((st & 0xF0) == 0x90) wakeMixer();
    }
    void sysex(const u8* p, size_t n) {
        if (!unit_) return;
        MixerLock lk;
        MusicDeviceSysEx(unit_, p, UInt32(n));
    }
    void volume(float l, float r) { MixerLock lk; volL_ = l; volR_ = r; }
private:
    static constexpr UInt32 kSlice = 4096;
    static bool wanted() { return !silent() || getenv("MACWIN3_SOUNDFILE"); }
    bool render(float* l, float* r, u32 frames) {      // mixer lock held
        const bool active = Clock::now() < quietAt_;
        if (!l || !active) return active;
        float loudest = 0;
        for (u32 done = 0; done < frames;) {
            const u32 n = std::min<u32>(frames - done, kSlice);
            struct { AudioBufferList l; AudioBuffer second; } list;
            list.l.mNumberBuffers = 2;
            list.l.mBuffers[0] = {1, n * 4, left_.data()};
            (&list.l.mBuffers[0])[1] = {1, n * 4, right_.data()};
            AudioTimeStamp ts{};
            ts.mSampleTime = time_;
            ts.mFlags = kAudioTimeStampSampleTimeValid;
            AudioUnitRenderActionFlags flags = 0;
            if (AudioUnitRender(unit_, &flags, &ts, 0, n, &list.l)) return false;
            for (u32 i = 0; i < n; i++) {
                l[done + i] += left_[i] * volL_ * kGain;
                r[done + i] += right_[i] * volR_ * kGain;
                loudest = std::max(loudest, std::abs(left_[i]) + std::abs(right_[i]));
            }
            time_ += n;
            done += n;
        }
        if (loudest > 1e-4f) quietAt_ = std::max(quietAt_, Clock::now() + std::chrono::seconds(1));
        return true;
    }
    static constexpr float kGain = 1.4f;               // the synthesizer is quiet compared with wave audio
    std::mutex mu_;
    int users_ = 0;
    AudioUnit unit_ = nullptr;
    std::vector<float> left_, right_;
    float volL_ = 1, volR_ = 1;
    double time_ = 0;
    Clock::time_point quietAt_{};
};

struct SynthPort : MidiPort {
    SynthPort() { Synth::get().addUser(); }
    ~SynthPort() override { Synth::get().dropUser(); }
    void send(const u8* p, size_t n) override {
        split(p, n, running_, [](u8 st, u8 a, u8 b) {
            LOG("midi", "out %02X %02X %02X", st, a, b);
            if (st < 0xF0) Synth::get().event(st, a, b);
        }, [](const u8* s, size_t len) {
            LOG("midi", "out sysex, %zu bytes", len);
            Synth::get().sysex(s, len);
        });
    }
private:
    u8 running_ = 0;
};

// ---- CoreMIDI ------------------------------------------------------------------------------------
MIDIClientRef client() {
    static MIDIClientRef c = [] {
        MIDIClientRef r = 0;
        if (MIDIClientCreateWithBlock(CFSTR("MacWin3"), &r, ^(const MIDINotification*) {})) r = 0;
        return r;
    }();
    return c;
}
std::string endpointName(MIDIEndpointRef e) {
    CFStringRef s = nullptr;
    if (MIDIObjectGetStringProperty(e, kMIDIPropertyDisplayName, &s) || !s) return "MIDI port";
    std::string r = toStd(s);
    CFRelease(s);
    return r;
}

struct ExternalPort : MidiPort {
    explicit ExternalPort(MIDIEndpointRef e) : dest(e) { if (client()) MIDIOutputPortCreate(client(), CFSTR("out"), &port); }
    ~ExternalPort() override { if (port) MIDIPortDispose(port); }
    void send(const u8* p, size_t n) override {
        if (!port) return;
        auto packet = [&](const u8* d, size_t len) {
            while (len) {
                const size_t part = std::min<size_t>(len, 1024);
                Byte raw[1200];
                auto* l = reinterpret_cast<MIDIPacketList*>(raw);
                MIDIPacket* k = MIDIPacketListInit(l);
                k = MIDIPacketListAdd(l, sizeof raw, k, 0, part, d);
                if (k) MIDISend(port, dest, l);
                d += part;
                len -= part;
            }
        };
        split(p, n, running, [&](u8 st, u8 a, u8 b) {
            const u8 m[3] = {st, a, b};
            const u8 hi = st & 0xF0;
            packet(m, st >= 0xF4 ? 1u : hi == 0xC0 || hi == 0xD0 || st == 0xF1 || st == 0xF3 ? 2u : 3u);
        }, packet);
    }
    MIDIEndpointRef dest;
    MIDIPortRef port = 0;
    u8 running = 0;
};

struct ExternalIn {
    MIDIPortRef port = 0;
    ~ExternalIn() { if (port) MIDIPortDispose(port); }
};
}  // namespace

void setMidiVolume(u32 v) { Synth::get().volume(float(lo16(v)) / 65535.0f, float(hi16(v)) / 65535.0f); }

std::vector<std::string> midiOutputs() {
    std::vector<std::string> v{"General MIDI Synthesizer"};
    if (!silent()) for (ItemCount i = 0, n = MIDIGetNumberOfDestinations(); i < n; i++) v.push_back(endpointName(MIDIGetDestination(i)));
    return v;
}
std::shared_ptr<MidiPort> openMidiOut(size_t index) {
    if (!index) return std::make_shared<SynthPort>();
    if (silent() || index - 1 >= MIDIGetNumberOfDestinations()) return nullptr;
    auto p = std::make_shared<ExternalPort>(MIDIGetDestination(index - 1));
    return p->port ? p : nullptr;
}
std::vector<std::string> midiInputs() {
    std::vector<std::string> v;
    if (!silent()) for (ItemCount i = 0, n = MIDIGetNumberOfSources(); i < n; i++) v.push_back(endpointName(MIDIGetSource(i)));
    return v;
}
std::shared_ptr<void> openMidiIn(size_t index, MidiSink sink) {
    if (silent() || index >= MIDIGetNumberOfSources() || !client()) return nullptr;
    auto in = std::make_shared<ExternalIn>();
    OSStatus e = MIDIInputPortCreateWithBlock(client(), CFSTR("in"), &in->port, ^(const MIDIPacketList* l, void*) {
        const auto now = Clock::now();
        const MIDIPacket* k = &l->packet[0];
        for (UInt32 i = 0; i < l->numPackets; i++) {
            sink(k->data, k->length, now);
            k = MIDIPacketNext(k);
        }
    });
    if (e || MIDIPortConnectSource(in->port, MIDIGetSource(index), nullptr)) return nullptr;
    return in;
}
}  // namespace mm
