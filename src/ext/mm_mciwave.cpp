// MCI device "waveaudio": plays, records and edits RIFF WAVE files, which are kept in memory.
#include <algorithm>

#include "ext/mm_mci.h"

namespace mm::mci {
namespace {
class Wave final : public Player {                 // positions are sample frames
public:
    explicit Wave(u16 id) : Player(id), owner_(sched::cur()) {}
    ~Wave() override { if (in_) in_->stop(); }

    u32 open(const std::string& element) {
        if (element.empty()) return 0;             // "new"
        std::vector<u8> image;
        auto path = vfs::searchPath(element);
        if (!path) return MCIERR_FILE_NOT_FOUND;
        if (!vfs::readAll(*path, image)) return MCIERR_FILE_READ;
        auto w = parseWave(image.data(), image.size());
        if (!w || !w->fmt.frameBytes()) return MCIERR_INVALID_FILE;
        path_ = *path;
        fmt_ = w->fmt;
        tag_ = w->tag;
        const size_t n = w->dataLen - w->dataLen % fmt_.frameBytes();
        data_.assign(image.begin() + long(w->dataOff), image.begin() + long(w->dataOff + n));
        return 0;
    }

    bool running() const override { return out_ || in_; }

    void poll() override {
        if (out_) {
            out_->takeDone();
            if (!out_->idle()) return;
            pos_ = end_;
            out_.reset();
            busy_.reset();
            mci::finished(id_, true);
        } else if (in_) {
            collect();
            if (recordLimit_ && Pos(recorded_.size() / fmt_.frameBytes()) >= *recordLimit_) {
                endRecording();
                mci::finished(id_, true);
            }
        }
    }

protected:
    u32 play(std::optional<Pos> from, std::optional<Pos> to, u32, FarPtr) override {
        if (tag_ != WAVE_FORMAT_PCM || !fmt_.supported()) return MCIERR_WAVE_OUTPUTSUNSUITABLE;
        const Pos end = to.value_or(length());
        if (out_ && !from && end == end_) {        // already doing that; a pause ends
            out_->resume();
            return 0;
        }
        halt();
        cued_ = false;
        start_ = from.value_or(pos_);
        end_ = std::max(end, start_);
        pos_ = start_;
        if (start_ == end_) return 0;
        const size_t fb = fmt_.frameBytes();
        out_ = std::make_shared<PcmOut>(fmt_, [owner = owner_, id = id_] { requestPoll(owner, id); });
        out_->setVolume(left_ ? 1.0f : 0.0f, right_ ? 1.0f : 0.0f);
        busy_ = std::make_unique<Busy>();
        out_->write(1, std::vector<u8>(data_.begin() + long(size_t(start_) * fb), data_.begin() + long(size_t(end_) * fb)));
        return 0;
    }
    u32 stop() override { halt(); cued_ = false; return 0; }
    u32 pause() override {
        if (out_) out_->pause();
        else if (!in_) return MCIERR_NONAPPLICABLE_FUNCTION;
        else if (!recordPaused_) { in_->stop(); collect(); recordPaused_ = true; }
        return 0;
    }
    u32 resume() override {
        if (out_) out_->resume();
        else if (!in_) return MCIERR_NONAPPLICABLE_FUNCTION;
        else if (recordPaused_) {
            if (!in_->start()) return MCIERR_WAVE_INPUTSUNSUITABLE;
            recordPaused_ = false;
        }
        return 0;
    }
    u32 seek(Pos to) override { halt(); cued_ = false; pos_ = to; return 0; }

    u16 mode() const override {
        if (out_) return out_->paused() ? MCI_MODE_PAUSE : MCI_MODE_PLAY;
        if (in_) return recordPaused_ ? MCI_MODE_PAUSE : MCI_MODE_RECORD;
        return cued_ ? MCI_MODE_PAUSE : MCI_MODE_STOP;
    }
    Pos length() const override {
        const Pos stored = Pos(data_.size() / fmt_.frameBytes());
        if (!in_) return stored;
        const Pos n = Pos(recorded_.size() / fmt_.frameBytes());
        return insert_ ? stored + n : std::max(stored, start_ + n);
    }
    Pos position() const override {
        if (out_) return std::min(end_, start_ + Pos(out_->position()));
        if (in_) return start_ + Pos(recorded_.size() / fmt_.frameBytes());
        return pos_;
    }

    bool acceptsFormat(u32 f) const override { return f == MCI_FORMAT_MILLISECONDS || f == MCI_FORMAT_BYTES || f == MCI_FORMAT_SAMPLES; }
    Value toTime(Pos p) const override {
        switch (format_) {
        case MCI_FORMAT_BYTES: return {u32(p * fmt_.frameBytes())};
        case MCI_FORMAT_SAMPLES: return {u32(p)};
        }
        return {u32(p * 1000 / std::max<u32>(fmt_.rate, 1))};
    }
    std::optional<Pos> fromTime(u32 v) const override {
        switch (format_) {
        case MCI_FORMAT_BYTES: return Pos(v / fmt_.frameBytes());
        case MCI_FORMAT_SAMPLES: return Pos(v);
        }
        return (Pos(v) * fmt_.rate + 999) / 1000;  // so that toTime gives the same number back
    }

    u32 status(u32 item, u32, Value& v) override {
        switch (item) {
        case MCI_WAVE_STATUS_FORMATTAG: v = tag_ == WAVE_FORMAT_PCM ? named(tag_, WAVE_FORMAT_PCM_S) : Value{tag_}; return 0;
        case MCI_WAVE_STATUS_CHANNELS: v = {fmt_.channels}; return 0;
        case MCI_WAVE_STATUS_SAMPLESPERSEC: v = {fmt_.rate}; return 0;
        case MCI_WAVE_STATUS_AVGBYTESPERSEC: v = {fmt_.bytesPerSec()}; return 0;
        case MCI_WAVE_STATUS_BLOCKALIGN: v = {fmt_.frameBytes()}; return 0;
        case MCI_WAVE_STATUS_BITSPERSAMPLE: v = {fmt_.bits}; return 0;
        case MCI_WAVE_STATUS_LEVEL: v = {level()}; return 0;
        case MCI_WAVE_INPUT:
            v = input_ < 0 ? named(u16(WAVE_MAPPER), WAVE_MAPPER_S) : Value{u32(input_)};
            return 0;
        case MCI_WAVE_OUTPUT:
            v = output_ < 0 ? named(u16(WAVE_MAPPER), WAVE_MAPPER_S) : Value{u32(output_)};
            return 0;
        }
        return MCIERR_UNSUPPORTED_FUNCTION;
    }
    std::optional<u32> capability(u32 item) override {
        switch (item) {
        case MCI_GETDEVCAPS_CAN_RECORD: return waveInDevices() > 0;
        case MCI_GETDEVCAPS_HAS_AUDIO: case MCI_GETDEVCAPS_USES_FILES: case MCI_GETDEVCAPS_COMPOUND_DEVICE:
        case MCI_GETDEVCAPS_CAN_PLAY: case MCI_GETDEVCAPS_CAN_SAVE: return 1;
        case MCI_GETDEVCAPS_HAS_VIDEO: case MCI_GETDEVCAPS_CAN_EJECT: return 0;
        case MCI_GETDEVCAPS_DEVICE_TYPE: return MCI_DEVTYPE_WAVEFORM_AUDIO;
        case MCI_WAVE_GETDEVCAPS_INPUTS: return waveInDevices();
        case MCI_WAVE_GETDEVCAPS_OUTPUTS: return waveOutDevices();
        }
        return {};
    }
    u32 set(u32 flags, FarPtr p, bool& known) override {
        constexpr u32 kFormat = MCI_WAVE_SET_FORMATTAG | MCI_WAVE_SET_CHANNELS | MCI_WAVE_SET_SAMPLESPERSEC | MCI_WAVE_SET_AVGBYTESPERSEC |
                                MCI_WAVE_SET_BLOCKALIGN | MCI_WAVE_SET_BITSPERSAMPLE;
        constexpr u32 kDevices = MCI_WAVE_INPUT | MCI_WAVE_OUTPUT;
        if (flags & (kFormat | kDevices) && !mem::valid(p, 44)) return MCIERR_NULL_PARAMETER_BLOCK;
        if (flags & kFormat) {
            PcmFormat f = fmt_;
            u16 tag = tag_;
            if (flags & MCI_WAVE_SET_FORMATTAG) tag = mem::rd16(p + 20);
            if (flags & MCI_WAVE_SET_CHANNELS) f.channels = mem::rd16(p + 24);
            if (flags & MCI_WAVE_SET_SAMPLESPERSEC) f.rate = mem::rd32(p + 28);
            if (flags & MCI_WAVE_SET_BITSPERSAMPLE) f.bits = mem::rd16(p + 40);
            // The byte rate and the alignment follow from the others for PCM.
            if (tag != WAVE_FORMAT_PCM || !f.supported()) return MCIERR_OUTOFRANGE;
            if (!(f == fmt_ && tag == tag_)) {
                if (!data_.empty() || running()) return MCIERR_NONAPPLICABLE_FUNCTION;
                fmt_ = f;
                tag_ = tag;
            }
            known = true;
        }
        if (flags & MCI_WAVE_INPUT) {
            if (mem::rd16(p + 12) >= waveInDevices()) return MCIERR_OUTOFRANGE;
            input_ = mem::rd16(p + 12);
            known = true;
        }
        if (flags & MCI_WAVE_OUTPUT) {
            if (mem::rd16(p + 16) >= waveOutDevices()) return MCIERR_OUTOFRANGE;
            output_ = mem::rd16(p + 16);
            known = true;
        }
        if (flags & MCI_WAVE_SET_ANYINPUT) { input_ = -1; known = true; }
        if (flags & MCI_WAVE_SET_ANYOUTPUT) { output_ = -1; known = true; }
        return 0;
    }
    u32 setAudio(u32 channel, bool on) override {
        if (channel != MCI_SET_AUDIO_RIGHT) left_ = on;
        if (channel != MCI_SET_AUDIO_LEFT) right_ = on;
        if (out_) out_->setVolume(left_ ? 1.0f : 0.0f, right_ ? 1.0f : 0.0f);
        return 0;
    }
    std::string info(u32 what) override { return what == MCI_INFO_FILE ? path_ : "Sound"; }

    u32 other(u16 msg, u32 flags, FarPtr p) override {
        switch (msg) {
        case MCI_RECORD: return record(flags, p);
        case MCI_SAVE: return save(flags, p);
        case MCI_DELETE: return erase(flags, p);
        case MCI_CUE:
            if ((flags & MCI_WAVE_INPUT) && !waveInDevices()) return MCIERR_WAVE_INPUTSUNSUITABLE;
            if (running()) return MCIERR_NONAPPLICABLE_FUNCTION;
            cued_ = true;                          // playing and recording start at once anyway
            return 0;
        }
        return MCIERR_UNSUPPORTED_FUNCTION;
    }

private:
    void halt() {                                  // whatever is going on
        if (!running()) return;
        if (out_) {
            pos_ = position();
            out_.reset();
            busy_.reset();
        } else {
            endRecording();
        }
        mci::interrupted(id_);
    }

    u32 record(u32 flags, FarPtr p) {
        if ((flags & MCI_RECORD_INSERT) && (flags & MCI_RECORD_OVERWRITE)) return MCIERR_FLAGS_NOT_COMPATIBLE;
        if (tag_ != WAVE_FORMAT_PCM || !fmt_.supported()) return MCIERR_WAVE_INPUTSUNSUITABLE;
        const u16 id = id_;
        sched::awaitHost(askForCapture);
        if (Device* d = device(id); !d || d->drv.get() != this) return MCIERR_INVALID_DEVICE_ID;   // closed meanwhile
        halt();
        cued_ = false;
        std::optional<Pos> from, to;
        if (flags & MCI_FROM && !(from = checked(mem::rd32(p + 4)))) return MCIERR_OUTOFRANGE;
        if (flags & MCI_TO) {                      // may lie behind the end
            to = fromTime(mem::rd32(p + 8));
            if (!to || *to < from.value_or(pos_)) return MCIERR_OUTOFRANGE;
        }
        in_ = openCapture(fmt_, [owner = owner_, id = id_] { requestPoll(owner, id); });
        if (!in_) return MCIERR_WAVE_INPUTSUNSUITABLE;
        start_ = from.value_or(pos_);
        insert_ = !(flags & MCI_RECORD_OVERWRITE);
        recorded_.clear();
        recordPaused_ = false;
        recordLimit_ = to ? std::optional<Pos>(*to - start_) : std::nullopt;
        if (!in_->start()) { in_.reset(); return MCIERR_WAVE_INPUTSUNSUITABLE; }
        busy_ = std::make_unique<Busy>();
        return 0;
    }
    void collect() {
        std::vector<u8> more = in_->take();
        recorded_.insert(recorded_.end(), more.begin(), more.end());
    }
    void endRecording() {
        if (!recordPaused_) in_->stop();
        collect();
        in_.reset();
        busy_.reset();
        const size_t fb = fmt_.frameBytes();
        recorded_.resize(recorded_.size() / fb * fb);
        if (recordLimit_) recorded_.resize(std::min(recorded_.size(), size_t(*recordLimit_) * fb));
        const size_t at = std::min(size_t(start_) * fb, data_.size());
        if (!insert_) data_.erase(data_.begin() + long(at), data_.begin() + long(std::min(data_.size(), at + recorded_.size())));
        data_.insert(data_.begin() + long(at), recorded_.begin(), recorded_.end());
        pos_ = Pos((at + recorded_.size()) / fb);
        recorded_.clear();
    }

    u32 erase(u32 flags, FarPtr p) {
        halt();
        std::optional<Pos> from = pos_, to = length();
        if (flags & MCI_FROM && !(from = checked(mem::rd32(p + 4)))) return MCIERR_OUTOFRANGE;
        if (flags & MCI_TO && !(to = checked(mem::rd32(p + 8)))) return MCIERR_OUTOFRANGE;
        if (*to < *from) return MCIERR_OUTOFRANGE;
        const Pos fb = fmt_.frameBytes();
        data_.erase(data_.begin() + long(*from * fb), data_.begin() + long(*to * fb));
        pos_ = *from;
        return 0;
    }

    u32 save(u32 flags, FarPtr p) {
        std::string name = path_;
        if (flags & MCI_SAVE_FILE) {
            const FarPtr s = mem::rdFar(p + 4);
            if (!s || !mem::valid(s)) return MCIERR_FILENAME_REQUIRED;
            name = vfs::fullPath(mem::str(s));
        }
        if (name.empty()) return MCIERR_UNNAMED_RESOURCE;
        halt();
        Packer h;
        const u32 n = u32(data_.size()), pad = n & 1;
        h.d(FOURCC_RIFF).d(36 + n + pad).d(0x45564157).d(0x20746D66).d(16);
        h.w(tag_).w(fmt_.channels).d(fmt_.rate).d(fmt_.bytesPerSec()).w(u16(fmt_.frameBytes())).w(fmt_.bits).d(0x61746164).d(n);
        const int fh = vfs::create(name, 0);
        if (fh < 0) return MCIERR_FILE_NOT_SAVED;
        const u8 zero = 0;
        bool ok = vfs::write(fh, h.b.data(), u32(h.b.size())) == int(h.b.size());
        ok = ok && (!n || vfs::write(fh, data_.data(), n) == int(n));
        ok = ok && (!pad || vfs::write(fh, &zero, 1) == 1);
        ok = vfs::close(fh) && ok;
        if (!ok) return MCIERR_FILE_NOT_SAVED;
        path_ = name;
        return 0;
    }

    // Loudness of the last 20 ms: 0-127 for 8-bit, 0-32767 for 16-bit data; two channels in the two words.
    u32 level() const {
        const std::vector<u8>& v = in_ ? recorded_ : data_;
        const size_t fb = fmt_.frameBytes(), n = fmt_.rate / 50;
        size_t last = in_ ? v.size() / fb : size_t(position());
        last = std::min(last, v.size() / fb);
        int peak[2] = {0, 0};
        for (size_t i = last > n ? last - n : 0; i < last; i++)
            for (u16 c = 0; c < fmt_.channels && c < 2; c++) {
                const u8* s = v.data() + i * fb + c * size_t(fmt_.bits / 8);
                const int x = fmt_.bits == 8 ? int(*s) - 128 : s16(s[0] | s[1] << 8);
                peak[c] = std::max(peak[c], std::min(std::abs(x), fmt_.bits == 8 ? 127 : 32767));
            }
        return make32(u16(peak[0]), u16(peak[1]));
    }

    Task* const owner_;
    PcmFormat fmt_;
    u16 tag_ = WAVE_FORMAT_PCM;
    std::vector<u8> data_;
    std::string path_;                             // DOS path; empty as long as there is no file
    Pos pos_ = 0, start_ = 0, end_ = 0;            // while running, from start_ to end_
    std::shared_ptr<PcmOut> out_;
    std::shared_ptr<PcmIn> in_;
    std::vector<u8> recorded_;
    std::optional<Pos> recordLimit_;               // frames
    bool insert_ = true, recordPaused_ = false, cued_ = false;
    bool left_ = true, right_ = true;
    int input_ = -1, output_ = -1;                 // -1 = any
    std::unique_ptr<Busy> busy_;
};
}  // namespace

std::shared_ptr<Driver> newWaveDevice(u16 id, const std::string* element, u32& error) {
    auto w = std::make_shared<Wave>(id);
    error = element ? w->open(*element) : 0;
    return error ? nullptr : w;
}
}  // namespace mm::mci
