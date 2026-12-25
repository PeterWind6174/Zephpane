#include "../../endpoints/macos/viewer/CaptionGesture.h"
#include "../../endpoints/macos/viewer/Viewport.h"
#include "../../endpoints/windows/host/virtual-mode.h"
#include "../../endpoints/windows/host/privacy-screen.h"
#include <cmath>
#include <iostream>
static_assert([] {
  for (auto error : {0, 5, 1610}) {
    for (bool persists : {false, true}) {
      int calls = 0;
      unsigned delayed = 0;
      const bool restored = zeph::hd::restoreDisplay([&](zeph::hd::DisplayStatus &status) {
        return status.ok(++calls == 1 || persists ? error : 0);
      }, [&](unsigned ms) { delayed += ms; });
      if (calls != (error == 1610 ? 2 : 1) || delayed != (error == 1610 ? 1200u : 0u) ||
          restored != (error == 0 || (error == 1610 && !persists)))
        return false;
    }
  }
  return true;
}());
static_assert(zeph::hd::validRequest(1512, 982, 200, 0));
static_assert(!zeph::hd::validRequest(0, 982, 200, 150));
static_assert(!zeph::hd::validRequest(1512, 982, 200, 123));
static_assert(zeph::hd::percent(zeph::hd::scaleIndex(144)) == 150);
static_assert(zeph::hd::percent(zeph::hd::scaleIndex(192)) == 200);
static_assert(zeph::hd::scaleIndex(131) < 0);
static_assert(zeph::hd::virtualAdapter(L"zako display adapter", L"", false));
static_assert(zeph::hd::virtualAdapter(L"gameviewer virtual display adapter", L"", false));
static_assert(zeph::hd::virtualAdapter(L"virtual display driver", L"root\\mttvdd", false));
static_assert(zeph::hd::virtualAdapter(L"iddsampledriver device", L"", true));
static_assert(!zeph::hd::virtualAdapter(L"virtual display driver", L"pci\\ven_10de", true));
static_assert(!zeph::hd::virtualAdapter(L"virtual display driver", L"", false));
static_assert(!zeph::hd::virtualAdapter(L"virtual display driver hdmi", L"root\\display", true));
static_assert(!zeph::hd::virtualAdapter(L"nvidia geforce rtx 2070 super", L"", true));
static_assert(zeph::hd::reportedHz(119) == 120 && zeph::hd::reportedHz(144) == 144);
static_assert(zeph::hd::modeScore(3024, 1890, 60, 3024, 1964, 60) <
              zeph::hd::modeScore(2560, 1440, 60, 3024, 1964, 60));
static_assert(zeph::hd::desktopScore(3024, 1890, 60, 3024, 1964, 60) <
              zeph::hd::desktopScore(2560, 1440, 60, 3024, 1964, 60));
static_assert(zeph::hd::desktopScore(1920, 1080, 60, 1920, 1200, 60) == UINT64_MAX);
static_assert(zeph::hd::desktopScore(1920, 1200, 30, 1920, 1200, 60) == UINT64_MAX);
static_assert(PrivacyScreen::validLease(true, 1000, 1016));
static_assert(!PrivacyScreen::validLease(true, 1000, 999));
static_assert(PrivacyScreen::validLease(true, 1000, 2999));
static_assert(!PrivacyScreen::validLease(false, 1000, 1016));
static_assert(!PrivacyScreen::validLease(true, 1000, 3000));

static bool inputMapping() {
  unsigned edges = 0, interior = 0, shifted = 0, rejected = 0;
  for (const auto &[w, h] : {std::pair{1365, 767},
                             {1920, 1080},
                             {3840, 2160},
                             {3024, 1890},
                             {1919, 1079}}) {
    for (double scale : {1., .5, .67, 1.25, 2.}) {
      const zeph::Viewport v{.25, -.5, w * scale, h * scale};
      auto sample = [&](double x, double y, int column, int row) {
        auto [u, t] = v.input(v.x + x * scale, v.y + (h - y) * scale, w, h);
        if (!(u >= 0 && u < 1 && t >= 0 && t < 1))
          ++rejected;
        else if (int(u * w) != column || int(t * h) != row ||
                 int(double(float(u)) * w) != column ||
                 int(double(float(t)) * h) != row)
          ++shifted;
      };
      // Windows consumes normalized coordinates by truncating to an
      // integer physical pixel. Check exact boundaries and fractional points.
      for (int i = 0; i < w; ++i) {
        sample(i, 1, i, 1);
        ++edges;
        sample(i + .5, 3.5, i, 3);
        ++interior;
      }
      for (int i = 1; i <= h; ++i) {
        sample(1, i, 1, std::min(i, h - 1));
        ++edges;
        sample(.5, i - .25, 0, i - 1);
        ++interior;
      }
      // Outside points used during a drag must stay outside the window.
      auto [x, y] = v.input(v.x - 1, v.y - 1, w, h);
      if (!(x < 0 && y > 1))
        return false;
      const auto [right, top] =
          v.input(v.x + v.width + 1, v.y + v.height + 1, w, h);
      if (!(right > 1 && top < 0))
        return false;
      // Rounding at exact boundaries must not pull a real fractional
      // point (e.g. just before a close box) into an adjacent control.
      const auto [before, after] =
          v.input(v.x + 3.99999 * scale, v.y + (h - 4.00001) * scale, w, h);
      if (int(before * w) != 3 || int(after * h) != 4)
        return false;
    }
  }
  std::cout << "boundary=" << edges << " fractional=" << interior
            << " shifted=" << shifted << " invalid=" << rejected << "\n";
  return !shifted && !rejected;
}

// Invert a known remote pixel through the full fit / zoom / pan transform.
// Exercise both edges of a one-pixel target, including the Y flip in AppKit.
static bool zoomedInputMapping() {
  unsigned samples = 0;
  for (const auto &[w, h] : {std::pair{2560, 1440}, {3024, 1890},
                             {1365, 767}, {1919, 1079}, {7680, 4320}}) {
    for (const auto &[bw, bh] : {std::pair{1390, 888}, {683, 1067},
                                 {1728, 1117}, {1151, 613}}) {
      for (double zoom : {1., 1.25, 1.333, 2.5, 5.}) {
        for (double pan : {-20000., -71.75, 0., 73.5, 20000.}) {
          auto v = zeph::contain(w, h, bw, bh, zoom, pan, -pan);
          if (!v.inside(v.x, v.y) || v.inside(v.x + v.width, v.y) ||
              v.inside(v.x, v.y + v.height))
            return false;
          for (int col : {0, 1, w / 2, w - 2, w - 1}) {
            for (int row : {0, 1, h / 2, h - 2, h - 1}) {
              for (double d : {.00001, .5, .99999}) {
                double x = v.x + (col + d) * v.width / w;
                double y = v.y + (h - row - d) * v.height / h;
                auto [u, t] = v.input(x, y, w, h);
                if (!v.inside(x, y) || !(u >= 0 && u < 1 && t >= 0 && t < 1) ||
                    int(u * w) != col || int(t * h) != row ||
                    int(double(float(u)) * w) != col ||
                    int(double(float(t)) * h) != row)
                  return false;
                ++samples;
              }
            }
          }
        }
      }
    }
  }
  std::cout << "zoomed input samples=" << samples << "\n";
  return true;
}

int main() {
  zeph::FusionSize transition;
  transition.remember(1028, 829, 1., true);
  if (transition.scale(1028, 829, 1512, 950, 1.1, true) != 1. ||
      transition.scale(2056, 1658, 1512, 950, 1.7, true) != .5 ||
      transition.scale(2056, 1658, 1512, 950, 1.8, false) ||
      transition.scale(2056, 1658, 1512, 950, 3., true))
    return 110;
  transition.begin(771, 622);
  transition.remember(771, 622, 3., true);
  const auto scaleHD = transition.scale(2056, 1658, 1512, 950, 3.5, true);
  if (round(2056 * scaleHD) != 771 || round(1658 * scaleHD) != 622)
    return 111;
  // The first frame read during restore was 511 x 413. The actual host
  // return happened a minute later and must use the user's original size.
  transition.begin(1035, 833);
  transition.remember(1031, 831, 10., true);
  const auto actualScale = transition.scale(2062, 1662, 1512, 950, 10.5, true);
  if (zeph::restoredWindow(2062, 1662, actualScale, 1035, 833, 1512, 950) !=
          std::pair{1035.,833.} ||
      zeph::restoredWindow(2062, 1662, actualScale, 1035, 833, 1034, 950).first > 1034 ||
      zeph::restoredWindow(2062, 1662, .5, 1035, 833, 1512, 950).first != 1031)
    return 114;
  transition.cancel(true);
  transition.remember(511, 413, 85., false);
  if (transition.scale(1035, 833, 1512, 950, 85.2, false) != 1. || transition.homeWidth)
    return 112;
  transition.begin(882, 581);
  transition.remember(882, 581, 90., true);
  transition.remember(1290, 790, 91., false);
  if (transition.scale(1764, 1162, 1512, 950, 91.2, false) != .5)
    return 113;
  using namespace zeph;
  HoverPacing mouse;
  if (mouse.offer(1.) != 0 || mouse.offer(1.004) <= 0)
    return 50;
  const auto first = mouse.ticket;
  if (mouse.offer(1.010) >= 0 || !mouse.flush(first, 1.016) ||
      mouse.flush(first, 1.017) || mouse.offer(1.022) <= 0)
    return 51;
  const auto old = mouse.ticket;
  mouse.cancel();
  if (mouse.offer(1.026) <= 0 || mouse.flush(old, 1.033) ||
      !mouse.flush(mouse.ticket, 1.034) || mouse.offer(1.041) <= 0 ||
      mouse.flush(mouse.ticket, 1.200) || mouse.offer(1.201) != 0)
    return 52;
  if (!inputMapping())
    return 17;
  if (!zoomedInputMapping())
    return 23;
  for (uint64_t active : {0, 1, 2, 14})
    for (uint64_t reply : {0, 1, 2, 14, 15})
      for (bool dragging : {false, true})
        for (bool changed : {false, true}) {
          auto result = resizeEnd(active, reply, dragging, changed);
          bool current = active && active == reply;
          if ((result == ResizeEnd::Ignore) != !current ||
              (result == ResizeEnd::Dragging) != (current && dragging) ||
              (result == ResizeEnd::NextSize) !=
                  (current && !dragging && changed) ||
              (result == ResizeEnd::Restore) !=
                  (current && !dragging && !changed))
            return 18;
        }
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
  auto swapped = source;
  ++swapped.track;
  if (!canHoldTrack(source, swapped) || canHoldTrack(swapped, source))
    return 60;
  auto movedSwap = swapped;
  ++movedSwap.geometry;
  if (!canHoldTrack(source, movedSwap))
    return 62;
  movedSwap.geometry = source.geometry - 1;
  if (canHoldTrack(source, movedSwap))
    return 63;
  for (auto field : {&SurfaceVersion::id, &SurfaceVersion::epoch,
                     &SurfaceVersion::width, &SurfaceVersion::height, &SurfaceVersion::dpi}) {
    auto changed = swapped;
    ++(changed.*field);
    if (canHoldTrack(source, changed))
      return 61;
  }
  auto moved = source;
  ++moved.geometry;
  auto resized = moved;
  ++resized.track;
  resized.width = 1500;
  for (bool allowed : {false, true})
    for (bool ready : {false, true})
      for (bool issued : {false, true})
        for (bool pixels : {false, true}) {
          const auto preview = resizePreview(allowed, ready, issued, pixels);
          auto change = surfaceChange(source, resized, preview);
          if ((change == FrameChange::AwaitResize) !=
                  (allowed && ready && issued && pixels) ||
              (change == FrameChange::ContinueResize) !=
                  (allowed && !ready && pixels) ||
              surfaceChange(source, moved, preview) != FrameChange::Reposition)
            return 19;
        }
  const auto requested = ResizePreview::Requested;
  const auto holding = ResizePreview::Holding;
  for (bool avc : {false, true}) {
    if (resizeHoldMs(surfaceChange(source, resized, requested), avc) !=
            (avc ? 850u : 450u) ||
        resizeHoldMs(surfaceChange(source, moved, requested), avc) ||
        resizeHoldMs(surfaceChange(source, resized), avc) ||
        resizeHoldMs(surfaceChange(source, resized, holding), avc))
      return 22;
  }
  if (surfaceChange(source, moved) != FrameChange::Reposition ||
      surfaceChange(source, resized, requested) != FrameChange::AwaitResize ||
      surfaceChange(source, resized) != FrameChange::Clear ||
      surfaceChange(moved, source, requested) != FrameChange::Clear)
    return 8;
  auto prior = resized;
  for (int n = 0; n < 100; ++n) {
    auto step = prior;
    ++step.geometry;
    ++step.track;
    ++step.height;
    if (surfaceChange(prior, step, holding) != FrameChange::ContinueResize ||
        surfaceChange(prior, step) != FrameChange::Clear ||
        surfaceChange(step, prior, holding) != FrameChange::Clear)
      return 20;
    for (auto member :
         {&SurfaceVersion::epoch, &SurfaceVersion::id, &SurfaceVersion::dpi}) {
      auto other = step;
      ++(other.*member);
      if (surfaceChange(prior, other, holding) != FrameChange::Clear)
        return 21;
    }
    prior = step;
  }
  for (auto target : {moved, resized}) {
    for (auto member :
         {&SurfaceVersion::id, &SurfaceVersion::epoch, &SurfaceVersion::track,
          &SurfaceVersion::geometry, &SurfaceVersion::width,
          &SurfaceVersion::height, &SurfaceVersion::dpi}) {
      auto cleared = target;
      cleared.*member = 0;
      if (surfaceChange(source, cleared, requested) != FrameChange::Clear ||
          surfaceChange(source, cleared, holding) != FrameChange::Clear)
        return 9;
    }
    target.dpi = 144;
    if (surfaceChange(source, target, requested) != FrameChange::Clear)
      return 10;
  }
  const auto odd = alignedViewport(contain(955, 815, 478, 408), 2., 955, 815);
  const auto doubled = alignedViewport(contain(640, 480, 640, 480), 2., 640, 480);
  const Viewport dialog{5, 10, 500, 360};
  for (int factor : {1, 2}) {
    auto title = [&](double x, double y, int height = 26) {
      return inDialogTitle(dialog, x, y, 500 * factor, 360 * factor,
                           96 * factor, height * factor);
    };
    if (!title(205, 357) || title(205, 343) || title(205, 371) ||
        title(25, 357) || title(365, 357) || title(205, 357, 0) ||
        title(205, 357, 80))
      return 40;
  }
  if (!crispPixels(odd, 2., 955, 815) || !crispPixels(doubled, 2., 640, 480) ||
      crispPixels(odd, 2., 600, 400) || crispPixels({}, 2., 0, 0) ||
      !odd.inside(477.25, 407.25) || odd.inside(477.5, 407.5))
    return 12;
  const auto pin = WindowZoomAnchor::at(odd, 348, 72);
  if (!pin.active() || WindowZoomAnchor::at(odd, -2, 50).active())
    return 34;
  for (auto view : {doubled, alignedViewport(contain(955, 815, 763, 652), 2, 955, 815), odd}) {
    const auto [x, y] = pin.point(view);
    if (view.input(x, y, 955, 815) != odd.input(348, 72, 955, 815))
      return 35;
  }
  const auto zoom = pixelZoom(3840, 2160, 1440, 900, 2.);
  const auto full = contain(3840, 2160, 1440, 900);
  const auto native = contain(3840, 2160, 1440, 900, zoom);
  const auto [px, py] = anchoredPan(full, native, 1080, 450);
  const auto zoomed = contain(3840, 2160, 1440, 900, zoom, px, py);
  if (!crispPixels(zoomed, 2., 3840, 2160) ||
      full.input(1080, 450, 3840, 2160) != zoomed.input(1080, 450, 3840, 2160) ||
      anchoredPan(zoomed, full, 1080, 450) != std::pair{0., 0.} ||
      pixelZoom(1280, 720, 1280, 800, 2.) != .5 ||
      pixelZoom(1280, 720, 0, 800, 2.) != 1.)
    return 14;
  const Viewport notebook{0, 40, 1440, 825}, left{-1920, 0, 1920, 1080};
  if (!reachableCaption({-500, 80, 800, 600}, notebook) ||
      !reachableCaption({-1800, 40, 940, 700}, left) ||
      reachableCaption({-1800, 40, 940, 700}, notebook) ||
      reachableCaption({1200, 140, 480, 755}, notebook) ||
      reachableCaption({1430, 90, 500, 520}, notebook) ||
      reachableCaption({20, -240, 450, 300}, notebook))
    return 13;
  if (anchor(-100, 300) != 0 || anchor(250, 100) != 1 || anchor(25, 100) != .25 ||
      anchor(12, 0) != .5 || restoredScale(0, 800, 900, 600, 900, 800) != 0 ||
      restoredScale(2000, 1000, 1700, 850, 1000, 800) != .5 ||
      std::round(restoredScale(1600, 900, 960, 700, 1920, 1080) * 900) != 540)
    return 11;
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
