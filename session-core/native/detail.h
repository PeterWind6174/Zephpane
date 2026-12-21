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
  uint64_t changes{}, repeats{}, bytes{}, commits{};
  bool held{};
};
class StillPublisher {
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  explicit StillPublisher(DataPort &);
  ~StillPublisher();
  void profile(unsigned settleMs, unsigned kibPerSecond);
  // true when the normal video encoder should receive this frame.
  // resumed is set only for the first change after a confirmed still.
  bool observe(uint64_t track, int w, int h, const uint8_t *bgra, int stride,
               bool *resumed = nullptr);
  // Re-offer the unchanged pixels after a hold without reusing an old receipt.
  void refresh(uint64_t track);
  void forget(uint64_t track);
  // Prefer a settled foreground track. This never bypasses the settle time
  // or the final receiver-side authorization check.
  bool tick(const std::function<void(StillId)> &invalidate,
            uint64_t preferred = 0);
  bool confirm(StillId key);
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
