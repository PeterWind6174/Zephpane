#pragma once

#include "net/dcsctp/public/dcsctp_options.h"

namespace zeph {
// On a quiet desktop there may not be enough subsequent packets for fast
// retransmit. A low ACK delay keeps an otherwise idle peer's RTT useful.
// Request immediate SACKs on small windows, including the initial 10 MTUs,
// so a quiet older receiver's 200 ms ACK timer cannot dominate the new
// floor. RTT estimates can still increase RTO.
inline dcsctp::DcSctpOptions interactiveSctpOptions(dcsctp::DcSctpOptions options,
                                                    bool serviceRoute) {
  using dcsctp::DurationMs;
  options.delayed_ack_max_timeout = DurationMs(20);
  options.immediate_sack_under_cwnd_mtus = 16;
  options.min_rtt_variance = DurationMs(30);
  options.rto_min = DurationMs(serviceRoute ? 100 : 120);
  options.rto_initial = DurationMs(320);
  // A quiet, ordered stream can otherwise wait seconds for the first lost
  // packet after Wi-Fi recovers. Limit exponential backoff, not the RTT
  // estimator or the number of packets in flight. Keep enough attempts
  // for the 12 s ICE recovery window. Input deadlines are independent.
  options.max_timer_backoff_duration = DurationMs(600);
  options.max_retransmissions = 32;
  // 51ef663 still backs T1 off exponentially regardless of the T3 cap.
  // Budget ~33 s for retries, reserving ~2 s of the 35 s setup deadline
  // for ICE and device proof. At 260 ms the seventh retry is at 33.02 s,
  // at 520 ms the sixth is at 32.76 s. Retain native retry limits.
  options.t1_init_timeout = options.t1_cookie_timeout =
      DurationMs(serviceRoute ? 520 : 260);
  return options;
}
} // namespace zeph
