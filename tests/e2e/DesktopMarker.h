#pragma once
#include <cstdint>

// Only used by the two opt-in test binaries. Draw the sample number around
// the intended click and toggle the center square on a real button release
// or test keystroke. A desktop-sized green rectangle alone is not a target.
namespace deskMarker {
constexpr int center = 12;
constexpr double x = 13. / 16, y = 11. / 16;
constexpr bool usable(unsigned id) {
  // Reject flat, near-flat or unrepresentable test patterns up front.
  if (id > 0xffffff)
    return false;
  int whites = 0;
  for (; id; id >>= 1)
    whites += id & 1;
  return whites >= 6 && whites <= 18;
}
constexpr int column(int width, int i) {
  return (104 + (i % 5 - 2) * 2) * width / 128;
}
constexpr int row(int height, int i) {
  return (88 + (i / 5 - 2) * 3) * height / 128;
}
constexpr bool light(unsigned id, int i, bool on) {
  return i == center ? on : (id >> (i < center ? i : i - 1)) & 1;
}
template <typename Frame> int read(const Frame &f, unsigned id) {
  if (!usable(id) || f.width < 960 || f.height < 540 ||
      f.width > 16384 || f.height > 16384 ||
      f.bgra.size() != uint64_t(f.width) * f.height * 4)
    return -1;
  int result = -1;
  for (int i = 0; i < 25; ++i) {
    auto p = f.bgra.data() + 4 * (uint64_t(row(f.height, i)) * f.width +
                                   column(f.width, i));
    const bool white = p[0] >= 190 && p[1] >= 190 && p[2] >= 190;
    const bool black = p[0] <= 60 && p[1] <= 60 && p[2] <= 60;
    if (!white && !black)
      return -1;
    if (i == center)
      result = white;
    else if (white != light(id, i, false))
      return -1;
  }
  return result;
}
} // namespace deskMarker
