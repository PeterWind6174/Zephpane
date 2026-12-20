#pragma once
#include "AccountHandshake.h"
#include "route-card.h"

// Replace the Host worker with a synthetic control endpoint. No installed
// identities, desktop, input, files, real application sources or automation.
// QuickAccount, the encrypted store, the client broker, WebRTC, the Mac model
// and both sides' session transitions are the ordinary implementations.
struct AccountHostFixture {
  std::string binding;
  int run(Workspace &home, int n, bool viewOnly, bool personal, bool pairAgain) {
    using namespace zeph;
    auto &service = home.account;
    const auto [expected, rights, quick, watch, view] = AccountRound::get(viewOnly, n, personal);
    const bool extra = n > 1 && !quick;
    const bool handoff = !personal && !viewOnly && n == 4;
    const bool agent = !personal && !viewOnly && n == 5;
    const auto saved = personal ? AccountRound::ownerScope(n)
                                : viewOnly ? viewingRights : standard;
    if (!service || !service->ready() || service->temporary() ||
        service->personal() != personal ||
        !deviceId(service->binding()) || service->ceiling() != expected ||
        (!binding.empty() && service->binding() != binding))
      return 1;
    binding = service->binding();
    auto peer = service->attach();
    std::string codes;
    bool admitted = false;
    QElapsedTimer clock;
    clock.start();
    while (!home.cancel && clock.elapsed() < 30000) {
      for (auto &ev : service->pump(*peer)) {
        if (ev.kind == Event::Fault) {
          if (!admitted)
            return 2;
          home.returnAccount = true;
          return 0;
        }
        if (ev.kind == Event::Pair) {
          if (peer->remoteKey() != service->peerIdentity() || ev.text.empty())
            return 3;
          codes = ev.text;
          accountChallenge(codes);
        }
        if (ev.kind != Event::Control)
          continue;
        auto packet = QJsonDocument::fromJson(QByteArray::fromStdString(ev.text)).object();
        if (admitted) {
          if (packet["action"] == "goodbye") {
            if (handoff) {
              std::lock_guard lock(home.trustMutex);
              auto grants = loadTrust(home.state, TrustDomain::Account);
              if (!home.agentInvite.offer(true, binding,
                      packet["agentNonce"].toString().toStdString(),
                      grants.entries.at(binding), rights,
                      uint32_t(packet["agentMask"].toInt()), GetTickCount64(),
                      utcSeconds()))
                return 12;
            }
            home.returnAccount = true;
            return 0;
          }
          if (packet["action"] == "test-revoke" && n == AccountRound::count(viewOnly, personal)) {
            std::lock_guard lock(home.trustMutex);
            auto records = loadTrust(home.state, TrustDomain::Account);
            records.revoke(binding, personal);
            if (!saveTrust(home.state, records, TrustDomain::Account))
              return 4;
            peer->finish(R"({"type":"trustInvalid"})");
            return 0;
          }
          continue;
        }
        if (codes.empty() || packet["action"] != "confirm" ||
            packet["personal"].toBool() != personal ||
            packet["version"].toInt() != (agent ? 4 : watch ? 3 : 2) ||
            packet["view"] != view || packet["viewOnly"].toBool() != watch ||
            packet["quick"].toBool() != quick || !packet["remember"].toBool() ||
            packet["fresh"].toBool() != (extra || (pairAgain && n == 1)) ||
            packet["retain"].toBool() != extra)
          return 5;
        {
          std::lock_guard lock(home.trustMutex);
          if (!loadTrust(home.state).entries.empty())
            return 6;
          auto grants = loadTrust(home.state, TrustDomain::Account);
          if (n == 1) {
            if (!grants.entries.empty() ||
                !(personal ? grants.rememberPersonal(binding, LocalGrant::owner(utcSeconds()),
                                                     utcSeconds())
                           : grants.remember(binding, saved, utcSeconds(), 7)) ||
                !saveTrust(home.state, grants, TrustDomain::Account))
              return 7;
          } else if (grants.allows(binding, utcSeconds()) != saved)
            return 8;
          if (agent && !home.agentInvite.consume(true, binding,
                  packet["agentNonce"].toString().toStdString(),
                  grants.entries.at(binding), uint32_t(packet["agentMask"].toInt()),
                  GetTickCount64(), utcSeconds()))
            return 13;
          home.grantPeer = binding;
        }
        const bool desktop = packet["view"] == "desktop";
        const auto signer = loadHostKey(home.state);
        const auto proof = card::sign(*signer, binding);
        if (!card::matches(signer->publicId(), binding, proof))
          return 11;
        const QJsonObject reset{
            {"routeProof", QString::fromStdString(proof)},
            {"agentSession", agent}, {"background", agent},
            {"type", "reset"}, {"epoch", 1}, {"revision", 1},
            {"device", "{01020304-0000-0000-0000-000000000001}"},
            {"mode", desktop ? "desktop" : "fusion"}, {"rights", qint64(rights)},
            {"remembered", true}, {"viewOnly", watch}, {"quickEntry", quick},
            {"retained", extra}, {"personal", personal},
            {"trustDays", personal ? LocalGrant::indefinite : 7}, {"trustScope", int(saved)}};
        if (!peer->send(QJsonDocument(reset).toJson(QJsonDocument::Compact).toStdString()))
          return 9;
        home.access = shareAccess(rights);
        home.stage = Workspace::Stage::Sharing;
        admitted = true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    return 10;
  }
};
