// Shared by the two halves of --mac-selftest: the fixed checks and the script driver.
#pragma once
#include "platform/mac/mac_internal.h"

namespace selftest {

extern int failed, checks;
extern std::string dir;
void check(bool ok, const std::string& what);
// Main thread. Fails when a window of a test could be seen on the user's desktop.
void checkUnseen(const std::string& when);

// Title bar and contents as AppKit draws them into a bitmap; screen capture would need the user's permission.
NSBitmapImageRep* snapshot(NSWindow* w);
void save(NSBitmapImageRep* rep, const std::string& name);
void save(const std::shared_ptr<HostImage>& s, const std::string& name);
// What CoreAnimation shows for a layer, rendered through Metal; top row first. Null without a GPU.
std::shared_ptr<HostImage> renderLayer(CALayer* layer, int w, int h, int scale);

// Synthetic events. A key is found by what it types in the current keyboard layout.
NSEvent* keyEvent(NSEventType t, NSWindow* w, NSString* chars, NSString* bare, u16 code, NSEventModifierFlags f = 0, bool repeat = false);
struct KeyFor { u16 code = 0xFFFF; NSEventModifierFlags mods = 0; explicit operator bool() const { return code != 0xFFFF; } };
KeyFor keyFor(unichar c);

// Runs the commands of a script on a thread of its own while a guest program runs; ends the process.
void runScript(const std::string& path);
void scriptEnded(int exitCode);            // the program has ended

}  // namespace selftest
