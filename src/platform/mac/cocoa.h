// System frameworks for Objective-C++ files. Carbon's Point, Rect and ResType clash with the guest types of the
// same name, so they are renamed while the SDK headers are read. Include this first.
#pragma once
#define Point MacTypesPoint
#define Rect MacTypesRect
#define ResType MacTypesResType
#import <Cocoa/Cocoa.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>
#import <IOSurface/IOSurface.h>
#import <Quartz/Quartz.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#undef Point
#undef Rect
#undef ResType
