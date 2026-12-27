#pragma once
#include "peer.h"
#include <chrono>
#include <functional>

namespace zeph {
// Only already authorized video tracks can publish a still. After decoding,
// the receiver asks for a second check on the ordered control channel.
// A changed or retired track cannot commit a pending still.
struct StillId {
  uint64_t track{}, revision{};
  bool operator==(const StillId &) const = default;
};
struct StillStats {
  uint64_t changes{}, repeats{}, bytes{}, commits{}, retries{};
  bool held{};
};
class StillPublisher {
  using Clock = std::chrono::steady_clock;
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  explicit StillPublisher(DataPort &, size_t retainedLimit = 128u * 1024 * 1024);
  ~StillPublisher();
  void profile(unsigned settleMs, unsigned kibPerSecond);
  // true when the normal video encoder should receive this frame.
  // resumed marks a switch back from a confirmed still. Only the current
  // foreground track may displace other tracks under memory pressure.
  bool observe(uint64_t track, int w, int h, const uint8_t *bgra, int stride,
               bool *resumed = nullptr, bool preferred = false,
               unsigned settleMs = 0, unsigned kibPerSecond = 0);
  // Re-offer the unchanged pixels after a hold without reusing an old receipt.
  void refresh(uint64_t track);
  // On uncover, only keep an exact still that both sides acknowledge.
  // Otherwise keep its source pixels available for a fresh offer.
  bool uncover(StillId displayed);
  void forget(uint64_t track);
  // Prefer a settled foreground track. This never bypasses the settle time
  // or the final receiver-side authorization check.
  bool tick(const std::function<void(StillId)> &invalidate,
            uint64_t preferred = 0, Clock::time_point now = Clock::now());
  bool confirm(StillId key, Clock::time_point now = Clock::now());
  StillStats stats(uint64_t track) const;
};
class StillReceiver {
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  explicit StillReceiver(DataPort &);
  ~StillReceiver();
  using Permit = std::function<bool(uint64_t, int, int)>;
  bool tick(const Permit &, const std::function<void(StillId)> &verify);
  Frame commit(StillId key, const Permit &);
  // A delayed return to video must not cancel a newer still of this track.
  void resume(StillId);
  void forget(uint64_t track);
  void clear();
};
} // namespace zeph
