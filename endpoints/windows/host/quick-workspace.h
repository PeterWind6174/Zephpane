#pragma once
#include "quick-account.h"
#include "../../ui/ConnectionCheck.h"
#include "../../ui/ReleaseCenter.h"
#include "../../ui/DeviceGroups.h"
#include "quick-entry.h"
#include "quick-scope.h"
#include "workspace.h"
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <QWindow>
#include <future>
#include <optional>
class QQmlApplicationEngine;
class HostTray;
class SessionRecovery;

class HostWorkspaceModel final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap preferences READ preferences NOTIFY settingsChanged)
  Q_PROPERTY(QVariantMap local READ local NOTIFY settingsChanged)
  Q_PROPERTY(QVariantList devices READ devices NOTIFY settingsChanged)
  Q_PROPERTY(QVariantMap standbyGrants READ standbyGrants NOTIFY activityChanged)
  Q_PROPERTY(QVariantMap request READ request NOTIFY requestChanged)
  Q_PROPERTY(bool viewOnly READ viewOnly NOTIFY activityChanged)
  Q_PROPERTY(int agentStatus READ agentStatus NOTIFY activityChanged)
  Q_PROPERTY(bool customAccess READ customAccess NOTIFY activityChanged)
  Q_PROPERTY(bool muteRemote READ muteRemote NOTIFY activityChanged)
  Q_PROPERTY(bool standby READ standby NOTIFY activityChanged)
  Q_PROPERTY(bool canReview READ canReview NOTIFY activityChanged)
  Q_PROPERTY(bool adding READ adding NOTIFY activityChanged)
  Q_PROPERTY(bool publicLan READ publicLan NOTIFY settingsChanged)
  Q_PROPERTY(QString listeningAddress READ listeningAddress NOTIFY activityChanged)
  Q_PROPERTY(bool idleStandby READ idleStandby NOTIFY activityChanged)
  Q_PROPERTY(bool idleAccess READ idleAccess NOTIFY activityChanged)
  Q_PROPERTY(bool resumable READ resumable NOTIFY activityChanged)
  Q_PROPERTY(QString recoveryStatus READ recoveryStatus NOTIFY recoveryChanged)
  Q_PROPERTY(QVariantMap lastInterruption READ lastInterruption NOTIFY interruptionChanged)
  Q_PROPERTY(QObject *scope READ scope CONSTANT)
  Q_PROPERTY(QObject *server READ server CONSTANT)
  Q_PROPERTY(QString phase READ phase NOTIFY activityChanged)
  Q_PROPERTY(bool busy READ busy NOTIFY activityChanged)
  Q_PROPERTY(bool announcing READ announcing NOTIFY activityChanged)
  Q_PROPERTY(QString build READ build CONSTANT)
  Q_PROPERTY(QString localName READ localName CONSTANT)
  Q_PROPERTY(QString cleanupStatus READ cleanupStatus NOTIFY cleanupChanged)
  Q_PROPERTY(QObject *connectionCheck READ connectionCheck CONSTANT)
  Q_PROPERTY(QObject *updates READ updates CONSTANT)
  Q_PROPERTY(QObject *deviceGroups READ deviceGroups CONSTANT)
  Q_PROPERTY(bool contrast READ contrast CONSTANT)
  Q_PROPERTY(bool reduceMotion READ reduceMotion CONSTANT)

public:
  HostWorkspaceModel(Workspace &home, std::function<int()> start,
                     QuickScope::Scan provider = {},
                     std::function<std::wstring()> endpoint = Workspace::localEndpoint);
  ~HostWorkspaceModel() override;
  static QRect initialBounds(QRect work, QSize size, QSize minimum);
  bool load(QQmlApplicationEngine &engine);
  QVariantMap preferences() const { return appearance; }
  QVariantMap local() const { return config; }
  QVariantList devices() const { return rows; }
  QVariantMap standbyGrants() const;
  QVariantMap request() const { return incoming; }
  bool viewOnly() const { return access == ShareAccess::View; }
  int agentStatus() const { return agentState; }
  Q_INVOKABLE void cancelAgentInvitation();
  bool customAccess() const { return access == ShareAccess::Custom; }
  bool muteRemote() const { return home.muteRemote.load(); }
  bool standby() const { return retrying() || (task.valid() && home.trustedOnly); }
  bool idleStandby() const {
    return task.valid() && home.trustedOnly &&
           stage == Workspace::Stage::Waiting && !home.cancel;
  }
  // The lobby may coexist with a listener. Deny edits during a session.
  bool idleAccess() const {
    if (busy())
      return retrying() || idleStandby();
    if (!account.active() || account.reviewing() || account.waiting())
      return false;
    const auto state = account.status().value("state").toString();
    return state == "online" || state == "offline";
  }
  bool adding() const { return idleStandby() && pairingOpen; }
  bool publicLan() const { return publicProfile; }
  // During an invitation show the address used by this listener, not the
  // draft or the address last observed when the workspace was opened.
  QString listeningAddress() const {
    return task.valid() && stage == Workspace::Stage::Waiting &&
                   !home.account && !home.address.starts_with(L"dial@") &&
                   !home.cancel
               ? QString::fromStdWString(home.address)
               : QString{};
  }
  bool canReview() const {
    if (!busy())
      return editable() || idleAccess();
    return !home.cancel && (standby() || home.savedPair || home.account) &&
           stage != Workspace::Stage::Verify && stage != Workspace::Stage::Connecting;
  }
  bool resumable() const;
  QString recoveryStatus() const;
  QVariantMap lastInterruption() const { return interruption; }
  Q_INVOKABLE void dismissInterruption();
  Q_INVOKABLE void cancelPairing();
  Q_INVOKABLE bool ready(bool enabled);
  Q_INVOKABLE bool allowRemote(bool enabled);
  Q_INVOKABLE void showServer();
  Q_INVOKABLE bool toTray();
  Q_INVOKABLE void quit();
  // Standby is a saved choice. It must not veto a service-requested exit
  // after the live session has already stopped.
  Q_INVOKABLE bool shutdownReady() const { return exiting && !busy(); }
  void initializeDesktop(bool fromLogin);
  Q_INVOKABLE bool respond(const QString &ticket, const QVariantMap &answer);
  Q_INVOKABLE bool rememberNearby(const QString &ticket, bool enabled);
  Q_INVOKABLE bool allowNearby(const QString &ticket);
  QuickScope *scope() { return &appScope; }
  QuickAccount *server() { return &account; }
  Q_INVOKABLE bool openServer();
  Q_INVOKABLE bool editApps();
  QString phase() const;
  QString build() const;
  QString localName() const;
  QString cleanupStatus() const { return cleanup; }
  Q_INVOKABLE void cleanOldVersions();
  QObject *connectionCheck() { return &diagnostic; }
  QObject *updates() { return &releases; }
  QObject *deviceGroups() { return &groupBook; }
  Q_INVOKABLE void checkConnection();
  Q_INVOKABLE bool showServices();
  bool contrast() const;
  bool reduceMotion() const;
  bool busy() const { return task.valid() || retrying(); }
  bool announcing() const { return announceTimer.isActive(); }
  Q_INVOKABLE bool setPreference(const QString &key, const QVariant &value);
  Q_INVOKABLE QString pairEndpoint(const QString &address) const;
  Q_INVOKABLE bool saveMac(const QString &address);
  Q_INVOKABLE bool revokeTrust(const QString &ticket);
  Q_INVOKABLE bool grantAgent(const QString &ticket, bool enabled);
  Q_INVOKABLE bool limitDevice(const QString &ticket, unsigned rights, unsigned options);
  Q_INVOKABLE bool saveDevicePolicy(const QString &ticket, unsigned rights, unsigned options,
                                    bool agent);
  Q_INVOKABLE bool pairNearby();
  Q_INVOKABLE bool share(bool listen, const QString &address);
  Q_INVOKABLE void openLocal(const QString &which);
  Q_INVOKABLE void discover(bool enabled);
  Q_INVOKABLE void stop();
  Q_INVOKABLE void pause(bool value);
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void copyEndpoint(const QString &address);
Q_SIGNALS:
  void serverFormReady();
  void recoveryChanged();
  void interruptionChanged();
  void settingsChanged();
  void cleanupChanged();
  void requestChanged();
  void activityChanged();
  void notice(const QString &code);

private:
  Workspace &home;
  QString cleanup;
  QuickScope appScope;
  QuickAccount account;
  std::function<int()> run;
  std::function<std::wstring()> endpoint;
  bool publicProfile{}, profiling{};
  void checkNetwork();
  std::future<int> task;
  Workspace::Stage stage{Workspace::Stage::Idle};
  ShareAccess access{ShareAccess::Idle};
  QTimer poll, announceTimer, retry, expiryTimer, recoveryCheck, agentTimer;
  int agentState{};
  bool lastMute{true};
  ConnectionCheck diagnostic;
  ReleaseCenter releases;
  DeviceGroups groupBook;
  void refreshAgentStatus();
  struct LimitChange {
    uint32_t rights, options;
  };
  bool changeTrust(const QString &ticket, std::optional<bool> agent,
                   std::optional<LimitChange> limits = {});
  int64_t earliestExpiry{};
  QPointer<QWindow> window;
  std::unique_ptr<HostTray> tray;
  std::unique_ptr<SessionRecovery> recovery;
  bool recoveryDelayed{}, recoveryIssue{}, serviceRecovery{};
  QString lastRecoveryStatus;
  QVariantMap interruption;
  QTimer interruptionExpiry;
  void reportInterruption(bool restarted);
  void updateRecovery();
  bool exiting{}, autoHidden{}, rebind{}, hold{}, launched{}, pairingNearby{};
  bool showedConsent{};
  void hideForSharing();
  bool pairingOpen{};
  std::shared_ptr<zeph::ServiceClient> pendingAccount;
  bool accountSlot() const {
    return run && !exiting && !hold && !dialog && !appScope.active() &&
           home.prefs.standby && !home.account && !pendingAccount &&
           (!task.valid() || (idleStandby() && home.stage == Workspace::Stage::Waiting));
  }
  bool canListen() const;
  int failures{};
  uint64_t nextCheck{};
  QVariantMap appearance, config, incoming;
  QVariantList rows;
  struct SavedDevice {
    std::string key;
    uint32_t rights;
    int64_t since;
    int days;
    bool account{};
    uint32_t options{};
  };
  QHash<QString, SavedDevice> deviceChoices;
  bool dialog{};
  // A pending retry still owns the LAN slot. It may be suspended just
  // like an active listener, but there is no worker or socket to cancel.
  bool retrying() const { return retry.isActive() && !task.valid(); }
  void retryAfter(int ms);
  bool editable() const {
    return !busy() && !dialog && !appScope.active() && !account.active();
  }
  bool settingsCurrent();
  bool persist(HostOptions options);
  bool start();
  void tick();
  void updateConsent();
  void updateTray();
  bool finishSetup();
  void arm();
  void loadDevices();
  void broadcast();
  void restore();
};
