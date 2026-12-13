#include "window-change.h"
#include <iostream>
#include <vector>

using namespace std::chrono_literals;

int main() {
  using Time = std::chrono::steady_clock::time_point;
  const Time start{1s};
  zeph::WindowChange watch;
  watch.arm(0, 2, start);
  watch.arm(9, 0, start);
  if (watch.poll(start + 20ms, [](auto, auto) { return true; }))
    return 1;
  // Repeated requests for the same mapping cannot postpone the first
  // inspection or turn a slow/size-constrained application into a busy loop.
  for (int delay = 0; delay <= 180; ++delay) {
    watch = {};
    std::vector<int> checked;
    bool requested = false;
    for (int i = 0; i <= 220; ++i) {
      auto now = start + std::chrono::milliseconds(i);
      if (i <= 12)
        watch.arm(9, 5, now);
      if (watch.poll(now, [&](auto id, auto grid) {
            checked.push_back(i);
            return id == 9 && grid == 5 && i >= delay;
          })) {
        if (requested)
          return 2;
        requested = true;
        if (i < 12)
          break;
      }
    }
    std::vector<int> expected;
    for (int t : {6, 18, 42, 90}) {
      expected.push_back(t);
      if (t >= delay)
        break;
    }
    if (checked != expected || requested != (delay <= 90))
      return 3;
  }
  watch = {};
  for (unsigned i = 1; i <= 12; ++i)
    watch.arm(i, 3, start);
  watch.arm(3, 4, start + 5ms);
  int probes = 0;
  bool wrong = false;
  auto changed = [&](auto id, auto grid) {
    ++probes;
    wrong |= id > 8 || grid != (id == 3 ? 4u : 3u);
    return true;
  };
  if (!watch.poll(start + 6ms, changed) || probes != 7 ||
      watch.poll(start + 10ms, changed) || !watch.poll(start + 11ms, changed) ||
      probes != 8 || wrong || watch.poll(start + 20ms, changed))
    return 4;
  watch.arm(10, 2, start + 25ms);
  if (watch.poll(start + 210ms, changed) || probes != 8)
    return 5;
  std::cout << "window mapping change, probe budget and expiry OK\n";
}
