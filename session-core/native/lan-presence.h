#pragma once
#include "trust.h"

extern "C" {
void zp_presence_sign(const uint8_t *, const uint8_t *, uint8_t *);
bool zp_presence_verify(const uint8_t *, const uint8_t *, const uint8_t *);
}

namespace zeph::lan {
// A short-lived endpoint signed by the host. Receivers try only identities
// they already know. No host name, long-lived identifier or key on the wire.
using Presence = std::array<uint8_t, 82>;
inline Presence presence(const DeviceKey &key, uint32_t ipv4, uint16_t port,
                         int64_t now) {
  Presence packet{'Z', 'P', 'L', '3', uint8_t(port >> 8), uint8_t(port)};
  for (unsigned i = 0; i < 4; ++i)
    packet[9 - i] = uint8_t(ipv4 >> (i * 8));
  for (unsigned i = 0; i < 8; ++i)
    packet[17 - i] = uint8_t(uint64_t(now) >> (i * 8));
  zp_presence_sign(key.seed.data(), packet.data(), packet.data() + 18);
  return packet;
}
// Return the signed timestamp. A receiver additionally remembers the newest
// valid timestamp so a recorded datagram cannot prolong an online indicator.
inline int64_t verified(const Presence &packet, uint32_t sender,
                        std::string_view identity, int64_t now) {
  if (packet[0] != 'Z' || packet[1] != 'P' || packet[2] != 'L' ||
      packet[3] != '3' || packet[4] < 4 || now <= 0)
    return 0;
  for (unsigned i = 0; i < 4; ++i)
    if (packet[9 - i] != uint8_t(sender >> (i * 8)))
      return 0;
  uint64_t stamp = 0;
  for (unsigned i = 10; i < 18; ++i)
    stamp = (stamp << 8) | packet[i];
  Bytes32 publicKey{};
  if (!stamp || stamp > uint64_t(INT64_MAX) ||
      stamp > uint64_t(now) + 120 || stamp + 120 < uint64_t(now) ||
      !deviceId(identity) ||
      !unhex(identity, publicKey.data(), publicKey.size()) ||
      !zp_presence_verify(publicKey.data(), packet.data(), packet.data() + 18))
    return 0;
  return int64_t(stamp);
}
} // namespace zeph::lan
