#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace zeph {
// Video codecs discard alpha. A rectangular shadow, followed by four
// independent corner runs, describes a window without sending a bitmap.
// Never infer a radius from RGB, the OS version, or an app/window name.
class WindowCorners {
  static constexpr unsigned limit = 32;
  static constexpr int maxInset = 64;
  static constexpr int solid = 128;
  static constexpr std::string_view digits =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVW";
  std::array<std::array<uint8_t, 4>, limit> runs{};
  unsigned rows{};
  std::array<int, 4> trim{}; // left, top, right, bottom in capture pixels
  static int maxTrim(int dimension) {
    return std::min(dimension / 4, maxInset);
  }
  static unsigned extent(int w, int h) {
    return unsigned(std::clamp(std::min(w, h) / 4, 0, int(limit)));
  }

  // A flyout's shadow includes faint, non-zero opacity. Require a consistent
  // boundary across the middle of each side. An unused alpha plane, a hole
  // or an ambiguous edge must never produce a crop.
  static std::array<int, 4> shadow(const uint8_t *bgra, int w, int h, int stride) {
    auto opaque = [&](int x, int y) {
      return bgra[size_t(y) * stride + size_t(x) * 4 + 3] >= solid;
    };
    std::array<int, 4> edges{};
    for (int side = 0; side < 4; ++side) {
      int depth = (side & 1) ? h : w, along = (side & 1) ? w : h;
      int bound = maxTrim(depth);
      for (int sample = 0; sample < 5; ++sample) {
        const int offset = (along - 1) * (sample + 4) / 12;
        auto inside = [&](int d) {
          int pos = side < 2 ? d : depth - 1 - d;
          return (side & 1) ? opaque(offset, pos) : opaque(pos, offset);
        };
        int d = 0;
        while (d <= bound && !inside(d))
          ++d;
        if (d > bound || !inside(d + 1) || (sample && d != edges[side]))
          return {};
        edges[side] = d;
      }
    }
    // Do not remove opaque pixels away from the samples, for example a
    // small pointer projecting from an otherwise rectangular callout.
    if (edges != std::array<int, 4>{}) {
      for (int y = 0; y < h; ++y) {
        const bool outside = y < edges[1] || y >= h - edges[3];
        for (int x = 0; x < (outside ? w : edges[0]); ++x)
          if (opaque(x, y))
            return {};
        if (!outside)
          for (int x = w - edges[2]; x < w; ++x)
            if (opaque(x, y))
              return {};
      }
    }
    return edges;
  }

public:
  const auto &insets() const { return trim; }
  static constexpr size_t maxLength = 9 + 4 * limit;
  static std::string measure(const uint8_t *bgra, int w, int h, int stride) {
    unsigned size = extent(w, h);
    if (!bgra || !size || stride < int64_t(w) * 4 || int64_t(w) * h > 16777216)
      return {};
    WindowCorners result;
    result.trim = shadow(bgra, w, h, stride);
    const auto [left, top, right, bottom] = result.trim;
    const bool shadowed = left || top || right || bottom;
    bgra += size_t(top) * stride + size_t(left) * 4;
    w -= left + right;
    h -= top + bottom;
    size = extent(w, h);
    for (int c = 0; c < 4; ++c) {
      auto alpha = [&](unsigned x, unsigned y) {
        auto row = (c & 2) ? unsigned(h) - 1 - y : y;
        auto col = (c & 1) ? unsigned(w) - 1 - x : x;
        const auto a = bgra[size_t(row) * stride + size_t(col) * 4 + 3];
        return shadowed ? a >= solid : a != 0;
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
    out.reserve((shadowed ? 9 : 0) + 4 * result.rows);
    if (shadowed) {
      out.push_back('!');
      for (auto edge : result.trim) {
        out.push_back(digits[edge / 16]);
        out.push_back(digits[edge % 16]);
      }
    }
    for (unsigned y = 0; y < result.rows; ++y)
      for (auto n : result.runs[y])
        out.push_back(digits[n]);
    return out;
  }

  static WindowCorners decode(std::string_view data, int w, int h) {
    WindowCorners result;
    if (w < 4 || h < 4 || int64_t(w) * h > 16777216 || data.size() > maxLength)
      return {};
    if (!data.empty() && data.front() == '!') {
      if (data.size() < 9)
        return {};
      data.remove_prefix(1);
      for (int i = 0; i < 4; ++i) {
        auto upper = digits.find(data[0]), lower = digits.find(data[1]);
        if (upper >= 16 || lower >= 16)
          return {};
        result.trim[i] = int(upper * 16 + lower);
        if (result.trim[i] > maxTrim((i & 1) ? h : w))
          return {};
        data.remove_prefix(2);
      }
      w -= result.trim[0] + result.trim[2];
      h -= result.trim[1] + result.trim[3];
    }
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
  bool empty() const { return !rows && trim == std::array<int, 4>{}; }
  // Coordinates in source pixels, from upper left. No rendering API in
  // the session protocol. Rectangles never cross or overlap.
  template <class Remove> void visit(int w, int h, Remove remove) const {
    for (unsigned y = 0; y < rows; ++y)
      for (unsigned c = 0; c < 4; ++c)
        if (int n = runs[y][c])
          remove((c & 1) ? w - trim[2] - n : trim[0],
                 (c & 2) ? h - trim[3] - 1 - int(y) : trim[1] + int(y), n);
  }
};
} // namespace zeph
