// Private to res.cpp and misc.cpp.
#pragma once
#include "user/msgq.h"

namespace user {
// lstrcmp / lstrcmpi order: -1, 0, 1.
int collate(std::string_view a, std::string_view b, bool ignoreCase);

void registerMiscApi(api::ModuleDef& m);      // misc.cpp, called by registerResApi
void miscTaskExit(Task& t);
}  // namespace user
