#pragma once
#include "identity.h"
#include "port.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
namespace zeph {
struct Frame {
  uint64_t track{};
  int width{}, height{};
  std::vector<uint8_t> bgra;
};
struct Event {
  enum Kind { Pair, Open, Control, Route, Signal, ServiceStatus, Fault } kind;
  std::string text;
};
// Only the fingerprint is available outside the native WebRTC implementation.
// Create the certificate before requesting a signed grant from a service.
class MediaIdentity {
  struct Impl;
  std::shared_ptr<Impl> p;
  friend class Peer;

public:
  MediaIdentity();
  Bytes32 fingerprint() const;
};
enum class RouteMode { Direct, Automatic, Relay };
struct ServiceRoute {
  Bytes32 realm{}, remoteDevice{}, remoteFingerprint{};
  MediaIdentity local;
  RouteMode mode{RouteMode::Direct};
  std::vector<std::string> servers;
  std::string username, password;
  // Local test harness only. Does not disable verification.
  bool allowLoopback{};
};
class Peer {
public:
  Peer(bool host, const std::string &address);
  Peer(bool host, const std::string &address, const DeviceKey &device,
       const Bytes32 &realm = {});
  Peer(bool host, const DeviceKey &device, const ServiceRoute &route);
  // The first offer / answer can be received once from the authenticated
  // external channel. All subsequent negotiation stays inside DTLS.
  bool acceptSignal(const std::string &sdp);
  const std::string &remoteKey() const;
  ~Peer();
  std::vector<Event> poll();
  std::vector<Frame> frames();
  bool send(const std::string &json);
  DataPort &port(Stream);
  bool publish(uint64_t track);
  void repeat(uint64_t track);
  void remove(uint64_t track);
  void push(uint64_t track, int width, int height, const uint8_t *bgra,
            int stride);

private:
  struct Impl;
  std::unique_ptr<Impl> p;
};
} // namespace zeph
