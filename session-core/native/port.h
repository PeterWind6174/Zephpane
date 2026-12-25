#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <span>
#include <vector>

namespace zeph {
// Independent binary SCTP streams. A peer cannot select an endpoint capability
// by opening an in-band channel. The authorized endpoint enables each worker.
// Append streams to preserve negotiated channel IDs with older clients.
enum class Stream : uint8_t { Files, Clipboard, Audio, Tunnel, Detail, Artwork, Count };
enum class Delivery { Queued, Busy, Closed };
using Bytes = std::vector<uint8_t>;
class DataPort {
public:
  static constexpr size_t maxPacket = 16 * 1024;
  // Flush earlier when a file transfer shares SCTP with live input. Smaller
  // blocks are already legal on the wire; the receiving limit never changes.
  struct Burst {
    size_t packet = maxPacket;
    unsigned blocks = 20;
    size_t buffered = 256 * 1024;
  };
  static constexpr Burst inputBurst(bool local) {
    return local ? Burst{maxPacket, 10, 96 * 1024}
                 : Burst{maxPacket / 2, 6, 32 * 1024};
  }
  virtual Burst fileBurst() const { return {}; }
  virtual ~DataPort() = default;
  // Single consumer. Closing a port at end of grant discards queued traffic.
  virtual bool begin() = 0;
  virtual void end() = 0;
  virtual bool online() const = 0;
  virtual Delivery send(std::span<const uint8_t>) = 0;
  virtual Bytes take(std::chrono::milliseconds timeout = {}) = 0;
};

// The last block of each burst already has an application acknowledgement.
// Bound the amount of data ahead of input on a busy link, allowing for the
// initial round trip. No extra traffic, changes to SCTP, or wire negotiation.
class FileWindow {
  unsigned blocks = 8;
  unsigned base;

public:
  explicit FileWindow(std::chrono::milliseconds first)
      : base(static_cast<unsigned>(std::clamp<int64_t>(first.count(), 0, 250))) {}
  unsigned limit(DataPort::Burst budget) const {
    return std::min(blocks, budget.blocks);
  }
  void confirmed(unsigned sent, std::chrono::milliseconds elapsed) {
    const auto ms = std::clamp<int64_t>(elapsed.count(), 0, 60000);
    // A receiver reopening a partial file may have spent time validating
    // blocks before its first answer. A faster later round lowers the bound.
    base = std::min(base, static_cast<unsigned>(ms));
    const auto target = std::max(60u, 2 * base + 32);
    if (ms > target + target / 3)
      blocks = std::max(2u, std::min(sent, blocks) * 2 / 3);
    else if (ms < target * 3 / 4 && sent >= blocks)
      blocks = std::min(DataPort::Burst{}.blocks, blocks + 2);
  }
};
} // namespace zeph
