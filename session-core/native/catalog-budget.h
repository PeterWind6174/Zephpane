#pragma once
#include <chrono>
#include <cstdint>

namespace zeph {
// A 32x32 BGRA icon occupies 5464 bytes before JSON framing. Even a dedicated
// stream shares SCTP congestion control with input acknowledgements and SDP.
// Budget only artwork, never permission changes, removals or window state.
// The sender offers the icons of running apps first.
class CatalogBudget {
  using Time = std::chrono::steady_clock::time_point;
  Time refill{}, idleAfter{};
  unsigned available{};
  bool started{}, blocked{}, local{}, stream{};

public:
  static constexpr unsigned initialRows(bool lan, bool streamRelay, uint64_t queued) {
    return lan ? 96 : queued >= 16 * 1024 ? 0 : streamRelay ? 12 : 36;
  }
  void begin(Time now, bool lan, bool streamRelay, uint64_t queued, bool held) {
    using namespace std::chrono_literals;
    if (!started || local != lan || stream != streamRelay) {
      started = true;
      local = lan;
      stream = streamRelay;
      refill = now;
      idleAfter = now + (lan ? 0ms : streamRelay ? 1000ms : 500ms);
    }
    blocked = held || queued >= (lan ? 128u : 16u) * 1024;
    if (now >= refill) {
      // No accumulating credit after an idle period or a stalled channel.
      available = lan ? 32u : streamRelay ? 2u : 6u;
      refill = now + (lan ? 80ms : 180ms);
    }
  }
  bool take(Time now, bool running) {
    if (blocked || !available || (!running && now < idleAfter))
      return false;
    --available;
    return true;
  }
};
} // namespace zeph
