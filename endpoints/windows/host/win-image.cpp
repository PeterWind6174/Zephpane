#include "win-clipboard.h"
#include <cstdlib>
#include <cstring>
using namespace zeph;

Bytes dibClipboardImage(const Clip &item) {
  if (item.right() != ClipImage || !item.valid())
    return {};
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
  Bytes out(sizeof(h) + item.bgra.size());
  std::memcpy(out.data(), &h, sizeof(h));
  std::memcpy(out.data() + sizeof(h), item.bgra.data(), item.bgra.size());
  return out;
}
// Offer an explicit bottom-up BI_RGB bitmap as well as the alpha-capable V5
// item. Older editors may only understand positive heights and 24-bit DIBs.
Bytes legacyClipboardImage(const Clip &item) {
  if (item.right() != ClipImage || !item.valid())
    return {};
  const size_t stride = (size_t(item.width) * 3 + 3) & ~size_t(3);
  BITMAPINFOHEADER h{};
  h.biSize = sizeof(h);
  h.biWidth = LONG(item.width);
  h.biHeight = LONG(item.height);
  h.biPlanes = 1;
  h.biBitCount = 24;
  h.biCompression = BI_RGB;
  h.biSizeImage = DWORD(stride * item.height);
  Bytes out(sizeof(h) + h.biSizeImage);
  std::memcpy(out.data(), &h, sizeof(h));
  for (size_t y = 0; y < item.height; ++y) {
    const auto *src = item.bgra.data() + y * item.width * 4;
    auto *dst = out.data() + sizeof(h) + (item.height - 1 - y) * stride;
    for (size_t x = 0; x < item.width; ++x) {
      // The fallback has no alpha. Composite straight BGRA on white.
      unsigned a = src[3];
      for (int channel = 0; channel < 3; ++channel)
        dst[channel] = uint8_t((src[channel] * a + 127) / 255 + 255 - a);
      src += 4;
      dst += 3;
    }
  }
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
  if (size_t(c.width) * c.height > maxImagePixels ||
      start + stride * c.height > packed.size())
    return {};
  c.bgra.resize(size_t(c.width) * c.height * 4);
  for (size_t y = 0; y < c.height; ++y) {
    auto row = packed.data() + start +
               (h.biHeight < 0 ? y : c.height - 1 - y) * stride;
    auto dst = c.bgra.data() + y * c.width * 4;
    for (size_t x = 0; x < c.width; ++x) {
      std::memcpy(dst + 4 * x, row + step * x, 3);
      dst[4 * x + 3] = alpha ? row[x * step + 3] : 255;
    }
  }
  return c;
}
