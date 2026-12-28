// Offscreen platform for automated tests: a virtual screen, scripted input, PNG screenshots. Windows and
// dialogs never appear on the desktop, and the user's clipboard is not touched.
#pragma once
#include "platform/platform.h"

namespace headless {

struct Options {
    int width = 1280, height = 800, scale = 2;
    std::string script;                // file with commands, "-" = stdin, empty = stdin when it is a pipe
    std::string screenshotDir;         // base for relative screenshot paths and printed PDFs
    bool verbose = false;              // echo script commands
    std::function<void(HostWin, std::vector<std::string>)> openFiles;   // documents from the Finder
};

std::unique_ptr<Platform> create(const Options& o);

// Runs the script and serves the guest on the calling (main) thread until every task has ended or the
// script is finished. Returns 0, 2 when a script step failed, 4 when a program crashed.
int run();

}  // namespace headless
