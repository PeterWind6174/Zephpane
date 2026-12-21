#include "ClipboardImage.h"
#import <ImageIO/ImageIO.h>
#include <QBuffer>
#include <QImage>
#include <algorithm>
#include <cmath>

namespace zeph::macImage {
std::optional<Clip> pixels(NSData *bytes) {
  if (!bytes.length || bytes.length > 72 * 1024 * 1024)
    return {};
  auto source = CGImageSourceCreateWithData((__bridge CFDataRef)bytes, nullptr);
  if (!source)
    return {};
  NSDictionary *props =
      CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr));
  auto w = [props[(__bridge NSString *)kCGImagePropertyPixelWidth]
      unsignedLongLongValue];
  auto h = [props[(__bridge NSString *)kCGImagePropertyPixelHeight]
      unsignedLongLongValue];
  if (!w || !h || w > 8192 || h > 8192 || w * h > 32 * 1024 * 1024) {
    CFRelease(source);
    return {};
  }
  CGImageRef image;
  if (w * h > maxImagePixels) {
    // Retina and 5K screenshots can exceed the negotiated pixel budget.
    // Let ImageIO scale once at decode time, preserving the aspect ratio.
    const double scale = std::sqrt(double(maxImagePixels) / double(w * h));
    const auto edge = int(std::max(w, h) * scale) - 2;
    NSDictionary *options = @{
      (__bridge id)kCGImageSourceCreateThumbnailFromImageAlways: @YES,
      (__bridge id)kCGImageSourceThumbnailMaxPixelSize: @(edge),
      (__bridge id)kCGImageSourceCreateThumbnailWithTransform: @YES
    };
    image = CGImageSourceCreateThumbnailAtIndex(source, 0, (__bridge CFDictionaryRef)options);
  } else {
    image = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
  }
  CFRelease(source);
  if (!image)
    return {};
  w = CGImageGetWidth(image);
  h = CGImageGetHeight(image);
  if (!w || !h || w > 8192 || h > 8192 || w * h > maxImagePixels) {
    CGImageRelease(image);
    return {};
  }
  QImage dst(int(w), int(h), QImage::Format_ARGB32_Premultiplied);
  if (dst.isNull()) {
    CGImageRelease(image);
    return {};
  }
  dst.fill(Qt::transparent);
  auto colors = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  auto context =
      CGBitmapContextCreate(dst.bits(), w, h, 8, dst.bytesPerLine(), colors,
                            uint32_t(kCGBitmapByteOrder32Little) |
                                uint32_t(kCGImageAlphaPremultipliedFirst));
  CGColorSpaceRelease(colors);
  if (!context) {
    CGImageRelease(image);
    return {};
  }
  CGContextDrawImage(context, CGRectMake(0, 0, w, h), image);
  CGContextRelease(context);
  CGImageRelease(image);
  dst.convertTo(QImage::Format_ARGB32);
  Clip clip;
  clip.width = uint32_t(w);
  clip.height = uint32_t(h);
  clip.bgra.assign(dst.constBits(), dst.constBits() + dst.sizeInBytes());
  return clip;
}
NSData *png(const Clip &clip) {
  if (clip.right() != ClipImage || !clip.valid())
    return nil;
  QImage image(clip.bgra.data(), int(clip.width), int(clip.height),
               QImage::Format_ARGB32);
  QBuffer encoded;
  if (!encoded.open(QIODevice::WriteOnly) || !image.save(&encoded, "PNG"))
    return nil;
  auto &out = encoded.buffer();
  return [NSData dataWithBytes:out.data() length:out.size()];
}
} // namespace zeph::macImage
