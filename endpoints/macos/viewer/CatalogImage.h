#pragma once
#import <AppKit/AppKit.h>

static inline NSImage *catalogImage(NSString *raw, CGFloat points) {
  if (![raw isKindOfClass:NSString.class] || raw.length > 32 * 1024)
    return nil;
  // The viewer has decoded and re-encoded the limited-size Shell image.
  NSString *prefix = @"data:image/png;base64,";
  if ([raw hasPrefix:prefix]) {
    auto data = [[NSData alloc] initWithBase64EncodedString:[raw substringFromIndex:prefix.length] options:0];
    NSBitmapImageRep *rep = data ? [NSBitmapImageRep imageRepWithData:data] : nil;
    if (!rep.CGImage || (rep.pixelsWide != 48 && rep.pixelsWide != 64) || rep.pixelsHigh != rep.pixelsWide)
      return nil;
    return [[NSImage alloc] initWithCGImage:rep.CGImage size:NSMakeSize(points, points)];
  }
  if (raw.length > 5464)
    return nil;
  NSData *data = [[NSData alloc] initWithBase64EncodedString:raw options:0];
  if (data.length != 4096)
    return nil;
  CGDataProviderRef src = CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGImageRef img = CGImageCreate(32, 32, 8, 32, 128, space,
      CGBitmapInfo(kCGBitmapByteOrder32Little) | CGBitmapInfo(kCGImageAlphaPremultipliedFirst), src,
      nullptr, false, kCGRenderingIntentDefault);
  CGColorSpaceRelease(space);
  CGDataProviderRelease(src);
  if (!img)
    return nil;
  NSImage *result = [[NSImage alloc] initWithCGImage:img size:NSMakeSize(points, points)];
  CGImageRelease(img);
  return result;
}
