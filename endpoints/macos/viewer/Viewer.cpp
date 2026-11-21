#include "Viewer.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QNetworkInterface>
#include <QXmlStreamWriter>
#include <QtEndian>
static QByteArray wire(const QJsonObject &j) {
  return QJsonDocument(j).toJson(QJsonDocument::Compact);
}
Viewer::Viewer() {
  timer.setInterval(15);
  connect(&timer, &QTimer::timeout, this, &Viewer::tick);
  timer.start();
}
Viewer::~Viewer() { clear(); }
void Viewer::stopAgent(const QString &key) {
  auto it = agents.find(key);
  if (it == agents.end())
    return;
  auto &p = it->second->process;
  p.disconnect(this);
  p.closeWriteChannel();
  if (!p.waitForFinished(150)) {
    p.kill();
    p.waitForFinished(1500);
  }
  agents.erase(it);
}
void Viewer::clear() {
  while (!agents.empty())
    stopAgent(agents.begin()->first);
  sources.clear();
  apps.clear();
  displays.clear();
}
void Viewer::disconnectHost() {
  epoch = 0;
  clear();
  peer.reset();
  isFusion = false;
  path.clear();
  note = "已断开";
  emit changed();
}
QString Viewer::localAddress() const {
  for (auto type : {QNetworkInterface::Wifi, QNetworkInterface::Ethernet})
    for (auto nic : QNetworkInterface::allInterfaces())
      if (nic.type() == type &&
          nic.flags().testFlag(QNetworkInterface::IsRunning))
        for (auto addr : nic.addressEntries())
          if (addr.ip().protocol() == QAbstractSocket::IPv4Protocol &&
              !addr.ip().isLoopback())
            return addr.ip().toString() + ":48730";
  return {};
}
void Viewer::connectHost(QString a) {
  disconnectHost();
  device = a.trimmed();
  sequence = 0;
  revision = 0;
  try {
    peer = std::make_unique<zeph::Peer>(false, device.toStdString());
    note =
        a.startsWith("listen@") ? "等待 Windows 主机连接" : "正在连接 Windows";
  } catch (const std::exception &e) {
    note = QString::fromUtf8(e.what());
  }
  emit changed();
}
void Viewer::send(QJsonObject j) {
  if (!peer || !epoch)
    return;
  j["op"] = qint64(++sequence);
  j["epoch"] = qint64(epoch);
  if (!peer->send(wire(j).toStdString())) {
    note = "操作发送失败";
    emit changed();
  }
}
void Viewer::switchMode() {
  send({{"action", "mode"}, {"mode", isFusion ? "desktop" : "fusion"}});
}
void Viewer::selectDisplay(QString d) {
  send({{"action", "display"}, {"display", d}});
}
void Viewer::selectEntry(QVariantMap entry) {
  int id = entry.value("id").toInt();
  QString app = entry.value("app").toString();
  if (!id) {
    send({{"action", "launch"}, {"app", app}});
    return;
  }
  if (!sources.contains(id))
    return;
  if (auto a = ensureAgent(app)) {
    write(*a, wire(sources[id]));
    write(*a, wire({{"type", "activate"}, {"id", id}}));
  }
}
QVariantList Viewer::screens() const {
  QVariantList list;
  for (const auto &d : displays)
    list << d;
  return list;
}
QVariantList Viewer::entries() const {
  QVariantList list;
  for (auto j : sources)
    if (!j["app"].toString().isEmpty())
      list << QVariantMap{{"id", j["id"].toInt()},
                          {"app", j["app"].toString()},
                          {"title", j["title"].toString()},
                          {"open", true}};
  for (auto j : apps)
    if (j["launchable"].toBool())
      list << QVariantMap{{"app", j["app"].toString()},
                          {"title", j["title"].toString()},
                          {"open", false}};
  return list;
}
void Viewer::write(Agent &a, QByteArray data) {
  quint32 n = qToBigEndian(quint32(data.size()));
  a.process.write(reinterpret_cast<const char *>(&n), 4);
  a.process.write(data);
}
Viewer::Agent *Viewer::ensureAgent(const QString &key) {
  auto it = agents.find(key);
  if (it != agents.end()) {
    if (it->second->process.state() != QProcess::NotRunning)
      return it->second.get();
    stopAgent(key);
  }
  QString digest = QCryptographicHash::hash((device + QChar(0) + key).toUtf8(),
                                            QCryptographicHash::Sha256)
                       .toHex()
                       .left(32);
  QString title = key.isEmpty() ? QStringLiteral("Windows 桌面")
                                : apps.value(key)["title"].toString();
  QString root = bundles.filePath(digest + ".app"),
          contents = root + "/Contents",
          binary = contents + "/MacOS/ZephpaneAgent";
  if (!bundles.isValid()) {
    note = "临时代理目录不可用";
    emit changed();
    return nullptr;
  }
  if (!QFileInfo::exists(binary)) {
    if (!QDir().mkpath(contents + "/MacOS") ||
        !QFile::copy(QCoreApplication::applicationDirPath() + "/ZephpaneAgent",
                     binary)) {
      note = "无法创建本地窗口代理";
      emit changed();
      return nullptr;
    }
    QFile plist(contents + "/Info.plist");
    if (!plist.open(QIODevice::WriteOnly))
      return nullptr;
    QXmlStreamWriter xml(&plist);
    xml.writeStartDocument();
    xml.writeStartElement("plist");
    xml.writeAttribute("version", "1.0");
    xml.writeStartElement("dict");
    auto field = [&](QString k, QString v) {
      xml.writeTextElement("key", k);
      xml.writeTextElement("string", v);
    };
    field("CFBundleIdentifier", "org.zephpane.agent." + digest);
    field("CFBundleExecutable", "ZephpaneAgent");
    field("CFBundleName", title);
    field("CFBundleDisplayName", title);
    field("CFBundlePackageType", "APPL");
    field("CFBundleVersion", "1");
    field("NSPrincipalClass", "NSApplication");
    xml.writeEndElement();
    xml.writeEndElement();
    xml.writeEndDocument();
    plist.close();
    if (QProcess::execute("/usr/bin/codesign",
                          {"--force", "--sign", "-", root}) != 0) {
      note = "代理签名失败";
      QDir(root).removeRecursively();
      emit changed();
      return nullptr;
    }
  }
  auto agent = std::make_unique<Agent>();
  agent->app = key;
  Agent *a = agent.get();
  auto &process = a->process;
  process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
  connect(&process, &QProcess::readyReadStandardOutput, this,
          [this, a] { readAgent(*a); });
  connect(&process, &QProcess::finished, this, [this, key] {
    note = "本地窗口代理已退出，可从列表重新打开";
    emit changed();
  });
  process.start(binary, QStringList{});
  if (!process.waitForStarted(3000)) {
    note = process.errorString();
    emit changed();
    return nullptr;
  }
  agents.emplace(key, std::move(agent));
  write(*a, wire({{"type", "identity"},
                  {"icon", apps.value(key)["icon"].toString()}}));
  return a;
}
void Viewer::source(const QJsonObject &j) {
  int id = j["id"].toInt();
  if (!id || j["epoch"].toInteger() != qint64(epoch))
    return;
  sources[id] = j;
  auto a = ensureAgent(j["app"].toString());
  if (!a)
    return;
  a->frames.remove(id);
  write(*a, wire(j));
}
void Viewer::readAgent(Agent &a) {
  while (a.process.canReadLine()) {
    auto j = QJsonDocument::fromJson(a.process.readLine()).object();
    if (j.contains("frameRead")) {
      if (j["shown"].toBool())
        a.shownTrack = j["frameRead"].toInt();
      a.windowCount = j["windows"].toInt();
      a.busy = false;
      pump(a);
      continue;
    }
    auto row = sources.value(j["id"].toInt());
    if (row.isEmpty() || row["app"].toString() != a.app ||
        row["track"] != j["track"] || row["geometry"] != j["geometry"] ||
        row["epoch"] != j["epoch"])
      continue;
    send(j);
  }
}
void Viewer::pump(Agent &a) {
  if (a.busy || a.frames.isEmpty() || a.process.state() != QProcess::Running)
    return;
  auto it = a.frames.upperBound(a.previous);
  if (it == a.frames.end())
    it = a.frames.begin();
  a.previous = it.key();
  write(a, std::move(it.value()));
  a.frames.erase(it);
  a.busy = true;
}
void Viewer::frame(zeph::Frame f) {
  for (auto j : sources) {
    if (j["track"].toInteger() != qint64(f.track))
      continue;
    auto it = agents.find(j["app"].toString());
    if (it == agents.end() || it->second->process.state() != QProcess::Running)
      return;
    QByteArray packet("F");
    QDataStream stream(&packet, QIODevice::Append);
    stream << quint32(f.track) << quint32(f.width) << quint32(f.height);
    packet.append(reinterpret_cast<const char *>(f.bgra.data()), f.bgra.size());
    it->second->frames[j["id"].toInt()] = std::move(packet);
    pump(*it->second);
    return;
  }
}
void Viewer::receive(QJsonObject j) {
  auto t = j["type"].toString();
  auto next = j["revision"].toInteger();
  if (next <= qint64(revision) ||
      (t == "reset" ? j["epoch"].toInteger() <= qint64(epoch)
                    : j["epoch"].toInteger() != qint64(epoch)))
    return;
  revision = next;
  if (t == "reset") {
    clear();
    if (!j["device"].toString().isEmpty())
      device = j["device"].toString();
    epoch = j["epoch"].toInteger();
    isFusion = j["mode"] == "fusion";
    note = isFusion ? "融合视图" : "传统桌面";
  } else if (t == "apps") {
    for (auto v : j["rows"].toArray()) {
      auto row = v.toObject();
      apps[row["app"].toString()] = row;
    }
  } else if (t == "app")
    apps[j["app"].toString()] = j;
  else if (t == "source")
    source(j);
  else if (t == "display") {
    QString d = j["display"].toString();
    if (!displays.contains(d))
      displays << d;
  } else if (t == "remove") {
    QString key = j["key"].toString();
    if (key.startsWith('a'))
      apps.remove(key.mid(1));
    if (key.startsWith('d'))
      displays.removeAll(key.mid(1));
    if (key.startsWith('s')) {
      int id = key.mid(1).toInt();
      QString app = sources.take(id)["app"].toString();
      auto it = agents.find(app);
      if (it != agents.end()) {
        it->second->frames.remove(id);
        write(*it->second, wire({{"type", "remove"}, {"id", id}}));
        if (std::none_of(sources.begin(), sources.end(),
                         [&](auto &s) { return s["app"].toString() == app; }))
          stopAgent(app);
      }
    }
  } else if (t == "launchResult") {
    int id = j["id"].toInt();
    if (sources.contains(id))
      selectEntry({{"id", id}, {"app", sources[id]["app"].toString()}});
    else
      note = "Windows 尚未返回可用窗口";
  } else if (t == "local") {
    auto it = agents.find(sources.value(j["id"].toInt())["app"].toString());
    if (it != agents.end())
      write(*it->second, wire(j));
  } else if (t == "ack") {
    qInfo() << "op" << j["op"].toInteger() << j["action"].toString()
            << j["ok"].toBool();
    if (!j["ok"].toBool())
      note = "操作已暂停，请重新选择窗口或等待新画面";
  }
}
void Viewer::tick() {
  if (!peer)
    return;
  bool update = false;
  for (auto &e : peer->poll()) {
    update = true;
    if (e.kind == zeph::Event::Fault) {
      auto error = QString::fromStdString(e.text);
      disconnectHost();
      note = error;
      emit changed();
      return;
    }
    if (e.kind == zeph::Event::Pair)
      note = "请在 Windows 核对两组代码并允许连接\n" +
             QString::fromStdString(e.text);
    if (e.kind == zeph::Event::Route) {
      path = QString::fromStdString(e.text);
      qInfo() << "ICE" << path;
    }
    if (e.kind == zeph::Event::Control)
      receive(
          QJsonDocument::fromJson(QByteArray::fromStdString(e.text)).object());
  }
  for (auto &f : peer->frames())
    frame(std::move(f));
  if (update)
    emit changed();
}
