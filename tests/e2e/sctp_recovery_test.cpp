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
  int now{}, delay{3}, drop{}, received{}, gap{}, last{}, resume{}, online{};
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
    if (now < resume) return;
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
  void OnConnected() override { online = now; }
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
int run(DcSctpOptions options, int drops, int delay, bool older = false, int pause = 0,
        int period = 300, int initialLoss = 0) {
  End a, b;
  a.delay = b.delay = delay;
  b.random.seed(91);
  a.socket = DcSctpSocketFactory().Create("sender", a, nullptr, options);
  b.socket = DcSctpSocketFactory().Create("receiver", b, nullptr, older ? DcSctpOptions{} : options);
  a.resume = b.resume = initialLoss;
  a.socket->Connect();
  int sent = 0;
  for (int t = 1; t <= 16000 + pause + initialLoss; ++t) {
    a.now = b.now = t;
    a.step(b);
    b.step(a);
    const int elapsed = t - initialLoss;
    if (elapsed == 6000) {
      a.drop = drops;
      a.resume = b.resume = t + pause;
    }
    if (initialLoss && t >= 35000 && !a.online)
      throw std::runtime_error("INIT did not recover before the 35 s session deadline");
    if (elapsed >= 1200 && elapsed <= 10200 && elapsed % period == 0 &&
        (!initialLoss || (a.online && b.online))) {
      std::vector<uint8_t> msg(140, uint8_t(++sent));
      if (a.socket->Send(DcSctpMessage(StreamID(0), PPID(51), std::move(msg)), {}) != SendStatus::kSuccess)
        throw std::runtime_error("send failed");
    }
  }
  if (initialLoss)
    std::cout << "initial loss=" << initialLoss << " connected=" << a.online
              << " ms delivered=" << b.received << "/" << sent << std::endl;
  if (!sent || b.received != sent || a.drop) throw std::runtime_error("incomplete delivery");
  const auto stats = a.socket->GetMetrics();
  if (!stats || (!drops && !pause && !initialLoss && stats->rtx_packets_count))
    throw std::runtime_error("unnecessary retransmit");
  return b.gap;
}
} // namespace
int main() try {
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
  // A time-limited outage drops a variable number of retransmissions.
  // The last heartbeat preceded it by 300 ms. Count only the extra wait.
  for (int pause : {400, 800, 1200, 1800, 2400, 3100, 11900}) {
    const int local = run(tuned, 0, 3, false, pause) - pause - 300;
    const int wide = run(service, 0, 32, false, pause) - pause - 300;
    const int relay = run(service, 0, 32, false, pause, 500) - pause - 500;
    std::cout << "pause=" << pause << " extra LAN=" << local << " service=" << wide
              << " relay cadence=" << relay << "\n";
    if (std::min({local, wide, relay}) < 0 || std::max({local, wide, relay}) > 600) return 5;
  }
  // Lose the first INIT, several INITs and almost the whole setup window.
  // The connection clock is virtual. The older peer retains its own timers.
  for (int down : {1, 800, 2100, 32000}) {
    if (run(tuned, 0, 3, true, 0, 300, down) != 300 ||
        run(service, 0, 32, true, 0, 500, down) != 500) return 6;
  }
} catch (const std::exception &error) {
  std::cerr << error.what() << "\n";
  return 7;
}
