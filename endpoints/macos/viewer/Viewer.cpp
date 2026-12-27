#include "Viewer.h"
#include "document-types.h"
#include "LinkRetry.h"
#include "Viewport.h"
#include "compatibility.h"
#include "desktop-return.h"
#include "pointer-trace.h"
#include "pointer.h"
#include "policy.h"
#include "trust.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QScopedValueRollback>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QNetworkInterface>
#include <QDateTime>
#include <QRegularExpression>
#include <QUuid>
#include <QXmlStreamWriter>
#include <QtEndian>
#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>
bool yieldToAgent(int pid);
std::shared_ptr<void> presentationActivity();
void postControlWake(std::function<void()>);
QString searchWords(const QString &);
// A local presentation group, never a Windows launch or permission identity.
static const QString chooserAgent = QStringLiteral(":Zephpane:WindowsChooser");
static QByteArray wire(const QJsonObject &j) {
  return QJsonDocument(j).toJson(QJsonDocument::Compact);
}
static uint64_t inputClock() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch())
      .count();
}
static zeph::PointerTrace clickTrace(const QJsonObject &j) {
  if (!zeph::PointerTrace::enabled() || j["gesture"].toInteger() <= 0 ||
      j["button"].toInt() != 0 || j["right"].toBool() ||
      (j["action"] != "down" && j["action"] != "up"))
    return {};
  return {quint64(j["epoch"].toInteger()),
          quint64(j["id"].toInteger()),
          quint64(j["track"].toInteger()),
          quint64(j["geometry"].toInteger()),
          quint64(j["inputVersion"].toInteger()),
          quint64(j["gesture"].toInteger()),
          quint64(j["op"].toInteger()),
          j["action"] == "down"};
}
#ifdef ZP_FIXTURE_BINARY
Viewer::Viewer(const QTemporaryDir *profile)
    : settings((profile && profile->isValid() ? *profile : bundles).filePath("test.ini"),
               QSettings::IniFormat) {
#else
Viewer::Viewer() {
#endif
  initializeWorkspace();
}
Viewer::Viewer(const QTemporaryDir &offlineProfile)
    : offlineCheck(true),
      settings(offlineProfile.filePath("smoke.ini"), QSettings::IniFormat) {
  initializeWorkspace();
}
void Viewer::initializeWorkspace() {
  groupBook.bind(settings, true);
  initializeScreens();
  releases.configure([this] { return serviceProfile(); },
                     !offlineCheck && QGuiApplication::platformName() != "offscreen");
  releases.mayInstall = [this] { return canBrowseLan() && !peer && !recovery && !loadingKey; };
  releases.access = [this] {
    // LAN control parks the account lobby. Use only its scoped download
    // pass, without borrowing any identity or connection from the LAN peer.
    const auto *client = service ? service.get() : lobby.client.get();
    return client ? client->releasePass() : nullptr;
  };
  releases.peer = [this] {
    return qMakePair(connected() ? peerBuild : QString(),
                     canOfferRelease && personalControl() && !fileView && !paused() &&
                         !secureDesktop() && !desktopPause && !hiddenView);
  };
  releases.canStagePeer = [this] { return canStageRelease && releases.peer().second; };
  releases.peerIdentity = [this] {
    return personalControl() && !oneTimePair && !peerKey.isEmpty() &&
                   prefs.value("rememberDevices").toBool()
               ? presentationProfile() : QString{};
  };
  releases.saveOffer = [this](const QString &key, const QVariantMap &record) {
    if (record.isEmpty()) settings.remove("versionReceipts/" + key);
    else settings.setValue("versionReceipts/" + key, record);
  };
  releases.previousOffer = [this](const QString &key) {
    const auto record = settings.value("versionReceipts/" + key).toMap();
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto at = record.value("at").toLongLong();
    static const QRegularExpression build("\\Aphase1-[a-f0-9]{12}\\z");
    if (!record.isEmpty() && at <= now && at >= now - 7 * 86400 &&
        build.match(record.value("target").toString()).hasMatch() &&
        build.match(record.value("from").toString()).hasMatch())
      return record;
    if (!record.isEmpty()) releases.saveOffer(key, {});
    return QVariantMap{};
  };
  settings.beginGroup("versionReceipts");
  const auto receiptKeys = settings.childKeys();
  settings.endGroup();
  for (const auto &key : receiptKeys)
    (void)releases.previousOffer(key); // Expire unused entries even if the PC stays offline.
  releases.peerRange = [this] {
    return connected() ? remoteRange : ReleaseCenter::ProtocolRange{};
  };
  releases.offer = [this](const QString &build, const QString &ticket) -> quint64 {
    if (!releases.peer().second || (!ticket.isEmpty() && !canStageRelease)) return 0;
    QJsonObject msg{{"action","releaseOffer"},{"build",build}};
    if (!ticket.isEmpty()) msg["downloadTicket"] = ticket;
    return send(msg);
  };
  connect(this, &Viewer::changed, &releases, &ReleaseCenter::refreshPeer);
  connect(this, &Viewer::profileChanged, &releases, &ReleaseCenter::profileChanged);
  connect(&releases, &ReleaseCenter::restart, this, [this] {
    disconnectHost();
    QCoreApplication::quit();
  });
  soundCenter.command = [this](QJsonObject request) { return send(request); };
  connect(&soundCenter, &SoundCenter::controlsChanged, this, [this] {
    for (auto &[_, agent] : agents)
      if (agent->app.isEmpty())
        configure(*agent);
  }, Qt::QueuedConnection);
  connect(this, &Viewer::devicesChanged, this, &Viewer::homeChanged);
  connect(this, &Viewer::accountChanged, this, &Viewer::homeChanged);
  connect(this, &Viewer::changed, this, &Viewer::updateDesktopSeconds);
  connect(this, &Viewer::changed, this, &Viewer::updateConnectionSummary);
  connect(this, &Viewer::videoChanged, this, &Viewer::updateConnectionSummary);
  setupAutomation();
  // Older builds stored a single side of the shortcut pair if the other
  // side was unchanged. Keep that user's previous target and key together.
  const bool customShortcut = settings.contains("hotkey") || settings.contains("hotkeyTarget");
  const QVariantMap defaults{{"desktopIme", "windows"},
                             {"fusionIme", "mac"},
                             {"scaleMode", "auto"},
                             {"momentum", true},
                             {"smooth", true},
                             {"invertWheel", false},
                             {"badge", true},
                             {"language", "zh-Hans"},
                             {"rawKeys", false},
                             {"keyProfile", "office"},
                             {"keyBindings", QVariantMap{}},
                             {"zoom", 1.},
                             {"reduceMotion", false},
                             {"toolbar", true},
                             {"desktopStatus", true},
                             {"quality", "auto"},
                             {"frameLimit", 30},
                             {"codec", "auto"},
                             {"frameRate", 0},
                             {"chroma", 420},
                             {"hdr", "auto"},
                             {"bitrate", 8000},
                             {"stillImages", true},
                             {"theme", "system"},
                             {"startFusion", true},
                             {"recoverPersonal", settings.value("recoverLink", true).toBool()},
                             {"recoverWake", true},
                             {"recoverLink", false},
                             {"hideOnShare", true},
                             {"playOnConnect", true},
                             {"keepMenu", true},
                             {"axEnabled", true},
                             {"axInput", false},
                             {"keepLayout", false},
                             {"rememberMacFrames", true},
                             {"skipHD", false},
                             {"restoreDelay", 30},
                             {"compact", false},
                             {"contrast", false},
                             {"opaque", false},
                             {"badgeStyle", "arrow"},
                             {"hotkey", customShortcut ? "off" : "optSpace"},
                             {"hotkeyTarget", customShortcut ? "palette" : "start"},
                             {"rememberDevices", true},
                             {"temporaryDays", 0},
                             {"lanKey", true},
                             {"useSystemAccent", false},
                             {"quitRemote", false},
                             {"firstLaunch", true},
                             {"singleApp", false},
                             {"listMode", false},
                             {"deviceGrid", false},
                             {"accent", "#1465e5"}};
  for (auto it = defaults.cbegin(); it != defaults.cend(); ++it) {
    auto value = settings.value(it.key(), it.value());
    prefs[it.key()] = validateKeys(it.key(), value) ? value : it.value();
  }
  // Bundle verification must not resume a saved account or run session jobs.
  if (offlineCheck)
    return;
  timer.setTimerType(Qt::PreciseTimer);
  timer.setInterval(15);
  reapTimer.setInterval(40);
  connect(&reapTimer, &QTimer::timeout, this, &Viewer::reapAgents);
  connect(&timer, &QTimer::timeout, this, &Viewer::tick);
  connect(this, &Viewer::changed, this, [this] {
    // An explicit connect or sign-in should never wait for the idle timer.
    if (timer.isActive() && timer.interval() > 15 && needsSessionPoll()) {
      timer.setTimerType(Qt::PreciseTimer);
      timer.setInterval(15);
    }
  });
  timer.start();
  loadServiceProfile();
}
void Viewer::finishConnection() {
  mediaNotice.reset();
  controlNotice.reset();
  controlWakes = false;
  activeMedia = QDeadlineTimer(0);
  if (peer && connected() && confirmedPair) {
    QJsonObject end{{"action", "goodbye"}, {"op", qint64(++sequence)},
                    {"epoch", qint64(epoch)}, {"inputVersion", qint64(inputVersion)}};
    if (offeringMask) {
      end["agentMask"] = int(offeringMask);
      end["agentNonce"] = offeringNonce;
    }
    offered = peer->finish(wire(end).toStdString()) && offeringMask;
  }
}
Viewer::~Viewer() {
#ifdef ZP_VIEWER_BINARY
  fixtureLogin.fill(0);
#endif
  clearVideo(true);
  soundCenter.close();
  dataControls.close();
  fileCenter.close();
  finishConnection();
  broker.changed = {};
  broker.cancel = {};
  broker.revoke();
  pending = {};
  clear();
  // Shutdown is the only point at which the event loop cannot reap children.
  reapTimer.stop();
  const QDeadlineTimer deadline(150);
  for (auto &a : retiring)
    finishAgentStop(*a, deadline);
  retiring.clear();
}
void Viewer::requestAgentStop(Agent &a) {
  a.starting = false;
  a.signer.disconnect(this);
  a.process.disconnect(this);
  if (a.signer.state() != QProcess::NotRunning)
    a.signer.kill();
  if (a.process.state() != QProcess::NotRunning)
    a.process.closeWriteChannel();
}
void Viewer::finishAgentStop(Agent &a, const QDeadlineTimer &deadline) {
  auto &p = a.process;
  if (p.state() != QProcess::NotRunning &&
      !p.waitForFinished(int(deadline.remainingTime()))) {
    p.kill();
    p.waitForFinished(1500);
  }
  if (a.signer.state() != QProcess::NotRunning)
    a.signer.waitForFinished(200);
}
void Viewer::stopAgent(const QString &key) {
  auto it = agents.find(key);
  if (it == agents.end())
    return;
  if (pointerTarget && sources.value(pointerTarget)["app"].toString() == key)
    pointerTarget = 0;
  retireAgent(std::move(it->second));
  agents.erase(it);
}
void Viewer::retireAgent(std::unique_ptr<Agent> a) {
  // The old instance must not receive any more IPC (including a late
  // activation) or delay the new view's input lease while AppKit exits.
  requestAgentStop(*a);
  a->frames.clear();
  a->retirement = QDeadlineTimer(150);
  retiring.push_back(std::move(a));
  if (!reapTimer.isActive())
    reapTimer.start();
}
void Viewer::reapAgents() {
  std::erase_if(retiring, [](auto &a) {
    if (a->process.state() == QProcess::NotRunning &&
        a->signer.state() == QProcess::NotRunning)
      return true;
    if (a->retirement.hasExpired()) {
      if (a->process.state() != QProcess::NotRunning)
        a->process.kill();
      if (a->signer.state() != QProcess::NotRunning)
        a->signer.kill();
      a->retirement = QDeadlineTimer(1500);
    }
    return false;
  });
  if (retiring.empty())
    reapTimer.stop();
}
void Viewer::clear() {
  startMenu.close();
  resume = {};
  retakeOp = 0;
  focusProtocol = retakeOffered = false;
  typingFocus = {};
  releaseOnPause.clear();
  pointerTarget = 0;
  separatePointer = false;
  considered.clear();
  hdUnmoved.clear();
  plannedDisplay.clear();
  preparedKey.clear();
  displayMatched = false;
  layoutOp = choiceEpoch = 0;
  layoutChoices.clear();
  scheduling = false;
  layoutDue = QDeadlineTimer(700);
  displayInfo.clear();
  cancelDisplayRestore();
  parked.clear();
  solo.clear();
  finishLaunch();
  pendingActivation = {};
  activationOp = 0;
  for (auto &[_, a] : agents)
    retireAgent(std::move(a));
  agents.clear();
  sources.clear();
  placement.reset();
  apps.clear();
  icons.clear();
  clearTray();
  keywords.clear();
  windowKeywords.clear();
  catalogDirty = true;
  displays.clear();
}
void Viewer::disconnectHost() { endSession(); }
void Viewer::endSession() {
  // Stopping during a retry delay cancels only the pending connection.
  // A fresh account login may still be in Keychain, or waiting on backoff.
  if (recovery && !recovery->attempted && !peer && !connected() &&
      !recovery->domain.isEmpty()) {
    const bool restore = canRestoreLobby(*recovery);
    stopConnection();
    if (restore && !sleeping && !loginAttempt)
      resumeLogin();
    note = "已取消自动重连";
    emit changed();
    return;
  }
  closeSession(true);
}
void Viewer::closeSession(bool staySignedIn) {
  // Media may already have lost its epoch by the time the Stop click arrives.
  // Only the account owner (signOut, invalid login or a fresh login attempt)
  // releases the client. A second Stop must not tear down a returning lobby.
  if (staySignedIn && !peer && !connected() && selfHosted() && !recovery &&
      (lobbyFailures || loginRetry.isActive()))
    return;
  const bool keep = staySignedIn && selfHosted() && !loginAttempt &&
                    (service || loginRetry.isActive());
  const bool returnNeeded = keep && service && !lobbyFailures &&
      (peer || connected() || !expectedBinding.isEmpty() || accountInfo.value("submitting").toBool() ||
       accountInfo.value("state") == "request" || accountInfo.value("state") == "bound");
  const bool notifyAccount = returnNeeded || (!keep && !accountInfo.isEmpty());
  if (staySignedIn)
    rememberLibrary();
  else
    libraryCache.clear();
  cancelWorkspace();
  workspaceFrames.clear();
  captureGroup.clear();
  tiledGroup.clear();
  beforeTiling.clear();
  clearWorkspaceIssues();
  cancelLibraryLaunch();
  diagnostic.retire();
  stopConnection();
  clearVideo(true);
  soundCenter.close();
  dataControls.close();
  fileCenter.close();
  finishConnection();
  desktopPause.reset();
  desktopNotice = false;
  desktopWaitOffered = 0;
  offeredDesktopFollow = false;
  onSecureDesktop = false;
  beforeSecureRights = 0;
  sasSupported = false;
  desktopShortcutSupported = false;
  agentLink.reset();
  broker.revoke();
  cancelAutomation("disconnected", false);
  automationPaused = false;
  adminOp = 0;
  epoch = 0;
  pendingArtwork.clear();
  clear();
  peer.reset();
  if (!keep)
    releaseClient();
  ++keyRequest;
  peerKey.clear();
  peerHostName.clear();
  presentationLan.clear();
  alternate.reset();
  pairAlias.clear();
  trustSince = 0;
  trustDays = trustScope = 0;
  personalPair = nearbyPair = awaitingReceipt = pairVerified = localConfirmation = false;
  pairChallenge.clear();
  pairCode.clear();
  watchOnly = newApproval = retainable = legacyScope = presented = false;
  sessionLimit = 0;
  requestedView.clear();
  requestedHdUpgrade = 0;
  hdFallback.clear();
  hostAddress.clear();
  expectedKey.clear();
  expectedBinding.clear();
  comparison.clear();
  loadingKey = keep && loginRetry.isActive() && !service;
  persistentKey = oneTimePair = confirmedPair = quickPair = remembered = false;
  endpoint.clear();
  isFusion = false;
  fileView = supportsFileView = hiddenView = false;
  isPreview = suspended = viewerHold = manualPause = linkPause = multi = false;
  reselectAfterLocal = reselectAfterLink = reselectAfterDesktop = false;
  desktopRefusal.clear();
  viewerPulse = {};
  hostPaused = false;
  ignoreInputThrough = 0;
  rights = inputVersion = 0;
  displayedScreen.clear();
  movedDisplay.clear();
  layoutState.clear();
  layoutLeft = layoutMs = 0;
  privateOverlay = false;
  supportsPrivacy = privacyBlocked = curtainOn = privacyMouseOnly = supportsMatch = desktopAdjusted = restoreScreen = false;
  screenRequest = 0;
  privacyFailure.clear();
  stopLayout = localRestore = false;
  path.clear();
  note = "已断开连接";
  if (returnNeeded)
    returnAccount();
  if (notifyAccount)
    emit accountChanged();
  emit catalogChanged();
  emit changed();
}
QString Viewer::startupIssue() const {
  // Do not launch helpers, unlock Keychain or probe remote machines on startup.
  auto dir = QCoreApplication::applicationDirPath();
#ifdef ZP_VIEWER_BINARY
  dir = QFileInfo(QString::fromUtf8(ZP_VIEWER_BINARY)).absolutePath();
#endif
  const auto runnable = [](const QString &path) {
    const QFileInfo info(path);
    return info.isFile() && info.isExecutable();
  };
  if (!runnable(dir + "/ZephpaneAgent"))
    return "viewer";
  if (!runnable(StartMenuBridge::executable()))
    return "menu";
  return {};
}

QStringList Viewer::localAddresses() const {
  // A self-assigned Wi-Fi address must not hide a usable wired connection.
  QStringList wifi, wired, link;
  for (const auto &nic : QNetworkInterface::allInterfaces()) {
    if ((nic.type() != QNetworkInterface::Wifi &&
         nic.type() != QNetworkInterface::Ethernet) ||
        !nic.flags().testFlag(QNetworkInterface::IsUp) ||
        !nic.flags().testFlag(QNetworkInterface::IsRunning) ||
        nic.flags().testFlag(QNetworkInterface::IsLoopBack))
      continue;
    for (const auto &addr : nic.addressEntries()) {
      const auto ip = addr.ip();
      if (ip.protocol() != QAbstractSocket::IPv4Protocol ||
          (!ip.isPrivateUse() && !ip.isLinkLocal()) || ip.isLoopback())
        continue;
      auto &list = ip.isLinkLocal() ? link
                   : nic.type() == QNetworkInterface::Wifi ? wifi : wired;
      list.append(ip.toString() + ":48730");
    }
  }
  auto all = wifi + wired + link;
  all.removeDuplicates();
  return all;
}

QString Viewer::localAddress() const { return localAddresses().value(0); }

quint64 Viewer::send(QJsonObject j) {
  if (!peer || !epoch || desktopPause)
    return 0;
  // A queued IPC event may be delivered before the next timer tick. Never
  // enqueue a new operation while the previous image could be frozen.
  if (viewerPulse.overdue(inputClock())) {
    const auto action = j["action"].toString();
    if (!(action == "privacy" && j["enabled"] == false) &&
        action != "pulse" && action != "blur" && action != "linkHold" &&
        action != "agentCancel" &&
        action != "soundStop" && action != "media" && action != "visibility" &&
        action != "videoSeen" && action != "videoFallback" &&
        action != "videoDelay" && action != "report" && action != "verifyStill")
      return 0;
  }
  j["op"] = qint64(++sequence);
  j["epoch"] = qint64(epoch);
  j["inputVersion"] = qint64(inputVersion);
  if (!peer->send(wire(j).toStdString())) {
    note = "操作发送失败";
    emit changed();
    return 0;
  }
  if (!firstInput && presented) {
    const auto action = j["action"].toString();
    if (action == "down" || action == "text" || action == "key" ||
        action == "desktopShortcut" || action == "wheel" || action == "activate") {
      firstInput = sequence;
      recordStage("input");
    }
  }
  // Keep only surfaces that could have held a button or key since focus.
  // Releases are idempotent and the Windows host checks the actual source.
  const auto id = j["id"].toInt();
  if (id && sources.contains(id)) {
    const auto action = j["action"].toString();
    if (action == "move" || action == "down" || action == "wheel" ||
        action == "key" || action == "desktopShortcut" || action == "zoom" || action == "text")
      peer->noteInteraction();
    if (controlWakes && (action == "down" || action == "wheel" || action == "key" ||
                         action == "desktopShortcut" || action == "zoom" ||
                         action == "text" || action == "activate"))
      activeMedia.setRemainingTime(1400);
    if (action == "down" || (action == "key" && j["down"].toBool()))
      releaseOnPause.insert(id);
    else if (action == "blur")
      releaseOnPause.remove(id);
  }
  return sequence;
}
bool Viewer::canSendSas() const {
  return connected() && sasSupported && (rights & zeph::Input) && !hiddenView &&
         !agentLink && !suspended;
}
bool Viewer::trayAvailable() const {
  return mirrorTray && personalControl() && !suspended && !hiddenView &&
         !onSecureDesktop && !desktopPause &&
         zeph::granted(rights, zeph::Launch | zeph::Input | zeph::Fusion);
}
void Viewer::clearTray() {
  const bool hadTray = mirrorTray;
  tray.clear();
  trayRequest.clear();
  trayOperation = 0;
  mirrorTray = trayError = false;
  if (hadTray)
    emit trayChanged();
}
void Viewer::refreshTray() {
  if (trayAvailable())
    send({{"action", "trayRefresh"}});
}
void Viewer::openTray(const QString &key) {
  if (!trayAvailable() || !tray.contains(key) || openingTrayItem())
    return;
  trayRequest = key;
  trayError = false;
  trayOperation = send({{"action", "trayOpen"}, {"key", key}});
  if (!trayOperation) {
    finishTray(false);
    return;
  }
  emit trayChanged();
  QTimer::singleShot(4000, this, [this, op = trayOperation, session = epoch] {
    if (session == epoch && trayOperation == op)
      finishTray(false);
  });
}
void Viewer::finishTray(bool opened) {
  if (!openingTrayItem())
    return;
  trayRequest.clear();
  trayOperation = 0;
  trayError = !opened;
  emit trayChanged();
  if (opened && trayAvailable()) {
    emit trayActivated();
    if (!isFusion)
      switchMode();
  }
}
void Viewer::trayEvent(const QJsonObject &j) {
  if (!mirrorTray || !personalControl() || hiddenView || onSecureDesktop)
    return;
  if (j["type"] == "trayResult") {
    if (j["key"].toString() == trayRequest)
      finishTray(j["opened"].toBool());
    return;
  }
  const auto rows = j["rows"].toArray();
  if (rows.size() > 50)
    return;
  for (const auto &v : rows) {
    const auto row = v.toObject();
    const auto key = row["key"].toString();
    if (key.size() != 32 || QByteArray::fromHex(key.toLatin1()).toHex() != key.toLatin1())
      continue;
    if (row["remove"].toBool()) {
      tray.remove(key);
      continue;
    }
    auto name = row["label"].toString().simplified().left(128);
    if (name.isEmpty() || (!tray.contains(key) && tray.size() >= 48))
      continue;
    QByteArray png;
    const auto icon = row["icon"].toString();
    if (icon.size() == 5464) {
      const auto bytes = QByteArray::fromBase64(icon.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
      if (bytes.size() == 4096) {
        QImage image(reinterpret_cast<const uchar *>(bytes.constData()), 32, 32, 128,
                     QImage::Format_ARGB32_Premultiplied);
        QBuffer output(&png);
        if (output.open(QIODevice::WriteOnly))
          image.save(&output, "PNG");
      }
    }
    tray[key] = {name, png, row["fallback"].toBool()};
  }
  emit trayChanged();
}
void Viewer::switchMode() {
  const bool switching = fusionIntent && fusionIntent->op && !isFusion;
  stopPendingOpen(false);
  if (!switching) requestModeChange();
}
quint64 Viewer::requestModeChange() {
  if (!connected() || hiddenView || layoutChanging() || !(rights & (isFusion ? zeph::Desktop : zeph::Fusion)))
    return 0;
  cancelDisplayRestore();
  if (!isFusion) {
    // Keep the per-device target when returning from the full desktop.
    if (fusionTarget().isEmpty())
      requestedView = "standard";
    stopLayout = false;
  }
  return send({{"action", "mode"},
               {"mode", isFusion ? "desktop" : "fusion"},
               {"keepLayout", prefs.value("keepLayout").toBool()}});
}
quint64 Viewer::moveToDisplay(int id, QString screen) {
  auto op = layoutAction(id, screen, false);
  if (op) {
    auto app = sources.value(id)["app"].toString();
    // Suppress automatic retries immediately, but wait for actual success
    // before changing this app's persistent HD preference.
    layoutChoices[app] = {op, epoch, screen.isEmpty()};
    for (auto it = sources.cbegin(); it != sources.cend(); ++it)
      if (it.value()["app"].toString() == app)
        considered.insert(it.key());
  }
  return op;
}
void Viewer::confirmLayout(const QJsonObject &ack) {
  if (layoutChoices.isEmpty() || ack["action"] != "layout")
    return;
  const auto op = quint64(ack["op"].toInteger());
  for (auto it = layoutChoices.begin(); it != layoutChoices.end(); ++it) {
    if (it->operation != op)
      continue;
    const auto app = it.key();
    const auto choice = it.value();
    layoutChoices.erase(it);
    if (!ack["ok"].toBool() || epoch != choice.generation || !isFusion ||
        !zeph::granted(rights, zeph::Layout) || !apps.contains(app))
      return;
    if (choice.restore)
      settings.setValue(appKey(app) + "/skipHD", true);
    else
      settings.remove(appKey(app) + "/skipHD");
    emit catalogChanged();
    return;
  }
}
quint64 Viewer::layoutAction(int id, QString screen, bool automatic) {
  const auto row = sources.value(id);
  if (localRestore && !screen.isEmpty())
    return 0;
  if (!isFusion || suspended || !zeph::granted(rights, zeph::Layout) ||
      row["app"].toString().isEmpty() || !row["track"].toInteger() ||
      (screen.isEmpty()
           ? !row["migrated"].toBool()
           : (!displayInfo.value(screen)["virtualScreen"].toBool() ||
              displayInfo.value(screen)["primary"].toBool() ||
              row["owner"].toInt())))
    return 0;
  // Capture the visible size before Windows can publish a staging frame.
  if (!screen.isEmpty() && !row["migrated"].toBool())
    localAction("rememberHomeSize", id);
  return send({{"action", "layout"},
               {"auto", automatic},
               {"id", id},
               {"track", row["track"]},
               {"geometry", row["geometry"]},
               {"restore", screen.isEmpty()},
               {"display", screen},
               {"delay", qBound(0, prefs.value("restoreDelay").toInt(), 120)}});
}
quint64 Viewer::restoreLayout() {
  if (layoutChanging())
    return 0;
  layoutChoices.clear();
  stopLayout = true;
  return (rights & zeph::Layout) ? send({{"action", "restoreAll"}}) : 0;
}
void Viewer::selectDisplay(QString d) { showDesktop(d, false, false); }
void Viewer::showDesktop(QString d, bool temporary, bool all) {
  if (layoutChanging() || !(rights & zeph::Desktop) || (!d.isEmpty() && !displays.contains(d)))
    return;
  cancelDisplayRestore();
  QJsonObject request{{"action", temporary && isFusion ? "preview" : "display"},
                      {"display", d.isEmpty() ? displayedScreen : d},
                      {"keepLayout", prefs.value("keepLayout").toBool()},
                      {"allScreens", all}, {"show", true}};
  if (!temporary && !all && !d.isEmpty() && (d != displayedScreen || multi || isFusion) &&
      addDesktopTarget(request, d, true)) {
    request["fitVirtual"] = true;
    requestScreenChange(request);
  } else {
    send(request);
  }
}
bool Viewer::canHideForTransfers() const {
  return personalControl() && supportsFileView && !isFusion && !isPreview &&
         !hiddenView && !suspended && !secureDesktop() &&
         (rights & (zeph::fileRights | zeph::Forward));
}

bool Viewer::hideForTransfers() {
  return canHideForTransfers() && send({{"action", "transferView"}, {"hide", true}});
}

void Viewer::closeDesktop() {
  if (!connected() || hiddenView)
    return;
  if (isPreview) {
    hidePreview();
    return;
  }
  if (isFusion)
    return;
  if (fileCenter.hasWork() || dataControls.listening()) {
    // Never implicitly opt into background automation. Keep the existing
    // data-plane grants and rotate the view generation on the host.
    if (supportsFileView)
      send({{"action", "transferView"}, {"hide", true}});
    else {
      note = "当前主机不支持单独收起画面，已保留传输";
      emit changed();
    }
    emit showWorkspace(4);
    return;
  }
  // readAgent is consuming this desktop's process. Dispose only once the
  // current callback has returned and only in the same connection.
  QTimer::singleShot(0, this, [this, prior = epoch, link = peer.get()] {
    if (epoch == prior && peer.get() == link && !isPreview && !isFusion &&
        !hiddenView)
      disconnectHost();
  });
}
void Viewer::hidePreview() {
  if (isPreview)
    send({{"action", "preview"}, {"show", false}});
}
bool Viewer::hasFusionWindow() const {
  for (const auto &row : sources)
    if (!row["app"].toString().isEmpty() && visibleSource(row))
      return true;
  return false;
}
// Accessory windows intentionally have no Dock entry. If a different
// application or Space covered one, bring back only its existing Mac window.
int Viewer::pendingDialogId() const {
  if (!connected() || !isFusion || hiddenView || onSecureDesktop || fileView ||
      agentLink || desktopPause)
    return 0;
  int foreground = 0, chooser = 0, owned = 0;
  for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
    const auto &row = it.value();
    if (it.key() <= 0 || row["epoch"].toInteger() != qint64(epoch) ||
        row["track"].toInteger() <= 0 || row["restricted"].toBool() ||
        row["blankPopup"].toBool())
      continue;
    if (row["secureDialog"].toBool() && row["app"] == "zephpane.uac")
      return it.key();
    if (row["systemDialog"].toBool() && row["app"].toString() == chooserAgent) {
      chooser = it.key();
      if (row["dialogForeground"].toBool())
        foreground = it.key();
    } else if (row["activeDialog"].toBool() && !row["popupSurface"].toBool() &&
               !row["menu"].toBool() && !row["systemDialog"].toBool() &&
               !row["app"].toString().isEmpty()) {
      const auto parent = sources.constFind(row["owner"].toInt());
      if (parent != sources.cend() && parent.key() != it.key() &&
          parent.value()["app"] == row["app"] && parent.value()["epoch"] == row["epoch"] &&
          parent.value()["track"].toInteger() > 0 && !parent.value()["restricted"].toBool())
        owned = it.key();
    }
  }
  return foreground ? foreground : owned ? owned : chooser;
}
bool Viewer::showPendingDialog() {
  const int id = pendingDialogId();
  if (!id)
    return false;
  const auto it = agents.find(sources.value(id)["app"].toString());
  if (it == agents.end() || !it->second || it->second->starting ||
      it->second->process.state() != QProcess::Running)
    return false;
  yieldToAgent(int(it->second->process.processId()));
  localAction("showDialog", id);
  return true;
}
// Windows display names need not be contiguous. A virtual DISPLAY5 can
// be the second active monitor, and primary-first sorting can move it again.
static int displayNumber(const QString &key, qsizetype index) {
  const auto pos = key.lastIndexOf("DISPLAY", -1, Qt::CaseInsensitive);
  if (pos >= 0) {
    const auto suffix = QStringView(key).mid(pos + 7);
    if (!suffix.isEmpty() && suffix.size() <= 5 &&
        std::all_of(suffix.begin(), suffix.end(), [](QChar c) { return c >= u'0' && c <= u'9'; })) {
      const int number = suffix.toInt();
      if (number > 0)
        return number;
    }
  }
  return int(index + 1);
}
QVariantList Viewer::monitors() const {
  QVariantList rows;
  for (const auto &key : displays) {
    auto row = displayInfo.value(key).toVariantMap();
    row["displayNumber"] = displayNumber(key, rows.size());
    row["output"] = outputFor(key);
    row["canRoute"] = !outputPath(key).isEmpty();
    rows << row;
  }
  return rows;
}
QJsonObject Viewer::agentConfiguration(const QString &app) const {
  auto j = QJsonObject::fromVariantMap(appPreferences(app));
  for (const auto *local : {"macOutput", "windowRate", "windowQuality", "launchView", "launchAction"})
    j.remove(local);
  j["type"] = "config";
  j["device"] = device;
  j["label"] = deviceName();
  j["isDesktop"] = app.isEmpty();
  j["solo"] = !app.isEmpty() && solo == app;
  j["pictureMenu"] = app.isEmpty() && canAdjustPicture();
  if (app.isEmpty()) {
    j["desktopStatus"] = prefs.value("desktopStatus").toBool() && !onSecureDesktop;
    j["metrics"] = desktopMetrics();
    j["privacyAvailable"] = privacyAvailable();
    j["privacyReason"] = privacyReason();
    j["privacyOn"] = privacyOn();
    j["desktopMatchAvailable"] = desktopMatchAvailable();
    j["desktopMatched"] = desktopMatched();
    j["desktopRestorePending"] = desktopRestorePending();
    j["filesOnlyAvailable"] = canHideForTransfers();
    j["canHdFusion"] = personalControl() && !onSecureDesktop && !isPreview &&
                       zeph::granted(rights, zeph::Fusion | zeph::Layout);
    QJsonObject screenDetails;
    for (const auto &name : displays) {
      const auto info = displayInfo.value(name);
      screenDetails[name] = QJsonObject{{"number", displayNumber(name, screenDetails.size())},
                                        {"width", info["width"].toInt()},
                                        {"height", info["height"].toInt()},
                                        {"hz", info["refreshHz"].toInt()},
                                        {"hdr", info["hdrActive"].toBool()}};
    }
    j["screenDetails"] = screenDetails;
    j["canArrangeScreens"] = !localOutputs.isEmpty() && !outputPath().isEmpty() &&
                              !displays.isEmpty() && (rights & zeph::Desktop);
    j["desktopRoutes"] = desktopRoutes();
  }
  if (app.isEmpty() && soundCenter.personal() && !onSecureDesktop) {
    j["systemSound"] = true;
    j["listening"] = soundCenter.listening();
    j["muteWindows"] = soundCenter.muteWindows();
    j["muteError"] = soundCenter.muteError();
  }
  j["inputVersion"] = qint64(inputVersion);
  j["viewerGeneration"] = viewerGeneration;
  j["paused"] = suspended;
  j["inputHeld"] = viewerHold;
  j["canHoldInput"] = canHoldInput();
  j["canRetake"] = canRetake();
  j["linkPaused"] = linkPaused();
  j["clickToResume"] = needsTarget() && !suspended;
  j["refreshing"] = resume.id && !suspended && reselectAfterLink &&
                    !reselectAfterDesktop && !reselectAfterLocal;
  j["localHandoff"] = reselectAfterLocal && !suspended;
  j["desktopReturned"] = reselectAfterDesktop;
  if (app.isEmpty() && !desktopRefusal.isEmpty() && needsTarget() && !suspended)
    j["desktopRefusal"] = desktopRefusal;
  j["manual"] = manuallyPaused();
  j["canControl"] = bool(rights & zeph::Input);
  j["secureDesktop"] = onSecureDesktop;
  j["sas"] = sasSupported;
  j["desktopShortcut"] = desktopShortcutSupported;
  j["hdrMode"] = prefs.value("hdr").toString();
  j["canReceiveFiles"] = !onSecureDesktop && bool(rights & zeph::FileReceive);
  j["windowDrop"] = documentCenter.acceptsWindowDrop();
  j["sendHere"] = documentCenter.supportsSendHere && documentCenter.acceptsWindowDrop();
  j["filePaste"] = !onSecureDesktop && documentCenter.acceptsPaste();
  if (!onSecureDesktop && !hiddenView && !watchOnly && !agentLink &&
      (rights & zeph::Input) && (rights & (zeph::ClipImage | zeph::ClipText)))
    j["pasteStatus"] = dropCenter.pasteStatus();
  j["dropText"] = !onSecureDesktop && bool(dropCenter.formats() & zeph::ClipText);
  j["dropImage"] = !onSecureDesktop && bool(dropCenter.formats() & zeph::ClipImage);
  j["preview"] = isPreview;
  auto order = displays;
  if (app.isEmpty() && !order.isEmpty()) {
    QString primary;
    QJsonArray virtuals;
    QJsonObject virtualInfo;
    for (const auto &name : std::as_const(order)) {
      const auto info = displayInfo.value(name);
      if (info["primary"].toBool())
        primary = name;
      if (info["virtualScreen"].toBool() || info["virtualOutput"].toBool()) {
        virtuals << name;
        QJsonObject target;
        target["name"] = info["adapter"].toString().left(120);
        target["width"] = info["width"].toInt();
        target["height"] = info["height"].toInt();
        target["hz"] = info["refreshHz"].toInt();
        target["hdr"] = info["hdrActive"].toBool();
        target["fit"] = personalControl() && !isPreview && !suspended && !localRestore &&
                         movedDisplay.isEmpty() && !info["primary"].toBool() &&
                         !info["displayKey"].toString().isEmpty();
        virtualInfo[name] = target;
      }
    }
    if (!primary.isEmpty()) {
      order.move(order.indexOf(primary), 0);
      j["primaryDisplay"] = primary;
    }
    j["virtualDisplays"] = virtuals;
    j["virtualInfo"] = virtualInfo;
  }
  j["screens"] = QJsonArray::fromStringList(order);
  j["display"] = displayedScreen;
  j["allScreens"] = multi;
  j["canFusion"] = !onSecureDesktop && bool(rights & zeph::Fusion);
  j["axEnabled"] = !onSecureDesktop && (rights & zeph::Inspect) && !automationPaused &&
                   prefs.value("axEnabled").toBool();
  j["axInput"] = !onSecureDesktop && (rights & zeph::Automate) && !automationPaused && !suspended &&
                 prefs.value("axInput").toBool();
  return j;
}
void Viewer::configure(Agent &a) {
  if (a.process.state() == QProcess::Running)
    write(a, wire(agentConfiguration(a.app)));
}
void Viewer::setPreference(QString key, QVariant value) {
  if (!prefs.contains(key) || !validateKeys(key, value))
    return;
  if (key == "codec" &&
      !QStringList{"auto", "vp8", "avc", "hevc"}.contains(value.toString()))
    return;
  if ((key == "frameRate" && !QList<int>{0, 30, 60, 120}.contains(value.toInt())) ||
      (key == "chroma" && !QList<int>{420, 422, 444}.contains(value.toInt())) ||
      (key == "hdr" && !QStringList{"auto", "on", "off"}.contains(value.toString())))
    return;
  if (key == "frameRate" || key == "chroma")
    value = value.toInt();
  if (key == "temporaryDays") {
    if (!zeph::document::retentionDays(value.toInt())) return;
    value = value.toInt();
  }
  if (key == "frameLimit")
    value = qBound(1, value.toInt(), 240);
  if (key == "bitrate")
    value = qBound(256, value.toInt(), 64000);
  if (key == "zoom")
    value = qBound(.25, value.toDouble(), 4.);
  if (key == "restoreDelay")
    value = qBound(0, value.toInt(), 120);
  if (key == "fusionIme" && value.toString() != "mac")
    return;
  if (prefs.value(key) == value)
    return;
  prefs[key] = value;
  if (key == "temporaryDays") documentCenter.retentionChanged();
  if ((key == "axEnabled" || key == "axInput") && !value.toBool() &&
      pending.key.startsWith("AX:"))
    cancelAutomation("ax-disabled");
  // A legacy choice applies to both categories only on migration. Later
  // changes to recovery for other paired devices must not change my devices.
  if (key == "recoverLink" && !settings.contains("recoverPersonal"))
    settings.setValue("recoverPersonal", prefs.value("recoverPersonal"));
  settings.setValue(key, value);
  if (key == "hotkey" || key == "hotkeyTarget") {
    const auto other = key == "hotkey" ? "hotkeyTarget" : "hotkey";
    settings.setValue(other, prefs.value(other));
  }
  if (desktopPause && !value.toBool() &&
      (key == "rememberDevices" || (key == "lanKey" && !selfHosted())))
    stopDesktopWait();
  if (loadingKey && !selfHosted() && milestones.contains("identity") &&
      !value.toBool() && (key == "lanKey" || key == "rememberDevices"))
    cancelOpening();
  if (sleepIntent && !value.toBool() &&
      (key == "recoverWake" || key == "rememberDevices" ||
       (key == "lanKey" && sleepIntent->domain.isEmpty())))
    sleepIntent.reset();
  if (recovery && !value.toBool() &&
      ((key == (recovery->personal ? "recoverPersonal" : "recoverLink") &&
        !recovery->afterDesktop && !recovery->afterSleep) || key == "rememberDevices" ||
       (key == "recoverWake" && recovery->afterSleep) ||
       (key == "lanKey" && recovery->domain.isEmpty())))
    cancelOpening();
  if (key == "rememberDevices" && !value.toBool()) {
    clearSessionHistory();
    cancelDisplayRestore();
    settings.remove("deviceViews");
    settings.remove("linkedCards");
    settings.remove("versionReceipts");
    settings.remove("localOutputs");
    tiledGroup.clear();
    beforeTiling.clear();
    if (!captureGroup.isEmpty()) {
      captureGroup.clear();
      Q_EMIT desktopLayoutResult(false);
    }
    settings.remove("workspaces");
    workspaceFrames.clear();
    cancelWorkspace();
    clearWorkspaceIssues();
    groupBook.reset();
    libraryCache.clear();
    cancelLibraryLaunch();
  }
  if ((key == "lanKey" || key == "rememberDevices") && !value.toBool()) {
    presentationLan.clear();
    alternate.reset();
  }
  if (key == "lanKey" || key == "rememberDevices")
    emit devicesChanged();
  if ((key == "rememberDevices" || key == "startFusion") && !peer &&
      accountInfo.value("state") == "online") {
    refreshAccountTrust();
    emit accountChanged();
  }
  if (key == "quality" || key == "frameLimit" || key == "bitrate" ||
      key == "stillImages" || key == "codec" || key == "hdr" ||
      key == "chroma" || key == "frameRate") {
    dismissPictureChoice();
    if (!++pictureRequest)
      ++pictureRequest;
    shownNotices.clear();
    if (canAdjustPicture())
      pictureChange = QDeadlineTimer(6000);
    emit pictureNoticeChanged({});
    configureVideo();
  }
  if (key == "singleApp" && !value.toBool())
    focusApp({});
  for (auto &[_, a] : agents)
    configure(*a);
  emit changed();
}
void Viewer::surfaceNotice(int source, const QString &text) {
  if (hiddenView || onSecureDesktop || text.isEmpty())
    return;
  for (const auto &row : std::as_const(sources)) {
    const auto id = row["id"].toInt();
    const auto app = row["app"].toString();
    if ((source ? id != source : !app.isEmpty()) || !visibleSource(row))
      continue;
    auto agent = agents.find(app);
    if (agent != agents.end())
      write(*agent->second, wire({{"type", "notice"}, {"id", id}, {"text", text.left(140)}}));
  }
}
void Viewer::localAction(QString kind, int id) {
  const auto row = sources.value(id);
  if (row.isEmpty())
    return;
  auto it = agents.find(row["app"].toString());
  if (it != agents.end())
    write(*it->second, wire({{"type", "local"}, {"id", id}, {"kind", kind}}));
}
void Viewer::applyAccess(const QJsonObject &j) {
  bool wasSuspended = suspended;
  const bool wasLink = linkPause || viewerPulse.waiting();
  const auto priorVersion = inputVersion;
  const auto priorRights = rights;
  const auto ceiling = (service ? service->ceiling() : zeph::knownRights) &
                       (agentLink ? agentLink->mask :
                        quickPair ? trustScope : zeph::knownRights);
  rights = zeph::sessionScope(
      uint32_t(j["rights"].toInt(int(zeph::standard))) & ceiling, watchOnly);
  if ((rights ^ priorRights) & zeph::Launch)
    catalogDirty = true;
  inputVersion = uint32_t(j["inputVersion"].toInteger());
#ifdef ZP_FIXTURE_BINARY
  auto folder = QDir(bundles.path()).canonicalPath() + "/Exchange";
#else
  auto folder = QDir::home().canonicalPath() +
                "/Library/Application Support/Zephpane/Exchange";
#endif
  const bool fresh = (!quickPair || personalPair) && !watchOnly && !agentLink;
  if (!zeph::granted(rights, zeph::Layout))
    layoutChoices.clear();
  const bool personal = personalControl();
  QStringList places;
  if (personal && j["fileRoots"].toArray().size() <= 27) {
    for (const auto &id : j["fileRoots"].toArray())
      places << id.toString();
  }
  fileCenter.bind(peer.get(), rights, fresh && j["writeback"].toBool(), folder,
                  j["fileVersion"].toInt(), j["selectedFolder"].toBool(),
                  fresh && j["recycle"].toBool(), std::move(places));
  documentCenter.supportsPaste = personal && j["filePaste"].toBool();
  documentCenter.supportsDrop = personal && j["windowDrop"].toInt() == 1 &&
                                !j["selectedFolder"].toBool();
  documentCenter.supportsSendHere = documentCenter.supportsDrop && j["sendHere"].toBool();
  documentCenter.supportsOpen =
      fresh && j["fileVersion"].toInt() >= 4 && j["openDocuments"].toBool();
  documentCenter.configurePolicy(personal && j["documentPolicy"].toInt() == 1);
  // An assistance ticket has the same peer key as a regular connection,
  // but no verified device binding. Never open its saved TCP rules.
  const bool keepPorts = !oneTimePair && !peerKey.isEmpty() && (!selfHosted() || !trustRecord().isEmpty());
  dataControls.bind(peer.get(), rights, folder, keepPorts ? &settings : nullptr,
                    keepPorts ? deviceKey() : QString{}, personal,
                    zeph::clipboardProtocol(j["clipboardVersion"].toInt()));
  const bool alreadyHeld = hostPaused, wasManual = manualPause;
  focusProtocol = j["focusVersion"].toInt() == 1;
  retakeOffered = j["canRetake"].toBool();
  hostPaused = j["paused"].toBool();
  suspended = viewerHold || hostPaused || viewerPulse.waiting();
  manualPause = hostPaused && j["manual"].toBool();
  linkPause = hostPaused && j["linkPaused"].toBool();
  if (!(rights & zeph::Inspect)) {
    if (!broker.clients().isEmpty())
      broker.revoke();
    cancelAutomation("revoked");
  } else {
    for (auto v : broker.clients()) {
      const auto ticket = v.toMap();
      if ((ticket["input"].toBool() && !(rights & zeph::Automate)) ||
          (ticket["capture"].toBool() && !(rights & zeph::CaptureWindow)))
        broker.revoke(ticket["key"].toString());
    }
    if ((suspended || inputVersion != priorVersion) && pending.writing)
      cancelAutomation("interrupted");
  }
  isPreview = j["preview"].toBool();
  supportsFileView = j["supportsTransferView"].toBool();
  fileView = supportsFileView && j["transferView"].toBool();
  hiddenView = fileView || j["background"].toBool();
  if (!onSecureDesktop && beforeSecureRights &&
      (rights != (beforeSecureRights & ~zeph::dataRights) || hiddenView || isPreview ||
       manualPause || watchOnly || !personalControl()))
    beforeSecureRights = 0;
  if (personal && !onSecureDesktop && !hiddenView && j["trayVersion"].toInt() == 1 &&
      zeph::granted(rights, zeph::Launch | zeph::Input | zeph::Fusion)) {
    if (!mirrorTray) {
      mirrorTray = true;
      emit trayChanged();
    }
  } else {
    clearTray();
  }
  // Background automation and a file-only transfer intentionally have no
  // remote surface. A granted session is ready without a displayed frame.
  if (hiddenView && connected() && opening() && milestones.contains("granted"))
    recordStage("background");
  // Count only observed transitions, not every access message or a
  // change of reason while a link hold is already in effect. Keep input
  // origins, coordinates and key data off the wire and out of diagnostics.
  if (!hiddenView && (rights & zeph::Input) && hostPaused) {
    if (manualPause && !wasManual) {
      ++manualControlHolds;
      emit videoChanged();
    } else if (!alreadyHeld && !manualPause && !linkPause) {
      ++localControlHolds;
      emit videoChanged();
    }
  }
  soundCenter.bind(peer.get(), rights, epoch, isFusion,
                   hiddenView || onSecureDesktop || j["manual"].toBool(), personal, j,
                   prefs.value("playOnConnect", true).toBool());
  soundCenter.catalog(sources, apps);
  multi = j["allScreens"].toBool();
  displayedScreen = j["display"].toString();
  const bool clearLayoutNote = (layoutChanging() || layoutPending()) && note == hdIssue();
  movedDisplay = j["layoutDisplay"].toString();
  const auto phase = j["layoutState"].toString();
  layoutState = (rights & zeph::Layout) &&
                        (phase == "pending" || phase == "restoring" || phase == "preparing")
                    ? phase : QString();
  layoutLeft = qBound(0, j["layoutRemaining"].toInt(), 256);
  layoutMs = qBound(0, j["layoutMs"].toInt(), 600000);
  if (clearLayoutNote)
    note = layoutChanging() || layoutPending() ? hdIssue() : QString();
  displayMatched = j["layoutMatched"].toBool();
  privateOverlay = j["panelExcluded"].toBool();
  localRestore = j["localRestore"].toBool();
  applyScreenState(j);
  if (localRestore)
    stopLayout = true;
  if (isFusion && requestedView == "hd" && j["type"] == "access" &&
      (localRestore || !(rights & zeph::Layout)) && hdFallback.isEmpty())
    reportHdFallback(localRestore ? "local" : "grant");
  // Access may return via a fresh surface list, without a visible pause.
  // A missing hint (including an older peer) cannot clear a pending click.
  if (j["selectionRequired"].toBool() && !hiddenView &&
      (rights & zeph::Input) && !suspended && !needsTarget() &&
      !reselectAfterDesktop) {
    reselectAfterLocal = true;
    note = "已交还操作，请重新点击目标";
  }
  if (hostPaused || priorVersion != inputVersion || j["selectionRequired"].toBool() ||
      !focusProtocol || hiddenView || !(rights & zeph::Input))
    resume = {};
  if (wasLink && focusProtocol && !hostPaused && !viewerHold && priorVersion != inputVersion &&
      !watchOnly && !agentLink && !reselectAfterDesktop && !reselectAfterLocal &&
      !j["selectionRequired"].toBool() && j.contains("resumeSource")) {
    const int id = j["resumeSource"].toInt();
    const auto row = sources.value(id);
    const auto track = j["resumeTrack"].toInteger();
    const auto geometry = j["resumeGeometry"].toInteger();
    auto it = agents.find(row["app"].toString());
    if (id > 0 && track > 0 && geometry > 0 && it != agents.end() &&
        row["track"].toInteger() == track && row["geometry"].toInteger() == geometry &&
        row["epoch"].toInteger() == qint64(epoch) && visibleSource(row) &&
        !row["restricted"].toBool() && (rights & zeph::Input)) {
      auto &a = *it->second;
      // Agent queues are keyed by source id, while the decoder inbox is
      // keyed by track. Neither may acknowledge pixels from before the gap.
      a.frames.remove(id);
      if (peer)
        peer->discardFrame(track);
      resume = {id, track, geometry, a.frameSerial, inputVersion, false,
                QDeadlineTimer(3000)};
    }
  }
  applyInputBoundary(wasSuspended, priorVersion);
}
void Viewer::resumeDisplayed(qint64 track, quint32 serial) {
  if (!resume.id || track != resume.track || serial == resume.serial)
    return;
  resume.displayed = true;
  finishResume();
}
void Viewer::finishResume() {
  if (suspended || !resume.displayed)
    return;
  auto candidate = std::exchange(resume, {});
  const auto row = sources.value(candidate.id);
  if (candidate.deadline.hasExpired() || !reselectAfterLink ||
      reselectAfterDesktop || reselectAfterLocal ||
      candidate.version != inputVersion || row["track"].toInteger() != candidate.track ||
      row["geometry"].toInteger() != candidate.geometry ||
      row["epoch"].toInteger() != qint64(epoch) || !canControlSource(row)) {
    for (auto &[_, a] : agents)
      configure(*a);
    emit changed();
    return;
  }
  // A displayed frame from the matching track and a new host lease are
  // both necessary. Neither event alone can resume input.
  reselectAfterLink = false;
  note = isFusion ? "融合视图" : "传统桌面";
  for (auto &[_, a] : agents)
    configure(*a);
  emit changed();
}
void Viewer::checkPulse(uint64_t now, uint64_t token, uint64_t confirmed,
                        unsigned timeoutMs, int transportDown,
                        uint64_t sendGap, uint64_t arrivalMs, const QJsonObject &probe) {
  const bool waiting = viewerPulse.waiting();
  const auto gap = viewerPulse.stats().maxGapMs;
  if (transportDown >= 0)
    viewerPulse.transport(transportDown != 0, now);
  else if (token)
    viewerPulse.observe(now, token, confirmed, timeoutMs, sendGap, arrivalMs);
  else
    viewerPulse.poll(now);
  if (viewerPulse.stats().maxGapMs > gap) {
    // Break the receive-to-handle delay at the start of this poll. A
    // late callback differs from an expensive batch already being handled.
    probeWaitMs = arrivalMs && arrivalMs <= pollStartedMs && pollStartedMs <= now
                      ? pollStartedMs - arrivalMs : 0;
    probeAtMs = connectionClock.isValid() ? connectionClock.elapsed() : -1;
    const auto span = viewerPulse.stats().arrivalGapMs;
    probeReception = peer && span >= 1000 && arrivalMs >= span
                         ? peer->receptionDuring(arrivalMs - span, arrivalMs)
                         : std::nullopt;
    // Correlate only adjacent probes. A newer gap without a matching
    // measurement must never inherit an earlier attribution.
    probeHostMs = 0;
    probeHostStep.clear();
    const auto ms = probe["busyMs"].toInt();
    const auto step = probe["busyStep"].toString();
    const auto gapMs = viewerPulse.stats().sendGapMs;
    if (gapMs && ms >= 50 && uint64_t(ms) <= gapMs + 32 && !step.isEmpty() && step.size() <= 20) {
      probeHostMs = ms;
      probeHostStep = step;
    }
  }
  if (waiting == viewerPulse.waiting())
    return;
  if (auto *b = recentSample()) {
    if (viewerPulse.waiting())
      ++b->linkHolds;
    else
      ++b->linkReturns;
  }
  // No new media report may arrive during a control outage. Keep the chart
  // history but don't present previous samples as current measurements.
  if (viewerPulse.waiting()) {
    previousStats.clear();
    lastControlMs = -1;
    controlAge.invalidate();
    controlProbe = 0;
    controlTime.invalidate();
    if (!videoView.isEmpty()) {
      videoView["controlMs"] = -1;
      videoView["peakShownRate"] = -1;
      videoView.remove("stillVisible");
    }
  }
  const bool wasSuspended = suspended;
  suspended = viewerHold || hostPaused || viewerPulse.waiting();
  if (suspended && pending.writing)
    cancelAutomation("interrupted");
  applyInputBoundary(wasSuspended, inputVersion);
  qInfo() << "viewer input waiting for link" << viewerPulse.waiting();
  emit videoChanged();
  emit changed();
}
void Viewer::holdInput(bool enabled) {
  if (viewerHold == enabled || !canHoldInput())
    return;
  const bool wasSuspended = suspended;
  viewerHold = enabled;
  if (viewerHold)
    resume = {};
  // The local switch owns only the Mac input hold. Dropping it never
  // clears a Windows pause, local activity, or a transport interruption.
  suspended = viewerHold || hostPaused || viewerPulse.waiting();
  if (suspended && pending.writing)
    cancelAutomation("interrupted");
  applyInputBoundary(wasSuspended, inputVersion);
  emit changed();
}
void Viewer::applyInputBoundary(bool wasSuspended, uint32_t priorVersion) {
  if (suspended || hiddenView || !(rights & zeph::Input) || inputVersion != priorVersion)
    typingFocus = {};
  if (suspended || hiddenView || isFusion || !(rights & zeph::Input) ||
      inputVersion != priorVersion)
    desktopRefusal.clear();
  // Keep the fallback click across both halves of an interruption until
  // Windows verifies continuity and the corresponding layer has new pixels.
  // The host keeps its selection guard through temporary permission and
  // view changes. Hiding the surface cannot count as a new selection.
  if (hiddenView || !(rights & zeph::Input)) {
    reselectAfterLocal = reselectAfterLink = false;
  } else if (linkPause || viewerPulse.waiting() || reselectAfterDesktop) {
    // A manual pause masks the link warning in the UI, but a transport
    // interruption during that pause still invalidates the prior focus.
    reselectAfterLink = true;
    reselectAfterLocal = false;
  } else if (wasSuspended && !suspended && !reselectAfterLink) {
    // A local or manual pause releases the Windows input target as well.
    // Do not let an AppKit focus notification select a window on return.
    reselectAfterLocal = true;
  }
  // A local heartbeat timeout may never change the host input version.
  // Stamp both sides of that pause, including a partial IPC record that
  // will only be decoded once control has returned.
  if (priorVersion != inputVersion) {
    // The host has already released the previous generation.
    releaseOnPause.clear();
  } else if (suspended && !wasSuspended) {
    // A viewer-only stall may not change the host generation. Send releases
    // now, on the ordered channel ahead of any possible future activation.
    // The surface's pipe may still contain its old blur *after* we recover.
    auto targets = std::exchange(releaseOnPause, {});
    if (viewerPulse.waiting() && focusProtocol && !hostPaused &&
        send({{"action", "linkHold"}}))
      targets.clear();
    for (auto id : targets) {
      const auto row = sources.value(id);
      if (!row.isEmpty())
        send({{"action", "blur"}, {"id", id}, {"track", row["track"]},
              {"geometry", row["geometry"]}});
    }
  }
  if (suspended != wasSuspended)
    ++viewerGeneration;
  if (wasSuspended && !suspended)
    layoutDue = QDeadlineTimer(900);
  scheduling = true;
  if (suspended || wasSuspended || priorVersion != inputVersion) {
    dataControls.cancelCopy();
    documentCenter.cancelPaste();
    for (auto &[_, a] : agents)
      a->resizes.clear();
    if (pointerTarget)
      localAction("clearPointer", std::exchange(pointerTarget, 0));
    ignoreInputThrough = sequence;
    finishLaunch();
    activationOp = 0;
    pendingActivation = {};
  }
  if (hiddenView || !(rights & zeph::Input)) {
    if (note == "已交还操作，请重新点击目标")
      note = isFusion ? "融合视图" : "传统桌面";
  } else if (wasSuspended && !suspended)
    note = "已交还操作，请重新点击目标";
  finishResume();
  for (auto &[_, a] : agents)
    configure(*a);
}
void Viewer::finishLaunch(bool missingWindow) {
  const bool wasOpening = std::exchange(launchOp, 0) != 0;
  launching.clear();
  existingAtLaunch.clear();
  if (wasOpening || missingWindow)
    emit launchActivity(false, missingWindow);
}
bool Viewer::closeEntry(QVariantMap entry) {
  // A menu can outlive its window, a reconnect or a change of control.
  const int id = entry.value("id").toInt();
  const auto row = sources.value(id);
  const auto name = row["app"].toString();
  if (!connected() || !isFusion || onSecureDesktop || agentLink || id <= 0 ||
      !canControlSource(row) || name.isEmpty() || name == chooserAgent ||
      name != entry.value("app").toString() ||
      entry.value("session").toString() != QString::number(epoch) ||
      entry.value("uid").toString() != name + "/" + QString::number(id) +
          "/" + QString::number(row["track"].toInteger()))
    return false;
  documentCenter.cancelPaste();
  return send({{"action", "close"}, {"id", id}, {"track", row["track"]},
               {"geometry", row["geometry"]}}) != 0;
}
QString Viewer::adminSessionFor(const QString &app) const {
  const auto meta = apps.constFind(app);
  if (meta == apps.cend() || !meta.value()["launchable"].toBool() ||
      !meta.value()["adminLaunch"].toBool() || !personalControl() ||
      !isFusion || isPreview || hiddenView || desktopPause || onSecureDesktop ||
      oneTimePair || !zeph::granted(rights, zeph::Fusion | zeph::Launch | zeph::Input))
    return {};
  return QString::number(epoch);
}
bool Viewer::runAsAdministrator(QVariantMap entry) {
  const auto app = entry.value("app").toString();
  const int id = entry.value("id").toInt();
  const auto source = sources.value(id);
  const auto session = adminSessionFor(app);
  if (suspended || app.isEmpty() || session.isEmpty() ||
      entry.value("adminSession").toString() != session ||
      (id && (source["app"] != app || source["restricted"].toBool() ||
              source["owner"].toInt())) ||
      entry.value("uid").toString() != app + "/" + QString::number(id) +
          "/" + QString::number(source["track"].toInteger())) {
    emit adminNotice("unavailable");
    return false;
  }
  if (adminOp) {
    emit adminNotice("busy");
    return false;
  }
  // Explicit, one-shot action. Never reuse an existing ordinary window,
  // persist this in a workspace, or turn a reconnect into a new UAC prompt.
  cancelWorkspace();
  cancelLibraryLaunch();
  finishLaunch();
  adminOp = send({{"action", "launchAdmin"}, {"app", app}});
  if (!adminOp) {
    emit adminNotice("failed");
    return false;
  }
  parked.remove(app);
  if (!solo.isEmpty() && solo != app)
    focusApp({});
  QTimer::singleShot(120000, this, [this, ticket = adminOp] {
    if (ticket == adminOp) {
      adminOp = 0;
      emit adminNotice("timeout");
    }
  });
  return true;
}
void Viewer::selectEntry(QVariantMap entry) {
  if (!work.selecting) cancelWorkspace();
  cancelLibraryLaunch();
  int id = entry.value("id").toInt();
  QString app = entry.value("app").toString();
  if (!isFusion || !(rights & zeph::Fusion) || suspended ||
      !apps.contains(app) || app.isEmpty() || hiddenView)
    return;
  if (id && sources.value(id)["app"].toString() != app)
    return;
  const auto uid = entry.value("uid").toString();
  if (!uid.isEmpty() &&
      uid != app + "/" + QString::number(id) + "/" +
                 QString::number(sources.value(id)["track"].toInteger()))
    return;
  if (!id &&
      (!apps.value(app)["launchable"].toBool() || !(rights & zeph::Launch)))
    return;
  if (!id && !work.selecting) id = appOpenTarget(app, 0);
  // The host waits for a new top-level window and rejects duplicate
  // launches while it is starting. Preserve the first request's receipt.
  if (!id && launchOp && launching == app)
    return;
  remember(app);
  parked.remove(app);
  finishLaunch();
  typingFocus.firstWindow = 0;
  if (!id) {
    pendingActivation = {};
    activationOp = 0;
    for (auto it = sources.cbegin(); it != sources.cend(); ++it)
      existingAtLaunch.insert(it.key());
    launching = app;
    launchOp = send({{"action", "launch"}, {"app", app}});
    if (!launchOp)
      return finishLaunch(true);
    if (isFusion && !milestones.contains("pictureSource") && !milestones.contains("display"))
      recordStage("appRequested");
    // Don't flash a progress hint for fast apps. The host searches for up
    // to 12 s. Stop waiting locally if the result is lost, without retrying.
    const auto operation = launchOp;
    QTimer::singleShot(450, this, [this, operation] {
      if (launchOp == operation)
        emit launchActivity(true, false);
    });
    QTimer::singleShot(15000, this, [this, operation] {
      if (launchOp == operation)
        finishLaunch(true);
    });
    return;
  }
  auto row = sources.value(id);
  if (!isFusion || app.isEmpty() || row["app"].toString() != app ||
      !row["track"].toInteger())
    return;
  const bool absent = !agents.contains(app);
  if (auto *agent = ensureAgent(app)) {
    if (absent)
      for (const auto &item : std::as_const(sources))
        if (item["app"].toString() == app) {
          updateInterest(item, 2);
          write(*agent, wire(item));
        }
    // AppKit alone owns the key-window hint. A request to activate may
    // fail or leave the whole application in the background.
    if (interest.value(row["track"].toInteger(), 2) == 0) {
      localAction("reveal", id);
      updateInterest(row, 2);
    }
    pendingActivation = row;
    activationOp = 0;
    requestActivation();
  }
}
// Titles, audio indicators and catalog revisions can change while a new
// frame is on the way. Match the window and its input boundary instead.
static bool matchesSelection(const QJsonObject &request,
                             const QJsonObject &row) {
  return request["id"].toInt() > 0 && request["id"] == row["id"] &&
         request["epoch"] == row["epoch"] && request["app"] == row["app"] &&
         request["track"] == row["track"] &&
         request["geometry"] == row["geometry"] &&
         request["owner"] == row["owner"] &&
         request["restricted"].toBool() == row["restricted"].toBool();
}
void Viewer::retryWake(const QJsonObject &row, qint64 generation) {
  const auto track = row["track"].toInteger();
  const auto current = sources.value(row["id"].toInt());
  const auto level = interest.value(track);
  if (!level || !retiredForWake.contains(track) || !peer || !supportsMedia ||
      generation != viewerGeneration || hiddenView || desktopPause || secureDesktop() ||
      !matchesSelection(row, current) || row["epoch"].toInteger() != qint64(epoch) ||
      current["restricted"].toBool() || current["secureDialog"].toBool() ||
      parked.contains(current["app"].toString()))
    return;
  sendInterest(current, 0);
  sendInterest(current, level);
}
void Viewer::requestActivation() {
  if (pendingActivation.isEmpty() || activationOp)
    return;
  const auto &row = pendingActivation;
  const auto current = sources.value(row["id"].toInt());
  if (suspended || viewerPulse.overdue(inputClock()) ||
      (typingFocus.firstWindow == row["id"].toInt() && typingFocus.until.hasExpired()) ||
      !(rights & zeph::Fusion) || hiddenView || !isFusion ||
      parked.contains(row["app"].toString()) ||
      !matchesSelection(row, current) ||
      current["epoch"].toInteger() != qint64(epoch)) {
    pendingActivation = {};
    return;
  }
  auto it = agents.find(row["app"].toString());
  if (!visibleSource(current, true) || it == agents.end() ||
      it->second->process.state() != QProcess::Running ||
      !it->second->displayed.contains(row["track"].toInteger()))
    return;
  // View-only is still a local window. Present that exact surface without
  // trying to change Windows focus, or synthesizing a remote receipt.
  if (!(rights & zeph::Input) || current["restricted"].toBool()) {
    pendingActivation = {};
    presentSelection(*it->second, current["id"].toInt(), --localActivationOp);
    return;
  }
  activationOp = send({{"action", "activate"},
                       {"id", row["id"]},
                       {"geometry", row["geometry"]},
                       {"track", row["track"]}});
  if (!activationOp)
    pendingActivation = {};
}
static const auto activationDenied =
    QStringLiteral("Windows 未将所选窗口切到前台");
void Viewer::confirmActivation(const QJsonObject &ack) {
  if (!activationOp || ack["op"].toInteger() != qint64(activationOp))
    return;
  const auto request = pendingActivation;
  pendingActivation = {};
  activationOp = 0;
  const auto id = request["id"];
  const auto row = sources.value(id.toInt());
  const auto actual = sources.value(ack["target"].toInt());
  const auto app = request["app"].toString();
  auto it = agents.find(app);
  // Refusals have no target metadata. Attribute them only to a live
  // selection. Success additionally requires the exact returned surface.
  const bool current = ack["id"] == id && !suspended &&
                       !viewerPulse.overdue(inputClock()) && (rights & zeph::Input) &&
                       !row["restricted"].toBool() && visibleSource(row, true) &&
                       row["epoch"].toInteger() == qint64(epoch) &&
                       matchesSelection(request, row) && it != agents.end() &&
                       it->second->process.state() == QProcess::Running;
  if (!current || !ack["ok"].toBool() || actual.isEmpty() ||
      actual["restricted"].toBool() || !visibleSource(actual, true) ||
      actual["epoch"] != row["epoch"] || actual["app"] != request["app"] ||
      (actual["id"] != id && actual["owner"] != id) ||
      actual["track"] != ack["targetTrack"] ||
      actual["geometry"] != ack["targetGeometry"]) {
    const bool denied = current && ack["ok"].isBool() && !ack["ok"].toBool() &&
                        ack["reason"] == "foreground";
    if (denied) {
      if (auto *b = recentSample())
        ++b->foregroundDenied;
    }
    note = denied ? activationDenied : QStringLiteral("窗口激活未确认，请重新选择");
    return;
  }
  if (auto *b = recentSample())
    ++b->activateConfirmed;
  presentSelection(*it->second, actual["id"].toInt(), ack["op"].toInteger());
}
void Viewer::presentSelection(Agent &agent, int id, qint64 op) {
  const auto pid = int(agent.process.processId());
#ifdef ZP_FIXTURE_BINARY
  const bool yielded = yieldProbe ? yieldProbe(pid) : yieldToAgent(pid);
#else
  const bool yielded = yieldToAgent(pid);
#endif
  qInfo() << "activation-yield" << op << yielded;
  write(agent, wire({{"type", "activate"}, {"id", id}, {"op", op}}));
  note = "融合视图";
  if (prefs.value("singleApp").toBool())
    focusApp(agent.app);
}
bool Viewer::filtered(const QString &app) const {
  if (solo.isEmpty() || app.isEmpty() || solo == app || app == chooserAgent)
    return false;
  for (const auto &row : sources)
    if (row["app"].toString() == app && row["owner"].toInt())
      return false;
  return true;
}
void Viewer::focusApp(const QString &app) {
  const auto previous = solo;
  solo = app;
  QSet<QString> hide;
  for (const auto &[name, _] : agents)
    if (filtered(name))
      hide.insert(name);
  for (const auto &name : hide) {
    for (auto &row : std::as_const(sources))
      if (row["app"].toString() == name)
        updateInterest(row, 0);
    stopAgent(name);
  }
  if (isFusion && !hiddenView) {
    QSet<QString> waking;
    for (const auto &row : std::as_const(sources)) {
      auto name = row["app"].toString();
      if (!name.isEmpty() && !parked.contains(name) && !filtered(name) &&
          (!agents.contains(name) || waking.contains(name))) {
        if (auto *a = ensureAgent(name)) {
          updateInterest(row, 2);
          presentSource(*a, row);
          waking.insert(name);
        }
      }
    }
  }
  if (previous != solo)
    for (auto &[name, agent] : agents)
      if (!name.isEmpty() && (name == previous || name == solo))
        configure(*agent);
  catalogDirty = true;
}
QVariantList Viewer::screens() const {
  QVariantList list;
  for (const auto &d : displays)
    list << d;
  return list;
}
void Viewer::write(Agent &a, QByteArray data) {
  // Startup replays current state, not commands queued for windows or
  // focus generations that may already have disappeared.
  if (a.starting || a.process.state() != QProcess::Running)
    return;
  quint32 n = qToBigEndian(quint32(data.size()));
  a.process.write(reinterpret_cast<const char *>(&n), 4);
  a.process.write(data);
}
void Viewer::presentSource(Agent &a, const QJsonObject &row) {
  if (a.starting || a.process.state() != QProcess::Running)
    return;
  write(a, wire(sourceForAgent(row)));
}
void Viewer::sendIcon(Agent &a) {
  const auto icon = nativeIcon(a.app);
  if (!icon.isEmpty() && a.process.state() == QProcess::Running)
    write(a, wire({{"type", "identity"}, {"icon", icon}}));
}
Viewer::Agent *Viewer::ensureAgent(const QString &key) {
  auto it = agents.find(key);
  if (it != agents.end()) {
    if (it->second->starting || it->second->process.state() != QProcess::NotRunning)
      return it->second.get();
    stopAgent(key);
  }
  QString digest = QCryptographicHash::hash((device + QChar(0) + key).toUtf8(),
                                            QCryptographicHash::Sha256)
                       .toHex()
                       .left(32);
  QString title = key.isEmpty() ? QStringLiteral("Windows 桌面")
                                : apps.value(key)["title"].toString();
  if (key == chooserAgent)
    title = QStringLiteral("Windows 选择器");
  else if (title.isEmpty())
    title = QStringLiteral("Windows 应用");
  // Local development packages can carry pre-signed window helpers. Their
  // names are scoped to the existing device + app identity, never to a
  // path or window caption supplied by the peer. Other apps are unchanged.
  const auto contentsDir = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/..");
  // A missing enrolled helper must never silently switch back to an ad-hoc
  // identity. Distribution builds have no local enrollment manifest.
  static const auto enrolled = [&contentsDir] {
    QFile file(contentsDir + "/Resources/WindowHelpers.json");
    if (!file.open(QIODevice::ReadOnly))
      return QJsonArray{};
    return QJsonDocument::fromJson(file.readAll()).array();
  }();
  const bool packaged = enrolled.contains(digest);
  const auto root = packaged ? contentsDir + "/Helpers/Zephpane-" + digest + ".app"
                             : bundles.filePath(digest + ".app");
  const auto binary = root + "/Contents/MacOS/ZephpaneAgent";
  if (packaged && (!QFileInfo(binary).isFile() || !QFileInfo(binary).isExecutable() ||
                   QFileInfo(binary).canonicalFilePath() != binary)) {
    note = "内置窗口代理损坏，请重新安装 Zephpane";
    emit changed();
    return nullptr;
  }
  if (!packaged && !bundles.isValid()) {
    note = "临时代理目录不可用";
    emit changed();
    return nullptr;
  }
  auto agent = std::make_unique<Agent>();
  agent->app = key;
  agent->starting = true;
  Agent *a = agent.get();
  QString unsaved;
  if (!packaged && !QFileInfo::exists(binary)) {
    a->staging = std::make_unique<QTemporaryDir>(bundles.filePath("prepare-XXXXXX"));
    if (!a->staging->isValid()) {
      note = "无法创建本地窗口代理目录";
      emit changed();
      return nullptr;
    }
    unsaved = a->staging->filePath(digest + ".app");
    const auto contents = unsaved + "/Contents";
    auto executable = QCoreApplication::applicationDirPath() + "/ZephpaneAgent";
#ifdef ZP_FIXTURE_BINARY
    if (qEnvironmentVariable("ZP_AX_TEST") == "1")
      executable = QString::fromUtf8(ZP_FIXTURE_BINARY);
#endif
    if (!QDir().mkpath(contents + "/MacOS") ||
        !QFile::copy(executable, contents + "/MacOS/ZephpaneAgent")) {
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
    field("CFBundleInfoDictionaryVersion", "6.0");
    field("CFBundleDevelopmentRegion", "en");
    field("CFBundleIdentifier", "org.zephpane.agent." + digest);
    field("CFBundleExecutable", "ZephpaneAgent");
    if (!deviceName().isEmpty())
      title += QStringLiteral(" · ") + deviceName();
    // Match the on-disk bundle stem in Info.plist and supply InfoPlist.strings
    // so macOS Dock and LaunchServices display "<App> · <Device>" instead of the hash.
    field("CFBundleName", digest);
    field("CFBundleDisplayName", digest);
    field("CFBundlePackageType", "APPL");
    field("CFBundleVersion", "1");
    field("NSPrincipalClass", "NSApplication");
    xml.writeTextElement("key", "LSHasLocalizedDisplayName");
    xml.writeEmptyElement("true");
    if (key == chooserAgent || key == QStringLiteral("zephpane.uac")) {
      xml.writeTextElement("key", "LSUIElement");
      xml.writeEmptyElement("true");
    }
    xml.writeEndElement();
    xml.writeEndElement();
    xml.writeEndDocument();
    plist.close();
    if (xml.hasError() || plist.error() != QFile::NoError)
      return nullptr;
    QByteArray localizedStrings;
    {
      QXmlStreamWriter loc(&localizedStrings);
      loc.writeStartDocument();
      loc.writeStartElement("plist");
      loc.writeAttribute("version", "1.0");
      loc.writeStartElement("dict");
      loc.writeTextElement("key", "CFBundleName");
      loc.writeTextElement("string", title);
      loc.writeTextElement("key", "CFBundleDisplayName");
      loc.writeTextElement("string", title);
      loc.writeEndElement();
      loc.writeEndElement();
      loc.writeEndDocument();
      if (loc.hasError())
        return nullptr;
    }
    for (const auto *lang : {"Base.lproj", "en.lproj", "zh-Hans.lproj", "zh-Hant.lproj"}) {
      const auto dir = contents + "/Resources/" + QString::fromLatin1(lang);
      if (!QDir().mkpath(dir))
        return nullptr;
      QFile strings(dir + "/InfoPlist.strings");
      if (!strings.open(QIODevice::WriteOnly) ||
          strings.write(localizedStrings) != localizedStrings.size())
        return nullptr;
    }
  }
  auto &process = a->process;
  auto failed = [this, a](const QString &reason) {
    if (!std::exchange(a->starting, false))
      return;
    a->shared.closeDescriptor();
    a->frames.clear();
    if (pendingActivation.value("app").toString() == a->app) {
      pendingActivation = {};
      activationOp = 0;
    }
    note = reason;
    emit changed();
  };
  connect(&process, &QProcess::started, this, [this, a] {
    if (!std::exchange(a->starting, false)) {
      a->process.kill();
      return;
    }
    a->shared.closeDescriptor();
    configure(*a);
    sendIcon(*a);
    for (const auto &row : std::as_const(sources))
      if (row["app"].toString() == a->app)
        presentSource(*a, row);
    pump(*a);
  });
  connect(&process, &QProcess::errorOccurred, this, [failed, a](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart)
      failed(a->process.errorString());
  });
  process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
  connect(&process, &QProcess::readyReadStandardOutput, this,
          [this, a] { readAgent(*a); });
  connect(&process, &QProcess::finished, this, [this, key] {
    if (pendingActivation.value("app").toString() == key) {
      pendingActivation = {};
      activationOp = 0;
    }
    for (const auto &row : std::as_const(sources))
      if (row["app"].toString() == key)
        send({{"action", "blur"},
              {"id", row["id"]},
              {"track", row["track"]},
              {"geometry", row["geometry"]}});
    note = "本地窗口代理已退出，可从列表重新打开";
    emit changed();
  });
  QStringList arguments;
  if (a->shared.create()) {
    const int fd = a->shared.fd();
    arguments << "--frame-fd" << QString::number(fd);
    process.setChildProcessModifier([fd, &process] {
      if (fcntl(fd, F_SETFD, 0) < 0)
        process.failChildProcessModifier("frame memory", errno);
    });
  }
  agents.emplace(key, std::move(agent));
  QTimer::singleShot(6000, &process, [a, failed] {
    if (!a->starting)
      return;
    if (a->signer.state() != QProcess::NotRunning)
      a->signer.kill();
    if (a->process.state() != QProcess::NotRunning)
      a->process.kill();
    failed("窗口代理启动超时");
  });
  if (unsaved.isEmpty()) {
    process.start(binary, arguments);
  } else {
    // A canceled or failed signing job never leaves an executable in
    // the cache. The final directory and staging area share a volume.
    connect(&a->signer, &QProcess::errorOccurred, this, [failed](QProcess::ProcessError error) {
      if (error == QProcess::FailedToStart)
        failed("代理签名工具不可用");
    });
    connect(&a->signer, &QProcess::finished, this,
            [a, unsaved, root, binary, arguments, failed](int code, QProcess::ExitStatus status) {
      if (!a->starting)
        return;
      if (status != QProcess::NormalExit || code || !QDir().rename(unsaved, root)) {
        failed("代理签名失败");
        return;
      }
      a->staging.reset();
      a->process.start(binary, arguments);
    });
    a->signer.start("/usr/bin/codesign", {"--force", "--sign", "-", unsaved});
  }
  return a;
}
void Viewer::source(const QJsonObject &incoming) {
  const int id = incoming["id"].toInt();
  const bool secureDialog = incoming["secureDialog"].toBool() && isFusion;
  if (!id || (!secureDialog && incoming["epoch"].toInteger() != qint64(epoch)))
    return;
  const auto prior = sources.value(id);
  // Only mutate the explicit fields. Non-const subscripts insert JSON null
  // for omitted flags such as "restricted", which becomes NSNull in AppKit.
  QJsonObject normalized = incoming;
  if (secureDialog && !incoming.contains("epoch"))
    normalized["epoch"] = qint64(epoch);
  const bool chooser = incoming["systemDialog"].toBool() &&
                       !incoming["app"].toString().isEmpty() && isFusion;
  normalized["systemDialog"] = chooser;
  normalized["dialogForeground"] = chooser && incoming["dialogForeground"].toBool();
  normalized.remove("dialogCaptionPixels");
  if (chooser && !secureDialog && incoming["dialogCaptionPixels"].toInt() > 0)
    normalized["dialogCaptionPixels"] = incoming["dialogCaptionPixels"].toInt();
  if (chooser) {
    normalized["app"] = chooserAgent;
    normalized["movable"] = false;
    normalized["inspectable"] = false;
    parked.remove(chooserAgent);
  }
  if (secureDialog) {
    normalized["movable"] = false;
    normalized["inspectable"] = false;
    parked.remove(normalized["app"].toString());
  }
  const auto &j = std::as_const(normalized);
  const bool accessChanged =
      prior["restricted"].toBool() != j["restricted"].toBool();
  if (pointerTarget == id &&
      (prior["geometry"] != j["geometry"] || prior["track"] != j["track"] ||
       prior["app"] != j["app"] || accessChanged))
    localAction("clearPointer", std::exchange(pointerTarget, 0));
  if (pendingActivation.value("id") == j["id"] &&
      (accessChanged || prior["owner"] != j["owner"] ||
       prior["app"] != j["app"])) {
    activationOp = 0;
    pendingActivation = {};
  }
  // A minimized view can wake on a new track. A newly launched window can
  // also resize before its first frame. Neither case may replay a sent op.
  const bool waiting = !activationOp && matchesSelection(pendingActivation, prior) &&
                       prior["epoch"] == j["epoch"];
  const bool waking = waiting &&
      prior["geometry"] == j["geometry"] &&
      j["track"].toInteger() > prior["track"].toInteger() &&
      retiredForWake.contains(prior["track"].toInteger());
  const bool starting = waiting && typingFocus.firstWindow == id &&
      typingFocus.needed(j["app"].toString()) && !needsTarget() && !reselectAfterDesktop &&
      !j["owner"].toInt() && !j["menu"].toBool() && !chooser && !secureDialog &&
      !j["restricted"].toBool() && !j["passivePopup"].toBool() && !j["blankPopup"].toBool() &&
      j["geometry"].toInteger() >= prior["geometry"].toInteger() &&
      j["track"].toInteger() >= prior["track"].toInteger() && visibleSource(j, true);
  if (prior["track"] != j["track"])
    retireVideo(prior["track"].toInteger());
  if (prior["title"] != j["title"])
    windowKeywords[id] = searchWords(j["title"].toString());
  sources[id] = j;
  if (!prior.isEmpty() && (prior["app"] != j["app"] || !j["inspectable"].toBool() ||
                           j["restricted"].toBool()) && broker.retireWindow(id))
    emit agentScopeExpired("window");
  if (j["migrated"].toBool() || (!plannedDisplay.isEmpty() && j["display"] == plannedDisplay))
    hdMoveResult(id, true);
  catalogDirty = true;
  if (hiddenView)
    return;
  const auto app = j["app"].toString();
  if (!secureDialog && filtered(app) && pendingActivation.value("app") != app) {
    updateInterest(j, 0);
    return;
  }
  if (!solo.isEmpty() && app != chooserAgent && j["owner"].toInt() && !agents.contains(app)) {
    focusApp(solo);
    if (agents.contains(app))
      return;
  }
  if (parked.contains(j["app"].toString())) {
    if (!j["owner"].toInt()) {
      updateInterest(j, 0);
      return;
    }
    note = "收起的应用需要处理弹窗，请唤回该应用";
    return;
  }
  // A position-only change keeps the track but invalidates a visibility
  // command in flight. If the host missed the hide, it would never replace
  // a track that this viewer has already retired. Replay the subscription
  // on the new geometry only. No focus, keyboard or mouse events follow.
  const auto track = j["track"].toInteger();
  if (supportsMedia && track > 0 && retiredForWake.contains(track) &&
      prior["track"] == j["track"] && prior["app"] == j["app"] &&
      prior["epoch"] == j["epoch"] && !accessChanged &&
      j["geometry"].toInteger() > prior["geometry"].toInteger()) {
    sendInterest(j, 0);
    const auto wanted = interest.value(track);
    if (wanted > 0)
      sendInterest(j, wanted);
  }
  if (track > 0 && !milestones.contains("display"))
    recordStage("pictureSource");
  auto a = ensureAgent(j["app"].toString());
  if (!a)
    return;
  if (accessChanged)
    a->resizes.remove(id);
  const auto version = [](const QJsonObject &r) -> zeph::SurfaceVersion {
    return {r["id"].toInteger(),    r["epoch"].toInteger(),
            r["track"].toInteger(), r["geometry"].toInteger(),
            r["width"].toInteger(), r["height"].toInteger(),
            r["dpi"].toInteger()};
  };
  const bool moved = !app.isEmpty() && prior["app"] == j["app"] &&
                     prior["display"] == j["display"] &&
                     prior["owner"] == j["owner"] &&
                     zeph::surfaceChange(version(prior), version(j)) ==
                         zeph::FrameChange::Reposition;
  if (prior["track"] != j["track"] || prior["geometry"] != j["geometry"]) {
    if (!moved) {
      a->resizes.remove(id);
      a->displayed.remove(prior["track"].toInteger());
      a->decoded.remove(prior["track"].toInteger());
      a->frames.remove(id);
    }
    if (pendingActivation.value("id") == j["id"]) {
      pendingActivation = (waking || starting) ? j : QJsonObject{};
      activationOp = 0;
    }
  }
  presentSource(*a, j);
}
void Viewer::readAgent(Agent &a) {
  while (a.process.canReadLine()) {
    auto packet = QJsonDocument::fromJson(a.process.readLine()).object();
    // Private pipe metadata. Never rewrite the Windows input version or
    // add the viewer's local generation to the network protocol.
    const bool fresh =
        packet.take("viewerGeneration").toInteger(-1) == viewerGeneration;
    const auto resizeToken = packet.take("resizeToken").toInteger();
    const bool copyGesture = packet.take("copyGesture").toBool();
    const auto &j = packet;
#ifdef ZP_FIXTURE_BINARY
    if (j["type"] == "fixtureCheckReadback") {
      if (fresh)
        a.checkReadback = j;
      continue;
    }
#endif
    if (j["type"] == "accessibility") {
      if (fresh)
        readAX(a, j);
      continue;
    }
    if (j["type"] == "modalNotice") {
      note = "请先处理 Windows 应用的弹窗，再收起这个应用";
      emit changed();
      continue;
    }
    if (j["type"] == "finderMiss") {
      const auto row = sources.value(j["id"].toInt());
      if (fresh && row["app"] == a.app && row["track"] == j["track"] &&
          row["geometry"] == j["geometry"] && row["epoch"] == j["epoch"] &&
          row["finderDrag"].toBool() && canControlSource(row) &&
          j["inputVersion"].toInteger(-1) == inputVersion) {
        auto why = j["problem"].toString();
        dropCenter.receipt(row["id"].toInt(), true,
                           why == "scope" || why == "selection" || why == "preparing" || why == "unclearItem"
                               ? why : QStringLiteral("wait"));
      }
      continue;
    }
    if (j["type"] == "finderFile" || j["type"] == "finderDone") {
      dropCenter.exportRequest(a.app, j, fresh);
      continue;
    }
    if (j["type"] == "dropContent" || j["type"] == "dropFiles" || j["type"] == "dropPreview") {
      const auto row = sources.value(j["id"].toInt());
      if (!fresh || suspended || !visibleSource(row) ||
          row["app"].toString() != a.app || row["epoch"] != j["epoch"] ||
          row["geometry"] != j["geometry"] || row["track"] != j["track"] ||
          j["inputVersion"].toInteger(-1) != inputVersion) {
        if (j["type"] == "dropFiles" && row["app"].toString() == a.app &&
            row["epoch"] == j["epoch"] && visibleSource(row))
          dropCenter.receipt(row["id"].toInt(), false, "changed");
        continue;
      }
      if (j["type"] == "dropPreview") {
        documentCenter.previewDrop(row, j["location"].toObject(), j["serial"].toInteger());
        continue;
      }
      if (j["type"] == "dropContent") {
        dropCenter.fromSurface(j, a.app);
        continue;
      }
      const auto urls = j["urls"].toArray();
      if (!urls.isEmpty() && urls.size() <= 32) {
        QList<QUrl> list;
        for (auto url : urls)
          list << QUrl(url.toString(), QUrl::StrictMode);
        if (documentCenter.supportsDrop && personalControl() && isFusion &&
            !a.app.isEmpty()) {
          if (!canControlSource(row) || !documentCenter.dropOnWindow(list, row, j["location"].toObject())) {
            dropCenter.receipt(row["id"].toInt(), false, documentCenter.droppingFiles()
                ? "busy" : "source");
            emit documentCenter.directResult("dropRejected");
          }
        } else {
          documentCenter.inspect(list, a.app, {}, DocumentCenter::Delivery::Drop);
        }
      }
      continue;
    }
    if (j["type"] == "dialogMoved") {
      const auto source = sources.value(j["id"].toInt());
      if (fresh && isFusion && !secureDesktop() && a.app == chooserAgent &&
          source["systemDialog"].toBool() && source["app"] == a.app &&
          source["track"] == j["track"] && source["geometry"] == j["geometry"])
        ++localDialogMoves;
      continue;
    }
    if (j["type"] == "desktopFrames") {
      if (fresh && a.app.isEmpty()) desktopLayoutReceipt(j);
      continue;
    }
    if (j["type"] == "macWindowMoved") {
      const auto row = sources.value(j["id"].toInt());
      if (fresh && isFusion && row["epoch"] == j["epoch"] && row["app"] == a.app &&
          row["track"] == j["track"])
        emit macWindowMoved(j["ok"].toBool());
      continue;
    }
    if (j["type"] == "workspaceApplied") {
      if (fresh) workspaceReceipt(a.app, j);
      continue;
    }
    if (j["type"] == "workspacePlacement") {
      const int id = j["id"].toInt();
      const auto row = sources.value(id);
      if (fresh && canSaveWorkspace() && prefs.value("rememberMacFrames").toBool() &&
          FusionPlacement::eligible(row) && row["app"] == a.app && row["epoch"] == j["epoch"] &&
          row["geometry"] == j["geometry"] && row["track"] == j["track"] &&
          FusionPlacement::validFrame(j["macFrame"].toArray()))
        workspaceFrames[id] = j;
      continue;
    }
    if (j["type"] == "macPlacement") {
      if (fresh && personalControl() && isFusion && !desktopPause && !hiddenView)
        rememberMacFrame(sources.value(j["id"].toInt()), j, a.app);
      continue;
    }
    if (j["type"] == "retryVideo") {
      const auto row = sources.value(j["id"].toInt());
      const auto track = row["track"].toInteger();
      const auto level = interest.value(track, 2);
      if (fresh && peer && supportsMedia && !hiddenView && !desktopPause &&
          !secureDesktop() && !a.app.isEmpty() && row["app"].toString() == a.app &&
          track > 0 && level > 0 && !parked.contains(a.app) &&
          !row["restricted"].toBool() && !row["owner"].toInteger() &&
          !row["secureDialog"].toBool() && !row["systemDialog"].toBool() &&
          !row["menu"].toBool() && row["epoch"] == j["epoch"] &&
          row["geometry"] == j["geometry"] && row["track"] == j["track"] &&
          !a.displayed.contains(track)) {
        // A local button refreshes video only. Never forward this click as input.
        updateInterest(row, 0);
        updateInterest(row, level);
      }
      continue;
    }
    if (j["type"] == "visibility") {
      auto row = sources.value(j["id"].toInt());
      if (!row.isEmpty() && row["app"].toString() == a.app &&
          row["epoch"] == j["epoch"] && row["geometry"] == j["geometry"] &&
          row["track"] == j["track"])
        updateInterest(row, j["level"].toInt(2));
      continue;
    }
    if (j["type"] == "quitLocal") {
      for (auto &row : std::as_const(sources))
        if (row["app"].toString() == a.app)
          updateInterest(row, 0);
      if (!a.app.isEmpty()) {
        parked.insert(a.app);
        if (solo == a.app)
          focusApp({});
      }
      emit catalogChanged();
      continue;
    }
    if (j["type"] == "appMenu") {
      const auto id = j["id"].toInt();
      const auto row = sources.value(id);
      if (!fresh || !isFusion || onSecureDesktop || hiddenView || a.app.isEmpty() ||
          a.app == chooserAgent || !visibleSource(row) || row["app"] != a.app ||
          row["epoch"] != j["epoch"] || row["track"] != j["track"])
        continue;
      if (j["kind"] == "options") {
        auto uid = a.app + "/" + QString::number(id) + "/" + QString::number(row["track"].toInteger());
        emit showWorkspace(1);
        emit windowPreferencesRequested(uid);
      } else if (j["kind"] == "solo") {
        focusApp(solo == a.app ? QString{} : a.app);
      }
      continue;
    }
    if (j["type"] == "workspace") {
      const auto section = j["section"].toInt();
      if ((section >= 0 && section <= 4) || section == 7 || section == 10)
        emit showWorkspace(section);
      continue;
    }
    if (j["type"] == "audioControl") {
      if (fresh && a.app.isEmpty() && !onSecureDesktop && personalControl() &&
          j["epoch"].toInteger() == qint64(epoch) && j["enable"].isBool()) {
        if (j["control"] == "listen")
          soundCenter.setListening(j["enable"].toBool());
        else if (j["control"] == "mute")
          soundCenter.setWindowsMute(j["enable"].toBool());
      }
      continue;
    }
    if (j["type"] == "desktopDestination") {
      static const QSet<QString> pages{"keyboard", "display", "routes", "details", "sound",
                                       "queue", "clipboard", "panel", "filesOnly",
                                       "pauseInput", "resumeInput"};
      const auto target = j["target"].toString();
      if (fresh && a.app.isEmpty() && !hiddenView && !onSecureDesktop &&
          (!isFusion || isPreview) && j["epoch"].toInteger(-1) == qint64(epoch) &&
          pages.contains(target)) {
        if (target == "routes" && (localOutputs.isEmpty() || outputPath().isEmpty() ||
                                   displays.isEmpty() || !(rights & zeph::Desktop))) continue;
        if (target == "pauseInput" || target == "resumeInput") {
          holdInput(target == "pauseInput");
        } else if (target == "filesOnly") {
          if (hideForTransfers())
            emit desktopDestination("queue");
          else
            emit showWorkspace(4);
        } else {
          emit desktopDestination(target);
        }
      }
      continue;
    }
    if (j["type"] == "desktopStatus") {
      if (fresh && a.app.isEmpty() && !onSecureDesktop && j["enabled"].isBool() &&
          j["epoch"].toInteger(-1) == qint64(epoch) && (!isFusion || isPreview))
        setPreference("desktopStatus", j["enabled"].toBool());
      continue;
    }
    if (j["type"] == "displayControl") {
      if (fresh && a.app.isEmpty() && j["epoch"].toInteger() == qint64(epoch) &&
          !isFusion && !isPreview && j["enabled"].isBool() &&
          (j["control"] == "privacy" || j["display"].toString() == displayedScreen)) {
        if (j["control"] == "privacy")
          setPrivacy(j["enabled"].toBool());
        else if (j["control"] == "match")
          setDesktopMatch(j["enabled"].toBool());
      } else if (a.app.isEmpty() && j["control"] == "privacy") {
        configure(a);
        emit displayNotice("privacy-denied");
      }
      continue;
    }
    if (j["type"] == "pictureOption") {
      // Same capability check and confirmation path as the main settings page.
      if (fresh && a.app.isEmpty() && !hiddenView && !onSecureDesktop &&
          j["epoch"].toInteger(-1) == qint64(epoch) && (!isFusion || isPreview) &&
          (rights & zeph::Desktop) && canAdjustPicture()) {
        const auto key = j["key"].toString(), value = j["value"].toString();
        if ((key == "frameRate" && QStringList{"0","30","60","120"}.contains(value)) ||
            (key == "chroma" && QStringList{"420","422","444"}.contains(value)) ||
            (key == "codec" && QStringList{"auto","hevc","avc","vp8"}.contains(value)) ||
            (key == "hdr" && QStringList{"auto","on","off"}.contains(value)))
          requestPictureSetting(key, value);
      }
      continue;
    }
    if (j["type"] == "picturePreset") {
      if (fresh && a.app.isEmpty() && j["epoch"].toInteger() == qint64(epoch) &&
          (!isFusion || isPreview) && (rights & zeph::Desktop))
        selectPicturePreset(j["name"].toString());
      continue;
    }
    if (j["type"] == "view" && a.app.isEmpty()) {
      if (j["kind"] == "close") {
        closeDesktop();
      } else if ((j["kind"] == "standard" || j["kind"] == "hd") && fresh &&
                 j["epoch"].toInteger(-1) == qint64(epoch) && !onSecureDesktop &&
                 !isFusion && !isPreview && !hiddenView && (rights & zeph::Fusion)) {
        if (j["kind"] == "standard")
          useStandardFusion();
        else if (personalControl() && zeph::granted(rights, zeph::Layout))
          planFusion(true);
      } else if (j["kind"] == "fusion") {
        if (isPreview)
          hidePreview();
        else if (!isFusion)
          switchMode();
      } else if (j["kind"] == "screen" && fresh &&
                 j["epoch"].toInteger(-1) == qint64(epoch) && !onSecureDesktop) {
        showDesktop(j["display"].toString(), isPreview, j["all"].toBool());
      } else if (j["kind"] == "sas") {
        sendSas();
      }
      continue;
    }
    if (j.contains("frameRead")) {
      // More than one transfer can refer to the same track. A stale
      // receipt must not release the slot while it contains newer pixels.
      if (!a.busy || j["frameRead"].toInteger() != a.outstanding ||
          j["serial"].toInteger(-1) != a.frameSerial || !j["shown"].isBool())
        continue;
      if (j["shown"].toBool() && a.decoded.contains(a.outstanding) &&
          !retiredForWake.contains(a.outstanding)) {
        a.shownTrack = a.outstanding;
        ++shown[a.shownTrack];
        if (interest.value(a.shownTrack, 2) >= 2) {
          displayState[a.shownTrack] = {j["metal"].toBool(), j["edr"].toBool(),
                                        qBound(0, j["displayHz"].toInt(), 1000),
                                        j["edrCapable"].toBool(j["edr"].toBool())};
        }
        if (interest.value(a.shownTrack, 2) >= 2) {
          if (auto *b = recentSample())
            ++b->shown;
        }
        resumeDisplayed(a.shownTrack, a.frameSerial);
#ifdef ZP_FIXTURE_BINARY
        if (layerProbe)
          layerProbe(a.shownTrack, a.probe);
#endif
        a.displayed.insert(a.shownTrack);
        requestActivation();
        // The initial connection is complete only after a proxy has
        // installed the matching frame. Mode switches are not new sessions.
        if (connected() && !presented && !hiddenView && j["windows"].toInt() > 0) {
          presented = true;
          recordStage("display");
          QTimer::singleShot(0, this, [this, link = keyRequest] {
            if (connected() && link == keyRequest && !hiddenView &&
                choiceEpoch != epoch && !agents.empty())
              emit firstPicture();
          });
        }
      }
      a.windowCount = j["windows"].toInt();
      a.busy = false;
      pump(a);
      continue;
    }
    const auto row = sources.value(j["id"].toInt());
    auto trace = clickTrace(j);
    // The OS pipe can still contain events from just before a hide, handover
    // or access change. A matching track alone is insufficient while waking.
    // A current blur may release held input even when access is blocked.
    // An older blur could erase focus granted to this window after resume.
    const auto action = j["action"].toString();
    // Only untyped surface input belongs on this path. Mode changes, file
    // actions, launches and session management have separate viewer checks.
    static const QSet<QString> inputActions{
        "blur", "activate", "followFocus", "down", "up",
        "move", "wheel",    "zoom",        "key",  "desktopShortcut", "text", "pasteRequest"};
    const bool reclaim = action == "retake" && canRetake() &&
        !row["restricted"].toBool() && visibleSource(row) &&
        j["gesture"].toInteger() > 0 && j["button"].toInt(-1) == 0;
    const bool windowAction =
        !a.app.isEmpty() && (action == "close" || action == "maximize" ||
                             (action == "resize" && resizeToken > 0));
    if (j.contains("type") ||
        (!reclaim && !windowAction && !inputActions.contains(action)) || row.isEmpty() ||
        row["app"].toString() != a.app || row["track"] != j["track"] ||
        row["geometry"] != j["geometry"] || row["epoch"] != j["epoch"] ||
        j["inputVersion"].toInteger(-1) != inputVersion ||
        !fresh || (!reclaim && action != "blur" && !canControlSource(row))) {
      trace.record("discarded");
      continue;
    }
    // Once the user takes over, don't keep raising other apps over them.
    if (action == "down" || action == "text" || action == "pasteRequest" ||
        (action == "key" && j["down"].toBool())) {
      if (!work.name.isEmpty() || !libraryRequest.app.isEmpty()) stopPendingOpen(false);
      if (resumeMultiple || !resumeOutputs.isEmpty()) cancelDisplayRestore();
    }
    // A selector lives in a separate Mac process. Office can also replace
    // its launch window with an editor. Only a fresh typing gesture may
    // check the exact foreground surface. Never activate or replay a key.
    if (action == "down")
      typingFocus = {};
    if (typingFocus.needed(a.app) && (action == "text" || action == "pasteRequest" ||
                             (action == "key" && j["down"].toBool())) &&
        isFusion && !agentLink && !onSecureDesktop && !desktopPause &&
        !reselectAfterDesktop && !needsTarget() && !row["menu"].toBool() &&
        !row["systemDialog"].toBool() && !row["secureDialog"].toBool() &&
        !row["blankPopup"].toBool() && !row["passivePopup"].toBool()) {
      typingFocus = {};
      send({{"action", "followFocus"}, {"id", j["id"]}, {"track", j["track"]},
            {"geometry", j["geometry"]}});
    }
    if (action == "pasteRequest") {
      auto board = j["board"].toInteger();
      if (!documentCenter.pastingFiles() &&
          (board <= 0 || !documentCenter.pasteFromFinder(j, uint64_t(board))))
        emit documentCenter.directResult("pasteRejected");
      continue;
    }
    if (action != "move" && action != "up")
      documentCenter.cancelPaste();
    const bool copied = copyGesture && action == "key" &&
                        j["down"].toBool() && j["vk"].toInt() == 'C';
    trace.op = send(j);
    // Escape can retire a launch surface (Word backstage) after the
    // initial focus check has been consumed. Let the next real typing
    // gesture check its own foreground HWND once, never raise or replay.
    if (trace.op && isFusion && !agentLink && !onSecureDesktop && !desktopPause &&
        !reselectAfterDesktop && !needsTarget() && !a.app.isEmpty() &&
        action == "key" && j["vk"].toInt() == 27 && j["down"].toBool() &&
        !row["owner"].toInt() && !row["menu"].toBool() && !row["restricted"].toBool() &&
        !row["systemDialog"].toBool() && !row["secureDialog"].toBool() &&
        !row["blankPopup"].toBool() && !row["passivePopup"].toBool())
      typingFocus = {false, a.app, QDeadlineTimer(10000)};
    if (reclaim)
      retakeOp = trace.op;
    if (trace.op && copied && personalControl())
      dataControls.expectCopy();
    if (action == "resize") {
      // Keep the local request number out of the wire protocol. Each
      // window may independently time out and start a new edge drag.
      const auto id = j["id"].toInt();
      if (trace.op)
        a.resizes[id] = {trace.op, resizeToken};
      else
        a.resizes.remove(id);
    }
    if (trace.op && (action == "down" || action == "activate")) {
      finishLaunch();
      pendingActivation = {};
      activationOp = 0;
    }
    trace.record(trace.op ? "sent" : "unsent");
  }
}
void Viewer::pump(Agent &a) {
  if (a.busy || a.frames.isEmpty() || a.process.state() != QProcess::Running)
    return;
  auto it = a.frames.upperBound(a.previous);
  if (it == a.frames.end())
    it = a.frames.begin();
  // One shared buffer per app. Allow a pending activation or key window
  // one extra turn, then resume the rotation where we left it. A moving
  // foreground must never starve a continuously ready background window.
  const auto ordinary = it;
  if (!a.fairTurn && a.frames.size() > 1) {
    const auto requested =
        activationOp ? 0 : pendingActivation.value("track").toInteger();
    const auto rank = [&](const zeph::Frame &f) {
      return qint64(f.track) == requested
                 ? 2
                 : int(interest.value(f.track, 2) == 3);
    };
    for (auto candidate = a.frames.begin(); candidate != a.frames.end();
         ++candidate)
      if (rank(*candidate) > rank(*it))
        it = candidate;
  }
  a.fairTurn = it != ordinary;
  if (!a.fairTurn)
    a.previous = it.key();
  auto &f = it.value();
  auto data = a.shared.data();
  const char format = f.layout == zeph::PixelLayout::P010 ? (data ? 'P' : 'p') :
                      f.layout == zeph::PixelLayout::NV12 ? (data ? 'N' : 'n') : (data ? 'M' : 'F');
  QByteArray packet(1, format);
  QDataStream stream(&packet, QIODevice::Append);
  if (!++a.frameSerial)
    ++a.frameSerial;
  stream << quint32(f.track) << quint32(f.width) << quint32(f.height)
         << a.frameSerial;
  Q_ASSERT(packet.size() == zeph::frameHeaderBytes);
  if (data)
    memcpy(data, f.bgra.data(), f.bgra.size());
  else
    packet.append(reinterpret_cast<const char *>(f.bgra.data()), f.bgra.size());
  a.outstanding = f.track;
#ifdef ZP_FIXTURE_BINARY
  if (layerProbe && f.layout == zeph::PixelLayout::BGRA && f.width > 0 && f.height > 0) {
    auto *pixel =
        f.bgra.data() + 4 * (size_t(f.height / 2) * f.width + f.width / 4);
    a.probe = pixel[0] > 160 && pixel[1] < 110   ? 1
              : pixel[1] > 150 && pixel[0] < 115 ? 0
                                                 : -1;
    if (frameMarker)
      a.probe = frameMarker(f);
    if (dispatchProbe)
      dispatchProbe(f.track, a.probe);
  }
#endif
  write(a, std::move(packet));
  a.frames.erase(it);
  a.busy = true;
}
void Viewer::receiveFrames(std::vector<zeph::Frame> frames) {
  // Consider the entire decode batch before picking a winner. The track
  // iteration order says nothing about which window the user is using.
  const bool batch = frames.size() > 1;
  if (!frames.empty())
    activeMedia.setRemainingTime(1400);
  for (auto &f : frames) {
    if (retiredForWake.contains(f.track))
      continue;
#ifdef ZP_FIXTURE_BINARY
    if (simulateNoDecoder)
      continue;
#endif
    if (!presented && f.width > 0 && f.height > 0)
      recordStage("decoded");
    receivedVideo(f.track, f.backlogMs);
    if (!held.contains(f.track))
      frame(std::move(f), batch);
  }
  if (batch)
    for (auto &[_, a] : agents)
      pump(*a);
}
void Viewer::frame(zeph::Frame f, bool defer) {
  if (!f.track || f.track > UINT32_MAX || f.width < 1 || f.height < 1 ||
      f.byteCount() != f.bgra.size() ||
      f.bgra.size() > zeph::FrameMemory::capacity)
    return;
  for (auto j : sources) {
    if (j["track"].toInteger() != qint64(f.track))
      continue;
    auto it = agents.find(j["app"].toString());
    if (it == agents.end() ||
        (!it->second->starting && it->second->process.state() != QProcess::Running))
      return;
    if (!held.contains(f.track))
      receivedChroma[f.track] = f.chroma;
    if (!it->second->decoded.contains(f.track)) {
      it->second->decoded.insert(f.track);
      qInfo() << "decoded" << f.track << f.width << f.height << "mapped"
              << bool(it->second->shared.data());
    }
    it->second->frames[j["id"].toInt()] = std::move(f);
    if (!defer)
      pump(*it->second);
    return;
  }
}
bool Viewer::visibleSource(const QJsonObject &row, bool selecting) const {
  const auto track = row["track"].toInteger();
  if (hiddenView || track <= 0 || !interest.value(track, 2) ||
      retiredForWake.contains(track))
    return false;
  const auto app = row["app"].toString();
  if (app.isEmpty())
    return (rights & zeph::Desktop) && (!isFusion || isPreview);
  // In single-app mode the app being selected replaces the current one
  // only after activation. All other traffic still honours the filter.
  return (rights & zeph::Fusion) && isFusion && (selecting || !filtered(app)) &&
         !parked.contains(app);
}
bool Viewer::canControlSource(const QJsonObject &row) const {
  return !suspended && (rights & zeph::Input) && !row["restricted"].toBool() &&
         visibleSource(row);
}
bool Viewer::validPointer(const QJsonObject &j) const {
  if (!separatePointer || hiddenView ||
      j["inputVersion"].toInteger(-1) != inputVersion ||
      j["epoch"].toInteger() != qint64(epoch))
    return false;
  const int id = j["id"].toInt(-1);
  if (!id)
    return true;
  const auto row = sources.value(id);
  if (id < 0 || !visibleSource(row) || row["track"] != j["track"] ||
      row["geometry"] != j["geometry"] ||
      !zeph::validPointerShape(j["shape"].toInt(-1)) ||
      !j["observing"].isBool())
    return false;
  const bool observing =
      suspended || !(rights & zeph::Input) || row["restricted"].toBool();
  return observing == j["observing"].toBool() &&
         (observing ? zeph::validPointerPosition(j["x"].toDouble(-1),
                                                 j["y"].toDouble(-1))
                    : !j.contains("x") && !j.contains("y"));
}
void Viewer::pointerUpdate(const QJsonObject &j) {
  if (!validPointer(j))
    return;
  const int id = j["id"].toInt();
  if (pointerTarget && pointerTarget != id)
    localAction("clearPointer", std::exchange(pointerTarget, 0));
  if (!id)
    return;
  auto it = agents.find(sources.value(id)["app"].toString());
  if (it == agents.end())
    return;
  pointerTarget = id;
  write(*it->second, wire(j));
}
bool Viewer::desktopNeedsReconnect() const {
  return desktopPause && desktopWaitOffered == zeph::reconnectControl;
}
bool Viewer::desktopAutoReturn() const {
  return desktopPause && desktopPause->follow;
}
QString Viewer::desktopDevice() const {
  return lockReturn ? lockReturn->name : deviceName();
}
QString Viewer::desktopState() const {
  if (desktopNotice)
    return QStringLiteral("unavailableNotice");
  if (lockReturn)
    return lockReturn->beforeShare ? QStringLiteral("unavailable") : QStringLiteral("locked");
  if (!desktopPause)
    return {};
  if (desktopPause->submitted)
    return QStringLiteral("resuming");
  return desktopPause->ticket.isEmpty() ? QStringLiteral("waiting")
                                        : QStringLiteral("ready");
}

void Viewer::updateDesktopSeconds() {
  if (desktopNotice && (opening() || peer || loadingKey))
    desktopNotice = false;
  // Use the original monotonic deadline. Reaching "ready", redrawing the
  // sheet or waking the Mac must not grant another two minutes.
  int seconds = 0;
  if (lockReturn || (desktopPause && !desktopPause->submitted)) {
    const auto ms = (lockReturn ? lockReturn->target : desktopPause->grant)
                        .deadline.remainingTime();
    if (ms > 0)
      seconds = int((ms + 999) / 1000);
  }
  if (seconds != remainingDesktopSeconds) {
    remainingDesktopSeconds = seconds;
    emit desktopSecondsChanged();
  }
}

bool Viewer::canResumeDesktop() const {
  if (!desktopPause || !desktopWaitOffered || !peer || !confirmedPair ||
      !trusted() || (!quickPair && !desktopAutoReturn()) || agentLink || recovery || watchOnly ||
      hiddenView || fileView || isPreview || !movedDisplay.isEmpty())
    return false;
  const auto &original = desktopPause->grant;
  return (!desktopNeedsReconnect() || (!automationPaused && !offeringMask)) &&
         original.personal == personalPair && sameGrant(original, true) &&
         peerKey == original.key &&
         QString::fromStdString(peer->remoteKey()) == original.key &&
         keyHint == original.hint && pairAlias == original.alias &&
         trustSince == original.since && trustDays == original.days &&
         trustScope == original.scope &&
         trustRecord() == original.record && expectedBinding == original.binding &&
         (original.view == "standard") == isFusion &&
         zeph::canWaitForDesktop(original.rights, trustScope, isFusion,
                                 desktopWaitOffered, personalPair) &&
         (!selfHosted() || (service && zeph::desktopAccountMatches(
              original.rights, service->ceiling(), service->temporary(),
              original.binding.toStdString(), service->binding())));
}
void Viewer::stopDesktopWait(DesktopStop reason) {
  recordStage("desktopUnavailable");
  endSession();
  switch (reason) {
  case DesktopStop::Unavailable:
    note = "Windows 正在等待本机确认或解锁。返回桌面后请重新连接";
    break;
  case DesktopStop::Timeout:
    note = "等待桌面恢复超时。请重新连接";
    break;
  case DesktopStop::Changed:
    note = "未能核对原设备和权限。请重新连接";
    break;
  case DesktopStop::Disconnected:
    note = "等待期间连接中断。请重新连接";
    break;
  }
  emit changed();
}
void Viewer::rememberDesktop() {
  Reconnect saved{trustRecord(), peerKey, keyHint, pairAlias, accountDomain,
                  expectedBinding, isFusion ? "standard" : "desktop",
                  trustScope, rights, trustSince, trustDays, false, personalPair};
  if (personalControl() && movedDisplay.isEmpty())
    saved.origins = placement.snapshot(sources, isFusion);
  saved.deadline = QDeadlineTimer(zeph::DesktopReturn::timeoutMs);
  desktopPause = DesktopPause{std::move(saved), {}, false, inputVersion};
}

bool Viewer::canRetryAfterLock() const {
  if (lockReturn && lockReturn->beforeShare) {
    const auto &target = lockReturn->target;
    const auto id = target.record.section('/', 1);
    const QUuid uuid(target.alias);
    if (target.record != "devices/" + id || uuid.isNull() ||
        uuid.toString().toUpper() != target.alias ||
        settings.value(target.record).toMap().value("key") != id ||
        settings.value("identities/" + id) != target.alias ||
        settings.value("legacy/" + QCryptographicHash::hash(
            target.alias.toUtf8(), QCryptographicHash::Sha256).toHex()) != target.key)
      return false;
  }
  return lockReturn && !peer && !recovery && !desktopPause && !agentLink &&
         !loadingKey && !loginAttempt && !lobby && !connected() &&
         sameGrant(lockReturn->target) &&
         (lockReturn->target.domain.isEmpty() ? !service
            : (service && !service->temporary() && service->error().empty()));
}

void Viewer::offerLockReturn() {
  // Only the exact personal grant we offered for a fresh handshake is
  // eligible. A terminal event can never initiate a connection on its own.
  if (desktopWaitOffered != zeph::reconnectControl || !connected() ||
      !personalPair || !quickPair || !trusted() || manualPause ||
      (desktopPause && desktopPause->submitted))
    return stopDesktopWait(DesktopStop::Unavailable);
  if (!desktopPause)
    rememberDesktop();
  if (!canResumeDesktop())
    return stopDesktopWait(DesktopStop::Unavailable);
  LockReturn shortcut{desktopPause->grant, deviceName()};
  shortcut.target.afterDesktop = true;
  recordStage("desktopUnavailable");
  endSession();
  lockReturn = std::move(shortcut);
  if (!canRetryAfterLock())
    lockReturn.reset();
  note = "Windows 已锁屏。请在 Windows 解锁后重新连接";
  emit showWorkspace(0);
  emit changed();
}

void Viewer::desktopStartUnavailable() {
  // Before the first reset there is no negotiated device GUID or session
  // grant. A LAN retry may only pin the previous GUID and saved scope. The
  // next signed session must match both in bindDevice before it can start.
  const auto id = deviceKey();
  const auto alias = settings.value("identities/" + id).toString();
  Reconnect saved{trustRecord(), peerKey, keyHint, alias, accountDomain,
                  expectedBinding, requestedView.isEmpty() ? "desktop" : requestedView,
                  trustScope, trustScope, trustSince, trustDays, watchOnly, personalPair};
  saved.afterDesktop = true;
  saved.deadline = QDeadlineTimer(zeph::DesktopReturn::timeoutMs);
  const bool owner = peer && confirmedPair && !connected() && quickPair &&
      persistentKey && !newApproval && !nearbyPair && !localConfirmation &&
      !legacyScope && !agentLink && !desktopPause && expectedKey == peerKey &&
      QString::fromStdString(peer->remoteKey()) == peerKey &&
      desktopWaitOffered == zeph::reconnectControl && sameGrant(saved) &&
      (!selfHosted() || (service && service->personal() &&
          zeph::desktopAccountMatches(saved.scope, service->ceiling(), service->temporary(),
                                      expectedBinding.toStdString(), service->binding())));
  const bool retry = owner && !recovery && !selfHosted() && !service;
  if (owner)
    recordStage("desktopUnavailable");
  endSession();
  if (retry) {
    const auto name = settings.value(saved.record).toMap().value("name", "Windows").toString();
    lockReturn = LockReturn{std::move(saved), name};
    lockReturn->beforeShare = true;
    if (!canRetryAfterLock())
      lockReturn.reset();
  }
  // Returning to the account lobby replaces the status line. Leave a
  // dismissible explanation without retaining a retry target or a grant.
  desktopNotice = owner && !lockReturn;
  note = owner ? "Windows 普通桌面暂不可用。恢复后请重新连接"
               : "配对已结束，尚未开始共享";
  emit showWorkspace(0);
  emit changed();
}

void Viewer::sendSas() {
  if (!connected() || !peer || !(rights & zeph::Input))
    return;
  send(QJsonObject{{"action", "sas"},
                   {"epoch", qint64(epoch)},
                   {"inputVersion", qint64(inputVersion)}});
}

void Viewer::dismissDesktop() {
  if (desktopNotice) {
    desktopNotice = false;
    emit changed();
  } else if (lockReturn) {
    lockReturn.reset();
    note = "已断开";
    emit changed();
  } else if (desktopPause) {
    endSession();
  }
}

void Viewer::resumeDesktop() {
  if (lockReturn) {
    auto attempt = lockReturn->target;
    attempt.delay = QDeadlineTimer(0);
    attempt.deadline = QDeadlineTimer(35000);
    if (!queueReconnect(std::move(attempt))) {
      lockReturn.reset();
      note = "未能核对原设备和权限。请重新连接";
      emit changed();
    }
    return;
  }
  if (!desktopPause || desktopPause->submitted || desktopPause->ticket.isEmpty())
    return;
  if (!canResumeDesktop())
    return stopDesktopWait();
  // This single-use ticket only resumes a regular desktop. A saved owner
  // can follow its return automatically. Older hosts still require a click.
  const QJsonObject request{
      {"action", desktopNeedsReconnect() ? "desktopReconnect" : "desktopResume"},
      {"epoch", qint64(epoch)}, {"ticket", desktopPause->ticket}};
  if (!peer->send(wire(request).toStdString()))
    return stopDesktopWait(DesktopStop::Disconnected);
  desktopPause->submitted = true;
  if (desktopPause->grant.deadline.remainingTime() > 10000)
    desktopPause->grant.deadline = QDeadlineTimer(10000);
  recordStage("desktopRequested");
  emit changed();
}

// The reply is only permission to start a fresh handshake with the same
// device. It cannot contain a grant, a view transition, or any input.
bool Viewer::validDesktopReconnect(const QJsonObject &j) const {
  return desktopNeedsReconnect() && desktopPause->submitted &&
         desktopPause->grant.personal && !desktopPause->grant.watch &&
         !desktopPause->grant.deadline.hasExpired() && !desktopPause->ticket.isEmpty() &&
         j.size() == 4 && j["type"] == "desktopReconnect" &&
         j["ticket"] == desktopPause->ticket && j["epoch"].toInteger() == qint64(epoch) &&
         j["revision"].toInteger() > qint64(revision);
}

// A return is a new input generation on the same verified connection. Test
// the wire values before narrowing them in applyAccess. Do not accept the
// backward-compatible defaults used by older hosts for a normal mode switch.
bool Viewer::validDesktopReturn(const QJsonObject &j) const {
  if (!desktopPause || desktopNeedsReconnect() || !desktopPause->submitted ||
      desktopPause->ticket.isEmpty())
    return false;
  const auto version = j["inputVersion"].toInteger();
  const auto &grant = desktopPause->grant;
  return j["type"] == "reset" && j["desktopReturn"] == desktopPause->ticket &&
         j["epoch"].toInteger() == qint64(epoch + 1) &&
         j["revision"].toInteger() > qint64(revision) &&
         version > desktopPause->priorVersion &&
         version <= std::numeric_limits<uint32_t>::max() &&
         j["mode"] == (isFusion ? "fusion" : "desktop") &&
         j["device"] == grant.alias && j["rights"].toInteger() == grant.rights &&
         j["trustScope"].toInteger() == grant.scope && j["trustDays"].toInt() == grant.days &&
         j["remembered"] == true && j["quickEntry"] == true &&
         j["paused"] == true && j["linkPaused"] == true &&
         j["manual"] == false && j["viewOnly"] == false &&
         j["background"] == false && j["transferView"] == false &&
         j["preview"] == false && j["layout"] == false && !j.contains("agentSession");
}

// Consume the entire transition here. While parked, the ordinary catalog,
// access updates, pointer, capture and input acknowledgements are all inert.
bool Viewer::desktopTransition(const QJsonObject &j) {
  const auto kind = j["type"].toString();
  const auto next = j["revision"].toInteger();
  const auto incoming = j["epoch"].toInteger();
  auto reject = [&] {
    stopDesktopWait();
    return true;
  };
  constexpr qint64 maxWireInteger = (qint64{1} << 53) - 1;
  if (incoming > maxWireInteger || next > maxWireInteger ||
      (kind != "reset" && j.contains("desktopReturn")))
    return reject();
  if (kind == "desktopWait") {
    const bool fresh = desktopWaitOffered == zeph::reconnectControl;
    const bool follow = fresh && offeredDesktopFollow && personalControl() &&
                        j["follow"] == true;
    if (desktopPause || !desktopWaitOffered || !connected() ||
        (fresh ? (j.size() != (follow ? 5 : 4) || j["reconnect"] != true) : j.size() != 3) ||
        incoming != qint64(epoch + 1) || next <= qint64(revision) || manualPause ||
        !zeph::canWaitForDesktop(rights, trustScope, isFusion, desktopWaitOffered,
                                 personalPair))
      return reject();
    rememberDesktop();
    desktopPause->follow = follow;
    if (!canResumeDesktop())
      return reject();
    epoch = incoming;
    revision = next;
    suspended = hostPaused = true;
    linkPause = manualPause = false;
    ++viewerGeneration;
    ignoreInputThrough = sequence;
    viewerPulse = {};
    rights = inputVersion = 0;
    clearVideo(false);
    documentCenter.cancelOpening();
    cancelAutomation("desktop-changed", false);
    broker.revoke();
    soundCenter.close();
    fileCenter.close();
    dataControls.close();
    clear();
    recordStage("desktopWait");
    emit catalogChanged();
    emit changed();
    return true;
  }
  if (!desktopPause || kind.isEmpty())
    return reject();
  if (kind != "desktopReady" && kind != "reset" && kind != "desktopReconnect")
    return true;
  if (!canResumeDesktop())
    return reject();
  if (kind == "desktopReconnect") {
    if (!validDesktopReconnect(j))
      return reject();
    auto attempt = desktopPause->grant;
    attempt.afterDesktop = true;
    // A new signed handshake, never reuse an old transfer or input.
    // The LAN listener rebinds after 250 ms. The account path already
    // waits for a fresh online list, so it needs no fixed two-second wait.
    attempt.delay = QDeadlineTimer(desktopAutoReturn()
                                       ? (attempt.domain.isEmpty() ? 700 : 0)
                                       : 2000);
    attempt.deadline = QDeadlineTimer(35000);
    if (!queueReconnect(std::move(attempt)))
      return reject();
    return true;
  }
  if (kind == "desktopReady") {
    const auto ticket = j["ticket"].toString();
    if (incoming != qint64(epoch) || next <= qint64(revision) || j.size() != 4 ||
        !desktopPause->ticket.isEmpty() || QUuid(ticket).isNull() ||
        QUuid(ticket).toString().toUpper() != ticket)
      return reject();
    revision = next;
    desktopPause->ticket = ticket;
    recordStage("desktopReady");
    if (desktopAutoReturn())
      resumeDesktop();
    else
      emit changed();
    return true;
  }
  if (!validDesktopReturn(j))
    return reject();
  return false;
}

void Viewer::receive(QJsonObject j, uint64_t arrivalMs) {
  auto t = j["type"].toString();
  if ((t == "protocolMismatch" && !epoch && confirmedPair) ||
      (t == "reset" && !epoch && j["revision"].toInteger() > 0)) {
    const auto legacy = j["protocol"].toInteger(2);
    const auto first = j["protoMin"].toInteger(legacy);
    const auto last = j["protoMax"].toInteger(legacy);
    peerBuild = QString::fromStdString(zeph::reportedBuild(j["build"].toString().toStdString()));
    peerProtocol = int(zeph::commonProtocol(first, last));
    if (peerProtocol) remoteRange = {int(first), int(last)};
    if (t == "protocolMismatch" || !peerProtocol) {
      peerProtocol = 0;
      disconnectHost();
      note = "两端协议不兼容";
      emit changed();
      return;
    }
  }
  if ((desktopPause || t == "desktopWait" || t == "desktopReady" ||
       t == "desktopReconnect" || j.contains("desktopReturn")) && desktopTransition(j))
    return;
  auto next = j["revision"].toInteger();
  if (next <= qint64(revision) ||
      (t == "reset" ? j["epoch"].toInteger() <= qint64(epoch)
                    : j["epoch"].toInteger() != qint64(epoch)))
    return;
  revision = next;
  if (t == "connectionCheck") {
    if (healthVersion && personalControl())
      diagnostic.answer(j["request"].toInteger(), j["states"].toInteger());
    return;
  }
  if (t == "reset") {
    typingFocus = {};
    healthVersion = j["checkVersion"].toInt() == 1;
    canOfferRelease = j["releaseVersion"].toInt() == 1;
    canStageRelease = canOfferRelease && j["releaseDownloadVersion"].toInt() == 1;
    bool first = !epoch;
    FusionPlacement::Snapshot origins;
    if (desktopPause)
      origins = desktopPause->grant.origins;
    else if (first && recovery)
      origins = recovery->origins;
    else if (!first && personalControl() && movedDisplay.isEmpty() && !hiddenView)
      origins = placement.snapshot(sources, isFusion);
    clearVideo(false);
    cancelAutomation("view-changed", false);
    bool expiredScope = false;
    for (auto v : broker.clients()) {
      const auto ticket = v.toMap();
      if (ticket["scope"].toInt() > 0) {
        broker.revoke(ticket["key"].toString());
        expiredScope = true;
      }
    }
    if (expiredScope)
      emit agentScopeExpired("view");
    clear();
    if (!bindDevice(j)) {
      disconnectHost();
      note = "设备验证失败";
      emit changed();
      return;
    }
    const auto remoteHostName = j["hostName"].toString().simplified().left(48);
    if (!remoteHostName.isEmpty()) {
      const bool nameChanged = peerHostName != remoteHostName;
      peerHostName = remoteHostName;
      if (prefs.value("rememberDevices").toBool()) {
        static const QRegularExpression autoName(
            QStringLiteral("^Windows · [0-9A-Fa-f]{4}$"));
        if (selfHosted() && zeph::deviceId(expectedBinding.toStdString())) {
          const auto cardKey = "serviceCards/" + expectedBinding;
          auto card = settings.value(cardKey).toMap();
          bool updated = false;
          if (card.value("hostName").toString() != remoteHostName) {
            card["hostName"] = remoteHostName;
            updated = true;
          }
          const auto lbl = card.value("label").toString().trimmed();
          if (autoName.match(lbl).hasMatch() || lbl == QStringLiteral("Windows")) {
            card.remove("label");
            updated = true;
          }
          if (updated) {
            settings.setValue(cardKey, card);
            emit devicesChanged();
          }
        } else if (!selfHosted() && !peerKey.isEmpty()) {
          const auto record = "devices/" + deviceKey();
          auto item = settings.value(record).toMap();
          if (!item.isEmpty()) {
            const auto currentName = item.value("name").toString().trimmed();
            bool updated = false;
            if (item.value("hostName").toString() != remoteHostName) {
              item["hostName"] = remoteHostName;
              updated = true;
            }
            if (currentName.isEmpty() ||
                currentName == QStringLiteral("Windows") ||
                autoName.match(currentName).hasMatch()) {
              item["name"] = remoteHostName;
              updated = true;
            }
            if (updated) {
              settings.setValue(record, item);
              emit devicesChanged();
            }
          }
        }
      }
      if (nameChanged) {
        for (auto &[_, a] : agents)
          configure(*a);
      }
    }
    epoch = j["epoch"].toInteger();
    const bool restored = (first && recovery.has_value()) || desktopPause.has_value();
    if (desktopPause || (first && recovery && recovery->afterDesktop)) {
      desktopPause.reset();
      reselectAfterDesktop = true;
      recordStage("desktopRestored");
    }
    const auto restoreDisplay = first && recovery ? recovery->hdTarget : QString{};
    const auto previousOutputs = first && recovery && recovery->retryTransport()
        ? recovery->outputs : QStringList{};
    TransferCenter::Interrupted pendingCopies;
    if (first && recovery && recovery->retryTransport())
      pendingCopies = std::move(recovery->interrupted);
    if (first) {
      if (recovery && recovery->linked)
        alternate = recovery->linked;
      recovery.reset();
      recordStage("granted");
    }
    separatePointer = j["pointerVersion"].toInt() == 1;
    desktopShortcutSupported = j["desktopShortcutVersion"].toInt() >= 1;
    ignoreInputThrough = sequence;
    desktopRefusal.clear();
    // Remember only a transition witnessed in this connection. An ordinary
    // revocation must never offer to reopen the previous data channels.
    if (!onSecureDesktop && j["secureDesktop"].toBool())
      beforeSecureRights = !first && personalControl() && confirmedPair && persistentKey &&
                           !oneTimePair && !sessionLimit && !legacyScope && !suspended &&
                           !hiddenView && !isPreview && (rights & zeph::dataRights) &&
                           zeph::canRetryLink(trustScope, rights, false, true)
                         ? rights : 0;
    onSecureDesktop = j["secureDesktop"].toBool();
    sasSupported = j["sas"].toBool();
    isFusion = !onSecureDesktop && j["mode"] == "fusion";
    note = onSecureDesktop ? "Windows 安全桌面"
                           : isFusion ? "融合视图" : "传统桌面";
    applyAccess(j);
    if (personalControl() && !onSecureDesktop && !pendingCopies.empty())
      fileCenter.offerInterrupted(std::move(pendingCopies));
    if (first && personalControl() && selfHosted() && !oneTimePair)
      presentationLan = linkedPresentation(expectedBinding, peerKey);
    if (first && !remoteHostName.isEmpty())
      send({{"action", "viewerInfo"}, {"viewerName", localName()}});
    if (onSecureDesktop) {
      cancelAutomation("secure-desktop", false);
      broker.revoke();
    }
    if (personalControl() && movedDisplay.isEmpty() && !hiddenView)
      placement.reset(std::move(origins));
    if (restored && (rights & zeph::Input)) {
      reselectAfterLink = true;
      reselectAfterLocal = false;
    }
    if (peer && !(rights & ~zeph::viewingRights))
      peer->allowLinkRecovery();
    if (isFusion)
      plannedDisplay = !restoreDisplay.isEmpty() && personalControl() &&
          zeph::granted(rights, zeph::Layout) ? restoreDisplay : fusionTarget();
    supportsMedia = j["mediaVersion"].toInt() == 2;
    supportsDelay = supportsMedia && j["delayVersion"].toInt() == 1;
    supportsWindowPicture = supportsMedia && j["windowPictureVersion"].toInt() == 1;
    configureVideo();
    if (first && !agentLink && prefs.value("rememberDevices").toBool())
      saveDevice({}, {});
    if (isFusion || (first && !(rights & zeph::Fusion)))
      checkFusionTarget();
    if (!onSecureDesktop && !agentLink && (!first || isFusion || requestedView == "desktop"))
      saveView();
    const bool preferFusion = requestedView.isEmpty()
        ? prefs.value("startFusion").toBool() : requestedView != "desktop";
    if (!first || preferFusion || isFusion || onSecureDesktop) {
      cancelDisplayRestore();
    } else if (personalControl() && !previousOutputs.isEmpty()) {
      resumeOutputs = previousOutputs;
      displayGrace = QDeadlineTimer(2000);
      reopenDisplays.start();
    } else if (first && !restored) {
      resumeMultiple = reopenAllScreens();
      if (resumeMultiple) {
        displayGrace = QDeadlineTimer(2000);
        reopenDisplays.start();
      }
    }
    const bool enterFusion = !onSecureDesktop && first && preferFusion && !isFusion && (rights & zeph::Fusion);
    if (!work.name.isEmpty() || !libraryRequest.app.isEmpty() || documentCenter.requestingFiles()) {
      if (enterFusion)
        fusionIntent = FusionIntent{0, QDeadlineTimer(8000)};
      else if (!isFusion || (!first && (!fusionIntent || !fusionIntent->op ||
                                        fusionIntent->expires.hasExpired())))
        stopPendingOpen(true);
      else
        fusionIntent.reset();
    }
    if (enterFusion)
      QTimer::singleShot(0, this, [this, link = keyRequest, prior = epoch] {
        if (connected() && link == keyRequest && epoch == prior && !isFusion && !onSecureDesktop) {
          const auto op = requestModeChange();
          if (!fusionIntent) return;
          if (op) fusionIntent->op = op;
          else stopPendingOpen(true);
        }
      });
  } else if (t == "report" || t == "videoStats" || t == "resumeVideo" ||
             t == "still" || t == "detailReset") {
    mediaEvent(j);
  } else if (t == "pulse") {
    auto token = j["token"].toInteger();
    if (token > 0 && confirmedPair && connected()) {
      const auto confirmed = j["confirmed"].toInteger();
      checkPulse(inputClock(), token, confirmed,
                 j["timeoutMs"].toInt(), -1, j["sendGapMs"].toInteger(), arrivalMs, j);
      if (peer && viewerPulse.enabled()) {
        if (confirmed >= 0 && token - confirmed > 1)
          peer->noteDelayedControl();
        peer->allowLinkRecovery();
      }
      send({{"action", "pulse"}, {"token", token}});
    }
  } else if (t == "pointer") {
    pointerUpdate(j);
  } else if (t == "tray" || t == "trayResult") {
    trayEvent(j);
  } else if (t == "sound") {
    soundCenter.event(j);
  } else if (t == "agentScopeChanged") {
    cancelAutomation("scope-changed");
    for (auto &[_, agent] : agents)
      write(*agent, wire({{"type", "dropAccessibility"}}));
  } else if (t == "agentChunk" || t == "agentResult") {
    automationReply(j);
  } else if (t == "access") {
    applyAccess(j);
  } else if (t == "apps") {
    for (auto v : j["rows"].toArray()) {
      auto row = v.toObject();
      catalogItem(row);
    }
  } else if (t == "app")
    catalogItem(j);
  else if (t == "source")
    source(j);
  else if (t == "display") {
    QString d = j["display"].toString();
    if (!displays.contains(d))
      displays << d;
    displayInfo[d] = j;
    scheduling = true;
    if (auto it = agents.find(""); it != agents.end())
      configure(*it->second);
  } else if (t == "remove") {
    catalogDirty = true;
    QString key = j["key"].toString();
    if (key.startsWith('a')) {
      const auto app = key.mid(1);
      apps.remove(app);
      keywords.remove(app);
      if (icons.remove(app))
        emit appIconChanged(app);
    }
    if (key.startsWith('d')) {
      displays.removeAll(key.mid(1));
      displayInfo.remove(key.mid(1));
      if (auto it = agents.find(""); it != agents.end())
        configure(*it->second);
    }
    if (key.startsWith('s')) {
      int id = key.mid(1).toInt();
      windowKeywords.remove(id);
      workspaceFrames.remove(id);
      const auto removed = sources.take(id);
      if (removed["app"] == chooserAgent && removed["systemDialog"].toBool() &&
          !removed["restricted"].toBool() && !removed["secureDialog"].toBool() &&
          removed["epoch"].toInteger() == qint64(epoch) && !hiddenView &&
          !suspended && isFusion && (rights & zeph::Input))
        typingFocus = {true, {}, QDeadlineTimer(0)};
      if (broker.retireWindow(id))
        emit agentScopeExpired("window");
      hdMoveResult(id, true);
      placement.forget(id);
      releaseOnPause.remove(id);
      if (pointerTarget == id)
        pointerTarget = 0;
      retireVideo(removed["track"].toInteger());
      if (removed.isEmpty())
        return;
      if (pendingActivation.value("id").toInt() == id) {
        pendingActivation = {};
        activationOp = 0;
      }
      QString app = removed["app"].toString();
      auto it = agents.find(app);
      if (it != agents.end()) {
        it->second->resizes.remove(id);
        it->second->frames.remove(id);
        it->second->displayed.remove(removed["track"].toInteger());
        it->second->decoded.remove(removed["track"].toInteger());
        write(*it->second, wire({{"type", "remove"}, {"id", id}}));
        if (std::none_of(sources.begin(), sources.end(),
                         [&](auto &s) { return s["app"].toString() == app; }))
          stopAgent(app);
      }
      if (!solo.isEmpty()) {
        if (solo == app && !agents.contains(app))
          focusApp({});
        else if (removed["owner"].toInt())
          focusApp(solo);
      }
    }
  } else if (t == "launchResult") {
    if (!launchOp || launchOp != quint64(j["op"].toInteger()))
      return;
    const auto app = launching;
    const int id = j["id"].toInt();
    const bool found = id && !existingAtLaunch.contains(id) && sources.contains(id) &&
                       sources.value(id)["app"].toString() == app;
    finishLaunch(!found);
    if (found) {
      if (work.ticket && work.ticket == quint64(j["op"].toInteger()))
        selectForWorkspace(app, id);
      else
        selectEntry({{"id", id}, {"app", app}});
      if (isFusion && !hiddenView && !suspended && (rights & zeph::Input) &&
          !sources.value(id)["restricted"].toBool())
        typingFocus = {false, app, QDeadlineTimer(10000), id};
    } else
      note = "Windows 尚未返回可用窗口";
  } else if (t == "dropPreview") {
    const auto row = sources.value(j["id"].toInt());
    auto it = agents.find(row["app"].toString());
    const auto hint = documentCenter.dropHint(row, j);
    if (it != agents.end() && !hint.isEmpty())
      write(*it->second, wire(hint));
  } else if (t == "finderOffer") {
    const auto row = sources.value(j["id"].toInt());
    auto it = agents.find(row["app"].toString());
    if (it != agents.end()) {
      const auto offer = dropCenter.explorerOffer(j);
      if (!offer.isEmpty())
        write(*it->second, wire(offer));
    }
  } else if (t == "local") {
    // Native title-bar replies originate in a remote hit-test. Never let a
    // late drag, fit or minimize affect a replacement window or handover.
    const auto row = sources.value(j["id"].toInt());
    const auto kind = j["kind"].toString();
    if (!isFusion || row["app"].toString().isEmpty() ||
        !canControlSource(row) ||
        (kind != "move" && kind != "fit" && kind != "minimize") ||
        j["gesture"].toInteger() <= 0 || row["track"] != j["track"] ||
        row["geometry"] != j["geometry"] ||
        j["inputVersion"].toInteger(-1) != inputVersion)
      return;
    j["type"] = "caption";
    auto it = agents.find(row["app"].toString());
    if (it != agents.end())
      write(*it->second, wire(j));
  } else if (t == "documentClosed") {
    documentCenter.reply(j);
  } else if (t == "ack") {
    if (j["action"] == "launchAdmin") {
      if (adminOp && j["op"].toInteger() == qint64(adminOp)) {
        adminOp = 0;
        if (!j["ok"].toBool())
          emit adminNotice(j["reason"].toString());
      }
      return;
    }
    if (firstInput && j["op"].toInteger() == qint64(firstInput))
      recordStage(j["ok"].toBool() ? "ack" : "rejected");
    clickTrace(j).record(j["ok"].toBool() ? "ack" : "rejected");
    documentCenter.reply(j);
    confirmLayout(j);
    confirmScreenChange(j);
    if (fusionIntent && fusionIntent->op && j["action"] == "mode" &&
        j["op"].toInteger() == qint64(fusionIntent->op) && !j["ok"].toBool())
      stopPendingOpen(true);
    if (layoutOp && layoutOp == quint64(j["op"].toInteger())) {
      layoutOp = 0;
      // Ignore replies if the user already returned to standard Fusion.
      if (!stopLayout && j["action"] == "prepareHD") {
        considered.clear();
        hdUnmoved.clear();
        displayMatched = j["matched"].toBool();
        if (!j["ok"].toBool()) {
          preparedKey.clear();
          stopLayout = true;
          reportHdFallback("prepare");
        } else if (!hdFallback.isEmpty()) {
          hdFallback.clear();
          note = "高清融合";
        }
      } else if (!stopLayout && j["action"] == "layout")
        hdMoveResult(j["id"].toInt(), j["ok"].toBool());
      layoutDue = QDeadlineTimer(220);
      scheduling = !stopLayout;
    }
    if (launchOp && !j["ok"].toBool() && launchOp == quint64(j["op"].toInteger()))
      finishLaunch(true);
    // A direct command or superseded resize still has a receipt. Account
    // for it even when it must not reach the current window or its status.
    if (j.value("action") != "move" || !j.value("ok").toBool())
      qInfo() << "op" << j.value("op").toInteger()
              << j.value("action").toString() << j.value("ok").toBool()
              << "source" << j.value("id").toInt() << "target"
              << j.value("target").toInt() << "gesture"
              << j.value("gesture").toInteger() << "reason"
              << j.value("reason").toString().left(40);
    if (j["action"] == "resize") {
      const int id = j["id"].toInt();
      const auto row = sources.value(id);
      auto it = agents.find(row["app"].toString());
      const auto op = j["op"].toInteger();
      if (op <= 0 || it == agents.end() ||
          it->second->resizes.value(id).op != quint64(op)) {
        // Other callers can still use the raw acknowledgement. Do not
        // reset the current surface or put an old error in its status.
        emit operationFinished(j);
        return;
      }
      auto response = j;
      response["resizeToken"] = it->second->resizes.take(id).token;
      write(*it->second, wire(response));
    }
    const auto action = j["action"].toString();
    const auto op = j["op"].toInteger();
    const bool ok = j["ok"].toBool();
    if (action == "releaseOffer" && op > 0)
      releases.receipt(quint64(op), ok);
    if (action == "trayOpen" && !ok && op > 0 && op == qint64(trayOperation))
      finishTray(false);
    const bool reclaimed = action == "retake" && retakeOp && qint64(retakeOp) == op;
    if (reclaimed)
      retakeOp = 0;
    // The Windows host releases focus on a refused desktop hit. Discard
    // pending keyboard input here too. No retry, elevation or event replay.
    if (!ok && !isFusion && !hiddenView && !suspended && !agentLink &&
        (rights & zeph::Input) && op > qint64(ignoreInputThrough) &&
        (action == "down" || action == "wheel" || action == "zoom") &&
        (j["reason"] == "restricted" || j["reason"] == "return-target")) {
      const auto cause = j["reason"].toString();
      if (desktopRefusal != cause) {
        ++viewerGeneration;
        resume = {};
        dataControls.cancelCopy();
        documentCenter.cancelPaste();
        reselectAfterLocal = true;
        desktopRefusal = cause;
        for (auto &[_, agent] : agents)
          configure(*agent);
      }
    }
    if (needsTarget() && !suspended && ok &&
        (reclaimed || (op > qint64(ignoreInputThrough) &&
                       (action == "activate" || action == "down")))) {
      resume = {};
      desktopRefusal.clear();
      if (reclaimed)
        note = isFusion ? "融合视图" : "传统桌面";
      reselectAfterLocal = reselectAfterLink = reselectAfterDesktop = false;
      for (auto &[_, agent] : agents)
        configure(*agent);
    }
    if (ok && isFusion && !suspended && (rights & zeph::Inspect) &&
        !automationPaused && prefs.value("axEnabled").toBool() &&
        op > qint64(ignoreInputThrough) &&
        (action == "up" || action == "key" || action == "text" ||
         action == "wheel" || action == "zoom"))
      localAction("invalidateAX", j["id"].toInt());
    // Hover and focus-loss messages routinely cross a track change. Their
    // rejection says nothing about the current right to control the desktop.
    // Keep every receipt for diagnostics even when it predates a handover.
    if (action == "activate" && activationOp && op == qint64(activationOp))
      confirmActivation(j);
    else if (action == "privacy" && !ok && !privacyFailure.isEmpty())
      note = privacyReason();
    else if (j["reason"] == "layout-changing") {
      if (layoutChanging())
        note = hdIssue();
    } else if (action == "prepareHD" && !ok)
      note = "未能安全调整虚拟屏，已停止迁移。请检查显示器后重新选择高清融合";
    else if (action == "restoreAll" && !ok)
      note = "部分窗口尚未恢复。请等 Windows 完成调整后再点一次标准融合";
    else if (action == "layout" && !ok)
      note = hdIssue().isEmpty() ? QStringLiteral("窗口未移动，请检查虚拟屏和 Windows 本机提示")
                                 : hdIssue();
    else if (!suspended && op > qint64(ignoreInputThrough) &&
             action != "move" && action != "blur" && action != "followFocus") {
      static const auto rejected =
          QStringLiteral("本次操作未执行，请重新选择窗口或等待新画面");
      // Report the first reason for a refused press. Its unpaired release
      // cannot tell the user anything more about the failed operation.
      static const QHash<QString, QString> causes{
          {"modal-owner", "请先处理这个窗口的 Windows 弹窗"},
          {"key-focus", "当前窗口没有键盘焦点，请点击目标窗口后再输入"},
          {"select-after-return", "已交还操作，请重新点击目标"},
          {"return-focus", "Windows 未切换到所选窗口，请先在 Windows 处理前台提示"},
          {"return-target", "无法确认窗口权限，请先选择普通的 Windows 窗口"},
          {"restricted", "仅查看，目标窗口的 Windows 权限较高"},
          {"foreground", "Windows 未切换到目标窗口，点击未发送"},
          {"modifier-focus", "组合点击未发送，请先在 Windows 确认目标窗口"},
          {"source-changed", "Windows 窗口状态已变化，请等待画面更新"},
          {"mapping-changed", "Windows 窗口状态已变化，请等待画面更新"},
          {"hit-unavailable", "无法确认点击位置，请等待窗口更新"},
          {"hit-timeout", "Windows 窗口暂未响应，点击未发送"},
          {"hit-changed", "鼠标下的窗口已变化，请重新选择"},
          {"position", "Windows 指针无法到达该位置"},
          {"button", "Windows 未确认鼠标操作，请先检查窗口状态"}};
      const auto showingCause = [&] {
        return note == activationDenied ||
               std::find(causes.cbegin(), causes.cend(), note) != causes.cend();
      };
      if (!ok && (action == "up" || action == "key") &&
          j["released"].toBool()) {
        // The host already released this exact press as focus changed.
        // Keep the rejected wire event for diagnostics below.
      } else if (!ok) {
        const auto reason = j["reason"].toString();
        if (action == "activate" && reason == "foreground")
          note = activationDenied;
        else if (causes.contains(reason))
          note = causes.value(reason);
        else if (reason == "unpaired-up" && showingCause()) {
          // The corresponding down already showed the more useful reason.
        } else if (action == "activate")
          note = "窗口激活未确认，请重新选择";
        else if (note != "已交还操作，请重新点击目标" &&
                 note != "窗口激活未确认，请重新选择")
          note = rejected;
      } else if (!needsTarget() &&
                 (action == "down" || action == "activate" ||
                  action == "text" || action == "key" || action == "desktopShortcut") &&
                 (note == rejected || showingCause() ||
                  note == "已交还操作，请重新点击目标" ||
                  note == "窗口激活未确认，请重新选择"))
        note = isFusion ? "融合视图" : "传统桌面";
    }
    emit operationFinished(j);
  }
}
bool Viewer::needsSessionPoll() const {
  return busy() || connected() || lobby || recovery || lockReturn ||
         desktopPause || agentLink || pending.op;
}
void Viewer::observeMedia() {
  auto notice = std::make_shared<std::atomic_bool>(false);
  // Video can be coalesced or throttled without suppressing a control wake.
  // Both paths drain the same ordered queue, on the owner thread only.
  auto wake = [owner = QPointer<Viewer>(this), notice] {
    if (notice->exchange(true))
      return;
    QMetaObject::invokeMethod(QCoreApplication::instance(), [owner, notice] {
      if (!owner || owner->mediaNotice != notice || !notice->exchange(false) ||
          !owner->peer || owner->ticking || !owner->timer.isActive() ||
          owner->suspended || owner->hiddenView || owner->desktopPause ||
          owner->onSecureDesktop || owner->prefs.value("quality") == "economy")
        return;
      owner->tick();
    }, Qt::QueuedConnection);
  };
  if (peer->onVideoReady(wake)) {
    mediaNotice = std::move(notice);
    activeMedia.setRemainingTime(1400);
  }
  auto control = std::make_shared<std::atomic_bool>(false);
  controlWakes = peer->onControlReady([owner = QPointer<Viewer>(this), control] {
    if (control->exchange(true))
      return;
    postControlWake([owner, control] {
      if (!owner || owner->controlNotice != control || !control->exchange(false) ||
          !owner->peer || owner->ticking || !owner->timer.isActive() ||
          owner->desktopPause || owner->onSecureDesktop)
        return;
      owner->tick();
    });
  });
  if (controlWakes)
    controlNotice = std::move(control);
}
void Viewer::tick() {
  if (sleeping || ticking)
    return;
  QScopedValueRollback inTick(ticking, true);
  QScopedValueRollback pollStart(pollStartedMs, inputClock());
  // A packet arriving after we start draining needs a new notification.
  if (mediaNotice)
    mediaNotice->store(false);
  if (controlNotice)
    controlNotice->store(false);
  if (lobby && !busy())
    restoreLobby();
  if (lockReturn && (lockReturn->target.deadline.hasExpired() ||
                     lockReturn->review.hasExpired())) {
    if (!canRetryAfterLock()) {
      lockReturn.reset();
      emit changed();
    } else {
      lockReturn->review = QDeadlineTimer(500);
      updateDesktopSeconds();
    }
  }
  if (desktopPause) {
    if (desktopPause->grant.deadline.hasExpired())
      return stopDesktopWait(DesktopStop::Timeout);
    if (desktopPause->review.hasExpired()) {
      if (!canResumeDesktop())
        return stopDesktopWait();
      desktopPause->review = QDeadlineTimer(500);
      updateDesktopSeconds();
    }
  }
  if (!desktopPause)
    checkPulse(inputClock());
  const bool realtime = peer && supportsMedia && !hiddenView && !suspended &&
                        std::any_of(interest.cbegin(), interest.cend(),
                                    [](int level) { return level >= 2; });
  const bool interactive = needsActivity(realtime);
  if (interactive && !presentation)
    presentation = presentationActivity();
  else if (!interactive && presentation)
    presentation.reset();
  // At the device list, discovery and shortcuts already use event sources.
  // Leave a coarse fallback for deferred work, not a 66 Hz session poll.
  const bool idle = !needsSessionPoll();
  // A quiet document can rely on the two inbox notifications. Keep fast
  // polling during interaction, and whenever either observer is absent.
  const bool quiet = controlWakes && mediaNotice && activeMedia.hasExpired() && !onSecureDesktop;
  const bool fast = realtime && !quiet && prefs.value("quality") != "economy";
  const int interval = idle ? 500 : fast ? 4 : 15;
  if (timer.interval() != interval) {
    timer.setTimerType(idle ? Qt::CoarseTimer : Qt::PreciseTimer);
    timer.setInterval(interval);
  }
  if (service && !peer && !lobbyFailures)
    accountTick();
  if (recovery)
    reconnectTick();
  if (!desktopPause)
    automationTick();
  if (!peer)
    return;
  if (!peerKey.isEmpty() && !connected() && pairTimeout.hasExpired()) {
    disconnectHost();
    note = "配对已超时";
    emit changed();
    return;
  }
  bool update = false;
  for (auto &e : service ? service->pump(*peer) : peer->poll()) {
    if (!peer)
      return;
    if (e.kind != zeph::Event::Control)
      update = true;
    if (e.kind == zeph::Event::Fault) {
      if (desktopPause)
        return stopDesktopWait(DesktopStop::Disconnected);
      auto error = QString::fromStdString(e.text);
      if ((error.contains("os error") || error == "connection timed out" ||
           error == "ICE disconnected" || error == "network" ||
           error == "service-unavailable") && retryUnanswered())
        return;
      if ((error.contains("os error") || error.contains("timed out")) &&
          stopUnansweredLan(keyRequest))
        return;
      if (!connected() && !peerKey.isEmpty() && error == "peer closed")
        error = "配对已结束，尚未开始共享";
      if (beginReconnect(error))
        return;
      disconnectHost();
      note = error;
      emit changed();
      return;
    }
    if (e.kind == zeph::Event::Pair &&
        !acceptKey(QString::fromStdString(e.text)))
      return;
    if (e.kind == zeph::Event::Open) {
      observeMedia();
      recordStage("verified");
    }
    if (e.kind == zeph::Event::ServiceStatus)
      accountStatus(e.text);
    if (e.kind == zeph::Event::Interrupted || e.kind == zeph::Event::Rejoined) {
      if (desktopPause)
        return stopDesktopWait(DesktopStop::Disconnected);
      checkPulse(inputClock(), 0, 0, 0, e.kind == zeph::Event::Interrupted);
      continue;
    }
    if (e.kind == zeph::Event::Route) {
      selectedRoute(QString::fromStdString(e.text));
      recordStage("route");
      qInfo() << "ICE" << path;
    }
    if (e.kind == zeph::Event::Control) {
      const auto j =
          QJsonDocument::fromJson(QByteArray::fromStdString(e.text)).object();
      if (!connected() && (nearbyPair || (personalPair && quickPair)) &&
          confirmedPair && !localConfirmation && pairChallenge.isEmpty() &&
          j.size() == 1 && j["type"] == "localConfirmation") {
        localConfirmation = true;
        note = "Windows 已开启每次确认，请在那台电脑上点允许";
        emit changed();
        continue;
      }
      if (!connected() && nearbyPair && !localConfirmation && confirmedPair && j["type"] == "pairOffer") {
        const auto challenge = j["challenge"].toString().toStdString();
        zeph::Bytes32 message{};
        if (service || j.size() != 2 || !pairChallenge.isEmpty() ||
            !zeph::unhex(challenge, message.data(), message.size())) {
          disconnectHost();
          return;
        }
        pairChallenge = QString::fromStdString(challenge);
        note = "输入 Windows 上的六位码，或在 Windows 点允许";
        emit showWorkspace(0);
        emit changed();
        continue;
      }
      if (!connected() && nearbyPair && awaitingReceipt && j["type"] == "pairReceipt") {
        if (j.size() != 2 || !pairCode.confirmed(j["proof"].toString().toStdString())) {
          disconnectHost();
          note = "配对验证失败，请重新连接";
          emit changed();
          return;
        }
        awaitingReceipt = false;
        pairVerified = true;
        note = "配对成功，正在连接";
        emit changed();
        continue;
      }
      if (confirmedPair && !peerKey.isEmpty() && j.size() == 1 &&
          j["type"] == "handoffToUser") {
        // Pre-login / lock-screen SYSTEM helper finished unlocking Windows and
        // is handing control over to the user's ZephpaneHost session.
        const auto viewPref = requestedView.isEmpty()
            ? (settings.value("startFusion", false).toBool() ? QStringLiteral("standard")
                                                             : QStringLiteral("desktop"))
            : requestedView;
        const auto expectedRights =
            service ? (trustScope & service->ceiling()) : trustScope;
        Reconnect attempt{trustRecord(), peerKey, keyHint,
                          pairAlias.isEmpty() ? device : pairAlias,
                          accountDomain, expectedBinding, viewPref, trustScope,
                          expectedRights, trustSince, trustDays, false,
                          personalPair};
        attempt.afterDesktop = true;
        attempt.delay = QDeadlineTimer(1200);
        attempt.deadline = QDeadlineTimer(35000);
        if (queueReconnect(std::move(attempt))) {
          note = "Windows 已解锁，正在进入桌面…";
          emit changed();
          return;
        }
        disconnectHost();
        note = "Windows 已解锁，请重新连接";
        emit changed();
        return;
      }
      if (confirmedPair && !peerKey.isEmpty() && j["type"] == "desktopLocked") {
        if (j.size() == 1)
          return offerLockReturn();
        return stopDesktopWait(DesktopStop::Unavailable);
      }
      if (confirmedPair && !peerKey.isEmpty() && j.size() == 1 &&
          j["type"] == "desktopUnavailable") {
        if (!connected())
          return desktopStartUnavailable();
        return stopDesktopWait(DesktopStop::Unavailable);
      }
      if (desktopPause && j.size() == 1 && j["type"] == "desktopTimeout")
        return stopDesktopWait(DesktopStop::Timeout);
      if (personalPair && trusted() && j.size() == 1 && j["type"] == "trustChanged") {
        disconnectHost();
        note = "Windows 已更改这台 Mac 的权限，重新连接后生效";
        emit changed();
        return;
      }
      if (!peerKey.isEmpty() && j.size() == 1 &&
          ((!connected() && j["type"] == "pairRequired") ||
           (trusted() && j["type"] == "trustInvalid"))) {
        expiredPair();
        return;
      }
      if (!confirmedPair) {
        disconnectHost();
        note = "设备验证失败";
        emit changed();
        return;
      }
      if (!connected() && !peerKey.isEmpty() && j.size() == 1 &&
          (j["type"] == "consentExpired" || j["type"] == "consentDenied")) {
        disconnectHost();
        note = j["type"] == "consentExpired" ? "Windows 端确认超时"
                                             : "Windows 端已拒绝连接";
        emit changed();
        return;
      }
      if (j["type"] != "pointer" && j["type"] != "pulse" &&
          !(j["type"] == "ack" && j["action"] == "move"))
        update = true;
      receive(j, e.arrivalMs);
    }
  }
  if (!peer)
    return;
  if (desktopPause) {
    (void)peer->frames(); // Discard decoded frames still in flight.
    return;
  }
  // Drain explicit stop, revocation and resumed probes first. An open
  // data channel alone cannot prove a responsive Windows control loop.
  if (personalPair && viewerPulse.waiting() && beginReconnect({}, inputClock()))
    return;
  if (!peer)
    return;
  receiveFrames(peer->frames());
  // Process input, control and video first. The thumbnail stream is optional,
  // with a bounded amount of image decoding per event-loop turn.
  if (peer && connected() && !onSecureDesktop && !hiddenView) {
    auto &art = peer->port(zeph::Stream::Artwork);
    for (int i = 0; i < 6; ++i) {
      auto data = art.take();
      if (data.empty())
        break;
      auto json = QByteArray::fromRawData(reinterpret_cast<const char *>(data.data()),
                                          qsizetype(data.size()));
      catalogArtwork(QJsonDocument::fromJson(json).object());
    }
  }
  if (resume.id && resume.deadline.hasExpired()) {
    // A retired or stalled target cannot leave an indefinite "updating"
    // badge. Keep the regular manual selection requirement in that case.
    resume = {};
    for (auto &[_, a] : agents)
      configure(*a);
    update = true;
  }
  mediaTick();
  if (fusionIntent && fusionIntent->expires.hasExpired()) stopPendingOpen(true);
  if (catalogDirty) {
    scheduling = true;
    catalogDirty = false;
    soundCenter.catalog(sources, apps);
    emit catalogChanged();
    activateLibraryRequest();
  } else if (!libraryRequest.app.isEmpty() && libraryRequest.expires.hasExpired()) {
    cancelLibraryLaunch();
    emit libraryUnavailable();
  } else if (libraryRequest.windowGrace && libraryRequest.windowGrace->hasExpired() && isFusion) {
    activateLibraryRequest();
  }
  if (scheduling)
    autoLayout();
  if (!work.name.isEmpty())
    workspaceTick();
  if (update)
    emit changed();
}
