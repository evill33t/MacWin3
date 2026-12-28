// MCI device "sequencer": plays Standard MIDI Files (formats 0 and 1, also inside RIFF "RMID").
#include <algorithm>
#include <mutex>

#include "ext/mm_mci.h"

namespace mm::mci {
namespace {
// ==== the file ====================================================================================
struct Event { double us = 0; u32 tick = 0; u32 at = 0, len = 0; };       // when, and which bytes to send
struct Tempo { u32 tick = 0; double us = 0; double perTick = 0; };        // from this tick on
struct Song {
    std::vector<Event> events;
    std::vector<Tempo> tempos;                     // at least one, the first at tick 0
    std::vector<u8> bytes;
    int division = 96;                             // ticks per quarter note; 0 for SMPTE files
    int fps = 0;                                   // SMPTE files: 24, 25, 29 (30 drop), 30
    double length = 0;                             // microseconds
    // Programs of the time wrote every piece twice, for simple and for better synthesizers.
    enum { Plain, Both, BaseOnly } arrangement = Plain;

    double usAt(double tick) const {
        auto t = std::upper_bound(tempos.begin(), tempos.end(), tick, [](double v, const Tempo& x) { return v < x.tick; });
        if (t != tempos.begin()) --t;
        return t->us + (tick - t->tick) * t->perTick;
    }
    double tickAt(double us) const {
        auto t = std::upper_bound(tempos.begin(), tempos.end(), us, [](double v, const Tempo& x) { return v < x.us; });
        if (t != tempos.begin()) --t;
        return t->tick + (us - t->us) / t->perTick;
    }
    double perTickAt(double us) const { return usAt(tickAt(us) + 1) - usAt(tickAt(us)); }
};

class SmfReader {
public:
    explicit SmfReader(const std::vector<u8>& f) : f_(f) {}
    std::shared_ptr<Song> read() {
        size_t at = 0, end = f_.size();
        if (end >= 20 && tag(0) == "RIFF" && tag(8) == "RMID") {
            for (at = 12; at + 8 <= end && tag(at) != "data";) {
                const u32 n = u32(f_[at + 4]) | u32(f_[at + 5]) << 8 | u32(f_[at + 6]) << 16 | u32(f_[at + 7]) << 24;
                if (n > end - at - 8) return nullptr;
                at += 8 + n + (n & 1);
            }
            if (at + 8 > end) return nullptr;
            at += 8;
        }
        if (at + 14 > end || tag(at) != "MThd" || be(at + 4, 4) < 6) return nullptr;
        const u32 format = be(at + 8, 2), tracks = be(at + 10, 2), division = be(at + 12, 2);
        if (format > 2 || !tracks || !division) return nullptr;
        at += 8 + be(at + 4, 4);
        s_ = std::make_shared<Song>();
        if (division & 0x8000) {
            const int fps = 256 - int(division >> 8), sub = int(division & 0xFF);
            if ((fps != 24 && fps != 25 && fps != 29 && fps != 30) || !sub) return nullptr;
            s_->division = 0;
            s_->fps = fps;
            s_->tempos.push_back({0, 0, 1e6 / ((fps == 29 ? 30000.0 / 1001.0 : fps) * sub)});
        } else {
            s_->division = int(division);
        }
        u32 base = 0, last = 0;
        bool any = false;
        for (u32 t = 0; t < tracks && at + 8 <= end;) {
            const u32 n = std::min<u32>(be(at + 4, 4), u32(end - at - 8));
            if (tag(at) == "MTrk") {
                last = std::max(last, track(at + 8, at + 8 + n, base));
                if (format == 2) base = last;      // independent patterns, one after the other
                any = true;
                t++;
            }
            at += 8 + size_t(n);
        }
        if (!any) return nullptr;
        finish(last);
        return s_;
    }
private:
    std::string_view tag(size_t at) const { return at + 4 <= f_.size() ? std::string_view(reinterpret_cast<const char*>(&f_[at]), 4) : ""; }
    u32 be(size_t at, int n) const { u32 v = 0; while (n--) v = v << 8 | f_[at++]; return v; }

    u32 track(size_t at, size_t end, u32 tick) {
        auto number = [&] {
            u32 v = 0;
            for (int i = 0; i < 4 && at < end; i++) {
                const u8 b = f_[at++];
                v = v << 7 | (b & 0x7F);
                if (!(b & 0x80)) break;
            }
            return v;
        };
        auto add = [&](const u8* p, size_t n, bool sysex) {
            Event e;
            e.tick = tick;
            e.at = u32(s_->bytes.size());
            if (sysex) s_->bytes.push_back(0xF0);
            s_->bytes.insert(s_->bytes.end(), p, p + n);
            e.len = u32(s_->bytes.size()) - e.at;
            if (e.len) s_->events.push_back(e);
        };
        u8 running = 0;
        while (at < end) {
            const u32 delta = number();
            if (delta > 0x7FFFFFFF - tick || at >= end) break;
            tick += delta;
            const u8 b = f_[at];
            if (b == 0xFF) {
                if (at + 2 > end) break;
                const u8 type = f_[at + 1];
                at += 2;
                const u32 n = std::min<u32>(number(), u32(end - at));
                if (type == 0x2F) break;
                if (type == 0x51 && n >= 3 && s_->division) tempo_.emplace_back(tick, be(at, 3));
                at += n;
            } else if (b == 0xF0 || b == 0xF7) {
                at++;
                const u32 n = std::min<u32>(number(), u32(end - at));
                add(f_.data() + at, n, b == 0xF0);
                at += n;
                running = 0;
            } else {
                if (b & 0x80) { running = b; at++; }
                if (running < 0x80 || running >= 0xF0) break;                    // damaged
                const size_t n = (running & 0xE0) == 0xC0 ? 1 : 2;
                if (at + n > end) break;
                const u8 m[3] = {running, u8(f_[at] & 0x7F), u8(n == 2 ? f_[at + 1] & 0x7F : 0)};
                at += n;
                add(m, n + 1, false);
                if ((running & 0xF0) == 0x90 && m[2]) {
                    const int ch = running & 15;
                    notes_[ch]++;
                }
            }
        }
        return tick;
    }

    void finish(u32 last) {
        if (s_->division) {
            std::stable_sort(tempo_.begin(), tempo_.end(), [](auto& a, auto& b) { return a.first < b.first; });
            s_->tempos.push_back({0, 0, 500000.0 / s_->division});
            for (auto& [tick, perQuarter] : tempo_) {
                if (!perQuarter) continue;
                const Tempo& t = s_->tempos.back();
                const Tempo n{tick, t.us + double(tick - t.tick) * t.perTick, double(perQuarter) / s_->division};
                if (tick == t.tick) s_->tempos.back() = n; else s_->tempos.push_back(n);
            }
        }
        std::stable_sort(s_->events.begin(), s_->events.end(), [](const Event& a, const Event& b) { return a.tick < b.tick; });
        for (Event& e : s_->events) e.us = s_->usAt(e.tick);
        s_->length = s_->usAt(last);
        int extended = 0, base = 0;
        for (int ch = 0; ch < 10; ch++) extended += notes_[ch];
        for (int ch = 12; ch < 16; ch++) base += notes_[ch];
        if (!notes_[10] && !notes_[11] && notes_[15])
            s_->arrangement = notes_[9] && extended && base ? Song::Both : !extended ? Song::BaseOnly : Song::Plain;
    }

    const std::vector<u8>& f_;
    std::shared_ptr<Song> s_;
    std::vector<std::pair<u32, u32>> tempo_;       // tick, microseconds per quarter note
    int notes_[16] = {};
};

// ==== the player, on the service thread ===========================================================
class Engine : public std::enable_shared_from_this<Engine> {
public:
    Engine(std::shared_ptr<const Song> song, std::function<void()> done) : song_(std::move(song)), done_(std::move(done)) {}

    void setPort(std::shared_ptr<MidiPort> port, bool general) {
        std::lock_guard<std::mutex> lk(mu_);
        silence();
        port_ = std::move(port);
        general_ = general;
        fresh_ = true;
    }
    void start(double from, double to, double speed) {
        std::lock_guard<std::mutex> lk(mu_);
        from_ = from;
        to_ = to;
        speed_ = speed;
        begun_ = Clock::now() + std::chrono::milliseconds(from > 0 ? 30 : 10);
        run_ = true;
        generation_++;
        prepare();
        tickLocked();
    }
    double stop() {                                // returns the position
        std::lock_guard<std::mutex> lk(mu_);
        const double p = positionLocked();
        run_ = false;
        generation_++;
        cancel(job_);
        job_ = 0;
        silence();
        return p;
    }
    void setMute(bool m) { std::lock_guard<std::mutex> lk(mu_); mute_ = m; if (m) silence(); }
    double position() { std::lock_guard<std::mutex> lk(mu_); return positionLocked(); }
    bool ended() { std::lock_guard<std::mutex> lk(mu_); return !run_; }

private:
    double positionLocked() const {
        if (!run_) return from_;
        const double t = std::chrono::duration<double, std::micro>(Clock::now() - begun_).count() * speed_;
        return std::clamp(from_ + t, from_, to_);
    }
    // Channels as the MIDI Mapper would have arranged them.
    void send(const Event& e) {
        if (!port_) return;
        const u8* p = song_->bytes.data() + e.at;
        if (p[0] >= 0xF0 || p[0] < 0x80) { port_->send(p, e.len); return; }
        u8 m[3] = {p[0], p[1], u8(e.len > 2 ? p[2] : 0)};
        int ch = m[0] & 15;
        if (general_ && song_->arrangement == Song::Both && ch >= 12) return;
        if (general_ && song_->arrangement == Song::BaseOnly && ch == 15) { ch = 9; m[0] = u8((m[0] & 0xF0) | 9); }
        const u8 kind = m[0] & 0xF0;
        if (kind == 0x90 && m[2]) {
            if (mute_) return;
            on_[ch][m[1]] = true;
        } else if (kind == 0x80 || kind == 0x90) {
            on_[ch][m[1]] = false;
        }
        used_ |= u16(1 << ch);
        port_->send(m, e.len);
    }
    void silence() {
        if (!port_) return;
        for (int ch = 0; ch < 16; ch++) {
            for (int n = 0; n < 128; n++)
                if (on_[ch][n]) { const u8 m[3] = {u8(0x80 | ch), u8(n), 64}; port_->send(m, 3); on_[ch][n] = false; }
            if (used_ >> ch & 1) {
                const u8 pedal[3] = {u8(0xB0 | ch), 64, 0}, off[3] = {u8(0xB0 | ch), 123, 0};
                port_->send(pedal, 3);
                port_->send(off, 3);
            }
        }
        used_ = 0;
    }
    // Brings the synthesizer into the state it would have had if it had played from the beginning.
    void prepare() {
        if (!port_) { next_ = 0; return; }
        if (fresh_ && general_) {                  // whatever the last song has left behind
            for (int ch = 0; ch < 16; ch++) {
                const u8 st = u8(0xB0 | ch);
                const u8 msgs[][3] = {{st, 121, 0}, {st, 7, 100}, {st, 10, 64}, {u8(0xE0 | ch), 0, 64}};
                for (auto& m : msgs) port_->send(m, 3);
                const u8 program[2] = {u8(0xC0 | ch), 0};
                port_->send(program, 2);
            }
        }
        fresh_ = false;
        const auto& ev = song_->events;
        next_ = size_t(std::lower_bound(ev.begin(), ev.end(), from_ - 0.5, [](const Event& e, double t) { return e.us < t; }) - ev.begin());
        std::map<u32, size_t> last;                // state-setting messages by kind, in the order they came
        std::vector<size_t> order;
        for (size_t i = 0; i < next_; i++) {
            const u8* p = song_->bytes.data() + ev[i].at;
            const u8 kind = p[0] & 0xF0;
            if (p[0] >= 0xF0) order.push_back(i);
            else if (kind == 0xB0 && p[1] < 120) {
                // Registered parameters are sequences that must stay together.
                if (p[1] == 6 || p[1] == 38 || (p[1] >= 96 && p[1] <= 101)) order.push_back(i);
                else last[u32(p[0]) << 8 | p[1]] = i;
            } else if (kind == 0xC0 || kind == 0xD0 || kind == 0xE0) last[u32(p[0]) << 8] = i;
        }
        for (auto& [k, i] : last) order.push_back(i);
        std::sort(order.begin(), order.end());
        for (size_t i : order) send(ev[i]);
    }
    void tickLocked() {
        const auto& ev = song_->events;
        const auto now = Clock::now();
        const double t = std::chrono::duration<double, std::micro>(now - begun_).count() * speed_ + from_;
        while (next_ < ev.size() && ev[next_].us <= t && ev[next_].us <= to_) send(ev[next_++]);
        double when = next_ < ev.size() && ev[next_].us <= to_ ? ev[next_].us : to_;
        if (when == to_ && t >= to_) {
            run_ = false;
            from_ = to_;
            silence();
            done_();
            return;
        }
        auto due = begun_ + std::chrono::microseconds(s64((when - from_) / speed_));
        job_ = at(std::max(due, now + std::chrono::microseconds(200)), [w = weak_from_this(), g = generation_] {
            if (auto e = w.lock()) {
                std::lock_guard<std::mutex> lk(e->mu_);
                if (e->run_ && e->generation_ == g) e->tickLocked();
            }
        });
    }

    std::mutex mu_;
    const std::shared_ptr<const Song> song_;
    const std::function<void()> done_;
    std::shared_ptr<MidiPort> port_;
    bool general_ = true, fresh_ = true, mute_ = false, run_ = false;
    double from_ = 0, to_ = 0, speed_ = 1;         // from_ is the position while stopped
    Clock::time_point begun_;
    size_t next_ = 0;
    Job job_ = 0;
    u32 generation_ = 0;
    bool on_[16][128] = {};
    u16 used_ = 0;
};

// ==== the device ==================================================================================
constexpr u32 kPortNone = MCI_SEQ_NONE, kPortMapper = 0xFFFF;

class Sequencer final : public Player {            // positions are microseconds at the tempo of the file
public:
    explicit Sequencer(u16 id) : Player(id), owner_(sched::cur()) {}
    ~Sequencer() override { if (engine_) engine_->stop(); }

    u32 open(const std::string& element) {
        auto path = vfs::searchPath(element);
        if (element.empty() || !path) return MCIERR_FILE_NOT_FOUND;
        std::vector<u8> image;
        if (!vfs::readAll(*path, image)) return MCIERR_FILE_READ;
        auto song = SmfReader(image).read();
        if (!song) return MCIERR_INVALID_FILE;
        path_ = *path;
        song_ = song;
        format_ = song->division ? u32(MCI_SEQ_FORMAT_SONGPTR) : u32(song->fps == 24 ? MCI_FORMAT_SMPTE_24 : song->fps == 25 ? MCI_FORMAT_SMPTE_25 :
                                                             song->fps == 29 ? MCI_FORMAT_SMPTE_30DROP : MCI_FORMAT_SMPTE_30);
        engine_ = std::make_shared<Engine>(song_, [owner = owner_, id = id_] { requestPoll(owner, id); });
        return 0;
    }
    bool running() const override { return playing_; }
    void poll() override {
        if (!playing_ || paused_ || !engine_->ended()) return;
        playing_ = false;
        busy_.reset();
        pos_ = end_;
        finished(id_, true);
    }

protected:
    u32 ready() const override { return song_ ? 0u : u32(MCIERR_FILENAME_REQUIRED); }

    u32 play(std::optional<Pos> from, std::optional<Pos> to, u32, FarPtr) override {
        const Pos end = to.value_or(length());
        if (playing_ && !from && end == end_) return resume();
        if (u32 e = usePort()) return e;
        halt();
        pos_ = from.value_or(pos_);
        end_ = end;
        if (pos_ >= end_) return 0;
        playing_ = true;
        paused_ = false;
        busy_ = std::make_unique<Busy>();
        engine_->start(double(pos_), double(end_), speed_);
        return 0;
    }
    u32 stop() override { halt(); return 0; }
    u32 pause() override {
        if (playing_ && !paused_) {
            pos_ = Pos(engine_->stop());
            paused_ = true;
            interrupted(id_);                      // the original driver ends the notification here, too
        }
        return 0;
    }
    u32 resume() override {
        if (playing_ && paused_) { paused_ = false; engine_->start(double(pos_), double(end_), speed_); }
        return 0;
    }
    u32 seek(Pos to) override { halt(); pos_ = to; return 0; }
    u16 mode() const override { return !song_ ? MCI_MODE_NOT_READY : !playing_ ? MCI_MODE_STOP : paused_ ? MCI_MODE_PAUSE : MCI_MODE_PLAY; }
    Pos length() const override { return song_ ? Pos(song_->length) : 0; }
    Pos position() const override { return playing_ && !paused_ ? Pos(engine_->position()) : pos_; }

    bool acceptsFormat(u32 f) const override {
        if (f == MCI_SEQ_FORMAT_SONGPTR) return !song_ || song_->division;
        return f == MCI_FORMAT_MILLISECONDS || (f >= MCI_FORMAT_SMPTE_24 && f <= MCI_FORMAT_SMPTE_30DROP);
    }
    static double fps(u32 f) {
        switch (f) {
        case MCI_FORMAT_SMPTE_24: return 24;
        case MCI_FORMAT_SMPTE_25: return 25;
        case MCI_FORMAT_SMPTE_30DROP: return 30000.0 / 1001.0;
        }
        return 30;
    }
    Value toTime(Pos p) const override {
        if (format_ == MCI_FORMAT_MILLISECONDS) return {u32(p / 1000)};
        if (format_ == MCI_SEQ_FORMAT_SONGPTR) return {u32(song_->tickAt(double(p)) * 4 / song_->division + 0.001)};     // sixteenth notes
        s64 n = s64(double(p) * fps(format_) / 1e6 + 0.001);
        const u32 rate = u32(fps(format_) + 0.5);
        if (format_ == MCI_FORMAT_SMPTE_30DROP) {  // two frame numbers are left out every minute, but not every tenth
            const s64 tens = n / 17982, rest = n % 17982;
            n += 18 * tens + (rest > 1 ? 2 * ((rest - 2) / 1798) : 0);
        }
        return {packTime(u32(n / rate / 3600), u32(n / rate / 60 % 60), u32(n / rate % 60), u32(n % rate)), MCI_COLONIZED4_RETURN};
    }
    std::optional<Pos> fromTime(u32 v) const override {
        if (format_ == MCI_FORMAT_MILLISECONDS) return Pos(v) * 1000;
        if (format_ == MCI_SEQ_FORMAT_SONGPTR) return Pos(song_->usAt(double(v) * song_->division / 4));
        const u32 rate = u32(fps(format_) + 0.5), h = v & 255, m = v >> 8 & 255, s = v >> 16 & 255, f = v >> 24;
        if (m > 59 || s > 59 || f >= rate) return {};
        s64 n = s64((h * 60 + m) * 60 + s) * rate + f;
        if (format_ == MCI_FORMAT_SMPTE_30DROP) { const u32 minutes = h * 60 + m; n -= 2 * (minutes - minutes / 10); }
        return Pos(double(n) * 1e6 / fps(format_) + 0.5);
    }

    u32 status(u32 item, u32, Value& v) override {
        switch (item) {
        case MCI_SEQ_STATUS_TEMPO: {
            if (u32 e = ready()) return e;
            if (!song_->division) { v = {u32(song_->fps == 29 ? 30 : song_->fps)}; return 0; }
            v = {u32(60e6 / (song_->perTickAt(double(position())) * song_->division) * speed_ + 0.5)};
            return 0;
        }
        case MCI_SEQ_STATUS_PORT:
            v = port_ == kPortMapper ? named(u16(MIDI_MAPPER), MIDIMAPPER_S) : port_ == kPortNone ? named(MCI_SEQ_NONE, MCI_SEQ_NONE_S) : Value{port_};
            return 0;
        case MCI_SEQ_STATUS_SLAVE: v = slave_ ? named(MCI_SEQ_FILE, MCI_SEQ_FILE_S) : named(MCI_SEQ_NONE, MCI_SEQ_NONE_S); return 0;
        case MCI_SEQ_STATUS_MASTER: v = named(MCI_SEQ_NONE, MCI_SEQ_NONE_S); return 0;
        case MCI_SEQ_STATUS_OFFSET: v = {offset_, MCI_COLONIZED4_RETURN}; return 0;
        case MCI_SEQ_STATUS_DIVTYPE: {
            if (u32 e = ready()) return e;
            const u16 t = u16(song_->division ? MCI_SEQ_DIV_PPQN : song_->fps == 24 ? MCI_SEQ_DIV_SMPTE_24 : song_->fps == 25 ? MCI_SEQ_DIV_SMPTE_25 :
                              song_->fps == 29 ? MCI_SEQ_DIV_SMPTE_30DROP : MCI_SEQ_DIV_SMPTE_30);
            v = named(t, t);
            return 0;
        }
        }
        return MCIERR_UNSUPPORTED_FUNCTION;
    }
    std::optional<u32> capability(u32 item) override {
        switch (item) {
        case MCI_GETDEVCAPS_HAS_AUDIO: case MCI_GETDEVCAPS_USES_FILES: case MCI_GETDEVCAPS_COMPOUND_DEVICE: case MCI_GETDEVCAPS_CAN_PLAY: return 1;
        case MCI_GETDEVCAPS_CAN_RECORD: case MCI_GETDEVCAPS_HAS_VIDEO: case MCI_GETDEVCAPS_CAN_EJECT: case MCI_GETDEVCAPS_CAN_SAVE: return 0;
        case MCI_GETDEVCAPS_DEVICE_TYPE: return MCI_DEVTYPE_SEQUENCER;
        }
        return {};
    }
    u32 set(u32 flags, FarPtr p, bool& known) override {
        constexpr u32 kAll = MCI_SEQ_SET_TEMPO | MCI_SEQ_SET_PORT | MCI_SEQ_SET_SLAVE | MCI_SEQ_SET_MASTER | MCI_SEQ_SET_OFFSET;
        if (!(flags & kAll)) return 0;
        if (!mem::valid(p, 32)) return MCIERR_NULL_PARAMETER_BLOCK;
        if (flags & MCI_SEQ_SET_TEMPO) {
            if (u32 e = ready()) return e;
            const u32 t = mem::rd32(p + 12);
            if (!song_->division) return MCIERR_NONAPPLICABLE_FUNCTION;
            if (t < 1 || t > 1000) return MCIERR_OUTOFRANGE;
            const double now = 60e6 / (song_->perTickAt(double(position())) * song_->division);
            const bool going = playing_ && !paused_;
            if (going) pos_ = Pos(engine_->stop());
            speed_ = t / now;
            if (going) engine_->start(double(pos_), double(end_), speed_);
        }
        if (flags & MCI_SEQ_SET_PORT) {
            const u32 n = mem::rd32(p + 16);
            if (u16(n) != kPortMapper && n != kPortNone && n >= midiOutputs().size()) return MCIERR_SEQ_PORT_NONEXISTENT;
            port_ = u16(n);
            portOpen_ = false;
            if (playing_) if (u32 e = usePort()) return e;
        }
        // The file is the only source of timing, and nothing else is synchronized to it.
        if (flags & MCI_SEQ_SET_SLAVE) {
            const u32 s = mem::rd32(p + 20);
            if (s != MCI_SEQ_FILE && s != MCI_SEQ_NONE) return MCIERR_UNSUPPORTED_FUNCTION;
            slave_ = s == MCI_SEQ_FILE;            // tells what was asked for; without a source nothing would move
        }
        if (flags & MCI_SEQ_SET_MASTER && mem::rd32(p + 24) != MCI_SEQ_NONE) return MCIERR_UNSUPPORTED_FUNCTION;
        if (flags & MCI_SEQ_SET_OFFSET) offset_ = mem::rd32(p + 28);
        known = true;
        return 0;
    }
    u32 setAudio(u32 channel, bool on) override {
        if (channel != MCI_SET_AUDIO_ALL) return MCIERR_UNSUPPORTED_FUNCTION;
        if (engine_) engine_->setMute(!on);
        return 0;
    }
    std::string info(u32 what) override { return what == MCI_INFO_FILE ? path_ : "MIDI Sequencer"; }

private:
    void halt() {
        if (!playing_) return;
        if (!paused_) pos_ = Pos(engine_->stop());
        playing_ = paused_ = false;
        busy_.reset();
        interrupted(id_);
    }
    u32 usePort() {                                // opened when it is first needed
        if (portOpen_) return 0;
        std::shared_ptr<MidiPort> port;
        const bool general = port_ == kPortMapper || port_ == 0;
        if (port_ != kPortNone && !(port = openMidiOut(port_ == kPortMapper ? 0 : port_))) return MCIERR_SEQ_PORT_INUSE;
        engine_->setPort(port, general);
        portOpen_ = true;
        return 0;
    }

    Task* const owner_;
    std::string path_;
    std::shared_ptr<const Song> song_;
    std::shared_ptr<Engine> engine_;
    Pos pos_ = 0, end_ = 0;
    bool playing_ = false, paused_ = false, portOpen_ = false, slave_ = true;
    double speed_ = 1;
    u32 port_ = kPortMapper, offset_ = 0;
    std::unique_ptr<Busy> busy_;
};
}  // namespace

std::shared_ptr<Driver> newSequencer(u16 id, const std::string* element, u32& error) {
    auto s = std::make_shared<Sequencer>(id);
    error = element ? s->open(*element) : 0;       // without a file: only to ask for capabilities
    return error ? nullptr : s;
}
}  // namespace mm::mci
