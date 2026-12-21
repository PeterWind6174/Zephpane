#pragma once

#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>

namespace zeph::fields {
// Manual LAN entry often comes from a Chinese IME. Only fold digits and
// separators. Each platform still validates the complete address and port.
inline QString lanInput(QString text) {
  text = text.trimmed();
  for (auto &ch : text) {
    const auto c = ch.unicode();
    if (c >= 0xff10 && c <= 0xff19)
      ch = QChar(ushort(c - 0xff10 + '0'));
    else if (c == 0xff0e || c == 0x3002)
      ch = u'.';
    else if (c == 0xff1a)
      ch = u':';
  }
  return text;
}

// Match the self-hosted service's canonical encodings before consulting
// Keychain or opening a DPAPI profile. The service validates them again.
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
// Transfer only public bootstrap parameters. A link never carries account
// credentials, requests rights, changes saved pins or initiates a connection.
inline QString share(const QString &origin, const QString &pin,
                     const QString &mode, const QString &node) {
  if (origin.size() > 240 || !login(origin, pin, "user", "-", mode, node))
    return {};
  auto encode = [](const QString &s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); };
  return "zephpane://server?v=1&origin=" + encode(origin) + "&pin=" + pin +
         "&mode=" + mode + "&node=" + node;
}
inline QVariantMap serverLink(const QString &input) {
  const auto text = input.trimmed();
  if (!text.startsWith("zephpane://server?v=1&") || text.size() > 1024)
    return {};
  const QUrl url(text, QUrl::StrictMode);
  if (!url.isValid())
    return {};
  const QUrlQuery q(url);
  const auto origin = q.queryItemValue("origin", QUrl::FullyDecoded);
  const auto pin = q.queryItemValue("pin");
  const auto mode = q.queryItemValue("mode");
  const auto node = q.queryItemValue("node");
  if (share(origin, pin, mode, node) != text)
    return {};
  return {{"origin", origin}, {"pin", pin}, {"mode", mode}, {"node", node}};
}
} // namespace zeph::fields
