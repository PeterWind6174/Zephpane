#include "quick-workspace.h"
#include "trust-store.h"
#include <QClipboard>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QTemporaryDir>
#include <QUuid>
#include <chrono>
#include <iostream>
#include <winrt/base.h>

using namespace std::chrono_literals;
using Stage = Workspace::Stage;

HostWorkspaceModel::HostWorkspaceModel(Workspace &w, std::function<int()> start,
                                       QuickScope::Scan provider)
    : home(w), appScope(w, std::move(provider)), account(w),
      run(std::move(start)) {
  home.unified = true;
  connect(&account, &QuickAccount::verified, this, [this] {
    if (!run || !home.account || !editable()) {
      home.account.reset();
      return;
    }
    home.address = L"selfhost";
    this->start();
  });
  connect(&appScope, &QuickScope::finished, this, [this](bool saved) {
    refresh();
    if (saved)
      Q_EMIT notice("saved");
  });
  poll.setInterval(90);
  announceTimer.setInterval(1300);
  connect(&poll, &QTimer::timeout, this, &HostWorkspaceModel::tick);
  connect(&announceTimer, &QTimer::timeout, this,
          &HostWorkspaceModel::broadcast);
  refresh();
}
HostWorkspaceModel::~HostWorkspaceModel() {
  announceTimer.stop();
  poll.stop();
  if (busy()) {
    home.cancel = true;
    task.wait();
  }
}
QString HostWorkspaceModel::build() const { return QStringLiteral(ZP_BUILD); }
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
  default:
    return "idle";
  }
}
bool HostWorkspaceModel::load(QQmlApplicationEngine &engine) {
  engine.setInitialProperties({{"session", QVariant::fromValue(this)}});
  engine.load(QUrl("qrc:/ui/HostWindow.qml"));
  if (engine.rootObjects().isEmpty())
    return false;
  window = qobject_cast<QWindow *>(engine.rootObjects().first());
  return !window.isNull();
}
void HostWorkspaceModel::refresh() {
  if (!editable())
    return;
  auto &p = home.prefs;
  appearance = {{"language", p.tr.value == 2   ? "en"
                             : p.tr.value == 1 ? "zh-Hant"
                                               : "zh-Hans"},
                {"theme", QString::fromStdWString(p.theme)},
                {"listMode", p.dense},
                {"contrast", false},
                {"reduceMotion", false},
                {"opaque", true},
                {"compact", p.compact},
                {"accent", "#2361de"},
                {"useSystemAccent", false}};
  config = {{"mac", QString::fromStdWString(p.mac)},
            {"address", QString::fromStdWString(Workspace::localEndpoint())},
            {"delay", int(p.delay / 1000)},
            {"folderSelected", bool(home.folder)},
            {"hidden", int(p.hide.size())},
            {"noLaunch", int(p.noLaunch.size())},
            {"inspect", int(p.agentAllow.size())},
            {"screenshots", int(p.agentCapture.size())}};
  rows.clear();
  deviceChoices.clear();
  try {
    const auto trusts = loadTrust(home.state);
    const auto now = zeph::utcSeconds();
    for (const auto &[key, grant] : trusts.entries) {
      int days =
          grant.valid(now)
              ? int((grant.since + zeph::LocalGrant::lifetime - now + 86399) /
                    86400)
              : 0;
      const auto ticket = QUuid::createUuid().toString(QUuid::WithoutBraces);
      deviceChoices.insert(ticket, SavedDevice{key, grant.rights, grant.since});
      rows.push_back(QVariantMap{
          {"ticket", ticket},
          {"name", "Mac  ·  " + QString::fromStdString(key.substr(0, 16)) +
                       QStringLiteral("…") +
                       QString::fromStdString(key.substr(58))},
          {"days", days},
          {"grants", days ? grant.rights : 0u}});
    }
  } catch (...) {
    rows.clear();
    deviceChoices.clear();
    config["trustFailed"] = true;
  }
  Q_EMIT settingsChanged();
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
  if (!editable() || !settingsCurrent())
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
  if (!editable())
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
  else if (key == "compact")
    options.compact = value.toBool();
  else if (key == "listMode")
    options.dense = value.toBool();
  else
    return false;
  return persist(std::move(options));
}
bool HostWorkspaceModel::saveMac(const QString &address) {
  if (!editable())
    return false;
  auto options = home.prefs;
  options.mac = address.trimmed().toStdWString();
  if (!options.mac.empty() && !Workspace::validateEndpoint(options.mac)) {
    Q_EMIT notice("address");
    return false;
  }
  return persist(std::move(options));
}
bool HostWorkspaceModel::revokeTrust(const QString &ticket) {
  // QML only sees an opaque reference into this exact list. A stale
  // confirmation must not revoke a newer pairing or a similar prefix.
  if (!editable() || !deviceChoices.contains(ticket))
    return false;
  const auto choice = deviceChoices.value(ticket);
  bool saved = false;
  try {
    auto current = loadTrust(home.state);
    auto it = current.entries.find(choice.key);
    if (it != current.entries.end() && it->second.rights == choice.rights &&
        it->second.since == choice.since) {
      current.revoke(choice.key);
      saved = saveTrust(home.state, current);
    }
  } catch (...) {
    saved = false;
  }
  refresh();
  Q_EMIT notice(saved ? "revoked" : "trust");
  return saved;
}
bool HostWorkspaceModel::share(bool listen, const QString &address) {
  if (!editable() || !run)
    return false;
  auto target = address.trimmed().toStdWString();
  if (!Workspace::validateEndpoint(target)) {
    Q_EMIT notice("address");
    return false;
  }
  if (!listen && !saveMac(address))
    return false;
  home.address = listen ? target : L"dial@" + target;
  return start();
}
bool HostWorkspaceModel::editApps() {
  return editable() && settingsCurrent() && appScope.begin();
}
bool HostWorkspaceModel::openServer() {
  return editable() && run && settingsCurrent() && account.begin();
}
void HostWorkspaceModel::openLocal(const QString &which) {
  if (!editable() || !window || QGuiApplication::platformName() != "windows")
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
  auto text = address.trimmed().toStdWString();
  if (QGuiApplication::platformName() != "windows")
    return;
  if (!Workspace::validateEndpoint(text)) {
    Q_EMIT notice("address");
    return;
  }
  QGuiApplication::clipboard()->setText(QString::fromStdWString(text));
  Q_EMIT notice("copied");
}
bool HostWorkspaceModel::start() {
  if (!settingsCurrent()) {
    home.address.clear();
    home.account.reset();
    return false;
  }
  home.cancel = false;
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
void HostWorkspaceModel::stop() {
  if (!busy())
    return;
  announceTimer.stop();
  home.cancel = true;
  Q_EMIT activityChanged();
}
void HostWorkspaceModel::pause(bool value) {
  if (!busy() || home.cancel)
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
  home.pauseRequest = -1;
  refresh();
  Q_EMIT activityChanged();
}
void HostWorkspaceModel::tick() {
  if (!busy())
    return;
  if (task.wait_for(0ms) == std::future_status::ready) {
    int result = 1;
    try {
      result = task.get();
    } catch (...) {
    }
    restore();
    Q_EMIT notice(result ? "failed" : "ended");
    return;
  }
  auto next = home.stage.load();
  if (stage != next) {
    stage = next;
    if (stage != Stage::Waiting)
      announceTimer.stop();
    Q_EMIT activityChanged();
  }
}

static int enter(Workspace *workspace, std::function<int()> start) {
  int argc = 1;
  char name[] = "ZephpaneHost";
  char *argv[] = {name, nullptr};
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
  if (!smoke)
    return app.exec();
  for (int page : {0, 5, 1, 2, 4, 3}) {
    engine.rootObjects().first()->setProperty("section", page);
    QCoreApplication::processEvents();
  }
  if (!clean || model.busy())
    return 1;
  std::cout << "Zephpane " << ZP_BUILD << " workspace=ok platform=offscreen\n";
  return 0;
}
int runQuickWorkspace(Workspace &home, std::function<int()> startHost) {
  return enter(&home, std::move(startHost));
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
