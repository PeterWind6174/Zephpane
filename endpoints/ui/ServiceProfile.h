#pragma once

#include "ServiceFields.h"
#include "identity.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVariantMap>

namespace zeph {
// Safe to present to QML. The profile contains neither an authenticator nor
// session rights. All values are validated again when loading storage.
struct ServiceProfile {
  QString origin, pin, login, mode, node;
  bool extended{}, retry{true}, automatic{};
  bool valid() const {
    return origin.size() <= 240 && fields::login(origin, pin, login, "unused", mode, node);
  }
  QVariantMap form() const {
    if (!valid())
      return {};
    return {{"origin", origin}, {"pin", pin}, {"login", login}, {"mode", mode},
            {"node", node}, {"extended", extended}, {"retry", retry},
            {"automatic", automatic}};
  }
  static ServiceProfile from(const QVariantMap &fields) {
    ServiceProfile p{fields.value("origin").toString(), fields.value("pin").toString(),
                     fields.value("login").toString(), fields.value("mode").toString(),
                     fields.value("node").toString(), fields.value("extended").toBool(),
                     fields.value("retry", true).toBool(), fields.value("automatic").toBool()};
    return p.valid() ? p : ServiceProfile{};
  }
  bool operator==(const ServiceProfile &) const = default;
};

// A one-device login receipt is never used as an account password. Storage
// binds the receipt, verified server, device and user's startup choices in
// one protected record. The form can prefill settings but cannot resume it.
struct ServiceLogin {
  ServiceProfile profile;
  QString device;
  qint64 until{};
  bool saveProfile{true};
  QByteArray receipt;
  ServiceLogin() = default;
  ServiceLogin(const ServiceLogin &) = delete;
  ServiceLogin &operator=(const ServiceLogin &) = delete;
  ~ServiceLogin() { wipe(); }
  void wipe() {
    receipt.fill(0);
    receipt.clear();
    device.clear();
    until = 0;
  }
  void generate() {
    // Fresh entropy. Never derive an authenticator from the device seed.
    DeviceKey random;
    auto raw = QByteArray::fromRawData(reinterpret_cast<const char *>(random.seed.data()), 32);
    receipt = "r1." + raw.toBase64(QByteArray::Base64UrlEncoding |
                                 QByteArray::OmitTrailingEquals);
  }
  bool saved() const {
    return receipt.size() == 46 && receipt.startsWith("r1.") &&
           fields::token(QString::fromLatin1(receipt.sliced(3)), 32) &&
           fields::token(device, 18) && until > 0 && profile.valid();
  }
  bool verified(const QJsonObject &status) {
    if (receipt.isEmpty())
      return !status.contains("loginUntil");
    const auto id = status["device"].toString();
    const auto expiry = status["loginUntil"].toInteger();
    if (!device.isEmpty() && (device != id || until != expiry))
      return false;
    device = id;
    until = expiry;
    return saved();
  }
  // Only pass this to DPAPI / Keychain. Never to a QSettings store.
  QByteArray pack() const {
    if (!profile.valid() || (!receipt.isEmpty() && !saved()))
      return {};
    auto json = QJsonObject::fromVariantMap(profile.form());
    json["version"] = 1;
    if (!receipt.isEmpty()) {
      json["device"] = device;
      json["until"] = until;
      json["receipt"] = QString::fromLatin1(receipt);
    }
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
  }
  bool unpack(const QByteArray &bytes) {
    wipe();
    profile = {};
    if (bytes.isEmpty() || bytes.size() > 4096)
      return false;
    auto json = QJsonDocument::fromJson(bytes).object();
    if (json.take("version") != 1)
      return false;
    const bool hasReceipt = json.contains("receipt");
    if (hasReceipt) {
      device = json.take("device").toString();
      until = json.take("until").toInteger();
      receipt = json.take("receipt").toString().toLatin1();
    }
    profile = ServiceProfile::from(json.toVariantMap());
    if (!profile.valid() || QJsonObject::fromVariantMap(profile.form()) != json ||
        (hasReceipt && !saved())) {
      wipe();
      profile = {};
      return false;
    }
    return true;
  }
};
} // namespace zeph
