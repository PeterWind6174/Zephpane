#include "loopback.h"
#include "peer.h"
#include "policy.h"
#include "tcp.h"
#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace zeph;
using namespace std::chrono_literals;
using loopback::Socket;
namespace {
constexpr unsigned count = 3;
constexpr unsigned length = 400000;
void check(bool b, const char *context) {
  if (!b)
    throw std::runtime_error(context);
}
struct Echo {
  Socket service;
  struct Client {
    Socket socket;
    Bytes pending;
    bool closed{};
  };
  std::vector<Client> peers;
  unsigned accepted{};
  void open() { check(service.listenAt(0) && service.boundPort(), "echo"); }
  void pump() {
    if (auto socket = service.acceptOne()) {
      peers.push_back({std::move(socket)});
      ++accepted;
    }
    for (auto &p : peers) {
      std::array<uint8_t, 24576> bytes{};
      int n = p.socket.read(bytes);
      if (n < 0) {
        p.closed = true;
        continue;
      }
      if (n)
        p.pending.insert(p.pending.end(), bytes.begin(), bytes.begin() + n);
      if (!p.pending.empty()) {
        auto k = p.socket.write(p.pending);
        if (k < 0)
          p.closed = true;
        else
          p.pending.erase(p.pending.begin(), p.pending.begin() + k);
      }
    }
    std::erase_if(peers, [](auto &p) { return p.closed; });
  }
};
struct Consumer {
  Socket client;
  size_t sent = 0, seen = 0;
  void sendMore(unsigned i) {
    if (client.connected() != 1)
      return;
    if (sent < length) {
      std::array<uint8_t, 18000> data;
      auto n = std::min<size_t>(data.size(), length - sent);
      for (size_t j = 0; j < n; j++)
        data[j] = uint8_t((i + 1) * 31 + (j + sent));
      auto wrote = client.write(std::span<const uint8_t>(data.data(), n));
      check(wrote >= 0, "write");
      sent += wrote;
    }
    std::array<uint8_t, 28437> data;
    auto n = client.read(data);
    check(n >= 0, "read");
    for (int j = 0; j < n; j++)
      check(data[j] == uint8_t((i + 1) * 31 + (seen + j)), "corruption");
    seen += n;
  }
};
} // namespace
int forwardingFixture(std::string address, const std::string &role) try {
  const bool personal = role == "personal";
  check(allowedPorts(L" 3130, 8182,65535 ") == Targets{3130, 8182, 65535},
        "allow list");
  for (auto bad : {L"1,1", L"0", L"::1", L"65536", L"010", L",1", L"22,",
                   L"1-3", L"host:4"})
    check(allowedPorts(bad).empty(), "invalid target");
  std::unique_ptr<Peer> host, viewer;
  if (role != "viewer")
    host = std::make_unique<Peer>(true, address);
  if (role != "host")
    viewer = std::make_unique<Peer>(false, address);
  std::unique_ptr<PortSharing> origin, dest;
  Echo echo;
  if (host)
    echo.open();
  std::array<Consumer, count> clients;
  bool started = false, revoking = false, revoked = false, done = false,
       closed = false, bound = false;
  uint16_t local = 0;
  unsigned confirmed = 0;
  auto until = std::chrono::steady_clock::now() + 40s;
  while (std::chrono::steady_clock::now() < until) {
    for (auto *peer : {host.get(), viewer.get()})
      if (peer)
        for (auto &e : peer->poll()) {
          if (e.kind == Event::Fault)
            throw std::runtime_error(e.text);
          if (e.kind == Event::Route)
            std::cout << "ice=" << e.text.substr(0, e.text.find(' '))
                      << std::endl;
          if (e.kind == Event::Open && peer == host.get()) {
            bool denied = false;
            try {
              PortSharing fail(peer->port(Stream::Tunnel), true, Input,
                               {echo.service.boundPort()});
            } catch (const std::invalid_argument &) {
              denied = true;
            }
            check(denied, "no permission");
            for (const auto [mask, owner] : {std::pair{uint32_t(Forward), true},
                                             std::pair{uint32_t(Forward | Input), false}}) {
              bool invalid = false;
              try {
                PortSharing fail(peer->port(Stream::Tunnel), true, mask, {}, owner);
              } catch (const std::invalid_argument &) {
                invalid = true;
              }
              check(invalid, "empty list cannot grant personal access");
            }
            origin = std::make_unique<PortSharing>(
                peer->port(Stream::Tunnel), true, personal ? Forward | Input : Forward,
                personal ? Targets{} : Targets{echo.service.boundPort()}, personal);
            check(peer->send("{\"ready\":1}"), "ready");
          } else if (e.kind == Event::Control) {
            if (peer == viewer.get() && e.text == "{\"ready\":1}") {
              dest = std::make_unique<PortSharing>(peer->port(Stream::Tunnel),
                  false, personal ? Forward | Input : Forward, Targets{}, personal);
              check(dest->start(1, 49104, 50000) == TcpStatus::Denied,
                    "preauthorization");
            } else if (peer == host.get() && e.text == "{\"revoke\":1}") {
              check(origin->connections() == count && echo.accepted == count,
                    "connected count");
              origin->revoke();
              check(origin->connections() == 0 && !origin->ready() &&
                        !origin->poll(),
                    "host revoke");
              check(host->send("{\"revoked\":1}"), "revoke");
              revoked = true;
            } else if (peer == viewer.get() && e.text == "{\"revoked\":1}") {
              dest->revoke();
              check(!dest->ready() && dest->connections() == 0 &&
                        dest->stats(1).active == 0,
                    "viewer revoke");
              closed = true;
            } else if (peer == host.get() && e.text == "{\"finished\":1}") {
              check(revoked && echo.peers.empty(), "drain");
              check(host->send("{\"ok\":1}"), "finished");
              if (!viewer) {
                std::this_thread::sleep_for(240ms);
                done = true;
              }
            } else if (peer == viewer.get() && e.text == "{\"ok\":1}")
              done = true;
            else
              throw std::runtime_error("signal");
          }
        }
    if (done) {
      std::cout << (personal ? "personal " : "listed ")
                << "loopback-only TCP: busy, 3 streams, 1200000 "
                   "bytes in each direction, revoke ok\n";
      return 0;
    }
    if (host)
      echo.pump();
    if (origin && !revoked)
      check(origin->poll(), "host stream");
    if (dest && !closed) {
      check(dest->poll(), "viewer stream");
      if (dest->ready() && !started) {
        check(dest->personal() == personal && !dest->permits(0), "scope");
        auto target = personal ? echo.service.boundPort() : *dest->targets().begin();
        check(dest->permits(target) && dest->targets().empty() == personal, "target");
        Socket occupy;
        check(occupy.listenAt(0), "busy socket");
        auto busy = occupy.boundPort();
        check(dest->start(2, busy, target) == TcpStatus::Busy, "in use");
        check(dest->start(2, busy, personal ? 0 : (target == 65535 ? 1 : 65535)) ==
                  TcpStatus::Denied,
              "not approved");
        occupy.close();
        local = busy;
        check(dest->start(1, local, target) == TcpStatus::Listening, "listen");
        check(dest->start(2, local, target) == TcpStatus::Busy,
              "second rule in use");
        for (auto &c : clients)
          check(c.client.dial(local), "dial");
        started = true;
      }
      if (started && !revoking) {
        bool complete = true;
        for (unsigned i = 0; i < count; i++) {
          clients[i].sendMore(i);
          complete = complete && clients[i].seen == length;
        }
        if (complete) {
          auto s = dest->stats(1);
          check(s.active == count && s.connections == count &&
                    s.sent == count * length && s.received == count * length,
                "statistics");
          revoking = true;
          check(viewer->send("{\"revoke\":1}"), "request revoke");
        }
      }
    }
    if (viewer && closed && confirmed < count) {
      std::array<uint8_t, 4> data{};
      if (clients[confirmed].client.read(data) < 0)
        ++confirmed;
      if (confirmed == count) {
        Socket probe;
        bool initiated = probe.dial(local);
        if (initiated) {
          int status = 0;
          for (int n = 0; n < 500 && !status; ++n) {
            status = probe.connected();
            if (!status)
              std::this_thread::sleep_for(2ms);
          }
          check(status < 0, "listener survived");
        }
        bound = true;
        check(viewer->send("{\"finished\":1}"), "shutdown");
      }
    }
    std::this_thread::sleep_for(3ms);
  }
  std::cerr << "timeout started=" << started << " closing=" << revoking
            << " closed=" << closed << " probe=" << bound << "\n";
  return 1;
} catch (const std::exception &e) {
  std::cerr << e.what() << "\n";
  return 1;
}
