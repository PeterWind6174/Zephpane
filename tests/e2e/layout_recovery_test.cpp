#include "layout-recovery.h"
#include <atomic>
#include <future>
#include <iostream>

using namespace std::chrono_literals;
int main() {
  std::atomic_int calls{};
  using Clock = std::chrono::steady_clock;
  std::promise<Clock::time_point> recovered;
  auto deadline = recovered.get_future();
  LayoutRecovery jobs;
  if (jobs.pending())
    return 1;
  // A listener can remain idle while recovery runs independently.
  const auto start = Clock::now();
  if (!jobs.schedule(100ms, [&] {
        ++calls;
        recovered.set_value(Clock::now());
      }) ||
      !jobs.pending() || jobs.schedule(1ms, [&] { ++calls; }))
    return 2;
  // A preempted test thread cannot tell us when the worker actually ran.
  if (deadline.wait_for(3s) != std::future_status::ready ||
      deadline.get() - start < 90ms)
    return 3;
  jobs.finish();
  if (jobs.pending() || calls != 1)
    return 4;

  // Trusted re-entry, stop, and stop racing teardown all shorten the
  // wait. Never let a pending action survive into the next session.
  for (int n = 0; n < 90; ++n) {
    if (n % 3 == 0)
      jobs.requestNow();
    if (!jobs.schedule(120s, [&] { ++calls; }))
      return 5;
    if (n % 3 == 1)
      jobs.requestNow();
    jobs.finish();
    if (jobs.pending() || calls != n + 2)
      return 6;
  }
  {
    LayoutRecovery closing;
    if (!closing.schedule(120s, [&] { ++calls; }))
      return 7;
  }
  if (calls != 92)
    return 8;
  std::cout << "layout recovery expired=1 interrupted=90 shutdown=1\n";
  return 0;
}
