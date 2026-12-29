// Software mixer. Every stream keeps a queue of blocks in its own format; render() converts, resamples and
// mixes them for a 48 kHz stereo device. Positions and block completion are derived from the time at which
// the rendered samples leave the device, so they are exact although rendering runs ahead of the sound.
#include <os/lock.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>

#include "common/log.h"
#include "ext/mm_host.h"

namespace mm {
namespace {
using std::chrono::milliseconds;
using Seconds = std::chrono::duration<double>;

os_unfair_lock g_lock = OS_UNFAIR_LOCK_INIT;       // hands its priority to the holder, unlike std::mutex
float g_waveL = 1, g_waveR = 1;                    // volume of the wave device
constexpr int kTaps = 16, kPhases = 256;
constexpr auto kNullQuantum = milliseconds(10);
constexpr auto kDeviceIdle = std::chrono::seconds(6);
// macOS starts AudioComponentRegistrar on demand, which can take more than five seconds to answer.
constexpr auto kOpenLimit = std::chrono::seconds(20);

Clock::duration secs(double s) { return std::chrono::duration_cast<Clock::duration>(Seconds(s)); }

// Shifts the pitch by reading a short delay line at another speed with two crossfaded taps.
class PitchShifter {
public:
    void process(float& l, float& r, double ratio) {
        if (buf_.empty()) buf_.resize(kSize);
        buf_[w_ & kMask] = {l, r};
        phase_ += (1.0 - ratio) / kWindow;
        phase_ -= std::floor(phase_);
        const double other = phase_ >= 0.5 ? phase_ - 0.5 : phase_ + 0.5;
        const float g = float(std::sin(M_PI * phase_));
        const float g1 = g * g, g2 = 1 - g1;
        auto a = tap(phase_ * kWindow), b = tap(other * kWindow);
        l = a[0] * g1 + b[0] * g2;
        r = a[1] * g1 + b[1] * g2;
        w_++;
    }
private:
    static constexpr u32 kSize = 4096, kMask = kSize - 1;
    static constexpr double kWindow = 1800;        // 37 ms
    std::array<float, 2> tap(double delay) const {
        const u32 d = u32(delay);
        const float f = float(delay - d);
        const auto& x = buf_[(w_ - d) & kMask];
        const auto& y = buf_[(w_ - d - 1) & kMask];
        return {x[0] + (y[0] - x[0]) * f, x[1] + (y[1] - x[1]) * f};
    }
    std::vector<std::array<float, 2>> buf_;
    u32 w_ = 0;
    double phase_ = 0;
};
}  // namespace

struct Stream {
    struct Block { u32 tag; std::vector<u8> data; PcmOut::Loop loop; u64 frames; };
    struct Segment { Clock::time_point t0; u64 pos; u64 frames; double fps; };   // what was rendered when
    struct Finished { u32 tag; Clock::time_point when; };

    PcmFormat fmt;
    std::function<void()> onDone;
    std::deque<Block> queue;
    size_t cur = 0;                                // block being played, index into queue
    u64 offset = 0;                                // frames of it already consumed
    bool looping = false, leaveLoop = false;
    size_t loopStart = 0;
    u32 loopsLeft = 0;
    std::vector<Block> trash;                      // finished blocks, freed outside the audio thread
    std::deque<Finished> finished;
    std::deque<Segment> segments;
    u64 consumed = 0;                              // frames taken from the queue since the last reset
    mutable u64 reported = 0;
    bool paused = false;
    float volL = 1, volR = 1, gainL = 1, gainR = 1;
    double speed = 1, pitch = 1;
    // resampler
    std::vector<float> table;                      // kPhases + 1 rows of kTaps coefficients
    double tableStep = 0;
    std::array<std::array<float, 2 * kTaps>, 2> hist{};   // doubled ring, so that a window is contiguous
    int histAt = 0;
    double frac = 0;
    int tail = 0;                                  // source frames of silence still to push through the filter
    PitchShifter shifter;

    double step() const { return fmt.rate * speed / kMixRate; }

    void buildTable() {
        const double st = step();
        if (st == tableStep && !table.empty()) return;
        tableStep = st;
        const double cut = st > 1 ? 1 / st : 1;    // stay below the lower of the two Nyquist frequencies
        table.resize((kPhases + 1) * kTaps);
        for (int p = 0; p <= kPhases; p++) {
            double sum = 0;
            for (int i = 0; i < kTaps; i++) {
                double x = i - (kTaps / 2 - 1) - double(p) / kPhases;
                double w = std::cos(M_PI * x / kTaps);
                double s = std::abs(x) < 1e-9 ? cut : std::sin(M_PI * x * cut) / (M_PI * x);
                table[size_t(p * kTaps + i)] = float(s * w * w);
                sum += s * w * w;
            }
            for (int i = 0; i < kTaps; i++) table[size_t(p * kTaps + i)] /= float(sum);
        }
    }

    void finishBlock(size_t i, Clock::time_point when) {
        finished.push_back({queue[i].tag, when});
        trash.push_back(std::move(queue[i]));
    }
    // The block at cur has been consumed completely; moves on, honouring loops.
    void advance(Clock::time_point when) {
        const Block& b = queue[cur];
        offset = 0;
        if (looping) {
            if (!b.loop.end) { cur++; return; }
            if (!leaveLoop && loopsLeft > 1) {
                if (loopsLeft != 0xFFFFFFFFu) loopsLeft--;
                cur = loopStart;
                return;
            }
            looping = leaveLoop = false;
        }
        for (size_t i = 0; i <= cur; i++) finishBlock(i, when);
        queue.erase(queue.begin(), queue.begin() + long(cur) + 1);
        cur = 0;
    }
    // Takes one source frame. False when nothing is queued.
    bool next(float& l, float& r, Clock::time_point now) {
        while (cur < queue.size() && offset >= queue[cur].frames) advance(now);
        if (cur >= queue.size()) return false;
        const Block& b = queue[cur];
        if (!offset && b.loop.begin && !looping) {
            looping = true;
            leaveLoop = false;
            loopStart = cur;
            loopsLeft = std::max<u32>(1, b.loop.count);
        }
        const u8* p = b.data.data() + offset * fmt.frameBytes();
        if (fmt.bits == 8) {
            l = (p[0] - 128) / 128.0f;
            r = fmt.channels == 2 ? (p[1] - 128) / 128.0f : l;
        } else {
            s16 v[2];
            std::memcpy(v, p, fmt.channels * 2u);
            l = v[0] / 32768.0f;
            r = fmt.channels == 2 ? v[1] / 32768.0f : l;
        }
        offset++;
        consumed++;
        return true;
    }
    void push(float l, float r) {
        histAt = (histAt + 1) % kTaps;
        hist[0][size_t(histAt)] = hist[0][size_t(histAt + kTaps)] = l;
        hist[1][size_t(histAt)] = hist[1][size_t(histAt + kTaps)] = r;
    }
    bool hasData() const { return cur < queue.size(); }
    bool active() const { return (!paused && hasData()) || tail > 0; }

    void render(float* outL, float* outR, u32 n, Clock::time_point t0) {
        if (!active()) return;
        const double st = step(), fps = st * kMixRate;
        const double shift = pitch / speed;
        const bool shifting = std::abs(shift - 1) > 0.0005;
        const float wantL = volL * g_waveL, wantR = volR * g_waveR;
        const float dl = (wantL - gainL) / float(n), dr = (wantR - gainR) / float(n);   // ramp: no clicks
        const u64 first = consumed;
        const size_t doneBefore = finished.size();
        bool running = !paused && hasData();
        Clock::time_point start = t0;
        if (running) tail = kTaps;
        for (u32 i = 0; i < n; i++) {
            frac += st;
            while (frac >= 1) {
                frac -= 1;
                float l = 0, r = 0;
                if (running && !next(l, r, t0 + secs(double(i) / kMixRate))) running = false;
                if (!running && tail > 0) tail--;
                push(l, r);
            }
            if (outL && !table.empty()) {
                const double ph = frac * kPhases;
                const int p = int(ph);
                const float f = float(ph - p);
                const float* a = &table[size_t(p * kTaps)];
                const float* b = a + kTaps;
                const float* hl = &hist[0][size_t(histAt + 1)];
                const float* hr = &hist[1][size_t(histAt + 1)];
                float l = 0, r = 0;
                for (int k = 0; k < kTaps; k++) {
                    const float c = a[k] + (b[k] - a[k]) * f;
                    l += hl[k] * c;
                    r += hr[k] * c;
                }
                if (shifting) shifter.process(l, r, shift);
                gainL += dl;
                gainR += dr;
                outL[i] += l * gainL;
                outR[i] += r * gainR;
            }
        }
        // The last block may have ended exactly with this quantum.
        const auto end = t0 + secs(double(n) / kMixRate);
        while (cur < queue.size() && offset >= queue[cur].frames) advance(end);
        if (consumed > first) {
            segments.push_back({start, first, consumed - first, fps});
            while (segments.size() > 64) segments.pop_front();
        }
        gainL = wantL;
        gainR = wantR;
        if (onDone) for (size_t i = doneBefore; i < finished.size(); i++) at(finished[i].when, onDone);
    }

    u64 heard(Clock::time_point now) const {
        u64 pos = reported;
        for (auto s = segments.rbegin(); s != segments.rend(); ++s) {
            if (now < s->t0) { pos = std::min(pos, s->pos); continue; }
            pos = s->pos + std::min<u64>(s->frames, u64(Seconds(now - s->t0).count() * s->fps));
            break;
        }
        if (segments.empty()) pos = consumed;
        return reported = std::max(reported, pos);
    }
};

namespace {
std::vector<std::shared_ptr<Stream>> g_streams;
std::function<bool(float*, float*, u32)> g_synth;
enum class Mode { Stopped, Device, Clock } g_mode = Mode::Stopped;
Clock::time_point g_lastActive, g_lastRender;
int g_opening = 0;                                 // attempts to open the output that are not over yet
Clock::time_point g_openSince;
Job g_idleJob = 0;

// ---- MACWIN3_SOUNDFILE ----------------------------------------------------------------------------
class SoundFile {
public:
    SoundFile() {
        const char* p = getenv("MACWIN3_SOUNDFILE");
        if (p && *p) f_ = fopen(p, "wb");
        if (f_) header();
    }
    bool on() const { return f_; }
    void write(const float* l, const float* r, u32 n) {
        std::vector<s16> v(size_t(n) * 2);
        for (u32 i = 0; i < n; i++) {
            v[i * 2] = s16(std::lround(std::clamp(l[i], -1.0f, 1.0f) * 32767));
            v[i * 2 + 1] = s16(std::lround(std::clamp(r[i], -1.0f, 1.0f) * 32767));
        }
        fwrite(v.data(), 4, n, f_);
        bytes_ += n * 4;
        fseek(f_, 0, SEEK_SET);
        header();
        fseek(f_, 0, SEEK_END);
        fflush(f_);
    }
private:
    void header() {
        const u32 h[11] = {0x46464952, 36 + bytes_, 0x45564157, 0x20746D66, 16, 2u << 16 | 1, kMixRate, kMixRate * 4, 16u << 16 | 4, 0x61746164, bytes_};
        fwrite(h, 4, 11, f_);
    }
    FILE* f_ = nullptr;
    u32 bytes_ = 0;
};
SoundFile& soundFile() { static SoundFile f; return f; }

bool anyActiveLocked() { return std::any_of(g_streams.begin(), g_streams.end(), [](auto& s) { return s->active(); }); }

// Stands in for the sound card: renders ten milliseconds of audio every ten milliseconds.
void nullTick(Clock::time_point when) {
    const u32 n = u32(kMixRate * kNullQuantum.count() / 1000);
    const bool file = soundFile().on();
    std::vector<float> l(n), r(n);
    if (file) render(l.data(), r.data(), n, when); else render(nullptr, nullptr, n, when);
    if (file) soundFile().write(l.data(), r.data(), n);
    MixerLock lk;
    if (g_mode != Mode::Clock) return;
    if (Clock::now() - g_lastActive > milliseconds(200)) { g_mode = Mode::Stopped; return; }
    auto next = when + kNullQuantum;
    if (Clock::now() - next > milliseconds(500)) next = Clock::now();      // the machine slept
    at(next, [next] { nullTick(next); });
}

void idleCheck() {
    bool stop = false, dead = false;
    {
        MixerLock lk;
        g_idleJob = 0;
        if (g_mode != Mode::Device) return;
        const auto now = Clock::now();
        if (anyActiveLocked()) {
            // The device disappeared or refuses to run: continue on the clock, so that programs do not hang.
            dead = g_opening ? now - g_openSince > kOpenLimit : now - g_lastRender > std::chrono::seconds(2);
        } else {
            stop = now - g_lastActive > kDeviceIdle;
        }
        if (stop) g_mode = Mode::Stopped;
        else if (dead) g_mode = Mode::Clock;
        else g_idleJob = at(now + milliseconds(1000), idleCheck);
    }
    if (dead) {
        LOG("mmsys", "no sound output; continuing silently");
        auto t = Clock::now();
        at(t, [t] { nullTick(t); });
    }
    if (stop || dead) deviceStop();
}
}  // namespace

MixerLock::MixerLock() { os_unfair_lock_lock(&g_lock); }
MixerLock::~MixerLock() { os_unfair_lock_unlock(&g_lock); }

void setWaveVolume(float l, float r) { MixerLock lk; g_waveL = l; g_waveR = r; }
void setSynthSource(std::function<bool(float*, float*, u32)> source) {
    MixerLock lk;
    g_synth = std::move(source);
}

void render(float* left, float* right, u32 frames, Clock::time_point heardAt) {
    MixerLock lk;
    if (left) { std::fill_n(left, frames, 0.0f); std::fill_n(right, frames, 0.0f); }
    bool active = false;
    for (auto& s : g_streams) if (s->active()) { active = true; s->render(left, right, frames, heardAt); }
    if (g_synth && g_synth(left, right, frames)) active = true;
    g_lastRender = Clock::now();
    if (active) g_lastActive = g_lastRender;
    if (left) for (u32 i = 0; i < frames; i++) {
        left[i] = std::clamp(left[i], -1.0f, 1.0f);
        right[i] = std::clamp(right[i], -1.0f, 1.0f);
    }
}

void deviceOpened() {
    MixerLock lk;
    g_opening--;
    g_lastRender = Clock::now();
}

void wakeMixer() {
    {
        MixerLock lk;
        g_lastActive = Clock::now();
        if (g_mode != Mode::Stopped) return;
        g_mode = silent() ? Mode::Clock : Mode::Device;
        g_lastRender = g_openSince = g_lastActive;
        if (g_mode == Mode::Clock) {
            auto t = g_lastActive;
            at(t, [t] { nullTick(t); });
            return;
        }
        g_opening++;
        if (!g_idleJob) g_idleJob = at(g_lastActive + milliseconds(1000), idleCheck);
    }
    if (deviceStart()) return;
    MixerLock lk;
    g_opening--;
    if (g_mode != Mode::Device) return;
    g_mode = Mode::Clock;
    auto t = Clock::now();
    at(t, [t] { nullTick(t); });
}

// ---- PcmOut --------------------------------------------------------------------------------------
PcmOut::PcmOut(const PcmFormat& f, std::function<void()> onDone) : s_(std::make_shared<Stream>()) {
    s_->fmt = f;
    s_->onDone = std::move(onDone);
    s_->buildTable();
    MixerLock lk;
    s_->gainL = g_waveL;
    s_->gainR = g_waveR;
    g_streams.push_back(s_);
}
PcmOut::~PcmOut() {
    MixerLock lk;
    s_->onDone = nullptr;
    std::erase(g_streams, s_);
}
void PcmOut::write(u32 tag, std::vector<u8> data, Loop loop) {
    std::vector<Stream::Block> trash;
    {
        MixerLock lk;
        const u64 frames = data.size() / s_->fmt.frameBytes();
        s_->queue.push_back({tag, std::move(data), loop, frames});
        trash.swap(s_->trash);
        // An empty block is finished as soon as its turn comes, which may be now.
        while (s_->cur < s_->queue.size() && !s_->queue[s_->cur].frames && !s_->looping && !s_->queue[s_->cur].loop.begin) {
            auto now = Clock::now();
            if (!s_->segments.empty()) {
                const auto& g = s_->segments.back();
                now = std::max(now, g.t0 + secs(double(g.frames) / g.fps));
            }
            s_->advance(now);
            if (s_->onDone) at(now, s_->onDone);
        }
    }
    wakeMixer();
}
std::vector<u32> PcmOut::takeDone() {
    std::vector<Stream::Block> trash;
    std::vector<u32> out;
    MixerLock lk;
    trash.swap(s_->trash);
    const auto now = Clock::now();
    while (!s_->finished.empty() && s_->finished.front().when <= now) {
        out.push_back(s_->finished.front().tag);
        s_->finished.pop_front();
    }
    return out;
}
std::vector<u32> PcmOut::reset() {
    std::deque<Stream::Block> queue;
    std::vector<Stream::Block> trash;
    std::vector<u32> out;
    MixerLock lk;
    for (auto& f : s_->finished) out.push_back(f.tag);
    for (auto& b : s_->queue) out.push_back(b.tag);
    s_->finished.clear();
    queue.swap(s_->queue);
    trash.swap(s_->trash);
    s_->segments.clear();
    s_->cur = s_->loopStart = 0;
    s_->offset = s_->consumed = s_->reported = 0;
    s_->looping = s_->leaveLoop = s_->paused = false;
    s_->tail = 0;
    s_->hist = {};
    return out;
}
void PcmOut::pause() { MixerLock lk; s_->paused = true; }
void PcmOut::resume() { { MixerLock lk; s_->paused = false; } wakeMixer(); }
bool PcmOut::paused() const { MixerLock lk; return s_->paused; }
void PcmOut::breakLoop() { MixerLock lk; if (s_->looping) s_->leaveLoop = true; }
u64 PcmOut::position() const { MixerLock lk; return s_->heard(Clock::now()); }
bool PcmOut::idle() const { MixerLock lk; return s_->queue.empty() && s_->finished.empty(); }
void PcmOut::setVolume(float l, float r) { MixerLock lk; s_->volL = l; s_->volR = r; }
void PcmOut::setSpeed(double f) { MixerLock lk; s_->speed = std::clamp(f, 0.05, 16.0); s_->buildTable(); }
void PcmOut::setPitch(double f) { MixerLock lk; s_->pitch = std::clamp(f, 0.05, 16.0); }
}  // namespace mm
