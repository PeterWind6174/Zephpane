#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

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
