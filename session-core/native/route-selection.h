#pragma once

#include <chrono>
#include <optional>
#include <string_view>

namespace zeph::ice {
// A brief disconnection can recover on the already authenticated DTLS
// association. Never extend the deadline with repeated state notifications.
// A failed/closed transport or a revoked grant still terminates immediately.
class Interruption {
public:
  using Time = std::chrono::steady_clock::time_point;
  enum class Result { Unchanged, Hold, Rejoined, Terminate };

private:
  std::optional<Time> since;

public:
  bool expired(Time now) const {
    return since && (now < *since || now - *since >= std::chrono::seconds(12));
  }
  Result update(bool up, bool protectedSession, Time now) {
    if (expired(now))
      return Result::Terminate;
    if (up) {
      if (!since)
        return Result::Unchanged;
      since.reset();
      return protectedSession ? Result::Rejoined : Result::Terminate;
    }
    if (!protectedSession)
      return Result::Terminate;
    if (since)
      return Result::Unchanged;
    since = now;
    return Result::Hold;
  }
};

// Order only different path classes. Within a class keep libwebrtc's
// network cost, priority, connectivity and RTT comparisons.
enum class Path {
  Lan,
  IPv6,
  IPv4,
  DirectTcp,
  TurnUdp,
  TurnTcp,
  TurnTls,
  TurnUnknown
};
constexpr Path path(bool relay, bool privateHosts, bool ipv6,
                    std::string_view protocol) {
  if (relay) {
    if (protocol == "udp")
      return Path::TurnUdp;
    if (protocol == "tcp")
      return Path::TurnTcp;
    if (protocol == "tls" || protocol == "ssltcp")
      return Path::TurnTls;
    return Path::TurnUnknown;
  }
  if (protocol != "udp")
    return Path::DirectTcp;
  if (privateHosts)
    return Path::Lan;
  return ipv6 ? Path::IPv6 : Path::IPv4;
}
// Check both ends of the selected ICE pair, before replacing either protocol
// with a TURN transport. A relay can advertise UDP candidates even when its
// actual connection to the client is TCP or TLS.
constexpr bool directUdp(std::string_view a, std::string_view b,
                         std::string_view localProtocol,
                         std::string_view remoteProtocol) {
  const auto direct = [](std::string_view type) {
    return type == "host" || type == "srflx" || type == "prflx";
  };
  return direct(a) && direct(b) && localProtocol == "udp" &&
         remoteProtocol == "udp";
}
constexpr bool relayed(Path kind) { return kind >= Path::TurnUdp; }
constexpr bool streamRelay(Path kind) {
  return kind == Path::TurnTcp || kind == Path::TurnTls;
}

// A new connection must remain viable for a short interval before replacing
// a working one. Losing a candidate resets its timer, even on address reuse.
template <class Link> class Upgrade {
  using Clock = std::chrono::steady_clock;
  const Link *candidate{};
  Clock::time_point since{};

public:
  static constexpr std::chrono::milliseconds hold{350};
  void forget(const Link *link) {
    if (candidate == link)
      candidate = nullptr;
  }
  bool stable(const Link *link, Clock::time_point now) {
    if (link != candidate) {
      candidate = link;
      since = now;
    }
    return candidate && now - since >= hold;
  }
};
} // namespace zeph::ice
