#include "ice-gathering.h"
#include "input-pulse.h"
#include "reception.h"
#include "peer.h"
#include "route-selection.h"
#include "video-policy.h"
#include <chrono>
#include <iostream>
#include <sstream>
#include <thread>
using namespace std::chrono_literals;
using namespace zeph;
static void require(bool x, const char *error) {
  if (!x)
    throw std::runtime_error(error);
}
// WebRTC may learn the remote candidate from a connectivity check before
// processing its SDP. That direct pair is reported as host+prflx on one
// side. Neither a relay nor an arbitrary candidate string is acceptable.
static bool directTestPath(std::string_view route) {
  const auto slash = route.find('/');
  if (slash == route.npos)
    return false;
  const auto pair = route.substr(0, slash);
  const auto transport = route.substr(slash + 1);
  return (pair == "host" || pair == "host+prflx" || pair == "prflx+host") &&
         (transport == "udp" || transport == "tcp");
}
static void gathering() {
  static_assert(ice::streamRelay(ice::path(true, false, false, "tcp")));
  static_assert(ice::streamRelay(ice::path(true, false, true, "tls")));
  static_assert(ice::streamRelay(ice::path(true, false, true, "ssltcp")));
  static_assert(!ice::streamRelay(ice::path(true, false, false, "udp")));
  static_assert(!ice::streamRelay(ice::path(false, true, false, "tcp")));
  static_assert(!ice::streamRelay(ice::path(false, true, false, "udp")));
  require(directTestPath("host/udp") && directTestPath("host+prflx/udp") &&
              directTestPath("prflx+host/tcp") &&
              !directTestPath("host+relay/udp") && !directTestPath("relay/udp") &&
              !directTestPath("host+prflx/tls") && !directTestPath("host/udp/udp") &&
              !directTestPath("host+unknown/udp") && !directTestPath(""),
          "direct candidate validation");
  using zeph::ice::Gathering;
  using enum Gathering::Result;
  const Gathering::Time now{};
  Gathering state;
  // One publish regardless of the order, polling delay or duplicate events.
  std::string order = "GLT";
  do {
    state.begin(true, true, now + 8s);
    for (int i = 0; i < 3; ++i) {
      require(state.observe(order[i], now) == (i == 2 ? Publish : Wait),
              "forced gathering order");
      require(state.observe(order[i], now) == Wait, "duplicate callback");
    }
    require(!state.pending() && !state.due(now + 9s), "repeat publish");
  } while (std::next_permutation(order.begin(), order.end()));
  state.begin(true, true, now + 8s);
  require(state.observe('L', now) == Wait && state.observe('G', now) == Wait &&
              state.observe('D', now + 7s) == Wait &&
              state.observe('D', now + 8s) == MissingRelay &&
              state.observe('T', now + 9s) == Wait,
          "forced mode must never fall back to direct");
  state.begin(true, true, now + 8s);
  require(state.observe('T', now) == Wait && state.observe('L', now) == Wait &&
              state.observe('T', now + 300ms) == Wait &&
              !state.due(now + 749ms) && state.due(now + 750ms) &&
              state.observe('D', now + 750ms) == Publish,
          "relay candidate grace period");
  for (bool forced : {false, true}) {
    state.begin(true, forced, now + 8s);
    require(state.observe('L', now) == Wait &&
                state.observe('T', now + 60ms) == Wait &&
                state.observe('U', now + 100ms) == Wait &&
                state.observe('U', now + 250ms) == Wait &&
                !state.due(now + 339ms) &&
                state.observe('D', now + 340ms) == Publish &&
                state.observe('G', now + 350ms) == Wait,
            "publish once after UDP allocation despite a stalled adapter");
    state.begin(true, forced, now + 8s);
    require(state.observe('U', now) == Wait && !state.due(now + 1s) &&
                state.observe('L', now + 1s) == Wait &&
                state.observe('D', now + 1240ms) == Publish,
            "never shorten the local description deadline");
  }
  state.begin(true, false, now + 8s);
  require(state.observe('L', now) == Wait && !state.due(now + 7999ms) &&
              state.observe('G', now + 7999ms) == Publish,
          "no relay allocation preserves direct discovery");
  state.begin(true, false, now + 5s);
  require(state.observe('L', now) == Wait && state.observe('G', now) == Publish,
          "direct gathering");
  state.begin(true, false, now + 5s);
  require(state.observe('L', now) == Wait &&
              state.observe('D', now + 5s) == Publish,
          "direct deadline");
  state.begin(true, false, now + 5s);
  require(state.observe('G', now) == Wait &&
              state.observe('D', now + 5s) == MissingLocal,
          "missing local SDP");
  state.begin(false, true, now + 8s);
  require(state.observe('L', now) == Publish, "renegotiation");
}
static void selection() {
  using namespace zeph::ice;
  auto lan = path(false, true, false, "udp");
  auto v6 = path(false, false, true, "udp");
  auto v4 = path(false, false, false, "udp");
  auto directTcp = path(false, true, false, "tcp");
  auto udp = path(true, true, false, "udp");
  auto tcp = path(true, false, true, "tcp");
  auto tls = path(true, true, true, "tls");
  require(lan < v6 && v6 < v4 && v4 < directTcp && directTcp < udp &&
              udp < tcp && tcp < tls && !relayed(directTcp),
          "ICE preference order");
  require(!relayed(lan) && relayed(udp) &&
              relayed(path(true, true, true, "")) &&
              path(true, false, false, "ssltcp") == tls,
          "ICE relay classes");
  Upgrade<int> gate;
  auto now = std::chrono::steady_clock::now();
  int old{}, next{};
  require(!gate.stable(&old, now) && !gate.stable(&old, now + 349ms) &&
              gate.stable(&old, now + 350ms),
          "unstable upgrade");
  require(!gate.stable(&next, now + 500ms), "path change must reset timer");
  gate.forget(&next);
  require(!gate.stable(&next, now + 1000ms), "reuse after connection removal");
  gate.forget(&old);
  require(gate.stable(&next, now + 1351ms) && !gate.stable(nullptr, now + 2s),
          "unrelated removal and loss");
}
static Bytes32 publicBytes(const DeviceKey &device) {
  Bytes32 key{};
  require(unhex(device.publicId(), key.data(), key.size()), "device");
  return key;
}
// Exercise one transport at a time in-process. The mapped case models a
// server-reflexive UDP address using an unchanged loopback endpoint. Only
// the candidate type changes. The fingerprint and actual media stay real.
static std::string loopback(const std::string &sdp, bool mapped) {
  std::istringstream input(sdp);
  std::string line, result;
  bool found = false;
  while (std::getline(input, line)) {
    if (line.starts_with("a=candidate:")) {
      std::istringstream candidate(line);
      std::string foundation, component, protocol, priority, address;
      candidate >> foundation >> component >> protocol >> priority >> address;
      if (address != "127.0.0.1" && address != "::1")
        continue;
      if (mapped) {
        const auto pos = line.find(" typ host");
        if ((protocol != "UDP" && protocol != "udp") || pos == line.npos)
          continue;
        line.replace(pos, 9, " typ srflx");
      } else if (protocol != "TCP" && protocol != "tcp")
        continue;
      found = true;
    }
    result += line + '\n';
  }
  require(found, "requested loopback candidates unavailable");
  return result;
}
// Delayed SCTP data can arrive in a burst without an ICE disconnection.
// Only numeric probes and synthetic video travel over these two loopback peers.
// A deliberately different viewer clock makes cross-clock comparisons fail.
struct PulseTrial {
  ControlGate gate;
  InputPulse host;
  ViewerPulse viewer;
  LinkContinuity continuity;
  uint32_t initial = gate.version();
  uint64_t heldAt{}, resumedAt{}, rejected{};
  uint64_t firstDelivery{}, lastDelivery{};
  bool packetsSeen{}, quietSeen{};
  static uint64_t now() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
  }
  static constexpr uint64_t offset = 90000;
  void begin() { host.begin(false, now()); }
  void check(uint64_t t) {
    if (gate.waitingForLink() && !heldAt) {
      require(continuity.begin(gate, t), "cannot begin short hold");
      heldAt = t;
    }
    if (heldAt) {
      require(!gate.accepts(initial), "stale generation accepted");
      if (!gate.waitingForLink() && !resumedAt) {
        require(continuity.matches(gate, t), "control history changed");
        resumedAt = t;
      }
    }
  }
  void poll(Peer &sender) {
    const auto t = now();
    viewer.poll(t + offset);
    const auto token = host.poll(gate, t);
    check(t);
    if (token)
      require(sender.send("{probe " + std::to_string(token) + " " +
                          std::to_string(host.confirmed()) + "}"), "send probe");
  }
  void observe(bool sending, const Event &e, Peer &receiver) {
    const auto t = now();
    if (e.kind == Event::Interrupted || e.kind == Event::Rejoined) {
      const bool down = e.kind == Event::Interrupted;
      if (sending)
        host.transport(gate, down, t);
      else
        viewer.transport(down, t + offset);
      check(t);
    }
    if (e.kind != Event::Control)
      return;
    if (!sending && e.text.starts_with("{probe ")) {
      std::istringstream packet(e.text.substr(7));
      uint64_t token{}, confirmed{};
      require(bool(packet >> token >> confirmed), "invalid probe");
      if (!firstDelivery) firstDelivery = e.arrivalMs;
      if (!packetsSeen && e.arrivalMs >= firstDelivery + 1400)
        packetsSeen = receiver.receptionDuring(firstDelivery, e.arrivalMs).value_or(0) & Reception::Packet;
      // The isolated relay holds all traffic for 3.55 seconds. Exclude
      // the ordinary heartbeat spacing before and after the interruption.
      if (lastDelivery && e.arrivalMs > lastDelivery + 3000) {
        auto middle = receiver.receptionDuring(lastDelivery + 600, e.arrivalMs - 600);
        quietSeen = middle && !(*middle & Reception::Packet);
      }
      lastDelivery = e.arrivalMs;
      viewer.observe(t + offset, token, confirmed, host.timeoutMs());
      require(receiver.send("{echo " + std::to_string(token) + "}"), "send echo");
    }
    if (sending && e.text.starts_with("{echo ")) {
      std::istringstream packet(e.text.substr(6));
      uint64_t token{};
      require(bool(packet >> token), "invalid echo");
      if (!host.echo(gate, token, t))
        ++rejected;
      check(t);
    }
  }
  bool recovered() const {
    return resumedAt && !gate.paused() && viewer.stats().recovered &&
           !viewer.waiting();
  }
  void verify() const {
    const auto &s = viewer.stats();
    require(packetsSeen && quietSeen, "incomplete reception timing");
    require(recovered() && !gate.accepts(initial) && gate.accepts(gate.version()) &&
                s.timeouts == s.recovered && rejected && s.maxGapMs >= 3000,
            "incomplete pause evidence");
    std::cout << "pulse=restored host_hold_ms=" << resumedAt - heldAt
              << " viewer_hold_ms=" << s.lastHoldMs << " gap_ms=" << s.maxGapMs
              << " rejected_echoes=" << rejected << " old_version=blocked" << std::endl;
  }
};
void previewSession(Peer &, Peer &, bool);
struct TransferCase {
  bool badKey{}, fallback{}, batch{}, tcpStart{}, loss{}, permanent{}, mapped{};
  bool preview{}, stall{};
};
// No signaling socket is used. A production service adapter only forwards the
// two SDP blobs after verifying the signed grant and encrypted signaling.
static void transfer(const std::string &url, const std::string &user,
                     const std::string &password, TransferCase test = {}) {
  const auto [badKey, fallback, batch, tcpStart, loss, permanent, mapped,
              preview, stall] = test;
  DeviceKey first, second;
  ServiceRoute a, b;
  a.remoteDevice = publicBytes(second);
  b.remoteDevice = publicBytes(first);
  a.remoteFingerprint = b.local.fingerprint();
  b.remoteFingerprint = a.local.fingerprint();
  if (badKey)
    b.remoteDevice[0] ^= 1;
  for (auto *options : {&a, &b}) {
    options->allowLoopback = true;
    if (tcpStart)
      options->mode = RouteMode::Automatic;
    options->realm.fill(17);
    if (!url.empty()) {
      options->mode = RouteMode::Relay;
      options->servers = {url};
      options->username = user;
      options->password = password;
    }
  }
  if (fallback) {
    // The automatic (offering) peer must be able to connect even when
    // the answerer only advertises TURN. Do not expose non-test interfaces.
    a.mode = RouteMode::Automatic;
  }
  Peer host(true, first, a), viewer(false, second, b);
  if (preview)
    return previewSession(host, viewer, true);
  std::string codes[2], path[2];
  bool published = false, delivered = false, ack = false;
  bool probeSent = false, probeReply = false;
  bool armed = false, newFrame = false, newAck = false, green = false;
  PulseTrial pulse;
  unsigned held = 0, resumed = 0;
  unsigned receipt = 0;
  std::vector<uint8_t> pixels(192 * 108 * 4, 0);
  for (size_t i = 2; i < pixels.size(); i += 4)
    pixels[i] = 241;
  auto until = std::chrono::steady_clock::now() + (loss ? 75s : 18s);
  auto next = std::chrono::steady_clock::now();
  while (std::chrono::steady_clock::now() < until) {
    if (armed && stall)
      pulse.poll(host);
    for (auto *p : {&host, &viewer}) {
      bool sending = p == &host;
      auto &dest = sending ? viewer : host;
      for (const auto &e : p->poll()) {
        if (armed && stall)
          pulse.observe(sending, e, viewer);
        if (armed && e.kind == Event::Interrupted) {
          held |= 1u << unsigned(sending);
          std::cout << "interrupted=" << sending << std::endl;
        }
        if (armed && e.kind == Event::Rejoined) {
          require(!permanent && (held & (1u << unsigned(sending))), "unexpected rejoin");
          resumed |= 1u << unsigned(sending);
          std::cout << "rejoined=" << sending << std::endl;
        }
        if (e.kind == Event::Fault) {
          if (permanent && held && e.text == "ICE disconnected") {
            std::cout << "timeout=disconnected" << std::endl;
            return;
          }
          if (badKey && !sending && e.text == "wrong device for session" &&
              codes[0].empty())
            return;
          throw std::runtime_error(e.text);
        }
        if (e.kind == Event::Signal) {
          ++receipt;
          auto signal = tcpStart || mapped ? loopback(e.text, mapped) : e.text;
          require(dest.acceptSignal(signal), "signal denied");
          require(!dest.acceptSignal(signal), "duplicate signal accepted");
        }
        if (e.kind == Event::Route)
          path[sending] = e.text.substr(0, e.text.find(' '));
        if (tcpStart && e.kind == Event::Control) {
          if (sending && e.text == R"({"tcp":"ping"})")
            require(host.send(R"({"tcp":"pong"})"), "TCP reply");
          if (!sending && e.text == R"({"tcp":"pong"})")
            probeReply = true;
        }
        if (e.kind == Event::Pair)
          codes[sending] = e.text;
        if (e.kind == Event::Control && sending && e.text == "{\"video\":887}")
          require(host.send("{\"ack\":887}"), "ack");
        if (e.kind == Event::Control && !sending && e.text == "{\"ack\":887}")
          ack = true;
        if (green && e.kind == Event::Control && sending &&
            e.text == R"({"after":887})")
          require(host.send(R"({"fresh":887})"), "fresh ack");
        if (newFrame && e.kind == Event::Control && !sending &&
            e.text == R"({"fresh":887})")
          newAck = true;
      }
    }
    if (!published && !codes[0].empty() && !codes[1].empty()) {
      require(!badKey && codes[0] == codes[1] && receipt == 2,
              "identity validation");
      // Check the mapped route at the point where the codec is chosen.
      // Publishing exchanges the real host candidates over SCTP and may
      // then upgrade one or both ends to a private host pair.
      if (mapped) {
        std::cerr << "mapped route=" << path[1] << "," << path[0]
                  << " private=" << host.localNetwork() << viewer.localNetwork()
                  << " datagram=" << host.nonLocalUdp() << viewer.nonLocalUdp()
                  << '\n';
        for (const auto &route : path)
          require(route == "host+srflx/udp" || route == "host+prflx/udp",
                  "expected a mapped route before publication");
        for (const auto *peer : {&host, &viewer})
          require(!peer->localNetwork() && !peer->udpRelay() &&
                      peer->nonLocalUdp() && !peer->streamRelay() &&
                      preferAvc(CodecChoice::Automatic, 2560, 1440,
                                false, false, 0, peer->nonLocalUdp()),
                  "mapped UDP did not qualify for interactive HD");
      }
      // Publishing renegotiates SDP over SCTP and makes UDP available
      // again. First prove encrypted traffic works over TCP alone.
      if (tcpStart) {
        if (!probeSent) {
          require(viewer.send(R"({"tcp":"ping"})"), "TCP request");
          probeSent = true;
        }
        if (!probeReply) {
          std::this_thread::sleep_for(6ms);
          continue;
        }
        for (const auto &route : path)
          require(route.ends_with("/tcp") && route.find("relay") == route.npos,
                  "TCP fallback did not carry data");
        std::cout << "initial=" << path[1] << "," << path[0] << " tcp_ack=ok"
                  << std::endl;
      }
      require(host.publish(887), "publish");
      published = true;
    }
    if (published && std::chrono::steady_clock::now() >= next) {
      host.push(887, 192, 108, pixels.data(), 192 * 4);
      next = std::chrono::steady_clock::now() + 50ms;
    }
    for (auto &frame : viewer.frames()) {
      require(frame.track == 887 && frame.width == 192 && frame.height == 108,
              "media");
      if (green && frame.bgra.at(1) > 180 && frame.bgra.at(2) < 70) {
        if (!newFrame)
          require(viewer.send(R"({"after":887})"), "fresh receipt");
        newFrame = true;
      } else if (!armed) {
        require(frame.bgra.at(2) > 180 && frame.bgra.at(1) < 70, "red");
      }
      if (!delivered)
        require(viewer.send("{\"video\":887}"), "receipt");
      delivered = true;
    }
    if (delivered && ack) {
      const auto verifyPolicy = [](const Peer &peer, std::string_view route) {
        if (route.starts_with("relay/")) {
          require(!peer.localNetwork() && peer.udpPath() == route.ends_with("/udp") &&
                      peer.nonLocalUdp() == route.ends_with("/udp") &&
                      peer.udpRelay() == peer.nonLocalUdp(),
                  "TURN video policy");
        } else if (directTestPath(route) || route == "host+srflx/udp") {
          require(!peer.udpRelay() && !peer.streamRelay() &&
                      peer.udpPath() == route.ends_with("/udp") &&
                      peer.nonLocalUdp() == (!peer.localNetwork() &&
                                             route.ends_with("/udp")),
                  "direct video policy");
        }
      };
      verifyPolicy(host, path[1]);
      verifyPolicy(viewer, path[0]);
      for (auto &route : path) {
        if (mapped)
          require(route == "host+srflx/udp" || route == "host+prflx/udp" ||
                      route == "host/udp", "unexpected path after renegotiation");
        else if (tcpStart)
          require(directTestPath(route), "wrong direct media path");
        else {
          const bool expected = url.empty() ? directTestPath(route)
                                : fallback ? route.find("relay") != route.npos
                                           : route.starts_with("relay/");
          if (!expected)
            std::cerr << "selected candidates " << path[1] << "," << path[0]
                      << " automatic=" << fallback << " turn=" << !url.empty()
                      << std::endl;
          require(expected, "wrong route");
        }
      }
      if ((loss || stall) && !armed) {
        if (stall)
          pulse.begin();
        host.allowLinkRecovery();
        viewer.allowLinkRecovery();
        armed = true;
        std::cout << "media-ready" << std::endl;
      }
      if (armed && held == resumed && !green &&
          (stall ? pulse.recovered() : held != 0)) {
        green = true;
        for (size_t i = 0; i < pixels.size(); i += 4) {
          pixels[i + 1] = 244;
          pixels[i + 2] = 0;
        }
      }
      if (armed && (!newAck || held != resumed)) {
        std::this_thread::sleep_for(6ms);
        continue;
      }
      if (stall)
        pulse.verify();
      require(host.finish(R"({"goodbye":true})"), "finish");
      std::cout << "route=" << path[1] << "," << path[0]
                << " video=192x108 digest=" << (armed ? "green" : "red")
                << " dtls_ack=ok" << std::endl;
      return;
    }
    // Exercise a controller that receives local-SDP, candidate and gather
    // notifications together, as happens with a slower transport to the UI.
    std::this_thread::sleep_for(batch && !published ? 150ms : 6ms);
  }
  throw std::runtime_error("media timeout");
}
int main(int argc, char **argv) try {
  gathering();
  selection();
  if (argc == 2 && std::string(argv[1]) == "--mapped-udp") {
    transfer("", "", "", {.mapped = true});
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--tcp-start") {
    transfer("", "", "", {.tcpStart = true});
    return 0;
  }
  const bool batch = argc == 2 && std::string(argv[1]) == "--turn-batched";
  const bool timeout = argc == 2 && std::string(argv[1]) == "--turn-timeout";
  const bool recover = argc == 2 && std::string(argv[1]) == "--turn-recovery";
  const bool preview = argc == 2 && std::string(argv[1]) == "--turn-preview";
  const bool stall = argc == 2 && std::string(argv[1]) == "--turn-stall";
  if (recover || timeout || preview || stall || batch ||
      (argc == 2 && std::string(argv[1]) == "--turn")) {
    std::string url, user, password;
    std::getline(std::cin, url);
    std::getline(std::cin, user);
    std::getline(std::cin, password);
    require(url.starts_with("turn:127.0.0.1:") && !user.empty() &&
                !password.empty(),
            "missing test relay");
    if (preview || stall) {
      transfer(url, user, password, {.preview = preview, .stall = stall});
      return 0;
    }
    if (recover || timeout) {
      transfer(url, user, password, {.loss = true, .permanent = timeout});
      return 0;
    }
    transfer(url, user, password, {.batch = batch});
    transfer(url, user, password, {.fallback = true, .batch = batch});
    transfer("", "", "");
  } else {
    DeviceKey first, second;
    ServiceRoute a, b;
    a.remoteDevice = publicBytes(second);
    a.remoteFingerprint = b.local.fingerprint();
    a.realm.fill(17);
    a.mode = RouteMode::Relay;
    auto rejected = [&] {
      try {
        Peer peer(false, first, a);
      } catch (const std::invalid_argument &) {
        return true;
      }
      return false;
    };
    require(rejected(), "empty TURN");
    a.servers = {"turn:127.0.0.1:3499"};
    require(rejected(), "credentials required");
    a.mode = RouteMode::Direct;
    require(rejected(), "direct must not contact TURN");
    a.servers.clear();
    {
      Peer peer(false, first, a);
      require(!peer.acceptSignal("a=fingerprint:sha-256 00:11\r\n"),
              "invalid fingerprint accepted");
      auto events = peer.poll();
      require(events.size() == 1 && events.front().kind == Event::Fault,
              "no rejection");
    }
    transfer("", "", "", {.badKey = true});
    transfer("", "", "");
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
