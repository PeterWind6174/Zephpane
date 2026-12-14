#pragma once

// Only included by the two offscreen test binaries. Exchange a digest with
// the local driver so mismatched confirmations cannot open even a mock peer.
#include <QCryptographicHash>
#include <QString>
#include <iostream>

inline void accountChallenge(const std::string &code) {
  auto digest = QCryptographicHash::hash(QByteArray::fromStdString(code),
                                         QCryptographicHash::Sha256);
  std::cout << "fixture-proof " << digest.toHex().toStdString() << std::endl;
}
