// What the program entry point needs from the mac platform. Plain C++.
#pragma once
#include "platform/platform.h"

namespace macapp {

struct Options {
    std::string appName;               // menu bar and Dock name; ignored inside an app bundle
    int scale = 0;                     // 0 = from the displays / settings
    std::string containerDir;          // for "Show Drive C" in the settings window
    bool background = false;           // self test: no Dock icon, never becomes the active app
    bool dark = false;                 // --dark: dark whatever Settings say
};
struct Hooks {
    // The app is up. files: documents the Finder asked to open while it was launching (host paths).
    std::function<void(std::vector<std::string> files)> launched;
    std::function<void(std::vector<std::string> files)> openFiles;   // later "open document" requests
};

// Main thread, before anything else touches AppKit. Installs mainexec.
std::unique_ptr<Platform> create(const Options& o);
bool darkAppearance();                 // the user's choice in Settings
void run(Hooks hooks);                 // the AppKit event loop; returns after stop()
void stop();                           // any thread
void noteDocument(const std::string& hostPath);   // any thread: the user opened or saved this file
HostWin focusedWindow();               // main thread: where documents opened from the Finder go

// Opens a few windows outside the visible screen area, writes PNG snapshots of windows, menus, alerts and icons
// into dir and checks geometry, menus and event translation. Returns the number of failed checks.
int selfTest(const std::string& dir, bool dark = false);
// The same with a program running in the invisible app: checks painting, typing, menus, resizing and quitting.
// A script file replaces the built-in steps, see docs/USAGE.md. Call from Hooks::launched; guestFailures() is
// valid after run() has returned.
void watchGuest(const std::string& dir, const std::string& script = {});
int guestFailures(int exitCode);

}  // namespace macapp
