#pragma once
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
  virtual ~DataPort() = default;
  // Single consumer. Closing a port at end of grant discards queued traffic.
  virtual bool begin() = 0;
  virtual void end() = 0;
  virtual bool online() const = 0;
  virtual Delivery send(std::span<const uint8_t>) = 0;
  virtual Bytes take(std::chrono::milliseconds timeout = {}) = 0;
};
} // namespace zeph
