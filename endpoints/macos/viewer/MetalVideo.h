#pragma once
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <algorithm>
#include <cmath>
#include <cstring>

// The reader owns the two planes before returning the shared slot. On Apple
// silicon this buffer is also the Metal input, with no intermediate ARGB image.
@interface ZPVideoPlanes : NSObject
@property(nonatomic, strong) id<MTLBuffer> bytes;
@property(nonatomic, strong) NSData *backup;
@property(nonatomic) BOOL pq, bgra;
@property(nonatomic) int width, height;
+ (instancetype)copyFrom:(const uint8_t *)p length:(size_t)n width:(int)w
                   height:(int)h pq:(BOOL)high bgra:(BOOL)packed;
- (NSData *)sdr;
@end
static id<MTLDevice> metalDevice() {
  static id<MTLDevice> device = MTLCreateSystemDefaultDevice();
  return device;
}
// One reader per app. Recycle only exact-size allocations. NSCache may
// discard them at any time under memory pressure, including during resize.
static NSCache<NSNumber *, id<MTLBuffer>> *videoStorage() {
  static auto pool = [] {
    auto cache = [NSCache<NSNumber *, id<MTLBuffer>> new];
    cache.countLimit = 2;
    cache.totalCostLimit = 24 * 1024 * 1024;
    return cache;
  }();
  return pool;
}
@implementation ZPVideoPlanes
- (void)dealloc {
  if (_bytes && _bytes.length <= videoStorage().totalCostLimit)
    [videoStorage() setObject:_bytes forKey:@(_bytes.length) cost:_bytes.length];
}
+ (instancetype)copyFrom:(const uint8_t *)p length:(size_t)n width:(int)w
                   height:(int)h pq:(BOOL)high bgra:(BOOL)packed {
  if (!p || w < 1 || h < 1 ||
      (packed ? (high || n != size_t(w) * h * 4)
              : (((w | h) & 1) || n != size_t(w) * h * 3 / (high ? 1 : 2))))
    return nil;
  auto frame = [ZPVideoPlanes new];
  frame.pq = high;
  frame.bgra = packed;
  frame.width = w;
  frame.height = h;
  auto storage = [videoStorage() objectForKey:@(n)];
  if (storage) {
    [videoStorage() removeObjectForKey:@(n)];
    std::memcpy(storage.contents, p, n);
    frame.bytes = storage;
  } else {
    frame.bytes = [metalDevice() newBufferWithBytes:p length:n options:MTLResourceStorageModeShared];
  }
  if (!frame.bytes)
    frame.backup = [NSData dataWithBytes:p length:n];
  return frame;
}
// Used for resize previews and if Metal or a drawable isn't available.
- (NSData *)sdr {
  if (self.bgra)
    return self.backup ?: [NSData dataWithBytes:self.bytes.contents length:self.bytes.length];
  const int w = self.width, h = self.height;
  auto result = [NSMutableData dataWithLength:size_t(w) * h * 4];
  const auto *p = static_cast<const uint8_t *>(self.bytes ? self.bytes.contents : self.backup.bytes);
  const auto *words = reinterpret_cast<const uint16_t *>(p);
  auto pixels = static_cast<uint8_t *>(result.mutableBytes);
  const bool high = self.pq;
  if (!p || !pixels)
    return nil;
  auto number = [&](size_t pos) { return high ? (words[pos] >> 6) * .25f : float(p[pos]); };
  auto linear = [](float c) {
    const float q = std::pow(std::clamp(c, 0.f, 1.f), 32.f / 2523.f);
    return 10000.f / 203.f * std::pow(std::max(0.f, q - .8359375f) /
                 (18.8515625f - 18.6875f * q), 16384.f / 2610.f);
  };
  auto gamma = [](float c) {
    return c < .0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.f/2.4f) - .055f;
  };
  auto byte = [](float x) { return uint8_t(std::clamp(x * 255.f + .5f, 0.f, 255.f)); };
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      int i = y*w+x, k = w*h + (y/2)*w + (x & ~1);
      float l = (number(i)-16.f)/219.f, u = (number(k)-128.f)/224.f;
      float v = (number(k+1)-128.f)/224.f;
      float r = l+1.402f*v, g = l-.344136f*u-.714136f*v, b = l+1.772f*u;
      if (high) {
        float rr = linear(l+1.4746f*v), gg = linear(l-.16455f*u-.57135f*v),
              bb = linear(l+1.8814f*u);
        r = 1.66049f*rr-.58764f*gg-.07285f*bb;
        g = -.12455f*rr+1.13290f*gg-.00835f*bb;
        b = -.01815f*rr-.10058f*gg+1.11873f*bb;
        float peak = std::max({r,g,b});
        float scale = peak > .72f ? (.72f+.28f*(1.f-std::exp(- (peak-.72f)/.28f)))/peak : 1.f;
        r = gamma(r*scale);
        g = gamma(g*scale);
        b = gamma(b*scale);
      }
      pixels[4*i] = byte(b);
      pixels[4*i+1] = byte(g);
      pixels[4*i+2] = byte(r);
      pixels[4*i+3] = 255;
    }
  }
  return result;
}
@end

namespace zeph::metal {
inline constexpr char source[] = R"metal(
#include <metal_stdlib>
using namespace metal;
vertex float4 fullScreen(uint i [[vertex_id]]) {
  float2 p = float2((i << 1) & 2, i & 2);
  return float4(p * 2.0 - 1.0, 0., 1.);
}
float3 toSDR(float3 pq) {
  float3 q = pow(saturate(pq), float3(32./2523.));
  float3 c = (10000./203.) * pow(max(q-.8359375, 0.) / (18.8515625-18.6875*q),
                                  float3(16384./2610.));
  float3 rgb = max(float3(dot(c, float3(1.66049, -.58764,-.07285)),
                          dot(c, float3(-.12455,1.13290,-.00835)),
                          dot(c, float3(-.01815,-.10058,1.11873))), 0.);
  float peak = max(rgb.r,max(rgb.g,rgb.b));
  if (peak > .72)
    rgb *= (.72+.28*(1.-exp(-(peak-.72)/.28)))/peak;
  return select(1.055*pow(rgb,float3(1./2.4))-.055, 12.92*rgb, rgb<.0031308);
}
fragment half4 displayImage(float4 pos [[position]], const device uchar *p [[buffer(0)]],
                            constant uint4 &size [[buffer(1)]]) {
  uint x=uint(pos.x), y=uint(pos.y), w=size.x;
  uint i=y*w+x, k=w*size.y+(y/2)*w+(x & ~1u);
  // Full-resolution detail and live YUV frames share one drawable chain.
  if (size.z == 2u) {
    uint j = 4u*i;
    return half4(p[j+2], p[j+1], p[j], 255) / 255.0h;
  }
  float3 v;
  if (size.z != 0) {
    const device ushort *u = reinterpret_cast<const device ushort *>(p);
    v = float3(u[i]>>6,u[k]>>6,u[k+1]>>6)*.25;
  } else {
    v = float3(p[i],p[k],p[k+1]);
  }
  v = (v-float3(16,128,128))/float3(219,224,224);
  float3 c;
  if (size.z != 0) {
    c = float3(v.x+1.4746*v.z, v.x-.16455*v.y-.57135*v.z, v.x+1.8814*v.y);
    if (!size.w)
      c = toSDR(c);
  } else {
    c = float3(v.x+1.402*v.z, v.x-.344136*v.y-.714136*v.z, v.x+1.772*v.y);
  }
  return half4(half3(saturate(c)),1.0h);
}
)metal";
inline id<MTLRenderPipelineState> pipeline(MTLPixelFormat format) {
  static id<MTLLibrary> library = [metalDevice()
      newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:nil];
  if (!library)
    return nil;
  static id<MTLRenderPipelineState> sdr, hdr;
  auto state = format == MTLPixelFormatRGBA16Float ? hdr : sdr;
  if (!state) {
    auto descriptor = [MTLRenderPipelineDescriptor new];
    descriptor.vertexFunction = [library newFunctionWithName:@"fullScreen"];
    descriptor.fragmentFunction = [library newFunctionWithName:@"displayImage"];
    descriptor.colorAttachments[0].pixelFormat = format;
    state = [metalDevice() newRenderPipelineStateWithDescriptor:descriptor error:nil];
    if (format == MTLPixelFormatRGBA16Float)
      hdr = state;
    else
      sdr = state;
  }
  return state;
}
inline bool display(CAMetalLayer *layer, ZPVideoPlanes *image, bool edr,
                    int sourceWidth, int sourceHeight, bool firstPicture) {
  if (!image.bytes || !layer)
    return false;
  const auto format = edr ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm;
  auto state = pipeline(format);
  static id<MTLCommandQueue> commands = [metalDevice() newCommandQueue];
  if (!commands || !state)
    return false;
  const bool configure = !layer.device || layer.pixelFormat != format;
  if (configure) {
    layer.device = metalDevice();
    layer.pixelFormat = format;
    layer.wantsExtendedDynamicRangeContent = edr;
    layer.framebufferOnly = YES;
    layer.maximumDrawableCount = 3;
    layer.allowsNextDrawableTimeout = YES;
    auto color = CGColorSpaceCreateWithName(edr ? kCGColorSpaceITUR_2100_PQ : kCGColorSpaceSRGB);
    if (!color)
      return false;
    layer.colorspace = color;
    CGColorSpaceRelease(color);
  }
  // Drop only a one-pixel encoding pad. The shader still indexes both
  // planes using their encoded stride, including on a downscaled preview.
  const int w = image.width - int(sourceWidth > 0 && sourceWidth == image.width - 1);
  const int h = image.height - int(sourceHeight > 0 && sourceHeight == image.height - 1);
  auto size = CGSizeMake(w, h);
  const bool resized = !CGSizeEqualToSize(layer.drawableSize, size);
  if (resized)
    layer.drawableSize = size;
  // On a transition, present the replacement pixels together with the
  // parent layer, its clip and the removal of the previous preview.
  // Ordinary video has no UI changes to wait for.
  const bool together = firstPicture || configure || resized;
  if (layer.presentsWithTransaction != together)
    layer.presentsWithTransaction = together;
  auto target = [layer nextDrawable];
  auto buffer = [commands commandBuffer];
  if (!target || !buffer || target.texture.width != NSUInteger(w) ||
      target.texture.height != NSUInteger(h))
    return false;
  auto pass = [MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture = target.texture;
  pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
  pass.colorAttachments[0].storeAction = MTLStoreActionStore;
  auto encoder = [buffer renderCommandEncoderWithDescriptor:pass];
  if (!encoder)
    return false;
  uint32_t dims[] = {uint32_t(image.width), uint32_t(image.height), image.bgra ? 2u : uint32_t(image.pq), uint32_t(edr)};
  [encoder setRenderPipelineState:state];
  [encoder setFragmentBuffer:image.bytes offset:0 atIndex:0];
  [encoder setFragmentBytes:dims length:sizeof(dims) atIndex:1];
  [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
  [encoder endEncoding];
  // The command references the plane buffer, not its wrapper. Keep both
  // alive until Metal has finished reading, even if a new frame replaces
  // this one on the main thread before it reaches the display.
  [buffer addCompletedHandler:^(id<MTLCommandBuffer>) { (void)image.bytes; }];
  if (together) {
    [buffer commit];
    [buffer waitUntilScheduled];
    if (buffer.status == MTLCommandBufferStatusError)
      return false;
    [target present];
  } else {
    [buffer presentDrawable:target];
    [buffer commit];
  }
  return true;
}
} // namespace zeph::metal
