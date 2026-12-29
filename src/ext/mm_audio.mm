// Sound card access: the default output fed by the mixer, microphone capture, and keeping macOS from
// slowing the process down while something plays.
#include "platform/mac/cocoa.h"

#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#include <mach/mach_time.h>

#include <atomic>
#include <mutex>

#include "common/log.h"
#include "ext/mm_host.h"

namespace mm {
namespace {
AudioUnit g_unit = nullptr;                        // used on the control queue only
bool g_unitRunning = false;

dispatch_queue_t control() {
    static dispatch_queue_t q = dispatch_queue_create("macwin3.audio", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
    return q;
}

Clock::time_point fromHostTime(u64 t) {
    static const mach_timebase_info_data_t tb = [] { mach_timebase_info_data_t i; mach_timebase_info(&i); return i; }();
    const auto now = Clock::now();
    const double ns = (double(t) - double(mach_absolute_time())) * tb.numer / tb.denom;
    return now + std::chrono::nanoseconds(s64(ns));
}

AudioDeviceID defaultDevice(bool input) {
    AudioObjectPropertyAddress a{input ? kAudioHardwarePropertyDefaultInputDevice : kAudioHardwarePropertyDefaultOutputDevice,
                                 kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioDeviceID id = kAudioObjectUnknown;
    UInt32 size = sizeof id;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, &id)) return kAudioObjectUnknown;
    return id;
}

OSStatus fill(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp* ts, UInt32, UInt32 frames, AudioBufferList* io) {
    const auto when = ts->mFlags & kAudioTimeStampHostTimeValid ? fromHostTime(ts->mHostTime) : Clock::now();
    render(static_cast<float*>(io->mBuffers[0].mData), static_cast<float*>(io->mBuffers[1].mData), frames, when);
    return noErr;
}

bool openUnit() {
    AudioComponentDescription d{kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
    AudioComponent c = AudioComponentFindNext(nullptr, &d);
    if (!c || AudioComponentInstanceNew(c, &g_unit)) { g_unit = nullptr; return false; }
    AudioStreamBasicDescription f{};
    f.mSampleRate = kMixRate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = AudioFormatFlags(kAudioFormatFlagsNativeFloatPacked) | AudioFormatFlags(kAudioFormatFlagIsNonInterleaved);
    f.mBytesPerPacket = f.mBytesPerFrame = 4;
    f.mFramesPerPacket = 1;
    f.mChannelsPerFrame = 2;
    f.mBitsPerChannel = 32;
    AURenderCallbackStruct cb{fill, nullptr};
    OSStatus e = AudioUnitSetProperty(g_unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f);
    if (!e) e = AudioUnitSetProperty(g_unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
    if (!e) e = AudioUnitInitialize(g_unit);
    if (!e) return true;
    WARN("mmsys", "cannot open the audio output (error %d)", int(e));
    AudioComponentInstanceDispose(g_unit);
    g_unit = nullptr;
    return false;
}
}  // namespace

bool deviceStart() {
    if (defaultDevice(false) == kAudioObjectUnknown) return false;
    // Waking the hardware takes a while; the program need not wait for it.
    dispatch_async(control(), ^{
        if (!g_unitRunning && (g_unit || openUnit())) {
            OSStatus e = AudioOutputUnitStart(g_unit);
            if (e) WARN("mmsys", "cannot start the audio output (error %d)", int(e));
            g_unitRunning = !e;
        }
        deviceOpened();
    });
    return true;
}
void deviceStop() {
    dispatch_async(control(), ^{
        if (g_unit) {
            AudioOutputUnitStop(g_unit);
            AudioUnitUninitialize(g_unit);
            AudioComponentInstanceDispose(g_unit);
        }
        g_unit = nullptr;
        g_unitRunning = false;
    });
}

void busy(int delta) {
    static std::mutex mu;
    static int count = 0;
    static id<NSObject> activity = nil;
    std::lock_guard<std::mutex> lk(mu);
    count += delta;
    if (count > 0 && !activity) {
        activity = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityOptions(NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical)
                                                                reason:@"Multimedia playback"];
    } else if (count <= 0 && activity) {
        [NSProcessInfo.processInfo endActivity:activity];
        activity = nil;
    }
}

// ---- capture -------------------------------------------------------------------------------------
namespace {
constexpr size_t kMaxCaptured = 10;                // seconds kept while the program does not fetch them

class CaptureBuffer {
public:
    explicit CaptureBuffer(const PcmFormat& f) : fmt(f) {}
    // Samples arrive as 16 bit; the caller of the API gets what it asked for.
    void add(const s16* p, size_t samples) {
        std::lock_guard<std::mutex> lk(mu);
        if (fmt.bits == 16) {
            const u8* b = reinterpret_cast<const u8*>(p);
            data.insert(data.end(), b, b + samples * 2);
        } else {
            data.reserve(data.size() + samples);
            for (size_t i = 0; i < samples; i++) data.push_back(u8((p[i] >> 8) + 128));
        }
        const size_t cap = kMaxCaptured * fmt.bytesPerSec();
        if (data.size() > cap) data.erase(data.begin(), data.begin() + long(data.size() - cap));
    }
    std::vector<u8> take() { std::lock_guard<std::mutex> lk(mu); return std::exchange(data, {}); }
    const PcmFormat fmt;
private:
    std::mutex mu;
    std::vector<u8> data;
};

// Records silence at the right pace.
class NullIn : public PcmIn, public std::enable_shared_from_this<NullIn> {
public:
    NullIn(const PcmFormat& f, std::function<void()> cb) : buf_(f), onData_(std::move(cb)) {}
    bool start() override {
        run_++;
        tick(run_, Clock::now(), 0);
        return true;
    }
    void stop() override { run_++; }
    std::vector<u8> take() override { return buf_.take(); }
private:
    void tick(int run, Clock::time_point t0, u64 done) {
        if (run != run_) return;
        const auto now = Clock::now();
        const u64 due = u64(std::chrono::duration<double>(now - t0).count() * buf_.fmt.rate);
        if (due > done) {
            buf_.add(std::vector<s16>(size_t(due - done) * buf_.fmt.channels).data(), size_t(due - done) * buf_.fmt.channels);
            onData_();
        }
        at(now + std::chrono::milliseconds(20), [w = weak_from_this(), run, t0, due] { if (auto s = w.lock()) s->tick(run, t0, due); });
    }
    CaptureBuffer buf_;
    std::function<void()> onData_;
    std::atomic<int> run_{0};
};

class QueueIn : public PcmIn {
public:
    QueueIn(const PcmFormat& f, std::function<void()> cb) : buf_(f), onData_(std::move(cb)) {}
    ~QueueIn() override { close(); }
    bool start() override {
        if (queue_) return true;
        AudioStreamBasicDescription d{};
        d.mSampleRate = buf_.fmt.rate;
        d.mFormatID = kAudioFormatLinearPCM;
        d.mFormatFlags = AudioFormatFlags(kLinearPCMFormatFlagIsSignedInteger) | AudioFormatFlags(kLinearPCMFormatFlagIsPacked);
        d.mChannelsPerFrame = buf_.fmt.channels;
        d.mBitsPerChannel = 16;
        d.mFramesPerPacket = 1;
        d.mBytesPerPacket = d.mBytesPerFrame = 2u * buf_.fmt.channels;
        if (AudioQueueNewInput(&d, arrived, this, nullptr, nullptr, 0, &queue_)) { queue_ = nullptr; return false; }
        const UInt32 bytes = std::max<UInt32>(d.mBytesPerFrame * (buf_.fmt.rate / 50), 64);
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) {
            AudioQueueBufferRef b = nullptr;
            ok = !AudioQueueAllocateBuffer(queue_, bytes, &b) && !AudioQueueEnqueueBuffer(queue_, b, 0, nullptr);
        }
        if (ok) ok = !AudioQueueStart(queue_, nullptr);
        if (!ok) close();
        return ok;
    }
    void stop() override { close(); }
    std::vector<u8> take() override { return buf_.take(); }
private:
    void close() {
        if (!queue_) return;
        AudioQueueStop(queue_, true);              // hands over the partly filled buffer first
        AudioQueueDispose(queue_, true);
        queue_ = nullptr;
    }
    static void arrived(void* ctx, AudioQueueRef q, AudioQueueBufferRef b, const AudioTimeStamp*, UInt32, const AudioStreamPacketDescription*) {
        auto* me = static_cast<QueueIn*>(ctx);
        if (b->mAudioDataByteSize) {
            me->buf_.add(static_cast<const s16*>(b->mAudioData), b->mAudioDataByteSize / 2);
            me->onData_();
        }
        AudioQueueEnqueueBuffer(q, b, 0, nullptr);
    }
    CaptureBuffer buf_;
    std::function<void()> onData_;
    AudioQueueRef queue_ = nullptr;
};
}  // namespace

bool captureAvailable() {
    if (silent()) return true;
    // Without this key in the bundle macOS ends the process at the first attempt to listen.
    if (![NSBundle.mainBundle objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"]) return false;
    if (defaultDevice(true) == kAudioObjectUnknown) return false;
    const AVAuthorizationStatus s = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    return s == AVAuthorizationStatusAuthorized || s == AVAuthorizationStatusNotDetermined;
}

void askForCapture(std::function<void()> answered) {
    if (silent() || !captureAvailable() ||
        [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio] != AVAuthorizationStatusNotDetermined) { answered(); return; }
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL) { answered(); }];
}

std::shared_ptr<PcmIn> openCapture(const PcmFormat& f, std::function<void()> onData) {
    if (silent()) return std::make_shared<NullIn>(f, std::move(onData));
    if (!captureAvailable()) return nullptr;
    return std::make_shared<QueueIn>(f, std::move(onData));
}
}  // namespace mm
