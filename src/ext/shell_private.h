// Shared by the files that make up SHELL.
#pragma once
#include "common/win16_consts.h"
#include "ext/shell.h"

namespace shell {
// shell_exec.cpp. Results are those of ShellExecute: an instance handle above 32 or an error code.
u16 shellExecute(HWND16 owner, const std::string& verb, const std::string& file, const std::string& params, const std::string& dir, u16 show);
u16 findExecutable(const std::string& file, const std::string& dir, std::string& result);

u16 ShellExecute(u16 hwnd, FarPtr op, FarPtr file, FarPtr params, FarPtr dir, s16 show);
u16 FindExecutable(FarPtr file, FarPtr dir, FarPtr out);
u32 HereTharBeTygars(HWND16 h, u16 msg, u16 wp, u32 lp);       // window procedure of the DDE client
}  // namespace shell
