// Private services of SHELL: registration database, icon extraction and Finder icons. Used by shell.cpp,
// the common dialogs and the OLE libraries. Strings are cp1252 unless noted, paths are DOS paths.
#pragma once
#include "gdi/gdi.h"

namespace shell {

// --- registration database (HKEY_CLASSES_ROOT). A path is "PBrush\\shell\\open\\command".
std::optional<std::string> regValue(std::string_view path);     // nullopt = no such key, "" = key without value
std::vector<std::string> regKeys(std::string_view path);        // names of the direct subkeys
bool regSet(std::string_view path, std::string_view value);     // creates the key and its parents
bool regDelete(std::string_view path);                          // with everything below it

// --- icons stored in .EXE, .DLL, .SCR, .ICO ... (16- and 32-bit files). nullopt = the file holds none by nature.
std::optional<int> iconCount(const std::string& dosPath);
gdi::IconImage iconFromFile(const std::string& dosPath, int index, int size = 32);   // empty when missing

// --- shell_mac.mm: icons as the Finder draws them. px = edge length in pixels.
enum class MacIcon { Folder, OpenFolder, HardDisk, RemovableDisk, NetworkDisk, CdRom, Document, Printer };
HostImage macIcon(MacIcon kind, int px);
HostImage macFileIcon(const std::string& hostPath, int px);     // of an existing file, or by its extension
HostImage macAppTile(const HostImage& icon, int px);            // the program's Dock icon

}  // namespace shell
