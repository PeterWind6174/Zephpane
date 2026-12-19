#pragma once
#include "port.h"
#include <memory>
#include <set>
#include <string_view>

namespace zeph {
using Targets = std::set<uint16_t>;
Targets allowedPorts(std::wstring_view value);
enum class TcpStatus {
  Idle,
  Listening,
  Busy,
  Denied,
  Unreachable,
  Network,
  Limit
};
struct ForwardStats {
  TcpStatus status = TcpStatus::Idle;
  uint16_t local{}, target{};
  unsigned active{};
  uint64_t sent{}, received{}, connections{};
};
class PortSharing {
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  // Temporary assistance always requires a nonempty host-approved list.
  // Only independently authenticated personal sessions can choose individual
  // loopback ports on the viewer. Addresses and reverse listeners are absent.
  PortSharing(DataPort &, bool host, uint32_t rights, Targets targets = {},
              bool personal = false);
  ~PortSharing();
  bool ready() const;
  Targets targets() const;
  bool personal() const;
  bool permits(uint16_t target) const;
  TcpStatus start(uint32_t id, uint16_t local, uint16_t target);
  bool remove(uint32_t id);
  bool poll();
  ForwardStats stats(uint32_t id) const;
  unsigned connections() const;
  void revoke();
};
} // namespace zeph
