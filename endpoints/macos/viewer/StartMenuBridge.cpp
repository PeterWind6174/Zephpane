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

static QJsonObject startAppearance(const QVariantMap &prefs) {
  QJsonObject result;
  for (auto key : {"theme", "language", "reduceMotion", "contrast", "opaque", "useSystemAccent", "accent"})
    result.insert(key, QJsonValue::fromVariant(prefs.value(key)));
  return result;
}

StartMenuBridge::StartMenuBridge(Viewer &owner) : viewer(owner) {
  refresh.setSingleShot(true);
  connect(&refresh, &QTimer::timeout, this, &StartMenuBridge::sync);
  connect(&viewer, &Viewer::catalogChanged, this, &StartMenuBridge::schedule);
  connect(&viewer, &Viewer::appIconChanged, this, [this](const QString &app) {
    if (!needCatalog && targetKeys.contains(app)) {
      pendingArt.insert(app);
      queueUpdate();
    }
  });
  connect(&viewer, &Viewer::changed, this, [this] {
    if (!eligible()) {
      if (process || refresh.isActive())
        close();
    } else if (!process || generation != viewer.epoch ||
               appearance != startAppearance(viewer.prefs) ||
               preview != viewer.isPreview || paused != viewer.suspended ||
               launch != bool(viewer.rights & zeph::Launch) || allowPin != canPin() ||
               desktop != bool(viewer.rights & zeph::Desktop)) {
      schedule();
    }
  });
}

bool StartMenuBridge::eligible() const {
  return viewer.connected() && viewer.isFusion && (viewer.rights & zeph::Fusion) &&
         !viewer.agentLink && !viewer.hiddenView && !viewer.desktopPause;
}

bool StartMenuBridge::canPin() const {
  return viewer.personalControl() && !viewer.oneTimePair && (viewer.rights & zeph::Launch) &&
         viewer.prefs.value("rememberDevices").toBool();
}

quint64 StartMenuBridge::activeSession() const {
  using namespace std::chrono;
  if (!eligible() || generation != viewer.epoch || !launch || paused ||
      !process || process->state() != QProcess::Running ||
      viewer.suspended || viewer.watchOnly || !(viewer.rights & zeph::Launch))
    return 0;
  const auto now = duration_cast<milliseconds>(steady_clock::now().time_since_epoch());
  return viewer.viewerPulse.overdue(now.count()) ? 0 : generation;
}

quint64 StartMenuBridge::shortcutSession() const {
  return viewer.prefs.value("hotkeyTarget") == "start" &&
         viewer.prefs.value("hotkey") != "off" ? activeSession() : 0;
}

bool StartMenuBridge::showFromMenu() {
  return activeSession() && sendShow();
}

bool StartMenuBridge::showByShortcut(quint64 session) {
  // Never reconnect, start a helper or refresh the catalog on a key press.
  return session && session == shortcutSession() && sendShow(true);
}

bool StartMenuBridge::sendShow(bool toggle) {
  // A large initial catalog may still be in the pipe. Queue a single
  // reveal behind it instead of dropping the user's shortcut.
  if (showQueued && process->bytesToWrite())
    return true;
  const auto packet = toggle ? QByteArrayLiteral("{\"toggle\":true}\n")
                             : QByteArrayLiteral("{\"show\":true}\n");
  if (process->write(packet) != packet.size())
    return false;
  showQueued = true;
  yieldToAgent(int(process->processId()));
  return true;
}

void StartMenuBridge::schedule() {
  needCatalog = true;
  queueUpdate();
}

void StartMenuBridge::queueUpdate() {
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
  showQueued = false;
  retry = {};
  previous.clear();
  targets.clear();
  art.clear();
  targetKeys.clear();
  pendingArt.clear();
  needCatalog = true;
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

QString StartMenuBridge::executable() {
  auto path = QCoreApplication::applicationDirPath();
#ifdef ZP_VIEWER_BINARY
  path = QFileInfo(QString::fromUtf8(ZP_VIEWER_BINARY)).absolutePath();
#endif
  return QDir::cleanPath(path + "/../Helpers/ZephpaneStart.app/Contents/MacOS/ZephpaneStart");
}

void StartMenuBridge::start() {
  if (!retry.hasExpired())
    return;
  retry = QDeadlineTimer(5000);
  const auto path = executable();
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
  connect(p, &QProcess::bytesWritten, this, [this, p] {
    if (process == p && !p->bytesToWrite())
      showQueued = false;
  });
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
  appearance = startAppearance(viewer.prefs);
  desktop = viewer.rights & zeph::Desktop;
  launch = viewer.rights & zeph::Launch;
  allowPin = canPin();
  preview = viewer.isPreview;
  paused = viewer.suspended;
  QJsonArray rows;
  QStringList priority;
  QSet<QString> included;
  pendingArt.clear();
  QHash<QString, QVariantMap> current;
  QHash<QString, QString> newArt;
  targetKeys.clear();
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
    targetKeys.insert(app, key);
    const auto adminSession = viewer.adminSessionFor(app);
    current.insert(key, {{"app", app}, {"id", item.id}, {"uid", item.uid},
                         {"adminSession", adminSession}});
    int pin = item.pinned ? 0 : -1;
    int recent = int(item.recent);
    QJsonObject row{{"key", key}, {"title", title}, {"open", item.open},
                    {"words", viewer.keywords.value(app).left(1600)}};
    if (!adminSession.isEmpty())
      row.insert("adminLaunch", true);
    if (item.open && !viewer.isPreview && !viewer.onSecureDesktop &&
        !item.row["menu"].toBool() && viewer.visibleSource(item.row)) {
      const auto actor = viewer.agents.find(app);
      if (actor != viewer.agents.end() && !actor->second->starting &&
          actor->second->process.state() == QProcess::Running) {
        row.insert("active", true);
        row.insert("solo", viewer.solo == app);
        row.insert("canClose", viewer.canControlSource(item.row) && !viewer.watchOnly);
      }
    }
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
    // art reflects what the menu has received. Rebuild the pending list
    // against current keys so a removed window never regains its old icon.
    const auto sent = art.value(key);
    if (!sent.isEmpty())
      newArt.insert(key, sent);
    if (sent != viewer.nativeIcon(app)) {
      pendingArt.insert(app);
      if (pin >= 0 || item.open || recent >= 0 || row.contains("frequent"))
        priority.append(app);
    }
    if (rows.size() == 4096)
      break;
  }
  art.swap(newArt);
  targets.swap(current);
  needCatalog = false;
  return {{"language", appearance["language"]}, {"theme", appearance["theme"]},
          {"appearance", appearance}, {"apps", rows},
          {"icons", iconUpdates(priority)}, {"desktop", desktop}, {"preview", preview},
          {"paused", paused}, {"launch", launch}, {"canPin", allowPin}};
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
  } else if (action == "pin" || action == "unpin") {
    // This is a Mac library preference, never a Windows Shell operation.
    // Resolve the same opaque target again after the native menu closes.
    if (!canPin())
      return false;
    const auto app = currentTarget(request.value("key").toString()).value("app").toString();
    if (app.isEmpty())
      return false;
    const auto saved = viewer.settings.value(viewer.appKey(app) + "/pin").toBool();
    if (saved != (action == "pin"))
      viewer.pinApp(app);
  } else if (action == "isolate" || action == "showAll" ||
             action == "quitLocal" || action == "quitWindows") {
    // Limit the shortcut to the live proxy shown in this menu. A launch
    // entry or a reused window after a track change must not close an app.
    const auto target = currentTarget(request.value("key").toString());
    const auto id = target.value("id").toInt();
    const auto app = target.value("app").toString();
    const auto row = viewer.sources.value(id);
    const auto actor = viewer.agents.find(app);
    if (!id || app.isEmpty() || viewer.onSecureDesktop || viewer.isPreview ||
        !viewer.visibleSource(row) || row["menu"].toBool() ||
        actor == viewer.agents.end() || actor->second->starting ||
        actor->second->process.state() != QProcess::Running)
      return false;
    if (action == "isolate" || action == "showAll") {
      if ((action == "showAll") != (viewer.solo == app))
        return false;
      viewer.focusApp(action == "showAll" ? QString{} : app);
      return true;
    }
    if (action == "quitWindows" && (!viewer.canControlSource(row) || viewer.watchOnly))
      return false;
    // Run the ordinary application menu path, including its modal and
    // unsaved-document handling. Never force a Windows process to exit.
    const QJsonObject command{{"type", "applicationMenu"}, {"action", action},
                              {"id", id}, {"epoch", row["epoch"]}, {"track", row["track"]},
                              {"inputVersion", qint64(viewer.inputVersion)}};
    viewer.write(*actor->second, QJsonDocument(command).toJson(QJsonDocument::Compact));
  } else if (action == "launchAdmin") {
    const auto entry = currentTarget(request.value("key").toString());
    return request.size() == 2 && !entry.isEmpty() && viewer.runAsAdministrator(entry);
  } else if (action == "open" || action == "preferences") {
    const auto entry = currentTarget(request.value("key").toString());
    if (entry.isEmpty())
      return false;
    if (action == "preferences") {
      emit viewer.showWorkspace(1);
      emit viewer.windowPreferencesRequested(entry.value("uid").toString());
    } else {
      const auto app = entry.value("app").toString();
      const auto original = entry.value("id").toInt();
      const int id = viewer.appOpenTarget(app, original);
      if (id == original) viewer.selectEntry(entry);
      else viewer.selectEntry({{"app", app}, {"id", id}});
    }
  } else {
    return false;
  }
  return true;
}

QJsonObject StartMenuBridge::iconUpdates(const QStringList &priority) {
  // Limit both AppKit image decodes per turn and data waiting on the pipe.
  // Read the latest image only when it reaches the front of this batch.
  QJsonObject icons;
  qsizetype bytes = 0, i = 0;
  while (!pendingArt.isEmpty() && icons.size() < 16 && bytes < 64 * 1024) {
    const auto app = i < priority.size() ? priority[i++] : *pendingArt.cbegin();
    if (!pendingArt.remove(app))
      continue;
    const auto key = targetKeys.value(app);
    if (key.isEmpty())
      continue;
    const auto icon = viewer.nativeIcon(app);
    if (art.value(key) != icon) {
      bytes += icon.size();
      art.insert(key, icon);
      icons.insert(key, icon);
    }
  }
  return icons;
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
    queueUpdate();
    return;
  }
  const bool wasActive = launch && !paused;
  // Rank and serialize the list only when its contents actually change. The
  // Shell worker often returns artwork in many batches after the first list.
  QJsonObject icons;
  if (needCatalog) {
    auto packet = snapshot();
    icons = packet.take("icons").toObject();
    // Make search available before the first image decode. Reuse this
    // serialization for the next equality check.
    auto metadata = QJsonDocument(packet).toJson(QJsonDocument::Compact);
    metadata.append('\n');
    if (metadata != previous) {
      if (process->write(metadata) != metadata.size()) {
        close();
        return;
      }
      previous = std::move(metadata);
    }
  } else {
    icons = iconUpdates();
  }
  if (!icons.isEmpty()) {
    auto line = QJsonDocument(QJsonObject{{"icons", icons}}).toJson(QJsonDocument::Compact);
    line.append('\n');
    if (process->write(line) != line.size()) {
      close();
      return;
    }
  }
  if (!pendingArt.isEmpty() && !refresh.isActive())
    refresh.start(12);
  if (wasActive != (launch && !paused))
    emit shortcutChanged();
}
