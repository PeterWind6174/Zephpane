#include "interactive-sctp.h"
#include "net/dcsctp/public/dcsctp_socket_factory.h"
#include <algorithm>
#include <deque>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>

// The real dcSCTP implementation, two in-memory endpoints and a virtual clock.
// No OS socket, wall-clock waits or changes to the machine's network.
namespace {
using namespace dcsctp;
struct End final : DcSctpSocketCallbacks {
  struct Timer final : Timeout {
    End &owner;
    explicit Timer(End &end) : owner(end) {}
    void Start(DurationMs ms, TimeoutID id) override {
      owner.timers.insert_or_assign(this, std::pair(owner.now + *ms, id));
    }
    void Stop() override { owner.timers.erase(this); }
  };
  int now{}, delay{3}, drop{}, received{}, gap{}, last{};
  std::mt19937 random{42};
  std::map<Timer *, std::pair<int, TimeoutID>> timers;
  std::deque<std::pair<int, std::vector<uint8_t>>> wire;
  std::unique_ptr<DcSctpSocketInterface> socket;
  std::unique_ptr<Timeout> CreateTimeout() override { return std::make_unique<Timer>(*this); }
  TimeMs TimeMillis() override { return TimeMs(now); }
  uint32_t GetRandomInt(uint32_t a, uint32_t b) override {
    return std::uniform_int_distribution<uint32_t>(a, b - 1)(random);
  }
  void SendPacket(webrtc::ArrayView<const uint8_t> bytes) override {
    if (drop) { --drop; return; }
    wire.emplace_back(now + delay, std::vector<uint8_t>(bytes.begin(), bytes.end()));
  }
  void OnMessageReceived(DcSctpMessage msg) override {
    if (msg.payload()[0] != ++received) throw std::runtime_error("lost order or duplicate");
    if (last) gap = std::max(gap, now - last);
    last = now;
  }
  void OnError(ErrorKind, absl::string_view s) override { throw std::runtime_error(std::string(s)); }
  void OnAborted(ErrorKind k, absl::string_view s) override { OnError(k, s); }
  void OnConnected() override {}
  void OnClosed() override {}
  void OnConnectionRestarted() override {}
  void OnStreamsResetFailed(webrtc::ArrayView<const StreamID>, absl::string_view) override {}
  void OnStreamsResetPerformed(webrtc::ArrayView<const StreamID>) override {}
  void OnIncomingStreamsReset(webrtc::ArrayView<const StreamID>) override {}
  void step(End &other) {
    while (!other.wire.empty() && other.wire.front().first <= now) {
      socket->ReceivePacket(other.wire.front().second);
      other.wire.pop_front();
    }
    for (;;) {
      auto i = std::find_if(timers.begin(), timers.end(), [&](auto &e) { return e.second.first <= now; });
      if (i == timers.end()) break;
      auto id = i->second.second;
      timers.erase(i);
      socket->HandleTimeout(id);
    }
  }
};
int run(DcSctpOptions options, int drops, int delay, bool older = false) {
  End a, b;
  a.delay = b.delay = delay;
  b.random.seed(91);
  a.socket = DcSctpSocketFactory().Create("sender", a, nullptr, options);
  b.socket = DcSctpSocketFactory().Create("receiver", b, nullptr, older ? DcSctpOptions{} : options);
  a.socket->Connect();
  for (int t = 1; t <= 16000; ++t) {
    a.now = b.now = t;
    a.step(b);
    b.step(a);
    if (t == 6000) a.drop = drops;
    if (t >= 1200 && t <= 10200 && t % 300 == 0) {
      std::vector<uint8_t> msg(140, uint8_t(t / 300 - 3));
      if (a.socket->Send(DcSctpMessage(StreamID(0), PPID(51), std::move(msg)), {}) != SendStatus::kSuccess)
        throw std::runtime_error("send failed");
    }
  }
  if (b.received != 31 || a.drop) throw std::runtime_error("incomplete delivery");
  const auto stats = a.socket->GetMetrics();
  if (!stats || (!drops && stats->rtx_packets_count))
    throw std::runtime_error("unnecessary retransmit");
  return b.gap;
}
} // namespace
int main() {
  const auto tuned = zeph::interactiveSctpOptions({}, false);
  const auto service = zeph::interactiveSctpOptions({}, true);
  if (*service.rto_min != 100 || *service.rto_initial != 320 ||
      *service.delayed_ack_max_timeout != 20 || service.immediate_sack_under_cwnd_mtus != 16)
    return 3;
  for (int drop : {0, 1, 2, 3, 4, 5}) {
    const int before = run({}, drop, 3), after = run(tuned, drop, 3);
    const int remote = run(service, drop, 32);
    const int original = run({}, drop, 32);
    std::cout << "drops=" << drop << " gap=" << before << " -> " << after
              << " ms, service 64 ms RTT " << original << " -> " << remote << " ms\n";
    if (remote > original || (!drop && remote != 300))
      return 4;
    if (after > before || (!drop && after != 300) || (drop > 0 && after >= 1200))
      return 1;
  }
  for (int delay : {3, 37, 50, 120})
    if (run(tuned, 0, delay, true) != 300 || run(tuned, 0, delay) != 300 ||
        run(service, 0, delay, true) != 300 || run(service, 0, delay) != 300) return 2;
}
