// Small x86 disassembler for crash dumps and instruction traces (Intel syntax).
#pragma once
#include <string>

#include "common/types.h"

// Text of the instruction at a guest address; len receives its size in bytes. Never throws: bytes that
// cannot be read or decoded yield "??" with length 0 or "db xx" with length 1.
std::string disassemble(FarPtr at, int* len = nullptr);

// Decodes raw bytes. avail bytes are readable at p. Returns 0 when the instruction needs more than that.
// ip is only used to print branch targets; big = 32-bit code segment.
int disassembleBytes(const u8* p, size_t avail, u32 ip, bool big, std::string* text);
