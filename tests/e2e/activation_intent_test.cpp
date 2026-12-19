#include "ActivationIntent.h"
#include <cstdio>
#include <initializer_list>

using Intent = zeph::ActivationIntent;
constexpr Intent::Target a{1, 7, 11}, b{2, 7, 12};

static bool delayed(int delay, bool timerFirst) {
  Intent wake;
  wake.begin(a, 13, false);
  int receipts = 0;
  auto observe = [&](bool active) {
    const auto op = wake.observe(a, active, active);
    if (op == 13)
      ++receipts;
  };
  if (delay > 160 || (delay == 160 && timerFirst)) {
    observe(false);
    if (!wake.pending(13) || !wake.waiting() || receipts)
      return false;
  }
  if (!wake.consumeActivation())
    return false; // would reissue activate from applicationDidBecomeActive
  observe(true);
  observe(true);
  return receipts == 1 && !wake.waiting() && !wake.consumeActivation();
}
int main() {
  for (int delay : {0, 159, 160, 161, 300, 5000})
    if (!delayed(delay, false) || !delayed(delay, true))
      return 1;
  Intent wake;
  // Key change arrives before the active notification, or the other way round.
  wake.begin(a, 13, false);
  if (wake.observe(a, true, false) || wake.observe(b, true, true) ||
      wake.observe(a, true, true) != 13 || !wake.consumeActivation() ||
      wake.observe(a, true, true))
    return 2;
  wake.begin(a, 14, false);
  if (!wake.consumeActivation() || wake.observe(a, false, true) ||
      wake.observe(a, true, true) != 14)
    return 3;
  // Denial never creates a success, blocks a later selection, or retries.
  wake.begin(a, 15, false);
  if (wake.observe(a, false, false))
    return 4;
  wake.begin(b, 16, false);
  if (wake.pending(15) || wake.observe(a, true, true) ||
      !wake.consumeActivation() || wake.observe(b, true, true) != 16)
    return 5;
  // Explicit clicks and menu picks take priority, including on the same item.
  for (const auto target : {a, b}) {
    wake.begin(a, 17, false);
    wake.select(target, false);
    if (wake.pending(17) || !wake.consumeActivation() ||
        wake.observe(a, true, true))
      return 6;
    wake.select(target, true);
    if (wake.waiting() || wake.consumeActivation())
      return 7;
  }
  for (const auto replacement : {Intent::Target{1, 8, 11}, Intent::Target{1, 7, 15}}) {
    wake.begin(a, 18, false);
    wake.invalidate(b);
    if (!wake.pending(18))
      return 8;
    wake.invalidate(replacement);
    if (wake.pending(18) || wake.waiting() || wake.observe(a, true, true))
      return 9;
  }
  wake.begin(a, -1, true);
  if (wake.waiting() || wake.observe(a, true, true) != -1)
    return 10;
  wake.begin(a, 19, false);
  wake.cancel();
  if (wake.concerns(a.id) || wake.pending(19) || wake.consumeActivation())
    return 11;
  std::puts("activation: timer order, delayed callback, denial, reselect, replacement, cancel OK");
}
