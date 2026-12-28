// Pure registration database operations, separated from the API so that they can be unit tested.
#pragma once
#include "ext/shell.h"

namespace shell {

struct RegKey {
    std::string name;
    std::string value;
    bool hasValue = false;
    std::vector<std::unique_ptr<RegKey>> kids;     // in order of creation
};
std::string regSerialize(const RegKey& root);
bool regParse(std::string_view text, RegKey& root);            // false when it is not our format
void regSeed(RegKey& root);                                    // associations of a fresh installation

// Text of a REGEDIT (Windows 3.1) registration file -> (path, value) pairs below HKEY_CLASSES_ROOT.
std::vector<std::pair<std::string, std::string>> parseRegFile(std::string_view text);

void registerRegApi(api::ModuleDef& m);                        // SHELL.1 - SHELL.7

}  // namespace shell
