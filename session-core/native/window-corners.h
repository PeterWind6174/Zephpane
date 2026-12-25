#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace zeph {
// Video codecs discard alpha. A rectangular shadow, followed by four
// independent corner runs, describes a window without sending a bitmap.
// Never infer a radius from RGB, the OS version, or an app/window name.
class WindowCorners {
  static constexpr unsigned limit = 32;
  static constexpr int maxInset = 240;
  static constexpr int solid = 128;
  static constexpr std::string_view digits =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVW";
  std::array<std::array<uint8_t, 4>, limit> runs{};
  unsigned rows{};
  std::array<int, 4> trim{}; // left, top, right, bottom in capture pixels
  static int maxTrim(int dimension) {
    // The lower shadow of a one-row address suggestion or the hidden command
    // bar of a Win11 blank-space Explorer context menu can extend well beyond
    // 64 px into the capture texture. Short flyouts have asymmetric insets.
    return std::min(int(int64_t(dimension) * 2 / 5), maxInset);
  }
  static unsigned extent(int w, int h) {
    return unsigned(std::clamp(std::min(w, h) / 4, 0, int(limit)));
  }

  // A flyout's shadow includes faint, non-zero opacity. Require a consistent
  // boundary across the middle of each side. An unused alpha plane, a hole
  // or an ambiguous edge must never produce a crop.
  static std::array<int, 4> shadow(const uint8_t *bgra, int w, int h,
                                   int stride, bool menu) {
    auto opaque = [&](int x, int y) {
      return bgra[size_t(y) * stride + size_t(x) * 4 + 3] >= solid;
    };
    if (menu) {
      // Win11 XAML menus (Notepad File menu, Explorer context menu) and small
      // floating popups (e.g. Copy Ctrl+C) can carry heavy soft drop-shadow
      // margins, reserved empty command-bar bands, and semi-transparent Acrylic
      // backdrops. Scan at alpha >= 96 first so soft drop shadows (alpha 48..95)
      // are trimmed cleanly, falling back to alpha >= 64 for lighter Acrylic.
      auto scan = [&](uint8_t threshold) -> std::array<int, 4> {
        auto visible = [&](int x, int y) {
          return bgra[size_t(y) * stride + size_t(x) * 4 + 3] >= threshold;
        };
        int minX = w, minY = h, maxX = -1, maxY = -1;
        int bodyRows = 0, broadRows = 0;
        for (int y = 0; y < h; ++y) {
          const auto *row = bgra + size_t(y) * stride;
          int rowFirst = -1, rowLast = -1, coverage = 0;
          bool hasInk = false;
          for (int x = 0; x < w; ++x) {
            const auto alpha = row[size_t(x) * 4 + 3];
            if (alpha >= threshold) {
              ++coverage;
              hasInk |= alpha >= solid;
              if (rowFirst < 0)
                rowFirst = x;
              rowLast = x;
            }
          }
          // Narrow text and icons below the last full-width row still belong
          // to the menu. They can extend a known body but cannot define one.
          if (rowFirst >= 0) {
            if (coverage >= w / 2)
              ++broadRows;
            if (coverage >= std::min(16, w / 4))
              ++bodyRows;
            else if (!hasInk)
              continue;
            minX = std::min(minX, rowFirst);
            maxX = std::max(maxX, rowLast);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
          }
        }
        if (bodyRows >= 2 && minX <= maxX && minY <= maxY) {
          std::array<int, 4> edges{minX, minY, w - 1 - maxX, h - 1 - maxY};
          const int innerW = w - edges[0] - edges[2];
          const int innerH = h - edges[1] - edges[3];
          if (innerW >= 24 && innerH >= 24 &&
              edges[0] <= maxTrim(w) && edges[2] <= maxTrim(w) &&
              edges[1] <= maxTrim(h) && edges[3] <= maxTrim(h) &&
              edges[0] + edges[2] <= w * 3 / 5 &&
              edges[1] + edges[3] <= h * 3 / 5) {
            int hits = 0;
            for (int sy = 0; sy < 3; ++sy)
              for (int sx = 0; sx < 3; ++sx)
                if (visible(edges[0] + innerW * (sx + 1) / 4,
                            edges[1] + innerH * (sy + 1) / 4))
                  ++hits;
            // Explorer sometimes only paints the top strip plus sparse
            // glyphs. Its backdrop can be empty at every centre sample.
            if (hits > 0 || broadRows >= 4)
              return edges;
          }
        }
        return {};
      };
      if (auto tight = scan(96); tight != std::array<int, 4>{})
        return tight;
      if (auto soft = scan(64); soft != std::array<int, 4>{})
        return soft;
    }
    std::array<int, 4> edges{};
    for (int side = 0; side < 4; ++side) {
      int depth = (side & 1) ? h : w, along = (side & 1) ? w : h;
      int bound = maxTrim(depth);
      for (int sample = 0; sample < 5; ++sample) {
        const int offset = (along - 1) * (sample + 10) / 24;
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
    if (edges[0] + edges[2] > w / 2 || edges[1] + edges[3] > h / 2)
      return {};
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
  // Detect completely transparent popup surfaces (e.g. Win11 Explorer's empty
  // Command Bar Xaml_WindowedPopupClass when right-clicking blank space) so
  // they are not encoded and displayed as opaque black rectangles.
  static bool isBlankPopup(const uint8_t *bgra, int w, int h, int stride) {
    if (!bgra || w < 4 || h < 4 || stride < int64_t(w) * 4 ||
        int64_t(w) * h > 16777216)
      return false;
    const int minSpan = std::max(4, std::min(12, w / 4));
    int ink = 0;
    for (int y = 0; y < h; ++y) {
      const auto *row = bgra + size_t(y) * stride;
      int run = 0;
      for (int x = 0; x < w; ++x) {
        const auto alpha = row[size_t(x) * 4 + 3];
        // Acrylic can leave only thin, disconnected glyphs. Count their
        // coverage independently of the longest horizontal run.
        if (alpha >= solid && ++ink >= 6)
          return false;
        if (alpha >= 64) {
          if (++run >= minSpan)
            return false;
        } else {
          run = 0;
        }
      }
    }
    return true;
  }
  static std::string measure(const uint8_t *bgra, int w, int h, int stride,
                             bool menu = false) {
    unsigned size = extent(w, h);
    if (!bgra || !size || stride < int64_t(w) * 4 || int64_t(w) * h > 16777216)
      return {};
    WindowCorners result;
    result.trim = shadow(bgra, w, h, stride, menu);
    const auto [left, top, right, bottom] = result.trim;
    const bool shadowed = left || top || right || bottom;
    bgra += size_t(top) * stride + size_t(left) * 4;
    w -= left + right;
    h -= top + bottom;
    size = extent(w, h);
    const uint8_t cornerThreshold = menu && shadowed ? 64 : solid;
    for (int c = 0; c < 4; ++c) {
      auto alpha = [&](unsigned x, unsigned y) {
        auto row = (c & 2) ? unsigned(h) - 1 - y : y;
        auto col = (c & 1) ? unsigned(w) - 1 - x : x;
        const auto a = bgra[size_t(row) * stride + size_t(col) * 4 + 3];
        return shadowed ? a >= cornerThreshold : a != 0;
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
      if (result.trim[0] + result.trim[2] > w * 3 / 5 ||
          result.trim[1] + result.trim[3] > h * 3 / 5 ||
          w - result.trim[0] - result.trim[2] < 24 ||
          h - result.trim[1] - result.trim[3] < 24)
        return {};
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
  // Win11 XAML Acrylic context menus captured standalone via WGC have no
  // behind-window desktop backdrop, leaving semi-transparent or zero-alpha
  // interior regions that turn solid black after opaque video encoding.
  // The original alpha was already measured for the remote layer mask. Keep
  // edge RGB neutral too: opaque video can arrive earlier than its mask, and
  // chroma subsampling shares pixels on both sides of the visible boundary.
  static const uint8_t *compositeMenuBackdrop(const uint8_t *bgra, int w, int h,
                                              int stride,
                                              std::string_view encoded,
                                              bool lightTheme,
                                              std::vector<uint8_t> &scratch,
                                              int &outStride) {
    outStride = stride;
    if (!bgra || w < 16 || h < 16 || stride < int64_t(w) * 4 ||
        int64_t(w) * h > 16777216)
      return bgra;
    const auto corners = decode(encoded, w, h);
    const auto [left, top, right, bottom] = corners.insets();
    const int x0 = left, y0 = top, x1 = w - right, y1 = h - bottom;
    if (x1 - x0 < 16 || y1 - y0 < 16)
      return bgra;
    // Only broad, flat, opaque patches are evidence about the backdrop.
    // Otherwise a handful of black letters on clear Acrylic looks like a
    // dark theme (and white lettering looks like a light theme).
    int total = 0, brightOpaque = 0, darkOpaque = 0;
    bool translucent = left || top || right || bottom;
    const int stepX = std::max(1, (x1 - x0) / 16);
    const int stepY = std::max(1, (y1 - y0) / 16);
    for (int y = y0 + 8; y < y1 - 8; y += stepY) {
      const auto *row = bgra + size_t(y) * stride;
      for (int x = x0 + 8; x < x1 - 8; x += stepX) {
        const auto *px = row + size_t(x) * 4;
        ++total;
        if (px[3] < 250) {
          translucent = true;
          continue;
        }
        const auto tone = [](const uint8_t *p) {
          if (p[3] < 250)
            return 0;
          const int luma = (int(p[2]) * 77 + int(p[1]) * 150 + int(p[0]) * 29) >> 8;
          return luma >= 180 ? 1 : luma <= 75 ? -1 : 0;
        };
        const int t = tone(px);
        if (t && tone(px - 16) == t && tone(px + 16) == t &&
            tone(px - size_t(stride) * 4) == t && tone(px + size_t(stride) * 4) == t)
          (t > 0 ? brightOpaque : darkOpaque)++;
      }
    }
    // A thin unpainted stripe between two menu sections can miss every
    // probe. Keep the zero-copy path for fully opaque interiors only.
    for (int y = y0; !translucent && y < y1; ++y) {
      const auto *row = bgra + size_t(y) * stride;
      for (int x = x0; x < x1; ++x)
        if (row[size_t(x) * 4 + 3] < 250) {
          translucent = true;
          break;
        }
    }
    if (!translucent)
      return bgra;
    // Infer light vs dark surface from opaque menu pixels when unambiguous,
    // otherwise fall back to the OS AppsUseLightTheme preference.
    const int minimumArea = std::max(4, total / 5);
    const bool light = (brightOpaque > darkOpaque * 2 && brightOpaque >= minimumArea)
                           ? true
                       : (darkOpaque > brightOpaque * 2 && darkOpaque >= minimumArea)
                           ? false
                           : lightTheme;
    const uint32_t bg = light ? 249u : 44u;
    outStride = w * 4;
    scratch.resize(size_t(outStride) * size_t(h));
    for (int y = 0; y < h; ++y) {
      const auto *srcRow = bgra + size_t(y) * stride;
      auto *dstRow = scratch.data() + size_t(y) * outStride;
      std::copy(srcRow, srcRow + size_t(w) * 4, dstRow);
      for (int x = 0; x < w; ++x) {
        auto *px = dstRow + size_t(x) * 4;
        const uint8_t a = px[3];
        if (!a || x < x0 || x >= x1 || y < y0 || y >= y1) {
          px[0] = px[1] = px[2] = uint8_t(bg);
          // Retain source alpha outside the visible menu.
          if (x >= x0 && x < x1 && y >= y0 && y < y1)
            px[3] = 255;
        } else if (a < 255) {
          const uint32_t inv = 255u - a;
          px[0] = uint8_t(std::min<uint32_t>(255u, px[0] + (bg * inv + 127u) / 255u));
          px[1] = uint8_t(std::min<uint32_t>(255u, px[1] + (bg * inv + 127u) / 255u));
          px[2] = uint8_t(std::min<uint32_t>(255u, px[2] + (bg * inv + 127u) / 255u));
          px[3] = 255;
        }
      }
    }
    return scratch.data();
  }
};
} // namespace zeph
