#include "common/log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace mwlog {
static std::mutex g_mu;

bool enabled(const char* channel) {
    static const std::string spec = [] {
        const char* e = getenv("MACWIN3_LOG");
        return e ? "," + std::string(e) + "," : std::string();
    }();
    if (spec.empty()) return false;
    static const bool all = spec.find(",all,") != std::string::npos;
    if (all) return true;
    return spec.find("," + std::string(channel) + ",") != std::string::npos;
}

static void vout(const char* tag, const char* channel, const char* fmt, va_list ap) {
    std::lock_guard<std::mutex> lk(g_mu);
    fprintf(stderr, "%s%-8s ", tag, channel);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}
void write(const char* channel, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vout("", channel, fmt, ap); va_end(ap);
}
void warn(const char* channel, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vout("! ", channel, fmt, ap); va_end(ap);
}
}  // namespace mwlog
