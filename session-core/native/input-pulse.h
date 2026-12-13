#pragma once

#include "policy.h"

namespace zeph {
// A reliable channel can deliver old actions in a burst after a brief stall
// without ICE reporting a disconnect. Only the host clock is used. Never
// extend the lease from receipt time or from a time supplied by the viewer.
class InputPulse {
  struct Probe {
    uint64_t token{}, sent{};
  };
  std::array<Probe, 8> probes{};
  uint64_t serial{}, seen{}, last{}, next{};
  unsigned interval{}, expiry{};

public:
  void begin(bool lan, uint64_t now) {
    interval = lan ? 300 : 500;
    expiry = 5 * interval;
    last = next = now;
    probes = {};
  }
  bool enabled() const { return interval != 0; }

  // Check before draining every batch, and again before each command in a
  // long batch. Expiring both generations prevents an old up/down pair from
  // acquiring a new target after the connection recovers.
  uint64_t poll(ControlGate &gate, uint64_t now) {
    if (!enabled())
      return 0;
    if (!gate.waitingForLink() && (now < last || now - last >= expiry)) {
      gate.holdForLink(true, now);
      probes = {};
      next = now;
    }
    if (now < next)
      return 0;
    next = now + interval;
    ++serial;
    probes[serial % probes.size()] = {serial, now};
    return serial;
  }
  bool echo(ControlGate &gate, uint64_t token, uint64_t now) {
    if (!enabled() || token <= seen)
      return false;
    const Probe &probe = probes[token % probes.size()];
    if (probe.token != token || now < probe.sent ||
        now - probe.sent >= expiry ||
        (!gate.waitingForLink() && (now < last || now - last >= expiry)) ||
        (gate.waitingForLink() && now - probe.sent > 2 * interval))
      return false;
    last = probe.sent;
    seen = token;
    gate.holdForLink(false, now);
    return true;
  }
};
} // namespace zeph
