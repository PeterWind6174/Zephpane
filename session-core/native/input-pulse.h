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
  uint64_t serial{}, seen{}, last{}, next{}, previousSend{}, sendGap{};
  unsigned interval{}, expiry{};
  bool interrupted{};

public:
  void begin(bool lan, uint64_t now) {
    interrupted = false;
    interval = lan ? 300 : 500;
    expiry = 5 * interval;
    last = next = now;
    previousSend = sendGap = 0;
    probes = {};
  }
  bool enabled() const { return interval != 0; }
  // Invalidate even a very recent echo on both edges of an ICE interruption.
  // Rejoining does not itself release the gate. Only a new round trip can.
  void transport(ControlGate &gate, bool down, uint64_t now) {
    if (!enabled())
      return;
    interrupted = down;
    probes = {};
    next = now;
    gate.holdForLink(true, now);
  }
  uint64_t confirmed() const { return seen; }
  uint64_t sendGapMs() const { return sendGap; }
  unsigned timeoutMs() const { return expiry; }

  // Check before draining every batch, and again before each command in a
  // long batch. Expiring both generations prevents an old up/down pair from
  // acquiring a new target after the connection recovers.
  uint64_t poll(ControlGate &gate, uint64_t now) {
    if (!enabled() || interrupted)
      return 0;
    if (!gate.waitingForLink() && (now < last || now - last >= expiry)) {
      gate.holdForLink(true, now);
      probes = {};
      next = now;
    }
    if (now < next)
      return 0;
    sendGap = previousSend && now >= previousSend ? now - previousSend : 0;
    previousSend = now;
    next = now + interval;
    ++serial;
    probes[serial % probes.size()] = {serial, now};
    return serial;
  }
  bool echo(ControlGate &gate, uint64_t token, uint64_t now) {
    if (!enabled() || interrupted || token <= seen)
      return false;
    const Probe &probe = probes[token % probes.size()];
    if (probe.token != token || now < probe.sent ||
        now - probe.sent >= expiry ||
        (!gate.waitingForLink() && (now < last || now - last >= expiry)) ||
        (gate.waitingForLink() && now - probe.sent > 2 * interval))
      return false;
    last = probe.sent;
    seen = token;
    // After an interruption the host may still have sent on schedule.
    // Confirm a fresh round trip early, just as after a display change.
    // The input lease still starts at send time. A late echo, a replay,
    // or the short follow-up itself cannot trigger another fast probe.
    if (token == serial && (gate.waitingForLink() || sendGap >= 2 * interval) &&
        now - probe.sent < interval)
      next = probe.sent + interval / 4;
    gate.holdForLink(false, now);
    return true;
  }
};

// A candidate is valid for a single short network pause. A user event can
// happen while the gate is already frozen, without a second version change.
// Compare its serial as well, including on the final recovery edge.
struct LinkContinuity {
  uint64_t since{}, activity{};
  uint32_t held{};
  bool begin(const ControlGate &gate, uint64_t now) {
    *this = {};
    if (!gate.waitingForLink() || gate.explicitPause() || gate.localHold())
      return false;
    since = now;
    held = gate.version();
    activity = gate.activitySerial();
    return true;
  }
  bool matches(const ControlGate &gate, uint64_t now) const {
    uint32_t next = held + 1;
    if (!next)
      ++next;
    return held && now >= since && now - since <= 10000 &&
           !gate.explicitPause() && !gate.localHold() &&
           gate.activitySerial() == activity &&
           (gate.waitingForLink() ? gate.version() == held : gate.accepts(next));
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
    uint64_t interruptions{}, quietProbes{}, quietAcks{};
    // Three observations of the same pair of probes. All are differences
    // on one clock, never a claimed one-way network latency or an input grant.
    uint64_t sendGapMs{}, arrivalGapMs{}, dispatchMs{}, bunchedProbes{};
  };

private:
  struct Receipt {
    uint64_t token{}, received{};
  };
  std::array<Receipt, 8> receipts{};
  uint64_t latest{}, verified{}, last{};
  unsigned expiry{};
  bool held{}, interrupted{};
  uint64_t previousProbe{}, previousArrival{}, heldSince{}, rejoinedAt{}, firstReturn{};
  uint64_t burstStart{};
  Stats summary{};

public:
  const Stats &stats() const { return summary; }
  bool enabled() const { return expiry != 0; }
  bool waiting() const { return held; }
  // ICE can stay up while a remote capture call stalls the control loop.
  // Never renew the input lease from this timer. Host-to-viewer probes
  // alone cannot prove the reverse path works. Give the first returning
  // probe a full echo window, without restarting that grace on every probe.
  bool silent(uint64_t now) const {
    const auto since = std::max(heldSince, rejoinedAt);
    return enabled() && held && !interrupted && latest && now >= since &&
           now - since >= 8000 &&
           (!firstReturn || (now >= firstReturn && now - firstReturn >= expiry));
  }
  bool overdue(uint64_t now) const {
    return held || (expiry && (now < last || now - last >= expiry));
  }
  void transport(bool down, uint64_t now) {
    interrupted = down;
    burstStart = 0;
    firstReturn = 0;
    if (!down)
      rejoinedAt = now;
    receipts = {};
    if (down)
      poll(now);
    else if (!enabled() && held)
      recovered(now); // View-only sessions have no input lease to restore.
  }
  void poll(uint64_t now) {
    if (!held && (interrupted || overdue(now))) {
      held = true;
      heldSince = now;
      firstReturn = 0;
      ++summary.timeouts;
      // Classify the observation at the start of the hold, not the cause.
      // Two probe periods leave room for a slightly late heartbeat.
      if (interrupted)
        ++summary.interruptions;
      else if (previousProbe && now >= previousProbe && now - previousProbe <= expiry * 2 / 5)
        ++summary.quietAcks;
      else
        ++summary.quietProbes;
      receipts = {};
    }
  }
private:
  void recovered(uint64_t now) {
    ++summary.recovered;
    summary.lastHoldMs = now >= heldSince ? now - heldSince : 0;
    summary.longestHoldMs = std::max(summary.longestHoldMs, summary.lastHoldMs);
    held = false;
  }

public:
  void observe(uint64_t now, uint64_t token, uint64_t confirmed,
               unsigned timeoutMs, uint64_t sendGap = 0, uint64_t arrival = 0) {
    poll(now);
    // Older hosts send just the token. Keep echoing it, but don't wait
    // for an acknowledgement they cannot send.
    if (interrupted || token <= latest || confirmed >= token ||
        (timeoutMs != 1500 && timeoutMs != 2500))
      return;
    if (!expiry) {
      expiry = timeoutMs;
      last = now;
    } else if (now >= previousProbe && now - previousProbe > summary.maxGapMs) {
      summary.maxGapMs = now - previousProbe;
      summary.sendGapMs = token == latest + 1 && sendGap <= 3600000 ? sendGap : 0;
      summary.arrivalGapMs = previousArrival && arrival >= previousArrival && arrival <= now
                                 ? arrival - previousArrival : 0;
      summary.dispatchMs = arrival && arrival <= now ? now - arrival : 0;
      // Compare timestamps taken at data-channel delivery. Draining a slow
      // UI poll or sending the accelerated recovery probe is not a burst.
      summary.bunchedProbes = 0;
      burstStart = summary.sendGapMs && summary.arrivalGapMs >= 1000 &&
                           summary.arrivalGapMs >= summary.sendGapMs + 300 ? arrival : 0;
    } else if (burstStart) {
      if (token == latest + 1 && sendGap >= 200 && arrival >= previousArrival &&
          arrival <= now && arrival - burstStart <= 100)
        ++summary.bunchedProbes;
      else
        burstStart = 0;
    }
    previousArrival = arrival <= now ? arrival : 0;
    previousProbe = now;
    if (held && !firstReturn)
      firstReturn = now;
    const auto &receipt = receipts[confirmed % receipts.size()];
    if (confirmed > verified && receipt.token == confirmed &&
        now >= receipt.received && now - receipt.received < expiry) {
      verified = confirmed;
      last = receipt.received;
      if (held)
        recovered(now);
    }
    latest = token;
    receipts[token % receipts.size()] = {token, now};
  }
};
} // namespace zeph
