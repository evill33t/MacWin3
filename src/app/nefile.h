// Reads what the launcher and the bundler need from a 16-bit Windows program file without running it:
// names, version strings and icons. Independent of the emulated KERNEL.
#pragma once
#include <map>

#include "platform/platform.h"

struct NeInfo {
    bool ok = false;
    std::string error;                             // why ok is false
    bool isDll = false;
    std::string moduleName;                        // as stored, usually upper case
    std::string description;                       // cp1252, first entry of the non-resident names
    std::map<std::string, std::string> version;    // "FileDescription", "ProductName", "FileVersion" ... (cp1252)
    std::vector<HostImage> icons;                  // best image of every icon group, in file order
    std::vector<std::string> imports;              // names of the modules it is linked to, as stored

    static NeInfo load(const std::string& hostPath);
    // Short name for the menu bar and the Dock, e.g. "Notepad" for "Windows Notepad application file".
    std::string displayName(const std::string& hostPath) const;     // UTF-8
    const HostImage* appIcon() const { return icons.empty() ? nullptr : &icons[0]; }
};

// The libraries of Windows that MacWin3 has built in.
const std::vector<std::string>& builtinModules();
