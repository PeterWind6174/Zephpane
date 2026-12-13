#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>

namespace zeph {
// Each VP8 sender has its own encode queue already. Row workers are extra,
// and can spin waiting for another row. Budget those helpers across all
// encoders, not once per window. Never wait for capacity on a media thread.
class Vp8Workers {
  inline static std::atomic<int> used{};
  int held{};

public:
  Vp8Workers() = default;
  Vp8Workers(const Vp8Workers &) = delete;
  Vp8Workers &operator=(const Vp8Workers &) = delete;
  ~Vp8Workers() { release(); }
  void release() {
    if (held) {
      used.fetch_sub(held, std::memory_order_relaxed);
      held = 0;
    }
  }
  int threads(int cores, unsigned width, unsigned height, int limit) {
    release();
    const auto pixels = uint64_t(width) * height;
    if (cores < 3 || limit < 2 || pixels <= 640u * 480)
      return 1;
    // Match the pinned libvpx adapter's single-stream ceilings, without
    // modifying WebRTC's CPU estimate, speed selection or existing limits.
    const int maxHelpers = cores > 8 && pixels >= 1920u * 1080 ? 7
                           : cores >= 6                        ? 2
                                                               : 1;
    const int capacity = cores > 8 ? cores - 2 : cores / 2;
    auto prior = used.load(std::memory_order_relaxed);
    while (prior < capacity) {
      const int count = std::min({maxHelpers, limit - 1, capacity - prior});
      if (used.compare_exchange_weak(prior, prior + count,
                                     std::memory_order_relaxed)) {
        held = count;
        return count + 1;
      }
    }
    return 1;
  }
};
} // namespace zeph
