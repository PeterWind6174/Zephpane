#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>

namespace zeph {
// Per connection, local steady clock only. Distinguish delivery of SCTP
// packets from delivery of ordered messages while a heartbeat is overdue.
// A decoded frame may come from a buffer. Neither signal renews input.
class Reception {
  static constexpr uint64_t quantum = 125;
  std::array<std::atomic<uint64_t>, 64> recent{};

public:
  enum Kind : unsigned { Packet = 1, Picture = 2 };
  static uint64_t now() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
  }
  void note(Kind kind, uint64_t time = now()) {
    const auto tick = time / quantum;
    auto &cell = recent[tick % recent.size()];
    auto old = cell.load(std::memory_order_relaxed);
    // Multiple decode threads can finish concurrently with the network.
    // Do not let a late writer replace newer observations after a wrap.
    while ((old >> 2) <= tick) {
      auto next = ((old >> 2) == tick ? old : tick << 2) | kind;
      if (old == next || cell.compare_exchange_weak(old, next, std::memory_order_relaxed))
        return;
    }
  }
  std::optional<unsigned> during(uint64_t begin, uint64_t end, uint64_t readAt = now()) const {
    if (end > readAt || end <= begin || end - begin < 1000 ||
        readAt / quantum - begin / quantum >= recent.size())
      return {};
    // Exclude both edge buckets and a full guard bucket on either side:
    // packets in the recovery burst must not count as activity in the gap.
    unsigned result = 0;
    for (auto i = begin / quantum + 2; i + 1 < end / quantum; ++i) {
      const auto value = recent[i % recent.size()].load(std::memory_order_relaxed);
      if ((value >> 2) == i)
        result |= unsigned(value & 3);
    }
    return result;
  }
};
} // namespace zeph
