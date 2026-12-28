// CoreGraphics helpers shared by the mac platform, the headless compositor and the app bundler.
// Nothing here needs a window server connection.
#pragma once
#include "platform/mac/cocoa.h"

#include "platform/platform.h"

namespace imaging {

CGColorSpaceRef srgb();                                   // borrowed
CGImageRef createCGImage(const HostImage& img);           // premultiplied ARGB; +1 retained, null when empty
CGImageRef createCGImage(const u32* px, int w, int h, int strideBytes, bool opaque);   // copies the pixels
HostImage fromCGImage(CGImageRef img, int w, int h);      // redrawn at w x h
HostImage scaleNearest(const HostImage& img, int factor);
bool writePng(CGImageRef img, const std::string& path, double dpi = 72);
std::vector<u8> encodePng(CGImageRef img);

// The Dock/Finder icon of a guest program: its classic icon centred on a macOS style rounded tile,
// magnified by a whole factor so the pixels stay crisp. Up to 32 px the bare icon is used.
CGImageRef createAppTile(const HostImage& icon, int px);  // +1 retained, never null
// Complete .icns with every size macOS asks for.
bool writeIcns(const HostImage& icon, const std::string& path);

}  // namespace imaging
