#include "win-clipboard.h"
#include <cstring>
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
  return 0;
}
