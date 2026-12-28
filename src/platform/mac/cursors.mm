// Windows cursor shapes -> NSCursor.
#include "platform/mac/mac_internal.h"

#include <algorithm>

// An SF Symbol with a white outline, for shapes macOS has no public cursor for.
static NSCursor* symbolCursor(NSString* name, CGFloat size, NSPoint hot) {
    NSImageSymbolConfiguration* cfg = [NSImageSymbolConfiguration configurationWithPointSize:size weight:NSFontWeightSemibold];
    NSImage* sym = [[NSImage imageWithSystemSymbolName:name accessibilityDescription:nil] imageWithSymbolConfiguration:cfg];
    if (!sym) return NSCursor.arrowCursor;
    NSSize s = NSMakeSize(sym.size.width + 4, sym.size.height + 4);
    NSImage* (^tinted)(NSColor*) = ^(NSColor* c) {
        return [NSImage imageWithSize:sym.size flipped:NO drawingHandler:^BOOL(NSRect r) {
            [sym drawInRect:r];
            [c set];
            NSRectFillUsingOperation(r, NSCompositingOperationSourceIn);
            return YES;
        }];
    };
    NSImage *black = tinted(NSColor.blackColor), *white = tinted(NSColor.whiteColor);
    NSImage* img = [NSImage imageWithSize:s flipped:NO drawingHandler:^BOOL(NSRect r) {
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                [white drawInRect:NSMakeRect(2 + dx, 2 + dy, sym.size.width, sym.size.height)];
        [black drawInRect:NSMakeRect(2, 2, sym.size.width, sym.size.height)];
        return YES;
    }];
    return [[NSCursor alloc] initWithImage:img hotSpot:NSMakePoint(s.width * hot.x, s.height * hot.y)];
}

static NSCursor* diagonal(bool nwse) {
    if (@available(macOS 15.0, *))
        return [NSCursor frameResizeCursorFromPosition:nwse ? NSCursorFrameResizePositionBottomRight : NSCursorFrameResizePositionBottomLeft
                                          inDirections:NSCursorFrameResizeDirectionsAll];
    return symbolCursor(nwse ? @"arrow.up.left.and.arrow.down.right" : @"arrow.up.right.and.arrow.down.left", 13, NSMakePoint(0.5, 0.5));
}

NSCursor* cursorFor(const HostCursor& c) {
    if (c.shape == CursorShape::Icon && c.image) {
        NSImage* img = imageFrom(c.image);
        NSPoint hot = NSMakePoint(std::clamp(c.hotX, 0, c.image.w), std::clamp(c.hotY, 0, c.image.h));
        return [[NSCursor alloc] initWithImage:img hotSpot:hot];
    }
    static std::map<int, NSCursor*> cache;
    NSCursor* __strong& n = cache[int(c.shape)];
    if (n) return n;
    switch (c.shape) {
    case CursorShape::None:
        n = [[NSCursor alloc] initWithImage:[NSImage imageWithSize:NSMakeSize(16, 16) flipped:NO drawingHandler:^BOOL(NSRect) { return YES; }] hotSpot:NSZeroPoint];
        break;
    case CursorShape::IBeam: n = NSCursor.IBeamCursor; break;
    case CursorShape::Wait: n = symbolCursor(@"hourglass", 17, NSMakePoint(0.5, 0.5)); break;
    case CursorShape::Cross: n = NSCursor.crosshairCursor; break;
    case CursorShape::UpArrow: n = symbolCursor(@"arrow.up", 16, NSMakePoint(0.5, 0.05)); break;
    case CursorShape::SizeAll: n = symbolCursor(@"arrow.up.and.down.and.arrow.left.and.right", 14, NSMakePoint(0.5, 0.5)); break;
    case CursorShape::SizeNS:
        if (@available(macOS 15.0, *)) n = NSCursor.rowResizeCursor;
        else n = NSCursor.resizeUpDownCursor;
        break;
    case CursorShape::SizeWE:
        if (@available(macOS 15.0, *)) n = NSCursor.columnResizeCursor;
        else n = NSCursor.resizeLeftRightCursor;
        break;
    case CursorShape::SizeNWSE: n = diagonal(true); break;
    case CursorShape::SizeNESW: n = diagonal(false); break;
    case CursorShape::Hand: n = NSCursor.pointingHandCursor; break;
    case CursorShape::Arrow:
    case CursorShape::Icon: n = NSCursor.arrowCursor; break;
    }
    return n;
}
