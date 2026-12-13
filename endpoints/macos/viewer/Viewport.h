#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace zeph {
// A mapping revision invalidates input even if the frame is reusable.
// A visual hold while waiting for the resized frame never enables input.
struct SurfaceVersion {
  int64_t id, epoch, track, geometry, width, height, dpi;
};
enum class ResizePreview { None, Requested, Holding };
enum class FrameChange { Clear, Reposition, AwaitResize, ContinueResize };
// Only the first acknowledged size starts a visual hold. Activating a new
// hardware encoder can take longer than receiving a software track.
inline unsigned resizeHoldMs(FrameChange change, bool nextAvc) {
  return change == FrameChange::AwaitResize ? (nextAvc ? 850u : 450u) : 0u;
}
inline ResizePreview resizePreview(bool allowed, bool ready, bool issued,
                                   bool pixels) {
  if (!allowed || !pixels)
    return ResizePreview::None;
  if (!ready)
    return ResizePreview::Holding;
  return issued ? ResizePreview::Requested : ResizePreview::None;
}
enum class ResizeEnd { Ignore, Dragging, NextSize, Restore };
// A refusal and a local timeout end the same request. The edge can
// already be moving again, or the user may have released it at a new size.
inline ResizeEnd resizeEnd(uint64_t active, uint64_t reply, bool dragging,
                           bool newerSize) {
  if (!active || active != reply)
    return ResizeEnd::Ignore;
  if (dragging)
    return ResizeEnd::Dragging;
  return newerSize ? ResizeEnd::NextSize : ResizeEnd::Restore;
}
inline FrameChange surfaceChange(SurfaceVersion a, SurfaceVersion b,
                                 ResizePreview preview = ResizePreview::None) {
  if (a.id <= 0 || a.id != b.id || a.epoch <= 0 || a.epoch != b.epoch ||
      a.track <= 0 || b.track <= 0 || a.geometry <= 0 ||
      b.geometry <= a.geometry || a.dpi <= 0 || a.dpi != b.dpi ||
      a.width <= 0 || a.height <= 0 || b.width <= 0 || b.height <= 0)
    return FrameChange::Clear;
  if (a.width == b.width && a.height == b.height)
    return a.track == b.track ? FrameChange::Reposition : FrameChange::Clear;
  if (b.track <= a.track || preview == ResizePreview::None)
    return FrameChange::Clear;
  // Several rectangles can arrive before even one frame. Later ones
  // keep the original deadline and never make the old pixels interactive.
  return preview == ResizePreview::Holding ? FrameChange::ContinueResize
                                           : FrameChange::AwaitResize;
}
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
  std::pair<double, double> input(double px, double py, double w,
                                  double h) const {
    if (!(width > 0 && height > 0 && w >= 1 && h >= 1))
      return {-1., -1.};
    if (!inside(px, py))
      return {(px - x) / width, 1. - (py - y) / height};
    // Match the host's truncation to a physical pixel. Sending an exact
    // boundary can drift one pixel on the Y flip or JSON round trip. The
    // bottom AppKit edge is inside and belongs to the last Windows row.
    auto center = [](double offset, double span, double pixels) {
      const double pixel = std::floor((offset * pixels) / span + 1e-8);
      return (std::clamp(pixel, 0., pixels - 1.) + .5) / pixels;
    };
    return {center(px - x, width, w), center(height - (py - y), height, h)};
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
