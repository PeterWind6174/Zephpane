#include "catalog-budget.h"
#include <iostream>

int main() {
  static_assert(zeph::CatalogBudget::initialRows(false, true, 0) == 12);
  static_assert(zeph::CatalogBudget::initialRows(false, false, 16384) == 0);
  static_assert(zeph::CatalogBudget::initialRows(true, false, 0) > 36);
  using namespace std::chrono_literals;
  using Time = std::chrono::steady_clock::time_point;
  const auto t = Time{} + 1min;
  zeph::CatalogBudget budget;
  auto drain = [&](Time now, bool running = false) {
    unsigned sent{};
    while (budget.take(now, running))
      ++sent;
    return sent;
  };
  budget.begin(t, false, true, 0, false);
  if (drain(t) || drain(t, true) != 2)
    return 1;
  budget.begin(t + 50ms, false, true, 0, false);
  if (drain(t + 50ms, true))
    return 2;
  budget.begin(t + 200ms, false, true, 0, false);
  if (drain(t + 200ms) || drain(t + 200ms, true) != 2)
    return 3;
  budget.begin(t + 2s, false, true, 16384, false);
  if (drain(t + 2s, true))
    return 4;
  budget.begin(t + 4s, false, true, 0, true);
  if (drain(t + 4s, true))
    return 5;
  budget.begin(t + 1min, false, true, 0, false);
  if (drain(t + 1min) != 2)
    return 6;
  // A route upgrade does not retain the slow-start interval. Switching
  // back must not spend unused LAN credit on a narrower connection.
  budget.begin(t + 61s, true, false, 0, false);
  if (!budget.take(t + 61s, false))
    return 7;
  budget.begin(t + 61s, false, true, 0, false);
  if (drain(t + 61s) || drain(t + 61s, true) != 2)
    return 8;
  budget.begin(t + 62s, false, false, 0, false);
  if (drain(t + 62s, true) != 6)
    return 9;
  budget = {};
  budget.begin(t, false, true, 0, false);
  if (drain(t))
    return 10;
  for (bool local : {false, true}) {
    budget = {};
    unsigned count{};
    for (int i = 0; i < 120; ++i) {
      const auto now = t + i * 200ms;
      budget.begin(now, local, !local, 0, false);
      count += drain(now);
      if (count >= 195) {
        std::cout << "lan=" << local << " ticks=" << i + 1 << "\n";
        break;
      }
    }
    if (count < 195)
      return 11;
  }
}
