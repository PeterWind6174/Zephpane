#include "policy.h"
#include "video-policy.h"
#include <iostream>

int main() {
  using namespace zeph;
  for (uint32_t i = 0; i <= knownRights; ++i) {
    uint32_t safe = sanitize(i);
    if ((safe & ~i) || sanitize(safe) != safe ||
        (granted(safe, Automate) && !granted(i, Input | Inspect)) ||
        (granted(safe, Layout) && !granted(i, Fusion | Input)) ||
        (granted(safe, CaptureWindow) && !granted(i, Inspect)))
      return 1;
  }
  using enum CodecChoice;
  static_assert(preferAvc(Automatic, 1920, 1080, true, false, 0));
  static_assert(!preferAvc(Automatic, 1920, 1080, false, false, 0));
  static_assert(!preferAvc(Automatic, 1024, 768, true, false, 0));
  static_assert(!preferAvc(PreferHardware, 1921, 1080, true, false, 0));
  static_assert(preferAvc(PreferHardware, 1232, 812, false, false, 1));
  static_assert(!preferAvc(PreferHardware, 5120, 2880, true, false, 0));
  static_assert(!preferAvc(PreferHardware, 1920, 1080, true, false, 2));
  static_assert(!preferAvc(Automatic, 1920, 1080, true, true, 0));
  static_assert(!preferAvc(Software, 1920, 1080, true, false, 0));
  ControlGate g;
  auto v = g.version();
  if (!g.accepts(v) || g.activity(30, false, 4) || g.activity(300, false, 4) ||
      !g.activity(321, false, 4) || g.accepts(v) || g.tick(3320))
    return 2;
  auto paused = g.version();
  if (!g.tick(3321) || g.accepts(v) || g.accepts(paused) ||
      !g.accepts(g.version()))
    return 3;
  if (!g.activity(3400, true) || g.activity(5000, true) || g.tick(6400) ||
      g.pause(true, 7300) || !g.explicitPause() || g.tick(1000000) ||
      !g.paused() || !g.pause(false, 1000000))
    return 4;
  g.human(1000001);
  if (g.agentMayWrite(1003000) || !g.agentMayWrite(1003001))
    return 5;
  std::cout << "All grant subsets, local priority, stale input, cooldown and "
               "explicit pause OK\n";
}
