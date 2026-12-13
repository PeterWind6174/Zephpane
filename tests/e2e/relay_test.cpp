#include "ice-gathering.h"
#include "peer.h"
#include "route-selection.h"
#include <chrono>
#include <iostream>
#include <thread>
using namespace std::chrono_literals;
using namespace zeph;
static void require(bool x, const char *error) {
  if (!x)
    throw std::runtime_error(error);
}
static void gathering() {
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
  auto udp = path(true, true, false, "udp");
  auto tcp = path(true, false, true, "tcp");
  auto tls = path(true, true, true, "tls");
  require(lan < v6 && v6 < v4 && v4 < udp && udp < tcp && tcp < tls,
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
// No signaling socket is used. A production service adapter only forwards the
// two SDP blobs after verifying the signed grant and encrypted signaling.
static void transfer(const std::string &url, const std::string &user,
                     const std::string &password, bool badKey = false,
                     bool fallback = false, bool batch = false) {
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
  std::string codes[2], path[2];
  bool published = false, delivered = false, ack = false;
  unsigned receipt = 0;
  std::vector<uint8_t> pixels(192 * 108 * 4, 0);
  for (size_t i = 2; i < pixels.size(); i += 4)
    pixels[i] = 241;
  auto until = std::chrono::steady_clock::now() + 18s;
  auto next = std::chrono::steady_clock::now();
  while (std::chrono::steady_clock::now() < until) {
    for (auto *p : {&host, &viewer}) {
      bool sending = p == &host;
      auto &dest = sending ? viewer : host;
      for (const auto &e : p->poll()) {
        if (e.kind == Event::Fault) {
          if (badKey && !sending && e.text == "wrong device for session" &&
              codes[0].empty())
            return;
          throw std::runtime_error(e.text);
        }
        if (e.kind == Event::Signal) {
          ++receipt;
          require(dest.acceptSignal(e.text), "signal denied");
          require(!dest.acceptSignal(e.text), "duplicate signal accepted");
        }
        if (e.kind == Event::Route)
          path[sending] = e.text.substr(0, e.text.find(' '));
        if (e.kind == Event::Pair)
          codes[sending] = e.text;
        if (e.kind == Event::Control && sending && e.text == "{\"video\":887}")
          require(host.send("{\"ack\":887}"), "ack");
        if (e.kind == Event::Control && !sending && e.text == "{\"ack\":887}")
          ack = true;
      }
    }
    if (!published && !codes[0].empty() && !codes[1].empty()) {
      require(!badKey && codes[0] == codes[1] && receipt == 2,
              "identity validation");
      require(host.publish(887), "publish");
      published = true;
    }
    if (published && std::chrono::steady_clock::now() >= next) {
      host.push(887, 192, 108, pixels.data(), 192 * 4);
      next = std::chrono::steady_clock::now() + 50ms;
    }
    for (auto &frame : viewer.frames()) {
      require(frame.track == 887 && frame.width == 192 && frame.height == 108 &&
                  frame.bgra.at(2) > 180,
              "media");
      if (!delivered)
        require(viewer.send("{\"video\":887}"), "receipt");
      delivered = true;
    }
    if (delivered && ack) {
      for (auto &route : path)
        require(fallback ? route.find("relay") != std::string::npos
                         : route.starts_with(url.empty() ? "host/" : "relay/"),
                "wrong route");
      std::cout << "route=" << path[1] << "," << path[0]
                << " video=192x108 digest=red dtls_ack=ok" << std::endl;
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
  const bool batch = argc == 2 && std::string(argv[1]) == "--turn-batched";
  if (batch || (argc == 2 && std::string(argv[1]) == "--turn")) {
    std::string url, user, password;
    std::getline(std::cin, url);
    std::getline(std::cin, user);
    std::getline(std::cin, password);
    require(url.starts_with("turn:127.0.0.1:") && !user.empty() &&
                !password.empty(),
            "missing test relay");
    transfer(url, user, password, false, false, batch);
    transfer(url, user, password, false, true, batch);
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
    transfer("", "", "", true);
    transfer("", "", "");
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
