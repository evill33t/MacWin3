// MCI device "cdaudio": plays the tracks of a mounted audio CD.
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "ext/mm_mci.h"

namespace mm::mci {
namespace {
constexpr u32 kSecond = 75;                        // CD frames
constexpr u32 kLeadIn = 2 * kSecond;               // position of the first track on a disc
constexpr PcmFormat kFormat{2, 16, 44100};

// The volume belongs to the drive, not to the program that has opened it. Used in guest context only.
float g_volume[2] = {1, 1};
std::vector<std::weak_ptr<class Reader>> g_playing;

// Reads from the disc and feeds the mixer on a thread of its own: drives may take seconds to answer.
class Reader : public std::enable_shared_from_this<Reader> {
public:
    Reader(CdDisc disc, u32 from, u32 to, std::function<void()> done) : disc_(std::move(disc)), from_(from), to_(to), done_(std::move(done)) {}
    void start(float left, float right) {
        std::weak_ptr<Reader> w = weak_from_this();
        out_ = std::make_shared<PcmOut>(kFormat, [w] { if (auto r = w.lock()) r->blockDone(); });
        setAudio(left, right);
        g_playing.push_back(w);
        std::thread([self = shared_from_this()] { self->run(); }).detach();
    }
    void close() {
        std::lock_guard<std::mutex> lk(mu_);
        closed_ = true;
        cv_.notify_all();
        out_->reset();
    }
    void pause() { out_->pause(); }
    void resume() { out_->resume(); }
    bool paused() const { return out_->paused(); }
    void setAudio(float left, float right) {
        left_ = left;
        right_ = right;
        applyVolume();
    }
    void applyVolume() { out_->setVolume(left_ * g_volume[0], right_ * g_volume[1]); }
    u32 position() const { return std::min(to_, from_ + u32(out_->position() / (kFormat.rate / kSecond))); }
    bool ended() { std::lock_guard<std::mutex> lk(mu_); return allRead_ && !queued_; }

private:
    void blockDone() {
        bool last;
        {
            std::lock_guard<std::mutex> lk(mu_);
            queued_ -= int(out_->takeDone().size());
            last = allRead_ && queued_ <= 0 && !closed_;
            cv_.notify_all();
        }
        if (last) done_();
    }
    void run() {
        for (u32 at = from_; at < to_;) {
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [&] { return closed_ || queued_ < 4; });
                if (closed_) return;
            }
            const u32 n = std::min(kSecond, to_ - at);
            std::vector<u8> pcm;
            for (const CdTrack& t : disc_.tracks)
                if (at >= t.start && at < t.start + t.frames) { pcm = readCdAudio(t, at - t.start, n); break; }
            // Gaps, data tracks and unreadable places are silent.
            if (pcm.empty()) pcm.resize(size_t(n) * kFormat.rate / kSecond * 4);
            const u32 got = std::max<u32>(u32(pcm.size() / 4 / (kFormat.rate / kSecond)), 1);
            at += got;
            std::lock_guard<std::mutex> lk(mu_);
            if (closed_) return;
            queued_++;
            allRead_ = at >= to_;
            out_->write(1, std::move(pcm));
        }
    }

    const CdDisc disc_;
    const u32 from_, to_;
    const std::function<void()> done_;
    std::shared_ptr<PcmOut> out_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    float left_ = 1, right_ = 1;
    int queued_ = 0;
    bool allRead_ = false, closed_ = false;
};

class CdPlayer final : public Player {             // positions are CD frames, counted from the first track
public:
    explicit CdPlayer(u16 id) : Player(id), owner_(sched::cur()) { format_ = MCI_FORMAT_MSF; }
    ~CdPlayer() override { if (reader_) reader_->close(); }
    bool running() const override { return reader_ != nullptr; }
    void poll() override {
        if (!reader_ || !reader_->ended()) return;
        pos_ = end_;
        reader_->close();
        reader_.reset();
        busy_.reset();
        finished(id_, true);
    }

protected:
    std::optional<CdDisc> disc() const { return findAudioCd(); }
    u32 ready() const override { return disc() ? 0u : u32(MCIERR_HARDWARE); }

    u32 play(std::optional<Pos> from, std::optional<Pos> to, u32, FarPtr) override {
        auto d = disc();
        if (!d) return MCIERR_HARDWARE;
        const Pos end = to.value_or(length());
        if (reader_ && !from && end == end_) { reader_->resume(); return 0; }
        halt();
        pos_ = from.value_or(pos_);
        end_ = end;
        if (pos_ >= end_) return 0;
        reader_ = std::make_shared<Reader>(*d, u32(pos_), u32(end_), [owner = owner_, id = id_] { requestPoll(owner, id); });
        busy_ = std::make_unique<Busy>();
        reader_->start(left_ ? 1 : 0, right_ ? 1 : 0);
        return 0;
    }
    u32 stop() override { halt(); return 0; }
    u32 pause() override {                         // the drives of the time stopped, but kept the position
        if (reader_) reader_->pause();
        return 0;
    }
    u32 resume() override { if (reader_) reader_->resume(); return 0; }
    u32 seek(Pos to) override { halt(); pos_ = to; return 0; }
    u16 mode() const override {
        if (!disc()) return MCI_MODE_OPEN;
        return !reader_ || reader_->paused() ? MCI_MODE_STOP : MCI_MODE_PLAY;
    }
    Pos length() const override { auto d = disc(); return d ? d->length : 0; }
    Pos position() const override { return reader_ ? reader_->position() : pos_; }
    int tracks() const override { auto d = disc(); return d ? int(d->tracks.size()) : 0; }
    Pos trackStart(int n) const override { auto d = disc(); return d ? d->tracks[size_t(n) - 1].start : 0; }
    Pos trackLength(int n) const override { auto d = disc(); return d ? d->tracks[size_t(n) - 1].frames : 0; }
    int trackAt(Pos p) const override {
        auto d = disc();
        int n = 1;
        if (d) for (size_t i = 0; i < d->tracks.size(); i++) if (p >= d->tracks[i].start) n = int(i) + 1;
        return n;
    }

    bool acceptsFormat(u32 f) const override { return f == MCI_FORMAT_MILLISECONDS || f == MCI_FORMAT_MSF || f == MCI_FORMAT_TMSF; }
    static Value msf(Pos p) { return {packTime(u32(p / kSecond / 60), u32(p / kSecond % 60), u32(p % kSecond)), MCI_COLONIZED3_RETURN}; }
    Value toTime(Pos p) const override {
        if (format_ == MCI_FORMAT_MILLISECONDS) return {u32((p + kLeadIn) * 1000 / kSecond)};
        if (format_ == MCI_FORMAT_MSF) return msf(p + kLeadIn);
        const int t = trackAt(p);
        const Pos r = p - trackStart(t);
        return {packTime(u32(t), u32(r / kSecond / 60), u32(r / kSecond % 60), u32(r % kSecond)), MCI_COLONIZED4_RETURN};
    }
    Value lengthToTime(Pos p) const override {     // lengths have no lead-in; TMSF lengths are given as MSF
        if (format_ == MCI_FORMAT_MILLISECONDS) return {u32(p * 1000 / kSecond)};
        return msf(p);
    }
    std::optional<Pos> fromTime(u32 v) const override {
        if (format_ == MCI_FORMAT_MILLISECONDS) return Pos(v) * kSecond / 1000 - kLeadIn;
        const u32 a = v & 255, b = v >> 8 & 255, c = v >> 16 & 255, f = v >> 24;
        if (format_ == MCI_FORMAT_MSF) {
            if (b > 59 || c >= kSecond) return {};
            return Pos((a * 60 + b) * kSecond + c) - kLeadIn;
        }
        if (a < 1 || a > u32(tracks()) || c > 59 || f >= kSecond) return {};
        const Pos in = Pos((b * 60 + c) * kSecond + f);
        return in <= trackLength(int(a)) ? std::optional<Pos>(trackStart(int(a)) + in) : std::nullopt;
    }

    std::optional<u32> capability(u32 item) override {
        switch (item) {
        case MCI_GETDEVCAPS_HAS_AUDIO: case MCI_GETDEVCAPS_CAN_EJECT: case MCI_GETDEVCAPS_CAN_PLAY: return 1;
        case MCI_GETDEVCAPS_CAN_RECORD: case MCI_GETDEVCAPS_HAS_VIDEO: case MCI_GETDEVCAPS_USES_FILES:
        case MCI_GETDEVCAPS_COMPOUND_DEVICE: case MCI_GETDEVCAPS_CAN_SAVE: return 0;
        case MCI_GETDEVCAPS_DEVICE_TYPE: return MCI_DEVTYPE_CD_AUDIO;
        }
        return {};
    }
    u32 setAudio(u32 channel, bool on) override {
        if (channel != MCI_SET_AUDIO_RIGHT) left_ = on;
        if (channel != MCI_SET_AUDIO_LEFT) right_ = on;
        if (reader_) reader_->setAudio(left_ ? 1 : 0, right_ ? 1 : 0);
        return 0;
    }
    u32 setDoor(bool open) override {
        if (!open) return 0;
        if (auto d = disc()) { halt(); ejectCd(*d); }
        return 0;
    }
    std::string info(u32 what) override { return what == MCI_INFO_FILE ? "" : "CD Audio"; }

private:
    void halt() {
        if (!reader_) return;
        pos_ = reader_->position();
        reader_->close();
        reader_.reset();
        busy_.reset();
        interrupted(id_);
    }

    Task* const owner_;
    std::shared_ptr<Reader> reader_;
    Pos pos_ = 0, end_ = 0;
    bool left_ = true, right_ = true;
    std::unique_ptr<Busy> busy_;
};
}  // namespace

std::shared_ptr<Driver> newCdDevice(u16 id, const std::string* element, u32& error) {
    error = 0;
    // An element would be the letter of the drive; there is only one.
    if (element && !element->empty() && !(element->size() <= 3 && element->size() >= 2 && (*element)[1] == ':')) error = MCIERR_NO_ELEMENT_ALLOWED;
    else if (!findAudioCd()) error = MCIERR_DEVICE_NOT_INSTALLED;
    return error ? nullptr : std::make_shared<CdPlayer>(id);
}
}  // namespace mm::mci

void mm::setCdVolume(float left, float right) {
    using namespace mci;
    g_volume[0] = left;
    g_volume[1] = right;
    std::erase_if(g_playing, [](auto& w) { return w.expired(); });
    for (auto& w : g_playing) if (auto r = w.lock()) r->applyVolume();
}
