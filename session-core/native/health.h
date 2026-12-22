#pragma once
#include <atomic>
#include <memory>

namespace zeph::health {
// Only these coarse states may travel over an authenticated personal
// session. Never send a program path, address, process ID or firewall list.
enum Bit : unsigned {
  Complete = 1, Profiles = 2, Private = 4, Public = 8, Domain = 16,
  Rules = 32, Tcp = 64, Udp = 128, ServiceKnown = 256, Installed = 512,
  ServiceRunning = 1024, BridgeKnown = 2048, HelperPresent = 4096
};
using Inspection = std::shared_ptr<std::atomic<unsigned>>;
#ifdef _WIN32
Inspection inspectWindows();
#endif
} // namespace zeph::health
