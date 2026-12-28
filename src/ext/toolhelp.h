// Hooks other parts of the system may call to feed programs that used NotifyRegister. The kernel, which can
// be linked without this file, goes through kernel::g_notify instead.
#pragma once
#include "common/types.h"

namespace toolhelp {
bool wantsNotify();                          // cheap test before preparing data
// Calls the registered notification routines with an NFY_ code. True when one of them claimed the event.
bool notify(u16 id, u32 data);
}  // namespace toolhelp
