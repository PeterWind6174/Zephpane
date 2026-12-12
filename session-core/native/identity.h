#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

extern "C" {
struct Proof;
bool zp_device_seed(uint8_t *);
bool zp_device_public(const uint8_t *, uint8_t *);
void zp_erase_seed(uint8_t *);
Proof *zp_proof_new(bool, const uint8_t *, const uint8_t *);
void zp_proof_free(Proof *);
bool zp_proof_start(Proof *, const uint8_t *, uint8_t *);
bool zp_proof_sign(Proof *, const uint8_t *, uint8_t *);
bool zp_proof_finish(Proof *, const uint8_t *, uint8_t *, uint8_t *);
}
namespace zeph {
using Bytes32 = std::array<uint8_t, 32>;
using Bytes64 = std::array<uint8_t, 64>;
inline std::string hex(const uint8_t *p, size_t n, bool colons = false) {
  const auto digits = "0123456789ABCDEF";
  std::string result;
  result.reserve(3 * n);
  for (size_t i = 0; i < n; ++i) {
    if (i && colons)
      result += ':';
    result.push_back(digits[p[i] >> 4]);
    result.push_back(digits[p[i] & 15]);
  }
  return result;
}
inline bool unhex(std::string_view input, uint8_t *out, size_t n,
                  bool colons = false) {
  if (!n || input.size() != 2 * n + (colons ? n - 1 : 0))
    return false;
  auto digit = [](char d) {
    if (d >= '0' && d <= '9')
      return d - '0';
    if (d >= 'A' && d <= 'F')
      return d - 'A' + 10;
    if (d >= 'a' && d <= 'f')
      return d - 'a' + 10;
    return -1;
  };
  for (size_t i = 0; i < n; ++i) {
    const auto pos = i * (colons ? 3 : 2);
    const int a = digit(input[pos]), b = digit(input[pos + 1]);
    if (a < 0 || b < 0 || (i && colons && input[pos - 1] != ':'))
      return false;
    out[i] = uint8_t(a * 16 + b);
  }
  return true;
}
struct DeviceKey {
  Bytes32 seed{};
  DeviceKey() {
    if (!zp_device_seed(seed.data()))
      throw std::runtime_error("secure randomness unavailable");
  }
  DeviceKey(const DeviceKey &) = delete;
  DeviceKey &operator=(const DeviceKey &) = delete;
  ~DeviceKey() { zp_erase_seed(seed.data()); }
  std::string publicId() const {
    Bytes32 pk{};
    if (!zp_device_public(seed.data(), pk.data()))
      throw std::runtime_error("invalid device key");
    return hex(pk.data(), pk.size());
  }
};

// Process whole attributes, never substrings of titles, opaque attribute
// values or candidates. MaxBundle requires one certificate across all media.
inline bool certificate(std::string_view sdp, Bytes32 &result) {
  constexpr std::string_view key = "a=fingerprint:sha-256 ";
  bool seen = false;
  while (!sdp.empty()) {
    auto end = sdp.find('\n');
    auto row = sdp.substr(0, end);
    if (row.ends_with('\r'))
      row.remove_suffix(1);
    if (row.starts_with("a=fingerprint:")) {
      Bytes32 current{};
      if (!row.starts_with(key) ||
          !unhex(row.substr(key.size()), current.data(), current.size(),
                 true) ||
          (seen && current != result))
        return false;
      result = current;
      seen = true;
    }
    if (end == sdp.npos)
      break;
    sdp.remove_prefix(end + 1);
  }
  return seen;
}

class Handshake {
  std::unique_ptr<Proof, decltype(&zp_proof_free)> proof{nullptr,
                                                         zp_proof_free};
  const bool host;
  Bytes32 remoteCertificate{};
  std::string key, display;
  enum State { Waiting, Ready, Signed, Authenticated, Aborted } stage = Waiting;

public:
  Handshake(bool host, const DeviceKey &device, const Bytes32 &realm)
      : host(host) {
    proof.reset(zp_proof_new(host, device.seed.data(), realm.data()));
    if (!proof)
      throw std::runtime_error("cannot prepare device proof");
  }
  bool complete() const { return stage == Authenticated; }
  const std::string &peerKey() const { return key; }
  const std::string &pairCode() const { return display; }
  bool sameCertificate(std::string_view sdp) const {
    Bytes32 fp{};
    return complete() && certificate(sdp, fp) && fp == remoteCertificate;
  }
  std::string start(std::string_view local, std::string_view remote) {
    auto before = stage;
    stage = Aborted;
    Bytes32 own{};
    Bytes64 bound{}, hello{};
    if (before != Waiting || !certificate(local, own) ||
        !certificate(remote, remoteCertificate))
      return {};
    std::copy(own.begin(), own.end(), bound.begin() + (host ? 0 : 32));
    std::copy(remoteCertificate.begin(), remoteCertificate.end(),
              bound.begin() + (host ? 32 : 0));
    if (!zp_proof_start(proof.get(), bound.data(), hello.data()))
      return {};
    stage = Ready;
    return "H2" + hex(hello.data(), hello.size());
  }
  bool receive(std::string_view packet, std::string &response) {
    response.clear();
    auto before = stage;
    stage = Aborted;
    Bytes64 value{};
    if (packet.size() != 130 || packet[1] != '2' ||
        !unhex(packet.substr(2), value.data(), value.size()))
      return false;
    if (before == Ready && packet[0] == 'H') {
      Bytes64 signature{};
      if (!zp_proof_sign(proof.get(), value.data(), signature.data()))
        return false;
      response = "V2" + hex(signature.data(), signature.size());
      stage = Signed;
      return true;
    }
    if (before != Signed || packet[0] != 'V')
      return false;
    Bytes32 remote{};
    std::array<uint8_t, 16> code{};
    if (!zp_proof_finish(proof.get(), value.data(), remote.data(), code.data()))
      return false;
    proof.reset();
    key = hex(remote.data(), remote.size());
    display = hex(code.data(), 8, true) + " / " + hex(code.data() + 8, 8, true);
    stage = Authenticated;
    return true;
  }
};
} // namespace zeph
