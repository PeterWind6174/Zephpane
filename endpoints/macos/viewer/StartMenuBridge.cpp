#include "StartMenuBridge.h"
#include "Viewer.h"
#include "policy.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <chrono>

bool yieldToAgent(int pid);

StartMenuBridge::StartMenuBridge(Viewer &owner) : viewer(owner) {
  refresh.setSingleShot(true);
  connect(&refresh, &QTimer::timeout, this, &StartMenuBridge::sync);
  connect(&viewer, &Viewer::catalogChanged, this, &StartMenuBridge::schedule);
  connect(&viewer, &Viewer::appIconChanged, this, &StartMenuBridge::schedule);
  connect(&viewer, &Viewer::changed, this, [this] {
    if (!eligible()) {
      if (process || refresh.isActive())
        close();
    } else if (!process || generation != viewer.epoch ||
               language != viewer.prefs.value("language").toString() ||
               theme != viewer.prefs.value("theme").toString() ||
               preview != viewer.isPreview || paused != viewer.suspended ||
               launch != bool(viewer.rights & zeph::Launch) ||
               desktop != bool(viewer.rights & zeph::Desktop)) {
      schedule();
    }
  });
}

bool StartMenuBridge::eligible() const {
  return viewer.connected() && viewer.isFusion && (viewer.rights & zeph::Fusion) &&
         !viewer.agentLink && !viewer.hiddenView && !viewer.desktopPause;
}

quint64 StartMenuBridge::shortcutSession() const {
  using namespace std::chrono;
  if (!eligible() || generation != viewer.epoch || !launch || paused ||
      !process || process->state() != QProcess::Running ||
      viewer.suspended || viewer.watchOnly || !(viewer.rights & zeph::Launch) ||
      viewer.prefs.value("hotkeyTarget") != "start" ||
      viewer.prefs.value("hotkey") == "off")
    return 0;
  const auto now = duration_cast<milliseconds>(steady_clock::now().time_since_epoch());
  return viewer.viewerPulse.overdue(now.count()) ? 0 : generation;
}

bool StartMenuBridge::showByShortcut(quint64 session) {
  // Never reconnect, start a helper or refresh the catalog on a key press.
  if (!session || session != shortcutSession() || process->bytesToWrite() > 256 * 1024)
    return false;
  constexpr char show[] = "{\"show\":true}\n";
  if (process->write(show, sizeof(show) - 1) != sizeof(show) - 1)
    return false;
  yieldToAgent(int(process->processId()));
  return true;
}

void StartMenuBridge::schedule() {
  if (!eligible()) {
    close();
    return;
  }
#ifdef ZP_FIXTURE_BINARY
  if (!qEnvironmentVariableIsSet("ZP_TEST_START_MENU"))
    return;
#endif
  if (generation && generation != viewer.epoch)
    close();
  if (!refresh.isActive())
    refresh.start(process ? 70 : 0);
}

void StartMenuBridge::close() {
  refresh.stop();
  generation = 0;
  launch = false;
  retry = {};
  previous.clear();
  targets.clear();
  art.clear();
  if (auto *old = process.data()) {
    process.clear();
    old->disconnect(this);
    connect(old, &QProcess::finished, old, &QObject::deleteLater);
    old->closeWriteChannel();
    if (old->state() == QProcess::NotRunning)
      old->deleteLater();
    else
      QTimer::singleShot(1500, old, &QProcess::kill);
    emit shortcutChanged();
  }
}

void StartMenuBridge::start() {
  if (!retry.hasExpired())
    return;
  retry = QDeadlineTimer(5000);
  auto path = QCoreApplication::applicationDirPath();
#ifdef ZP_VIEWER_BINARY
  path = QFileInfo(QString::fromUtf8(ZP_VIEWER_BINARY)).absolutePath();
#endif
  path = QDir::cleanPath(path + "/../Helpers/ZephpaneStart.app/Contents/MacOS/ZephpaneStart");
  if (!QFileInfo(path).isExecutable()) {
    qWarning("Start menu bundle unavailable");
    return;
  }
  auto *p = new QProcess(QCoreApplication::instance());
  process = p;
  generation = viewer.epoch;
  auto reset = [this, p] {
    if (process != p)
      return;
    close();
    // Quitting the Dock item should not loop if the helper fails to start.
    retry = QDeadlineTimer(5000);
  };
  connect(p, &QProcess::errorOccurred, this, [reset](QProcess::ProcessError e) {
    qWarning("Start menu process error %d", int(e));
    reset();
  });
  connect(p, &QProcess::finished, this, reset);
  connect(p, &QProcess::started, this, &StartMenuBridge::sync);
  connect(p, &QProcess::readyReadStandardError, this,
          [p] { p->readAllStandardError(); });
  connect(p, &QProcess::readyReadStandardOutput, this, [this, p] {
    while (process == p && p->canReadLine()) {
      auto line = p->readLine(1024);
      if (!line.endsWith('\n')) {
        close();
        return;
      }
      accept(QJsonDocument::fromJson(line).object());
    }
    if (process == p && p->bytesAvailable() >= 1024)
      close();
  });
  p->start(path, {"--catalog-stdio"});
}

QJsonObject StartMenuBridge::snapshot() {
  if (!eligible() || generation != viewer.epoch)
    return {};
  language = viewer.prefs.value("language").toString();
  theme = viewer.prefs.value("theme").toString();
  desktop = viewer.rights & zeph::Desktop;
  launch = viewer.rights & zeph::Launch;
  preview = viewer.isPreview;
  paused = viewer.suspended;
  QJsonArray rows;
  QJsonObject icons;
  QSet<QString> included;
  QHash<QString, QVariantMap> current;
  QHash<QString, QString> newArt;
  // Bind to the highest-ranked eligible instance, including its track.
  for (const auto &item : viewer.rankedEntries()) {
    const auto &app = item.app;
    if (included.contains(app) || (item.open && item.row["restricted"].toBool()) ||
        item.row["owner"].toInt())
      continue;
    const auto metadata = viewer.apps.value(app);
    const auto title = item.name.simplified().left(256);
    if (title.isEmpty())
      continue;
    included.insert(app);
    const auto key = QString::fromLatin1(QCryptographicHash::hash(
        item.uid.toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
    current.insert(key, {{"app", app}, {"id", item.id}, {"uid", item.uid}});
    int pin = item.pinned ? 0 : -1;
    int recent = int(item.recent);
    QJsonObject row{{"key", key}, {"title", title}, {"open", item.open},
                    {"words", viewer.keywords.value(app).left(1600)}};
    if (viewer.personalControl() && (viewer.rights & zeph::Launch) &&
        metadata.value("launchable").toBool()) {
      const int fixed = metadata.value("startPin").toInt();
      const int used = metadata.value("startRecent").toInt();
      const int frequent = metadata.value("startFrequent").toInt();
      if (pin < 0 && fixed > 0 && fixed <= 256)
        pin = fixed;
      if (recent < 0 && used > 0 && used <= 256)
        recent = 12 + used;
      if (frequent > 0 && frequent <= 12)
        row.insert("frequent", frequent);
    }
    row.insert("pin", pin);
    row.insert("recent", recent);
    rows.append(row);
    const auto icon = viewer.icons.value(app).isEmpty()
                          ? QString() : metadata.value("icon").toString();
    newArt.insert(key, icon);
    if (art.value(key) != icon)
      icons.insert(key, icon);
    if (rows.size() == 4096)
      break;
  }
  art.swap(newArt);
  targets.swap(current);
  return {{"language", language}, {"theme", theme}, {"apps", rows},
          {"icons", icons}, {"desktop", desktop}, {"preview", preview},
          {"paused", paused}, {"launch", launch}};
}

// A menu snapshot can be out of date while its next refresh is pending.
// Recheck the current app, instance and window role before selecting it.
QVariantMap StartMenuBridge::currentTarget(const QString &key) const {
  if (!eligible() || generation != viewer.epoch || viewer.suspended)
    return {};
  const auto entry = targets.value(key);
  const auto app = entry.value("app").toString();
  if (app.isEmpty() || !viewer.apps.contains(app))
    return {};
  const int id = entry.value("id").toInt();
  if (id) {
    const auto source = viewer.sources.value(id);
    if (source["app"] != app || source["restricted"].toBool() ||
        source["owner"].toInt() ||
        entry.value("uid").toString() != app + "/" + QString::number(id) +
            "/" + QString::number(source["track"].toInteger()))
      return {};
  } else if (!(viewer.rights & zeph::Launch) ||
             !viewer.apps.value(app).value("launchable").toBool()) {
    return {};
  }
  return entry;
}

bool StartMenuBridge::accept(const QJsonObject &request) {
  if (!eligible() || generation != viewer.epoch)
    return false;
  const auto action = request.value("action").toString();
  if (action == "home" || action == "files") {
    emit viewer.showWorkspace(action == "files" ? 4 : 0);
  } else if (action == "disconnect") {
    viewer.endSession();
  } else if (viewer.suspended) {
    return false;
  } else if (action == "desktop" && (viewer.rights & zeph::Desktop)) {
    if (viewer.isPreview)
      viewer.hidePreview();
    else
      viewer.showDesktop({}, true, false);
  } else if (action == "open") {
    const auto entry = currentTarget(request.value("key").toString());
    if (entry.isEmpty())
      return false;
    viewer.selectEntry(entry);
  } else {
    return false;
  }
  return true;
}

void StartMenuBridge::sync() {
  if (!eligible() || (generation && generation != viewer.epoch)) {
    close();
    return;
  }
  if (!process) {
    start();
    return;
  }
  if (process->state() != QProcess::Running)
    return;
  // Slow local rendering must never add pressure to the media/control loop.
  if (process->bytesToWrite() > 256 * 1024) {
    schedule();
    return;
  }
  const bool wasActive = launch && !paused;
  const auto packet = snapshot();
  auto line = QJsonDocument(packet).toJson(QJsonDocument::Compact);
  if (packet.value("icons").toObject().isEmpty()) {
    if (line == previous)
      return;
    previous = line;
  } else {
    previous.clear();
  }
  line.append('\n');
  if (process->write(line) != line.size()) {
    close();
    return;
  }
  if (wasActive != (launch && !paused))
    emit shortcutChanged();
}
