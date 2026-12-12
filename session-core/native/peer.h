#pragma once
#include "identity.h"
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
  enum Kind { Pair, Open, Control, Route, Fault } kind;
  std::string text;
};
class Peer {
public:
  Peer(bool host, const std::string &address);
  Peer(bool host, const std::string &address, const DeviceKey &device,
       const Bytes32 &realm = {});
  const std::string &remoteKey() const;
  ~Peer();
  std::vector<Event> poll();
  std::vector<Frame> frames();
  bool send(const std::string &json);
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
