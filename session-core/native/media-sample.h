#pragma once
#include "frame-pacing.h"
#include "peer.h"
#include <atomic>
#include <mutex>
#include <utility>

namespace zeph {
// WebRTC delivers a report asynchronously. A regular snapshot and the
// foreground pacing decision consume the same report independently.
class MediaSample {
  std::mutex mutex;
  bool pending{};
  std::vector<StreamStats> latest;
  std::atomic<bool> fresh{};

public:
  bool request(std::vector<StreamStats> *snapshot) {
    std::lock_guard guard(mutex);
    if (snapshot)
      *snapshot = latest;
    return !std::exchange(pending, true);
  }
  void delivered(std::vector<StreamStats> result, bool sending) {
    std::lock_guard guard(mutex);
    latest = std::move(result);
    pending = false;
    fresh.store(sending, std::memory_order_relaxed);
  }
  double takeDelay(uint64_t track, SendWindow &window,
                   FrameClock::time_point now) {
    // Single host consumer. Almost every capture poll takes only this load.
    // The mutex protects the actual report, including a newer replacement.
    if (!fresh.load(std::memory_order_relaxed))
      return -1;
    std::lock_guard guard(mutex);
    // A callback that raced the poll may be newer than its clock sample.
    if (!latest.empty() && latest.front().sampled > now)
      return -1;
    fresh.store(false, std::memory_order_relaxed);
    for (const auto &s : latest)
      if (s.track == track)
        return window.observe(s.packets, s.packetDelayMs, s.sampled, now);
    return -1;
  }
};
} // namespace zeph
