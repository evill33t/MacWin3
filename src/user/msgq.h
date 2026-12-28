// Private to src/user: per-task message queue, raw input queue and the hooks between msg.cpp, input.cpp,
// menu.cpp, clipboard.cpp and res.cpp. Other modules use user.h only.
#pragma once
#include <deque>
#include <list>
#include <optional>

#include "common/win16_consts.h"
#include "core/task.h"
#include "user/user.h"

namespace user {
using namespace win16;  // RT_* also exists in kernel/module.h: write ::RT_ICON for those

// ---- queues (msg.cpp) ----------------------------------------------------------------------------
struct SentMsg {              // SendMessage to another task
    Task* from = nullptr;
    HWND16 hwnd = 0;
    u16 msg = 0, wp = 0;
    u32 lp = 0, result = 0;
    bool done = false;
};

struct KeyRecord {            // what the host said about a key message, for TranslateMessage
    u8 vk = 0;
    u32 time = 0;
    std::string chars;
    bool shift = false, ctrl = false, alt = false, altGr = false;
};

struct Hook {
    u32 handle = 0;
    int id = 0;
    FarPtr proc;
    u16 dgroup = 0;           // AX for the hook procedure
    HTASK16 task = 0;         // 0 = system wide
    Task* owner = nullptr;
};

struct Queue {
    Task* task = nullptr;
    std::deque<Msg> posted;
    std::deque<std::shared_ptr<SentMsg>> incoming;
    std::shared_ptr<SentMsg> receiving;       // message being processed on behalf of another task
    std::deque<InputEvent> host;              // window events for this task, in arrival order
    std::deque<KeyRecord> keys;
    std::vector<std::shared_ptr<Hook>> hookStack;
    bool quit = false;
    u16 quitCode = 0;
    Msg last;                                 // GetMessagePos / Time / ExtraInfo
    u16 fresh = 0;                            // QS_* added since the last GetQueueStatus
    u32 emptyPeeks = 0;
    u32 peekDrawn = 0;                      // drawSerial() at the last empty peek
    sched::Clock::time_point pace{};        // when the last animation step was let through
    u64 peekIcount = 0;
    u64 stint = 0;                          // instructions of small pieces of work since the last pause
    u32 peekPrinted = 0;                    // gdi::printSerial() at the last empty peek
    int idlePeeks = 0;                    // in a row without computing or drawing
    u32 lastYield = 0;
    int holds = 0;                          // see HoldPresent
    bool dead = false;
};
Queue& queueOf(Task* t);                      // created on demand
inline Queue& myQueue() { return queueOf(sched::cur()); }
void postToTask(Task* t, const Msg& m);

struct MsgFilter {
    HWND16 h = 0;
    u16 lo = 0, hi = 0;
    bool msgOk(u16 m) const { return (!lo && !hi) || (m >= lo && m <= hi); }
    bool wndOk(HWND16 x) const;               // the window itself or one of its children
};
bool readMessage(Msg& m, const MsgFilter& f, u16 pmFlags, bool block);
void answerSent();                            // handles what other tasks have sent and wait for
// For a sched::Serve: fetches the next message without waiting for one, or says when the next timer is due.
bool pollMessage(Msg& m, std::optional<sched::Clock::time_point>& until);
u16 registerString(std::string_view name);    // RegisterWindowMessage and RegisterClipboardFormat share ids
std::string registeredString(u16 id);         // "" when unknown
bool queryEndSession();                       // WM_QUERYENDSESSION / WM_ENDSESSION round; true = all agreed
[[noreturn]] void endSession();               // ends every task

// ---- raw input (input.cpp) -----------------------------------------------------------------------
constexpr u16 kWheelMsg = 0x020A;             // internal marker in HwEvent::msg, never seen by programs
constexpr u16 kMenuMsg = 0x020B;              // the same for a menu command that has to wait for earlier input
struct HwEvent {
    u64 serial = 0;
    u16 msg = 0;                              // WM_MOUSEMOVE.., WM_KEYDOWN/UP, WM_CHAR (text without a key), kWheelMsg
    Point pt;
    std::optional<Point> free;                // where the pointer really was, when ClipCursor changed pt
    HostWin win = 0;
    u32 time = 0, extra = 0;
    u8 vk = 0, scan = 0;
    bool extended = false, repeat = false, shift = false, ctrl = false, alt = false;
    int clicks = 1;                           // or wheel lines
    HMENU16 menu = 0;                         // kMenuMsg
    u16 item = 0;
    std::string chars;
};
bool takeInput(Queue& q, Msg& m, const MsgFilter& f, bool remove);
u16 inputStatus(Queue& q);                    // QS_KEY | QS_MOUSEMOVE | QS_MOUSEBUTTON waiting for the task
std::string charsForKey(Queue& q, const Msg& m);
void inputIdle(Task* t);                      // caret blinking, delayed deactivation
std::optional<sched::Clock::time_point> inputDeadline(Task* t);
void inputTaskExit(Task& t);
void cursorDestroyed(u16 h);
void popupEnded();                            // the host swallowed the button-up that ended a popup menu
void noteFetched(const Msg& m);               // a posted message was handed to the program
// Takes the caret off the screen while a window is painted or scrolled; nests.
void caretSuspend(HWND16 h);
void caretResume(HWND16 h);

// ---- menus, clipboard, resources -----------------------------------------------------------------
void flushMenus();                            // sends changed menus to the host
void menuTaskExit(Task& t);
void hostMenuCommand(Wnd* w, HMENU16 menu, u16 id);
bool popupOpen();                             // a pop-up menu is on the screen and gets all input
void clipboardTaskExit(Task& t);
void clipboardWindowDied(HWND16 h);
void clipboardOwnerClosing(HWND16 h);         // before WM_DESTROY: WM_RENDERALLFORMATS
bool clipboardPoll(Task* t);                  // viewer: did another Mac program copy something?
std::optional<sched::Clock::time_point> clipboardDeadline(Task* t);
void clipboardIdle(Task* t);                  // hands a finished copy to the Mac pasteboard
void resTaskExit(Task& t);
void registerCommApi(api::ModuleDef&);        // ext/comm.cpp
HostCursor hostCursorFor(u16 hCursor);
HostImage stockSymbol(int kind, int px);      // stockicons.mm
bool buttonsSwapped();                        // input.cpp: SwapMouseButton state

// Memory blocks that belong to USER and outlive the program that caused them (clipboard.cpp).
u16 newBlock(const void* data, u32 size);     // moveable; 0 when out of memory
std::vector<u8> blockBytes(u16 h);            // copy of any global block, empty when invalid
std::vector<u8> imageToDib(const HostImage& img);   // packed 24-bit DIB

// ---- small helpers -------------------------------------------------------------------------------
inline u32 packPoint(Point p) { return make32(u16(s16(p.x)), u16(s16(p.y))); }
inline Point unpackPoint(u32 v) { return {s16(lo16(v)), s16(hi16(v))}; }
// Calls an export of a built-in module; for services that have no direct C++ entry point.
u32 callApi(const char* module, u16 ordinal, const api::Args& args);
}  // namespace user
