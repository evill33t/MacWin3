// The script interpreter and the main loop of the headless platform.
#include "platform/mac/cocoa.h"

#include <mach/mach.h>
#include <poll.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "common/guestclock.h"
#include "core/memory.h"
#include "core/task.h"
#include "platform/headless/headless_internal.h"
#include "platform/mac/imaging.h"
#include "platform/mac/theme.h"
#include "platform/mainwait.h"

namespace user {
// Dump of the guest window tree. USER may provide the real one.
__attribute__((weak)) std::string debugTree() { return "(window tree not available)\n"; }
}

namespace headless {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

std::unique_ptr<Platform> create(const Options& o) {
    [NSApplication sharedApplication];                                    // theme rendering uses AppKit controls
    NSApp.activationPolicy = NSApplicationActivationPolicyProhibited;    // no Dock icon, never active
    theme::setMainExecutor([](std::function<void()> f) { mainexec::run(f); });
    return std::make_unique<HeadlessPlatform>(o);
}

namespace {

u64 cpuMicros() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return u64(u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1000000 + u64(u.ru_utime.tv_usec + u.ru_stime.tv_usec);
}

// True when a thread other than the caller wants the CPU, also when the Mac is too busy to give it one.
bool otherThreadsRunnable() {
    thread_act_array_t list = nullptr;
    mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &list, &n) != KERN_SUCCESS) return false;
    const thread_t self = pthread_mach_thread_np(pthread_self());
    bool any = false;
    for (mach_msg_type_number_t i = 0; i < n; ++i) {
        thread_basic_info_data_t info{};
        mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
        if (list[i] != self && !any && thread_info(list[i], THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count) == KERN_SUCCESS)
            any = info.run_state == TH_STATE_RUNNING;
        mach_port_deallocate(mach_task_self(), list[i]);
    }
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(list), n * sizeof(thread_t));
    return any;
}

struct Engine {
    HeadlessPlatform& p = *g_headless;
    int line = 0, failures = 0;
    std::string target;                 // "" = screen coordinates
    bool targetActive = false;
    bool ended = false;                 // quit seen

    // ---- time ------------------------------------------------------------------------------------
    // Serves the guest for a while; stops early once done() holds.
    bool serve(int ms, const std::function<bool()>& done = {}) {
        auto end = Clock::now() + milliseconds(ms);
        for (;;) {
            auto slice = std::min(end, Clock::now() + milliseconds(10));
            bool ok = mainexecDrainUntil(slice, [&] { return done && done(); });
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);           // main queue blocks, timers
            chooseActive();
            if (ok) return true;
            if (Clock::now() >= end) return done && done();
            if (!done && !sched::anyAlive()) return false;
        }
    }

    // Idle = for `quiet` ms nothing was drawn or requested and the process used next to no CPU time. A guest
    // that waits for its share of a loaded Mac uses none either, but its thread stays runnable or it keeps the
    // baton (while it waits for the main thread); a program that polls for messages does so for short moments only.
    bool idle(int quiet, int timeout) {
        auto end = Clock::now() + milliseconds(timeout), last = Clock::now();
        int runnable = 0;                    // samples in a row
        u64 act = p.activity, cpu = cpuMicros();
        auto mark = Clock::now();
        while (Clock::now() < end) {
            if (!sched::anyAlive()) return true;
            serve(5);
            auto now = Clock::now();
            u64 a = p.activity, c = cpuMicros();
            auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - mark).count();
            runnable = otherThreadsRunnable() || !sched::resting() ? runnable + 1 : 0;
            if (a != act || double(c - cpu) > 0.35 * double(us) || runnable >= 3) last = now;
            act = a;
            cpu = c;
            mark = now;
            if (now - last >= milliseconds(quiet)) return true;
        }
        return false;
    }

    // The desktop gives the focus to another window when the active one goes away and the guest does
    // not choose one itself.
    void chooseActive() {
        InputEvent e{};
        {
            std::lock_guard<std::mutex> lk(p.mu);
            if (!p.activePending) return;
            if (p.active) { p.activePending = false; return; }
            if (Clock::now() - p.activeLost < milliseconds(120)) return;
            p.activePending = false;
            for (const HWinRef& w : p.z)
                if (w->visible && !w->minimized && w->enabled && w->desc.hasCaption) {
                    p.active = w->id;
                    e.type = InputEvent::Activate;
                    e.win = w->id;
                    e.flag = true;
                    break;
                }
        }
        if (e.win) hostevents::post(e);
    }

    // ---- helpers ---------------------------------------------------------------------------------
    void fail(const std::string& why) {
        ++failures;
        p.out("FAIL", (line ? "line " + std::to_string(line) + ": " : "") + why);
    }
    static bool containsNoCase(const std::string& hay, const std::string& needle) {
        return itemKey(hay).find(itemKey(needle)) != std::string::npos || hay.find(needle) != std::string::npos;
    }
    HWinRef findTitle(const std::string& t) {
        std::lock_guard<std::mutex> lk(p.mu);
        for (const HWinRef& w : p.z) if (w->visible && w->desc.title == t) return w;      // "Notepad" before "Notepad - A"
        for (const HWinRef& w : p.z) if (w->visible && containsNoCase(w->desc.title, t)) return w;
        return nullptr;
    }
    HWinRef targetWin() {
        if (targetActive || target.empty()) { std::lock_guard<std::mutex> lk(p.mu); return p.topWindow(); }
        return findTitle(target);
    }
    bool toScreen(Point& pt) {
        if (target.empty() && !targetActive) return true;
        HWinRef w = targetWin();
        if (!w) { fail("no window \"" + target + "\""); return false; }
        std::lock_guard<std::mutex> lk(p.mu);
        pt.x += w->desc.frame.left;
        pt.y += w->desc.frame.top + (w->desc.hasCaption ? HeadlessPlatform::kCaption : 0);
        return true;
    }
    HostWin focusWin() { std::lock_guard<std::mutex> lk(p.mu); HWinRef w = p.topWindow(); return w ? w->id : 0; }

    // ---- mouse -----------------------------------------------------------------------------------
    bool shift = false, ctrl = false, alt = false;
    void postMouse(InputEvent::Type t, HostWin w, int button, int clicks = 1) {
        InputEvent e{};
        e.type = t;
        e.win = w;
        { std::lock_guard<std::mutex> lk(p.mu); e.x = p.cursor.x; e.y = p.cursor.y; }
        e.button = button;
        e.clicks = clicks;
        e.shift = shift;
        e.ctrl = ctrl;
        e.alt = alt;
        hostevents::post(e);
    }
    HostWin mouseTarget() {
        std::lock_guard<std::mutex> lk(p.mu);
        if (p.capture) return p.capture;
        HWinRef w = p.windowAt(p.cursor);
        if (!w || !w->enabled) return 0;
        if (w->desc.hasCaption && p.cursor.y < w->desc.frame.top + HeadlessPlatform::kCaption) return 0;
        return w->id;
    }
    void moveTo(Point pt) {
        { std::lock_guard<std::mutex> lk(p.mu); p.cursor = pt; }
        if (HostWin w = mouseTarget()) postMouse(InputEvent::MouseMove, w, 0);
    }
    static constexpr u8 kVkButton[3] = {1, 2, 4};
    // Returns the window a press belongs to; 0 when it hit the title bar, the desktop or a disabled window.
    HostWin press(int button, int clicks) {
        HWinRef w;
        bool caption = false, blocked = false, activate = false;
        Rect f;
        HostWin cap;
        {
            std::lock_guard<std::mutex> lk(p.mu);
            w = p.windowAt(p.cursor);
            cap = p.capture;
            if (w) {
                f = w->desc.frame;
                blocked = !w->enabled;
                caption = w->desc.hasCaption && p.cursor.y < f.top + HeadlessPlatform::kCaption;
                if (!blocked && p.active != w->id && !(w->desc.popup && w->desc.owner)) {
                    p.active = w->id;
                    p.raiseLocked(w->id, 0);
                    activate = true;
                }
            }
        }
        if (activate) {
            InputEvent e{};
            e.type = InputEvent::Activate;
            e.win = w->id;
            e.flag = true;
            hostevents::post(e);
        }
        if (cap) { p.keys[kVkButton[button]] = 1; postMouse(InputEvent::MouseDown, cap, button, clicks); return cap; }
        if (!w) return 0;
        if (blocked) { p.out("BLOCKED", w->desc.title); return 0; }
        if (caption) {
            int dx = p.cursorPos().x - f.left;
            if (button == 0 && dx >= 8 && dx < 24 && w->desc.closable) simple(InputEvent::WindowClose, w->id);
            else if (button == 0 && dx >= 28 && dx < 44 && w->desc.minimizable) setMinimized(w, true);
            else if (button == 0 && ((dx >= 48 && dx < 64) || clicks == 2) && w->desc.maximizable) simple(InputEvent::WindowZoom, w->id);
            return 0;
        }
        p.keys[kVkButton[button]] = 1;
        postMouse(InputEvent::MouseDown, w->id, button, clicks);
        return w->id;
    }
    void release(HostWin w, int button, int clicks) {
        p.keys[kVkButton[button]] = 0;
        HostWin cap;
        { std::lock_guard<std::mutex> lk(p.mu); cap = p.capture; }
        if (cap || w) postMouse(InputEvent::MouseUp, cap ? cap : w, button, clicks);
    }
    void simple(InputEvent::Type t, HostWin w) {
        InputEvent e{};
        e.type = t;
        e.win = w;
        hostevents::post(e);
    }
    void setMinimized(const HWinRef& w, bool on) {
        {
            std::lock_guard<std::mutex> lk(p.mu);
            w->minimized = on;
            if (on && p.active == w->id) { p.active = 0; p.activePending = true; p.activeLost = Clock::now(); }
            if (!on) { p.active = w->id; p.raiseLocked(w->id, 0); }
        }
        simple(on ? InputEvent::WindowMinimize : InputEvent::WindowRestore, w->id);
    }
    void setFrame(const HWinRef& w, Rect f, bool resized) {
        InputEvent e{};
        {
            std::lock_guard<std::mutex> lk(p.mu);
            w->desc.frame = f;
        }
        e.type = resized ? InputEvent::WindowResized : InputEvent::WindowMoved;
        e.win = w->id;
        e.frame = f;
        e.x = f.left;
        e.y = f.top;
        e.flag = true;
        hostevents::post(e);
        if (resized) { e.type = InputEvent::LiveResizeEnd; hostevents::post(e); }
    }

    // ---- keyboard --------------------------------------------------------------------------------
    void postKey(keymap::Key k, bool down, const std::string& chars = {}, bool repeat = false) {
        InputEvent e{};
        e.type = down ? InputEvent::KeyDown : InputEvent::KeyUp;
        e.win = focusWin();
        e.vk = k.vk;
        e.scan = k.scan;
        e.extended = k.extended;
        e.repeat = repeat;
        e.shift = shift;
        e.ctrl = ctrl;
        e.alt = alt;
        e.chars = chars;
        p.keys[k.vk] = down;
        hostevents::post(e);
    }
    static constexpr keymap::Key kShift{0x10, 0x2A}, kCtrl{0x11, 0x1D}, kAlt{0x12, 0x38};
    bool key(std::string spec, int times) {
        bool s = false, c = false, a = false;
        for (;;) {
            size_t plus = spec.find('+');
            if (plus == std::string::npos || plus == 0 || plus + 1 >= spec.size()) break;
            std::string m = text::upperStr(spec.substr(0, plus));
            if (m == "SHIFT") s = true;
            else if (m == "CTRL" || m == "CONTROL" || m == "CMD") c = true;
            else if (m == "ALT" || m == "OPT") a = true;
            else break;
            spec = spec.substr(plus + 1);
        }
        keymap::Key k = keymap::fromName(spec);
        if (!k) return false;
        if (k.vk == 0x10 || k.vk == 0x11 || k.vk == 0x12) {
            bool& f = k.vk == 0x10 ? shift : k.vk == 0x11 ? ctrl : alt;
            f = true;
            postKey(k, true);
            f = false;
            postKey(k, false);
            return true;
        }
        if (c) { ctrl = true; postKey(kCtrl, true); }
        if (a) { alt = true; postKey(kAlt, true); }
        if (s) { shift = true; postKey(kShift, true); }
        std::string chars;
        if (c && !a) {
            if (u8 ch = keymap::controlChar(k.vk)) chars = char(ch);
        } else {
            if (spec.size() == 1) chars = s ? text::upperStr(spec) : std::string(1, char(text::lower(u8(spec[0]))));
            else if (k.vk == 0x0D) chars = "\r";
            else if (k.vk == 0x09) chars = "\t";
            else if (k.vk == 0x08) chars = "\b";
            else if (k.vk == 0x1B) chars = "\x1B";
            else if (k.vk == 0x20) chars = " ";
        }
        for (int i = 0; i < times; ++i) {
            // Separate presses: auto-repeat may be dropped while the program is busy, a count must hold.
            if (i) { postKey(k, false); serve(4); }
            postKey(k, true, chars);
        }
        postKey(k, false);
        if (s) { shift = false; postKey(kShift, false); }
        if (a) { alt = false; postKey(kAlt, false); }
        if (c) { ctrl = false; postKey(kCtrl, false); }
        return true;
    }
    void typeText(const std::string& utf8Text) {
        for (char ch : text::fromUtf8(utf8Text)) {
            keymap::Typed t = keymap::forChar(u8(ch));
            if (!t.key) {
                InputEvent e{};
                e.type = InputEvent::Char;
                e.win = focusWin();
                e.chars = std::string(1, ch);
                hostevents::post(e);
                continue;
            }
            if (t.shift) { shift = true; postKey(kShift, true); }
            postKey(t.key, true, std::string(1, ch == '\n' ? '\r' : ch));
            postKey(t.key, false);
            if (t.shift) { shift = false; postKey(kShift, false); }
            serve(1);
        }
    }

    // ---- menus -----------------------------------------------------------------------------------
    static const MenuModel* findSub(const MenuModel* m, HMENU16 h, int depth = 0) {
        if (!m || depth > 12) return nullptr;
        if (m->hmenu == h) return m;
        for (const auto& i : m->items) if (const MenuModel* r = findSub(i.sub.get(), h, depth + 1)) return r;
        return nullptr;
    }
    static int findItem(const MenuModel& m, const std::string& name) {
        if (name.size() > 1 && name[0] == '#') { int n = atoi(name.c_str() + 1) - 1; return n >= 0 && size_t(n) < m.items.size() ? n : -1; }
        std::string k = itemKey(name);
        for (size_t i = 0; i < m.items.size(); ++i) if (!m.items[i].separator && itemKey(m.items[i].text) == k) return int(i);
        for (size_t i = 0; i < m.items.size(); ++i) if (!m.items[i].separator && itemKey(m.items[i].text).starts_with(k)) return int(i);
        return -1;
    }
    static std::string names(const MenuModel& m) {
        std::string s;
        for (const auto& i : m.items) if (!i.separator) s += (s.empty() ? "" : ", ") + i.text;
        return s;
    }
    static std::vector<std::string> splitPath(const std::string& path) {
        std::vector<std::string> v(1);
        for (size_t i = 0; i < path.size(); ++i) {
            if (path[i] == '\\' && i + 1 < path.size() && path[i + 1] == '/') v.back() += path[++i];
            else if (path[i] == '/') v.emplace_back();
            else v.back() += path[i];
        }
        return v;
    }
    // choose = false: the pointer only comes to the item of the pop-up menu.
    void menu(const std::string& path, bool choose = true) {
        std::vector<std::string> parts = splitPath(path);
        std::shared_ptr<Popup> pop;
        { std::lock_guard<std::mutex> lk(p.mu); pop = p.popup; }
        if (pop) {
            const MenuModel* m = pop->model.get();
            u16 id = 0;
            for (size_t i = 0; i < parts.size() && m; ++i) {
                int n = findItem(*m, parts[i]);
                if (n < 0) { fail("no item \"" + parts[i] + "\" in the pop-up menu: " + names(*m)); return; }
                const MenuItemModel& it = m->items[size_t(n)];
                if (choose && !it.enabled) { fail("\"" + it.text + "\" is disabled"); return; }
                hostevents::menuHighlight(pop->owner, m->hmenu, it.sub ? it.sub->hmenu : it.id, it.sub ? 0x8090 : 0x8080);
                id = it.id;
                m = it.sub.get();
            }
            if (choose) p.answerPopup(id);
            return;
        }
        if (!choose) { fail("no pop-up menu is open"); return; }
        bool enabled = true;
        HWinRef w;
        if (target.empty() || targetActive) { std::lock_guard<std::mutex> lk(p.mu); w = p.menuOwner(&enabled); }
        else if ((w = findTitle(target))) enabled = w->enabled;
        std::shared_ptr<MenuModel> model;
        if (w) { std::lock_guard<std::mutex> lk(p.mu); model = w->menu; }
        if (!model) { fail("no menu bar"); return; }
        if (!enabled) { fail("the menu bar is disabled by a modal dialog"); return; }
        const MenuModel* m = model.get();
        std::vector<std::shared_ptr<MenuModel>> keep{model};
        for (size_t i = 0; i < parts.size(); ++i) {
            int n = findItem(*m, parts[i]);
            if (n < 0) { fail("no menu item \"" + parts[i] + "\"; there are: " + names(*m)); hostevents::menuClosed(w->id); return; }
            const MenuItemModel it = m->items[size_t(n)];
            if (!it.enabled) { fail("menu item \"" + it.text + "\" is disabled"); hostevents::menuClosed(w->id); return; }
            if (it.sub) {
                hostevents::menuHighlight(w->id, m->hmenu, it.sub->hmenu, 0x8090);
                if (i + 1 == parts.size()) { fail("\"" + it.text + "\" is a submenu"); return; }
                HMENU16 h = it.sub->hmenu;
                std::shared_ptr<MenuModel> fresh = hostevents::menuWillOpen(w->id, h, n, i == 0);
                const MenuModel* next = fresh ? findSub(fresh.get(), h) : nullptr;
                if (!next && fresh && i == 0 && size_t(n) < fresh->items.size()) next = fresh->items[size_t(n)].sub.get();
                if (next) keep.push_back(fresh);
                m = next ? next : it.sub.get();
                keep.push_back(it.sub);
                continue;
            }
            if (i + 1 != parts.size()) { fail("\"" + it.text + "\" has no submenu"); return; }
            hostevents::menuHighlight(w->id, m->hmenu, it.id, 0x8080);
            hostevents::menuClosed(w->id);
            InputEvent e{};
            e.type = InputEvent::MenuCommand;
            e.win = w->id;
            e.id = it.id;
            e.hmenu = m->hmenu;
            hostevents::post(e);
        }
    }
    static void dumpMenu(const MenuModel& m, int depth, std::string& s) {
        for (const auto& i : m.items) {
            s.append(size_t(depth) * 2, ' ');
            if (i.separator) { s += "---\n"; continue; }
            s += i.text.empty() ? (i.image ? "(bitmap)" : "(no text)") : i.text;
            if (!i.accel.empty()) s += "  [" + i.accel + "]";
            if (!i.sub) s += "  #" + std::to_string(i.id);
            if (i.checked) s += " *";
            if (!i.enabled) s += " (disabled)";
            s += "\n";
            if (i.sub) dumpMenu(*i.sub, depth + 1, s);
        }
    }
    void block(const char* name, const std::string& s) {
        printf("%s BEGIN\n%s%s END\n", name, s.c_str(), name);
        fflush(stdout);
    }

    // ---- commands --------------------------------------------------------------------------------
    static std::vector<std::string> split(const std::string& l) {
        std::vector<std::string> v;
        for (size_t i = 0; i < l.size();) {
            if (l[i] == ' ' || l[i] == '\t') { ++i; continue; }
            std::string t;
            if (l[i] == '"') {
                for (++i; i < l.size() && l[i] != '"'; ++i) {
                    if (l[i] == '\\' && i + 1 < l.size() && (l[i + 1] == '"' || l[i + 1] == '\\')) ++i;
                    else if (l[i] == '\\' && i + 1 < l.size() && l[i + 1] == 'n') { t += '\n'; ++i; continue; }
                    t += l[i];
                }
                ++i;
            } else {
                while (i < l.size() && l[i] != ' ' && l[i] != '\t') t += l[i++];
            }
            v.push_back(t);
        }
        return v;
    }

    void run(const std::string& raw) {
        std::string l = raw;
        while (!l.empty() && (l.back() == '\r' || l.back() == '\n' || l.back() == ' ')) l.pop_back();
        size_t b = l.find_first_not_of(" \t");
        if (b == std::string::npos || l[b] == '#') return;
        l = l.substr(b);
        if (p.opt.verbose) p.out(">", l);
        std::vector<std::string> a = split(l);
        std::string cmd = a[0];
        // Free text commands take the rest of the line unless it is quoted.
        auto rest = [&]() -> std::string {
            size_t s = l.find_first_of(" \t");
            if (s == std::string::npos) return "";
            s = l.find_first_not_of(" \t", s);
            if (s == std::string::npos) return "";
            return l[s] == '"' && a.size() == 2 ? a[1] : l.substr(s);
        };
        auto num = [&](size_t i, int def) { return i < a.size() ? atoi(a[i].c_str()) : def; };
        auto has = [&](const char* w, size_t from) { return std::find(a.begin() + long(std::min(from, a.size())), a.end(), w) != a.end(); };
        auto settle = [&] { serve(3); idle(25, 1500); };
        auto holdModifiers = [&](size_t from) {
            if (has("shift", from)) { shift = true; postKey(kShift, true); }
            if (has("ctrl", from)) { ctrl = true; postKey(kCtrl, true); }
        };
        auto releaseModifiers = [&] {
            if (ctrl) { ctrl = false; postKey(kCtrl, false); }
            if (shift) { shift = false; postKey(kShift, false); }
        };
        auto need = [&](size_t n) { if (a.size() > n) return true; fail(cmd + ": missing argument"); return false; };

        if (cmd == "wait" || cmd == "sleep") serve(num(1, 100));
        else if (cmd == "clock") { if (!guestclock::set(rest().c_str())) fail("clock: expected [YYYY-MM-DD] HH:MM[:SS]"); }
        else if (cmd == "idle") { if (!idle(num(1, 150), num(2, 10000))) p.out("NOTE", "still busy after " + std::to_string(num(2, 10000)) + " ms"); }
        else if (cmd == "log" || cmd == "echo") p.out("LOG", rest());
        else if (cmd == "screenshot") {
            if (!need(1)) return;
            std::filesystem::path f = a[1];
            if (f.is_relative() && !p.opt.screenshotDir.empty()) f = std::filesystem::path(p.opt.screenshotDir) / f;
            HostWin only = 0;
            if (has("window", 2)) { HWinRef w = targetWin(); if (!w) { fail("no window to capture"); return; } only = w->id; }
            std::error_code ec;
            if (f.has_parent_path()) std::filesystem::create_directories(f.parent_path(), ec);
            if (writeScreenshot(f.string(), only)) p.out("SCREENSHOT", f.string());
            else fail("cannot write " + f.string());
        } else if (cmd == "window") {
            std::string t = rest();
            targetActive = t == "@active";
            target = targetActive || t == "@screen" ? "" : t;
            if (!target.empty() && !findTitle(target)) fail("no window \"" + target + "\"");
        } else if (cmd == "move") {
            Point pt{num(1, 0), num(2, 0)};
            if (toScreen(pt)) { moveTo(pt); settle(); }
        } else if (cmd == "click") {
            Point pt{num(1, 0), num(2, 0)};
            if (!need(2) || !toScreen(pt)) return;
            int button = has("right", 3) ? 1 : has("middle", 3) ? 2 : 0;
            holdModifiers(3);
            moveTo(pt);
            serve(3);
            HostWin w = press(button, 1);
            serve(12);
            release(w, button, 1);
            if (has("double", 3)) {
                serve(12);
                w = press(button, 2);
                serve(8);
                release(w, button, 2);
            }
            releaseModifiers();
            settle();
        } else if (cmd == "down" || cmd == "up") {
            // Button state held across commands, e.g. to photograph a pressed control.
            static HostWin held = 0;
            if (a.size() > 2) { Point pt{num(1, 0), num(2, 0)}; if (!toScreen(pt)) return; moveTo(pt); serve(3); }
            if (cmd == "down") { holdModifiers(1); held = press(has("right", 1) ? 1 : 0, 1); }
            else { release(held, has("right", 1) ? 1 : 0, 1); releaseModifiers(); }
            settle();
        } else if (cmd == "drag") {
            Point p1{num(1, 0), num(2, 0)}, p2{num(3, 0), num(4, 0)};
            if (!need(4) || !toScreen(p1) || !toScreen(p2)) return;
            int button = has("right", 5) ? 1 : 0;
            holdModifiers(5);
            moveTo(p1);
            serve(3);
            HWinRef hit;
            Rect f;
            bool caption;
            {
                std::lock_guard<std::mutex> lk(p.mu);
                hit = p.windowAt(p1);
                f = hit ? hit->desc.frame : Rect{};
                caption = hit && hit->desc.hasCaption && p1.y < f.top + HeadlessPlatform::kCaption;
            }
            HostWin w = press(button, 1);
            serve(12);
            constexpr int kSteps = 10;
            for (int i = 1; i <= kSteps; ++i) {
                Point at{p1.x + (p2.x - p1.x) * i / kSteps, p1.y + (p2.y - p1.y) * i / kSteps};
                { std::lock_guard<std::mutex> lk(p.mu); p.cursor = at; }
                if (caption) setFrame(hit, f.offset(at.x - p1.x, at.y - p1.y), false);
                else { HostWin c; { std::lock_guard<std::mutex> lk(p.mu); c = p.capture; } if (c || w) postMouse(InputEvent::MouseMove, c ? c : w, button); }
                serve(6);
            }
            release(w, button, 1);
            releaseModifiers();
            settle();
        } else if (cmd == "wheel") {
            InputEvent e{};
            e.type = InputEvent::Wheel;
            e.delta = num(1, 1);
            if (a.size() > 3) { Point pt{num(2, 0), num(3, 0)}; if (!toScreen(pt)) return; moveTo(pt); }
            e.win = mouseTarget();
            Point c = p.cursorPos();
            e.x = c.x;
            e.y = c.y;
            hostevents::post(e);
            settle();
        } else if (cmd == "key") {
            if (!need(1)) return;
            if (!key(a[1], std::max(1, num(2, 1)))) fail("unknown key " + a[1]);
            settle();
        } else if (cmd == "type") { typeText(rest()); settle(); }
        else if (cmd == "menu" || cmd == "popup") {
            std::string path = rest();
            if (path == "@cancel") p.answerPopup(0);
            else menu(path);
            settle();
        } else if (cmd == "highlight") {
            menu(rest(), false);
            settle();
        } else if (cmd == "menus") {
            std::string s;
            std::lock_guard<std::mutex> lk(p.mu);
            bool en = true;
            HWinRef w = p.menuOwner(&en);
            if (p.popup) dumpMenu(*p.popup->model, 0, s);
            else if (w) dumpMenu(*w->menu, 0, s);
            block(en ? "MENUS" : "MENUS-DISABLED", s);
        } else if (cmd == "windows") {
            std::string s;
            std::lock_guard<std::mutex> lk(p.mu);
            for (const HWinRef& w : p.z) {
                char buf[256];
                const Rect& f = w->desc.frame;
                snprintf(buf, sizeof buf, "%u hwnd=%04x frame=%d,%d,%d,%d size=%dx%d owner=%u%s%s%s%s%s%s%s%s", w->id, w->desc.hwnd, f.left, f.top, f.right,
                         f.bottom, f.w(), f.h(), w->desc.owner, w->id == p.active ? " active" : "", w->visible ? "" : " hidden", w->minimized ? " minimized" : "",
                         w->maximized ? " maximized" : "", w->enabled ? "" : " disabled", w->desc.dialog ? " dialog" : "", w->desc.popup ? " popup" : "",
                         w->desc.hasCaption ? "" : " nocaption");
                s += std::string(buf) + " \"" + w->desc.title + "\"\n";
            }
            block("WINDOWS", s);
        } else if (cmd == "tree") {
            auto text = std::make_shared<std::string>();
            auto done = std::make_shared<std::atomic<bool>>(false);
            InputEvent e{};
            e.type = InputEvent::Call;
            e.win = focusWin();
            e.call = [text, done] { *text = user::debugTree(); *done = true; };
            hostevents::post(e);
            if (serve(3000, [&] { return done->load(); })) block("TREE", *text);
            else fail("tree: the program does not answer");
        } else if (cmd == "answer") {
            std::lock_guard<std::mutex> lk(p.mu);
            p.answers.push_back(rest());
        } else if (cmd == "emulate-dialogs") p.emulateDialogs = rest() != "off";
        else if (cmd == "close" || cmd == "zoom") {
            HWinRef w = targetWin();
            if (!w) { fail("no window"); return; }
            simple(cmd == "close" ? InputEvent::WindowClose : InputEvent::WindowZoom, w->id);
            settle();
        } else if (cmd == "minimize" || cmd == "restore") {
            HWinRef w = targetWin();
            if (cmd == "restore" && !(w && w->minimized)) { std::lock_guard<std::mutex> lk(p.mu); for (const HWinRef& h : p.z) if (h->visible && h->minimized) { w = h; break; } }
            if (!w) { fail("no window"); return; }
            setMinimized(w, cmd == "minimize");
            settle();
        } else if (cmd == "resize" || cmd == "moveto") {
            HWinRef w = targetWin();
            if (!need(2)) return;
            if (!w) { fail("no window"); return; }
            Rect f;
            { std::lock_guard<std::mutex> lk(p.mu); f = w->desc.frame; }
            if (cmd == "resize") { f.right = f.left + num(1, f.w()); f.bottom = f.top + num(2, f.h()); setFrame(w, f, true); }
            else setFrame(w, f.offset(num(1, 0) - f.left, num(2, 0) - f.top), false);
            settle();
        } else if (cmd == "open") {                 // documents opened in the Finder while the program runs
            std::vector<std::string> files;
            for (size_t i = 1; i < a.size(); ++i) files.push_back(std::filesystem::absolute(a[i]).string());
            HWinRef w = targetWin();
            if (p.opt.openFiles) p.opt.openFiles(w ? w->id : 0, files);
            settle();
        } else if (cmd == "drop") {
            InputEvent e{};
            e.type = InputEvent::DropFiles;
            for (size_t i = 1; i < a.size(); ++i) e.paths.push_back(std::filesystem::absolute(a[i]).string());
            Point c = p.cursorPos();
            HWinRef w = targetWin();
            e.win = w ? w->id : 0;
            e.x = c.x;
            e.y = c.y;
            hostevents::post(e);
            settle();
        } else if (cmd == "set-clipboard") { ClipboardData d; d.textUtf8 = rest(); p.setClipboard(d); }
        else if (cmd == "set-clipboard-image") {
            NSData* file = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:rest().c_str()] ?: @""];
            NSBitmapImageRep* rep = file ? [NSBitmapImageRep imageRepWithData:file] : nil;
            if (!rep.CGImage) { fail("cannot read " + rest()); return; }
            ClipboardData d;
            d.image = imaging::fromCGImage(rep.CGImage, int(rep.pixelsWide), int(rep.pixelsHigh));
            p.setClipboard(d);
        } else if (cmd == "clipboard") {
            ClipboardData d = p.getClipboard();
            if (a.size() > 1 && d.image) {
                CGImageRef img = imaging::createCGImage(d.image);
                if (!imaging::writePng(img, a[1])) fail("cannot write " + a[1]);
                CGImageRelease(img);
            }
            p.out("CLIPBOARD", (d.textUtf8 ? "text|" + *d.textUtf8 : std::string("-")) + (d.image ? "|image " + std::to_string(d.image.w) + "x" + std::to_string(d.image.h) : ""));
        } else if (cmd == "pixel") {
            Point pt{num(1, 0), num(2, 0)};
            if (!need(2) || !toScreen(pt)) return;
            char buf[32];
            // On a loaded Mac a program may still be drawing when it looks idle; only a wrong pixel costs the second.
            if (a.size() > 3) serve(1000, [&] { return pixelAt(pt) == u32(strtoul(a[3].c_str(), nullptr, 16)); });
            snprintf(buf, sizeof buf, "%06X", pixelAt(pt));
            p.out("PIXEL", buf);
            if (a.size() > 3 && strtoul(a[3].c_str(), nullptr, 16) != strtoul(buf, nullptr, 16)) fail("pixel is " + std::string(buf) + ", expected " + a[3]);
        } else if (cmd == "expect-window" || cmd == "expect-no-window") {
            if (!need(1)) return;
            bool want = cmd == "expect-window";
            if (!serve(num(2, 5000), [&] { return (findTitle(a[1]) != nullptr) == want; }))
                fail(want ? "window \"" + a[1] + "\" did not appear" : "window \"" + a[1] + "\" is still open");
            else settle();
        } else if (cmd == "expect-log") {
            if (!need(1)) return;
            bool ok = serve(num(2, 5000), [&] {
                std::lock_guard<std::mutex> lk(p.mu);
                for (; p.logSeen < p.log.size(); ++p.logSeen)
                    if (p.log[p.logSeen].find(a[1]) != std::string::npos && !p.log[p.logSeen].starts_with(">")) { ++p.logSeen; return true; }
                return false;
            });
            if (!ok) fail("no log line with \"" + a[1] + "\"");
        } else if (cmd == "expect-exit") {
            if (!serve(num(1, 5000), [] { return !sched::anyAlive(); })) fail("the program is still running");
        } else if (cmd == "quit") { quit(); }
        else if (cmd == "kill") { ended = true; }
        else fail("unknown command " + cmd);
    }

    void quit() {
        p.answerPopup(0);
        if (sched::anyAlive()) {
            InputEvent e{};
            e.type = InputEvent::QuitRequest;
            e.win = focusWin();
            hostevents::post(e);
            if (!serve(3000, [] { return !sched::anyAlive(); })) p.out("NOTE", "the program did not quit in time");
        }
        ended = true;
    }
};

// Yields script lines without blocking the guest: stdin is polled.
struct Source {
    std::ifstream file;
    bool useStdin = false, eof = false, any = false;
    std::string buf;
    bool next(std::string& line, const std::function<void()>& idle) {
        if (!useStdin) return bool(std::getline(file, line));
        for (;;) {
            size_t nl = buf.find('\n');
            if (nl != std::string::npos) { line = buf.substr(0, nl); buf.erase(0, nl + 1); any = true; return true; }
            if (eof) { if (buf.empty()) return false; line = std::move(buf); buf.clear(); any = true; return true; }
            pollfd pf{0, POLLIN, 0};
            if (poll(&pf, 1, 0) > 0) {
                char tmp[4096];
                ssize_t n = read(0, tmp, sizeof tmp);
                if (n > 0) buf.append(tmp, size_t(n));
                else eof = true;
                continue;
            }
            idle();
            if (!sched::anyAlive()) return false;
        }
    }
};
}  // namespace

int run() {
    HeadlessPlatform& p = *g_headless;
    Engine e;
    Source src;
    const std::string& name = p.opt.script;
    bool have = false;
    if (name == "-" || (name.empty() && !isatty(0))) {
        src.useStdin = have = true;
    } else if (!name.empty()) {
        src.file.open(name);
        if (!src.file) { fprintf(stderr, "macwin3: cannot read script %s\n", name.c_str()); return 2; }
        have = true;
    }
    p.scripted = have;
    e.serve(1);
    std::string line;
    @autoreleasepool {
        while (have && !e.ended && src.next(line, [&] { e.serve(20, [] { return !sched::anyAlive(); }); })) {
            ++e.line;
            @autoreleasepool { e.run(line); }
        }
    }
    e.line = 0;
    bool ranAnything = !src.useStdin || src.any;
    if (!have || !ranAnything) {
        p.scripted = false;
        e.p.answerPopup(0);
        while (sched::anyAlive()) e.serve(50, [] { return !sched::anyAlive(); });   // plain unattended run
    } else if (!e.ended) {
        e.quit();
    }
    std::lock_guard<std::mutex> lk(p.mu);
    return e.failures ? 2 : p.crashed ? 4 : 0;
}

}  // namespace headless
