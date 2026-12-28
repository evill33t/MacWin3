// Per-program compatibility switches. Defaults are built in; "macwin3.ini" can add or remove them:
//   [compat]
//   PACKAGER=menu-height
//   MYAPP=-menu-height,other-flag
#pragma once
#include <string_view>

struct Task;

namespace compat {
// True when the running program (module name of the current task) has the flag.
//   menu-height   GetSystemMetrics(SM_CYMENU) reports the classic 18 instead of 0, for programs that
//                 size their own controls with it. Others would leave an empty strip in the window.
//   smooth-curves Curves and wide lines use the full resolution of the display. Not for programs that read
//                 their pixels back: a bitmap file cannot hold the half pixels.
//   depth-8       GetDeviceCaps(BITSPIXEL) reports 8 instead of 24, for programs that compute the number of
//                 colours as 1 << bits in 16 bits, get 0 and turn to black and white.
//   palette-device GetDeviceCaps describes a 256-colour display with a palette instead of true colour. For
//                 programs whose file code allocates 1 << bits colours. Drawing keeps its full colours.
//   select-all-keys Cmd+A becomes Ctrl+Home, Ctrl+Shift+End, for editors that have no command to select everything
//                 and would replace the selected text by a control character.
bool has(std::string_view flag);
bool has(std::string_view flag, Task* t);          // t instead of the current task

// Mistakes in the code of well-known programs that nobody could notice on the machines of their time, because they
// need this century or a display with 24 bits per pixel. Called with every segment of a module while it is
// loaded; changes the copy in memory, and only where the code is exactly the known one.
void correctSegment(std::string_view module, int segment, unsigned char* bytes, size_t size);
}  // namespace compat
