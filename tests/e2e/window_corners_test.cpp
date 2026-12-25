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
  // XAML flyouts have a faint shadow and may sit flush with their top
  // edge. Deliberately make both the menu and the outside pixels black.
  for (int top : {0, 3}) {
    constexpr int left = 12, right = 10, bottom = 16;
    for (int a : {0, 39}) {
      std::fill(bgra.begin(), bgra.end(), 0);
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          int dx = std::min(x - left, w - right - 1 - x);
          int dy = std::min(y - top, h - bottom - 1 - y);
          bgra[y * pitch + x * 4 + 3] =
              dx >= 0 && dy >= 0 && dx + dy >= 6 ? 255 : uint8_t(a);
        }
      auto encoded = measure();
      auto frame = WindowCorners::decode(encoded, w, h);
      if (frame.empty() || frame.insets() != std::array{left, top, right, bottom})
        return 7;
      int count = 0;
      bool inside = true;
      frame.visit(w, h, [&](int x, int y, int n) {
        inside &= x >= left && x + n <= w - right && y >= top && y < h - bottom;
        if (inside)
          for (int i = x; i < x + n; ++i)
            inside &= bgra[y * pitch + i * 4 + 3] == a;
        count += n;
      });
      if (!inside || count != 4 * 21)
        return 8;
      bgra[10 * pitch + 5 * 4 + 3] = 255;
      if (!WindowCorners::decode(measure(), w, h).empty())
        return 9;
    }
  }
  // One-line Explorer address suggestions have a very deep bottom
  // shadow. Preserve all opaque pixels, even when the text itself is black.
  for (int scale : {1, 2}) {
    const int sw = 600 * scale, sh = 66 * scale;
    std::vector<uint8_t> row(sw * sh * 4, 0);
    for (int y = 3 * scale; y < sh - 19 * scale; ++y)
      for (int x = 11 * scale; x < sw - 11 * scale; ++x)
        row[(y * sw + x) * 4 + 3] = 255;
    auto shape = WindowCorners::measure(row.data(), sw, sh, 4 * sw);
    if (WindowCorners::decode(shape, sw, sh).insets() !=
        std::array{11 * scale, 3 * scale, 11 * scale, 19 * scale})
      return 11;
    if (!WindowCorners::decode("!00190019", 600, 66).empty())
      return 12;
  }
  for (auto bad : {"!0C0", "!0G000000", "!FF000000", "!0C000A10W000",
                   "!0C000A1010002000", "!00000000?"})
    if (!WindowCorners::decode(bad, w, h).empty())
      return 10;
  // Menu blank-space transparent bands (>64px) and Win11 Acrylic half-black
  // semi-transparent interiors must trim cleanly and composite onto solid
  // light/dark surfaces without black holes.
  {
    constexpr int mw = 360, mh = 420;
    std::vector<uint8_t> menu(mw * mh * 4, 0);
    // Visible menu starts at top=96 (empty command-bar band > 64px),
    // bottom=18, left=14, right=14.
    for (int y = 96; y < mh - 18; ++y) {
      for (int x = 14; x < mw - 14; ++x) {
        uint8_t *px = &menu[(y * mw + x) * 4];
        if (y < 240) {
          // Opaque light menu header
          px[0] = 248; px[1] = 248; px[2] = 248; px[3] = 255;
        } else {
          // Semi-transparent Acrylic lower half (premultiplied dark text over transparent)
          px[0] = 20; px[1] = 20; px[2] = 20; px[3] = 180;
        }
      }
    }
    auto encoded = WindowCorners::measure(menu.data(), mw, mh, mw * 4, true);
    auto shape = WindowCorners::decode(encoded, mw, mh);
    if (shape.empty() || shape.insets() != std::array{14, 96, 14, 18})
      return 13;
    std::vector<uint8_t> scratch;
    int outStride = 0;
    const uint8_t *composited = WindowCorners::compositeMenuBackdrop(
        menu.data(), mw, mh, mw * 4, encoded, true, scratch, outStride);
    const uint8_t *lower = composited + size_t(300) * outStride + 100 * 4;
    if (!composited || lower[3] != 255 || lower[0] < 80 || lower[1] < 80 || lower[2] < 80)
      return 14;
    if (WindowCorners::isBlankPopup(menu.data(), mw, mh, mw * 4))
      return 15;
  }
  // Completely transparent popup (e.g. Win11 empty Explorer command bar) must
  // be detected as blank, and a small floating pill (e.g. Copy Ctrl+C) with
  // heavy soft drop shadow (alpha ~75, combined trim > 50%) must trim cleanly.
  {
    std::vector<uint8_t> emptyBar(320 * 56 * 4, 0);
    for (int y = 0; y < 56; ++y)
      for (int x = 0; x < 320; ++x)
        emptyBar[(y * 320 + x) * 4 + 3] = 24; // faint shadow only
    if (!WindowCorners::isBlankPopup(emptyBar.data(), 320, 56, 320 * 4))
      return 16;

    constexpr int pw = 180, ph = 104;
    std::vector<uint8_t> pill(pw * ph * 4, 0);
    // Soft shadow (alpha 72) in a halo around the pill
    for (int y = 10; y < ph - 10; ++y)
      for (int x = 10; x < pw - 10; ++x)
        pill[(y * pw + x) * 4 + 3] = 72;
    // Actual white pill: left=24, right=24, top=20, bottom=36 (56/104 = 53.8%)
    for (int y = 20; y < ph - 36; ++y)
      for (int x = 24; x < pw - 24; ++x) {
        uint8_t *px = &pill[(y * pw + x) * 4];
        px[0] = 255; px[1] = 255; px[2] = 255; px[3] = 255;
      }
    auto encoded = WindowCorners::measure(pill.data(), pw, ph, pw * 4, true);
    auto shape = WindowCorners::decode(encoded, pw, ph);
    if (shape.empty() || shape.insets() != std::array{24, 20, 24, 36})
      return 17;
  }
  // A full command bar, then isolated icons on a transparent acrylic body.
  // The edge RGB sent to the codec must not introduce a black border.
  {
    constexpr int w = 400, h = 520, stride = 4 * w;
    std::vector<uint8_t> src(stride * h), scratch;
    for (int y = 12; y < 68; ++y)
      for (int x = 14; x < w - 14; ++x)
        std::fill_n(src.data() + y * stride + x * 4, 4, 255);
    for (int y = 110; y < 490; ++y) {
      src[y * stride + 41 * 4 + 3] = 99;
      src[y * stride + 45 * 4 + 3] = 255;
    }
    auto shape = WindowCorners::measure(src.data(), w, h, stride, true);
    if (WindowCorners::decode(shape, w, h).insets() != std::array{14, 12, 14, 30})
      return 21;
    int pitch = 0;
    auto rgb = WindowCorners::compositeMenuBackdrop(
        src.data(), w, h, stride, shape, true, scratch, pitch);
    if (!rgb || rgb[0] != 249 || rgb[3] || rgb[pitch * 130 + 45 * 4] ||
        rgb[pitch * 130 + 46 * 4] != 249 || src[0] || src[pitch * 130 + 46 * 4 + 3])
      return 22;
  }
  // A standalone transparent flyout may have no opaque background at all.
  // Text must survive blank detection without becoming its own backdrop.
  for (const bool light : {false, true}) {
    constexpr int mw = 320, mh = 240, stride = mw * 4 + 28;
    std::vector<uint8_t> pixels(stride * mh), scratch;
    auto paint = [&](int x, int y, uint8_t color) {
      auto p = pixels.data() + y * stride + x * 4;
      p[0] = p[1] = p[2] = color;
      p[3] = 255;
    };
    for (int y = 44; y < 202; ++y)
      for (int x = 43; x < 54; x += 3)
        paint(x, y, light ? 31 : 235);
    if (WindowCorners::isBlankPopup(pixels.data(), mw, mh, stride))
      return 18;
    for (int y = 8; y < 220; y += 30)
      for (int x = 8; x < 290; x += 40)
        paint(x, y, light ? 31 : 235);
    int pitch = 0;
    auto result = WindowCorners::compositeMenuBackdrop(
        pixels.data(), mw, mh, stride, {}, light, scratch, pitch);
    if (result[0] != (light ? 249 : 44) || result[3] != 255 ||
        result[pitch * 44 + 43 * 4] != (light ? 31 : 235))
      return 19;
    // Even a one-pixel transparent stripe between opaque sections must
    // be painted. The application's own opaque surface wins over OS theme.
    for (int y = 0; y < mh; ++y)
      if (y != 13)
        for (int x = 0; x < mw; ++x)
          paint(x, y, light ? 248 : 40);
    result = WindowCorners::compositeMenuBackdrop(
        pixels.data(), mw, mh, stride, {}, !light, scratch, pitch);
    if (result[pitch * 13] != (light ? 249 : 44) || result[pitch * 13 + 3] != 255)
      return 20;
  }
  std::cout << "Transparent source runs 1..32, asymmetric corners, alpha, "
               "shadow insets, menu backdrop, stride and invalid metadata OK\n";
}
