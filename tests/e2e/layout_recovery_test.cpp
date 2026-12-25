#include "layout-recovery.h"
#include <array>
#include <atomic>
#include <future>
#include <iostream>

using namespace std::chrono_literals;
int main() {
  // A delayed driver must leave the session thread free to service pulses.
  LayoutOperation change;
  std::promise<bool> driver;
  auto waitForDriver = driver.get_future();
  if (!change.start([&] { return waitForDriver.get(); }))
    return 30;
  const bool premature = change.ready() || change.start([] { return true; });
  driver.set_value(false);
  if (premature || change.finish() || change.ready())
    return 31;
  if (!change.start([]() -> bool { throw 1; }) || change.finish())
    return 32;
  if (!change.start([] { return true; }) || !change.finish())
    return 33;
  struct Move {
    LayoutSettlement settlement;
    std::optional<bool> result;
    unsigned calls{};
  };
  std::array<Move, 12> batch{};
  unsigned waited = 0;
  auto settle = [&] {
    settleWindowBatch(batch, [&](Move &item, unsigned tick) -> std::optional<bool> {
      ++item.calls;
      if (&item == &batch[1])
        return false;
      if (!item.settlement.observe(true, &item == &batch.back() && tick < 3 ? 192 : 96))
        return std::nullopt;
      return true;
    }, [&](unsigned ms) { waited += ms; });
  };
  settle();
  if (waited != 7 * 12 || batch[0].calls != 5 || batch.back().calls != 8 ||
      !batch[0].result.value_or(false) || batch[1].calls != 1 ||
      batch[1].result != false || !batch.back().result.value_or(false))
    return 34;
  settle();
  if (waited != 7 * 12 || batch[0].calls != 5 || batch[1].calls != 1)
    return 35;
  // 96 to 192 DPI, as measured on a 3024x1890 virtual monitor. Preserve
  // the Explorer frame exactly. Fit oversized Notepad without distortion.
  static_assert(fitVisibleWindow({1035, 833}, {3024, 1818}, {20, 10}, 96, 192) ==
                LayoutExtent{2090, 1676});
  static_assert(fitVisibleWindow({1910, 1018}, {3024, 1818}, {20, 10}, 96, 192) ==
                LayoutExtent{3024, 1611});
  static_assert(fitVisibleWindow({500, 1000}, {3024, 1818}, {20, 10}, 96, 192) ==
                LayoutExtent{924, 1818});
  static_assert(placementNearby({2084, 1673}, {2092, 1677}));
  static_assert(!placementNearby({2234, 1673}, {2092, 1677}));
  static_assert(layoutScaleDrift(525, 420, 1049, 840, 192, 96));
  static_assert(layoutScaleDrift(510, 414, 1028, 829, 96, 192));
  static_assert(layoutScaleDrift(1500, 750, 1000, 500, 144, 96));
  static_assert(!layoutScaleDrift(1190, 829, 1028, 829, 96, 192));
  static_assert(!layoutScaleDrift(1024, 828, 1028, 829, 96, 192));
  // Entering HD: the first sample may itself be the half-size rectangle.
  static_assert(layoutScaleDrift(1028, 829, 2056, 1658, 96, 192));
  LayoutArrival arrival{2000};
  if (arrival.correct(2080, true) || !arrival.correct(2200, true) ||
      arrival.correct(2300, true) || arrival.correct(2500, false) ||
      !arrival.correct(2600, true) || arrival.correct(2650, true))
    return 21;
  LayoutArrival userResize{2000};
  userResize.finished = true;
  if (userResize.correct(2500, true) || LayoutArrival{2000}.correct(3900, true))
    return 22;
  LayoutFollowRetry child;
  child.failed(300);
  if (child.allowed(500) || !child.allowed(550))
    return 14;
  child.failed(550);
  if (child.allowed(1000) || !child.allowed(1200))
    return 15;
  child.failed(1200);
  if (child.allowed(30000))
    return 16;
  // The first 200% -> 100% return can be short by one DPI conversion.
  // No successful settlement was available to arm the usual late check.
  static_assert(layoutScaleDrift(511, 413, 1035, 833, 192, 96));
  static_assert(homeSizeDrift({1032, 832}, {1035, 833}, 192, 96));
  static_assert(homeSizeDrift({511, 413}, {1035, 833}, 192, 96));
  static_assert(!homeSizeDrift({1035, 833}, {1035, 833}, 192, 96));
  static_assert(!homeSizeDrift({1032, 832}, {1035, 833}, 96, 96));
  static_assert(!homeSizeDrift({844, 785}, {1035, 833}, 192, 96));
  uint64_t elapsed = 0;
  auto now = [&] { return elapsed; };
  auto wait = [&](unsigned ms) { elapsed += ms; };
  int rounds = 0;
  auto pending = [&] {
    ++rounds;
    return elapsed >= 500;
  };
  if (!settleDisplayReturn(true, pending, now, wait) || rounds != 3 || elapsed != 500)
    return 19;
  elapsed = 0;
  if (settleDisplayReturn(false, [] { return false; }, now, wait) || elapsed ||
      !settleDisplayReturn(true, [] { return true; }, now, wait) || elapsed)
    return 20;
  auto hung = [&] { elapsed += 1500; return false; };
  if (settleDisplayReturn(true, hung, now, wait) || elapsed != 1500)
    return 21;
  // Two correct reads at the old DPI, then the app's 200% -> 100%
  // suggested half-size. Do not retire the placement journal at either.
  LayoutSettlement restored;
  if (restored.observe(true, 192) || restored.observe(true, 192) ||
      restored.observe(true, 96) || restored.observe(false, 96))
    return 9;
  for (int i = 0; i < 4; ++i)
    if (restored.observe(true, 96))
      return 10;
  if (!restored.observe(true, 96) || restored.observe(true, 0))
    return 11;
  // A successful first pass is followed by an *independent* XAML resize,
  // including one arriving after the first 200ms recheck.
  using Step = LayoutRecheck::Decision;
  LayoutRecheck explorer{96};
  auto bounds = [&](unsigned ms, unsigned w, unsigned h, unsigned dpi) {
    return explorer.observe(ms, w == 511 && h == 413, dpi);
  };
  if (bounds(48, 511, 413, 96) != Step::Wait ||
      bounds(200, 511, 413, 96) != Step::Wait ||
      bounds(500, 249, 236, 96) != Step::Correct ||
      bounds(522, 249, 236, 96) != Step::Wait ||
      bounds(540, 511, 413, 96) != Step::Done)
    return 12;
  LayoutRecheck moving{96};
  if (moving.observe(200, false, 192) != Step::Wait ||
      moving.observe(240, false, 96) != Step::Wait ||
      moving.observe(280, false, 96) != Step::Correct ||
      moving.observe(320, true, 96) != Step::Wait ||
      moving.observe(500, true, 96) != Step::Done ||
      LayoutRecheck{96}.observe(900, false, 0) != Step::RetryLater)
    return 13;
  LayoutRecheck delayed{96};
  if (delayed.observe(1050, false, 96) != Step::Correct ||
      delayed.observe(1090, true, 96) != Step::Done)
    return 17;
  LayoutRecheck constrained{96};
  if (constrained.observe(900, false, 96) != Step::Correct ||
      constrained.observe(940, false, 96) != Step::RetryLater)
    return 18;
  LayoutRecheck lateExplorer{96, 60, false};
  if (lateExplorer.observe(925, false, 96) != Step::Wait ||
      lateExplorer.observe(965, false, 96) != Step::Correct ||
      lateExplorer.observe(1005, true, 96) != Step::Done)
    return 24;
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
