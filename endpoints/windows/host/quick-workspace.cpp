#include "quick-workspace.h"
#include "../../ui/ServiceFields.h"
#include "build-id.h"
#include "service.h"
#include <utility>
#include "quick-tray.h"
#include "managed-session.h"
#include "session-recovery.h"
#include "trust-store.h"
#include <QClipboard>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QUrl>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlError>
#include <QScreen>
#include <QTemporaryDir>
#include <QTime>
#include <QThread>
#include <QProcess>
#include <QDir>
#include <QScopeGuard>
#include <QWinEventNotifier>
#include <shlobj.h>
#include <shellapi.h>
#include <QDateTime>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>
#include <QUuid>
#include <chrono>
#include <iostream>
#include <winrt/base.h>

using namespace std::chrono_literals;
using Stage = Workspace::Stage;

static QString peerGroupKey(const std::string &key, bool hosted) {
  auto domain = hosted ? QByteArray("account/") : QByteArray("lan/");
  return "peer-" + QString::fromLatin1(QCryptographicHash::hash(
      domain + QByteArray::fromStdString(key), QCryptographicHash::Sha256).toHex());
}

HostWorkspaceModel::HostWorkspaceModel(Workspace &w, std::function<int()> start,
                                       QuickScope::Scan provider,
                                       std::function<std::wstring()> address)
    : home(w), appScope(w, std::move(provider)), account(w),
      run(std::move(start)), endpoint(std::move(address)) {
  home.unified = true;
  groupBook.bindHost(home.isolated);
  releases.configure([this] { return account.serviceProfile(); },
                     QGuiApplication::platformName() != "offscreen" && !home.isolated);
  releases.access = [this] {
    const auto *session = account.activeSession();
    // During a live account session the worker owns the client. Reuse a
    // stable snapshot of its download-only capability from the UI handoff.
    if (!session) session = home.account.get();
    return session ? session->releasePass() : nullptr;
  };
  releases.mayInstall = [this] {
    return !exiting && (!busy() || idleStandby() || retrying() ||
        (stage == Stage::Sharing && !home.cancel && !viewOnly()));
  };
  releases.allowRequestedDownload = [this] {
    return task.valid() && !exiting && !home.cancel && !home.grantRevoked && !home.agentSharing &&
           home.stage == Stage::Sharing && home.access == ShareAccess::Control;
  };
  releases.peer = [this] {
    std::lock_guard lock(home.versionMutex);
    return qMakePair(stage == Stage::Sharing ? QString::fromStdString(home.peerBuild) : QString(), false);
  };
  releases.peerRange = [this] {
    std::lock_guard lock(home.versionMutex);
    return stage == Stage::Sharing ? ReleaseCenter::ProtocolRange{home.peerProtocolMin, home.peerProtocolMax}
                                   : ReleaseCenter::ProtocolRange{};
  };
  connect(this, &HostWorkspaceModel::activityChanged, &releases, &ReleaseCenter::refreshPeer);
  connect(&account, &QuickAccount::changed, &releases, &ReleaseCenter::profileChanged);
  connect(&releases, &ReleaseCenter::present, this, [this] {
    if (tray) tray->reveal();
  });
  connect(&releases, &ReleaseCenter::changed, this, [this] {
    // The tray can reveal a previously hidden window during a live session.
    if (window && window->isVisible()) window->requestUpdate();
    if (stage != Stage::Sharing || home.cancel || home.grantRevoked || viewOnly()) return;
    const auto [step, percent] = releases.outgoingStatus();
    const auto pace = releases.downloadPace();
    std::lock_guard lock(home.versionMutex);
    if (!home.releaseOp || !home.releaseOffer.empty() || home.releaseStep == "dismissed" ||
        home.releaseStep == "wizard" || home.releaseStep == "busy") return;
    home.releaseStep = step.toStdString();
    home.releasePercent = percent;
    home.releaseSpeed = pace.bytesPerSecond;
    home.releaseSecondsLeft = pace.secondsLeft;
    home.releaseResuming = pace.resuming;
  });
  connect(this, &HostWorkspaceModel::settingsChanged, this,
          &HostWorkspaceModel::updateRecovery);
  connect(this, &HostWorkspaceModel::activityChanged, this,
          &HostWorkspaceModel::updateRecovery);
  connect(&account, &QuickAccount::rosterChanged, this,
          &HostWorkspaceModel::activityChanged);
  connect(&account, &QuickAccount::changed, this, [this] {
    Q_EMIT activityChanged();
    if (account.active() && !account.waiting() &&
        account.status().contains("incomingKey") && tray)
      tray->reveal();
  });
  account.canAccept = [this] { return accountSlot(); };
  connect(&account, &QuickAccount::verified, this, [this] {
    auto login = account.takeVerified();
    if (!login || !accountSlot())
      return;
    retry.stop();
    if (task.valid()) {
      // Joining the waiting LAN worker is the hand-off barrier. Login alone
      // never touches its session data or stops the discovery socket.
      pendingAccount = std::move(login);
      rebind = true;
      home.pairingUntil = 0;
      announceTimer.stop();
      home.cancel = true;
      return;
    }
    home.account = std::move(login);
    home.address = L"selfhost";
    if (!this->start())
      arm();
  });
  connect(&appScope, &QuickScope::finished, this, [this](bool saved) {
    refresh();
    if (saved)
      Q_EMIT notice("saved");
  });
  // The device list can stay open after standby is paused. Check the wall
  // clock independently of the media worker, without reopening the trust
  // store on each tick or invalidating a review of an unchanged grant.
  agentTimer.setInterval(750);
  connect(&agentTimer, &QTimer::timeout, this, &HostWorkspaceModel::refreshAgentStatus);
  agentTimer.start();
  expiryTimer.setInterval(1000);
  connect(&expiryTimer, &QTimer::timeout, this, [this] {
    if (zeph::utcSeconds() >= earliestExpiry)
      loadDevices();
  });
  interruptionExpiry.setSingleShot(true);
  connect(&interruptionExpiry, &QTimer::timeout, this,
          &HostWorkspaceModel::dismissInterruption);
  if (home.recovered)
    reportInterruption(true);
  recoveryCheck.setInterval(2000);
  connect(&recoveryCheck, &QTimer::timeout, this, &HostWorkspaceModel::updateRecovery);
  poll.setInterval(90);
  announceTimer.setInterval(1300);
  retry.setSingleShot(true);
  connect(&retry, &QTimer::timeout, this, [this] {
    arm();
    if (!busy())
      Q_EMIT activityChanged();
  });
  connect(this, &HostWorkspaceModel::activityChanged, this,
          &HostWorkspaceModel::updateTray, Qt::QueuedConnection);
  connect(this, &HostWorkspaceModel::settingsChanged, this,
          &HostWorkspaceModel::updateTray, Qt::QueuedConnection);
  connect(&poll, &QTimer::timeout, this, &HostWorkspaceModel::tick);
  connect(&announceTimer, &QTimer::timeout, this,
          &HostWorkspaceModel::broadcast);
  refresh();
}
HostWorkspaceModel::~HostWorkspaceModel() {
  recovery.reset();
  retry.stop();
  announceTimer.stop();
  poll.stop();
  if (busy()) {
    home.cancel = true;
    task.wait();
  }
}
// The installed workbench does the same opt-in as the Devices page. The
// installer neither edits the user's protected preferences nor starts a
// second copy of the host. The marker is machine-owned, short-lived and
// read only at startup of the matching managed build.
bool HostWorkspaceModel::finishSetup() {
  if (home.managedLease.empty() || home.isolated)
    return false;
  DWORD session{};
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) || !session)
    return false;
  auto read = [expected = build(), session](bool *requested) -> QString {
    QSettings setup("HKEY_LOCAL_MACHINE\\SOFTWARE\\ZephpaneSetup", QSettings::NativeFormat);
    auto id = setup.value("Id").toString();
    const auto elapsed = QDateTime::currentSecsSinceEpoch() - setup.value("Created").toLongLong();
    if (setup.value("Session").toUInt() != session || setup.value("Build").toString() != expected ||
        elapsed < 0 || elapsed > 600 ||
        !QRegularExpression("\\A[a-f0-9]{32}\\z").match(id).hasMatch())
      return {};
    *requested = setup.value("Choice").toInt() == 1;
    return id;
  };
  bool requested{};
  const auto id = read(&requested);
  if (id.isEmpty())
    return false;
  if (home.prefs.standby && !ready(false)) {
    hold = true;
    Q_EMIT notice("settings");
    return true;
  }
  const auto name = ("Local\\Zephpane.Setup." + id).toStdWString();
  SetLastError(ERROR_SUCCESS);
  winrt::handle event(CreateEventW(nullptr, FALSE, TRUE, name.c_str()));
  if (!event || GetLastError() == ERROR_ALREADY_EXISTS)
    return true;
  auto receipt = std::make_shared<winrt::handle>(std::move(event));
  auto poll = new QTimer(this);
  poll->setInterval(320);
  connect(poll, &QTimer::timeout, this, [this, poll, id, read, receipt] {
    bool allow{};
    if (exiting || read(&allow) != id) {
      poll->stop();
      poll->deleteLater();
      return;
    }
    if (!allow)
      return;
    poll->stop();
    poll->deleteLater();
    if (home.prefs.standby || allowRemote(true))
      SetEvent(receipt->get());
    if (tray)
      tray->reveal();
  });
  poll->start();
  return true;
}
void HostWorkspaceModel::initializeDesktop(bool fromLogin) {
  if (!window || !run || launched)
    return;
  launched = true;
  if (home.recovered) {
    // A repeating fault must never turn into a relaunch loop.
    recoveryDelayed = true;
    QTimer::singleShot(180000, this, [this] {
      recoveryDelayed = false;
      updateRecovery();
    });
    QTimer::singleShot(0, this, [this] { Q_EMIT notice("recovered"); });
  }
  if (QGuiApplication::platformName() == "windows") {
    tray = std::make_unique<HostTray>(window, [this](HostTray::Command cmd) {
      switch (cmd) {
      case HostTray::Show: tray->reveal(); break;
      case HostTray::Pause: pause(stage != Stage::Paused); break;
      case HostTray::Stop: stop(); break;
      case HostTray::Enable:
        if (!allowRemote(true))
          tray->reveal();
        break;
      case HostTray::Add:
      case HostTray::Check:
        tray->reveal();
        if (window && !exiting && incoming.isEmpty())
          QMetaObject::invokeMethod(window.data(), cmd == HostTray::Add ? "trayAdd" : "trayCheck");
        break;
      case HostTray::Exit:
        if (home.managedLease.empty()) {
          quit();
        } else if (!exiting && window) {
          tray->reveal();
          QMetaObject::invokeMethod(window.data(), "requestQuit");
        }
        break;
      }
    });
    refresh();
    const bool installing = finishSetup();
    if (fromLogin && !installing && home.prefs.closeToTray && tray->available() &&
        ((home.prefs.standby && canListen()) || account.automatic()))
      window->hide();
  }
  // Signing in restores an identity, not consent to remote access.
  if (account.automatic() && settingsCurrent())
    account.startSaved(true);
  arm();
}
void HostWorkspaceModel::reportInterruption(bool restarted) {
  // One local hint only, never serialized or sent to the other computer.
  // The time is the local observation time, not the time of a crash.
  interruption = {{"time", QTime::currentTime().toString("HH:mm")},
                  {"restarted", restarted}};
  if (restarted && SessionRecovery::crash(home.previousExit)) {
    interruption.insert("code", "0x" + QString::number(home.previousExit, 16).toUpper());
  }
  interruptionExpiry.start(30 * 60 * 1000);
  Q_EMIT interruptionChanged();
}
void HostWorkspaceModel::dismissInterruption() {
  if (interruption.isEmpty())
    return;
  interruptionExpiry.stop();
  interruption.clear();
  Q_EMIT interruptionChanged();
}
QString HostWorkspaceModel::recoveryStatus() const {
  if (!home.prefs.recoverCrash)
    return "off";
  if (recoveryDelayed)
    return "cooldown";
  if (serviceRecovery)
    return "managed";
  if (recovery && recovery->active())
    return "armed";
  return recoveryIssue ? "failed" : "idle";
}
void HostWorkspaceModel::updateRecovery() {
  // Only a visible, configured workspace can arm the local helper. It
  // never signs in, requests pairing or carries a permission into a new run.
  const bool enabled = !exiting && launched && tray && run && !home.folder &&
                       home.prefs.recoverCrash && !recoveryDelayed &&
                       ((home.prefs.standby && canListen()) || account.automatic());
  if (!home.managedLease.empty()) {
    // One supervisor only. Do not arm the portable crash helper alongside
    // the service or spawn a replacement after service shutdown.
    const bool armed = zeph::managed::recover(home.managedLease, enabled);
    serviceRecovery = enabled && armed;
    recoveryIssue = enabled && !armed;
  } else if (!enabled) {
    recoveryCheck.stop();
    recovery.reset();
    recoveryIssue = false;
  } else if (!recoveryIssue) {
    if (!recovery) {
      recovery = std::make_unique<SessionRecovery>();
      if (recovery->arm(home.isolated ? home.state : std::filesystem::path{}))
        recoveryCheck.start();
    }
    // Surface an unexpected helper exit without trying to respawn it on
    // every status change. Turning the option off and on allows a retry.
    if (!recovery->active()) {
      recoveryCheck.stop();
      recoveryIssue = true;
      Q_EMIT notice("recoveryError");
    }
  }
  const auto current = recoveryStatus();
  if (lastRecoveryStatus != current) {
    lastRecoveryStatus = current;
    Q_EMIT recoveryChanged();
  }
}
bool HostWorkspaceModel::toTray() {
  // Automatic callers check closeToTray. An explicit hide is one-time.
  if (!tray || !tray->available() || !window ||
      !incoming.isEmpty() || exiting)
    return false;
  window->hide();
  return true;
}
void HostWorkspaceModel::quit() {
  exiting = true;
  recovery.reset();
  if (!home.managedLease.empty())
    zeph::managed::recover(home.managedLease, false);
  retry.stop();
  // A signed-in lobby has no media worker. Leave it before Qt sends
  // close events or the QML close handler will still see an occupied
  // window and veto the quit. Explicit quit keeps the user's login choice.
  if (busy() || account.active())
    stop();
  if (!busy())
    QCoreApplication::quit();
}
void HostWorkspaceModel::updateTray() {
  if (!tray || !window)
    return;
  const auto tr = home.prefs.tr;
  auto label = [tr](const wchar_t *a, const wchar_t *b, const wchar_t *c) {
    return QString::fromWCharArray(tr(a, b, c));
  };
  const bool sharing = stage == Stage::Sharing || stage == Stage::Local ||
                       stage == Stage::Link || stage == Stage::Paused ||
                       stage == Stage::DesktopAway;
  tray->update(window->property("stateText").toString(),
               {label(L"打开 Zephpane", L"開啟 Zephpane", L"Open Zephpane"),
                stage == Stage::Paused
                    ? label(L"恢复操作", L"恢復操作", L"Resume input")
                    : label(L"暂停操作", L"暫停操作", L"Pause input"),
                sharing ? label(L"停止共享并暂停接入", L"停止分享並暫停接入",
                                L"End and suspend access")
                        : label(L"停止接入", L"停止接入", L"Stop accepting"),
                label(L"退出 Zephpane", L"結束 Zephpane", L"Quit Zephpane"),
                label(L"允许本机被控", L"允許控制本機", L"Allow remote access"),
                label(L"添加设备…", L"加入裝置…", L"Add device…"),
                label(L"连接体检", L"連線檢查", L"Connection check")},
               busy() || home.prefs.standby, sharing && stage != Stage::DesktopAway &&
                                               access == ShareAccess::Control,
               !busy() || (idleStandby() && !adding()), stage == Stage::Paused);
}
QVariantMap HostWorkspaceModel::standbyGrants() const {
  // Count valid routes independently. A LAN grant is never an account grant.
  const auto now = zeph::utcSeconds();
  int control = 0, watch = 0;
  if (home.prefs.standby && !hold && !config.value("trustFailed").toBool() &&
      (!busy() || idleStandby() || retrying())) {
    for (const auto &row : deviceChoices) {
      const zeph::LocalGrant grant{row.rights, row.since, row.days, row.options};
      if (!grant.valid(now) ||
          (row.account ? !account.listedForDisplay(row.key) : !idleStandby()))
        continue;
      if (row.rights & zeph::Input)
        ++control;
      else
        ++watch;
    }
  }
  return {{"control", control}, {"watch", watch}};
}
bool HostWorkspaceModel::resumable() const {
  const auto now = zeph::utcSeconds();
  for (const auto &row : deviceChoices)
    if (!row.account && zeph::LocalGrant::current(row.since, row.days, now))
      return true;
  return false;
}
bool HostWorkspaceModel::canListen() const {
  return !config.value("trustFailed").toBool() && (home.prefs.nearby || resumable());
}
void HostWorkspaceModel::retryAfter(int ms) {
  retry.start(ms);
  Q_EMIT activityChanged();
}
void HostWorkspaceModel::arm() {
  if (!run || exiting || hold || !home.prefs.standby || busy() || pendingAccount)
    return;
  if (dialog || appScope.active()) {
    retryAfter(2000);
    return;
  }
  if (!settingsCurrent() || !home.prefs.standby)
    return;
  home.folder = {}; // A one-shot folder never becomes the standby destination.
  refresh();
  if (!canListen())
    return;
  const auto local = endpoint();
  if (local.empty()) {
    retryAfter(5000);
    return;
  }
  home.trustedOnly = true;
  home.address = local;
  nextCheck = GetTickCount64() + 5000;
  if (!start()) {
    home.trustedOnly = false;
    retryAfter(5000);
  }
}
bool HostWorkspaceModel::ready(bool enabled) {
  if (!enabled && standby()) {
    stop();
    return true;
  }
  if (!run || busy() || (enabled && !canListen()))
    return false;
  auto options = home.prefs;
  options.standby = enabled;
  if (!persist(std::move(options)))
    return false;
  hold = !enabled;
  retry.stop();
  if (enabled)
    arm();
  Q_EMIT activityChanged();
  return true;
}
bool HostWorkspaceModel::allowRemote(bool enabled) {
  if (exiting || !run)
    return false;
  if (!enabled) {
    stop();
    return !home.prefs.standby || (busy() && home.cancel);
  }
  if (busy() || dialog || appScope.active() || !settingsCurrent() ||
      config.value("trustFailed").toBool())
    return false;
  auto options = home.prefs;
  options.nearby = options.standby = true;
  if (!persist(std::move(options)))
    return false;
  hold = false;
  arm();
  return home.prefs.standby;
}
void HostWorkspaceModel::showServer() {
  if (!exiting && (account.active() || openServer()))
    Q_EMIT serverFormReady();
}
QString HostWorkspaceModel::build() const { return QString::fromLatin1(zeph::buildId()); }
QString HostWorkspaceModel::localName() const {
  auto name = QSysInfo::machineHostName().trimmed();
  if (name.endsWith(QStringLiteral(".local"), Qt::CaseInsensitive))
    name.chop(6);
  return name.isEmpty() ? QStringLiteral("Windows") : name;
}
void HostWorkspaceModel::cleanOldVersions() {
  if (home.managedLease.empty() || home.isolated || cleanup == "running")
    return;
  // No path, command, or version can be supplied by the UI or the peer.
  // Only the installer's own script may choose and validate old versions.
  cleanup = "failed";
  auto report = qScopeGuard([this] { Q_EMIT cleanupChanged(); });
  PWSTR folder{};
  if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &folder)))
    return;
  auto base = std::filesystem::path(folder) / L"Zephpane";
  CoTaskMemFree(folder);
  const auto installed = base / L"versions" / build().toStdWString() / L"ZephpaneHost.exe";
  auto actual = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
  if (_wcsicmp(installed.c_str(), actual.c_str()) != 0)
    return;
  auto script = base / L"Manage-ZephpaneService.ps1";
  const auto flags = GetFileAttributesW(script.c_str());
  if (flags == INVALID_FILE_ATTRIBUTES || flags & (FILE_ATTRIBUTE_REPARSE_POINT |
                                                   FILE_ATTRIBUTE_DIRECTORY) ||
      (GetFileAttributesW(base.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT))
    return;
  wchar_t system[MAX_PATH]{};
  const auto length = GetSystemDirectoryW(system, MAX_PATH);
  if (!length || length >= MAX_PATH)
    return;
  const auto shell = std::filesystem::path(system) / L"WindowsPowerShell" / L"v1.0" /
                     L"powershell.exe";
  const auto args = L"-NoLogo -NoProfile -NonInteractive -File \"" + script.wstring() +
                    L"\" -Action Cleanup -Apply";
  SHELLEXECUTEINFOW op{sizeof(op)};
  op.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
  op.hwnd = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
  op.lpVerb = L"runas";
  op.lpFile = shell.c_str();
  op.lpParameters = args.c_str();
  op.lpDirectory = system;
  op.nShow = SW_HIDE;
  if (!ShellExecuteExW(&op) || !op.hProcess) {
    if (GetLastError() == ERROR_CANCELLED)
      cleanup = "cancelled";
    return;
  }
  cleanup = "running";
  auto process = std::make_shared<winrt::handle>(op.hProcess);
  auto *done = new QWinEventNotifier(op.hProcess, this);
  connect(done, &QWinEventNotifier::activated, this, [this, done, process] {
    done->setEnabled(false);
    done->deleteLater();
    DWORD code{};
    cleanup = GetExitCodeProcess(process->get(), &code) && code == 0 ? "done" : "failed";
    Q_EMIT cleanupChanged();
  });
}
bool HostWorkspaceModel::showServices() {
  wchar_t path[MAX_PATH]{};
  auto n = GetSystemDirectoryW(path, MAX_PATH);
  if (n && n < MAX_PATH) {
    auto base = QString::fromWCharArray(path, n);
    return QProcess::startDetached(base + "/mmc.exe", {base + "/services.msc"}, base);
  }
  return false;
}
void HostWorkspaceModel::checkConnection() {
  QVariantMap data{{"nearby", announcing()}, {"access", home.prefs.standby},
                   {"accountOnline", account.status().value("state") == "online"},
                   {"live", access != ShareAccess::Idle}};
  {
    std::lock_guard lock(home.versionMutex);
    data["peerBuild"] = QString::fromStdString(home.peerBuild);
    data["protocol"] = home.peerProtocol;
  }
  diagnostic.begin(account.serviceProfile(), data);
}
bool HostWorkspaceModel::contrast() const {
  HIGHCONTRASTW hc{sizeof(HIGHCONTRASTW)};
  return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
         (hc.dwFlags & HCF_HIGHCONTRASTON);
}
bool HostWorkspaceModel::reduceMotion() const {
  BOOL animations = TRUE;
  return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0) &&
         !animations;
}
QString HostWorkspaceModel::phase() const {
  if (retrying())
    return "retrying";
  if (busy() && home.cancel)
    return "stopping";
  switch (stage) {
  case Stage::Connecting:
    return "connecting";
  case Stage::Waiting:
    return home.address.starts_with(L"dial@") ? "connecting" : "waiting";
  case Stage::Verify:
    return "verify";
  case Stage::Sharing:
    return "sharing";
  case Stage::Local:
    return "local";
  case Stage::Link:
    return "link";
  case Stage::Paused:
    return "paused";
  case Stage::DesktopAway:
    return "desktopAway";
  default:
    return "idle";
  }
}
QRect HostWorkspaceModel::initialBounds(QRect work, QSize size, QSize minimum) {
  // Qt screen coordinates throughout. Leave room for the native title bar
  // and taskbar even if the workspace can only fit at its minimum size.
  const auto fit = size.boundedTo(work.size() - QSize(32, 64)).expandedTo(minimum);
  return QRect(work.x() + qMax(0, (work.width() - fit.width()) / 2),
               work.y() + qMax(36, (work.height() - fit.height()) / 2),
               fit.width(), fit.height());
}
bool HostWorkspaceModel::load(QQmlApplicationEngine &engine) {
  engine.setInitialProperties({{"session", QVariant::fromValue(this)}});
  engine.load(QUrl("qrc:/ui/HostWindow.qml"));
  if (engine.rootObjects().isEmpty())
    return false;
  window = qobject_cast<QWindow *>(engine.rootObjects().first());
  if (!window)
    return false;
  // After a crash or an unattended launch the last active display may be a
  // virtual fusion target. Keep local controls on the primary work area on
  // first show. A user's later window moves remain untouched.
  if (QGuiApplication::platformName() == "windows") {
    connect(window, &QWindow::activeChanged, this, [this] {
      if (window && window->isActive()) checkNetwork();
    });
    if (auto *screen = QGuiApplication::primaryScreen()) {
      window->setScreen(screen);
      const auto work = screen->availableGeometry();
      if (work.isValid())
        window->setGeometry(initialBounds(work, window->size(), window->minimumSize()));
    }
  }
  window->show();
  return true;
}
void HostWorkspaceModel::checkNetwork() {
  if (home.isolated || profiling || !window || !window->isActive() ||
      QGuiApplication::platformName() != "windows")
    return;
  const auto address = endpoint();
  profiling = true;
  auto result = std::make_shared<bool>();
  auto *worker = QThread::create([address, result] {
    *result = Workspace::publicNetwork(address);
  });
  connect(worker, &QThread::finished, this, [this, address, result] {
    profiling = false;
    if (address != endpoint()) {
      checkNetwork();
      return;
    }
    if (publicProfile != *result) {
      publicProfile = *result;
      Q_EMIT settingsChanged();
    }
  });
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  worker->start();
}
void HostWorkspaceModel::refresh() {
  if ((!idleAccess() && busy()) || dialog || appScope.active())
    return;
  checkNetwork();
  auto &p = home.prefs;
  appearance = {{"language", p.tr.value == 2   ? "en"
                             : p.tr.value == 1 ? "zh-Hant"
                                               : "zh-Hans"},
                {"theme", QString::fromStdWString(p.theme)},
                {"listMode", p.dense},
                {"deviceGrid", p.deviceGrid},
                {"contrast", p.contrast},
                {"reduceMotion", p.reducedMotion},
                {"opaque", p.opaque},
                {"compact", p.compact},
                {"accent", QString::fromStdWString(p.accent)},
                {"useSystemAccent", p.systemAccent}};
  config = {{"mac", QString::fromStdWString(p.mac)},
            {"closeToTray", p.closeToTray},
            {"hideOnShare", p.hideOnShare},
            {"tray", tray && tray->available()},
            {"standby", p.standby}, {"nearby", p.nearby},
            {"confirmEach", p.confirmEach}, {"allowPrivacy", p.allowPrivacy},
            {"recoverCrash", p.recoverCrash},
            {"managed", !home.managedLease.empty()},
            {"canLogin", home.managedLease.empty() && !home.isolated && tray != nullptr},
            {"login", home.managedLease.empty() && !home.isolated && tray && HostTray::atLogin()},
            {"address", QString::fromStdWString(endpoint())},
            {"delay", int(p.delay / 1000)},
            {"folderSelected", bool(home.folder)},
            {"hidden", int(p.hide.size())},
            {"noLaunch", int(p.noLaunch.size())},
            {"inspect", int(p.agentAllow.size())},
            {"screenshots", int(p.agentCapture.size())}};
  loadDevices();
}
void HostWorkspaceModel::loadDevices() {
  expiryTimer.stop();
  earliestExpiry = 0;
  rows.clear();
  deviceChoices.clear();
  config.remove("trustFailed");
  try {
    const auto now = zeph::utcSeconds();
    for (auto domain : {TrustDomain::Lan, TrustDomain::Account}) {
      const auto trusts = [this, domain] {
        std::lock_guard guard(home.trustMutex);
        return loadTrust(home.state, domain);
      }();
      const bool hosted = domain == TrustDomain::Account;
      for (const auto &[key, grant] : trusts.entries) {
        const int days = grant.remainingDays(now);
        const auto until = grant.validUntil(now);
        if (until > 0 && (!earliestExpiry || until < earliestExpiry))
          earliestExpiry = until;
        const auto ticket = QUuid::createUuid().toString(QUuid::WithoutBraces);
        deviceChoices.insert(ticket, SavedDevice{key, grant.rights, grant.since,
                                                 grant.days, hosted, grant.options});
        rows.push_back(QVariantMap{
            {"ticket", ticket}, {"account", hosted}, {"groupKey", peerGroupKey(key, hosted)},
            {"last", qint64(grant.since)},
            {"personal", grant.personal()}, {"agentAllowed", grant.agentEnabled()},
            {"options", grant.options},
            {"name", "Mac  ·  " + QString::fromStdString(key.substr(0, 16)) +
                         QStringLiteral("…") + QString::fromStdString(key.substr(58))},
            {"days", days}, {"validUntil", qint64(until)},
            {"grants", days ? grant.rights : 0u}});
      }
    }
  } catch (...) {
    rows.clear();
    deviceChoices.clear();
    config["trustFailed"] = true;
    earliestExpiry = 0;
  }
  if (earliestExpiry)
    expiryTimer.start();
  Q_EMIT settingsChanged();
  Q_EMIT activityChanged();
}
bool HostWorkspaceModel::settingsCurrent() {
  // An old window must not restore revoked access when changing an
  // unrelated option, or start sharing with an obsolete local policy.
  try {
    if (!home.reloadIfChanged())
      return true;
    refresh();
    Q_EMIT notice("conflict");
  } catch (...) {
    Q_EMIT notice("settings");
  }
  return false;
}
bool HostWorkspaceModel::persist(HostOptions options) {
  if ((!idleAccess() && busy()) || dialog || appScope.active() || !settingsCurrent())
    return false;
  try {
    if (options.store(home.state)) {
      home.prefs = std::move(options);
      home.saved();
      refresh();
      return true;
    }
  } catch (...) {
  }
  Q_EMIT notice("settings");
  return false;
}
bool HostWorkspaceModel::setPreference(const QString &key,
                                       const QVariant &value) {
  if (key == "muteRemote" && busy() && !idleAccess()) {
    home.muteRemote = value.toBool(); // Active-session override only.
    Q_EMIT activityChanged();
    return true;
  }
  // The worker owns a snapshot of other options, but checks the atomic
  // local-approval lock again at the authenticated request boundary.
  const bool presentation = key == "login" || key == "recoverCrash" || key == "hideOnShare" ||
                            key == "closeToTray" || key == "theme" || key == "language" ||
                            key == "contrast" || key == "reduceMotion" || key == "opaque" ||
                            key == "useSystemAccent" || key == "accent" ||
                            key == "listMode" || key == "deviceGrid" ||
                            key == "compact" || key == "confirmEach" || key == "allowPrivacy" ||
                            key == "muteRemote";
  if (!editable() && !(idleAccess() && presentation))
    return false;
  auto options = home.prefs;
  const auto text = value.toString();
  if (key == "theme" && (text == "light" || text == "dark" || text == "system"))
    options.theme = text.toStdWString();
  else if (key == "language" &&
           (text == "zh-Hans" || text == "zh-Hant" || text == "en"))
    options.tr.value = text == "en" ? 2 : text == "zh-Hant" ? 1 : 0;
  else if (key == "delay" && value.toInt() >= 1 && value.toInt() <= 30)
    options.delay = unsigned(value.toInt()) * 1000;
  else if (key == "allowPrivacy" && value.metaType().id() == QMetaType::Bool)
    options.allowPrivacy = value.toBool();
  else if (key == "muteRemote")
    options.muteRemote = value.toBool();
  else if (key == "accent" && HostOptions::validAccent(text.toStdWString()))
    options.accent = text.toStdWString();
  else if (key == "useSystemAccent")
    options.systemAccent = value.toBool();
  else if (key == "contrast")
    options.contrast = value.toBool();
  else if (key == "reduceMotion")
    options.reducedMotion = value.toBool();
  else if (key == "opaque")
    options.opaque = value.toBool();
  else if (key == "compact")
    options.compact = value.toBool();
  else if (key == "listMode")
    options.dense = value.toBool();
  else if (key == "deviceGrid")
    options.deviceGrid = value.toBool();
  else if (key == "confirmEach" && value.metaType().id() == QMetaType::Bool)
    options.confirmEach = value.toBool();
  else if (key == "recoverCrash")
    options.recoverCrash = value.toBool();
  else if (key == "closeToTray")
    options.closeToTray = value.toBool();
  else if (key == "hideOnShare")
    options.hideOnShare = value.toBool();
  else if (key == "login" && home.managedLease.empty() && !home.isolated && tray) {
    if (!HostTray::setAtLogin(value.toBool())) {
      Q_EMIT notice("login");
      return false;
    }
    refresh();
    return true;
  }
  else
    return false;
  return persist(std::move(options));
}
QString HostWorkspaceModel::pairEndpoint(const QString &address) const {
  if (address.size() > 80)
    return {};
  auto target = zeph::fields::lanInput(address).toStdWString();
  return Workspace::validateEndpoint(target) ? QString::fromStdWString(target) : QString{};
}
bool HostWorkspaceModel::saveMac(const QString &address) {
  if (!editable())
    return false;
  auto options = home.prefs;
  options.mac = pairEndpoint(address).toStdWString();
  if (options.mac.empty() && !address.trimmed().isEmpty()) {
    Q_EMIT notice("address");
    return false;
  }
  return persist(std::move(options));
}
bool HostWorkspaceModel::revokeTrust(const QString &ticket) {
  return changeTrust(ticket, std::nullopt);
}
bool HostWorkspaceModel::grantAgent(const QString &ticket, bool enabled) {
  return changeTrust(ticket, enabled);
}
bool HostWorkspaceModel::limitDevice(const QString &ticket, unsigned rights, unsigned options) {
  return changeTrust(ticket, std::nullopt, LimitChange{rights, options});
}
bool HostWorkspaceModel::saveDevicePolicy(const QString &ticket, unsigned rights, unsigned options,
                                          bool agent) {
  return changeTrust(ticket, agent, LimitChange{rights, options});
}
bool HostWorkspaceModel::changeTrust(const QString &ticket, std::optional<bool> agent,
                                     std::optional<LimitChange> limits) {
  // QML only sees an opaque reference into this exact list. A stale
  // confirmation must not revoke a newer pairing or a similar prefix.
  if (!canReview() || !deviceChoices.contains(ticket))
    return false;
  const auto choice = deviceChoices.value(ticket);
  bool saved = false;
  try {
    std::lock_guard guard(home.trustMutex);
    if (busy() && home.stage == Stage::Verify)
      return false;
    const auto domain = choice.account ? TrustDomain::Account : TrustDomain::Lan;
    auto current = loadTrust(home.state, domain);
    auto it = current.entries.find(choice.key);
    if (it != current.entries.end() && it->second.rights == choice.rights &&
        it->second.since == choice.since && it->second.days == choice.days &&
        it->second.options == choice.options) {
      if (agent || limits) {
        auto &grant = it->second;
        // Validate the entire draft on the local copy before a single save.
        // A rejected Agent change must not leave the other grants half applied.
        if (!grant.valid(zeph::utcSeconds()) ||
            (limits && !grant.setLimits(limits->rights, limits->options)) ||
            (agent && !grant.setAgent(*agent)))
          return false;
        if (grant.rights == choice.rights && grant.options == choice.options)
          return true;
      } else {
        current.revoke(choice.key, choice.account);
      }
      saved = saveTrust(home.state, current, domain);
      if (saved)
        home.agentInvite = {};
      if (saved && choice.account == bool(home.account) &&
          home.grantPeer == choice.key) {
        // Never widen a signed live session. End just the affected stream
        // and let its next connection negotiate the replacement policy.
        home.grantChanged = agent.has_value() || limits.has_value();
        home.grantRevoked = true;
      }
    }
  } catch (...) {
    saved = false;
  }
  if (saved && !agent && !limits)
    groupBook.unassign(peerGroupKey(choice.key, choice.account));
  if (busy()) {
    loadDevices();
    if (!home.account && !canListen())
      stop();
  } else {
    refresh();
  }
  if (saved)
    home.layoutRecovery.requestNow();
  Q_EMIT notice(saved ? (agent || limits ? "saved" : "revoked") : "trust");
  return saved;
}
void HostWorkspaceModel::updateConsent() {
  const auto now = GetTickCount64();
  const auto offer = home.consent.visible(now);
  QVariantMap next;
  if (offer && busy() && !home.cancel) {
    next = {{"ticket", QString::number(offer->id)},
            {"codes", QString::fromStdWString(offer->codes)},
            {"pin", QString::fromStdWString(offer->pin)},
            {"localOnly", offer->localOnly},
            {"known", bool(offer->fixedScope)},
            {"savePersonal", offer->savePersonal},
            {"maximum", offer->maximum},
            {"confirmed", offer->confirmed},
            {"account", bool(home.account)},
            {"remember", offer->offerTrust && offer->confirmed},
            {"watch", offer->watch},
            {"hd", offer->hd},
            {"documentRequest", offer->documentRequest},
            {"oneUse", offer->oneUse},
            {"returning", offer->returning},
            {"seconds", int((offer->deadline - now + 999) / 1000)},
            {"folder", QString::fromStdWString(offer->folder)}};
  }
  if (incoming == next)
    return;
  const bool show = !next.isEmpty() && incoming.isEmpty();
  incoming = next;
  if (show && window) {
    showedConsent = true;
    if (!window->isVisible() || window->visibility() == QWindow::Minimized)
      window->showNormal();
    if (QGuiApplication::platformName() == "windows") {
      window->raise();
      window->requestActivate();
    }
  }
  Q_EMIT requestChanged();
}
bool HostWorkspaceModel::rememberNearby(const QString &ticket, bool enabled) {
  if (!busy() || home.cancel || ticket.isEmpty() ||
      incoming.value("ticket").toString() != ticket)
    return false;
  const bool ok = home.consent.setRemember(ticket.toULongLong(), GetTickCount64(), enabled);
  updateConsent();
  return ok;
}
bool HostWorkspaceModel::allowNearby(const QString &ticket) {
  if (!busy() || home.cancel || ticket.isEmpty() ||
      incoming.value("ticket").toString() != ticket)
    return false;
  const bool ok = home.consent.allowNearby(ticket.toULongLong(), GetTickCount64());
  updateConsent();
  return ok;
}
bool HostWorkspaceModel::respond(const QString &ticket,
                                 const QVariantMap &answer) {
  if (!busy() || home.cancel || ticket.isEmpty() ||
      incoming.value("ticket").toString() != ticket)
    return false;
  ConsentChannel::Decision choice;
  if (!answer.isEmpty()) {
    bool valid = false;
    choice.scope = answer.value("scope").toUInt(&valid);
    if (!valid || !choice.scope)
      return false;
    choice.days = answer.value("days").toInt(&valid);
    if (!valid)
      return false;
    choice.remember = choice.days != 0;
    choice.persist = answer.value("persist").toUInt(&valid);
    if (!valid)
      return false;
    choice.writeback = answer.value("writeback").toBool();
    choice.documents = answer.value("documents").toBool();
    choice.recycle = answer.value("recycle").toBool();
    if (choice.scope & zeph::Forward) {
      const auto ports = answer.value("ports").toString();
      if (ports.size() > 96 || ports.contains(QChar::Null))
        return false;
      choice.ports = zeph::allowedPorts(ports.toStdWString());
    }
  }
  const bool ok = home.consent.submit(ticket.toULongLong(), GetTickCount64(),
                                      std::move(choice));
  updateConsent();
  return ok;
}
bool HostWorkspaceModel::share(bool listen, const QString &address) {
  if (busy() || home.account || dialog || appScope.active() || pendingAccount || !run ||
      (account.active() && !idleAccess()))
    return false;
  const auto target = pairEndpoint(address).toStdWString();
  if (target.empty()) {
    Q_EMIT notice("address");
    return false;
  }
  if (!listen && !account.active() && !saveMac(address))
    return false;
  home.address = listen ? target : L"dial@" + target;
  return start();
}
void HostWorkspaceModel::cancelPairing() {
  home.pairingUntil = 0;
  pairingOpen = false;
  Q_EMIT activityChanged();
}
bool HostWorkspaceModel::pairNearby() {
  if (idleStandby()) {
    if (home.stage != Stage::Waiting || adding())
      return false;
    home.pairingUntil = GetTickCount64() + 120000;
    pairingOpen = true;
    discover(true);
    return true;
  }
  const auto address = endpoint();
  if (address.empty()) {
    Q_EMIT notice("address");
    return false;
  }
  if (!share(true, QString::fromStdWString(address)))
    return false;
  pairingNearby = true;
  return true;
}
bool HostWorkspaceModel::editApps() {
  return editable() && settingsCurrent() && appScope.begin();
}
bool HostWorkspaceModel::openServer() {
  if (!run || exiting || dialog || appScope.active() || pendingAccount ||
      (task.valid() && (!idleStandby() || home.stage != Stage::Waiting)) ||
      !settingsCurrent())
    return false;
  if (!task.valid() && home.folder) {
    home.folder = {};
    refresh();
  }
  return account.begin();
}
void HostWorkspaceModel::openLocal(const QString &which) {
  if (!window || QGuiApplication::platformName() != "windows")
    return;
  if (which == "exchange") {
    // Opening a local folder never changes the session's file grants.
    std::error_code ec;
    const auto path = home.state / L"Exchange";
    if (!std::filesystem::is_directory(path, ec) ||
        !QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdWString(path.wstring()))))
      Q_EMIT notice("exchangeMissing");
    return;
  }
  if (!editable())
    return;
  auto parent = reinterpret_cast<HWND>(window->winId());
  if (!IsWindow(parent))
    return;
  dialog = true;
  QString result;
  try {
    if (which == "folder") {
      if (home.folder.choose(parent, home.prefs.tr, home.state) ==
          SessionFolder::Result::Invalid)
        result = "folder";
    } else if (which == "clearFolder") {
      home.folder = {};
    }
  } catch (...) {
    result = "settings";
  }
  dialog = false;
  refresh();
  if (!result.isEmpty())
    Q_EMIT notice(result);
}
void HostWorkspaceModel::copyEndpoint(const QString &address) {
  if (QGuiApplication::platformName() != "windows")
    return;
  const auto text = pairEndpoint(address);
  if (text.isEmpty()) {
    Q_EMIT notice("address");
    return;
  }
  QGuiApplication::clipboard()->setText(text);
  Q_EMIT notice("copied");
}
bool HostWorkspaceModel::start() {
  if (!settingsCurrent()) {
    home.address.clear();
    home.account.reset();
    return false;
  }
  home.cancel = false;
  retry.stop();
  autoHidden = false;
  showedConsent = false;
  rebind = false;
  home.access = access = ShareAccess::Idle;
  home.savedPair = false;
  home.returnAccount = false;
  home.grantPeer.clear();
  home.grantRevoked = home.grantChanged = false;
  home.pauseRequest = -1;
  home.stage = stage = Stage::Connecting;
  try {
    // Only the worker owns session data until its future is joined. Keep
    // WGC, the approval window and the sharing controls on this same MTA.
    task = std::async(std::launch::async, [this] {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      struct Apartment {
        ~Apartment() { winrt::uninit_apartment(); }
      } apartment;
      try {
        return run();
      } catch (...) {
        return 1;
      }
    });
  } catch (...) {
    restore();
    Q_EMIT notice("failed");
    return false;
  }
  poll.start();
  Q_EMIT activityChanged();
  return true;
}
void HostWorkspaceModel::refreshAgentStatus() {
  int state = 0;
  {
    std::lock_guard guard(home.trustMutex);
    if (home.agentSharing)
      state = 2;
    else if (home.agentInvite.live(GetTickCount64(), zeph::utcSeconds()))
      state = 1;
    else
      home.agentInvite = {};
  }
  if (state != agentState) {
    agentState = state;
    Q_EMIT activityChanged();
  }
}

void HostWorkspaceModel::cancelAgentInvitation() {
  {
    std::lock_guard guard(home.trustMutex);
    // An invitation may have just been consumed between paint and click.
    if (home.agentSharing)
      home.cancel = true;
    home.agentInvite = {};
  }
  refreshAgentStatus();
}

void HostWorkspaceModel::stop() {
  {
    std::lock_guard guard(home.trustMutex);
    home.agentInvite = {};
  }
  home.layoutRecovery.requestNow();
  retry.stop();
  pendingAccount.reset();
  if (exiting) {
    if (account.active())
      account.cancel();
  } else {
    hold = true;
    rebind = false;
    if (!task.valid() && home.prefs.standby) {
      auto options = home.prefs;
      options.standby = false;
      persist(std::move(options));
    }
    if (account.active() && !account.waiting() && account.status().contains("incomingKey"))
      account.decide("reject", account.ticket());
  }
  if (!task.valid()) {
    Q_EMIT activityChanged();
    return;
  }
  home.pairingUntil = 0;
  announceTimer.stop();
  home.cancel = true;
  Q_EMIT activityChanged();
}
void HostWorkspaceModel::pause(bool value) {
  if (!busy() || home.cancel || access != ShareAccess::Control)
    return;
  if ((value && (stage == Stage::Sharing || stage == Stage::Local ||
                 stage == Stage::Link)) ||
      (!value && stage == Stage::Paused))
    home.pauseRequest = value ? 1 : 0;
}
void HostWorkspaceModel::broadcast() {
  try {
    if (home.discover())
      return;
  } catch (...) {
  }
  announceTimer.stop();
  if (home.stage == Stage::Waiting)
    Q_EMIT notice("discovery");
  Q_EMIT activityChanged();
}
void HostWorkspaceModel::discover(bool enabled) {
  if (!enabled)
    announceTimer.stop();
  else if (busy() && phase() == "waiting") {
    announceTimer.start();
    broadcast();
  }
  Q_EMIT activityChanged();
}
void HostWorkspaceModel::restore() {
  announceTimer.stop();
  poll.stop();
  home.stage = stage = Stage::Idle;
  home.paired();
  home.account.reset();
  home.address.clear();
  home.folder = {};
  home.cancel = false;
  home.access = access = ShareAccess::Idle;
  home.muteRemote = home.prefs.muteRemote;
  home.trustedOnly = false;
  home.grantPeer.clear();
  home.grantRevoked = home.grantChanged = false;
  home.pairingUntil = 0;
  pairingOpen = pairingNearby = false;
  updateConsent();
  home.pauseRequest = -1;
  refresh();
  Q_EMIT activityChanged();
}
void HostWorkspaceModel::hideForSharing() {
  if (!window || !home.prefs.hideOnShare)
    return;
  const bool windows = QGuiApplication::platformName() == "windows";
  // Only the visible approval window can offer its existing foreground
  // permission to this host when it leaves the screen. Do not activate any
  // window here. Windows can decline or revoke permission on local input.
  if (windows && showedConsent && incoming.isEmpty() && !home.cancel &&
      !home.agentSharing && stage == Stage::Sharing &&
      access == ShareAccess::Control && window->isVisible() &&
      window->visibility() != QWindow::Minimized && interactiveDesktop()) {
    const bool front = GetForegroundWindow() == reinterpret_cast<HWND>(window->winId());
    const bool offered = front && AllowSetForegroundWindow(GetCurrentProcessId());
    if (!home.managedLease.empty())
      std::cout << "approval-foreground=" << front << " offered=" << offered << "\n";
  }
  if (windows && (!home.prefs.closeToTray || !toTray()))
    window->showMinimized();
}
void HostWorkspaceModel::tick() {
  appScope.publishRecent();
  std::string offer, ticket;
  {
    std::lock_guard lock(home.versionMutex);
    offer.swap(home.releaseOffer);
    ticket.swap(home.releaseTicket);
  }
  if (!offer.empty()) {
    const bool active = stage == Stage::Sharing && releases.allowRequestedDownload();
    if (!active || !releases.requested(QString::fromStdString(offer), QString::fromStdString(ticket))) {
      std::lock_guard lock(home.versionMutex);
      if (home.releaseOffer.empty()) {
        home.releaseStep = "busy";
        home.releasePercent = 0;
      }
    }
  }
  if (!task.valid())
    return;
  if (task.wait_for(0ms) == std::future_status::ready) {
    releases.endPeerRequest();
    int result = 1;
    try {
      result = task.get();
    } catch (...) {
    }
    const bool mismatch = home.protocolRejected && result;
    home.protocolRejected = false;
    if (mismatch)
      Q_EMIT notice("protocolMismatch");
    const bool interrupted = home.desktopInterrupted.exchange(false);
    const bool returning = home.trustedOnly;
    const bool remembered = home.savedPair.exchange(false);
    const bool cancelled = home.cancel && !rebind && !exiting;
    const bool wasSharing = autoHidden;
    auto login = home.account;
    const bool returnAccount = login && !result && !home.cancel &&
        ((home.returnAccount && !home.grantRevoked) || home.grantChanged);
    const bool recoverLogin = login && !home.cancel && !home.grantRevoked &&
                              (returnAccount || result != 0);
    home.returnAccount = false;
    restore();
    if (exiting) {
      QCoreApplication::quit();
      return;
    }
    if (interrupted && !cancelled)
      reportInterruption(false);
    if (pendingAccount) {
      auto next = std::exchange(pendingAccount, {});
      if (!wasSharing && accountSlot()) {
        home.account = std::move(next);
        home.address = L"selfhost";
        if (start())
          return;
      }
      account.recover();
    }
    if (login) {
      if (!mismatch && !(returnAccount && account.resume(login)) &&
          !(recoverLogin && account.recover()))
        Q_EMIT notice(result ? "failed" : "ended");
    }
    if (remembered || cancelled) {
      hold = cancelled;
      auto options = home.prefs;
      options.standby = !hold;
      if (options.standby != home.prefs.standby &&
          !persist(std::move(options)))
        hold = true;
    }
    if (!mismatch && !login && (!returning || wasSharing || cancelled))
      Q_EMIT notice(result ? "failed" : "ended");
    if (home.prefs.standby && !hold && canListen()) {
      failures = result && !wasSharing ? std::min(5, failures + 1) : 0;
      retryAfter(failures ? 500 << failures : 250);
    }
    return;
  }
  updateConsent();
  if (lastMute != muteRemote()) {
    lastMute = muteRemote();
    Q_EMIT activityChanged();
  }
  auto next = home.stage.load();
  if (pairingOpen && (next != Stage::Waiting ||
                      !home.acceptingPair(GetTickCount64())))
    cancelPairing();
  const auto nextAccess = home.access.load();
  const bool accessChanged = nextAccess != access;
  access = nextAccess;
  if (stage != next) {
    stage = next;
    if (stage != Stage::Waiting)
      announceTimer.stop();
    else if (standby() || pairingNearby)
      discover(true);
    if (!autoHidden && (stage == Stage::Sharing || stage == Stage::Local ||
                        stage == Stage::Link || stage == Stage::Paused)) {
      autoHidden = true;
      dismissInterruption();
      if (home.savedPair)
        loadDevices();
      hideForSharing();
    }
    Q_EMIT activityChanged();
  } else if (accessChanged) {
    // Revoking the last data permission can leave the session running.
    Q_EMIT activityChanged();
  }
  if (standby() && !home.cancel && stage == Stage::Waiting &&
      GetTickCount64() >= nextCheck) {
    nextCheck = GetTickCount64() + 5000;
    if (home.address != endpoint() || !canListen()) {
      rebind = true;
      home.cancel = true;
    }
  }
}

static int enter(Workspace *workspace, std::function<int()> start,
                 bool login = false) {
  int argc = 1;
  char name[] = "ZephpaneHost";
  char *argv[] = {name, nullptr};
  // The Windows package ships Basic, including dynamically created tooltips.
  qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
  QGuiApplication app(argc, argv);
  QGuiApplication::setApplicationDisplayName("Zephpane");
  QGuiApplication::setWindowIcon(QIcon(":/ui/marks/Ribbon.svg"));
  std::unique_ptr<QTemporaryDir> isolated;
  std::unique_ptr<Workspace> fixture;
  const bool smoke = !workspace;
  if (smoke) {
    if (app.platformName() != "offscreen")
      return 2;
    isolated = std::make_unique<QTemporaryDir>();
    if (!isolated->isValid())
      return 2;
    fixture = std::make_unique<Workspace>(isolated->path().toStdWString());
    workspace = fixture.get();
  }
  HostWorkspaceModel model(*workspace, std::move(start));
  bool clean = true;
  QQmlApplicationEngine engine;
  QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                   [&](const QList<QQmlError> &issues) {
                     if (!issues.isEmpty())
                       clean = false;
                   });
  if (!model.load(engine))
    return 1;
  if (!smoke) {
    QTimer monitor;
    if (!workspace->managedLease.empty()) {
      if (!zeph::managed::active(workspace->managedLease))
        return ERROR_CANCELLED;
      // Re-open rather than keeping the service's event alive. Losing the
      // service process releases this host even after an unexpected exit.
      QObject::connect(&monitor, &QTimer::timeout, &model, [&] {
        if (!zeph::managed::active(workspace->managedLease)) {
          monitor.stop();
          model.quit();
        }
      });
      monitor.start(500);
    }
    model.initializeDesktop(login);
    if (!workspace->managedLease.empty() && !zeph::managed::ready(workspace->managedLease))
      QTimer::singleShot(0, &model, &HostWorkspaceModel::quit);
    return app.exec();
  }
  for (int page : {0, 5, 1, 2, 4, 3}) {
    engine.rootObjects().first()->setProperty("section", page);
    QCoreApplication::processEvents();
  }
  // The attached tooltip is loaded lazily from QtQuick.Controls even
  // when the buttons statically import only Controls.Basic. Loading the
  // workspace alone does not exercise this path in the packaged app.
  QQmlComponent tip(&engine);
  tip.setData(R"(import QtQuick
import QtQuick.Controls.Basic
Item { readonly property bool ready: !!ToolTip.toolTip })",
              QUrl("qrc:/ui/PackageTip.qml"));
  std::unique_ptr<QObject> item(tip.isReady() ? tip.create() : nullptr);
  if (!item || !item->property("ready").toBool()) {
    std::cerr << "workspace=missing-tooltip\n";
    return 1;
  }
  if (!clean || model.busy())
    return 1;
  std::cout << "Zephpane " << zeph::buildId() << " workspace=ok platform=offscreen\n";
  return 0;
}
int runQuickWorkspace(Workspace &home, std::function<int()> startHost,
                      bool login) {
  return enter(&home, std::move(startHost), login);
}
int smokeQuickWorkspace() {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QML_DISABLE_DISK_CACHE", "1");
  // The offscreen plugin doesn't resolve fonts via the Windows platform
  // plugin. Use the installed fonts only for this smoke process.
  wchar_t directory[MAX_PATH]{};
  const auto n = GetWindowsDirectoryW(directory, MAX_PATH);
  if (n && n < MAX_PATH)
    qputenv("QT_QPA_FONTDIR",
            (QString::fromWCharArray(directory) + "/Fonts").toLocal8Bit());
  return enter(nullptr, {});
}
