#include "platform/mac/imaging.h"

#include <algorithm>
#include <cmath>

namespace imaging {

constexpr CGBitmapInfo kArgb = CGBitmapInfo(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little;
constexpr CGBitmapInfo kXrgb = CGBitmapInfo(kCGImageAlphaNoneSkipFirst) | kCGBitmapByteOrder32Little;

CGColorSpaceRef srgb() {
    static CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    return cs;
}

CGImageRef createCGImage(const u32* px, int w, int h, int strideBytes, bool opaque) {
    if (!px || w <= 0 || h <= 0) return nullptr;
    CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(px), CFIndex(strideBytes) * h);
    CGDataProviderRef dp = CGDataProviderCreateWithCFData(data);
    CGImageRef img = CGImageCreate(size_t(w), size_t(h), 8, 32, size_t(strideBytes), srgb(), opaque ? kXrgb : kArgb, dp, nullptr,
                                   false, kCGRenderingIntentDefault);
    CGDataProviderRelease(dp);
    CFRelease(data);
    return img;
}

CGImageRef createCGImage(const HostImage& img) {
    if (!img || img.px.size() < size_t(img.w) * size_t(img.h)) return nullptr;
    return createCGImage(img.px.data(), img.w, img.h, img.w * 4, false);
}

HostImage fromCGImage(CGImageRef img, int w, int h) {
    HostImage out;
    if (!img || w <= 0 || h <= 0) return out;
    out.w = w;
    out.h = h;
    out.px.assign(size_t(w) * size_t(h), 0);
    CGContextRef c = CGBitmapContextCreate(out.px.data(), size_t(w), size_t(h), 8, size_t(w) * 4, srgb(), kArgb);
    if (!c) return {};
    CGContextSetInterpolationQuality(c, kCGInterpolationHigh);
    CGContextDrawImage(c, CGRectMake(0, 0, w, h), img);
    CGContextRelease(c);
    return out;
}

HostImage scaleNearest(const HostImage& img, int f) {
    if (f <= 1 || !img) return img;
    HostImage out;
    out.w = img.w * f;
    out.h = img.h * f;
    out.px.resize(size_t(out.w) * size_t(out.h));
    for (int y = 0; y < out.h; ++y) {
        const u32* s = &img.px[size_t(y / f) * size_t(img.w)];
        u32* d = &out.px[size_t(y) * size_t(out.w)];
        for (int x = 0; x < out.w; ++x) d[x] = s[x / f];
    }
    return out;
}

static CFDataRef copyPng(CGImageRef img, double dpi) {
    if (!img) return nullptr;
    CFMutableDataRef data = CFDataCreateMutable(nullptr, 0);
    CGImageDestinationRef dst = CGImageDestinationCreateWithData(data, CFSTR("public.png"), 1, nullptr);
    if (!dst) { CFRelease(data); return nullptr; }
    NSDictionary* props = @{ (__bridge id)kCGImagePropertyDPIWidth: @(dpi), (__bridge id)kCGImagePropertyDPIHeight: @(dpi) };
    CGImageDestinationAddImage(dst, img, (__bridge CFDictionaryRef)props);
    bool ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    if (!ok) { CFRelease(data); return nullptr; }
    return data;
}

bool writePng(CGImageRef img, const std::string& path, double dpi) {
    CFDataRef d = copyPng(img, dpi);
    if (!d) return false;
    bool ok = [(__bridge NSData*)d writeToFile:@(path.c_str()) atomically:YES];
    CFRelease(d);
    return ok;
}

std::vector<u8> encodePng(CGImageRef img) {
    std::vector<u8> out;
    CFDataRef d = copyPng(img, 72);
    if (d) {
        const u8* p = CFDataGetBytePtr(d);
        out.assign(p, p + CFDataGetLength(d));
        CFRelease(d);
    }
    return out;
}

// Trims fully transparent margins so small glyph-like icons are centred by what is visible.
static CGRect visibleBounds(const HostImage& i) {
    int l = i.w, t = i.h, r = 0, b = 0;
    for (int y = 0; y < i.h; ++y)
        for (int x = 0; x < i.w; ++x)
            if (i.px[size_t(y) * size_t(i.w) + size_t(x)] >> 24) { l = std::min(l, x); r = std::max(r, x + 1); t = std::min(t, y); b = std::max(b, y + 1); }
    return r > l ? CGRectMake(l, t, r - l, b - t) : CGRectMake(0, 0, i.w, i.h);
}

static void drawPlaceholder(CGContextRef c, CGRect tile) {
    // A tiny framed window for programs that carry no icon.
    CGFloat u = std::round(tile.size.width * 0.6 / 16);
    if (u < 1) u = 1;
    CGFloat x = std::round(CGRectGetMidX(tile) - 8 * u), y = std::round(CGRectGetMidY(tile) - 7 * u);
    CGContextSetRGBFillColor(c, 0.15, 0.16, 0.2, 1);
    CGContextFillRect(c, CGRectMake(x, y, 16 * u, 14 * u));
    CGContextSetRGBFillColor(c, 1, 1, 1, 1);
    CGContextFillRect(c, CGRectMake(x + u, y + u, 14 * u, 9 * u));
    CGContextSetRGBFillColor(c, 0.23, 0.45, 0.85, 1);
    CGContextFillRect(c, CGRectMake(x + u, y + 11 * u, 14 * u, 2 * u));
}

CGImageRef createAppTile(const HostImage& icon, int px) {
    px = std::max(px, 8);
    CGContextRef c = CGBitmapContextCreate(nullptr, size_t(px), size_t(px), 8, 0, srgb(), kArgb);
    CGImageRef cg = createCGImage(icon);
    if (px <= 32 && cg) {
        CGContextSetInterpolationQuality(c, icon.w == px ? kCGInterpolationNone : kCGInterpolationHigh);
        CGContextDrawImage(c, CGRectMake(0, 0, px, px), cg);
    } else {
        // Proportions of the macOS icon grid: an 824 pt body on a 1024 pt canvas.
        CGFloat s = px / 1024.0, body = std::round(824 * s), inset = std::round((px - body) / 2);
        CGRect tile = CGRectMake(inset, inset, body, body);
        CGPathRef path = CGPathCreateWithRoundedRect(tile, body * 0.2237, body * 0.2237, nullptr);
        CGContextSaveGState(c);
        CGColorRef shadow = CGColorCreateSRGB(0, 0, 0, 0.32);
        CGContextSetShadowWithColor(c, CGSizeMake(0, -10 * s), 24 * s, shadow);
        CGColorRelease(shadow);
        CGContextSetRGBFillColor(c, 0.94, 0.95, 0.96, 1);
        CGContextAddPath(c, path);
        CGContextFillPath(c);
        CGContextRestoreGState(c);
        CGContextSaveGState(c);
        CGContextAddPath(c, path);
        CGContextClip(c);
        const CGFloat comps[] = {1, 1, 1, 1, 0.86, 0.875, 0.905, 1};
        CGGradientRef g = CGGradientCreateWithColorComponents(srgb(), comps, nullptr, 2);
        CGContextDrawLinearGradient(c, g, CGPointMake(0, CGRectGetMaxY(tile)), CGPointMake(0, tile.origin.y), 0);
        CGGradientRelease(g);
        CGContextRestoreGState(c);
        CGContextSetRGBStrokeColor(c, 0, 0, 0, 0.12);
        CGContextSetLineWidth(c, std::max(1.0, 4 * s));
        CGContextAddPath(c, path);
        CGContextStrokePath(c);
        CGPathRelease(path);
        if (cg) {
            CGRect vis = visibleBounds(icon);
            CGFloat extent = std::max(vis.size.width, vis.size.height);
            // Small sources (16x16) get the same visual weight as 32x32 ones.
            CGFloat factor = std::floor(body * 0.70 / extent);
            bool nearest = factor >= 1;
            if (!nearest) factor = body * 0.70 / extent;
            CGFloat w = icon.w * factor, h = icon.h * factor;
            CGFloat x = std::round(px / 2.0 - (vis.origin.x + vis.size.width / 2) * factor);
            CGFloat y = std::round(px / 2.0 - (icon.h - vis.origin.y - vis.size.height / 2) * factor);
            CGContextSetInterpolationQuality(c, nearest ? kCGInterpolationNone : kCGInterpolationHigh);
            CGContextDrawImage(c, CGRectMake(x, y, w, h), cg);
        } else {
            drawPlaceholder(c, tile);
        }
    }
    if (cg) CGImageRelease(cg);
    CGImageRef out = CGBitmapContextCreateImage(c);
    CGContextRelease(c);
    return out;
}

// --- icns ------------------------------------------------------------------------------------------
static void be32(std::vector<u8>& v, u32 n) { for (int s = 24; s >= 0; s -= 8) v.push_back(u8(n >> s)); }

// The 16 and 32 px entries are stored as planar ARGB in icns' own run-length format.
static std::vector<u8> encodeArgb(const HostImage& i) {
    std::vector<u8> out = {'A', 'R', 'G', 'B'};
    for (int shift = 24; shift >= 0; shift -= 8) {
        std::vector<u8> plane;
        for (u32 p : i.px) {
            u32 a = p >> 24, v = (p >> shift) & 255;
            if (shift != 24 && a) v = std::min(255u, (v * 255 + a / 2) / a);   // straight alpha
            plane.push_back(u8(v));
        }
        for (size_t k = 0; k < plane.size();) {
            size_t run = 1;
            while (k + run < plane.size() && run < 130 && plane[k + run] == plane[k]) ++run;
            if (run >= 3) {
                out.push_back(u8(run + 125));
                out.push_back(plane[k]);
                k += run;
                continue;
            }
            size_t start = k;
            while (k < plane.size() && k - start < 128) {
                if (k + 2 < plane.size() && plane[k] == plane[k + 1] && plane[k] == plane[k + 2]) break;
                ++k;
            }
            out.push_back(u8(k - start - 1));
            out.insert(out.end(), plane.begin() + long(start), plane.begin() + long(k));
        }
    }
    return out;
}

bool writeIcns(const HostImage& icon, const std::string& path) {
    struct E { const char* type; int px; bool png; };
    constexpr E kEntries[] = {{"ic04", 16, false}, {"ic05", 32, false}, {"ic07", 128, true}, {"ic08", 256, true}, {"ic09", 512, true},
                              {"ic10", 1024, true}, {"ic11", 32, true}, {"ic12", 64, true}, {"ic13", 256, true}, {"ic14", 512, true}};
    std::vector<u8> body;
    for (const E& e : kEntries) {
        CGImageRef img = createAppTile(icon, e.px);
        std::vector<u8> data = e.png ? encodePng(img) : encodeArgb(fromCGImage(img, e.px, e.px));
        CGImageRelease(img);
        if (data.empty()) return false;
        body.insert(body.end(), e.type, e.type + 4);
        be32(body, u32(data.size() + 8));
        body.insert(body.end(), data.begin(), data.end());
    }
    std::vector<u8> file = {'i', 'c', 'n', 's'};
    be32(file, u32(body.size() + 8));
    file.insert(file.end(), body.begin(), body.end());
    return [[NSData dataWithBytes:file.data() length:file.size()] writeToFile:@(path.c_str()) atomically:YES];
}

}  // namespace imaging
