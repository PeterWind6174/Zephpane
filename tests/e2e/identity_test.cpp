#include "identity.h"
#include "pair-code.h"
#include "trust.h"
#include "lan-presence.h"
#include <iostream>
using namespace zeph;
#define VERIFY(x)                                                              \
  if (!(x)) {                                                                  \
    std::cerr << "failed check " << __LINE__ << "\n";                          \
    return 1;                                                                  \
  }
int main() {
  DeviceKey a, b;
  constexpr uint32_t lanIp = 0xc0a85819;
  auto hint = lan::presence(a, lanIp, 48730, 2000);
  VERIFY(lan::verified(hint, lanIp, a.publicId(), 2000) == 2000);
  VERIFY(!lan::verified(hint, lanIp, b.publicId(), 2000));
  VERIFY(!lan::verified(hint, lanIp + 1, a.publicId(), 2000));
  VERIFY(!lan::verified(hint, lanIp, a.publicId(), 2121));
  VERIFY(!lan::verified(hint, lanIp, a.publicId(), 1879));
  hint[4] ^= 1;
  VERIFY(!lan::verified(hint, lanIp, a.publicId(), 2000));
  auto sdp = [](const std::string &key) {
    Bytes32 bytes{};
    unhex(key, bytes.data(), bytes.size());
    return "v=0\r\na=fingerprint:sha-256 " +
           hex(bytes.data(), bytes.size(), true) + "\r\n";
  };
  const auto s1 = sdp(a.publicId()), s2 = sdp(b.publicId());
  Bytes32 parsed{};
  VERIFY(certificate(s1, parsed));
  VERIFY(certificate(s2 + s2, parsed));
  VERIFY(!certificate(s1 + s2, parsed));
  VERIFY(!certificate("s=" + s1.substr(5), parsed));
  VERIFY(!certificate(s1.substr(0, s1.size() - 3), parsed));
  VERIFY(!certificate(s1.substr(0, s1.size() - 2) + "0", parsed));
  auto broken = s2;
  broken[broken.find(':', broken.find("sha-256"))] = 'A';
  VERIFY(!certificate(broken, parsed));
  Handshake host(true, a, {}), viewer(false, b, {});
  auto x = host.start(s1, s2), y = viewer.start(s2, s1);
  std::string u, v, t;
  VERIFY(host.receive(y, u) && viewer.receive(x, v));
  VERIFY(!host.complete() && host.peerKey().empty());
  VERIFY(host.receive(v, t) && viewer.receive(u, t));
  VERIFY(host.complete() && viewer.complete());
  VERIFY(host.pairCode() == viewer.pairCode() && host.pairCode().size() == 49);
  {
    auto code = PairCode::generate();
    VERIFY(code.size() == 6 && code.find_first_not_of("0123456789") == code.npos);
    for (int mode = 0; mode < 5; ++mode) {
      PairCode pc, mac;
      const auto message = pc.offer(host.pairCode(), "004260");
      VERIFY(message.size() == 64 && pc.offer(host.pairCode(), code).empty());
      auto binding = viewer.pairCode();
      if (mode == 2)
        binding[0] = binding[0] == 'A' ? 'B' : 'A';
      auto response = mac.answer(binding, mode == 1 ? "004261" : "004260", message);
      VERIFY(response.size() == 128);
      if (mode == 3)
        response.pop_back();
      auto receipt = pc.accept(response);
      VERIFY(!receipt.empty() == (mode == 0 || mode == 4));
      VERIFY(pc.accept(response).empty());
      if (mode == 4)
        receipt = response.substr(64);
      VERIFY(mac.confirmed(receipt) == (mode == 0));
      VERIFY(!mac.confirmed(receipt));
    }
    PairCode bad;
    VERIFY(bad.offer(host.pairCode(), "12 345").empty());
    VERIFY(bad.offer("", code).empty());
  }
  VERIFY(host.peerKey() == b.publicId() && viewer.peerKey() == a.publicId());
  VERIFY(host.sameCertificate(s2 + s2) && !host.sameCertificate(s1));
  VERIFY(!host.receive(v, t) && !host.complete());
  Handshake reordered(true, a, {});
  reordered.start(s1, s2);
  VERIFY(!reordered.receive(v, t) && !reordered.receive(y, t));
  Handshake bad(true, a, {});
  bad.start(s1, s2);
  VERIFY(!bad.receive("H2" + y, t));
  LocalTrust trust;
  constexpr int64_t now = 10000;
  auto id = b.publicId();
  {
    LocalTrust mine;
    auto grant = mine.personalOffer(id, now);
    VERIFY(grant.valid(now) && grant.personal() && !grant.agentEnabled());
    VERIFY(grant.rights == (knownRights & ~agentRights));
    VERIFY(grant.validUntil(INT64_MAX) == LocalGrant::indefinite);
    VERIFY(sessionScope(grant.rights, true) == viewingRights);
    VERIFY(mine.entries.empty() && !mine.allows(id, now));
    const auto requested = personalRights | interactiveAgent;
    VERIFY(mine.personalLimit(id, now, requested, requested) == personalRights);
    VERIFY(!mine.personalLimit(id, now, knownRights, knownRights));
    VERIFY(!mine.personalLimit(id, now, requested, Desktop));
    VERIFY(mine.personalLimit(id, now, viewingRights, viewingRights) == viewingRights);
    VERIFY(!mine.personalLimit(id, now, Input, Input));
    VERIFY(mine.rememberPersonal(id, grant, now));
    VERIFY(mine.allows(id, now) == personalRights);
    VERIFY(grant.setAgent(true) && grant.agentEnabled());
    VERIFY(!(grant.rights & AgentConnect));
    VERIFY(grant.setAgent(false) && grant.rights == personalRights);
    auto limits = grant;
    VERIFY(!limits.setLimits(0, LocalGrant::Personal));
    VERIFY(!limits.setLimits(Desktop | Audio, LocalGrant::Personal));
    VERIFY(!limits.setLimits(knownRights, LocalGrant::defaults));
    VERIFY(!limits.setLimits(standard, LocalGrant::defaults));
    VERIFY(!limits.setLimits(standard | FileReceive, LocalGrant::Personal | LocalGrant::Browse));
    VERIFY(!limits.setLimits(standard, LocalGrant::Personal | AgentConnect));
    VERIFY(limits == grant);
    const auto flags = LocalGrant::Personal | CaptureWindow | Background;
    VERIFY(limits.setLimits(standard, flags));
    VERIFY(!limits.agentEnabled() && limits.rights == standard);
    VERIFY(limits.setAgent(true) && limits.rights == (standard | Inspect | Automate));
    VERIFY(limits.setAgent(false) && limits.setAgent(true) &&
           !(limits.rights & (CaptureWindow | Background)));
    VERIFY(limits.setLimits(Desktop, flags) && !limits.agentEnabled());
    VERIFY(!limits.setAgent(true));
    VERIFY(limits.setLimits(personalRights, LocalGrant::defaults) && limits == grant);
    VERIFY(!(LocalGrant{standard, now, 30}).setLimits(personalRights, LocalGrant::defaults));
    mine.revoke(id, true);
    VERIFY(!mine.allows(id, now) && !mine.personalOffer(id, now).rights);
    VERIFY(!mine.personalOffer("unknown", now).rights);
    VERIFY(mine.remember(id, Desktop, now, 7));
    VERIFY(!mine.personalOffer(id, now).rights);
    VERIFY(!mine.personalOffer(id, now + 8 * 86400).rights);
    auto bad = grant;
    bad.options = 0;
    VERIFY(!bad.valid(now));
    bad = grant;
    bad.options |= 0x80000000;
    VERIFY(!bad.valid(now));
    bad = grant;
    bad.rights |= AgentConnect;
    VERIFY(!bad.valid(now));
    bad = grant;
    bad.options &= ~LocalGrant::OpenDocuments;
    VERIFY(!bad.valid(now));
  }
  VERIFY(!trust.remember("unknown", standard, now));
  VERIFY(!trust.remember(id, Input | Inspect, now));
  VERIFY(trust.remember(id, knownRights, now));
  VERIFY(trust.allows(id, now) == standard);
  VERIFY(!trust.allows(a.publicId(), now));
  VERIFY(!trust.allows(id, now - 1));
  VERIFY(trust.allows(id, now + LocalGrant::lifetime - 1) == standard);
  VERIFY(!trust.allows(id, now + LocalGrant::lifetime));
  for (int days : {7, 30, 90, LocalGrant::indefinite}) {
    VERIFY(trust.remember(id, knownRights, now, days, knownRights));
    const auto g = trust.entries.at(id);
    VERIFY(g.rights == (standard | optionalSavedRights));
    VERIFY(!g.valid(now - 1));
    VERIFY(g.remainingDays(now) == days);
    VERIFY(g.validUntil(now - 1) == 0);
    VERIFY(g.validUntil(now) == (days == LocalGrant::indefinite
                                      ? -1 : now + int64_t(days) * 86400));
    if (days == LocalGrant::indefinite) {
      VERIFY(g.valid(INT64_MAX));
      VERIFY(g.remainingDays(INT64_MAX) == LocalGrant::indefinite);
    } else {
      VERIFY(g.remainingDays(now + days * 86400 - 1) == 1);
      VERIFY(g.validUntil(now + days * 86400 - 1) == now + days * 86400);
      VERIFY(g.validUntil(now + days * 86400) == 0);
      auto late = g;
      late.since = INT64_MAX - 1;
      VERIFY(late.validUntil(INT64_MAX) == INT64_MAX);
      VERIFY(!g.valid(now + days * 86400));
      VERIFY(g.remainingDays(now - 1) == 0);
    }
  }
  for (int invalid : {-2, 0, 1, 31, 91, INT32_MAX})
    VERIFY(!trust.remember(id, standard, now, invalid));
  VERIFY(savedScope(standard | Audio | fileRights, Audio) == (standard | Audio));
  VERIFY(savedScope(standard, Audio) == standard);
  VERIFY(!(savedScope(knownRights, ClipFile) & ClipFile));
  VERIFY(sessionScope(knownRights, true) == (Desktop | Fusion));
  VERIFY(sessionScope(Fusion | Launch | Input, true) == Fusion);
  VERIFY(sessionScope(standard, false) == standard);
  VERIFY(trust.remember(id, Desktop | Launch, now + 5));
  VERIFY(trust.allows(id, now + 5) == Desktop);
  trust.revoke(id);
  VERIFY(!trust.allows(id, now + 5));
  std::cout << "Bound device signatures, replay and expiring local grants OK\n";
}
