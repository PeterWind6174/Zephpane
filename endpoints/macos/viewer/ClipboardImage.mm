#include "ClipboardImage.h"
#import <ImageIO/ImageIO.h>
#include <QBuffer>
#include <QImage>

namespace zeph::macImage {
std::optional<Clip> pixels(NSData *bytes) {
  if (!bytes.length || bytes.length > 48 * 1024 * 1024)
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
  if (!w || !h || w > 8192 || h > 8192 || w * h > maxImagePixels) {
    CFRelease(source);
    return {};
  }
  auto image = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
  CFRelease(source);
  if (!image)
    return {};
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
