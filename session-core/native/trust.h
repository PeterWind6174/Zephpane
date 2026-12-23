#pragma once
#include "identity.h"
#include "policy.h"
#include <chrono>
#include <map>
#include <set>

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

// Keep the original limited receipts strict. Never infer ownership from an
// old indefinite grant, a device name, or a combination of permission bits.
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
constexpr uint32_t personalRights = standard | dataRights | Layout;
constexpr uint32_t interactiveAgent = agentRights & ~AgentConnect;
static_assert((personalRights & agentRights) == 0);
static_assert((personalRights | agentRights) == knownRights);

struct LocalGrant {
  static constexpr int indefinite = -1;
  static constexpr int defaultDays = 30;
  static constexpr int64_t lifetime = 30 * 86400;
  uint32_t rights = 0;
  int64_t since = 0;
  int days = defaultDays;
  // Host-local file policy never travels in an agent or temporary ticket.
  enum Option : uint32_t {
    Personal = 1, Browse = 2, OpenDocuments = 4, WriteBack = 8, Recycle = 16
  };
  static constexpr uint32_t defaults = Personal | Browse | OpenDocuments | WriteBack;
  // These additional option bits are denials, even when the master Agent
  // switch is off. Re-enabling it must not erase a prior restriction.
  static constexpr uint32_t agentDenials = CaptureWindow | Automate | Background;
  uint32_t options{};
  bool operator==(const LocalGrant &) const = default;
  bool personal() const { return options & Personal; }
  // A legacy account pairing may be converted only by an explicit decision
  // on Windows. Keep its original lifetime and all file/Agent restrictions.
  uint32_t hdUpgradeScope(int64_t now) const {
    return !options && days == indefinite && valid(now) &&
                   granted(rights, Input | Fusion)
               ? rights | Layout : 0u;
  }
  bool agentEnabled() const { return personal() && (rights & Inspect); }
  static LocalGrant owner(int64_t now) {
    return {personalRights, now, indefinite, defaults};
  }
  bool setAgent(bool enable) {
    if (!personal() || !valid(since) || (enable && !granted(rights, Input | Fusion)))
      return false;
    rights = (rights & ~agentRights) | (enable ? interactiveAgent & ~options : 0u);
    return true;
  }
  bool setLimits(uint32_t human, uint32_t flags) {
    if (!personal() || !valid(since) || (human & ~personalRights) ||
        (flags & ~(defaults | Recycle | agentDenials)) || !(flags & Personal) ||
        (!(human & Input) && (human & ~viewingRights)) ||
        ((flags & (Browse | Recycle)) && !granted(human, fileRights)) ||
        ((flags & OpenDocuments) && !granted(human, FileReceive | Launch)))
      return false;
    auto proposed = *this;
    proposed.rights = human;
    proposed.options = flags;
    if (agentEnabled() && granted(human, Input | Fusion))
      proposed.rights |= interactiveAgent & ~flags;
    if (!proposed.valid(since))
      return false;
    *this = proposed;
    return true;
  }
  static constexpr bool period(int days) {
    return days == 7 || days == defaultDays || days == 90 || days == indefinite;
  }
  static constexpr bool current(int64_t start, int days, int64_t now) {
    return start > 0 && start <= now && period(days) &&
           (days == indefinite || now - start < int64_t(days) * 86400);
  }
  bool valid(int64_t now) const {
    if (!current(since, days, now) || !(rights & viewingRights))
      return false;
    if (!options)
      return rights == savedScope(rights, optionalSavedRights);
    return personal() && days == indefinite && !(options & ~(defaults | Recycle | agentDenials)) &&
           sanitize(rights) == rights && !(rights & AgentConnect) &&
           (!(rights & agentRights) || granted(rights, Inspect | Input | Fusion)) &&
           !(rights & options & agentDenials) &&
           (!(options & (Browse | OpenDocuments | Recycle)) || (rights & FileReceive)) &&
           (!(options & WriteBack) ||
            ((options & OpenDocuments) && (rights & FileSend)));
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
  // Revoking a device on this host must survive a fresh sign-in by the
  // same account. LAN pairing still requires a new interactive approval.
  std::set<std::string> blocked;
  uint32_t allows(const std::string &peer, int64_t now) const {
    auto i = entries.find(peer);
    if (!deviceId(peer) || blocked.contains(peer) || i == entries.end() ||
        !i->second.valid(now))
      return 0;
    return i->second.rights;
  }
  bool remember(const std::string &peer, uint32_t rights, int64_t now,
                int days = LocalGrant::defaultDays, uint32_t optedIn = 0,
                bool account = false) {
    LocalGrant grant{savedScope(rights, optedIn), now, days};
    if (!deviceId(peer) || !grant.valid(now))
      return false;
    std::erase_if(entries, [&](const auto &item) {
      const auto expired = !item.second.valid(now);
      if (expired && account)
        blocked.insert(item.first);
      return expired;
    });
    if (entries.size() >= 32 && !entries.contains(peer))
      return false;
    entries[peer] = grant;
    blocked.erase(peer);
    return true;
  }
  // Call only after the signed same-account request and both identities
  // have been verified. An expired or restricted grant is never widened.
  LocalGrant personalOffer(const std::string &peer, int64_t now) const {
    if (!deviceId(peer) || blocked.contains(peer) || now <= 0)
      return {};
    if (auto i = entries.find(peer); i != entries.end())
      return i->second.valid(now) && i->second.personal() ? i->second : LocalGrant{};
    return entries.size() < 32 ? LocalGrant::owner(now) : LocalGrant{};
  }
  uint32_t personalLimit(const std::string &peer, int64_t now, uint32_t requested,
                         uint32_t offered) const {
    if (requested != offered || (requested & AgentConnect) ||
        sanitize(requested) != requested)
      return 0;
    const auto allowed = sanitize(requested & personalOffer(peer, now).rights);
    return (allowed & viewingRights) ? allowed : 0;
  }
  bool rememberPersonal(const std::string &peer, LocalGrant grant, int64_t now) {
    if (!deviceId(peer) || !grant.personal() || !grant.valid(now) ||
        (!entries.contains(peer) && entries.size() >= 32))
      return false;
    entries[peer] = grant;
    blocked.erase(peer);
    return true;
  }
  void revoke(const std::string &peer, bool preventAutomatic = false) {
    if (preventAutomatic && entries.contains(peer))
      blocked.insert(peer);
    entries.erase(peer);
  }
};
} // namespace zeph
