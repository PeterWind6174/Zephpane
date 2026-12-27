#pragma once
#include "AgentBridge.h"
#include "../../ui/ServiceProfile.h"
#include "DataControls.h"
#include "../../ui/ConnectionCheck.h"
#include "../../ui/ReleaseCenter.h"
#include "../../ui/DeviceGroups.h"
#include "DocumentCenter.h"
#include "DropCenter.h"
#include "FrameMemory.h"
#include "FusionPlacement.h"
#include "RecentPerformance.h"
#include "SoundCenter.h"
#include "StartMenuBridge.h"
#include "TransferCenter.h"
#include "detail.h"
#include "frame-pacing.h"
#include "input-pulse.h"
#include "peer.h"
#include "pair-code.h"
#include "service.h"
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QObject>
#include <QPointer>
#include <atomic>
#include <functional>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QUdpSocket>
#include <QVariantList>
#include <map>
#include <optional>
class Viewer : public QObject {
  friend class ViewerTests;
  friend class DocumentCenter;
  friend class DropCenter;
  friend class StartMenuBridge;
  Q_OBJECT
  Q_PROPERTY(QObject *connectionCheck READ connectionCheck CONSTANT)
  Q_PROPERTY(QObject *updates READ updates CONSTANT)
  Q_PROPERTY(QObject *deviceGroups READ deviceGroups CONSTANT)
  Q_PROPERTY(bool incompatible READ incompatible NOTIFY changed)
  Q_PROPERTY(QVariantMap video READ video NOTIFY videoChanged)
  Q_PROPERTY(QString diagnostics READ diagnostics NOTIFY videoChanged)
  Q_PROPERTY(bool hasLastDiagnostics READ hasLastDiagnostics NOTIFY videoChanged)
  Q_PROPERTY(QVariantList recentSessions READ recentSessions NOTIFY sessionHistoryChanged)
  Q_PROPERTY(QVariantMap deviceSessions READ deviceSessions NOTIFY sessionHistoryChanged)
  Q_PROPERTY(QString lastRouteKind READ lastRouteKind NOTIFY videoChanged)
  Q_PROPERTY(QVariantMap startup READ startup NOTIFY startupChanged)
  Q_PROPERTY(bool opening READ opening NOTIFY startupChanged)
  Q_PROPERTY(bool failedStartup READ failedStartup NOTIFY startupChanged)
  Q_PROPERTY(QObject *sharing READ sharing CONSTANT)
  Q_PROPERTY(QObject *transfers READ transfers CONSTANT)
  Q_PROPERTY(QObject *documents READ documents CONSTANT)
  Q_PROPERTY(QObject *drops READ drops CONSTANT)
  Q_PROPERTY(QString startupIssue READ startupIssue CONSTANT)
  Q_PROPERTY(QString localAddress READ localAddress NOTIFY localAddressChanged)
  Q_PROPERTY(QStringList nearby READ nearby NOTIFY changed)
  Q_PROPERTY(bool finding READ finding NOTIFY changed)
  Q_PROPERTY(QString reverseEndpoint READ reverseEndpoint NOTIFY changed)
  Q_PROPERTY(QString status READ status NOTIFY changed)
  Q_PROPERTY(bool needsLanAddress READ needsLanAddress NOTIFY changed)
  Q_PROPERTY(QString desktopState READ desktopState NOTIFY changed)
  Q_PROPERTY(QString desktopDevice READ desktopDevice NOTIFY changed)
  Q_PROPERTY(bool desktopNeedsReconnect READ desktopNeedsReconnect NOTIFY changed)
  Q_PROPERTY(bool desktopAutoReturn READ desktopAutoReturn NOTIFY changed)
  Q_PROPERTY(bool secureDesktop READ secureDesktop NOTIFY changed)
  Q_PROPERTY(bool canRenewData READ canRenewData NOTIFY changed)
  Q_PROPERTY(int desktopSeconds READ desktopSeconds NOTIFY desktopSecondsChanged)
  Q_PROPERTY(bool selfHosted READ selfHosted NOTIFY changed)
  Q_PROPERTY(QVariantMap account READ account NOTIFY accountChanged)
  Q_PROPERTY(QString accountCheck READ accountCheck NOTIFY changed)
  Q_PROPERTY(QVariantMap serviceProfile READ serviceProfile NOTIFY profileChanged)
  Q_PROPERTY(bool hasLogin READ hasLogin NOTIFY profileChanged)
  Q_PROPERTY(QString route READ route NOTIFY changed)
  Q_PROPERTY(QString routeKind READ routeKind NOTIFY changed)
  Q_PROPERTY(bool localNetwork READ localNetwork NOTIFY changed)
  Q_PROPERTY(QString connectionSummary READ connectionSummary NOTIFY connectionSummaryChanged)
  Q_PROPERTY(bool connected READ connected NOTIFY changed)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(bool canBrowseLan READ canBrowseLan NOTIFY changed)
  Q_PROPERTY(bool checkCodes READ checkCodes NOTIFY changed)
  Q_PROPERTY(bool awaitingPairCode READ awaitingPairCode NOTIFY changed)
  Q_PROPERTY(bool verifyingSaved READ verifyingSaved NOTIFY changed)
  Q_PROPERTY(bool needsHostApproval READ needsHostApproval NOTIFY changed)
  Q_PROPERTY(QString localKey READ localKey NOTIFY changed)
  Q_PROPERTY(bool trusted READ trusted NOTIFY changed)
  Q_PROPERTY(bool personalControl READ personalControl NOTIFY changed)
  Q_PROPERTY(bool appPictureAvailable READ appPictureAvailable NOTIFY changed)
  Q_PROPERTY(bool canSaveDevice READ canSaveDevice NOTIFY changed)
  Q_PROPERTY(QString deviceName READ deviceName NOTIFY changed)
  Q_PROPERTY(QString localName READ localName CONSTANT)
  Q_PROPERTY(QString deviceGroup READ deviceGroup NOTIFY changed)
  Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
  Q_PROPERTY(QVariantMap deviceHome READ deviceHome NOTIFY homeChanged)
  Q_PROPERTY(bool inBackground READ inBackground NOTIFY changed)
  Q_PROPERTY(bool transfersOnly READ transfersOnly NOTIFY changed)
  Q_PROPERTY(bool canHideForTransfers READ canHideForTransfers NOTIFY changed)
  Q_PROPERTY(QObject *sound READ sound CONSTANT)
  Q_PROPERTY(bool fusion READ fusion NOTIFY changed)
  Q_PROPERTY(bool preview READ preview NOTIFY changed)
  Q_PROPERTY(bool paused READ paused NOTIFY changed)
  Q_PROPERTY(bool inputHeld READ inputHeld NOTIFY changed)
  Q_PROPERTY(bool canHoldInput READ canHoldInput NOTIFY changed)
  Q_PROPERTY(bool manuallyPaused READ manuallyPaused NOTIFY changed)
  Q_PROPERTY(bool linkPaused READ linkPaused NOTIFY changed)
  Q_PROPERTY(int grants READ grants NOTIFY changed)
  Q_PROPERTY(bool allScreens READ allScreens NOTIFY changed)
  Q_PROPERTY(QVariantList macScreens READ macScreens NOTIFY macScreensChanged)
  Q_PROPERTY(bool reopenAllScreens READ reopenAllScreens NOTIFY changed)
  Q_PROPERTY(bool desktopLayoutSaved READ desktopLayoutSaved NOTIFY changed)
  Q_PROPERTY(bool canRestoreTiledLayout READ canRestoreTiledLayout NOTIFY changed)
  Q_PROPERTY(bool privacyAvailable READ privacyAvailable NOTIFY changed)
  Q_PROPERTY(QString privacyReason READ privacyReason NOTIFY changed)
  Q_PROPERTY(QString hdIssue READ hdIssue NOTIFY changed)
  Q_PROPERTY(bool privacyOn READ privacyOn NOTIFY changed)
  Q_PROPERTY(bool desktopMatchAvailable READ desktopMatchAvailable NOTIFY changed)
  Q_PROPERTY(bool desktopMatched READ desktopMatched NOTIFY changed)
  Q_PROPERTY(bool desktopRestorePending READ desktopRestorePending NOTIFY changed)
  Q_PROPERTY(QString selectedScreen READ selectedScreen NOTIFY changed)
  Q_PROPERTY(QVariantMap preferences READ preferences NOTIFY changed)
  Q_PROPERTY(QVariantList monitors READ monitors NOTIFY changed)
  Q_PROPERTY(QVariantList screens READ screens NOTIFY changed)
  Q_PROPERTY(QVariantList entries READ entries NOTIFY catalogChanged)
  Q_PROPERTY(bool hasFusionWindow READ hasFusionWindow NOTIFY catalogChanged)
  Q_PROPERTY(bool hasPendingDialog READ hasPendingDialog NOTIFY catalogChanged)
  Q_PROPERTY(QVariantList clients READ clients NOTIFY clientsChanged)
  Q_PROPERTY(QString currentAction READ currentAction NOTIFY changed)
  Q_PROPERTY(bool agentsPaused READ agentsPaused NOTIFY changed)
  Q_PROPERTY(bool singleAgent READ singleAgent NOTIFY changed)
  Q_PROPERTY(qint64 agentDeadline READ agentDeadline NOTIFY changed)
  Q_PROPERTY(bool canHandOff READ canHandOff NOTIFY changed)
  Q_PROPERTY(QString layoutDisplay READ layoutDisplay NOTIFY changed)
  Q_PROPERTY(bool layoutChanging READ layoutChanging NOTIFY changed)
  Q_PROPERTY(bool layoutPending READ layoutPending NOTIFY changed)
  Q_PROPERTY(int layoutDuration READ layoutDuration NOTIFY changed)
  Q_PROPERTY(bool panelExcluded READ panelExcluded NOTIFY changed)
  Q_PROPERTY(QString fusionTarget READ fusionTarget NOTIFY changed)
  Q_PROPERTY(int hdScale READ hdScale NOTIFY changed)
  Q_PROPERTY(bool hdMatched READ hdMatched NOTIFY changed)
  Q_PROPERTY(bool layoutLocked READ layoutLocked NOTIFY changed)
  Q_PROPERTY(QStringList activity READ activity NOTIFY changed)
  Q_PROPERTY(QVariantList shortcuts READ shortcuts NOTIFY shortcutsChanged)
  Q_PROPERTY(bool creatingShortcut READ creatingShortcut NOTIFY shortcutBusyChanged)
public:
#ifdef ZP_FIXTURE_BINARY
  explicit Viewer(const QTemporaryDir *profile = nullptr);
#else
  Viewer();
#endif
  explicit Viewer(const QTemporaryDir &offlineProfile);
  ~Viewer();
  SoundCenter *sound() { return &soundCenter; }
  QVariantMap video() const;
  QObject *connectionCheck() { return &diagnostic; }
  QObject *updates() { return &releases; }
  QObject *deviceGroups() { return &groupBook; }
  Q_INVOKABLE void checkConnection();
  bool incompatible() const { return peerProtocol == 0; }
  QString diagnostics() const;
  QVariantMap startup() const;
  bool opening() const {
    return connectionClock.isValid() && !milestones.contains("display") &&
           !milestones.contains("background");
  }
  Q_INVOKABLE qint64 openingTime() const {
    return opening() ? connectionClock.elapsed() : 0;
  }
  Q_INVOKABLE QVariantMap reconnectProgress() const;
  Q_INVOKABLE void cancelOpening();
  Q_INVOKABLE QString previewStats();
  Q_INVOKABLE void closeStatsPreview() { liveStatsPreview.clear(); }
  Q_INVOKABLE bool exportStats();
  bool hasLastDiagnostics() const { return !lastDiagnostics.isEmpty(); }
  QString lastRouteKind() const { return archivedRoute; }
  bool failedStartup() const {
    return !startupDismissed && hasLastDiagnostics() && milestones.contains("stopped");
  }
  Q_INVOKABLE void dismissStartup();
  Q_INVOKABLE void forgetDiagnostics();
  QVariantList recentSessions() const { return sessionSummaries; }
  QVariantMap deviceSessions() const;
  Q_INVOKABLE void clearSessionHistory();
  QObject *sharing() { return &dataControls; }
  QObject *transfers() { return &fileCenter; }
  QObject *documents() { return &documentCenter; }
  QObject *drops() { return &dropCenter; }
  void attachDrops(QWindow *window) { dropCenter.attach(window); }
  StartMenuBridge &localStartMenu() { return startMenu; }
  bool hasFusionWindow() const;
  bool hasPendingDialog() const { return pendingDialogId() != 0; }
  Q_INVOKABLE bool showPendingDialog();
  Q_INVOKABLE bool showWindowsStart() { return startMenu.showFromMenu(); }
  void receiveFiles(QList<QUrl> urls) {
    documentCenter.receiveFiles(std::move(urls));
  }
  QString startupIssue() const;
  QString localAddress() const;
  Q_INVOKABLE QStringList localAddresses() const;
  QStringList nearby() const { return addresses; }
  bool finding() const { return discovery && scanning; }
  bool reversePairing() const { return !selfHosted() && endpoint.startsWith("listen@"); }
  Q_INVOKABLE QString pairEndpoint(QString text) const;
  QString reverseEndpoint() const {
    return opening() && !connected() && reversePairing() && peerKey.isEmpty()
               ? pairEndpoint(endpoint.mid(7)) : QString{};
  }
  Q_INVOKABLE void observeDevices(bool enabled);
  Q_INVOKABLE void refreshDeviceList();
  Q_INVOKABLE void findHosts(bool start);
  static QString advertised(const QByteArray &message,
                            const QHostAddress &sender,
                            const QList<QNetworkAddressEntry> &local);
  static bool activeTrust(const QVariantMap &item, qint64 now);
  bool needsLanAddress() const { return note == missingLanAddress; }
  QString status() const {
    if (desktopPause)
      return QStringLiteral("Windows 已切换桌面，共享已暂停");
    if (linkPaused())
      return QStringLiteral("控制响应超时，已暂停远程操作");
    if (viewerHold && !hostPaused)
      return QStringLiteral("已在 Mac 暂停操作");
    if (suspended)
      return manualPause ? QStringLiteral("Windows 已暂停远程操作")
                         : QStringLiteral("Windows 本机正在操作");
    if (resume.id && reselectAfterLink && !reselectAfterLocal)
      return QStringLiteral("网络已恢复，正在更新画面");
    return note;
  }
  QString route() const { return path; }
  QString routeKind() const;
  bool localNetwork() const { return peer && peer->localNetwork(); }
  QString connectionSummary() const { return connectionLine; }
  bool connected() const { return epoch != 0; }
  bool busy() const {
    return bool(peer) || loadingKey || service || (recovery && !recovery->issuing);
  }
  bool canBrowseLan() const {
    return !busy() || idleLobby() ||
           (loginRetry.isActive() && !peer && !service && !loginAttempt && !recovery &&
            accountInfo.value("state") == "offline");
  }
  bool selfHosted() const { return !accountDomain.isEmpty(); }
  // Presentation only. A saved profile is not proof of a signed-in account.
  QString accountCheck() const {
    if (startupLoginQueued && hasLogin() && !busy())
      return QStringLiteral("restore");
    if (!loginAttempt || accountInfo.value("state") == "pending")
      return {};
    return usingRecord ? QStringLiteral("restore") : QStringLiteral("signin");
  }
  QVariantMap account() const;
  Q_INVOKABLE void signIn(QString origin, QString pin, QString login,
                          QString password, QString mode, QString node,
                          bool extended, QVariantMap options = {});
  Q_INVOKABLE bool resumeLogin();
  Q_INVOKABLE void signOut();
  Q_INVOKABLE void forgetServer();
  bool hasLogin() const { return !loginRecord.isEmpty(); }
  QVariantMap serviceProfile() const {
    const auto &p = savedServer;
    auto form = p.form();
    if (!form.isEmpty())
      form.insert("link", zeph::fields::share(p.origin, p.pin, p.mode, p.node));
    return form;
  }
  Q_INVOKABLE QVariantMap importServer(QString text) const {
    return zeph::fields::serverLink(text);
  }
  Q_INVOKABLE void accountCommand(QVariantMap args);
  bool checkCodes() const {
    return peer && !peerKey.isEmpty() && !confirmedPair;
  }
  bool trusted() const { return connected() && remembered; }
  bool personalControl() const {
    return trusted() && personalPair && !watchOnly && !agentLink && !newApproval;
  }
  bool verifyingSaved() const { return !connected() && quickPair; }
  bool needsHostApproval() const { return !connected() && localConfirmation; }
  QString localKey() const { return keyHint; }
  Q_INVOKABLE void confirmPeer();
  bool awaitingPairCode() const {
    return nearbyPair && !pairChallenge.isEmpty() && !awaitingReceipt && !pairVerified && !connected();
  }
  Q_INVOKABLE bool submitPairCode(QString digits);
  bool inBackground() const { return hiddenView; }
  bool transfersOnly() const { return fileView; }
  bool canHideForTransfers() const;
  Q_INVOKABLE bool hideForTransfers();
  QString deviceName() const;
  QString localName() const;
  QString deviceGroup() const;
  QVariantList devices() const;
  QVariantMap deviceHome() const;
  struct MenuDevice {
    QString id, name;
    bool control{}, desktop{}, bothViews{}, pinned{};
    qint64 last{};
    bool hd{};
    QString profile;
    bool launch{};
    QString catalog;
    QString presentation; // Local display choices only. Never an authorization target.
  };
  QList<MenuDevice> menuDevices(bool all = false) const;
  Q_INVOKABLE QVariantList libraryDevices(bool recentOnly = false) const;
  Q_INVOKABLE bool connectLibrary(QString id, QString item);
  Q_INVOKABLE void cancelLibraryLaunch();
  Q_PROPERTY(QString requestedApp READ requestedApp NOTIFY libraryRequestChanged)
  QString requestedApp() const { return libraryRequest.title; }
  void openMenuDevice(const QString &id, bool watch, bool desktop,
                      const QString &initialView = {});
  bool appPictureAvailable() const { return supportsWindowPicture && personalControl(); }
  struct TrayItem {
    QString label;
    QByteArray image;
    bool fallback{};
  };
  bool trayAvailable() const;
  const QMap<QString, TrayItem> &trayItems() const { return tray; }
  bool openingTrayItem() const { return !trayRequest.isEmpty(); }
  bool trayFailed() const { return trayError; }
  void refreshTray();
  void openTray(const QString &key);
  bool canSendSas() const;
  Q_INVOKABLE void editDevice(QString key, QString label, bool pinned);
  Q_INVOKABLE bool selectDeviceView(QString id, QString view);
  Q_INVOKABLE void connectHome(QString binding, QString lanKey, QString route,
                               bool watch, QString view, bool fresh, uint onceLimit = 0);
  bool canSaveDevice() const;
  Q_INVOKABLE bool saveDevice(QString label, QString group);
  Q_INVOKABLE void forget(QString key);
  Q_INVOKABLE void reconnect(QString key);
  Q_INVOKABLE void connectDevice(QString key, bool watch, QString view,
                                 bool requestApproval = false, uint onceLimit = 0);
  Q_INVOKABLE void pairDevice(QString address, bool watch, bool once = false);
  Q_INVOKABLE void pinDevice(QString key);
  Q_INVOKABLE void pinApp(QString app);
  QVariantList shortcuts() const;
  bool creatingShortcut() const { return !creatingKey.isEmpty(); }
  // The key identifies an existing shortcut or a pending job. For new
  // entries, wait for shortcutFinished before opening a file or reporting success.
  Q_INVOKABLE QString createShortcut(QString app);
  Q_INVOKABLE bool removeShortcut(QString key);
  Q_INVOKABLE bool revealShortcut(QString key = {});
  Q_INVOKABLE bool repairShortcut(QString key, bool updateOnly = false);
  Q_INVOKABLE QString openShortcut(QString key, bool openAfterConnect = false);
  Q_INVOKABLE bool openShortcutHere(QString key, QString choice);
  bool requestShortcut(QString file, QList<QUrl> documents = {}, bool confirmed = false);
  Q_INVOKABLE void setBackground(bool enabled);
  Q_INVOKABLE void appPreference(QString app, QString key, QVariant value);
  Q_INVOKABLE void restoreAppDefaults(QString app);
  Q_INVOKABLE bool hasSavedWindowLayout(QString app) const;
  Q_INVOKABLE bool forgetWindowLayout(QString app);
  Q_INVOKABLE QVariantMap appPreferences(QString app) const;
  bool fusion() const { return isFusion; }
  bool preview() const { return isPreview; }
  bool paused() const { return suspended; }
  bool inputHeld() const { return viewerHold; }
  bool canHoldInput() const {
    return connected() && !agentLink && !watchOnly && !desktopPause &&
           !hiddenView && !onSecureDesktop && !isPreview &&
           (rights & zeph::Input) && (!suspended || viewerHold);
  }
  Q_INVOKABLE void holdInput(bool enabled);
  bool manuallyPaused() const { return suspended && manualPause; }
  bool linkPaused() const {
    return suspended && (linkPause || viewerPulse.waiting()) && !manualPause;
  }
  int grants() const { return int(rights); }
  bool justAdjustedPicture() const { return !pictureChange.hasExpired(); }
  bool canAdjustPicture() const {
    return connected() && supportsMedia && !inBackground() && !secureDesktop() &&
           !agentLink && (rights & (zeph::Desktop | zeph::Fusion));
  }
  void selectPicturePreset(const QString &name);
  Q_INVOKABLE void requestPictureSetting(QString key, QVariant value);
  void resolvePictureChoice(qint64 ticket, bool accept);
  bool allScreens() const { return multi; }
  QVariantList macScreens() const { return localOutputs; }
  bool reopenAllScreens() const;
  Q_INVOKABLE void setReopenAllScreens(bool enabled);
  Q_INVOKABLE bool routeScreen(QString display, QString identity, QString output);
  Q_INVOKABLE bool moveMacWindow(QVariantMap item, QString output);
  bool desktopLayoutSaved() const;
  bool canRestoreTiledLayout() const;
  Q_INVOKABLE bool restoreTiledLayout();
  Q_INVOKABLE bool saveDesktopLayout();
  Q_INVOKABLE void tileDesktops();
  bool privacyAvailable() const;
  QString privacyReason() const;
  QString hdIssue() const;
  bool privacyOn() const { return curtainOn; }
  bool desktopMatchAvailable() const;
  bool desktopMatched() const { return desktopAdjusted; }
  bool desktopRestorePending() const { return restoreScreen; }
  Q_INVOKABLE void setPrivacy(bool on);
  Q_INVOKABLE void setDesktopMatch(bool on);
  QString selectedScreen() const { return displayedScreen; }
  QVariantMap preferences() const { return prefs; }
  QVariantList monitors() const;
  QVariantList screens() const;
  QVariantList entries() const;
  Q_INVOKABLE QVariantList catalogEntries() const { return entries(); }
  Q_INVOKABLE QString appIcon(const QString &key) const {
    return icons.value(key);
  }
  QString nativeIcon(const QString &key) const;
  QVariantList clients() const { return broker.clients(); }
  QString currentAction() const { return pending.action; }
  QStringList activity() const { return audit; }
  bool agentsPaused() const { return automationPaused; }
  bool singleAgent() const { return agentLink.has_value(); }
  qint64 agentDeadline() const { return agentLink ? qint64(agentLink->until) : 0; }
  bool canHandOff() const;
  Q_INVOKABLE QString handOffAgent(QString name, bool input, bool capture);
  QString layoutDisplay() const { return movedDisplay; }
  bool layoutChanging() const { return layoutState == "preparing" || layoutState == "restoring"; }
  bool layoutPending() const { return layoutState == "pending"; }
  int layoutDuration() const { return layoutMs; }
  bool panelExcluded() const { return privateOverlay; }
  Q_INVOKABLE quint64 moveToDisplay(int id, QString screen);
  Q_INVOKABLE quint64 restoreLayout();
  Q_INVOKABLE QString enableAgent(QString name, bool input, bool capture,
                                  QVariantList ids);
  Q_INVOKABLE void disableAgent(QString key);
  Q_INVOKABLE void pauseAgents(bool value);
  Q_INVOKABLE void connectHost(QString address);
  void workspaceWillSleep();
  void workspaceDidWake();
  void networkChanged(bool available, bool constrained);
  Q_INVOKABLE void disconnectHost();
  Q_INVOKABLE void endSession();
  Q_INVOKABLE void resumeDesktop();
  Q_INVOKABLE void dismissDesktop();
  Q_INVOKABLE void sendSas();
  bool secureDesktop() const { return onSecureDesktop; }
  bool canRenewData() const;
  Q_INVOKABLE bool renewSessionData();
  QString desktopDevice() const;
  QString desktopState() const;
  bool desktopNeedsReconnect() const;
  bool desktopAutoReturn() const;
  int desktopSeconds() const { return remainingDesktopSeconds; }
  Q_INVOKABLE void switchMode();
  Q_INVOKABLE void planFusion(bool enter);
  Q_INVOKABLE bool chooseFusion(QString screen, int scale = -1);
  Q_INVOKABLE void useStandardFusion();
  int hdScale() const;
  bool hdMatched() const { return displayMatched; }
  void setHdScale(int scale);
  QString fusionTarget() const;
  bool layoutLocked() const { return localRestore; }
  Q_INVOKABLE void selectDisplay(QString display);
  Q_INVOKABLE void showDesktop(QString display, bool temporary, bool all);
  Q_INVOKABLE void hidePreview();
  Q_INVOKABLE void setPreference(QString key, QVariant value);
  Q_INVOKABLE QString keyRuleError(QString from, QString to,
                                   QVariantMap existing) const;
  bool validateKeys(const QString &key, QVariant &value) const;
  Q_INVOKABLE void localAction(QString kind, int id);
  void surfaceNotice(int source, const QString &text);
  Q_INVOKABLE void selectEntry(QVariantMap entry);
  Q_INVOKABLE bool runAsAdministrator(QVariantMap entry);
  Q_INVOKABLE bool closeEntry(QVariantMap entry);
  Q_PROPERTY(bool canSaveWorkspace READ canSaveWorkspace NOTIFY changed)
  Q_PROPERTY(bool canSwitchWorkspace READ canSwitchWorkspace NOTIFY changed)
  Q_PROPERTY(QString restoringWorkspace READ restoringWorkspace NOTIFY workspacesChanged)
  Q_PROPERTY(QVariantMap workspaceProgress READ workspaceProgress NOTIFY workspacesChanged)
  Q_PROPERTY(QVariantList workspaceIssues READ workspaceIssues NOTIFY workspacesChanged)
  QString restoringWorkspace() const { return work.name; }
  QVariantMap workspaceProgress() const;
  QVariantList workspaceIssues() const;
  bool canSaveWorkspace() const;
  bool canSwitchWorkspace() const;
  Q_INVOKABLE QVariantList workspaceChoices();
  Q_INVOKABLE QVariantList workspaces(QString device = {}) const;
  Q_INVOKABLE bool saveWorkspace(QString name, QStringList selections, QString edit = {},
                                 bool updateLayout = false);
  Q_INVOKABLE bool removeWorkspace(QString name);
  Q_INVOKABLE bool restoreWorkspace(QString name, QString device = {}, QString choice = {});
  Q_INVOKABLE bool retryWorkspaceApp(QString key);
  Q_INVOKABLE void clearWorkspaceIssues();
  Q_INVOKABLE void cancelWorkspace();
signals:
  void workspacesChanged();
  void workspaceResult(int total, int skipped);
  void changed();
  void desktopSecondsChanged();
  void accountChanged();
  void profileChanged();
  void videoChanged();
  void sessionHistoryChanged();
  void pictureNoticeChanged(QString detail);
  void displayNotice(QString reason);
  void desktopLayoutResult(bool saved);
  void macWindowMoved(bool placed);
  void pictureDecisionRequired(qint64 ticket, bool software, QString detail);
  void connectionSummaryChanged();
  void startupChanged();
  void catalogChanged();
  void libraryRequestChanged();
  void libraryUnavailable();
  void appIconChanged(const QString &key);
  void devicesChanged();
  void macScreensChanged();
  void trayChanged();
  void trayActivated();
  void connectingToCard(QString key, bool watch, QString view, bool requestApproval);
  void localAddressChanged();
  void homeChanged();
  void clientsChanged();
  void agentScopeExpired(QString reason);
  void shortcutsChanged();
  void shortcutBusyChanged();
  void shortcutFinished(bool saved);
  void shortcutRequested(QString key);
  void codesReady();
  void fusionChoiceNeeded(bool enter);
  void showWorkspace(int section);
  void desktopDestination(QString target);
  void windowPreferencesRequested(QString uid);
  void launchActivity(bool opening, bool missingWindow);
  void adminNotice(QString reason);
  void firstPicture();
  void operationFinished(const QJsonObject &ack);

private:
  struct Agent {
    struct Resize {
      quint64 op{};
      qint64 token{};
    };
    std::unique_ptr<QTemporaryDir> staging;
    QProcess signer, process;
    QDeadlineTimer retirement{0};
    bool starting{};
    QString app;
    zeph::FrameMemory shared;
    QMap<int, zeph::Frame> frames;
    QMap<int, Resize> resizes;
    QSet<qint64> displayed;
    int previous = 0, windowCount = 0;
    qint64 outstanding = 0, shownTrack = 0;
    quint32 frameSerial = 0;
    QSet<qint64> decoded;
    bool busy = false, fairTurn = false;
#ifdef ZP_FIXTURE_BINARY
    int probe = -1;
    QJsonObject checkReadback;
#endif
  };
#ifdef ZP_FIXTURE_BINARY
  std::function<int(const zeph::Frame &)> frameMarker;
  std::function<void(qint64, int)> layerProbe;
  std::function<bool(int)> yieldProbe;
  bool simulateNoDecoder{};
  std::function<void(qint64, int)> dispatchProbe;
#endif
  QTimer timer;
  std::shared_ptr<void> presentation;
  std::shared_ptr<std::atomic_bool> mediaNotice, controlNotice;
  uint64_t pollStartedMs{}, probeWaitMs{};
  std::optional<unsigned> probeReception;
  qint64 probeAtMs{-1};
  QString probeHostStep;
  int probeHostMs{};
  bool needsActivity(bool realtime) const {
    return realtime || (connected() && viewerPulse.enabled() && !hiddenView &&
                        !desktopPause && !manualPause);
  }
  QDeadlineTimer activeMedia{0};
  bool controlWakes{}, ticking{};
  AgentBridge broker;
  QStringList audit;
  bool automationPaused{};
  struct Pending {
    QString key, action;
    quint64 op{};
    AgentBridge::Done done;
    QByteArray image;
    QDeadlineTimer expiry;
    bool writing{};
    int target{};
  } pending;
  const bool offlineCheck{};
  void initializeWorkspace();
  void setupAutomation();
  void automationCall(QString client, QJsonObject args, AgentBridge::Done done);
  void automationReply(const QJsonObject &j);
  void cancelAutomation(QString why, bool notify = true);
  void finishAutomation(QJsonObject value);
  void automationTick();
  void readAX(Agent &a, QJsonObject request);
  QTemporaryDir bundles;
  std::unique_ptr<zeph::Peer> peer;
  TransferCenter fileCenter;
  DocumentCenter documentCenter{*this};
  DataControls dataControls{fileCenter};
  DropCenter dropCenter{*this};
  SoundCenter soundCenter;
  std::unique_ptr<zeph::StillReceiver> detail;
  QMap<qint64, qint64> held;
  QMap<qint64, int> interest;
  QSet<qint64> retiredForWake, videoSeen;
  QMap<qint64, int> stalledVideo;
  QMap<qint64, quint64> shown;
  struct DelaySample {
    zeph::BacklogReport report;
    int peak{-1};
  };
  QMap<qint64, DelaySample> delays;
  bool supportsMedia{}, supportsDelay{}, supportsWindowPicture{};
  QElapsedTimer reportTime, controlTime, powerTime, controlAge;
  std::shared_ptr<std::atomic_int> pendingPower;
  bool battery{};
  bool networkAvailable{true}, lowDataMode{}, retryLoginOnPath{};
  QJsonObject lastMediaOptions;
  void refreshPower();
  bool applyPower();
  QString connectionLine;
  void updateConnectionSummary();
  qint64 lastControlMs{-1}, lastCpu{}, lastHostTime{}, lastReport{};
  double lastHostCpu{-1};
  quint64 controlProbe{};
  ConnectionCheck diagnostic;
  ReleaseCenter releases;
  DeviceGroups groupBook;
  bool canOfferRelease{}, canStageRelease{};
  QString peerBuild;
  int peerProtocol{-1};
  ReleaseCenter::ProtocolRange remoteRange{};
  bool healthVersion{}, checkSawHost{};
  QVariantList series, routeHistory;
  QElapsedTimer routeClock;
  void selectedRoute(const QString &value);
  QVariantMap videoView;
  struct DisplayState { bool metal{}, edr{}; int hz{}; bool edrCapable{}; };
  struct PictureChoice {
    qint64 ticket;
    quint64 epoch;
    quint32 request;
    QString key;
    QVariant value;
    QString software;
  };
  qint64 pictureTicket{};
  std::optional<PictureChoice> pictureChoice;
  QVariantMap pictureInfo;
  void checkPictureSetting(QString key, QVariant value, const QString &accepted = {});
  void dismissPictureChoice();
  quint32 pictureRequest{1};
  QDeadlineTimer pictureChange{0};
  QSet<QString> shownNotices;
  void evaluatePicture(const QJsonObject &report, const QVariantMap &stream,
                       const QString &format);
  QHash<qint64, DisplayState> displayState;
  QHash<qint64, unsigned> receivedChroma;
  QElapsedTimer connectionClock, requestClock;
  RecentPerformance recent;
  ControlHistory controlHistory;
  qint64 lastRecentReport{};
  RecentPerformance::Bucket *recentSample();
  QVariantMap milestones, remoteMilestones;
  QString liveStatsPreview; // Rendered once, only while reviewing a live report.
  bool startupDismissed = false;
  QVariantList sessionSummaries;
  QStringList sessionOwners;
  QString lastDiagnostics; // Final redacted report after disconnect.
  QString archivedRoute; // Candidate types and protocol only.
  quint64 firstInput{};
  void startConnection();
  void inheritRequest(const QElapsedTimer &origin);
  void stopConnection();
  void recordStage(const QString &key);
  QMap<qint64, QVariantMap> previousStats;
  int codecChoice() const;
  void addVideoChoices(QJsonObject &msg) const;
  void receivedVideo(qint64 track, unsigned backlogMs);
  static int pictureProfile(const QString &name);
  void configureVideo(bool refreshOnly = false);
  bool permitsStill(uint64_t, int, int) const;
  void clearVideo(bool all);
  void sendInterest(const QJsonObject &row, int level);
  void retryWake(const QJsonObject &row, qint64 generation);
  void updateInterest(const QJsonObject &row, int level);
  void retireVideo(qint64 track);
  void mediaTick();
  void mediaEvent(const QJsonObject &event);
  inline static const QString missingLanAddress =
      QStringLiteral("没有可用的局域网地址。同一网络可重新查找，异地请用账号连接。");
  QString note = QStringLiteral("等待连接"), path, device, endpoint;
  bool isFusion = false, hiddenView = false;
  bool fileView = false, supportsFileView = false;
  void closeDesktop();
  bool isPreview = false, suspended = false, multi = false;
  bool hostPaused{}, manualPause{}, linkPause{}, focusProtocol{}, retakeOffered{};
  bool viewerHold{};
  bool canRetake() const {
    return focusProtocol && retakeOffered && hostPaused && suspended && !viewerHold &&
           !manualPause && !linkPause && !viewerPulse.waiting() &&
           !reselectAfterDesktop && !hiddenView && !agentLink && !watchOnly &&
           (rights & zeph::Input);
  }
  struct ResumeTarget {
    int id{};
    qint64 track{}, geometry{};
    quint32 serial{}, version{};
    bool displayed{};
    QDeadlineTimer deadline;
  } resume;
  void resumeDisplayed(qint64 track, quint32 serial);
  void finishResume();
  quint64 retakeOp{};
  bool reselectAfterLink{};
  bool reselectAfterLocal{};
  bool reselectAfterDesktop{};
  struct FocusCheck {
    bool afterDialog{};
    QString launchApp;
    QDeadlineTimer until{0};
    int firstWindow{};
    bool needed(const QString &app) const {
      return afterDialog || (!launchApp.isEmpty() && app == launchApp && !until.hasExpired());
    }
  } typingFocus;
  QString desktopRefusal;
  bool needsTarget() const { return reselectAfterLink || reselectAfterLocal; }
  qint64 localControlHolds{}, manualControlHolds{};
  qint64 localDialogMoves{};
  zeph::ViewerPulse viewerPulse;
  qint64 viewerGeneration{};
  QSet<int> releaseOnPause;
  quint64 ignoreInputThrough{};
  uint32_t rights{}, inputVersion{};
  bool separatePointer{};
  int pointerTarget{};
  QString displayedScreen;
  QString movedDisplay;
  QString layoutState;
  int layoutLeft{}, layoutMs{};
  bool privateOverlay{};
  bool supportsPrivacy{}, privacyBlocked{}, curtainOn{}, privacyMouseOnly{}, supportsMatch{}, desktopAdjusted{}, restoreScreen{};
  quint64 screenRequest{};
  QString privacyFailure;
  void privacyRefused(const QString &reason);
  void requestScreenChange(QJsonObject packet);
  bool addDesktopTarget(QJsonObject &packet, const QString &target, bool virtualOnly) const;
  void applyScreenState(const QJsonObject &packet);
  void confirmScreenChange(const QJsonObject &packet);
  QMap<QString, QJsonObject> displayInfo;
  QVariantList localOutputs;
  QTimer outputRefresh, reopenDisplays;
  bool resumeMultiple{};
  QStringList resumeOutputs;
  QDeadlineTimer displayGrace;
  QStringList desktopIdentities(bool all) const;
  QString matchingDisplay(const QStringList &identities) const;
  void cancelDisplayRestore();
  void initializeScreens();
  void refreshScreens();
  QString outputPath(const QString &display = {}) const;
  QString macLayoutId() const;
  QString outputGroup() const;
  void desktopLayoutReceipt(const QJsonObject &reply);
  bool storeDesktopLayout(const QJsonObject &frames);
  qint64 desktopSnapshotSerial{};
  QString captureGroup;
  QString tiledGroup;
  QVariantMap beforeTiling;
  void takeDesktopFrames(const QString &group, QVariantMap &saved);
  QString savedFrameKey(const QString &app, int slot) const;
  QVariantMap savedMacFrame(const QString &key) const;
  QJsonObject desktopRoutes() const;
  QString outputFor(const QString &key) const;
  QSet<QString> parked;
  QString solo;
  bool filtered(const QString &app) const;
  void focusApp(const QString &app);
  QVariantMap prefs;
#ifdef ZP_FIXTURE_BINARY
  QSettings settings;
#else
  QSettings settings{QStringLiteral("org.zephpane"), QStringLiteral("viewer")};
#endif
  QString deviceKey() const;
  QString presentationLan;
  QString sessionCardBinding() const;
  QString linkedCard(const QString &id, const QVariantMap &local) const;
  void setCardName(const QString &binding, const QString &lan, const QString &label, QVariant pin = {});
  QString linkedPresentation(const QString &binding, const QString &key,
                             const QString &candidate = {}) const;
  QString presentationProfile() const;
  QString appPresentationKey(const QString &app) const;
  int appOpenTarget(const QString &app, int suggested) const;
  QString accountPresentationId(const QString &remoteKey) const;
  bool routeMatches(const QString &pub, const QString &binding, const QString &proof) const;
  QString creatingKey;
  QString shortcutRoot() const;
  QString shortcutKey(const QString &app) const;
  void refreshFinderShortcuts();
  QString saveShortcut(const QVariantMap &row, const QString &app, bool repairing, bool updateOnly = false);
  QStringList shortcutTypes(const QVariantMap &row) const;
  bool publishShortcuts(QMap<QString, QVariantMap> changes,
                        std::function<bool()> valid, std::function<void()> commit);
  QString shortcutFile(QString key) const;
  bool validShortcut(QString key) const;
  QString linkedShortcutApp(const QVariantMap &row) const;
  QString shortcutChoice(const QString &key) const;
  bool matchesLaunchShortcut(const QString &app) const;
  QVariantMap shortcutAccount(QString device) const;
  bool savedDocumentAccess(const QString &device) const;
  QString connectShortcut(QString key, bool documents);
  QString connectSavedApp(const QString &device, const QString &appToken, bool documents);
  QString appKey(QString app) const;
  void applyAppPreferences(const QString &app, bool updateLayout);
  void remember(QString app);
  void catalogItem(QJsonObject app);
  void catalogArtwork(const QJsonObject &image);
  // In-memory launcher suggestions only. No open-window or document titles.
  QMap<QString, QVariantList> libraryCache;
  struct LibraryRequest {
    QString profile, app, title;
    QDeadlineTimer expires{0};
    QString shortcut{};
    std::optional<QDeadlineTimer> windowGrace{};
  } libraryRequest;
  // A desktop-first handshake can briefly precede the requested Fusion
  // catalog. Wait only for that switch, never across a later manual change.
  struct FusionIntent {
    quint64 op{};
    QDeadlineTimer expires;
  };
  std::optional<FusionIntent> fusionIntent;
  quint64 requestModeChange();
  void stopPendingOpen(bool failed);
  void rememberLibrary();
  void activateLibraryRequest();
  QMap<qint64, QJsonObject> pendingArtwork;
  struct CatalogEntry {
    QJsonObject row;
    QString app, name, uid;
    int id;
    qsizetype recent;
    bool pinned, open;
  };
  QList<CatalogEntry> rankedEntries() const;
  QMap<QString, QString> icons, keywords;
  QMap<QString, TrayItem> tray;
  QString trayRequest;
  bool mirrorTray{}, trayError{};
  quint64 trayOperation{};
  void clearTray();
  void trayEvent(const QJsonObject &j);
  void finishTray(bool opened);
  QMap<int, QString> windowKeywords;
  bool catalogDirty = false;
  StartMenuBridge startMenu{*this};
  void loadConnection(QString address, QString expected, bool watch = false,
                      QString view = {}, bool requestApproval = false,
                      bool nearby = false, bool once = false, uint onceLimit = 0);
  void identityTimeout(quint64 ticket);
  bool stopUnansweredLan(quint64 ticket);
  bool hasOnlineAlternative() const;
  QPointer<QThread> identityWorker;
  void saveView();
  void storeViewChoice(const QString &id, const QString &view);
  void shareDisplayHint(const QVariantMap &row, const QString &route);
  QString macFrameKey(const QJsonObject &row, QString *writeKey = nullptr);
  QJsonObject sourceForAgent(const QJsonObject &row);
  void rememberMacFrame(const QJsonObject &row, const QJsonObject &message,
                        const QString &app);
  void expiredPair();
  static QString lanAddress(const QString &address);
  static QList<QNetworkAddressEntry> lanInterfaces();
  void beginPeer(QString address, const zeph::DeviceKey &identity);
  bool acceptKey(QString code);
  bool bindDevice(const QJsonObject &reset);
  bool loadingKey{}, persistentKey{}, oneTimePair{}, confirmedPair{}, quickPair{},
      remembered{};
  quint64 keyRequest{};
  QString keyHint, peerKey, peerHostName, expectedKey, comparison, pairAlias;
  qint64 trustSince{};
  int trustDays{};
  quint32 trustScope{};
  bool watchOnly{}, newApproval{}, retainable{}, legacyScope{}, presented{};
  uint32_t sessionLimit{}; // Optional, narrower ceiling for a single attended request.
  bool personalPair{}, nearbyPair{}, awaitingReceipt{}, pairVerified{}, localConfirmation{};
  QString pairChallenge;
  zeph::PairCode pairCode;
  QString requestedView, hostAddress;
  quint32 requestedHdUpgrade{};
  QString hdFallback;
  QSet<int> hdUnmoved;
  void hdMoveResult(int id, bool arrived);
  void reportHdFallback(const QString &reason);
  void checkFusionTarget();
  struct LastPresence {
    qint64 stamp{};
    QString address;
    QDeadlineTimer expires;
  };
  QMap<QString, LastPresence> presence;
  // Display deadline only. Actual authorization revalidates both receipts.
  mutable qint64 earliestExpiry{};
  static void describeReceipt(QVariantMap &, const QVariantMap &, qint64);
  QString liveEndpoint(const QString &key) const;
  bool recordPresence(const QByteArray &data, QHostAddress from,
                      const QList<QNetworkAddressEntry> &local, qint64 now);
  void closeDiscovery();
  void openDiscovery(bool manual, quint16 port = 48733);
  QUdpSocket *discovery{};
  bool scanning{};
  int presenceBudget{};
  QDeadlineTimer budgetWindow;
  std::unique_ptr<zeph::ServiceClient> service;
  // When an independent LAN session uses the viewer, retain only the
  // idle service lobby. Never carry its keys or grants into the LAN peer.
  struct Lobby {
    std::unique_ptr<zeph::ServiceClient> client;
    QString domain, hint;
    QVariantMap info;
    bool extended{}, saved{}, retry{};
    explicit operator bool() const { return bool(client) || retry; }
  } lobby;
  bool idleLobby() const;
  void parkLobby();
  void restoreLobby();
  mutable QHash<QString, bool> routeChecks;
  static QString accountKey(const QString &token);
  QString accountDomain, expectedBinding;
  bool accountExtended{};
  zeph::ServiceProfile savedServer;
  std::shared_ptr<zeph::ServiceLogin> loginAttempt;
  QString loginRecord;
  QTimer loginRetry;
  quint64 storageGeneration{};
  int loginFailures{}, lobbyFailures{};
  void returnAccount();
  void releaseClient();
  bool usingRecord{}, startupLoginQueued{};
#ifdef ZP_VIEWER_BINARY
  std::shared_ptr<zeph::DeviceKey> fixtureAccountKey;
  QByteArray fixtureLogin;
#endif
  void loadServiceProfile();
  void openLogin(QString password, bool restoring);
  void saveLogin(const QJsonObject &status);
  void eraseLogin(bool clearServer);
  bool retryLogin(const std::string &reason);
  QString trustRecord() const;
  QVariantMap accountReceipt(const QString &binding, const QString &key) const;
  void refreshAccountTrust();
  qint64 accountExpiry{};
  QVariantMap accountInfo;
  bool currentAccountTarget(const QVariantMap &args) const;
  bool prepareAccountConnection(QVariantMap &args);
  void accountTick();
  void accountStatus(const std::string &json);
  void accountError(const std::string &reason);
  QStringList addresses;
  QDeadlineTimer pairTimeout;
#ifdef ZP_VIEWER_BINARY
  std::unique_ptr<zeph::DeviceKey> memoryKey;
  bool testLoopbackTurn{};
#endif
  void applyAccess(const QJsonObject &j);
  void applyInputBoundary(bool wasSuspended, uint32_t priorVersion);
  void checkPulse(uint64_t now, uint64_t token = 0, uint64_t confirmed = 0,
                  unsigned timeoutMs = 0, int transportDown = -1,
                  uint64_t sendGap = 0, uint64_t arrivalMs = 0,
                  const QJsonObject &probe = {});
  quint64 layoutAction(int id, QString screen, bool automatic);
  void autoLayout();
  struct LayoutChoice {
    quint64 operation, generation;
    bool restore;
  };
  QMap<QString, LayoutChoice> layoutChoices;
  void confirmLayout(const QJsonObject &ack);
  int nextMovable(const QString &screen) const;
  QSet<int> considered;
  QDeadlineTimer layoutDue;
  quint64 layoutOp{}, choiceEpoch{};
  bool localRestore{}, stopLayout{}, enterAfterChoice{}, scheduling{};
  QString plannedDisplay, preparedKey;
  bool displayMatched{};
  QString hdProfile() const;
  bool prepareHD();
  QJsonObject desktopMetrics() const;
  QJsonObject agentConfiguration(const QString &app) const;
  void configure(Agent &a);
  unsigned long long epoch = 0, sequence = 0, revision = 0;
  QMap<int, QJsonObject> sources;
  int pendingDialogId() const;
  FusionPlacement placement;
  QMap<QString, QJsonObject> apps;
  QStringList displays;
  std::map<QString, std::unique_ptr<Agent>> agents;
  QJsonObject pendingActivation;
  quint64 activationOp = 0;
  qint64 localActivationOp = 0;
  void finishLaunch(bool missingWindow = false);
  struct WorkspaceJob {
    QString profile, name, presentation;
    QVariantList entries, issues;
    quint64 epoch = 0, ticket = 0;
    int total = 0, skipped = 0;
    bool selecting = false;
    QDeadlineTimer deadline, next, catalog;
    std::optional<QDeadlineTimer> frameWait, sourceWait;
    QSet<int> pendingFrames;
    QSet<QString> sentSlots;
    bool refusedPlacement = false;
    int selectedWindow = 0;
  } work;
  qint64 workspaceFrameSerial = 0;
  void workspaceReceipt(const QString &app, const QJsonObject &receipt);
  QVariantList workspaceMisses;
  QString incompleteSet;
  bool startWorkspace(const QString &name, const QString &device, const QString &only);
  QHash<int, QJsonObject> workspaceFrames;
  void workspaceTick();
  bool workspacePresented(const QString &app, const QJsonObject &row) const;
  bool placeWorkspaceWindows(const QString &app, const QVariantMap &entry);
  bool workspaceAccess() const;
  bool workspaceEnabled() const;
  QString workspaceProfile(const QString &device, QString *identity = nullptr) const;
  bool hasSavedWorkspace(const QString &profile) const;
  void selectForWorkspace(const QString &app, int id);
  quint64 launchOp = 0;
  quint64 adminOp = 0;
  QString adminSessionFor(const QString &app) const;
  QString launching;
  QSet<int> existingAtLaunch;
  void requestActivation();
  void confirmActivation(const QJsonObject &ack);
  void presentSelection(Agent &agent, int id, qint64 op);
  bool needsSessionPoll() const;
  void observeMedia();
  void tick();
  void receive(QJsonObject j, uint64_t arrivalMs = 0);
  quint64 send(QJsonObject j);
  void finishConnection();
  void closeSession(bool staySignedIn);
  struct LinkedPair {
    QString lan, binding;
    QVariantMap localGrant, remoteGrant;
    bool operator==(const LinkedPair &) const = default;
  };
  std::optional<LinkedPair> alternate;
  std::optional<LinkedPair> verifiedPair(const QString &lan, const QString &binding) const;
  // In-memory intent only. Never serialize keys, commands or a session ticket.
  struct Reconnect {
    QString record, key, hint, alias, domain, binding, view;
    quint32 scope{}, rights{};
    qint64 since{};
    int days{};
    bool watch{}, personal{}, attempted{}, issuing{}, afterDesktop{};
    QDeadlineTimer delay{2000}, deadline{35000};
    FusionPlacement::Snapshot origins{};
    bool afterSleep{};
    unsigned retries{};
    QDeadlineTimer unanswered{QDeadlineTimer::Forever};
    QString hdTarget;
    TransferCenter::Interrupted interrupted;
    bool userRenewal{};
    std::optional<LinkedPair> linked;
    bool routed{};
    QStringList outputs;
    qint64 beforeWait{};
    bool waitingForPath{}, waitingForDevice{};
    bool viaLan{};
    qint64 presenceBefore{};
    bool retryTransport() const { return personal && !afterDesktop; }
    enum class Path { Ready, Wait, Account };
    Path nextPath(bool online, bool lan, bool parked) const;
    void waitForPath(bool wait);
  };
  std::optional<Reconnect> recovery, sleepIntent;
  bool sleeping{};
  bool retryUnanswered();
  bool resumeByAccount(Reconnect &attempt);
  void listenForReturn();
  bool preferNearby(Reconnect &attempt, qint64 stamp) const;
  std::optional<Reconnect> personalIntent(bool sleeping, bool userRenewal = false) const;
  bool canRestoreLobby(const Reconnect &attempt) const;
  QDeadlineTimer retryCooldown{0};
  bool sameGrant(const Reconnect &pending, bool explicitRequest = false) const;
  struct DesktopPause {
    Reconnect grant;
    QString ticket;
    bool submitted{};
    uint32_t priorVersion{};
    QDeadlineTimer review{500};
    bool follow{};
  };
  std::optional<DesktopPause> desktopPause;
  // A terminal desktop notice leaves an expiring local shortcut, with
  // no live peer, media, commands, credentials or reusable session ticket.
  struct LockReturn {
    Reconnect target;
    QString name;
    QDeadlineTimer review{500};
    bool beforeShare{};
  };
  std::optional<LockReturn> lockReturn;
  bool desktopNotice{};
  void rememberDesktop();
  void offerLockReturn();
  void desktopStartUnavailable();
  bool canRetryAfterLock() const;
  quint32 desktopWaitOffered{};
  bool offeredDesktopFollow{};
  bool onSecureDesktop{};
  quint32 beforeSecureRights{};
  bool sasSupported{};
  bool desktopShortcutSupported{};
  int remainingDesktopSeconds{};
  void updateDesktopSeconds();
  bool canResumeDesktop() const;
  bool validDesktopReturn(const QJsonObject &packet) const;
  bool validDesktopReconnect(const QJsonObject &packet) const;
  bool desktopTransition(const QJsonObject &packet);
  enum class DesktopStop { Unavailable, Timeout, Changed, Disconnected };
  void stopDesktopWait(DesktopStop reason = DesktopStop::Changed);
  struct AgentLink {
    Reconnect grant;
    QString client, nonce, label;
    quint32 mask{};
    qint64 until{};
    bool requested{}, closing{};
    QDeadlineTimer opening{QDeadlineTimer::Forever};
  };
  std::optional<AgentLink> agentLink;
  QString offeringNonce;
  quint32 offeringMask{};
  bool offered{};
  void endAgentLink();
  bool validAgentLink() const;
  void agentConnection(QString client, QString action, AgentBridge::Done done);
  QVariantMap agentRequest() const;
  bool beginReconnect(const QString &failure, uint64_t controlPoll = 0);
  bool queueReconnect(Reconnect attempt);
  void reconnectTick();
  void clear();
  std::vector<std::unique_ptr<Agent>> retiring;
  QTimer reapTimer;
  void retireAgent(std::unique_ptr<Agent> a);
  void reapAgents();
  void requestAgentStop(Agent &a);
  static void finishAgentStop(Agent &a, const QDeadlineTimer &deadline);
  void stopAgent(const QString &key);
  Agent *ensureAgent(const QString &key);
  void source(const QJsonObject &j);
  bool visibleSource(const QJsonObject &row, bool selecting = false) const;
  bool canControlSource(const QJsonObject &row) const;
  bool validPointer(const QJsonObject &j) const;
  void pointerUpdate(const QJsonObject &j);
  void frame(zeph::Frame f, bool defer = false);
  void receiveFrames(std::vector<zeph::Frame> frames);
  void pump(Agent &);
  void readAgent(Agent &);
  static void write(Agent &, QByteArray data);
  void presentSource(Agent &, const QJsonObject &);
  void sendIcon(Agent &);
};
