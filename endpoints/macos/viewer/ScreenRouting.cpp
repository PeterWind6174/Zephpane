#include "Viewer.h"
#include "policy.h"
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScreen>
#include <algorithm>
#include <utility>

QVariantList localMacScreens();

// DISPLAY numbers can be recycled while the Mac sleeps. For a single
// screen require a unique identity. Reopen a group only if the whole set
// is unchanged. Do not add a screen connected while the user was away.
QStringList Viewer::desktopIdentities(bool all) const {
  QStringList keys;
  if (!displays.contains(displayedScreen)) return {};
  if (all && displays.size() < 2) return {};
  for (const auto &d : displays) {
    if (!all && d != displayedScreen) continue;
    const auto key = displayInfo.value(d)["displayKey"].toString();
    if (key.isEmpty() || key.size() > 128 || keys.contains(key)) return {};
    keys.append(key);
  }
  if (!all && matchingDisplay(keys) != displayedScreen) return {};
  keys.sort();
  return keys;
}
QString Viewer::matchingDisplay(const QStringList &identities) const {
  if (identities.isEmpty()) return {};
  if (identities.size() > 1)
    return desktopIdentities(true) == identities ? displayedScreen : QString{};
  QString target;
  if (identities.front().isEmpty()) return {};
  for (const auto &d : displays) {
    if (displayInfo.value(d)["displayKey"].toString() != identities.front()) continue;
    if (!target.isEmpty()) return {};
    target = d;
  }
  return target;
}
void Viewer::cancelDisplayRestore() {
  resumeMultiple = false;
  resumeOutputs.clear();
  reopenDisplays.stop();
}
void Viewer::initializeScreens() {
  reopenDisplays.setSingleShot(true);
  reopenDisplays.setInterval(300);
  connect(&reopenDisplays, &QTimer::timeout, this, [this] {
    if (!personalControl() || multi || isFusion || hiddenView || isPreview || onSecureDesktop ||
        suspended || oneTimePair || !prefs.value("rememberDevices").toBool() || layoutChanging() ||
        desktopMatched() || desktopRestorePending() || !(rights & zeph::Desktop))
      return cancelDisplayRestore();
    if (resumeOutputs.isEmpty()) {
      if (resumeMultiple && !displayGrace.hasExpired() &&
          (displays.size() < 2 || !displays.contains(displayedScreen))) {
        reopenDisplays.start();
        return;
      }
      if (std::exchange(resumeMultiple, false) && reopenAllScreens() &&
          displays.size() >= 2 && displays.contains(displayedScreen))
        showDesktop(displayedScreen, false, true);
      return;
    }
    const auto target = matchingDisplay(resumeOutputs);
    if (target.isEmpty() && !displayGrace.hasExpired()) {
      reopenDisplays.start();
      return;
    }
    const auto identities = QJsonArray::fromStringList(resumeOutputs);
    const auto group = identities.size() > 1;
    cancelDisplayRestore();
    if (target.isEmpty()) {
      Q_EMIT displayNotice("display-missing");
    } else if (group || target != displayedScreen) {
      // A reconnect restores viewing only, never a resolution/DPI change.
      requestScreenChange({{"action","display"}, {"display",target}, {"resumeScreens",identities},
                           {"allScreens",group}, {"show",true}});
    }
  });
  if (QGuiApplication::platformName() != "cocoa") return;
  outputRefresh.setSingleShot(true);
  outputRefresh.setInterval(220);
  connect(&outputRefresh, &QTimer::timeout, this, &Viewer::refreshScreens);
  const auto watch = [this](QScreen *screen) {
    // Rotating an attached display or changing its resolution need not
    // produce a screenAdded event. Coalesce a whole mode change.
    connect(screen, &QScreen::geometryChanged, this, [this] { outputRefresh.start(); });
    connect(screen, &QScreen::logicalDotsPerInchChanged, this, [this] { outputRefresh.start(); });
  };
  for (auto *screen : QGuiApplication::screens()) watch(screen);
  connect(qGuiApp, &QGuiApplication::screenAdded, this, [this, watch](QScreen *screen) {
    watch(screen);
    outputRefresh.start();
  });
  connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this] { outputRefresh.start(); });
  connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this, [this] { outputRefresh.start(); });
  refreshScreens();
}
void Viewer::refreshScreens() {
  auto next = localMacScreens();
  if (next == localOutputs) return;
  // These short-lived placement receipts contain transient NSScreen numbers.
  // The persisted local arrangements use display UUIDs instead.
  placement.displaysChanged();
  workspaceFrames.clear();
  tiledGroup.clear();
  beforeTiling.clear();
  if (!captureGroup.isEmpty()) {
    captureGroup.clear();
    Q_EMIT desktopLayoutResult(false);
  }
  localOutputs = next;
  for (auto &[_, a] : agents)
    configure(*a);
  Q_EMIT macScreensChanged();
  Q_EMIT changed();
}
static QString layoutId(const QStringList &keys) {
  if (keys.isEmpty()) return {};
  const auto bytes = QJsonDocument(QJsonArray::fromStringList(keys)).toJson(QJsonDocument::Compact);
  return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
QString Viewer::macLayoutId() const {
  QStringList keys;
  for (const auto &item : localOutputs) {
    const auto id = item.toMap().value("key").toString();
    if (id.isEmpty() || keys.contains(id)) return {};
    keys << id;
  }
  keys.sort();
  return layoutId(keys);
}
QString Viewer::outputGroup() const {
  const auto base = outputPath(), mac = macLayoutId();
  if (base.isEmpty() || mac.isEmpty() || displays.isEmpty()) return {};
  QStringList keys;
  for (const auto &display : displays) {
    const auto key = displayInfo.value(display)["displayKey"].toString();
    if (key.isEmpty() || key.size() > 128 || keys.contains(key)) return {};
    keys << key;
  }
  keys.sort();
  return base + "layouts/" + layoutId({mac, layoutId(keys)});
}
QString Viewer::outputPath(const QString &display) const {
  if (!connected() || !personalControl() || onSecureDesktop || oneTimePair || peerKey.isEmpty() ||
      !prefs.value("rememberDevices").toBool()) return {};
  const auto root = "localOutputs/" + presentationProfile() + "/";
  if (display.isEmpty()) return root;
  const auto key = displayInfo.value(display)["displayKey"].toString();
  if (key.isEmpty() || key.size() > 128) return {};
  // A Windows DISPLAY number is not a persistent device identity.
  for (auto it = displayInfo.cbegin(); it != displayInfo.cend(); ++it)
    if (it.key() != display && it.value()["displayKey"].toString() == key) return {};
  return root + QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex());
}
QString Viewer::outputFor(const QString &display) const {
  const auto path = outputPath(display);
  if (path.isEmpty()) return {};
  const auto group = outputGroup();
  if (!group.isEmpty()) {
    const auto saved = settings.value(group).toMap();
    const auto id = path.section('/', -1);
    if (saved.contains(id)) return saved.value(id).toString();
  }
  // Preserve assignments created before arrangements became per-topology.
  return settings.value(path).toString();
}
bool Viewer::reopenAllScreens() const {
  const auto base = outputPath();
  return !base.isEmpty() && settings.value(base + "all", false).toBool();
}
void Viewer::setReopenAllScreens(bool enabled) {
  const auto base = outputPath();
  if (base.isEmpty() || (enabled && displays.size() < 2)) return;
  cancelDisplayRestore();
  settings.setValue(base + "all", enabled);
  Q_EMIT changed();
}
bool Viewer::routeScreen(QString display, QString identity, QString output) {
  const auto path = outputPath(display);
  if (path.isEmpty() || display.isEmpty() || !displays.contains(display) ||
      displayInfo.value(display)["displayKey"].toString() != identity)
    return false;
  if (!output.isEmpty()) {
    if (std::none_of(localOutputs.cbegin(), localOutputs.cend(), [&](const auto &item) {
          return item.toMap().value("key") == output;
        })) return false;
  }
  if (outputFor(display) == output) return true;
  if (!captureGroup.isEmpty()) return false;
  const auto group = outputGroup();
  if (!group.isEmpty()) {
    auto saved = settings.value(group).toMap();
    takeDesktopFrames(group, saved);
    saved[path.section('/', -1)] = output;
    settings.setValue(group, saved);
  } else if (output.isEmpty()) settings.remove(path);
  else settings.setValue(path, output);
  if (auto it = agents.find(""); it != agents.end()) configure(*it->second);
  Q_EMIT changed();
  return true;
}
bool Viewer::moveMacWindow(QVariantMap item, QString output) {
  if (!personalControl() || oneTimePair || peerKey.isEmpty() || !isFusion || isPreview ||
      desktopPause || hiddenView || suspended || onSecureDesktop || !work.name.isEmpty() ||
      !item.value("open").toBool() || item.value("session").toString() != QString::number(epoch) ||
      localOutputs.size() < 2 || output.isEmpty()) return false;
  const auto app = item.value("app").toString();
  const auto row = sources.value(item.value("id").toInt());
  if (app.isEmpty() || parked.contains(app) || !workspacePresented(app, row)) return false;
  // Resolve the UUID at the last moment. The helper sees only the local
  // display number. Never issue a Windows move or change a launch preference.
  qint64 number = 0;
  for (const auto &screen : std::as_const(localOutputs)) {
    const auto current = screen.toMap();
    if (current.value("key").toString() != output) continue;
    if (number) return false;
    number = current.value("number").toLongLong();
  }
  if (number <= 0) return false;
  QJsonObject packet{{"type", "local"}, {"kind", "moveMacWindow"}, {"id", row["id"]},
                     {"viewerGeneration", viewerGeneration}, {"track", row["track"]},
                     {"geometry", row["geometry"]}, {"epoch", row["epoch"]}, {"screen", number}};
  write(*agents.at(app), QJsonDocument(packet).toJson(QJsonDocument::Compact));
  return true;
}
bool Viewer::desktopLayoutSaved() const {
  if (!multi || isFusion || isPreview || hiddenView) return false;
  const auto group = outputGroup();
  return !group.isEmpty() && settings.value(group).toMap().contains("frames");
}
void Viewer::takeDesktopFrames(const QString &group, QVariantMap &saved) {
  // Changing destinations invalidates the whole set of rectangles. Keep
  // a single undo point for this session until another manual save.
  if (!saved.contains("frames")) return;
  beforeTiling = saved;
  tiledGroup = group;
  saved.remove("frames");
}
bool Viewer::canRestoreTiledLayout() const {
  return !tiledGroup.isEmpty() && !suspended && !hiddenView && multi && !isFusion &&
         !isPreview && tiledGroup == outputGroup() && !desktopLayoutSaved();
}
bool Viewer::restoreTiledLayout() {
  if (!captureGroup.isEmpty() || !canRestoreTiledLayout()) return false;
  settings.setValue(tiledGroup, beforeTiling);
  beforeTiling.clear();
  tiledGroup.clear();
  if (auto it = agents.find(""); it != agents.end()) configure(*it->second);
  Q_EMIT changed();
  return true;
}
void Viewer::tileDesktops() {
  if (!captureGroup.isEmpty() || !desktopLayoutSaved()) return;
  const auto group = outputGroup();
  auto saved = settings.value(group).toMap();
  takeDesktopFrames(group, saved);
  settings.setValue(group, saved);
  if (auto it = agents.find(""); it != agents.end()) configure(*it->second);
  Q_EMIT changed();
}
bool Viewer::saveDesktopLayout() {
  const auto group = outputGroup();
  auto it = agents.find("");
  if (group.isEmpty() || !multi || isFusion || isPreview || suspended || hiddenView ||
      displays.size() < 2 || it == agents.end() || !captureGroup.isEmpty() ||
      it->second->starting || it->second->process.state() != QProcess::Running) return false;
  captureGroup = group;
  const auto serial = ++desktopSnapshotSerial;
  const QJsonObject query{{"type", "captureDesktopFrames"}, {"serial", serial},
                          {"epoch", qint64(epoch)}, {"viewerGeneration", viewerGeneration}};
  write(*it->second, QJsonDocument(query).toJson(QJsonDocument::Compact));
  QTimer::singleShot(1500, this, [this, serial] {
    if (serial != desktopSnapshotSerial || captureGroup.isEmpty()) return;
    captureGroup.clear();
    Q_EMIT desktopLayoutResult(false);
  });
  return true;
}
void Viewer::desktopLayoutReceipt(const QJsonObject &reply) {
  if (captureGroup.isEmpty() || reply["serial"].toInteger() != desktopSnapshotSerial) return;
  const auto group = std::exchange(captureGroup, QString());
  const bool ok = reply["epoch"].toInteger() == qint64(epoch) && group == outputGroup() &&
                  storeDesktopLayout(reply["frames"].toObject());
  Q_EMIT desktopLayoutResult(ok);
}
bool Viewer::storeDesktopLayout(const QJsonObject &frames) {
  const auto group = outputGroup();
  if (group.isEmpty() || !multi || isFusion || isPreview || suspended || hiddenView ||
      displays.size() < 2 || frames.size() != displays.size()) return false;
  QVariantMap saved, bounds;
  for (const auto &display : displays) {
    const auto key = outputPath(display).section('/', -1);
    const auto frame = frames.value(display).toArray();
    if (key.isEmpty() || !FusionPlacement::validFrame(frame)) return false;
    for (const auto &output : localOutputs) {
      const auto item = output.toMap();
      if (item.value("number").toLongLong() != frame.at(0).toInteger()) continue;
      // Keep only the stable local display key and the relative position.
      // A temporary NSScreenNumber may identify another screen next time.
      saved.insert(key, item.value("key"));
      bounds.insert(key, frame.toVariantList().mid(1));
      break;
    }
    if (!saved.contains(key)) return false;
  }
  saved.insert("frames", bounds);
  settings.setValue(group, saved);
  beforeTiling.clear();
  tiledGroup.clear();
  if (auto it = agents.find(""); it != agents.end()) configure(*it->second);
  Q_EMIT changed();
  return true;
}
QJsonObject Viewer::desktopRoutes() const {
  QJsonObject result;
  if (localOutputs.isEmpty() || onSecureDesktop || (isFusion && !isPreview) || hiddenView)
    return result;
  auto order = displays;
  for (int i=1; i < order.size(); ++i)
    if (displayInfo.value(order[i])["primary"].toBool()) { order.move(i,0); break; }
  // Reserve explicit destinations first. A pinned primary display should
  // not make the remaining automatic windows pile up on that same screen.
  QMap<QString, int> assigned;
  QList<int> occupancy(localOutputs.size(), 0);
  for (const auto &display : order) {
    if (!multi && displayedScreen != display) continue;
    const auto pinned = outputFor(display);
    if (pinned.isEmpty()) continue;
    for (int i=0; i < localOutputs.size(); ++i)
      if (localOutputs[i].toMap().value("key").toString() == pinned) {
        assigned.insert(display, i);
        ++occupancy[i];
        break;
      }
  }
  QMap<int,QStringList> groups;
  for (const auto &display : order) {
    if (!assigned.contains(display)) {
      if (!multi) continue;
      auto least = std::min_element(occupancy.begin(), occupancy.end());
      assigned.insert(display, int(least - occupancy.begin()));
      ++*least;
    }
    groups[assigned.value(display)] << display;
  }
  const auto group = multi && !isPreview && !isFusion ? outputGroup() : QString();
  const auto saved = group.isEmpty() ? QVariantMap{} : settings.value(group).toMap();
  const auto frames = saved.value("frames").toMap();
  for (auto it=groups.cbegin(); it!=groups.cend(); ++it) {
    const auto number = localOutputs[it.key()].toMap().value("number").toLongLong();
    const auto &windows = it.value();
    for (int i=0; i < windows.size(); ++i) {
      QJsonObject route{{"screen", number}, {"slot", i}, {"count", int(windows.size())}};
      if (!frames.isEmpty()) {
        const auto key = outputPath(windows[i]).section('/', -1);
        auto frame = QJsonArray::fromVariantList(frames.value(key).toList());
        frame.prepend(number);
        if (FusionPlacement::validFrame(frame) &&
            saved.value(key) == localOutputs[it.key()].toMap().value("key"))
          route["bounds"] = frame;
      }
      result[windows[i]] = route;
    }
  }
  return result;
}
