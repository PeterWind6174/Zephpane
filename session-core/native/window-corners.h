#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace zeph {
// Video codecs do not carry the alpha plane. Keep only the lengths of runs
// of fully transparent pixels at the four corners of a captured window.
// Never infer a radius from RGB, the OS version, or an app/window name.
class WindowCorners {
  static constexpr unsigned limit = 32;
  static constexpr std::string_view digits =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVW";
  std::array<std::array<uint8_t, 4>, limit> runs{};
  unsigned rows{};
  static unsigned extent(int w, int h) {
    return unsigned(std::clamp(std::min(w, h) / 4, 0, int(limit)));
  }

public:
  static std::string measure(const uint8_t *bgra, int w, int h, int stride) {
    unsigned size = extent(w, h);
    if (!bgra || !size || stride < int64_t(w) * 4 || int64_t(w) * h > 16777216)
      return {};
    WindowCorners result;
    for (int c = 0; c < 4; ++c) {
      auto alpha = [&](unsigned x, unsigned y) {
        auto row = (c & 2) ? unsigned(h) - 1 - y : y;
        auto col = (c & 1) ? unsigned(w) - 1 - x : x;
        return bgra[size_t(row) * stride + size_t(col) * 4 + 3];
      };
      // A fully unused alpha plane or a straight transparent edge is not
      // evidence of a rounded corner.
      if (alpha(0, 0) || !alpha(0, size))
        continue;
      unsigned previous = size, y = 0;
      for (; y < size; ++y) {
        unsigned n = 0;
        while (n <= previous && !alpha(n, y))
          ++n;
        if (n > previous) {
          while (y)
            result.runs[--y][c] = 0;
          break;
        }
        if (!n)
          break;
        result.runs[y][c] = uint8_t(n);
        previous = n;
      }
      result.rows = std::max(result.rows, y);
    }
    // Each row is top-left, top-right, bottom-left, bottom-right.
    std::string out;
    out.reserve(4 * result.rows);
    for (unsigned y = 0; y < result.rows; ++y)
      for (auto n : result.runs[y])
        out.push_back(digits[n]);
    return out;
  }

  static WindowCorners decode(std::string_view data, int w, int h) {
    WindowCorners result;
    auto size = extent(w, h);
    if (data.size() % 4 || data.size() > 4 * size)
      return {};
    result.rows = unsigned(data.size() / 4);
    for (unsigned y = 0; y < result.rows; ++y)
      for (unsigned c = 0; c < 4; ++c) {
        auto n = digits.find(data[y * 4 + c]);
        if (n > (y ? result.runs[y - 1][c] : size))
          return {};
        result.runs[y][c] = uint8_t(n);
      }
    return result;
  }
  bool empty() const { return !rows; }
  // Coordinates in source pixels, from upper left. No rendering API in
  // the session protocol. Rectangles never cross or overlap.
  template <class Remove> void visit(int w, int h, Remove remove) const {
    for (unsigned y = 0; y < rows; ++y)
      for (unsigned c = 0; c < 4; ++c)
        if (int n = runs[y][c])
          remove((c & 1) ? w - n : 0, (c & 2) ? h - 1 - int(y) : int(y), n);
  }
};
} // namespace zeph
