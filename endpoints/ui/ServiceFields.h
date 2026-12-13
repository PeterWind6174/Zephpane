#pragma once

#include <QRegularExpression>
#include <QUrl>

// Match the self-hosted service's canonical encodings before consulting
// Keychain or opening a DPAPI profile. The service validates them again.
namespace zeph::fields {
inline bool token(const QString &value, int bytes) {
  const auto raw = QByteArray::fromBase64(
      value.toLatin1(),
      QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
  return raw.size() == bytes &&
         QString::fromLatin1(raw.toBase64(QByteArray::Base64UrlEncoding |
                                          QByteArray::OmitTrailingEquals)) ==
             value;
}
inline bool endpoint(const QString &origin) {
  const QUrl url(origin, QUrl::StrictMode);
  if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
      !url.path().isEmpty() || url.hasQuery() || url.hasFragment() ||
      url.authority().contains('@') ||
      url.toString(QUrl::FullyEncoded) != origin)
    return false;
  return (url.scheme() == "https" && url.port() != 443) ||
         (url.scheme() == "http" && url.port() != 80 &&
          (url.host() == "127.0.0.1" || url.host() == "::1"));
}
inline bool login(const QString &origin, const QString &pin,
                  const QString &name, const QString &password,
                  const QString &mode, const QString &node) {
  static const QRegularExpression nodeId(
      QStringLiteral("\\A[A-Za-z0-9_-]{0,32}\\z"));
  static const QRegularExpression user(
      QStringLiteral("\\A[A-Za-z0-9._-]{3,48}\\z"));
  return endpoint(origin) && token(pin, 32) && !password.isEmpty() &&
         user.match(name).hasMatch() &&
         !name.startsWith("oidc-", Qt::CaseInsensitive) &&
         nodeId.match(node).hasMatch() &&
         ((mode == "direct" && node.isEmpty()) || mode == "auto" ||
          (mode == "relay" && !node.isEmpty()));
}
} // namespace zeph::fields
