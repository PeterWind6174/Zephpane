#pragma once
#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <set>
#include <string>

class TrayMirror {
public:
  struct Icon {
    std::wstring label, pixels;
    bool fallback{};
    bool operator==(const Icon &) const = default;
  };
  using Items = std::map<std::wstring, Icon>;
  struct Snapshot {
    Items items;
    std::wstring requested;
    bool opened{};
  };
  ~TrayMirror() { reset(); }
  void reset();
  void refresh() { due = {}; }
  bool open(const std::wstring &key);
  bool poll(bool canAct, const std::set<std::wstring> &excluded, Snapshot &snapshot);
  Items published;

private:
  using Clock = std::chrono::steady_clock;
  std::shared_ptr<std::atomic_bool> active;
  std::future<Snapshot> job;
  Clock::time_point due{}, expiry{};
  std::wstring next;
};
