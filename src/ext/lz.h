// Files compressed with COMPRESS.EXE ("SZDD"), as found on installation disks.
#pragma once
#include "common/types.h"

namespace lz {
constexpr size_t kHeader = 14;
struct Header { u8 algorithm = 0, missing = 0; u32 size = 0; };   // missing: last character of the original name
bool parse(const u8* p, size_t n, Header& h);                     // false when the file is not compressed
// False when the data is damaged or uses an unknown method.
bool expand(const std::vector<u8>& in, std::vector<u8>& out);
}  // namespace lz
