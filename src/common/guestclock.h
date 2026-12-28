// The wall clock that programs see. It is the Mac's, unless a test sets it: programs that show the time
// or seed a random generator with it then behave the same way in every run.
#pragma once
#include <atomic>
#include <cstdio>
#include <ctime>

#include "common/types.h"

namespace guestclock {
inline std::atomic<s64> g_offset{0};       // nanoseconds

inline timespec now() {
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    s64 ns = s64(ts.tv_sec) * 1000000000 + ts.tv_nsec + g_offset.load(std::memory_order_relaxed);
    return {time_t(ns / 1000000000), long(ns % 1000000000)};
}
inline time_t seconds() { return now().tv_sec; }

// "HH:MM[:SS]" (today) or "YYYY-MM-DD HH:MM[:SS]", local time. The clock runs on from there.
inline bool set(const char* text) {
    struct tm tm;
    time_t t = seconds();
    localtime_r(&t, &tm);
    int y, mo, d, h, mi, s = 0;
    if (sscanf(text, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) >= 5) {
        tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d;
    } else if (s = 0; sscanf(text, "%d:%d:%d", &h, &mi, &s) < 2) return false;
    tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = s;
    tm.tm_isdst = -1;
    time_t at = mktime(&tm);
    if (at < 0) return false;
    timespec real;
    clock_gettime(CLOCK_REALTIME, &real);
    g_offset = (s64(at) - s64(real.tv_sec)) * 1000000000 - real.tv_nsec;
    return true;
}
}  // namespace guestclock
