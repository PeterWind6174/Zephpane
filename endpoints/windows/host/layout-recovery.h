#pragma once
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

// Exactly one writer owns the placement journal. A slow display driver or a
// batch of XAML windows must not own the control channel while it settles.
// The session thread polls without waiting and reclaims ownership on get().
class LayoutOperation {
  std::future<bool> work;

public:
  template <class Fn> bool start(Fn fn) {
    if (work.valid())
      return false;
    try {
      work = std::async(std::launch::async, std::move(fn));
      return true;
    } catch (...) {
      return false;
    }
  }
  bool ready() const {
    return work.valid() && work.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready;
  }
  bool finish() {
    try {
      return work.valid() && work.get();
    } catch (...) {
      return false;
    }
  }
};

// The first exact samples allow the view to resume. They are not sufficient
// to retire a cross-monitor placement: XAML can resize again much later.
struct LayoutSettlement {
  unsigned dpi{}, consecutive{};
  constexpr bool observe(bool exact, unsigned currentDpi) {
    if (!exact || !currentDpi || currentDpi != dpi)
      consecutive = 0;
    dpi = currentDpi;
    return exact && dpi && ++consecutive >= 5;
  }
};

// Window operations are asynchronous. Sample the whole group on the same
// tick, without parallel writers or a separate sleep for each open window.
// A missing result means a pending move. A failed one stays in the journal.
template <class Batch, class Sample, class Wait>
void settleWindowBatch(Batch &batch, Sample sample, Wait wait) {
  for (unsigned tick = 0; tick < 28; ++tick) {
    bool pending = false;
    for (auto &item : batch) {
      if (item.result.has_value())
        continue;
      item.result = sample(item, tick);
      pending |= !item.result.has_value();
    }
    if (!pending || tick == 27)
      return;
    wait(12u);
  }
}

// A display rollback can leave Explorer's UI thread busy before even the
// first exact sample. Retry only the remaining records, once per batch, on
// the same desktop. The 200/500 ms post-success checks are independent.
template <class Attempt, class Now, class Wait>
bool settleDisplayReturn(bool changed, Attempt attempt, Now now, Wait wait) {
  const auto start = now();
  if (attempt())
    return true;
  if (!changed)
    return false;
  for (const auto due : {200u, 500u}) {
    const auto elapsed = now() - start;
    if (elapsed >= 1400)
      break;
    if (elapsed < due)
      wait(static_cast<unsigned>(due - elapsed));
    if (now() - start >= 1400)
      break;
    if (attempt())
      return true;
  }
  return false;
}

// A dialog's first catalog entry can arrive before its real frame and DPI.
// Give the same HWND a bounded retry instead of blacklisting it for a session.
struct LayoutFollowRetry {
  uint64_t next{};
  unsigned attempts{};
  constexpr bool allowed(uint64_t now) const { return attempts < 3 && now >= next; }
  constexpr void failed(uint64_t now) { next = now + (++attempts == 1 ? 240 : 650); }
};

// WGC captures DWM's visible frame. SetWindowPos takes the full window
// including invisible sizing borders, which do not scale as ordinary content.
// Bound both axes by a single factor so a wide window never becomes taller.
struct LayoutExtent {
  int w{}, h{};
  constexpr bool operator==(const LayoutExtent &) const = default;
};
constexpr LayoutExtent fitVisibleWindow(LayoutExtent source, LayoutExtent space,
                                        LayoutExtent border, unsigned from, unsigned to) {
  if (source.w <= 0 || source.h <= 0 || border.w < 0 || border.h < 0 ||
      space.w <= border.w || space.h <= border.h || !from || !to)
    return {};
  const double k = std::min({double(to) / from,
                             double(space.w - border.w) / source.w,
                             double(space.h - border.h) / source.h});
  return {std::max(1, int(source.w * k + .5)) + border.w,
          std::max(1, int(source.h * k + .5)) + border.h};
}

// Explorer may change its invisible sizing borders by a few physical
// pixels as composition catches up. Large differences belong to the app.
constexpr bool placementNearby(LayoutExtent actual, LayoutExtent target) {
  return actual.w > 0 && actual.h > 0 && target.w > 0 && target.h > 0 &&
         actual.w >= target.w - 16 && actual.w <= target.w + 16 &&
         actual.h >= target.h - 16 && actual.h <= target.h + 16;
}

// Detect one extra automatic DPI conversion on *both* axes. Small changes
// from an application's own content grid must not trigger a second resize.
constexpr bool layoutScaleDrift(int width, int height, int expectedW, int expectedH,
                                unsigned from, unsigned to) {
  if (!from || !to || from == to || width < 1 || height < 1 || expectedW < 1 || expectedH < 1)
    return false;
  const auto nearScale = [](int current, int expected, unsigned a, unsigned b) {
    const auto error = int64_t(current) * b - int64_t(expected) * a;
    return (error < 0 ? -error : error) <= 16 * int64_t(b);
  };
  const auto scaled = [&](unsigned a, unsigned b) {
    return nearScale(width, expectedW, a, b) && nearScale(height, expectedH, a, b);
  };
  return !scaled(1, 1) && (scaled(from, to) || scaled(to, from));
}

// Only for a window already on its home monitor during explicit restoration.
// A near match is eligible for correction, never a successful size check.
// A move without a size change and an app choosing a new grid stay distinct.
constexpr bool homeSizeDrift(LayoutExtent actual, LayoutExtent saved,
                             unsigned from, unsigned to) {
  if (!from || !to || from == to || actual == saved)
    return false;
  return placementNearby(actual, saved) ||
         layoutScaleDrift(actual.w, actual.h, saved.w, saved.h, from, to);
}

// The first rectangle returned by a cross-DPI move can still be the small
// staging rectangle. Never use it as the reference for later drift checks.
struct LayoutArrival {
  uint64_t began{};
  unsigned attempts{};
  bool finished{};
  constexpr bool correct(uint64_t now, bool drift) {
    if (finished || now < began || now - began > 1600 || attempts >= 2)
      return false;
    if (!drift || now - began < (attempts ? 500u : 160u))
      return false;
    ++attempts;
    return true;
  }
};

// Monotonic time from the first settlement, shared by the session loop,
// the post-disconnect worker and the crash guard. No sleep per window.
struct LayoutRecheck {
  enum class Decision { Wait, Correct, Done, RetryLater };
  unsigned targetDpi{};
  uint64_t next{200};
  bool atTarget{true};
  bool lastAttempt{};
  bool lateSample{};
  constexpr Decision observe(uint64_t ms, bool exact, unsigned dpi) {
    if (ms < next)
      return Decision::Wait;
    const bool stable = atTarget && targetDpi && dpi == targetDpi;
    atTarget = targetDpi && dpi == targetDpi;
    if (stable && exact && ms >= 500)
      return Decision::Done;
    if (ms >= 880) {
      // A slow batch may not expose the home DPI until this first late
      // poll. Verify it twice before writing, with at most one extra poll.
      if (!stable && atTarget && !lastAttempt && !lateSample) {
        lateSample = true;
        next = ms + 40;
        return Decision::Wait;
      }
      // Returning several unresponsive neighbours can consume the entire
      // grace before this HWND is polled. Give a settled app one last write
      // and verify it once, even if the first callback itself was late.
      if (!stable || lastAttempt)
        return Decision::RetryLater;
      lastAttempt = true;
    }
    next = stable && exact ? 500 : ms + 40;
    return stable && !exact ? Decision::Correct : Decision::Wait;
  }
};

// Owned by the logged-in workspace, not by any connection. Only the
// sequential host workers arm and finish a job. Local UI can shorten the
// wait without blocking its event loop. One job owns the placement journal
// until joined; merely listening for another peer must not end the grace.
class LayoutRecovery {
  std::mutex lock;
  std::condition_variable wake;
  bool now{};
  std::thread worker;

public:
  LayoutRecovery() = default;
  LayoutRecovery(const LayoutRecovery &) = delete;
  LayoutRecovery &operator=(const LayoutRecovery &) = delete;
  ~LayoutRecovery() { finish(); }

  bool pending() const { return worker.joinable(); }
  void requestNow() {
    {
      std::lock_guard guard(lock);
      now = true;
    }
    wake.notify_all();
  }
  void finish() {
    if (pending()) {
      requestNow();
      worker.join();
    }
    std::lock_guard guard(lock);
    now = false;
  }
  template <typename Restore>
  bool schedule(std::chrono::milliseconds delay, Restore restore) {
    if (pending())
      return false;
    try {
      worker = std::thread([this, delay, restore = std::move(restore)] {
        std::unique_lock guard(lock);
        wake.wait_for(guard, delay, [this] { return now; });
        guard.unlock();
        restore();
      });
      return true;
    } catch (...) {
      // The caller still owns the journal and can restore synchronously.
      return false;
    }
  }
};
