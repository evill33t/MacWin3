#include "ext/tonegen.h"

#include <AudioToolbox/AudioToolbox.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace tonegen {
namespace {
constexpr int kRate = 44100, kFrames = 1024, kBuffers = 3;

struct Player {
    std::mutex mu;
    std::condition_variable cv;
    std::vector<Tone> tones;
    std::function<void()> done;
    uint64_t serial = 0;                       // bumped by play and stop
    bool pending = false;

    // Render state, used by the worker thread only.
    AudioQueueRef queue = nullptr;
    AudioQueueBufferRef free[kBuffers] = {};
    int freeCount = 0;

    static void returned(void* self, AudioQueueRef, AudioQueueBufferRef b) {
        auto* p = static_cast<Player*>(self);
        std::lock_guard<std::mutex> lk(p->mu);
        if (p->freeCount < kBuffers) p->free[p->freeCount++] = b;
        p->cv.notify_all();
    }
    bool openQueue() {
        AudioStreamBasicDescription f{};
        f.mSampleRate = kRate;
        f.mFormatID = kAudioFormatLinearPCM;
        f.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
        f.mBytesPerPacket = f.mBytesPerFrame = 2;
        f.mFramesPerPacket = f.mChannelsPerFrame = 1;
        f.mBitsPerChannel = 16;
        if (AudioQueueNewOutput(&f, returned, this, nullptr, nullptr, 0, &queue) != noErr) return false;
        freeCount = 0;
        for (int i = 0; i < kBuffers; i++)
            if (AudioQueueAllocateBuffer(queue, kFrames * 2, &free[freeCount]) == noErr) freeCount++;
        return freeCount > 0;
    }
    void closeQueue() {
        if (queue) AudioQueueDispose(queue, true);
        queue = nullptr;
    }
    // Waits until t or a newer command; false when interrupted.
    bool rest(std::unique_lock<std::mutex>& lk, uint64_t mine, std::chrono::milliseconds t) {
        return !cv.wait_for(lk, t, [&] { return serial != mine; });
    }

    void run() {
        const bool silent = getenv("MACWIN3_NOSOUND") != nullptr;
        std::unique_lock<std::mutex> lk(mu);
        for (;;) {
            cv.wait(lk, [&] { return pending; });
            pending = false;
            uint64_t mine = serial;
            std::vector<Tone> list = tones;
            std::function<void()> finished = done;
            bool complete = silent ? sleepThrough(lk, mine, list) : render(lk, mine, list);
            if (complete && serial == mine && finished) {
                lk.unlock();
                finished();
                lk.lock();
            }
        }
    }
    bool sleepThrough(std::unique_lock<std::mutex>& lk, uint64_t mine, const std::vector<Tone>& list) {
        long long ms = 0;
        for (const Tone& t : list) ms += t.soundMs + t.gapMs;
        return rest(lk, mine, std::chrono::milliseconds(ms));
    }
    bool render(std::unique_lock<std::mutex>& lk, uint64_t mine, const std::vector<Tone>& list) {
        lk.unlock();
        bool ok = openQueue();
        lk.lock();
        if (!ok) { lk.unlock(); closeQueue(); lk.lock(); return sleepThrough(lk, mine, list); }
        size_t index = 0;
        long pos = 0;                          // sample position within the tone
        double phase = 0;
        float level = 0;                       // smoothed gain, avoids clicks
        uint32_t noise = 0x1234567;
        bool started = false;
        while (serial == mine && index < list.size()) {
            cv.wait(lk, [&] { return freeCount > 0 || serial != mine; });
            if (serial != mine) break;
            AudioQueueBufferRef b = free[--freeCount];
            lk.unlock();
            auto* out = static_cast<int16_t*>(b->mAudioData);
            for (int i = 0; i < kFrames; i++) {
                while (index < list.size() && pos >= long(list[index].soundMs + list[index].gapMs) * kRate / 1000) { index++; pos = 0; }
                float target = 0, wave = 0;
                if (index < list.size()) {
                    const Tone& t = list[index];
                    if (pos < long(t.soundMs) * kRate / 1000 && (t.hz > 0 || t.noise)) target = t.volume;
                    if (t.noise) {
                        if (pos % 4 == 0) noise = noise * 1664525u + 1013904223u;
                        wave = float(int32_t(noise)) / 2147483648.0f;
                    } else if (t.hz > 0) {
                        phase += t.hz / kRate;
                        if (phase >= 1) phase -= double(long(phase));
                        wave = phase < 0.5 ? 1.0f : -1.0f;
                    }
                    pos++;
                }
                level += (target - level) * 0.02f;
                out[i] = int16_t(wave * level * 0.25f * 32767);
            }
            b->mAudioDataByteSize = kFrames * 2;
            AudioQueueEnqueueBuffer(queue, b, 0, nullptr);
            if (!started) started = AudioQueueStart(queue, nullptr) == noErr;
            lk.lock();
            if (!started) { freeCount = 0; break; }
        }
        bool complete = serial == mine;
        if (complete && started) complete = rest(lk, mine, std::chrono::milliseconds(kBuffers * kFrames * 1000 / kRate + 30));
        lk.unlock();
        closeQueue();
        lk.lock();
        return complete && !started ? sleepThrough(lk, mine, list) : complete;   // no output device: keep the timing
    }
};
Player& player() {
    static Player* p = [] { auto* n = new Player; std::thread([n] { n->run(); }).detach(); return n; }();
    return *p;
}
}  // namespace

void play(std::vector<Tone> tones, std::function<void()> done) {
    Player& p = player();
    std::lock_guard<std::mutex> lk(p.mu);
    p.tones = std::move(tones);
    p.done = std::move(done);
    p.serial++;
    p.pending = true;
    p.cv.notify_all();
}
void stop() {
    Player& p = player();
    std::lock_guard<std::mutex> lk(p.mu);
    p.serial++;
    p.pending = false;
    p.cv.notify_all();
}
}  // namespace tonegen
