#include "tcp.h"
#include "loopback.h"
#include "packet.h"
#include "policy.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <map>
#include <stdexcept>

namespace zeph {
Targets allowedPorts(std::wstring_view source) {
  Targets ports;
  while (!source.empty()) {
    auto end = source.find(L',');
    auto field = source.substr(0, end);
    while (field.starts_with(L' '))
      field.remove_prefix(1);
    while (field.ends_with(L' '))
      field.remove_suffix(1);
    if (field.empty() || field.size() > 5 || field.starts_with(L'0') ||
        ports.size() >= 16)
      return {};
    unsigned n = 0;
    for (auto c : field) {
      if (c < L'0' || c > L'9')
        return {};
      n = n * 10 + unsigned(c - L'0');
    }
    if (n > 65535 || !ports.insert(uint16_t(n)).second)
      return {};
    if (end == source.npos)
      break;
    source.remove_prefix(end + 1);
    if (source.empty())
      return {};
  }
  return ports;
}
namespace {
using namespace wire;
using namespace std::chrono_literals;
using loopback::Socket;
using Clock = std::chrono::steady_clock;
constexpr size_t maxData = DataPort::maxPacket - 5;
constexpr size_t window = 192 * 1024;
constexpr unsigned maxPeers = 32;
enum Kind : uint8_t {
  Request = 1,
  Grant,
  Connect,
  Connected,
  Data,
  Credit,
  Shutdown,
  Reset
};
struct Link {
  Socket socket;
  uint32_t rule{};
  bool ready{}, inEof{}, outEof{}, flushed{};
  size_t debt = 0;
  Bytes buffer;
  Clock::time_point deadline = Clock::now() + 8s;
};
struct Rule {
  ForwardStats stats;
  Socket listener;
};
} // namespace
struct PortSharing::Impl {
  DataPort &port;
  const bool host, owner;
  bool active = false, confirmed = false;
  Targets allowed;
  uint32_t latest = 0;
  std::map<uint32_t, Rule> rules;
  std::map<uint32_t, Link> streams;
  struct Envelope {
    uint32_t id;
    Bytes bytes;
  };
  std::deque<Envelope> queue;
  size_t buffered = 0;
  Impl(DataPort &channel, bool host, uint32_t rights, Targets ports, bool personal)
      : port(channel), host(host), owner(personal), allowed(std::move(ports)) {
    if (!granted(rights, Forward) ||
        (owner && (!granted(rights, Input) || !allowed.empty())) ||
        (!owner && host == allowed.empty()) ||
        allowed.size() > 16 || allowed.contains(0) || !port.begin())
      throw std::invalid_argument("TCP grant");
    active = true;
    if (!host)
      push(0, Packet(Request));
  }
  ~Impl() { stop(); }
  void stop() {
    if (active)
      port.end();
    active = confirmed = false;
    rules.clear();
    streams.clear();
    queue.clear();
    allowed.clear();
    buffered = 0;
  }
  void push(uint32_t id, Packet p) {
    expect(queue.size() < 1024 && buffered + p.data.size() <= 2 * 1024 * 1024);
    buffered += p.data.size();
    queue.push_back({id, std::move(p.data)});
  }
  void flush() {
    while (!queue.empty()) {
      const auto &packet = queue.front();
      auto r = port.send(packet.bytes);
      if (r == Delivery::Busy)
        return;
      expect(r == Delivery::Queued);
      buffered -= packet.bytes.size();
      queue.pop_front();
    }
  }
  void finish(uint32_t id, bool reset, TcpStatus reason = TcpStatus::Idle) {
    if (reset) {
      std::erase_if(queue, [&](const Envelope &item) {
        if (id != item.id)
          return false;
        buffered -= item.bytes.size();
        return true;
      });
      push(id, Packet(Reset).number(id, 4));
    }
    auto i = streams.find(id);
    if (i == streams.end())
      return;
    if (!host) {
      auto &stat = rules.at(i->second.rule).stats;
      if (stat.active)
        --stat.active;
      if (reason != TcpStatus::Idle)
        stat.status = reason;
    }
    streams.erase(i);
  }
  bool remove(uint32_t rule) {
    if (!rules.contains(rule))
      return false;
    for (auto it = streams.begin(); it != streams.end();) {
      auto &[id, link] = *it++;
      if (link.rule == rule)
        finish(id, true);
    }
    rules.erase(rule);
    return true;
  }
  void receive(Cursor c) {
    auto type = c.tag();
    if (!confirmed) {
      expect(host ? type == Request : type == Grant);
      if (host) {
        Packet grant(Grant);
        grant.number(allowed.size(), 1);
        for (auto port : allowed)
          grant.number(port, 2);
        push(0, std::move(grant));
      } else {
        auto count = c.tag();
        expect(owner ? count == 0 : count > 0 && count <= 16);
        for (unsigned i = 0; i < count; i++) {
          auto n = uint16_t(c.number(2));
          expect(n && allowed.insert(n).second);
        }
      }
      c.done();
      confirmed = true;
      return;
    }
    auto id = uint32_t(c.number(4));
    expect(id > 0);
    if (type == Connect) {
      expect(host && id > latest);
      latest = id;
      auto target = uint16_t(c.number(2));
      c.done();
      if (!target || (!owner && !allowed.contains(target)) || streams.size() >= maxPeers) {
        finish(id, true);
        return;
      }
      auto &item = streams[id];
      if (!item.socket.dial(target))
        finish(id, true);
      return;
    }
    expect(id <= latest);
    auto it = streams.find(id);
    if (it == streams.end())
      return; // delayed receipt after a local reset
    auto &link = it->second;
    if (type == Reset) {
      c.done();
      finish(id, false,
             link.ready ? TcpStatus::Network : TcpStatus::Unreachable);
    } else if (type == Connected) {
      expect(!host && !link.ready);
      c.done();
      link.ready = true;
      rules.at(link.rule).stats.status = TcpStatus::Listening;
    } else {
      expect(link.ready);
      if (type == Credit) {
        auto n = size_t(c.number(4));
        c.done();
        expect(n && n <= link.debt);
        link.debt -= n;
      } else if (type == Shutdown) {
        expect(!link.inEof);
        c.done();
        link.inEof = true;
      } else {
        expect(type == Data && !link.inEof);
        auto tail = c.tail();
        expect(!tail.empty() && tail.size() + link.buffer.size() <= window);
        link.buffer.insert(link.buffer.end(), tail.begin(), tail.end());
      }
    }
  }
  void accept() {
    for (auto &[key, rule] : rules) {
      if (streams.size() >= maxPeers || latest >= UINT32_MAX ||
          buffered > 512 * 1024)
        return;
      auto client = rule.listener.acceptOne();
      if (!client)
        continue;
      auto id = ++latest;
      auto &link = streams[id];
      link.socket = std::move(client);
      link.rule = key;
      ++rule.stats.active;
      ++rule.stats.connections;
      push(id, Packet(Connect).number(id, 4).number(rule.stats.target, 2));
    }
  }
  bool progress(uint32_t id, Link &link) {
    if (!link.ready) {
      if (Clock::now() > link.deadline)
        return false;
      if (!host)
        return true;
      auto connected = link.socket.connected();
      if (!connected)
        return true;
      if (connected < 0)
        return false;
      link.ready = true;
      push(id, Packet(Connected).number(id, 4));
    }
    if (!link.buffer.empty()) {
      int n = link.socket.write(link.buffer);
      if (n < 0)
        return false;
      if (n > 0) {
        if (!host)
          rules.at(link.rule).stats.received += n;
        link.buffer.erase(link.buffer.begin(), link.buffer.begin() + n);
        push(id, Packet(Credit).number(id, 4).number(n, 4));
      }
    }
    if (link.inEof && link.buffer.empty() && !link.flushed) {
      link.flushed = true;
      if (!link.socket.finish())
        return false;
    }
    for (int i = 0;
         i < 4 && !link.outEof && link.debt < window && buffered < 512 * 1024;
         ++i) {
      std::array<uint8_t, maxData> block;
      int n = link.socket.read(std::span<uint8_t>(block).first(
          std::min(window - link.debt, maxData)));
      if (n == -2) {
        link.outEof = true;
        push(id, Packet(Shutdown).number(id, 4));
      } else if (n < 0)
        return false;
      else if (n == 0)
        break;
      else {
        if (!host)
          rules.at(link.rule).stats.sent += n;
        link.debt += n;
        push(id, Packet(Data).number(id, 4).bytes(
                     std::span<const uint8_t>(block.data(), size_t(n))));
      }
    }
    return true;
  }
  bool pump() {
    if (!active)
      return false;
    try {
      flush();
      for (unsigned i = 0; i < 64 && buffered < 1024 * 1024; ++i) {
        auto b = port.take();
        if (b.empty())
          break;
        receive(Cursor(std::move(b)));
      }
      if (confirmed) {
        if (!port.online()) {
          stop();
          return false;
        }
        if (!host)
          accept();
        for (auto it = streams.begin(); it != streams.end();) {
          auto &[id, link] = *it++;
          if (!progress(id, link))
            finish(id, true,
                   link.ready ? TcpStatus::Network : TcpStatus::Unreachable);
          else if (link.flushed && link.outEof && !link.debt)
            finish(id, false);
        }
      }
      flush();
      return true;
    } catch (...) {
      stop();
      return false;
    }
  }
};
PortSharing::PortSharing(DataPort &wire, bool host, uint32_t rights,
                         Targets allowed, bool personal)
    : p(std::make_unique<Impl>(wire, host, rights, std::move(allowed), personal)) {}
PortSharing::~PortSharing() = default;
bool PortSharing::ready() const { return p->active && p->confirmed; }
Targets PortSharing::targets() const {
  return p->confirmed ? p->allowed : Targets{};
}
bool PortSharing::personal() const { return ready() && p->owner; }
bool PortSharing::permits(uint16_t target) const {
  return target && ready() && (p->owner || p->allowed.contains(target));
}
TcpStatus PortSharing::start(uint32_t id, uint16_t local, uint16_t target) {
  if (!id || !local || p->host || !permits(target))
    return TcpStatus::Denied;
  if (p->rules.contains(id))
    return TcpStatus::Busy;
  if (p->rules.size() >= 16)
    return TcpStatus::Limit;
  Rule rule;
  if (!rule.listener.listenAt(local) || rule.listener.boundPort() != local)
    return TcpStatus::Busy;
  rule.stats = {TcpStatus::Listening, local, target};
  p->rules.emplace(id, std::move(rule));
  return TcpStatus::Listening;
}
bool PortSharing::remove(uint32_t id) try {
  return p->remove(id);
} catch (...) {
  p->stop();
  return false;
}
bool PortSharing::poll() { return p->pump(); }
ForwardStats PortSharing::stats(uint32_t id) const {
  auto i = p->rules.find(id);
  return i == p->rules.end() ? ForwardStats{} : i->second.stats;
}
unsigned PortSharing::connections() const {
  return unsigned(p->streams.size());
}
void PortSharing::revoke() { p->stop(); }
} // namespace zeph
