#include "../../endpoints/macos/viewer/CaptionGesture.h"
#include "../../endpoints/macos/viewer/Viewport.h"
#include <cmath>
#include <iostream>
int main() {
  using namespace zeph;
  for (auto kind : {Caption::Move, Caption::Fit, Caption::Minimize}) {
    CaptionGesture caption;
    const double travel = kind == Caption::Move ? 3. : 2.;
    caption.begin(41);
    if (caption.receive(0, kind, 1, travel) != Caption::None ||
        caption.receive(40, kind, 1, travel) != Caption::None ||
        caption.release(41, 1, travel) != Caption::None ||
        caption.receive(41, kind, 1.31, travel) != kind ||
        caption.receive(41, kind, 1.31, travel) != Caption::None)
      return 11;
    caption.begin(42);
    caption.release(42, 2, travel);
    if (caption.receive(42, kind, 2.33, travel) != Caption::None)
      return 12;
    caption.begin(43);
    auto held = caption.receive(43, kind, 2.5, 0);
    if (held != (kind == Caption::Move ? kind : Caption::None) ||
        caption.receive(43, Caption::Move, 3, 8.) != Caption::None ||
        caption.release(43, 4, travel) !=
            (kind == Caption::Move ? Caption::None : kind) ||
        caption.release(43, 4, travel) != Caption::None)
      return 13;
    caption.begin(44);
    caption.release(44, 5, 5. - travel);
    if (caption.receive(44, kind, 5.03, 5. - travel) != Caption::None)
      return 14;
    caption.begin(45);
    caption.release(45, 6, travel);
    caption.begin(46);
    if (caption.receive(45, kind, 6.01, travel) != Caption::None)
      return 15;
    caption = {};
    if (caption.receive(46, kind, 6.02, travel) != Caption::None)
      return 16;
  }
  SurfaceVersion source{9, 8, 7, 6, 1024, 768, 96};
  auto moved = source;
  ++moved.geometry;
  auto resized = moved;
  ++resized.track;
  resized.width = 1500;
  if (surfaceChange(source, moved, false) != FrameChange::Reposition ||
      surfaceChange(source, resized, true) != FrameChange::AwaitResize ||
      surfaceChange(source, resized, false) != FrameChange::Clear ||
      surfaceChange(moved, source, true) != FrameChange::Clear)
    return 8;
  for (auto target : {moved, resized}) {
    for (auto member :
         {&SurfaceVersion::id, &SurfaceVersion::epoch, &SurfaceVersion::track,
          &SurfaceVersion::geometry, &SurfaceVersion::width,
          &SurfaceVersion::height, &SurfaceVersion::dpi}) {
      auto cleared = target;
      cleared.*member = 0;
      if (surfaceChange(source, cleared, true) != FrameChange::Clear)
        return 9;
    }
    target.dpi = 144;
    if (surfaceChange(source, target, true) != FrameChange::Clear)
      return 10;
  }
  if (!sameAspect(1921, 1079, 960, 540) || sameAspect(1920, 1080, 640, 480) ||
      sameAspect(64, 50, 0, 0))
    return 7;
  for (double w : {1., 64., 321., 1920., 3024., 5120.})
    for (double h : {1., 128., 719., 1890., 2880.})
      for (double dpi : {96., 120., 144., 192.})
        for (double backing : {1., 2.}) {
          double s = viewScale(w, h, dpi, backing, 1390, 888, false, 1.);
          if (!(s > 0 && s * w <= 1390.00001 && s * h <= 888.00001 &&
                s * dpi <= 96.00001))
            return 1;
          double raw = viewScale(w, h, dpi, backing, 10000, 10000, true, 1.);
          if (std::abs(raw * backing - 1.) > 1e-6)
            return 2;
          auto frame = contain(w, h, 1200, 736);
          if (!frame.inside(600, 368) ||
              std::abs(frame.width * h - frame.height * w) > 1e-5)
            return 3;
          for (double zoom : {1., 1.25, 4.}) {
            auto m = contain(w, h, 1200, 736, zoom, 13000, -13000);
            if (m.width > 1200 && (m.x > 0 || m.width + m.x < 1199.9999))
              return 4;
            for (double p : {.01, .4, .75, .999}) {
              double x = m.x + p * m.width, y = m.y + p * m.height;
              if (!m.inside(x, y) ||
                  std::abs((x - m.x) / m.width - p) > .0000001)
                return 5;
            }
          }
        }
  auto wide = contain(200, 100, 700, 700);
  if (wide.inside(350, 0) || wide.inside(350, 650) ||
      contain(0, 0, 1, 1).inside(0, 0))
    return 6;
  std::cout
      << "DPI, fit, Retina, aspect, bars, zoom and inverse coordinates OK\n";
}
