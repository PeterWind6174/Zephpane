#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace zeph {
// Forward the first position immediately and keep one last sample per
// interval. A late callback from an older gesture cannot consume a new one.
struct HoverPacing {
  static constexpr double interval = .016;
  double next{};
  uint64_t ticket{};
  bool pending{};

  void cancel() {
    if (pending)
      ++ticket;
    pending = false;
  }
  // Zero: send now. Positive: schedule once. Negative: replace the sample.
  double offer(double now) {
    if (now >= next) {
      cancel();
      next = now + interval;
      return 0;
    }
    if (pending)
      return -1;
    pending = true;
    ++ticket;
    return next - now;
  }
  bool flush(uint64_t token, double now) {
    if (!pending || token != ticket)
      return false;
    pending = false;
    if (now > next + .05)
      return false;
    next = now + interval;
    return true;
  }
};

// A mapping revision invalidates input even if the frame is reusable.
// A visual hold while waiting for the resized frame never enables input.
struct SurfaceVersion {
  int64_t id, epoch, track, geometry, width, height, dpi;
};
// A rebind may race a position-only move. Keep an identical pixel grid while
// the replacement starts, never an old input map or an older geometry.
constexpr bool canHoldTrack(SurfaceVersion a, SurfaceVersion b) {
  return a.id > 0 && a.id == b.id && a.epoch > 0 && a.epoch == b.epoch &&
         a.track > 0 && b.track > a.track && a.geometry > 0 &&
         b.geometry >= a.geometry && a.dpi > 0 && a.width > 0 && a.height > 0 &&
         a.width == b.width && a.height == b.height && a.dpi == b.dpi;
}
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
// Native dialog titles can move locally before Windows activates them.
// Exclude the system icon, the full min/max/close cluster and the client.
inline bool inDialogTitle(Viewport view, double px, double py, int w, int h,
                          int dpi, int titleHeight) {
  if (dpi < 48 || dpi > 768 || w <= 0 || h <= titleHeight ||
      titleHeight < std::round(14. * dpi / 96.) ||
      titleHeight > std::round(48. * dpi / 96.) || !view.inside(px, py))
    return false;
  const auto [x, y] = view.input(px, py, w, h);
  const double scale = dpi / 96.;
  return x * w >= 36 * scale && x * w < w - 144 * scale &&
         y * h >= 2 * scale && y * h < titleHeight;
}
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
// Relative to "fit", a low-resolution desktop can be smaller than the
// window at 1:1, while an all-displays desktop can be wider than the Mac.
inline double pixelZoom(double w, double h, double boxW, double boxH, double backing) {
  if (w <= 0 || h <= 0 || boxW <= 0 || boxH <= 0 || backing <= 0)
    return 1.;
  return std::max(w / boxW, h / boxH) / backing;
}
inline std::pair<double, double> anchoredPan(Viewport before, Viewport centered,
                                             double x, double y) {
  if (!before.inside(x, y))
    return {};
  // Keep the same document point under the pointer. Stop at the edge of
  // the desktop instead of leaving a blank strip after zooming out.
  auto offset = [](double p, double origin, double length, double edge, double next) {
    const auto room = std::max(0., -edge);
    return std::clamp(p - (p - origin) / length * next - edge, -room, room);
  };
  return {offset(x, before.x, before.width, centered.x, centered.width),
          offset(y, before.y, before.height, centered.y, centered.height)};
}
// Keep one anchor for the entire local pinch. Repeatedly deriving it from
// rounded window frames would walk the document away from the pointer.
struct WindowZoomAnchor {
  double u{-1}, v{-1};
  static WindowZoomAnchor at(Viewport view, double x, double y) {
    if (!view.inside(x, y))
      return {};
    return {(x - view.x) / view.width, (y - view.y) / view.height};
  }
  bool active() const { return u >= 0 && v >= 0; }
  std::pair<double, double> point(Viewport view) const {
    return {view.x + u * view.width, view.y + v * view.height};
  }
};
// Keep the layer edges on backing pixels. Use this same rectangle for
// pointer mapping and accessibility, including odd-sized 1:1 sources.
inline Viewport alignedViewport(Viewport r, double backing, double sourceW,
                                double sourceH) {
  if (backing <= 0 || !r.width || !r.height)
    return r;
  const auto x = std::round(r.x * backing), y = std::round(r.y * backing);
  const auto w = std::round(r.width * backing), h = std::round(r.height * backing);
  if (w <= 0 || h <= 0)
    return r;
  // Rounding an odd-sized native source to whole points can leave one
  // spare backing pixel. Keep a true integer ratio if it fits.
  if (sourceW > 0 && sourceH > 0) {
    const auto k = std::round(w / sourceW);
    const auto dx = w - k * sourceW, dy = h - k * sourceH;
    if (k >= 1 && dx >= 0 && dx <= 1 && dy >= 0 && dy <= 1)
      return {x / backing, y / backing, (w - dx) / backing, (h - dy) / backing};
  }
  return {x / backing, y / backing, w / backing, h / backing};
}
inline bool crispPixels(Viewport r, double backing, int frameW, int frameH) {
  if (frameW <= 0 || frameH <= 0 || backing <= 0)
    return false;
  const auto k = std::round(r.width * backing / frameW);
  return k >= 1 && std::abs(r.width * backing - frameW * k) < .001 &&
         std::abs(r.height * backing - frameH * k) < .001;
}
// AppKit screen coordinates grow upward. Preserve deliberate placements
// spanning two screens if there is still enough of the title to drag.
inline bool reachableCaption(Viewport frame, Viewport screen) {
  const auto width = std::min(frame.x + frame.width, screen.x + screen.width) -
                     std::max(frame.x, screen.x);
  const auto top = frame.y + frame.height;
  return frame.width > 0 && frame.height > 0 &&
         width >= std::min(96., frame.width) &&
         top <= screen.y + screen.height + .5 &&
         top - screen.y >= std::min(28., frame.height);
}
// Store the fraction of free space above and to the left. A disconnected
// display or changed Dock size must not strand a saved window offscreen.
inline double anchor(double offset, double free) {
  return free > 0 ? std::clamp(offset / free, 0., 1.) : .5;
}
inline double restoredScale(double w, double h, double savedW, double savedH,
                            double availableW, double availableH) {
  if (w <= 0 || h <= 0 || savedW < 80 || savedH < 40 ||
      availableW <= 0 || availableH <= 0)
    return 0;
  // Replay the same rounded point size without losing a pixel on every
  // reconnect. For a different aspect ratio, fit instead of stretching.
  const auto s = std::min({std::max(savedW / w, savedH / h),
                           (savedW + .499) / w, (savedH + .499) / h,
                           availableW / w, availableH / h});
  return (w * s >= 1 && h * s >= 1) ? s : 0;
}
// A late XAML frame margin can shift one rounded point while the
// content still fits the original AppKit frame. Preserve the window
// edges in that case. contain() still maps image and input uniformly.
inline std::pair<double, double> restoredWindow(double w, double h, double scale,
                                                 double savedW, double savedH,
                                                 double availableW, double availableH) {
  const auto x = std::round(w * scale), y = std::round(h * scale);
  if (savedW <= availableW && savedH <= availableH && savedW >= 80 && savedH >= 40 &&
      std::abs(x - savedW) <= 1 && std::abs(y - savedH) <= 1)
    return {savedW, savedH};
  return {x, y};
}
// Preserve the actual AppKit size, including window-specific zoom, across
// the entire DPI transition. A staging or delayed intermediate rectangle
// is never allowed to replace the pre-move reference.
struct FusionSize {
  double width{}, height{}, expires{};
  bool migrated{};
  // AppKit points at home are independent of the settling timer. Explorer
  // can be physically back at 100% DPI while the host still owns the HD
  // placement. Do not sample that temporary half-size as the return size.
  double homeWidth{}, homeHeight{};
  void begin(double w, double h) {
    if (w > 0 && h > 0) {
      homeWidth = w;
      homeHeight = h;
    }
  }
  void remember(double w, double h, double now, bool hd) {
    if (hd && !homeWidth)
      begin(w, h);
    if (homeWidth) {
      w = homeWidth;
      h = homeHeight;
    }
    if (w > 0 && h > 0) {
      width = w;
      height = h;
      expires = now + 1.9;
      migrated = hd;
    }
    if (!hd)
      homeWidth = homeHeight = 0;
  }
  void cancel(bool inHD) {
    expires = 0;
    if (!inHD)
      homeWidth = homeHeight = 0;
  }
  double scale(double w, double h, double availableW, double availableH,
               double now, bool hd) const {
    if (hd != migrated || now >= expires || width <= 0 || height <= 0)
      return 0;
    return restoredScale(w, h, width, height, availableW, availableH);
  }
};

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
