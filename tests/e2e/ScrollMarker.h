#pragma once
#include <algorithm>
#include <cstdint>

// Opt-in scroll tests only. desktop_probe paints two inverse rows of ten
// black/white squares. Only the original centre sample can mark progress.
namespace scrollMarker {
constexpr int invalid = -1, mixed = -2, mismatch = -3, header = -4;

template <class Frame> int read(const Frame &frame, int dx = 0, int dy = 0) {
  if (frame.width < 640 || frame.height < 360 || frame.width > 16384 ||
      frame.height > 16384 || frame.bgra.size() != uint64_t(frame.width) * frame.height * 4 ||
      dx < -4 || dx > 4 || dy < -4 || dy > 4)
    return invalid;
  auto bit = [&](int n, int band) {
    const int x = frame.width * (16 + n) / 32 + dx;
    const int y = frame.height * band / 8 + dy;
    const auto *p = frame.bgra.data() + 4 * (uint64_t(y) * frame.width + x);
    if (std::max({p[0], p[1], p[2]}) < 72)
      return 1;
    if (std::min({p[0], p[1], p[2]}) > 180)
      return 0;
    return -1;
  };
  int code = 0;
  for (int n = 0; n < 10; ++n) {
    const int upper = bit(n, 3), lower = bit(n, 5);
    if (upper < 0 || lower < 0)
      return mixed;
    if (lower != 1 - upper)
      return mismatch;
    code |= upper << n;
  }
  return (code >> 8) == 1 ? code : header;
}

// Diagnostic only. Inspect a few pixels inside the same marks without
// keeping pixel values, the alternative sequence number or the image.
template <class Frame> bool nearbyAgrees(const Frame &frame) {
  const int code = read(frame, -2, -2);
  return code >= 0 && code == read(frame, -2, 2) && code == read(frame, 2, -2) &&
         code == read(frame, 2, 2);
}

struct Counts {
  int invalidSize{}, intermediate{}, inverse{}, prefix{}, other{};
  int nearby{}, consecutive{}, longest{};
  void observe(int code, bool adjacent) {
    if (code >= 256) {
      consecutive = 0;
      return;
    }
    longest = std::max(longest, ++consecutive);
    nearby += int(adjacent);
    switch (code) {
    case invalid: ++invalidSize; break;
    case mixed: ++intermediate; break;
    case mismatch: ++inverse; break;
    case header: ++prefix; break;
    default: ++other; break;
    }
  }
};
} // namespace scrollMarker
