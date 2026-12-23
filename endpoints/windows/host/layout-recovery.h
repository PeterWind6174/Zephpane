#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <thread>
#include <utility>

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

// Monotonic time from the first settlement, shared by the session loop,
// the post-disconnect worker and the crash guard. No sleep per window.
struct LayoutRecheck {
  enum class Decision { Wait, Correct, Done, RetryLater };
  unsigned targetDpi{};
  uint64_t next{200};
  bool atTarget{true};
  bool lastAttempt{};
  constexpr Decision observe(uint64_t ms, bool exact, unsigned dpi) {
    if (ms < next)
      return Decision::Wait;
    const bool stable = atTarget && targetDpi && dpi == targetDpi;
    atTarget = targetDpi && dpi == targetDpi;
    if (stable && exact && ms >= 500)
      return Decision::Done;
    if (ms >= 880) {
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
