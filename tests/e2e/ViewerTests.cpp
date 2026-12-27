#include "../../endpoints/macos/viewer/DesktopShell.h"
#include "../../endpoints/macos/viewer/Viewer.h"
#include "../../endpoints/macos/viewer/UpdateMac.h"
#include "compatibility.h"
#include "../../endpoints/ui/CatalogArtwork.h"
#include "McpTestClient.h"
#include "OfficeSamples.h"
#include "PanelSample.h"
#include "WorkspaceNavChecks.h"
#include "policy.h"
#include "trust.h"
#include <QAccessible>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QInputMethodEvent>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTcpServer>
#include <QtEndian>
#include <QtTest>
#include <functional>
#include <iostream>
class CatalogReadProbe : public QObject {
  Q_OBJECT
public:
  QVariantList rows;
  int reads = 0;
  Q_INVOKABLE QVariantList catalogEntries() {
    ++reads;
    return rows;
  }
signals:
  void catalogChanged();
};

class ViewerTests : public QObject {
  Q_OBJECT
  enum class FileTest { Local, LiveRead, LocalEdit, LiveEdit, Personal };
  void checkDualCard(Viewer &, const QString &binding, const QString &lan,
                     const QByteArray &beacon, bool viewOnly);
  void testTransfer(FileTest test);
  void checkNearbyFiles(Viewer &v);
  void checkLayoutGroup(Viewer &v, int root, int other, const QJsonObject &origin,
                        const QString &target, QMap<quint64, QJsonObject> &acks,
                        const QString &catalogFixture = {});
  void enterNearbyCode(Viewer &,
                       const std::function<bool(const QString &)> &submit = {});
  void compareOffice(Viewer &, const QString &token, int rounds,
                     QMap<qint64, int> &paints, bool singleUse = false);
  void checkDesktopReturn(Viewer &, int index, const QString &view,
                          const QString &token, const QMap<qint64, int> &paints,
                          const QMap<quint64, QJsonObject> &acks);
  void verifyWriteback(Viewer &v, zeph::Peer *host, const QByteArray &sample);
  void checkDrops(Viewer &v, QQuickWindow *w, QString root, QString captures,
                  zeph::Peer &peer);
  void checkDocuments(TransferCenter &model, Viewer &v, QQuickWindow *w,
                      QString root, QString remote, QString captures,
                      zeph::Exchange &host, zeph::Peer &control);
  static const char *enrollmentError(const Viewer &v) {
    // A new account admits its first device immediately. In these fixtures
    // that device must be Windows. Never wait for a second login, approve
    // anything on behalf of that device or print its public key by mistake.
    const auto state = [&] { return v.accountInfo.value("state").toString(); };
    if (!QTest::qWaitFor([&] {
          return !v.busy() || state() == "pending" || state() == "online";
        }, 20000))
      return "Timed out waiting for the Windows test host to review enrollment";
    if (v.accountInfo.value("personalDevices").toBool()) {
      if (state() != "online" || v.connected() || !v.busy() ||
          v.accountInfo.value("key").toString().isEmpty())
        return "Expected same-account enrollment without a session grant";
      // With automatic enrollment, rely on the active, online counterpart
      // rather than a pending state. Never publish test keys if it is absent.
      for (const auto &record : v.accountInfo.value("devices").toList()) {
        const auto row = record.toMap();
        if (row.value("state") == "active" && row.value("online").toBool() &&
            !row.value("paused").toBool() && row.value("device") != v.accountInfo.value("device") &&
            !row.value("binding").toString().isEmpty())
          return nullptr;
      }
      return "Viewer already online. Sign in on Windows first with a fresh test account.";
    }
    if (state() == "online")
      return "Viewer already online. Sign in on Windows first with a fresh test account.";
    if (!v.busy() || state() != "pending" || v.accountInfo.value("key").toString().isEmpty())
      return "Expected a pending viewer with a public key for Windows to review";
    return nullptr;
  }
private slots:
  void livePreparation();
  void officeSampleTargets();
  void senderTailReports();
  void interruptedReceipt();
  void isolatedStartup() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Viewer check(folder);
    QCOMPARE(check.settings.fileName(), folder.filePath("smoke.ini"));
    QVERIFY2(check.startupIssue().isEmpty(), qPrintable(check.startupIssue()));
    QVERIFY(!check.timer.isActive() && !check.busy() && !check.hasLogin());
    check.observeDevices(true);
    check.findHosts(true);
    QVERIFY(!check.discovery && !check.finding());
    check.setPreference("language", "en");
    check.settings.sync();
    QCOMPARE(QSettings(check.settings.fileName(), QSettings::IniFormat)
                 .value("language").toString(), QString("en"));
    Viewer ordinary(&folder);
    QVERIFY(ordinary.timer.isActive());
    ordinary.tick();
    QCOMPARE(ordinary.timer.interval(), 500);
    QCOMPARE(ordinary.timer.timerType(), Qt::CoarseTimer);
    ordinary.loadingKey = true;
    Q_EMIT ordinary.changed();
    QCOMPARE(ordinary.timer.interval(), 15);
    QCOMPARE(ordinary.timer.timerType(), Qt::PreciseTimer);
    ordinary.loadingKey = false;
    ordinary.tick();
    QCOMPARE(ordinary.timer.interval(), 500);
    QVERIFY(ordinary.settings.fileName() != check.settings.fileName());
    QCOMPARE(ordinary.preferences()["language"].toString(), QString("zh-Hans"));
  }
  void scrollSampleTags();
  void liveAgentHandoff();
  void livePinnedFiles();
  void liveTrusted();
  void liveNearby();
  void liveDevicePage();
  void accountSessions();
  void lobbyRecovery() {
    Viewer v;
    v.timer.stop();
    v.accountDomain = "recovery-fixture";
    v.loginRecord = QUuid::createUuid().toString(QUuid::WithoutBraces);
    v.usingRecord = true;
    v.fixtureLogin = "test-only";
    // No server or time anchor. The first attempt to obtain a fresh
    // certificate must fail, even if the account worker has already ended.
    v.service = std::make_unique<zeph::ServiceClient>(
        false, std::make_unique<zeph::DeviceKey>(), "{}", true, true);
    v.accountInfo = {{"state", "bound"}, {"submitting", true}};
    v.expectedBinding = QString(64, 'F');
    v.rights = zeph::standard;
    auto *initial = v.service.get();
    const auto receipt = v.loginRecord;
    QVERIFY(!v.connected());
    v.disconnectHost();
    QVERIFY(v.service.get() == initial && v.selfHosted() && !v.peer && !v.rights);
    QVERIFY(v.loginRetry.isActive() && v.expectedBinding.isEmpty() && !v.idleLobby());
    QCOMPARE(v.accountInfo.value("state").toString(), "offline");
    v.endSession();
    QCOMPARE(v.lobbyFailures, 1);
    v.returnAccount();
    v.returnAccount();
    QCOMPARE(v.lobbyFailures, 3);
    QCOMPARE(v.loginRecord, receipt);
    QVERIFY(v.service.get() == initial && v.loginRetry.isActive());
    v.startConnection();
    v.recovery.emplace();
    v.recovery->domain = v.accountDomain;
    v.recovery->personal = true;
    v.cancelOpening();
    QVERIFY(!v.recovery && !v.opening() && v.service.get() == initial);
    QVERIFY(v.loginRetry.isActive() && v.hasLogin() && v.selfHosted());
    v.signOut();
    QVERIFY(!v.busy() && !v.hasLogin() && !v.selfHosted() && !v.loginRetry.isActive());
    QVERIFY(v.fixtureLogin.isEmpty() && v.accountInfo.isEmpty() && !v.lobbyFailures);
  }
  void savedSignIn() {
    if (qEnvironmentVariable("ZP_ACCOUNT_FIXTURE") != "1")
      QSKIP("Opt in with tests/e2e/check_saved_login.py");
    QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
    std::string input;
    QVERIFY(std::getline(std::cin, input));
    auto cfg = QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
    const auto origin = cfg["origin"].toString();
    QVERIFY(cfg["scenario"] == "saved-login" &&
            QRegularExpression("^http://127[.]0[.]0[.]1:[0-9]{4,5}$")
                .match(origin).hasMatch());
    Viewer v;
    v.signIn(origin, cfg["pin"].toString(), cfg["login"].toString(),
             cfg["password"].toString(), "direct", {}, false, {{"remember", true}});
    auto state = [&] { return v.accountInfo.value("state").toString(); };
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || state() == "online", 15000);
    QVERIFY2(v.hasLogin() && state() == "online", qPrintable(v.status()));
    const auto original = v.accountInfo.value("device").toString();
    const auto expiry = v.accountInfo.value("loginUntil").toLongLong();
    QVERIFY(!original.isEmpty() && expiry > QDateTime::currentSecsSinceEpoch() + 29 * 86400);
    const auto link = v.serviceProfile()["link"].toString();
    QVERIFY(!link.isEmpty() && !link.contains(cfg["login"].toString()));
    zeph::ServiceLogin cached;
    QVERIFY(cached.unpack(v.fixtureLogin) && cached.saved());
    QFile data(v.settings.fileName());
    QVERIFY(data.open(QIODevice::ReadOnly));
    const auto visible = data.readAll();
    QVERIFY(!visible.contains(cached.receipt) &&
            !visible.contains(cfg["password"].toString().toUtf8()));
    cfg = {};
    std::fill(input.begin(), input.end(), 0);
    // Cancel while the service is already bound but media has no epoch.
    v.accountInfo["state"] = "bound";
    v.expectedBinding = QString(64, 'F');
    auto *client = v.service.get();
    v.disconnectHost();
    QVERIFY(v.hasLogin() && v.selfHosted() && v.service.get() == client);
    QTRY_VERIFY_WITH_TIMEOUT(v.idleLobby(), 5000);
    QCOMPARE(v.accountInfo.value("device").toString(), original);
    QVERIFY(!v.peer && !v.rights);
    v.closeSession(false); // simulate exit, retaining the saved login
    QVERIFY(!v.busy() && v.hasLogin());
    v.savedServer.extended = true;
    QVERIFY(v.resumeLogin());
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 5000);
    QVERIFY(v.hasLogin() && !v.peer && !v.service);
    v.savedServer.extended = false;
    QVERIFY(v.resumeLogin());
    QTRY_VERIFY_WITH_TIMEOUT(state() == "online", 15000);
    QCOMPARE(v.accountInfo.value("device").toString(), original);
    std::cout << "fixture-saved" << std::endl;
    QTRY_VERIFY_WITH_TIMEOUT(state() == "offline", 27000);
    QVERIFY(!v.peer && !v.connected() && !v.rights);
    std::cout << "fixture-offline" << std::endl;
    QTRY_VERIFY_WITH_TIMEOUT(state() == "online", 29000);
    QCOMPARE(v.accountInfo.value("device").toString(), original);
    QCOMPARE(v.accountInfo.value("loginUntil").toLongLong(), expiry);
    QVERIFY(!v.peer && !v.connected() && !v.rights && !v.accountExtended);
    std::cout << "fixture-recovered" << std::endl;
    v.signOut();
    QVERIFY(!v.busy() && !v.hasLogin() && !v.resumeLogin() && v.fixtureLogin.isEmpty());
    QCOMPARE(v.serviceProfile()["link"].toString(), link);
    v.forgetServer();
    QVERIFY(v.serviceProfile().isEmpty());
    std::cout << "fixture-signed-out" << std::endl;
    QVERIFY(std::getline(std::cin, input) && input == "done");
  }
  void liveAccount();
  void localPresentation();
  void standbyDenial();
  void workspace();
  void accountViews() {
    const auto key = QString::fromLatin1(QByteArray(32, 'W').toBase64(
        QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    const QString host(24, 'H');
    const QVariantMap row{{"device", host}, {"public_key", key},
                          {"binding", QString(64, 'B')}, {"state", "active"},
                          {"online", true}};
    Viewer v;
    v.setPreference("rememberDevices", true);
    v.accountInfo = {{"state", "online"}, {"personalDevices", true},
                     {"devices", QVariantList{row}}};
    v.refreshAccountTrust();
    auto firstView = [&] {
      return v.accountInfo.value("devices").toList().first().toMap().value("view").toString();
    };
    QCOMPARE(firstView(), "standard");
    v.setPreference("startFusion", false);
    QCOMPARE(firstView(), "desktop");
    QVariantMap first{{"op", "connect"}, {"host", host}, {"key", key}};
    QVERIFY(v.currentAccountTarget(first) && v.prepareAccountConnection(first));
    QCOMPARE(v.requestedView, "desktop");
    auto request = [&](bool watch, bool temporary, bool owner, bool advanced,
                       const QString &view, bool fresh, uint32_t scope) {
      v.accountExtended = advanced;
      QVariantMap args{{"op", "connect"}, {"host", host}, {"view", "hd"},
                       {"personal", true}, {"limit", zeph::knownRights},
                       {"watch", watch}};
      if (temporary)
        args["code"] = QString(16, 'C');
      else
        args["key"] = key;
      QVERIFY(v.currentAccountTarget(args));
      QVERIFY(v.prepareAccountConnection(args));
      QCOMPARE(v.requestedView, view);
      QCOMPARE(v.newApproval, fresh);
      QCOMPARE(args["personal"].toBool(), owner);
      QCOMPARE(args["limit"].toUInt(), scope);
    };
    const uint32_t audioOnly = zeph::standard | zeph::Audio;
    QVariantMap limited{{"op", "connect"}, {"host", host}, {"key", key},
                        {"view", "standard"}, {"fresh", true}, {"onceLimit", audioOnly}};
    v.accountExtended = true;
    QVERIFY(v.prepareAccountConnection(limited));
    QVERIFY(v.newApproval && !limited.value("personal").toBool());
    QCOMPARE(v.sessionLimit, audioOnly);
    QCOMPARE(limited.value("limit").toUInt(), audioOnly);
    QVERIFY(!limited.contains("onceLimit"));
    QVariantMap invited{{"op", "connect"}, {"host", host}, {"code", QString(16, 'C')},
                        {"assistExtended", true}, {"onceLimit", audioOnly}};
    v.accountExtended = false;
    auto invalid = invited;
    invalid["watch"] = true;
    QVERIFY(!v.prepareAccountConnection(invalid));
    QCOMPARE(v.sessionLimit, 0u);
    invalid = invited;
    invalid["onceLimit"] = uint32_t(audioOnly | zeph::Inspect);
    QVERIFY(!v.prepareAccountConnection(invalid));
    QVERIFY(v.prepareAccountConnection(invited));
    QCOMPARE(invited.value("limit").toUInt(), audioOnly);
    QVERIFY(!invited.contains("onceLimit") && !invited.contains("assistExtended"));
    request(false, false, true, false, "hd", false, zeph::personalRights | zeph::interactiveAgent);
    QCOMPARE(v.sessionLimit, 0u);
    request(true, false, true, false, "standard", false, zeph::viewingRights);
    request(false, true, false, false, "standard", false, zeph::standard);
    v.accountInfo["personalDevices"] = false;
    request(false, false, false, false, "standard", false, zeph::standard);
    QCOMPARE(v.hdFallback, "server");
    request(false, false, false, true, "hd", true, zeph::standard | zeph::Layout);
    v.accountDomain = "saved";
    v.keyHint = "fixture";
    const auto record = "serviceReceipts/" + row["binding"].toString();
    v.settings.setValue(record, QVariantMap{{"publicKey", v.accountKey(key)},
        {"profile", v.accountDomain}, {"keyHint", v.keyHint}, {"trusted", true},
        {"trustScope", zeph::standard}, {"trustSince", qint64(zeph::utcSeconds())},
        {"trustDays", zeph::LocalGrant::indefinite}});
    v.accountInfo["personalDevices"] = true;
    v.refreshAccountTrust();
    QVERIFY(v.accountInfo.value("devices").toList().first().toMap()["canUpgradeHd"].toBool());
    request(false, false, true, false, "hd", false, zeph::standard | zeph::Layout);
    QCOMPARE(v.requestedHdUpgrade, uint32_t(zeph::standard | zeph::Layout));
    QVERIFY(!v.settings.value(record).toMap()["personal"].toBool());
    request(true, false, false, false, "standard", false, zeph::viewingRights);
    QVERIFY(!v.requestedHdUpgrade);
    QCOMPARE(v.hdFallback, "watch");
    v.settings.remove(record);
  }
  void diagnosticRetention() {
    Viewer v;
    v.timer.stop();
    QVERIFY(!v.hasLastDiagnostics() && !v.exportStats());
    for (bool files : {false, true}) {
      v.startConnection();
      v.epoch = 78;
      v.recordStage("granted");
      v.applyAccess({{"rights", int(zeph::standard)}, {"inputVersion", 1},
                     {"supportsTransferView", files}, {"transferView", files},
                     {"background", !files}});
      QVERIFY(v.inBackground() && v.startup().contains("background"));
      QVERIFY(!v.opening() && !v.startup().contains("display"));
      v.cancelOpening();
      QVERIFY(v.connected());
      v.disconnectHost();
      QVERIFY(!v.startup().contains("stopped") && !v.hasLastDiagnostics());
      QVERIFY(!v.exportStats());
    }
    v.startConnection();
    v.selectedRoute("relay/udp PrivatePeerAddress");
    v.recordStage("route");
    v.recordStage("granted");
    v.recordStage("background");
    v.recordStage("display"); // User brought a background session to the front.
    v.remoteMilestones["gather"] = 231;
    QVariantMap row{{"label", "PrivateWindow"}, {"track", 4},
                    {"decoder", "PrivateDecoder"}, {"codec", "video/VP8"},
                    {"unrecognized", "PrivateValue"}, {"enabled", true}};
    v.videoView = {{"fps", 30}, {"rows", QVariantList{row}}};
    v.forgetDiagnostics(); // Cannot discard the live session.
    QVERIFY(v.startup().contains("display"));
    v.disconnectHost();
    QVERIFY(!v.opening() && v.hasLastDiagnostics() && v.video().isEmpty());
    QCOMPARE(v.lastRouteKind(), QString("relay/udp"));
    const auto archived = v.diagnostics();
    QVERIFY(!archived.contains("Private") && !archived.contains("unrecognized"));
    QVERIFY(archived.contains("relay/udp") && archived.contains("video/VP8"));
    const auto report = QJsonDocument::fromJson(archived.toUtf8()).object();
    QCOMPARE(report["fps"].toInt(), 30);
    QCOMPARE(report["startupMs"].toObject()["hostPeer"].toObject()["gather"].toInt(), 231);
    QVERIFY(report["startupMs"].toObject().contains("ended"));
    QVERIFY(v.exportStats());
    v.disconnectHost();
    QCOMPARE(v.diagnostics(), archived);
    v.forgetDiagnostics();
    QVERIFY(!v.hasLastDiagnostics() && !v.exportStats() && v.startup().isEmpty());
    QVERIFY(!v.diagnostics().contains("relay/udp") && v.lastRouteKind().isEmpty());
    v.startConnection();
    v.recordStage("request");
    v.disconnectHost();
    QVERIFY(v.hasLastDiagnostics() && v.startup().contains("stopped"));
    v.startConnection();
    QVERIFY(!v.hasLastDiagnostics() && !v.exportStats());
    v.cancelOpening();
    QVERIFY(!v.hasLastDiagnostics() && !v.exportStats());
  }
  void checkConnection() {
    QCOMPARE(zeph::commonProtocol(2, 2), 2u);
    QCOMPARE(zeph::commonProtocol(1, 5), zeph::protocolMax);
    QCOMPARE(zeph::commonProtocol(4, 5), 0u);
    QCOMPARE(zeph::commonProtocol(3, 2), 0u);
    QTemporaryDir profile;
    Viewer v(profile);
    auto &check = v.diagnostic;
    const auto ticket = check.begin({}, {}, true);
    QVERIFY(ticket && check.running());
    using namespace zeph::health;
    constexpr unsigned bits = Complete | Profiles | Public | Rules | Udp | Tcp |
        ServiceKnown | Installed | ServiceRunning | BridgeKnown | HelperPresent;
    check.answer(ticket + 1, bits);
    QVERIFY(!check.report().contains("windows"));
    check.answer(ticket, bits);
    QTRY_VERIFY_WITH_TIMEOUT(!check.running(), 3000);
    auto report = check.report();
    QVERIFY(report.value("firewall").toBool() && report.value("bridge").toBool());
    QCOMPARE(report.value("profiles").toString(), "Public");
    QVERIFY(report.value("elapsed").toInt() <= 3000);
    const auto limited = check.begin({}, {}, true);
    QVERIFY(limited);
    check.answer(limited, bits & ~(BridgeKnown | HelperPresent));
    QCOMPARE(check.report().value("service").toInt(), 2);
    QVERIFY(!check.report().contains("bridge")); // Unknown is not missing.
    v.confirmedPair = true;
    v.receive({{"type","protocolMismatch"}, {"protoMin",9}, {"protoMax",10},
               {"build","phase1-123456789def"}});
    QVERIFY(v.incompatible() && !v.connected());
    QCOMPARE(v.peerBuild, "phase1-123456789def");
  }
  void trayMirror() {
    QTemporaryDir profile;
    Viewer v(profile);
    v.epoch = 1;
    v.remembered = v.personalPair = v.mirrorTray = true;
    v.rights = zeph::Launch | zeph::Input | zeph::Fusion;
    QVERIFY(v.trayAvailable());
    const QString key(32, 'a');
    const QJsonObject row{{"key", key}, {"label", "Example"},
                          {"icon", QString::fromLatin1(QByteArray(4096, 'x').toBase64())}};
    auto receive = [&](QJsonArray rows, int epoch = 1) {
      v.receive({{"type", "tray"}, {"epoch", epoch}, {"revision", qint64(v.revision + 1)},
                 {"rows", rows}});
    };
    receive({row}, 2);
    QCOMPARE(v.trayItems().size(), 0);
    receive({row, QJsonObject{{"key", ".."}, {"label", "bad"}}});
    QCOMPARE(v.trayItems().size(), 1);
    QVERIFY(v.trayItems()[key].image.startsWith("\x89PNG"));
    v.watchOnly = true;
    QVERIFY(!v.trayAvailable());
    v.watchOnly = false;
    receive({QJsonObject{{"key", key}, {"label", "New"}, {"fallback", true}, {"icon", "*"}}});
    QCOMPARE(v.trayItems()[key].label, "New");
    QVERIFY(v.trayItems()[key].fallback && v.trayItems()[key].image.isEmpty());
    receive({QJsonObject{{"key", key}, {"remove", true}}});
    QVERIFY(v.trayItems().isEmpty());
    receive({row});
    v.clearTray();
    QVERIFY(v.trayItems().isEmpty() && !v.trayAvailable());
  }
  void navigation() {
    if (!nativeHoverRun())
      QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
    // The navigation fixture supplies its own roster. Leave discovery to
    // the pairing tests, including when the nearby page opens on startup.
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Viewer v(profile);
    DesktopShell shell(v);
    QStringList warnings;
    QQmlApplicationEngine engine;
    connect(&engine, &QQmlEngine::warnings, &engine,
            [&](const QList<QQmlError> &items) {
              for (const auto &item : items)
                warnings << item.toString();
            });
    engine.setInitialProperties({{"session", QVariant::fromValue(&v)},
                                 {"shell", QVariant::fromValue(&shell)}});
    engine.load(QUrl("qrc:/ui/Main.qml"));
    QVERIFY2(!engine.rootObjects().isEmpty(), qPrintable(warnings.join("\n")));
    auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().front());
    QVERIFY(w);
    QCOMPARE(w->title(), QString("Zephpane"));
    if (nativeHoverRun()) {
      checkWorkspaceSizes(w, [&](const char *key, const char *value) {
        v.setPreference(key, value);
      });
      QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
      return;
    }
    v.checkConnection();
    auto *check = w->findChild<QObject *>("connectionCheck");
    QVERIFY(check);
    QTRY_VERIFY(check->property("visible").toBool());
    QCOMPARE(w->property("section").toInt(), 7);
    QVERIFY(w->findChild<QQuickItem *>("environmentCheck")->isVisible());
    QVERIFY(w->findChild<QQuickItem *>("remoteCheck")->isVisible());
    w->setProperty("section", 0);
    QTRY_VERIFY(!check->property("visible").toBool());
    checkWorkspaceNavigation(w);
    if (QTest::currentTestFailed())
      return;
    checkWorkspaceSizes(w, [&](const char *key, const char *value) {
      v.setPreference(key, value);
    });
    if (QTest::currentTestFailed())
      return;
    auto item = [&](const char *name) {
      return w->findChild<QQuickItem *>(name);
    };
    auto visual = [&](auto &&self, QQuickItem *p, const QString &name,
                      bool onlyVisible = true) -> QQuickItem * {
      if (p->objectName() == name && (!onlyVisible || p->isVisible()))
        return p;
      for (auto *child : p->childItems())
        if (auto *result = self(self, child, name, onlyVisible))
          return result;
      return nullptr;
    };
    auto click = [&](const char *name) {
      // Repeater delegates follow the visual tree. Wait for layout after
      // restoring the window before using an item's scene coordinates.
      QSignalSpy frame(w, &QQuickWindow::frameSwapped);
      w->update();
      QTRY_VERIFY_WITH_TIMEOUT(!frame.isEmpty(), 1800);
      auto *target = visual(visual, w->contentItem(), name);
      QVERIFY2(target, name);
      QVERIFY(target->isEnabled() && target->width() > 1);
      QTest::mouseClick(
          w, Qt::LeftButton, {},
          target->mapToScene(target->boundingRect().center()).toPoint());
    };
    QVERIFY(!item("accessPage") && !item("hostPreview"));
    QVERIFY(!v.busy() && !v.connected());
    click("nav4");
    auto *dataPage = item("dataPage");
    QVERIFY(dataPage && dataPage->isVisible());
    QCOMPARE(dataPage->property("tab").toInt(), 0);
    QVERIFY(item("soundTool") && item("soundTool")->isVisible());
    click("soundTool");
    QTRY_COMPARE(dataPage->property("tab").toInt(), 4);
    v.dropCenter.receipt(0, false, "delivered", "child");
    click("transferQueue");
    QTRY_VERIFY(visual(visual, w->contentItem(), "queueDrops"));
    QVERIFY(!visual(visual, w->contentItem(), "queueEmpty"));
    auto *message = visual(visual, w->contentItem(), "dropMessage0");
    QVERIFY(message && message->property("text").toString() == v.dropCenter.receipts().first().toMap()["message"]);
    QVERIFY(message->mapToScene(QPointF()).y() > 0);
    click("clearTransfers");
    QTRY_VERIFY(v.dropCenter.receipts().isEmpty());
    QTRY_VERIFY(visual(visual, w->contentItem(), "queueEmpty"));
    // Opening the queue from a native transfer must keep showing the save
    // while the byte stream has ended but Finder has not replied.
    const auto initialFiles = v.fileCenter.info;
    v.fileCenter.info["open"] = true;
    v.fileCenter.info["saving"] = 1;
    QVariantMap placing{{"name", "Preview.txt"}, {"bytes", 400},
                        {"delivering", true}, {"down", true}};
    v.fileCenter.info["lastFinished"] = placing;
    emit v.fileCenter.changed();
    auto *status = item("queueProgressStatus");
    QTRY_VERIFY(status && status->isVisible() && dataPage->property("awaitingSave").toBool());
    QVERIFY(!visual(visual, w->contentItem(), "queueEmpty"));
    QVERIFY(!dataPage->property("canSubmit").toBool());
    const auto saving = status->property("text").toString();
    QVERIFY(saving.contains("访达") || saving.contains("Finder"));
    placing["down"] = false;
    v.fileCenter.info["lastFinished"] = placing;
    emit v.fileCenter.changed();
    QTRY_VERIFY(status->property("text").toString().contains("Windows"));
    v.fileCenter.info = initialFiles;
    emit v.fileCenter.changed();
    QTRY_VERIFY(visual(visual, w->contentItem(), "queueEmpty"));
    click("nav0");
    click("nav4");
    QTRY_COMPARE(dataPage->property("tab").toInt(), 0);
    click("nav0");
    QVERIFY(item("pairAddress") && item("togglePairing"));
    QVERIFY(!item("pairAddress")->isVisible());
    // A saved identity can still be under verification on the first frame.
    // Never display a sign-in prompt, two notices or an authenticated state.
    auto *bar = item("workspaceSidebar");
    QVERIFY(bar && item("verificationNotice") && item("idleNotice"));
    const auto guest = bar->property("username");
    const auto originalNote = v.note;
    v.loadingKey = v.usingRecord = true;
    v.accountDomain = "fixture";
    v.loginAttempt = std::make_shared<zeph::ServiceLogin>();
    v.note = "正在验证自建服务";
    emit v.changed();
    QCOMPARE(v.accountCheck(), "restore");
    QTRY_VERIFY(bar->property("username") != guest);
    QVERIFY(!bar->property("signedIn").toBool());
    QVERIFY(item("verificationNotice")->isVisible() && !item("idleNotice")->isVisible());
    v.usingRecord = false;
    emit v.changed();
    QCOMPARE(v.accountCheck(), "signin");
    v.accountInfo["state"] = "pending";
    QVERIFY(v.accountCheck().isEmpty());
    v.loadingKey = false;
    v.loginAttempt.reset();
    v.accountDomain.clear();
    v.accountInfo.clear();
    v.note = originalNote;
    emit v.changed();
    QTRY_COMPARE(bar->property("username"), guest);
    QVERIFY(!item("verificationNotice")->isVisible());
    click("togglePairing");
    const auto capture = [w](const QString &name) {
      const auto dir = qEnvironmentVariable("ZP_CAPTURE_WORKSPACE");
      if (!dir.isEmpty())
        QVERIFY(w->grabWindow().save(dir + "/" + name + ".png"));
    };
    auto *picker = w->findChild<QObject *>("addDeviceDialog");
    QVERIFY(picker && picker->property("visible").toBool());
    const auto modalSize = picker->property("height");
    QTRY_VERIFY(picker->property("height").toReal() >= std::min(480, w->height() - 40));
    QTRY_VERIFY(item("pairingBody") && item("pairingBody")->height() >= 220);
    capture("picker-nearby");
    click("manualPairing");
    QTRY_VERIFY(item("pairAddress")->isVisible());
    QCOMPARE(picker->property("height"), modalSize);
    QTRY_VERIFY(item("pairingBody")->height() >= 220);
    QTRY_VERIFY(item("pairingBody")->property("contentHeight").toReal() <=
                item("pairingBody")->height() + 1);
    capture("picker-manual");
    click("nearbyPairingTab");
    QTRY_VERIFY(!item("pairAddress")->isVisible());
    QTest::keyClick(w, Qt::Key_L, Qt::ControlModifier);
    QTRY_VERIFY(item("pairAddress")->hasActiveFocus());
    auto *dashboard = item("dashboard");
    QVERIFY(dashboard);
    auto *savePair = item("usePairKey");
    auto *remember = item("rememberPairings");
    QVERIFY(savePair && remember && !savePair->isVisible());
    QTRY_VERIFY(!v.finding());
    auto *field = item("pairAddress");
    field->setProperty("text", QStringLiteral("１９２。１６８．１.６：４８７３０"));
    QCOMPARE(dashboard->property("enteredAddress").toString(), "192.168.1.6:48730");
    QVERIFY(v.pairEndpoint(QStringLiteral("２０３。０。１１３。１")).isEmpty());
    field->setProperty("text", "192.168.1.6:98765");
    QVERIFY(!item("connect")->isEnabled() && dashboard->property("invalidAddress").toBool());
    field->setProperty("text", "192.168.1.6");
    QVERIFY(item("connect")->isEnabled());
    QCOMPARE(dashboard->property("enteredAddress").toString(), "192.168.1.6:48730");
    QVERIFY(QMetaObject::invokeMethod(dashboard, "changeDirection", Q_ARG(bool, true)));
    if (!v.localAddress().isEmpty()) {
      field->setProperty("text", "");
      QTRY_VERIFY(item("restoreMacAddress")->isVisible());
      QVERIFY(QMetaObject::invokeMethod(item("restoreMacAddress"), "click"));
      QCOMPARE(field->property("text").toString(), v.localAddress());
    }
    auto refreshAddresses = [dashboard](QStringList choices) {
      return QMetaObject::invokeMethod(dashboard, "updateMacAddresses",
                                       Q_ARG(QVariant, QVariant(choices)));
    };
    QVERIFY(refreshAddresses({"10.0.1.4:48730", "10.0.2.8:48730"}));
    QCOMPARE(field->property("text").toString(), "10.0.1.4:48730");
    QVERIFY(refreshAddresses({"10.0.2.8:48730"}));
    QCOMPARE(field->property("text").toString(), "10.0.2.8:48730");
    field->setProperty("text", "192.168.1.2:48730");
    QVERIFY(refreshAddresses({"10.0.3.1:48730"}));
    QCOMPARE(field->property("text").toString(), "192.168.1.2:48730");
    QVERIFY(QMetaObject::invokeMethod(dashboard, "changeDirection", Q_ARG(bool, false)));
    QCOMPARE(field->property("text").toString(), QString("192.168.1.6"));
    QVERIFY(QMetaObject::invokeMethod(item("pairJustOnce"), "click"));
    QVERIFY(dashboard->property("justOnce").toBool() && v.prefs["lanKey"].toBool());
    dashboard->setProperty("watchNew", true);
    click("nearbyPairingTab");
    QTRY_VERIFY(!field->isVisible() && item("pairJustOnce")->isVisible());
    QVERIFY(dashboard->property("justOnce").toBool() && dashboard->property("watchNew").toBool());
    click("manualPairing");
    QTRY_VERIFY(field->isVisible());
    QCOMPARE(field->property("text").toString(), QString("192.168.1.6"));
    dashboard->setProperty("watchNew", false);
    v.setPreference("lanKey", false);
    v.setPreference("rememberDevices", false);
    QVERIFY(!remember->isEnabled() && savePair->isVisible() && !savePair->property("on").toBool());
    QVERIFY(QMetaObject::invokeMethod(savePair, "click"));
    QVERIFY(remember->isEnabled() && remember->property("on").toBool() && !savePair->isVisible());
    QVERIFY(QMetaObject::invokeMethod(remember, "click"));
    QVERIFY(!savePair->property("on").toBool() && !v.busy());
    click("closePairing");
    click("openAccount");
    QTRY_VERIFY(item("serviceLogin")->isVisible());
    QTRY_VERIFY(!v.finding());
    auto *historyHint = item("accountHistoryHint");
    QVERIFY(historyHint && !historyHint->isVisible());
    v.setPreference("rememberDevices", false);
    QTRY_VERIFY(historyHint->isVisible());
    v.setPreference("rememberDevices", true);
    QTRY_VERIFY(!historyHint->isVisible());
    checkServiceLogin(item("serviceLogin"), false);
    if (QTest::currentTestFailed())
      return;
    // The offscreen fixture never uses the Keychain or a network identity.
    v.signIn("http://example.invalid", QString(43, 'A'), "abc", "test",
             "direct", "", false);
    QVERIFY(!v.busy() && !v.selfHosted());
    v.loadingKey = true;
    v.accountDomain = "synthetic";
    const QString viewer(24, 'V'), host(24, 'H'), alternate(24, 'F');
    const QString key(43, 'E'), other(43, 'I');
    QJsonObject row{{"device", host},  {"public_key", key},
                    {"name", "PC"},    {"state", "pending"},
                    {"online", false}, {"paused", false}};
    bool personalAccount = false;
    QString relayState;
    auto update = [&] {
      QJsonObject online{{"device", viewer},
                         {"personalDevices", personalAccount},
                         {"relayState", relayState},
                         {"key", QString(43, 'A')},
                         {"state", "online"},
                         {"devices", QJsonArray{row}}};
      v.accountStatus(QJsonDocument(online).toJson().toStdString());
    };
    update();
    auto *pane = item("accountPane");
    QVERIFY(pane);
    const QVariantMap approve{
        {"op", "approve"}, {"device", host}, {"key", key}};
    const QVariantMap connectTo{
        {"op", "connect"}, {"host", host}, {"key", key}};
    const QVariantMap assist{
        {"op", "connect"}, {"host", alternate}, {"code", QString(16, 'C')}};
    QVERIFY(v.currentAccountTarget(approve) &&
            !v.currentAccountTarget(connectTo));
    QVERIFY(v.currentAccountTarget(assist));
    auto *code = item("assistCode"), *start = item("sendAssist");
    auto *watch = item("watchAssist"), *extras = item("assistExtended");
    QVERIFY(code && start && watch && extras && item("assistHost"));
    auto *request = item("assistanceRequest");
    QVERIFY(!code->isVisible() && request);
    click("nav6");
    QTRY_VERIFY(code->isVisible());
    if (QGuiApplication::platformName() == "offscreen") {
      auto *board = QGuiApplication::clipboard();
      auto *paste = item("pasteAssistInvite");
      QVERIFY(paste && paste->isEnabled());
      board->setText("Zephpane ID " + alternate + " CODE " + QString(16, 'C'));
      QVERIFY(QMetaObject::invokeMethod(paste, "click"));
      QCOMPARE(item("assistHost")->property("text").toString(), alternate);
      QCOMPARE(code->property("text").toString(), QString(16, 'C'));
      QVERIFY(start->isEnabled() && !v.opening());
      QVERIFY(QMetaObject::invokeMethod(item("assistCodeReveal"), "click"));
      QVERIFY(code->property("revealed").toBool());
      QVERIFY(QMetaObject::invokeMethod(extras, "click"));
      board->setText("Zephpane ID " + viewer + " CODE " + QString(16, 'C'));
      QVERIFY(QMetaObject::invokeMethod(paste, "click"));
      QVERIFY(!code->property("revealed").toBool());
      QVERIFY(request->property("badInvite").toBool() && !start->isEnabled() &&
              code->property("text").toString().isEmpty() &&
              !request->property("assistExtended").toBool());
      board->clear();
    }
    item("assistHost")->setProperty("text", alternate);
    code->setProperty("text", QString(16, '+'));
    QVERIFY(!start->isEnabled() && !watch->isEnabled());
    code->setProperty("text", QString(16, 'C'));
    QTRY_VERIFY(start->isEnabled() && watch->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(extras, "click"));
    QVERIFY(request->property("assistExtended").toBool());
    QVERIFY(QMetaObject::invokeMethod(watch, "click"));
    // No service in this fixture. Consume the invitation without connecting.
    QTRY_VERIFY(code->property("text").toString().isEmpty() &&
                !request->property("assistExtended").toBool() &&
                !start->isEnabled() && !watch->isEnabled());
    QVERIFY(!v.opening() && !v.accountInfo.value("submitting").toBool());
    code->setProperty("text", QString(16, 'C'));
    click("nav0");
    QVERIFY(code->property("text").toString().isEmpty());
    auto findRow = [&](auto &&self, QQuickItem *p) -> QQuickItem * {
      if (p->objectName() == "accountChoose0" && p->isVisible())
        return p;
      for (auto *child : p->childItems())
        if (auto *result = self(self, child))
          return result;
      return nullptr;
    };
    QTRY_VERIFY(findRow(findRow, pane));
    auto *button = findRow(findRow, pane);
    QTRY_VERIFY(button->isEnabled() && button->width() > 0);
    QVERIFY(QMetaObject::invokeMethod(button, "click"));
    QTRY_VERIFY(!pane->property("candidate").toString().isEmpty());
    Q_EMIT v.changed();
    QVERIFY(!pane->property("candidate").toString().isEmpty());
    row["device"] = alternate;
    update();
    QVERIFY(!v.currentAccountTarget(approve));
    QTRY_VERIFY(pane->property("candidate").toString().isEmpty());
    row["device"] = host;
    row["public_key"] = other;
    update();
    QVERIFY(!v.currentAccountTarget(approve));
    row["public_key"] = key;
    row["state"] = "active";
    row["online"] = true;
    update();
    QVERIFY(!v.currentAccountTarget(approve) &&
            v.currentAccountTarget(connectTo));
    QVERIFY(!item("lanDevices")->isVisible());
    QVERIFY(dashboard->property("serverOnline").toBool());
    click("profileButton");
    QTRY_VERIFY(item("accountPairingHint") && item("accountPairingHint")->isVisible());
    auto memberButton = [&](const char *name) { return visual(visual, w->contentItem(), name); };
    click("openAccountRoster");
    QTRY_VERIFY(memberButton("reviewMember0"));
    click("reviewMember0");
    QTRY_VERIFY(memberButton("memberPublicKey"));
    QVERIFY(!memberButton("confirmMember"));
    click("rosterBack");
    click("removeMember0");
    QTRY_VERIFY(memberButton("confirmMember") && memberButton("confirmMember")->isEnabled());
    row["public_key"] = other;
    update();
    QTRY_VERIFY(!memberButton("confirmMember") && memberButton("rosterNotice"));
    click("rosterBack");
    row["public_key"] = key;
    row["state"] = "pending";
    update();
    click("reviewMember0");
    QTRY_VERIFY(memberButton("confirmMember") && memberButton("confirmMember")->isEnabled());
    v.accountStatus(R"({"state":"action-error"})");
    QTRY_VERIFY(memberButton("rosterNotice"));
    click("rosterBack");
    click("rosterBack");
    row["state"] = "active";
    update();
    relayState = "missing";
    update();
    QTRY_VERIFY(item("relayReadiness")->isVisible());
    relayState = "listed";
    update();
    QTRY_VERIFY(!item("relayReadiness")->isVisible());
    click("nav0");
    auto currentDevice = [&] { return visual(visual, w->contentItem(), "accountDevice0"); };
    QTRY_VERIFY(currentDevice() && currentDevice()->property("online").toBool());
    click("deviceFilterpinned");
    QTRY_VERIFY(!currentDevice() && item("resetDeviceFilter")->isVisible());
    click("resetDeviceFilter");
    click("findDevice");
    auto *accountSearch = item("deviceSearch");
    accountSearch->setProperty("text", "not-in-roster");
    QTRY_VERIFY(!currentDevice());
    accountSearch->setProperty("text", host.left(10));
    QTRY_VERIFY(currentDevice());
    QMetaObject::invokeMethod(accountSearch, "accepted");
    QTRY_COMPARE(pane->property("details").toString(), host + "/" + key);
    click("clearDeviceSearch");
    click("accountDevice0Heading");
    QTRY_VERIFY(pane->property("details").toString().isEmpty());
    click("accountDevice0Heading");
    QTRY_COMPARE(pane->property("details").toString(), host + "/" + key);
    QCOMPARE(pane->property("details").toString(), host + "/" + key);
    auto duringRefresh = [&](bool invalidate, bool bounce = false) {
      QSignalSpy frame(w, &QQuickWindow::frameSwapped);
      w->update();
      QTRY_VERIFY_WITH_TIMEOUT(!frame.isEmpty(), 1800);
      QPointer<QQuickItem> control = visual(visual, w->contentItem(), "accountChoose0");
      QVERIFY(control && control->isEnabled() && control->width() > 0);
      const auto center = control->mapToScene(control->boundingRect().center()).toPoint();
      QSignalSpy chosen(control, SIGNAL(chosen()));
      QVERIFY(chosen.isValid());
      QTest::mousePress(w, Qt::LeftButton, {}, center);
      QVERIFY(control && control->property("pressed").toBool());
      if (bounce) {
        row["online"] = false;
        update();
        QTRY_VERIFY(control && !control->isEnabled());
        QVERIFY(currentDevice() && !currentDevice()->property("online").toBool());
        row["online"] = true;
      } else if (invalidate) {
        row["public_key"] = other;
      } else {
        row["name"] = "PC renamed";
      }
      update();
      QTest::qWait(35);
      QTest::mouseRelease(w, Qt::LeftButton, {}, center);
      QCOMPARE(chosen.size(), invalidate || bounce ? 0 : 1);
    };
    QPointer<QQuickItem> views = visual(visual, w->contentItem(), "accountView0");
    QVERIFY(views && QMetaObject::invokeMethod(
                         views, "picked", Q_ARG(QVariant, QVariant("desktop"))));
    QCOMPARE(views->property("current").toString(), "desktop");
    duringRefresh(false, true);
    if (QTest::currentTestFailed())
      return;
    QVERIFY(views && views->property("current").toString() == "desktop");
    duringRefresh(false);
    if (QTest::currentTestFailed())
      return;
    QVERIFY(views && views->property("current").toString() == "desktop");
    auto *renamed = visual(visual, w->contentItem(), "accountDevice0");
    QVERIFY(renamed && renamed->property("title").toString() == "PC renamed");
    duringRefresh(true);
    if (QTest::currentTestFailed())
      return;
    row["public_key"] = key;
    update();
    click("accountDevice0Heading");
    QTRY_VERIFY(pane->property("details").toString().isEmpty());
    QVERIFY(!visual(visual, w->contentItem(), "accountAlternate0"));
    personalAccount = true;
    update();
    click("profileButton");
    QTRY_VERIFY(!item("accountPairingHint")->isVisible());
    click("nav0");
    auto shortcut = [&] {
      return visual(visual, w->contentItem(), "accountAlternate0");
    };
    QTRY_VERIFY(shortcut() && shortcut()->isEnabled());
    // Per-device selections survive collapsing, changing pages and roster refresh.
    QCOMPARE(shortcut()->property("current").toString(), "desktop");
    click("accountAlternate0");
    QTRY_VERIFY(memberButton("accountAlternate0_standard"));
    QVERIFY(memberButton("accountAlternate0_desktop")->property("selected").toBool());
    capture("device-view-menu");
    QTest::keyClick(w, Qt::Key_Down);
    QTRY_VERIFY(memberButton("accountAlternate0_standard")->hasActiveFocus());
    const auto rectInScene = [](QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); };
    QVERIFY(!rectInScene(shortcut()).intersects(rectInScene(memberButton("accountAlternate0_standard"))));
    QTest::keyClick(w, Qt::Key_Up);
    QTRY_VERIFY(memberButton("accountAlternate0_hd")->hasActiveFocus());
    row["online"] = false;
    update();
    QTRY_VERIFY(!shortcut() && !memberButton("accountAlternate0_standard"));
    QTRY_VERIFY(memberButton("accountOffline0"));
    click("accountOffline0");
    QTRY_VERIFY(memberButton("accountOffline0Check"));
    capture("device-offline");
    row["online"] = true;
    update();
    QTRY_VERIFY(shortcut() && !memberButton("accountOffline0Check"));
    QVERIFY(!v.opening());
    auto *quick = visual(visual, w->contentItem(), "accountChoose0");
    QVERIFY(quick && quick->property("target").toString().endsWith("/desktop"));
    QVERIFY(visual(visual, w->contentItem(), "accountWatch0"));
    v.setPreference("startFusion", false);
    QTRY_VERIFY(shortcut() && shortcut()->property("current").toString() == "desktop");
    quick = visual(visual, w->contentItem(), "accountChoose0");
    QVERIFY(quick && quick->property("target").toString().endsWith("/desktop"));
    v.setPreference("startFusion", true);
    const QString oldPair(64, 'B');
    row["binding"] = oldPair;
    v.keyHint = "this-mac";
    v.settings.setValue("serviceReceipts/" + oldPair, QVariantMap{
        {"trusted", false}, {"profile", v.accountDomain}, {"publicKey", v.accountKey(key)}});
    update();
    QTRY_VERIFY(!shortcut() && !visual(visual, w->contentItem(), "accountChoose0"));
    QVERIFY(!visual(visual, w->contentItem(), "accountPairControl0"));
    click("accountRenew0");
    QTRY_VERIFY(visual(visual, w->contentItem(), "accountPairControl0"));
    auto *pairWatch = visual(visual, w->contentItem(), "accountPairWatch0");
    QVERIFY(pairWatch && pairWatch->isEnabled() && !v.opening());
    QVERIFY(QMetaObject::invokeMethod(pairWatch, "click"));
    QVERIFY(!v.opening()); // No service client behind the synthetic roster.
    row["paused"] = true;
    update();
    QTRY_VERIFY(!shortcut() && !visual(visual, w->contentItem(), "accountPairControl0") &&
                !visual(visual, w->contentItem(), "accountPairWatch0"));
    QVERIFY(!v.currentAccountTarget(connectTo));
    click("nav6");
    item("assistHost")->setProperty("text", alternate);
    code->setProperty("text", QString(16, 'C'));
    v.accountStatus(R"({"state":"offline"})");
    QVERIFY(!v.currentAccountTarget(assist) &&
            !v.currentAccountTarget(approve));
    QTRY_VERIFY(!start->isVisible() && !watch->isVisible() &&
                code->property("text").toString().isEmpty());
    update();
    QVERIFY(v.currentAccountTarget(assist));
    item("assistHost")->setProperty("text", alternate);
    code->setProperty("text", QString(16, 'C'));
    QTRY_VERIFY(start->isEnabled() && watch->isEnabled());
    v.accountInfo["submitting"] = true;
    Q_EMIT v.accountChanged();
    QTRY_VERIFY(!start->isEnabled() && !watch->isEnabled() &&
                code->property("text").toString().isEmpty());
    QVERIFY(!v.currentAccountTarget(assist));
    v.accountStatus(R"({"state":"action-error"})");
    QVERIFY(v.currentAccountTarget(assist));
    v.disconnectHost();
    QVERIFY(!v.currentAccountTarget(assist));
    click("nav0");
    QTest::keyClick(w, Qt::Key_L, Qt::ControlModifier);
    QTRY_VERIFY(item("serverSecret")->property("text").toString().isEmpty());
    QTRY_VERIFY(item("pairAddress")->isVisible() && !v.busy());
    // Only a persistent LAN connection can enter the Keychain stage.
    v.setPreference("lanKey", true);
    dashboard->setProperty("justOnce", false);
    v.loadingKey = true;
    v.startConnection();
    const auto ticket = ++v.keyRequest;
    v.recordStage("identity");
    Q_EMIT v.changed();
    QTRY_VERIFY(item("openingStage")->property("text").toString().contains("配对身份"));
    v.identityTimeout(ticket - 1);
    QVERIFY(v.busy());
    v.identityTimeout(ticket);
    QVERIFY(!v.busy() && !v.opening() && v.keyRequest != ticket);
    QVERIFY(v.status().contains("超时") && !v.peer);
    QVERIFY(v.failedStartup() && v.startup().contains("identityUnavailable"));
    QVERIFY(dashboard->property("keyUnavailable").toBool());
    QVERIFY(item("prepareOnce")->isVisible());
    click("prepareOnce");
    QTRY_VERIFY(!v.failedStartup() && dashboard->property("justOnce").toBool() &&
                item("pairAddress")->hasActiveFocus());
    QVERIFY(!v.busy() && !v.peer && v.prefs.value("lanKey").toBool());
    auto *digits = item("nearbyPin");
    for (auto input : {"000123", "000 123", "０００-１２３"}) {
      digits->setProperty("text", QString::fromUtf8(input));
      QVERIFY(digits->property("acceptableInput").toBool());
    }
    for (auto input : {"000 12", "0001234", "00 0123", "000x123"}) {
      digits->setProperty("text", input);
      QVERIFY(!digits->property("acceptableInput").toBool());
    }
    digits->setProperty("text", "");
    v.loadingKey = true;
    v.startConnection();
    v.endpoint = "PrivateTestAddress";
    Q_EMIT v.changed();
    QTRY_VERIFY(item("openingStatus")->isVisible());
    v.recordStage("peer");
    v.recordStage("route");
    v.recordStage("verified");
    QVERIFY(v.opening() && v.startup().contains("route") && !v.startup().contains("display"));
    QTRY_VERIFY(v.openingTime() > 0);
    click("cancelOpening");
    QTRY_VERIFY(!v.busy() && !v.opening() && !item("openingStatus")->isVisible());
    QVERIFY(v.startup().contains("cancelled") && !v.startup().contains("display"));
    v.loadingKey = true;
    v.startConnection();
    Q_EMIT v.changed();
    QTRY_VERIFY(item("openingStatus")->isVisible());
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(!v.busy() && !v.opening());
    v.startConnection();
    v.recordStage("request");
    v.disconnectHost();
    QVERIFY(v.startup().contains("stopped") && !v.startup().contains("cancelled"));
    QVERIFY(v.exportStats() && !v.diagnostics().contains("PrivateTestAddress"));
    QTRY_VERIFY(item("failedStartup")->isVisible());
    QVERIFY(item("failedStage")->property("text").toString().contains("等待设备响应"));
    const auto archived = v.diagnostics();
    QTest::keyClick(w, Qt::Key_L, Qt::ControlModifier);
    QTRY_VERIFY(!item("failedStartup")->isVisible() && item("pairAddress")->hasActiveFocus());
    QVERIFY(!v.failedStartup() && v.hasLastDiagnostics());
    QCOMPARE(v.diagnostics(), archived);
    click("closePairing");
    click("nav3");
    click("settingsTab_general");
    QTRY_VERIFY(item("diagnosticActions")->isVisible());
    QVERIFY(!item("exportDiagnostics")->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(item("previewDiagnostics"), "click"));
    QTRY_VERIFY(item("exportDiagnostics")->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(item("forgetDiagnostics"), "click"));
    QTRY_VERIFY(!item("diagnosticActions")->isVisible() && !v.hasLastDiagnostics());
    v.startConnection();
    v.selectedRoute("relay/udp PrivateRoute");
    v.recordStage("display");
    v.milestones["appRequested"] = 7;
    v.milestones["display"] = 141;
    v.milestones["input"] = 160;
    v.milestones["ack"] = 201;
    v.recordStage("desktopUnavailable");
    v.disconnectHost();
    QTRY_VERIFY(item("lastSessionSummary")->isVisible());
    auto summaryText = [&] {
      return item("lastSessionSummary")->property("text").toString();
    };
    QTRY_VERIFY(summaryText().contains("UDP") && summaryText().contains("41 ms"));
    QVERIFY(summaryText().contains("134 ms"));
    QVERIFY(summaryText().contains("Windows") && !summaryText().contains("Private"));
    v.startConnection();
    QTRY_VERIFY(!item("lastSessionSummary")->isVisible() && v.lastRouteKind().isEmpty());
    v.recordStage("display");
    v.disconnectHost();
    QTRY_VERIFY(item("lastSessionSummary")->isVisible());
    QTRY_VERIFY(!summaryText().contains("UDP") && !summaryText().contains("41 ms") &&
                !summaryText().contains("Windows"));
    v.forgetDiagnostics();
    w->setProperty("section", 0);
    QTRY_VERIFY(!item("failedStartup")->isVisible());
    v.startConnection();
    {
      const auto rights = v.rights;
      const auto fusion = v.isFusion;
      v.loadingKey = v.isFusion = true;
      v.epoch = 7;
      v.rights = zeph::Fusion | zeph::Launch;
      v.recordStage("granted");
      Q_EMIT v.changed();
      auto *opening = item("openingStatus");
      auto *launch = item("openFusionStart");
      QVERIFY(opening && opening->isVisible() && launch);
      QVERIFY(!launch->isVisible());
      opening->setProperty("elapsed", v.openingTime() + 2100);
      QVERIFY(launch->isVisible());
      v.sources[777] = {{"app", "Editor"}, {"id", 777}, {"track", 779}};
      Q_EMIT v.catalogChanged();
      QVERIFY(!launch->isVisible());
      v.sources.remove(777);
      v.rights = zeph::Fusion;
      Q_EMIT v.changed();
      Q_EMIT v.catalogChanged();
      QVERIFY(opening->property("waiting").toBool() && !launch->isVisible());
      v.loadingKey = false;
      v.epoch = 0;
      v.isFusion = fusion;
      v.rights = rights;
      Q_EMIT v.changed();
    }
    v.recordStage("display");
    QVERIFY(!v.opening() && !v.startup().contains("stopped"));
    v.epoch = 7;
    v.device = "fixture";
    v.endpoint = "listen@127.0.0.1:48730";
    v.oneTimePair = true;
    Q_EMIT v.changed();
    QVERIFY(!item("editDeviceName")->isVisible());
    v.saveDevice("One time", "Temporary");
    QVERIFY(v.devices().isEmpty());
    v.oneTimePair = false;
    v.setPreference("rememberDevices", false);
    QVERIFY(!v.canSaveDevice() && !item("editDeviceName")->isVisible());
    v.setPreference("rememberDevices", true);
    v.saveDevice("Lab PC", "Design");
    QCOMPARE(v.devices().size(), 1);
    QTRY_VERIFY(item("editDeviceName")->isVisible());
    click("editDeviceName");
    auto *name = item("sessionDeviceName");
    QTRY_VERIFY(name->hasActiveFocus());
    name->setProperty("text", "Renamed PC");
    QTest::keyClick(w, Qt::Key_Return);
    QTRY_VERIFY(!name->isVisible());
    QCOMPARE(v.deviceName(), "Renamed PC");
    QCOMPARE(v.deviceGroup(), "Design");
    click("editDeviceName");
    name->setProperty("text", "Discard");
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(!name->isVisible());
    QCOMPARE(v.deviceName(), "Renamed PC");
    v.saveDevice("Lab PC", "Design");
    auto *route = item("connectionRoute");
    QVERIFY(route);
    for (const auto &candidate :
         {"host", "prflx", "relay", "srflx", "host+prflx", "prflx+host",
          "srflx+relay", "relay+host"}) {
      for (const auto &transport : {"tcp", "udp", "tls"}) {
        const auto code = QString(candidate) + "/" + transport;
        v.path = code + " 10.0.0.1:123 -> redacted-ip.invalid:9876";
        Q_EMIT v.changed();
        QCOMPARE(v.routeKind(), code);
        const auto title = route->property("text").toString();
        QVERIFY(title.contains(code.contains("relay") ? "中继" : "直连"));
        QVERIFY(!title.contains(QString(transport).toUpper()));
        QVERIFY(!title.contains("10.0.") && !title.contains("redacted"));
      }
    }
    for (auto invalid : {"", "host+prflx+relay/tcp", "host+/tcp", "host/udp\n",
                         "injected/udp", "relay/tcp/x", "host/udp:1234"}) {
      v.path = invalid;
      Q_EMIT v.changed();
      QCOMPARE(v.routeKind(), QString("unknown"));
      QVERIFY(route->property("text").toString().contains("待确认"));
    }
    // Only dismiss the Devices page after a matching layer receipt.
    v.setPreference("hideOnShare", false);
    Q_EMIT v.firstPicture();
    QVERIFY(!w->property("autoTucked").toBool());
    v.setPreference("hideOnShare", true);
    click("nav3");
    Q_EMIT v.firstPicture();
    QVERIFY(!w->property("autoTucked").toBool());
    click("nav0");
    Q_EMIT v.firstPicture();
    QTRY_VERIFY(w->property("autoTucked").toBool());
    QTRY_COMPARE(w->visibility(), QWindow::Minimized);
    v.epoch = 0;
    Q_EMIT v.changed();
    QTRY_COMPARE(w->visibility(), QWindow::Windowed);
    QVERIFY(!w->property("autoTucked").toBool());
    QTRY_VERIFY(!item("pairAddress")->isVisible());
    QVERIFY(visual(visual, w->contentItem(), "lanDevice0"));
    v.note = Viewer::missingLanAddress;
    Q_EMIT v.changed();
    QTRY_VERIFY(item("findOnCurrentNetwork")->isVisible());
    QVERIFY(item("tryAccount")->isVisible() && !item("retryUnanswered")->isVisible());
    QVERIFY(!item("openAccount")->isVisible());
    v.findHosts(false);
    QTRY_VERIFY(!item("findOnCurrentNetwork")->isVisible());
    click("lanDevice0Heading");
    QTRY_VERIFY(!dashboard->property("detailsKey").toString().isEmpty());
    click("deviceDetails");
    QTRY_VERIFY(dashboard->property("detailsKey").toString().isEmpty());
    QVERIFY(!v.busy());
    // Removing old machines must not leave an invisible search hiding the
    // remaining device. Return opens details only, even with a single match.
    for (const QString &tag : {QString("other1"), QString("other2")})
      v.settings.setValue("devices/" + tag, QVariantMap{{"name", "Old Windows"}, {"key", tag}});
    Q_EMIT v.devicesChanged();
    const auto originalSize = w->size();
    w->resize(1100, 780);
    dashboard->setProperty("contentY", 0);
    QSignalSpy refreshed(&v, &Viewer::localAddressChanged);
    click("refreshDeviceList");
    QVERIFY(!refreshed.isEmpty() && !v.finding());
    click("toggleDeviceGrid");
    const auto position = [&](int n) {
      auto *row = visual(visual, w->contentItem(), "lanDevice" + QString::number(n));
      return row ? row->mapToScene(QPointF()) : QPointF(-1, -1);
    };
    QTRY_VERIFY(position(1).x() > position(0).x() + 300);
    QTRY_COMPARE(position(1).y(), position(0).y());
    capture("device-grid");
    click("deviceDetails");
    QTRY_VERIFY(position(1).y() > position(0).y());
    click("deviceDetails");
    w->resize(812, 555);
    QTRY_VERIFY(position(1).x() == position(0).x() && position(1).y() > position(0).y());
    click("toggleDeviceGrid");
    w->resize(originalSize);
    auto *deviceSearch = item("deviceSearch");
    QTRY_VERIFY(deviceSearch->isVisible());
    deviceSearch->setProperty("text", "no-such-computer");
    QTRY_VERIFY(item("resetDeviceFilter")->isVisible());
    v.settings.remove("devices/other1");
    Q_EMIT v.devicesChanged();
    QVERIFY(deviceSearch->isVisible());
    click("resetDeviceFilter");
    QTRY_VERIFY(!deviceSearch->isVisible());
    v.settings.remove("devices/other2");
    Q_EMIT v.devicesChanged();
    deviceSearch->setProperty("text", "design");
    deviceSearch->forceActiveFocus();
    QTest::keyClick(w, Qt::Key_Return);
    QTRY_COMPARE(dashboard->property("detailsKey").toString(), v.deviceKey());
    QVERIFY(!v.busy());
    deviceSearch->forceActiveFocus();
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(deviceSearch->property("text").toString().isEmpty());
    click("deviceDetails");
    QTRY_VERIFY(dashboard->property("detailsKey").toString().isEmpty());
    // A search by name opens details, never the old reverse listener.
    // An unverified history row must not offer a direct control action.
    auto *palette = w->findChild<QObject *>("viewerCommands");
    auto *query = item("paletteQuery");
    QVERIFY(palette && query);
    auto paletteResults = [&] {
      return palette->property("results").value<QJSValue>().toVariant().toList();
    };
    auto lookup = [&] {
      shell.show(10);
      QTRY_VERIFY(query->hasActiveFocus());
      query->setProperty("text", "Lab PC");
      QTRY_VERIFY(!paletteResults().isEmpty());
    };
    lookup();
    QCOMPARE(paletteResults().size(), 1);
    QCOMPARE(paletteResults().first().toMap()["kind"].toString(), "device");
    QTest::keyClick(w, Qt::Key_Return);
    QTRY_VERIFY(!palette->property("visible").toBool());
    QTRY_COMPARE(dashboard->property("detailsKey").toString(), v.deviceKey());
    auto detailsFocused = [&] {
      auto *button = visual(visual, w->contentItem(), "deviceDetails");
      return button && button->hasActiveFocus();
    };
    QTRY_VERIFY(detailsFocused());
    QVERIFY(!v.busy() && !v.connected());
    auto openResult = [&](const char *term, const QString &key) {
      shell.show(10);
      QTRY_VERIFY(query->hasActiveFocus());
      query->setProperty("text", term);
      QTRY_VERIFY(!paletteResults().isEmpty());
      QCOMPARE(paletteResults().first().toMap()["key"].toString(), key);
      QTest::keyClick(w, Qt::Key_Return);
      QTRY_VERIFY(!palette->property("visible").toBool());
    };
    openResult("hotkey", "setting-keyboard");
    QTRY_COMPARE(item("preferencesPage")->property("tab").toString(), "keyboard");
    openResult("queue", "files-1");
    QTRY_VERIFY(item("dataPage")->isVisible());
    QCOMPARE(item("dataPage")->property("tab").toInt(), 1);
    QVERIFY(!v.busy() && !v.connected());
    click("nav0");
    click("profileButton");
    QTRY_VERIFY(item("serviceLogin")->isVisible());
    QVERIFY(!dashboard->isVisible() && !v.busy());
    click("nav0");
    QTRY_VERIFY(!item("serviceLogin")->isVisible() && visual(visual, w->contentItem(), "lanDevice0"));
    click("togglePairing");
    QTRY_VERIFY(item("manualPairing")->isVisible());
    QVERIFY(!item("pairAddress")->isVisible());
    click("manualPairing");
    QTRY_VERIFY(item("pairAddress")->isVisible());
    click("closePairing");
    QTRY_VERIFY(!item("pairAddress")->isVisible());
    QVERIFY(!v.busy());
    click("nav3");
    click("settingsTab_general");
    auto *video = item("videoPanel"), *timeouts = item("controlTimeouts");
    auto *holds = item("hostControlHolds");
    auto *summary = item("controlSummary");
    auto *history = item("routeChanges"), *tcp = item("directTcpHelp");
    QVERIFY(video && timeouts && summary && history && tcp && holds);
    video->setProperty("expanded", true);
    // ICE changes before the first media report must survive a mode switch.
    v.selectedRoute("host/udp 10.0.1.1:123 -> 10.0.1.2:456");
    v.selectedRoute("host/udp 10.0.1.1:321 -> 10.0.1.2:654");
    v.selectedRoute("PrivateRoute/tcp 10.0.1.1:321");
    v.selectedRoute("host+prflx/tcp 10.0.1.1:321 -> redacted-ip.invalid:45");
    QCOMPARE(v.routeHistory.size(), 2);
    v.clearVideo(false);
    QVERIFY(v.video().isEmpty());
    QVERIFY(!tcp->isVisible() && !history->isVisible());
    v.epoch = 8;
    v.videoView = {{"fps", 30}, {"peakShownRate", 23.8},
                   {"route", "host+prflx/tcp"},
                   {"controlMs", 11},
                   {"mbps", 2.25}};
    v.checkPulse(1, 1, 0, 1500);
    Q_EMIT v.videoChanged();
    QVERIFY(!timeouts->isVisible());
    QVERIFY(!holds->isVisible());
    QTRY_VERIFY(tcp->isVisible() && history->isVisible());
    QCOMPARE(v.video()["routeHistory"].toList().size(), 2);
    QVERIFY(QMetaObject::invokeMethod(item("previewDiagnostics"), "click"));
    const auto preview = video->property("previewText").toString();
    QVERIFY(preview.contains("host+prflx/tcp") && !preview.contains("10.0.1.1"));
    v.videoView["fps"] = 60;
    emit v.videoChanged();
    QCOMPARE(video->property("previewText").toString(), preview);
    QCOMPARE(v.liveStatsPreview, preview);
    video->setProperty("expanded", false);
    QTRY_VERIFY(!video->property("preview").toBool() && v.liveStatsPreview.isEmpty());
    video->setProperty("expanded", true);
    v.videoView["fps"] = 30;
    emit v.videoChanged();
    auto lossText = [&]() {
      auto *label = visual(visual, w->contentItem(), "streamTiming0");
      return label ? label->property("text").toString() : QString{};
    };
    auto checkLoss = [&](QVariant value, const QString &expected) {
      v.videoView["rows"] = QVariantList{QVariantMap{{"lost", value}}};
      Q_EMIT v.videoChanged();
      QTRY_VERIFY(lossText().endsWith(expected));
    };
    checkLoss(0.28515625, "28.5%");
    checkLoss(-1, "—");
    checkLoss(0, "0.0%");
    checkLoss(1, "100.0%");
    checkLoss(2, "—");
    checkLoss(1. / 256, "0.4%");
    checkLoss(QVariant{}, "—");
    auto sendLabel = [&] {
      return visual(visual, w->contentItem(), "streamSendDelay0", false);
    };
    QTRY_VERIFY(sendLabel() && !sendLabel()->isVisible());
    v.videoView["rows"] = QVariantList{QVariantMap{{"packetSendMs", 1099.367},
                                                 {"shortSendPeakMs", 1302.28},
                                                 {"encoderKbps", 852.0}}};
    Q_EMIT v.videoChanged();
    QTRY_VERIFY(sendLabel() && sendLabel()->isVisible());
    QTRY_VERIFY(sendLabel()->property("text").toString().contains("1099.4 ms"));
    QVERIFY(sendLabel()->property("text").toString().contains("1302.3 ms"));
    QVERIFY(sendLabel()->property("text").toString().endsWith("852 kbps"));
    v.videoView["rows"] = QVariantList{QVariantMap{{"encoderKbps", 490.0}}};
    Q_EMIT v.videoChanged();
    QTRY_VERIFY(sendLabel() && sendLabel()->isVisible() &&
                sendLabel()->property("text").toString().contains("— ms"));
    v.videoView["rows"] = QVariantList{QVariantMap{{"packetSendMs", 0.0}, {"fixed", true}}};
    Q_EMIT v.videoChanged();
    QTRY_VERIFY(sendLabel() && !sendLabel()->isVisible());
    v.videoView.remove("rows");
    Q_EMIT v.videoChanged();
    const auto report = v.diagnostics();
    QVERIFY(!report.contains("PrivateRoute") && !report.contains("10.0.1.") &&
            !report.contains("redacted-ip.invalid"));
    for (auto *line : {summary, route})
      QTRY_VERIFY(line->property("text").toString().contains("11 ms"));
    v.checkPulse(1601);
    QTRY_VERIFY(timeouts->isVisible());
    QTRY_VERIFY(timeouts->property("text").toString().contains("正在等待恢复"));
    QVERIFY(!timeouts->property("text").toString().contains("最长心跳间隔"));
    QTRY_VERIFY(summary->property("text").toString().contains("正在等待控制回复"));
    QTRY_VERIFY(route->property("text").toString().contains("正在恢复连接"));
    QVERIFY(!route->property("text").toString().contains("fps"));
    for (auto *line : {summary, route})
      QVERIFY(!line->property("text").toString().contains("11 ms"));
    v.checkPulse(3001, 2, 1, 1500);
    v.checkPulse(3301, 3, 2, 1500);
    QCOMPARE(v.video()["controlMs"].toInt(), -1);
    QVERIFY(!holds->isVisible());
    auto setPause = [&](bool paused, bool manual) {
      v.applyAccess({{"rights", int(zeph::standard)},
                     {"inputVersion", int(v.inputVersion + 1)},
                     {"paused", paused},
                     {"manual", manual}});
    };
    setPause(true, true);
    QTRY_VERIFY(holds->isVisible());
    QVERIFY(!holds->property("text").toString().contains("鼠标"));
    setPause(false, false);
    setPause(true, false);
    setPause(false, false);
    QVERIFY(!v.connectionSummary().contains("fps"));
    v.videoView["peakShownRate"] = 23.8;
    v.videoView["controlMs"] = 24;
    Q_EMIT v.videoChanged();
    for (auto *line : {summary, route})
      QTRY_VERIFY(line->property("text").toString().contains("24 ms"));
    QVERIFY(summary->property("text").toString().contains("2.25 Mbps"));
    QVERIFY(!v.connectionSummary().contains("Mbps"));
    QVERIFY(v.connectionSummary().contains("24 fps") && !v.connectionSummary().contains("30 fps"));
    v.videoView["peakShownRate"] = -1;
    v.videoView["stillVisible"] = true;
    Q_EMIT v.videoChanged();
    QVERIFY(v.connectionSummary().contains("静止画面"));
    for (auto language : {"en", "zh-Hant", "zh-Hans"}) {
      v.setPreference("language", language);
      auto *hint = item("videoRoute");
      QVERIFY(hint);
      const auto direct = QString(language) == "en"        ? "Direct"
                          : QString(language) == "zh-Hant" ? "直連"
                                                           : "直连";
      QTRY_VERIFY(hint->property("hint").toString().contains(direct));
      QVERIFY(hint->property("hint").toString().contains("TCP"));
      QTRY_VERIFY(history->property("text").toString().contains(direct));
      const auto recent = history->property("text").toString();
      QVERIFY(recent.indexOf("UDP") >= 0 &&
              recent.indexOf("UDP") < recent.indexOf("TCP"));
      const auto help = tcp->property("text").toString();
      QVERIFY(help.contains("Zephpane") && help.contains("UDP"));
      QVERIFY(help.contains(QString(language) == "en"        ? "Local Network"
                            : QString(language) == "zh-Hant" ? "區域網路"
                                                             : "本地网络"));
      const auto phrase = QString(language) == "en" ? "Longest heartbeat gap"
                          : QString(language) == "zh-Hant" ? "最長心跳間隔"
                                                           : "最长心跳间隔";
      QTRY_VERIFY(timeouts->property("text").toString().contains(phrase));
      QTRY_VERIFY(timeouts->property("text").toString().contains("3000 ms"));
      QTRY_VERIFY(timeouts->property("text").toString().contains("1700 ms"));
      QVERIFY(!timeouts->property("text").toString().contains("undefined"));
      const auto activity = holds->property("text").toString();
      QVERIFY(activity.contains(QString(language) == "en"        ? "pointer"
                                : QString(language) == "zh-Hant" ? "滑鼠"
                                                                 : "鼠标"));
      QVERIFY(activity.contains("1") && !activity.contains("undefined"));
    }
    v.accountDomain = "test";
    Q_EMIT v.changed();
    QTRY_VERIFY(!tcp->isVisible());
    v.accountDomain.clear();
    Q_EMIT v.changed();
    QTRY_VERIFY(tcp->isVisible());
    v.selectedRoute("relay+host/tcp");
    QVERIFY(v.connectionSummary().contains("中继") && !v.connectionSummary().contains("24 ms"));
    QTRY_VERIFY(!tcp->isVisible());
    QTRY_VERIFY(history->property("text").toString().contains("中继"));
    for (int i = 0; i < 12; ++i)
      v.selectedRoute(i % 2 ? "host/udp" : "relay/tls");
    QCOMPARE(v.routeHistory.size(), 8);
    qint64 prior = -1;
    for (const auto &entry : std::as_const(v.routeHistory)) {
      const auto time = entry.toMap().value("elapsedMs").toLongLong();
      QVERIFY(time >= prior);
      prior = time;
    }
    auto *banner = item("deviceBanner");
    auto *advice = item("appNotice");
    QVERIFY(banner && advice);
    v.isFusion = true;
    v.epoch = 1;
    v.rights = zeph::standard;
    auto hint = [&](const QString &message) {
      v.note = message;
      Q_EMIT v.changed();
      return advice->property("text").toString();
    };
    for (const auto &reason : {QString("窗口激活未确认，请重新选择"),
                               QString("Windows 未将所选窗口切到前台"),
                               QString("Windows 未切换到目标窗口，点击未发送")}) {
      QVERIFY(hint(reason).contains("临时桌面"));
      QVERIFY(banner->property("summary").toString().contains("返回整屏"));
      v.isPreview = true;
      QVERIFY(hint(reason).contains("已打开"));
      v.isPreview = false;
      for (auto rights : {zeph::Input | zeph::Fusion, zeph::Desktop | zeph::Fusion}) {
        v.rights = rights;
        QCOMPARE(hint(reason), reason);
        QVERIFY(!banner->property("summary").toString().contains("返回整屏"));
      }
      v.rights = zeph::standard;
      QCOMPARE(hint("融合视图"), QString());
    }
    v.disconnectHost();
    QVERIFY(v.routeHistory.isEmpty() && !v.routeClock.isValid());
    QTRY_VERIFY(!timeouts->isVisible() && !holds->isVisible() &&
                !history->isVisible() && !tcp->isVisible());
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
  }
  void transferCenter();
  void personalTransfer();
  void silentOutput() {
    if (qEnvironmentVariableIsSet("ZP_TEST_AUDIO_DEVICE"))
      QVERIFY(silentQueueCheck());
    else
      QSKIP("Requires a live Mac output device");
  }
  void clipboardImageCodec() { QVERIFY(clipboardImageCodecCheck()); }
  void clipboardFormats() {
    QVERIFY(isolatedClipboardCheck());
    Viewer v;
    QVERIFY(!v.dataControls.synchronize(3, zeph::ClipText, true));
    QVERIFY(!v.dataControls.pasteFiles());
  }
  void liveFiles();
  void scopedWriteback();
  void liveWriteback();
  void lanPairing();
  void nearbyPairing();
  void sleepIntent();
  void retryReceipt();
  void personalScreenControls() {
    QTemporaryDir profile;
    Viewer v(profile);
    v.device = "test-pc";
    v.epoch = 1;
    v.remembered = v.personalPair = true;
    v.rights = zeph::personalRights;
    v.displayedScreen = "monitor";
    QVERIFY(!v.privacyAvailable() && !v.desktopMatchAvailable());
    QJsonObject access{{"privacyVersion", 1}, {"desktopMatchVersion", 1}};
    v.applyScreenState({{"privacyBlocked", true}, {"desktopMatchVersion", 1}});
    QVERIFY(!v.privacyAvailable() && !v.privacyOn() && v.privacyReason().contains("接入设置"));
    v.applyScreenState(access);
    QVERIFY(v.privacyAvailable() && !v.privacyOn() && !v.desktopMatchAvailable());
    QVERIFY(v.privacyReason().isEmpty());
    v.displayInfo["monitor"] = {{"displayKey", "desk-vd-1234"}};
    QVERIFY(v.desktopMatchAvailable() && !v.desktopMatched());
    QJsonObject target;
    QVERIFY(!v.addDesktopTarget(target, "monitor", true));
    QVERIFY(target.isEmpty());
    v.displayInfo["virtual"] = {{"displayKey", "desk-vd-5678"}, {"virtualScreen", true},
                                 {"adapter", "Virtual Display Driver"}, {"refreshHz", 120},
                                 {"hdrActive", true}, {"width", 3024}, {"height", 1890}};
    v.displays = {"monitor", "virtual"};
    QVERIFY(v.addDesktopTarget(target, "virtual", true));
    QCOMPARE(target["displayKey"].toString(), "desk-vd-5678");
    QVERIFY(target["logicalWidth"].toInt() && target["backing"].toInt());
    const auto config = v.agentConfiguration({});
    const auto info = config["virtualInfo"].toObject()["virtual"].toObject();
    QVERIFY(info["fit"].toBool() && info["hdr"].toBool() && info["hz"].toInt() == 120);
    QVERIFY(config["desktopMatchAvailable"].toBool() && config["privacyAvailable"].toBool());
    QVERIFY(!v.agentConfiguration("notes").contains("privacyOn"));
    v.multi = true;
    QVERIFY(!v.desktopMatchAvailable());
    v.multi = false;
    access["privacyOn"] = true;
    access["desktopMatched"] = true;
    v.applyScreenState(access);
    QVERIFY(v.privacyOn() && v.desktopMatched());
    access["privacyShortcut"] = false;
    v.applyScreenState(access);
    QVERIFY(v.privacyAvailable() && v.privacyOn() && v.privacyReason().contains("点击关闭"));
    access["privacyShortcut"] = true;
    v.applyScreenState(access);
    QVERIFY(v.privacyReason().isEmpty() && v.privacyOn());
    v.watchOnly = true;
    v.applyScreenState(access);
    QVERIFY(!v.addDesktopTarget(target, "virtual", true));
    QVERIFY(!v.privacyOn() && !v.privacyAvailable() && !v.desktopMatched());
    QVERIFY(v.privacyReason().contains("仅观看"));
    v.watchOnly = false;
    v.onSecureDesktop = true;
    v.applyScreenState(access);
    QVERIFY(!v.privacyOn() && !v.desktopMatchAvailable());
    QVERIFY(v.privacyReason().contains("安全桌面"));
    v.onSecureDesktop = false;
    v.isFusion = true;
    v.applyScreenState(access);
    QVERIFY(v.privacyOn() && !v.desktopMatchAvailable());
    v.applyScreenState({});
    QVERIFY(!v.privacyOn() && !v.privacyAvailable());
    v.isFusion = false;
    v.rights &= ~zeph::Input;
    v.applyScreenState(access);
    QVERIFY(!v.privacyOn() && !v.desktopMatched());
    v.rights = zeph::personalRights;
    v.applyScreenState(access);
    QSignalSpy notices(&v, &Viewer::displayNotice);
    v.screenRequest = 41;
    v.confirmScreenChange({{"op", 40}, {"ok", false}, {"reason", "display-changed"}});
    QCOMPARE(v.screenRequest, quint64(41));
    QVERIFY(notices.isEmpty());
    v.setPrivacy(false); // No peer. Off must still try, without losing receipt 41.
    QCOMPARE(notices.size(), 1);
    QCOMPARE(v.screenRequest, quint64(41));
    QVERIFY(v.privacyReason().contains("确认") && v.privacyOn());
    access["privacyOn"] = false;
    v.applyScreenState(access);
    QVERIFY(v.privacyReason().isEmpty());
    v.confirmScreenChange({{"op", 41}, {"action", "privacy"}, {"ok", false},
                           {"reason", "privacy-hotkey"}});
    QVERIFY(v.privacyAvailable() && !v.privacyOn());
    QVERIFY(v.privacyReason().contains("Ctrl+Alt+P"));
    v.applyScreenState(access);
    QVERIFY(v.privacyReason().contains("Ctrl+Alt+P"));
    v.screenRequest = 42;
    v.confirmScreenChange({{"op", 42}, {"action", "privacy"}, {"ok", false},
                           {"reason", "arbitrary peer text"}});
    QVERIFY(!v.privacyReason().contains("arbitrary"));
    v.screenRequest = 43;
    notices.clear();
    v.disconnectHost();
    QCOMPARE(v.screenRequest, quint64(0));
    QVERIFY(v.privacyFailure.isEmpty());
    QVERIFY(!v.privacyOn() && !v.desktopMatched() && v.displayInfo.isEmpty());
    v.confirmScreenChange({{"op", 43}, {"ok", true}, {"action", "matchDesktop"}});
    QVERIFY(notices.isEmpty());
  }
  void hdChoice() {
    QTemporaryDir profile;
    Viewer v(profile);
    v.epoch = 4;
    v.device = "pc";
    v.peerKey = QString(43, 'C');
    v.rights = zeph::personalRights;
    v.remembered = v.personalPair = v.isFusion = true;
    v.prefs["rememberDevices"] = true;
    v.displayInfo["HD"] = {{"display", "HD"}, {"virtualScreen", true}, {"virtualKey", "vd-first"}};
    v.displayInfo["primary"] = {{"primary", true}, {"virtualScreen", true}};
    v.planFusion(false);
    QVERIFY(!v.chooseFusion("primary", 200));
    QVERIFY(!v.chooseFusion("HD", 123));
    QVERIFY(v.chooseFusion("HD", 150));
    QCOMPARE(v.hdScale(), 150);
    QCOMPARE(v.fusionTarget(), "HD");
    const auto hdPreference = "deviceViews/" + v.deviceKey();
    QCOMPARE(v.settings.value(hdPreference).toMap().value("view").toString(), "hd");
    v.apps["folder"] = {{"title", "Explorer"}};
    v.sources[1] = {{"app", "folder"}, {"display", "primary"}};
    v.hdMoveResult(1, false);
    QVERIFY(v.hdIssue().contains("Explorer"));
    v.sources[1]["migrated"] = true;
    v.hdMoveResult(1, true);
    v.hdMoveResult(1, false);
    QVERIFY(v.hdIssue().isEmpty());
    v.sources.clear();
    v.displayInfo["HD"]["virtualKey"] = "vd-second";
    v.layoutDue = QDeadlineTimer(0);
    QVERIFY(!v.prepareHD());
    QVERIFY(!v.scheduling);
    QVERIFY(v.hdIssue().contains("标准融合"));
    v.displayInfo["renamed"] = {{"virtualScreen", true}, {"virtualKey", "vd-first"}};
    QCOMPARE(v.fusionTarget(), "renamed");
    v.setHdScale(125);
    QCOMPARE(v.hdScale(), 125);
    v.planFusion(false);
    QVERIFY(v.chooseFusion("renamed", 175));
    QCOMPARE(v.hdScale(), 175);
    v.setHdScale(180);
    QCOMPARE(v.hdScale(), 175);
    v.setHdScale(200);
    QCOMPARE(v.hdScale(), 200);
    v.useStandardFusion();
    QCOMPARE(v.settings.value(hdPreference).toMap().value("view").toString(), "standard");
    QCOMPARE(v.fusionTarget(), "standard");
    QVERIFY(v.hdIssue().isEmpty());
    QJsonObject restore{{"rights", int(zeph::personalRights)}, {"layoutDisplay", "HD"},
                        {"layoutState", "restoring"}, {"layoutRemaining", 10}};
    v.applyAccess(restore);
    QVERIFY(v.layoutChanging() && !v.layoutPending() && !v.hdIssue().isEmpty());
    v.setHdScale(150);
    QCOMPARE(v.hdScale(), 200);
    restore["layoutState"] = "pending";
    restore["layoutRemaining"] = 2;
    restore["layoutMs"] = 1520;
    v.applyAccess(restore);
    QVERIFY(!v.layoutChanging() && v.layoutPending() && v.hdIssue().contains("2"));
    QCOMPARE(v.layoutDuration(), 1520);
    restore.remove("layoutState");
    restore.remove("layoutDisplay");
    v.applyAccess(restore);
    QVERIFY(!v.layoutPending() && v.layoutDisplay().isEmpty() && v.hdIssue().isEmpty());
    v.displays = {"DISPLAY5", "DISPLAY1"};
    v.displayInfo["DISPLAY5"] = {{"virtualScreen", true}};
    v.displayInfo["DISPLAY1"] = {{"primary", true}};
    const auto labels = v.agentConfiguration({})["screenDetails"].toObject();
    QCOMPARE(labels["DISPLAY5"].toObject()["number"].toInt(), 5);
    QCOMPARE(labels["DISPLAY1"].toObject()["number"].toInt(), 1);
    QCOMPARE(v.monitors().front().toMap().value("displayNumber").toInt(), 5);
    v.displays = {"only"};
    v.displayInfo.clear();
    v.displayInfo["only"] = {{"display", "only"}, {"primary", true}, {"virtualScreen", true},
                             {"virtualOutput", true}, {"nativeCanvas", true}, {"virtualKey", "vd-only"}};
    v.planFusion(false);
    QVERIFY(v.chooseFusion("only", 150));
    QCOMPARE(v.fusionTarget(), "only");
    QCOMPARE(v.hdScale(), 200);
    QVERIFY(!v.prepareHD() && v.preparedKey.isEmpty() && !v.scheduling && !v.layoutOp);
    QCOMPARE(v.nextMovable("only"), 0);
    v.useStandardFusion();
    v.watchOnly = true;
    v.setHdScale(150);
    QCOMPARE(v.hdScale(), 200);
  }

  void fusionPlacement() {
    FusionPlacement p;
    QJsonObject row{{"id", 4}, {"app", "notepad"}, {"title", "notes"},
                    {"width", 780}, {"height", 510}, {"x", 20}, {"y", 25},
                    {"track", 11}, {"geometry", 6}, {"epoch", 7}, {"dpi", 96}};
    QJsonObject move{{"id", 4}, {"track", 11}, {"geometry", 6},
                     {"epoch", 7}, {"left", -100.5}, {"top", 420}};
    QMap<int, QJsonObject> catalog{{4, row}};
    p.moved(row, move, "other");
    QVERIFY(p.snapshot(catalog, true).isEmpty());
    for (const auto field : {"id", "track", "geometry", "epoch", "top", "left"}) {
      auto stale = move;
      stale[field] = 9999999;
      p.moved(row, stale, "notepad");
      QVERIFY(p.snapshot(catalog, true).isEmpty());
    }
    p.moved(row, move, "notepad");
    const auto saved = p.snapshot(catalog, true);
    QCOMPARE(saved.size(), 1);
    auto duplicate = row;
    duplicate["id"] = 5;
    catalog.insert(5, duplicate);
    QVERIFY(p.snapshot(catalog, true).isEmpty());
    p.reset(saved);
    p.reset(p.snapshot({}, false)); // temporary full desktop
    row["epoch"] = 1;
    row["id"] = 21;
    row["track"] = 45;
    row["geometry"] = 2;
    row["macOrigin"] = QJsonArray{1, 2}; // never trust a remote position
    for (const auto field : {"app", "title", "width", "display", "x"}) {
      auto other = row;
      other[field] = "different";
      QVERIFY(!p.forAgent(other).contains("macOrigin"));
    }
    for (const auto field : {"restricted", "menu", "activeDialog", "owner"}) {
      auto other = row;
      other[field] = QString(field) == "owner" ? QJsonValue(20) : QJsonValue(true);
      QVERIFY(!p.forAgent(other).contains("macOrigin"));
    }
    const QJsonArray expected{-100.5, 420};
    QCOMPARE(p.forAgent(row)["macOrigin"].toArray(), expected);
    QVERIFY(!p.forAgent(row).contains("macOrigin"));
    p.forget(21);
    QVERIFY(p.snapshot({{21, row}}, true).isEmpty());
    p.reset();
    QVERIFY(!p.forAgent(row).contains("macOrigin"));

    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Viewer v(folder);
    v.peerKey = QString(43, 'Q');
    v.epoch = 1;
    v.isFusion = v.remembered = v.personalPair = true;
    v.prefs["rememberDevices"] = v.prefs["rememberMacFrames"] = true;
    const QJsonArray frame{42, .5, .25, 1010., 645.};
    row["macFrame"] = frame; // never trust hints from the network
    QVERIFY(!v.sourceForAgent(row).contains("macFrame"));
    QJsonObject gesture{{"id", 21}, {"track", 45}, {"geometry", 2},
                        {"epoch", 1}, {"left", -400.}, {"top", 650.}, {"macFrame", frame}};
    v.rememberMacFrame(row, gesture, "notepad");
    v.placement.reset();
    row["title"] = "different document";
    row.remove("macFrame");
    QCOMPARE(v.sourceForAgent(row)["macFrame"].toArray(), frame);
    auto second = row;
    second["id"] = 22;
    QVERIFY(!v.sourceForAgent(second).contains("macFrame"));
    gesture["macFrame"] = QJsonArray{42, 50, .25, 100, 100};
    v.rememberMacFrame(row, gesture, "notepad");
    QCOMPARE(v.sourceForAgent(row)["macFrame"].toArray(), frame);
    v.oneTimePair = true;
    QVERIFY(!v.sourceForAgent(row).contains("macFrame"));
    v.oneTimePair = false;
    v.watchOnly = true;
    QVERIFY(!v.sourceForAgent(row).contains("macFrame"));
    v.watchOnly = false;
    v.prefs["rememberMacFrames"] = false;
    QVERIFY(!v.sourceForAgent(row).contains("macFrame"));
    v.prefs["rememberMacFrames"] = true;
    v.apps.insert("notepad", QJsonObject{{"app", "notepad"}});
    const auto pin = v.appKey("notepad") + "/pin";
    v.settings.setValue(pin, true);
    v.appPreference("notepad", "zoom", 1.25);
    v.appPreference("notepad", "keyProfile", "terminal");
    QVERIFY(v.hasSavedWindowLayout("notepad"));
    QSignalSpy updates(&v, &Viewer::catalogChanged);
    v.restoreAppDefaults("notepad");
    QCOMPARE(updates.size(), 1);
    QCOMPARE(v.appPreferences("notepad")["zoom"], v.prefs["zoom"]);
    QCOMPARE(v.appPreferences("notepad")["keyProfile"], v.prefs["keyProfile"]);
    QCOMPARE(v.sourceForAgent(row)["macFrame"].toArray(), frame);
    QVERIFY(!v.forgetWindowLayout("missing") && v.forgetWindowLayout("notepad"));
    QVERIFY(!v.sourceForAgent(row).contains("macFrame") && v.settings.value(pin).toBool());
    gesture["macFrame"] = frame;
    v.rememberMacFrame(row, gesture, "notepad");
    QVERIFY(v.hasSavedWindowLayout("notepad"));
    // Same Mac monitors can have different transient numbers after wake.
    v.localOutputs = {QVariantMap{{"key","main"},{"number",42}}};
    v.rememberMacFrame(row, gesture, "notepad");
    v.localOutputs.append(QVariantMap{{"key","side"},{"number",91}});
    gesture["macFrame"] = QJsonArray{91, 0., .8, 750., 440.};
    v.rememberMacFrame(row, gesture, "notepad");
    // The exact top-left point may still be on screen, but on the
    // wrong one after unplugging a display while the Mac was asleep.
    const auto asleep = v.placement.snapshot({{21, row}}, true);
    QVERIFY(!asleep.isEmpty());
    QCOMPARE(v.placement.windowSlot(second), 1);
    v.placement.displaysChanged();
    QCOMPARE(v.placement.windowSlot(second), 1);
    QVERIFY(v.placement.snapshot({{21, row}}, true).isEmpty());
    v.placement.reset(asleep);
    v.localOutputs = {QVariantMap{{"key","main"},{"number",91}}};
    const auto awake = v.sourceForAgent(row);
    QVERIFY(!awake.contains("macOrigin"));
    QCOMPARE(awake["macFrame"].toArray(), (QJsonArray{91, .5, .25, 1010., 645.}));
    v.localOutputs.prepend(QVariantMap{{"key","side"},{"number",42}});
    QCOMPARE(v.sourceForAgent(row)["macFrame"].toArray(), (QJsonArray{42, 0., .8, 750., 440.}));
    const auto lan = v.deviceKey();
    v.accountDomain = "alternate";
    v.prefs["lanKey"] = true;
    QVERIFY(!v.sourceForAgent(row).contains("macFrame"));
    v.presentationLan = lan;
    QCOMPARE(v.sourceForAgent(row)["macFrame"].toArray(), (QJsonArray{42, 0., .8, 750., 440.}));
    QVERIFY(!v.settings.contains(v.appKey("notepad") + "/pin"));
    gesture["macFrame"] = QJsonArray{42, .25, .75, 860., 475.};
    v.rememberMacFrame(row, gesture, "notepad");
    v.prefs["lanKey"] = false;
    QVERIFY(!v.sourceForAgent(row).contains("macFrame"));
    v.prefs["lanKey"] = true;
    v.presentationLan.clear();
    v.accountDomain.clear();
    QCOMPARE(v.sourceForAgent(row)["macFrame"].toArray(), gesture["macFrame"].toArray());
    v.forget(v.deviceKey());
    QVERIFY(!v.sourceForAgent(row).contains("macFrame"));
  }
  void desktopReturnGuards();
  void desktopReconnectGuards();
  void desktopReconnectProtocol();
  void agentInput();
  void framePipe_data();
  void framePipe();
  void discovery();
  void savedAccess();
  void deviceHome();
  void mcpScopeAndRevocation() {
    using J = QJsonObject;
    using A = QJsonArray;
    AgentBridge broker;
    int count = 0;
    broker.request = [&](QString, J args, AgentBridge::Done done) {
      ++count;
      if (args["action"] == "windows")
        done({{"ok", true},
              {"epoch", 77},
              {"windows",
               A{J{{"id", 1}, {"app", "Public"}, {"geometry", 2}},
                 J{{"id", 5}, {"app", "NotAuthorized"}, {"geometry", 2}}}}});
      else if (args["action"] == "find")
        done({{"ok", true}, {"nodes", A{J{{"focused", args.value("focused")},
                                            {"actions", A{"focus"}}}}},
              {"truncated", true}, {"truncatedBy", "limit"}});
      else
        done({{"ok", true}, {"nodes", A{J{{"actions", A{"toggle"}}}}}});
    };
    QVERIFY(broker.issue("", true, true).isEmpty());
    const auto pair = broker.issue("Scoped pair", false, false, {10, 11});
    QVERIFY(!pair.isEmpty() && broker.retireWindow(10));
    QCOMPARE(broker.clients().first().toMap()["scope"].toInt(), 1);
    QVERIFY(!broker.retireWindow(10));
    QVERIFY(broker.retireWindow(11) && broker.clients().isEmpty());
    auto id = broker.issue("Read only", false, false, {1});
    QVERIFY(!id.isEmpty());
    McpTestClient client;
    QVERIFY(client.start(broker.clients().first().toMap()));
    auto list =
        client.rpc("tools/list")["result"].toObject()["tools"].toArray();
    QCOMPARE(list.size(), 3);
    auto rows = client.call("windows");
    QCOMPARE(rows["windows"].toArray().size(), 1);
    QVERIFY(!QJsonDocument(rows).toJson().contains("NotAuthorized"));
    auto same = client.call("windows", {{"since", rows["snapshot"]}});
    QVERIFY(same["unchanged"].toBool() && same["windows"].toArray().isEmpty());
    J query{{"epoch", 77}, {"id", 1}, {"geometry", 2}, {"action", "tree"}};
    auto info = client.call("controls", query);
    QVERIFY(info["ok"].toBool());
    QVERIFY(!QJsonDocument(info).toJson().contains("toggle"));
    auto find = query;
    find["action"] = "find";
    for (bool focused : {false, true}) {
      find["focused"] = focused;
      const auto result = client.call("controls", find);
      QCOMPARE(result["truncatedBy"].toString(), QString("limit"));
      auto node = result["nodes"].toArray().first().toObject();
      QCOMPARE(node["focused"].toBool(), focused);
      QVERIFY(node["actions"].toArray().isEmpty());
    }
    auto calls = count;
    find["focused"] = "true";
    QVERIFY(client.call("controls", find).isEmpty());
    find["focused"] = true;
    find["action"] = "tree";
    QVERIFY(client.call("controls", find).isEmpty());
    query["id"] = 5;
    QCOMPARE(client.call("controls", query)["error"].toString(),
             QString("invalid-or-denied-window"));
    query["id"] = 1;
    query["action"] = "toggle";
    QVERIFY(client.call("controls", query).isEmpty());
    QVERIFY(client.call("action", query).isEmpty());
    QCOMPARE(calls, count);
    broker.revoke(id);
    QVERIFY(!QFileInfo::exists(client.path));
    QVERIFY(broker.clients().isEmpty());
    client.close();

    // A discovery process can exit without consuming its ticket. If a
    // process leaves during an active one-shot session, notify the owner.
    QString released;
    broker.cancel = [&](const QString &key) { released = key; };
    auto link = broker.issue("One handoff", true, true, {}, true);
    QVERIFY(!link.isEmpty());
    auto config = broker.clients().first().toMap();
    McpTestClient discovery;
    QVERIFY(discovery.start(config));
    QVERIFY(!discovery.call("connect", {{"device", "wrong"}})["ok"].toBool());
    discovery.close();
    McpTestClient active;
    QVERIFY(active.start(config));
    QVERIFY(released.isEmpty());
    QVERIFY(active.call("connect", {{"device", link}})["ok"].toBool());
    active.close();
    QTRY_COMPARE_WITH_TIMEOUT(released, link, 2500);
    broker.cancel = {};
    broker.revoke();
  }
  void repeatedWaitAndRealCollision() {
    QTcpServer occupied;
    QVERIFY(occupied.listen(QHostAddress::LocalHost));
    const auto addr = QString("listen@127.0.0.1:%1").arg(occupied.serverPort());
    Viewer v;
    v.connectHost(addr);
    QTRY_VERIFY_WITH_TIMEOUT(!v.peer, 3000);
    QVERIFY(!v.status().isEmpty());
    occupied.close();
    for (int i = 0; i < 8; ++i) {
      v.connectHost(addr);
      QVERIFY(v.peer);
      QSignalSpy changes(&v, &Viewer::changed);
      for (int j = 0; j < 10; ++j)
        v.connectHost(addr + " ");
      QCOMPARE(changes.count(), 0);
      QTest::qWait(60);
      QVERIFY(v.peer);
      QCOMPARE(v.endpoint, addr);
      v.disconnectHost();
      QVERIFY(!v.peer);
      QVERIFY(v.endpoint.isEmpty());
    }
  }
  void liveConsentDenial() {
    auto address = qEnvironmentVariable("ZP_TEST_DENIAL_ADDRESS");
    if (address.isEmpty())
      QSKIP("Run with the Windows deny-local.ps1 companion");
    zeph::Peer viewer(false, address.toStdString());
    bool paired = false;
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < 40000) {
      for (auto &event : viewer.poll()) {
        if (event.kind == zeph::Event::Pair)
          paired = true;
        QVERIFY(event.kind != zeph::Event::Control);
        if (event.kind == zeph::Event::Fault) {
          QVERIFY(paired);
          return;
        }
      }
      QVERIFY(viewer.frames().empty());
      QTest::qWait(15);
    }
    QFAIL("Host denial was not observed");
  }
  void liveWindowsCapture() {
    QString addr = qEnvironmentVariable("ZP_TEST_VIEWER_ADDRESS");
    if (addr.isEmpty())
      QSKIP("Run with the separate Windows --viewer-fixture companion");
    Viewer v;
    connect(&v, &Viewer::codesReady, &v, &Viewer::confirmPeer);
    v.connectHost(addr);
    QTRY_VERIFY_WITH_TIMEOUT(
        v.agents.contains("") && v.agents.at("")->shownTrack == 719, 40000);
    QVERIFY(v.connected());
    QVERIFY(!v.fusion());
    v.switchMode();
    QTRY_VERIFY_WITH_TIMEOUT(v.agents.contains("fixture") &&
                                 v.agents.at("fixture")->shownTrack == 720,
                             12000);
    QVERIFY(v.fusion());
    QVERIFY(!v.agents.contains(""));
    QCOMPARE(v.sources.size(), 1);
    v.send({{"action", "fixtureDone"}});
    QTest::qWait(250);
    v.disconnectHost();
    QVERIFY(v.agents.empty());
    QVERIFY(v.sources.isEmpty());
  }
  void catalogReads() {
    CatalogReadProbe data;
    for (int i = 0; i < 128; ++i)
      data.rows.append(QVariantMap{{"name", "App" + QString::number(i)},
                                   {"open", i % 2 == 0}});
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"qml(
      import QtQml
      import "."
      QtObject {
        id: root
        required property var session
        readonly property AppCatalog catalog: AppCatalog { session: root.session }
        property string query: ""
        property string edit: ""
        readonly property int matches: catalog.rows.filter(x => x.name.includes(query)).length
        readonly property int active: catalog.rows.filter(x => x.open).length
        readonly property bool editing: !!catalog.rows.find(x => x.name === edit)
      }
    )qml", QUrl("qrc:/ui/CatalogProbe.qml"));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    std::unique_ptr<QObject> model(component.createWithInitialProperties(
        {{"session", QVariant::fromValue(&data)}}));
    QVERIFY2(model, qPrintable(component.errorString()));
    QCOMPARE(model->property("matches").toInt(), 128);
    QCOMPARE(model->property("active").toInt(), 64);
    const auto initial = data.reads;
    model->setProperty("query", "App12");
    QCOMPARE(model->property("matches").toInt(), 9);
    model->setProperty("edit", "App127");
    QVERIFY(model->property("editing").toBool());
    const auto filtered = data.reads;
    data.rows.clear();
    emit data.catalogChanged();
    QCOMPARE(model->property("matches").toInt(), 0);
    QCOMPARE(model->property("active").toInt(), 0);
    QVERIFY(!model->property("editing").toBool());
    qInfo() << "catalog-reads" << initial << filtered - initial << data.reads - filtered;
    QCOMPARE(initial, 1);
    QCOMPARE(filtered, initial);
    QCOMPARE(data.reads, filtered + 1);

    // Rebind to the real viewer model. Late changes from the previous session
    // cannot restore its rows. A host-only shell has no catalog at all.
    Viewer v;
    v.timer.stop();
    v.epoch = 42;
    v.rights = zeph::Fusion | zeph::Launch;
    v.catalogItem({{"app", "sample"}, {"title", "App127"}, {"launchable", true}});
    QVERIFY(model->setProperty("session", QVariant::fromValue(&v)));
    QCOMPARE(model->property("matches").toInt(), 1);
    QVERIFY(model->property("editing").toBool());
    emit data.catalogChanged();
    QCOMPARE(data.reads, filtered + 1);
    QCOMPARE(model->property("matches").toInt(), 1);
    v.rights &= ~zeph::Launch;
    emit v.catalogChanged();
    QCOMPARE(model->property("matches").toInt(), 0);
    QVERIFY(!model->property("editing").toBool());
    v.sources[8] = {{"app", "sample"}, {"id", 8}, {"track", 38}};
    emit v.catalogChanged();
    QCOMPARE(model->property("active").toInt(), 1);
    QVERIFY(model->setProperty("session", QVariant::fromValue<QObject *>(nullptr)));
    QCOMPARE(model->property("active").toInt(), 0);
    emit v.catalogChanged();
    QCOMPARE(model->property("matches").toInt(), 0);
  }
  void catalogBatch() {
    Viewer v;
    v.timer.stop();
    v.epoch = 42;
    v.rights = zeph::Launch | zeph::Desktop | zeph::Fusion;
    v.device = "model";
    v.isFusion = true;
    auto &menu = v.startMenu;
    menu.generation = v.epoch;
    QElapsedTimer clock;
    clock.start();
    for (int i = 0; i < 1024; ++i) {
      const auto key = "tool-" + QString::number(i);
      const auto index = QString::number((i * 113) % 1024);
      const auto title = i % 8 ? "Viewer Service Tool " + index
                               : "远程记事本 " + index;
      v.catalogItem({{"app", key}, {"title", title}, {"launchable", true}});
    }
    const double loadMs = clock.nsecsElapsed() / 1e6;
    v.settings.setValue(v.appKey("tool-29") + "/pin", true);
    v.settings.setValue(v.appKey("tool-30") + "/pin", true);
    v.remember("tool-29");
    v.remember("tool-39");
    v.apps["tool-22"]["launchable"] = false;
    v.solo = "tool-42";
    for (int i = 1; i <= 32; ++i)
      v.sources[i] = {{"app", QString("tool-%1").arg(i <= 3 ? 42 : i)},
                      {"id", i}, {"track", 10000 + i}, {"owner", i == 1 ? 2 : 0},
                      {"restricted", i == 22}, {"title", "PrivateCaption"}};
    v.sources[33] = {{"app", "tool-42"}, {"id", 33}, {"owner", 1}, {"menu", true}};
    v.sources[34] = {{"app", "tool-42"}, {"id", 34}, {"owner", 1}, {"popupSurface", true}};
    v.sources[1]["activeDialog"] = true;
    v.sources[1]["popupSurface"] = true;
    QVERIFY(v.keywords.value("tool-8").contains("yuanchengjishiben"));
    QVERIFY(v.keywords.value("tool-7").contains("viewerservicetool"));
    QVector<double> listMs, menuMs;
    QVariantList library;
    QJsonObject packet;
    for (int i = 0; i < 5; ++i) {
      clock.restart();
      library = v.entries();
      listMs << clock.nsecsElapsed() / 1e6;
      clock.restart();
      packet = menu.snapshot();
      menuMs << clock.nsecsElapsed() / 1e6;
    }
    const auto rows = packet["apps"].toArray();
    QCOMPARE(library.size(), 1055);
    QCOMPARE(rows.size(), 1023);
    QCOMPARE(library.first().toMap().value("app").toString(), "tool-29");
    QCOMPARE(library.first().toMap().value("id").toInt(), 29);
    QSet<QString> emitted;
    int next = 0;
    for (const auto &value : library) {
      const auto item = value.toMap();
      const auto app = item.value("app").toString();
      QCOMPARE(item.value("parked").toBool(), app != "tool-42");
      if (item.value("restricted").toBool() || item.value("owner").toInt() ||
          emitted.contains(app))
        continue;
      emitted.insert(app);
      const auto row = rows.at(next++).toObject();
      const auto entry = menu.targets.value(row["key"].toString());
      QCOMPARE(entry.value("uid"), item.value("uid"));
      QCOMPARE(entry.value("app"), item.value("app"));
      QCOMPARE(row["title"].toString(), item["name"].toString());
      if (app == "tool-42")
        QCOMPARE(entry.value("id").toInt(), 2);
    }
    QCOMPARE(next, rows.size());

    // The previous key must stop resolving before the next snapshot even
    // when the numeric ID and track have not changed.
    const auto firstKey = rows.first().toObject().value("key").toString();
    QCOMPARE(menu.currentTarget(firstKey).value("id").toInt(), 29);
    v.sources[29]["owner"] = 5;
    QVERIFY(menu.currentTarget(firstKey).isEmpty());
    v.sources[29]["owner"] = 0;
    v.sources[29]["restricted"] = true;
    QVERIFY(menu.currentTarget(firstKey).isEmpty());
    v.sources[29]["restricted"] = false;
    v.sources[29]["track"] = 10030;
    QVERIFY(menu.currentTarget(firstKey).isEmpty());
    v.sources[29]["track"] = 10029;
    v.suspended = true;
    QVERIFY(menu.currentTarget(firstKey).isEmpty());
    v.suspended = false;
    ++v.epoch;
    QVERIFY(menu.currentTarget(firstKey).isEmpty());
    --v.epoch;
    QCOMPARE(menu.currentTarget(firstKey).value("id").toInt(), 29);
    const auto payload = QJsonDocument(packet).toJson(QJsonDocument::Compact);
    QVERIFY(!payload.contains("PrivateCaption") && !payload.contains("tool-"));
    std::sort(listMs.begin(), listMs.end());
    std::sort(menuMs.begin(), menuMs.end());
    qInfo() << "catalog-ms" << loadMs << listMs[2] << menuMs[2]
            << "content" << QCryptographicHash::hash(
                   payload + QJsonDocument::fromVariant(library).toJson(QJsonDocument::Compact),
                   QCryptographicHash::Sha256).toHex().left(16);
    // A dialog belonging to a different app must remain reachable in solo mode.
    v.solo = "tool-13";
    v.parked.insert("tool-30");
    for (const auto &row : v.entries()) {
      const auto item = row.toMap();
      const auto app = item.value("app").toString();
      QCOMPARE(item.value("parked").toBool(), v.parked.contains(app) || v.filtered(app));
    }
    v.catalogItem({{"app", "tool-7"}, {"title", "Café\tDemo"}, {"launchable", true}});
    QVERIFY(v.keywords.value("tool-7").contains("cafedemo cd"));
    v.rights &= ~zeph::Launch;
    QCOMPARE(v.entries().size(), 32);
    QCOMPARE(menu.snapshot()["apps"].toArray().size(), 29);
    v.rights &= ~zeph::Fusion;
    QVERIFY(menu.snapshot().isEmpty());
  }
  void localStartMenu() {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    {
      QSettings legacy(profile.filePath("test.ini"), QSettings::IniFormat);
      legacy.setValue("hotkey", "ctrlOptK");
    }
    {
      Viewer previous(&profile);
      QCOMPARE(previous.preferences().value("hotkeyTarget").toString(), "palette");
      QCOMPARE(previous.preferences().value("hotkey").toString(), "ctrlOptK");
      previous.setPreference("hotkeyTarget", "start");
      previous.setPreference("hotkey", "off");
    }
    {
      Viewer reopened(&profile);
      QCOMPARE(reopened.preferences().value("hotkeyTarget").toString(), "start");
      QCOMPARE(reopened.preferences().value("hotkey").toString(), "off");
    }
    Viewer v;
    v.timer.stop();
    auto &start = v.startMenu;
    QVERIFY(!start.eligible());
    v.setPreference("hotkey", "cmdSpace");
    v.setPreference("hotkeyTarget", "invalid");
    QCOMPARE(v.preferences().value("hotkey").toString(), "optSpace");
    QCOMPARE(v.preferences().value("hotkeyTarget").toString(), "start");
    QVERIFY(!start.shortcutSession());
    v.setPreference("hotkey", "ctrlOptK");
    QCOMPARE(v.settings.value("hotkeyTarget").toString(), "start");
    v.setPreference("hotkey", "optSpace");
    QVERIFY(!start.showByShortcut(11));
    QVERIFY(!v.busy() && !start.process);
    v.epoch = 11;
    v.rights = zeph::Launch | zeph::Desktop | zeph::Fusion;
    QVERIFY(!v.canAdjustPicture());
    v.supportsMedia = true;
    QVERIFY(v.agentConfiguration({})["pictureMenu"].toBool());
    QVERIFY(!v.agentConfiguration("test")["pictureMenu"].toBool());
    v.selectPicturePreset("smooth");
    v.selectPicturePreset("not-a-profile");
    QCOMPARE(v.preferences()["quality"].toString(), "smooth");
    QCOMPARE(Viewer::pictureProfile("smooth"), 2);
    v.supportsMedia = false;
    v.selectPicturePreset("balanced");
    QCOMPARE(v.preferences()["quality"].toString(), "smooth");
    QVERIFY(!start.eligible());
    v.isFusion = true;
    QVERIFY(start.eligible());
    start.generation = v.epoch;
    const QString key = "test.exe";
    const QString image = QString::fromLatin1(QByteArray(4096, 'A').toBase64());
    QJsonObject app{{"app", key}, {"title", "记事本"}, {"startPin", 3},
                    {"startRecent", 2}, {"startFrequent", 1},
                    {"launchable", true}, {"icon", image}};
    v.catalogItem(app);
    v.catalogItem({{"app", "denied"}, {"title", "Hidden"}});
    auto catalog = start.snapshot();
    QVERIFY(catalog.value("launch").toBool());
    QVERIFY(!start.showByShortcut(11)); // The hotkey cannot spawn a missing helper.
    {
      QProcess echo;
      echo.start("/bin/cat");
      QVERIFY(echo.waitForStarted());
      start.process = &echo;
      QCOMPARE(start.shortcutSession(), quint64(11));
      QVERIFY(start.showByShortcut(11));
      QVERIFY(echo.waitForReadyRead(1000));
      QCOMPARE(echo.readAll(), QByteArray("{\"toggle\":true}\n"));
      QVERIFY(!start.showByShortcut(12));
      QVERIFY(v.showWindowsStart());
      QVERIFY(echo.waitForReadyRead(1000));
      QCOMPARE(echo.readAll(), QByteArray("{\"show\":true}\n"));
      v.suspended = true;
      QVERIFY(!v.showWindowsStart());
      QVERIFY(!start.showByShortcut(11));
      v.suspended = false;
      v.rights &= ~zeph::Launch;
      QVERIFY(!start.showByShortcut(11));
      v.rights |= zeph::Launch;
      v.watchOnly = true;
      QVERIFY(!start.showByShortcut(11));
      v.watchOnly = false;
      v.viewerPulse.transport(true, 1);
      QVERIFY(!start.showByShortcut(11));
      v.viewerPulse.transport(false, 2);
      v.setPreference("hotkeyTarget", "palette");
      QVERIFY(!start.showByShortcut(11));
      v.setPreference("hotkey", "off");
      v.setPreference("hotkeyTarget", "start");
      QVERIFY(!start.showByShortcut(11));
      echo.closeWriteChannel();
      QVERIFY(echo.waitForFinished(1000));
      QVERIFY(echo.readAll().isEmpty());
    }
    auto rows = catalog.value("apps").toArray();
    QCOMPARE(rows.size(), 1);
    const auto first = rows.first().toObject();
    const auto token = first["key"].toString();
    QCOMPARE(catalog["icons"].toObject()[token].toString(), image);
    QVERIFY(start.snapshot()["icons"].toObject().isEmpty());
    QCOMPARE(first["pin"].toInt(), -1);
    QCOMPARE(first["recent"].toInt(), -1);
    QVERIFY(!first.contains("frequent"));
    QVERIFY(first["words"].toString().contains("jishiben"));
    QVERIFY(first["words"].toString().contains("jsb"));
    QVERIFY(!QJsonDocument(catalog).toJson().contains("test.exe"));
    QJsonObject pin{{"action", "pin"}, {"key", token}};
    QVERIFY(!catalog["canPin"].toBool() && !start.accept(pin));
    v.personalPair = v.remembered = true;
    auto personal = start.snapshot()["apps"].toArray().first().toObject();
    QVERIFY(!personal["adminLaunch"].toBool()); // previous host
    app["adminLaunch"] = true;
    v.catalogItem(app);
    QVERIFY(v.adminSessionFor(key).isEmpty()); // launch without keyboard control
    v.rights |= zeph::Input;
    QVERIFY(start.snapshot()["apps"].toArray().first().toObject()["adminLaunch"].toBool());
    const auto grant = start.currentTarget(token);
    QCOMPARE(grant["adminSession"].toString(), QStringLiteral("11"));
    QSignalSpy notices(&v, &Viewer::adminNotice);
    v.watchOnly = true;
    QVERIFY(!start.accept({{"action", "launchAdmin"}, {"key", token}}));
    v.watchOnly = false;
    v.oneTimePair = true;
    QVERIFY(!v.runAsAdministrator(grant));
    v.oneTimePair = false;
    auto stale = grant;
    stale["adminSession"] = "10";
    QVERIFY(!v.runAsAdministrator(stale));
    QVERIFY(!start.accept({{"action", "launchAdmin"}, {"key", token}, {"args", "ignored"}}));
    QVERIFY(!start.accept({{"action", "launchAdmin"}, {"key", key}}));
    QCOMPARE(notices.count(), 3);
    v.adminOp = 22;
    QVERIFY(!v.runAsAdministrator(grant));
    QCOMPARE(notices.last().first().toString(), QStringLiteral("busy"));
    v.receive({{"type", "ack"}, {"epoch", 11}, {"revision", 1}, {"op", 22},
               {"action", "launchAdmin"}, {"ok", false}, {"reason", "cancelled"}});
    QVERIFY(!v.adminOp && !v.launchOp);
    QCOMPARE(notices.last().first().toString(), QStringLiteral("cancelled"));
    v.rights &= ~zeph::Input;
    QCOMPARE(personal["pin"].toInt(), 3);
    QCOMPARE(personal["recent"].toInt(), 14);
    QCOMPARE(personal["frequent"].toInt(), 1);
    QVERIFY(start.snapshot()["canPin"].toBool());
    v.watchOnly = true;
    QVERIFY(!start.accept(pin));
    v.watchOnly = false;
    QVERIFY(!start.accept({{"action", "pin"}, {"key", key}}));
    QVERIFY(start.accept(pin) && start.accept(pin));
    QCOMPARE(start.snapshot()["apps"].toArray().first().toObject()["pin"].toInt(), 0);
    QVERIFY(start.accept({{"action", "unpin"}, {"key", token}}));
    QCOMPARE(start.snapshot()["apps"].toArray().first().toObject()["pin"].toInt(), 3);
    QVERIFY(start.accept(pin));
    v.remember(key);
    personal = start.snapshot()["apps"].toArray().first().toObject();
    QCOMPARE(personal["pin"].toInt(), 0);
    QCOMPARE(personal["recent"].toInt(), 0);
    QSignalSpy preferences(&v, &Viewer::windowPreferencesRequested);
    QVERIFY(!start.accept({{"action", "preferences"}, {"key", key}}));
    QVERIFY(start.accept({{"action", "preferences"}, {"key", token}}));
    QCOMPARE(preferences.size(), 1);
    QCOMPARE(preferences[0][0].toString(), key + "/0/0");
    QSignalSpy actions(&v, &Viewer::showWorkspace);
    QVERIFY(start.accept({{"action", "files"}}));
    QVERIFY(start.accept({{"action", "home"}}));
    QCOMPARE(actions.size(), 2);
    QCOMPARE(actions[0][0].toInt(), 4);
    QCOMPARE(actions[1][0].toInt(), 0);
    QVERIFY(!start.accept({{"action", "open"}, {"key", key}}));
    QJsonObject request{{"action", "open"}, {"key", token}};
    v.suspended = true;
    QVERIFY(!start.accept(request));
    v.suspended = false;
    v.rights &= ~zeph::Launch;
    QVERIFY(!start.accept(request));
    QVERIFY(start.snapshot()["apps"].toArray().isEmpty());
    v.sources[9] = {{"app", key}, {"id", 9}, {"track", 24},
                    {"title", "Private title"}};
    auto window = start.snapshot();
    QCOMPARE(window["apps"].toArray().size(), 1);
    QVERIFY(!QJsonDocument(window).toJson().contains("Private title"));
    QVERIFY(!window["apps"].toArray().first().toObject().contains("frequent"));
    request["key"] = window["apps"].toArray().first().toObject()["key"];
    for (auto action : {"quitWindows", "quitLocal", "isolate", "showAll"})
      QVERIFY(!start.accept({{"action", action}, {"key", request["key"]}}));
    v.sources[9]["track"] = 25;
    QVERIFY(!start.accept(request));
    v.sources[9]["restricted"] = true;
    QVERIFY(start.snapshot()["apps"].toArray().isEmpty());
    v.hiddenView = true;
    QVERIFY(!start.accept({{"action", "files"}}));
    v.hiddenView = false;
    ++v.epoch;
    QVERIFY(!start.accept({{"action", "home"}}));
    v.clear();
    QVERIFY(!start.generation && start.targets.isEmpty() && start.art.isEmpty());
    v.epoch = 0;
  }
  void catalogAliasesAndArtwork() {
    Viewer v;
    v.timer.stop();
    v.epoch = 35;
    v.rights = zeph::Launch | zeph::Fusion;
    v.isFusion = true;
    auto &start = v.startMenu;
    start.generation = v.epoch;
    auto add = [&](QString key, QString title, QString query) {
      v.catalogItem({{"app", key}, {"title", title}, {"launchable", true}});
      QVERIFY(v.keywords.value(key).split(' ').contains(query));
    };
    add("C:\\Tools\\cmd.exe", "命令提示符", "cmd");
    add("packaged.wechat", "微信", "wechat");
    add("browser", "Microsoft Edge", "edge");
    add("editor", "Notepad", "jsb");
    add("dev", "Visual Studio 2022", "vs2022");
    add("Code", "Visual Studio Code", "vscode");
    add("Word", "Microsoft Word", "文档");
    add("Excel", "Excel", "表格");
    add("Slides", "PowerPoint", "ppt");
    add("Console", "终端", "wt");
    add("Shell", "PowerShell 7 (x64)", "pwsh");
    add("Calc", "Calculator", "jsq");
    add("Developer", "微信开发者工具", "微信开发者工具");
    QVERIFY(!v.keywords["Developer"].split(' ').contains("wechat"));
    const auto initial = start.snapshot();
    QCOMPARE(initial["apps"].toArray().size(), 13);
    QVERIFY(!QJsonDocument(initial).toJson().contains("Tools"));
    const auto key = start.targetKeys.value("editor");
    QImage source(64, 64, QImage::Format_ARGB32_Premultiplied);
    source.fill(QColor(55, 99, 241));
    const auto encoded = zeph::artwork::highResolution(source);
    QVERIFY(encoded.startsWith("png:") && encoded.size() <= zeph::artwork::maxWire);
    QVERIFY(zeph::artwork::dataUrl("png:broken").isEmpty());
    QVERIFY(zeph::artwork::dataUrl(encoded + QString(5600, 'x')).isEmpty());
    auto app = v.apps["editor"];
    app["icon"] = encoded;
    v.catalogDirty = false;
    v.catalogItem(app);
    QVERIFY(!v.catalogDirty && !start.needCatalog);
    const auto patch = start.iconUpdates();
    QCOMPARE(patch.size(), 1);
    const auto data = patch.value(key).toString();
    QVERIFY(data.startsWith("data:image/png;base64,"));
    const auto image = QImage::fromData(QByteArray::fromBase64(data.section(',', 1).toLatin1()));
    QCOMPARE(image.size(), source.size());
    QCOMPARE(image.pixelColor(0, 0), source.pixelColor(0, 0));
    app.remove("icon");
    app["startRecent"] = 1;
    v.catalogItem(app);
    QVERIFY(v.catalogDirty && start.iconUpdates().isEmpty());
    QCOMPARE(v.nativeIcon("editor"), data);
    // A warmed catalog can arrive with all Shell images in one update.
    // The first packet prioritizes favorites and later packets only paint.
    for (int i = 0; i < 38; ++i)
      v.catalogItem({{"app", QString("app-%1").arg(i)}, {"title", QString("App %1").arg(i)},
                     {"launchable", true}, {"icon", encoded}});
    v.pinApp("app-37");
    auto batch = start.snapshot()["icons"].toObject();
    QVERIFY(batch.contains(start.targetKeys.value("app-37")));
    QVERIFY(!start.pendingArt.isEmpty());
    QSet<QString> seen;
    for (int turn = 0; !batch.isEmpty() && turn < 5; ++turn) {
      QVERIFY(batch.size() <= 16);
      for (auto id : batch.keys()) {
        QVERIFY(!seen.contains(id) && start.targets.contains(id));
        seen.insert(id);
      }
      batch = start.iconUpdates();
    }
    QCOMPARE(seen.size(), 38);
    QVERIFY(start.pendingArt.isEmpty() && start.snapshot()["icons"].toObject().isEmpty());
    v.clear();
    v.epoch = 0;
  }
  void separateArtwork() {
    Viewer v;
    v.timer.stop();
    v.epoch = 7;
    auto icon = QString::fromLatin1(QByteArray(4096, 'A').toBase64());
    QJsonObject row{{"app", "test"}, {"title", "Text"}, {"launchable", false},
                    {"icon", ""}, {"artwork", 2}};
    QJsonObject image{{"app", "test"}, {"icon", icon}, {"epoch", 7},
                      {"ticket", 2}, {"launchable", true}};
    v.catalogArtwork(image);
    QVERIFY(v.apps.isEmpty());
    v.catalogItem(row);
    QCOMPARE(v.apps.value("test")["icon"].toString(), icon);
    QVERIFY(v.pendingArtwork.isEmpty());
    image["icon"] = QString::fromLatin1(QByteArray(4096, 'B').toBase64());
    image["epoch"] = 6;
    v.catalogArtwork(image);
    row["artwork"] = 3;
    v.catalogItem(row);
    image["epoch"] = 7;
    v.catalogArtwork(image);
    QCOMPARE(v.apps.value("test")["icon"].toString(), icon);
    image["ticket"] = 3;
    v.catalogArtwork(image);
    QCOMPARE(v.apps.value("test")["icon"].toString(), image.value("icon").toString());
    QVERIFY(!v.apps.value("test")["launchable"].toBool());
    v.epoch = 0;
  }
  void lateIcon() {
    Viewer v;
    v.timer.stop();
    const QString key = "icon-test";
    auto &a =
        *v.agents.emplace(key, std::make_unique<Viewer::Agent>()).first->second;
    a.app = key;
    a.process.start("/bin/cat");
    QVERIFY(a.process.waitForStarted());
    const auto pid = a.process.processId();
    QJsonObject app{{"app", key}, {"title", "Title"}, {"icon", ""}};
    v.catalogItem(app);
    QVERIFY(v.icons.value(key).isEmpty());
    app["icon"] = "invalid";
    v.catalogItem(app);
    QVERIFY(v.icons.value(key).isEmpty());
    const auto image = QString::fromLatin1(QByteArray(4096, 'A').toBase64());
    v.catalogItem({{"app", "other"}, {"title", "Other"}, {"icon", image}});
    app["icon"] = image;
    v.catalogDirty = false;
    QSignalSpy artwork(&v, &Viewer::appIconChanged);
    v.catalogItem(app);
    QVERIFY(!v.catalogDirty);
    QCOMPARE(artwork.count(), 1);
    QCOMPARE(artwork.first().first().toString(), key);
    QVERIFY(v.icons.value(key).startsWith("data:image/png;base64,"));
    auto keywords = v.keywords.value(key);
    v.catalogItem(app);
    QVERIFY(!v.catalogDirty);
    QCOMPARE(artwork.count(), 1);
    app["title"] = "Updated";
    v.catalogItem(app);
    QVERIFY(v.catalogDirty);
    for (const auto field : {"launchable", "documents"}) {
      v.catalogDirty = false;
      app[field] = true;
      v.catalogItem(app);
      QVERIFY(v.catalogDirty);
    }
    QCOMPARE(artwork.count(), 1);
    QVERIFY(v.keywords.value(key) != keywords);
    QCOMPARE(a.process.processId(), pid);
    a.process.closeWriteChannel();
    QVERIFY(a.process.waitForFinished());
    // A late icon must update only the matching running agent, once.
    auto payload = a.process.readAllStandardOutput();
    QVERIFY(payload.size() > 4);
    QCOMPARE(qFromBigEndian<quint32>(payload.constData()), payload.size() - 4);
    auto message = QJsonDocument::fromJson(payload.mid(4)).object();
    QCOMPARE(message["type"].toString(), QString("identity"));
    QCOMPARE(message["icon"].toString(), image);
  }
  void frameTurns() {
    Viewer v;
    v.timer.stop();
    const QString key = "frame-turns";
    auto &a =
        *v.agents.emplace(key, std::make_unique<Viewer::Agent>()).first->second;
    a.app = key;
    // Drain synthetic packets, no AppKit process or display. Each completion
    // below is one simulated acknowledgement of the shared frame slot.
    a.process.setStandardOutputFile(QProcess::nullDevice());
    a.process.start("/bin/cat");
    QVERIFY(a.process.waitForStarted());
    for (int i = 1; i <= 9; ++i) {
      v.sources[i] = {{"id", i}, {"app", key}, {"track", i + 100}};
      v.interest[i + 100] = i == 9 ? 3 : 2;
    }
    auto batch = [&]() {
      std::vector<zeph::Frame> frames;
      for (uint64_t i = 1; i <= 9; ++i)
        frames.push_back({i + 100, 1, 1, {12, 22, 32, 255}});
      v.receiveFrames(std::move(frames));
    };
    auto next = [&]() {
      a.busy = false;
      v.pump(a);
    };
    v.receiveFrames({});
    QVERIFY(v.activeMedia.hasExpired());
    batch();
    QVERIFY(!v.activeMedia.hasExpired());
    QList<int> initial;
    while (a.busy && initial.size() < 10) {
      initial.append(int(a.outstanding) - 100);
      next();
    }
    QCOMPARE(initial.size(), 9);
    QCOMPARE(QSet<int>(initial.begin(), initial.end()).size(), 9);
    std::array<int, 10> last{}, worst{}, count{};
    for (int turn = 1; turn <= 1800; ++turn) {
      a.busy = true;
      batch();
      QCOMPARE(a.frames.size(), 9);
      next();
      QVERIFY(a.busy);
      int id = int(a.outstanding) - 100;
      QVERIFY(id >= 1 && id <= 9);
      worst[id] = std::max(worst[id], turn - last[id]);
      ++count[id];
      last[id] = turn;
    }
    int background = *std::max_element(worst.begin() + 1, worst.begin() + 9);
    qInfo() << "frame-turns initial" << initial << "selected" << count[9]
            << "max-gap" << worst[9] << "background-gap" << background;
    auto drain = [&] {
      while (a.busy)
        next();
    };
    drain();
    v.pendingActivation = v.sources[4];
    batch();
    QCOMPARE(a.outstanding, 104);
    drain();
    v.pendingActivation = {};
    // A key-window hint cannot revive a retired or held video stream.
    v.held[109] = 1;
    v.retiredForWake.insert(108);
    v.interest[108] = 3;
    v.interest[107] = 3;
    batch();
    QCOMPARE(a.outstanding, 107);
    QCOMPARE(a.frames.size(), 6);
    for (int i = 1; i <= 6; ++i)
      QVERIFY(a.frames.contains(i));
    drain();
    v.held.clear();
    v.retiredForWake.clear();
    v.interest.clear();
    // Change the key window on every turn. Keep each backlogged source
    // within two rotations, including frames replaced during an in-flight read.
    last.fill(0);
    for (int turn = 1; turn <= 900; ++turn) {
      v.interest.clear();
      v.interest[101 + (turn * 5) % 9] = 3;
      a.busy = true;
      batch();
      v.frame({101, 1, 1, {44, 33, 22, 255}});
      QCOMPARE(a.frames.size(), 9);
      QCOMPARE(a.frames[1].bgra[0], 44);
      next();
      const auto id = a.outstanding - 100;
      QVERIFY(id >= 1 && id <= 9);
      last[id] = turn;
      QVERIFY(turn - *std::min_element(last.begin() + 1, last.end()) < 18);
    }
    drain();
    v.receiveFrames({{103, 1, 1, {12, 22, 32, 255}}});
    QVERIFY(a.busy && a.frames.isEmpty());
    QCOMPARE(a.outstanding, 103);
    drain();
    v.receiveFrames({{130, 1, 1, {12, 22, 32, 255}}, {108, 2, 1, {0}}});
    QVERIFY(!a.busy && a.frames.isEmpty());
    a.process.closeWriteChannel();
    QVERIFY(a.process.waitForFinished(5000));
    QCOMPARE(a.process.exitCode(), 0);
    QCOMPARE(initial.front(), 9);
    QVERIFY(count[9] >= 900);
    QVERIFY(worst[9] <= 2 && background <= 18);
    for (int id = 1; id <= 8; ++id)
      QVERIFY(count[id] >= 99);
  }
  void shortcutBackground() {
    Viewer v;
    v.timer.stop();
    v.epoch = 1;
    v.rights = zeph::standard;
    v.device = "shortcut-test-device";
    QSignalSpy done(&v, &Viewer::shortcutFinished);
    QSignalSpy busy(&v, &Viewer::shortcutBusyChanged);
    QSignalSpy added(&v, &Viewer::shortcutsChanged);
    v.isFusion = true;
    v.apps["editor"] = {{"title", "Editor"}, {"launchable", true}};
    v.apps["other"] = {{"title", "Other"}};
    QElapsedTimer clock;
    clock.start();
    const auto key = v.createShortcut("editor");
    const auto elapsed = clock.nsecsElapsed();
    QVERIFY(!key.isEmpty());
    qInfo() << "shortcut-dispatch-ms" << elapsed / 1e6;
    // A newly signed bundle must not be published in this event loop turn.
    QVERIFY(v.creatingShortcut() && !v.validShortcut(key));
    QCOMPARE(v.createShortcut("editor"), key);
    QVERIFY(v.createShortcut("other").isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(v.validShortcut(key), 6000);
    QCOMPARE(busy.size(), 2);
    QCOMPARE(added.size(), 1);
    QCOMPARE(done.size(), 1);
    QVERIFY(done.takeFirst().at(0).toBool());
    QVERIFY(!v.creatingShortcut());
    QCOMPARE(v.createShortcut("editor"), key);
    QVERIFY(!v.creatingShortcut() && done.isEmpty());
    QCOMPARE(busy.size(), 2);
    QVERIFY(v.shortcutFile(key).startsWith(v.bundles.path() + "/Applications/Zephpane/"));
    QDir root(v.shortcutRoot());
    const auto found = root.entryList({"*.app"}, QDir::Dirs);
    QCOMPARE(found.size(), 1);
    const auto path = root.filePath(found.first());
    // Simulate a shortcut made by another version in the temporary workspace.
    QFile stamp(path + "/Contents/Resources/Viewer.sha256");
    QVERIFY(stamp.open(QIODevice::ReadWrite));
    QCOMPARE(stamp.readAll().size(), 32);
    QVERIFY(stamp.seek(0));
    QCOMPARE(stamp.write(QByteArray(32, 'x')), 32);
    stamp.close();
    QSignalSpy manage(&v, &Viewer::shortcutRequested);
    QVERIFY(v.createShortcut("editor").isEmpty());
    QCOMPARE(manage.size(), 1);
    const auto entries = v.shortcuts();
    QCOMPARE(entries.size(), 1);
    QVERIFY(entries.first().toMap().value("outdated").toBool());
    QVERIFY(stamp.open(QIODevice::ReadOnly));
    QCOMPARE(stamp.readAll(), QByteArray(32, 'x'));
    stamp.close();
    QVERIFY(!v.repairShortcut("unknown"));
    QVERIFY(v.repairShortcut(key, true));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 6000);
    QVERIFY(done.takeFirst().at(0).toBool());
    QVERIFY(!v.shortcuts().first().toMap().value("outdated").toBool());
    QVERIFY(v.revealShortcut(key));
    QVERIFY(!v.repairShortcut(key));
    v.remembered = v.personalPair = true;
    v.apps["editor"]["documents"] = true;
    v.apps["editor"]["documentProfile"] = "studio";
    v.apps["editor"]["solutionReview"] = true;
    QVERIFY(v.shortcuts().first().toMap().value("typesChanged").toBool());
    QVERIFY(v.repairShortcut(key, true));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 6000);
    QVERIFY(done.takeFirst().at(0).toBool());
    QCOMPARE(v.shortcutFile(key), path + "/Contents/Resources/Target.zplnk");
    const auto refreshed = v.shortcuts().first().toMap();
    QVERIFY(!refreshed.value("outdated").toBool());
    QVERIFY(refreshed.value("extensions").toStringList().isEmpty()); // No Finder rule, just pinned.
    QVERIFY(QDir(path).removeRecursively());
    QVERIFY(!v.repairShortcut(key, true));
    QVERIFY(!QFileInfo::exists(path));
    QVERIFY(v.repairShortcut(key));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 6000);
    QVERIFY(done.takeFirst().at(0).toBool());
    QVERIFY(v.validShortcut(key));
    QVERIFY(v.removeShortcut(key));
    QCOMPARE(v.createShortcut("editor"), key);
    QFile other(path); // the final name becomes occupied during preparation
    QVERIFY(other.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    QCOMPARE(other.write("untouched"), 9);
    other.close();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 6000);
    QVERIFY(!done.takeFirst().at(0).toBool());
    QVERIFY(!v.validShortcut(key) && !v.creatingShortcut());
    QVERIFY(other.open(QIODevice::ReadOnly));
    QCOMPARE(other.readAll(), QByteArray("untouched"));
    other.close();
    QVERIFY(v.createShortcut("editor").isEmpty());
    QVERIFY(!v.creatingShortcut() && done.isEmpty());
  }
  void shortcutStaleJobs() {
    Viewer v;
    v.timer.stop();
    QSignalSpy finished(&v, &Viewer::shortcutFinished);
    QSignalSpy changes(&v, &Viewer::shortcutsChanged);
    const auto root = v.shortcutRoot();
    QVERIFY(root.startsWith(v.bundles.path() + "/Applications/"));
    const auto files = [&] {
      return QDir(root).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
    };
    for (int i = 0; i < 8; ++i) {
      v.epoch = 13;
      v.device = "private-model";
      v.rights = zeph::standard;
      v.isFusion = true;
      v.hiddenView = false;
      v.apps["editor"] = {{"title", "Editor"}};
      const auto key = v.createShortcut("editor");
      QVERIFY(!key.isEmpty() && v.creatingShortcut());
      QCOMPARE(v.createShortcut("editor"), key);
      QCOMPARE(files().size(), 1);
      QVERIFY(files().first().startsWith(".creating-"));
      // A worker can complete, but its result callback cannot run until
      // this event loop turn yields. Change one condition before it does.
      switch (i) {
      case 0: v.device = "another-device"; break;
      case 1: ++v.epoch; break;
      case 2: ++v.keyRequest; break;
      case 3: v.isFusion = false; break;
      case 4: v.rights &= ~zeph::Fusion; break;
      case 5: v.apps.clear(); break;
      case 6: v.hiddenView = true; break;
      case 7:
        v.settings.setValue("shortcuts/" + key, "concurrent-record");
        break;
      }
      QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 6000);
      QVERIFY(!finished.takeFirst().at(0).toBool());
      QVERIFY(!v.creatingShortcut() && !v.validShortcut(key));
      QVERIFY(changes.isEmpty());
      QTRY_VERIFY_WITH_TIMEOUT(files().isEmpty(), 1500);
      if (i == 7)
        QCOMPARE(v.settings.value("shortcuts/" + key).toString(), "concurrent-record");
      else
        QVERIFY(!v.settings.contains("shortcuts/" + key));
    }
  }
  void updateChecks() {
    // Synthetic signals only. A timer, a destroyed UI or a second swap must
    // not count as another successful startup.
    {
      int receipts{};
      QQuickWindow window;
      zeph::afterUpdateFrame(window, [&] { ++receipts; });
      {
        QQuickWindow closed;
        zeph::afterUpdateFrame(closed, [&] { receipts += 10; });
        emit closed.frameSwapped();
        QCoreApplication::processEvents();
      }
      emit window.frameSwapped();
      emit window.frameSwapped();
      QCoreApplication::processEvents();
      QCOMPARE(receipts, 0);
      QTRY_COMPARE_WITH_TIMEOUT(receipts, 1, 2500);
    }
    // Real same-volume directory swaps, with marker directories only.
    for (const bool hasBackup : {false, true}) {
      QTemporaryDir tmp;
      QVERIFY(tmp.isValid());
      const auto active = tmp.filePath("Zephpane.app");
      const auto previous = tmp.filePath(".Zephpane.previous/Zephpane.app");
      const auto next = tmp.filePath(".Zephpane-stage-Ab123z/Zephpane.app");
      QDir fs;
      QVERIFY(fs.mkpath(active + "/current"));
      QVERIFY(fs.mkpath(next + "/candidate"));
      QVERIFY(fs.mkpath(tmp.filePath(".Zephpane.previous")));
      if (hasBackup) QVERIFY(fs.mkpath(previous + "/prior"));
      zeph::MacAppSwap change(active, next);
      QCOMPARE(change.hasPrevious(), hasBackup);
      QVERIFY(change.activate() && !change.candidateInStage());
      QVERIFY(fs.exists(active + "/candidate") && fs.exists(previous + "/current"));
      QCOMPARE(fs.exists(next + "/prior"), hasBackup);
      QVERIFY(!change.activate());
      QVERIFY(change.restore() && change.candidateInStage());
      QVERIFY(fs.exists(active + "/current") && fs.exists(next + "/candidate"));
      QCOMPARE(fs.exists(previous + "/prior"), hasBackup);
      QCOMPARE(fs.exists(previous), hasBackup);
      QVERIFY(fs.rename(active, active + ".moved"));
      QVERIFY(!change.activate() && change.candidateInStage());
      QVERIFY(fs.exists(next + "/candidate"));
      QCOMPARE(fs.exists(previous + "/prior"), hasBackup);
      QVERIFY(fs.rename(active + ".moved", active));
      QVERIFY(change.activate());
      zeph::MacAppSwap back(active, previous);
      QVERIFY(back.activate() && !back.candidateInStage());
      QVERIFY(fs.exists(active + "/current") && fs.exists(previous + "/candidate"));
      QVERIFY(back.restore() && fs.exists(active + "/candidate") && fs.exists(previous + "/current"));
    }
    QVariantMap source;
    ReleaseCenter updates;
    updates.configure([&] { return source; }, false);
    updates.check();
    QCOMPARE(updates.state()["error"].toInt(), -10);
    source = {{"origin","https://example.invalid"}, {"pin",QString(43, 'A')}};
    updates.profileChanged();
    QVERIFY(updates.state()["configured"].toBool());
    QCOMPARE(updates.phase, "idle");
    updates.autoCheck = true;
    updates.access = []() -> const ReleasePass * { return nullptr; };
    QVERIFY(QMetaObject::invokeMethod(&updates.schedule, "timeout", Qt::DirectConnection));
    QCOMPARE(updates.phase, "idle");
    QCOMPARE(updates.schedule.interval(), 60000);
    updates.access = {};
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QDir dir(tmp.path());
    {
      const QString path = "release-aB3Xy8/ZephpaneSetup-phase1-0123456789ab.exe";
      QVERIFY(dir.mkdir("release-aB3Xy8"));
      QFile sample(dir.filePath(path));
      QVERIFY(sample.open(QIODevice::NewOnly | QIODevice::WriteOnly));
      QCOMPARE(sample.write("download"), 8);
      sample.close();
      const auto digest = QCryptographicHash::hash("download", QCryptographicHash::Sha256)
          .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
      QVERIFY(ReleaseCenter::removeSetup(tmp.path(), path, QByteArray(43, 'A')));
      QVERIFY(ReleaseCenter::removeSetup(tmp.path(), "./" + path, digest));
      QVERIFY(sample.exists());
      QFile neighbor(dir.filePath("release-aB3Xy8/user-file"));
      QVERIFY(neighbor.open(QIODevice::NewOnly | QIODevice::WriteOnly));
      neighbor.close();
      QVERIFY(ReleaseCenter::removeSetup(tmp.path(), path, digest));
      QVERIFY(!sample.exists() && neighbor.exists());
    }
    QVERIFY(dir.mkdir("stage"));
    const QString file = dir.filePath("stage/package.zip");
    QFile bytes(file);
    QVERIFY(bytes.open(QIODevice::WriteOnly));
    QCOMPARE(bytes.write("modified"), 8);
    bytes.close();
    const auto payload = QCryptographicHash::hash("modified", QCryptographicHash::Sha256)
        .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    std::atomic_bool stopCheck{};
    QVERIFY(ReleaseCenter::matchesPackage(file, payload, stopCheck));
    QVERIFY(!ReleaseCenter::matchesPackage(file, QByteArray(43, 'z'), stopCheck));
    stopCheck = true;
    QVERIFY(!ReleaseCenter::matchesPackage(file, payload, stopCheck));
    updates.staged = file;
    updates.phase = "ready";
    updates.manifest = {{"build", "phase1-ffffffffffff"},
                        {"expires", QDateTime::currentSecsSinceEpoch() + 300},
                        {"mac", QVariantMap{{"sha256", "wrong-digest"}}}};
    updates.binding = updates.channel();
    const auto installed = updates.state()["local"].toString();
    const auto target = updates.manifest.value("build").toString();
    updates.recordPublication({}, target, 120);
    QCOMPARE(updates.state()["order"].toInt(), 0);
    updates.recordPublication(updates.published, installed, 150);
    QCOMPARE(updates.state()["order"].toInt(), -1);
    updates.recordPublication(updates.published, target, 190);
    QCOMPARE(updates.state()["order"].toInt(), -1); // a renewed manifest
    updates.recordPublication({{installed, 60}}, target, 120);
    QCOMPARE(updates.state()["order"].toInt(), 1);
    for (int i = 0; i < 36; ++i)
      updates.recordPublication(updates.published, QString::number(i), 200 + i);
    QCOMPARE(updates.published.size(), 32);
    QVERIFY(updates.published.contains(installed));
    QVERIFY(!updates.refreshOnOpen());
    for (const auto *phase : {"current", "available"}) {
      updates.phase = phase;
      QVERIFY(!updates.refreshOnOpen());
      updates.staged.clear();
      QVERIFY(updates.refreshOnOpen());
      updates.staged = file;
    }
    updates.phase = "ready";
    updates.mayInstall = [] { return false; };
    updates.install();
    QCOMPARE(updates.state()["error"].toInt(), -11);
    updates.mayInstall = [] { return true; };
    updates.install();
    QCOMPARE(updates.phase, "verifying");
    QTRY_COMPARE_WITH_TIMEOUT(updates.phase, "error", 2000);
    QCOMPARE(updates.error, -8);
    QString remoteDevice = "first", remoteBuild = "older";
    QHash<QString, QVariantMap> records;
    updates.peerIdentity = [&] { return remoteDevice; };
    updates.peer = [&] { return qMakePair(remoteBuild, true); };
    updates.previousOffer = [&](QString id) { return records.value(id); };
    updates.saveOffer = [&](QString id, QVariantMap row) { records[id] = row; };
    updates.peerRange = [] { return ReleaseCenter::ProtocolRange{2,2}; };
    updates.refreshPeer();
    QCOMPARE(updates.state()["protocol"].toInt(), 2);
    QCOMPARE(updates.state()["afterLocal"].toInt(), -1);
    updates.manifest["protoMin"] = 3;
    updates.manifest["protoMax"] = 3;
    QCOMPARE(updates.state()["afterLocal"].toInt(), 0);
    QCOMPARE(updates.state()["afterPeer"].toInt(), 3);
    const auto firstRevision = updates.state()["revision"].toString();
    remoteBuild.clear();
    updates.refreshPeer();
    QCOMPARE(updates.state()["previousIncompatible"].toString(), "older");
    QVERIFY(updates.companionId.isEmpty());
    remoteBuild = "older";
    updates.refreshPeer();
    QVERIFY(updates.state()["previousIncompatible"].toString().isEmpty());
    QVERIFY(updates.state()["revision"].toString() != firstRevision);
    updates.manifest["protoMin"] = 2;
    QCOMPARE(updates.state()["afterLocal"].toInt(), 2);
    QString offeredTicket;
    updates.offer = [&](QString, QString ticket) -> quint64 { offeredTicket = ticket; return 53; };
    updates.requestPeer();
    QVERIFY(updates.remote.isEmpty());
    updates.phase = "available";
    updates.error = 0;
    updates.downloadOnPeer(updates.state()["revision"].toString());
    QVERIFY(!updates.request);
    updates.requestPeer();
    QVERIFY(offeredTicket.isEmpty());
    updates.receipt(52, true);
    QCOMPARE(updates.remote, "waiting");
    updates.receipt(53, true);
    QCOMPARE(updates.remote, "sent");
    updates.peerStatus(52, "ready", 0);
    updates.peerStatus(53, "spoof", 0);
    updates.peerStatus(53, "downloading", 101);
    QVERIFY(updates.peerStep.isEmpty());
    updates.peerStatus(53, "account", 0);
    QCOMPARE(updates.peerStep, "account");
    updates.peerStatus(53, "downloading", 41);
    QCOMPARE(updates.state()["peerPercent"].toInt(), 41);
    QCOMPARE(updates.state()["peerSpeed"].toInt(), 0);
    updates.peerStatus(53, "downloading", 41, {2048, 5});
    updates.peerStatus(52, "downloading", 55, {4096, 2});
    QCOMPARE(updates.state()["peerSpeed"].toInt(), 2048);
    QCOMPARE(updates.state()["peerSecondsLeft"].toInt(), 5);
    updates.peerStatus(53, "downloading", 41, {2048, 5, true});
    QVERIFY(updates.state()["peerResuming"].toBool());
    QCOMPARE(updates.state()["peerSpeed"].toInt(), 0);
    updates.peerStatus(53, "downloading", 42, {-1, -33});
    QVERIFY(!updates.state()["peerResuming"].toBool());
    QCOMPARE(updates.state()["peerSecondsLeft"].toInt(), 0);
    updates.peerStatus(53, "downloading", 43, {128, 3});
    updates.peerStatus(53, "wizard", 0);
    QCOMPARE(updates.state()["peerSpeed"].toInt(), 0);
    updates.peerStatus(53, "downloading", 27);
    QCOMPARE(updates.peerStep, "wizard");
    updates.manifest["ticket"] = QString(43, 'x');
    updates.canStagePeer = [] { return true; };
    const auto confirmation = updates.state()["revision"].toString();
    remoteDevice = "second";
    updates.downloadOnPeer(confirmation);
    QVERIFY(!updates.request && offeredTicket.isEmpty());
    remoteDevice = "first";
    updates.refreshPeer();
    updates.downloadOnPeer(confirmation);
    QVERIFY(!updates.request && offeredTicket.isEmpty());
    updates.downloadOnPeer(updates.state()["revision"].toString());
    QCOMPARE(offeredTicket, QString(43, 'x'));
    updates.receipt(53, true);
    QVERIFY(updates.progressTimeout.isActive());
    QVERIFY(updates.state()["peerBusy"].toBool());
    QVERIFY(QMetaObject::invokeMethod(&updates.progressTimeout, "timeout", Qt::DirectConnection));
    QCOMPARE(updates.peerStep, "unconfirmed");
    QVERIFY(!updates.peerBusy());
    updates.peerStatus(53, "downloading", 17);
    updates.show();
    updates.check();
    updates.requestPeer();
    QVERIFY(!updates.task && !updates.request && updates.peerBusy());
    QCOMPARE(updates.peerPercent, 17);
    QCOMPARE(updates.peerStep, "downloading");
    updates.peerStatus(53, "ready", 0);
    QVERIFY(!updates.peerBusy() && !updates.refreshOnOpen());
    QVERIFY(!updates.progressTimeout.isActive());
    QVERIFY(updates.lastOffer.isEmpty());
    QCOMPARE(records["first"].value("target").toString(), "phase1-ffffffffffff");
    remoteDevice = "second";
    updates.refreshPeer();
    updates.peerStatus(53, "ready", 0);
    QVERIFY(updates.lastOffer.isEmpty() && !records.contains("second"));
    remoteDevice = "first";
    remoteBuild = "phase1-ffffffffffff";
    updates.refreshPeer();
    QCOMPARE(updates.lastOffer.value("target").toString(), remoteBuild);
    updates.dismissOfferResult();
    QVERIFY(updates.lastOffer.isEmpty() && records["first"].isEmpty());
    updates.wanted = "phase1-ffffffffffff";
    updates.phase = "ready";
    updates.error = 0;
    updates.requestedTicket = QString(43, 'x');
    updates.allowRequestedDownload = [] { return true; };
    updates.applyRequestedDownload();
    QCOMPARE(updates.outgoingStatus().first, "ready");
    QVERIFY(!updates.task && updates.requestedTicket.isEmpty());
    updates.phase = "available";
    updates.requestedTicket = QString(43, 'y');
    updates.allowRequestedDownload = [] { return true; };
    updates.applyRequestedDownload();
    QCOMPARE(updates.error, -6);
    QVERIFY(!updates.task && updates.requestedTicket.isEmpty());
    updates.phase = "available";
    updates.requestedTicket = QString(43, 'x');
    updates.allowRequestedDownload = [] { return false; };
    updates.applyRequestedDownload();
    QVERIFY(updates.wanted.isEmpty() && updates.requestedTicket.isEmpty() && !updates.task);
    updates.wanted = "phase1-ffffffffffff";
    updates.error = 0;
    updates.phase = "downloading";
    updates.manifest["mac"] = QVariantMap{{"bytes", 250}};
    updates.updateProgress(155, 1000);
    QCOMPARE(updates.rate, 155);
    QCOMPARE(updates.downloadPace().secondsLeft, 1);
    updates.resuming = true;
    QVERIFY(updates.downloadPace().resuming);
    QCOMPARE(updates.downloadPace().bytesPerSecond, 0);
    updates.resuming = false;
    updates.updateProgress(155, 5000);
    QCOMPARE(updates.rate, 0);
    QCOMPARE(updates.downloadPace().secondsLeft, 0);
    updates.updateProgress(185, 5100);
    QCOMPARE(updates.outgoingStatus(), qMakePair(QString("downloading"), 74));
    updates.error = -15;
    QCOMPARE(updates.outgoingStatus().first, "account");
    updates.error = -6;
    QCOMPARE(updates.outgoingStatus().first, "channel");
    updates.error = -8;
    QCOMPARE(updates.outgoingStatus().first, "invalid");
    updates.error = 0;
    updates.dismiss();
    QCOMPARE(updates.outgoingStatus().first, "dismissed");
    source["pin"] = QString(43, 'B');
    updates.profileChanged();
    QVERIFY(!QFileInfo::exists(file) && updates.remote.isEmpty());
    QVERIFY(updates.peerStep.isEmpty() && !updates.accepted);
    QVERIFY(!updates.current() && updates.phase == "idle");
  }
  void recentIntervals() {
    ControlHistory controls;
    QVariantMap history;
    controls.observe(-1);
    controls.observe(ControlHistory::timeoutMs + 1);
    controls.summarize(history);
    QVERIFY(!history.contains("medianMs") && !history.contains("p95Ms"));
    for (int i = 20; i > 0; --i)
      controls.observe(i < 11 ? 5 : i);
    controls.summarize(history);
    QCOMPARE(history["replies"].toInt(), 20);
    QCOMPARE(history["timeouts"].toInt(), 1);
    QCOMPARE(history["medianMs"].toInt(), 5);
    QCOMPARE(history["p95Ms"].toInt(), 19);
    ControlHistory paths;
    paths.route("host/udp", 500);
    paths.observe(6);
    paths.route("unknown", 550);
    paths.route("host/udp", 600);
    paths.observe(4);
    paths.route("relay/tls", 2000);
    paths.observe(88);
    paths.observe(5000);
    paths.summarize(history);
    auto segments = history["pathSections"].toList();
    QCOMPARE(segments.size(), 2);
    QCOMPARE(segments.front().toMap()["replies"].toInt(), 2);
    QCOMPARE(segments.last().toMap()["medianMs"].toInt(), 88);
    QCOMPARE(segments.last().toMap()["timeouts"].toInt(), 1);
    QCOMPARE(history["medianMs"].toInt(), 6);
    for (int i = 1; i < 12; ++i)
      paths.route(i % 2 ? "host/udp" : "relay/tls", 2000 + 1000 * i);
    paths.summarize(history);
    QCOMPARE(history["routeChanges"].toInt(), 12);
    QCOMPARE(history["pathSections"].toList().size(), 8);
    RecentPerformance perf;
    QVERIFY(perf.values(0).isEmpty());
    perf.sample(0, false, false).received = 1;
    perf.sample(199, true, false).shown = 2;
    perf.sample(200, true, true).focusGains = 1;
    auto values = perf.values(29999);
    QCOMPARE(values.size(), 2);
    QCOMPARE(values.first().toMap()["atMs"].toLongLong(), 0);
    QCOMPARE(values.first().toMap()["modes"].toInt(), 3);
    QCOMPARE(values.last().toMap()["modes"].toInt(), 4);
    QCOMPARE(values.last().toMap()["atMs"].toLongLong(), 200);
    QCOMPARE(perf.values(30000).size(), 1);
    QVERIFY(perf.values(30200).isEmpty());
    for (int i = 0; i < 500; ++i)
      perf.sample(i * 200 + 50000, false, false).received = i + 1;
    values = perf.values(149999);
    QCOMPARE(values.size(), 150);
    for (int i = 0; i < values.size(); ++i) {
      const auto s = values.at(i).toMap();
      QCOMPARE(s["received"].toInt(), 351 + i);
      QCOMPARE(s["atMs"].toLongLong(), 120000 + 200 * i);
    }
    perf.advance(180000);
    QVERIFY(perf.values(180000).isEmpty());
    perf.sample(180012, false, false).linkHolds++;
    perf.sample(17, true, false).linkReturns++;
    values = perf.values(190000);
    QVERIFY(values.isEmpty()); // never resurface a previous clock epoch
    QCOMPARE(perf.values(17).size(), 1);
  }
  void diagnosticSnapshot() {
    Viewer v;
    v.timer.stop();
    v.startConnection();
    const auto origin = v.requestClock;
    QTRY_VERIFY(origin.elapsed() > 0);
    v.recovery.emplace();
    v.recovery->issuing = v.recovery->routed = true;
    v.startConnection();
    v.recovery.reset();
    const auto prior = v.startup()["priorMs"].toLongLong();
    QVERIFY(prior > 0);
    QVERIFY(v.startup().contains("autoRoute"));
    v.selectedRoute("host/udp 10.0.0.11:1111 -> 10.0.0.12:2222");
    v.recordStage("granted");
    v.recordStage("display");
    v.controlHistory.observe(4);
    v.selectedRoute("relay/tls not-for-export");
    v.controlHistory.observe(72);
    v.videoView = {{"fps", 30}, {"rows", QVariantList{
        QVariantMap{{"label", "PrivateWindow"}, {"track", 4}}}}};
    v.recentSample()->received++;
    QVERIFY(!v.exportStats());
    const auto first = v.previewStats();
    QVERIFY(first.contains("recentAtMs") && !first.contains("PrivateWindow"));
    // A new measurement may arrive while the operator reads the preview.
    v.videoView["fps"] = 60;
    v.recentSample()->received++;
    emit v.videoChanged();
    QVERIFY(v.exportStats());
    const QDir out(v.bundles.path() + "/Diagnostics");
    const auto files = out.entryList({"video-*.json"}, QDir::Files);
    QCOMPARE(files.size(), 1);
    QFile saved(out.filePath(files.first()));
    QVERIFY(saved.open(QIODevice::ReadOnly));
    const auto bytes = saved.readAll();
    QCOMPARE(QJsonDocument::fromJson(bytes).object()["fps"].toInt(), 30);
    QCOMPARE(bytes, first.toUtf8());
    v.closeStatsPreview();
    QVERIFY(!v.exportStats());
    auto fresh = QJsonDocument::fromJson(v.previewStats().toUtf8()).object();
    QCOMPARE(fresh["fps"].toInt(), 60);
    v.clearVideo(false);
    v.videoView = {{"fps", 60}};
    QVERIFY(!v.exportStats()); // replaced video cannot reuse the old preview
    QVERIFY(!v.previewStats().isEmpty());
    v.videoView["fps"] = 24;
    v.disconnectHost();
    const auto archived = QJsonDocument::fromJson(v.diagnostics().toUtf8()).object();
    QCOMPARE(archived["fps"].toInt(), 24);
    const auto summary = v.recentSessions().value(0).toMap();
    QCOMPARE(summary["pathSections"].toList().size(), 2);
    QVERIFY(summary["accountRetry"].toBool());
    QCOMPARE(summary["priorMs"].toLongLong(), prior);
    QCOMPARE(prior + summary["grantMs"].toLongLong() + summary["renderMs"].toLongLong(),
             summary["firstFrame"].toLongLong());
    const auto encoded = QJsonDocument::fromVariant(summary).toJson();
    QVERIFY(!encoded.contains("10.0.0.11") && !encoded.contains("not-for-export"));
    QVERIFY(v.liveStatsPreview.isEmpty());
    QVERIFY(archived["startupMs"].toObject().contains("ended"));
    v.startConnection();
    QVERIFY(!v.startup().contains("priorMs") && !v.startup().contains("autoRoute"));
  }
  void recentReports() {
    using J = QJsonObject;
    Viewer v;
    v.timer.stop();
    v.startConnection();
    QTcpServer unused;
    QVERIFY(unused.listen(QHostAddress::LocalHost));
    const auto address = "127.0.0.1:" + std::to_string(unused.serverPort());
    unused.close();
    // Unpaired, local-only peer. No window, input device or live session.
    v.peer = std::make_unique<zeph::Peer>(true, address);
    v.supportsMedia = true;
    for (int id = 1; id <= 5; ++id)
      v.sources[id] = {{"id", id}, {"track", 100 + id}, {"title", "PrivateWindow"}};
    v.updateInterest(v.sources[1], 3);
    v.updateInterest(v.sources[1], 3); // duplicate key-window hint
    v.updateInterest(v.sources[1], 2);
    v.held[103] = 99;
    v.updateInterest(v.sources[3], 1);
    v.updateInterest(v.sources[3], 2);
    QCOMPARE(v.held.value(103), 99); // occlusion did not retire the stream
    v.interest[104] = 1;
    v.retiredForWake.insert(105);
    J live{{"track", 101}, {"interest", 3}, {"rtt", 64.5},
           {"packetSendMs", 24}, {"encoderKbps", 1200},
           {"shortSendPeakMs", 480}, {"shortSendSamples", 3},
           {"PrivateNumber", 90807060}, {"device", "PrivateDevice"}};
    J other{{"track", 102}, {"interest", 2}, {"packetSendMs", 0},
            {"shortSendPeakMs", "9999"}, {"shortSendSamples", 4},
            {"encoderKbps", 3400}, {"rtt", true}};
    QJsonArray rows{live, other};
    for (int track : {101, 103, 104, 105, 900}) {
      J invalid = live;
      invalid["track"] = track;
      invalid["rtt"] = 1200;
      invalid["shortSendPeakMs"] = 55000;
      rows.append(invalid);
    }
    const auto feed = [&](int tick, QJsonArray items) {
      v.mediaEvent({{"type", "videoStats"}, {"time", tick}, {"rows", items}});
    };
    feed(1000, rows);
    const auto streams = v.video().value("rows").toList();
    QCOMPARE(streams.first().toMap()["shortSendPeakMs"].toDouble(), 480.);
    QVERIFY(!streams.at(1).toMap().contains("shortSendPeakMs"));
    live["shortSendPeakMs"] = 1099.367;
    live["shortSendSamples"] = 1;
    feed(2000, {live}); // compressed delivery still preserves the new peak
    live["shortSendPeakMs"] = 9999;
    feed(2000, {live});
    feed(1100, {live});
    v.hiddenView = true;
    feed(3000, {live});
    v.hiddenView = false;
    v.updateInterest(v.sources[3], 0);
    QVERIFY(!v.held.contains(103) && v.retiredForWake.contains(103));
    v.clearVideo(false);
    const auto data = v.diagnostics().toUtf8();
    QVERIFY(!data.contains("Private") && !data.contains("90807060"));
    const auto report = QJsonDocument::fromJson(data).object();
    QCOMPARE(report["recentPeriodMs"].toInt(), 200);
    int reports = 0, samples = 0, gains = 0, losses = 0;
    double peak = -1, rtt = -1, encoderMax = -1, encoderMin = 64000;
    for (auto it : report["recent30s"].toArray()) {
      const auto s = it.toObject();
      for (auto value : s)
        QVERIFY(value.isDouble());
      QVERIFY(!s.contains("track") && !s.contains("source"));
      gains += s["focusGains"].toInt();
      losses += s["focusLosses"].toInt();
      reports += s["reports"].toInt();
      samples += s["shortSendSamples"].toInt();
      peak = qMax(peak, s["shortSendPeakMs"].toDouble(-1));
      rtt = qMax(rtt, s["rttPeakMs"].toDouble(-1));
      encoderMax = qMax(encoderMax, s["encoderMaxKbps"].toDouble(-1));
      encoderMin = qMin(encoderMin, s["encoderMinKbps"].toDouble(64000));
    }
    QCOMPARE(reports, 2);
    QCOMPARE(gains, 1);
    QCOMPARE(losses, 1);
    QCOMPARE(samples, 4);
    QCOMPARE(rtt, 64.5);
    QCOMPARE(peak, 1099.367);
    QCOMPARE(encoderMin, 1200.);
    QCOMPARE(encoderMax, 3400.);
    // A fresh video subscription after clearVideo, with two live sources.
    v.epoch = 9;
    v.isFusion = v.supportsMedia = true;
    v.interest[101] = 3;
    live.remove("shortSendPeakMs");
    feed(4000, {live, other});
    v.shown[101] = 9;
    v.shown[102] = 30;
    v.lastReport = v.reportTime.elapsed() - 1000;
    feed(5000, {live, other});
    QCOMPARE(qRound(v.videoView.value("peakShownRate").toDouble()), 30);
    QVERIFY(v.connectionSummary().contains("9 fps"));
    v.held[101] = 1;
    v.updateConnectionSummary();
    QVERIFY(!v.connectionSummary().contains("fps"));
    v.held.remove(101);
    v.lastReport = v.reportTime.elapsed() - 1000;
    feed(6000, {other});
    QVERIFY(!v.previousStats.contains(101));
    v.shown[101] = 100;
    v.lastReport = v.reportTime.elapsed() - 1000;
    feed(7000, {live, live, other});
    QCOMPARE(v.video().value("rows").toList().size(), 2);
    QCOMPARE(v.previousStats.value(101).value("shownRate").toDouble(), -1.);
    QVERIFY(!v.connectionSummary().contains("fps"));
    v.epoch = 0;
    v.disconnectHost();
    const auto frozen = v.diagnostics();
    QVERIFY(frozen.contains("1099.367"));
    QVERIFY(v.exportStats());
    QDir out(v.bundles.path() + "/Diagnostics");
    const auto files = out.entryList({"video-*.json"}, QDir::Files);
    QCOMPARE(files.size(), 1);
    QFile file(out.filePath(files.first()));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), frozen.toUtf8());
    v.forgetDiagnostics();
    QVERIFY(!v.hasLastDiagnostics());
    RecentPerformance::Bucket rejected;
    for (QJsonValue q : {QJsonValue(true), QJsonValue("500"), QJsonValue(-1),
                         QJsonValue(64001), QJsonValue()}) {
      rejected.sender({{"rtt", q}, {"encoderKbps", q}, {"packetSendMs", q},
                       {"shortSendPeakMs", q}, {"shortSendSamples", 1}});
      rejected.sender({{"shortSendPeakMs", 0}, {"shortSendSamples", q}});
    }
    QCOMPARE(rejected.exportValues().size(), 2);
    rejected.sender({{"packetSendMs", 0}, {"rtt", 0}, {"encoderKbps", 0}});
    const auto legacy = rejected.exportValues();
    QVERIFY(legacy.contains("rttPeakMs") && legacy.contains("packetSendPeakMs"));
    QVERIFY(!legacy.contains("shortSendPeakMs") && !legacy.contains("encoderMinKbps"));
  }
  void recentFramePeaks() {
    Viewer v;
    v.timer.stop();
    v.startConnection();
    v.sources[3] = {{"id", 3}, {"track", 17}, {"geometry", 4},
                    {"title", "PrivateWindow"}};
    v.supportsMedia = v.supportsDelay = true;
    v.receivedVideo(999, 4000); // unbound
    v.receivedVideo(17, 700); // first frame sets the baseline
    v.receivedVideo(17, 443);
    v.receivedVideo(17, 9);
    v.interest[17] = 1;
    v.receivedVideo(17, 1100);
    v.interest[17] = 3;
    v.held[17] = 91;
    v.receivedVideo(17, 1300);
    v.held.clear();
    v.hiddenView = true;
    v.receivedVideo(17, 1500);
    v.hiddenView = false;
    // No one-second videoStats report has arrived yet.
    v.stopConnection();
    const auto bytes = v.diagnostics().toUtf8();
    const auto samples = QJsonDocument::fromJson(bytes).object()["recent30s"].toArray();
    QVERIFY(!samples.isEmpty());
    int frames = 0, peak = -1;
    for (auto value : samples) {
      const auto sample = value.toObject();
      frames += sample["received"].toInt();
      peak = qMax(peak, sample["excessPeakMs"].toInt(-1));
      QVERIFY(!sample.contains("track") && !sample.contains("id"));
    }
    QCOMPARE(frames, 3);
    QCOMPARE(peak, 443);
    QVERIFY(!bytes.contains("PrivateWindow"));
    v.forgetDiagnostics();
    QVERIFY(!v.diagnostics().contains("recent30s"));
    v.startConnection();
    QVERIFY(!v.diagnostics().contains("recent30s"));
    v.recordStage("cancelled");
    v.stopConnection();
    QVERIFY(!v.hasLastDiagnostics());
  }
  void delaySampling() {
    Viewer v;
    v.timer.stop();
    v.sources[3] = {{"id", 3}, {"track", 17}, {"geometry", 4}};
    v.receivedVideo(17, 0);
    QVERIFY(v.videoSeen.isEmpty());
    v.supportsMedia = true;
    v.receivedVideo(17, 200);
    v.receivedVideo(17, 400);
    QVERIFY(v.videoSeen.contains(17) && v.delays.isEmpty());
    v.supportsDelay = true;
    v.receivedVideo(18, 600);
    v.receivedVideo(17, 11);
    v.receivedVideo(17, 97);
    v.receivedVideo(17, 4);
    QCOMPARE(v.delays.size(), 1);
    QCOMPARE(v.delays[17].peak, 97);
    v.interest[17] = 1;
    v.receivedVideo(17, 250);
    v.interest[17] = 3;
    v.held[17] = 91;
    v.receivedVideo(17, 260);
    v.held.clear();
    v.hiddenView = true;
    v.receivedVideo(17, 270);
    v.hiddenView = false;
    v.retiredForWake.insert(17);
    v.receivedVideo(17, 280);
    QCOMPARE(v.delays[17].peak, 97);
    v.retireVideo(17);
    QVERIFY(v.videoSeen.isEmpty() && v.delays.isEmpty());
    v.clearVideo(false);
    QVERIFY(!v.supportsMedia && !v.supportsDelay);
  }
  void cursorOwnership() {
    Viewer v;
    v.timer.stop();
    v.epoch = 10;
    v.inputVersion = 3;
    v.isFusion = true;
    v.rights = zeph::standard;
    v.sources[2] = {
        {"id", 2}, {"epoch", 10}, {"app", "A"}, {"track", 12}, {"geometry", 4}};
    v.sources[3] = {
        {"id", 3}, {"epoch", 10}, {"app", "B"}, {"track", 17}, {"geometry", 4}};
    QJsonObject cursor{{"type", "pointer"}, {"id", 2},
                       {"inputVersion", 3}, {"track", 12},
                       {"geometry", 4},     {"epoch", 10},
                       {"shape", 1},        {"observing", false}};
    QVERIFY(!v.validPointer(cursor));
    v.separatePointer = true;
    QVERIFY(v.validPointer(cursor));
    for (auto field :
         {"id", "track", "geometry", "epoch", "shape", "inputVersion"}) {
      auto stale = cursor;
      stale[field] = 781;
      QVERIFY(!v.validPointer(stale));
    }
    auto crossing = cursor;
    crossing["id"] = 3;
    QVERIFY(!v.validPointer(crossing));
    v.parked.insert("A");
    QVERIFY(!v.validPointer(cursor));
    v.parked.clear();
    v.solo = "B";
    QVERIFY(!v.validPointer(cursor));
    v.solo.clear();
    v.interest[12] = 0;
    QVERIFY(!v.validPointer(cursor));
    v.interest[12] = 3;
    cursor["x"] = .25;
    cursor["y"] = .75;
    QVERIFY(!v.validPointer(cursor));
    cursor["observing"] = true;
    QVERIFY(!v.validPointer(cursor));
    v.suspended = true;
    QVERIFY(v.validPointer(cursor));
    cursor["x"] = 1.;
    QVERIFY(!v.validPointer(cursor));
    cursor["x"] = .5;
    v.suspended = false;
    v.rights = zeph::Fusion;
    QVERIFY(v.validPointer(cursor));
    v.hiddenView = true;
    QVERIFY(!v.validPointer(cursor));
    v.hiddenView = false;
    v.isFusion = false;
    QVERIFY(!v.validPointer(cursor));
    v.sources[2]["app"] = "";
    QVERIFY(!v.validPointer(cursor));
    v.rights = zeph::Desktop;
    QVERIFY(v.validPointer(cursor));
    v.retiredForWake.insert(12);
    QVERIFY(!v.validPointer(cursor));
    v.disconnectHost();
    QVERIFY(!v.validPointer(cursor));
  }
  void directConnectionFeedback() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Viewer v(folder);
    QCOMPARE(v.pairEndpoint(" 192.168.1.6 "), "192.168.1.6:48730");
    QCOMPARE(v.pairEndpoint("10.4.0.2:48600"), "10.4.0.2:48600");
    QCOMPARE(v.pairEndpoint("[::1]:49000"), "[::1]:49000");
    for (const auto *invalid : {"", "example.org", "0.0.0.0", "8.8.8.8",
                                "192.168.0.1:", "192.168.0.1:0", "192.168.0.1:65536"})
      QVERIFY(v.pairEndpoint(invalid).isEmpty());
    v.pairDevice("example.org", false);
    QVERIFY(!v.peer && !v.opening() && !v.loadingKey && !v.memoryKey);
    QTcpServer silent;
    QVERIFY(silent.listen(QHostAddress::LocalHost));
    const auto address = "127.0.0.1:" + QString::number(silent.serverPort());
    v.pairDevice(address, true, true);
    QVERIFY(v.peer && v.opening() && v.oneTimePair && v.watchOnly);
    const auto ticket = v.keyRequest;
    QVERIFY(!v.stopUnansweredLan(ticket + 1));
    QVERIFY(v.stopUnansweredLan(ticket));
    QVERIFY(v.startup().contains("unanswered") && v.hasLastDiagnostics() && !v.busy());
    QVERIFY(!v.diagnostics().contains(address));
    QVERIFY(v.failedStartup());
    v.dismissStartup();
    QVERIFY(!v.failedStartup() && v.status().isEmpty() && v.hasLastDiagnostics());
    v.startConnection();
    v.endpoint = "listen@" + address;
    QCOMPARE(v.reverseEndpoint(), address);
    v.disconnectHost();
    QVERIFY(v.reverseEndpoint().isEmpty());
    QVERIFY(v.failedStartup());
    v.accountDomain = "example";
    v.loginAttempt = std::make_shared<zeph::ServiceLogin>();
    v.loadingKey = true;
    const auto loginTicket = ++v.keyRequest;
    v.identityTimeout(loginTicket - 1);
    QVERIFY(v.busy());
    v.identityTimeout(loginTicket);
    QVERIFY(!v.busy() && !v.loginAttempt && v.status().contains("登录等待超时"));
  }
  void displayControls() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Viewer v(folder);
    v.displays = QStringList{"virtual", "physical"};
    v.displayInfo["virtual"] = {{"virtualScreen", true}};
    v.displayInfo["physical"] = {{"primary", true}};
    v.displayedScreen = "virtual";
    auto config = v.agentConfiguration({});
    const QJsonArray order{"physical", "virtual"};
    QCOMPARE(config["screens"].toArray(), order);
    QCOMPARE(config["primaryDisplay"].toString(), "physical");
    QCOMPARE(config["virtualDisplays"].toArray(), QJsonArray{"virtual"});
    QCOMPARE(config["display"].toString(), "virtual");
    QCOMPARE(v.displays.first(), "virtual"); // no mutation of the host order
    v.localOutputs = {QVariantMap{{"key","left"},{"number",17}},
                      QVariantMap{{"key","right"},{"number",8}}};
    v.multi = true;
    auto routes = v.desktopRoutes();
    QCOMPARE(routes["physical"].toObject()["screen"].toInt(), 17);
    QCOMPARE(routes["virtual"].toObject()["screen"].toInt(), 8);
    v.localOutputs.removeLast();
    routes = v.desktopRoutes();
    QCOMPARE(routes["virtual"].toObject()["screen"].toInt(), 17);
    QCOMPARE(routes["virtual"].toObject()["slot"].toInt(), 1);
    QCOMPARE(routes["physical"].toObject()["count"].toInt(), 2);
    QVERIFY(!v.routeScreen("physical", "stale", "left"));
    QVERIFY(v.desktopIdentities(true).isEmpty());
    v.displayInfo["physical"]["displayKey"] = "panel-b";
    v.displayInfo["virtual"]["displayKey"] = "panel-a";
    v.epoch = 7;
    v.remembered = v.personalPair = true;
    v.peerKey = QString(43, 'Q');
    v.prefs["rememberDevices"] = true;
    v.localOutputs.append(QVariantMap{{"key","right"},{"number",8}});
    QVERIFY(v.routeScreen("physical", "panel-b", "right"));
    QCOMPARE(v.desktopRoutes()["virtual"].toObject()["screen"].toInt(), 17);
    v.localOutputs.removeLast();
    QVERIFY(v.routeScreen("physical", "panel-b", "left"));
    v.localOutputs.prepend(QVariantMap{{"key","right"},{"number",9}});
    QCOMPARE(v.outputFor("physical"), "right");
    QCOMPARE(v.desktopRoutes()["physical"].toObject()["screen"].toInt(), 9);
    QCOMPARE(v.desktopRoutes()["virtual"].toObject()["screen"].toInt(), 17);
    const QJsonArray first{9, .25, .5, 810., 610.}, second{17, .1, .85, 600., 320.};
    QJsonObject frames{{"physical", first}, {"virtual", second}};
    QVERIFY(!v.storeDesktopLayout({{"virtual", second}}));
    QVERIFY(v.storeDesktopLayout(frames));
    QVERIFY(v.desktopLayoutSaved());
    QVERIFY(v.routeScreen("physical", "panel-b", "right"));
    QVERIFY(v.desktopLayoutSaved());
    v.captureGroup = v.outputGroup();
    QVERIFY(!v.routeScreen("physical", "panel-b", "left"));
    v.tileDesktops();
    QVERIFY(v.desktopLayoutSaved());
    v.captureGroup.clear();
    QVERIFY(v.routeScreen("physical", "panel-b", "left"));
    QVERIFY(v.canRestoreTiledLayout());
    QCOMPARE(v.outputFor("physical"), "left");
    v.localOutputs.removeFirst();
    QVERIFY(!v.restoreTiledLayout());
    v.localOutputs.prepend(QVariantMap{{"key","right"},{"number",9}});
    QVERIFY(v.restoreTiledLayout());
    QVERIFY(!v.canRestoreTiledLayout());
    QCOMPARE(v.outputFor("physical"), "right");
    QCOMPARE(v.desktopRoutes()["physical"].toObject()["bounds"].toArray(), first);
    frames["virtual"] = QJsonArray{99, .1, .85, 600., 320.};
    QVERIFY(!v.storeDesktopLayout(frames));
    frames["virtual"] = QJsonArray{17, -.1, .85, 600., 320.};
    QVERIFY(!v.storeDesktopLayout(frames));
    QCOMPARE(v.desktopRoutes()["virtual"].toObject()["bounds"].toArray(), second);
    v.localOutputs.removeFirst();
    QVERIFY(!v.desktopLayoutSaved());
    v.localOutputs.prepend(QVariantMap{{"key","right"},{"number",5}});
    QCOMPARE(v.desktopRoutes()["physical"].toObject()["bounds"].toArray(),
             (QJsonArray{5, .25, .5, 810., 610.}));
    v.tileDesktops();
    QVERIFY(!v.desktopLayoutSaved());
    QVERIFY(!v.desktopRoutes()["physical"].toObject().contains("bounds"));
    QCOMPARE(v.outputFor("physical"), "right");
    QVERIFY(v.restoreTiledLayout());
    QCOMPARE(v.desktopRoutes()["virtual"].toObject()["bounds"].toArray(), second);
    v.tileDesktops();
    QVERIFY(v.storeDesktopLayout({{"virtual", second}, {"physical", QJsonArray{5,.2,.6,490.,520.}}}));
    QVERIFY(!v.restoreTiledLayout());
    v.epoch = 0;
    const auto one = v.desktopIdentities(false), both = v.desktopIdentities(true);
    QCOMPARE(one, QStringList{"panel-a"});
    QCOMPARE(both.size(), 2);
    v.displayInfo["physical"]["displayKey"] = "panel-a";
    QVERIFY(v.matchingDisplay(one).isEmpty());
    QVERIFY(v.matchingDisplay(both).isEmpty());
    v.displayInfo["virtual"]["displayKey"] = "panel-b";
    QCOMPARE(v.matchingDisplay(one), "physical");
    QCOMPARE(v.matchingDisplay(both), v.displayedScreen);
    v.displays.append("new");
    v.displayInfo["new"]["displayKey"] = "panel-c";
    QVERIFY(v.matchingDisplay(both).isEmpty());
    QCOMPARE(v.matchingDisplay(one), "physical");
    v.displays.removeLast();
    v.displayInfo.remove("new");
    v.rights = zeph::Desktop;
    v.resumeOutputs = both;
    v.reopenDisplays.start();
    v.selectDisplay(v.displayedScreen);
    QVERIFY(v.resumeOutputs.isEmpty() && !v.reopenDisplays.isActive());
    v.onSecureDesktop = true;
    QVERIFY(v.desktopRoutes().isEmpty());
    v.onSecureDesktop = v.multi = false;
    v.displays.removeOne("physical");
    config = v.agentConfiguration({});
    QVERIFY(!config.contains("primaryDisplay"));
    QCOMPARE(config["screens"].toArray().size(), 1);
  }
  void smartHandoff() {
    Viewer v;
    v.timer.stop();
    v.epoch = 7;
    v.inputVersion = 11;
    v.rights = zeph::standard;
    auto config = [&] { return v.agentConfiguration({}); };
    auto access = [&](int version, bool paused, bool link, bool manual = false) {
      v.applyAccess({{"rights", int(zeph::standard)}, {"inputVersion", version},
                     {"paused", paused}, {"linkPaused", link}, {"manual", manual},
                     {"focusVersion", 1}, {"canRetake", true}});
    };
    access(12, true, false);
    QVERIFY(config()["paused"].toBool());
    QVERIFY(config()["canRetake"].toBool());
    access(13, true, true);
    QVERIFY(!config()["canRetake"].toBool());
    access(14, true, false, true);
    QVERIFY(!config()["canRetake"].toBool());
    access(15, false, false);
    QVERIFY(config()["clickToResume"].toBool());
    v.retakeOp = 7;
    v.ignoreInputThrough = 7;
    v.receive({{"type", "ack"}, {"action", "retake"}, {"epoch", 7},
               {"revision", 1}, {"op", 7}, {"ok", true}});
    QVERIFY(!config()["clickToResume"].toBool());
    auto &agent = v.agents[QString{}];
    agent = std::make_unique<Viewer::Agent>();
    agent->frameSerial = 10;
    v.sources[8] = {{"id", 8}, {"track", 52}, {"geometry", 3},
                    {"app", ""}, {"epoch", 7}};
    auto linkBack = [&](int version, int track = 52, bool mustChoose = false) {
      access(version, true, true);
      v.applyAccess({{"rights", int(zeph::standard)}, {"inputVersion", version + 1},
                     {"focusVersion", 1}, {"resumeSource", 8}, {"resumeTrack", track},
                     {"resumeGeometry", 3}, {"selectionRequired", mustChoose}});
    };
    agent->frames[8] = zeph::Frame{52, 1, 1, {1, 2, 3, 4}};
    agent->frames[52] = zeph::Frame{64, 1, 1, {5, 6, 7, 8}};
    linkBack(16);
    QVERIFY(!agent->frames.contains(8) && agent->frames.contains(52));
    QVERIFY(config()["refreshing"].toBool());
    QVERIFY(config()["clickToResume"].toBool());
    v.resumeDisplayed(52, 10); // old buffer, same track
    v.resumeDisplayed(53, 11);
    QVERIFY(config()["clickToResume"].toBool());
    v.resumeDisplayed(52, 11);
    QVERIFY(!config()["clickToResume"].toBool());
    QCOMPARE(v.status(), "传统桌面");
    linkBack(18, 51);
    v.resumeDisplayed(52, 12);
    QVERIFY(config()["clickToResume"].toBool());
    linkBack(20, 52, true);
    v.resumeDisplayed(52, 13);
    QVERIFY(config()["clickToResume"].toBool());
    linkBack(22);
    v.sources[8]["geometry"] = 4;
    v.resumeDisplayed(52, 14);
    QVERIFY(config()["clickToResume"].toBool());
    v.sources[8]["geometry"] = 3;
    linkBack(24);
    v.applyAccess({{"rights", int(zeph::Desktop)}, {"inputVersion", 26}});
    v.resumeDisplayed(52, 15);
    QVERIFY(!config()["canControl"].toBool() && !config()["canRetake"].toBool());
  }
  void pictureDecisions() {
    QTemporaryDir profile;
    Viewer v(profile);
    v.epoch = 4;
    v.supportsMedia = true;
    v.rights = zeph::Fusion;
    QCOMPARE(v.prefs.value("codec").toString(), QString("auto"));
    QCOMPARE(v.prefs.value("hdr").toString(), QString("auto"));
    QCOMPARE(v.prefs.value("frameRate").toInt(), 0);
    QJsonObject caps{{"encodeAvc",false},{"encodeHevc",false},{"encodeChroma",true}};
    QVariantMap stream{{"displayHz",60},{"viewerHz",120},{"wideLimit",60},
                       {"chroma",420},{"interest",3},{"screenHDR",false}};
    v.evaluatePicture(caps, stream, "VP8");
    const auto request = v.pictureRequest;
    v.requestPictureSetting("hdr", "on");
    QVERIFY(v.pictureChoice && v.pictureChoice->software.isEmpty());
    v.resolvePictureChoice(v.pictureTicket, true);
    QCOMPARE(v.prefs.value("hdr").toString(), QString("auto"));
    v.requestPictureSetting("frameRate", 120);
    QVERIFY(v.pictureChoice && v.pictureChoice->software.isEmpty());
    v.requestPictureSetting("codec", "avc");
    QVERIFY(v.pictureChoice && v.pictureChoice->software == "VP8");
    v.resolvePictureChoice(v.pictureTicket, false);
    v.requestPictureSetting("chroma", 444);
    QVERIFY(v.pictureChoice && v.pictureChoice->software.contains("VP9"));
    const auto cancelled = v.pictureTicket;
    v.resolvePictureChoice(cancelled, false);
    QCOMPARE(v.prefs.value("chroma").toInt(), 420);
    QCOMPARE(v.pictureRequest, request);
    v.requestPictureSetting("chroma", 422);
    v.resolvePictureChoice(cancelled, true);
    QCOMPARE(v.pictureRequest, request);
    v.resolvePictureChoice(v.pictureTicket, true);
    QCOMPARE(v.prefs.value("chroma").toInt(), 422);
    QCOMPARE(v.pictureRequest, request + 1);
    v.requestPictureSetting("codec", "vp8");
    QVERIFY(v.pictureChoice && v.pictureChoice->software.isEmpty());
    QCOMPARE(v.prefs.value("codec").toString(), QString("auto"));
    v.requestPictureSetting("chroma", 420);
    v.requestPictureSetting("codec", "hevc");
    QVERIFY(v.pictureChoice && v.pictureChoice->software == "VP8");
    ++v.epoch;
    v.resolvePictureChoice(v.pictureTicket, true);
    QCOMPARE(v.prefs.value("codec").toString(), QString("auto"));
    v.requestPictureSetting("codec", "vp8");
    v.clearVideo(true);
    QVERIFY(!v.pictureChoice && v.pictureInfo.isEmpty());
  }
  void pictureFallbackNotice() {
    QTemporaryDir profile;
    Viewer v(profile);
    v.epoch = 4;
    v.supportsMedia = true;
    v.rights = zeph::Desktop;
    QCOMPARE(v.prefs["quality"].toString(), QString("auto"));
    QCOMPARE(v.prefs["chroma"].toInt(), 420);
    QStringList alerts;
    connect(&v, &Viewer::pictureNoticeChanged, this, [&](const QString &text) {
      if (!text.isEmpty())
        alerts << text;
    });
    QJsonObject report{{"fps",60},{"encodeHevc",true},{"encodeAvc",true}};
    QVariantMap stream{{"displayHz",60},{"viewerHz",120},{"streamCeiling",60},
                       {"chroma",420},{"interest",3}};
    v.evaluatePicture(report, stream, "HEVC");
    QVERIFY(alerts.empty());
    v.isFusion = true;
    stream["fallback"] = stream["poolLimited"] = true;
    v.evaluatePicture(report, stream, "VP8");
    QVERIFY(alerts.empty());
    QVERIFY(v.video().value("pictureNotice").toString().contains("VP8"));
    v.isFusion = false;
    stream.remove("poolLimited");
    stream.remove("fallback");
    v.setPreference("frameRate", 120);
    report["pictureRequest"] = 1;
    v.evaluatePicture(report, stream, "HEVC");
    QVERIFY(alerts.empty());
    report["pictureRequest"] = qint64(v.pictureRequest);
    v.isFusion = true;
    stream["streamCeiling"] = 30;
    for (int perApp : {0, 30}) {
      stream["appRate"] = perApp;
      v.evaluatePicture(report, stream, "HEVC");
      QVERIFY(alerts.empty()); // 120 globally, but this app chose Auto or 30.
    }
    stream.remove("appRate");
    stream["streamCeiling"] = 60;
    v.isFusion = false;
    v.evaluatePicture(report, stream, "HEVC");
    v.evaluatePicture(report, stream, "HEVC");
    QCOMPARE(alerts.size(), 1);
    QVERIFY(alerts.last().contains("Windows") && alerts.last().contains("60 Hz"));
    v.setPreference("chroma", 444);
    stream["chroma"] = 444;
    stream["streamCeiling"] = 30;
    report["pictureRequest"] = qint64(v.pictureRequest);
    v.evaluatePicture(report, stream, "VP9");
    QVERIFY(alerts.last().contains("4:4:4") && alerts.last().contains("VP9") &&
            alerts.last().contains("30 fps"));
    v.setPreference("hdr", "on");
    report["pictureRequest"] = qint64(v.pictureRequest);
    v.evaluatePicture(report, stream, "VP9");
    QVERIFY(alerts.last().contains("SDR"));
    v.setPreference("frameRate", 0);
    v.setPreference("hdr", "auto");
    v.setPreference("chroma", 420);
    v.setPreference("codec", "hevc");
    stream["chroma"] = 420;
    report["pictureRequest"] = qint64(v.pictureRequest);
    v.evaluatePicture(report, stream, "VP8");
    QVERIFY(alerts.last().contains("VP8") && alerts.last().contains("HEVC"));
    QCOMPARE(alerts.size(), 4);
    v.isFusion = true;
    stream["poolLimited"] = true;
    v.evaluatePicture(report, stream, "VP8");
    v.evaluatePicture(report, stream, "VP8");
    QCOMPARE(alerts.size(), 5);
    QVERIFY(alerts.last().contains("VP8") && !alerts.last().contains("HEVC"));
  }
  void retireWindowWithoutBlocking() {
    Viewer v;
    auto a = std::make_unique<Viewer::Agent>();
    a->process.start("/bin/sleep", {"2"});
    QVERIFY(a->process.waitForStarted(1000));
    v.agents.emplace("old", std::move(a));
    v.stopAgent("old");
    QVERIFY(!v.agents.contains("old"));
    QCOMPARE(v.retiring.size(), size_t(1));
    QVERIFY(v.retiring.front()->process.state() == QProcess::Running);
    QTRY_VERIFY_WITH_TIMEOUT(v.retiring.empty(), 1200);
    QVERIFY(!v.reapTimer.isActive());
  }
  void controlWhileOccluded() {
    Viewer v;
    v.timer.stop();
    v.epoch = 7;
    v.rights = zeph::standard;
    v.isFusion = true;
    v.videoView = {{"fps", 30}};
    QVERIFY(!v.needsActivity(false));
    v.checkPulse(1000, 1, 0, 1500, -1, 310, 1000);
    QVERIFY(v.interest.empty() && v.needsActivity(false));
    v.hiddenView = true;
    QVERIFY(!v.needsActivity(false));
    v.hiddenView = false;
    v.pollStartedMs = 2474;
    v.checkPulse(2482, 2, 1, 1500, -1, 313, 1313,
                 {{"busyStep", "remap"}, {"busyMs", 210}});
    const auto snapshot = v.video();
    QCOMPARE(snapshot["probeDispatchMs"].toInt(), 1169);
    QCOMPARE(snapshot["probeWaitMs"].toInt(), 1161);
    QCOMPARE(snapshot["probeArrivalGapMs"].toInt(), 313);
    QCOMPARE(snapshot["probeHostMs"].toInt(), 210);
    QCOMPARE(snapshot["probeHostStep"].toString(), QStringLiteral("remap"));
    v.checkPulse(2500);
    QVERIFY(v.linkPaused() && v.needsActivity(false));
    v.checkPulse(2512, 3, 2, 1500);
    QVERIFY(v.linkPaused());
    v.checkPulse(2825, 4, 3, 1500);
    QVERIFY(!v.linkPaused() && v.reselectAfterLink);
    QCOMPARE(v.video()["probeWaitMs"].toInt(), 1161);
    auto result = v.pendingPower = std::make_shared<std::atomic_int>(-1);
    QVERIFY(!v.applyPower());
    result->store(1);
    QVERIFY(v.applyPower() && v.battery);
    v.pendingPower = result;
    v.disconnectHost();
    result->store(0);
    QVERIFY(!v.needsActivity(false) && !v.applyPower());
  }
  void viewerLinkRecovery() {
    {
      Viewer preview;
      preview.timer.stop();
      preview.epoch = 9;
      preview.inputVersion = 2;
      preview.rights = zeph::standard;
      preview.isFusion = true;
      preview.checkPulse(100, 1, 0, 1500);
      preview.checkPulse(130, 0, 0, 0, 1);
      QVERIFY(preview.paused() && preview.linkPaused() && preview.reselectAfterLink);
      preview.checkPulse(150, 2, 1, 1500);
      QVERIFY(preview.paused() && preview.linkPaused());
      preview.checkPulse(200, 0, 0, 0, 0);
      preview.checkPulse(250, 3, 1, 1500);
      QVERIFY(preview.paused() && preview.linkPaused());
      preview.checkPulse(550, 4, 3, 1500);
      QVERIFY(!preview.paused() && preview.reselectAfterLink && preview.isFusion);
      QCOMPARE(preview.epoch, 9ull);
    }
    Viewer v;
    v.timer.stop();
    v.startConnection();
    v.epoch = 7;
    v.isFusion = true;
    v.sequence = 37;
    int revision = 0;
    auto access = [&](bool manual, bool local = false) {
      v.receive({{"type", "access"},
                 {"epoch", 7},
                 {"revision", ++revision},
                 {"rights", int(zeph::standard)},
                 {"inputVersion", revision},
                 {"paused", manual || local},
                 {"manual", manual}});
    };
    access(false);
    v.activationOp = 12;
    v.pendingActivation = {{"id", 42}};
    v.videoView = {
        {"fps", 30},
        {"rows", QVariantList{QVariantMap{{"label", "secret-title"}}}}};
    QVERIFY(!v.video().contains("controlTimeouts"));
    v.checkPulse(1000, 1, 0, 1500);
    v.checkPulse(1300, 2, 1, 1500);
    QCOMPARE(v.video()["controlTimeouts"].toInt(), 0);
    QCOMPARE(v.video()["maxProbeGapMs"].toInt(), 300);
    v.checkPulse(2499);
    QVERIFY(!v.paused() && v.activationOp);
    v.checkPulse(2500);
    QVERIFY(v.paused() && v.linkPaused() && !v.manuallyPaused());
    QCOMPARE(v.video()["controlTimeouts"].toInt(), 1);
    QVERIFY(v.video()["waitingForReply"].toBool());
    QVERIFY(!v.video().contains("lastControlHoldMs"));
    QVERIFY(!v.activationOp && v.pendingActivation.isEmpty());
    QCOMPARE(v.ignoreInputThrough, quint64(37));
    QCOMPARE(v.status(), "控制响应超时，已暂停远程操作");
    access(false);
    QVERIFY(v.linkPaused());
    v.checkPulse(3200, 3, 2, 1500);
    QVERIFY(v.linkPaused());
    access(true);
    QVERIFY(v.manuallyPaused() && !v.linkPaused());
    v.checkPulse(3500, 4, 3, 1500);
    QVERIFY(v.manuallyPaused() && !v.linkPaused());
    QCOMPARE(v.video()["lastControlHoldMs"].toInt(), 1000);
    QCOMPARE(v.video()["maxProbeGapMs"].toInt(), 1900);
    QVERIFY(!v.video()["waitingForReply"].toBool());
    QVERIFY(!v.diagnostics().contains("secret-title"));
    access(false, true);
    QVERIFY(v.paused() && !v.manuallyPaused() && !v.linkPaused());
    v.checkPulse(4700);
    QVERIFY(v.linkPaused());
    v.checkPulse(4900, 5, 4, 1500);
    v.checkPulse(5200, 6, 5, 1500);
    QVERIFY(v.paused() && !v.linkPaused());
    const auto report =
        QJsonDocument::fromJson(v.diagnostics().toUtf8()).object();
    QCOMPARE(report["controlTimeouts"].toInt(), 2);
    int holds = 0, returns = 0;
    for (auto s : report["recent30s"].toArray()) {
      holds += s.toObject()["linkHolds"].toInt();
      returns += s.toObject()["linkReturns"].toInt();
    }
    QCOMPARE(holds, 2);
    QCOMPARE(returns, 2);
    QCOMPARE(report["lastControlHoldMs"].toInt(), 500);
    QCOMPARE(report["longestControlHoldMs"].toInt(), 1000);
    QCOMPARE(report["maxProbeGapMs"].toInt(), 1900);
    v.clearVideo(false);
    QVERIFY(v.video().isEmpty());
    v.videoView = {{"fps", 30}};
    QCOMPARE(v.video()["controlTimeouts"].toInt(), 2);
    access(false);
    QVERIFY(!v.paused() && v.status().contains("重新点击"));
    v.checkPulse(7000);
    QVERIFY(v.linkPaused());
    v.disconnectHost();
    v.checkPulse(9000);
    QVERIFY(!v.paused() && !v.viewerPulse.overdue(9000) && !v.reselectAfterLink);
    QVERIFY(!v.viewerPulse.stats().timeouts &&
            !v.video().contains("controlTimeouts"));
  }
  void localInputPause() {
    Viewer v;
    v.timer.stop();
    v.epoch = 1;
    v.rights = zeph::standard;
    const auto generation = v.viewerGeneration;
    v.releaseOnPause.insert(7);
    v.pendingActivation = {{"id", 7}};
    QVERIFY(v.canHoldInput());
    v.holdInput(true);
    QVERIFY(v.inputHeld() && v.paused() && !v.manuallyPaused());
    QVERIFY(v.releaseOnPause.isEmpty() && v.pendingActivation.isEmpty());
    QVERIFY(v.agentConfiguration({})["inputHeld"].toBool());
    QCOMPARE(v.viewerGeneration, generation + 1);
    v.holdInput(true);
    QCOMPARE(v.viewerGeneration, generation + 1);
    auto access = [&](int rev, bool hold) {
      v.receive({{"type", "access"}, {"epoch", 1}, {"revision", rev},
                 {"rights", int(zeph::standard)}, {"inputVersion", rev},
                 {"paused", hold}, {"manual", hold}});
    };
    access(1, false);
    QCOMPARE(v.status(), "已在 Mac 暂停操作");
    access(2, true);
    v.holdInput(false);
    QVERIFY(v.paused() && !v.inputHeld() && !v.canHoldInput());
    QCOMPARE(v.status(), "Windows 已暂停远程操作");
    access(3, false);
    QVERIFY(!v.paused() && v.canHoldInput() && v.needsTarget());
    v.holdInput(true);
    v.holdInput(false);
    QVERIFY(!v.paused() && v.needsTarget());
    v.watchOnly = true;
    v.holdInput(true);
    QVERIFY(!v.inputHeld() && !v.canHoldInput());
    v.epoch = 0;
  }
  void inputStatusAndPause() {
    Viewer v;
    v.timer.stop();
    v.epoch = 7;
    v.isFusion = true;
    v.note = "融合视图";
    int revision = 0;
    QSignalSpy replies(&v, &Viewer::operationFinished);
    auto receipt = [&](QString action, bool ok, int op) {
      v.receive({{"type", "ack"},
                 {"epoch", 7},
                 {"revision", ++revision},
                 {"action", action},
                 {"op", op},
                 {"id", 8},
                 {"ok", ok}});
    };
    auto access = [&](int version, bool paused, bool manual,
                      bool link = false) {
      v.receive({{"type", "access"},
                 {"epoch", 7},
                 {"revision", ++revision},
                 {"rights", int(zeph::standard)},
                 {"inputVersion", version},
                 {"paused", paused},
                 {"linkPaused", link},
                 {"manual", manual}});
    };
    access(1, false, false);
    receipt("move", false, 1);
    receipt("blur", false, 2);
    QCOMPARE(v.status(), "融合视图");
    receipt("text", false, 3);
    QVERIFY(v.status().contains("未执行"));
    QVERIFY(!v.paused());
    receipt("move", true, 4);
    QVERIFY(v.status().contains("未执行"));
    receipt("down", true, 5);
    QCOMPARE(v.status(), "融合视图");
    receipt("activate", false, 6);
    QVERIFY(v.status().contains("未确认"));
    receipt("blur", false, 7);
    QVERIFY(v.status().contains("未确认"));
    receipt("text", true, 8);
    QCOMPARE(v.status(), "融合视图");
    receipt("layout", false, 9);
    receipt("down", true, 10);
    QVERIFY(v.status().contains("虚拟屏"));
    v.sequence = 12;
    v.activationOp = 11;
    v.pendingActivation = {{"id", 8}};
    access(2, true, false);
    QVERIFY(v.paused() && !v.manuallyPaused() && !v.reselectAfterLink);
    QCOMPARE(v.status(), "Windows 本机正在操作");
    QVERIFY(!v.activationOp && v.pendingActivation.isEmpty());
    access(3, true, false, true);
    QVERIFY(v.paused() && v.linkPaused() && !v.manuallyPaused());
    QCOMPARE(v.status(), "控制响应超时，已暂停远程操作");
    access(4, true, true, true);
    QVERIFY(v.manuallyPaused() && !v.linkPaused());
    v.apps["A"] = {{"app", "A"}, {"launchable", true}};
    v.parked.insert("A");
    v.selectEntry({{"app", "A"}});
    QVERIFY(v.parked.contains("A") && v.launching.isEmpty());
    receipt("activate", false, 11);
    v.note = "本地窗口代理已退出，可从列表重新打开";
    QCOMPARE(v.status(), "Windows 已暂停远程操作");
    access(5, false, false);
    QVERIFY(!v.manuallyPaused() && !v.paused() && !v.linkPaused());
    receipt("down", true, 12);
    QVERIFY(v.reselectAfterLink);
    QCOMPARE(v.status(), "已交还操作，请重新点击目标");
    receipt("blur", false, 13);
    receipt("key", false, 14);
    QCOMPARE(v.status(), "已交还操作，请重新点击目标");
    QVERIFY(v.reselectAfterLink);
    receipt("activate", true, 15);
    QVERIFY(!v.reselectAfterLink);
    QCOMPARE(v.status(), "融合视图");
    v.isFusion = false;
    receipt("down", false, 16);
    receipt("key", true, 17);
    QCOMPARE(v.status(), "传统桌面");
    QCOMPARE(replies.size(), 17);
    int pointerOp = 17;
    const QHash<QString, QString> causes{
        {"modal-owner", "弹窗"},         {"restricted", "仅查看"},
        {"return-target", "窗口权限"},   {"return-focus", "前台提示"},
        {"foreground", "切换"},          {"source-changed", "画面更新"},
        {"modifier-focus", "组合点击"},  {"mapping-changed", "画面更新"},
        {"hit-unavailable", "点击位置"}, {"hit-timeout", "暂未响应"},
        {"hit-changed", "鼠标下"},       {"position", "无法到达"},
        {"button", "鼠标操作"}};
    for (const auto &[why, clue] : causes.asKeyValueRange()) {
      v.receive({{"type", "ack"},
                 {"op", ++pointerOp},
                 {"id", 8},
                 {"action", "down"},
                 {"epoch", 7},
                 {"revision", ++revision},
                 {"reason", why},
                 {"ok", false}});
      auto reason = v.status();
      QVERIFY2(reason.contains(clue), qPrintable(why));
      v.receive({{"type", "ack"},
                 {"op", ++pointerOp},
                 {"id", 8},
                 {"action", "up"},
                 {"epoch", 7},
                 {"revision", ++revision},
                 {"reason", "unpaired-up"},
                 {"ok", false}});
      QCOMPARE(v.status(), reason);
      receipt("down", true, ++pointerOp);
      QCOMPARE(v.status(), "传统桌面");
    }
    QCOMPARE(replies.size(), 17 + 3 * causes.size());
    const auto cleanup = [&](QString action, bool released) {
      v.receive({{"type", "ack"},
                 {"op", ++pointerOp},
                 {"id", 8},
                 {"action", action},
                 {"epoch", 7},
                 {"revision", ++revision},
                 {"reason", "source-unavailable"},
                 {"released", released},
                 {"ok", false}});
    };
    cleanup("up", true);
    cleanup("key", true);
    QCOMPARE(v.status(), "传统桌面");
    cleanup("down", true);
    QVERIFY(v.status().contains("未执行"));
    receipt("down", true, ++pointerOp);
    cleanup("up", false);
    QVERIFY(v.status().contains("未执行"));
    QCOMPARE(replies.size(), 22 + 3 * causes.size());
    receipt("down", true, ++pointerOp);
    // Launch permission can change without another source or icon message.
    // Open windows stay available to a viewer without keyboard access.
    v.isFusion = true;
    v.sources[8] = {{"app", "A"}, {"id", 8}, {"track", 81}};
    auto launchAccess = [&](unsigned rights, int count, bool dirty) {
      v.catalogDirty = false;
      v.receive({{"type", "access"},
                 {"epoch", 7},
                 {"revision", ++revision},
                 {"rights", int(rights)},
                 {"inputVersion", 5}});
      QCOMPARE(v.catalogDirty, dirty);
      QCOMPARE(v.entries().size(), count);
      QVERIFY(v.entries().first().toMap()["open"].toBool());
    };
    launchAccess(zeph::standard & ~zeph::Input, 1, true);
    launchAccess(zeph::standard & ~zeph::Launch, 1, false);
    launchAccess(zeph::standard, 2, true);
    access(6, true, true);
    v.videoView = {{"fps", 30}};
    // A view-only session must never tell the viewer to click to regain
    // input, even if the user's access changed while control was paused.
    auto viewOnly = [&](bool paused) {
      v.receive({{"type", "access"},
                 {"epoch", 7},
                 {"revision", ++revision},
                 {"inputVersion", revision},
                 {"rights", int(zeph::Desktop | zeph::Fusion)},
                 {"paused", paused}});
    };
    viewOnly(false);
    QVERIFY(!v.status().contains("重新点击"));
    viewOnly(true);
    viewOnly(false);
    QVERIFY(!v.status().contains("重新点击"));
    QCOMPARE(v.video()["localControlHolds"].toInt(), 1);
    QCOMPARE(v.video()["manualControlHolds"].toInt(), 2);
    access(50, false, false);
    access(51, true, false, true);
    access(52, true, false);
    access(53, false, false);
    QCOMPARE(v.video()["localControlHolds"].toInt(), 1);
    access(54, true, false);
    access(54, true, false);
    access(55, false, false);
    QCOMPARE(v.status(), "已交还操作，请重新点击目标");
    v.clearVideo(false);
    QVERIFY(v.video().isEmpty());
    v.videoView = {{"fps", 30}};
    const auto info =
        QJsonDocument::fromJson(v.diagnostics().toUtf8()).object();
    QCOMPARE(info["localControlHolds"].toInt(), 2);
    QCOMPARE(info["manualControlHolds"].toInt(), 2);
    viewOnly(false);
    QVERIFY(!v.status().contains("重新点击"));
    // The workspace and the foreground window must agree about selection.
    // Even a purely local handoff disarms the current target on Windows.
    auto config = [&] { return v.agentConfiguration("A"); };
    QVERIFY(!config()["clickToResume"].toBool());
    access(57, false, false);
    v.sequence = 200;
    for (const bool manual : {false, true}) {
      const int version = manual ? 60 : 58;
      access(version, true, manual);
      QVERIFY(config()["paused"].toBool() && !config()["clickToResume"].toBool());
      access(version + 1, false, false);
      QCOMPARE(v.status(), "已交还操作，请重新点击目标");
      QVERIFY(config()["clickToResume"].toBool());
      QVERIFY(config()["localHandoff"].toBool());
      QVERIFY(!config()["linkPaused"].toBool() && !config()["desktopReturned"].toBool());
      const int old = int(v.sequence);
      receipt("down", true, old);
      receipt("blur", true, ++v.sequence);
      receipt("down", false, ++v.sequence);
      for (auto action : {"key", "text", "wheel", "move", "zoom", "followFocus"}) {
        receipt(action, true, ++v.sequence);
        QVERIFY(config()["clickToResume"].toBool());
        QCOMPARE(v.status(), "已交还操作，请重新点击目标");
      }
      access(version + 1, false, false);
      QVERIFY(config()["clickToResume"].toBool() && config()["localHandoff"].toBool());
      receipt(manual ? "activate" : "down", true, ++v.sequence);
      QVERIFY(!config()["clickToResume"].toBool() && !config()["localHandoff"].toBool());
    }
    access(62, true, true);
    access(63, true, true, true);
    access(64, true, true);
    access(65, false, false);
    QVERIFY(config()["clickToResume"].toBool() && !config()["localHandoff"].toBool());
    viewOnly(false);
    QVERIFY(!config()["clickToResume"].toBool());
    access(66, true, false);
    access(67, false, false);
    QVERIFY(config()["localHandoff"].toBool());
    viewOnly(false);
    QVERIFY(!config()["clickToResume"].toBool() && !config()["localHandoff"].toBool());
    // A host-side hold may have begun and ended while the viewer was
    // showing only the transfer view. A hint cannot elevate a read-only user.
    auto selectionHint = [&](int rights, bool hidden) {
      v.receive({{"type", "access"}, {"epoch", 7}, {"revision", ++revision},
                 {"rights", rights}, {"inputVersion", 68}, {"background", hidden},
                 {"selectionRequired", true}, {"paused", false}});
    };
    selectionHint(int(zeph::Desktop), false);
    QVERIFY(!config()["clickToResume"].toBool());
    selectionHint(int(zeph::standard), true);
    QVERIFY(!config()["clickToResume"].toBool());
    selectionHint(int(zeph::standard), false);
    QVERIFY(config()["clickToResume"].toBool());
    access(68, false, false);
    QVERIFY(config()["clickToResume"].toBool());
    receipt("activate", true, ++v.sequence);
    QVERIFY(!config()["clickToResume"].toBool());
    access(69, true, true);
    v.disconnectHost();
    v.videoView = {{"fps", 30}};
    QVERIFY(v.video().contains("localControlHolds"));
    QVERIFY(v.video().contains("manualControlHolds"));
    QCOMPARE(v.video()["localControlHolds"].toInt(), 0);
    QCOMPARE(v.video()["manualControlHolds"].toInt(), 0);
    QCOMPARE(v.status(), "已断开连接");
    QVERIFY(!v.paused() && !v.manuallyPaused() && !v.ignoreInputThrough);
  }
  void systemChooserRouting() {
    Viewer v;
    v.timer.stop();
    v.isFusion = v.hiddenView = true; // inspect metadata without launching a UI
    v.epoch = 22;
    v.solo = "editor";
    QJsonObject row{{"id", 71}, {"app", "explorer"}, {"epoch", 22}, {"track", 9},
                    {"geometry", 1}, {"title", "打开方式"}, {"width", 450}, {"height", 320},
                    {"owner", 0}, {"systemDialog", true}, {"dialogForeground", true}};
    v.source(row);
    const auto dialog = v.sources.value(71);
    const auto agent = dialog.value("app").toString();
    QVERIFY(!agent.isEmpty() && agent != "explorer" && !v.filtered(agent));
    QVERIFY(v.filtered("explorer") && v.placement.windowSlot(dialog) < 0);
    QVERIFY(v.sourceForAgent(dialog)["systemDialog"].toBool());
    QVERIFY(!dialog["inspectable"].toBool() && !dialog["movable"].toBool());
    row["id"] = 73;
    row.remove("systemDialog");
    row.remove("dialogForeground");
    v.source(row);
    const auto normal = v.sourceForAgent(v.sources.value(73));
    QCOMPARE(normal["app"].toString(), "explorer");
    QCOMPARE(normal["systemDialog"], QJsonValue(false));
    QCOMPARE(normal["dialogForeground"], QJsonValue(false));
    QVERIFY(!normal.contains("restricted"));
    for (const auto &value : normal)
      QVERIFY(!value.isNull());
    row["epoch"] = 21;
    row["id"] = 72;
    v.source(row);
    QVERIFY(!v.sources.contains(72));
  }
  void directoryReplayAndOwnership() {
    Viewer v;
    v.timer.stop();
    auto reset = [&](int epoch, int rev, QString mode) {
      v.receive({{"type", "reset"},
                 {"epoch", epoch},
                 {"revision", rev},
                 {"mode", mode},
                 {"device", "fixture"}});
    };
    auto app = [&](QString key, int rev) {
      v.receive({{"type", "app"},
                 {"epoch", 1},
                 {"revision", rev},
                 {"app", key},
                 {"title", key},
                 {"launchable", true}});
    };
    auto row = [&](QString key, int id, int track, int rev) {
      v.receive({{"type", "source"},
                 {"revision", rev},
                 {"epoch", 1},
                 {"id", id},
                 {"app", key},
                 {"track", track},
                 {"geometry", 1},
                 {"title", "same title"},
                 {"dpi", 96},
                 {"width", 100},
                 {"height", 80}});
    };
    reset(1, 1, "fusion");
    app("A", 2);
    app("B", 3);
    QElapsedTimer dispatch;
    dispatch.start();
    row("A", 7, 71, 4);
    // A cold launch must yield to the event loop before signing completes.
    qInfo() << "cold agent dispatch ms" << dispatch.nsecsElapsed() / 1000000.0;
    auto *first = v.agents.at("A").get();
    QVERIFY(first->process.state() != QProcess::Running);
    QCOMPARE(v.ensureAgent("A"), first);
    v.frame({71, 100, 80, std::vector<uint8_t>(32000)});
    QVERIFY(first->frames.contains(7));
    row("B", 8, 81, 5);
    row("A", 9, 91, 6);
    QCOMPARE(v.agents.size(), 2U);
    QCOMPARE(v.sources.size(), 3);
    auto *a = v.agents.at("A").get();
    auto *b = v.agents.at("B").get();
    QTRY_VERIFY_WITH_TIMEOUT(a->process.state() == QProcess::Running &&
                             b->process.state() == QProcess::Running, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(a->shownTrack, 71, 5000);
    QVERIFY(a->shared.data() && b->shared.data() &&
            a->shared.data() != b->shared.data());
    v.frame({71, 100, 80, std::vector<uint8_t>(31999)});
    QVERIFY(!a->busy);
    QVERIFY(a->process.processId() > 0 && b->process.processId() > 0);
    QVERIFY(a->process.processId() != b->process.processId());
    QVERIFY(a->process.program() != b->process.program());
    for (auto *actor : {a, b}) {
      QString bundle =
          QFileInfo(actor->process.program()).dir().absoluteFilePath("../..");
      QCOMPARE(QProcess::execute("/usr/bin/codesign",
                                 {"--verify", "--strict", bundle}),
               0);
    }
    v.frame({999, 100, 80, std::vector<uint8_t>(32000)});
    QVERIFY(!a->busy);
    v.frame({71, 100, 80, std::vector<uint8_t>(32000)});
    QTRY_VERIFY_WITH_TIMEOUT(!a->busy, 10000);
    QCOMPARE(a->shownTrack, 71);
    QCOMPARE(a->windowCount, 2);
    // Same caption is not authorization. Cross-app, sibling, stale frame
    // and late operation replies must never activate a proxy.
    QJsonObject ack{{"op", 24},    {"ok", true},        {"id", 7},
                    {"target", 7}, {"targetTrack", 71}, {"targetGeometry", 1}};
    v.activationOp = 25;
    v.pendingActivation = v.sources.value(7);
    v.confirmActivation(ack);
    QCOMPARE(v.activationOp, 25ULL);
    QCOMPARE(v.pendingActivation["id"].toInt(), 7);
    for (int target : {8, 9, 7}) {
      v.activationOp = 25;
      v.pendingActivation = v.sources.value(7);
      v.note.clear();
      ack["op"] = 25;
      ack["target"] = target;
      ack["targetTrack"] = target == 7 ? 70 : target * 10 + 1;
      v.confirmActivation(ack);
      QVERIFY(!v.activationOp && v.pendingActivation.isEmpty());
      QVERIFY(v.status().contains("未确认"));
    }
    v.receive(
        {{"type", "remove"}, {"key", "s7"}, {"epoch", 1}, {"revision", 7}});
    row("A", 7, 71, 4);
    QVERIFY(!v.sources.contains(7));
    v.frame({71, 100, 80, std::vector<uint8_t>(32000)});
    QVERIFY(!a->busy);
    v.frame({91, 100, 80, std::vector<uint8_t>(32000)});
    QTRY_COMPARE_WITH_TIMEOUT(a->shownTrack, 91, 5000);
    QCOMPARE(a->windowCount, 1);
    v.receive(
        {{"type", "remove"}, {"key", "s8"}, {"epoch", 1}, {"revision", 8}});
    QVERIFY(!v.agents.contains("B"));
    QVERIFY(v.agents.contains("A"));
    a->process.kill();
    QVERIFY(a->process.waitForFinished(3000));
    v.selectEntry({{"id", 9}, {"app", "A"}});
    QTRY_VERIFY_WITH_TIMEOUT(v.agents.at("A")->process.state() == QProcess::Running, 5000);
    // Close and recreate the same app before the signer gets a single
    // turn. A partial copy must never shadow the new signed bundle.
    app("C", 9);
    row("C", 10, 101, 10);
    QVERIFY(v.agents.at("C")->starting);
    const auto stagingPath = v.agents.at("C")->staging->path();
    v.receive({{"type", "remove"}, {"key", "s10"}, {"epoch", 1}, {"revision", 11}});
    // Ownership ends now. The asynchronous reaper removes the old signing
    // directory after codesign exits. Recreate *before* servicing any events.
    QVERIFY(!v.agents.contains("C"));
    row("C", 11, 102, 12);
    QVERIFY(v.agents.at("C")->staging);
    QVERIFY(v.agents.at("C")->staging->path() != stagingPath);
    v.frame({102, 100, 80, std::vector<uint8_t>(32000)});
    row("C", 11, 103, 13);
    QVERIFY(v.agents.at("C")->frames.isEmpty());
    v.frame({103, 100, 80, std::vector<uint8_t>(32000)});
    QTRY_COMPARE_WITH_TIMEOUT(v.agents.at("C")->shownTrack, 103, 5000);
    QVERIFY(!v.agents.at("C")->displayed.contains(102));
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(stagingPath), 2000);
    QVERIFY(QFileInfo::exists(v.agents.at("C")->process.program()));
    app("D", 14);
    row("D", 12, 104, 15);
    QVERIFY(v.agents.at("D")->starting);
    reset(2, 16, "desktop");
    QVERIFY(v.agents.empty());
    QVERIFY(v.sources.isEmpty());
    QVERIFY(v.apps.isEmpty());
    QVERIFY(!v.fusion());
    reset(1, 1, "fusion");
    row("A", 7, 71, 4);
    QVERIFY(!v.fusion());
    QVERIFY(v.sources.isEmpty());
  }
};

void ViewerTests::officeSampleTargets() {
  const QString token = "0123456789abcdef";
  for (const auto &sample : officeSamples::cases) {
    const QString name = "ZP" + sample.name + token;
    const QString title = name + "." + sample.ext;
    QJsonObject row{{"title", title + " - Editor"}, {"id", 7},
                    {"app", "C:\\Program Files\\" + sample.exe}};
    QCOMPARE(sample.id({{7, row}}, token), 7);
    QVERIFY(sample.title("*" + title, token) && sample.title(name, token));
    QVERIFY(!sample.title("X" + title, token));
    QVERIFY(!sample.title(title + ".bak", token));
    QVERIFY(!sample.title(name + "0", token));
    QVERIFY(!sample.title(title, ".*"));
    if (!sample.registered.isEmpty()) {
      row["app"] = sample.registered.toLower();
      QCOMPARE(sample.id({{7, row}}, token), 7);
    }
    auto other = row;
    other["id"] = 9;
    QCOMPARE(sample.id({{7, row}, {9, other}}, token), 0);
    for (auto key : {"restricted", "activeDialog"}) {
      auto blocked = row;
      blocked[key] = true;
      QCOMPARE(sample.id({{7, blocked}}, token), 0);
    }
    row["app"] = row["app"].toString() + ".bak";
    QCOMPARE(sample.id({{7, row}}, token), 0);
  }
}

// Opt-in two-machine test. The Windows host is the unmodified release binary.
// It must still show its normal dialog, and both codes must be checked.
void ViewerTests::livePreparation() {
  const auto addr = qEnvironmentVariable("ZP_TEST_PREP_ADDRESS");
  if (addr.isEmpty())
    QSKIP("Requires a consenting host and the separate desktop_probe");
  const auto token = qEnvironmentVariable("ZP_TEST_TOKEN");
  const auto which = qEnvironmentVariable("ZP_TEST_CASE", "all");
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  QVERIFY(
      QStringList({"all",         "desktop",      "focus",        "recover",
                   "edge",        "stop",         "expired",      "abandon",
                   "rejected",    "drop",         "views",        "cycles",
                   "media",       "browserload",  "browserclose", "priority",
                   "readonly",    "agent",        "ax",           "layout",
                   "layout-drop", "layout-crash", "layout-return", "layout-group",
                   "layout-start", "dock",         "priority-key",
                   "clicks",       "windowload", "office-edits", "office-check"})
          .contains(which));
  const auto title = "Zephpane QA " + token;
  const auto previousFixture = qgetenv("ZP_AX_TEST");
  const auto restoreFixture = qScopeGuard([previousFixture] {
    if (previousFixture.isNull())
      qunsetenv("ZP_AX_TEST");
    else
      qputenv("ZP_AX_TEST", previousFixture);
  });
  Viewer v;
  // This build keeps the test identity in RAM. A temporary Windows
  // profile may grant the office subset and an additional one-off move.
  const bool reapprove = qEnvironmentVariable("ZP_TEST_DESKTOP_REAPPROVE") == "1";
  QVERIFY(!reapprove || (which == "layout-return" &&
                         !qEnvironmentVariableIsEmpty("ZP_TEST_DESKTOP_SWITCH")));
  if (which == "layout-return")
    v.setPreference("lanKey", !reapprove);
  const auto videoCodec = qEnvironmentVariable("ZP_TEST_VIDEO", "auto");
  const bool nativeLoad = which == "windowload";
  if (nativeLoad) {
    const auto quality = qEnvironmentVariable("ZP_TEST_QUALITY", "balanced");
    QVERIFY(quality == "balanced" || quality == "smooth");
    QVERIFY(videoCodec == "auto" || videoCodec == "vp8" || videoCodec == "avc");
    v.setPreference("quality", quality);
    qInfo().noquote() << "load-fixture" << token << quality << videoCodec;
  }
  if (which == "media" || nativeLoad)
    v.setPreference("codec", videoCodec);
  const bool dockFixture =
      which == "dock" && qEnvironmentVariable("ZP_TEST_DOCK_MENU") == "1";
  if (which == "clicks" || dockFixture)
    qputenv("ZP_AX_TEST", "1");
  QMap<quint64, QJsonObject> acks;
  connect(&v, &Viewer::operationFinished, this,
          [&](const QJsonObject &ack) { acks[ack["op"].toInteger()] = ack; });
  bool paired = false;
  QElapsedTimer consent;
  connect(&v, &Viewer::changed, this, [&] {
    if (paired && !v.peer && (nativeLoad || which == "browserload"))
      qInfo() << "load-disconnect" << consent.elapsed() << v.status();
    if (!paired && v.status().contains('\n')) {
      paired = true;
      consent.start();
      qInfo().noquote() << "PAIR" << v.status().section('\n', -1);
      if (which != "abandon")
        v.confirmPeer();
    }
  });
  v.connectHost(addr);
  v.connectHost(addr);
  QVERIFY(QTest::qWaitFor([&] { return paired || !v.peer; }, 35000));
  QVERIFY2(paired, qPrintable(v.status()));
  if (which == "abandon") {
    v.disconnectHost();
    QVERIFY(v.sources.isEmpty() && v.agents.empty());
    return;
  }
  QVERIFY(QTest::qWaitFor(
      [&] { return !v.peer || (v.connected() && !v.sources.isEmpty()); },
      105000));
  if (which == "expired" || which == "rejected") {
    QVERIFY(!v.peer && !v.connected() && v.agents.empty() &&
            v.sources.isEmpty());
    qInfo() << "consent-ended-ms" << consent.elapsed();
    QCOMPARE(v.status(), which == "expired"
                             ? QStringLiteral("Windows 端确认超时")
                             : QStringLiteral("Windows 端已拒绝连接"));
    if (which == "expired")
      QVERIFY(consent.elapsed() > 88000 && consent.elapsed() < 100000);
    else
      QVERIFY(consent.elapsed() < 88000);
    return;
  }
  QVERIFY2(v.peer && v.connected(), qPrintable(v.status()));
  QVERIFY(!v.fusion());
  auto mainDisplay = v.sources.first().value("display").toString();
  auto ready = [&](int id) {
    const auto row = v.sources.value(id);
    auto it = v.agents.find(row["app"].toString());
    return !row.isEmpty() && it != v.agents.end() &&
           it->second->displayed.contains(row["track"].toInteger());
  };
  auto desktop = [&] {
    return v.connected() && !v.fusion() && v.sources.size() == 1 &&
           ready(v.sources.firstKey());
  };
  auto accepted = [&](quint64 op, bool expected = true) {
    if (!op || !QTest::qWaitFor([&] { return acks.contains(op); }, 6000))
      return false;
    return acks[op]["ok"].toBool() == expected;
  };
  auto post = [&](const QJsonObject &row, QString action,
                  QJsonObject request = {}) {
    for (auto k : {"id", "track", "geometry"})
      request[k] = row[k];
    request["action"] = action;
    return v.send(request);
  };
  auto mark = [&](const QJsonObject &row, QString marker, bool ok = true) {
    auto op = post(row, "text", {{"text", marker + ";"}});
    qInfo() << "marker" << marker << "op" << op << "expect" << ok;
    return accepted(op, ok);
  };
  auto shift = [&](const QJsonObject &row) {
    bool sent = accepted(post(row, "key", {{"vk", 16}, {"down", true}}));
    QTest::qWait(150);
    return sent;
  };
  // Inspect a fresh, decoded frame in memory only. Never save a desktop or
  // click into a window if the probe's center colour isn't visible.
  auto visible = [&](const QJsonObject &row, bool primary) {
    v.timer.stop();
    QElapsedTimer clock;
    clock.start();
    bool match = false, centerMatches = false;
    int frames = 0;
    while (v.peer && clock.elapsed() < 12000 &&
           v.sources.value(row["id"].toInt()) == row) {
      for (auto &frame : v.peer->frames()) {
        if (frame.track == quint64(row["track"].toInteger()) &&
            frame.width > 100 && frame.height > 100) {
          ++frames;
          auto matches = [&](int x, int y) {
            auto p = &frame.bgra[4 * ((frame.height / 2 + y) * frame.width +
                                      frame.width / 2 + x)];
            return p[2] < 85 && (primary ? (p[1] > 155 && p[0] < 105)
                                         : (p[0] > 165 && p[1] < 105));
          };
          // The WGC cursor can cover the exact pixel just clicked. Require
          // the correct marker on both sides, above and below the pointer.
          centerMatches = matches(0, 0);
          int dx = frame.width / 40, dy = frame.height / 36;
          match = matches(-dx, -dy) && matches(dx, -dy) && matches(-dx, dy) &&
                  matches(dx, dy) && matches(-dx, 0) && matches(dx, 0);
        }
        v.frame(std::move(frame));
      }
      if (match)
        break;
      v.tick();
      QTest::qWait(15);
    }
    v.timer.start();
    qInfo() << "probe-frames" << frames << "matched" << match << "center"
            << centerMatches << "elapsed-ms" << clock.elapsed();
    return match && v.peer && v.sources.value(row["id"].toInt()) == row;
  };
  auto click = [&](QJsonObject row, bool primary, QString marker, int delay) {
    if (!visible(row, primary))
      return false;
    QElapsedTimer clock;
    clock.start();
    QJsonObject point{{"x", .5}, {"y", .5}};
    auto down = post(row, "down", point);
    auto up = post(row, "up", point);
    if (delay)
      QTest::qWait(delay);
    qInfo() << "click-to-send-ms" << clock.elapsed();
    const bool received = mark(row, marker);
    return accepted(down) && accepted(up) && received;
  };
  QTRY_VERIFY_WITH_TIMEOUT(desktop(), 20000);
  QTRY_VERIFY_WITH_TIMEOUT(!v.suspended, 5500);
  if (which == "agent" || which == "ax") {
    using J = QJsonObject;
    using A = QJsonArray;
    const bool native = which == "ax";
    if (!native)
      qputenv("ZP_AX_TEST", "1");
    v.prefs["axEnabled"] = native;
    v.prefs["axInput"] = native;
    auto key = v.enableAgent("Zephpane QA", true, !native, {});
    QVERIFY(!key.isEmpty());
    McpTestClient client;
    QVERIFY(client.start(v.clients().first().toMap()));
    auto lookup = [&](QString caption) {
      const auto result = client.call("windows");
      for (auto row : result["windows"].toArray()) {
        auto item = row.toObject();
        if (item["title"].toString().contains(caption))
          return J{{"id", item["id"]},
                   {"geometry", item["geometry"]},
                   {"epoch", item["epoch"]}};
      }
      return J{};
    };
    auto call = [&](QString name, J target, J extra = J{}) {
      for (auto k : extra.keys())
        target[k] = extra[k];
      return client.call(name, target);
    };
    if (native) {
      auto auditLog =
          connect(&v, &Viewer::changed, &v, [&v, latest = QString{}]() mutable {
            if (!v.audit.isEmpty() && latest != v.audit.first()) {
              latest = v.audit.first();
              qInfo() << "agent status" << latest;
            }
          });
      v.switchMode();
      QTRY_VERIFY_WITH_TIMEOUT(v.fusion() && !v.sources.isEmpty(), 15000);
      QTest::qWait(900);
      auto target = lookup("计算器");
      if (target.isEmpty())
        target = lookup("Calculator");
      QVERIFY(!target.isEmpty());
      int id = target["id"].toInt();
      QTRY_VERIFY_WITH_TIMEOUT(ready(id), 12000);
      auto items = call("controls", target,
                        {{"action", "tree"}, {"depth", 16}, {"limit", 200}});
      QVERIFY2(items["ok"].toBool(), qPrintable(items["error"].toString()));
      qInfo() << "Calculator UIA nodes" << items["nodes"].toArray().size();
      QVERIFY(call("action", target, {{"action", "activate"}})["ok"].toBool());
      for (auto node : items["nodes"].toArray()) {
        auto item = node.toObject();
        if (item["automationId"] == "num7Button") {
          qInfo() << "Calculator actions" << item["actions"].toArray();
          QVERIFY(item["actions"].toArray().contains("invoke"));
        }
      }
      qInfo() << "READY FOR AX CALCULATOR" << id;
      QElapsedTimer clock;
      clock.start();
      while (v.connected() && clock.elapsed() < 155000) {
        QTest::qWait(250);
        if (v.audit.filter("AX   invoke   OK").size() >= 2)
          break;
      }
      qInfo() << "AX results" << v.audit.filter("AX   tree   OK").size()
              << v.audit.filter("AX   invoke   OK").size();
      disconnect(auditLog);
      QVERIFY(!v.audit.filter("AX   tree   OK").isEmpty());
      QVERIFY(v.audit.filter("AX   invoke   OK").size() >= 2);
      v.disableAgent(key);
      v.disconnectHost();
      return;
    }
    J previous;
    for (int mode = 0; mode < 2; ++mode) {
      if (mode) {
        v.switchMode();
        QTRY_VERIFY_WITH_TIMEOUT(v.fusion() && !v.sources.isEmpty(), 12000);
        QTest::qWait(1000);
        auto stale = call("controls", previous, {{"action", "tree"}});
        QVERIFY(stale["error"] == "stale-window");
      }
      auto clear = lookup("Zephpane UIA synthetic clear");
      auto masked = lookup("Zephpane UIA synthetic masked");
      QVERIFY(!clear.isEmpty() && !masked.isEmpty());
      previous = clear;
      QVERIFY(clear["id"] != masked["id"]);
      auto batch = client.call("inspect_many", {{"targets", A{clear, masked}}});
      QVERIFY(!QJsonDocument(batch).toJson().contains("SuppressedTestMarker"));
      auto items = batch["items"].toArray();
      QCOMPARE(items.size(), 2);
      for (auto entry : items)
        QVERIFY(entry.toObject()["ok"].toBool());
      auto target = clear;
      QVERIFY(call("action", target, {{"action", "activate"}})["ok"].toBool());
      auto tree = call("controls", target, {{"action", "tree"}});
      QVERIFY(tree["ok"].toBool());
      auto find = [&](QString role) {
        for (auto node : tree["nodes"].toArray()) {
          auto row = node.toObject();
          if (row["role"] == role &&
              (role != "Button" || row["name"] == "Synthetic Invoke"))
            return row["element"].toString();
        }
        return QString{};
      };
      auto button = find("Button"), edit = find("Edit"), box = find("CheckBox");
      QVERIFY(button.size() == 64 && edit.size() == 64 && box.size() == 64);
      auto action = [&](QString verb, QString element, QString text = {}) {
        J args{{"action", verb}, {"element", element}};
        if (!text.isEmpty())
          args["text"] = text;
        return call("action", target, args)["ok"].toBool();
      };
      auto state = [&](QString element) {
        return call("controls", target,
                    {{"action", "state"}, {"element", element}})["node"]
            .toObject();
      };
      QVERIFY(action("invoke", button));
      QVERIFY(action("toggle", box));
      QCOMPARE(state(box)["toggleState"].toInt(-1), mode ? 0 : 1);
      QVERIFY(action("focus", edit));
      auto value = QStringLiteral("合成输入 ") + QString::number(mode);
      QVERIFY(action("setValue", edit, value));
      tree = call("controls", target, {{"action", "find"}, {"role", "Edit"}});
      edit = find("Edit");
      QCOMPARE(state(edit)["value"].toString(), value);
      auto caret = call("controls", target, {{"action", "caret"}});
      QVERIFY(caret["ok"].toBool());
      auto changed = target;
      changed["geometry"] = changed["geometry"].toInt() + 1;
      QVERIFY(call("controls", changed, {{"action", "tree"}})["error"] ==
              "denied-or-stale-window");
      auto shot = call("capture", target);
      QVERIFY(shot["ok"].toBool());
      auto full = QImage::fromData(client.image, "PNG");
      QVERIFY(full.width() > 300 && full.height() > 250);
      auto crop =
          call("capture", target,
               {{"region",
                 J{{"x", 20}, {"y", 140}, {"width", 92}, {"height", 32}}}});
      QVERIFY(crop["ok"].toBool());
      QCOMPARE(QImage::fromData(client.image, "PNG"),
               full.copy(20, 140, 92, 32));
      auto region = call("capture", target, {{"element", button}});
      QVERIFY(region["ok"].toBool());
      QVERIFY(region["width"].toInt() < full.width());
      auto blocked = call("capture", masked);
      QVERIFY(blocked["error"] == "capture-protected-or-uncertain" &&
              client.image.isEmpty());
      qInfo() << "agent-verified" << mode << items.size() << full.size();
      if (mode) {
        auto id = target["id"].toInt();
        QTRY_VERIFY_WITH_TIMEOUT(ready(id), 10000);
        auto app = v.sources.value(id)["app"].toString();
        QVERIFY(!app.isEmpty() && v.agents.contains(app));
        auto &instance = *v.agents.at(app);
        v.prefs["axEnabled"] = true;
        v.prefs["axInput"] = true;
        v.configure(instance);
        auto exercise = [&](bool read) {
          v.write(instance,
                  QJsonDocument(
                      J{{"type", "fixtureAX"}, {"read", read}, {"id", id}})
                      .toJson(QJsonDocument::Compact));
        };
        exercise(true);
        QTRY_VERIFY_WITH_TIMEOUT(!v.audit.filter("AX   tree   OK").isEmpty(),
                                 10000);
        QTest::qWait(150);
        exercise(false);
        QTRY_VERIFY_WITH_TIMEOUT(!v.audit.filter("AX   invoke").isEmpty(),
                                 9500);
        qInfo() << "AppKit Press" << v.audit.filter("AX   invoke").first();
        QCOMPARE(v.audit.filter("AX   invoke   OK").size(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!v.pending.op, 8500);
        if (qEnvironmentVariable("ZP_TEST_AX_REFRESH") == "1") {
          // One tree before the press and another after the action reply.
          QTRY_VERIFY_WITH_TIMEOUT(v.audit.filter("AX   tree   OK").size() >= 2,
                                   8500);
          const auto pid = instance.process.processId();
          int turn = 0;
          for (bool press : {false, false, true, true, false, true}) {
            const int before = turn % 2;
            ++turn;
            QVERIFY(v.agents.contains(app));
            auto &agent = *v.agents.at(app);
            QCOMPARE(agent.process.processId(), pid);
            const auto row = v.sources.value(id);
            auto command = J{{"type", "fixtureAX"},
                             {"checkTurn", turn},
                             {"checkResume", turn == 2 || turn == 5},
                             {"before", before},
                             {"press", press},
                             {"viewerGeneration", v.viewerGeneration},
                             {"inputVersion", qint64(v.inputVersion)}};
            for (auto k : {"id", "track", "geometry", "epoch"})
              command[k] = row[k];
            agent.checkReadback = {};
            v.write(agent,
                    QJsonDocument(command).toJson(QJsonDocument::Compact));
            QTRY_VERIFY_WITH_TIMEOUT(
                v.agents.contains(app) &&
                    !v.agents.at(app)->checkReadback.isEmpty(),
                8000);
            const auto result = v.agents.at(app)->checkReadback;
            QCOMPARE(result["turn"].toInt(), turn);
            if (result.contains("error"))
              qInfo() << "check-not-ready" << result << v.audit.mid(0, 5);
            QVERIFY(result["retired"].toBool());
            QCOMPARE(result["value"].toInt(-1), 1 - before);
            QCOMPARE(result["pressable"].toBool(), press);
            if (turn == 2 || turn == 5) {
              const auto elapsed = qRound(result["availableMs"].toDouble());
              qInfo() << "ax-actions-return" << turn << elapsed;
              QVERIFY(elapsed >= 2950 && elapsed < 6000);
              QCOMPARE(result["after"].toInt(-1), 1 - before);
            }
            QCOMPARE(state(box)["toggleState"].toInt(-1), 1 - before);
            qInfo() << "first-ax-value" << turn << press << 1 - before
                    << qRound(result["ms"].toDouble());
          }
          QCOMPARE(v.audit.filter("AX   toggle   OK").size(), 3);
          QVERIFY(v.agents.contains(app));
          QCOMPARE(v.agents.at(app)->process.processId(), pid);
        }
        v.prefs["axInput"] = false;
        v.configure(instance);
        exercise(false);
        QTest::qWait(650);
        QCOMPARE(v.audit.filter("AX   invoke").size(), 1);
        qunsetenv("ZP_AX_TEST");
      }
    }
    v.pauseAgents(true);
    QVERIFY(client.call("windows")["error"] == "denied-or-paused");
    v.pauseAgents(false);
    QVERIFY(client.call("windows")["ok"].toBool());
    v.disableAgent(key);
    QVERIFY(!QFileInfo::exists(client.path));
    v.disconnectHost();
    return;
  }
  if (which == "readonly") {
    QCOMPARE(v.grants(), 1);
    auto a = v.sources.first();
    QVERIFY(!v.fusion());
    QVERIFY(accepted(post(a, "activate"), false));
    QVERIFY(accepted(post(a, "down", {{"x", .5}, {"y", .5}}), false));
    QVERIFY(accepted(v.send({{"action", "mode"}, {"mode", "fusion"}}), false));
    QVERIFY(mark(a, "BAD", false));
    QVERIFY(desktop());
    v.disconnectHost();
    return;
  }
  if (which == "priority" || which == "priority-key") {
    QCOMPARE(v.grants(), int(zeph::standard));
    auto a = v.sources.first();
    const auto view = qEnvironmentVariable("ZP_TEST_PRIORITY_VIEW", "desktop");
    QVERIFY(view == "desktop" || view == "fusion");
    const bool scroll = qEnvironmentVariable("ZP_TEST_PRIORITY_SCROLL") == "1";
    const bool keys = qEnvironmentVariable("ZP_TEST_PRIORITY_KEYS") == "1";
    QVERIFY(!scroll || which == "priority");
    QVERIFY(!keys || scroll);
    if (view == "fusion") {
      // Use only the decoded, uniquely named primary probe. A generic
      // foreground window, dialog or secondary probe is never a fallback.
      v.switchMode();
      auto primaryProbe = [&] {
        int id = 0;
        for (const auto &row : std::as_const(v.sources)) {
          if (row["title"].toString() != title ||
              row["display"].toString() != mainDisplay)
            continue;
          if (id)
            return 0;
          id = row["id"].toInt();
        }
        return id;
      };
      QTRY_VERIFY_WITH_TIMEOUT(v.fusion() && !v.agents.contains("") &&
                                   primaryProbe() && ready(primaryProbe()),
                               18000);
      a = v.sources.value(primaryProbe());
    }
    const auto source = a["id"].toInt();
    QVERIFY(source > 0 && ready(source));
    qInfo().noquote() << "local-view" << view << "source" << source;
    QVERIFY(click(a, true, "A0", 0));
    if (which == "priority-key")
      qInfo() << "local-key-fixture";
    else
      QVERIFY(shift(a));
    auto oldGeneration = v.inputVersion;
    qInfo() << "WAITING FOR LOCAL PAUSE";
    // This is a human action window. Do not run another two timeout
    // intervals for diagnostics while a remote test modifier may be down.
    QVERIFY2(QTest::qWaitFor([&] { return !v.connected() || v.suspended; }, 50000),
             "No independent local input reached the host within 50 seconds");
    QVERIFY(v.connected() && v.suspended && !v.linkPaused());
    QElapsedTimer held;
    held.start();
    const auto pausedGeneration = v.inputVersion;
    QVERIFY(oldGeneration != v.inputVersion);
    QVERIFY(mark(a, "BAD", false));
    qInfo() << "WAITING FOR LOCAL RESUME";
    QVERIFY(QTest::qWaitFor([&] { return !v.connected() || !v.suspended; }, 60000));
    QVERIFY(v.connected() && v.inputVersion != oldGeneration &&
            v.inputVersion != pausedGeneration);
    auto needsClick = [&] {
      const auto config = v.agentConfiguration(a["app"].toString());
      return config["clickToResume"].toBool() && config["localHandoff"].toBool() &&
             !config["linkPaused"].toBool() && !config["desktopReturned"].toBool();
    };
    const bool returned = needsClick();
    QVERIFY(returned);
    qInfo() << "local-handoff" << oldGeneration << pausedGeneration
            << v.inputVersion << "blocked-ms" << held.elapsed();
    QJsonObject delayed{{"action", "text"},
                        {"text", "BAD;"},
                        {"op", qint64(++v.sequence)},
                        {"epoch", qint64(v.epoch)},
                        {"inputVersion", qint64(oldGeneration)}};
    for (auto k : {"id", "track", "geometry"})
      delayed[k] = a[k];
    QVERIFY(v.peer->send(
        QJsonDocument(delayed).toJson(QJsonDocument::Compact).toStdString()));
    QVERIFY(accepted(v.sequence, false));
    QVERIFY(mark(a, "BAD", false));
    const bool afterRejections = needsClick();
    QVERIFY(afterRejections);
    QCOMPARE(v.fusion(), view == "fusion");
    QCOMPARE(v.sources.value(source), a);
    // Bypass the native Mac gesture filter in this test only. An old or
    // delayed surface can generate a new-version wheel before a selection.
    // Recheck the decoded fixture before every attempt, including the
    // positive control. Do not send to a generic foreground window.
    auto tryPointer = [&](QString action, int delta, bool horizontal, bool expected) {
      if (!visible(a, true) || v.suspended || v.inputVersion != pausedGeneration + 1 ||
          v.needsTarget() == expected)
        return false;
      const auto op = post(a, action, {{"x", .5}, {"y", .5}, {"delta", delta},
                                      {"horizontal", horizontal}});
      return accepted(op, expected) &&
             (expected || acks[op]["reason"] == "select-after-return");
    };
    auto tryShiftPair = [&](bool expected) {
      if (!visible(a, true) || v.suspended || v.inputVersion != pausedGeneration + 1 ||
          v.needsTarget() == expected)
        return false;
      // Always finish the pair, even if the first acknowledgement is wrong.
      // The host releases the old inputs if the version changes in between.
      auto sendShift = [&](bool down) {
        return post(a, "key", {{"vk", 16}, {"down", down}});
      };
      const auto press = sendShift(true);
      const bool pressed = accepted(press, expected);
      if (expected && pressed)
        QTest::qWait(200);
      if (v.suspended || v.inputVersion != pausedGeneration + 1)
        return false;
      const auto release = sendShift(false);
      const bool released = accepted(release, expected);
      qInfo() << "local-shift-pair" << press << release << "selected" << expected;
      return pressed && released && (expected ||
          (acks[press]["reason"] == "select-after-return" &&
           acks[release]["reason"] == "select-after-return"));
    };
    if (scroll) {
      qInfo() << "local-scroll-check" << v.inputVersion;
      QVERIFY(tryPointer("wheel", -120, false, false));
      QVERIFY(tryPointer("wheel", 120, true, false));
      QVERIFY(tryPointer("zoom", -120, false, false));
      QVERIFY(tryPointer("move", 0, false, false));
      if (v.fusion()) {
        const auto op = post(a, "followFocus");
        QVERIFY(accepted(op, false) && acks[op]["reason"] == "select-after-return");
      }
      if (keys)
        QVERIFY(tryShiftPair(false));
      QVERIFY(needsClick());
    }
    QVERIFY(click(a, true, "RET", 0));
    const bool cleared = !v.needsTarget() && !v.suspended;
    QVERIFY(cleared);
    qInfo() << "local-selection" << v.inputVersion << "requested" << returned
            << "after-rejection" << afterRejections << "cleared" << cleared;
    if (scroll) {
      QVERIFY(tryPointer("wheel", 120, false, true));
      QTest::qWait(250);
      QVERIFY(!v.suspended && !v.needsTarget() && v.sources.value(source) == a);
      qInfo() << "local-wheel-after-selection" << v.inputVersion;
      if (keys) {
        QVERIFY(tryShiftPair(true));
        QTest::qWait(200);
        QVERIFY(!v.suspended && !v.needsTarget() && v.sources.value(source) == a);
      }
    }
    v.disconnectHost();
    return;
  }
  if (which == "desktop" || which == "all") {
    auto a = v.sources.first();
    QVERIFY(click(a, true, "A0", 0));
    QVERIFY(click(a, true, "A1", 1000));
    QVERIFY(click(a, true, "A5", 5000));
    QVERIFY(shift(a));
    QTRY_COMPARE_WITH_TIMEOUT(v.displays.size(), 2, 6000);
    auto secondary = v.displays.at(v.displays.first() == mainDisplay ? 1 : 0);
    v.selectDisplay(secondary);
    QTRY_VERIFY_WITH_TIMEOUT(
        desktop() && v.sources.first().value("display") == secondary, 15000);
    auto b = v.sources.first();
    QVERIFY(mark(a, "BAD", false));
    QVERIFY(click(b, false, "B0", 0));
    QVERIFY(click(b, false, "B1", 1000));
    QVERIFY(click(b, false, "B5", 5000));
    v.selectDisplay(mainDisplay);
    QTRY_VERIFY_WITH_TIMEOUT(
        desktop() && v.sources.first().value("display") == mainDisplay, 15000);
    QVERIFY(mark(a, "BAD", false));
    QVERIFY(click(v.sources.first(), true, "RET", 0));
  }
  auto find = [&](QString name, QString display = {}) {
    for (auto row : std::as_const(v.sources))
      if (row["title"].toString().startsWith(name) &&
          (display.isEmpty() || row["display"].toString() == display))
        return row["id"].toInt();
    return 0;
  };
  auto choose = [&](int id, int target, quint64 *operation = nullptr) {
    const auto row = v.sources.value(id);
    if (!id || !ready(id) || !ready(target))
      return false;
    v.selectEntry({{"id", id}, {"app", row["app"]}});
    const auto op = v.activationOp;
    if (operation)
      *operation = op;
    if (!accepted(op) || acks[op]["target"].toInt() != target ||
        acks[op]["id"].toInt() != id || v.activationOp)
      return false;
    QTest::qWait(220);
    return v.status() == QStringLiteral("融合视图");
  };
  if (which != "desktop") {
    v.switchMode();
    QTRY_VERIFY_WITH_TIMEOUT(v.fusion() && !v.agents.contains(""), 15000);
  }
  if (which == "office-edits" || which == "office-check") {
    // Requires the separate, freshly generated six-file sample set. Never
    // type based on the foreground alone. An uncertain write ends the run.
    QCOMPARE(v.grants(), int(zeph::standard));
    QVERIFY(QRegularExpression("^[a-f0-9]{16}$").match(token).hasMatch());
    QCOMPARE(qEnvironmentVariable("ZP_TEST_OFFICE_SAMPLES"), token);
    QMap<QString, int> planned;
    auto prepared = [&] {
      planned.clear();
      for (const auto &sample : officeSamples::cases) {
        const int id = sample.id(v.sources, token);
        if (id && !planned.values().contains(id) && ready(id))
          planned.insert(sample.name, id);
      }
      return size_t(planned.size()) == std::size(officeSamples::cases);
    };
    const bool complete = QTest::qWaitFor(prepared, 18000);
    for (const auto &sample : officeSamples::cases) {
      int titles = 0, identities = 0;
      for (const auto &row : std::as_const(v.sources)) {
        titles += sample.title(row["title"].toString(), token);
        identities += sample.app(row["app"].toString());
      }
      qInfo().noquote() << "office-check" << sample.name << "titles" << titles
                        << "apps" << identities << "ready" << planned.contains(sample.name);
    }
    QVERIFY2(complete, "not all six sample windows are available, no edits sent");
    if (which == "office-check") {
      v.disconnectHost();
      return;
    }
    for (const auto &sample : officeSamples::cases) {
      const auto &name = sample.name;
      auto match = [&] { return sample.id(v.sources, token); };
      qInfo().noquote() << "office-select" << name;
      const int id = planned.value(name);
      QVERIFY(id && match() == id && ready(id));
      const auto row = v.sources.value(id);
      quint64 first = 0;
      QVERIFY(choose(id, id, &first));
      QCOMPARE(acks[first]["action"].toString(), QStringLiteral("activate"));
      const auto version = v.inputVersion;
      quint64 last = first;
      auto deliver = [&](QString kind, QJsonObject content) {
        const auto now = v.sources.value(id);
        if (match() != id || !v.connected() || !v.fusion() || !ready(id) ||
            v.inputVersion != version || now["app"] != row["app"] ||
            now["geometry"] != row["geometry"] || now["track"] != row["track"])
          return false;
        last = post(now, kind, content);
        return accepted(last) && acks[last]["id"].toInt() == id &&
               acks[last]["action"].toString() == kind;
      };
      auto key = [&](int vk, bool down) {
        return deliver("key", {{"vk", vk}, {"down", down}});
      };
      auto press = [&](int vk) { return key(vk, true) && key(vk, false); };
      auto ctrl = [&](int vk) {
        return key(17, true) && press(vk) && key(17, false);
      };
      if (name == "PPT") {
        QVERIFY(ctrl('M')); // New slide, retain the first slide and its title.
      } else {
        if (name != "Excel")
          QVERIFY(ctrl(35)); // End of the synthetic paragraph or source file.
        QVERIFY(deliver("text", {{"text", "ZP" + token + "OK"}}));
        if (name == "Excel")
          QVERIFY(press(13)); // Commit the preselected empty C5.
      }
      QTest::qWait(320);
      QVERIFY(ctrl('S'));
      QTest::qWait(660);
      qInfo().noquote() << "office-saved" << name << token << "id" << id
                        << "first" << first << "last" << last;
    }
    v.disconnectHost();
    return; // File contents are verified independently, outside the session.
  }
  if (which == "dock") {
    QCOMPARE(v.grants(), int(zeph::standard));
    auto probes = [&] {
      QList<int> ids;
      for (const auto &row : std::as_const(v.sources)) {
        int id = row["id"].toInt();
        if (ready(id) && row["title"] == title &&
            row["app"].toString().endsWith("\\desktop_probe.exe", Qt::CaseInsensitive))
          ids.append(id);
      }
      std::sort(ids.begin(), ids.end());
      return ids;
    };
    QTRY_COMPARE_WITH_TIMEOUT(probes().size(), 2, 30000);
    const auto ids = probes();
    const int first = ids[0], second = ids[1];
    const auto app = v.sources.value(first).value("app");
    QCOMPARE(v.sources[second].value("app"), app);
    QVERIFY(v.sources[first]["display"] != v.sources[second]["display"]);
    const auto sample = qEnvironmentVariable("ZP_TEST_DOCK_SAMPLES");
    if (!sample.isEmpty()) {
      QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(sample).hasMatch());
      int count = 0;
      // Only activate QA samples. Send no clicks or keys to office apps.
      for (const auto &p : {"ZPFolder", "ZPCode", "ZPWord", "ZPEdge", "ZPNote"}) {
        const QString prefix = QString(p) + sample;
        int id = find(prefix);
        if (!id || !QTest::qWaitFor([&] { return ready(id) || !v.connected(); }, 12000))
          continue;
        QVERIFY(v.connected());
        if (!ready(id) || !v.sources[id]["title"].toString().startsWith(prefix) ||
            v.sources[id]["restricted"].toBool() ||
            v.sources[id]["owner"].toInt())
          continue;
        QVERIFY(choose(id, id));
        qInfo() << "dock-sample" << p << "id" << id;
        ++count;
      }
      QVERIFY(count >= 2);
    }
    // Successful Windows activation does not prove that the matching
    // AppKit window became key. Wait for the actual surface to report
    // visible + key, and its same-title sibling to relinquish that state.
    const auto left = v.sources.value(first), right = v.sources.value(second);
    const auto leftTrack = left["track"].toInteger();
    const auto rightTrack = right["track"].toInteger();
    QVERIFY(leftTrack > 0 && rightTrack > 0 && leftTrack != rightTrack);
    QVERIFY((left["display"] == mainDisplay) != (right["display"] == mainDisplay));
    auto keySelected = [&](int id, quint64 op) {
      auto track = id == first ? leftTrack : rightTrack;
      auto sibling = id == first ? rightTrack : leftTrack;
      auto current = [&] {
        if (probes() != ids)
          return false;
        for (const auto &saved : {left, right}) {
          const auto row = v.sources.value(saved["id"].toInt());
          for (auto k : {"app", "track", "geometry", "epoch", "display"})
            if (row[k] != saved[k])
              return false;
        }
        return true;
      };
      auto selected = [&] {
        return v.interest.value(track, -1) == 3 &&
               v.interest.contains(sibling) && v.interest.value(sibling) != 3;
      };
      if (!QTest::qWaitFor([&] { return !current() || selected(); }, 3500) ||
          !current() || !selected()) {
        qInfo() << "dock-not-key" << id << v.interest.value(track, -1)
                << v.interest.value(sibling, -1);
        return false;
      }
      qInfo() << "dock-key" << id << "op" << op << "track" << track
              << "other" << sibling << "levels" << v.interest.value(track)
              << v.interest.value(sibling);
      return true;
    };
    quint64 initial = 0;
    QVERIFY(choose(first, first, &initial));
    QCOMPARE(probes(), ids);
    qInfo() << "dock-qualified" << first << second;
    qInfo() << "dock-primary" << (left["display"] == mainDisplay ? first : second);
    QVERIFY(keySelected(first, initial));
    // Keep real Dock selections distinct from the opt-in in-process menu test.
    // Never use a timeout to fall back to a programmatic activation.
    qInfo() << "dock-driver" << (dockFixture ? "appkit" : "operator");
    for (int target : {second, first}) {
      const auto after = acks.lastKey();
      qInfo() << "dock-select" << (target == first ? "1/2" : "2/2") << "id" << target;
      quint64 selectedOp = 0;
      auto picked = [&] {
        for (auto it = acks.upperBound(after); it != acks.end(); ++it)
          if ((*it)["action"] == "activate" && (*it)["id"].toInt() == target &&
              (*it)["target"].toInt() == target && (*it)["ok"].toBool()) {
            selectedOp = it.key();
            return true;
          }
        return false;
      };
      if (dockFixture) {
        auto row = v.sources.value(target);
        QJsonObject command{{"type", "fixtureDock"}, {"index", target == first ? 2 : 3}};
        for (auto key : {"id", "epoch", "title", "track"})
          command[key] = row[key];
        auto &instance = *v.agents.at(app.toString());
        v.write(instance, QJsonDocument(command).toJson(QJsonDocument::Compact));
      }
      QVERIFY(QTest::qWaitFor([&] { return !v.connected() || picked(); },
                              dockFixture ? 10000 : 150000));
      QVERIFY(v.connected() && picked());
      QCOMPARE(probes(), ids);
      QVERIFY(v.sources[target]["app"] == app);
      QVERIFY(keySelected(target, selectedOp));
      auto row = v.sources.value(target);
      QVERIFY(mark(row, row["display"].toString() == mainDisplay ? "A2" : "B2"));
      qInfo() << "dock-confirmed" << target;
    }
    v.disconnectHost();
    QTRY_VERIFY_WITH_TIMEOUT(v.agents.empty(), 10000);
    return;
  }
  if (which == "clicks") {
    // A signed fixture agent exercises the normal mouseDown/drag/up path.
    // Only click_probe.exe with this run's exact title may receive events.
    QCOMPARE(v.grants(), int(zeph::standard));
    auto fixture = [&](int id, const QString &suffix) {
      auto row = v.sources.value(id);
      return id && ready(id) && row["title"].toString() == title + suffix &&
             row["app"].toString().endsWith("\\click_probe.exe",
                                            Qt::CaseInsensitive);
    };
    QTRY_VERIFY_WITH_TIMEOUT(fixture(find(title + " click 0"), " click 0") &&
                                 fixture(find(title + " focus"), " focus"),
                             20000);
    const auto doc = find(title + " click 0"), other = find(title + " focus");
    const auto original = v.sources.value(doc);
    auto stable = [&] {
      const auto now = v.sources.value(doc);
      for (auto k : {"x", "y", "width", "height", "geometry", "track", "epoch"})
        if (now[k] != original[k])
          return false;
      return true;
    };
    auto gesture = [&](int id, QString suffix, QString target) {
      if (!fixture(id, suffix) || !stable() || v.suspended)
        return false;
      const auto row = v.sources.value(id);
      auto before = v.sequence;
      QJsonObject command{{"type", "fixturePointer"},
                          {"target", target},
                          {"inputVersion", int(v.inputVersion)}};
      for (auto k : {"id", "track", "geometry", "epoch", "title"})
        command[k] = row[k];
      auto &instance = *v.agents.at(row["app"].toString());
      v.write(instance, QJsonDocument(command).toJson(QJsonDocument::Compact));
      auto edges = [&] {
        QList<QJsonObject> result;
        for (auto it = acks.upperBound(before); it != acks.end(); ++it)
          if (it.value()["action"] == "down" || it.value()["action"] == "up")
            result.push_back(it.value());
        return result;
      };
      if (!QTest::qWaitFor([&] { return edges().size() >= 2 || !v.peer; },
                           6000))
        return false;
      QTest::qWait(400);
      const auto got = edges();
      if (got.size() != 2 || got[0]["action"] != "down" ||
          got[1]["action"] != "up" || !got[0]["gesture"].toInteger() ||
          got[0]["gesture"] != got[1]["gesture"])
        return false;
      for (const auto &ack : got)
        if (!ack["ok"].toBool() || ack["id"].toInt() != id ||
            ack["track"] != row["track"] ||
            ack["geometry"] != row["geometry"] || ack["button"].toInt(-1) != 0)
          return false;
      qInfo() << "click-probe" << target << "paired"
              << got[0]["gesture"].toInteger();
      return stable();
    };
    QVERIFY(choose(doc, doc));
    QVERIFY(fixture(doc, " click 0") && mark(original, "A2"));
    QTRY_VERIFY_WITH_TIMEOUT(fixture(doc, " typed"), 6000);
    QString suffix = " typed";
    // Only the agent may request this switch. Sending a focus request from
    // the test itself would mask a key window that never followed the dialog.
    auto followed = [&](quint64 after, int id) {
      for (auto it = acks.upperBound(after); it != acks.end(); ++it) {
        const auto &row = it.value();
        if (row["id"].toInt() == id && row["action"] == "followFocus" &&
            row["ok"].toBool())
          return true;
      }
      return false;
    };
    int index = 0;
    for (const auto &verb : {"cancel", "save", "discard"}) {
      if (index == 1) {
        QVERIFY(choose(other, other));
        QVERIFY(choose(doc, doc));
      }
      if (index == 2)
        QVERIFY(gesture(doc, suffix, "caption"));
      const auto beforeOpen = v.sequence;
      QVERIFY(gesture(doc, suffix, "tab"));
      QTRY_VERIFY_WITH_TIMEOUT(fixture(find(title + " prompt"), " prompt"),
                               12000);
      const auto modal = find(title + " prompt");
      QCOMPARE(v.sources.value(modal)["owner"].toInt(), doc);
      QTRY_VERIFY_WITH_TIMEOUT(v.sources.value(modal)["activeDialog"].toBool(),
                               4000);
      QVERIFY(!v.sources.value(doc)["activeDialog"].toBool());
      QTRY_VERIFY_WITH_TIMEOUT(followed(beforeOpen, modal), 4000);
      QVERIFY(accepted(post(v.sources.value(doc), "followFocus"), false));
      const auto beforeClose = v.sequence;
      QVERIFY(gesture(modal, " prompt", verb));
      suffix = " click " + QString::number(++index);
      QTRY_VERIFY_WITH_TIMEOUT(
          !v.sources.contains(modal) && fixture(doc, suffix), 6000);
      QTRY_VERIFY_WITH_TIMEOUT(followed(beforeClose, doc), 4000);
      QVERIFY(stable());
    }
    v.disconnectHost();
    QVERIFY(!v.peer && v.agents.empty());
    return;
  }
  if (nativeLoad || which == "browserload" || which == "browserclose") {
    QCOMPARE(v.grants(), int(zeph::standard));
    const auto prefix = "ZP-Load-" + token + "-";
    auto tag = [&](int n) { return prefix + QChar('A' + n) + "-"; };
    auto matching = [&](int n, int id) {
      auto row = v.sources.value(id);
      const auto name = row["title"].toString();
      return id && !row["owner"].toInt() &&
             (nativeLoad ? name == tag(n) + "Win32" : name.startsWith(tag(n)));
    };
    auto stopPage = [&](int n, int id) {
      if (!matching(n, id) || !ready(id))
        return false;
      if (!accepted(post(v.sources.value(id), "close")))
        return false;
      return QTest::qWaitFor([&] { return !v.sources.contains(id); }, 9000);
    };
    if (which == "browserclose") {
      QTest::qWait(6000);
      for (int n = 8; n >= 0; --n)
        if (auto id = find(tag(n))) {
          QTRY_VERIFY_WITH_TIMEOUT(ready(id), 12000);
          QVERIFY(stopPage(n, id));
        }
      v.disconnectHost();
      return;
    }
    QList<int> pages;
    QString app;
    for (int i = 0; i < 9; i++) {
      QTRY_VERIFY_WITH_TIMEOUT(find(tag(i)), 20000);
      auto id = find(tag(i));
      auto row = v.sources.value(id);
      QVERIFY(matching(i, id) && !pages.contains(id));
      if (!i) {
        app = row["app"].toString();
        QVERIFY(!app.isEmpty());
        v.focusApp(app);
      }
      QCOMPARE(row["app"].toString(), app);
      pages.append(id);
      qInfo() << "load-found" << i << id << row["width"].toInt()
              << row["height"].toInt();
    }
    auto sizeIs = [&](int id, int w, int h) {
      auto r = v.sources.value(id);
      return ready(id) && r["width"].toInt() == w && r["height"].toInt() == h;
    };
    auto setSize = [&](int i, int w, int h) {
      int id = pages.at(i);
      if (!matching(i, id) || !ready(id))
        return false;
      if (sizeIs(id, w, h))
        return true;
      auto before = v.sources.value(id);
      auto op = post(before, "resize", {{"width", w}, {"height", h}});
      if (!accepted(op)) {
        if (!op || !acks.contains(op) ||
            !QTest::qWaitFor(
                [&] {
                  return ready(id) &&
                         v.sources.value(id)["geometry"] != before["geometry"];
                },
                4500))
          return false;
        if (!sizeIs(id, w, h) &&
            (!matching(i, id) ||
             !accepted(post(v.sources.value(id), "resize",
                            {{"width", w}, {"height", h}}))))
          return false;
      }
      bool ok = QTest::qWaitFor([&] { return sizeIs(id, w, h); }, 10000);
      if (!ok)
        qInfo() << "load-size-failed" << i << id << v.status() << v.connected()
                << v.sources.value(id)["width"].toInt()
                << v.sources.value(id)["height"].toInt();
      return ok && matching(i, id);
    };
    const auto burst = qEnvironmentVariable("ZP_TEST_BURST");
    QVERIFY(burst.isEmpty() || burst == "1" || burst == "8" ||
            (nativeLoad && burst == "50"));
    if (!burst.isEmpty()) {
      const int rounds = burst == "50" ? 50 : 8;
      qInfo() << "load-burst-plan" << rounds;
      for (int i = 8; i >= 0; --i) {
        QVERIFY2(QTest::qWaitFor([&] { return !v.peer || ready(pages[i]); },
                                 25000) &&
                     ready(pages[i]),
                 qPrintable(v.status()));
        QVERIFY(setSize(i, 1362, 1041));
      }
      for (int n = 0; n < rounds; ++n) {
        v.switchMode();
        QVERIFY2(QTest::qWaitFor([&] { return !v.peer || desktop(); }, 13000) &&
                     desktop(),
                 qPrintable(v.status()));
        auto published = [&](int id) {
          return QString::number(id) + '/' +
                 QString::number(v.sources.value(id)["track"].toInteger());
        };
        QStringList tracks{published(v.sources.firstKey())};
        QElapsedTimer batch;
        batch.start();
        v.switchMode();
        QVERIFY2(QTest::qWaitFor(
                     [&] { return !v.peer || (v.fusion() && !!find(tag(0))); },
                     13000) &&
                     v.fusion() && !!find(tag(0)),
                 qPrintable(v.status()));
        v.focusApp(app);
        for (int k = 0; k < 9; ++k) {
          QVERIFY2(
              QTest::qWaitFor(
                  [&] { return !v.peer || sizeIs(find(tag(k)), 1362, 1041); },
                  12000) &&
                  v.peer,
              qPrintable(v.status()));
          pages[k] = find(tag(k));
          QVERIFY(matching(k, pages[k]));
          QCOMPARE(v.sources.value(pages[k])["app"].toString(), app);
          tracks.append(published(pages[k]));
        }
        qInfo() << "load-burst" << n << batch.elapsed();
        qInfo().noquote() << "load-tracks" << n << tracks.join(' ');
        QTest::qWait(750);
      }
    }
    for (int i = 8; i >= 0; --i) {
      QVERIFY2(QTest::qWaitFor([&] { return !v.peer || ready(pages.at(i)); },
                               25000) &&
                   ready(pages.at(i)),
               qPrintable(v.status()));
      QVERIFY(setSize(i, 944, 618));
    }
    auto stamp = [&] {
      return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    };
    for (int count : {9, 3, 1}) {
      while (pages.size() > count) {
        QVERIFY(stopPage(pages.size() - 1, pages.last()));
        pages.removeLast();
      }
      const int moving = qMin(count, 3);
      const int w = count == 1 ? 1920 : 944, h = count == 1 ? 1080 : 618;
      // Edge coalesces --window-position for successive --new-window
      // launches. Keep all animated canvases exposed using only the normal
      // resize and activation path. Fully covered tabs may stop their rAF.
      auto width = [&](int i) {
        return w + (i < moving ? 168 * (moving - i - 1) : 0);
      };
      auto height = [&](int i) {
        return h + (i < moving ? 104 * (moving - i - 1) : 0);
      };
      for (int i = 0; i < moving; ++i)
        QVERIFY(setSize(i, width(i), height(i)));
      qInfo() << "load-begin" << count << stamp();
      for (int j = 0; j < 5; ++j) {
        int n = j % moving;
        int id = pages[n];
        QTRY_VERIFY_WITH_TIMEOUT(ready(id), 15000);
        QVERIFY(matching(n, id));
        QElapsedTimer cycle;
        cycle.start();
        QVERIFY(choose(id, id));
        auto activated = cycle.elapsed();
        QVERIFY(setSize(n, width(n) + 56 + 8 * j, height(n) + 24));
        auto resized = cycle.elapsed();
        QVERIFY(setSize(n, width(n), height(n)));
        qInfo() << "load-cycle" << count << j << id << activated
                << resized - activated << cycle.elapsed() - resized;
      }
      for (int i = 0; i < pages.size(); ++i) {
        QVERIFY(matching(i, pages[i]));
        QVERIFY(sizeIs(pages[i], width(i), height(i)));
      }
      for (int i = 0; i < moving; ++i) {
        QVERIFY(matching(i, pages[i]));
        QVERIFY(choose(pages[i], pages[i]));
      }
      QTest::qWait(2400);
      QElapsedTimer duration;
      duration.start();
      int samples = 0;
      QMap<int, quint64> beginCount;
      for (auto id : pages)
        beginCount[id] =
            v.shown.value(v.sources.value(id)["track"].toInteger());
      QMap<qint64, QList<qint64>> times;
      v.layerProbe = [&](qint64 track, int) {
        times[track].append(duration.elapsed());
      };
      QEventLoop streamLoop;
      const auto connection =
          connect(&v, &Viewer::videoChanged, &streamLoop, [&] {
            auto series = v.video();
            QVariantList subset;
            for (auto value : series.value("rows").toList()) {
              auto r = value.toMap();
              int id = r.value("source").toInt();
              if (!pages.contains(id))
                continue;
              r.remove("label");
              r["index"] = pages.indexOf(id);
              subset << r;
            }
            if (subset.size() != count)
              return;
            series.remove("series");
            series["rows"] = subset;
            series["count"] = count;
            series["elapsedMs"] = duration.elapsed();
            qInfo().noquote()
                << "load-sample"
                << QString::fromUtf8(QJsonDocument::fromVariant(series).toJson(
                       QJsonDocument::Compact));
            ++samples;
          });
      qInfo() << "load-sampling" << count << stamp();
      QTimer::singleShot(30500, Qt::PreciseTimer, &streamLoop,
                         &QEventLoop::quit);
      streamLoop.exec();
      v.layerProbe = {};
      QVERIFY(v.connected() && duration.elapsed() >= 30000);
      disconnect(connection);
      auto elapsed = duration.elapsed();
      qInfo() << "load-stop" << count << elapsed << samples << stamp();
      QVERIFY(samples >= 20);
      for (int i = 0; i < pages.size(); ++i) {
        int id = pages[i];
        QVERIFY(matching(i, id) && sizeIs(id, width(i), height(i)));
        auto shown = v.shown.value(v.sources.value(id)["track"].toInteger());
        qInfo() << "load-count" << count << i << shown - beginCount[id];
        QVERIFY(shown >= beginCount[id]);
        if (i < moving) {
          auto stamps = times.value(v.sources.value(id)["track"].toInteger());
          QCOMPARE(quint64(stamps.size()), shown - beginCount[id]);
          qInfo().noquote()
              << "load-layer" << count << i
              << QString::fromUtf8(
                     QJsonDocument(QJsonArray::fromVariantList(
                                       QVariant::fromValue(stamps).toList()))
                         .toJson(QJsonDocument::Compact));
          QVERIFY(stamps.size() >= 20);
          QVERIFY(stamps.front() <= 2500 && elapsed - stamps.back() <= 2500);
        }
      }
    }
    QVERIFY(stopPage(0, pages.first()));
    v.disconnectHost();
    return;
  }
  if (which == "media") {
    QCOMPARE(v.grants(), int(zeph::standard));
    QTRY_VERIFY_WITH_TIMEOUT(ready(find(title, mainDisplay)), 18000);
    int id = find(title, mainDisplay);
    auto row = v.sources.value(id);
    auto app = row["app"].toString();
    QVERIFY(!app.isEmpty() && !row.value("owner").toInt());
    v.focusApp(app);
    QVERIFY(choose(id, id));
    QVERIFY(accepted(post(row, "resize", {{"width", 1920}, {"height", 1080}})));
    QTRY_VERIFY_WITH_TIMEOUT(ready(id) &&
                                 v.sources.value(id)["width"].toInt() == 1920 &&
                                 v.sources.value(id)["height"].toInt() == 1080,
                             15000);
    row = v.sources.value(id);
    auto track = row["track"].toInteger();
    auto stats = [&] {
      auto rows = v.video()["rows"].toList();
      for (auto &r : rows)
        if (r.toMap()["track"].toLongLong() == track)
          return r.toMap();
      return QVariantMap{};
    };
    v.updateInterest(row, 3);
    QTRY_VERIFY_WITH_TIMEOUT(
        stats().value("encoded").toInt() > 0 &&
            stats().value("decoded").toInt() > 0 &&
            !stats().value("encoder").toString().isEmpty() &&
            !stats().value("decoder").toString().isEmpty(),
        10000);
    QVERIFY(stats()["configured"].toBool());
    if (videoCodec == "vp8") {
      QCOMPARE(stats()["codec"].toString(), QString("video/VP8"));
    } else {
      QCOMPARE(stats()["codec"].toString(), QString("video/H264"));
      QCOMPARE(stats()["encoder"].toString(), QString("MediaFoundation"));
      QCOMPARE(stats()["decoder"].toString(), QString("VideoToolbox"));
      QCOMPARE(stats()["efficient"].toInt(), 1);
      QCOMPARE(stats()["decodePower"].toInt(), 1);
    }
    qInfo() << "media-configured" << stats().value("codec")
            << stats().value("encoder") << stats().value("decoder")
            << "rtp-size" << stats().value("width") << stats().value("height");
    QVERIFY(choose(id, id));
    QVERIFY(mark(row, "S"));
    QElapsedTimer good;
    good.start();
    QTRY_VERIFY_WITH_TIMEOUT(v.held.contains(track), 12000);
    qInfo() << "still-committed-ms" << good.elapsed();
    auto seq = v.held.value(track);
    QVERIFY(v.video()["controlMs"].toInt() >= 0);
    QVERIFY(!v.diagnostics().contains(token) &&
            !v.diagnostics().contains(v.endpoint));
    int expected = -1;
    QElapsedTimer timing;
    qint64 sample = 0, posted = 0, ackNs = 0;
    quint64 watch = 0;
    const bool polling = qEnvironmentVariableIntValue("ZP_TEST_POLLING") == 1;
    qInfo() << "measurement-loop" << (polling ? "qt-poll" : "events");
    QEventLoop events;
    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, &events, &QEventLoop::quit);
    auto receipt = connect(
        &v, &Viewer::operationFinished, &events, [&](const QJsonObject &ack) {
          if (watch && quint64(ack["op"].toInteger()) == watch)
            ackNs = timing.nsecsElapsed();
          if (ackNs && sample)
            events.quit();
        });
    v.dispatchProbe = [&](qint64 frame, int state) {
      if (expected >= 0 && frame == track && state == expected && !posted)
        posted = timing.nsecsElapsed();
    };
    v.layerProbe = [&](qint64 frame, int state) {
      if (expected >= 0 && frame == track && state == expected && !sample)
        sample = timing.nsecsElapsed();
      if (ackNs && sample)
        events.quit();
    };
    QVector<double> samples;
    for (int i = 0; i < 54; i++) {
      QVERIFY(v.connected() && ready(id));
      expected = (i + 1) % 2;
      sample = posted = ackNs = 0;
      timing.start();
      watch = post(row, "text", {{"text", "L;"}});
      // Keep the application's normal event pump running while the proxy
      // exchanges frame descriptors. The polling mode remains reproducible.
      if (!polling) {
        deadline.start(4200);
        events.exec();
        deadline.stop();
        QVERIFY(sample && ackNs);
      }
      QVERIFY(accepted(watch));
      QVERIFY(QTest::qWaitFor([&] { return sample != 0; }, 4200));
      auto delay = double(sample) / 1e6;
      if (i >= 4)
        samples.append(delay);
      qInfo() << "paint-sample" << i << "ms" << delay << "ack" << ackNs / 1e6
              << "toProxy" << posted / 1e6 << "proxy"
              << (sample - posted) / 1e6;
      QVERIFY(posted > 0 && ackNs > 0 && sample >= posted);
      if (i % 9 == 8) {
        auto s = stats();
        qInfo() << "paint-stages" << "input-capture"
                << s["inputToFrame"].toDouble() << "encode"
                << s["encodeMs"].toDouble() << "buffer"
                << s["bufferMs"].toDouble() << "decode"
                << s["decodeMs"].toDouble() << "lost" << s["lost"].toDouble()
                << "rtt" << s["rtt"].toDouble();
      }
      QVERIFY(!v.held.contains(track) || v.held[track] != seq);
      QTest::qWait(17 + i % 5);
    }
    v.layerProbe = {};
    v.dispatchProbe = {};
    disconnect(receipt);
    std::sort(samples.begin(), samples.end());
    qInfo() << "input-to-layer samples" << samples.size() << "p50"
            << samples[24] << "p95" << samples[47] << "p99" << samples[49];
    QTRY_VERIFY_WITH_TIMEOUT(v.held.contains(track), 12000);
    QVERIFY(v.held[track] > seq);
    v.localAction("minimize", id);
    QTRY_VERIFY_WITH_TIMEOUT(stats().value("interest", -1) == 0, 5500);
    auto prior = stats().value("captured").toLongLong();
    QTest::qWait(1400);
    QCOMPARE(stats().value("captured").toLongLong(), prior);
    QVERIFY(!v.held.contains(track));
    QElapsedTimer wake;
    wake.start();
    QVERIFY(!ready(id));
    auto beforeActivation = v.sequence;
    v.selectEntry({{"id", id}, {"app", row["app"].toString()}});
    auto oldTrack = track;
    QVERIFY(QTest::qWaitFor(
        [&] {
          return ready(id) &&
                 v.sources.value(id)["track"].toInteger() != oldTrack;
        },
        4000));
    track = v.sources.value(id)["track"].toInteger();
    QVERIFY(track > oldTrack && !v.held.contains(oldTrack));
    qInfo() << "reactivation-ms" << wake.elapsed() << "fresh-track" << oldTrack
            << track;
    auto reselected = [&] {
      for (auto it = acks.upperBound(beforeActivation); it != acks.end(); ++it)
        if ((*it)["action"] == "activate" && (*it)["ok"].toBool() &&
            (*it)["target"].toInt() == id)
          return true;
      return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(reselected() && !v.activationOp, 4500);
    qInfo() << "wake-activation-confirmed" << id;
    QTRY_VERIFY_WITH_TIMEOUT(v.held.contains(track), 12000);
    v.setPreference("quality", "economy");
    QTRY_VERIFY_WITH_TIMEOUT(
        v.video()["fps"].toInt() == 15 && !v.held.contains(track), 6000);
    // Keep the synthetic backlog outside all 50 latency measurements.
    // Use the new live track after resume, when no still overlay is held.
    if (qEnvironmentVariable("ZP_TEST_BACKLOG") == "1") {
      QVERIFY(v.peer && v.peer->localNetwork() && v.supportsDelay);
      QTRY_VERIFY_WITH_TIMEOUT(v.videoSeen.contains(track) &&
                                   stats().contains("delayReports"),
                               4000);
      QTest::qWait(220); // Past the 180 ms report cooldown.
      auto before = stats()["delayReports"].toULongLong();
      auto seqBefore = v.sequence;
      v.receivedVideo(track, 220);
      v.receivedVideo(track, 220);
      QCOMPARE(v.sequence, seqBefore + 1);
      QTRY_COMPARE_WITH_TIMEOUT(stats()["delayReports"].toULongLong(),
                                before + 1, 4500);
      qInfo() << "backlog-probe" << track << before << before + 1;
    }
    v.setPreference("quality", "office");
    QTRY_VERIFY_WITH_TIMEOUT(
        v.video()["fps"].toInt() == 30 && v.held.contains(track), 12000);
    QTRY_VERIFY_WITH_TIMEOUT(stats().value("configured").toBool() &&
                                 stats().value("decoded").toInt() > 0 &&
                                 stats().value("encoded").toInt() > 0,
                             5500);
    auto status = stats();
    status.remove("label");
    qInfo().noquote() << "video-record"
                      << QString::fromUtf8(
                             QJsonDocument::fromVariant(status).toJson(
                                 QJsonDocument::Compact));
    if (videoCodec != "vp8") {
      // Do not acknowledge a new hardware track. Real Host must replace
      // it with a VP8 track, even if a lossless still reached the client.
      auto previous = track;
      v.setPreference("codec", "vp8");
      auto refreshed = [&] {
        return v.sources.value(id)["track"].toInteger() > previous;
      };
      QTRY_VERIFY_WITH_TIMEOUT(refreshed() && ready(id), 8000);
      track = v.sources.value(id)["track"].toInteger();
      QTRY_VERIFY_WITH_TIMEOUT(stats().value("codec") == "video/VP8" &&
                                   stats().value("decoded").toInt() > 0,
                               7000);
      previous = track;
      v.simulateNoDecoder = true;
      v.setPreference("codec", "avc");
      QTRY_VERIFY_WITH_TIMEOUT(
          refreshed() && v.sources.value(id)["avc"].toBool(), 6500);
      previous = v.sources.value(id)["track"].toInteger();
      QTRY_VERIFY_WITH_TIMEOUT(
          refreshed() && !v.sources.value(id)["avc"].toBool(), 10000);
      v.simulateNoDecoder = false;
      track = v.sources.value(id)["track"].toInteger();
      QTRY_VERIFY_WITH_TIMEOUT(ready(id) &&
                                   stats().value("codec") == "video/VP8" &&
                                   stats().value("fallback").toBool() &&
                                   stats().value("decoded").toInt() > 0,
                               9000);
      qInfo() << "hardware-recovery" << previous << track
              << stats().value("decoder");
    }
    v.disconnectHost();
    QVERIFY(v.video().isEmpty() && !v.detail && v.held.isEmpty());
    return;
  }
  if (which == "cycles") {
    QCOMPARE(v.grants(), int(zeph::standard));
    QSet<qint64> delivered;
    auto baseEpoch = v.epoch;
    QElapsedTimer clock, turn;
    clock.start();
    int identity = 0;
    for (int round = 1; round <= 50; round++) {
      turn.start();
      if (round > 1)
        v.switchMode();
      QTRY_VERIFY_WITH_TIMEOUT(v.fusion() && ready(find(title, mainDisplay)),
                               18000);
      auto id = find(title, mainDisplay);
      auto row = v.sources.value(id);
      auto track = row["track"].toInteger();
      QVERIFY(track > 0 && !delivered.contains(track));
      delivered.insert(track);
      QCOMPARE(v.epoch, baseEpoch + 2 * (round - 1));
      if (round == 1) {
        identity = id;
        QVERIFY(choose(id, id));
        // A remains buffered, without a terminator, in the Windows test
        // window across mode switches. Only the final "2;" may finish it.
        QVERIFY(accepted(post(row, "text", {{"text", "A"}})));
      }
      QCOMPARE(id, identity);
      if (round == 50) {
        QVERIFY(choose(id, id));
        QVERIFY(mark(row, "2"));
      }
      auto fusionMs = turn.elapsed();
      v.switchMode();
      QTRY_VERIFY_WITH_TIMEOUT(desktop(), 18000);
      auto displayTrack = v.sources.first()["track"].toInteger();
      QVERIFY(displayTrack > 0 && !delivered.contains(displayTrack));
      delivered.insert(displayTrack);
      QCOMPARE(v.epoch, baseEpoch + 2 * (round - 1) + 1);
      QVERIFY(!v.agents.contains(row["app"].toString()));
      qInfo() << "round-trip" << round << "fusion-ms" << fusionMs
              << "desktop-ms" << turn.elapsed() - fusionMs << "tracks"
              << delivered.size() << "elapsed-ms" << clock.elapsed();
    }
    QCOMPARE(delivered.size(), 100);
    v.disconnectHost();
    QVERIFY(!v.peer && v.sources.isEmpty() && v.agents.empty());
    return;
  }
  if (which.startsWith("layout")) {
    QCOMPARE(v.grants(), 65551);
    QTRY_VERIFY_WITH_TIMEOUT(ready(find(title, mainDisplay)), 20000);
    QString secondary;
    for (auto monitor : v.monitors()) {
      auto display = monitor.toMap();
      if (display["virtualScreen"].toBool()) {
        QVERIFY(!display["primary"].toBool());
        QVERIFY(secondary.isEmpty());
        secondary = display["display"].toString();
      }
    }
    QVERIFY(!secondary.isEmpty());
    const auto a = find(title, mainDisplay), b = find(title, secondary);
    QVERIFY(a && b && a != b);
    if (which == "layout-group" &&
        qEnvironmentVariable("ZP_TEST_RECOVER_PREVIOUS_MAX") == "1") {
      auto warm = v.sources.value(a);
      QVERIFY(warm["app"].toString().endsWith("\\desktop_probe.exe",
                                               Qt::CaseInsensitive));
      QCOMPARE(warm["title"].toString(), title);
      QCOMPARE(warm["width"].toInt(), 2560);
      QCOMPARE(warm["dpi"].toInt(), 96);
      QVERIFY(!warm["migrated"].toBool());
      qInfo() << "prior-host-recovery-maximized" << warm["width"].toInt();
      QVERIFY(choose(a, a));
      QVERIFY(accepted(post(warm, "maximize")));
      QTRY_VERIFY_WITH_TIMEOUT(ready(a) && v.sources.value(a)["width"].toInt() == 546,
                               10000);
      qInfo() << "prior-host-recovery-normal" << v.sources.value(a)["width"].toInt();
    }
    const auto original = v.sources.value(a);
    QVERIFY(!v.moveToDisplay(a, mainDisplay));
    QVERIFY(
        accepted(post(original, "layout", {{"display", mainDisplay}}), false));
    auto migrated = [&] {
      auto now = v.sources.value(a);
      return ready(a) && now["display"] == secondary &&
             now["migrated"].toBool() && now["dpi"].toInt() == 144 &&
             now["geometry"] != original["geometry"] &&
             v.layoutDisplay() == secondary;
    };
    v.prefs["restoreDelay"] = which == "layout-drop" ? 4
                              : which == "layout-start" ? 25 : 30;
    if (which == "layout") {
      // Drive a single policy tick against the dedicated fixture only. Never
      // leave automatic migration enabled on a machine with other live apps.
      for (auto it = v.sources.cbegin(); it != v.sources.cend(); ++it)
        if (it.key() != a && it.value()["app"] != original["app"])
          v.settings.setValue(
              v.appKey(it.value()["app"].toString()) + "/skipHD", true);
      QCOMPARE(v.nextMovable(secondary), a);
      v.plannedDisplay = secondary;
      v.layoutDue = QDeadlineTimer(0);
      v.autoLayout();
      v.plannedDisplay.clear();
      auto operation = v.layoutOp;
      QVERIFY(operation);
      QVERIFY(accepted(operation));
      qInfo() << "auto-layout-fixture" << a;
    } else {
      QVERIFY(accepted(v.moveToDisplay(a, secondary)));
    }
    QTRY_VERIFY_WITH_TIMEOUT(migrated(), 17000);
    auto after = v.sources.value(a);
    QVERIFY(!v.sources.value(b)["migrated"].toBool());
    qInfo() << "layout-move" << original["width"].toInt()
            << original["height"].toInt() << after["width"].toInt()
            << after["height"].toInt() << "dpi" << after["dpi"].toInt();
    QVERIFY(mark(original, "BAD", false));
    QVERIFY(click(after, true, "A2", 0));
    if (which == "layout-group") {
      checkLayoutGroup(v, a, b, original, secondary, acks);
      v.disconnectHost();
      return;
    }
    if (which == "layout-drop" || which == "layout-start" || which == "layout-return") {
      const auto device = v.deviceKey();
      const auto key = v.peerKey;
      const auto receipt = v.trustSince;
      if (reapprove) {
        QVERIFY(!v.persistentKey && !v.trusted() && !v.quickPair &&
                !v.trustScope && !receipt && !key.isEmpty());
        qInfo() << "layout-single-use hd";
      } else if (which == "layout-return") {
        QVERIFY(v.trusted() && !v.quickPair);
        QCOMPARE(v.trustScope, zeph::standard);
      }
      const auto transitions = qEnvironmentVariable("ZP_TEST_DESKTOP_SWITCH");
      if (which == "layout-return" && !transitions.isEmpty()) {
        QDir dir(transitions);
        QVERIFY(dir.exists() && dir.isAbsolute());
        const auto resume = dir.filePath("resume-hd");
        QVERIFY(!QFile::exists(resume));
        QVERIFY(!v.desktopWaitOffered && !v.canResumeDesktop());
        qInfo() << "await-desktop-switch hd";
        QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 150000);
        QVERIFY2(v.status().contains("本机确认"), qPrintable(v.status()));
        QVERIFY(!v.rights && !v.epoch && !v.confirmedPair && v.sources.isEmpty() &&
                !v.desktopPause && !v.canResumeDesktop() && !v.peer && !v.detail &&
                v.agents.empty() && v.broker.clients().isEmpty() &&
                v.startup().contains("desktopUnavailable") &&
                !v.startup().contains("desktopWait"));
        qInfo() << "desktop-switch-closed hd";
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(resume), 150000);
      } else {
        qInfo() << "layout-test abrupt transport loss";
        // Simulate a link loss by omitting the application goodbye.
        // Keep DataPort alive until its still/audio/file readers release it.
        v.confirmedPair = false;
        v.disconnectHost();
      }
      QVERIFY(!v.peer && !v.detail && v.agents.empty());
      if (which == "layout-return") {
        QElapsedTimer wait;
        wait.start();
        acks.clear();
        const auto observer = qScopeGuard([&] {
          v.disconnectHost();
          if (!reapprove)
            v.observeDevices(false);
        });
        if (reapprove) {
          // Pin the original host, but use another ephemeral viewer key.
          // Both comparisons and a new Windows decision are required.
          paired = false;
          qInfo() << "layout-return reapprove";
          v.loadConnection(addr, key, false, "standard", true);
          QVERIFY(v.busy());
          QTRY_VERIFY_WITH_TIMEOUT(paired || !v.busy(), 15000);
          QVERIFY2(paired && v.peerKey == key, qPrintable(v.status()));
          QTRY_VERIFY_WITH_TIMEOUT(v.connected() || !v.busy(), 105000);
          QVERIFY2(v.connected() && v.fusion(), qPrintable(v.status()));
          QVERIFY(!v.persistentKey && !v.trusted() && !v.quickPair &&
                  !v.trustScope && !v.trustSince && v.peerKey == key);
          qInfo() << "layout-single-use standard";
        } else {
          v.presence[device].expires = QDeadlineTimer(0);
          v.observeDevices(true);
          QTRY_VERIFY_WITH_TIMEOUT(!v.liveEndpoint(device).isEmpty(), 8000);
          qInfo() << "layout-return signed-beacon" << wait.elapsed();
          v.connectDevice(device, false, "standard", false);
          QVERIFY(v.busy());
          QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || v.connected() || v.checkCodes(), 15000);
          QVERIFY2(v.connected() && v.quickPair && v.fusion(), qPrintable(v.status()));
          QVERIFY(v.trusted() && v.trustSince == receipt && v.peerKey == key);
        }
        QCOMPARE(v.rights, zeph::standard);
        QTRY_VERIFY_WITH_TIMEOUT(ready(find(title, mainDisplay)), 12000);
        const auto returned = find(title, mainDisplay);
        const auto row = v.sources.value(returned);
        for (auto property : {"x", "y", "width", "height", "display", "dpi"})
          QCOMPARE(row[property], original[property]);
        QVERIFY(!row["migrated"].toBool() && v.layoutDisplay().isEmpty());
        if (!transitions.isEmpty())
          qInfo() << "desktop-switch-restored standard" << v.grants()
                  << "dpi" << row["dpi"].toInt();
        QVERIFY(!v.moveToDisplay(returned, secondary));
        QVERIFY(accepted(post(row, "layout", {{"display", secondary}}), false));
        QVERIFY(click(row, true, "RET", 0));
        qInfo() << "layout-return restored-before-share" << wait.elapsed();
        QVERIFY(wait.elapsed() < (reapprove ? 140000 : 30000));
      }
      return;
    }
    if (which == "layout-crash") {
      qInfo() << "READY FOR HOST CRASH TEST";
      QTRY_VERIFY_WITH_TIMEOUT(!v.peer, 75000);
      return;
    }
    QVERIFY(v.panelExcluded());
    auto epoch = v.epoch;
    v.showDesktop(mainDisplay, true, false);
    auto mainFeed = [&] {
      for (auto row : std::as_const(v.sources))
        if (row["app"].toString().isEmpty() && row["display"] == mainDisplay)
          return row;
      return QJsonObject{};
    };
    QTRY_VERIFY_WITH_TIMEOUT(v.preview() && !mainFeed().isEmpty(), 10000);
    v.timer.stop();
    QElapsedTimer watch;
    watch.start();
    bool unobstructed = false;
    while (v.peer && watch.elapsed() < 12000 && !unobstructed) {
      for (auto &f : v.peer->frames()) {
        if (f.track == quint64(mainFeed()["track"].toInteger()) &&
            f.width == 2560 && f.height == 1440) {
          int matches = 0;
          for (int y : panelSample::rows)
            for (int dx : panelSample::offsets) {
              const auto *p = &f.bgra[4 * (y * f.width + f.width / 2 + dx)];
              if (p[0] > 145 && p[1] < 90 && p[2] > 145)
                ++matches;
            }
          unobstructed = matches >= 15;
          qInfo() << "layout-swatch" << matches << "/ 16";
        }
        v.frame(std::move(f));
      }
      if (!unobstructed) {
        v.tick();
        QTest::qWait(13);
      }
    }
    v.timer.start();
    QVERIFY(unobstructed);
    QVERIFY(accepted(
        post(mainFeed(), "down", {{"x", (1280. + panelSample::target) / 2560.},
                                  {"y", panelSample::targetY / 1440.}}),
        false));
    QVERIFY(migrated());
    v.hidePreview();
    QTRY_VERIFY_WITH_TIMEOUT(!v.preview() && !v.agents.contains(""), 9000);
    QCOMPARE(v.epoch, epoch);
    QVERIFY(migrated());
    QVERIFY(click(v.sources.value(a), true, "P", 0));
    QTRY_VERIFY_WITH_TIMEOUT(ready(find(title + " modal", secondary)), 16000);
    auto c = find(title + " modal", secondary);
    QVERIFY(c != a && c != b && v.sources.value(c)["migrated"].toBool());
    QCOMPARE(v.sources.value(c)["owner"].toInt(), a);
    QVERIFY(choose(a, c));
    QVERIFY(mark(v.sources.value(c), "C1"));
    QVERIFY(mark(v.sources.value(c), "D"));
    QTRY_VERIFY_WITH_TIMEOUT(!v.sources.contains(c), 9000);
    auto restored = [&] {
      auto now = v.sources.value(a);
      for (auto property : {"x", "y", "width", "height", "display", "dpi"})
        if (now[property] != original[property])
          return false;
      return ready(a) && !now["migrated"].toBool() &&
             v.layoutDisplay().isEmpty();
    };
    QVERIFY(accepted(v.moveToDisplay(a, {})));
    QTRY_VERIFY_WITH_TIMEOUT(restored(), 17000);
    QVERIFY(click(v.sources.value(a), true, "RET", 0));
    QVERIFY(accepted(v.moveToDisplay(a, secondary)));
    QTRY_VERIFY_WITH_TIMEOUT(migrated(), 17000);
    v.prefs["keepLayout"] = false;
    v.switchMode();
    QTRY_VERIFY_WITH_TIMEOUT(desktop() && v.layoutDisplay().isEmpty(), 16000);
    v.switchMode();
    QTRY_VERIFY_WITH_TIMEOUT(v.fusion() && restored(), 20000);
    QVERIFY(accepted(v.moveToDisplay(a, secondary)));
    QTRY_VERIFY_WITH_TIMEOUT(migrated(), 17000);
    qInfo() << "layout-verified restored mode-exit and per-app";
    v.disconnectHost();
    return;
  }
  if (which == "views") {
    QTRY_VERIFY_WITH_TIMEOUT(ready(find(title, mainDisplay)), 20000);
    const int a = find(title, mainDisplay);
    auto original = v.sources.value(a);
    QVERIFY(choose(a, a));
    QVERIFY(mark(original, "A2"));
    QVERIFY(shift(original));
    const auto oldEpoch = v.epoch;
    const auto oldVersion = v.inputVersion;
    v.showDesktop(mainDisplay, true, true);
    auto both = [&] {
      int count = 0;
      for (const auto &row : std::as_const(v.sources))
        if (row["app"].toString().isEmpty() && ready(row["id"].toInt()))
          ++count;
      return count == 2;
    };
    QTRY_VERIFY_WITH_TIMEOUT(v.preview() && v.allScreens() && both(), 24000);
    QVERIFY(v.fusion() && ready(a));
    QCOMPARE(v.epoch, oldEpoch);
    QVERIFY(v.inputVersion != oldVersion);
    QVERIFY(mark(original, "BAD", false));
    qInfo() << "preview-two-screens-same-session";
    v.hidePreview();
    QTRY_VERIFY_WITH_TIMEOUT(!v.preview() && !v.agents.contains(""), 10000);
    QCOMPARE(v.epoch, oldEpoch);
    QCOMPARE(original, v.sources.value(a));
    const int w = original["width"].toInt(), h = original["height"].toInt();
    auto resized = [&](int dw, int dh) {
      auto before = v.sources.value(a);
      if (!accepted(
              post(before, "resize", {{"width", w + dw}, {"height", h + dh}})))
        return false;
      return QTest::qWaitFor(
          [&] {
            const auto now = v.sources.value(a);
            return ready(a) && now["geometry"] != before["geometry"] &&
                   now["width"].toInt() == w + dw &&
                   now["height"].toInt() == h + dh &&
                   now["x"] == original["x"] && now["y"] == original["y"];
          },
          17000);
    };
    QVERIFY(resized(140, 50));
    QVERIFY(mark(original, "BAD", false));
    QVERIFY(resized(-40, 64));
    QVERIFY(resized(0, 0));
    qInfo() << "true-resize-position-preserved";
    QVERIFY(choose(a, a));
    auto final = v.sources.value(a);
    QVERIFY(accepted(post(final, "resize", {{"width", 16000}, {"height", 12}}),
                     false));
    QVERIFY(mark(final, "A3"));
    QVERIFY(mark(final, "K"));
    QTest::qWait(180);
    QVERIFY(accepted(post(final, "close")));
    QTRY_VERIFY_WITH_TIMEOUT(
        v.sources.value(a)["title"].toString().endsWith("saved"), 5000);
    QVERIFY(accepted(post(final, "close"), false));
    QTest::qWait(1650);
    QVERIFY(accepted(post(final, "close")));
    QTRY_VERIFY_WITH_TIMEOUT(!v.sources.contains(a), 6000);
    QVERIFY(mark(final, "BAD", false));
    qInfo() << "close-veto-then-retry";
    v.showDesktop(mainDisplay, false, true);
    QTRY_VERIFY_WITH_TIMEOUT(!v.fusion() && v.allScreens() && both(), 24000);
    QVERIFY(v.epoch != oldEpoch);
    v.selectDisplay(mainDisplay);
    QTRY_VERIFY_WITH_TIMEOUT(desktop(), 15000);
  }
  if (which == "focus" || which == "all" || which == "recover" ||
      which == "drop" || which == "stop") {
    QTRY_VERIFY_WITH_TIMEOUT(ready(find(title, mainDisplay)), 20000);
    int a = find(title, mainDisplay);
    const auto rowA = v.sources.value(a);
    auto app = rowA["app"].toString();
    QVERIFY(app.endsWith("desktop_probe.exe"));
    qInfo() << "A" << a << rowA["dpi"].toInt();
    QVERIFY(choose(a, a));
    QVERIFY(mark(rowA, "A2"));
    if (which == "drop") {
      qInfo() << "READY FOR HOST LOSS";
      QElapsedTimer duration;
      duration.start();
      QVERIFY(QTest::qWaitFor([&] { return !v.peer; }, 65000));
      qInfo() << "host-loss-observed-ms" << duration.elapsed();
      QVERIFY(v.agents.empty() && v.sources.isEmpty() && v.entries().isEmpty());
      QVERIFY(!v.connected() && !v.fusion() && !v.activationOp);
      QVERIFY(!post(rowA, "activate"));
      return;
    }
    if (which == "stop") {
      QVERIFY(shift(rowA));
      qInfo() << "WAITING FOR LOCAL STOP";
      QTRY_VERIFY_WITH_TIMEOUT(!v.peer, 60000);
      QVERIFY(v.agents.empty());
      QVERIFY(v.sources.isEmpty());
      return;
    }
    if (which == "recover" || which == "all") {
      QVERIFY(shift(rowA));
      auto &p = v.agents.at(app)->process;
      auto pid = p.processId();
      p.kill();
      QVERIFY(p.waitForFinished(4000));
      QTest::qWait(500);
      QVERIFY(mark(rowA, "BAD", false));
      v.selectEntry({{"id", a}, {"app", app}});
      QTRY_VERIFY_WITH_TIMEOUT(
          ready(a) && !v.activationOp && v.pendingActivation.isEmpty(), 12000);
      QVERIFY(v.agents.at(app)->process.processId() != pid);
      QVERIFY(mark(rowA, "REC"));
    }
    if (which == "focus" || which == "all") {
      auto screens = v.displays;
      screens.removeAll(mainDisplay);
      QCOMPARE(screens.size(), 1);
      auto other = screens.first();
      QTRY_VERIFY_WITH_TIMEOUT(ready(find(title, other)), 15000);
      int b = find(title, other);
      auto rowB = v.sources.value(b);
      QCOMPARE(rowB["app"], rowA["app"]);
      QCOMPARE(rowB["title"], rowA["title"]);
      qInfo() << "B" << b << rowB["dpi"].toInt();
      QVERIFY(choose(b, b));
      QVERIFY(mark(rowB, "B2"));
      QVERIFY(choose(a, a));
      QVERIFY(mark(rowA, "A3"));
      QVERIFY(mark(rowA, "F"));
      QTest::qWait(500);
      QVERIFY(mark(rowA, "BAD", false));
      QVERIFY(choose(b, b));
      QVERIFY(mark(rowB, "B3"));
      QVERIFY(choose(a, a));
      QVERIFY(mark(rowA, "P"));
      QTRY_VERIFY_WITH_TIMEOUT(ready(find(title + " modal")), 12000);
      int modal = find(title + " modal");
      auto dialog = v.sources.value(modal);
      QCOMPARE(dialog["owner"].toInt(), a);
      QVERIFY(choose(a, modal));
      QVERIFY(mark(rowA, "BAD", false));
      QVERIFY(mark(dialog, "C1"));
      QVERIFY(mark(dialog, "D"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.sources.contains(modal), 6000);
      QVERIFY(mark(dialog, "BAD", false));
      QVERIFY(choose(a, a));
      QVERIFY(mark(rowA, "M"));
      QTRY_VERIFY_WITH_TIMEOUT(
          ready(a) && v.sources.value(a)["display"] == other, 15000);
      auto moved = v.sources.value(a);
      qInfo() << "moved" << a << moved["dpi"].toInt();
      QVERIFY(mark(rowA, "BAD", false));
      QVERIFY(choose(a, a));
      QVERIFY(mark(moved, "R"));
      QTRY_VERIFY_WITH_TIMEOUT(
          ready(a) && v.sources.value(a)["display"] == mainDisplay, 15000);
      for (auto k : {"x", "y", "width", "height", "dpi"})
        QCOMPARE(v.sources.value(a).value(k), rowA.value(k));
      QVERIFY(choose(b, b));
      QVERIFY(mark(rowB, "X"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.sources.contains(b), 6000);
      QVERIFY(mark(rowB, "BAD", false));
      QVERIFY(choose(a, a));
      QVERIFY(mark(v.sources.value(a), "END"));
    }
  }
  if (which == "edge") {
    auto name = "ZP-" + token + "-";
    QTRY_VERIFY_WITH_TIMEOUT(ready(find(name + "A")) && ready(find(name + "B")),
                             25000);
    int a = find(name + "A"), b = find(name + "B");
    QVERIFY(a != b);
    QCOMPARE(v.sources.value(a).value("app"), v.sources.value(b).value("app"));
    for (int i = 0; i < 6; ++i) {
      int id = i % 2 ? b : a;
      QVERIFY(choose(id, id));
      QString marker = QString::number(i);
      QVERIFY(accepted(post(v.sources.value(id), "text", {{"text", marker}})));
      const auto expected =
          name + (i % 2 ? "B" : "A") + "-" +
          (i % 2 ? QString("135") : QString("024")).left(i / 2 + 1);
      QTRY_COMPARE_WITH_TIMEOUT(find(expected), id, 5000);
      qInfo() << "verified-edge" << id << expected;
    }
    for (int id : {a, b}) {
      QVERIFY(accepted(post(v.sources.value(id), "close")));
      QTRY_VERIFY_WITH_TIMEOUT(!v.sources.contains(id), 8000);
    }
  }
  v.disconnectHost();
  QVERIFY(v.agents.empty());
  QVERIFY(v.sources.isEmpty());
}
#include "LayoutTests.h"
#include "AgentInputTests.h"
#include "FramePipeTests.h"
#include "PairTests.h"
#include "TrustedSessionTests.h"
#include "LiveDevicePage.h"
#include "AccountViewerFixture.h"
#include "LiveAccountFixture.h"
#include "LiveAgentHandoff.h"
#include "LivePinnedFiles.h"
#include "TransferTests.h"
#include "WorkspaceTests.h"
QTEST_MAIN(ViewerTests)
#include "ViewerTests.moc"
