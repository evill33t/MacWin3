// Logging. Channels are switched with MACWIN3_LOG=chan[,chan...] or "all"; warnings always print.
#pragma once
#include <cstdarg>

namespace mwlog {
bool enabled(const char* channel);
void write(const char* channel, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void warn(const char* channel, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
}

// Usage: LOG("user", "created hwnd %04x", h);
#define LOG(chan, ...) do { if (mwlog::enabled(chan)) mwlog::write(chan, __VA_ARGS__); } while (0)
#define WARN(chan, ...) mwlog::warn(chan, __VA_ARGS__)
