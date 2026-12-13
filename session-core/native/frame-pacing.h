#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>

namespace zeph {
// Estimate *extra* time spent in transit since a track's fastest delivery.
// Differences cancel the random RTP origin and the two machines' clock
// offsets. A new sink, a discontinuity or a long idle period starts clean.
class FrameBacklog {
  uint32_t previous{};
  int64_t arrived{-1};
  double debt{};

public:
  unsigned observe(uint32_t rtp, int64_t nowMs) {
    uint32_t ticks = rtp - previous; // modulo 2^32, in the video 90 kHz clock
    auto elapsed = nowMs - arrived;
    if (arrived < 0 || elapsed < 0 || elapsed > 3000 || ticks > 270000) {
      debt = 0;
    } else if (ticks) {
      // Allow 500 ppm of clock drift. A late burst drains the estimate as
      // soon as successive source frames arrive closer together.
      debt = std::clamp(debt + elapsed * .9995 - ticks / 90., 0., 5000.);
    } else {
      return unsigned(debt);
    }
    arrived = nowMs;
    previous = rtp;
    return unsigned(debt);
  }
};

using FrameClock = std::chrono::steady_clock;
class BacklogReport {
  FrameClock::time_point since{}, next{};
  bool elevated{};

public:
  bool due(unsigned extraMs, FrameClock::time_point now) {
    if (extraMs < 95) {
      elevated = false;
      return false;
    }
    if (!elevated) {
      elevated = true;
      since = now;
    }
    if (now < next ||
        (extraMs < 180 && now - since < std::chrono::milliseconds(40)))
      return false;
    next = now + std::chrono::milliseconds(180);
    return true;
  }
};

// Temporarily reduce submissions at the source so queued frames can drain.
// No sleeps in the input loop. No new video track, resize or codec change.
class CapturePacing {
  FrameClock::time_point severe{}, moderate{}, mild{};

public:
  void feedback(unsigned extraMs, FrameClock::time_point now) {
    using namespace std::chrono_literals;
    if (extraMs < 95 || extraMs > 5000)
      return;
    if (extraMs >= 360)
      severe = now + 450ms;
    if (extraMs >= 180)
      moderate = now + 650ms;
    mild = now + 950ms;
  }
  unsigned limit(unsigned planned, FrameClock::time_point now) const {
    return now < severe     ? std::min(planned, 8u)
           : now < moderate ? std::min(planned, 15u)
           : now < mild     ? std::min(planned, 24u)
                            : planned;
  }
};
} // namespace zeph
