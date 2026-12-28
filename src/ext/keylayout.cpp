#include "ext/keylayout.h"

#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>

namespace keylayout {
namespace {
// Carbon's text input functions, loaded on demand so that the program does not link Carbon.
struct Hitoolbox {
    using CopySource = CFTypeRef (*)();
    using GetProperty = void* (*)(CFTypeRef, CFStringRef);
    using KbdType = uint8_t (*)();
    using Translate = int32_t (*)(const void* layout, uint16_t key, uint16_t action, uint32_t mods, uint32_t kbdType,
                                  uint32_t options, uint32_t* dead, unsigned long max, unsigned long* len, uint16_t* out);
    CopySource copySource = nullptr;
    GetProperty property = nullptr;
    KbdType kbdType = nullptr;
    Translate translate = nullptr;
    CFStringRef layoutData = nullptr;
    Hitoolbox() {
        void* h = dlopen("/System/Library/Frameworks/Carbon.framework/Carbon", RTLD_LAZY);
        if (!h) return;
        copySource = reinterpret_cast<CopySource>(dlsym(h, "TISCopyCurrentKeyboardLayoutInputSource"));
        property = reinterpret_cast<GetProperty>(dlsym(h, "TISGetInputSourceProperty"));
        kbdType = reinterpret_cast<KbdType>(dlsym(h, "LMGetKbdType"));
        translate = reinterpret_cast<Translate>(dlsym(h, "UCKeyTranslate"));
        if (auto* p = static_cast<CFStringRef*>(dlsym(h, "kTISPropertyUnicodeKeyLayoutData"))) layoutData = *p;
    }
    bool ok() const { return copySource && property && kbdType && translate && layoutData; }
};
}  // namespace

bool read(KeyChars out[128]) {
    static const Hitoolbox tb;
    if (!tb.ok()) return false;
    CFTypeRef source = tb.copySource();
    if (!source) return false;
    auto data = static_cast<CFDataRef>(tb.property(source, tb.layoutData));
    if (!data) { CFRelease(source); return false; }
    const void* layout = CFDataGetBytePtr(data);
    static constexpr uint32_t kModBits[4] = {0, 0x02, 0x08, 0x0A};     // Carbon shift and option, shifted right by 8
    for (uint16_t key = 0; key < 128; key++) {
        for (int m = 0; m < 4; m++) {
            uint16_t buf[8] = {};
            unsigned long len = 0;
            uint32_t dead = 0;
            KeyChars& k = out[key];
            k.ch[m] = 0;
            k.dead[m] = false;
            if (tb.translate(layout, key, 0, kModBits[m], tb.kbdType(), 0, &dead, 8, &len, buf) != 0) continue;
            if (dead) {                                                 // a space reveals the accent
                k.dead[m] = true;
                len = 0;
                if (tb.translate(layout, 49, 0, 0, tb.kbdType(), 0, &dead, 8, &len, buf) != 0) len = 0;
            }
            if (len == 1) k.ch[m] = buf[0];
            else k.dead[m] = false;
        }
    }
    CFRelease(source);
    return true;
}
}  // namespace keylayout
