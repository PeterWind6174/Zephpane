#include "window-corners.h"
#include <iostream>
#include <vector>

int main() {
  using zeph::WindowCorners;
  constexpr int w = 133, h = 161, pitch = w * 4 + 68;
  std::vector<uint8_t> bgra(pitch * h, 255);
  auto measure = [&] {
    return WindowCorners::measure(bgra.data(), w, h, pitch);
  };
  if (!measure().empty() ||
      !WindowCorners::measure(nullptr, w, h, pitch).empty() ||
      !WindowCorners::measure(bgra.data(), w, h, w * 4 - 1).empty() ||
      !WindowCorners::measure(bgra.data(), -1, h, pitch).empty())
    return 1;
  for (auto value : {0, 1, 127, 255}) {
    std::fill(bgra.begin(), bgra.end(), uint8_t(value));
    if (!measure().empty())
      return 2;
  }
  // Each corner can have a different radius. Stride padding, black opaque
  // content and partially transparent antialiasing samples must survive.
  for (int radius = 1; radius <= 32; ++radius) {
    std::fill(bgra.begin(), bgra.end(), 0);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x)
        bgra[y * pitch + x * 4 + 3] = 255;
    int expected = 0;
    for (int c = 0; c < 4; ++c)
      for (int y = 0; y < radius; ++y) {
        int n = std::max(0, radius - y - c);
        for (int x = 0; x <= n; ++x) {
          int left = (c & 1) ? w - 1 - x : x, top = (c & 2) ? h - 1 - y : y;
          bgra[top * pitch + left * 4 + 3] = x < n ? 0 : 1;
          expected += x < n;
        }
      }
    auto encoded = measure();
    if (encoded.size() != size_t(radius * 4))
      return 3;
    auto corners = WindowCorners::decode(encoded, w, h);
    bool pass = true;
    corners.visit(w, h, [&](int x, int y, int n) {
      if (x < 0 || y < 0 || n < 1 || x + n > w || y >= h) {
        pass = false;
        return;
      }
      for (int i = 0; i < n; ++i) {
        auto &alpha = bgra[y * pitch + (x + i) * 4 + 3];
        if (alpha)
          pass = false;
        alpha = 255;
        --expected;
      }
    });
    if (!pass || expected || !measure().empty())
      return 4;
  }
  for (auto bad : {"", "000", "AAAA1000W000", "zzz1", "XX00", "10002000"})
    if (!WindowCorners::decode(bad, w, h).empty())
      return 5;
  if (!WindowCorners::decode(std::string(132, '1'), w, h).empty() ||
      !WindowCorners::decode("W000", 8, 8).empty())
    return 6;
  std::cout << "Transparent source runs 1..32, asymmetric corners, alpha, "
               "stride and invalid metadata OK\n";
}
