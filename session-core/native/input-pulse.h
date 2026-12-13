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
  uint64_t confirmed() const { return seen; }
  unsigned timeoutMs() const { return expiry; }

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

// The viewer can lose all incoming traffic and never see the host pause
// notification. Count a round trip from the time this viewer first received
// a probe. The host confirms the echo on a later probe. No clock sync, extra
// packets, or changes to the host's authority are needed.
class ViewerPulse {
public:
  // Local monotonic aggregates only. A quiet return channel can trigger a
  // timeout even while probes continue to arrive at the normal interval.
  struct Stats {
    uint64_t timeouts{}, recovered{}, lastHoldMs{}, longestHoldMs{}, maxGapMs{};
  };

private:
  struct Receipt {
    uint64_t token{}, received{};
  };
  std::array<Receipt, 8> receipts{};
  uint64_t latest{}, verified{}, last{};
  unsigned expiry{};
  bool held{};
  uint64_t previousProbe{}, heldSince{};
  Stats summary{};

public:
  const Stats &stats() const { return summary; }
  bool enabled() const { return expiry != 0; }
  bool waiting() const { return held; }
  bool overdue(uint64_t now) const {
    return held || (expiry && (now < last || now - last >= expiry));
  }
  void poll(uint64_t now) {
    if (!held && overdue(now)) {
      held = true;
      heldSince = now;
      ++summary.timeouts;
      receipts = {};
    }
  }
  void observe(uint64_t now, uint64_t token, uint64_t confirmed,
               unsigned timeoutMs) {
    poll(now);
    // Older hosts send just the token. Keep echoing it, but don't wait
    // for an acknowledgement they cannot send.
    if (token <= latest || confirmed >= token ||
        (timeoutMs != 1500 && timeoutMs != 2500))
      return;
    if (!expiry) {
      expiry = timeoutMs;
      last = now;
    } else if (now >= previousProbe) {
      summary.maxGapMs = std::max(summary.maxGapMs, now - previousProbe);
    }
    previousProbe = now;
    const auto &receipt = receipts[confirmed % receipts.size()];
    if (confirmed > verified && receipt.token == confirmed &&
        now >= receipt.received && now - receipt.received < expiry) {
      verified = confirmed;
      last = receipt.received;
      if (held) {
        ++summary.recovered;
        summary.lastHoldMs = now >= heldSince ? now - heldSince : 0;
        summary.longestHoldMs =
            std::max(summary.longestHoldMs, summary.lastHoldMs);
      }
      held = false;
    }
    latest = token;
    receipts[token % receipts.size()] = {token, now};
  }
};
} // namespace zeph
