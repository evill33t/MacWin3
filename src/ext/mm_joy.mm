// Game controllers as joysticks. GameController.framework is loaded on demand: most programs never ask, and
// starting it costs time.
#include "platform/mac/cocoa.h"

#import <GameController/GameController.h>
#include <dlfcn.h>

#include <algorithm>
#include <mutex>

#include "ext/mm_host.h"

namespace mm {
namespace {
Class controllerClass() {
    static Class c = nil;
    static std::once_flag once;
    std::call_once(once, [] {
        if (silent()) return;                      // tests must not depend on what is connected
        if (!dlopen("/System/Library/Frameworks/GameController.framework/GameController", RTLD_LAZY)) return;
        c = NSClassFromString(@"GCController");
        [c setShouldMonitorBackgroundEvents:YES];
        // Controllers that are already connected are reported a moment later.
        for (int i = 0; i < 15 && ![[c controllers] count]; i++) usleep(10000);
    });
    return c;
}
u16 axis(float v) { return u16(std::clamp((v + 1) * 32767.5f, 0.0f, 65535.0f)); }
}  // namespace

int joyCount() {
    @autoreleasepool { return int(std::min<NSUInteger>([[controllerClass() controllers] count], 2)); }
}

JoyState joyState(int index) {
    @autoreleasepool {
        JoyState s;
        NSArray<GCController*>* all = [controllerClass() controllers];
        if (index < 0 || NSUInteger(index) >= all.count) return s;
        GCController* c = all[NSUInteger(index)];
        s.connected = true;
        s.name = c.vendorName ? c.vendorName.UTF8String : "";
        if (GCExtendedGamepad* g = c.extendedGamepad) {
            float x = g.leftThumbstick.xAxis.value, y = g.leftThumbstick.yAxis.value;
            if (g.dpad.left.pressed || g.dpad.right.pressed) x = g.dpad.xAxis.value;
            if (g.dpad.up.pressed || g.dpad.down.pressed) y = g.dpad.yAxis.value;
            s.x = axis(x);
            s.y = axis(-y);
            s.z = axis(-g.rightThumbstick.yAxis.value);        // throttle
            s.buttons = u16((g.buttonA.pressed ? 1 : 0) | (g.buttonB.pressed ? 2 : 0) | (g.buttonX.pressed ? 4 : 0) | (g.buttonY.pressed ? 8 : 0));
            if (g.rightTrigger.pressed || g.rightShoulder.pressed) s.buttons |= 1;
            if (g.leftTrigger.pressed || g.leftShoulder.pressed) s.buttons |= 2;
        } else if (GCMicroGamepad* m = c.microGamepad) {
            s.x = axis(m.dpad.xAxis.value);
            s.y = axis(-m.dpad.yAxis.value);
            s.buttons = u16((m.buttonA.pressed ? 1 : 0) | (m.buttonX.pressed ? 2 : 0));
        }
        return s;
    }
}
}  // namespace mm
