// Finder icons for the shell and the common dialogs. Rendering happens off screen, so it works in headless
// mode too.
#include "platform/mac/imaging.h"

#include "core/task.h"
#include "ext/shell.h"

namespace shell {
namespace {

HostImage render(NSImage* img, int px) {
    HostImage out;
    if (!img || px <= 0 || img.size.width <= 0 || img.size.height <= 0) return out;
    std::vector<u32> bits(size_t(px) * size_t(px), 0);
    CGContextRef cg = CGBitmapContextCreate(bits.data(), size_t(px), size_t(px), 8, size_t(px) * 4, imaging::srgb(),
                                            uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Little));
    if (!cg) return out;
    CGFloat k = std::min(px / img.size.width, px / img.size.height);
    NSSize s = NSMakeSize(img.size.width * k, img.size.height * k);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:cg flipped:NO];
    NSGraphicsContext.currentContext.imageInterpolation = NSImageInterpolationHigh;
    [img drawInRect:NSMakeRect((px - s.width) / 2, (px - s.height) / 2, s.width, s.height)];
    [NSGraphicsContext restoreGraphicsState];
    CGContextRelease(cg);
    out.w = out.h = px;
    out.px = std::move(bits);
    return out;
}

NSImage* deviceIcon(NSString* name) {
    // Generic volume artwork that every macOS version ships.
    NSString* dir = @"/System/Library/Extensions/IOStorageFamily.kext/Contents/Resources/";
    return [[NSImage alloc] initWithContentsOfFile:[dir stringByAppendingPathComponent:name]];
}

NSImage* imageFor(MacIcon kind) {
    NSWorkspace* ws = NSWorkspace.sharedWorkspace;
    NSImage* img = nil;
    switch (kind) {
    case MacIcon::Folder:
    case MacIcon::OpenFolder: return [ws iconForContentType:UTTypeFolder];
    case MacIcon::HardDisk: img = deviceIcon(@"Internal.icns"); break;
    case MacIcon::RemovableDisk: img = deviceIcon(@"Removable.icns"); break;
    case MacIcon::CdRom: img = [[NSImage alloc] initWithContentsOfFile:@"/System/Library/Extensions/IOCDStorageFamily.kext/Contents/Resources/CD.icns"]; break;
    case MacIcon::NetworkDisk: img = [NSImage imageNamed:NSImageNameNetwork]; break;
    case MacIcon::Document: return [ws iconForContentType:UTTypeData];
    case MacIcon::Printer: img = [NSImage imageNamed:@"NSPrinter"]; break;
    }
    return img ? img : [ws iconForContentType:UTTypeVolume];
}

}  // namespace

HostImage macIcon(MacIcon kind, int px) {
    HostImage out;
    mainexec::run([&] { @autoreleasepool { out = render(imageFor(kind), px); } });
    return out;
}

HostImage macFileIcon(const std::string& hostPath, int px) {
    HostImage out;
    mainexec::run([&] {
        @autoreleasepool {
            NSString* path = [NSString stringWithUTF8String:hostPath.c_str()];
            if (!path) return;
            NSImage* img = nil;
            if ([NSFileManager.defaultManager fileExistsAtPath:path]) img = [NSWorkspace.sharedWorkspace iconForFile:path];
            else if (UTType* t = path.pathExtension.length ? [UTType typeWithFilenameExtension:path.pathExtension] : nil)
                img = [NSWorkspace.sharedWorkspace iconForContentType:t];
            out = render(img ? img : imageFor(MacIcon::Document), px);
        }
    });
    return out;
}

HostImage macAppTile(const HostImage& icon, int px) {
    HostImage out;
    @autoreleasepool {
        CGImageRef cg = imaging::createAppTile(icon, px);
        out = imaging::fromCGImage(cg, px, px);
        CGImageRelease(cg);
    }
    return out;
}

}  // namespace shell
