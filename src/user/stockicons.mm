// The predefined icons, drawn from macOS system symbols.
#include "platform/mac/imaging.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "core/task.h"

namespace user {

namespace {
NSImage* symbol(NSString* name, NSColor* mark, NSColor* body) {
    NSImageSymbolConfiguration* cfg = [NSImageSymbolConfiguration configurationWithPointSize:56 weight:NSFontWeightRegular];
    cfg = [cfg configurationByApplyingConfiguration:[NSImageSymbolConfiguration configurationWithPaletteColors:@[ mark, body ]]];
    return [[NSImage imageWithSystemSymbolName:name accessibilityDescription:nil] imageWithSymbolConfiguration:cfg];
}

HostImage render(int kind, int px) {
    NSImage* img = nil;
    switch (kind) {
    case 1: img = symbol(@"xmark.octagon.fill", NSColor.whiteColor, NSColor.systemRedColor); break;
    case 2: img = symbol(@"questionmark.circle.fill", NSColor.whiteColor, NSColor.systemBlueColor); break;
    case 3: img = symbol(@"exclamationmark.triangle.fill", NSColor.blackColor, NSColor.systemYellowColor); break;
    case 4: img = symbol(@"info.circle.fill", NSColor.whiteColor, NSColor.systemBlueColor); break;
    default: img = [NSWorkspace.sharedWorkspace iconForContentType:UTTypeApplicationBundle]; break;
    }
    HostImage out;
    if (!img || img.size.width <= 0 || img.size.height <= 0) return out;
    out.w = out.h = px;
    out.px.assign(size_t(px) * size_t(px), 0);
    CGContextRef cg = CGBitmapContextCreate(out.px.data(), size_t(px), size_t(px), 8, size_t(px) * 4, imaging::srgb(),
                                            uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Little));
    if (!cg) return {};
    CGFloat room = px - (kind ? px / 16.0 : 0), k = std::min(room / img.size.width, room / img.size.height);
    NSSize s = NSMakeSize(img.size.width * k, img.size.height * k);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:cg flipped:NO];
    NSGraphicsContext.currentContext.imageInterpolation = NSImageInterpolationHigh;
    [img drawInRect:NSMakeRect((px - s.width) / 2, (px - s.height) / 2, s.width, s.height)];
    [NSGraphicsContext restoreGraphicsState];
    CGContextRelease(cg);
    return out;
}
}  // namespace

// kind: 0 program, 1 stop, 2 question, 3 warning, 4 information.
HostImage stockSymbol(int kind, int px) {
    HostImage out;
    mainexec::run([&] { @autoreleasepool { out = render(kind, px); } });
    return out;
}
}  // namespace user
