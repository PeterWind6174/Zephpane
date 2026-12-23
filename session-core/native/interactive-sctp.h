#pragma once

#include "net/dcsctp/public/dcsctp_options.h"

namespace zeph {
// On a quiet desktop there may not be enough subsequent packets for fast
// retransmit. A low ACK delay keeps an otherwise idle peer's RTT useful.
// Request immediate SACKs on small windows, including the initial 10 MTUs,
// so a quiet older receiver's 200 ms ACK timer cannot dominate the new
// floor. RTT estimates can still increase RTO. Keep retry budgets, backoff,
// congestion control and reliable message ordering unchanged.
inline dcsctp::DcSctpOptions interactiveSctpOptions(dcsctp::DcSctpOptions options,
                                                    bool serviceRoute) {
  using dcsctp::DurationMs;
  options.delayed_ack_max_timeout = DurationMs(20);
  options.immediate_sack_under_cwnd_mtus = 16;
  options.min_rtt_variance = DurationMs(30);
  options.rto_min = DurationMs(serviceRoute ? 100 : 120);
  options.rto_initial = DurationMs(320);
  return options;
}
} // namespace zeph
