// macwin3 --mac-selftest DIR --script FILE PROGRAM: drives a program through the real AppKit code with
// synthetic events, the way a person would, while every window stays invisible. docs/USAGE.md lists the commands.
#include <mach/mach.h>

#include <sys/resource.h>
#include <sys/sysctl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>

#include "core/memory.h"
#include "platform/mac/imaging.h"
#include "platform/mainwait.h"
#include "platform/mac/selftest.h"

using namespace selftest;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

// Stands in for a drag from the Finder.
@interface MWTestDrag : NSObject <NSDraggingInfo>
@property(nonatomic) NSPasteboard* board;
@property(nonatomic) NSPoint at;
@property(nonatomic, weak) NSWindow* over;
@end
@implementation MWTestDrag
@synthesize draggingFormation, animatesToDestination, numberOfValidItemsForDrop, springLoadingHighlight;
- (NSWindow*)draggingDestinationWindow { return self.over; }
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationEvery; }
- (NSPoint)draggingLocation { return self.at; }
- (NSPoint)draggedImageLocation { return self.at; }
- (NSImage*)draggedImage { return nil; }
- (NSPasteboard*)draggingPasteboard { return self.board; }
- (id)draggingSource { return nil; }
- (NSInteger)draggingSequenceNumber { return 1; }
- (void)slideDraggedImageTo:(NSPoint)p {}
- (void)enumerateDraggingItemsWithOptions:(NSDraggingItemEnumerationOptions)o forView:(NSView*)v classes:(NSArray<Class>*)c
                            searchOptions:(NSDictionary<NSPasteboardReadingOptionKey, id>*)s
                               usingBlock:(void (^)(NSDraggingItem*, NSInteger, BOOL*))b {}
- (void)resetSpringLoading {}
@end

namespace {

struct Script {
    std::vector<std::string> lines;
    std::string target;                        // part of a window title; empty = the key window
    std::atomic<bool> ended{false}, finished{false};
    std::atomic<int> exitCode{0};
    int line = 0;
    // --- main thread
    std::deque<std::string> answers, popups;
    bool popupOpen = false;
    std::vector<std::string> alerts;           // texts shown and not yet expected
    int shots = 0;
    NSEventModifierFlags held = 0;             // modifiers of the running click
    NSWindow* pressed = nil;
};
Script* g_script = nullptr;

void out(const std::string& s) { printf("%s\n", s.c_str()); fflush(stdout); }
void fail(const std::string& why) { ++checks; ++failed; out("FAIL line " + std::to_string(g_script->line) + ": " + why); }

void onMain(const std::function<void()>& f) {
    if (g_script->ended) return;
    mainexec::run([&] { @autoreleasepool { f(); } });
}
bool waitFor(int ms, const std::function<bool()>& cond) {
    for (auto end = Clock::now() + milliseconds(ms);;) {
        bool ok = false;
        onMain([&] { ok = cond(); });
        if (ok || g_script->ended || Clock::now() > end) return ok;
        std::this_thread::sleep_for(milliseconds(8));
    }
}
u64 cpuMicros() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return u64(u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1000000 + u64(u.ru_utime.tv_usec + u.ru_stime.tv_usec);
}
// Nothing was put on the screen and next to no CPU time was used for a while.
void idle(int quiet, int limit) {
    auto end = Clock::now() + milliseconds(limit), last = Clock::now(), mark = last;
    u64 n = g_present.flushes, cpu = cpuMicros();
    int busy = 0;                        // samples in a row; a program that polls is only busy for moments
    while (Clock::now() < end && !g_script->ended) {
        std::this_thread::sleep_for(milliseconds(5));
        auto now = Clock::now();
        u64 m = g_present.flushes, c = cpuMicros();
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - mark).count();
        busy = sched::resting() ? 0 : busy + 1;
        if (m != n || g_mac->drawing() || busy >= 3 || double(c - cpu) > 0.35 * double(us)) last = now;
        n = m; cpu = c; mark = now;
        if (now - last >= milliseconds(quiet)) return;
    }
}
void settle() { idle(40, 1500); }

// ---- windows, main thread ------------------------------------------------------------------------
bool contains(const std::string& hay, const std::string& needle) {
    return [ns(hay) rangeOfString:ns(needle) options:NSCaseInsensitiveSearch].location != NSNotFound;
}
MacWin* findTitle(const std::string& t) {
    for (NSWindow* n in windowsInFront())
        if ([n conformsToProtocol:@protocol(MWHostWindow)] && ((NSWindow<MWHostWindow>*)n).mw && contains(utf8(n.title), t)) return ((NSWindow<MWHostWindow>*)n).mw;
    for (const MacWinRef& w : g_mac->allWindows())
        if (w->win && w->wantVisible && contains(utf8(w->win.title), t)) return w.get();       // minimised
    return nullptr;
}
MacWin* targetWin() { return g_script->target.empty() ? g_mac->mMainWin() : findTitle(g_script->target); }

struct Spot { NSWindow<MWHostWindow>* win = nil; NSPoint at{}; };
// The window a real click would hit: drop-down lists lie on top of the window the coordinates refer to.
Spot spot(int x, int y) {
    Spot s;
    MacWin* w = targetWin();
    if (!w) { fail("no window \"" + g_script->target + "\""); return s; }
    Rect f = g_mac->mGuestFrame(*w);
    Point p{f.left + x, f.top + y + (w->desc.hasCaption ? g_mac->captionHeight() : 0)};
    g_desk.x = p.x;
    g_desk.y = p.y;
    NSPoint c = MacPlatform::toCocoaPoint(p);
    c.y -= 0.5;                                // the middle of the point, not the line above it
    c.x += 0.5;
    for (NSWindow* n in windowsInFront())
        if ([n conformsToProtocol:@protocol(MWHostWindow)] && ((NSWindow<MWHostWindow>*)n).mw && n.isVisible && NSPointInRect(c, n.frame)) {
            s.win = (NSWindow<MWHostWindow>*)n;
            break;
        }
    if (!s.win) s.win = w->win;
    s.at = [s.win convertPointFromScreen:c];
    return s;
}
void send(NSWindow* w, NSEventType t, NSPoint at, NSEventModifierFlags f, int clicks) {
    NSEvent* e = [NSEvent mouseEventWithType:t location:at modifierFlags:f timestamp:NSProcessInfo.processInfo.systemUptime
                                windowNumber:w.windowNumber context:nil eventNumber:0 clickCount:clicks pressure:1];
    [w sendEvent:e];
}
void moveTo(int x, int y) {
    Spot s = spot(x, y);
    if (!s.win) return;
    if (g_script->pressed) {
        send(g_script->pressed, NSEventTypeLeftMouseDragged, [g_script->pressed convertPointFromScreen:[s.win convertPointToScreen:s.at]], g_script->held, 1);
        return;
    }
    // Moves reach the view through its tracking area, which only the window server can trigger.
    NSEvent* e = [NSEvent mouseEventWithType:NSEventTypeMouseMoved location:s.at modifierFlags:g_script->held timestamp:NSProcessInfo.processInfo.systemUptime
                                windowNumber:s.win.windowNumber context:nil eventNumber:0 clickCount:0 pressure:0];
    [s.win.mw->view mouseMoved:e];
}
void press(int x, int y, bool right, int clicks) {
    Spot s = spot(x, y);
    if (!s.win) return;
    if (!right && s.win.canBecomeKeyWindow && !s.win.isKeyWindow) { [s.win orderFront:nil]; testMakeKey(s.win); }
    g_script->pressed = s.win;
    send(s.win, right ? NSEventTypeRightMouseDown : NSEventTypeLeftMouseDown, s.at, g_script->held, clicks);
}
void release(bool right, int clicks) {
    NSWindow* w = g_script->pressed;
    g_script->pressed = nil;
    if (w) send(w, right ? NSEventTypeRightMouseUp : NSEventTypeLeftMouseUp, [w convertPointFromScreen:MacPlatform::toCocoaPoint({g_desk.x, g_desk.y})], g_script->held, clicks);
}

// ---- keyboard, main thread -----------------------------------------------------------------------
struct Named { const char* name; u16 code; unichar ch; };
constexpr Named kKeys[] = {
    {"enter", 0x24, '\r'}, {"return", 0x24, '\r'}, {"tab", 0x30, '\t'}, {"esc", 0x35, 0x1B}, {"space", 0x31, ' '}, {"backspace", 0x33, 0x7F},
    {"del", 0x75, NSDeleteFunctionKey}, {"home", 0x73, NSHomeFunctionKey}, {"end", 0x77, NSEndFunctionKey}, {"pgup", 0x74, NSPageUpFunctionKey},
    {"pgdn", 0x79, NSPageDownFunctionKey}, {"left", 0x7B, NSLeftArrowFunctionKey}, {"right", 0x7C, NSRightArrowFunctionKey},
    {"up", 0x7E, NSUpArrowFunctionKey}, {"down", 0x7D, NSDownArrowFunctionKey}, {"f1", 0x7A, NSF1FunctionKey}, {"f2", 0x78, NSF2FunctionKey},
    {"f3", 0x63, NSF3FunctionKey}, {"f4", 0x76, NSF4FunctionKey}, {"f5", 0x60, NSF5FunctionKey}, {"f6", 0x61, NSF6FunctionKey},
    {"f7", 0x62, NSF7FunctionKey}, {"f8", 0x64, NSF8FunctionKey}, {"f9", 0x65, NSF9FunctionKey}, {"f10", 0x6D, NSF10FunctionKey},
    {"f11", 0x67, NSF11FunctionKey}, {"f12", 0x6F, NSF12FunctionKey}, {"numenter", 0x4C, 0x03},
};
struct ModKey { const char* name; NSEventModifierFlags flag; u16 code; };
constexpr ModKey kMods[] = {{"cmd", NSEventModifierFlagCommand, 0x37}, {"ctrl", NSEventModifierFlagControl, 0x3B},
                            {"opt", NSEventModifierFlagOption, 0x3A}, {"shift", NSEventModifierFlagShift, 0x38}};

// NSApp passes these on only while the app is active, which it never is here.
void flags(NSEventModifierFlags f, u16 code) { [NSApp.keyWindow sendEvent:keyEvent(NSEventTypeFlagsChanged, NSApp.keyWindow, @"", @"", code, f)]; }
enum Phase { kPress = 1, kRepeat = 2, kRelease = 4 };
void stroke(u16 code, NSEventModifierFlags f, unichar special, int phase) {
    NSWindow* w = NSApp.keyWindow;
    if (!w) { fail("no key window"); return; }
    NSEvent* probe = keyEvent(NSEventTypeKeyDown, w, @"", @"", code, f);
    NSString *bare = special ? [NSString stringWithCharacters:&special length:1] : [probe charactersByApplyingModifiers:f & NSEventModifierFlagShift],
             *chars = special ? bare : [probe charactersByApplyingModifiers:f & (NSEventModifierFlagShift | NSEventModifierFlagOption)];
    if (!special && (f & NSEventModifierFlagControl) && bare.length) { unichar c = [bare.lowercaseString characterAtIndex:0] & 0x1F; chars = [NSString stringWithCharacters:&c length:1]; }
    if (special >= 0xF700) f |= NSEventModifierFlagFunction;
    if (phase & (kPress | kRepeat)) [NSApp sendEvent:keyEvent(NSEventTypeKeyDown, w, chars, bare, code, f, phase & kRepeat)];
    // The key goes up in whatever window has the focus by then.
    if (NSWindow* now = phase & kRelease ? NSApp.keyWindow : nil) [NSApp sendEvent:keyEvent(NSEventTypeKeyUp, now, chars, bare, code, f)];
}
bool key(std::string spec, int phase = kPress | kRelease) {
    NSEventModifierFlags f = 0;
    std::vector<const ModKey*> mods;
    for (bool more = true; more;) {
        more = false;
        for (const ModKey& m : kMods)
            if (size_t n = strlen(m.name); spec.size() > n + 1 && spec.compare(0, n, m.name) == 0 && spec[n] == '+') { mods.push_back(&m); spec = spec.substr(n + 1); more = true; }
    }
    u16 code = 0xFFFF;
    unichar special = 0;
    for (const Named& k : kKeys) if (spec == k.name) { code = k.code; special = k.ch; }
    if (code == 0xFFFF && ns(spec).length == 1)
        if (KeyFor k = keyFor([ns(spec) characterAtIndex:0])) { code = k.code; f |= k.mods; }
    if (code == 0xFFFF) return false;
    for (const ModKey* m : mods) {
        f |= m->flag;
        if (phase & kPress) flags(f, m->code);
    }
    stroke(code, f, special, phase);
    if (phase & kRelease)
        for (auto it = mods.rbegin(); it != mods.rend(); ++it) flags(f &= ~(*it)->flag, (*it)->code);
    return true;
}
void typeChar(unichar c) {
    if (c == '\n') { key("enter"); return; }
    KeyFor k = keyFor(c);
    if (!k) { [g_mac->mKeyWin()->view insertText:[NSString stringWithCharacters:&c length:1] replacementRange:NSMakeRange(NSNotFound, 0)]; return; }
    if (k.mods) flags(k.mods, 0x38);
    stroke(k.code, k.mods, 0, kPress | kRelease);
    if (k.mods) flags(0, 0x38);
}

// ---- menus, main thread --------------------------------------------------------------------------
std::vector<std::string> splitPath(const std::string& p) {
    std::vector<std::string> v(1);
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '\\' && i + 1 < p.size()) v.back() += p[++i];
        else if (p[i] == '/') v.emplace_back();
        else v.back() += p[i];
    }
    return v;
}
NSMenuItem* itemIn(NSMenu* m, const std::string& name) {
    NSString* want = [ns(name) stringByReplacingOccurrencesOfString:@"..." withString:@"…"];
    for (NSMenuItem* i in m.itemArray) if ([i.title caseInsensitiveCompare:want] == NSOrderedSame || (i.submenu && [i.submenu.title caseInsensitiveCompare:want] == NSOrderedSame)) return i;
    for (NSMenuItem* i in m.itemArray) if (i.title.length && [i.title.lowercaseString hasPrefix:want.lowercaseString]) return i;
    return nil;
}
// Opens menu after menu like AppKit does while tracking and returns the item at the end of the path.
NSMenuItem* walk(const std::string& path) {
    NSMenu* m = NSApp.mainMenu;
    NSMenuItem* i = nil;
    for (const std::string& part : splitPath(path)) {
        if (!m) { fail("\"" + path + "\": no such submenu"); return nil; }
        if ([m.delegate respondsToSelector:@selector(menuNeedsUpdate:)]) [m.delegate menuNeedsUpdate:m];
        if (m.autoenablesItems) [m update];
        if (!(i = itemIn(m, part))) { fail("no menu item \"" + part + "\" of \"" + path + "\""); return nil; }
        if ([m.delegate respondsToSelector:@selector(menu:willHighlightItem:)]) [m.delegate menu:m willHighlightItem:i];
        m = i.submenu;
    }
    return i;
}
void track(bool on) { [NSNotificationCenter.defaultCenter postNotificationName:on ? NSMenuDidBeginTrackingNotification : NSMenuDidEndTrackingNotification object:NSApp.mainMenu]; }
void choose(const std::string& path) {
    track(true);
    NSMenuItem* i = walk(path);
    if (i && !i.enabled) { fail("menu item \"" + path + "\" is disabled"); i = nil; }
    // AppKit sends the action after the menus are closed.
    SEL a = i.action;
    id t = i.target;
    track(false);
    if (i && ![NSApp sendAction:a to:t from:i]) fail("nobody handles \"" + path + "\"");
}

// ---- panels --------------------------------------------------------------------------------------
std::string oneLine(std::string s) { std::replace(s.begin(), s.end(), '\n', ' '); return s; }

NSModalResponse alertShown(NSAlert* a) {
    [a layout];
    save(snapshot(a.window), "alert-" + std::to_string(++g_script->shots));
    std::string text = oneLine(utf8(a.messageText) + " | " + utf8(a.informativeText)), buttons;
    for (NSButton* b in a.buttons) buttons += (buttons.empty() ? "" : ", ") + utf8(b.title);
    out("ALERT " + text + " [" + buttons + "]");
    g_script->alerts.push_back(text);
    if (g_script->answers.empty()) return NSAlertFirstButtonReturn;
    std::string want = g_script->answers.front();
    g_script->answers.pop_front();
    for (NSUInteger i = 0; i < a.buttons.count; ++i) if ([a.buttons[i].title caseInsensitiveCompare:ns(want)] == NSOrderedSame) return NSAlertFirstButtonReturn + NSInteger(i);
    fail("the alert has no button \"" + want + "\"");
    return NSAlertFirstButtonReturn;
}
NSModalResponse filePanelShown(NSSavePanel* p) {
    bool open = [p isKindOfClass:NSOpenPanel.class];
    std::string types;
    for (UTType* t in p.allowedContentTypes) types += (types.empty() ? "" : ",") + utf8(t.preferredFilenameExtension ? t.preferredFilenameExtension : t.identifier);
    std::string s = std::string("PANEL ") + (open ? "open" : "save") + " title=\"" + utf8(p.title) + "\" name=\"" + utf8(p.nameFieldStringValue) + "\" dir=\"" +
                    utf8(p.directoryURL.path) + "\" types=\"" + types + "\"";
    if (open) s += std::string(((NSOpenPanel*)p).allowsMultipleSelection ? " multi" : "") + (((NSOpenPanel*)p).canChooseDirectories ? " folders" : "");
    if (NSView* v = p.accessoryView) {
        for (NSView* c in v.subviews) if ([c isKindOfClass:NSPopUpButton.class]) {
            s += " filter=\"" + utf8(((NSPopUpButton*)c).titleOfSelectedItem) + "\" of " + std::to_string(((NSPopUpButton*)c).numberOfItems);
        }
    }
    out(s);
    g_script->alerts.push_back(s);
    if (g_script->answers.empty()) return NSModalResponseCancel;
    std::string a = g_script->answers.front();
    g_script->answers.pop_front();
    if (a == "cancel") return NSModalResponseCancel;
    // What the panel would refuse to select is a mistake in the filter handling.
    if (open && p.delegate && ![p.delegate panel:p shouldEnableURL:[NSURL fileURLWithPath:ns(a)]]) fail("the panel does not let the user select " + a);
    g_desk.testFiles = {a};
    return NSModalResponseOK;
}
u16 popupShown(NSMenu* m) {
    std::string all;
    for (NSMenuItem* i in m.itemArray) all += (all.empty() ? "" : ", ") + (i.separatorItem ? "---" : utf8(i.title));
    out("POPUP " + all);
    if (g_script->popups.empty()) return 0;
    std::string want = g_script->popups.front();
    g_script->popups.pop_front();
    struct Open { Open() { g_script->popupOpen = true; } ~Open() { g_script->popupOpen = false; } } isOpen;
    NSMenuItem* i = nil;
    NSMenu* in = m;
    for (const std::string& part : splitPath(want)) {
        i = in ? itemIn(in, part) : nil;
        if (i && [in.delegate respondsToSelector:@selector(menu:willHighlightItem:)]) [in.delegate menu:in willHighlightItem:i];
        in = i.submenu;
        // The menu is open for a while, and the program works meanwhile.
        mainexecDrainUntil(Clock::now() + milliseconds(60), [] { return g_desk.popupClosed.load(); });
        if (g_desk.popupClosed) { out("POPUP closed by the program"); return 0; }
    }
    if (!i || !i.enabled) { fail("cannot choose \"" + want + "\" from the pop-up menu"); return 0; }
    return u16(i.tag);
}

// ---- commands ------------------------------------------------------------------------------------
std::vector<std::string> split(const std::string& l) {
    std::vector<std::string> v;
    for (size_t i = 0; i < l.size();) {
        if (l[i] == ' ') { ++i; continue; }
        std::string t;
        if (l[i] == '"') { for (++i; i < l.size() && l[i] != '"'; ++i) t += l[i]; ++i; }
        else while (i < l.size() && l[i] != ' ') t += l[i++];
        v.push_back(t);
    }
    return v;
}

std::string windowList() {
    std::string s;
    for (NSWindow* n in windowsInFront()) {
        MacWin* w = [n conformsToProtocol:@protocol(MWHostWindow)] ? ((NSWindow<MWHostWindow>*)n).mw : nullptr;
        if (!w) {
            // Everything of ours has to stay out of the user's sight; the window server knows for sure.
            NSArray* info = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, CGWindowID(n.windowNumber)));
            NSDictionary* d = info.firstObject;
            s += "  native \"" + utf8(n.title) + "\" alpha " + utf8([d[(id)kCGWindowAlpha] stringValue]) + (d[(id)kCGWindowIsOnscreen] ? " on screen " : " off screen ") +
                 oneLine(utf8([d[(id)kCGWindowBounds] description])) + "\n";
            continue;
        }
        Rect f = g_mac->mGuestFrame(*w);
        char b[200];
        snprintf(b, sizeof b, "  %u frame=%d,%d %dx%d%s%s%s%s%s%s%s", w->id, f.left, f.top, f.w(), f.h(), n.isKeyWindow ? " key" : "", w->enabled ? "" : " disabled",
                 w->desc.dialog ? " dialog" : "", w->desc.popup ? " popup" : "", w->desc.resizable ? " resizable" : "", w->attachedTo ? " attached" : "",
                 n.representedURL ? " document" : "");
        s += std::string(b) + " \"" + utf8(n.title) + "\"\n";
    }
    for (const MacWinRef& w : g_mac->allWindows()) if (w->minimized) s += "  " + std::to_string(w->id) + " minimized \"" + utf8(w->win.title) + "\"\n";
    return s;
}

struct Stats { u64 flushes, pixels, micros, cpu; Clock::time_point at; };
Stats now() { return {g_present.flushes, g_present.pixels, g_present.micros, cpuMicros(), Clock::now()}; }

void liveResize(int w, int h, int steps, const std::string& name) {
    MacWin* m = nullptr;
    NSRect from{};
    onMain([&] {
        if (!(m = targetWin())) { fail("no window"); return; }
        from = m->win.frame;
        [m->win.delegate windowWillStartLiveResize:[NSNotification notificationWithName:NSWindowWillStartLiveResizeNotification object:m->win]];
    });
    if (!m) return;
    const HostWin ident = m->id;
    int inStep = 0;
    double worst = 0, sum = 0;
    for (int i = 1; i <= steps; ++i) {
        onMain([&] {
            MacWinRef r = g_mac->find(ident);
            if (!r) return;
            NSRect f = from;
            CGFloat height = h + g_mac->captionHeight() * r->desc.hasCaption;
            f.size.width = std::round(from.size.width + (w - from.size.width) * i / steps);
            f.size.height = std::round(from.size.height + (height - from.size.height) * i / steps);
            f.origin.y = NSMaxY(from) - f.size.height;
            auto t = Clock::now();
            [r->win setFrame:f display:YES];
            double ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
            worst = std::max(worst, ms);
            sum += ms;
            if (!name.empty() && (i == steps / 3 || i == 2 * steps / 3)) save(snapshot(r->win), name + "-" + std::to_string(i));
            // Frame and contents moved together when the program is done with the new size already.
            if (!g_mac->drawing() && r->surface && r->surface->w == int(r->view.bounds.size.width) && r->surface->h == int(r->view.bounds.size.height)) ++inStep;
        });
        std::this_thread::sleep_for(milliseconds(4));
    }
    onMain([&] {
        if (MacWinRef r = g_mac->find(ident)) [r->win.delegate windowDidEndLiveResize:[NSNotification notificationWithName:NSWindowDidEndLiveResizeNotification object:r->win]];
    });
    char b[160];
    snprintf(b, sizeof b, "LIVE %d steps, %d with contents in time, %.1f ms on average, %.1f ms at most", steps, inStep, sum / steps, worst);
    out(b);
}

void run(const std::string& raw) {
    std::string l = raw;
    while (!l.empty() && (l.back() == ' ' || l.back() == '\r')) l.pop_back();
    if (l.empty() || l[0] == '#') return;
    std::vector<std::string> a = split(l);
    const std::string cmd = a[0];
    std::string rest = l.size() > cmd.size() ? l.substr(cmd.size() + 1) : "";
    if (a.size() == 2 && rest.size() > 1 && rest[0] == '"') rest = a[1];
    auto num = [&](size_t i, int def) { return i < a.size() ? atoi(a[i].c_str()) : def; };
    auto has = [&](const char* w) { return std::find(a.begin(), a.end(), w) != a.end(); };
    Script& s = *g_script;
    static Stats base = now();

    if (cmd == "wait") std::this_thread::sleep_for(milliseconds(num(1, 100)));
    else if (cmd == "idle") idle(num(1, 150), num(2, 10000));
    else if (cmd == "log") out("LOG " + rest);
    else if (cmd == "window") s.target = rest == "@key" ? "" : rest;
    else if (cmd == "move") { onMain([&] { moveTo(num(1, 0), num(2, 0)); }); settle(); }
    else if (cmd == "click" || cmd == "down") {
        bool right = has("right"), ctrlClick = has("ctrl-click");
        onMain([&] {
            s.held = (has("shift") ? NSEventModifierFlagShift : 0) | (has("cmd") ? NSEventModifierFlagCommand : 0) | (ctrlClick ? NSEventModifierFlagControl : 0);
            moveTo(num(1, 0), num(2, 0));
            press(num(1, 0), num(2, 0), right, 1);
        });
        if (cmd == "down") { settle(); return; }
        std::this_thread::sleep_for(milliseconds(15));
        onMain([&] { release(right, 1); });
        if (has("double")) {
            std::this_thread::sleep_for(milliseconds(15));
            onMain([&] { press(num(1, 0), num(2, 0), right, 2); });
            std::this_thread::sleep_for(milliseconds(15));
            onMain([&] { release(right, 2); });
        }
        onMain([&] { s.held = 0; });
        settle();
    } else if (cmd == "up") { onMain([&] { release(has("right"), 1); s.held = 0; }); settle(); }
    else if (cmd == "drag") {
        int x = num(1, 0), y = num(2, 0), x2 = num(3, 0), y2 = num(4, 0);
        onMain([&] { moveTo(x, y); press(x, y, false, 1); });
        for (int i = 1; i <= 10; ++i) {
            std::this_thread::sleep_for(milliseconds(8));
            onMain([&] { moveTo(x + (x2 - x) * i / 10, y + (y2 - y) * i / 10); });
        }
        onMain([&] { release(false, 1); });
        settle();
    } else if (cmd == "wheel") {
        onMain([&] {
            Spot p = spot(num(2, 10), num(3, 10));
            if (!p.win) return;
            bool points = has("points");
            const CGScrollEventUnit unit = points ? kCGScrollEventUnitPixel : kCGScrollEventUnitLine;
            CGEventRef c = has("across") ? CGEventCreateScrollWheelEvent(nullptr, unit, 2, 0, num(1, 1)) : CGEventCreateScrollWheelEvent(nullptr, unit, 1, num(1, 1));
            CGEventSetLocation(c, CGPointMake(g_desk.x, g_desk.y));
            NSEvent* e = [NSEvent eventWithCGEvent:c];
            CFRelease(c);
            [p.win.mw->view scrollWheel:e];
        });
        settle();
    } else if (cmd == "key") {
        // A held key repeats at the fastest rate System Settings offers. Without a pause the repeats would merge,
        // because auto-repeat may not get ahead of a slow program.
        const std::string spec = a.size() > 1 ? a[1] : "";
        const int times = num(2, 1);
        bool known = true;
        onMain([&] { if (!(known = key(spec, times > 1 ? kPress : kPress | kRelease))) fail("unknown key"); });
        for (int i = 1; known && i < times; ++i) {
            std::this_thread::sleep_for(milliseconds(30));
            onMain([&] { key(spec, kRepeat); });
        }
        if (known && times > 1) onMain([&] { key(spec, kRelease); });
        settle();
    }
    else if (cmd == "dead") {                  // dead ´ é: an accent key and a letter, as the input system reports them
        onMain([&] {
            MacWin* w = g_mac->mKeyWin();
            if (!w || a.size() < 3) { fail("no key window"); return; }
            const NSRange none = NSMakeRange(NSNotFound, 0);
            [w->view setMarkedText:ns(a[1]) selectedRange:NSMakeRange(1, 0) replacementRange:none];
            if (!w->view.hasMarkedText) fail("the accent is not pending");
            [w->view insertText:ns(a[2]) replacementRange:none];
            if (w->view.hasMarkedText) fail("the accent is still pending");
        });
        settle();
    } else if (cmd == "type") {
        NSString* t = [ns(rest) stringByReplacingOccurrencesOfString:@"\\n" withString:@"\n"];
        for (NSUInteger i = 0; i < t.length; ++i) onMain([&] { typeChar([t characterAtIndex:i]); });
        settle();
    } else if (cmd == "menu") { onMain([&] { choose(rest); }); settle(); }
    else if (cmd == "expect-item") {
        // expect-item "Edit/Paste" enabled|disabled|checked|unchecked [cmd-V]
        onMain([&] {
            track(true);
            NSMenuItem* i = walk(a.size() > 1 ? a[1] : "");
            track(false);
            if (!i) return;
            ++checks;
            for (size_t k = 2; k < a.size(); ++k) {
                bool ok = a[k] == "enabled" ? i.enabled : a[k] == "disabled" ? !i.enabled : a[k] == "checked" ? i.state == NSControlStateValueOn
                        : a[k] == "unchecked" ? i.state == NSControlStateValueOff : false;
                if (a[k].starts_with("cmd-")) ok = [i.keyEquivalent caseInsensitiveCompare:ns(a[k].substr(4))] == NSOrderedSame && i.keyEquivalentModifierMask == NSEventModifierFlagCommand;
                if (!ok) fail("\"" + a[1] + "\" is not " + a[k]);
            }
        });
    } else if (cmd == "menus") onMain([&] { out("MENUS\n" + MenuBar::get().describe()); });
    else if (cmd == "expect-menu-bar") {       // expect-menu-bar shown|hidden: a window that covers the screen hides it
        bool hidden = false;
        waitFor(2000, [&] { return (hidden = g_mac->madeRoom_) == has("hidden"); });
        if (hidden != has("hidden")) fail(hidden ? "the menu bar is hidden" : "the menu bar is shown");
    }
    else if (cmd == "expect-memory") {         // expect-memory MB: the app's memory, as Activity Monitor counts it, is below that
        auto used = [] {
            task_vm_info_data_t i{};
            mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
            return task_info(mach_task_self(), TASK_VM_INFO, task_info_t(&i), &n) == KERN_SUCCESS ? int(i.phys_footprint >> 20) : 0;
        };
        // The allocator hands freed pictures back to the system only after a few seconds.
        waitFor(12000, [&] { return used() < num(1, 200); });
        if (used() >= num(1, 200)) fail(std::to_string(used()) + " MB in use");
    }
    else if (cmd == "windows") onMain([&] { out("WINDOWS\n" + windowList()); });
    else if (cmd == "popup") s.popups.push_back(rest);
    else if (cmd == "answer") s.answers.push_back(rest);
    else if (cmd == "shot") {
        onMain([&] { MacWin* w = targetWin(); if (w) save(snapshot(w->win), rest.empty() ? "shot" : rest); else fail("no window"); });
    } else if (cmd == "layer") {
        onMain([&] {
            MacWin* w = targetWin();
            if (!w) { fail("no window"); return; }
            if (auto i = renderLayer(w->view.layer, int(w->view.bounds.size.width), int(w->view.bounds.size.height), g_mac->scale())) save(i, rest.empty() ? "layer" : rest);
        });
    } else if (cmd == "pixel") {
        // pixel X Y RRGGBB: what is on screen at a point of the target window's contents
        onMain([&] {
            MacWin* w = targetWin();
            if (!w || !w->surface) { fail("no window"); return; }
            std::lock_guard<std::mutex> lk(w->surface->mu);
            int x = num(1, 0) * w->surface->scale, y = num(2, 0) * w->surface->scale;
            if (x < 0 || y < 0 || x >= w->surface->pw() || y >= w->surface->ph()) { fail("outside of the window"); return; }
            u32 have = w->surface->px[size_t(y) * size_t(w->surface->pw()) + size_t(x)] & 0xFFFFFF;
            char b[40];
            snprintf(b, sizeof b, "%06X", have);
            if (a.size() < 4) out(std::string("PIXEL ") + b);
            else { ++checks; if (strcasecmp(b, a[3].c_str())) fail("pixel is " + std::string(b)); }
        });
    } else if (cmd == "resize" || cmd == "moveto") {
        onMain([&] {
            MacWin* w = targetWin();
            if (!w) { fail("no window"); return; }
            NSRect f = w->win.frame;
            if (cmd == "resize") {
                CGFloat top = NSMaxY(f);
                f.size = NSMakeSize(num(1, 300), num(2, 200) + g_mac->captionHeight() * w->desc.hasCaption);
                f.origin.y = top - f.size.height;
            } else {
                Rect g = g_mac->mGuestFrame(*w);
                f = MacPlatform::toCocoa(g.offset(num(1, 0) - g.left, num(2, 0) - g.top));
            }
            [w->win setFrame:f display:YES];
        });
        settle();
    } else if (cmd == "live") { liveResize(num(1, 300), num(2, 200), num(3, 30), a.size() > 4 ? a[4] : ""); settle(); }
    else if (cmd == "minimize") {
        onMain([&] {
            MacWin* w = targetWin();
            if (!w) { fail("no window"); return; }
            // The window server would put a tile into the Dock; the delegate calls are the part that belongs to us.
            [w->win.delegate windowWillMiniaturize:[NSNotification notificationWithName:NSWindowWillMiniaturizeNotification object:w->win]];
            [w->win orderOut:nil];
        });
        settle();
    } else if (cmd == "restore") {
        onMain([&] {
            MacWin* w = nullptr;
            for (const MacWinRef& r : g_mac->allWindows()) if (r->minimized && r->win) w = r.get();
            if (!w) { fail("no minimized window"); return; }
            [w->win orderFront:nil];
            // restore key-first: nothing promises which of the two is reported first
            if (has("key-first")) testMakeKey(w->win);
            [w->win.delegate windowDidDeminiaturize:[NSNotification notificationWithName:NSWindowDidDeminiaturizeNotification object:w->win]];
            testMakeKey(w->win);
        });
        settle();
    } else if (cmd == "close" || cmd == "zoom") {
        onMain([&] { MacWin* w = targetWin(); if (!w) fail("no window"); else if (cmd == "close") [w->win performClose:nil]; else [w->win performZoom:nil]; });
        settle();
    } else if (cmd == "activate") { onMain([&] { MacWin* w = findTitle(rest); if (!w) { fail("no window"); return; } [w->win orderFront:nil]; testMakeKey(w->win); }); settle(); }
    else if (cmd == "app") {                   // app active|inactive: the user switches between programs
        onMain([&] {
            NSString* n = has("active") ? NSApplicationDidBecomeActiveNotification : NSApplicationDidResignActiveNotification;
            if (has("active")) [NSApp.delegate applicationDidBecomeActive:[NSNotification notificationWithName:n object:NSApp]];
            else [NSApp.delegate applicationDidResignActive:[NSNotification notificationWithName:n object:NSApp]];
        });
        settle();
    } else if (cmd == "open") {
        onMain([&] {
            NSMutableArray* u = [NSMutableArray array];
            for (size_t i = 1; i < a.size(); ++i) [u addObject:[NSURL fileURLWithPath:ns(a[i])]];
            [NSApp.delegate application:NSApp openURLs:u];
        });
        settle();
    } else if (cmd == "drop") {
        onMain([&] {
            Spot p = spot(num(1, 10), num(2, 10));
            if (!p.win) return;
            MWTestDrag* d = [MWTestDrag new];
            d.board = [NSPasteboard pasteboardWithUniqueName];
            NSMutableArray* u = [NSMutableArray array];
            for (size_t i = 3; i < a.size(); ++i) [u addObject:[NSURL fileURLWithPath:ns(a[i])]];
            [d.board clearContents];
            [d.board writeObjects:u];
            d.at = p.at;
            d.over = p.win;
            MWContentView* v = p.win.mw->view;
            NSDragOperation op = [v draggingEntered:d];
            out(op == NSDragOperationNone ? "DROP refused" : "DROP accepted");
            if (op != NSDragOperationNone) [v performDragOperation:d];
            [d.board releaseGlobally];
        });
        settle();
    } else if (cmd == "clipboard") onMain([&] {
        NSString* t = [clipboardBoard() stringForType:NSPasteboardTypeString];
        out("CLIPBOARD " + utf8([clipboardBoard().types componentsJoinedByString:@","]) + " " + oneLine(utf8(t ? t : @"")));
    });
    else if (cmd == "set-clipboard") onMain([&] { [clipboardBoard() clearContents]; [clipboardBoard() setString:ns(rest) forType:NSPasteboardTypeString]; });
    else if (cmd == "expect-clipboard") {
        ++checks;
        const std::string want = utf8([ns(rest) stringByReplacingOccurrencesOfString:@"\\n" withString:@"\n"]);
        if (!waitFor(1000, [&] { NSString* t = [clipboardBoard() stringForType:NSPasteboardTypeString]; return t && utf8([t stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"]) == want; })) fail("the clipboard does not hold \"" + rest + "\"");
    } else if (cmd == "expect-title") {
        ++checks;
        if (!waitFor(3000, [&] { return findTitle(rest) != nullptr; })) { fail("no window \"" + rest + "\""); onMain([] { out(windowList()); }); }
    } else if (cmd == "expect-no-title") {
        ++checks;
        if (!waitFor(3000, [&] { return findTitle(rest) == nullptr; }) && !s.ended) fail("window \"" + rest + "\" is still there");
    } else if (cmd == "expect-key") {
        ++checks;
        if (!waitFor(1500, [&] { MacWin* k = g_mac->mKeyWin(); return k && contains(utf8(k->win.title), rest); })) { fail("\"" + rest + "\" has not the focus"); onMain([] { out(windowList()); }); }
    } else if (cmd == "expect-windows") {      // visible windows of the program, for dialogs without a title
        ++checks;
        int have = 0;
        auto count = [&] {
            have = 0;
            for (const MacWinRef& w : g_mac->allWindows()) have += w->win && w->win.isVisible;
            return have == num(1, 1);
        };
        if (!waitFor(3000, count)) { fail(std::to_string(have) + " windows are open"); onMain([] { out(windowList()); }); }
    } else if (cmd == "expect-frame") {        // X Y W H of the whole window on the guest's screen
        onMain([&] {
            ++checks;
            MacWin* w = targetWin();
            Rect f = w ? g_mac->mGuestFrame(*w) : Rect{};
            if (f.left != num(1, 0) || f.top != num(2, 0) || f.w() != num(3, 0) || f.h() != num(4, 0))
                fail("the window is at " + std::to_string(f.left) + "," + std::to_string(f.top) + " " + std::to_string(f.w()) + "x" + std::to_string(f.h()));
        });
    } else if (cmd == "expect-alert") {
        // Text of an alert or file panel shown since the last expect-alert
        ++checks;
        bool ok = waitFor(3000, [&] {
            for (size_t i = 0; i < s.alerts.size(); ++i) if (contains(s.alerts[i], rest)) { s.alerts.erase(s.alerts.begin(), s.alerts.begin() + long(i) + 1); return true; }
            return false;
        });
        if (!ok) fail("no alert \"" + rest + "\"");
    } else if (cmd == "stats") {
        Stats n = now();
        u64 f = n.flushes - base.flushes;
        double sec = std::chrono::duration<double>(n.at - base.at).count();
        rusage u{};
        getrusage(RUSAGE_SELF, &u);
        char b[200];
        snprintf(b, sizeof b, "STATS %.2f s, CPU %.2f %%, %llu refreshes, %.3f ms and %.0f Kpixels each, %.0f MB peak", sec, double(n.cpu - base.cpu) / 1e4 / sec, (unsigned long long)f,
                 f ? double(n.micros - base.micros) / 1000 / double(f) : 0, f ? double(n.pixels - base.pixels) / 1000 / double(f) : 0, double(u.ru_maxrss) / 1048576);
        out(b);
        if (a.size() > 1 && sec > 0) { ++checks; if (double(n.cpu - base.cpu) / 1e4 / sec > atof(a[1].c_str())) fail("more CPU time than " + a[1] + " %"); }
        base = now();
    } else if (cmd == "stats-reset") base = now();
    else if (cmd == "startup") {               // startup [MS]: from the start of the process to the first contents on screen
        waitFor(5000, [] { return g_present.flushes > 0; });
        kinfo_proc info{};
        size_t size = sizeof info;
        int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
        sysctl(mib, 4, &info, &size, nullptr, 0);
        double ms = (g_present.first - double(info.kp_proc.p_starttime.tv_sec) - double(info.kp_proc.p_starttime.tv_usec) / 1e6) * 1000;
        out("STARTUP " + std::to_string(int(ms)) + " ms");
        if (a.size() > 1) { ++checks; if (ms > num(1, 500)) fail("that took too long"); }
    }
    else if (cmd == "quit") { onMain([] { g_mac->mQuitRequested(); }); settle(); }
    else if (cmd == "expect-exit") {
        ++checks;
        for (int i = 0; i < num(1, 4000) / 10 && !s.ended; ++i) std::this_thread::sleep_for(milliseconds(10));
        if (!s.ended) fail("the program is still running");
    } else fail("unknown command " + cmd);
}

void scriptThread() {
    Script& s = *g_script;
    std::string first;
    for (std::string& l : s.lines) {
        ++s.line;
        for (const auto& [from, to] : {std::pair<std::string, std::string>{"{OUT}", dir}})
            for (size_t p; (p = l.find(from)) != std::string::npos;) l.replace(p, from.size(), to);
        if (s.ended && !l.empty() && l[0] != '#' && !l.starts_with("expect-exit") && !l.starts_with("log")) { fail("the program has ended before \"" + l + "\""); break; }
        run(l);
        // The menu that a click opens takes the keys and clicks that come before it is closed.
        if (l.starts_with("click")) waitFor(3000, [&] { return s.popups.empty() && !s.popupOpen; });
        if (!s.ended) onMain([&] { checkUnseen("after \"" + l + "\""); });
    }
    s.finished = true;
    if (s.ended) return;
    printf("%d checks, %d failed; pictures in %s\n", checks, failed, dir.c_str());
    fflush(stdout);
    _exit(failed ? 1 : 0);
}
}  // namespace

void selftest::runScript(const std::string& path) {
    static Script s;
    g_script = &s;
    std::ifstream in(path);
    if (!in) { printf("FAIL cannot read %s\n", path.c_str()); fflush(stdout); _exit(1); }
    for (std::string l; std::getline(in, l);) s.lines.push_back(l);
    g_desk.alert = alertShown;
    g_desk.filePanel = filePanelShown;
    g_desk.popup = popupShown;
    std::thread(scriptThread).detach();
}

void selftest::scriptEnded(int exitCode) {
    if (!g_script) return;
    g_script->exitCode = exitCode;
    g_script->ended = true;
    printf("EXIT %d\n", exitCode);
    // The rest of the script may only be about the end itself.
    for (int i = 0; i < 300 && !g_script->finished; ++i) std::this_thread::sleep_for(milliseconds(10));
}
