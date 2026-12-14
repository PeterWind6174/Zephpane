#pragma once
#include "FrameMemory.h"
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#include <cstring>

namespace zeph {
// The pipe's slot can be reused immediately after frameRead. Give CA a
// distinct, immutable BGRA surface; never hand it the shared mapping itself.
inline IOSurfaceRef makeLayerFrame(const void *bytes, size_t length, int w,
                                    int h) CF_RETURNS_RETAINED {
  if (!bytes || w < 1 || h < 1 || uint64_t(w) * h * 4 != length ||
      length > FrameMemory::capacity)
    return nullptr;
  NSDictionary *layout = @{
    (__bridge NSString *)kIOSurfaceWidth : @(w),
    (__bridge NSString *)kIOSurfaceHeight : @(h),
    (__bridge NSString *)kIOSurfacePixelFormat : @(uint32_t('BGRA')),
    (__bridge NSString *)kIOSurfaceBytesPerElement : @4,
  };
  auto surface = IOSurfaceCreate((__bridge CFDictionaryRef)layout);
  if (!surface)
    return nullptr;
  const auto row = size_t(w) * 4, stride = IOSurfaceGetBytesPerRow(surface);
  if (stride < row || stride > IOSurfaceGetAllocSize(surface) / h ||
      IOSurfaceLock(surface, 0, nullptr) != kIOReturnSuccess) {
    CFRelease(surface);
    return nullptr;
  }
  auto dst = static_cast<uint8_t *>(IOSurfaceGetBaseAddress(surface));
  if (dst && stride == row)
    memcpy(dst, bytes, length);
  else if (dst)
    for (int y = 0; y < h; ++y)
      memcpy(dst + y * stride, static_cast<const uint8_t *>(bytes) + y * row, row);
  if (IOSurfaceUnlock(surface, 0, nullptr) != kIOReturnSuccess || !dst) {
    CFRelease(surface);
    return nullptr;
  }
  return surface;
}

// Read only for the first resize preview. Keep the source alive until the
// last Core Graphics client releases its provider, even across layer swaps.
inline CGImageRef layerImage(id content) CF_RETURNS_RETAINED {
  if (!content)
    return nullptr;
  const auto type = CFGetTypeID((__bridge CFTypeRef)content);
  if (type == CGImageGetTypeID())
    return CGImageRetain((__bridge CGImageRef)content);
  if (type != IOSurfaceGetTypeID())
    return nullptr;
  auto surface = (__bridge IOSurfaceRef)content;
  if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, nullptr) != kIOReturnSuccess)
    return nullptr;
  auto release = [](void *info, const void *, size_t) {
    auto buffer = static_cast<IOSurfaceRef>(info);
    IOSurfaceUnlock(buffer, kIOSurfaceLockReadOnly, nullptr);
    CFRelease(buffer);
  };
  CFRetain(surface);
  auto provider = CGDataProviderCreateWithData(
      surface, IOSurfaceGetBaseAddress(surface), IOSurfaceGetAllocSize(surface),
      release);
  if (!provider) {
    release(surface, nullptr, 0);
    return nullptr;
  }
  auto space = CGColorSpaceCreateDeviceRGB();
  auto img = CGImageCreate(IOSurfaceGetWidth(surface), IOSurfaceGetHeight(surface),
                           8, 32, IOSurfaceGetBytesPerRow(surface), space,
                           uint32_t(kCGBitmapByteOrder32Little) |
                               uint32_t(kCGImageAlphaPremultipliedFirst),
                           provider, nullptr, false, kCGRenderingIntentDefault);
  CGColorSpaceRelease(space);
  CGDataProviderRelease(provider);
  return img;
}
} // namespace zeph
