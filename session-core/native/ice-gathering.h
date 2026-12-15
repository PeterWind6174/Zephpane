#pragma once

#include <algorithm>
#include <chrono>

namespace zeph::ice {
// The observer produces local description (L), relay candidate (T or U) and
// gathering complete (G) on the signaling thread. Consume the same queue
// for all three. Reading the peer's current state while processing L can
// jump ahead of T and G, even when they are in the very same polling batch.
class Gathering {
public:
  using Time = std::chrono::steady_clock::time_point;
  enum class Result { Wait, Publish, MissingRelay, MissingLocal };

private:
  Time deadline{};
  bool active{}, initial{}, requireRelay{}, local{}, relay{}, udp{}, complete{};

public:
  void begin(bool first, bool forced, Time until) {
    active = true;
    initial = first;
    requireRelay = first && forced;
    local = relay = udp = complete = false;
    deadline = until;
  }
  bool pending() const { return active; }
  bool due(Time now) const { return active && initial && now >= deadline; }
  Result observe(char event, Time now) {
    if (!active)
      return Result::Wait;
    switch (event) {
    case 'L':
      local = true;
      break;
    case 'U': // a TURN allocation over UDP
      udp = true;
      [[fallthrough]];
    case 'T':
      relay = true;
      break;
    case 'G':
      complete = true;
      break;
    case 'D':
      if (!due(now))
        return Result::Wait;
      active = false;
      if (!local)
        return Result::MissingLocal;
      return requireRelay && !relay ? Result::MissingRelay : Result::Publish;
    default:
      return Result::Wait;
    }
    // The first description carries the candidates, with no later trickle.
    // A usable relay is already a fallback for automatic mode. Do not wait
    // out every unrelated adapter's STUN timeout. Give slower transports a
    // brief chance to join, especially if the first allocation used TCP.
    // Host-only or STUN-only discovery keeps its full budget.
    if (initial && local && relay)
      deadline = std::min(deadline, now + std::chrono::milliseconds(udp ? 240 : 750));
    if (!local || (initial && !complete) || (requireRelay && !relay))
      return Result::Wait;
    active = false;
    return Result::Publish;
  }
};
} // namespace zeph::ice
