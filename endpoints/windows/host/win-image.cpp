#include "win-clipboard.h"
#include "libyuv.h"
#include <libyuv/scale_rgb.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
using namespace zeph;

size_t clipboardDibSize(const Clip &item, UINT format) {
  if (item.right() != ClipImage || !item.valid())
    return 0;
  if (format == CF_DIBV5)
    return sizeof(BITMAPV5HEADER) + item.bgra.size();
  if (format != CF_DIB)
    return 0;
  const size_t stride = (size_t(item.width) * 3 + 3) & ~size_t(3);
  return sizeof(BITMAPINFOHEADER) + stride * item.height;
}

namespace {
void writeV5(const Clip &item, std::span<uint8_t> out) {
  BITMAPV5HEADER h{};
  h.bV5Size = sizeof(h);
  h.bV5Width = LONG(item.width);
  h.bV5Height = -LONG(item.height);
  h.bV5Planes = 1;
  h.bV5BitCount = 32;
  h.bV5Compression = BI_BITFIELDS;
  h.bV5SizeImage = DWORD(item.bgra.size());
  h.bV5RedMask = 0x00ff0000;
  h.bV5GreenMask = 0x0000ff00;
  h.bV5BlueMask = 0x000000ff;
  h.bV5AlphaMask = 0xff000000;
  h.bV5CSType = LCS_sRGB;
  h.bV5Intent = LCS_GM_IMAGES;
  std::memcpy(out.data(), &h, sizeof(h));
  std::memcpy(out.data() + sizeof(h), item.bgra.data(), item.bgra.size());
}
// Offer an explicit bottom-up BI_RGB bitmap as well as the alpha-capable V5
// item. Older editors may only understand positive heights and 24-bit DIBs.
void writeLegacy(const Clip &item, std::span<uint8_t> out) {
  const size_t stride = (size_t(item.width) * 3 + 3) & ~size_t(3);
  BITMAPINFOHEADER h{};
  h.biSize = sizeof(h);
  h.biWidth = LONG(item.width);
  h.biHeight = LONG(item.height);
  h.biPlanes = 1;
  h.biBitCount = 24;
  h.biCompression = BI_RGB;
  h.biSizeImage = DWORD(stride * item.height);
  std::memcpy(out.data(), &h, sizeof(h));
  for (size_t y = 0; y < item.height; ++y) {
    const auto *src = item.bgra.data() + y * item.width * 4;
    auto *dst = out.data() + sizeof(h) + (item.height - 1 - y) * stride;
    for (size_t x = 0; x < item.width; ++x) {
      // The fallback has no alpha. Composite straight BGRA on white.
      unsigned a = src[3];
      if (a == 255)
        std::memcpy(dst, src, 3);
      else
        for (int channel = 0; channel < 3; ++channel)
          dst[channel] = uint8_t((src[channel] * a + 127) / 255 + 255 - a);
      src += 4;
      dst += 3;
    }
    if (auto pad = stride - size_t(item.width) * 3)
      std::memset(dst, 0, pad);
  }
}

// A full 5K display or a pair of 1440p screens can exceed the on-wire
// pixel budget. Scale while reading the DIB, never an encoded payload.
std::optional<Clip> scaledDib(const uint8_t *pixels, int stride, int width,
                              int height, int step, bool alpha) {
  const double factor = std::sqrt(double(maxImagePixels) / (width * height));
  const int w = int(width * factor), h = int(height * factor);
  Clip dst;
  dst.width = w;
  dst.height = h;
  dst.bgra.resize(size_t(w) * h * 4);
  auto *out = dst.bgra.data();
  if (step == 3) {
    Bytes rgb(size_t(w) * h * 3);
    if (libyuv::RGBScale(pixels, stride, width, height, rgb.data(), w * 3,
                         w, h, libyuv::kFilterBilinear) ||
        libyuv::RGB24ToARGB(rgb.data(), w * 3, out, w * 4, w, h))
      return {};
  } else {
    // Filtering straight alpha produces dark fringes around transparent
    // content. Keep the fully opaque screenshot path copy-free.
    Bytes premultiplied;
    if (alpha) {
      for (int y = 0; y < height && premultiplied.empty(); ++y) {
        auto *row = pixels + ptrdiff_t(y) * stride;
        for (int x = 0; x < width; ++x) {
          if (row[x * 4 + 3] == 255)
            continue;
          premultiplied.resize(size_t(width) * height * 4);
          if (libyuv::ARGBAttenuate(pixels, stride, premultiplied.data(),
                                    width * 4, width, height))
            return {};
          pixels = premultiplied.data();
          stride = width * 4;
          break;
        }
      }
    }
    if (libyuv::ARGBScale(pixels, stride, width, height, out, w * 4, w, h,
                          libyuv::kFilterBilinear))
      return {};
    if (!premultiplied.empty() &&
        libyuv::ARGBUnattenuate(out, w * 4, out, w * 4, w, h))
      return {};
    if (!alpha)
      for (size_t i = 3; i < dst.bgra.size(); i += 4)
        out[i] = 255;
  }
  return dst;
}
} // namespace

bool writeClipboardDib(const Clip &item, UINT format, std::span<uint8_t> out) {
  if (out.empty() || out.size() != clipboardDibSize(item, format))
    return false;
  if (format == CF_DIBV5)
    writeV5(item, out);
  else
    writeLegacy(item, out);
  return true;
}

Bytes dibClipboardImage(const Clip &item) {
  Bytes out(clipboardDibSize(item, CF_DIBV5));
  writeClipboardDib(item, CF_DIBV5, out);
  return out;
}
Bytes legacyClipboardImage(const Clip &item) {
  Bytes out(clipboardDibSize(item, CF_DIB));
  writeClipboardDib(item, CF_DIB, out);
  return out;
}
std::optional<Clip> readClipboardImage(std::span<const uint8_t> packed) {
  BITMAPINFOHEADER h{};
  if (packed.size() < sizeof(h))
    return {};
  std::memcpy(&h, packed.data(), sizeof(h));
  if ((h.biSize != sizeof(h) && h.biSize != sizeof(BITMAPV4HEADER) &&
       h.biSize != sizeof(BITMAPV5HEADER)) ||
      h.biSize > packed.size() || h.biPlanes != 1 || h.biWidth <= 0 ||
      h.biWidth > 8192 || h.biHeight == 0 || h.biHeight > 8192 ||
      h.biHeight < -8192 || (h.biBitCount != 24 && h.biBitCount != 32) ||
      h.biClrUsed)
    return {};
  bool alpha = false;
  size_t start = h.biSize;
  if (h.biSize == sizeof(BITMAPV5HEADER)) {
    BITMAPV5HEADER v{};
    std::memcpy(&v, packed.data(), sizeof(v));
    if (v.bV5ProfileSize || v.bV5ProfileData)
      return {};
  }
  if (h.biCompression == BI_BITFIELDS) {
    DWORD masks[4]{};
    const auto n = h.biSize == sizeof(h) ? 3 : 4;
    if (h.biBitCount != 32 || packed.size() < sizeof(h) + n * 4)
      return {};
    std::memcpy(masks, packed.data() + sizeof(h), n * 4);
    if (masks[0] != 0xff0000 || masks[1] != 0xff00 || masks[2] != 0xff ||
        (masks[3] && masks[3] != 0xff000000))
      return {};
    alpha = masks[3] != 0;
    if (n == 3)
      start += 12;
  } else if (h.biCompression != BI_RGB)
    return {};
  Clip c;
  c.width = h.biWidth;
  c.height = uint32_t(std::abs(h.biHeight));
  auto step = h.biBitCount / 8;
  auto stride = (size_t(c.width) * step + 3) & ~size_t(3);
  const auto count = size_t(c.width) * c.height;
  if (count > 32 * 1024 * 1024 || start + stride * c.height > packed.size())
    return {};
  if (count > maxImagePixels) {
    const bool flip = h.biHeight > 0;
    auto *top = packed.data() + start + (flip ? (c.height - 1) * stride : 0);
    return scaledDib(top, flip ? -int(stride) : int(stride), int(c.width),
                     int(c.height), step, alpha);
  }
  c.bgra.resize(count * 4);
  for (size_t y = 0; y < c.height; ++y) {
    auto row = packed.data() + start +
               (h.biHeight < 0 ? y : c.height - 1 - y) * stride;
    auto dst = c.bgra.data() + y * c.width * 4;
    if (alpha) {
      std::memcpy(dst, row, size_t(c.width) * 4);
      continue;
    }
    for (size_t x = 0; x < c.width; ++x) {
      std::memcpy(dst + 4 * x, row + step * x, 3);
      dst[4 * x + 3] = 255;
    }
  }
  return c;
}
