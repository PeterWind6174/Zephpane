#include "identity.h"
#include "trust.h"
#include <iostream>
using namespace zeph;
#define VERIFY(x)                                                              \
  if (!(x)) {                                                                  \
    std::cerr << "failed check " << __LINE__ << "\n";                          \
    return 1;                                                                  \
  }
int main() {
  DeviceKey a, b;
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
  VERIFY(!trust.remember("unknown", standard, now));
  VERIFY(!trust.remember(id, Input | Inspect, now));
  VERIFY(trust.remember(id, knownRights, now));
  VERIFY(trust.allows(id, now) == standard);
  VERIFY(!trust.allows(a.publicId(), now));
  VERIFY(!trust.allows(id, now - 1));
  VERIFY(trust.allows(id, now + LocalGrant::lifetime - 1) == standard);
  VERIFY(!trust.allows(id, now + LocalGrant::lifetime));
  VERIFY(trust.remember(id, Desktop | Launch, now + 5));
  VERIFY(trust.allows(id, now + 5) == Desktop);
  trust.revoke(id);
  VERIFY(!trust.allows(id, now + 5));
  std::cout << "Bound device signatures, replay and expiring local grants OK\n";
}
