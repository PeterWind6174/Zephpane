#include "win-clipboard.h"
#include <cstring>
#include <iostream>
int main() {
  zeph::Clip src;
  src.width = 2;
  src.height = 1;
  src.bgra = {1, 2, 3, 4, 0, 255, 127, 255};
  auto dib = dibClipboardImage(src);
  auto result = readClipboardImage(dib);
  if (!result || result->bgra != src.bgra)
    return 1;
  dib.pop_back();
  if (readClipboardImage(dib))
    return 2;
  BITMAPINFOHEADER h{};
  h.biSize = sizeof(h);
  h.biPlanes = 1;
  h.biBitCount = 24;
  h.biWidth = 1;
  h.biHeight = 2;
  dib.assign(sizeof(h), 0);
  std::memcpy(dib.data(), &h, sizeof(h));
  dib.insert(dib.end(), {1, 2, 3, 0, 4, 5, 6, 0});
  result = readClipboardImage(dib);
  if (!result || result->bgra != zeph::Bytes{4, 5, 6, 255, 1, 2, 3, 255})
    return 3;
  h.biHeight = INT_MIN;
  std::memcpy(dib.data(), &h, sizeof(h));
  if (readClipboardImage(dib))
    return 4;
  for (auto w : {1u, 2u, 3u, 4u, 5u, 120u, 1200u}) {
    src.width = w;
    src.height = w >= 120 ? w / 2 : 3;
    src.bgra.resize(size_t(w) * src.height * 4);
    for (size_t i = 0; i < src.bgra.size(); ++i)
      src.bgra[i] = uint8_t(i % 4 == 3 ? 255 : (i * 7 + i / w) % 256);
    auto expected = src.bgra;
    src.bgra[3] = 0;
    expected[0] = expected[1] = expected[2] = 255;
    auto old = legacyClipboardImage(src);
    auto current = dibClipboardImage(src);
    auto a = readClipboardImage(old);
    auto b = readClipboardImage(current);
    if (!a || !b || a->width != w || a->height != src.height ||
        a->bgra != expected || b->bgra != src.bgra)
      return 5;
    old.pop_back();
    if (readClipboardImage(old))
      return 6;
  }
  if (!legacyClipboardImage(zeph::Clip{"plain"}).empty())
    return 7;
  std::cout << "24-bit bottom-up and 32-bit top-down DIBs, stride, alpha, "
               "120x60 and 1200x600 OK\n";
  return 0;
}
