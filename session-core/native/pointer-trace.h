#pragma once
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace zeph {
// Opt in per process. A line identifies only a single primary-button edge.
// Never log a packet, title, handle, coordinates, typed content or device key.
struct PointerTrace {
  uint64_t epoch{}, source{}, track{}, geometry{}, version{}, gesture{}, op{};
  bool down{};
  static bool enabled() {
    static const bool active = [] {
      const char *value = std::getenv("ZP_TRACE_POINTER");
      return value && std::string_view(value) == "1";
    }();
    return active;
  }
  void record(const char *stage) const {
    if (!gesture || !enabled())
      return;
    using namespace std::chrono;
    const auto us =
        duration_cast<microseconds>(steady_clock::now().time_since_epoch());
    // One write per record. Agent stdout is reserved for its IPC channel.
    std::fprintf(stderr,
                 "pointer_trace=%s edge=%s epoch=%" PRIu64 " source=%" PRIu64
                 " track=%" PRIu64 " geometry=%" PRIu64 " version=%" PRIu64
                 " gesture=%" PRIu64 " op=%" PRIu64 " us=%" PRId64 "\n",
                 stage, down ? "down" : "up", epoch, source, track, geometry,
                 version, gesture, op, int64_t(us.count()));
  }
};
} // namespace zeph
