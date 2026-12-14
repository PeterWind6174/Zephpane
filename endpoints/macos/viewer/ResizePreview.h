#pragma once
#import <Accelerate/Accelerate.h>
#import <CoreGraphics/CoreGraphics.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace zeph {
// One small, opaque thumbnail per drag. The kernel is a separable Gaussian
// (sigma ~2.25 thumbnail pixels). Extending the edge avoids dark halos. A
// CPU buffer lets the source CGImage retire independently of the preview.
inline CGImageRef makeResizePreview(CGImageRef image) CF_RETURNS_RETAINED {
  if (!image)
    return nullptr;
  const auto w = CGImageGetWidth(image), h = CGImageGetHeight(image);
  if (!w || !h)
    return nullptr;
  const double scale = std::min(1., 448. / std::max(w, h));
  const size_t width = std::max(1L, std::lround(w * scale));
  const size_t height = std::max(1L, std::lround(h * scale));
  const size_t row = width * 4;
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  auto ctx = CGBitmapContextCreate(nullptr, width, height, 8, row, space,
                                   uint32_t(kCGBitmapByteOrder32Little) |
                                       uint32_t(kCGImageAlphaNoneSkipFirst));
  CGColorSpaceRelease(space);
  if (!ctx)
    return nullptr;
  auto bounds = CGRectMake(0, 0, width, height);
  CGContextSetRGBFillColor(ctx, .78, .8, .82, 1);
  CGContextFillRect(ctx, bounds);
  CGContextSetInterpolationQuality(ctx, kCGInterpolationMedium);
  CGContextDrawImage(ctx, bounds, image);

  constexpr int16_t weights[] = {1, 3, 7, 14, 23, 31, 34, 31, 23, 14, 7, 3, 1};
  std::vector<uint8_t> intermediate(row * height);
  vImage_Buffer a{CGBitmapContextGetData(ctx), height, width, row};
  vImage_Buffer b{intermediate.data(), height, width, row};
  auto convolve = [&](vImage_Buffer *src, vImage_Buffer *dst, uint32_t rows,
                      uint32_t columns) {
    return vImageConvolve_ARGB8888(src, dst, nullptr, 0, 0, weights, rows,
                                   columns, 192, nullptr, kvImageEdgeExtend);
  };
  CGImageRef result = nullptr;
  if (convolve(&a, &b, 1, 13) == kvImageNoError &&
      convolve(&b, &a, 13, 1) == kvImageNoError)
    result = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  return result;
}
} // namespace zeph
