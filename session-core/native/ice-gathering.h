#pragma once

#include <algorithm>
#include <chrono>

namespace zeph::ice {
// The observer produces local description (L), relay candidate (T) and
// gathering complete (G) on the signaling thread. Consume the same queue
// for all three. Reading the peer's current state while processing L can
// jump ahead of T and G, even when they are in the very same polling batch.
class Gathering {
public:
  using Time = std::chrono::steady_clock::time_point;
  enum class Result { Wait, Publish, MissingRelay, MissingLocal };

private:
  Time deadline{};
  bool active{}, initial{}, requireRelay{}, local{}, relay{}, complete{};

public:
  void begin(bool first, bool forced, Time until) {
    active = true;
    initial = first;
    requireRelay = first && forced;
    local = relay = complete = false;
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
    case 'T':
      if (!relay && requireRelay)
        deadline = std::min(deadline, now + std::chrono::milliseconds(750));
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
    if (!local || (initial && !complete) || (requireRelay && !relay))
      return Result::Wait;
    active = false;
    return Result::Publish;
  }
};
} // namespace zeph::ice
