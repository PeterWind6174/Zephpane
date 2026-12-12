#pragma once
#include <algorithm>
#include <cmath>

namespace zeph {
inline bool sameAspect(double w, double h, double encodedW, double encodedH) {
  if (!(w > 0 && h > 0 && encodedW > 0 && encodedH > 0))
    return false;
  // Allow codec alignment at the encoded size, including downscaled frames.
  return std::abs(w * encodedH - h * encodedW) <= 2. * (w + h);
}
struct Viewport {
  double x{}, y{}, width{}, height{};
  bool inside(double px, double py) const {
    return width > 0 && height > 0 && x <= px && px < x + width && y <= py &&
           py < y + height;
  }
};
// Coordinates here are local points. Pixel buffers are always preserved at
// their negotiated resolution and every mapping uses the same aspect ratio.
inline Viewport contain(double w, double h, double boxW, double boxH,
                        double zoom = 1., double panX = 0., double panY = 0.) {
  if (!(w > 0 && h > 0 && boxW > 0 && boxH > 0 && zoom > 0))
    return {};
  auto k = std::min(boxW / w, boxH / h) * zoom;
  double width = w * k, height = h * k;
  double dx = (boxW - width) * .5, dy = (boxH - height) * .5;
  return {dx + std::clamp(panX, std::min(0., dx), std::max(0., -dx)),
          dy + std::clamp(panY, std::min(0., dy), std::max(0., -dy)), width,
          height};
}
inline double viewScale(double w, double h, double dpi, double backing,
                        double availableW, double availableH, bool original,
                        double preferred) {
  if (w <= 0 || h <= 0 || availableW <= 0 || availableH <= 0)
    return 1.;
  double units =
      original ? 1. / std::max(1., backing) : 96. / std::max(48., dpi);
  return std::min(
      {units * std::clamp(preferred, .25, 4.), availableW / w, availableH / h});
}
} // namespace zeph
