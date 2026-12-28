// Media Control Interface, core: open devices, commands, notifications, waiting and the exported functions.
// Devices are the built-in ones or drivers in guest code (any other entry in [mci] of SYSTEM.INI).
#include <algorithm>
#include <set>

#include "ext/mm_mci.h"

namespace mm {
namespace mci {
namespace {
std::map<u16, std::shared_ptr<Device>> g_devices;

u32 userCall(u16 ordinal, const api::Args& a) {
    FarPtr p = api::lookup("USER", ordinal);
    return p ? api::callFar(p, a, {.ax = 0, .setDS = false}) : 0;
}
bool postNotify(HWND16 h, u16 id, u16 code) {
    return user::wnd(h) && user::postMsg(h, MM_MCINOTIFY, code, id);
}

// ==== drivers in guest code =======================================================================
class GuestDriver : public Driver {
public:
    explicit GuestDriver(u16 h) : h_(h) { static u32 n = 0; tag_ = ++n; }
    void close() override {
        awaitDriverTasks(tag_);
        userCall(253, api::Args().w(h_).d(0).d(0));                                                   // CloseDriver
    }
    u32 command(u16 msg, u32 flags, FarPtr parms) override {
        struct Tag { u32 before; explicit Tag(u32 t) : before(setDriverTag(t)) {} ~Tag() { setDriverTag(before); } } tag(tag_);
        return userCall(251, api::Args().w(h_).w(msg).d(flags).p(parms));                             // SendDriverMessage
    }
private:
    u16 h_;
    u32 tag_ = 0;
};
bool isNative(const Device& d) { return !d.hdrvr; }

std::string iniValue(const std::string& type) { return kernel::profileString("mci", type, "", "SYSTEM.INI"); }
std::string driverFile(const std::string& type) {  // lower case, without path and parameters
    std::string v = iniValue(type);
    v = v.substr(0, v.find(' '));
    if (size_t s = v.find_last_of("\\/:"); s != std::string::npos) v = v.substr(s + 1);
    for (char& c : v) c = char(text::lower(u8(c)));
    return v;
}

u32 openGuestDriver(Device& d, const OpenRequest& r) {
    std::string value = iniValue(d.type);
    const size_t blank = value.find(' ');
    const std::string params = blank == std::string::npos ? "" : value.substr(blank + 1);
    api::Scratch key(d.type), section("mci"), parStr(params), open(10u);
    mem::wr16(open, d.id);                          // MCI_OPEN_DRIVER_PARMS
    mem::wrFar(open.ptr(2), parStr);
    mem::wr16(open.ptr(6), MCI_NO_COMMAND_TABLE);
    const u16 h = u16(userCall(252, api::Args().p(key).p(section).p(open)));                          // OpenDriver
    if (!h) return MCIERR_CANNOT_LOAD_DRIVER;
    d.hdrvr = h;
    d.drv = std::make_shared<GuestDriver>(h);
    d.module = u16(userCall(254, api::Args().w(h)));                                                  // GetDriverModuleHandle
    d.commandTable = mem::rd16(open.ptr(6));
    if (u16 t = mem::rd16(open.ptr(8))) d.devType = t;
    api::Scratch own(28u);
    api::Scratch element(r.element.value_or("")), alias(r.alias.value_or(""));
    FarPtr parms = r.parms;
    if (!parms) parms = own;
    mem::wr16(parms + 4, d.id);
    u32 flags = r.flags;
    if (r.element && !(flags & MCI_OPEN_ELEMENT)) { mem::wrFar(parms + 12, element); flags |= MCI_OPEN_ELEMENT; }
    const u32 e = d.drv->command(MCI_OPEN_DRIVER, flags, parms);
    if (lo16(e)) {
        if (d.commandTable != MCI_NO_COMMAND_TABLE) freeCommandTable(d.commandTable);
        return lo16(e);
    }
    return 0;
}

// ==== waiting =====================================================================================
bool breakPressed(const Device& d) {
    if (!d.breakKey) return false;
    if (d.breakWnd && user::activeWindow() != d.breakWnd) return false;
    // GetAsyncKeyState also reports a key that has been released since the last question.
    return userCall(249, api::Args().w(d.breakKey)) & 0x8001;
}
u16 yieldFor(const std::shared_ptr<Device>& d) {   // non-zero: stop waiting
    if (d->yieldProc) {
        if (!mem::valid(d->yieldProc)) { d->yieldProc = {}; return 0; }
        return u16(api::callFar(d->yieldProc, api::Args().w(d->id).d(d->yieldData), {.ax = sched::cur()->hInst}));
    }
    return breakPressed(*d);
}
void waitFor(const std::shared_ptr<Device>& d) {
    struct Waiting { Device& d; explicit Waiting(Device& x) : d(x) { d.waiting = true; } ~Waiting() { d.waiting = false; } } waiting(*d);
    while (!d->closed && d->drv->running()) {
        if (yieldFor(d)) break;
        if (d->closed || !d->drv->running()) break;
        sched::wait(Clock::now() + std::chrono::milliseconds(d->yieldProc ? 10 : 40));
    }
}

void settle(Device& d, u16 code) {                 // ends the pending notification
    if (!d.notifyPending) return;
    d.notifyPending = false;
    postNotify(d.notifyWnd, d.id, code);
}

void dropDevice(const std::shared_ptr<Device>& d) {
    d->closed = true;
    g_devices.erase(d->id);
    if (auto drv = std::exchange(d->drv, nullptr)) drv->close();
}

u32 closeDevice(const std::shared_ptr<Device>& d, u32 flags, FarPtr parms) {
    if (d->closed) return MCIERR_INVALID_DEVICE_ID;
    settle(*d, MCI_NOTIFY_ABORTED);
    u32 e = 0;
    if (!isNative(*d)) {
        api::Scratch own(4u);
        e = lo16(d->drv->command(MCI_CLOSE_DRIVER, flags, parms ? parms : FarPtr(own)));
        if (e && flags) return e;
        if (d->commandTable != MCI_NO_COMMAND_TABLE) freeCommandTable(d->commandTable);
        flags &= ~u32(MCI_NOTIFY);
    }
    LOG("mci", "device %d (%s) closed", d->id, d->name.c_str());
    dropDevice(d);
    if (flags & MCI_NOTIFY) postNotify(mem::rd16(parms), d->id, MCI_NOTIFY_SUCCESSFUL);
    return 0;
}

// Size of the parameter block that a command must have, given its flags.
u32 blockSize(u16 msg, u32 flags) {
    switch (msg) {
    case MCI_PLAY: case MCI_RECORD: case MCI_DELETE: return flags & (MCI_FROM | MCI_TO) ? 12 : 0;
    case MCI_SEEK: return flags & MCI_TO ? 8 : 0;
    case MCI_STATUS: return 16;
    case MCI_INFO: case MCI_GETDEVCAPS: case MCI_BREAK: return 12;
    case MCI_SET: return flags & (MCI_SET_TIME_FORMAT | MCI_SET_AUDIO) ? 12 : 0;
    case MCI_SAVE: case MCI_LOAD: return flags & MCI_SAVE_FILE ? 8 : 0;
    }
    return 0;
}

u32 deviceCommand(const std::shared_ptr<Device>& d, u16 msg, u32 flags, FarPtr parms) {
    if (msg == MCI_CLOSE) return closeDevice(d, flags, parms);
    if (msg == MCI_BREAK) {
        if (flags & MCI_BREAK_OFF) d->breakKey = 0;
        else if (flags & MCI_BREAK_KEY) {
            d->breakKey = mem::rd16(parms + 4);
            d->breakWnd = flags & MCI_BREAK_HWND ? mem::rd16(parms + 8) : u16(0);
        } else return MCIERR_MISSING_PARAMETER;
        if (flags & MCI_NOTIFY) postNotify(mem::rd16(parms), d->id, MCI_NOTIFY_SUCCESSFUL);
        return 0;
    }
    if (!isNative(*d)) return d->drv->command(msg, flags, parms);
    const u32 r = d->drv->command(msg, flags, parms);
    if (lo16(r) || d->closed) return r;
    const bool lasting = (msg == MCI_PLAY || msg == MCI_RECORD) && d->drv->running();
    if (lasting && (flags & MCI_WAIT)) waitFor(d);
    if (flags & MCI_NOTIFY) {
        const HWND16 h = mem::rd16(parms);
        if (d->closed) return r;
        settle(*d, MCI_NOTIFY_SUPERSEDED);
        if (lasting && d->drv->running()) {
            d->notifyPending = true;
            d->notifyWnd = h;
        } else {
            postNotify(h, d->id, MCI_NOTIFY_SUCCESSFUL);
        }
    }
    return r;
}

// ==== commands without a device ===================================================================
std::string guestStr(FarPtr p) { return p && mem::valid(p) ? mem::str(p) : std::string(); }

u32 openCommand(u32 flags, FarPtr p) {
    if (!p || !mem::valid(p, 20, true)) return MCIERR_NULL_PARAMETER_BLOCK;
    OpenRequest r;
    r.flags = flags;
    r.parms = p;
    std::string element;
    if (flags & MCI_OPEN_ELEMENT_ID) { r.elementId = mem::rd32(p + 12); r.element = ""; }
    else if (flags & MCI_OPEN_ELEMENT) {
        const FarPtr e = mem::rdFar(p + 12);
        if (e && !mem::valid(e)) return MCIERR_FILENAME_REQUIRED;
        r.element = guestStr(e);
    }
    if (flags & MCI_OPEN_TYPE) {
        const u32 t = mem::rd32(p + 8);
        if (flags & MCI_OPEN_TYPE_ID) {
            r.type = typeName(lo16(t));
            if (r.type.empty()) return MCIERR_INVALID_DEVICE_NAME;
            if (hi16(t)) r.type += std::to_string(hi16(t));
        } else {
            r.type = guestStr(FarPtr(t));
            if (r.type.empty()) return MCIERR_INVALID_DEVICE_NAME;
        }
    } else if (r.element && !r.element->empty()) {
        r.type = typeForFile(*r.element);
        if (r.type.empty()) return MCIERR_EXTENSION_NOT_FOUND;
    } else {
        return MCIERR_MISSING_PARAMETER;
    }
    if (flags & MCI_OPEN_ALIAS) r.alias = guestStr(mem::rdFar(p + 16));
    u16 id = 0;
    if (u32 e = openDevice(r, id)) return e;
    mem::wr16(p + 4, id);
    mem::wr16(p + 6, 0);
    if ((flags & MCI_NOTIFY) && device(id) && isNative(*device(id))) postNotify(mem::rd16(p), id, MCI_NOTIFY_SUCCESSFUL);
    return MCI_INTEGER_RETURNED;
}

u32 sysInfo(u16 id, u32 flags, FarPtr p) {
    if (!p || !mem::valid(p, 20, true)) return MCIERR_NULL_PARAMETER_BLOCK;
    const FarPtr ret = mem::rdFar(p + 4);
    const u32 size = mem::rd32(p + 8), number = mem::rd32(p + 12);
    const u16 type = mem::rd16(p + 16);
    auto putString = [&](const std::string& s) -> u32 {
        if (!size || !mem::valid(ret, u32(std::min<size_t>(size, s.size() + 1)), true)) return MCIERR_PARAM_OVERFLOW;
        mem::putStr(ret, s, size);
        return s.size() + 1 > size ? u32(MCIERR_PARAM_OVERFLOW) : 0u;
    };
    if (flags & MCI_SYSINFO_INSTALLNAME) {
        if (id == u16(MCI_ALL_DEVICE_ID)) return MCIERR_CANNOT_USE_ALL;
        Device* d = device(id);
        return d ? putString(d->type) : u32(MCIERR_INVALID_DEVICE_ID);
    }
    std::vector<std::string> names;
    auto matches = [&](u16 t) { return type == u16(MCI_ALL_DEVICE_ID) || !type || t == type; };
    if (flags & MCI_SYSINFO_OPEN) {
        for (Device* d : devicesOf(sched::cur())) if (matches(d->devType)) names.push_back(d->name);
    } else {
        for (auto& [n, t] : installedTypes()) if (matches(t)) names.push_back(n);
    }
    if (flags & MCI_SYSINFO_QUANTITY) {
        if (size < 4 || !mem::valid(ret, 4, true)) return MCIERR_PARAM_OVERFLOW;
        mem::wr32(ret, u32(names.size()));
        return MCI_INTEGER_RETURNED;
    }
    if (flags & MCI_SYSINFO_NAME) {
        if (number < 1 || number > names.size()) return MCIERR_OUTOFRANGE;
        return putString(names[number - 1]);
    }
    return MCIERR_MISSING_PARAMETER;
}

u32 soundCommand(u32 flags, FarPtr p) {
    std::string name = "SystemDefault";
    if (flags & MCI_SOUND_NAME) {
        if (!p || !mem::valid(p, 8)) return MCIERR_NULL_PARAMETER_BLOCK;
        name = guestStr(mem::rdFar(p + 4));
    }
    if (!playSound(name, flags & MCI_WAIT ? SND_SYNC : SND_ASYNC)) return MCIERR_HARDWARE;
    if ((flags & MCI_NOTIFY) && p && mem::valid(p, 4)) postNotify(mem::rd16(p), 0, MCI_NOTIFY_SUCCESSFUL);
    return 0;
}
}  // namespace

// ==== shared with the other files =================================================================
Device* device(u16 id) {
    auto it = g_devices.find(id);
    return it == g_devices.end() ? nullptr : it->second.get();
}
Device* findDevice(std::string_view name) {
    for (auto& [id, d] : g_devices) if (d->creator == sched::cur() && !text::icmp(d->name, name)) return d.get();
    return nullptr;
}
std::vector<Device*> devicesOf(Task* t) {
    std::vector<Device*> v;
    for (auto& [id, d] : g_devices) if (d->creator == t) v.push_back(d.get());
    return v;
}
void finished(u16 id, bool ok) {
    auto it = g_devices.find(id);
    if (it == g_devices.end()) return;
    std::shared_ptr<Device> d = it->second;
    settle(*d, ok ? MCI_NOTIFY_SUCCESSFUL : MCI_NOTIFY_FAILURE);
    if (d->autoOpened && !d->waiting) closeDevice(d, 0, {});
}
void interrupted(u16 id) { if (Device* d = device(id)) settle(*d, MCI_NOTIFY_ABORTED); }
void requestPoll(Task* owner, u16 id) {
    post(owner, [id] {
        auto it = g_devices.find(id);
        if (it == g_devices.end()) return;
        std::shared_ptr<Device> d = it->second;     // poll may close the device
        std::shared_ptr<Driver> drv = d->drv;
        if (drv) drv->poll();
    });
}

// The type names are the texts with the numbers of the MCI_DEVTYPE_ constants.
std::string typeName(u16 code) {
    return code >= MCI_DEVTYPE_FIRST && code <= MCI_DEVTYPE_LAST ? resourceString(code) : std::string();
}
u16 typeCode(std::string_view name) {
    size_t n = name.size();
    while (n && name[n - 1] >= '0' && name[n - 1] <= '9') n--;
    for (u16 t = MCI_DEVTYPE_FIRST; t <= MCI_DEVTYPE_LAST; t++) if (!text::icmp(name.substr(0, n), typeName(t))) return t;
    return 0;
}
std::vector<std::pair<std::string, u16>> installedTypes() {
    std::vector<std::pair<std::string, u16>> v;
    // GetPrivateProfileString without a key lists the keys.
    api::Scratch section("mci"), empty(""), file("SYSTEM.INI"), buf(2048u);
    FarPtr f = api::lookup("KERNEL", u16(128));
    if (!f) return v;
    const u16 n = u16(api::callFar(f, api::Args().p(section).d(0).p(empty).p(buf).w(2048).p(file), {.ax = 0, .setDS = false}));
    for (u16 at = 0; at < n;) {
        std::string s = mem::str(buf.ptr(at));
        if (s.empty()) break;
        at = u16(at + s.size() + 1);
        if (!iniValue(s).empty()) v.emplace_back(s, typeCode(s));
    }
    return v;
}
bool installed(const std::string& type) {
    return !type.empty() && type.find_first_of(".\\/:!=[]") == std::string::npos && !iniValue(type).empty();
}
std::string typeForFile(const std::string& name) {
    const size_t dot = name.rfind('.'), slash = name.find_last_of("\\/:");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
    std::string v = kernel::profileString("mci extensions", name.substr(dot + 1), "");
    while (!v.empty() && u8(v.back()) <= ' ') v.pop_back();
    return v;
}

u32 openDevice(const OpenRequest& r, u16& id) {
    if (!installed(r.type)) return MCIERR_INVALID_DEVICE_NAME;
    const std::string name = r.alias ? *r.alias : r.element && !r.element->empty() ? *r.element : r.type;
    if (!text::icmp(name, "all")) return MCIERR_INVALID_DEVICE_NAME;
    if (r.alias && r.alias->empty()) return MCIERR_MISSING_STRING_ARGUMENT;
    if (findDevice(name)) return r.alias ? MCIERR_DUPLICATE_ALIAS : MCIERR_DEVICE_OPEN;
    auto d = std::make_shared<Device>();
    for (id = 1; g_devices.count(id); id++) {}
    d->id = id;
    d->creator = sched::cur();
    d->name = name;
    d->type = r.type;
    d->element = r.element.value_or("");
    d->elementId = r.elementId;
    d->devType = typeCode(r.type);
    g_devices[id] = d;                             // the driver may ask about it while it opens
    u32 e = 0;
    const std::string* element = r.element ? &*r.element : nullptr;
    const std::string file = driverFile(r.type);
    if (file == "mciwave.drv") {
        d->devType = MCI_DEVTYPE_WAVEFORM_AUDIO;
        d->drv = newWaveDevice(id, element, e);
    } else if (file == "mciseq.drv") {
        d->devType = MCI_DEVTYPE_SEQUENCER;
        d->drv = newSequencer(id, element, e);
    } else if (file == "mcicda.drv") {
        d->devType = MCI_DEVTYPE_CD_AUDIO;
        d->drv = newCdDevice(id, element, e);
    } else {
        e = openGuestDriver(*d, r);
    }
    if (!e && !d->drv) e = MCIERR_CANNOT_LOAD_DRIVER;
    if (e) {
        dropDevice(d);
        LOG("mci", "open %s (%s): error %u", name.c_str(), r.type.c_str(), e);
        return e;
    }
    LOG("mci", "open %s (%s) -> device %d", name.c_str(), r.type.c_str(), id);
    return 0;
}

u32 sendCommand(u16 id, u16 msg, u32 flags, FarPtr parms) {
    if (parms && !mem::valid(parms, 4, true)) return MCIERR_NULL_PARAMETER_BLOCK;
    if (!parms && (flags & MCI_NOTIFY)) return MCIERR_NULL_PARAMETER_BLOCK;
    switch (msg) {
    case MCI_OPEN: return openCommand(flags, parms);
    case MCI_SYSINFO: return sysInfo(id, flags, parms);
    case MCI_SOUND: return soundCommand(flags, parms);
    case MCI_OPEN_DRIVER: case MCI_CLOSE_DRIVER: return MCIERR_UNRECOGNIZED_COMMAND;
    }
    if (const u32 n = blockSize(msg, flags); n && (!parms || !mem::valid(parms, n, true))) return MCIERR_NULL_PARAMETER_BLOCK;
    if (id != u16(MCI_ALL_DEVICE_ID)) {
        auto it = g_devices.find(id);
        if (it == g_devices.end()) return MCIERR_INVALID_DEVICE_ID;
        return deviceCommand(std::shared_ptr<Device>(it->second), msg, flags, parms);
    }
    if (msg == MCI_STATUS || msg == MCI_INFO || msg == MCI_GETDEVCAPS || msg >= MCI_USER_MESSAGES) return MCIERR_CANNOT_USE_ALL;
    std::vector<std::shared_ptr<Device>> all;
    for (auto& [i, d] : g_devices) if (d->creator == sched::cur()) all.push_back(d);
    std::set<u32> errors;
    for (auto& d : all) if (!d->closed) if (const u32 e = lo16(deviceCommand(d, msg, flags, parms))) errors.insert(e);
    return errors.empty() ? 0 : errors.size() == 1 ? *errors.begin() : u32(MCIERR_MULTIPLE);
}

// ==== the common part of the players ==============================================================
std::optional<Player::Pos> Player::checked(u32 v) const {
    auto p = fromTime(v);
    if (!p || *p < 0) return {};
    const Pos end = length();
    if (*p <= end) return p;
    // The end of the medium need not be a multiple of the time unit.
    auto last = fromTime(toTime(end).v);
    return last && *p <= *last ? std::optional<Pos>(end) : std::nullopt;
}

u32 Player::command(u16 msg, u32 flags, FarPtr p) {
    auto answer = [&](const Value& v) { mem::wr32(p + 4, v.v); return v.kind; };
    switch (msg) {
    case MCI_PLAY: {
        if (u32 e = ready()) return e;
        std::optional<Pos> from, to;
        if (flags & MCI_FROM && !(from = checked(mem::rd32(p + 4)))) return MCIERR_OUTOFRANGE;
        if (flags & MCI_TO && !(to = checked(mem::rd32(p + 8)))) return MCIERR_OUTOFRANGE;
        if (to && *to < (from ? *from : position())) return MCIERR_OUTOFRANGE;
        return play(from, to, flags, p);
    }
    case MCI_SEEK: {
        if (u32 e = ready()) return e;
        const int n = !!(flags & MCI_TO) + !!(flags & MCI_SEEK_TO_START) + !!(flags & MCI_SEEK_TO_END);
        if (n != 1) return n ? MCIERR_FLAGS_NOT_COMPATIBLE : MCIERR_MISSING_PARAMETER;
        std::optional<Pos> to = flags & MCI_TO ? checked(mem::rd32(p + 4)) : flags & MCI_SEEK_TO_START ? Pos(0) : length();
        return to ? seek(*to) : u32(MCIERR_OUTOFRANGE);
    }
    case MCI_STOP: return stop();
    case MCI_PAUSE: return pause();
    case MCI_RESUME: return resume();
    case MCI_STATUS: {
        if (!(flags & MCI_STATUS_ITEM)) return MCIERR_MISSING_PARAMETER;
        const u32 item = mem::rd32(p + 8);
        int track = 0;
        if (flags & MCI_TRACK) {
            if (u32 e = ready()) return e;
            const u32 t = mem::rd32(p + 12);
            if (t < 1 || t > u32(tracks())) return MCIERR_OUTOFRANGE;
            track = int(t);
        }
        switch (item) {
        case MCI_STATUS_LENGTH:
            if (u32 e = ready()) return e;
            return answer(lengthToTime(track ? trackLength(track) : length()));
        case MCI_STATUS_POSITION:
            if (u32 e = ready()) return e;
            if ((flags & MCI_STATUS_START) && track) return MCIERR_FLAGS_NOT_COMPATIBLE;
            return answer(toTime(track ? trackStart(track) : flags & MCI_STATUS_START ? 0 : position()));
        case MCI_STATUS_NUMBER_OF_TRACKS:
            if (u32 e = ready()) return e;
            return answer({u32(tracks())});
        case MCI_STATUS_CURRENT_TRACK:
            if (u32 e = ready()) return e;
            return answer({u32(trackAt(position()))});
        case MCI_STATUS_MODE: { const u16 m = mode(); return answer(named(m, m)); }
        case MCI_STATUS_MEDIA_PRESENT: return answer(flagValue(!ready()));
        case MCI_STATUS_READY: return answer(flagValue(!ready()));
        case MCI_STATUS_TIME_FORMAT:
            if (format_ == MCI_SEQ_FORMAT_SONGPTR) return answer(named(u16(format_), MCI_SEQ_FORMAT_SONGPTR_S));
            return answer(named(u16(format_), u16(MCI_FORMAT_RETURN_BASE + format_)));
        }
        Value v;
        if (u32 e = status(item, flags, v)) return e;
        return answer(v);
    }
    case MCI_GETDEVCAPS: {
        if (!(flags & MCI_GETDEVCAPS_ITEM)) return MCIERR_MISSING_PARAMETER;
        const u32 item = mem::rd32(p + 8);
        const auto v = capability(item);
        if (!v) return MCIERR_UNSUPPORTED_FUNCTION;
        if (item == MCI_GETDEVCAPS_DEVICE_TYPE) return answer(named(u16(*v), u16(*v)));
        return answer(item < 0x4000 ? flagValue(*v) : Value{*v});
    }
    case MCI_SET: {
        bool known = false;
        if (flags & MCI_SET_TIME_FORMAT) {
            const u32 f = mem::rd32(p + 4);
            if (!acceptsFormat(f)) return MCIERR_BAD_TIME_FORMAT;
            format_ = f;
            known = true;
        }
        if (flags & MCI_SET_AUDIO) {
            const bool on = flags & MCI_SET_ON, off = flags & MCI_SET_OFF;
            if (on == off) return on ? MCIERR_FLAGS_NOT_COMPATIBLE : MCIERR_MISSING_PARAMETER;
            const u32 channel = mem::rd32(p + 8);
            if (channel > MCI_SET_AUDIO_RIGHT) return MCIERR_OUTOFRANGE;
            if (u32 e = setAudio(channel, on)) return e;
            known = true;
        }
        if (flags & MCI_SET_VIDEO) return MCIERR_UNSUPPORTED_FUNCTION;
        if (flags & (MCI_SET_DOOR_OPEN | MCI_SET_DOOR_CLOSED)) {
            if (u32 e = setDoor(flags & MCI_SET_DOOR_OPEN)) return e;
            known = true;
        }
        if (u32 e = set(flags, p, known)) return e;
        return known ? 0u : MCIERR_MISSING_PARAMETER;
    }
    case MCI_INFO: {
        const u32 what = flags & (MCI_INFO_PRODUCT | MCI_INFO_FILE);
        if (!what) return MCIERR_MISSING_PARAMETER;
        if (what == (MCI_INFO_PRODUCT | MCI_INFO_FILE)) return MCIERR_FLAGS_NOT_COMPATIBLE;
        const std::string s = info(what);
        const FarPtr ret = mem::rdFar(p + 4);
        const u32 size = mem::rd32(p + 8);
        if (!size || !mem::valid(ret, u32(std::min<size_t>(size, s.size() + 1)), true)) return MCIERR_PARAM_OVERFLOW;
        const size_t n = mem::putStr(ret, s, size);
        mem::wr32(p + 8, u32(n));
        return n < s.size() ? u32(MCIERR_PARAM_OVERFLOW) : 0u;
    }
    }
    return other(msg, flags, p);
}

// ==== exported functions ==========================================================================
namespace {
u32 mciSendCommand(u16 id, u16 msg, u32 flags, u32 parms) {
    const u32 r = sendCommand(id, msg, flags, FarPtr(parms));
    const u16 e = lo16(r);
    if (e) {
        LOG("mci", "command %03x to device %d, flags %x: error %u", msg, id, flags, e);
        return e >= MCIERR_CUSTOM_DRIVER_BASE ? make32(e, id) : e;
    }
    // The high word of the value is the number of its text; only command strings need that.
    if ((r & MCI_RESOURCE_RETURNED) && parms && mem::valid(FarPtr(parms) + 4, 4, true)) mem::wr16(FarPtr(parms) + 6, 0);
    return 0;
}
u32 mciSendString(FarPtr cmd, FarPtr ret, u16 size, HWND16 callback) {
    if (ret && size && mem::valid(ret, 1, true)) mem::wr8(ret, 0);
    else size = 0;
    if (!cmd || !mem::valid(cmd)) return MCIERR_MISSING_COMMAND_STRING;
    const std::string s = mem::str(cmd);
    std::string answer;
    u32 e = sendString(s, answer, callback, size);
    LOG("mci", "\"%s\" -> %u \"%s\"", s.c_str(), lo16(e), answer.c_str());
    if (size && (!e || lo16(e) == MCIERR_PARAM_OVERFLOW)) {
        const u32 n = u32(std::min<size_t>(size, answer.size() + 1));
        if (!mem::valid(ret, n, true)) return MCIERR_PARAM_OVERFLOW;
        mem::putStr(ret, answer, size);
        if (answer.size() + 1 > size) e = MCIERR_PARAM_OVERFLOW;
    }
    return e;
}
u16 mciGetDeviceID(FarPtr name) {
    if (!name || !mem::valid(name)) return 0;
    const std::string s = mem::str(name);
    if (!text::icmp(s, "all")) return u16(MCI_ALL_DEVICE_ID);
    Device* d = findDevice(s);
    return d ? d->id : 0;
}
u16 mciGetDeviceIDFromElementID(u32 element, FarPtr type) {
    if (!type || !mem::valid(type)) return 0;
    const std::string t = mem::str(type);
    for (Device* d : devicesOf(sched::cur())) if (d->elementId == element && element && !text::icmp(d->type, t)) return d->id;
    return 0;
}
u16 mciParseCommand(u16, FarPtr, FarPtr, FarPtr, FarPtr) { return MCIERR_PARSER_INTERNAL; }      // not callable in Windows either
u16 mciLoadCommandResource(u16 inst, FarPtr name, u16 type) {
    if (!name || (name.sel() && !mem::valid(name))) return MCI_NO_COMMAND_TABLE;
    return loadCommandTable(inst, ResId::fromGuest(name), type);
}
u16 mciFreeCommandResource(u16 index) { return freeCommandTable(index); }
u16 mciGetErrorString(u32 error, FarPtr buf, u16 size) {
    std::string s;
    if (hi16(error) && lo16(error) >= MCIERR_CUSTOM_DRIVER_BASE) {
        if (Device* d = device(hi16(error)); d && d->module) s = kernel::loadString(d->module, lo16(error));
    } else {
        s = mciErrorText(lo16(error));
        if (s.empty()) s = errorText(lo16(error));
    }
    const bool known = !s.empty();
    if (!known) s = "This error is not known.";
    if (!size || !mem::valid(buf, u32(std::min<size_t>(size, s.size() + 1)), true)) return 0;
    mem::putStr(buf, s, size);
    return known;
}
u16 mciSetDriverData(u16 id, u32 v) {
    Device* d = device(id);
    if (d) d->driverData = v;
    return d != nullptr;
}
u32 mciGetDriverData(u16 id) { Device* d = device(id); return d ? d->driverData : 0; }
u16 mciDriverYield(u16 id) {
    auto it = g_devices.find(id);
    if (it == g_devices.end()) return 0;
    std::shared_ptr<Device> d = it->second;
    const u16 r = yieldFor(d);
    if (!r) sched::wait(Clock::now() + std::chrono::milliseconds(5));
    return r;
}
u16 mciDriverNotify(HWND16 h, u16 id, u16 status) {
    // Drivers in guest code report the end of an operation here.
    auto it = g_devices.find(id);
    if (it != g_devices.end() && it->second->autoOpened) {
        post(it->second->creator, [id] {
            auto i = g_devices.find(id);
            if (i != g_devices.end() && i->second->autoOpened) closeDevice(std::shared_ptr<Device>(i->second), 0, {});
        });
    }
    return postNotify(h, id, status);
}
u16 mciExecute(FarPtr cmd) {
    std::string answer;
    const u32 e = cmd && mem::valid(cmd) ? sendString(mem::str(cmd), answer, 0, 0) : u32(MCIERR_MISSING_COMMAND_STRING);
    if (!lo16(e)) return 1;
    std::string s = mciErrorText(lo16(e));
    if (s.empty()) s = "MCI error " + std::to_string(lo16(e)) + ".";
    user::messageBox(0, s, mem::valid(cmd) ? mem::str(cmd, 80) : "MCI", MB_OK | MB_ICONEXCLAMATION);
    return 0;
}
u16 mciSetYieldProc(u16 id, FarPtr proc, u32 data) {
    Device* d = device(id);
    if (!d || (proc && !mem::valid(proc))) return 0;
    d->yieldProc = proc;
    d->yieldData = proc ? data : 0;
    return 1;
}
FarPtr mciGetYieldProc(u16 id, FarPtr data) {
    Device* d = device(id);
    if (!d) return {};
    if (data && mem::valid(data, 4, true)) mem::wr32(data, d->yieldData);
    return d->yieldProc;
}
u16 mciGetCreatorTask(u16 id) { Device* d = device(id); return d && d->creator ? d->creator->h : 0; }
}  // namespace
}  // namespace mci

void mciTaskExit(Task& t) {
    std::vector<std::shared_ptr<mci::Device>> v;
    for (auto& [id, d] : mci::g_devices) if (d->creator == &t) v.push_back(d);
    for (auto& d : v) {
        if (!d->closed) sched::cleanupStep("the end of an MCI device", [&] { mci::closeDevice(d, 0, {}); });
        if (!d->closed) sched::cleanupStep("the end of an MCI device", [&] { mci::dropDevice(d); });
    }
}

void registerMciApi(api::ModuleDef& m) {
    using namespace mci;
    m.fn(701, "MCISENDCOMMAND", &mciSendCommand);
    m.fn(702, "MCISENDSTRING", &mciSendString);
    m.fn(703, "MCIGETDEVICEID", &mciGetDeviceID);
    m.fn(704, "MCIPARSECOMMAND", &mciParseCommand);
    m.fn(705, "MCILOADCOMMANDRESOURCE", &mciLoadCommandResource);
    m.fn(706, "MCIGETERRORSTRING", &mciGetErrorString);
    m.fn(707, "MCISETDRIVERDATA", &mciSetDriverData);
    m.fn(708, "MCIGETDRIVERDATA", &mciGetDriverData);
    m.fn(710, "MCIDRIVERYIELD", &mciDriverYield);
    m.fn(711, "MCIDRIVERNOTIFY", &mciDriverNotify);
    m.fn(712, "MCIEXECUTE", &mciExecute);
    m.fn(713, "MCIFREECOMMANDRESOURCE", &mciFreeCommandResource);
    m.fn(714, "MCISETYIELDPROC", &mciSetYieldProc);
    m.fn(715, "MCIGETDEVICEIDFROMELEMENTID", &mciGetDeviceIDFromElementID);
    m.fn(716, "MCIGETYIELDPROC", &mciGetYieldProc);
    m.fn(717, "MCIGETCREATORTASK", &mciGetCreatorTask);
}
}  // namespace mm
