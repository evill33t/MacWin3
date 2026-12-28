// Owner of the active Platform implementation.
#include "platform/platform.h"

#include <cstdio>
#include <cstdlib>

static std::unique_ptr<Platform> g_platform;

Platform& platform() {
    if (!g_platform) {
        fputs("macwin3: platform() used before setPlatform()\n", stderr);
        abort();
    }
    return *g_platform;
}
void setPlatform(std::unique_ptr<Platform> p) { g_platform = std::move(p); }
