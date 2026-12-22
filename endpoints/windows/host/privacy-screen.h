#pragma once
#include <atomic>
#include <cstdint>
#include <thread>

// Never persisted. A live, explicitly requested session must continue to
// renew the lease. The local shortcut works even when the RTC worker stalls.
class PrivacyScreen {
  std::thread thread;
  std::atomic<uint64_t> renewed{};
  std::atomic<bool> visible{};
  void *stopEvent{};

public:
  enum class Result { Started, Unsupported, HotkeyBusy, NoScreen, Failed };
  static constexpr bool validLease(bool ordinaryDesktop, uint64_t renewed, uint64_t now) {
    return ordinaryDesktop && now >= renewed && now - renewed < 2000;
  }
  PrivacyScreen() = default;
  PrivacyScreen(const PrivacyScreen &) = delete;
  ~PrivacyScreen();
  bool active() const { return visible.load(); }
  bool pending() const { return thread.joinable(); }
  Result start();
  void stop();
  bool poll(bool authorized);
};
