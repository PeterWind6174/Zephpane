#pragma once
#include "identity.h"

extern "C" {
bool zp_route_card_sign(const uint8_t *, const uint8_t *, uint8_t *);
bool zp_route_card_verify(const uint8_t *, const uint8_t *, const uint8_t *);
}

namespace zeph::card {
// No IP, hostname, global identifier, private key or LAN public key is
// transmitted. A viewer can recognize only a key it has already paired.
inline std::string sign(const DeviceKey &lan, std::string_view binding) {
  Bytes32 pair{};
  Bytes64 signature{};
  if (!unhex(binding, pair.data(), pair.size()) ||
      !zp_route_card_sign(lan.seed.data(), pair.data(), signature.data()))
    return {};
  return hex(signature.data(), signature.size());
}
inline bool matches(std::string_view lanKey, std::string_view binding,
                    std::string_view evidence) {
  Bytes32 pk{}, pair{};
  Bytes64 signature{};
  return unhex(lanKey, pk.data(), pk.size()) &&
         unhex(binding, pair.data(), pair.size()) &&
         unhex(evidence, signature.data(), signature.size()) &&
         zp_route_card_verify(pk.data(), pair.data(), signature.data());
}
} // namespace zeph::card
