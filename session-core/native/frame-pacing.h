#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace zeph {
// WebRTC accounts for local delay when it hands a packet to the socket.
// Keep a baseline per publication. This is a delay per transmitted packet,
// independent of the number of frames and the arrival time of the report.
class PacketSendDelay {
  uint64_t packets{};
  double totalMs{-1};

public:
  double observe(uint64_t sent, double delayMs) {
    if (!sent || !std::isfinite(delayMs) || delayMs < 0) {
      *this = {};
      return -1;
    }
    const bool comparable = totalMs >= 0 && sent > packets && delayMs >= totalMs;
    const double average = comparable ? (delayMs - totalMs) / double(sent - packets) : -1;
    packets = sent;
    totalMs = delayMs;
    return average;
  }
};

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

// A control message can arrive during a readback or the host's timer wait.
// Wake the poll loop once per batch. Fast pointer streams must not turn the
// high-resolution timer into a busy loop. The queue itself is never paced.
class ControlWake {
  FrameClock::time_point next{};
  bool posted{};

public:
  bool due(FrameClock::time_point now) {
    if (posted || now < next)
      return false;
    posted = true;
    next = now + std::chrono::milliseconds(12);
    return true;
  }
  void drained() { posted = false; }
};

// Foreground-only sampling uses its own baseline so the one-second
// statistics exchanged with the viewer retain their existing meaning.
class SendWindow {
public:
  struct Summary {
    double peakMs{-1};
    unsigned count{};
  };

private:
  // Accumulate only the already measured foreground windows between regular
  // video reports. A delayed report must not carry an old queue spike into
  // an unrelated interval. This never drives the pacing policy itself.
  Summary pending;
  FrameClock::time_point first{};
  static constexpr std::chrono::milliseconds maxAge{1500};
  PacketSendDelay delta;
  FrameClock::time_point previous{};

public:
  static constexpr std::chrono::milliseconds period{200};
  double observe(uint64_t packets, double delayMs, FrameClock::time_point sample,
                 FrameClock::time_point now) {
    if (sample <= previous || sample > now || now - sample > 2 * period)
      return -1;
    if (sample - previous > 2 * period)
      delta = {};
    previous = sample;
    const double mean = delta.observe(packets, delayMs);
    if (mean >= 0 && mean <= 60000) {
      if (!pending.count || now - first > maxAge) {
        pending = {};
        first = sample;
      }
      ++pending.count;
      pending.peakMs = std::max(pending.peakMs, mean);
    }
    return mean;
  }
  Summary takeSummary(FrameClock::time_point now) {
    const auto result = pending;
    pending = {};
    return now >= previous && now - first <= maxAge ? result : Summary{};
  }
};

// Only sustained, accepted wheel input on this track can lower the
// resolution. Keep the full captured frame for a prompt native refresh,
// including when WGC stops delivering frames as soon as scrolling ends.
constexpr int scrollDivisor(int width, int height) {
  // Limit transient software frames to roughly half a megapixel on
  // large displays. At least 640x360 is kept even in wide aspect ratios.
  return width >= 3200 && height >= 1800 ? 4
         : width >= 2304 && height >= 1296 ? 3
                                            : 2;
}
class ScrollBurst {
  FrameClock::time_point previous{}, until{}, nativeRetry{};
  unsigned count{};

public:
  void input(bool wheel, FrameClock::time_point now) {
    using namespace std::chrono_literals;
    nativeRetry = {};
    if (!wheel || now < previous || (now >= until && now - previous > 60ms)) {
      *this = {};
      if (!wheel)
        return;
    }
    previous = now;
    count = std::min(3u, count + 1);
    if (count == 3)
      until = now + 260ms;
  }
  // An idle capture source may produce no further frame after a reduced
  // preview. Advance one normal repeat only on an uncongested foreground
  // return to native size. A new input, capture or loss of eligibility
  // supersedes it. Never catch up after a stall or re-arm on a repeat.
  void submitted(FrameClock::time_point now, bool restored, bool eligible) {
    using namespace std::chrono_literals;
    nativeRetry = restored && eligible && count == 3 && now >= until &&
                          now - until < 190ms
                      ? now + 160ms
                      : FrameClock::time_point{};
  }
  bool takeNativeRetry(FrameClock::time_point now, bool eligible) {
    using namespace std::chrono_literals;
    if (nativeRetry == FrameClock::time_point{})
      return false;
    if (eligible && now < nativeRetry)
      return false;
    const bool due = eligible && now - nativeRetry < 100ms;
    nativeRetry = {};
    return due;
  }
  bool active(FrameClock::time_point now) const {
    return count == 3 && now >= previous && now < until;
  }
  // At 30 Hz a 60/120 Hz window can fill the two capture slots before
  // the sender is due. Keep draining for one more 30 Hz interval so the
  // first native frame after a wheel burst isn't the oldest preview.
  bool preferRecent(FrameClock::time_point now, unsigned hz) const {
    return count == 3 && hz && hz <= 30 && now >= previous &&
           now < until + std::chrono::milliseconds(34);
  }
  bool reduce(FrameClock::time_point now, int width, int height,
              bool nonLocalUdp, bool avc, bool sharp) const {
    return active(now) && nonLocalUdp && !avc &&
           !sharp && width >= 1280 && height >= 720 &&
           uint64_t(width) * height >= 1920u * 1080u;
  }
};

// A reliable TURN stream can queue video ahead of the input heartbeat.
// Give the active window a head start, then stagger background windows even
// when only two windows are visible. A focused popup bypasses the wait.
constexpr bool paceBackground(bool streamRelay, unsigned visible, bool front,
                              unsigned interest, bool transient = false) {
  return !front && !transient && interest < 3 && visible > (streamRelay ? 1u : 4u);
}

// Each Fusion window has its own sender. Sixteen identical 600 kbit/s
// minimums would reserve 9.6 Mbit/s before focusing a single editor. Leave
// the maximum untouched so unused capacity still benefits background video.
constexpr int senderMinimum(bool lan, unsigned kbps, bool background) {
  const int floor = background ? (lan ? 120000 : 60000) : (lan ? 600000 : 120000);
  return std::min(floor, int(kbps * 500));
}

// WGC opens asynchronously, but creating a WebRTC transceiver can still
// hold up commands. Bound both cold starts and cross-DPI replacements.
class WindowStarts {
  unsigned count{};
  FrameClock::time_point first{};
public:
  bool admit(bool urgent, FrameClock::time_point now, bool controlPending = false) {
    if (urgent)
      return true;
    if (!count)
      first = now;
    if ((count && controlPending) || count >= 3 ||
        now - first >= std::chrono::milliseconds(24))
      return false;
    ++count;
    return true;
  }
  enum class Action { Start, Defer, KeepPicture };
  Action schedule(bool urgent, bool published, bool sameTarget, bool controlPending,
                  FrameClock::time_point now) {
    // A replacement HWND must never inherit someone else's held picture.
    if ((published && !sameTarget) || admit(urgent, now, controlPending))
      return Action::Start;
    return published ? Action::KeepPicture : Action::Defer;
  }
};

// Two to four visible surfaces are the common office case. Only let a
// large AVC keyframe reserve the next capture turn. A menu, transient
// dialog or newly focused surface can always appear immediately.
constexpr bool staggerFirstFrame(unsigned visible, bool lead,
                                 unsigned interest, bool transient) {
  return visible > 1 && visible <= 4 && !lead && interest < 3 && !transient;
}

constexpr std::chrono::milliseconds firstKeyframeGap(
    bool local, unsigned visible, bool avc, uint64_t pixels) {
  using namespace std::chrono_literals;
  if (!avc || visible < 2 || visible > 4 || pixels < 1280u * 720u)
    return 0ms;
  return local ? 36ms : 60ms;
}

constexpr std::chrono::milliseconds relayStartDelay(uint64_t pixels) {
  using namespace std::chrono_literals;
  return pixels >= 1920u * 1080u ? 400ms : pixels >= 640u * 480u ? 260ms : 120ms;
}

// Spread the first keyframes across several capture turns. For a small
// batch of ordinary software-encoded windows on a fast LAN, avoid adding
// a full 80 ms to every window. Large displays and slow paths retain the
// conservative interval. A foreground source never enters this queue.
constexpr std::chrono::milliseconds
backgroundStartDelay(bool local, unsigned visible, unsigned hz, unsigned kbps,
                     bool avc, uint64_t pixels) {
  using namespace std::chrono_literals;
  return local && visible > 4 && visible <= 9 && hz >= 60 && kbps >= 12000 &&
                 !avc && pixels && pixels < 1920u * 1080u
             ? 40ms
             : 80ms;
}

inline std::chrono::milliseconds videoRepeatDelay(bool starting, bool paced,
                                                  bool resumed,
                                                  bool afterInput = false) {
  using namespace std::chrono_literals;
  // Video can beat the ordered resume notice. A single change followed by
  // silence would then remain invisible until the next lossless refresh.
  // Only shorten the first repeat. New captured frames supersede it.
  if (resumed && !paced)
    return 100ms;
  // A small edit can be the last frame the OS supplies. If the encoder
  // dropped that change, give the latest pixels another chance. The retry
  // path never passes afterInput, so a static window cannot start a loop.
  if (afterInput && !starting && !paced)
    return 160ms;
  return starting ? (paced ? 300ms : 125ms) : 700ms;
}

// Just beyond a 30 Hz capture interval. A newer image supersedes this timer.
inline constexpr std::chrono::milliseconds localTailDelay{42};

inline FrameClock::duration framePeriod(unsigned hz) {
  using namespace std::chrono;
  if (!hz)
    return FrameClock::duration::zero();
  return ceil<FrameClock::duration>(nanoseconds((1000000000LL + hz - 1) / hz));
}

// Another accepted input may be waiting on its first desktop update when
// the old image's retry expires. Give the new pixels one frame to arrive.
// Even continuous input with no visual change cannot postpone it again.
inline bool videoRepeatDue(FrameClock::time_point now,
                           FrameClock::time_point deadline, bool localTail,
                           FrameClock::time_point waitingSince, unsigned hz) {
  return now >= deadline &&
         (!localTail || waitingSince == FrameClock::time_point{} || !hz ||
          now - std::min(waitingSince, deadline) >= framePeriod(hz));
}

// Use only on a new source image. An ordinary repeat must not arm another
// short retry. The sender calls this after applying the current pacing cap.
inline std::chrono::milliseconds
firstVideoRepeat(bool starting, bool paced, bool resumed, bool recent,
                 bool local, bool nonLocalUdp) {
  if (recent && local && !starting && !paced && !resumed)
    return localTailDelay;
  return videoRepeatDelay(starting, paced, resumed, recent && nonLocalUdp);
}

// Keep repeatable background order (including staggered first frames).
// The callback still checks the capture deadline and visibility, and must
// not remove entries while iterating.
template <typename Iterator, typename Publish>
void captureFirst(Iterator begin, Iterator end, Iterator preferred,
                  Publish publish) {
  if (preferred != end)
    publish(*preferred);
  for (auto it = begin; it != end; ++it)
    if (it != preferred)
      publish(*it);
}

// Keep the lead track first. A slow GPU readback, an IPC burst or incoming
// input may end the background turn. Remember an ID, never a map iterator:
// discovery can retire the last window between two turns.
template <typename Map, typename Publish, typename Yield>
void captureTurn(Map &tracks, typename Map::iterator preferred, uint64_t &cursor,
                 Publish publish, Yield yield) {
  if (preferred != tracks.end())
    publish(*preferred);
  auto it = tracks.upper_bound(cursor);
  for (auto left = tracks.size(); left; --left) {
    if (it == tracks.end())
      it = tracks.begin();
    auto current = it++;
    if (current == preferred)
      continue;
    cursor = current->first;
    publish(*current);
    if (yield())
      return;
  }
}

// Anchor consecutive captures to their deadlines, not to the time a busy
// polling loop happened to wake up. Credit at most half a period (and 8 ms)
// for timer jitter. A late frame after an idle period starts a new cadence.
class CaptureCadence {
  FrameClock::time_point next{};
  unsigned rate{};
  bool retried{};

public:
  bool due(FrameClock::time_point now) const { return now >= next; }
  void captured(FrameClock::time_point now, unsigned hz,
                bool waitingDuplicate = false) {
    using namespace std::chrono;
    if (!hz) {
      *this = {};
      return;
    }
    // A WGC update can still have the previous pixels. During input allow
    // one more read at the next poll without spending a submission slot.
    // Repeated identical frames go back to the regular readback cadence.
    if (waitingDuplicate && !retried && hz >= 30 && (!rate || rate == hz)) {
      retried = true;
      return;
    }
    retried = waitingDuplicate;
    using Duration = FrameClock::duration;
    const auto period = framePeriod(hz);
    const auto late = now - next;
    auto credit = Duration::zero();
    if (rate == hz && late > Duration::zero() && late < period &&
        late < milliseconds(24))
      credit = std::min({late, period / 2, ceil<Duration>(milliseconds(8))});
    next = now + (period - credit);
    rate = hz;
  }
};

// A large keyframe can take several dozen cadences to cross the link.
// Submit a second frame for transforms which need it to start, then keep
// draining capture to its newest frame. A missing receipt cannot wedge video.
inline bool waitingForFirstPicture(bool confirmed, uint64_t submitted,
                                   FrameClock::time_point last,
                                   FrameClock::time_point now) {
  return !confirmed && submitted >= 2 && submitted < 12 && now >= last &&
         now - last < std::chrono::milliseconds(125);
}
inline constexpr unsigned settledVideoDelayMs = 40;
inline constexpr unsigned videoDelayThresholdMs = 95;

class BacklogReport {
  FrameClock::time_point since{}, next{}, confirmUntil{}, lowSince{};
  unsigned lowSamples{};
  bool elevated{};

public:
  // Allow one early recovery notice after a substantial delay. A cluster
  // released by the decoder in the same instant is not a sustained recovery.
  bool due(unsigned extraMs, FrameClock::time_point now, bool confirm = false,
           bool local = false) {
    using namespace std::chrono_literals;
    if (!confirm || now >= confirmUntil || extraMs > settledVideoDelayMs)
      lowSamples = 0;
    if (!confirm)
      confirmUntil = {};
    if (extraMs < videoDelayThresholdMs) {
      elevated = false;
      if (confirm && now < confirmUntil && extraMs <= settledVideoDelayMs) {
        if (!lowSamples)
          lowSince = now;
        lowSamples = std::min(3u, lowSamples + 1);
        if (lowSamples == 3 && now >= lowSince + 80ms) {
          lowSamples = 0;
          confirmUntil = {};
          return true;
        }
      }
      return false;
    }
    if (!elevated) {
      elevated = true;
      since = now;
    }
    if (now < next ||
        (extraMs < 180 && now - since < std::chrono::milliseconds(40)))
      return false;
    // A second warning is evidence of sustained congestion. Leave the
    // conservative ramp in charge until there has been a quiet interval.
    const bool isolated = next == FrameClock::time_point{} || now >= next + 2s;
    confirmUntil = confirm && isolated && (local || extraMs >= 180)
                       ? now + 750ms
                       : FrameClock::time_point{};
    next = now + 180ms;
    return true;
  }
};

// Temporarily reduce submissions at the source so queued frames can drain.
// No sleeps in the input loop. No new video track, resize or codec change.
class CapturePacing {
  FrameClock::time_point severe{}, moderate{}, mild{}, localDip{};
  FrameClock::time_point sendingUntil{}, risingUntil{}, trimUntil{};
  unsigned sendingLimit{};

public:
  // Receiver feedback needs a decoded frame and a trip back. Packets can
  // already be stuck locally, including while no whole frame is delivered.
  // A local hold is independent: neither path can clear the other's signal.
  void sender(double meanMs, FrameClock::time_point now, bool localUdp = false) {
    using namespace std::chrono_literals;
    if (!std::isfinite(meanMs) || meanMs < 0 || meanMs > 60000)
      return;
    if (meanMs <= settledVideoDelayMs) {
      sendingUntil = risingUntil = trimUntil = {};
    } else if (localUdp) {
      // At 60/120 fps even 45 ms puts multiple frames in the WLAN queue.
      // A single large keyframe is common. Require a second consecutive
      // slow sample before throttling and release on the first clear sample.
      if (now < risingUntil)
        trimUntil = now + 450ms;
      risingUntil = now + 300ms;
    }
    if (meanMs < videoDelayThresholdMs)
      return;
    sendingLimit = meanMs >= 360 ? 4u : meanMs >= 180 ? 8u : 15u;
    sendingUntil = now + 500ms;
  }
  bool sendingSlowly(FrameClock::time_point now) const {
    return (sendingLimit && now < sendingUntil) || now < trimUntil || now < localDip;
  }
  void feedback(unsigned extraMs, FrameClock::time_point now, bool localUdp = false) {
    using namespace std::chrono_literals;
    if (extraMs < videoDelayThresholdMs || extraMs > 5000)
      return;
    // One short WLAN burst doesn't warrant nearly a second at 24 fps.
    // A repeated warning during this brief hold takes the normal ramp.
    if (localUdp && extraMs < 180 && now >= mild && now >= localDip) {
      localDip = now + 360ms;
      return;
    }
    localDip = {};
    if (extraMs >= 360)
      severe = now + 450ms;
    if (extraMs >= 180)
      moderate = now + 650ms;
    mild = now + 950ms;
  }
  // Only shorten an existing hold, leaving a 24 fps probe interval before
  // resuming the negotiated rate. A fresh delay immediately takes priority.
  bool recovered(unsigned extraMs, FrameClock::time_point now, bool localUdp = false) {
    if (extraMs > settledVideoDelayMs)
      return false;
    if (localUdp && now < localDip) {
      localDip = {};
      return true;
    }
    if (now >= mild)
      return false;
    severe = moderate = {};
    mild = std::min(mild, now + std::chrono::milliseconds(localUdp ? 120 : 300));
    return true;
  }
  unsigned limit(unsigned planned, FrameClock::time_point now) const {
    if (now < trimUntil || now < localDip)
      planned = std::min(planned, 30u);
    if (sendingLimit && now < sendingUntil)
      planned = std::min(planned, sendingLimit);
    return now < severe     ? std::min(planned, 8u)
           : now < moderate ? std::min(planned, 15u)
           : now < mild     ? std::min(planned, 24u)
                            : planned;
  }
  // Apply a foreground queue signal to competing windows on the same
  // transport. Don't let background animation outpace a delayed editor.
  // Zero means no additional limit. Reuse the same short recovery ramp.
  unsigned competingHz(FrameClock::time_point now) const {
    const auto lead = limit(60, now);
    return lead <= 8 ? 2 : lead <= 15 ? 3 : lead <= 24 ? 5 : lead <= 30 ? 8 : 0;
  }
};
} // namespace zeph
