#pragma once
#include <cmath>
#include <cstdint>

namespace zeph {
// These values describe system cursor roles, never native handles or pixels.
enum class PointerShape : unsigned {
  Arrow,
  Text,
  Link,
  Cross,
  Move,
  Horizontal,
  Vertical,
  NorthWest,
  NorthEast,
  Forbidden,
  Busy,
  Count
};
inline bool validPointerShape(int value) {
  return value >= 0 && value < int(PointerShape::Count);
}
struct PointerState {
  uint64_t id{}, track{}, geometry{};
  uint32_t inputVersion{};
  PointerShape shape{};
  bool observing{};
  double x{}, y{};
  bool operator==(const PointerState &) const = default;
};
inline bool validPointerPosition(double x, double y) {
  return std::isfinite(x) && std::isfinite(y) && x >= 0 && x < 1 && y >= 0 &&
         y < 1;
}
// Only observers get a remote position. During normal control a change of
// shape or target is sufficient. Mouse movement does not drive video frames.
inline PointerState pointerState(uint64_t id, uint64_t track, uint64_t geometry,
                                 uint32_t version, PointerShape shape,
                                 bool observing, double x, double y) {
  if (!id || !track || !geometry || !version ||
      !validPointerShape(int(shape)) || !validPointerPosition(x, y))
    return {};
  return {id,    track,     geometry,           version,
          shape, observing, observing ? x : 0., observing ? y : 0.};
}
} // namespace zeph
