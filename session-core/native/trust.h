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

// A saved local permission is a ceiling. Extra capabilities are intentionally
// session-only. These records cannot be used as account or support tickets.
struct LocalGrant {
  static constexpr int64_t lifetime = 30 * 86400;
  uint32_t rights = 0;
  int64_t since = 0;
  bool valid(int64_t now) const {
    return since > 0 && since <= now && now - since < lifetime &&
           (rights & (Desktop | Fusion)) &&
           rights == (sanitize(rights) & standard);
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
  bool remember(const std::string &peer, uint32_t rights, int64_t now) {
    LocalGrant grant{sanitize(rights) & standard, now};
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
