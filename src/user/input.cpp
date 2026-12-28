// Input: host events, the raw input queue, activation and focus, keyboard state, cursor, caret and
// accelerators.
//
// hostevents::post may be called on any thread; it only fills an inbox. A task that looks for messages
// moves the inbox into g_raw (mouse and keys, shared by all tasks) or into the queue of the task owning
// the window (everything else). Mouse and key messages are built when they are taken from g_raw, because
// their target depends on focus, capture and the window tree at that moment.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>

#include "kernel/compat.h"
#include "platform/keymap.h"
#include "user/msgq.h"
#include "user/wnd_private.h"

// Provided by ext/shell.cpp; this version keeps WM_DROPFILES working without it.
__attribute__((weak)) u16 shellMakeDrop(const std::vector<std::string>& hostPaths, Point clientPt) {
    std::string names;
    for (const auto& p : hostPaths) { names += vfs::toDos(p); names += '\0'; }
    names += '\0';
    u16 h = kernel::globalAlloc(win16::GMEM_MOVEABLE | win16::GMEM_SHARE, u32(8 + names.size()));
    if (!h) return 0;
    FarPtr p = kernel::globalLock(h);
    mem::wr16(p, 8);
    mem::wrPoint(p + 2, clientPt);
    mem::wr16(p + 6, 0);
    std::memcpy(mem::ptr(p + 8, u32(names.size())), names.data(), names.size());
    kernel::globalUnlock(h);
    return h;
}

namespace user {
namespace {

using sched::Clock;
using std::chrono::milliseconds;

// ---- inbox (any thread) --------------------------------------------------------------------------
struct Boxed { InputEvent e; u32 time; };
std::mutex g_inboxMu;
std::deque<Boxed> g_inbox;
std::atomic<bool> g_pressedSince[256];        // for the low bit of GetAsyncKeyState
std::atomic<bool> g_mouseDown[3];
std::atomic<bool> g_breakDown;                // Ctrl+Pause is held; the platform only knows the Pause key

// ---- guest side state ----------------------------------------------------------------------------
std::list<HwEvent> g_raw;
u64 g_serial = 0;
bool g_rawEnabled = true;                     // EnableHardwareInput
Task* g_rawOffBy = nullptr;                   // the program that switched it off
u8 g_keys[256];                               // 0x80 down, 0x01 toggled; as of the last retrieved event
bool g_fakeCtrl = false;                      // Ctrl is only a flag of Cmd+key, never pressed itself
bool g_altAlone = false;                      // Alt went down and nothing happened since
bool g_altGrKey[256];                         // key went down as Option+key typing a special character
int g_altDigits = -1; bool g_altAnsi = false; // Alt + numeric pad code being typed
bool g_swapButtons = false;
u16 g_doubleClick = 500;
struct { HWND16 h = 0; u16 msg = 0; u32 time = 0; Point pt; } g_lastDown;

HWND16 g_focus = 0, g_active = 0, g_capture = 0, g_sysModal = 0;
bool g_appActive = true;
HWND16 g_resume = 0;                          // window to activate when the application comes back
struct { HWND16 h = 0; Clock::time_point at; } g_leaving;   // host said "no longer key"; wait what follows
struct Echo { HWND16 h; Clock::time_point at; };
std::vector<Echo> g_echo;                     // activations we asked the host for

Point g_cursorPt;
u16 g_cursor = 0;
int g_cursorShow = 0;
std::map<Task*, int> g_cursorShowBy;          // what each program has contributed to it
u16 g_cursorApplied = 0xFFFF;                 // what the platform shows; 0xFFFF = unknown
std::optional<Rect> g_clip;
Task* g_clipBy = nullptr;                     // the program that set it

struct Caret {
    HWND16 h = 0;
    int w = 1, hgt = 1;
    u16 bitmap = 0;                           // 0 solid, 1 gray, else HBITMAP
    Point pos;
    int hide = 1, suspend = 0;
    bool phase = true, drawn = false;
    Clock::time_point next;
} g_caret;
u16 g_blink = 0;

struct { bool have = false; HwEvent e; Clock::time_point at; } g_play;   // journal playback

struct {                                      // Quit: closing the main windows one after the other
    std::vector<HWND16> todo, asked;
    HWND16 current = 0;
    bool running = false, fetched = false;
    int depth = 0;
} g_quit;

bool isDownMsg(u16 m) { return m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN; }
bool isUpMsg(u16 m) { return m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP; }
bool isKeyMsg(u16 m) { return m == WM_KEYDOWN || m == WM_KEYUP || m == WM_CHAR; }
u8 buttonVk(u16 m) {
    if (m >= WM_LBUTTONDOWN && m <= WM_LBUTTONDBLCLK) return u8(VK_LBUTTON);
    if (m >= WM_RBUTTONDOWN && m <= WM_RBUTTONDBLCLK) return u8(VK_RBUTTON);
    return u8(VK_MBUTTON);
}
bool iconic(const Wnd* w) { return w->style & WS_MINIMIZE; }

void addRaw(HwEvent e) {
    if (e.msg == WM_MOUSEMOVE && !g_raw.empty() && g_raw.back().msg == WM_MOUSEMOVE && g_raw.back().win == e.win) {
        e.serial = g_raw.back().serial;
        g_raw.back() = std::move(e);
        return;
    }
    if (e.msg == WM_KEYDOWN && e.repeat) {
        // Auto-repeat never gets ahead of a slow program.
        for (const HwEvent& x : g_raw) if (x.msg == WM_KEYDOWN && x.vk == e.vk && x.repeat) return;
    }
    if (g_raw.size() >= 400) {
        // Nobody is reading. Forget old movement first, then the oldest event.
        auto it = std::find_if(g_raw.begin(), g_raw.end(), [](const HwEvent& x) { return x.msg == WM_MOUSEMOVE; });
        g_raw.erase(it == g_raw.end() ? g_raw.begin() : it);
    }
    e.serial = ++g_serial;
    u16 bit = e.msg == WM_MOUSEMOVE ? QS_MOUSEMOVE : isKeyMsg(e.msg) ? QS_KEY : QS_MOUSEBUTTON;
    for (Task* t : sched::all()) if (t->user) queueOf(t).fresh |= bit;
    g_raw.push_back(std::move(e));
}
bool dropRaw(u64 serial) {
    for (auto it = g_raw.begin(); it != g_raw.end(); ++it)
        if (it->serial == serial) { g_raw.erase(it); return true; }
    return false;
}

Point clampToClip(Point p) {
    if (!g_clip) return p;
    return {std::clamp(p.x, g_clip->left, std::max(g_clip->left, g_clip->right - 1)),
            std::clamp(p.y, g_clip->top, std::max(g_clip->top, g_clip->bottom - 1))};
}
// The pointer of the Mac does not stop at the rectangle, only the positions that programs see do. So when a program
// is slow to lift the limit after a drag, the pointer may already be elsewhere: what it did there counts from there.
void setClip(std::optional<Rect> r) {
    g_clip = r;
    g_clipBy = r ? sched::cur() : nullptr;
    bool dragging = (g_keys[VK_LBUTTON] | g_keys[VK_RBUTTON] | g_keys[VK_MBUTTON]) & 0x80;
    for (HwEvent& e : g_raw) {
        if (!dragging && e.free) g_cursorPt = e.pt = clampToClip(*e.free);
        if (isUpMsg(e.msg)) dragging = false;
    }
}

// ---- journal hooks -------------------------------------------------------------------------------
void journalRecord(u16 msg, u16 paramL, u16 paramH, u32 time) {
    if (!hasHook(WH_JOURNALRECORD)) return;
    api::Scratch s(10);
    mem::wr16(s.ptr(0), msg);
    mem::wr16(s.ptr(2), paramL);
    mem::wr16(s.ptr(4), paramH);
    mem::wr32(s.ptr(6), time);
    callHooks(WH_JOURNALRECORD, HC_ACTION, 0, s.ptr().v);
}

std::string usChars(u8 vk, bool shift, bool caps);

// Moves the next event a playback hook supplies into the raw queue when its time has come.
void feedPlayback() {
    if (!hasHook(WH_JOURNALPLAYBACK)) { g_play.have = false; return; }
    if (!g_play.have) {
        api::Scratch s(10);
        mem::wr32(s.ptr(6), sched::ticks());
        u32 delay = callHooks(WH_JOURNALPLAYBACK, HC_GETNEXT, 0, s.ptr().v);
        if (!hasHook(WH_JOURNALPLAYBACK)) return;
        HwEvent e;
        e.msg = mem::rd16(s.ptr(0));
        u16 a = mem::rd16(s.ptr(2)), b = mem::rd16(s.ptr(4));
        e.time = sched::ticks();
        if (e.msg >= WM_KEYFIRST && e.msg <= WM_KEYLAST) {
            bool up = e.msg == WM_KEYUP || e.msg == WM_SYSKEYUP;
            e.msg = up ? WM_KEYUP : WM_KEYDOWN;
            e.vk = u8(a);
            e.scan = u8(a >> 8);
            e.extended = b & 0x8000;
            e.shift = g_keys[VK_SHIFT] & 0x80;
            e.ctrl = g_keys[VK_CONTROL] & 0x80;
            e.alt = g_keys[VK_MENU] & 0x80;
            e.chars = usChars(e.vk, e.shift, g_keys[VK_CAPITAL] & 1);
        } else if (e.msg >= WM_MOUSEFIRST && e.msg <= WM_MOUSELAST) {
            e.pt = {s16(a), s16(b)};
        } else {
            e.msg = 0;                        // WM_QUEUESYNC and the like only pace the hook
        }
        g_play.have = true;
        g_play.e = e;
        g_play.at = Clock::now() + milliseconds(std::min<u32>(delay, 60000));
    }
    if (Clock::now() < g_play.at) return;
    g_play.have = false;
    HwEvent e = g_play.e;
    callHooks(WH_JOURNALPLAYBACK, HC_SKIP, 0, 0);
    if (!e.msg) return;
    if (!isKeyMsg(e.msg)) g_cursorPt = e.pt;
    addRaw(std::move(e));
}

// ---- keyboard ------------------------------------------------------------------------------------
char usBase(u8 vk, bool shift) {
    if (vk >= '0' && vk <= '9') return shift ? ")!@#$%^&*("[vk - '0'] : char(vk);
    switch (vk) {
    case 0xBA: return shift ? ':' : ';';
    case 0xBB: return shift ? '+' : '=';
    case 0xBC: return shift ? '<' : ',';
    case 0xBD: return shift ? '_' : '-';
    case 0xBE: return shift ? '>' : '.';
    case 0xBF: return shift ? '?' : '/';
    case 0xC0: return shift ? '~' : '`';
    case 0xDB: return shift ? '{' : '[';
    case 0xDC: case 0xE2: return shift ? '|' : '\\';
    case 0xDD: return shift ? '}' : ']';
    case 0xDE: return shift ? '"' : '\'';
    default: return 0;
    }
}
// Characters of a key without help from the host (events made by programs), US layout.
std::string usChars(u8 vk, bool shift, bool caps) {
    if (vk >= 'A' && vk <= 'Z') return std::string(1, shift != caps ? char(vk) : char(vk + 32));
    char c = usBase(vk, shift);
    return c ? std::string(1, c) : std::string();
}

// Option+key types characters on the Mac. Characters a program can hardly do without ("@", brackets and
// so on, reached with Option on many European keyboards) win over the Alt+key meaning, unless the menu
// bar of the active window claims the letter.
bool typesAltGr(const HwEvent& e) {
    if (!e.alt || e.ctrl || e.chars.size() != 1) return false;
    u8 c = u8(e.chars[0]);
    if (c <= 0x20 || (c > 0x7E && c != 0x80)) return false;
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return false;
    if (c == u8(usBase(e.vk, false)) || c == u8(usBase(e.vk, true))) return false;
    if (e.vk >= 'A' && e.vk <= 'Z')
        if (Wnd* a = wnd(g_active); a && a->menu && menuMnemonicBar(a->menu, char(e.vk)) != 0xFFFF) return false;
    return true;
}

void syncModifier(u8 vk, bool down) { g_keys[vk] = u8((g_keys[vk] & 1) | (down ? 0x80 : 0)); }

struct KeyMsg { u16 msg = 0; u32 lp = 0; bool altGr = false, alt = false, ctrl = false; };

KeyMsg composeKey(const HwEvent& e, bool noFocus) {
    KeyMsg k;
    bool up = e.msg == WM_KEYUP;
    k.ctrl = e.vk == VK_CONTROL ? !up : e.ctrl;
    k.alt = e.vk == VK_MENU ? !up : e.alt;
    k.altGr = up ? g_altGrKey[e.vk] : typesAltGr(e);
    bool sys;
    if (e.vk == VK_MENU) sys = up ? g_altAlone && !e.ctrl : !e.ctrl;
    else sys = (k.alt && !k.ctrl && !k.altGr) || e.vk == VK_F10;
    if (noFocus) sys = true;
    k.msg = up ? (sys ? WM_SYSKEYUP : WM_KEYUP) : (sys ? WM_SYSKEYDOWN : WM_KEYDOWN);
    bool before = (g_keys[e.vk] & 0x80) || e.repeat || up;
    bool context = k.alt && !k.altGr;
    k.lp = 1u | (u32(e.scan) << 16) | (e.extended ? 1u << 24 : 0) | (context ? 1u << 29 : 0) | (before ? 1u << 30 : 0) |
           (up ? 1u << 31 : 0);
    return k;
}

void commitKey(const HwEvent& e, const KeyMsg& k) {
    bool up = e.msg == WM_KEYUP;
    if (e.vk != VK_SHIFT) syncModifier(VK_SHIFT, e.shift);
    if (e.vk != VK_MENU) syncModifier(VK_MENU, e.alt && !k.altGr);
    if (e.vk != VK_CONTROL) {
        if (e.ctrl && !(g_keys[VK_CONTROL] & 0x80)) g_fakeCtrl = true;
        if (!e.ctrl) g_fakeCtrl = false;
        syncModifier(VK_CONTROL, e.ctrl);
    } else {
        g_fakeCtrl = false;
    }
    if (up) g_keys[e.vk] &= 1;
    else g_keys[e.vk] = u8(0x80 | ((g_keys[e.vk] & 1) ^ (e.repeat ? 0 : 1)));
    g_altGrKey[e.vk] = !up && k.altGr;
    if (e.vk == VK_MENU) g_altAlone = !up && (g_altAlone || !e.repeat);
    else if (!up) g_altAlone = false;
}

// Alt + digits on the numeric pad: returns the character once Alt is released.
u8 altCode(const HwEvent& e) {
    if (e.vk == VK_MENU && e.msg == WM_KEYUP) {
        int v = g_altDigits;
        g_altDigits = -1;
        if (v <= 0) return 0;
        u8 c = u8(v);
        return g_altAnsi ? c : u8(text::oemToAnsi(std::string_view(reinterpret_cast<char*>(&c), 1))[0]);
    }
    if (e.msg != WM_KEYDOWN || e.vk == VK_MENU) return 0;
    if (e.alt && e.vk >= VK_NUMPAD0 && e.vk <= VK_NUMPAD9) {
        int d = e.vk - VK_NUMPAD0;
        if (g_altDigits < 0) { g_altDigits = 0; g_altAnsi = d == 0; }
        g_altDigits = (g_altDigits * 10 + d) % 1000;
    } else {
        g_altDigits = -1;
    }
    return 0;
}

enum class Took { Yes, Skip, Foreign, Again };   // Again: the event is gone, look for the next one

// Keys that belong to Windows itself. No program gets to see them.
bool systemKey(const HwEvent& e) {
    if (e.msg == WM_CHAR) return false;
    if (e.msg == WM_KEYDOWN && !e.repeat && (e.alt || e.ctrl) && wnd(g_active)) {
        const u16 key = u16(e.vk | (e.shift ? 0x100 : 0) | (e.ctrl ? 0x200 : 0) | (e.alt ? 0x400 : 0));
        HWND16 owner = 0;
        forEachTopLevel([&](Wnd* w) { if (!owner && w->visible() && w->hotKey && (w->hotKey & 0x07FF) == key) owner = w->h; });
        if (owner) { postMsg(g_active, WM_SYSCOMMAND, SC_HOTKEY, owner); return true; }
    }
    if (e.alt == e.ctrl) return false;
    if (e.vk != VK_ESCAPE && !(e.vk == VK_TAB && e.alt)) return false;
    if (e.msg == WM_KEYDOWN && !e.repeat && wnd(g_active)) {
        if (e.vk == VK_TAB) switchWindow();
        else postMsg(g_active, WM_SYSCOMMAND, e.ctrl ? SC_TASKLIST : e.shift ? SC_PREVWINDOW : SC_NEXTWINDOW, 0);
    }
    return true;
}

bool insideSysModal(HWND16 h) {
    if (!g_sysModal || !wnd(g_sysModal)) return true;
    Wnd* t = topLevel(wnd(h));
    for (; t; t = t->owner) if (t->h == g_sysModal) return true;
    return false;
}

Took takeKey(Queue& q, const HwEvent& e, Msg& m, const MsgFilter& f, bool remove) {
    HWND16 target = wnd(g_focus) ? g_focus : g_active;
    bool noFocus = target != g_focus || !target;
    Wnd* w = wnd(target);
    if (!w || !insideSysModal(target)) { dropRaw(e.serial); return Took::Again; }
    if (w->task && w->task != q.task) { sched::wake(w->task); return Took::Foreign; }
    if (!f.wndOk(target)) return Took::Skip;
    m = Msg{};
    m.hwnd = target;
    m.time = e.time;
    m.pt = g_cursorPt;
    m.extra = e.extra;
    if (e.msg == WM_CHAR) {                          // text without a key: input methods, dictation
        if (e.chars.empty()) { dropRaw(e.serial); return Took::Again; }
        if (!f.msgOk(WM_CHAR)) return Took::Skip;
        m.message = WM_CHAR;
        m.wParam = u8(e.chars[0]);
        m.lParam = 1;
        if (remove) {
            for (HwEvent& x : g_raw) if (x.serial == e.serial) x.chars.erase(0, 1);
            if (e.chars.size() == 1) dropRaw(e.serial);
        }
        return Took::Yes;
    }
    KeyMsg k = composeKey(e, noFocus);
    if (systemKey(e)) {
        commitKey(e, k);
        dropRaw(e.serial);
        return Took::Again;
    }
    if (!f.msgOk(k.msg)) return Took::Skip;
    if (remove) {
        if (!dropRaw(e.serial)) return Took::Again;
        commitKey(e, k);
        journalRecord(k.msg, u16(e.vk | (e.scan << 8)), u16(1 | (e.extended ? 0x8000 : 0)), e.time);
        if (u8 c = altCode(e)) {
            Msg cm = m;
            cm.message = WM_CHAR; cm.wParam = c; cm.lParam = 1;
            postToTask(q.task, cm);
        }
    }
    KeyRecord r{e.vk, e.time, e.chars, e.shift, k.ctrl, k.alt, k.altGr};
    if (e.msg == WM_KEYDOWN) {
        q.keys.push_back(std::move(r));
        if (q.keys.size() > 16) q.keys.pop_front();
    }
    if (callHooks(WH_KEYBOARD, remove ? HC_ACTION : HC_NOREMOVE, e.vk, k.lp)) {
        dropRaw(e.serial);
        callHooks(WH_CBT, HCBT_KEYSKIPPED, e.vk, k.lp);
        return Took::Again;
    }
    if (!wnd(target)) return remove ? Took::Again : Took::Skip;
    m.message = k.msg;
    m.wParam = e.vk;
    m.lParam = k.lp;
    return Took::Yes;
}

// ---- mouse ---------------------------------------------------------------------------------------
Wnd* topLevelAt(Point p) {
    Wnd* d = desktop();
    for (Wnd* w = d ? d->firstChild : nullptr; w; w = w->next)
        if (w->visible() && !iconic(w) && w->window.contains(p.x, p.y)) return w;
    return nullptr;
}
// The top-level window under a mouse event. The host knows best, except for drags that left the window.
Wnd* mouseTop(const HwEvent& e) {
    Wnd* t = e.win ? wndFromHost(e.win) : nullptr;
    if (t && t->visible() && t->window.contains(e.pt.x, e.pt.y)) return t;
    return topLevelAt(e.pt);
}

HWND16 enabledPopupOf(HWND16 h) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (Wnd* p = wnd(w->lastPopup); p && p != w && p->visible() && p->enabled()) return p->h;
    HWND16 found = 0;
    forEachTopLevel([&](Wnd* t) {
        if (found || !t->visible() || !t->enabled()) return;
        for (Wnd* o = t->owner; o; o = o->owner) if (o == wnd(h)) { found = t->h; return; }
    });
    return found;
}
// A click or shortcut that hit a window blocked by a modal dialog.
void rejectInput(HWND16 h) {
    platform().beep(0);
    if (HWND16 p = enabledPopupOf(h)) activate(p, false);
}

u16 mouseKeys(const HwEvent& e) {
    u16 r = 0;
    if (g_keys[VK_LBUTTON] & 0x80) r |= MK_LBUTTON;
    if (g_keys[VK_RBUTTON] & 0x80) r |= MK_RBUTTON;
    if (g_keys[VK_MBUTTON] & 0x80) r |= MK_MBUTTON;
    if (e.shift || (g_keys[VK_SHIFT] & 0x80)) r |= MK_SHIFT;
    if (e.ctrl || (g_keys[VK_CONTROL] & 0x80)) r |= MK_CONTROL;
    return r;
}

bool canScroll(Wnd* w, int bar) {
    if (!(w->style & (bar == SB_VERT ? WS_VSCROLL : WS_HSCROLL)) || !w->enabled()) return false;
    ScrollState* s = scrollState(w->h, bar);
    return s && s->max > s->min;
}
void postScroll(HWND16 target, u16 msg, int lines, u16 ctl) {
    Wnd* w = wnd(target);
    if (!w || !w->task) return;
    Queue& q = queueOf(w->task);
    auto waiting = std::count_if(q.posted.begin(), q.posted.end(), [&](const Msg& m) { return m.hwnd == target && m.message == msg; });
    if (waiting > 12) return;
    int n = std::min(std::abs(lines), 10);
    for (int i = 0; i < n; i++) postMsg(target, msg, lines > 0 ? SB_LINEUP : SB_LINEDOWN, make32(0, ctl));
    postMsg(target, msg, SB_ENDSCROLL, make32(0, ctl));
}
// Windows 3.1 knows no wheel, so it turns into clicks on the line arrows of the nearest scroll bar.
void wheel(const HwEvent& e) {
    Wnd* top = mouseTop(e);
    if (!top || !top->enabled() || !e.clicks) return;
    int bar = e.shift ? SB_HORZ : SB_VERT;
    u16 msg = e.shift ? WM_HSCROLL : WM_VSCROLL;
    Wnd* w = wnd(windowFromPointIn(top, e.pt, true));
    for (; w && w != desktop(); w = w->isChild() ? w->parent : nullptr) {
        if (canScroll(w, bar)) { postScroll(w->h, msg, e.clicks, 0); return; }
        // Some programs place a scroll bar control next to their contents instead.
        Wnd* only = nullptr;
        int count = 0;
        for (Wnd* c = w->firstChild; c; c = c->next) {
            if (!c->cls || text::icmp(c->cls->name, "SCROLLBAR") != 0 || !c->visible() || !c->enabled()) continue;
            if (bool(c->style & SBS_VERT) == e.shift) continue;
            only = c;
            count++;
        }
        if (count == 1) {
            bool large = e.shift ? only->window.w() * 2 >= w->client.w() : only->window.h() * 2 >= w->client.h();
            ScrollState* s = scrollState(only->h, SB_CTL);
            if (large && s && s->max > s->min) { postScroll(w->h, msg, e.clicks, only->h); return; }
        }
    }
}

struct MouseHook {                            // MOUSEHOOKSTRUCT
    api::Scratch s{12};
    MouseHook(Point pt, HWND16 h, u16 ht, u32 extra) {
        mem::wrPoint(s.ptr(0), pt);
        mem::wr16(s.ptr(4), h);
        mem::wr16(s.ptr(6), ht);
        mem::wr32(s.ptr(8), extra);
    }
};

Took takeMouse(Queue& q, const HwEvent& e, Msg& m, const MsgFilter& f, bool remove) {
    HWND16 target = 0;
    u16 ht = HTCLIENT;
    bool captured = false;
    if (Wnd* c = wnd(g_capture)) {
        if (c->task && c->task != q.task) { sched::wake(c->task); return Took::Foreign; }
        if (e.msg == kWheelMsg) { dropRaw(e.serial); return Took::Again; }
        target = g_capture;
        captured = true;
    } else {
        Wnd* top = mouseTop(e);
        if (!top) {
            if (remove || e.msg == kWheelMsg) {
                dropRaw(e.serial);
                if (isUpMsg(e.msg)) g_keys[buttonVk(e.msg)] &= 1;
                return Took::Again;
            }
            return Took::Skip;
        }
        HWND16 topH = top->h;
        if (top->task && top->task != q.task) { sched::wake(top->task); return Took::Foreign; }
        if (e.msg == kWheelMsg) { dropRaw(e.serial); wheel(e); return Took::Again; }
        if (!top->enabled() || !insideSysModal(topH)) {
            if (!remove) return Took::Skip;
            dropRaw(e.serial);
            if (isUpMsg(e.msg)) g_keys[buttonVk(e.msg)] &= 1;
            sendMsg(topH, WM_SETCURSOR, topH, make32(HTERROR, e.msg));
            if (isDownMsg(e.msg)) rejectInput(topH);
            return Took::Again;
        }
        target = windowFromPointIn(top, e.pt, true);
        Wnd* t = wnd(target);
        if (!t) { target = topH; t = wnd(topH); if (!t) return Took::Again; }
        if (t->task && t->task != q.task) { sched::wake(t->task); return Took::Foreign; }
        ht = u16(sendMsg(target, WM_NCHITTEST, 0, packPoint(e.pt)));
        if (ht == HTTRANSPARENT) ht = HTCLIENT;
    }
    Wnd* w = wnd(target);
    if (!w) return Took::Again;

    // Double click?
    bool down = isDownMsg(e.msg), dbl = false;
    if (down && g_lastDown.h == target && g_lastDown.msg == e.msg) {
        bool close = std::abs(e.pt.x - g_lastDown.pt.x) <= systemMetric(SM_CXDOUBLECLK) / 2 &&
                     std::abs(e.pt.y - g_lastDown.pt.y) <= systemMetric(SM_CYDOUBLECLK) / 2;
        bool quick = e.time - g_lastDown.time <= g_doubleClick || (e.clicks > 1 && e.clicks % 2 == 0);
        dbl = close && quick && (ht != HTCLIENT || (w->cls && (w->cls->style & CS_DBLCLKS)));
    }
    u16 msg = u16(e.msg + (dbl ? 2 : 0));
    bool nc = ht != HTCLIENT;
    if (nc) msg = u16(msg + WM_NCMOUSEMOVE - WM_MOUSEMOVE);
    if (!f.wndOk(target) || !f.msgOk(msg)) return Took::Skip;

    if (remove) {
        if (!dropRaw(e.serial)) return Took::Again;
        if (down) {
            g_keys[buttonVk(e.msg)] = u8(0x80 | ((g_keys[buttonVk(e.msg)] & 1) ^ 1));
            if (dbl) g_lastDown = {};
            else g_lastDown = {target, e.msg, e.time, e.pt};
            g_altAlone = false;
        } else if (isUpMsg(e.msg)) {
            g_keys[buttonVk(e.msg)] &= 1;
        }
        if (g_fakeCtrl && !e.ctrl) { g_fakeCtrl = false; syncModifier(VK_CONTROL, false); }
        journalRecord(e.msg, u16(s16(e.pt.x)), u16(s16(e.pt.y)), e.time);
    }
    if (hasHook(WH_MOUSE)) {
        MouseHook mh(e.pt, target, ht, e.extra);
        if (callHooks(WH_MOUSE, remove ? HC_ACTION : HC_NOREMOVE, msg, mh.s.ptr().v)) {
            dropRaw(e.serial);
            callHooks(WH_CBT, HCBT_CLICKSKIPPED, msg, mh.s.ptr().v);
            return Took::Again;
        }
    }
    if (remove && !captured) {
        bool eat = false;
        if (down) {
            for (Wnd* c = wnd(target); c && c->isChild() && c->parent;) {
                HWND16 parent = c->parent->h;
                if (!(c->exStyle & WS_EX_NOPARENTNOTIFY)) {
                    Point p = screenToClient(c->parent, e.pt);
                    sendMsg(parent, WM_PARENTNOTIFY, e.msg, packPoint(p));
                }
                c = wnd(parent);
            }
            Wnd* t = wnd(target);
            Wnd* top = t ? topLevel(t) : nullptr;
            if (top) {
                HWND16 topH = top->h;
                u16 ma = u16(sendMsg(target, WM_MOUSEACTIVATE, topH, make32(ht, msg)));
                if (ma == MA_ACTIVATEANDEAT || ma == MA_NOACTIVATEANDEAT) eat = true;
                if (ma != MA_NOACTIVATE && ma != MA_NOACTIVATEANDEAT && g_active != topH && wnd(topH)) activate(topH, true);
            }
        }
        if (wnd(target)) sendMsg(target, WM_SETCURSOR, target, make32(ht, msg));
        if (eat || !wnd(target)) return Took::Again;
    }
    w = wnd(target);
    if (!w) return Took::Again;
    m = Msg{};
    m.hwnd = target;
    m.message = msg;
    m.time = e.time;
    m.pt = e.pt;
    m.extra = e.extra;
    if (nc) {
        m.wParam = ht;
        m.lParam = packPoint(e.pt);
    } else {
        m.wParam = mouseKeys(e);
        m.lParam = packPoint({e.pt.x - w->client.left, e.pt.y - w->client.top});
    }
    return Took::Yes;
}

// ---- activation ----------------------------------------------------------------------------------
void hostActivate(Wnd* w) {
    if (!w->host || !w->visible()) return;
    auto now = Clock::now();
    std::erase_if(g_echo, [&](const Echo& x) { return now - x.at > milliseconds(700); });
    g_echo.push_back({w->h, now});
    platform().activate(w->host);
}
bool isEcho(HWND16 h) {
    auto now = Clock::now();
    auto it = std::find_if(g_echo.begin(), g_echo.end(), [&](const Echo& x) { return x.h == h && now - x.at <= milliseconds(700); });
    if (it == g_echo.end()) return false;
    g_echo.erase(g_echo.begin(), it + 1);
    return true;
}

void sendActivateApp(Task* t, bool on, Task* other) {
    if (!t) return;
    std::vector<HWND16> tops;
    forEachTopLevel([&](Wnd* w) { if (w->task == t) tops.push_back(w->h); });
    for (HWND16 h : tops) if (wnd(h)) sendMsg(h, WM_ACTIVATEAPP, on, make32(other ? other->h : 0, 0));
}

void rememberFocus(Wnd* top) {
    Wnd* f = wnd(g_focus);
    if (f && topLevel(f) == top) top->savedFocus = g_focus;
}

HWND16 changeFocus(HWND16 h) {
    HWND16 old = g_focus;
    g_focus = h;
    if (wnd(old) && old != h) sendMsg(old, WM_KILLFOCUS, h, 0);
    if (g_focus == h && wnd(h)) sendMsg(h, WM_SETFOCUS, wnd(old) ? old : 0, 0);
    return old;
}

void releaseKeys() {
    for (int i = 0; i < 256; i++) g_keys[i] &= 1;
    std::memset(g_altGrKey, 0, sizeof g_altGrKey);
    g_fakeCtrl = g_altAlone = false;
    g_altDigits = -1;
}

// The application lost the keyboard to another Mac program.
void deactivateAll() {
    HWND16 old = g_active;
    g_leaving.h = 0;
    if (Wnd* c = wnd(g_capture)) {
        HWND16 h = c->h;
        sendMsg(h, WM_CANCELMODE, 0, 0);
        if (g_capture == h) releaseCapture();
    }
    releaseKeys();
    Wnd* w = wnd(old);
    if (!w) return;
    g_resume = old;
    rememberFocus(w);
    Task* t = w->task;
    u32 lp = make32(0, iconic(w));
    sendMsg(old, WM_NCACTIVATE, 0, lp);
    if (wnd(old)) sendMsg(old, WM_ACTIVATE, WA_INACTIVE, lp);
    sendActivateApp(t, false, nullptr);
    if (g_active == old) {
        g_active = 0;
        if (g_focus) changeFocus(0);
    }
}

bool activateCore(HWND16 h, bool byMouse, bool fromHost, int tries = 3) {
    Wnd* w = wnd(h);
    if (!w || w == desktop()) return false;
    w = topLevel(w);
    if (!w || w->destroying || !w->enabled()) return false;
    h = w->h;
    g_leaving.h = 0;
    if (g_active == h) {
        if (!fromHost && !g_appActive) hostActivate(w);
        return true;
    }
    HWND16 old = wnd(g_active) ? g_active : 0;
    if (hasHook(WH_CBT)) {
        api::Scratch s(4);
        mem::wr16(s.ptr(0), byMouse);
        mem::wr16(s.ptr(2), old);
        if (callHooks(WH_CBT, HCBT_ACTIVATE, h, s.ptr().v)) return false;
        if (!wnd(h)) return false;
    }
    Task* oldTask = nullptr;
    if (Wnd* o = wnd(old)) {
        oldTask = o->task;
        rememberFocus(o);
        u32 lp = make32(h, iconic(o));
        sendMsg(old, WM_NCACTIVATE, 0, lp);
        if (wnd(old)) sendMsg(old, WM_ACTIVATE, WA_INACTIVE, lp);
        if (g_active != old) {
            if (g_active == h || oldTask == sched::cur() || tries <= 0) return g_active == h;   // a handler chose something else
            // The other program went on while it had the turn: Program Manager closes its Run dialog and
            // activates its main window while the program it started is just coming up. The newcomer wins.
            return activateCore(h, byMouse, fromHost, tries - 1);
        }
    }
    w = wnd(h);
    if (!w) return false;
    Task* newTask = w->task;
    if (oldTask && oldTask != newTask) {
        sendActivateApp(oldTask, false, newTask);
        if (!wnd(h) || g_active != old) return g_active == h;
    }
    w = wnd(h);
    g_active = h;
    g_resume = h;
    if (!fromHost) endPopup(popupWindow());       // a menu does not outlive a change to another window
    for (Wnd* o = w; o; o = o->owner) o->lastPopup = h;
    setWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    w = wnd(h);
    if (!w || g_active != h) return g_active == h;
    if (!fromHost) hostActivate(w);
    if (oldTask != newTask) sendActivateApp(newTask, true, oldTask);
    w = wnd(h);
    if (!w || g_active != h) return g_active == h;
    u32 lp = make32(wnd(old) ? old : 0, iconic(w));
    sendMsg(h, WM_NCACTIVATE, 1, lp);
    if (wnd(h) && g_active == h) sendMsg(h, WM_ACTIVATE, byMouse ? WA_CLICKACTIVE : WA_ACTIVE, lp);
    w = wnd(h);
    if (!w || g_active != h) return g_active == h;
    // Programs that handle WM_ACTIVATE themselves often leave the focus where it was.
    Wnd* fw = wnd(g_focus);
    if (!fw || topLevel(fw) != w) changeFocus(iconic(w) ? 0 : h);
    return true;
}

// ---- host events ---------------------------------------------------------------------------------
void quitStep() {
    if (!g_quit.running) return;
    if (g_quit.current && wnd(g_quit.current)) {
        Task* t = wnd(g_quit.current)->task;
        // The program fetched the close request and is back in its main loop: the user said no. Some programs only
        // post WM_QUIT then and destroy their window after the loop, and dialogs post themselves a "Cancel".
        const Queue& q = queueOf(t);
        if (t == sched::cur() && g_quit.fetched && t->callDepth <= g_quit.depth && !q.quit && q.posted.empty()) g_quit = {};
        return;
    }
    // A program asked during its start opens its main window only now, so look again until there is nothing new.
    for (;;) {
        if (g_quit.todo.empty() && g_quit.asked.size() < 200) {
            forEachTopLevel([&](Wnd* w) {
                if (!w->owner && w->task && std::find(g_quit.asked.begin(), g_quit.asked.end(), w->h) == g_quit.asked.end()) g_quit.todo.push_back(w->h);
            });
            std::stable_partition(g_quit.todo.begin(), g_quit.todo.end(), [](HWND16 h) { return wnd(h)->visible(); });
        }
        if (g_quit.todo.empty()) break;
        HWND16 h = g_quit.todo.front();
        g_quit.todo.erase(g_quit.todo.begin());
        Wnd* w = wnd(h);
        if (!w) continue;
        if (!w->enabled()) { g_quit = {}; rejectInput(h); return; }
        g_quit.asked.push_back(h);
        g_quit.current = h;
        g_quit.fetched = false;
        postMsg(h, WM_CLOSE, 0, 0);
        return;
    }
    // All main windows are gone. Programs without a window left are told to stop.
    g_quit = {};
    for (Task* t : std::vector<Task*>(sched::all())) {
        bool hasWindow = false;
        forEachTopLevel([&](Wnd* w) { hasWindow |= w->task == t; });
        if (hasWindow) continue;
        Queue& q = queueOf(t);
        q.quit = true;
        sched::wake(t);
    }
}
void startQuit() {
    if (g_quit.running) {
        // Asked twice. As long as the program is busy with the first request or has a question open, that one counts.
        Wnd* w = wnd(g_quit.current);
        if (!g_quit.fetched || !w || !w->enabled()) return;
    }
    g_quit = {};
    g_quit.running = true;
    quitStep();
}

void dropFiles(Wnd* top, const InputEvent& e) {
    Wnd* w = wnd(windowFromPointIn(top, {e.x, e.y}, true));
    if (!w) w = top;
    while (w && !(w->exStyle & WS_EX_ACCEPTFILES)) w = w->isChild() ? w->parent : w->owner;
    if (!w || w == desktop() || e.paths.empty()) return;
    HWND16 h = w->h;
    if (!topLevel(w)->enabled()) { rejectInput(topLevel(w)->h); return; }
    u16 drop = shellMakeDrop(e.paths, screenToClient(w, {e.x, e.y}));
    if (drop) postMsg(h, WM_DROPFILES, drop, 0);
}

bool sysItemEnabled(Wnd* w, u16 sc) {
    if (!w->sysMenu) return true;
    u32 st = callApi("USER", 250, api::Args().w(w->sysMenu).w(sc).w(MF_BYCOMMAND));
    return u16(st) == 0xFFFF || !(st & (MF_GRAYED | MF_DISABLED));
}

void handleHost(InputEvent& e) {
    if (e.type == InputEvent::Call) { if (e.call) e.call(); return; }
    Wnd* w = wndFromHost(e.win);
    if (!w) return;
    HWND16 h = w->h;
    switch (e.type) {
    case InputEvent::Activate:
        g_appActive = true;
        g_leaving.h = 0;
        if (isEcho(h) && g_active) return;
        if (g_active == h) return;
        if (!w->enabled()) {
            if (HWND16 p = enabledPopupOf(h)) activate(p, false);
            return;
        }
        activateCore(h, false, true);
        break;
    case InputEvent::Deactivate:
        // Usually another of our windows follows at once; only act when nothing did.
        if (g_active == h) { g_leaving.h = h; g_leaving.at = Clock::now() + milliseconds(60); }
        break;
    case InputEvent::WindowMoved:
    case InputEvent::WindowResized: {
        if (iconic(w) || e.frame.empty()) return;
        u16 flags = SWP_NOZORDER | SWP_NOACTIVATE;
        const Rect& r = e.frame;
        if (r.left == w->window.left && r.top == w->window.top) flags |= SWP_NOMOVE;
        if (r.w() == w->window.w() && r.h() == w->window.h()) flags |= SWP_NOSIZE;
        if ((flags & SWP_NOMOVE) && (flags & SWP_NOSIZE)) return;
        if (e.flag) priv(w).movedByUser = true;
        HostMoveScope scope;
        setWindowPos(h, 0, r.left, r.top, r.w(), r.h(), flags);
        break;
    }
    case InputEvent::LiveResizeEnd:
        sendMsg(h, WM_EXITSIZEMOVE, 0, 0);
        break;
    case InputEvent::WindowClose:
        if (!w->enabled()) { rejectInput(h); return; }
        if (sysItemEnabled(w, SC_CLOSE)) postMsg(h, WM_SYSCOMMAND, SC_CLOSE, packPoint({e.x, e.y}));
        else platform().beep(0);
        break;
    case InputEvent::WindowMinimize:
        if (!iconic(w)) postMsg(h, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        break;
    case InputEvent::WindowRestore:
        if (iconic(w) || (w->style & WS_MAXIMIZE)) postMsg(h, WM_SYSCOMMAND, SC_RESTORE, 0);
        break;
    case InputEvent::WindowZoom:
        if (!w->enabled()) { rejectInput(h); return; }
        postMsg(h, WM_SYSCOMMAND, w->style & WS_MAXIMIZE ? SC_RESTORE : SC_MAXIMIZE, 0);
        break;
    case InputEvent::SysCommand:
        if (!w->enabled()) { rejectInput(h); return; }
        postMsg(h, WM_SYSCOMMAND, e.id, 0);
        break;
    case InputEvent::MenuCommand:
        hostMenuCommand(w, e.hmenu, e.id);
        break;
    case InputEvent::DropFiles:
        dropFiles(w, e);
        break;
    default:
        break;
    }
}

void routeToOwner(InputEvent&& e, Task* fallback) {
    Wnd* w = e.win ? wndFromHost(e.win) : nullptr;
    Task* t = w && w->task ? w->task : e.type == InputEvent::Call ? fallback : nullptr;
    if (!t) return;
    Queue& q = queueOf(t);
    // Only the newest frame matters.
    if ((e.type == InputEvent::WindowMoved || e.type == InputEvent::WindowResized) && !q.host.empty() &&
        q.host.back().win == e.win && (q.host.back().type == InputEvent::WindowMoved || q.host.back().type == InputEvent::WindowResized)) {
        q.host.back() = std::move(e);
    } else {
        q.host.push_back(std::move(e));
    }
    if (t != sched::cur()) sched::wake(t);
}

bool charsPosted(HostWin win) {
    Wnd* w = wndFromHost(win);
    if (!w || !w->task) return false;
    const auto& posted = queueOf(w->task).posted;
    return std::any_of(posted.begin(), posted.end(), [](const auto& m) { return m.message >= WM_KEYFIRST && m.message <= WM_KEYLAST; });
}

// Cmd+A in an editor that knows no such command.
bool selectAllWithKeys(const HwEvent& a) {
    Wnd* f = wnd(focus());
    if (!f || !f->task || !f->cls || !text::icmp(f->cls->name, "EDIT") || !compat::has("select-all-keys", f->task)) return false;
    if (a.repeat) return true;
    auto key = [&](u8 vk, u8 scan, bool down, bool shift) {
        HwEvent e = a;
        e.msg = down ? WM_KEYDOWN : WM_KEYUP;
        e.vk = vk;
        e.scan = scan;
        e.extended = vk != VK_SHIFT;
        e.shift = shift;
        e.chars.clear();
        addRaw(std::move(e));
    };
    key(VK_HOME, 0x47, true, false);
    key(VK_HOME, 0x47, false, false);
    key(VK_SHIFT, 0x2A, true, false);
    key(VK_END, 0x4F, true, true);
    key(VK_END, 0x4F, false, true);
    key(VK_SHIFT, 0x2A, false, false);
    return true;
}

void route(Boxed&& b, Task* t) {
    InputEvent& e = b.e;
    HwEvent r;
    r.win = e.win;
    r.time = b.time;
    r.shift = e.shift; r.ctrl = e.ctrl; r.alt = e.alt;
    bool blocked = !g_rawEnabled || hasHook(WH_JOURNALPLAYBACK);
    switch (e.type) {
    case InputEvent::MouseMove:
    case InputEvent::MouseDown:
    case InputEvent::MouseUp: {
        if (blocked) return;
        r.pt = g_cursorPt = clampToClip({e.x, e.y});
        if (g_clip) r.free = Point{e.x, e.y};
        int button = e.button;
        if (g_swapButtons && button < 2) button = 1 - button;
        static constexpr u16 kDown[3] = {WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN};
        r.msg = e.type == InputEvent::MouseMove ? WM_MOUSEMOVE
                                                : u16(kDown[std::clamp(button, 0, 2)] + (e.type == InputEvent::MouseUp ? 1 : 0));
        r.clicks = e.clicks;
        addRaw(std::move(r));
        return;
    }
    case InputEvent::Wheel:
        if (blocked) return;
        r.pt = {e.x, e.y};
        r.msg = kWheelMsg;
        r.clicks = e.delta;
        addRaw(std::move(r));
        return;
    case InputEvent::KeyDown:
    case InputEvent::KeyUp:
        if (blocked || !e.vk) return;
        r.msg = e.type == InputEvent::KeyDown ? WM_KEYDOWN : WM_KEYUP;
        r.vk = e.vk; r.scan = e.scan; r.extended = e.extended; r.repeat = e.repeat;
        r.chars = std::move(e.chars);
        if (e.type == InputEvent::KeyDown && e.flag && r.vk == 'A' && !r.shift && !r.alt && selectAllWithKeys(r)) return;
        addRaw(std::move(r));
        return;
    case InputEvent::Char:
        if (blocked || e.chars.empty()) return;
        r.msg = WM_CHAR;
        r.chars = std::move(e.chars);
        addRaw(std::move(r));
        return;
    case InputEvent::MenuCommand:
        // On the PC a menu is opened by input, so the program has seen everything typed before. If it has not kept up,
        // the command waits in line; else it would overtake the text ("Save As" would get its last letters).
        // The same goes for characters TranslateMessage has already posted: "Undo" is only enabled once they are in.
        if (std::any_of(g_raw.begin(), g_raw.end(), [](const HwEvent& x) { return x.msg != WM_MOUSEMOVE && x.msg != kWheelMsg; }) ||
            charsPosted(e.win)) {
            r.msg = kMenuMsg;
            r.menu = e.hmenu;
            r.item = e.id;
            addRaw(std::move(r));
            return;
        }
        routeToOwner(std::move(e), t);
        return;
    case InputEvent::AppActivate:
        g_appActive = true;
        g_leaving.h = 0;
        return;
    case InputEvent::AppDeactivate:
        g_appActive = false;
        if (Wnd* a = wnd(g_active)) {
            InputEvent c;
            c.type = InputEvent::Call;
            c.win = topLevel(a)->host;
            c.call = [] { if (!g_appActive) deactivateAll(); };
            routeToOwner(std::move(c), t);
        }
        return;
    case InputEvent::QuitRequest: {
        InputEvent c;
        c.type = InputEvent::Call;
        c.call = startQuit;
        routeToOwner(std::move(c), t);
        return;
    }
    default:
        routeToOwner(std::move(e), t);
        return;
    }
}

// ---- caret ---------------------------------------------------------------------------------------
u16 blinkTime() {
    if (!g_blink) g_blink = u16(std::clamp(kernel::profileInt("windows", "CursorBlinkRate", 530), 0, 10000));
    return g_blink ? g_blink : 530;
}
void xorCaret() {
    Wnd* w = wnd(g_caret.h);
    if (!w) return;
    HDC16 dc = getDC(g_caret.h);
    if (!dc) return;
    Rect r{g_caret.pos.x, g_caret.pos.y, g_caret.pos.x + g_caret.w, g_caret.pos.y + g_caret.hgt};
    if (g_caret.bitmap > 1) {
        u16 mdc = u16(callApi("GDI", 52, api::Args().w(dc)));   // CreateCompatibleDC
        HGDIOBJ16 old = gdi::selectObject(mdc, g_caret.bitmap);
        gdi::bitBlt(dc, r.left, r.top, r.w(), r.h(), mdc, 0, 0, 0x00660046);  // SRCINVERT
        gdi::selectObject(mdc, old);
        gdi::deleteDC(mdc);
    } else if (g_caret.bitmap == 1) {
        for (int y = r.top; y < r.bottom; y++)
            for (int x = r.left + ((y - r.top) & 1); x < r.right; x += 2) gdi::invertRect(dc, {x, y, x + 1, y + 1});
    } else {
        gdi::invertRect(dc, r);
    }
    releaseDC(g_caret.h, dc);
}
// Brings the pixels in line with the state.
void updateCaret() {
    Wnd* w = wnd(g_caret.h);
    bool want = w && !g_caret.hide && !g_caret.suspend && g_caret.phase && isVisibleDeep(w);
    if (want == g_caret.drawn) return;
    g_caret.drawn = want;
    xorCaret();
}
void restartBlink() { g_caret.phase = true; g_caret.next = Clock::now() + milliseconds(blinkTime()); }
void dropCaret() {
    if (g_caret.drawn && wnd(g_caret.h)) { g_caret.drawn = false; xorCaret(); }
    g_caret = {};
}

// ---- cursor --------------------------------------------------------------------------------------
void applyCursor() {
    u16 want = g_cursorShow >= 0 ? g_cursor : 0;
    if (want == g_cursorApplied) return;
    g_cursorApplied = want;
    HostCursor c;
    if (want) c = hostCursorFor(want);
    else c.shape = CursorShape::None;
    platform().setCursor(c);
}
}  // namespace

// ---- called by the queue code --------------------------------------------------------------------
bool processInput(Task* t) {
    std::deque<Boxed> in;
    {
        std::lock_guard<std::mutex> lk(g_inboxMu);
        in.swap(g_inbox);
    }
    bool any = !in.empty();
    for (Boxed& b : in) route(std::move(b), t);
    Queue& q = queueOf(t);
    while (!q.host.empty()) {
        InputEvent e = std::move(q.host.front());
        q.host.pop_front();
        any = true;
        handleHost(e);
    }
    quitStep();
    return any;
}

bool takeInput(Queue& q, Msg& m, const MsgFilter& f, bool remove) {
    if (g_raw.empty() && hasHook(WH_JOURNALPLAYBACK)) feedPlayback();
    u64 after = 0;
    bool foreignClick = false, passed = false;
    for (;;) {
        auto it = std::find_if(g_raw.begin(), g_raw.end(), [&](const HwEvent& x) { return x.serial > after; });
        if (it == g_raw.end()) return false;
        HwEvent e = *it;                     // handlers may change the list
        if (e.msg == kMenuMsg) {
            Wnd* w = wndFromHost(e.win);
            if (w && w->task && w->task != q.task) { sched::wake(w->task); after = e.serial; continue; }
            if (w && passed) { after = e.serial; continue; }
            dropRaw(e.serial);
            const size_t before = q.posted.size();
            if (w) hostMenuCommand(w, e.menu, e.item);
            if (q.posted.size() > before) return false;       // the caller looks for posted messages again
            continue;
        }
        bool key = isKeyMsg(e.msg);
        // A click waiting for another task may move the focus, so later keys have to wait for it.
        if (key && foreignClick) return false;
        Took r = key ? takeKey(q, e, m, f, remove) : takeMouse(q, e, m, f, remove);
        if (r == Took::Yes) return true;
        if (r == Took::Again) continue;
        if (r == Took::Foreign && isDownMsg(e.msg)) foreignClick = true;
        if (r == Took::Skip && e.msg != WM_MOUSEMOVE) passed = true;    // the program asks for something else first
        after = e.serial;
    }
}

u16 inputStatus(Queue& q) {
    u16 r = 0;
    for (const HwEvent& e : g_raw) {
        Wnd* w;
        if (isKeyMsg(e.msg)) w = wnd(g_focus) ? wnd(g_focus) : wnd(g_active);
        else if (e.msg == kMenuMsg) w = wndFromHost(e.win);
        else w = wnd(g_capture) ? wnd(g_capture) : mouseTop(e);
        if (!w || (w->task && w->task != q.task)) continue;
        if (isKeyMsg(e.msg)) r |= QS_KEY;
        else if (e.msg == WM_MOUSEMOVE) r |= QS_MOUSEMOVE;
        else if (e.msg != kWheelMsg) r |= QS_MOUSEBUTTON;
        else r |= QS_MOUSEMOVE;
    }
    return r;
}

void inputIdle(Task* t) {
    auto now = Clock::now();
    if (g_leaving.h && now >= g_leaving.at) {
        Wnd* w = wnd(g_leaving.h);
        if (!w || g_active != g_leaving.h) g_leaving.h = 0;
        else if (!w->task || w->task == t) deactivateAll();
    }
    if (g_caret.h) {
        Wnd* w = wnd(g_caret.h);
        if (w && w->task == t && now >= g_caret.next) {
            g_caret.phase = !g_caret.phase;
            g_caret.next = now + milliseconds(blinkTime());
            updateCaret();
        }
    }
}

std::optional<Clock::time_point> inputDeadline(Task* t) {
    std::optional<Clock::time_point> d;
    auto add = [&](Clock::time_point p) { if (!d || p < *d) d = p; };
    if (g_leaving.h) if (Wnd* w = wnd(g_leaving.h); w && w->task == t) add(g_leaving.at);
    if (g_caret.h && !g_caret.hide) if (Wnd* w = wnd(g_caret.h); w && w->task == t) add(g_caret.next);
    if (g_play.have) add(g_play.at);
    else if (g_raw.empty() && hasHook(WH_JOURNALPLAYBACK)) add(Clock::now() + milliseconds(1));
    return d;
}

std::string charsForKey(Queue& q, const Msg& m) {
    u8 vk = u8(m.wParam);
    KeyRecord r;
    bool found = false;
    for (auto it = q.keys.rbegin(); it != q.keys.rend(); ++it)
        if (it->vk == vk && it->time == m.time) { r = *it; found = true; break; }
    if (!found) {
        r.shift = g_keys[VK_SHIFT] & 0x80;
        r.ctrl = g_keys[VK_CONTROL] & 0x80;
        r.alt = m.message == WM_SYSKEYDOWN;
        r.chars = usChars(vk, r.shift, g_keys[VK_CAPITAL] & 1);
    }
    // The state of the message decides, not that of the key: a hook or filter may have changed it.
    bool sys = m.message == WM_SYSKEYDOWN;
    auto one = [](u8 c) { return std::string(1, char(c)); };
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return sys ? "" : one(u8('0' + vk - VK_NUMPAD0));
    switch (vk) {
    case VK_BACK: return one(r.ctrl ? 0x7F : 0x08);
    case VK_TAB: return one(0x09);
    case VK_RETURN: return one(r.ctrl ? 0x0A : 0x0D);
    case VK_ESCAPE: return one(0x1B);
    case VK_SPACE: return one(' ');
    case VK_MULTIPLY: return one('*');
    case VK_ADD: return one('+');
    case VK_SUBTRACT: return one('-');
    case VK_DIVIDE: return one('/');
    case VK_DECIMAL: return !r.chars.empty() ? one(u8(r.chars[0])) : one('.');
    default: break;
    }
    bool typing = (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') || vk >= 0xBA;
    if (!typing) return {};                  // cursor, function and modifier keys
    if (r.ctrl && !r.altGr) {
        if (u8 c = keymap::controlChar(vk)) return one(c);
        // Ctrl+Shift+6 and Ctrl+Shift+- have codes too; Ctrl+Option on some layouts types a character.
        if (r.shift && vk == '6') return one(0x1E);
        if (r.shift && vk == 0xBD) return one(0x1F);
        if (r.alt && r.chars.size() == 1 && u8(r.chars[0]) > 0x20) return r.chars;
        return {};
    }
    if (sys) {
        // The host reports what Option+key types on a Mac; programs expect the plain character.
        if (vk >= 'A' && vk <= 'Z') return one(r.shift ? vk : u8(vk + 32));
        if (char c = usBase(vk, r.shift)) return one(u8(c));
        return {};
    }
    std::string out;
    for (char c : r.chars) if (u8(c) >= 0x20 && u8(c) != 0x7F) out += c;
    return out;                              // empty after a dead key: the next key brings the accented letter
}

static u16 aEnableHardwareInput(u16 on) {
    g_rawOffBy = on ? nullptr : sched::cur();
    return std::exchange(g_rawEnabled, on != 0);
}

void inputTaskExit(Task& t) {
    auto mine = [&](HWND16 h) { Wnd* w = wnd(h); return !w || w->task == &t; };
    if (g_capture && mine(g_capture)) releaseCapture();
    if (g_caret.h && mine(g_caret.h)) g_caret = {};
    if (g_sysModal && mine(g_sysModal)) g_sysModal = 0;
    if (g_focus && mine(g_focus)) g_focus = 0;
    if (g_active && mine(g_active)) g_active = 0;
    // What the program has not taken back itself. Others may have set the same things: theirs stay.
    if (g_rawOffBy == &t) aEnableHardwareInput(true);
    if (g_clipBy == &t) setClip({});
    if (auto it = g_cursorShowBy.find(&t); it != g_cursorShowBy.end()) {
        g_cursorShow -= it->second;
        g_cursorShowBy.erase(it);
        applyCursor();
    }
}

void popupEnded() {
    for (int b : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON}) g_keys[b] &= 1;
    for (auto& b : g_mouseDown) b = false;
}

void noteFetched(const Msg& m) {
    if (!g_quit.running || m.message != WM_CLOSE || m.hwnd != g_quit.current) return;
    g_quit.fetched = true;
    g_quit.depth = sched::cur()->callDepth;
}

void cursorDestroyed(u16 h) {
    if (g_cursor == h) { g_cursor = loadCursor(0, ResId(IDC_ARROW)); applyCursor(); }
    if (g_cursorApplied == h) g_cursorApplied = 0xFFFF;
}

// ---- focus, activation, capture ------------------------------------------------------------------
HWND16 focus() { return wnd(g_focus) ? g_focus : 0; }
HWND16 activeWindow() { return wnd(g_active) ? g_active : 0; }
HWND16 capture() { return wnd(g_capture) ? g_capture : 0; }

HWND16 setFocus(HWND16 h) {
    HWND16 old = focus();
    if (h == old) return old;
    if (h) {
        Wnd* w = wnd(h);
        if (!w || w == desktop()) return 0;
        for (Wnd* p = w; p && p != desktop(); p = p->isChild() ? p->parent : nullptr)
            if (iconic(p) || !p->enabled() || p->destroying) return 0;
        HWND16 top = topLevel(w)->h;
        if (g_active != top) {
            if (!activateCore(top, false, false)) return 0;
            if (g_focus == h) return old;
            if (!wnd(h)) return 0;
        }
    }
    if (hasHook(WH_CBT) && callHooks(WH_CBT, HCBT_SETFOCUS, h, make32(old, 0))) return 0;
    if (h && !wnd(h)) return 0;
    changeFocus(h);
    return old;
}

bool activate(HWND16 h, bool byMouse) { return activateCore(h, byMouse, false); }

HWND16 setCapture(HWND16 h) {
    HWND16 old = capture();
    Wnd* w = wnd(h);
    if (h && !w) return old;
    g_capture = h;
    platform().setCapture(w ? topLevel(w)->host : 0);
    return old;
}
void cancelModes() {
    // In Windows the window of a menu has the capture, and the menu closes when that is what WM_CANCELMODE is for.
    const HWND16 c = capture(), m = popupWindow();
    if (c) sendMsg(c, WM_CANCELMODE, 0, 0);
    if (m && m != c) sendMsg(m, WM_CANCELMODE, 0, 0);
    if (capture()) releaseCapture();
    endPopup(popupWindow());
}
void releaseCapture() {
    if (!g_capture) return;
    g_capture = 0;
    platform().setCapture(0);
}

void windowDied(HWND16 h) {
    if (!h) return;
    caretWindowDied(h);
    if (g_capture == h) releaseCapture();
    if (g_sysModal == h) g_sysModal = 0;
    if (g_lastDown.h == h) g_lastDown = {};
    if (g_leaving.h == h) g_leaving.h = 0;
    if (g_resume == h) g_resume = 0;
    if (g_quit.current == h) g_quit.current = 0;
    std::erase(g_quit.asked, h);                  // the handle may come back
    std::erase_if(g_echo, [&](const Echo& x) { return x.h == h; });
    if (g_focus == h) g_focus = 0;
    if (g_active == h) {
        g_active = 0;
        Wnd* w = wnd(h);
        HWND16 next = w ? nextActivatable(w) : 0;
        if (next && next != h && g_appActive) activateCore(next, false, false);
    } else if (!g_focus && wnd(g_active) && !wnd(g_active)->destroying) {
        // A focused child went away; the keyboard belongs to the window that is still active.
        Wnd* a = wnd(g_active);
        if (!iconic(a) && a->enabled()) {
            Wnd* died = wnd(h);
            if (!died || topLevel(died) == a) changeFocus(g_active);
        }
    }
}

// ---- keyboard state, cursor, caret ---------------------------------------------------------------
bool keyState(u8 vk) { return g_keys[vk] & 0x80; }
bool keyToggled(u8 vk) { return g_keys[vk] & 1; }
Point cursorPos() { return g_cursorPt; }

void setCursorHandle(u16 hCursor) { g_cursor = hCursor; applyCursor(); }

void caretWindowDied(HWND16 h) { if (g_caret.h == h && h) g_caret = {}; }
void caretSuspend(HWND16 h) {
    if (!h || g_caret.h != h) return;
    g_caret.suspend++;
    updateCaret();
}
void caretResume(HWND16 h) {
    if (!h || g_caret.h != h || !g_caret.suspend) return;
    if (--g_caret.suspend == 0) updateCaret();
}

// ---- dragging ------------------------------------------------------------------------------------
// Runs a mouse loop with the capture on h until step returns false, the button goes up or the capture
// is lost. step sees every mouse message.
static void mouseLoop(HWND16 h, const std::function<bool(const Msg&)>& step) {
    setCapture(h);
    while (wnd(h) && capture() == h) {
        Msg m;
        if (!readMessage(m, {0, WM_MOUSEFIRST, WM_MOUSELAST}, PM_REMOVE, false)) {
            if (!keyState(VK_LBUTTON) && !keyState(VK_RBUTTON)) break;
            continue;                        // readMessage already paused
        }
        if (m.message == WM_QUIT) { Queue& q = myQueue(); q.quit = true; q.quitCode = m.wParam; break; }
        if (!step(m) || isUpMsg(m.message)) break;
    }
    if (capture() == h) releaseCapture();
}

bool dragDetect(HWND16 h, Point clientPt) {
    Wnd* w = wnd(h);
    if (!w) return false;
    Point start = clientToScreen(w, clientPt);
    bool drag = false;
    mouseLoop(h, [&](const Msg& m) {
        if (std::abs(m.pt.x - start.x) > 2 || std::abs(m.pt.y - start.y) > 2) drag = m.message == WM_MOUSEMOVE;
        return !drag;
    });
    return drag;
}

// ==== API =========================================================================================
namespace {

u16 aSetFocus(u16 h) { return setFocus(h); }
u16 aGetFocus() { return focus(); }
u16 aSetActiveWindow(u16 h) {
    HWND16 old = activeWindow();
    Wnd* w = wnd(h);
    if (!w || w->isChild()) return 0;
    activate(h, false);
    return old;
}
u16 aGetActiveWindow() { return activeWindow(); }
u16 aSetCapture(u16 h) { return setCapture(h); }
void aReleaseCapture() { releaseCapture(); }
u16 aGetCapture() { return capture(); }
u16 aSetSysModalWindow(u16 h) {
    HWND16 old = wnd(g_sysModal) ? g_sysModal : 0;
    if (!h || wnd(h)) g_sysModal = h;
    return old;
}
u16 aGetSysModalWindow() { return wnd(g_sysModal) ? g_sysModal : 0; }
u16 aLockInput(u16, u16 h, u16 lock) {
    if (!lock) { g_sysModal = 0; return 1; }
    Wnd* w = wnd(h);
    if (!w || w->isChild() || (g_sysModal && wnd(g_sysModal))) return 0;
    g_sysModal = h;
    return 1;
}
s16 stateWord(u8 vk) { return s16((g_keys[vk] & 0x80 ? 0xFF80 : 0) | (g_keys[vk] & 1)); }
s16 aGetKeyState(s16 vk) { return stateWord(u8(vk)); }
s16 aGetAsyncKeyState(s16 vk) {
    u8 k = u8(vk);
    bool down;
    if (k == VK_LBUTTON || k == VK_RBUTTON || k == VK_MBUTTON) {
        int b = k == VK_LBUTTON ? 0 : k == VK_RBUTTON ? 1 : 2;
        if (g_swapButtons && b < 2) b = 1 - b;
        down = g_mouseDown[b] || platform().keyDown(k);
    } else {
        down = k == VK_CANCEL ? g_breakDown.load() : platform().keyDown(k);
    }
    bool since = g_pressedSince[k].exchange(false);
    return s16((down ? 0x8000 : 0) | (since ? 1 : 0));
}
void aGetKeyboardState(FarPtr p) { std::memcpy(mem::ptr(p, 256), g_keys, 256); }
void aSetKeyboardState(FarPtr p) { std::memcpy(g_keys, mem::ptr(p, 256), 256); }

// ---- synthetic input -----------------------------------------------------------------------------
void injectKey(u8 vk, u8 scan, bool ext, bool up, u32 extra) {
    HwEvent e;
    e.msg = up ? WM_KEYUP : WM_KEYDOWN;
    e.vk = vk; e.scan = scan; e.extended = ext; e.time = sched::ticks(); e.extra = extra;
    // Modifiers follow the injected stream, including what is still queued.
    e.shift = g_keys[VK_SHIFT] & 0x80; e.ctrl = g_keys[VK_CONTROL] & 0x80; e.alt = g_keys[VK_MENU] & 0x80;
    for (const HwEvent& x : g_raw) {
        if (x.msg != WM_KEYDOWN && x.msg != WM_KEYUP) continue;
        bool d = x.msg == WM_KEYDOWN;
        if (x.vk == VK_SHIFT) e.shift = d;
        else if (x.vk == VK_CONTROL) e.ctrl = d;
        else if (x.vk == VK_MENU) e.alt = d;
    }
    if (!up) e.chars = usChars(vk, e.shift, g_keys[VK_CAPITAL] & 1);
    if (!up) g_pressedSince[vk] = true;
    addRaw(std::move(e));
    sched::wakeAll();
}
void injectMouse(u16 msg, Point p, u32 extra) {
    HwEvent e;
    e.msg = msg;
    e.pt = g_cursorPt = clampToClip(p);
    e.time = sched::ticks();
    e.extra = extra;
    if (isDownMsg(msg)) g_pressedSince[buttonVk(msg)] = true;
    addRaw(std::move(e));
    sched::wakeAll();
}
void aKeybdEvent(Cpu& c) { injectKey(c.al(), c.bl(), c.bh() & 1, c.ah() & 0x80, make32(c.si(), c.di())); }
void aMouseEvent(Cpu& c) {
    u16 flags = c.ax();
    u32 extra = make32(c.si(), c.di());
    Point p = g_cursorPt;
    if (flags & 0x8000) {
        int w = 0, h = 0;
        platform().screenSize(w, h);
        p = {int(u32(c.bx()) * u32(w) >> 16), int(u32(c.cx()) * u32(h) >> 16)};
    } else if (flags & 1) {
        p = {p.x + s16(c.bx()), p.y + s16(c.cx())};
    }
    if (flags & 0x8001) { platform().warpCursor(p); injectMouse(WM_MOUSEMOVE, p, extra); }
    static constexpr u16 kMsgs[6] = {WM_LBUTTONDOWN, WM_LBUTTONUP, WM_RBUTTONDOWN, WM_RBUTTONUP, WM_MBUTTONDOWN, WM_MBUTTONUP};
    for (int i = 0; i < 6; i++) if (flags & (2 << i)) injectMouse(kMsgs[i], p, extra);
}
void aHardwareEvent(Cpu& c) {
    u16 msg = c.ax();
    u32 lp = make32(c.cx(), c.dx()), extra = make32(c.si(), c.di());
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) injectMouse(msg, unpackPoint(lp), extra);
    else if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)
        injectKey(u8(lp), u8(lp >> 16), lp & (1u << 24), msg == WM_KEYUP || msg == WM_SYSKEYUP, extra);
}
u32 aGetMouseEventProc() { return api::lookup("USER", 299).v; }

// ---- cursor --------------------------------------------------------------------------------------
u16 aSetCursor(u16 h) {
    u16 old = g_cursor;
    if (h && !iconObj(h)) return 0;
    setCursorHandle(h);
    return old;
}
u16 aGetCursor() { return g_cursor; }
s16 aShowCursor(u16 show) {
    g_cursorShow += show ? 1 : -1;
    g_cursorShowBy[sched::cur()] += show ? 1 : -1;
    applyCursor();
    return s16(g_cursorShow);
}
void aGetCursorPos(FarPtr p) { mem::wrPoint(p, clampToClip(platform().cursorPos())); }
void aSetCursorPos(s16 x, s16 y) {
    Point p = clampToClip({x, y});
    platform().warpCursor(p);
    injectMouse(WM_MOUSEMOVE, p, 0);
}
void aClipCursor(FarPtr p) {
    if (!p) return setClip({});
    Rect r = mem::rdRect(p);
    setClip(r.empty() ? std::optional<Rect>() : r);
}
void aGetClipCursor(FarPtr p) {
    int w = 0, h = 0;
    platform().screenSize(w, h);
    mem::wrRect(p, g_clip ? *g_clip : Rect{0, 0, w, h});
}
void aSetDoubleClickTime(u16 ms) { g_doubleClick = ms ? ms : 500; }
u16 aGetDoubleClickTime() { return g_doubleClick; }
}  // namespace
bool buttonsSwapped() { return g_swapButtons; }
namespace {
u16 aSwapMouseButton(u16 swap) { bool old = g_swapButtons; g_swapButtons = swap; return old; }

// ---- caret ---------------------------------------------------------------------------------------
void aCreateCaret(u16 h, u16 bmp, s16 w, s16 hgt) {
    if (!wnd(h)) return;
    dropCaret();
    g_caret.h = h;
    g_caret.bitmap = bmp;
    if (bmp > 1) {
        int bw = 0, bh = 0;
        gdi::bitmapSize(bmp, bw, bh);
        if (!bw || !bh) g_caret.bitmap = 0;
        else { w = s16(bw); hgt = s16(bh); }
    }
    g_caret.w = w > 0 ? w : 1;               // 0 = the width of a window border
    g_caret.hgt = hgt > 0 ? hgt : 1;
    restartBlink();
}
void aDestroyCaret() {
    Wnd* w = wnd(g_caret.h);
    if (w && w->task && w->task != sched::cur()) return;   // someone else's
    dropCaret();
}
void aSetCaretPos(s16 x, s16 y) {
    if (!g_caret.h) return;
    if (g_caret.pos == Point{x, y}) { restartBlink(); updateCaret(); return; }
    g_caret.phase = false;
    updateCaret();                           // erase at the old place
    g_caret.pos = {x, y};
    restartBlink();
    updateCaret();
}
void aGetCaretPos(FarPtr p) { mem::wrPoint(p, g_caret.pos); }
void aHideCaret(u16 h) {
    if (!g_caret.h || (h && h != g_caret.h)) return;
    g_caret.hide++;
    updateCaret();
}
void aShowCaret(u16 h) {
    if (!g_caret.h || (h && h != g_caret.h)) return;
    if (g_caret.hide > 0) g_caret.hide--;
    if (!g_caret.hide) { restartBlink(); updateCaret(); }
}
void aSetCaretBlinkTime(u16 ms) { g_blink = ms; if (g_caret.h) restartBlink(); }
u16 aGetCaretBlinkTime() { return blinkTime(); }

// ---- accelerators --------------------------------------------------------------------------------
struct AccelKey {
    Module* m; ResId id;
    bool operator<(const AccelKey& o) const { return m != o.m ? m < o.m : id.id != o.id.id ? id.id < o.id.id : id.name < o.id.name; }
};
std::map<AccelKey, u16> g_accels;

u16 aLoadAccelerators(u16 inst, FarPtr name) {
    ResId id = ResId::fromGuest(name);
    Module* mod = kernel::moduleFrom(inst);
    AccelKey key{mod, id};
    if (auto it = g_accels.find(key); it != g_accels.end()) {
        if (kernel::globalSize(it->second)) return it->second;
        g_accels.erase(it);
    }
    kernel::ResView v = kernel::findResource(inst, ResId(::RT_ACCELERATOR), id);
    if (!v || v.size < 5) return 0;
    u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_SHARE, v.size, mod ? mod->h : 0);
    if (!h) return 0;
    std::memcpy(mem::ptr(kernel::globalLock(h), v.size), v.data, v.size);
    kernel::globalUnlock(h);
    g_accels[key] = h;
    return h;
}

s16 aTranslateAccelerator(u16 h, u16 haccel, FarPtr lpmsg) {
    Msg m = readMsg(lpmsg);
    bool keyDown = m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN;
    if (!keyDown && m.message != WM_CHAR && m.message != WM_SYSCHAR) return 0;
    Wnd* w = wnd(h);
    u32 size = haccel ? kernel::globalSize(haccel) : 0;
    if (!w || size < 5) return 0;
    std::vector<u8> tab(size);
    std::memcpy(tab.data(), mem::ptr(kernel::globalLock(haccel), size), size);
    kernel::globalUnlock(haccel);
    bool shift = keyState(VK_SHIFT), ctrl = keyState(VK_CONTROL), alt = keyDown ? m.lParam & (1u << 29) : m.message == WM_SYSCHAR;
    for (u32 i = 0; i + 5 <= size; i += 5) {
        u8 fl = tab[i];
        u16 ev = u16(tab[i + 1] | tab[i + 2] << 8), cmd = u16(tab[i + 3] | tab[i + 4] << 8);
        bool hit = false;
        if (keyDown && (fl & 1)) hit = ev == m.wParam && bool(fl & 4) == shift && bool(fl & 8) == ctrl && bool(fl & 0x10) == alt;
        else if (!keyDown && !(fl & 1)) hit = ev == m.wParam && bool(fl & 0x10) == alt;
        if (hit) {
            // A key repeat is swallowed but the command runs like in Windows, once per message.
            bool sys = w->sysMenu && cmd >= 0xF000;
            menuCommandFromAccel(w, sys ? w->sysMenu : (w->isChild() ? HMENU16(0) : w->menu), cmd, sys);
            return 1;
        }
        if (fl & 0x80) break;
    }
    return 0;
}

// ---- dragging ------------------------------------------------------------------------------------
u16 aDragDetect(u16 h, u32 pt) { return dragDetect(h, unpackPoint(pt)); }

// The drag loop of Program Manager and File Manager. Windows under the pointer are asked with
// WM_QUERYDROPOBJECT; the one that accepts gets WM_DRAGSELECT, WM_DRAGMOVE and finally WM_DROPOBJECT. The
// source hears of every step with WM_DRAGLOOP: File Manager chooses there between moving and copying.
u32 aDragObject(u16 scope, u16 source, u16 format, u32 data, u16 cursor) {
    if (!wnd(source)) return 0;
    api::Scratch ds(18);                     // DROPSTRUCT: source, sink, format, data, point, control data
    u16 noDrop = loadCursor(0, ResId(IDC_ARROW)), before = g_cursor;
    HWND16 sink = 0;
    u32 answer = 0, result = 0;
    auto fill = [&](HWND16 to, Point p) {
        mem::wr16(ds.ptr(0), source);
        mem::wr16(ds.ptr(2), to);
        mem::wr16(ds.ptr(4), format);
        mem::wr32(ds.ptr(6), data);
        Wnd* t = wnd(to);
        mem::wrPoint(ds.ptr(10), t ? screenToClient(t, p) : p);
        mem::wr32(ds.ptr(14), 0);
    };
    auto track = [&](Point p) {
        HWND16 now = windowFromPoint(p, true);
        const HWND16 under = now;
        answer = 0;
        for (Wnd* w = wnd(now); w && w != desktop(); w = wnd(now)) {
            if (scope && !(now == scope || isDescendant(w, wnd(scope)))) break;
            fill(now, p);
            answer = sendMsg(now, WM_QUERYDROPOBJECT, !w->client.contains(p.x, p.y), ds.ptr().v);
            if (answer) break;
            w = wnd(now);
            now = w && w->isChild() && w->parent ? w->parent->h : 0;
        }
        if (!answer) now = 0;
        if (now != sink) {
            if (wnd(sink)) { fill(sink, p); sendMsg(sink, WM_DRAGSELECT, 0, ds.ptr().v); }
            sink = now;
            if (wnd(sink)) { fill(sink, p); sendMsg(sink, WM_DRAGSELECT, 1, ds.ptr().v); }
        }
        if (wnd(sink)) { fill(sink, p); sendMsg(sink, WM_DRAGMOVE, 0, ds.ptr().v); }
        if (wnd(source)) { fill(wnd(sink) ? sink : under, p); sendMsg(source, WM_DRAGLOOP, answer != 0, ds.ptr().v); }
        // The query may answer with a cursor of its own; 1 means the one supplied.
        u16 c = !answer ? noDrop : lo16(answer) > 1 && iconObj(lo16(answer)) ? lo16(answer) : cursor;
        setCursorHandle(c);
    };
    track(g_cursorPt);
    mouseLoop(source, [&](const Msg& m) {
        if (m.message == WM_MOUSEMOVE) { track(m.pt); return true; }
        if (isUpMsg(m.message)) {
            track(m.pt);
            if (wnd(sink)) {
                fill(sink, m.pt);
                sendMsg(sink, WM_DRAGSELECT, 0, ds.ptr().v);
                fill(sink, m.pt);
                result = sendMsg(sink, WM_DROPOBJECT, 0, ds.ptr().v);
            }
            return false;
        }
        return true;
    });
    setCursorHandle(before);
    return result;
}
}  // namespace

void registerInputApi(api::ModuleDef& m) {
    m.fn(16, "CLIPCURSOR", &aClipCursor);
    m.fn(17, "GETCURSORPOS", &aGetCursorPos);
    m.fn(18, "SETCAPTURE", &aSetCapture);
    m.fn(19, "RELEASECAPTURE", &aReleaseCapture);
    m.fn(20, "SETDOUBLECLICKTIME", &aSetDoubleClickTime);
    m.fn(21, "GETDOUBLECLICKTIME", &aGetDoubleClickTime);
    m.fn(22, "SETFOCUS", &aSetFocus);
    m.fn(23, "GETFOCUS", &aGetFocus);
    m.fn(59, "SETACTIVEWINDOW", &aSetActiveWindow);
    m.fn(60, "GETACTIVEWINDOW", &aGetActiveWindow);
    m.fn(69, "SETCURSOR", &aSetCursor);
    m.fn(70, "SETCURSORPOS", &aSetCursorPos);
    m.fn(71, "SHOWCURSOR", &aShowCursor);
    m.fn(106, "GETKEYSTATE", &aGetKeyState);
    m.fn(163, "CREATECARET", &aCreateCaret);
    m.fn(164, "DESTROYCARET", &aDestroyCaret);
    m.fn(165, "SETCARETPOS", &aSetCaretPos);
    m.fn(166, "HIDECARET", &aHideCaret);
    m.fn(167, "SHOWCARET", &aShowCaret);
    m.fn(168, "SETCARETBLINKTIME", &aSetCaretBlinkTime);
    m.fn(169, "GETCARETBLINKTIME", &aGetCaretBlinkTime);
    m.fn(177, "LOADACCELERATORS", &aLoadAccelerators);
    m.fn(178, "TRANSLATEACCELERATOR", &aTranslateAccelerator);
    m.fn(183, "GETCARETPOS", &aGetCaretPos);
    m.fn(186, "SWAPMOUSEBUTTON", &aSwapMouseButton);
    m.fn(188, "SETSYSMODALWINDOW", &aSetSysModalWindow);
    m.fn(189, "GETSYSMODALWINDOW", &aGetSysModalWindow);
    m.fn(222, "GETKEYBOARDSTATE", &aGetKeyboardState);
    m.fn(223, "SETKEYBOARDSTATE", &aSetKeyboardState);
    m.fn(226, "LOCKINPUT", &aLockInput);
    m.fn(236, "GETCAPTURE", &aGetCapture);
    m.fn(247, "GETCURSOR", &aGetCursor);
    m.fn(249, "GETASYNCKEYSTATE", &aGetAsyncKeyState);
    m.raw(289, "KEYBD_EVENT", 0, &aKeybdEvent);
    m.raw(299, "MOUSE_EVENT", 0, &aMouseEvent);
    m.fn(309, "GETCLIPCURSOR", &aGetClipCursor);
    m.fn(331, "ENABLEHARDWAREINPUT", &aEnableHardwareInput);
    m.fn(337, "GETMOUSEEVENTPROC", &aGetMouseEventProc);
    m.fn(464, "DRAGOBJECT", &aDragObject);
    m.fn(465, "DRAGDETECT", &aDragDetect);
    m.raw(481, "HARDWARE_EVENT", 0, &aHardwareEvent);
    g_keys[VK_NUMLOCK] = 1;
}
}  // namespace user

// ==== host side ===================================================================================
void hostevents::post(InputEvent e) {
    using namespace user;
    // With Ctrl the Pause key is Break, a key of its own. It stays that one until it is released.
    if (e.type == InputEvent::KeyDown && e.vk == VK_PAUSE && e.ctrl) g_breakDown = true;
    if ((e.type == InputEvent::KeyDown || e.type == InputEvent::KeyUp) && e.vk == VK_PAUSE && g_breakDown) {
        if (e.type == InputEvent::KeyUp) g_breakDown = false;
        e.vk = VK_CANCEL;
        e.scan = 0x46;
        e.extended = true;
    }
    if (e.type == InputEvent::KeyDown && !e.repeat) g_pressedSince[e.vk] = true;
    if (e.type == InputEvent::MouseDown && e.button >= 0 && e.button < 3) {
        g_mouseDown[e.button] = true;
        g_pressedSince[e.button == 0 ? VK_LBUTTON : e.button == 1 ? VK_RBUTTON : VK_MBUTTON] = true;
    }
    if (e.type == InputEvent::MouseUp && e.button >= 0 && e.button < 3) g_mouseDown[e.button] = false;
    u32 now = sched::ticks();
    {
        std::lock_guard<std::mutex> lk(g_inboxMu);
        if (!g_inbox.empty() && g_inbox.back().e.type == e.type && g_inbox.back().e.win == e.win &&
            (e.type == InputEvent::MouseMove || e.type == InputEvent::WindowMoved || e.type == InputEvent::WindowResized)) {
            g_inbox.back() = {std::move(e), now};   // whoever reads the inbox has been woken already
            return;
        }
        g_inbox.push_back({std::move(e), now});
    }
    sched::wakeAll();
}
