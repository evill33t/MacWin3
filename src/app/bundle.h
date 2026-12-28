// "macwin3 --make-app": wraps a Windows program in a double-clickable Mac app.
#pragma once
#include <string>
#include <vector>

namespace bundle {

// The version of MacWin3, for --version and the CFBundleVersion of the apps it makes.
extern const char kVersion[];

struct Options {
    std::string program;               // host path of the .EXE
    std::string outDir = ".";
    std::string name;                  // empty = from the program
    std::string runtime;               // the macwin3 executable to embed; empty = the running one
    std::string containerDir;          // its WIN.INI [Extensions] tells which documents belong to the program
    std::vector<std::string> extensions;   // additional document types
    bool programOnly = false;          // copy just the .EXE, files named after it and libraries, not the whole folder
    bool replace = false;              // an app made from the same program in another folder is an older version of this one
};
// Prints progress and errors; returns a process exit code: 0, 128 + the signal that stopped it, or one of these.
// Whatever happens, an app that was there before stays complete until the new one is, and nothing unfinished is left.
enum : int { kFailed = 1, kNotAProgram = 2 /* a DOS or 32-bit program, a library: nothing an app can be made of */ };
int make(const Options& o);

// What a bundled app starts; empty program when not running from such a bundle.
struct Launch { std::string program; std::vector<std::string> args; };
Launch launchInfo();
// Copies the program folder to Programs/<id> beside the folder that is drive C: (~/Library/Application
// Support/MacWin3/Programs/<id>), so that programs can write next to their .EXE without damaging the signed
// bundle, and points l.program there. Later starts only bring what is new in an updated app.
bool prepare(Launch& l, const std::string& containerDir, std::string& error);

}  // namespace bundle
