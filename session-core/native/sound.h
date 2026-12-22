#pragma once
#include "port.h"
#include <array>
#include <functional>
#include <memory>
namespace zeph {
// 20 ms of 48 kHz stereo PCM per Opus packet. The subscription token is
// the viewer's monotonic control operation, never a PID or native handle.
bool audioAllowed(uint32_t rights, bool fusion, bool system, uint64_t source,
                  bool visible, bool personalSystem = false);
using Stereo = std::array<int16_t, 1920>;
struct SoundStats {
  uint64_t frames{}, bytes{}, skipped{};
};
class SoundBus {
  struct State;
  std::unique_ptr<State> p;

public:
  using Play = std::function<void(uint64_t, const Stereo &)>;
  SoundBus(DataPort &, bool host, uint32_t rights);
  ~SoundBus();
  bool add(uint64_t token, bool lowBandwidth = false);
  bool remove(uint64_t token);
  bool push(uint64_t token, const Stereo &samples);
  bool poll(const Play &play);
  SoundStats stats(uint64_t token) const;
  void revoke();
};
} // namespace zeph
