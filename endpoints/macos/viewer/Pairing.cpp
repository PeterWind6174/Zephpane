#include "Viewer.h"
#include "trust.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QNetworkDatagram>
#include <QThread>
#include <QUuid>
#ifndef ZP_VIEWER_BINARY
bool localDeviceKey(zeph::DeviceKey &, bool);
#endif

void Viewer::connectHost(QString address) { loadConnection(address, {}); }
void Viewer::loadConnection(QString a, QString expected) {
  a = a.trimmed();
  if (busy() && (epoch || endpoint == a))
    return;
  if (busy())
    disconnectHost();
  if (!expected.isEmpty() && !zeph::deviceId(expected.toStdString()))
    return;
  findHosts(false);
  expectedKey = expected;
  device = endpoint = a;
  sequence = revision = 0;
  persistentKey = prefs.value("lanKey").toBool();
  try {
    if (!persistentKey) {
      beginPeer(a, zeph::DeviceKey{});
      return;
    }
#ifdef ZP_VIEWER_BINARY
    // Tests have no Keychain entitlement and must not touch real credentials.
    if (!memoryKey)
      memoryKey = std::make_unique<zeph::DeviceKey>();
    beginPeer(a, *memoryKey);
#else
    struct Result {
      zeph::DeviceKey key;
      bool success{};
    };
    auto result = std::make_shared<Result>();
    auto ticket = ++keyRequest;
    bool allowAdd = !settings.value("security/localKeyCreated").toBool();
    auto worker = QThread::create([result, allowAdd] {
      result->success = localDeviceKey(result->key, allowAdd);
    });
    loadingKey = true;
    note = "正在打开本机钥匙串";
    connect(worker, &QThread::finished, this, [this, ticket, result, a] {
      if (ticket != keyRequest)
        return;
      loadingKey = false;
      if (!result->success) {
        endpoint.clear();
        note = "无法读取配对密钥。请检查钥匙串或关闭持久身份。";
        emit changed();
        return;
      }
      settings.setValue("security/localKeyCreated", true);
      beginPeer(a, result->key);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    emit changed();
#endif
  } catch (...) {
    loadingKey = false;
    endpoint.clear();
    note = "无法初始化本机身份";
    emit changed();
  }
}

void Viewer::beginPeer(QString a, const zeph::DeviceKey &identity) {
  try {
    keyHint = QString::fromStdString(identity.publicId().substr(0, 16));
    peer = std::make_unique<zeph::Peer>(false, a.toStdString(), identity);
    note =
        a.startsWith("listen@") ? "等待 Windows 主机连接" : "正在连接 Windows";
  } catch (const std::exception &e) {
    endpoint.clear();
    note = QString::fromUtf8(e.what());
  }
  emit changed();
}
bool Viewer::acceptKey(QString code) {
  auto key = QString::fromStdString(peer->remoteKey());
  if (!zeph::deviceId(key.toStdString()) || !peerKey.isEmpty() ||
      (!expectedKey.isEmpty() && key != expectedKey)) {
    disconnectHost();
    note = "设备密钥已更改，已停止连接。请当面重新配对。";
    emit changed();
    return false;
  }
  peerKey = key;
  comparison = code;
  auto stored = settings.value("devices/" + deviceKey()).toMap();
  quickPair = persistentKey && expectedKey == peerKey &&
              activeTrust(stored, zeph::utcSeconds()) &&
              stored["keyHint"].toString() == keyHint &&
              stored["publicKey"].toString() == peerKey;
  trustSince = quickPair ? stored["trustSince"].toLongLong() : 0;
  pairTimeout = QDeadlineTimer(100000);
  note = "两组代码均与 Windows 一致后，在两端确认\n" + comparison;
  if (quickPair)
    confirmPeer();
  else {
    emit showWorkspace(0);
    emit codesReady();
  }
  return bool(peer);
}

void Viewer::confirmPeer() {
  if (!checkCodes() || pairTimeout.hasExpired())
    return;
  const QJsonObject confirm{{"action", "confirm"},
                            {"version", 2},
                            {"remember", persistentKey},
                            {"quick", quickPair}};
  if (!peer->send(QJsonDocument(confirm)
                      .toJson(QJsonDocument::Compact)
                      .toStdString())) {
    disconnectHost();
    note = "操作发送失败";
  } else {
    confirmedPair = true;
    note = "请在 Windows 核对两组代码并允许连接\n" + comparison;
  }
  emit changed();
}

bool Viewer::bindDevice(const QJsonObject &reset) {
  auto alias = reset["device"].toString();
  if (!peer) {
    if (!alias.isEmpty())
      device = alias;
    return true;
  }
  const QUuid uuid(alias);
  if (!confirmedPair || peerKey.isEmpty() || uuid.isNull() ||
      alias != uuid.toString().toUpper() ||
      (!pairAlias.isEmpty() && pairAlias != alias))
    return false;
  const bool quick = reset["quickEntry"].toBool();
  if (quick && (!quickPair || !reset["remembered"].toBool()))
    return false;
  if (!pairAlias.isEmpty())
    return remembered == (persistentKey && reset["remembered"].toBool());
  pairAlias = alias;
  remembered = persistentKey && reset["remembered"].toBool();
  if (!quick)
    trustSince = remembered ? zeph::utcSeconds() : 0;
  // Keep a project's legacy Dock identifier only for the first verified key
  // claiming its local GUID. A different key must not inherit that namespace,
  // preferences or a previously approved Computer Use app identifier.
  QString reserved = "legacy/" + QCryptographicHash::hash(
                                     alias.toUtf8(), QCryptographicHash::Sha256)
                                     .toHex();
  auto old = settings.value(reserved).toString();
  const auto reverse = "identities/" + deviceKey();
  auto assigned = settings.value(reverse).toString();
  if (assigned.isEmpty() && old.isEmpty() &&
      prefs.value("rememberDevices").toBool()) {
    settings.setValue(reserved, peerKey);
    old = peerKey;
  }
  device = old == peerKey && (assigned.isEmpty() || assigned == alias)
               ? alias
               : peerKey;
  if (assigned.isEmpty() && prefs.value("rememberDevices").toBool())
    settings.setValue(reverse, device);
  return true;
}

bool Viewer::activeTrust(const QVariantMap &item, qint64 now) {
  qint64 since = item.value("trustSince").toLongLong();
  return item.value("trusted").toBool() && since > 0 && since <= now &&
         now - since < zeph::LocalGrant::lifetime;
}

// Treat discovery as an address suggestion only. Never advertise or accept a
// device identifier, display name, destination address or trust claim here.
QString Viewer::advertised(const QByteArray &message,
                           const QHostAddress &sender,
                           const QList<QNetworkAddressEntry> &local) {
  if (message.size() != 6 || !message.startsWith("ZPL2") ||
      sender.protocol() != QAbstractSocket::IPv4Protocol ||
      !sender.isPrivateUse())
    return {};
  auto port = (quint8(message[4]) << 8) | quint8(message[5]);
  if (port < 1024)
    return {};
  for (const auto &entry : local) {
    const auto bound = entry.ip();
    if (bound == sender || entry.broadcast() == sender)
      return {};
  }
  for (const auto &entry : local) {
    const auto bound = entry.ip();
    if (bound.protocol() == QAbstractSocket::IPv4Protocol &&
        bound.isPrivateUse() && entry.prefixLength() >= 8 &&
        entry.prefixLength() <= 30 &&
        sender.isInSubnet(bound, entry.prefixLength()) &&
        (sender.toIPv4Address() & ~entry.netmask().toIPv4Address()) != 0)
      return sender.toString() + ":" + QString::number(port);
  }
  return {};
}
void Viewer::findHosts(bool start) {
  if (discovery) {
    auto old = discovery;
    discovery = nullptr;
    old->disconnect(this);
    old->close();
    old->deleteLater();
  }
  const bool had = !addresses.isEmpty();
  addresses.clear();
  if (!start || busy()) {
    if (had || !start)
      emit changed();
    return;
  }
  auto socket = new QUdpSocket(this);
  if (!socket->bind(QHostAddress::AnyIPv4, 48733,
                    QAbstractSocket::DontShareAddress)) {
    socket->deleteLater();
    note = "无法发现附近设备，请手动输入地址";
    emit changed();
    return;
  }
  note.clear();
  discovery = socket;
  QList<QNetworkAddressEntry> local;
  for (auto &adapter : QNetworkInterface::allInterfaces())
    if ((adapter.type() == QNetworkInterface::Ethernet ||
         adapter.type() == QNetworkInterface::Wifi) &&
        adapter.flags().testFlag(QNetworkInterface::IsRunning))
      local.append(adapter.addressEntries());
  connect(socket, &QUdpSocket::readyRead, this, [this, socket, local] {
    bool updated = false;
    for (int budget = 32;
         discovery == socket && budget > 0 && socket->hasPendingDatagrams();
         --budget) {
      const auto packet = socket->receiveDatagram(7);
      auto endpoint = advertised(packet.data(), packet.senderAddress(), local);
      if (endpoint.isEmpty() || addresses.contains(endpoint) ||
          addresses.size() >= 12)
        continue;
      addresses.append(endpoint);
      updated = true;
    }
    if (updated)
      emit changed();
  });
  QTimer::singleShot(12000, socket, [this, socket] {
    if (discovery != socket)
      return;
    discovery = nullptr;
    socket->close();
    socket->deleteLater();
    if (addresses.empty())
      note = "未发现设备，请手动输入地址";
    emit changed();
  });
  emit changed();
}
