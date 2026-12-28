// MMSYSTEM: registration, sndPlaySound, timers, joysticks, auxiliary devices, tasks and the small services
// for device drivers. Waveform audio, MIDI, file I/O and MCI live in their own files (see mm_guest.h).
#include <algorithm>
#include <cstdlib>
#include <thread>

#include "ext/ext.h"
#include "ext/mm_guest.h"

namespace mm {
namespace {
using std::chrono::milliseconds;

u32 callExport(const char* module, u16 ordinal, const api::Args& a) {
    FarPtr p = api::lookup(module, ordinal);
    return p ? api::callFar(p, a, {.ax = 0, .setDS = false}) : 0;
}

// ==== error texts =================================================================================
struct ErrorText { u16 code; const char* text; };
constexpr ErrorText kErrors[] = {
    {MMSYSERR_NOERROR, "Done."},
    {MMSYSERR_ERROR, "Something failed outside this program."},
    {MMSYSERR_BADDEVICEID, "There is no device with this number."},
    {MMSYSERR_NOTENABLED, "The device did not start. May this app use it?"},
    {MMSYSERR_ALLOCATED, "Another program is using this device."},
    {MMSYSERR_INVALHANDLE, "The program named a device that is not open."},
    {MMSYSERR_NODRIVER, "This Mac has no such device."},
    {MMSYSERR_NOMEM, "Memory has run out."},
    {MMSYSERR_NOTSUPPORTED, "This device cannot do that."},
    {MMSYSERR_BADERRNUM, "Unknown error number."},
    {MMSYSERR_INVALFLAG, "The program asked with an unknown option."},
    {MMSYSERR_INVALPARAM, "The program asked for something impossible."},
    {WAVERR_BADFORMAT, "The device does not know this sound format."},
    {WAVERR_STILLPLAYING, "There is still sound waiting to be played."},
    {WAVERR_UNPREPARED, "The program did not prepare its sound data."},
    {WAVERR_SYNC, "While this device plays, programs have to wait for it."},
    {MIDIERR_UNPREPARED, "The program did not prepare its MIDI data."},
    {MIDIERR_STILLPLAYING, "There is still music waiting to be played."},
    {MIDIERR_NOMAP, "The MIDI Mapper has no setup."},
    {MIDIERR_NOTREADY, "The MIDI port is still busy sending."},
    {MIDIERR_NODEVICE, "The MIDI Mapper points to a missing device."},
    {MIDIERR_INVALIDSETUP, "The setup of the MIDI Mapper is damaged."},
};

// ==== sndPlaySound ================================================================================
struct Sound {
    std::shared_ptr<PcmOut> out;
    Task* owner = nullptr;
    bool loop = false;
} g_sound;

bool soundBusy() { return g_sound.out && !g_sound.out->idle(); }

void soundDone() {                                 // frees the stream of a finished sound
    if (!g_sound.out) return;
    g_sound.out->takeDone();
    if (g_sound.out->idle()) g_sound.out.reset();
}

void startSound(const PcmFormat& f, std::vector<u8> pcm, u16 flags) {
    stopSound();
    Task* me = sched::cur();
    auto out = std::make_shared<PcmOut>(f, [me] { post(nullptr, soundDone); sched::wake(me); });
    g_sound = {out, me, (flags & SND_LOOP) && (flags & SND_ASYNC)};
    const PcmOut::Loop loop{g_sound.loop, g_sound.loop, 0xFFFFFFFFu};
    out->write(1, std::move(pcm), loop);
    if (flags & SND_ASYNC) return;
    while (g_sound.out == out) {
        sched::wait(Clock::now() + milliseconds(100));
        soundDone();
    }
}

std::string withoutBlanks(std::string s) {
    while (!s.empty() && u8(s.back()) <= ' ') s.pop_back();
    size_t i = 0;
    while (i < s.size() && u8(s[i]) <= ' ') i++;
    return s.substr(i);
}

// "SystemStart" and the like, from WIN.INI: "file,description".
std::string soundFor(const std::string& event) {
    std::string v = kernel::profileString("sounds", event, "");
    if (size_t c = v.find(','); c != std::string::npos) v.resize(c);
    return withoutBlanks(v);
}
std::optional<std::string> locateSound(std::string name) {
    if (name.empty()) return {};
    if (auto p = vfs::searchPath(name)) return p;
    const size_t dot = name.rfind('.'), slash = name.find_last_of("\\/:");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return vfs::searchPath(name + ".WAV");
    return {};
}
bool playFile(const std::string& name, u16 flags) {
    auto path = locateSound(name);
    std::vector<u8> image;
    if (!path || !vfs::readAll(*path, image)) return false;
    return playSoundImage(image.data(), image.size(), flags);
}
// The Mac has its own sounds for the standard events, in case the wave file for one is missing.
bool playSystemEvent(const std::string& name) {
    static constexpr std::pair<const char*, u16> kEvents[] = {
        {"SystemDefault", MB_OK}, {"SystemHand", MB_ICONHAND}, {"SystemQuestion", MB_ICONQUESTION},
        {"SystemExclamation", MB_ICONEXCLAMATION}, {"SystemAsterisk", MB_ICONASTERISK}};
    for (auto& [n, type] : kEvents) {
        if (text::icmp(name, n)) continue;
        // An entry without a file means that the user has chosen silence.
        if (kernel::profileString("sounds", name, "-") != "-" && soundFor(name).empty()) return false;
        if (!silent()) platform().beep(type);
        return true;
    }
    return false;
}

u16 sndPlaySound(FarPtr name, u16 flags) {
    if (flags & ~SND_VALID) flags &= SND_VALID;
    if (!name) {
        if ((flags & SND_NOSTOP) && soundBusy()) return 0;
        stopSound();
        return 1;
    }
    if (!mem::valid(name)) return 0;
    if (flags & SND_MEMORY) {
        if (!mem::valid(name, 12)) return 0;
        u32 len = mem::rd32(name + 4) + 8;
        const u8* p = nullptr;
        try {
            p = mem::hugePtr(name, len);
        } catch (GuestFault&) {
            // The size field promises more than there is: use the rest of the segment.
            len = mem::desc(name.sel()).limit + 1 - name.off();
            p = mem::ptr(name, len);
        }
        return playSoundImage(p, len, flags);
    }
    return playSound(mem::str(name), flags);
}

// An asynchronous sound outlives the program that started it in Windows. Here the process ends with the last
// program, so give a short sound the chance to finish.
void letSoundFinish() {
    if (silent()) return;
    auto out = g_sound.out;
    if (!out || g_sound.loop) return;
    for (int i = 0; i < 80 && !out->idle(); i++) {
        std::this_thread::sleep_for(milliseconds(40));
        out->takeDone();
    }
}

// ==== timers ======================================================================================
constexpr u16 kMinPeriod = 1, kMaxPeriod = 0xFFFF;
constexpr size_t kMaxTimers = 64;

struct TimerEvent {
    Task* owner = nullptr;
    FarPtr proc;
    u32 user = 0;
    u16 delay = 0;
    bool periodic = false;
    HINST16 ds = 0;
    int pending = 0;                               // ticks not delivered yet
    Clock::time_point due;
    Job job = 0;
    Busy busy;
};
std::map<u16, std::unique_ptr<TimerEvent>> g_timers;
u16 g_lastTimer = 0;

void timerDeliver(u16 id) {
    auto it = g_timers.find(id);
    if (it == g_timers.end()) return;
    TimerEvent& t = *it->second;
    const FarPtr proc = t.proc;
    const u32 user = t.user;
    const HINST16 ds = t.ds;
    if (t.pending > 0) t.pending--;
    if (!t.periodic) g_timers.erase(it);
    callGuest(proc, api::Args().w(id).w(0).d(user).d(0).d(0), ds);
}

// A tick is announced from the service thread; the bookkeeping happens in guest context, where the table
// may be used without locks. The deadline is computed from the previous one, so that the period is exact.
void timerSchedule(u16 id, TimerEvent& t) {
    Task* owner = t.owner;
    const auto due = t.due;
    t.job = at(due, [owner, id, due] {
        post(owner, [id, due] {
            auto it = g_timers.find(id);
            if (it == g_timers.end() || it->second->due != due) return;
            TimerEvent& e = *it->second;
            if (e.periodic) {
                const auto period = milliseconds(e.delay);
                const auto now = Clock::now();
                // Ticks missed during a short interruption are made up for, those of a long one are not.
                const int most = std::max(1, 250 / e.delay);
                int n = 0;
                do { e.due += period; n++; } while (e.due <= now && n < most);
                if (e.due <= now) e.due = now + period;
                e.pending = std::min(e.pending + n, most);
                timerSchedule(id, e);
                for (int i = 1; i < n; i++) post(e.owner, [id] { timerDeliver(id); });
            }
            timerDeliver(id);
        });
    });
}

u16 timeSetEvent(u16 delay, u16, FarPtr proc, u32 user, u16 flags) {
    if (delay < kMinPeriod || !proc || (flags & ~TIME_PERIODIC)) return 0;
    if (!mem::valid(proc) && !api::isHostEntry(proc)) return 0;
    if (g_timers.size() >= kMaxTimers) return 0;
    do g_lastTimer = u16(g_lastTimer % 0x7FFF + 1); while (g_timers.count(g_lastTimer));
    const u16 id = g_lastTimer;
    auto t = std::make_unique<TimerEvent>();
    t->owner = sched::cur();
    t->proc = proc;
    t->user = user;
    t->delay = delay;
    t->periodic = flags & TIME_PERIODIC;
    t->ds = sched::cur()->hInst;
    t->due = Clock::now() + milliseconds(delay);
    timerSchedule(id, *t);
    g_timers[id] = std::move(t);
    LOG("mmsys", "timer %d: %d ms, %s", id, delay, flags & TIME_PERIODIC ? "periodic" : "once");
    return id;
}
u16 timeKillEvent(u16 id) {
    auto it = g_timers.find(id);
    if (it == g_timers.end()) return TIMERR_NOCANDO;
    cancel(it->second->job);
    g_timers.erase(it);
    return TIMERR_NOERROR;
}
u32 timeGetTime() { return sched::ticks(); }
u16 timeGetSystemTime(FarPtr p, u16 size) {
    if (size < 6 || !mem::valid(p, 6, true)) return TIMERR_STRUCT;
    mem::wr16(p, TIME_MS);
    mem::wr32(p + 2, timeGetTime());
    return TIMERR_NOERROR;
}
u16 timeGetDevCaps(FarPtr p, u16 size) {
    if (size < 4 || !mem::valid(p, 4, true)) return TIMERR_STRUCT;
    mem::wr16(p, kMinPeriod);
    mem::wr16(p + 2, kMaxPeriod);
    return TIMERR_NOERROR;
}
// The resolution is always one millisecond, so the period only has to be plausible.
u16 timeBeginPeriod(u16 ms) { return ms < kMinPeriod ? TIMERR_NOCANDO : TIMERR_NOERROR; }
u16 timeEndPeriod(u16 ms) { return ms < kMinPeriod ? TIMERR_NOCANDO : TIMERR_NOERROR; }

// ==== joysticks ===================================================================================
constexpr u16 kJoyMoved[2] = {0x03A0, 0x03A1}, kJoyZMoved[2] = {0x03A2, 0x03A3};       // MM_JOY1MOVE ...
constexpr u16 kJoyDown[2] = {0x03B5, 0x03B6}, kJoyUp[2] = {0x03B7, 0x03B8};
constexpr u16 kJoyMinPeriod = 10, kJoyMaxPeriod = 1000;
struct JoyCapture { HWND16 hwnd = 0; Task* owner = nullptr; u16 period = 0; bool onlyChanges = false; JoyState last; u32 serial = 0; } g_joy[2];
u16 g_joyThreshold[2] = {0, 0};

u16 joyGetNumDevs() { return joyCount() ? 2 : 0; }
u16 checkJoy(u16 id) {
    if (!joyCount()) return MMSYSERR_NODRIVER;
    return id > JOYSTICKID2 ? JOYERR_PARMS : JOYERR_NOERROR;
}
u16 joyGetDevCaps(u16 id, FarPtr p, u16 size) {
    if (u16 e = checkJoy(id)) return e;
    Packer c;
    std::string name = joyState(id).name;
    c.w(MM_MICROSOFT).w(MM_PC_JOYSTICK).s(name.empty() ? "Game controller" : text::fromUtf8(name), MAXPNAMELEN);
    c.w(0).w(0xFFFF).w(0).w(0xFFFF).w(0).w(0xFFFF).w(4).w(kJoyMinPeriod).w(kJoyMaxPeriod);
    return putCaps(p, size, c.b) ? JOYERR_PARMS : JOYERR_NOERROR;
}
u16 joyGetPos(u16 id, FarPtr p) {
    if (u16 e = checkJoy(id)) return e;
    if (!mem::valid(p, 8, true)) return JOYERR_PARMS;
    JoyState s = joyState(id);
    if (!s.connected) return JOYERR_UNPLUGGED;
    mem::wr16(p, s.x);
    mem::wr16(p + 2, s.y);
    mem::wr16(p + 4, s.z);
    mem::wr16(p + 6, s.buttons);
    return JOYERR_NOERROR;
}
u16 joyGetThreshold(u16 id, FarPtr p) {
    if (u16 e = checkJoy(id)) return e;
    if (!mem::valid(p, 2, true)) return JOYERR_PARMS;
    mem::wr16(p, g_joyThreshold[id]);
    return JOYERR_NOERROR;
}
u16 joySetThreshold(u16 id, u16 v) {
    if (u16 e = checkJoy(id)) return e;
    g_joyThreshold[id] = v;
    return JOYERR_NOERROR;
}
void joyPoll(int id, u32 serial) {
    JoyCapture& j = g_joy[id];
    if (j.serial != serial || !j.hwnd) return;
    if (!user::wnd(j.hwnd)) { j.hwnd = 0; return; }
    JoyState s = joyState(id);
    auto far = [&](u16 a, u16 b) { return std::abs(int(a) - int(b)) > g_joyThreshold[id]; };
    const u16 changed = s.buttons ^ j.last.buttons;
    if (!j.onlyChanges || far(s.x, j.last.x) || far(s.y, j.last.y)) {
        user::postMsg(j.hwnd, kJoyMoved[id], s.buttons, make32(s.x, s.y));
        j.last.x = s.x;
        j.last.y = s.y;
    }
    if (!j.onlyChanges || far(s.z, j.last.z)) {
        user::postMsg(j.hwnd, kJoyZMoved[id], s.buttons, s.z);
        j.last.z = s.z;
    }
    if (const u16 down = changed & s.buttons) user::postMsg(j.hwnd, kJoyDown[id], u16(s.buttons | down << 8), make32(s.x, s.y));
    if (const u16 up = changed & ~s.buttons) user::postMsg(j.hwnd, kJoyUp[id], u16(s.buttons | up << 8), make32(s.x, s.y));
    j.last.buttons = s.buttons;
    at(Clock::now() + milliseconds(j.period), [owner = j.owner, id, serial] { post(owner, [id, serial] { joyPoll(id, serial); }); });
}
u16 joySetCapture(HWND16 h, u16 id, u16 period, u16 onlyChanges) {
    if (u16 e = checkJoy(id)) return e;
    if (!user::wnd(h) || period < kJoyMinPeriod || period > kJoyMaxPeriod) return JOYERR_PARMS;
    JoyState s = joyState(id);
    if (!s.connected) return JOYERR_UNPLUGGED;
    JoyCapture& j = g_joy[id];
    if (j.hwnd && user::wnd(j.hwnd)) return JOYERR_NOCANDO;
    j = {h, sched::cur(), period, onlyChanges != 0, s, j.serial + 1};
    post(j.owner, [id, serial = j.serial] { joyPoll(id, serial); });
    return JOYERR_NOERROR;
}
u16 joyReleaseCapture(u16 id) {
    if (u16 e = checkJoy(id)) return e;
    g_joy[id].hwnd = 0;
    g_joy[id].serial++;
    return JOYERR_NOERROR;
}
u16 joySetCalibration(u16 id, FarPtr, FarPtr, FarPtr, FarPtr, FarPtr, FarPtr) { return checkJoy(id); }   // done by macOS

// ==== auxiliary audio: the CD ======================================================================
u32 g_cdVolume = 0xFFFFFFFF;
u16 auxGetNumDevs() { return findAudioCd() ? 1 : 0; }
bool auxDevice(u16 id) { return (id == 0 || id == AUX_MAPPER) && auxGetNumDevs(); }
u16 auxGetDevCaps(u16 id, FarPtr p, u16 size) {
    if (!auxDevice(id)) return MMSYSERR_BADDEVICEID;
    Packer c;
    c.w(MM_MICROSOFT).w(0).w(0x0100).s("CD Audio", MAXPNAMELEN).w(AUXCAPS_CDAUDIO).d(AUXCAPS_VOLUME | AUXCAPS_LRVOLUME);
    return putCaps(p, size, c.b);
}
u16 auxGetVolume(u16 id, FarPtr p) {
    if (!auxDevice(id)) return MMSYSERR_BADDEVICEID;
    if (!mem::valid(p, 4, true)) return MMSYSERR_INVALPARAM;
    mem::wr32(p, g_cdVolume);
    return 0;
}
u16 auxSetVolume(u16 id, u32 v) {
    if (!auxDevice(id)) return MMSYSERR_BADDEVICEID;
    g_cdVolume = v;
    setCdVolume(float(lo16(v)) / 65535.0f, float(hi16(v)) / 65535.0f);
    return 0;
}
u32 auxOutMessage(u16 id, u16 msg, u32 p1, u32 p2) {
    switch (msg) {
    case AUXDM_GETNUMDEVS: return auxGetNumDevs();
    case AUXDM_GETDEVCAPS: return auxGetDevCaps(id, FarPtr(p1), u16(p2));
    case AUXDM_GETVOLUME: return auxGetVolume(id, FarPtr(p1));
    case AUXDM_SETVOLUME: return auxSetVolume(id, p1);
    }
    return auxDevice(id) ? MMSYSERR_NOTSUPPORTED : MMSYSERR_BADDEVICEID;
}

// ==== tasks for drivers ===========================================================================
// A driver task is a program of its own. Its executable only waits for the start event and calls back into
// MMSYSTEM (ordinal kTaskMain, not in the spec), which runs the driver's procedure.
constexpr u16 kTaskMain = 906;
struct TaskStart { FarPtr proc; u32 param = 0; HINST16 ds = 0; u32 tag = 0; HTASK16 task = 0; };
std::deque<std::shared_ptr<TaskStart>> g_starts;
std::map<Task*, int> g_signals;
thread_local u32 t_driverTag = 0;                  // of a task: another one may run while a driver is busy
std::map<Task*, u32> g_driverTasks;

std::vector<u8> taskProgram() {
    std::vector<u8> f(0x200);
    auto w = [&](size_t at, u16 v) { f[at] = u8(v); f[at + 1] = u8(v >> 8); };
    auto s = [&](size_t at, std::string_view v) { f[at] = u8(v.size()); std::copy(v.begin(), v.end(), f.begin() + long(at) + 1); };
    w(0x00, 0x5A4D); w(0x02, 0x200 % 512); w(0x04, 1); w(0x08, 4); w(0x18, 0x40);
    w(0x3C, 0x40);
    const size_t ne = 0x40;
    w(ne + 0x00, 0x454E); f[ne + 2] = 5;
    w(ne + 0x04, 0x7A); w(ne + 0x06, 2);           // entry table
    w(ne + 0x0C, 0x0302);                          // one instance per copy, Windows program
    w(ne + 0x0E, 2);                               // automatic data segment
    w(ne + 0x10, 0x200); w(ne + 0x12, 0x2000);     // heap, stack
    w(ne + 0x14, 0); w(ne + 0x16, 1);              // CS:IP
    w(ne + 0x18, 0); w(ne + 0x1A, 2);              // SS:SP
    w(ne + 0x1C, 2); w(ne + 0x1E, 2);              // segments, module references
    w(ne + 0x20, 0);                               // non-resident names
    w(ne + 0x22, 0x40); w(ne + 0x24, 0x50);        // segment table, resource table
    w(ne + 0x26, 0x54); w(ne + 0x28, 0x60);        // resident names, module references
    w(ne + 0x2A, 0x64);                            // imported names
    w(ne + 0x32, 4);                               // sector shift: 16 bytes
    f[ne + 0x36] = 2; w(ne + 0x3E, 0x030A);
    // segments: 1 = code with relocations, 2 = data
    w(ne + 0x40, 0x10); w(ne + 0x42, 0x20); w(ne + 0x44, 0x0100); w(ne + 0x46, 0x20);
    w(ne + 0x48, 0x18); w(ne + 0x4A, 0x20); w(ne + 0x4C, 0x0001); w(ne + 0x4E, 0x20);
    w(ne + 0x50, 4);                               // empty resource table
    s(ne + 0x54, "MMTASK");
    w(ne + 0x60, 1); w(ne + 0x62, 8);              // offsets of the imported names
    s(ne + 0x65, "KERNEL"); s(ne + 0x6C, "MMSYSTEM");
    const u8 code[] = {
        0x9A, 0xFF, 0xFF, 0, 0,                    // call InitTask
        0x6A, 0x00,                                // push 0
        0x9A, 0xFF, 0xFF, 0, 0,                    // call WaitEvent
        0x9A, 0xFF, 0xFF, 0, 0,                    // call the task main function
        0xB8, 0x00, 0x4C,                          // mov ax, 4C00h
        0xCD, 0x21,                                // int 21h
    };
    std::copy(std::begin(code), std::end(code), f.begin() + 0x100);
    size_t r = 0x120;
    w(r, 3); r += 2;
    for (auto [at, module, ordinal] : {std::array<u16, 3>{1, 1, 91}, {8, 1, 30}, {13, 2, kTaskMain}}) {
        f[r] = 3; f[r + 1] = 1;                    // far pointer, imported by ordinal
        w(r + 2, at); w(r + 4, module); w(r + 6, ordinal);
        r += 8;
    }
    return f;
}

void taskMain() {
    if (g_starts.empty()) return;
    auto s = g_starts.front();
    g_starts.pop_front();
    s->task = sched::cur()->h;
    if (s->tag) g_driverTasks[sched::cur()] = s->tag;
    api::callFar(s->proc, api::Args().d(s->param), {.ax = s->ds});
}

u16 mmTaskCreate(FarPtr proc, FarPtr phTask, u32 param) {
    if (phTask && mem::valid(phTask, 2, true)) mem::wr16(phTask, 0);
    if (!mem::valid(proc)) return TASKERR_NOTASKSUPPORT;
    const std::string path = vfs::systemDir() + "\\MMTASK.TSK";
    static bool written = false;
    if (!written) {
        const std::vector<u8> image = taskProgram();
        int fh = vfs::create(path, 0);
        if (fh < 0) return TASKERR_NOTASKSUPPORT;
        written = vfs::write(fh, image.data(), u32(image.size())) == int(image.size());
        vfs::close(fh);
        if (!written) return TASKERR_NOTASKSUPPORT;
    }
    auto s = std::make_shared<TaskStart>();
    s->proc = proc;
    s->param = param;
    s->tag = t_driverTag;
    if (Module* m = kernel::moduleFrom(proc.sel())) s->ds = m->dgroup;
    g_starts.push_back(s);
    const u16 inst = kernel::winExec(path, "", 0);
    if (inst < 32) {
        std::erase(g_starts, s);
        LOG("mmsys", "mmTaskCreate: WinExec error %u", inst);
        return inst == 2 ? TASKERR_NOTASKSUPPORT : TASKERR_OUTOFMEMORY;
    }
    u16 h = s->task;
    if (!h) for (Task* t : sched::all()) if (t->hInst == inst) h = t->h;
    if (phTask && mem::valid(phTask, 2, true)) mem::wr16(phTask, h);
    return 0;
}
void mmTaskBlock(u16) {
    Task* me = sched::cur();
    // A task with a message queue keeps its windows alive while it is blocked.
    for (;;) {
        if (g_signals[me] > 0) { g_signals[me]--; return; }
        if (me->ending) return;
        user::Msg m;
        if (me->user) while (user::peekMsg(m, 0, 0, 0, true)) {
            if (m.message == WM_QUIT) { callExport("USER", 6, api::Args().w(m.wParam)); return; }
            // Signals, and the messages of wave and MIDI devices opened with CALLBACK_TASK.
            if (!m.hwnd && (m.message >= WM_USER || (m.message >= MM_JOY1MOVE && m.message <= 0x3CF))) return;
            user::translateMsg(m);
            user::dispatchMsg(m);
        }
        if (g_signals[me] <= 0) sched::wait(Clock::now() + milliseconds(me->user ? 20 : 1000));
    }
}
u16 mmTaskBlockW(u16 h) { mmTaskBlock(h); return 0; }
u16 mmTaskSignal(u16 h) {
    Task* t = sched::find(h);
    if (!t) return 0;
    g_signals[t]++;
    sched::wake(t);
    return 1;
}
void mmTaskYield() { sched::yield(); }
u16 mmGetCurrentTask() { return sched::cur()->h; }

// ==== services for device drivers =================================================================
u16 driverCallback(u32 target, u16 flags, u16 device, u16 msg, u32 user, u32 p1, u32 p2) {
    Callback cb{target, user, u32(flags & DCB_TYPEMASK) << 16, sched::cur()->hInst};
    if (!target || (flags & DCB_TYPEMASK) == DCB_NULL || !validCallback(cb)) return 0;
    return notify(cb, msg, device, p1, p2);
}
u16 mmsystemGetVersion() { return 0x030A; }
void outputDebugStr(FarPtr p) { callExport("KERNEL", 115, api::Args().p(p)); }
s16 wep(s16) { return 1; }
u32 cplApplet(HWND16, u16, u32, u32) { return 0; }
u32 driverProc(u32, u16, u16 msg, u32, u32) {
    return msg == DRV_LOAD || msg == DRV_ENABLE || msg == DRV_DISABLE || msg == DRV_FREE || msg == DRV_OPEN || msg == DRV_CLOSE;
}
u16 mmDrvInstall(u16, FarPtr, u16) { return 0; }   // low-level sound drivers cannot be used
u16 drvOpen(FarPtr name, FarPtr section, u32 p2) { return u16(callExport("USER", 252, api::Args().p(name).p(section).d(p2))); }
u32 drvClose(u16 h, u32 p1, u32 p2) { return callExport("USER", 253, api::Args().w(h).d(p1).d(p2)); }
u32 drvSendMessage(u16 h, u16 msg, u32 p1, u32 p2) { return callExport("USER", 251, api::Args().w(h).w(msg).d(p1).d(p2)); }
u16 drvGetModuleHandle(u16 h) { return u16(callExport("USER", 254, api::Args().w(h))); }
u32 drvDefDriverProc(u32 id, u16 h, u16 msg, u32 p1, u32 p2) { return callExport("USER", 255, api::Args().d(id).w(h).w(msg).d(p1).d(p2)); }

void taskExit(Task& t) {
    if (g_sound.owner == &t && g_sound.loop) stopSound();
    for (auto it = g_timers.begin(); it != g_timers.end();) {
        if (it->second->owner == &t) { cancel(it->second->job); it = g_timers.erase(it); } else ++it;
    }
    for (JoyCapture& j : g_joy) if (j.owner == &t) { j.hwnd = 0; j.serial++; }
    g_signals.erase(&t);
    g_driverTasks.erase(&t);
    for (auto step : {mciTaskExit, waveTaskExit, midiTaskExit, mmioTaskExit})
        sched::cleanupStep("the clean-up of MMSYSTEM", [&] { step(t); });
}
}  // namespace

// ==== shared helpers ==============================================================================
std::string errorText(u16 code) {
    for (const ErrorText& e : kErrors) if (e.code == code) return e.text;
    return {};
}
u16 getErrorText(u16 code, FarPtr buf, u16 size) {
    std::string s = errorText(code);
    if (s.empty()) return MMSYSERR_BADERRNUM;
    if (!size) return 0;
    if (!mem::valid(buf, std::min<u32>(size, u32(s.size()) + 1), true)) return MMSYSERR_INVALPARAM;
    mem::putStr(buf, s, size);
    return 0;
}
u16 putCaps(FarPtr p, u16 size, const std::vector<u8>& caps) {
    const u32 n = std::min<u32>(size, u32(caps.size()));
    if (!n) return 0;
    if (!mem::valid(p, n, true)) return MMSYSERR_INVALPARAM;
    std::memcpy(mem::ptr(p, n), caps.data(), n);
    return 0;
}

std::optional<WaveFile> parseWave(const u8* p, size_t n) {
    auto r16 = [&](size_t at) { return u16(p[at] | p[at + 1] << 8); };
    auto r32 = [&](size_t at) { return u32(r16(at)) | u32(r16(at + 2)) << 16; };
    if (n < 12 || r32(0) != FOURCC_RIFF || r32(8) != 0x45564157) return {};      // "WAVE"
    WaveFile w;
    bool haveFmt = false;
    for (size_t at = 12; at + 8 <= n;) {
        const u32 id = r32(at), size = r32(at + 4);
        const size_t body = at + 8, avail = n - body;
        if (id == 0x20746D66 && avail >= 14 && size >= 14) {                     // "fmt "
            w.tag = r16(body);
            w.fmt.channels = r16(body + 2);
            w.fmt.rate = r32(body + 4);
            w.fmt.bits = size >= 16 && avail >= 16 ? r16(body + 14) : u16(0);
            if (!w.fmt.bits && w.fmt.channels) w.fmt.bits = u16(r16(body + 12) * 8 / w.fmt.channels);
            haveFmt = true;
        } else if (id == 0x61746164) {                                           // "data"
            if (!haveFmt) return {};
            w.dataOff = body;
            w.dataLen = std::min<size_t>(size, avail);
            return w;
        }
        if (size > avail) break;
        at = body + size + (size & 1);
    }
    return {};
}

bool playSoundImage(const u8* p, size_t n, u16 flags) {
    auto w = parseWave(p, n);
    if (!w || w->tag != WAVE_FORMAT_PCM || !w->fmt.supported()) return false;
    soundDone();
    if ((flags & SND_NOSTOP) && soundBusy()) return false;
    startSound(w->fmt, std::vector<u8>(p + w->dataOff, p + w->dataOff + w->dataLen), flags);
    return true;
}
bool playSound(std::string name, u16 flags) {
    soundDone();
    if ((flags & SND_NOSTOP) && soundBusy()) return false;
    LOG("mmsys", "sndPlaySound \"%s\" flags %x", name.c_str(), flags);
    const std::string mapped = soundFor(name);
    if (playFile(mapped.empty() ? name : mapped, flags)) return true;
    if (flags & SND_NODEFAULT) return false;
    if (playSystemEvent(name)) return true;
    return playFile(soundFor("SystemDefault"), flags) || playSystemEvent("SystemDefault");
}
void stopSound() { g_sound = {}; }

u32 setDriverTag(u32 tag) { return std::exchange(t_driverTag, tag); }
void awaitDriverTasks(u32 tag) {
    const auto limit = Clock::now() + milliseconds(500);
    auto running = [&] { return std::any_of(g_driverTasks.begin(), g_driverTasks.end(), [&](auto& t) { return t.second == tag; }); };
    while (running() && Clock::now() < limit) sched::wait(Clock::now() + milliseconds(1));
}
}  // namespace mm

void ext::registerMmsystem() {
    using namespace mm;
    api::ModuleDef& m = api::module("MMSYSTEM");
    initService();
    m.fn(1, "WEP", &wep);
    m.fn(2, "SNDPLAYSOUND", &sndPlaySound);
    m.fn(3, "CPLAPPLET", &cplApplet);
    m.fn(5, "MMSYSTEMGETVERSION", &mmsystemGetVersion);
    m.fn(6, "DRIVERPROC", &driverProc);
    m.fn(30, "OUTPUTDEBUGSTR", &outputDebugStr);
    m.fn(31, "DRIVERCALLBACK", &driverCallback);
    // Interrupt handlers of drivers call these around their work. There is no need to change stacks here.
    m.raw(32, "STACKENTER", 0, [](Cpu&) {});
    m.raw(33, "STACKLEAVE", 0, [](Cpu&) {});
    m.fn(34, "MMDRVINSTALL", &mmDrvInstall);
    m.fn(101, "JOYGETNUMDEVS", &joyGetNumDevs);
    m.fn(102, "JOYGETDEVCAPS", &joyGetDevCaps);
    m.fn(103, "JOYGETPOS", &joyGetPos);
    m.fn(104, "JOYGETTHRESHOLD", &joyGetThreshold);
    m.fn(105, "JOYRELEASECAPTURE", &joyReleaseCapture);
    m.fn(106, "JOYSETCAPTURE", &joySetCapture);
    m.fn(107, "JOYSETTHRESHOLD", &joySetThreshold);
    m.fn(109, "JOYSETCALIBRATION", &joySetCalibration);
    m.fn(350, "AUXGETNUMDEVS", &auxGetNumDevs);
    m.fn(351, "AUXGETDEVCAPS", &auxGetDevCaps);
    m.fn(352, "AUXGETVOLUME", &auxGetVolume);
    m.fn(353, "AUXSETVOLUME", &auxSetVolume);
    m.fn(354, "AUXOUTMESSAGE", &auxOutMessage);
    m.fn(601, "TIMEGETSYSTEMTIME", &timeGetSystemTime);
    m.fn(602, "TIMESETEVENT", &timeSetEvent);
    m.fn(603, "TIMEKILLEVENT", &timeKillEvent);
    m.fn(604, "TIMEGETDEVCAPS", &timeGetDevCaps);
    m.fn(605, "TIMEBEGINPERIOD", &timeBeginPeriod);
    m.fn(606, "TIMEENDPERIOD", &timeEndPeriod);
    m.fn(607, "TIMEGETTIME", &timeGetTime);
    m.fn(900, "MMTASKCREATE", &mmTaskCreate);
    m.fn(902, "MMTASKBLOCK", &mmTaskBlockW);
    m.fn(903, "MMTASKSIGNAL", &mmTaskSignal);
    m.fn(904, "MMGETCURRENTTASK", &mmGetCurrentTask);
    m.fn(905, "MMTASKYIELD", &mmTaskYield);
    m.fn(kTaskMain, "MMTASKMAIN", &taskMain);
    m.fn(1100, "DRVOPEN", &drvOpen);
    m.fn(1101, "DRVCLOSE", &drvClose);
    m.fn(1102, "DRVSENDMESSAGE", &drvSendMessage);
    m.fn(1103, "DRVGETMODULEHANDLE", &drvGetModuleHandle);
    m.fn(1104, "DRVDEFDRIVERPROC", &drvDefDriverProc);
    registerWaveApi(m);
    registerMidiApi(m);
    registerMciApi(m);
    registerMmioApi(m);
    sched::onTaskExit(taskExit);
    std::atexit(letSoundFinish);
}
