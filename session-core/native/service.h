#pragma once
#include "peer.h"
#include "policy.h"
#include <charconv>
#include <stdexcept>

extern "C" {
struct Service;
struct ReleasePass;
const ReleasePass *zp_release_pass(const Service *);
void zp_release_free(const ReleasePass *);
Service *zp_service_new(bool, const uint8_t *, const uint8_t *, const uint8_t *,
                        size_t);
Service *zp_service_next(const Service *, const uint8_t *);
Service *zp_service_lobby(const Service *, const uint8_t *);
void zp_service_free(Service *);
void zp_service_forget_login(const Service *);
bool zp_service_command(const Service *, bool, const uint8_t *, size_t);
bool zp_service_valid(const Service *);
bool zp_service_network_lost(const Service *);
int zp_service_poll(const Service *, uint8_t *, size_t);
}

namespace zeph {
// Each attempt has fresh queues, a trust realm and a WebRTC certificate. Until
// attach() the caller consumes public status and presents decisions. Afterwards
// poll() enforces expiry, handles signaling, and forwards ordinary peer events.
class ServiceClient {
  std::unique_ptr<Service, decltype(&zp_service_free)> handle{nullptr,
                                                              zp_service_free};
  std::unique_ptr<DeviceKey> key;
  ServiceRoute route;
  bool host{}, allowed{}, attached{}, temp{}, owner{}, canReturn{};
  std::string pairBinding;
  uint32_t rights{};
  std::vector<uint8_t> bytes = std::vector<uint8_t>(128 * 1024);
  std::string reason;
  bool parse(std::string_view data) {
    auto line = [&]() -> std::string_view {
      auto n = data.find('\n');
      if (n == data.npos)
        throw std::invalid_argument("truncated ticket");
      auto part = data.substr(0, n);
      data.remove_prefix(n + 1);
      return part;
    };
    auto row = line();
    if (row.size() != 192 ||
        !unhex(row.substr(0, 64), route.realm.data(), 32) ||
        !unhex(row.substr(64, 64), route.remoteDevice.data(), 32) ||
        !unhex(row.substr(128, 64), route.remoteFingerprint.data(), 32))
      return false;
    row = line();
    auto parsed = std::from_chars(row.data(), row.data() + row.size(), rights);
    if (parsed.ec != std::errc() || parsed.ptr != row.data() + row.size() ||
        rights != sanitize(rights) || !(rights & (Desktop | Fusion)))
      return false;
    row = line();
    if (row != "0" && row != "1" && row != "2")
      return false;
    temp = row == "1";
    owner = row == "2";
    if ((temp && (rights & agentRights)) || (owner && (rights & AgentConnect)))
      return false;
    pairBinding = std::string(line());
    Bytes32 digest{};
    if (temp ? !pairBinding.empty()
             : (!unhex(pairBinding, digest.data(), digest.size()) ||
                digest == Bytes32{} || hex(digest.data(), digest.size()) != pairBinding))
      return false;
    row = line();
    if (row == "relay")
      route.mode = RouteMode::Relay;
    else if (row == "auto")
      route.mode = RouteMode::Automatic;
    else if (row != "direct")
      return false;
    if (!data.empty()) {
      route.username = std::string(line());
      route.password = std::string(line());
      while (!data.empty())
        route.servers.emplace_back(line());
    }
    return true;
  }
  char next() {
    if (!reason.empty())
      return 'E';
    int n = zp_service_poll(handle.get(), bytes.data(), bytes.size() - 1);
    if (n < 0) {
      reason = "closed";
      return 'E';
    }
    if (!n)
      return 0;
    bytes[n] = 0;
    if (bytes[0] == 'E')
      reason.assign(reinterpret_cast<const char *>(bytes.data() + 1), n - 1);
    return static_cast<char>(bytes[0]);
  }
  const char *text() const {
    return reinterpret_cast<const char *>(bytes.data() + 1);
  }

public:
  const ReleasePass *releasePass() const {
    return handle ? zp_release_pass(handle.get()) : nullptr;
  }
  ServiceClient(bool isHost, std::unique_ptr<DeviceKey> device,
                const std::string &json, bool loopbackTest = false,
                bool reusable = false)
      : key(std::move(device)), host(isHost), canReturn(reusable) {
    route.allowLoopback = loopbackTest;
    if (key)
      handle.reset(zp_service_new(
          host, key->seed.data(), route.local.fingerprint().data(),
          reinterpret_cast<const uint8_t *>(json.data()), json.size()));
    if (!handle)
      throw std::invalid_argument("invalid account configuration");
  }
  void forgetLogin() {
    if (handle)
      zp_service_forget_login(handle.get());
  }
  bool command(const std::string &json) {
    return !attached && reason.empty() &&
           zp_service_command(handle.get(), false,
                              reinterpret_cast<const uint8_t *>(json.data()),
                              json.size());
  }
  std::string poll() {
    if (!attached && allowed && reason.empty() &&
        !zp_service_valid(handle.get()))
      reason = "account-closed";
    if (attached || allowed || !reason.empty())
      return {};
    char kind = next();
    if (kind == 'J')
      return text();
    if (kind == 'R') {
      try {
        allowed = parse(text());
      } catch (...) {
        allowed = false;
      }
      std::fill(bytes.begin(), bytes.end(), 0);
      if (!allowed)
        reason = "invalid-ticket";
    } else if (kind && kind != 'E')
      reason = "unexpected-record";
    return {};
  }
  bool ready() const {
    return !attached && allowed && reason.empty() &&
           zp_service_valid(handle.get());
  }
  uint32_t ceiling() const { return rights; }
  bool temporary() const { return temp; }
  bool personal() const { return owner; }
  const std::string &binding() const { return pairBinding; }
  std::string peerIdentity() const {
    return allowed ? hex(route.remoteDevice.data(), route.remoteDevice.size())
                   : std::string{};
  }
  std::string error() const { return reason; }
  std::unique_ptr<Peer> attach() {
    if (!ready())
      throw std::runtime_error("account session unavailable");
    auto p = std::make_unique<Peer>(host, *key, route);
    attached = true;
    std::fill(route.password.begin(), route.password.end(), '\0');
    route.username.clear();
    if (!canReturn || (host && temp))
      key.reset();
    return p;
  }
  // Called only by the local owner after all media, input and files from
  // the previous peer have been closed. The actor retains the original
  // device lease. It never retains a password or reuses an ICE credential.
  bool returnToLobby() {
    if (!attached || temp || !canReturn || !key || pairBinding.empty())
      return false;
    return refresh(!host);
  }
  // Called after the viewer destroys its peer. Also handles cancellation
  // before attach and discards every permission from temporary assistance.
  bool refreshViewerLogin() {
    return !host && canReturn && key && refresh(true);
  }
private:
  bool refresh(bool lobbyOnly) {
    ServiceRoute nextRoute;
    nextRoute.allowLoopback = route.allowLoopback;
    auto *nextHandle = (lobbyOnly ? zp_service_lobby : zp_service_next)(
        handle.get(), nextRoute.local.fingerprint().data());
    if (!nextHandle)
      return false;
    handle.reset(nextHandle);
    route = std::move(nextRoute);
    std::fill(bytes.begin(), bytes.end(), 0);
    reason.clear();
    owner = temp = false;
    pairBinding.clear();
    rights = 0;
    attached = allowed = false;
    return true;
  }
public:
  std::vector<Event> pump(Peer &peer) {
    auto fail = [this]() {
      reason = !host && attached && owner && !temp && zp_service_network_lost(handle.get())
                   ? "network" : "account-closed";
      return std::vector<Event>{{Event::Fault, reason}};
    };
    if (!attached || !reason.empty() || !zp_service_valid(handle.get()))
      return fail();
    std::vector<Event> events;
    for (int i = 0; i < 24; ++i) {
      char kind = next();
      if (!kind)
        break;
      if (kind == 'S') {
        if (!peer.acceptSignal(text()))
          return fail();
      } else if (kind == 'J')
        events.push_back({Event::ServiceStatus, text()});
      else
        return fail();
    }
    for (auto &event : peer.poll()) {
      if (event.kind == Event::Signal) {
        if (!zp_service_command(
                handle.get(), true,
                reinterpret_cast<const uint8_t *>(event.text.data()),
                event.text.size()))
          return fail();
      } else
        events.push_back(std::move(event));
    }
    if (!zp_service_valid(handle.get()))
      return fail();
    return events;
  }
};
} // namespace zeph
