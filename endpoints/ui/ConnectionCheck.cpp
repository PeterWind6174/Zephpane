#include "ConnectionCheck.h"
#include "ServiceFields.h"
#include "build-id.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QRandomGenerator>
#include <QThreadPool>

extern "C" int zp_service_health(const char *, size_t, const char *, size_t);

ConnectionCheck::ConnectionCheck() {
  timer.setInterval(60);
  timer.setTimerType(Qt::PreciseTimer);
  connect(&timer, &QTimer::timeout, this, &ConnectionCheck::poll);
}

quint32 ConnectionCheck::begin(const QVariantMap &profile, QVariantMap snapshot,
                               bool remote, std::function<bool()> discovered) {
  if (running()) {
    Q_EMIT started();
    return 0;
  }
  reviewed.clear();
  elapsed.start();
  view = std::move(snapshot);
  view["localBuild"] = QString::fromLatin1(zeph::buildId());
  view["elapsed"] = 0;
  nearby = std::move(discovered);
  awaiting = remote ? QRandomGenerator::global()->bounded(1, 0x7fffffff) : 0;
  interfaceStatus = std::make_shared<std::atomic<int>>(0);
  QThreadPool::globalInstance()->start([result = interfaceStatus] {
    int state = -1;
    for (const auto &nic : QNetworkInterface::allInterfaces()) {
      const auto flags = nic.flags();
      if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning) ||
          (flags & QNetworkInterface::IsLoopBack))
        continue;
      for (const auto &item : nic.addressEntries()) {
        if (item.ip().protocol() != QAbstractSocket::IPv4Protocol || item.ip().isLoopback())
          continue;
        if (nic.type() == QNetworkInterface::Wifi)
          state = 2;
        else if (nic.type() == QNetworkInterface::Ethernet && state < 2)
          state = 1;
        else if (state < 0)
          state = 3;
      }
    }
    result->store(state);
  });
#ifdef _WIN32
  machine = zeph::health::inspectWindows();
#endif
  const auto origin = profile.value("origin").toString();
  const auto pin = profile.value("pin").toString();
  if (zeph::fields::endpoint(origin) && zeph::fields::token(pin, 32)) {
    internet = std::make_shared<std::atomic<int>>(0);
    QThreadPool::globalInstance()->start([status = internet,
        server = origin.toUtf8(), key = pin.toLatin1()] {
      status->store(zp_service_health(server.constData(), size_t(server.size()),
                                     key.constData(), size_t(key.size())));
    });
    view["account"] = 0;
  }
  timer.start();
  Q_EMIT changed();
  Q_EMIT started();
  return awaiting;
}

void ConnectionCheck::machineReport(unsigned mask) {
  using namespace zeph::health;
  if (!(mask & Complete))
    return;
  view["windows"] = true;
  QStringList networks;
  if (mask & Private)
    networks << "Private";
  if (mask & Public)
    networks << "Public";
  if (mask & Domain)
    networks << "Domain";
  view["profiles"] = networks.join(" + ");
  if (mask & Rules)
    view["firewall"] = (mask & (Tcp | Udp)) == (Tcp | Udp);
  if (mask & ServiceKnown)
    view["service"] = mask & ServiceRunning ? 2 : mask & Installed ? 1 : 0;
  if (mask & BridgeKnown)
    view["bridge"] = bool(mask & HelperPresent);
}
QString ConnectionCheck::previewReport() {
  reviewed.clear();
  if (running() || !view.contains("elapsed"))
    return {};
  // Build a new allowlist rather than exporting the UI or connection objects.
  // Device names, addresses, account details and pairing codes stay local.
  QVariantMap out;
  for (const auto key : {"elapsed", "nearby", "lan", "live", "interfaceType", "windows",
                         "access", "protocol", "relayRtt", "firewall", "service", "bridge", "account",
                         "avc", "hevc", "main10", "sound", "layout", "input", "virtualScreen"}) {
    const auto value = view.value(key);
    switch (value.typeId()) {
    case QMetaType::Bool:
    case QMetaType::Int:
    case QMetaType::LongLong:
    case QMetaType::Double: out.insert(key, value); break;
    }
  }
  static const QRegularExpression build(QStringLiteral("^phase1-[0-9a-f]{12}$"));
  for (const auto key : {"localBuild", "peerBuild"}) {
    const auto id = view.value(key).toString();
    if (build.match(id).hasMatch())
      out.insert(key, id);
  }
  if (view.value("live").toBool()) {
    const auto route = view.value("route").toString();
    if (!route.isEmpty() && route != "unknown")
      out["path"] = route.contains("relay") ? "relay" : view.value("lan").toBool() ? "lan" : "direct";
  }
  reviewed = QJsonDocument::fromVariant(out).toJson(QJsonDocument::Indented);
  return QString::fromUtf8(reviewed);
}
QUrl ConnectionCheck::saveReport() {
  if (reviewed.isEmpty() || running())
    return {};
  const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  if (base.isEmpty())
    return {};
  const auto dir = QDir::cleanPath(base + "/Diagnostics");
  if (!QDir().mkpath(dir) || QFileInfo(dir).isSymLink() || QDir(dir).canonicalPath().isEmpty())
    return {};
  QTemporaryFile report(dir + "/connection-XXXXXX.json");
  if (!report.open() || report.write(reviewed) != reviewed.size() || !report.flush())
    return {};
  report.setAutoRemove(false);
  report.close();
  return QUrl::fromLocalFile(dir);
}

void ConnectionCheck::answer(quint64 ticket, quint64 bits) {
  if (!running() || !awaiting || ticket != awaiting || bits > 8191 || !(bits & zeph::health::Complete))
    return;
  awaiting = 0;
  machineReport(unsigned(bits));
  Q_EMIT changed();
}
void ConnectionCheck::poll() {
  const auto ms = elapsed.elapsed();
  const bool deadline = ms >= 2820;
  const auto before = view;
  if (nearby && nearby()) {
    view["nearby"] = true;
    nearby = {};
  }
  if (nearby && (ms >= 1840 || view.value("nearby").toBool()))
    nearby = {};
  if (interfaceStatus && (interfaceStatus->load() || deadline)) {
    view["interfaceType"] = interfaceStatus->load();
    interfaceStatus.reset();
  }
  if (machine && (machine->load() || deadline)) {
    machineReport(machine->load());
    machine.reset();
  }
  if (internet && (internet->load() || deadline)) {
    const int code = internet->load();
    view["account"] = code ? code : -1;
    internet.reset();
  }
  if (deadline || (!interfaceStatus && !machine && !internet && !nearby && !awaiting)) {
    awaiting = 0;
    nearby = {};
    view["elapsed"] = ms;
    view["checkedAt"] = QDateTime::currentDateTime();
    timer.stop();
  }
  if (view != before)
    Q_EMIT changed();
}
