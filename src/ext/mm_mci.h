// Media Control Interface: what the core (mm_mci.cpp), the command string parser (mm_mcistr.cpp) and the
// built-in devices (mm_mciwave.cpp, mm_mciseq.cpp, mm_mcicd.cpp) share.
#pragma once
#include "ext/mm_guest.h"

namespace mm::mci {

// ---- devices -------------------------------------------------------------------------------------
class Driver {                                     // one open device
public:
    virtual ~Driver() = default;
    // Carries out a command. The low word of the result is the error; without one, the high word tells how
    // the value in the parameter block reads as text (MCI_RESOURCE_RETURNED ...).
    virtual u32 command(u16 msg, u32 flags, FarPtr parms) = 0;
    virtual bool running() const { return false; } // an operation that ends by itself is in progress
    virtual void poll() {}                         // see mci::poll
    // The device is closed. For what needs guest code or waits: a destructor must do neither, it may run while an
    // exception is on its way (the program is ended, a fault), and a second one would end the whole process.
    virtual void close() {}
};

struct Device {
    u16 id = 0;
    Task* creator = nullptr;
    std::string name;                              // alias, file or type: what command strings call it
    std::string type;                              // key in the [mci] section of SYSTEM.INI
    std::string element;
    u16 devType = 0;                               // MCI_DEVTYPE_*
    u32 elementId = 0;
    std::shared_ptr<Driver> drv;
    // drivers in guest code
    u16 hdrvr = 0;
    HINST16 module = 0;
    u16 commandTable = MCI_NO_COMMAND_TABLE;
    u32 driverData = 0;
    // state of the core
    bool autoOpened = false;                       // by a command string; closed when the operation ends
    bool closed = false;
    bool waiting = false;                          // a command with "wait" is in progress
    bool notifyPending = false;
    HWND16 notifyWnd = 0;
    FarPtr yieldProc;
    u32 yieldData = 0;
    u16 breakKey = 3;                              // VK_CANCEL; 0 = none
    HWND16 breakWnd = 0;
};
Device* device(u16 id);
Device* findDevice(std::string_view name);         // of the current task
std::vector<Device*> devicesOf(Task* t);

// For the devices (guest context). finished: the operation has ended by itself; interrupted: by a command.
void finished(u16 id, bool ok);
void interrupted(u16 id);
// Arranges a call of Driver::poll of the device in guest context (any thread).
void requestPoll(Task* owner, u16 id);

std::shared_ptr<Driver> newWaveDevice(u16 id, const std::string* element, u32& error);
std::shared_ptr<Driver> newSequencer(u16 id, const std::string* element, u32& error);
std::shared_ptr<Driver> newCdDevice(u16 id, const std::string* element, u32& error);

// ---- commands ------------------------------------------------------------------------------------
u32 sendCommand(u16 id, u16 msg, u32 flags, FarPtr parms);       // raw result as from Driver::command
struct OpenRequest { std::string type; std::optional<std::string> element, alias; u32 flags = 0; FarPtr parms; u32 elementId = 0; };
u32 openDevice(const OpenRequest& r, u16& id);
bool installed(const std::string& type);           // in [mci]
std::string typeForFile(const std::string& name);  // by [mci extensions]; "" = unknown
std::vector<std::pair<std::string, u16>> installedTypes();       // name and MCI_DEVTYPE_*
u16 typeCode(std::string_view name);               // "waveaudio2" -> MCI_DEVTYPE_WAVEFORM_AUDIO
std::string typeName(u16 code);

u32 sendString(const std::string& command, std::string& answer, HWND16 callback, size_t room);
std::string resourceString(u16 id);                // the texts behind MCI_RESOURCE_RETURNED
std::string mciErrorText(u32 error);               // empty = unknown
u16 loadCommandTable(HINST16 inst, const ResId& name, u16 type); // index or MCI_NO_COMMAND_TABLE
bool freeCommandTable(u16 index);

// ---- common part of the built-in players ----------------------------------------------------------
struct Value { u32 v = 0; u32 kind = MCI_INTEGER_RETURNED; };
inline Value flagValue(bool b) { return {make32(b, b ? MCI_TRUE : MCI_FALSE), MCI_RESOURCE_RETURNED}; }
inline Value named(u16 v, u16 string) { return {make32(v, string), MCI_RESOURCE_RETURNED}; }
constexpr u32 packTime(u32 a, u32 b, u32 c, u32 d = 0) { return a | b << 8 | c << 16 | d << 24; }

class Player : public Driver {
public:
    explicit Player(u16 id) : id_(id) {}
    u32 command(u16 msg, u32 flags, FarPtr parms) override;
    using Pos = s64;                               // in a unit chosen by the device; 0 = start of the medium
protected:
    virtual u32 play(std::optional<Pos> from, std::optional<Pos> to, u32 flags, FarPtr p) = 0;
    virtual u32 stop() = 0;
    virtual u32 pause() = 0;
    virtual u32 resume() = 0;
    virtual u32 seek(Pos to) = 0;
    virtual u16 mode() const = 0;                  // MCI_MODE_*
    virtual Pos length() const = 0;
    virtual Pos position() const = 0;
    virtual int tracks() const { return 1; }
    virtual Pos trackStart(int) const { return 0; }                // tracks count from 1
    virtual Pos trackLength(int) const { return length(); }
    virtual int trackAt(Pos) const { return 1; }

    virtual bool acceptsFormat(u32 format) const = 0;
    virtual Value toTime(Pos p) const = 0;                        // in format_
    virtual Value lengthToTime(Pos p) const { return toTime(p); }
    virtual std::optional<Pos> fromTime(u32 v) const = 0;         // unchecked; nothing if malformed

    virtual u32 ready() const { return 0; }        // error for commands that need a medium
    virtual u32 status(u32 item, u32 flags, Value& v) { return MCIERR_UNSUPPORTED_FUNCTION; }
    virtual std::optional<u32> capability(u32 item) = 0;          // see Player::capabilities for the common ones
    virtual u32 set(u32 flags, FarPtr p, bool& known) { return 0; }
    virtual u32 setAudio(u32 channel, bool on) = 0;               // channel: MCI_SET_AUDIO_*
    virtual u32 setDoor(bool open) { return MCIERR_UNSUPPORTED_FUNCTION; }
    virtual std::string info(u32 what) = 0;
    virtual u32 other(u16 msg, u32 flags, FarPtr p) { return MCIERR_UNSUPPORTED_FUNCTION; }
    std::optional<Pos> checked(u32 v) const;       // time in range or nothing

    const u16 id_;
    u32 format_ = MCI_FORMAT_MILLISECONDS;
};
}  // namespace mm::mci
