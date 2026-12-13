#pragma once
#include <cstdint>
#include <windows.h>

namespace zeph {
// These modifiers belong only to the left press. Do not release a modifier
// owned by the keyboard (e.g. Ctrl+click following Ctrl+A).
struct ClickModifiers {
  bool shift{}, ctrl{};
  bool any() const { return shift || ctrl; }
};
inline ClickModifiers clickModifiers(unsigned button, bool shift, bool ctrl,
                                     bool heldShift, bool heldCtrl) {
  return {!button && shift && !heldShift, !button && ctrl && !heldCtrl};
}
// Use the centre of the pixel in the virtual desktop's [0,65536) grid.
// Coordinates can be negative on secondary displays. A larger desktop is
// not addressable exactly. Never wrap an out-of-range drag to another screen.
inline bool dragMove(POINT p, RECT desktop, INPUT &input) {
  const auto width = int64_t(desktop.right) - desktop.left;
  const auto height = int64_t(desktop.bottom) - desktop.top;
  if (width <= 0 || height <= 0 || width > 65536 || height > 65536 ||
      p.x < desktop.left || p.x >= desktop.right || p.y < desktop.top ||
      p.y >= desktop.bottom)
    return false;
  auto absolute = [](int64_t delta, int64_t span) {
    // Round up the lower edge for a span > 32768 where the midpoint
    // rounded down could otherwise land on the preceding pixel.
    return LONG(span <= 32768 ? (2 * delta + 1) * 32768 / span
                              : (delta * 65536 + span - 1) / span);
  };
  input = {};
  input.type = INPUT_MOUSE;
  input.mi.dx = absolute(int64_t(p.x) - desktop.left, width);
  input.mi.dy = absolute(int64_t(p.y) - desktop.top, height);
  input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_MOVE_NOCOALESCE |
                     MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
  return true;
}
} // namespace zeph
