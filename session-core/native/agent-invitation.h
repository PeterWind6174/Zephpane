#pragma once

#include "trust.h"

namespace zeph {
// A short-lived handoff of one already approved desktop. Never serialized
// into LocalTrust, and never accepted as a normal human quick-entry grant.
constexpr uint32_t agentMinimum = Fusion | Inspect | Background | AgentConnect;
constexpr uint32_t agentSession(bool input, bool capture) {
  return agentMinimum | (input ? (Input | Automate) : 0u) |
         (capture ? uint32_t(CaptureWindow) : 0u);
}
constexpr bool validAgentSession(uint32_t bits) {
  return bits == agentSession(bits & Automate, bits & CaptureWindow);
}

class AgentInvitation {
  bool account{};
  std::string target, secret;
  LocalGrant original;
  uint64_t started{};
  int64_t created{};
  uint32_t mask{};

public:
  static constexpr int seconds = 15 * 60;
  bool live(uint64_t tick, int64_t now) const {
    return mask && tick >= started && tick - started < 1000u * seconds &&
           now >= created && now - created < seconds && original.valid(now);
  }
  bool offer(bool service, const std::string &id, const std::string &nonce,
             LocalGrant grant, uint32_t approved, uint32_t requested,
             uint64_t tick, int64_t now) {
    if (!deviceId(id) || !deviceId(nonce) || nonce == id ||
        !grant.valid(now) || !validAgentSession(requested) ||
        !granted(approved, requested) ||
        !granted(grant.rights, requested & ~agentRights))
      return false;
    account = service;
    target = id;
    secret = nonce;
    original = grant;
    mask = requested;
    started = tick;
    created = now;
    return true;
  }
  bool matches(bool service, const std::string &id, LocalGrant grant,
               uint32_t requested, uint64_t tick, int64_t now) const {
    return !secret.empty() && live(tick, now) && service == account && target == id &&
           original == grant && requested == mask;
  }
  bool consume(bool service, const std::string &id, const std::string &nonce,
               LocalGrant grant, uint32_t requested, uint64_t tick,
               int64_t now) {
    if (!matches(service, id, grant, requested, tick, now) || secret.empty() ||
        nonce.size() != secret.size())
      return false;
    unsigned different = 0;
    for (size_t i = 0; i < secret.size(); ++i)
      different |= unsigned(secret[i] ^ nonce[i]);
    if (different)
      return false;
    secret.clear();
    return true;
  }
};
} // namespace zeph
