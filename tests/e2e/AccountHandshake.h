#pragma once

// Only included by the two offscreen test binaries. Exchange a digest with
// the local driver so mismatched confirmations cannot open even a mock peer.
#include "agent-invitation.h"
#include <QCryptographicHash>
#include <QString>
#include <iostream>

// A view-only receipt can be used for a single manual control session
// without changing the next automatic session. A separate HD request must
// not include automation, file, sound, clipboard or port permissions.
struct AccountRound {
  uint32_t ceiling;
  uint32_t grant;
  bool quick;
  bool watch;
  const char *view;
  static constexpr int count(bool viewOnly, bool personal = false) {
    return personal || viewOnly ? 5 : 8;
  }
  static constexpr uint32_t ownerScope(int n) {
    using namespace zeph;
    if (n == 4)
      return (personalRights | interactiveAgent) & ~(CaptureWindow | Forward);
    return personalRights | (n == 3 ? interactiveAgent : 0u);
  }
  static AccountRound get(bool viewOnly, int n, bool personal = false) {
    using namespace zeph;
    if (personal) {
      const auto mask = ownerScope(n);
      if (n == 2)
        return {viewingRights, viewingRights, true, true, "desktop"};
      return {mask, mask, true, false, n == 3 ? "hd" : "standard"};
    }
    if (viewOnly) {
      if (n == 3)
        return {standard, standard, false, false, "standard"};
      return {viewingRights, viewingRights, n != 1, true, "standard"};
    }
    switch (n) {
    case 1:
      return {knownRights, standard, false, false, "standard"};
    case 2:
      return {viewingRights, viewingRights, true, true, "desktop"};
    case 3:
      // The preceding desktop visit was watch-only. Both peers should see
      // the original control workspace again when no view is requested.
      return {standard, standard, true, false, "standard"};
    case 4:
      return {knownRights, standard | agentSession(false, true), false, false,
              "standard"};
    case 5:
      return {agentSession(false, true), agentSession(false, true), true, false,
              "standard"};
    case 6:
      return {standard | Layout, standard | Layout, false, false, "hd"};
    default:
      return {standard, standard, true, false, "standard"};
    }
  }
};

inline void accountChallenge(const std::string &code) {
  auto digest = QCryptographicHash::hash(QByteArray::fromStdString(code),
                                         QCryptographicHash::Sha256);
  std::cout << "fixture-proof " << digest.toHex().toStdString() << std::endl;
}
