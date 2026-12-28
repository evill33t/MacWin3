// MCI command strings: the tables of commands and keywords, the parser, the texts of answers and errors.
//
// A command table lists for each command its parameters in the order of the parameter block. The built-in
// tables below follow the documented command strings; drivers may bring their own as resources in the same
// format (see "Creating a Custom Command Table" in the device driver kit).
#include <algorithm>

#include "ext/mm_mci.h"

namespace mm::mci {
namespace {
struct Entry { const char* name; u32 value; u16 type; };
enum : u16 { H = MCI_COMMAND_HEAD, R = MCI_RETURN, F = MCI_FLAG, S = MCI_STRING, I = MCI_INTEGER, Q = MCI_RECT,
             C = MCI_CONSTANT, V = MCI_INTEGER /* value of a constant */, X = MCI_END_CONSTANT, E = MCI_END_COMMAND };

// "notify" and "wait" are understood everywhere and not listed.
#define TIME_FORMATS_COMMON {"milliseconds", MCI_FORMAT_MILLISECONDS, V}, {"ms", MCI_FORMAT_MILLISECONDS, V}
#define AUDIO_PARAM {"audio", MCI_SET_AUDIO, C}, {"all", MCI_SET_AUDIO_ALL, V}, {"left", MCI_SET_AUDIO_LEFT, V}, \
    {"right", MCI_SET_AUDIO_RIGHT, V}, {"", 0, X}
#define SET_FLAGS {"door open", MCI_SET_DOOR_OPEN, F}, {"door closed", MCI_SET_DOOR_CLOSED, F}, {"video", MCI_SET_VIDEO, F}, \
    {"on", MCI_SET_ON, F}, {"off", MCI_SET_OFF, F}
#define SMPTE_FORMATS {"smpte 24", MCI_FORMAT_SMPTE_24, V}, {"smpte 25", MCI_FORMAT_SMPTE_25, V}, \
    {"smpte 30 drop", MCI_FORMAT_SMPTE_30DROP, V}, {"smpte 30", MCI_FORMAT_SMPTE_30, V}
#define STATUS_COMMON {"mode", MCI_STATUS_MODE, V}, {"position", MCI_STATUS_POSITION, V}, {"length", MCI_STATUS_LENGTH, V}, \
    {"ready", MCI_STATUS_READY, V}, {"media present", MCI_STATUS_MEDIA_PRESENT, V}, {"time format", MCI_STATUS_TIME_FORMAT, V}, \
    {"number of tracks", MCI_STATUS_NUMBER_OF_TRACKS, V}, {"current track", MCI_STATUS_CURRENT_TRACK, V}
#define STATUS_TAIL {"track", MCI_TRACK, I}, {"start", MCI_STATUS_START, F}
#define CAPS_COMMON {"can record", MCI_GETDEVCAPS_CAN_RECORD, V}, {"has audio", MCI_GETDEVCAPS_HAS_AUDIO, V}, \
    {"has video", MCI_GETDEVCAPS_HAS_VIDEO, V}, {"uses files", MCI_GETDEVCAPS_USES_FILES, V}, \
    {"compound device", MCI_GETDEVCAPS_COMPOUND_DEVICE, V}, {"device type", MCI_GETDEVCAPS_DEVICE_TYPE, V}, \
    {"can eject", MCI_GETDEVCAPS_CAN_EJECT, V}, {"can play", MCI_GETDEVCAPS_CAN_PLAY, V}, {"can save", MCI_GETDEVCAPS_CAN_SAVE, V}

constexpr Entry kCore[] = {
    {"open", MCI_OPEN, H}, {"", I, R}, {"type", MCI_OPEN_TYPE, S}, {"element", MCI_OPEN_ELEMENT, S}, {"alias", MCI_OPEN_ALIAS, S},
        {"shareable", MCI_OPEN_SHAREABLE, F}, {"", 0, E},
    {"close", MCI_CLOSE, H}, {"", 0, E},
    {"play", MCI_PLAY, H}, {"from", MCI_FROM, I}, {"to", MCI_TO, I}, {"", 0, E},
    {"seek", MCI_SEEK, H}, {"to start", MCI_SEEK_TO_START, F}, {"to end", MCI_SEEK_TO_END, F}, {"to", MCI_TO, I}, {"", 0, E},
    {"stop", MCI_STOP, H}, {"", 0, E},
    {"pause", MCI_PAUSE, H}, {"", 0, E},
    {"resume", MCI_RESUME, H}, {"", 0, E},
    {"record", MCI_RECORD, H}, {"from", MCI_FROM, I}, {"to", MCI_TO, I}, {"insert", MCI_RECORD_INSERT, F},
        {"overwrite", MCI_RECORD_OVERWRITE, F}, {"", 0, E},
    {"save", MCI_SAVE, H}, {"", MCI_SAVE_FILE, S}, {"", 0, E},
    {"load", MCI_LOAD, H}, {"", MCI_LOAD_FILE, S}, {"", 0, E},
    {"status", MCI_STATUS, H}, {"", I, R}, {"", MCI_STATUS_ITEM, C}, STATUS_COMMON, {"", 0, X}, STATUS_TAIL, {"", 0, E},
    {"capability", MCI_GETDEVCAPS, H}, {"", I, R}, {"", MCI_GETDEVCAPS_ITEM, C}, CAPS_COMMON, {"", 0, X}, {"", 0, E},
    {"info", MCI_INFO, H}, {"", S, R}, {"product", MCI_INFO_PRODUCT, F}, {"file", MCI_INFO_FILE, F}, {"", 0, E},
    {"set", MCI_SET, H}, {"time format", MCI_SET_TIME_FORMAT, C}, TIME_FORMATS_COMMON, {"hms", MCI_FORMAT_HMS, V},
        {"msf", MCI_FORMAT_MSF, V}, {"tmsf", MCI_FORMAT_TMSF, V}, {"frames", MCI_FORMAT_FRAMES, V}, SMPTE_FORMATS,
        {"bytes", MCI_FORMAT_BYTES, V}, {"samples", MCI_FORMAT_SAMPLES, V}, {"", 0, X}, AUDIO_PARAM, SET_FLAGS, {"", 0, E},
    {"sysinfo", MCI_SYSINFO, H}, {"", S, R}, {"name", MCI_SYSINFO_NAME, I}, {"quantity", MCI_SYSINFO_QUANTITY, F},
        {"open", MCI_SYSINFO_OPEN, F}, {"installname", MCI_SYSINFO_INSTALLNAME, F}, {"", 0, E},
    {"break", MCI_BREAK, H}, {"on", MCI_BREAK_KEY, I}, {"off", MCI_BREAK_OFF, F}, {"", 0, E},
    {"sound", MCI_SOUND, H}, {"", MCI_SOUND_NAME, S}, {"", 0, E},
};
constexpr Entry kWave[] = {
    {"open", MCI_OPEN, H}, {"", I, R}, {"type", MCI_OPEN_TYPE, S}, {"element", MCI_OPEN_ELEMENT, S}, {"alias", MCI_OPEN_ALIAS, S},
        {"buffer", MCI_WAVE_OPEN_BUFFER, I}, {"shareable", MCI_OPEN_SHAREABLE, F}, {"", 0, E},
    {"cue", MCI_CUE, H}, {"input", MCI_WAVE_INPUT, F}, {"output", MCI_WAVE_OUTPUT, F}, {"", 0, E},
    {"delete", MCI_DELETE, H}, {"from", MCI_FROM, I}, {"to", MCI_TO, I}, {"", 0, E},
    {"set", MCI_SET, H}, {"time format", MCI_SET_TIME_FORMAT, C}, TIME_FORMATS_COMMON, {"bytes", MCI_FORMAT_BYTES, V},
        {"samples", MCI_FORMAT_SAMPLES, V}, {"", 0, X}, AUDIO_PARAM, {"input", MCI_WAVE_INPUT, I}, {"output", MCI_WAVE_OUTPUT, I},
        {"format tag", MCI_WAVE_SET_FORMATTAG, C}, {"pcm", WAVE_FORMAT_PCM, V}, {"", 0, X}, {"channels", MCI_WAVE_SET_CHANNELS, I},
        {"samplespersec", MCI_WAVE_SET_SAMPLESPERSEC, I}, {"bytespersec", MCI_WAVE_SET_AVGBYTESPERSEC, I},
        {"alignment", MCI_WAVE_SET_BLOCKALIGN, I}, {"bitspersample", MCI_WAVE_SET_BITSPERSAMPLE, I},
        {"any input", MCI_WAVE_SET_ANYINPUT, F}, {"any output", MCI_WAVE_SET_ANYOUTPUT, F}, SET_FLAGS, {"", 0, E},
    {"status", MCI_STATUS, H}, {"", I, R}, {"", MCI_STATUS_ITEM, C}, STATUS_COMMON, {"input", MCI_WAVE_INPUT, V},
        {"output", MCI_WAVE_OUTPUT, V}, {"format tag", MCI_WAVE_STATUS_FORMATTAG, V}, {"channels", MCI_WAVE_STATUS_CHANNELS, V},
        {"samplespersec", MCI_WAVE_STATUS_SAMPLESPERSEC, V}, {"bytespersec", MCI_WAVE_STATUS_AVGBYTESPERSEC, V},
        {"alignment", MCI_WAVE_STATUS_BLOCKALIGN, V}, {"bitspersample", MCI_WAVE_STATUS_BITSPERSAMPLE, V},
        {"level", MCI_WAVE_STATUS_LEVEL, V}, {"", 0, X}, STATUS_TAIL, {"", 0, E},
    {"capability", MCI_GETDEVCAPS, H}, {"", I, R}, {"", MCI_GETDEVCAPS_ITEM, C}, CAPS_COMMON, {"inputs", MCI_WAVE_GETDEVCAPS_INPUTS, V},
        {"outputs", MCI_WAVE_GETDEVCAPS_OUTPUTS, V}, {"", 0, X}, {"", 0, E},
};
constexpr Entry kSequencer[] = {
    {"set", MCI_SET, H}, {"time format", MCI_SET_TIME_FORMAT, C}, TIME_FORMATS_COMMON, SMPTE_FORMATS,
        {"song pointer", MCI_SEQ_FORMAT_SONGPTR, V}, {"", 0, X}, AUDIO_PARAM, {"tempo", MCI_SEQ_SET_TEMPO, I},
        {"port", MCI_SEQ_SET_PORT, C}, {"mapper", 0xFFFF, V}, {"none", MCI_SEQ_NONE, V}, {"", 0, X},
        {"slave", MCI_SEQ_SET_SLAVE, C}, {"file", MCI_SEQ_FILE, V}, {"midi", MCI_SEQ_MIDI, V}, {"smpte", MCI_SEQ_SMPTE, V}, {"none", MCI_SEQ_NONE, V}, {"", 0, X},
        {"master", MCI_SEQ_SET_MASTER, C}, {"midi", MCI_SEQ_MIDI, V}, {"smpte", MCI_SEQ_SMPTE, V}, {"none", MCI_SEQ_NONE, V}, {"", 0, X},
        {"offset", MCI_SEQ_SET_OFFSET, I}, SET_FLAGS, {"", 0, E},
    {"status", MCI_STATUS, H}, {"", I, R}, {"", MCI_STATUS_ITEM, C}, STATUS_COMMON, {"tempo", MCI_SEQ_STATUS_TEMPO, V},
        {"port", MCI_SEQ_STATUS_PORT, V}, {"slave", MCI_SEQ_STATUS_SLAVE, V}, {"master", MCI_SEQ_STATUS_MASTER, V},
        {"offset", MCI_SEQ_STATUS_OFFSET, V}, {"division type", MCI_SEQ_STATUS_DIVTYPE, V}, {"", 0, X}, STATUS_TAIL, {"", 0, E},
};
constexpr Entry kVideodisc[] = {
    {"escape", MCI_ESCAPE, H}, {"", MCI_VD_ESCAPE_STRING, S}, {"", 0, E},
    {"play", MCI_PLAY, H}, {"from", MCI_FROM, I}, {"to", MCI_TO, I}, {"speed", MCI_VD_PLAY_SPEED, I}, {"fast", MCI_VD_PLAY_FAST, F},
        {"slow", MCI_VD_PLAY_SLOW, F}, {"scan", MCI_VD_PLAY_SCAN, F}, {"reverse", MCI_VD_PLAY_REVERSE, F}, {"", 0, E},
    {"seek", MCI_SEEK, H}, {"to start", MCI_SEEK_TO_START, F}, {"to end", MCI_SEEK_TO_END, F}, {"to", MCI_TO, I},
        {"reverse", MCI_VD_SEEK_REVERSE, F}, {"", 0, E},
    {"spin", MCI_SPIN, H}, {"up", MCI_VD_SPIN_UP, F}, {"down", MCI_VD_SPIN_DOWN, F}, {"", 0, E},
    {"step", MCI_STEP, H}, {"by", MCI_VD_STEP_FRAMES, I}, {"reverse", MCI_VD_STEP_REVERSE, F}, {"", 0, E},
    {"set", MCI_SET, H}, {"time format", MCI_SET_TIME_FORMAT, C}, TIME_FORMATS_COMMON, {"frames", MCI_FORMAT_FRAMES, V},
        {"hms", MCI_FORMAT_HMS, V}, {"track", MCI_VD_FORMAT_TRACK, V}, {"", 0, X}, AUDIO_PARAM, SET_FLAGS, {"", 0, E},
    {"status", MCI_STATUS, H}, {"", I, R}, {"", MCI_STATUS_ITEM, C}, STATUS_COMMON, {"speed", MCI_VD_STATUS_SPEED, V},
        {"forward", MCI_VD_STATUS_FORWARD, V}, {"media type", MCI_VD_STATUS_MEDIA_TYPE, V}, {"side", MCI_VD_STATUS_SIDE, V},
        {"disc size", MCI_VD_STATUS_DISC_SIZE, V}, {"", 0, X}, STATUS_TAIL, {"", 0, E},
    {"capability", MCI_GETDEVCAPS, H}, {"", I, R}, {"", MCI_GETDEVCAPS_ITEM, C}, CAPS_COMMON,
        {"can reverse", MCI_VD_GETDEVCAPS_CAN_REVERSE, V}, {"fast play rate", MCI_VD_GETDEVCAPS_FAST_RATE, V},
        {"slow play rate", MCI_VD_GETDEVCAPS_SLOW_RATE, V}, {"normal play rate", MCI_VD_GETDEVCAPS_NORMAL_RATE, V}, {"", 0, X},
        {"cav", MCI_VD_GETDEVCAPS_CAV, F}, {"clv", MCI_VD_GETDEVCAPS_CLV, F}, {"", 0, E},
};
constexpr u32 kPopup = 0x80000000, kOverlapped = 0x00CF0000, kChild = 0x40000000;
#define WINDOW_OPEN(ws, parent) {"open", MCI_OPEN, H}, {"", I, R}, {"type", MCI_OPEN_TYPE, S}, {"element", MCI_OPEN_ELEMENT, S}, \
    {"alias", MCI_OPEN_ALIAS, S}, {"style", ws, C}, {"overlapped", kOverlapped, V}, {"popup", kPopup, V}, {"child", kChild, V}, \
    {"", 0, X}, {"parent", parent, I}, {"shareable", MCI_OPEN_SHAREABLE, F}
#define WINDOW_COMMAND(hwnd, state, text, stretch, fixed) {"window", MCI_WINDOW, H}, {"handle", hwnd, C}, {"default", 0, V}, {"", 0, X}, \
    {"state", state, C}, {"hide", SW_HIDE, V}, {"show normal", SW_SHOWNORMAL, V}, {"show minimized", SW_SHOWMINIMIZED, V}, \
    {"show maximized", SW_SHOWMAXIMIZED, V}, {"show no activate", SW_SHOWNOACTIVATE, V}, {"show na", SW_SHOWNA, V}, {"show min noactive", SW_SHOWMINNOACTIVE, V}, \
    {"show", SW_SHOW, V}, {"minimize", SW_MINIMIZE, V}, {"restore", SW_RESTORE, V}, {"", 0, X}, {"text", text, S}, \
    {"stretch", stretch, F}, {"fixed", fixed, F}, {"", 0, E}
constexpr Entry kAnimation[] = {
    WINDOW_OPEN(MCI_ANIM_OPEN_WS, MCI_ANIM_OPEN_PARENT), {"nostatic", MCI_ANIM_OPEN_NOSTATIC, F}, {"", 0, E},
    {"play", MCI_PLAY, H}, {"from", MCI_FROM, I}, {"to", MCI_TO, I}, {"speed", MCI_ANIM_PLAY_SPEED, I}, {"fast", MCI_ANIM_PLAY_FAST, F},
        {"slow", MCI_ANIM_PLAY_SLOW, F}, {"scan", MCI_ANIM_PLAY_SCAN, F}, {"reverse", MCI_ANIM_PLAY_REVERSE, F}, {"", 0, E},
    {"step", MCI_STEP, H}, {"by", MCI_ANIM_STEP_FRAMES, I}, {"reverse", MCI_ANIM_STEP_REVERSE, F}, {"", 0, E},
    WINDOW_COMMAND(MCI_ANIM_WINDOW_HWND, MCI_ANIM_WINDOW_STATE, MCI_ANIM_WINDOW_TEXT, MCI_ANIM_WINDOW_ENABLE_STRETCH, MCI_ANIM_WINDOW_DISABLE_STRETCH),
    {"put", MCI_PUT, H}, {"at", MCI_ANIM_RECT, Q}, {"source", MCI_ANIM_PUT_SOURCE, F}, {"destination", MCI_ANIM_PUT_DESTINATION, F}, {"", 0, E},
    {"where", MCI_WHERE, H}, {"", Q, R}, {"source", MCI_ANIM_WHERE_SOURCE, F}, {"destination", MCI_ANIM_WHERE_DESTINATION, F}, {"", 0, E},
    {"realize", MCI_REALIZE, H}, {"normal", MCI_ANIM_REALIZE_NORM, F}, {"background", MCI_ANIM_REALIZE_BKGD, F}, {"", 0, E},
    {"update", MCI_UPDATE, H}, {"at", MCI_ANIM_RECT, Q}, {"hdc", MCI_ANIM_UPDATE_HDC, I}, {"", 0, E},
    {"info", MCI_INFO, H}, {"", S, R}, {"product", MCI_INFO_PRODUCT, F}, {"file", MCI_INFO_FILE, F}, {"window text", MCI_ANIM_INFO_TEXT, F}, {"", 0, E},
    {"set", MCI_SET, H}, {"time format", MCI_SET_TIME_FORMAT, C}, TIME_FORMATS_COMMON, {"frames", MCI_FORMAT_FRAMES, V}, {"", 0, X},
        AUDIO_PARAM, SET_FLAGS, {"", 0, E},
    {"status", MCI_STATUS, H}, {"", I, R}, {"", MCI_STATUS_ITEM, C}, STATUS_COMMON, {"speed", MCI_ANIM_STATUS_SPEED, V},
        {"forward", MCI_ANIM_STATUS_FORWARD, V}, {"window handle", MCI_ANIM_STATUS_HWND, V}, {"palette handle", MCI_ANIM_STATUS_HPAL, V},
        {"stretch", MCI_ANIM_STATUS_STRETCH, V}, {"", 0, X}, STATUS_TAIL, {"", 0, E},
    {"capability", MCI_GETDEVCAPS, H}, {"", I, R}, {"", MCI_GETDEVCAPS_ITEM, C}, CAPS_COMMON,
        {"can reverse", MCI_ANIM_GETDEVCAPS_CAN_REVERSE, V}, {"fast play rate", MCI_ANIM_GETDEVCAPS_FAST_RATE, V},
        {"slow play rate", MCI_ANIM_GETDEVCAPS_SLOW_RATE, V}, {"normal play rate", MCI_ANIM_GETDEVCAPS_NORMAL_RATE, V},
        {"palettes", MCI_ANIM_GETDEVCAPS_PALETTES, V}, {"can stretch", MCI_ANIM_GETDEVCAPS_CAN_STRETCH, V},
        {"windows", MCI_ANIM_GETDEVCAPS_MAX_WINDOWS, V}, {"", 0, X}, {"", 0, E},
};
constexpr Entry kOverlay[] = {
    WINDOW_OPEN(MCI_OVLY_OPEN_WS, MCI_OVLY_OPEN_PARENT), {"", 0, E},
    WINDOW_COMMAND(MCI_OVLY_WINDOW_HWND, MCI_OVLY_WINDOW_STATE, MCI_OVLY_WINDOW_TEXT, MCI_OVLY_WINDOW_ENABLE_STRETCH, MCI_OVLY_WINDOW_DISABLE_STRETCH),
    {"put", MCI_PUT, H}, {"at", MCI_OVLY_RECT, Q}, {"source", MCI_OVLY_PUT_SOURCE, F}, {"destination", MCI_OVLY_PUT_DESTINATION, F},
        {"frame", MCI_OVLY_PUT_FRAME, F}, {"video", MCI_OVLY_PUT_VIDEO, F}, {"", 0, E},
    {"where", MCI_WHERE, H}, {"", Q, R}, {"source", MCI_OVLY_WHERE_SOURCE, F}, {"destination", MCI_OVLY_WHERE_DESTINATION, F},
        {"frame", MCI_OVLY_WHERE_FRAME, F}, {"video", MCI_OVLY_WHERE_VIDEO, F}, {"", 0, E},
    {"freeze", MCI_FREEZE, H}, {"at", MCI_OVLY_RECT, Q}, {"", 0, E},
    {"unfreeze", MCI_UNFREEZE, H}, {"at", MCI_OVLY_RECT, Q}, {"", 0, E},
    {"save", MCI_SAVE, H}, {"", MCI_SAVE_FILE, S}, {"at", MCI_OVLY_RECT, Q}, {"", 0, E},
    {"load", MCI_LOAD, H}, {"", MCI_LOAD_FILE, S}, {"at", MCI_OVLY_RECT, Q}, {"", 0, E},
    {"info", MCI_INFO, H}, {"", S, R}, {"product", MCI_INFO_PRODUCT, F}, {"file", MCI_INFO_FILE, F}, {"window text", MCI_OVLY_INFO_TEXT, F}, {"", 0, E},
    {"status", MCI_STATUS, H}, {"", I, R}, {"", MCI_STATUS_ITEM, C}, STATUS_COMMON, {"window handle", MCI_OVLY_STATUS_HWND, V},
        {"stretch", MCI_OVLY_STATUS_STRETCH, V}, {"", 0, X}, STATUS_TAIL, {"", 0, E},
    {"capability", MCI_GETDEVCAPS, H}, {"", I, R}, {"", MCI_GETDEVCAPS_ITEM, C}, CAPS_COMMON,
        {"can stretch", MCI_OVLY_GETDEVCAPS_CAN_STRETCH, V}, {"can freeze", MCI_OVLY_GETDEVCAPS_CAN_FREEZE, V},
        {"windows", MCI_OVLY_GETDEVCAPS_MAX_WINDOWS, V}, {"", 0, X}, {"", 0, E},
};

// ==== tables, ready for the parser ================================================================
struct Param {
    std::string name;
    u32 flag = 0;
    u16 type = 0;                                  // MCI_FLAG, MCI_STRING, MCI_INTEGER, MCI_RECT, MCI_CONSTANT
    std::vector<std::pair<std::string, u32>> values;               // of a constant
};
struct Command { std::string name; u16 msg = 0; u16 returns = 0; std::vector<Param> params; };
struct Table { std::vector<Command> commands; HINST16 module = 0; };

class Builder {
public:
    void add(std::string_view name, u32 value, u16 type) {
        switch (type) {
        case MCI_COMMAND_HEAD: t.commands.push_back({std::string(name), u16(value), 0, {}}); constant_ = false; return;
        case MCI_END_COMMAND: case MCI_END_COMMAND_LIST: constant_ = false; return;
        case MCI_END_CONSTANT: constant_ = false; return;
        }
        if (t.commands.empty()) return;
        Command& c = t.commands.back();
        if (type == MCI_RETURN) { c.returns = u16(value); return; }
        if (constant_ && type == MCI_INTEGER) { c.params.back().values.emplace_back(name, value); return; }
        constant_ = type == MCI_CONSTANT;
        if (type == MCI_FLAG || type == MCI_STRING || type == MCI_INTEGER || type == MCI_RECT || type == MCI_CONSTANT)
            c.params.push_back({std::string(name), value, type, {}});
    }
    Table t;
private:
    bool constant_ = false;
};
template <size_t N> const Table& built(const Entry (&e)[N]) {
    static const Table t = [&] { Builder b; for (const Entry& x : e) b.add(x.name, x.value, x.type); return b.t; }();
    return t;
}
const Table* tableForType(u16 devType) {
    switch (devType) {
    case MCI_DEVTYPE_WAVEFORM_AUDIO: return &built(kWave);
    case MCI_DEVTYPE_SEQUENCER: return &built(kSequencer);
    case MCI_DEVTYPE_VIDEODISC: return &built(kVideodisc);
    case MCI_DEVTYPE_ANIMATION: case MCI_DEVTYPE_DIGITAL_VIDEO: return &built(kAnimation);
    case MCI_DEVTYPE_OVERLAY: return &built(kOverlay);
    }
    return nullptr;
}
std::map<u16, Table> g_custom;                     // of drivers in guest code

const Command* findIn(const Table* t, std::string_view name) {
    if (t) for (const Command& c : t->commands) if (!text::icmp(c.name, name)) return &c;
    return nullptr;
}
const Command* findCommand(std::string_view name, const Device* d, u16 devType) {
    if (d && d->commandTable != MCI_NO_COMMAND_TABLE)
        if (auto it = g_custom.find(d->commandTable); it != g_custom.end())
            if (const Command* c = findIn(&it->second, name)) return c;
    if (const Command* c = findIn(tableForType(d ? d->devType : devType), name)) return c;
    return findIn(&built(kCore), name);
}
bool knownAnywhere(std::string_view name) {
    for (u16 t = MCI_DEVTYPE_FIRST; t <= MCI_DEVTYPE_LAST; t++) if (findIn(tableForType(t), name)) return true;
    for (auto& [i, t] : g_custom) if (findIn(&t, name)) return true;
    return findIn(&built(kCore), name) != nullptr;
}

// ==== the parser ==================================================================================
bool blank(char c) { return u8(c) <= ' '; }

class Scanner {
public:
    explicit Scanner(std::string_view s) : s_(s) { skip(); }
    bool atEnd() const { return at_ >= s_.size(); }
    // A word, or a quoted string. False: closing quote missing.
    bool token(std::string& out, bool* quoted = nullptr) {
        out.clear();
        if (quoted) *quoted = false;
        if (!atEnd() && s_[at_] == '"') {
            if (quoted) *quoted = true;
            at_++;
            while (at_ < s_.size() && s_[at_] != '"') out += s_[at_++];
            if (at_ >= s_.size()) return false;
            at_++;
        } else {
            while (at_ < s_.size() && !blank(s_[at_])) out += s_[at_++];
        }
        skip();
        return true;
    }
    // Length of the match of a keyword, whose blanks stand for any white space, at the current position.
    size_t match(std::string_view key) const {
        size_t i = at_, k = 0;
        while (k < key.size()) {
            if (key[k] == ' ') {
                if (i >= s_.size() || !blank(s_[i])) return 0;
                while (i < s_.size() && blank(s_[i])) i++;
                k++;
            } else {
                if (i >= s_.size() || text::lower(u8(s_[i])) != text::lower(u8(key[k]))) return 0;
                i++;
                k++;
            }
        }
        return i >= s_.size() || blank(s_[i]) ? i - at_ : 0;
    }
    void take(size_t n) { at_ += n; skip(); }
    size_t save() const { return at_; }
    void restore(size_t p) { at_ = p; }
private:
    void skip() { while (at_ < s_.size() && blank(s_[at_])) at_++; }
    std::string_view s_;
    size_t at_ = 0;
};

// "123", "-5" or up to four parts "01:02:03:04", packed with the first in the low byte.
bool parseInteger(const std::string& s, u32& v) {
    u32 part = 0;
    int parts = 0, digits = 0;
    bool negative = false;
    v = 0;
    for (size_t i = 0; i <= s.size(); i++) {
        const char c = i < s.size() ? s[i] : '\0';
        if (c >= '0' && c <= '9') { part = part * 10 + u32(c - '0'); digits++; continue; }
        if (c == '-' && !i) { negative = true; continue; }
        if (!digits || digits > 10 || (c && c != ':') || (parts && part > 255)) return false;
        if (c && part > 255) return false;
        if (++parts > 4) return false;
        v = parts == 1 ? part : v | part << (8 * (parts - 1));
        part = 0;
        digits = 0;
    }
    if (negative) { if (parts > 1) return false; v = u32(-s32(v)); }
    return true;
}

struct Parsed {
    u32 flags = 0;
    std::vector<std::pair<const Param*, std::vector<u32>>> values; // INTEGER, CONSTANT, RECT
    std::map<const Param*, std::string> strings;
    const std::vector<u32>* valuesOf(const Param* p) const {
        for (auto& [q, v] : values) if (q == p) return &v;
        return nullptr;
    }
    std::optional<std::string> string(const Command& c, u32 flag) const {
        for (const Param& p : c.params) if (p.type == MCI_STRING && p.flag == flag)
            if (auto it = strings.find(&p); it != strings.end()) return it->second;
        return {};
    }
};

u32 parseParams(const Command& c, Scanner& in, Parsed& out) {
    auto setFlag = [&](u32 f) -> u32 {
        if (f && (out.flags & f) == f) return MCIERR_DUPLICATE_FLAGS;
        out.flags |= f;
        return 0;
    };
    auto integer = [&](u32& v) -> u32 {
        if (in.atEnd()) return MCIERR_NO_INTEGER;
        std::string t;
        if (!in.token(t)) return MCIERR_NO_CLOSING_QUOTE;
        return parseInteger(t, v) ? 0u : MCIERR_BAD_INTEGER;
    };
    while (!in.atEnd()) {
        // The longest keyword wins: "to start" is not "to" with a bad number.
        size_t best = 0;
        const Param* param = nullptr;
        const u32* constant = nullptr;
        u32 general = 0;
        for (const Param& p : c.params) {
            if (!p.name.empty()) {
                if (const size_t n = in.match(p.name); n > best) { best = n; param = &p; constant = nullptr; }
            } else if (p.type == MCI_CONSTANT) {
                for (auto& [name, v] : p.values)
                    if (const size_t n = in.match(name); n > best) { best = n; param = &p; constant = &v; }
            }
        }
        for (auto& [name, f] : {std::pair<const char*, u32>{"notify", MCI_NOTIFY}, {"wait", MCI_WAIT}})
            if (const size_t n = in.match(name); n > best) { best = n; general = f; }
        if (general) {
            in.take(best);
            if (u32 e = setFlag(general)) return e;
            continue;
        }
        if (param) {
            in.take(best);
            if (constant) {
                if (out.flags & param->flag) return MCIERR_FLAGS_NOT_COMPATIBLE;
                out.flags |= param->flag;
                out.values.push_back({param, {*constant}});
                continue;
            }
        } else {
            // A nameless parameter takes whatever is there.
            for (const Param& p : c.params)
                if (p.name.empty() && (p.type == MCI_STRING || p.type == MCI_INTEGER) && !(out.flags & p.flag)) { param = &p; break; }
            if (!param) return MCIERR_UNRECOGNIZED_KEYWORD;
        }
        if (u32 e = setFlag(param->flag)) return e;
        switch (param->type) {
        case MCI_STRING: {
            if (in.atEnd()) return MCIERR_MISSING_STRING_ARGUMENT;
            std::string s;
            if (!in.token(s)) return MCIERR_NO_CLOSING_QUOTE;
            out.strings[param] = s;
            break;
        }
        case MCI_INTEGER: {
            u32 v = 0;
            if (u32 e = integer(v)) return e;
            out.values.push_back({param, {v}});
            break;
        }
        case MCI_RECT: {
            std::vector<u32> r(4);
            for (u32& v : r) if (u32 e = integer(v)) return e;
            out.values.push_back({param, r});
            break;
        }
        case MCI_CONSTANT: {
            size_t n = 0;
            u32 v = 0;
            for (auto& [name, x] : param->values) if (const size_t k = in.match(name); k > n) { n = k; v = x; }
            if (n) in.take(n);
            else {
                std::string t;                     // numbers are accepted in place of a name
                if (in.atEnd()) return MCIERR_BAD_CONSTANT;
                if (!in.token(t)) return MCIERR_NO_CLOSING_QUOTE;
                if (!parseInteger(t, v)) return MCIERR_BAD_CONSTANT;
            }
            out.values.push_back({param, {v}});
            break;
        }
        }
    }
    return 0;
}

// ==== carrying out ================================================================================
std::string decimal(u32 v) { return std::to_string(s32(v)); }
std::string colons(u32 v, int parts) {
    char b[24];
    const u32 p[] = {v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24};
    if (parts == 3) snprintf(b, sizeof b, "%02u:%02u:%02u", p[0], p[1], p[2]);
    else snprintf(b, sizeof b, "%02u:%02u:%02u:%02u", p[0], p[1], p[2], p[3]);
    return b;
}

// Builds the parameter block for a parsed command, sends it and turns the answer into text.
u32 execute(const Command& c, const Parsed& in, u16 id, u32 extraFlags, HWND16 callback, size_t room, std::string& answer, u16 sysType = 0) {
    const u16 returns = c.returns;                 // the table may go away with the device
    u32 text = 0;
    for (auto& [p, s] : in.strings) text += u32(s.size()) + 1;
    api::Scratch strings(std::max(text, 1u)), block(128u);
    const u16 size = u16(std::clamp<size_t>(room, 1, 4096));
    api::Scratch ret(u32(std::max<u16>(size, 4)));
    u32 slot = 1, used = 0;
    auto put = [&](u32 v) { if (slot < 28) mem::wr32(block.ptr(u16(slot * 4)), v); slot++; };
    mem::wr32(block, callback);
    switch (returns) {
    case MCI_STRING: put(ret.ptr().v); put(c.msg == MCI_SYSINFO ? std::max<u32>(size, 4) : size); break;
    case MCI_RECT: slot += 2; break;
    case MCI_INTEGER: slot++; break;
    }
    for (const Param& p : c.params) {
        if (p.type == MCI_FLAG) continue;
        if (p.type == MCI_STRING) {
            auto it = in.strings.find(&p);
            if (it == in.strings.end()) { put(0); continue; }
            const FarPtr at = strings.ptr(u16(used));
            mem::putStr(at, it->second, it->second.size() + 1);
            used += u32(it->second.size()) + 1;
            put(at.v);
            continue;
        }
        const auto* v = in.valuesOf(&p);
        if (p.type == MCI_RECT) {
            if (v) { put(make32(u16((*v)[0]), u16((*v)[1]))); put(make32(u16((*v)[2]), u16((*v)[3]))); }
            else slot += 2;
        } else {
            put(v ? (*v)[0] : 0);
        }
    }
    if (c.msg == MCI_SYSINFO) mem::wr32(block.ptr(16), sysType);
    const u32 r = sendCommand(id, c.msg, in.flags | extraFlags, block);
    if (lo16(r)) return lo16(r) >= MCIERR_CUSTOM_DRIVER_BASE ? make32(lo16(r), id) : lo16(r);
    if (returns == MCI_STRING) {
        answer = r & MCI_INTEGER_RETURNED ? decimal(mem::rd32(ret)) : mem::str(ret, size);
        return 0;
    }
    if (returns == MCI_RECT) {
        for (u16 i = 0; i < 4; i++) answer += (i ? " " : "") + std::to_string(mem::rds16(block.ptr(u16(4 + i * 2))));
        return 0;
    }
    if (returns != MCI_INTEGER) return 0;
    const u32 v = mem::rd32(block.ptr(4));
    if (r & MCI_RESOURCE_RETURNED) {
        const Device* d = device(id);
        answer = r & MCI_RESOURCE_DRIVER && d ? kernel::loadString(d->module, hi16(v)) : resourceString(hi16(v));
        if (answer.empty()) answer = std::to_string(lo16(v));
    } else if (r & MCI_COLONIZED3_RETURN) answer = colons(v, 3);
    else if (r & MCI_COLONIZED4_RETURN) answer = colons(v, 4);
    else answer = decimal(v);
    return 0;
}

u32 openByString(Scanner& in, const std::string& first, bool quoted, HWND16 callback, std::string& answer) {
    OpenRequest r;
    std::string name = first;
    bool typed = false;
    if (const size_t bang = first.find('!'); bang != std::string::npos && !quoted) {
        // type!file; the file may be quoted: waveaudio!"C:\MY SOUND.WAV"
        r.type = first.substr(0, bang);
        name = first.substr(bang + 1);
        if (!name.empty() && name[0] == '"') {
            name.erase(0, 1);
            if (!name.empty() && name.back() == '"') name.pop_back();
        }
        if (name.empty()) return MCIERR_FILENAME_REQUIRED;
        typed = true;
    }
    // The type decides which parameters there are, and it is one of them.
    std::string ahead;
    const size_t start = in.save();
    if (!typed) {
        while (!in.atEnd()) {
            if (const size_t n = in.match("type")) {
                in.take(n);
                if (in.atEnd()) return MCIERR_MISSING_STRING_ARGUMENT;
                if (!in.token(ahead)) return MCIERR_NO_CLOSING_QUOTE;
                break;
            }
            std::string skip;
            if (!in.token(skip)) return MCIERR_NO_CLOSING_QUOTE;
        }
        in.restore(start);
    }
    const bool fresh = !text::icmp(name, "new");
    if (typed) { r.element = name; }
    else if (!ahead.empty()) { r.type = ahead; r.element = fresh ? "" : name; }
    else if (fresh) return MCIERR_DEVICE_TYPE_REQUIRED;
    else if (installed(name)) r.type = name;
    else {
        r.type = typeForFile(name);
        if (r.type.empty()) return name.find('.') == std::string::npos ? MCIERR_INVALID_DEVICE_NAME : MCIERR_EXTENSION_NOT_FOUND;
        r.element = name;
    }
    const Command* c = findCommand("open", nullptr, typeCode(r.type));
    Parsed p;
    if (u32 e = parseParams(*c, in, p)) return e;
    if (auto e = p.string(*c, MCI_OPEN_ELEMENT); e && !r.element) r.element = e;
    r.alias = p.string(*c, MCI_OPEN_ALIAS);
    if (fresh && !typed && !r.alias) return MCIERR_NEW_REQUIRES_ALIAS;
    api::Scratch block(64u), type(r.type), element(r.element.value_or("")), alias(r.alias.value_or(""));
    mem::wr32(block, callback);
    mem::wrFar(block.ptr(8), type);
    r.flags = p.flags | MCI_OPEN_TYPE;
    if (r.element) { r.flags |= MCI_OPEN_ELEMENT; mem::wrFar(block.ptr(12), element); }
    if (r.alias) mem::wrFar(block.ptr(16), alias);
    u16 slot = 20;
    for (const Param& q : c->params) {
        if (q.type != MCI_INTEGER && q.type != MCI_CONSTANT) continue;
        if (const auto* v = p.valuesOf(&q)) mem::wr32(block.ptr(slot), (*v)[0]);
        slot += 4;
    }
    r.parms = block;
    u16 id = 0;
    if (u32 e = openDevice(r, id)) return e >= MCIERR_CUSTOM_DRIVER_BASE ? make32(u16(e), id) : e;
    if ((p.flags & MCI_NOTIFY) && device(id) && !device(id)->hdrvr) user::postMsg(callback, MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL, id);
    answer = std::to_string(id);
    return 0;
}

// A command for something that is not open: a file is opened for the duration of the command.
u32 openForCommand(const std::string& name, bool quoted, u16 msg, u16& id) {
    OpenRequest r;
    if (const size_t bang = name.find('!'); bang != std::string::npos && !quoted) {
        r.type = name.substr(0, bang);
        r.element = name.substr(bang + 1);
        if (!r.element->empty() && r.element->front() == '"') r.element = r.element->substr(1, r.element->size() - (r.element->back() == '"' ? 2 : 1));
    } else if (installed(name)) {
        r.type = name;
    } else {
        r.type = typeForFile(name);
        r.element = name;
        if (r.type.empty()) return MCIERR_INVALID_DEVICE_NAME;
    }
    switch (msg) {
    case MCI_PLAY: case MCI_STATUS: case MCI_GETDEVCAPS: case MCI_INFO: case MCI_SET: case MCI_SEEK: case MCI_STOP: break;
    case MCI_CLOSE: return MCIERR_INVALID_DEVICE_NAME;
    default: return MCIERR_ILLEGAL_FOR_AUTO_OPEN;
    }
    return openDevice(r, id);
}
}  // namespace

u32 sendString(const std::string& command, std::string& answer, HWND16 callback, size_t room) {
    answer.clear();
    Scanner in(command);
    if (in.atEnd()) return MCIERR_MISSING_COMMAND_STRING;
    std::string verb, name;
    if (!in.token(verb)) return MCIERR_NO_CLOSING_QUOTE;
    if (!knownAnywhere(verb)) return MCIERR_UNRECOGNIZED_COMMAND;
    if (!text::icmp(verb, "sound")) {
        const Command* c = findCommand(verb, nullptr, 0);
        Parsed p;
        if (u32 e = parseParams(*c, in, p)) return e;
        return execute(*c, p, 0, 0, callback, room, answer);
    }
    bool quoted = false;
    if (in.atEnd()) return MCIERR_MISSING_DEVICE_NAME;
    if (!in.token(name, &quoted)) return MCIERR_NO_CLOSING_QUOTE;
    if (!quoted) {
        // The part behind "type!" may be quoted and contain blanks.
        if (const size_t q = name.find("!\""); q != std::string::npos)
            while (name.back() != '"' || name.size() == q + 2) {
                if (in.atEnd()) return MCIERR_NO_CLOSING_QUOTE;
                std::string more;
                in.token(more);
                name += " " + more;
            }
    }
    if (name.empty()) return MCIERR_MISSING_DEVICE_NAME;
    if (!text::icmp(verb, "open")) return openByString(in, name, quoted, callback, answer);
    const bool all = !text::icmp(name, "all");
    Device* d = all ? nullptr : findDevice(name);
    if (!text::icmp(verb, "sysinfo")) {
        const Command* c = findCommand(verb, nullptr, 0);
        Parsed p;
        if (u32 e = parseParams(*c, in, p)) return e;
        const u16 type = all ? u16(MCI_ALL_DEVICE_ID) : typeCode(name);
        if (!all && !type && !d) return MCIERR_INVALID_DEVICE_NAME;
        if (p.flags & MCI_NOTIFY) user::postMsg(callback, MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL, 0);
        return execute(*c, p, d ? d->id : u16(MCI_ALL_DEVICE_ID), 0, callback, room, answer, type);
    }
    u16 id = all ? u16(MCI_ALL_DEVICE_ID) : d ? d->id : u16(0);
    bool automatic = false;
    if (!id) {
        const Command* generic = findCommand(verb, nullptr, typeCode(name));
        if (u32 e = openForCommand(name, quoted, generic ? generic->msg : u16(MCI_USER_MESSAGES), id)) return e;
        automatic = true;
    }
    d = device(id);
    const Command* c = findCommand(verb, d, 0);
    u32 e = c ? 0 : MCIERR_UNRECOGNIZED_COMMAND;
    Parsed p;
    if (!e) e = parseParams(*c, in, p);
    if (!e && automatic && (p.flags & MCI_NOTIFY)) e = MCIERR_NOTIFY_ON_AUTO_OPEN;
    if (!e) {
        // Drivers in guest code tell by the notification that the device can be closed.
        const bool guest = automatic && d->hdrvr;
        const bool lasting = c->msg == MCI_PLAY && !(p.flags & MCI_WAIT);
        if (automatic) d->autoOpened = lasting;
        e = execute(*c, p, id, guest && lasting ? MCI_NOTIFY : 0, guest ? HWND16(0) : callback, room, answer);
    }
    d = device(id);
    if (d && (automatic || d->autoOpened) && !(d->autoOpened && !e && (d->hdrvr || d->drv->running())))
        sendCommand(id, MCI_CLOSE, 0, {});
    return e;
}

// ==== tables of drivers ===========================================================================
u16 loadCommandTable(HINST16 inst, const ResId& name, u16) {
    kernel::ResView v = kernel::findResource(inst, ResId(::RT_RCDATA), name);
    if (!v) return MCI_NO_COMMAND_TABLE;
    Builder b;
    for (u32 at = 0; at < v.size;) {
        const char* s = reinterpret_cast<const char*>(v.data + at);
        const size_t n = strnlen(s, v.size - at);
        if (at + n + 7 > v.size) break;
        const u8* p = v.data + at + n + 1;
        const u32 value = u32(p[0]) | u32(p[1]) << 8 | u32(p[2]) << 16 | u32(p[3]) << 24;
        const u16 type = u16(p[4] | p[5] << 8);
        b.add(std::string_view(s, n), value, type);
        if (type == MCI_END_COMMAND_LIST) break;
        at += u32(n) + 7;
    }
    if (b.t.commands.empty()) return MCI_NO_COMMAND_TABLE;
    u16 id = 0x20;
    while (g_custom.count(id)) id++;
    b.t.module = inst;
    g_custom[id] = std::move(b.t);
    return id;
}
bool freeCommandTable(u16 index) { return g_custom.erase(index) > 0; }

// ==== texts =======================================================================================
std::string resourceString(u16 id) {
    static constexpr std::pair<u16, const char*> kTexts[] = {
        {MCI_DEVTYPE_VCR, "vcr"}, {MCI_DEVTYPE_VIDEODISC, "videodisc"}, {MCI_DEVTYPE_OVERLAY, "overlay"}, {MCI_DEVTYPE_CD_AUDIO, "cdaudio"},
        {MCI_DEVTYPE_DAT, "dat"}, {MCI_DEVTYPE_SCANNER, "scanner"}, {MCI_DEVTYPE_ANIMATION, "animation"}, {MCI_DEVTYPE_DIGITAL_VIDEO, "digitalvideo"},
        {MCI_DEVTYPE_OTHER, "other"}, {MCI_DEVTYPE_WAVEFORM_AUDIO, "waveaudio"}, {MCI_DEVTYPE_SEQUENCER, "sequencer"},
        {MCI_MODE_NOT_READY, "not ready"}, {MCI_MODE_STOP, "stopped"}, {MCI_MODE_PLAY, "playing"}, {MCI_MODE_RECORD, "recording"},
        {MCI_MODE_SEEK, "seeking"}, {MCI_MODE_PAUSE, "paused"}, {MCI_MODE_OPEN, "open"}, {MCI_FALSE, "false"}, {MCI_TRUE, "true"},
        {MCI_FORMAT_MILLISECONDS_S, "milliseconds"}, {MCI_FORMAT_HMS_S, "hms"}, {MCI_FORMAT_MSF_S, "msf"}, {MCI_FORMAT_FRAMES_S, "frames"},
        {MCI_FORMAT_SMPTE_24_S, "smpte 24"}, {MCI_FORMAT_SMPTE_25_S, "smpte 25"}, {MCI_FORMAT_SMPTE_30_S, "smpte 30"},
        {MCI_FORMAT_SMPTE_30DROP_S, "smpte 30 drop"}, {MCI_FORMAT_BYTES_S, "bytes"}, {MCI_FORMAT_SAMPLES_S, "samples"}, {MCI_FORMAT_TMSF_S, "tmsf"},
        {MCI_VD_MODE_PARK, "parked"}, {MCI_VD_MEDIA_CLV, "CLV"}, {MCI_VD_MEDIA_CAV, "CAV"}, {MCI_VD_MEDIA_OTHER, "other"}, {MCI_VD_FORMAT_TRACK_S, "track"},
        {WAVE_FORMAT_PCM_S, "pcm"}, {WAVE_MAPPER_S, "mapper"},
        {MCI_SEQ_DIV_PPQN, "PPQN"}, {MCI_SEQ_DIV_SMPTE_24, "SMPTE 24 frame"}, {MCI_SEQ_DIV_SMPTE_25, "SMPTE 25 frame"},
        {MCI_SEQ_DIV_SMPTE_30DROP, "SMPTE 30 drop frame"}, {MCI_SEQ_DIV_SMPTE_30, "SMPTE 30 frame"}, {MCI_SEQ_MAPPER_S, "mapper"},
        {MCI_SEQ_FILE_S, "file"}, {MCI_SEQ_MIDI_S, "midi"}, {MCI_SEQ_SMPTE_S, "smpte"}, {MCI_SEQ_FORMAT_SONGPTR_S, "song pointer"},
        {MCI_SEQ_NONE_S, "none"}, {MIDIMAPPER_S, "MIDIMapper"}};
    for (auto& [k, s] : kTexts) if (k == id) return s;
    return {};
}

std::string mciErrorText(u32 e) {
    static constexpr std::pair<u16, const char*> kTexts[] = {
        {0, "Done."},
        {MCIERR_INVALID_DEVICE_ID, "Nothing is open under this device number."},
        {MCIERR_UNRECOGNIZED_KEYWORD, "One word of this command means nothing to the device."},
        {MCIERR_UNRECOGNIZED_COMMAND, "Unknown command."},
        {MCIERR_HARDWARE, "The hardware reports a fault."},
        {MCIERR_INVALID_DEVICE_NAME, "No open device has this name."},
        {MCIERR_OUT_OF_MEMORY, "Memory has run out."},
        {MCIERR_DEVICE_OPEN, "Your program has this device open already. A second one needs an alias."},
        {MCIERR_CANNOT_LOAD_DRIVER, "The driver of this device did not load."},
        {MCIERR_MISSING_COMMAND_STRING, "The command is empty."},
        {MCIERR_PARAM_OVERFLOW, "The answer does not fit into the space the program provided."},
        {MCIERR_MISSING_STRING_ARGUMENT, "A text is missing in this command."},
        {MCIERR_BAD_INTEGER, "This is not a number the command can use."},
        {MCIERR_PARSER_INTERNAL, "The driver answered with something unknown."},
        {MCIERR_DRIVER_INTERNAL, "The driver failed."},
        {MCIERR_MISSING_PARAMETER, "The command is incomplete."},
        {MCIERR_UNSUPPORTED_FUNCTION, "This device cannot do that."},
        {MCIERR_FILE_NOT_FOUND, "This file does not exist."},
        {MCIERR_DEVICE_NOT_READY, "The device needs a moment longer."},
        {MCIERR_INTERNAL, "The media services did not start."},
        {MCIERR_DRIVER, "The driver does not work as it should."},
        {MCIERR_CANNOT_USE_ALL, "\"All\" is not possible with this command."},
        {MCIERR_MULTIPLE, "Several devices failed, each for a reason of its own."},
        {MCIERR_EXTENSION_NOT_FOUND, "No device plays files with this extension."},
        {MCIERR_OUTOFRANGE, "This position or value is too small or too large."},
        {MCIERR_FLAGS_NOT_COMPATIBLE, "One of these words rules out another."},
        {MCIERR_FILE_NOT_SAVED, "Saving failed. Is the disk full or the folder locked?"},
        {MCIERR_DEVICE_TYPE_REQUIRED, "What kind of device? The type is missing."},
        {MCIERR_DEVICE_LOCKED, "The device is closing at the moment."},
        {MCIERR_DUPLICATE_ALIAS, "This alias is taken."},
        {MCIERR_BAD_CONSTANT, "This setting does not exist."},
        {MCIERR_MUST_USE_SHAREABLE, "Somebody else has opened this device. Sharing works only if everyone opens it as \"shareable\"."},
        {MCIERR_MISSING_DEVICE_NAME, "Which device? The name is missing."},
        {MCIERR_BAD_TIME_FORMAT, "The device does not measure time this way."},
        {MCIERR_NO_CLOSING_QUOTE, "A quotation mark is opened but never closed."},
        {MCIERR_DUPLICATE_FLAGS, "The same word appears twice."},
        {MCIERR_INVALID_FILE, "This file is damaged or of a kind the device does not play."},
        {MCIERR_NULL_PARAMETER_BLOCK, "The program sent no parameters."},
        {MCIERR_UNNAMED_RESOURCE, "The recording has no file name yet."},
        {MCIERR_NEW_REQUIRES_ALIAS, "Something \"new\" needs an alias."},
        {MCIERR_NOTIFY_ON_AUTO_OPEN, "\"Notify\" works only after an \"open\" command."},
        {MCIERR_NO_ELEMENT_ALLOWED, "This device does not use files."},
        {MCIERR_NONAPPLICABLE_FUNCTION, "Not possible right now."},
        {MCIERR_ILLEGAL_FOR_AUTO_OPEN, "This works only after an \"open\" command."},
        {MCIERR_FILENAME_REQUIRED, "Which file? The name is missing."},
        {MCIERR_EXTRA_CHARACTERS, "Something follows the quoted text."},
        {MCIERR_DEVICE_NOT_INSTALLED, "This Mac has no such device."},
        {MCIERR_GET_CD, "The file or the device is out of reach."},
        {MCIERR_SET_CD, "This folder does not open."},
        {MCIERR_SET_DRIVE, "This drive does not open."},
        {MCIERR_DEVICE_LENGTH, "This device name is too long."},
        {MCIERR_DEVICE_ORD_LENGTH, "This device name is too long to carry a number."},
        {MCIERR_NO_INTEGER, "A number is missing in this command."},
        {MCIERR_WAVE_OUTPUTSINUSE, "Every output that suits this format is busy."},
        {MCIERR_WAVE_SETOUTPUTINUSE, "The chosen output is busy."},
        {MCIERR_WAVE_INPUTSINUSE, "Every input that suits this format is busy."},
        {MCIERR_WAVE_SETINPUTINUSE, "The chosen input is busy."},
        {MCIERR_WAVE_OUTPUTUNSPECIFIED, "Automatic output"},
        {MCIERR_WAVE_INPUTUNSPECIFIED, "Automatic input"},
        {MCIERR_WAVE_OUTPUTSUNSUITABLE, "No output of this Mac plays this format."},
        {MCIERR_WAVE_SETOUTPUTUNSUITABLE, "The chosen output does not play this format."},
        {MCIERR_WAVE_INPUTSUNSUITABLE, "Recording is not possible. Does the Mac have a microphone, and may this app use it?"},
        {MCIERR_WAVE_SETINPUTUNSUITABLE, "The chosen input does not record in this format."},
        {MCIERR_SEQ_DIV_INCOMPATIBLE, "The tempo of this file and this time format do not go together."},
        {MCIERR_SEQ_PORT_INUSE, "Another program is using the MIDI port."},
        {MCIERR_SEQ_PORT_NONEXISTENT, "There is no such MIDI port."},
        {MCIERR_SEQ_PORT_MAPNODEVICE, "The MIDI Mapper points to a missing device."},
        {MCIERR_SEQ_PORT_MISCERROR, "The MIDI port failed."},
        {MCIERR_SEQ_TIMER, "No timer is free for the music."},
        {MCIERR_SEQ_PORTUNSPECIFIED, "Choose a MIDI port first."},
        {MCIERR_SEQ_NOMIDIPRESENT, "This Mac plays no MIDI at the moment."},
        {MCIERR_NO_WINDOW, "This device shows nothing on the screen."},
        {MCIERR_CREATEWINDOW, "No window opened for the device."},
        {MCIERR_FILE_READ, "Reading the file failed."},
        {MCIERR_FILE_WRITE, "Writing the file failed."}};
    for (auto& [k, s] : kTexts) if (k == e) return s;
    return {};
}
}  // namespace mm::mci
