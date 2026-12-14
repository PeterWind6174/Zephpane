#pragma once
#include "identity.h"
#include "policy.h"
#include <chrono>
#include <map>

namespace zeph {
inline bool deviceId(std::string_view id) {
  Bytes32 raw{};
  return unhex(id, raw.data(), raw.size()) && raw != Bytes32{} &&
         hex(raw.data(), raw.size()) == id;
}
inline int64_t utcSeconds() {
  using namespace std::chrono;
  return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

// A local grant can never authorize a remote admin operation, a new agent,
// writing back originals, port targets, or moving windows across displays.
// Data access must be selected again for persistence within a local grant.
constexpr uint32_t viewingRights = Desktop | Fusion;
constexpr uint32_t optionalSavedRights =
    Audio | ClipText | ClipImage | ClipFile | fileRights;
constexpr uint32_t savedScope(uint32_t session, uint32_t optedIn = 0) {
  return sanitize(sanitize(session) &
                  (standard | (optedIn & optionalSavedRights)));
}
constexpr uint32_t sessionScope(uint32_t allowed, bool viewOnly) {
  return sanitize(viewOnly ? (allowed & viewingRights) : allowed);
}
struct LocalGrant {
  static constexpr int indefinite = -1;
  static constexpr int defaultDays = 30;
  static constexpr int64_t lifetime = 30 * 86400;
  uint32_t rights = 0;
  int64_t since = 0;
  int days = defaultDays;
  bool operator==(const LocalGrant &) const = default;
  static constexpr bool period(int days) {
    return days == 7 || days == defaultDays || days == 90 || days == indefinite;
  }
  static constexpr bool current(int64_t start, int days, int64_t now) {
    return start > 0 && start <= now && period(days) &&
           (days == indefinite || now - start < int64_t(days) * 86400);
  }
  bool valid(int64_t now) const {
    return current(since, days, now) && (rights & viewingRights) &&
           rights == savedScope(rights, optionalSavedRights);
  }
  // Local display only. Keep the end exclusive, including on the last day.
  // Return 0 for expired or invalid records and -1 for an indefinite grant.
  int64_t validUntil(int64_t now) const {
    if (!valid(now))
      return 0;
    if (days == indefinite)
      return indefinite;
    const int64_t span = int64_t(days) * 86400;
    return since > INT64_MAX - span ? INT64_MAX : since + span;
  }
  int remainingDays(int64_t now) const {
    if (!valid(now))
      return 0;
    return days == indefinite ? indefinite : days - int((now - since) / 86400);
  }
};
struct LocalTrust {
  std::map<std::string, LocalGrant> entries;
  uint32_t allows(const std::string &peer, int64_t now) const {
    auto i = entries.find(peer);
    if (!deviceId(peer) || i == entries.end() || !i->second.valid(now))
      return 0;
    return i->second.rights;
  }
  bool remember(const std::string &peer, uint32_t rights, int64_t now,
                int days = LocalGrant::defaultDays, uint32_t optedIn = 0) {
    LocalGrant grant{savedScope(rights, optedIn), now, days};
    if (!deviceId(peer) || !grant.valid(now))
      return false;
    std::erase_if(entries,
                  [now](auto &item) { return !item.second.valid(now); });
    if (entries.size() >= 32 && !entries.contains(peer))
      return false;
    entries[peer] = grant;
    return true;
  }
  void revoke(const std::string &peer) { entries.erase(peer); }
};
} // namespace zeph
