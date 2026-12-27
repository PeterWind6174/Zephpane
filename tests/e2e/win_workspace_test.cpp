#include "WorkspaceNavChecks.h"
#include "quick-workspace.h"
#include "quick-tray.h"
#include "sharing-style.h"
#include "session-recovery.h"
#include "managed-session.h"
#include <QUuid>
#include "start-menu.h"
#include "service.h"
#include "trust-store.h"
#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QRegularExpression>
#include <QScreen>
#include <QTemporaryDir>
#include <iostream>
#include <thread>
#include <winrt/base.h>
#include "AccountHostFixture.h"
#include "lan-presence.h"

using namespace std::chrono_literals;
using Stage = Workspace::Stage;
namespace {
const std::wstring toolPath = LR"(c:\fixture\tool.exe)";
const std::wstring framedPath = LR"(c:\fixture\frame.exe)";
ScopeCatalog syntheticApps(const HostOptions &) {
  return {{L"tool", L"测试工具", toolPath, true, false, false},
          {L"calc", L"Calculator", framedPath, true, true, false},
          {L"offline", L"Offline app", {}, false, false, false},
          {L"folder", L"Folder", LR"(c:\fixture\explorer.exe)", true, false,
           true, L"legacy"},
          {L"legacy", L"Earlier entry", {}, false, false, true}};
}
} // namespace

struct Form {
  QQuickWindow *w;
  QQuickItem *item(const QString &key) const {
    auto find = [&](auto &&self, QQuickItem *node) -> QQuickItem * {
      if (node->objectName() == key)
        return node;
      for (auto *child : node->childItems())
        if (auto *result = self(self, child))
          return result;
      return nullptr;
    };
    return find(find, w->contentItem());
  }
  void settle() const {
    // Visibility changes synchronously. A modal's position and layout
    // settle on the following offscreen frame.
    QSignalSpy presented(w, &QQuickWindow::frameSwapped);
    w->update();
    QTRY_VERIFY_WITH_TIMEOUT(!presented.isEmpty(), 1800);
  }
  void click(const QString &id, const QString &row = {}) const {
    settle();
    QTRY_VERIFY(item(id) && item(id)->isVisible() && item(id)->isEnabled());
    auto *button = item(id);
    auto *sender = row.isEmpty() ? button : item(row);
    QVERIFY(sender);
    QSignalSpy fired(sender, row.isEmpty() ? SIGNAL(clicked()) : SIGNAL(activated()));
    QVERIFY(fired.isValid());
    QVERIFY(button->width() > 1 && button->height() > 1);
    auto p = button->mapToScene(button->boundingRect().center()).toPoint();
    QVERIFY(p.x() >= 0 && p.x() < w->width() && p.y() >= 0 &&
            p.y() < w->height());
    QTest::mouseClick(w, Qt::LeftButton, {}, p);
    QCOMPARE(fired.count(), 1);
  }
};

class HostWorkspaceTest final : public QObject {
  Q_OBJECT
private Q_SLOTS:
  void initTestCase() {
    if (!nativeHoverRun())
      QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
    winrt::init_apartment(winrt::apartment_type::single_threaded);
  }
  void cleanupTestCase() { winrt::uninit_apartment(); }
  void initialBounds() {
    auto bounds = [](QRect work) {
      return HostWorkspaceModel::initialBounds(work, {1036, 706}, {812, 555});
    };
    QCOMPARE(bounds({0, 0, 2560, 1392}), QRect(762, 343, 1036, 706));
    QCOMPARE(bounds({-960, 40, 960, 640}), QRect(-944, 76, 928, 576));
    QCOMPARE(bounds({48, -900, 848, 593}), QRect(64, -864, 816, 555));
    QCOMPARE(bounds({0, 0, 800, 512}), QRect(0, 36, 812, 555));
  }
  void crashPolicy() {
    QVERIFY(SessionRecovery::crash(EXCEPTION_ACCESS_VIOLATION));
    QVERIFY(SessionRecovery::crash(EXCEPTION_STACK_OVERFLOW));
    QVERIFY(SessionRecovery::crash(0xe06d7363u));
    for (DWORD code : {0u, 1u, 2u, 259u, 0xc000013au, 0xffffffffu})
      QVERIFY(!SessionRecovery::crash(code));
    QCOMPARE(SessionRecovery::monitor(L"0", L"bad", L"-"), 2);
    QCOMPARE(SessionRecovery::readExit(L"3221225477"), DWORD(EXCEPTION_ACCESS_VIOLATION));
    QCOMPARE(SessionRecovery::readExit(std::to_wstring(0xe06d7363u).c_str()),
             DWORD(0xe06d7363u));
    for (const auto *arg : {L"-1", L"0", L"03221225477", L" 221225477",
                            L"7516192773", L"3221225477x", L"4294967295",
                            L"0000000000", L"0xc0000005"})
      QCOMPARE(SessionRecovery::readExit(arg), DWORD(0));
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    HostWorkspaceModel model(home, {});
    QSignalSpy changed(&model, &HostWorkspaceModel::recoveryChanged);
    QVERIFY(!home.prefs.recoverCrash);
    QVERIFY(model.setPreference("recoverCrash", true));
    QVERIFY(HostOptions::load(home.state).recoverCrash);
    QCOMPARE(model.recoveryStatus(), QString("idle"));
    QVERIFY(model.setPreference("recoverCrash", false));
    QVERIFY(!HostOptions::load(home.state).recoverCrash);
    QCOMPARE(model.recoveryStatus(), QString("off"));
    QCOMPARE(changed.count(), 2);
  }
  void managedLifecycle() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Workspace home(dir.path().toStdWString());
    home.managedLease = std::wstring(zeph::service::leasePrefix) +
        QUuid::createUuid().toString(QUuid::Id128).toStdWString();
    QVERIFY(!zeph::managed::active(home.managedLease));
    // A same-name user object must never impersonate the installed service.
    winrt::handle fake(CreateEventW(nullptr, TRUE, FALSE, home.managedLease.c_str()));
    QVERIFY(fake && GetLastError() != ERROR_ALREADY_EXISTS);
    QVERIFY(!zeph::managed::active(home.managedLease));
    QVERIFY(!zeph::managed::ready(home.managedLease));
    HostWorkspaceModel model(home, {});
    QVERIFY(model.local()["managed"].toBool());
    QVERIFY(!model.local()["canLogin"].toBool());
    QVERIFY(!model.setPreference("login", true));
    QVERIFY(!model.local()["login"].toBool());
  }
  void workspaceServiceStatus() {
    for (const bool managed : {false, true}) {
      QTemporaryDir folder;
      QVERIFY(folder.isValid());
      Workspace home(folder.path().toStdWString());
      // Exercise the UI flag without starting a service or a listener.
      if (managed)
        home.managedLease = std::wstring(zeph::service::leasePrefix) +
            QUuid::createUuid().toString(QUuid::Id128).toStdWString();
      HostWorkspaceModel session(home, {}, {}, [] { return std::wstring{}; });
      QQmlApplicationEngine engine;
      QSignalSpy warnings(&engine, &QQmlEngine::warnings);
      QVERIFY(session.load(engine));
      Form form{qobject_cast<QQuickWindow *>(engine.rootObjects().first())};
      QVERIFY(form.w);
      form.w->resize(812, 555);
      auto *edition = form.item("workspaceEdition");
      auto *state = form.item("serviceState");
      auto *scope = form.item("serviceScope");
      auto *quit = form.w->findChild<QObject *>("quitDialog");
      QVERIFY(edition && state && scope && quit && !state->isVisible());
      const auto firstHint = form.w->property("readyHint").toString();
      QVERIFY(!firstHint.isEmpty());
      QVERIFY(firstHint.contains(managed ? QStringLiteral("后台服务") : QStringLiteral("便携版")));
      QVERIFY(!firstHint.contains(QStringLiteral("直接连接")));
      // Optional rendering of the fixture only. No screen access or personal profile.
      const auto dir = qEnvironmentVariable("ZP_CAPTURE_WORKSPACE");
      if (!dir.isEmpty() && QGuiApplication::platformName() == "offscreen") {
        QTRY_VERIFY(form.w->isExposed());
        form.settle();
        const auto name = managed ? "/installed.png" : "/portable.png";
        QVERIFY(form.w->grabWindow().save(dir + name));
      }
      QVERIFY(form.w->setProperty("tab", "advanced"));
      QVERIFY(form.w->setProperty("section", 3));
      QVERIFY(!session.build().isEmpty());
      QCOMPARE(edition->property("hint").toString(), session.build());
      auto *cleanup = form.item("cleanOldVersions");
      QVERIFY(cleanup && cleanup->isVisible() == managed);
      QVERIFY(session.cleanupStatus().isEmpty());
      struct Labels {
        const char *language, *installed, *portable, *supervised, *standalone, *unlock;
        const char *tray, *nextLogin, *administrator;
      };
      for (const auto &labels : {
          Labels{"zh-Hans", "安装版", "便携版", "启动并管理", "独立运行", "解锁",
                 "收起到托盘", "下次登录", "管理员"},
          Labels{"zh-Hant", "安裝版", "可攜版", "啟動並管理", "獨立執行", "解鎖",
                 "收合至系統匣", "下次登入", "系統管理員"},
          Labels{"en", "Installed", "Portable", "starts and manages", "independently", "unlock",
                 "Hide to tray", "next Windows sign-in", "administrator"}}) {
        QVERIFY(session.setPreference("language", labels.language));
        form.settle();
        QVERIFY(edition->isVisible() && state->isVisible() && scope->isVisible());
        QVERIFY(edition->property("text").toString().contains(
            QString::fromUtf8(managed ? labels.installed : labels.portable)));
        QVERIFY(state->property("text").toString().contains(
            QString::fromUtf8(managed ? labels.supervised : labels.standalone)));
        const auto limit = scope->property("text").toString();
        QVERIFY(limit.contains("UAC") && limit.contains(QString::fromUtf8(labels.unlock)));
        QVERIFY(!scope->property("truncated").toBool());
        QVERIFY(scope->mapRectToScene(scope->boundingRect()).bottom() <= form.w->height());
        // The managed tray calls this method even for an idle workspace.
        // Inspect the portable dialog directly, without quitting the test app.
        if (managed)
          QVERIFY(QMetaObject::invokeMethod(form.w, "requestQuit"));
        else
          QVERIFY(QMetaObject::invokeMethod(quit, "open"));
        QTRY_VERIFY(quit->property("visible").toBool());
        form.settle();
        auto *info = form.item("managedQuitInfo");
        auto *tray = form.item("keepInTray");
        auto *exit = form.item("confirmExit");
        QVERIFY(info && tray && exit && exit->isVisible());
        QCOMPARE(info->isVisible(), managed);
        QCOMPARE(tray->isVisible(), managed);
        if (managed) {
          const auto text = info->property("text").toString();
          QVERIFY(text.contains(QString::fromUtf8(labels.nextLogin)));
          QVERIFY(text.contains(QString::fromUtf8(labels.administrator)));
          QVERIFY(!info->property("truncated").toBool());
          QCOMPARE(tray->property("text").toString(), QString::fromUtf8(labels.tray));
          QVERIFY(!tray->isEnabled()); // No system tray in this fixture.
          QVERIFY(exit->mapRectToScene(exit->boundingRect()).bottom() <= form.w->height());
        }
        form.click("cancelExit");
        QTRY_VERIFY(!quit->property("visible").toBool());
        QVERIFY(form.w->isVisible() && !form.w->property("quitting").toBool());
      }
      QVERIFY(form.w->setProperty("section", 5));
      QVERIFY(!state->isVisible());
      auto *access = form.w->findChild<QObject *>("hostAccessPage");
      auto *apps = form.w->findChild<QObject *>("hostAppsPage");
      auto *files = form.w->findChild<QObject *>("hostFilesPage");
      QVERIFY(access && apps && files && form.item("allowPrivacy"));
      auto *localAccess = form.item("accessAllowRemote");
      auto *homeAccess = form.item("allowRemoteSwitch");
      QVERIFY(localAccess && homeAccess && form.item("accessCheck"));
      QCOMPARE(localAccess->property("on"), homeAccess->property("on"));
      QVERIFY(!localAccess->property("on").toBool());
      QVERIFY(form.item("accessServiceResult") && form.item("accessFirewallResult"));
      QVERIFY(form.item("accessServiceOpen") && form.item("accessFirewallOpen"));
      if (!dir.isEmpty() && QGuiApplication::platformName() == "offscreen") {
        form.settle();
        access->setProperty("contentY", qMax(0., access->property("contentHeight").toDouble()
                                                - access->property("height").toDouble()));
        form.settle();
        const auto name = managed ? "/access-installed.png" : "/access-portable.png";
        QVERIFY(form.w->grabWindow().save(dir + name));
      }
      QVERIFY(QMetaObject::invokeMethod(access, "scopeRequested"));
      QCOMPARE(form.w->property("section").toInt(), 1);
      QCOMPARE(apps->property("category").toString(), QStringLiteral("scope"));
      QVERIFY(files->setProperty("tab", 3));
      QVERIFY(QMetaObject::invokeMethod(access, "folderRequested"));
      QCOMPARE(form.w->property("section").toInt(), 4);
      QCOMPARE(files->property("tab").toInt(), 0);
      QVERIFY(QMetaObject::invokeMethod(access, "localPriorityRequested"));
      QCOMPARE(form.w->property("section").toInt(), 3);
      QCOMPARE(form.w->property("tab").toString(), QStringLiteral("keyboard"));
      QVERIFY(!session.busy() && warnings.isEmpty());
    }
  }
  void interruptedSessionHint() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    home.recovered = true;
    home.previousExit = EXCEPTION_ACCESS_VIOLATION;
    std::atomic<int> attempts{};
    HostWorkspaceModel session(home, [&] {
      if (++attempts < 3) {
        home.desktopInterrupted = true;
        return 0;
      }
      home.access = shareAccess(zeph::standard);
      home.stage = Stage::Sharing;
      while (!home.cancel)
        std::this_thread::sleep_for(5ms);
      return 0;
    });
    QQmlApplicationEngine engine;
    QVERIFY(session.load(engine));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window && window->setProperty("section", 5));
    auto *hint = window->findChild<QQuickItem *>("lastInterruptionText");
    auto *dismiss = window->findChild<QQuickItem *>("dismissInterruption");
    QVERIFY(hint && dismiss);
    auto message = [&] { return hint->property("text").toString(); };
    QTRY_VERIFY(hint->isVisible() && message().contains("0xC0000005"));
    QCOMPARE(session.lastInterruption().size(), 3);
    QVERIFY(session.lastInterruption()["restarted"].toBool());
    QVERIFY(QRegularExpression("^[0-9]{2}:[0-9]{2}$")
                .match(session.lastInterruption()["time"].toString()).hasMatch());
    QSignalSpy changed(&session, &HostWorkspaceModel::interruptionChanged);
    QVERIFY(session.share(true, "127.0.0.1:48730"));
    QTRY_VERIFY(!session.busy());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(session.lastInterruption().size(), 2);
    QVERIFY(!session.lastInterruption()["restarted"].toBool());
    QVERIFY(!home.desktopInterrupted);
    QTRY_VERIFY(message().contains("Mac") && !message().contains("0x"));
    QTRY_VERIFY(dismiss->isVisible() && dismiss->width() > 1);
    QTest::mouseClick(window, Qt::LeftButton, {},
                      dismiss->mapToScene(dismiss->boundingRect().center()).toPoint());
    QTRY_VERIFY(session.lastInterruption().isEmpty() && !hint->isVisible());
    session.dismissInterruption();
    QCOMPARE(changed.count(), 2);
    QVERIFY(session.share(true, "127.0.0.1:48730"));
    QTRY_VERIFY(!session.busy() && hint->isVisible());
    QVERIFY(session.share(true, "127.0.0.1:48730"));
    QTRY_COMPARE(session.phase(), QString("sharing"));
    QVERIFY(session.lastInterruption().isEmpty());
    session.stop();
    QTRY_VERIFY(!session.busy());
    QCOMPARE(changed.count(), 4);
    Workspace reopened(folder.path().toStdWString());
    HostWorkspaceModel fresh(reopened, {});
    QVERIFY(fresh.lastInterruption().isEmpty());
  }
  void standbyPermissions() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    const auto now = zeph::utcSeconds();
    home.prefs.standby = true;
    QVERIFY(home.prefs.store(home.state));
    home.saved();
    zeph::LocalTrust account, lan;
    QVERIFY(account.remember(std::string(64, 'C'), zeph::standard, now, 30));
    QVERIFY(account.remember(std::string(64, 'D'), zeph::Desktop, now, -1));
    QVERIFY(account.remember(std::string(64, 'E'), zeph::standard, now, 7));
    account.entries.at(std::string(64, 'E')).since -= 86400 * 8;
    QVERIFY(lan.remember(std::string(64, 'F'), zeph::standard, now, 7));
    QVERIFY(saveTrust(home.state, account, TrustDomain::Account));
    QVERIFY(saveTrust(home.state, lan));
    HostWorkspaceModel session(home, {});
    QQmlApplicationEngine engine;
    QVERIFY(session.load(engine));
    auto *page = engine.rootObjects().front()->findChild<QObject *>("hostAccessPage");
    QVERIFY(page);
    auto *server = session.server();
    QVERIFY(server->begin());
    auto totals = [&](int control, int watch) {
      const auto counts = session.standbyGrants();
      return counts["control"].toInt() == control && counts["watch"].toInt() == watch;
    };
    QJsonObject state{{"state", "pending"}, {"device", QString(24, 'D')},
                      {"key", QString(43, 'A')}};
    server->update(state);
    QVERIFY(totals(0, 0));
    auto label = [&] { return page->property("guidance").toString(); };
    const auto pending = label();
    state["state"] = "online";
    server->update(state);
    QTRY_VERIFY(!label().isEmpty() && label() != pending);
    const auto missing = label();
    auto row = [](char key, char suffix) {
      return QJsonObject{{"state", "active"}, {"device", QString(24, key)},
                         {"public_key", QString(43, suffix)}, {"binding", QString(64, key)},
                         {"online", false}};
    };
    auto control = row('C', 'E'), watch = row('D', 'I');
    watch["device"] = QString(24, 'W');
    auto expired = row('E', 'M'), unrelated = row('F', 'Q');
    auto refresh = [&] {
      state["devices"] = QJsonArray{control, watch, expired, unrelated};
      server->update(state);
    };
    const auto revision = server->ticket();
    refresh();
    QVERIFY(totals(1, 1));
    QTRY_VERIFY(label() != missing);
    const auto both = label();
    control["paused"] = true;
    refresh();
    QVERIFY(totals(0, 1));
    QTRY_VERIFY(label() != both && label() != missing);
    const auto onlyWatch = label();
    control["state"] = "revoked";
    control["paused"] = false;
    refresh();
    QCOMPARE(label(), onlyWatch);
    QCOMPARE(server->ticket(), revision);
    watch["binding"] = QString(64, '9');
    refresh();
    QVERIFY(totals(0, 0));
    QTRY_COMPARE(label(), missing);
    watch["binding"] = QString(64, 'D');
    control["state"] = "pending";
    refresh();
    QVERIFY(totals(0, 1));
    QVERIFY(!server->status()["pendingKey"].toString().isEmpty());
    control["state"] = "active";
    refresh();
    QVERIFY(totals(1, 1));
    QString ticket;
    for (const auto &item : session.devices()) {
      const auto value = item.toMap();
      if (value["account"].toBool() && value["grants"].toUInt() == zeph::standard)
        ticket = value["ticket"].toString();
    }
    QVERIFY(!ticket.isEmpty() && session.revokeTrust(ticket));
    QTRY_VERIFY(totals(0, 1));
    QTRY_COMPARE(label(), onlyWatch);
    server->update({{"state", "offline"}});
    QVERIFY(totals(0, 0));
    QVERIFY(server->status()["state"] == "offline");
    QVERIFY(!server->client && !home.account && !session.busy());
    server->cancel();
  }
  void releaseNotice() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    HostWorkspaceModel session(home, {}, {}, [] { return std::wstring{}; });
    QQmlApplicationEngine engine;
    QVERIFY(session.load(engine));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    auto *updates = qobject_cast<ReleaseCenter *>(session.updates());
    QVERIFY(updates && !updates->allowRequestedDownload());
    window->hide();
    updates->phase = "checking";
    updates->wanted = "phase1-111122223333";
    Q_EMIT updates->changed();
    window->show();
    Q_EMIT updates->present();
    auto *sheet = window->findChild<QObject *>("releaseSheet");
    QVERIFY(sheet);
    QTRY_VERIFY(sheet->property("opened").toBool());
    auto *status = sheet->findChild<QObject *>("releaseStatus");
    QVERIFY(status);
    const auto initial = status->property("text").toString();
    QVERIFY(!initial.isEmpty());
    updates->manifest = {{"build",updates->wanted},{"windows",QVariantMap{{"bytes",10485760}}}};
    updates->phase = "downloading";
    updates->updateProgress(2097152, 1000);
    QTRY_VERIFY(status->property("text").toString().contains("2.0 / 10.0 MB"));
    updates->phase = "ready";
    Q_EMIT updates->changed();
    QTRY_COMPARE(sheet->property("phase").toString(), QString("ready"));
    auto *refresh = sheet->findChild<QQuickItem *>("refreshStaged");
    QVERIFY(refresh);
    QTRY_VERIFY(refresh->isVisible());
    const auto ready = status->property("text").toString();
    QVERIFY(!ready.isEmpty() && ready != initial && !ready.contains("10.0 MB"));
    updates->manifest["expires"] = QDateTime::currentSecsSinceEpoch() + 120;
    updates->binding = updates->channel();
    updates->phase = "wizard";
    Q_EMIT updates->changed();
    QTRY_VERIFY(!refresh->isVisible());
    QVERIFY(!updates->requested("phase1-aaaaaaaaaaaa"));
    updates->check();
    QCOMPARE(updates->phase, "wizard");
    QVERIFY(!updates->task);
    updates->setupClosed("ready");
    QTRY_COMPARE(sheet->property("phase").toString(), QString("ready"));
    QCOMPARE(updates->error, -18);
    QTRY_VERIFY(status->property("text").toString() != ready);
    updates->phase = "wizard";
    updates->manifest["expires"] = 1;
    updates->setupClosed("ready");
    QCOMPARE(updates->phase, "idle");
    QVERIFY(updates->manifest.isEmpty());
    updates->endPeerRequest();
    QVERIFY(updates->wanted.isEmpty());
    QMetaObject::invokeMethod(sheet, "close");
  }
  void quitWhileStandby() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    home.prefs.standby = true;
    HostWorkspaceModel session(home, {}, {}, [] { return std::wstring{}; });
    QQmlApplicationEngine engine;
    QVERIFY(session.load(engine));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window && window->property("occupied").toBool());
    window->show();
    QVERIFY(!session.shutdownReady());
    QVERIFY(!window->close());  // Ordinary window close must still protect standby.
    auto *dialog = window->findChild<QObject *>("quitDialog");
    QVERIFY(dialog);
    QMetaObject::invokeMethod(dialog, "close");
    session.quit(); // The service requests this directly, without a QML click.
    QVERIFY(session.shutdownReady());
    QVERIFY(!window->isVisible() || window->close());
    QVERIFY(home.prefs.standby);
  }
  void quitOnlineLobby() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    HostWorkspaceModel session(home, {});
    auto *server = session.server();
    QVERIFY(server->begin());
    server->update({{"state", "online"}, {"device", QString(24, 'D')},
                    {"key", QString(43, 'A')}});
    QVERIFY(session.idleAccess() && server->active() && !session.busy());
    session.quit();
    QVERIFY(!server->active() && !session.busy() && !home.account);
    QVERIFY(server->status().isEmpty());
  }
  void trayPanel() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    HostWorkspaceModel session(home, {}, {}, [] { return std::wstring{}; });
    QQmlApplicationEngine engine;
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    QVERIFY(session.load(engine));
    auto *root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(root);
    auto *panel = root->findChild<QQuickWindow *>("hostTrayMenu");
    QVERIFY(panel && !panel->isVisible());
    root->hide();
    QVariantList rows;
    auto row = [&](HostTray::Command code, QString title, QString icon, bool divider, bool danger) {
      rows.append(QVariantMap{{"code", int(code)}, {"label", title}, {"glyph", icon},
                              {"divider", divider}, {"danger", danger}});
    };
    row(HostTray::Show, "打开 Zephpane", "panel", false, false);
    row(HostTray::Stop, "停止共享并暂停接入", "off", false, true);
    row(HostTray::Check, "连接体检", "pulse", true, false);
    row(HostTray::Exit, "退出 Zephpane", "exit", true, true);
    QVERIFY(panel->setProperty("commands", rows));
    QVERIFY(panel->height() >= 35 * rows.size() + 60);
    panel->show();
    QTRY_VERIFY(panel->isExposed());
    QVERIFY(!root->isVisible());
    const auto dir = qEnvironmentVariable("ZP_CAPTURE_WORKSPACE");
    if (!dir.isEmpty() && QGuiApplication::platformName() == "offscreen")
      QVERIFY(panel->grabWindow().save(dir + "/tray.png"));
    QTest::keyClick(panel, Qt::Key_Escape);
    QTRY_VERIFY(!panel->isVisible());
    QCOMPARE(panel->property("selectedCommand").toInt(), 0);
    panel->show();
    QTRY_VERIFY(panel->isExposed());
    QTest::keyClick(panel, Qt::Key_Down);
    QTest::keyClick(panel, Qt::Key_Return);
    QTRY_VERIFY(!panel->isVisible());
    QCOMPARE(panel->property("selectedCommand").toInt(), int(HostTray::Show));
    QVERIFY(!root->isVisible() && warnings.isEmpty());
  }
  void postedTrayEvents() {
    QWindow window;
    HostTray tray(&window, [](HostTray::Command) { QFAIL("unexpected command"); });
    const QByteArray dispatcher("windows_dispatcher_MSG");
    const QByteArray native("windows_generic_MSG");
    MSG msg{};
    msg.hwnd = reinterpret_cast<HWND>(window.winId());
    QVERIFY(!IsWindow(msg.hwnd));
    msg.message = RegisterWindowMessageW(L"Zephpane.Host.ShowWorkspace");
    QVERIFY(msg.message);
    qintptr result = 77;
    QVERIFY(!tray.nativeEventFilter(dispatcher, nullptr, &result));
    QCOMPARE(result, 77);
    QVERIFY(tray.nativeEventFilter(dispatcher, &msg, nullptr));
    QVERIFY(window.isVisible());
    window.hide();
    QVERIFY(tray.nativeEventFilter(native, &msg, &result));
    QCOMPARE(result, 0);
    QVERIFY(window.isVisible());
    window.hide();
    msg.message = WM_APP + 719;
    msg.wParam = 1;
    msg.lParam = WM_MOUSEMOVE;
    QVERIFY(tray.nativeEventFilter(dispatcher, &msg, nullptr));
    QVERIFY(!window.isVisible());
    msg.lParam = WM_LBUTTONUP;
    QVERIFY(tray.nativeEventFilter(dispatcher, &msg, nullptr));
    QVERIFY(window.isVisible());
    msg.wParam = 2;
    result = 77;
    QVERIFY(!tray.nativeEventFilter(native, &msg, &result));
    QCOMPARE(result, 77);
  }
  void connectionCheck() {
    QTemporaryDir folder;
    Workspace home(folder.path().toStdWString());
    HostWorkspaceModel session(home, [] { return 1; });
    auto *check = qobject_cast<ConnectionCheck *>(session.connectionCheck());
    QVERIFY(check);
    session.checkConnection();
    QTRY_VERIFY_WITH_TIMEOUT(!check->running(), 3000);
    const auto r = check->report();
    QVERIFY(r["checkedAt"].toDateTime().isValid());
    qInfo() << "check" << r["elapsed"] << r["profiles"] << r["service"] << r["firewall"];
    QVERIFY(r.contains("interfaceType") && r.contains("windows"));
    QVERIFY(!r["access"].toBool() && !session.busy());
  }
  void sharingToolbar() {
    SharingStyle style;
    style.configure(L"light");
    for (const auto dpi : {96, 144, 192}) {
      style.setDpi(dpi);
      const auto row = style.header(true, true);
      const auto folded = style.header(false, true);
      const auto watch = style.header(false, false);
      QVERIFY(row.width >= folded.width && folded.width == watch.width);
      QVERIFY(folded.title >= style.pixels(126) && watch.title > folded.title);
      QCOMPARE(folded.title, folded.pause);
      QCOMPARE(watch.title, watch.stop);
      QCOMPARE(folded.pause + folded.action, folded.stop);
      QCOMPARE(folded.stop + folded.action, folded.fold);
      QVERIFY(folded.fold + folded.chevron < folded.width);
      QVERIFY(folded.action >= style.pixels(36) && folded.height == row.height);
    }
    const auto dir = qEnvironmentVariable("ZP_CAPTURE_WORKSPACE");
    if (dir.isEmpty() || QGuiApplication::platformName() != "offscreen" ||
        style.button() != BS_OWNERDRAW)
      return;
    // Draw only the four local controls in memory. No real window is shown.
    const auto row = style.header(true, true);
    auto title = CreateWindowExW(0, L"STATIC", L"Mac · 39F2\n正在共享",
                                 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    QVERIFY(title);
    auto dc = CreateCompatibleDC(nullptr);
    QImage image(row.width, row.height, QImage::Format_RGB32);
    BITMAPINFO bitmap{};
    bitmap.bmiHeader = {sizeof(BITMAPINFOHEADER), row.width, -row.height, 1, 32, BI_RGB};
    void *bits = nullptr;
    auto handle = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &bits, nullptr, 0);
    QVERIFY(dc && handle && bits);
    const auto previous = SelectObject(dc, handle);
    RECT full{0, 0, row.width, row.height};
    FillRect(dc, &full, style.background(dc));
    auto slot = [&](UINT id, int x, int width) {
      DRAWITEMSTRUCT entry{};
      entry.hDC = dc;
      entry.CtlType = id == 10 ? ODT_STATIC : ODT_BUTTON;
      entry.CtlID = id;
      entry.hwndItem = title;
      entry.rcItem = {0, 0, width, row.height - style.pixels(16)};
      SetViewportOrgEx(dc, x, style.pixels(8), nullptr);
      return style.draw(entry, false, false, true);
    };
    const bool drawn = slot(10, 0, row.title) && slot(2, row.pause, row.action) &&
                       slot(1, row.stop, row.action) && slot(7, row.fold, row.chevron);
    GdiFlush();
    memcpy(image.bits(), bits, size_t(image.sizeInBytes()));
    SelectObject(dc, previous);
    DeleteObject(handle);
    DeleteDC(dc);
    DestroyWindow(title);
    QVERIFY(drawn && image.save(dir + "/sharing.png"));
  }
  void navigation() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    std::atomic<int> starts{};
    HostWorkspaceModel session(home, [&] {
      ++starts;
      return 0;
    });
    QStringList warnings;
    QQmlApplicationEngine engine;
    connect(&engine, &QQmlEngine::warnings, &engine,
            [&](const QList<QQmlError> &messages) {
              for (auto &warning : messages)
                warnings << warning.toString();
            });
    QVERIFY(session.load(engine));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    if (nativeHoverRun()) {
      QTRY_VERIFY(window->isExposed());
      QCOMPARE(window->screen(), QGuiApplication::primaryScreen());
      checkWorkspaceSizes(window, [&](const char *key, const char *value) {
        QVERIFY(session.setPreference(key, value));
      });
      QVERIFY(!session.busy());
      QCOMPARE(starts.load(), 0);
      QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
      return;
    }
    auto click = [&](const char *name) {
      auto *item = window->findChild<QQuickItem *>(name);
      QVERIFY(item);
      QTRY_VERIFY(item->isVisible() && item->width() > 1);
      QTest::mouseClick(
          window, Qt::LeftButton, {},
          item->mapToScene(item->boundingRect().center()).toPoint());
    };
    auto *quickAccount = window->findChild<QQuickItem *>("openAccountFromDevices");
    QVERIFY(quickAccount && quickAccount->isVisible() && quickAccount->isEnabled());
    QVERIFY(!window->findChild<QQuickItem *>("controlPreview"));
    QCOMPARE(starts.load(), 0);
    QVERIFY(home.address.empty() && !home.waiting && !session.announcing());
    QVERIFY(!std::filesystem::exists(home.state / L"lan-device.dat"));
    click("accessPage");
    QTRY_COMPARE(window->property("section").toInt(), 5);
    auto *commands = window->findChild<QObject *>("hostCommands");
    auto *query = window->findChild<QQuickItem *>("paletteQuery");
    QVERIFY(commands && query);
    auto openResult = [&](const char *term) {
      QVERIFY(QMetaObject::invokeMethod(commands, "open"));
      QTRY_VERIFY(query->hasActiveFocus());
      query->setProperty("text", term);
      QTest::keyClick(window, Qt::Key_Return);
      QTRY_VERIFY(!commands->property("visible").toBool());
    };
    openResult("theme");
    QTRY_COMPARE(window->property("section").toInt(), 3);
    QCOMPARE(window->property("tab").toString(), "appearance");
    openResult("clipboard");
    QTRY_COMPARE(window->property("section").toInt(), 4);
    QCOMPARE(window->findChild<QQuickItem *>("hostFilesPage")->property("tab").toInt(), 2);
    click("nav0");
    checkWorkspaceNavigation(window);
    if (QTest::currentTestFailed())
      return;
    checkWorkspaceSizes(window, [&](const char *key, const char *value) {
      QVERIFY(session.setPreference(key, value));
    });
    QVERIFY(!session.busy());
    QCOMPARE(starts.load(), 0);
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
  }
  void preferencePersistence() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    HostWorkspaceModel session(home, {});
    QVERIFY(!session.setPreference("language", "invalid"));
    QVERIFY(!session.setPreference("delay", 0));
    QVERIFY(!session.setPreference("delay", 31));
    QVERIFY(!session.setPreference("grant", true));
    QVERIFY(!session.setPreference("theme", "red"));
    QVERIFY(!session.saveMac("203.0.113.1:48730"));
    QVERIFY(!session.saveMac("0.0.0.0"));
    QVERIFY(!session.saveMac("192.168.1.4:65536"));
    QCOMPARE(session.pairEndpoint(QStringLiteral("１９２。１６８．２.３０：４８７３０")), "192.168.2.30:48730");
    QVERIFY(session.pairEndpoint(QStringLiteral("２０３。０。１１３。１")).isEmpty());
    QVERIFY(session.pairEndpoint("192.168.255.255:487300").isEmpty());
    QVERIFY(session.saveMac("  192.168.2.30  "));
    QVERIFY(session.setPreference("language", "zh-Hant"));
    QVERIFY(session.setPreference("delay", 30));
    QVERIFY(session.setPreference("theme", "dark"));
    QVERIFY(session.setPreference("listMode", true));
    QVERIFY(session.setPreference("accent", "#af5a23"));
    QVERIFY(!session.setPreference("accent", "#not-a-color"));
    QVERIFY(session.setPreference("reduceMotion", true));
    QVERIFY(session.setPreference("contrast", true));
    QVERIFY(session.setPreference("opaque", true));
    QVERIFY(session.setPreference("compact", true));
    QVERIFY(home.allowPrivacy && !session.setPreference("allowPrivacy", 1));
    QVERIFY(session.setPreference("allowPrivacy", false) && !home.allowPrivacy);
    QVERIFY(!HostOptions::load(home.state).allowPrivacy);
    QVERIFY(session.setPreference("allowPrivacy", true) && home.allowPrivacy);
    QVERIFY(!home.localApproval && !session.setPreference("confirmEach", 1));
    QVERIFY(session.setPreference("confirmEach", true) && home.localApproval);
    auto prefs = HostOptions::load(home.state);
    QVERIFY(prefs.confirmEach && prefs.dense && prefs.compact && prefs.theme == L"dark");
    QVERIFY(prefs.reducedMotion && prefs.contrast && prefs.opaque && prefs.accent == L"#af5a23");
    QCOMPARE(prefs.delay, 30000u);
    QCOMPARE(prefs.tr.value, 1);
    QVERIFY(prefs.mac == L"192.168.2.30:48730");
    zeph::LocalTrust grant;
    std::string key(64, 'A');
    QVERIFY(
        grant.remember(key, zeph::Desktop | zeph::Fusion, zeph::utcSeconds()));
    QVERIFY(saveTrust(home.state, grant));
    session.refresh();
    auto devices = session.devices();
    QCOMPARE(devices.size(), 1);
    auto row = devices.constFirst().toMap();
    QVERIFY(!row["name"].toString().contains(QString::fromStdString(key)));
    QCOMPARE(row["days"].toInt(), 30);
    QVERIFY(session.saveMac(""));
    QVERIFY(HostOptions::load(home.state).mac.empty());
    QVERIFY(!session.busy() && !home.account && !home.folder);
  }
  void serviceEntry() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    home.prefs.standby = true;
    QVERIFY(home.prefs.store(home.state));
    home.saved();
    std::atomic<int> starts{};
    HostWorkspaceModel session(home, [&] {
      ++starts;
      return 0;
    });
    auto *server = session.server();
    QStringList warnings;
    QQmlApplicationEngine engine;
    connect(&engine, &QQmlEngine::warnings, &engine,
            [&](const QList<QQmlError> &messages) {
              for (auto &m : messages)
                warnings << m.toString();
            });
    QVERIFY(session.load(engine));
    auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(w);
    QTRY_VERIFY(w->isExposed());
    const Form form{w};
    auto *popup = w->findChild<QObject *>("accountDialog");
    QVERIFY(popup);
    w->setProperty("section", 5);
    for (auto language : {"en", "zh-Hans", "zh-Hant"}) {
      QVERIFY(session.setPreference("language", language));
      w->resize(1036, 770);
      form.click("openServer");
      QTRY_VERIFY(server->active() && popup->property("visible").toBool());
      QVERIFY(!session.openServer() && !session.editApps() &&
              !session.share(false, "192.0.2.4:48730"));
      checkServiceLogin(form.item("serviceLogin"), true);
      if (QTest::currentTestFailed())
        return;
      // Invalid origin. Reject it before touching the credential store or
      // network.
      form.item("serverUrl")->setProperty("text", "http://example.invalid");
      form.click("serverSubmit");
      QCOMPARE(server->issue(), QString("fields"));
      QVERIFY(form.item("serverSecret")->property("text").toString().isEmpty());
      QVERIFY(!session.busy() && !home.account && !starts && !server->client);
      QTest::keyClick(w, Qt::Key_1, Qt::ControlModifier);
      QCOMPARE(w->property("section").toInt(), 5);
      w->resize(812, 555);
      const QString dev(24, 'D'), own(43, 'A'), key(43, 'E'), other(43, 'I');
      QJsonObject state{{"state", "pending"}, {"device", dev}, {"key", own}};
      server->update(state);
      QTRY_VERIFY(form.item("serverDevice")->isVisible());
      QVERIFY(!form.item("manageCode")->isVisible());
      QJsonObject row{{"device", QString(24, 'P')},
                      {"public_key", key},
                      {"state", "pending"}};
      state["state"] = "online";
      state["devices"] = QJsonArray{row};
      server->update(state);
      QTRY_VERIFY(form.item("manageCode")->isVisible());
      const auto before = server->ticket();
      const auto requestId = QString(24, 'P');
      QCOMPARE(server->status().value("devices").toList().size(), 1);
      QCOMPARE(server->deviceCommand("approve", requestId, key, before)["key"].toString(), key);
      QVERIFY(!server->deviceCommand("revoke", requestId, key, before).isEmpty());
      QVERIFY(server->deviceCommand("approve", requestId, other, before).isEmpty());
      QVERIFY(server->deviceCommand("revoke", dev, own, before).isEmpty());
      QVERIFY(server->deviceCommand("accept", requestId, key, before).isEmpty());
      QVERIFY(server->command("approve", before).isEmpty());
      QCOMPARE(server->command("assist", before)["op"].toString(), "assist");
      form.click("reviewAccountKey");
      QTRY_VERIFY(server->reviewing() &&
                  form.item("confirmAccountKey")->isVisible());
      QVERIFY(server->command("approve", before).isEmpty());
      const auto confirmation = server->ticket();
      QVERIFY(server->deviceCommand("approve", requestId, key, before).isEmpty());
      QVERIFY(server->deviceCommand("revoke", requestId, key, confirmation).isEmpty());
      QCOMPARE(server->command("approve", confirmation)["key"].toString(), key);
      QVERIFY(server->command("assist", confirmation).isEmpty());
      row["public_key"] = other;
      state["devices"] = QJsonArray{row};
      server->update(state);
      QVERIFY(!server->reviewing() &&
              server->command("approve", confirmation).isEmpty());
      QCOMPARE(form.item("pendingKey")->property("text").toString(), other);
      QVERIFY(server->deviceCommand("approve", requestId, key, server->ticket()).isEmpty());
      auto active = QJsonObject{{"device", QString(24, 'J')}, {"public_key", key},
                                {"state", "active"}, {"binding", "not exposed"}};
      state["devices"] = QJsonArray{row, active};
      const auto still = server->ticket();
      server->update(state);
      QCOMPARE(server->ticket(), still);
      const auto registered = server->status()["devices"].toList();
      QCOMPARE(registered.size(), 2);
      QVERIFY(!registered[1].toMap().contains("binding"));
      QVERIFY(server->deviceCommand("approve", QString(24, 'J'), key, still).isEmpty());
      QVERIFY(!server->deviceCommand("revoke", QString(24, 'J'), key, still).isEmpty());
      form.settle();
      auto *review = form.item("reviewAccountKey");
      auto pos = review->mapToScene(review->boundingRect().center()).toPoint();
      QTest::mousePress(w, Qt::LeftButton, {}, pos);
      QVERIFY(review->property("pressed").toBool());
      row["public_key"] = key;
      state["devices"] = QJsonArray{row};
      server->update(state);
      QTest::mouseRelease(w, Qt::LeftButton, {}, pos);
      QVERIFY(!server->reviewing());
      QCOMPARE(form.item("pendingKey")->property("text").toString(), key);
      state["assist"] = QJsonObject{{"code", QString(16, 'S')},
                                    {"until", QDateTime::currentSecsSinceEpoch() + 240}};
      server->update(state);
      QTRY_VERIFY(form.item("helpCode")->isVisible());
      auto *copyInvite = form.item("helpInviteCopy");
      QVERIFY(copyInvite && copyInvite->isVisible() && copyInvite->isEnabled());
      QCOMPARE(server->command("refresh_assist", server->ticket())["op"].toString(), "assist");
      auto *hide = form.item("helpCodeReveal");
      QVERIFY(hide && QMetaObject::invokeMethod(hide, "click"));
      QVERIFY(form.item("helpCode")->property("masked").toBool());
      if (QGuiApplication::platformName() == "offscreen") {
        QVERIFY(QMetaObject::invokeMethod(form.item("helpCodeCopy"), "click"));
        QCOMPARE(QGuiApplication::clipboard()->text(), QString(16, 'S'));
        QVERIFY(QMetaObject::invokeMethod(copyInvite, "click"));
        QCOMPARE(QGuiApplication::clipboard()->text(),
                 "Zephpane ID " + dev + " CODE " + QString(16, 'S'));
        QGuiApplication::clipboard()->clear();
      }
      QVERIFY(QMetaObject::invokeMethod(hide, "click"));
      QVERIFY(!form.item("helpCode")->property("masked").toBool());
      state["assist"] = QJsonObject{{"code", QString(16, 'S')},
                                    {"until", QDateTime::currentSecsSinceEpoch() - 1}};
      server->update(state);
      QTRY_VERIFY(!form.item("helpCode")->isVisible() && !copyInvite->isEnabled());
      QVERIFY(form.item("serverDevice")->isVisible());
      QVERIFY(!form.item("keepOnline")->isVisible());
      const auto cancelTicket = server->ticket();
      QVERIFY(!server->command("cancel_assist", cancelTicket).isEmpty());
      QVERIFY(server->command("assist", cancelTicket).isEmpty());
      state.remove("assist");
      server->update(state);
      QVERIFY(server->command("cancel_assist", cancelTicket).isEmpty());
      QVERIFY(!form.item("helpCode")->isVisible());
      form.click("keepOnline");
      QTRY_VERIFY(server->active() && !popup->property("visible").toBool());
      QCOMPARE(w->property("section").toInt(), 0);
      QVERIFY(session.idleAccess() && session.canReview());
      QVERIFY(!session.editApps() && server->canAccept() &&
              !session.setPreference("delay", 22));
      QVERIFY(session.setPreference("theme", "light"));
      const QString previous(language);
      const auto next = previous == "en" ? QString("zh-Hant") : QString("en");
      QVERIFY(form.item("workspaceLanguage")->isEnabled());
      QVERIFY(session.setPreference("language", next));
      QCOMPARE(session.preferences()["language"].toString(), next);
      QVERIFY(server->active() && session.idleAccess());
      QVERIFY(!session.setPreference("language", "invalid"));
      QCOMPARE(HostOptions::load(home.state).tr.value, next == "en" ? 2 : 1);
      QVERIFY(session.setPreference("language", previous));
      QVERIFY(!session.busy() && !home.account && !starts);
      form.click("accessPage");
      QTRY_COMPARE(w->property("section").toInt(), 5);
      form.click("openServer");
      QTRY_VERIFY(popup->property("visible").toBool());
      QTest::keyClick(w, Qt::Key_Escape);
      QTRY_VERIFY(server->active() && !popup->property("visible").toBool());
      const QString id(24, 'R');
      QJsonObject request{{"id", id}, {"public_key", key}, {"temporary", true}};
      state["state"] = "request";
      state["incoming"] = request;
      server->update(state);
      QTRY_VERIFY(popup->property("visible").toBool());
      QVERIFY(!session.idleAccess() && !session.canReview());
      QVERIFY(!session.setPreference("language", next));
      QCOMPARE(session.preferences()["language"].toString(), previous);
      QVERIFY(!form.item("keepOnline")->isVisible());
      const auto invitation = server->ticket();
      QCOMPARE(server->command("accept", invitation)["session"].toString(), id);
      QCOMPARE(server->command("reject", invitation)["session"].toString(), id);
      QVERIFY(server->command("connect", invitation).isEmpty());
      QTRY_VERIFY(form.item("acceptConnection")->isVisible() &&
                  !form.item("manageCode")->isVisible());
      QVERIFY(form.item("incomingKey")->property("text").toString() == key);
      // A view-only badge is tied to the signed request. Relabeling an
      // old approval, or narrowing a request made for control, is unsafe.
      QVERIFY(!server->status()["watchOnly"].toBool());
      const auto oldTitle = form.item("acceptConnection")->property("text").toString();
      request["requested"] = int(zeph::viewingRights);
      request["mask"] = int(zeph::Desktop);
      state["incoming"] = request;
      server->update(state);
      QVERIFY(server->status()["watchOnly"].toBool());
      QTRY_VERIFY(form.item("acceptConnection")->property("text").toString() != oldTitle);
      const auto watchTicket = server->ticket();
      QVERIFY(server->command("accept", invitation).isEmpty());
      QCOMPARE(server->command("accept", watchTicket)["limit"].toInt(), int(zeph::Desktop));
      QVERIFY(!server->command("reject", watchTicket).contains("limit"));
      request["requested"] = int(zeph::standard);
      state["incoming"] = request;
      server->update(state);
      QVERIFY(!server->status()["watchOnly"].toBool());
      QVERIFY(server->command("accept", watchTicket).isEmpty());
      QTRY_COMPARE(form.item("acceptConnection")->property("text").toString(), oldTitle);
      request["id"] = QString(24, 'T');
      state["incoming"] = request;
      server->update(state);
      QVERIFY(server->command("accept", invitation).isEmpty());
      server->submitted = "accept";
      QVERIFY(server->command("reject", server->ticket()).isEmpty());
      server->update({{"state", "action-error"}});
      QVERIFY(!server->waiting() && !server->issue().isEmpty());
      server->update({{"state", "offline"}});
      QVERIFY(server->command("accept", server->ticket()).isEmpty());
      QVERIFY(!form.item("acceptConnection")->isVisible());
      form.click("leaveServer");
      QTRY_VERIFY(!server->active() && !popup->property("visible").toBool());
      QVERIFY(server->status().isEmpty() && server->ticket().isEmpty());
      w->setProperty("section", 5);
    }
    QCOMPARE(starts.load(), 0);
    QVERIFY(!home.account && !session.busy() && home.address.empty());
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
  }
  // The test driver supplies random, single-use accounts over a private pipe.
  // No sharing routine is linked to this callback, even for a valid ticket.
  void savedSignIn() {
    if (qEnvironmentVariable("ZP_ACCOUNT_FIXTURE") != "1")
      QSKIP("Opt in with tests/e2e/check_saved_login.py");
    std::string input;
    QVERIFY(std::getline(std::cin, input));
    auto cfg = QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
    const auto origin = cfg["origin"].toString();
    QVERIFY(cfg["scenario"] == "saved-login" &&
            QRegularExpression("^http://127[.]0[.]0[.]1:[0-9]{4,5}$")
                .match(origin).hasMatch());
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    QString id;
    qint64 expiry{};
    {
      Workspace home(folder.path().toStdWString());
      QuickAccount first(home);
      QVERIFY(first.begin());
      first.signIn(origin, cfg["pin"].toString(), cfg["login"].toString(),
                   cfg["password"].toString(), "direct", {},
                   {{"remember", true}, {"automatic", true}});
      QTRY_VERIFY_WITH_TIMEOUT(first.hasLogin() || !first.issue().isEmpty(), 15000);
      QVERIFY2(first.hasLogin() && first.automatic(), qPrintable(first.issue()));
      QCOMPARE(first.status()["state"].toString(), QString("online"));
      id = first.status()["device"].toString();
      expiry = first.status()["loginUntil"].toLongLong();
      QVERIFY(!id.isEmpty() && expiry > QDateTime::currentSecsSinceEpoch() + 29 * 86400);
      zeph::ServiceLogin cached;
      QVERIFY(first.load(cached) && cached.saved());
      QFile data(QString::fromStdWString((home.state / L"account-login.dat").wstring()));
      QVERIFY(data.open(QIODevice::ReadOnly));
      const auto protectedData = data.readAll();
      data.close();
      QVERIFY(!protectedData.contains(cached.receipt) &&
              !protectedData.contains(cfg["password"].toString().toUtf8()) &&
              !protectedData.contains(origin.toUtf8()));
      cfg = {};
      std::fill(input.begin(), input.end(), 0);
      first.cancel();
      QVERIFY(!first.active() && first.automatic());
      first.suspend();
      QVERIFY(!first.automatic() && first.hasLogin());
    }
    {
      Workspace home(folder.path().toStdWString());
      QuickAccount paused(home);
      QVERIFY(!paused.startSaved(true) && paused.hasLogin());
      QVERIFY(paused.loginOption("automatic", true));
      QVERIFY(paused.loginOption("retry", false));
      QVERIFY(!paused.reconnect());
      QVERIFY(paused.loginOption("retry", true));
    }
    Workspace home(folder.path().toStdWString());
    QuickAccount client(home);
    QVERIFY(client.automatic() && client.reconnect() && client.startSaved(true));
    auto state = [&] { return client.status()["state"].toString(); };
    QTRY_VERIFY_WITH_TIMEOUT(state() == "online", 15000);
    QCOMPARE(client.status()["device"].toString(), id);
    std::cout << "fixture-saved" << std::endl;
    QTRY_VERIFY_WITH_TIMEOUT(state() == "offline", 27000);
    QVERIFY(!home.account && !client.waiting() && !client.reviewing());
    std::cout << "fixture-offline" << std::endl;
    QTRY_VERIFY_WITH_TIMEOUT(state() == "online", 29000);
    QCOMPARE(client.status()["device"].toString(), id);
    QCOMPARE(client.status()["loginUntil"].toLongLong(), expiry);
    QVERIFY(!home.account && !client.reviewing() && client.automatic());
    std::cout << "fixture-recovered" << std::endl;
    client.signOut();
    QVERIFY(!client.active() && !client.hasLogin() && !client.startSaved(true));
    QuickAccount next(home);
    QVERIFY(next.serviceProfile()["origin"].toString() == origin);
    QVERIFY(!next.automatic() && !next.hasLogin() && next.begin());
    QVERIFY(!next.resumeLogin());
    next.forgetServer();
    QVERIFY(next.serviceProfile().isEmpty());
    std::cout << "fixture-signed-out" << std::endl;
    QVERIFY(std::getline(std::cin, input) && input == "done");
  }
  void isolatedServer() {
    if (qEnvironmentVariable("ZP_ACCOUNT_FIXTURE") != "1")
      QSKIP("Opt in with tests/e2e/check_workspace_account.py");
    std::string input;
    QVERIFY(std::getline(std::cin, input));
    auto cfg =
        QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
    const auto origin = cfg["origin"].toString();
    const auto scenario = cfg["scenario"].toString();
    QVERIFY(QRegularExpression("^https?://127[.]0[.]0[.]1:[0-9]{4,5}$")
                .match(origin)
                .hasMatch());
    const bool assistWatch = scenario == "assist-watch";
    const bool temporary = assistWatch || scenario == "assist" || scenario == "assist-deny";
    const bool deny = scenario == "deny" || scenario == "assist-deny";
    const bool expiry = scenario == "expire";
    const bool interrupt = scenario == "interrupt";
    const bool pairAgain = scenario == "pair-again";
    const bool viewOnly = scenario == "view-control" || pairAgain;
    const bool personal = scenario == "personal";
    const bool reconnect = scenario == "reconnect" || viewOnly || personal;
    QVERIFY(temporary || deny || expiry || interrupt || reconnect || scenario == "accept");
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    std::atomic<int> starts{};
    std::atomic<bool> verified{};
    std::atomic<int> workerResult{};
    home.prefs.standby = true;
    QVERIFY(home.prefs.store(home.state));
    home.saved();
    AccountHostFixture fixture;
    HostWorkspaceModel session(home, [&] {
      if (reconnect) {
        auto result = fixture.run(home, ++starts, viewOnly, personal, pairAgain);
        workerResult = result;
        return result;
      }
      auto &client = home.account;
      verified = client && client->ready() &&
                 client->temporary() == temporary &&
                 client->ceiling() == (assistWatch ? zeph::viewingRights : temporary ? 15u : 31u);
      if (assistWatch && verified) {
        // Keep the single-use offer alive until the Mac has independently
        // checked its grant. No real desktop or input worker is attached.
        std::cout << "fixture-watch-ready" << std::endl;
        std::string reply;
        verified = std::getline(std::cin, reply) && reply == "watch-checked";
      }
      ++starts;
      return 0;
    });
    auto *server = session.server();
    QElapsedTimer timeline;
    timeline.start();
    QQmlApplicationEngine engine;
    if (expiry || interrupt) {
      connect(server, &QuickAccount::changed, &engine, [&] {
        auto state = server->status();
        std::cout << "fixture-state " << timeline.elapsed() << ' '
                  << state.value("state", "form").toString().toStdString()
                  << ' '
                  << (server->issue().isEmpty() ? "ok"
                                                : server->issue().toStdString())
                  << ' ' << state.contains("code") << ' ' << server->waiting()
                  << std::endl;
      });
    }
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    QVERIFY(session.load(engine));
    auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(w);
    QTRY_VERIFY(w->isExposed());
    const Form form{w};
    w->resize(1036, 770);
    w->setProperty("section", 5);
    form.click("openServer");
    QTRY_VERIFY(server->active());
    auto enter = [&](const QString &pin) {
      if (cfg.contains("link") && pin == cfg["pin"].toString()) {
        QVERIFY(QMetaObject::invokeMethod(form.item("serviceLogin"), "applyLink",
                                          Q_ARG(QString, cfg["link"].toString())));
        QCOMPARE(form.item("serverUrl")->property("text").toString(), origin);
        QCOMPARE(form.item("serverPin")->property("text").toString(), pin);
      } else {
        form.item("serverUrl")->setProperty("text", origin);
        form.item("serverPin")->setProperty("text", pin);
      }
      form.item("serverLogin")->setProperty("text", cfg["login"].toString());
      form.item("serverSecret")
          ->setProperty("text", cfg["password"].toString());
      form.click("serverSubmit");
      QVERIFY(form.item("serverSecret")->property("text").toString().isEmpty());
    };
    enter(QString(43, 'A'));
    QTRY_COMPARE_WITH_TIMEOUT(server->issue(), QString("pin"), 15000);
    QVERIFY(!server->client && !home.account && !starts);
    enter(cfg["pin"].toString());
    auto field = [&](const QString &name) {
      return server->status().value(name).toString();
    };
    QTRY_COMPARE_WITH_TIMEOUT(field("state"), QString("online"), 20000);
    QVERIFY(!home.account && !starts);
    if (interrupt) {
      form.click("manageCode");
      QTRY_VERIFY_WITH_TIMEOUT(!field("code").isEmpty(), 10000);
      const auto code = field("code");
      const auto ticket = server->ticket();
      const auto device = field("device");
      std::cout << "fixture-suspend" << std::endl;
      QTRY_COMPARE_WITH_TIMEOUT(field("state"), QString("offline"), 15000);
      QVERIFY(field("code").isEmpty() && field("device").isEmpty());
      QVERIFY(!form.item("manageCode")->isVisible() &&
              !form.item("helpCode")->isVisible());
      QVERIFY(!server->decide("cancel_assist", ticket));
      QVERIFY(!home.account && !starts && !server->waiting());
      std::cout << "fixture-offline" << std::endl;
      QTRY_COMPARE_WITH_TIMEOUT(field("state"), QString("online"), 15000);
      QVERIFY(field("code") == code && field("device") == device);
      QVERIFY(!server->decide("cancel_assist", ticket));
      form.click("manageCode");
      QTRY_VERIFY_WITH_TIMEOUT(field("code").isEmpty(), 10000);
      form.click("leaveServer");
      QTRY_VERIFY(!server->active() && !server->client && !starts);
      QVERIFY(!home.account && server->status().isEmpty() &&
              warnings.isEmpty());
      return;
    }
    if (expiry) {
      QElapsedTimer clock;
      clock.start();
      form.click("manageCode");
      QTRY_VERIFY_WITH_TIMEOUT(!field("code").isEmpty(), 10000);
      QTRY_VERIFY_WITH_TIMEOUT(field("code").isEmpty(), 315000);
      QVERIFY(clock.elapsed() >= 298000 && clock.elapsed() < 315000);
      QVERIFY(!form.item("helpCode")->isVisible());
      QVERIFY(!starts && !home.account && field("state") == "online");
      form.click("manageCode");
      QTRY_VERIFY_WITH_TIMEOUT(!field("code").isEmpty(), 10000);
      form.click("leaveServer");
      QTRY_VERIFY(!server->active() && !server->client && !starts);
      QVERIFY(!home.account && server->status().isEmpty() &&
              warnings.isEmpty());
      return;
    }
    if (temporary) {
      form.click("manageCode");
      QTRY_VERIFY_WITH_TIMEOUT(!field("code").isEmpty(), 10000);
      auto canceled = field("code");
      form.click("manageCode");
      QTRY_VERIFY_WITH_TIMEOUT(field("code").isEmpty(), 10000);
      form.click("manageCode");
      QTRY_VERIFY_WITH_TIMEOUT(!field("code").isEmpty(), 10000);
      QVERIFY(field("code") != canceled);
      const auto first = field("code");
      const auto previous = server->ticket();
      form.click("helpInviteRefresh");
      QTRY_VERIFY_WITH_TIMEOUT(!field("code").isEmpty() && field("code") != first &&
                               !server->waiting(), 10000);
      QVERIFY(server->command("refresh_assist", previous).isEmpty());
    }
    // The driver consumes this line without logging it.
    std::cout << "fixture-ready " << field("device").toStdString() << ' '
              << (temporary ? field("code").toStdString() : "-") << std::endl;
    if (reconnect) {
      // Only this disposable workspace's public test identity and a synthetic
      // LAN beacon. The real account route proof travels over WebRTC.
      const auto card = loadHostKey(home.state);
      QVERIFY(card);
      const auto beacon = zeph::lan::presence(*card, 0xc0a85876u, 48730, 2900);
      const auto data = QByteArray(reinterpret_cast<const char *>(beacon.data()),
                                   int(beacon.size()));
      std::cout << "fixture-card " << card->publicId() << ' '
                << data.toHex().constData() << std::endl;
    }
    QVERIFY(std::getline(std::cin, input));
    auto key = QString::fromStdString(input).trimmed();
    QVERIFY(key.size() == 43);
    if (!temporary && cfg["autoEnroll"].toBool()) {
      QVERIFY(field("pendingKey").isEmpty());
    } else if (!temporary) {
      QTRY_VERIFY_WITH_TIMEOUT(field("pendingKey") == key, 20000);
      form.click("reviewAccountKey");
      QVERIFY(server->reviewing() && field("pendingKey") == key);
      form.click("confirmAccountKey");
    }
    if (!personal) {
      QTRY_VERIFY_WITH_TIMEOUT(field("incomingKey") == key, 25000);
      QVERIFY(!starts && !home.account && !session.busy());
      QVERIFY(server->status().value("temporary").toBool() == temporary);
      QCOMPARE(server->status().value("watchOnly").toBool(), assistWatch);
      if (assistWatch)
        QCOMPARE(server->command("accept", server->ticket())["limit"].toInt(),
                 int(zeph::viewingRights));
    }
    if (reconnect) {
      if (viewOnly) {
        // A refused account request has no media grant. The Mac may
        // select this device again without entering a password.
        const auto refused = server->request;
        const auto oldTicket = server->ticket();
        QVERIFY(!refused.isEmpty() && !oldTicket.isEmpty());
        form.click("denyConnection");
        // Both clients poll independently. A retry can replace the
        // request before Qt paints the short-lived idle state. Require
        // the new session id, not an intermediate frame or just the key.
        QTRY_VERIFY_WITH_TIMEOUT(!server->request.isEmpty() &&
                                     server->request != refused &&
                                     field("incomingKey") == key &&
                                     !server->waiting(),
                                 25000);
        QVERIFY(!starts && !home.account && !session.busy());
        QVERIFY(server->command("accept", oldTicket).isEmpty());
        QCOMPARE(server->command("accept", server->ticket())["session"].toString(),
                 server->request);
      }
      if (!personal)
        form.click("acceptConnection");
      const auto count = AccountRound::count(viewOnly, personal);
      for (int n = 1; n <= count; ++n) {
        if (n > 1 && !AccountRound::get(viewOnly, n, personal).quick) {
          // No new scope may be accepted on the strength of a past grant.
          QTRY_COMPARE_WITH_TIMEOUT(field("incomingKey"), key, 30000);
          QVERIFY(starts == n - 1 && !server->waiting());
          form.click("acceptConnection");
        }
        QTRY_VERIFY_WITH_TIMEOUT(starts >= n || workerResult, 30000);
        if (n < count) {
          QTRY_VERIFY_WITH_TIMEOUT(workerResult || (server->active() &&
                                   !session.busy() && field("state") == "online"), 30000);
          QCOMPARE(workerResult.load(), 0);
          QCOMPARE(starts.load(), n);
          QVERIFY(!session.resumable() && !home.account && !home.trustedOnly);
          QVERIFY(session.idleAccess() && session.canReview());
          QCOMPARE(session.standbyGrants()["control"].toInt(), viewOnly ? 0 : 1);
          QCOMPARE(session.standbyGrants()["watch"].toInt(), viewOnly ? 1 : 0);
          QVERIFY(!w->findChild<QObject *>("accountDialog")->property("visible").toBool());
          QVERIFY(!form.item("pairMac")->isVisible() && !form.item("readyRemote")->isVisible());
          if (personal && n >= 2) {
            // The device owner changes the Windows switch, no viewer override.
            const auto devices = session.devices();
            QCOMPARE(devices.size(), 1);
            const auto device = devices.first().toMap();
            const auto ticket = device.value("ticket").toString();
            if (n == 2)
              QVERIFY(session.grantAgent(ticket, true));
            else if (n == 3)
              QVERIFY(session.limitDevice(ticket, zeph::personalRights & ~zeph::Forward,
                                          zeph::LocalGrant::defaults | zeph::CaptureWindow));
            else {
              QVERIFY(session.grantAgent(ticket, false));
              const auto fresh = session.devices().first().toMap()["ticket"].toString();
              QVERIFY(session.limitDevice(fresh, zeph::personalRights, zeph::LocalGrant::defaults));
            }
          }
          std::cout << "fixture-returned " << n << std::endl;
        }
      }
      QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 15000);
      QCOMPARE(workerResult.load(), 0);
      QVERIFY(!home.account && !server->active() && session.devices().isEmpty());
      QVERIFY(loadTrust(home.state, TrustDomain::Account).entries.empty());
      QVERIFY(warnings.isEmpty());
      return;
    }
    if (deny) {
      form.click("denyConnection");
      QTRY_COMPARE_WITH_TIMEOUT(field("state"), QString("online"), 15000);
      QVERIFY(!starts && !home.account && field("incomingKey").isEmpty());
      if (temporary) {
        QVERIFY(field("code").isEmpty() && !form.item("helpCode")->isVisible());
        form.click("manageCode");
        QTRY_VERIFY_WITH_TIMEOUT(!field("code").isEmpty(), 10000);
      }
      form.click("leaveServer");
      QTRY_VERIFY(!server->active());
    } else {
      form.click("acceptConnection");
      QTRY_COMPARE_WITH_TIMEOUT(starts.load(), 1, 15000);
      QVERIFY(verified);
    }
    QTRY_VERIFY(!session.busy() && !server->active());
    QVERIFY(!home.account && !server->client && home.address.empty());
    QVERIFY(server->status().isEmpty() && warnings.isEmpty());
    QCOMPARE(starts.load(), deny ? 0 : 1);
  }
  void deviceLimits() {
    using namespace zeph;
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    LocalTrust trust;
    const auto now = utcSeconds();
    const std::string key(64, 'C');
    QVERIFY(trust.rememberPersonal(key, LocalGrant::owner(now), now));
    QVERIFY(saveTrust(home.state, trust));
    HostWorkspaceModel session(home, {});
    QVERIFY(session.setPreference("language", "en"));
    QQmlApplicationEngine engine;
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    QVERIFY(session.load(engine));
    auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(w);
    w->resize(1036, 806);
    QTRY_VERIFY(w->isExposed());
    const Form form{w};
    auto *dialog = w->findChild<QObject *>("limitDialog");
    QVERIFY(dialog);
    form.click("nav3");
    form.click("settingsTab_permissions");
    auto edit = [&] {
      form.click("trustDetails0");
      QTRY_VERIFY(form.item("deviceLimits") && form.item("deviceLimits")->isVisible());
      form.click("deviceLimits");
      QTRY_VERIFY(dialog->property("visible").toBool());
      QTRY_VERIFY(form.item("limitRead") && form.item("limitRead")->isVisible());
    };
    auto stored = [&] { return loadTrust(home.state).entries.at(key); };
    auto ticket = [&] { return session.devices().first().toMap()["ticket"].toString(); };
    edit();
    if (QTest::currentTestFailed())
      return;
    QCOMPARE(dialog->property("scope").toUInt(), personalRights);
    QVERIFY(!form.item("limitsSave")->isEnabled());
    form.click("limitRead");
    QVERIFY(!form.item("limitFilePaste")->isEnabled() &&
            !form.item("limitFilePaste")->property("on").toBool());
    QVERIFY(!form.item("limitWrite")->property("on").toBool());
    form.click("limitsCancel");
    QTRY_VERIFY(!dialog->property("visible").toBool());
    QVERIFY(stored() == LocalGrant::owner(now));
    edit();
    if (QTest::currentTestFailed())
      return;
    const auto previous = ticket();
    form.click("limitRead");
    form.click("limitTcp");
    form.click("limitsSave");
    QTRY_VERIFY(!dialog->property("visible").toBool());
    QCOMPARE(stored().rights, personalRights & ~(FileSend | ClipFile | Forward));
    QCOMPARE(stored().options, uint32_t(LocalGrant::Personal | LocalGrant::OpenDocuments));
    QVERIFY(!session.limitDevice(previous, personalRights, LocalGrant::defaults));
    QVERIFY(!session.limitDevice(ticket(), knownRights, LocalGrant::defaults));
    QVERIFY(!session.limitDevice(ticket(), standard, LocalGrant::defaults));
    edit();
    if (QTest::currentTestFailed())
      return;
    QVERIFY(!form.item("limitRead")->property("on").toBool());
    form.click("limitsReset");
    form.click("limitsSave");
    QTRY_VERIFY(!dialog->property("visible").toBool());
    QVERIFY(stored() == LocalGrant::owner(now));
    QVERIFY(session.grantAgent(ticket(), true));
    QVERIFY(session.limitDevice(ticket(), personalRights, LocalGrant::defaults | CaptureWindow));
    QCOMPARE(stored().rights, personalRights | (interactiveAgent & ~CaptureWindow));
    form.click("trustDetails0");
    QTRY_VERIFY(form.item("allowDeviceAgent") && form.item("allowDeviceAgent")->isVisible());
    form.click("allowDeviceAgent");
    // Unified preview: toggling Agent updates the draft without saving yet.
    QVERIFY(stored().agentEnabled());
    QTRY_VERIFY(form.item("trustSave") && form.item("trustSave")->isVisible() &&
                form.item("trustSave")->isEnabled());
    // Round-trip through Advanced limits and back preserves the Agent draft.
    form.click("deviceLimits");
    QTRY_VERIFY(dialog->property("visible").toBool());
    QVERIFY(!dialog->property("effectiveAgent").toBool());
    form.click("limitsBack");
    QTRY_VERIFY(!dialog->property("visible").toBool());
    QTRY_VERIFY(form.item("trustSave") && form.item("trustSave")->isVisible() &&
                form.item("trustSave")->isEnabled());
    form.click("trustSave");
    QTRY_VERIFY(!stored().agentEnabled());
    QVERIFY(session.grantAgent(ticket(), true));
    QVERIFY(!(stored().rights & CaptureWindow));
    edit();
    if (QTest::currentTestFailed())
      return;
    form.click("limitInput");
    QCOMPARE(dialog->property("scope").toUInt(), viewingRights);
    form.click("limitDesktop");
    QVERIFY(!form.item("limitFusion")->isEnabled());
    form.click("limitsSave");
    QTRY_VERIFY(!dialog->property("visible").toBool());
    QCOMPARE(stored().rights, uint32_t(Fusion));
    QVERIFY(!stored().agentEnabled() && !session.grantAgent(ticket(), true));
    QVERIFY(session.limitDevice(ticket(), Desktop | Input, LocalGrant::Personal));
    form.click("trustDetails0");
    QTRY_VERIFY(form.item("allowDeviceAgent") && form.item("allowDeviceAgent")->isVisible());
    auto *agent = form.item("allowDeviceAgent");
    QVERIFY(!agent->isEnabled() && !agent->property("on").toBool());
    QVERIFY(agent->property("caption").toString().contains("Advanced limits"));
    QVERIFY(form.item("deviceLimits") && form.item("deviceLimits")->isEnabled());
    form.click("trustCancel");
    QVERIFY(warnings.isEmpty());
  }
  void trustReview() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    const std::string mac(64, 'A');
    zeph::LocalTrust trust;
    QVERIFY(trust.remember(mac, zeph::Desktop | zeph::Input | zeph::Audio,
                           zeph::utcSeconds()));
    QVERIFY(saveTrust(home.state, trust));
    HostWorkspaceModel session(home, {});
    QVERIFY(session.setPreference("language", "en"));
    QStringList warnings;
    QQmlApplicationEngine engine;
    connect(&engine, &QQmlEngine::warnings, &engine,
            [&](const QList<QQmlError> &messages) {
              for (auto &m : messages)
                warnings << m.toString();
            });
    QVERIFY(session.load(engine));
    auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(w);
    QTRY_VERIFY(w->isExposed());
    auto *popup = w->findChild<QObject *>("trustDialog");
    QVERIFY(popup);
    const Form form{w};
    form.click("nav3");
    form.click("settingsTab_permissions");
    for (bool revoke : {false, true}) {
      if (revoke)
        form.click("trustDetails0");
      else
        form.click("trustedDevice0Heading", "trustedDevice0");
      QTRY_VERIFY(popup->property("visible").toBool());
      QCOMPARE(popup->property("rights").toUInt(),
               uint32_t(zeph::Desktop | zeph::Input));
      const auto text = popup->property("permissions").toString();
      QVERIFY(text.contains("Desktop") && text.contains("Keyboard") &&
              !text.contains("Fusion") && !text.contains("Audio"));
      QTRY_VERIFY(form.item("trustRevoke") &&
                  form.item("trustRevoke")->isVisible());
      const auto pos =
          form.item("trustRevoke")
              ->mapToScene(form.item("trustRevoke")->boundingRect().center());
      form.click("trustRevoke");
      QTRY_VERIFY(popup->property("confirming").toBool());
      QTRY_VERIFY(form.item("trustConfirm") &&
                  form.item("trustConfirm")->isVisible());
      QTRY_VERIFY(
          !form.item("trustConfirm")
               ->contains(form.item("trustConfirm")->mapFromScene(pos)));
      QCOMPARE(loadTrust(home.state).entries.size(), size_t(1));
      form.click(revoke ? "trustConfirm" : "trustCancel");
      QTRY_VERIFY(!popup->property("visible").toBool());
      QCOMPARE(loadTrust(home.state).entries.size(), size_t(!revoke));
    }
    QVERIFY(!session.busy() && !session.announcing() &&
            session.devices().isEmpty());
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
  }
  void idleTrustExpiry() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    zeph::LocalTrust trust;
    const auto now = zeph::utcSeconds();
    const auto stop = now + 2;
    QVERIFY(trust.remember(std::string(64, 'A'), zeph::Desktop,
                           stop - 7 * 86400, 7));
    QVERIFY(trust.remember(std::string(64, 'B'), zeph::Fusion, now, -1));
    QVERIFY(saveTrust(home.state, trust));
    HostWorkspaceModel session(home, {});
    QCOMPARE(session.devices().size(), 2);
    const auto first = [&] { return session.devices().first().toMap(); };
    QCOMPARE(first()["validUntil"].toLongLong(), stop);
    QCOMPARE(first()["days"].toInt(), 1);
    auto old = first()["ticket"].toString();
    QVERIFY(!session.busy());
    QTRY_COMPARE_WITH_TIMEOUT(first()["validUntil"].toLongLong(), 0, 4800);
    QCOMPARE(first()["grants"].toUInt(), 0u);
    QCOMPARE(first()["days"].toInt(), 0);
    QCOMPARE(session.devices().last().toMap()["validUntil"].toLongLong(), -1);
    QCOMPARE(session.devices().last().toMap()["grants"].toUInt(),
             uint32_t(zeph::Fusion));
    QVERIFY(!session.revokeTrust(old));
    QCOMPARE(loadTrust(home.state).entries.size(), size_t(2));
  }
  void trustRevalidation() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    const std::string first(64, 'A'), second = first.substr(0, 63) + "B";
    auto now = zeph::utcSeconds();
    zeph::LocalTrust trust;
    QVERIFY(trust.remember(first, zeph::Desktop, now - 60));
    QVERIFY(trust.remember(second, zeph::Fusion, now - 30));
    QVERIFY(saveTrust(home.state, trust));
    HostWorkspaceModel session(home, [&] {
      while (!home.cancel.load())
        std::this_thread::sleep_for(5ms);
      return 0;
    });
    auto ticket = [&] {
      return session.devices().first().toMap()["ticket"].toString();
    };
    QCOMPARE(session.devices().size(), 2);
    auto old = ticket();
    QVERIFY(!old.isEmpty());
    session.refresh();
    QVERIFY(!session.revokeTrust(old));
    QVERIFY(!session.revokeTrust(QString::fromStdString(first)));
    QVERIFY(trust.remember(first, zeph::Desktop | zeph::Fusion, now));
    QVERIFY(saveTrust(home.state, trust));
    QVERIFY(
        !session.revokeTrust(ticket())); // changed under an open confirmation
    QCOMPARE(loadTrust(home.state).entries.size(), size_t(2));
    auto fresh = ticket();
    QVERIFY(session.share(true, "10.9.8.7:48730"));
    QVERIFY(!session.revokeTrust(fresh));
    session.stop();
    QTRY_VERIFY(!session.busy());
    QVERIFY(!session.revokeTrust(fresh));
    QVERIFY(session.revokeTrust(ticket()));
    auto live = loadTrust(home.state);
    QVERIFY(!live.entries.contains(first) && live.entries.contains(second));
    live.entries.at(second).since = now - zeph::LocalGrant::lifetime;
    QVERIFY(saveTrust(home.state, live));
    session.refresh();
    QCOMPARE(session.devices().first().toMap()["days"].toInt(), 0);
    QCOMPARE(session.devices().first().toMap()["grants"].toUInt(), 0u);
    QVERIFY(session.revokeTrust(ticket()));
    QVERIFY(loadTrust(home.state).entries.empty());
  }
  void appPolicy() {
    HostOptions opts;
    using App = ScopeApplication;
    auto apps = syntheticApps(opts);
    auto &tool = apps.at(0), &framed = apps.at(1), &offline = apps.at(2);
    QVERIFY(!tool.set(opts, App::Count, true));
    QVERIFY(!tool.set(opts, App::Capture, true));
    QVERIFY(!offline.set(opts, App::Inspect, true));
    QVERIFY(!offline.set(opts, App::Deny, true));
    QVERIFY(offline.set(opts, App::NoLaunch, true));
    QVERIFY(tool.set(opts, App::Inspect, true));
    QVERIFY(tool.set(opts, App::Capture, true));
    QVERIFY(!scopeVerified({}, opts, {}));
    QVERIFY(scopeVerified({}, opts, apps));
    QVERIFY(tool.set(opts, App::Deny, true));
    QVERIFY(!tool.set(opts, App::Inspect, true));
    QVERIFY(opts.agentCapture.empty() && opts.agentAllow.empty());
    QVERIFY(tool.set(opts, App::Deny, false));
    QVERIFY(!opts.agentAllow.contains(toolPath));
    QVERIFY(framed.set(opts, App::Inspect, true));
    QVERIFY(!framed.set(opts, App::Capture, true));
    auto fake = opts;
    fake.agentCapture.insert(framedPath);
    QVERIFY(!scopeVerified(opts, fake, apps));
    QVERIFY(framed.set(fake, App::Capture, false));
    opts.hide.insert(L"legacy");
    opts.noLaunch.insert(L"legacy");
    QVERIFY(apps[3].access(opts).inherited);
    QVERIFY(!apps[3].set(opts, App::Hidden, false));
    QVERIFY(!apps[3].set(opts, App::NoLaunch, false));
    QVERIFY(apps[4].set(opts, App::Hidden, false));
    QVERIFY(apps[4].set(opts, App::NoLaunch, false));
    QVERIFY(!apps[3].access(opts).inherited);
    const App gone{L"", L"removed", framedPath, false, false, true};
    QVERIFY(gone.set(opts, App::Inspect, false));
    QVERIFY(!gone.set(opts, App::Inspect, true));
    QVERIFY(!gone.set(opts, App::Hidden, true));
    QVERIFY(scopeVerified(fake, opts, {}));
    QVERIFY(tool.matches(L"tool.exe") && tool.matches(L"测试"));
  }
  void applicationPins() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    QuickScope scope(home, syntheticApps);
    QVERIFY(!scope.togglePin("tool"));
    scope.browse();
    QTRY_COMPARE(scope.library().size(), 5);
    QVERIFY(!scope.togglePin("missing") && scope.togglePin("tool"));
    QSignalSpy notices(&scope, &QuickScope::adminNotice);
    scope.runAsAdministrator("tool"); // synthetic rows have no Shell identity
    QCOMPARE(notices.size(), 1);
    QCOMPARE(notices.first().first().toString(), QStringLiteral("unavailable"));
    QCOMPARE(scope.pinned(), QStringList{"tool"});
    QSignalSpy changed(&scope, &QuickScope::recentChanged);
    home.openedApp(L"calc", L"Calculator");
    home.openedApp(L"tool", L"Tool");
    home.openedApp(L"calc", L"Calculator");
    scope.publishRecent();
    scope.publishRecent();
    QCOMPARE(changed.size(), 1);
    QCOMPARE(scope.recentApps().first().toMap()["title"].toString(), "Calculator");
    QCOMPARE(scope.recent(), QStringList({"calc", "tool"}));
    QuickScope restored(home, syntheticApps);
    QCOMPARE(restored.pinned(), scope.pinned());
    QVERIFY(!std::filesystem::exists(home.state / L"workspace.dat"));
    QVERIFY(!scope.active() && scope.togglePin("tool") && scope.pinned().isEmpty());
  }
  void scopeCommit() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    std::atomic<int> scans{};
    std::atomic<bool> missing{};
    HostWorkspaceModel session(
        home, [] { return 0; },
        [&](const auto &options) {
          ++scans;
          auto rows = syntheticApps(options);
          if (missing)
            rows[0].live = false;
          return rows;
        });
    auto *scope = session.scope();
    QCOMPARE(scans.load(), 0);
    QVERIFY(session.editApps());
    QVERIFY(!session.editApps() && !session.share(true, "10.0.0.1") &&
            !session.setPreference("language", "en"));
    QTRY_VERIFY(!scope->loading());
    QCOMPARE(scope->apps().size(), 5);
    QVERIFY(!scope->dirty() && scope->active());
    auto ticket = [&] { return scope->item()["ticket"].toString(); };
    const auto old = ticket();
    scope->search("CALC");
    QCOMPARE(scope->apps().size(), 1);
    QVERIFY(!scope->change(old, "deny", true));
    QVERIFY(scope->change(ticket(), "inspect", true));
    QVERIFY(!scope->change(ticket(), "capture", true));
    scope->search("none");
    QVERIFY(scope->item().isEmpty() && scope->current() < 0);
    QVERIFY(!scope->choose(0));
    scope->cancel();
    QVERIFY(!scope->active() && !scope->dirty());
    QVERIFY(!std::filesystem::exists(home.state / L"workspace.dat"));
    QVERIFY(session.editApps());
    QTRY_VERIFY(!scope->loading());
    QVERIFY(!scope->change(old, "deny", true));
    QVERIFY(!scope->change(ticket(), "invalid", true));
    QVERIFY(scope->change(ticket(), "hidden", true));
    QVERIFY(scope->change(ticket(), "inspect", true));
    QVERIFY(scope->change(ticket(), "capture", true));
    missing = true;
    scope->save();
    QVERIFY(scope->saving() && !scope->choose(1));
    QTRY_COMPARE(scope->error(), QString("changed"));
    QVERIFY(!std::filesystem::exists(home.state / L"workspace.dat"));
    missing = false;
    scope->save();
    QTRY_VERIFY(!scope->active());
    auto loaded = HostOptions::load(home.state);
    QVERIFY(loaded.hide.contains(L"tool") &&
            loaded.agentAllow.contains(toolPath) &&
            loaded.agentCapture.contains(toolPath));
    QVERIFY(loaded == home.prefs);
    QCOMPARE(scans.load(), 4);
    QVERIFY(session.editApps());
    QTRY_VERIFY(!scope->loading());
    QVERIFY(scope->change(ticket(), "deny", true));
    loaded.theme = L"dark";
    QVERIFY(loaded.store(home.state));
    scope->save();
    QCOMPARE(scope->error(), QString("conflict"));
    QVERIFY(HostOptions::load(home.state) == loaded);
    QVERIFY(home.prefs == loaded);
    QVERIFY(!scope->change(ticket(), "deny", false));
    scope->refresh();
    QVERIFY(!scope->loading());
    scope->cancel();
    QVERIFY(session.editApps());
    QTRY_VERIFY(!scope->loading());
    QVERIFY(scope->change(ticket(), "capture", false));
    scope->save();
    QVERIFY(!scope->active());
    loaded.agentCapture.clear();
    QVERIFY(HostOptions::load(home.state) == loaded);
  }
  void changedLocalPolicy() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    std::atomic<int> starts{};
    HostWorkspaceModel session(home, [&] { return ++starts; }, syntheticApps);
    QSignalSpy notices(&session, &HostWorkspaceModel::notice);
    auto newer = home.prefs;
    newer.agentDeny.insert(toolPath);
    QVERIFY(newer.store(home.state));
    QVERIFY(!session.setPreference("compact", true));
    QVERIFY(HostOptions::load(home.state) == newer && home.prefs == newer);
    newer.hide.insert(L"tool");
    QVERIFY(newer.store(home.state));
    QVERIFY(!session.share(true, "10.0.0.1:48730"));
    QVERIFY(!session.busy() && home.address.empty());
    QCOMPARE(starts.load(), 0);
    QVERIFY(home.prefs == newer);
    QCOMPARE(notices.count(), 2);
    for (const auto &notice : notices)
      QCOMPARE(notice.at(0).toString(), QString("conflict"));
    QVERIFY(session.setPreference("compact", true));
    newer.compact = true;
    QVERIFY(HostOptions::load(home.state) == newer);
  }
  void cancelledScopeScan() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    std::atomic<int> scans{};
    HostWorkspaceModel session(home, {},
                               [&](const HostOptions &prefs) -> ScopeCatalog {
                                 int ordinal = ++scans;
                                 if (ordinal == 1)
                                   return {};
                                 if (ordinal == 3)
                                   throw std::runtime_error("unavailable");
                                 return syntheticApps(prefs);
                               });
    QVERIFY(session.editApps());
    auto *scope = session.scope();
    scope->cancel();
    QVERIFY(session.editApps());
    QTRY_COMPARE(scope->apps().size(), 5);
    QCOMPARE(scans.load(), 2);
    scope->refresh();
    QTRY_COMPARE(scope->error(), QString("load"));
    scope->refresh();
    QTRY_VERIFY(!scope->loading());
    QVERIFY(scope->error().isEmpty());
    QVERIFY(scope->change(scope->item()["ticket"].toString(), "inspect", true));
    scope->save();
    QVERIFY(scope->saving());
    scope->cancel();
    QTRY_COMPARE(scans.load(), 5);
    QVERIFY(!scope->active() && scope->apps().isEmpty());
    QVERIFY(!std::filesystem::exists(home.state / L"workspace.dat"));
  }
  void scopeInteraction() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    HostWorkspaceModel session(home, {}, syntheticApps);
    auto *scope = session.scope();
    QStringList warnings;
    QQmlApplicationEngine engine;
    connect(&engine, &QQmlEngine::warnings, &engine,
            [&](const QList<QQmlError> &messages) {
              for (auto &m : messages)
                warnings << m.toString();
            });
    QVERIFY(session.load(engine));
    auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(w);
    QTRY_VERIFY(w->isExposed());
    const Form form{w};
    auto *popup = w->findChild<QObject *>("appScopeDialog");
    QVERIFY(popup);
    auto *commands = w->findChild<QObject *>("hostCommands");
    QVERIFY(commands);
    for (auto language : {"en", "zh-Hant", "zh-Hans"}) {
      QVERIFY(session.setPreference("language", language));
      const bool english = QString(language) == "en";
      w->resize(english ? 812 : 1036, 555);
      w->setProperty("section", 2);
      form.click("agentScopeButton");
      QTRY_VERIFY(popup->property("visible").toBool());
      QTRY_VERIFY(!scope->loading());
      QTRY_COMPARE(scope->apps().size(), 5);
      QTRY_VERIFY(form.item("scope_inspect") && form.item("scope_capture"));
      QTest::keyClick(w, Qt::Key_K, Qt::ControlModifier);
      QTest::keyClick(w, Qt::Key_L, Qt::ControlModifier);
      QVERIFY(!commands->property("visible").toBool());
      QCOMPARE(w->property("section").toInt(), 2);
      // When a new result is selected during a press, releasing cannot
      // grant access to the newly selected program.
      form.settle();
      auto *inspect = form.item("scope_inspect");
      auto point =
          inspect->mapToScene(inspect->boundingRect().center()).toPoint();
      QTest::mousePress(w, Qt::LeftButton, {}, point);
      QVERIFY(inspect->property("pressed").toBool());
      QVERIFY(scope->choose(1));
      QTest::mouseRelease(w, Qt::LeftButton, {}, point);
      QVERIFY(!scope->dirty());
      QVERIFY(scope->choose(0));
      QVERIFY(!form.item("scope_capture")->isEnabled());
      form.click("scope_inspect");
      QTRY_VERIFY(form.item("scope_capture")->isEnabled());
      form.click("scope_capture");
      QVERIFY(scope->item()["capture"].toBool());
      form.click("scope_deny");
      QVERIFY(!scope->item()["capture"].toBool() &&
              !form.item("scope_inspect")->isEnabled());
      QVERIFY(form.item("scopeQuery"));
      form.item("scopeQuery")->setProperty("text", "CALC");
      QTRY_COMPARE(scope->apps().size(), 1);
      form.click("scope_inspect");
      QVERIFY(scope->item()["framed"].toBool() &&
              !form.item("scope_capture")->isEnabled());
      form.item("scopeQuery")->setProperty("text", "");
      QTRY_COMPARE(scope->apps().size(), 5);
      form.click("scopeAppTab");
      form.click("scope_hidden");
      QVERIFY(scope->item()["hidden"].toBool());
      form.click("scopeCancel");
      QTRY_VERIFY(!scope->active() && !popup->property("visible").toBool());
      QVERIFY(home.prefs.agentAllow.empty() && home.prefs.hide.empty());
    }
    w->setProperty("section", 1);
    auto *browser = form.item("hostAppBrowser");
    auto *search = form.item("appSearch");
    QVERIFY(browser && search);
    QTRY_VERIFY(!scope->scanning() && scope->library().size() == 5);
    search->forceActiveFocus();
    QTRY_VERIFY(search->hasActiveFocus());
    QTest::keyClick(w, Qt::Key_Down);
    QTRY_COMPARE(browser->property("selectedIndex").toInt(), 0);
    QTest::keyClick(w, Qt::Key_Down);
    QTRY_COMPARE(browser->property("selectedIndex").toInt(), 1);
    search->setProperty("text", "CALC");
    QTRY_COMPARE(browser->property("selectedIndex").toInt(), 0);
    QTest::keyClick(w, Qt::Key_Return);
    QTRY_VERIFY(scope->active() && !scope->loading());
    QTRY_COMPARE(scope->apps().size(), 1);
    QCOMPARE(scope->item()["label"].toString(), QStringLiteral("Calculator"));
    form.click("scopeCancel");
    QTRY_VERIFY(!scope->active() && !popup->property("visible").toBool());
    search->setProperty("text", "");
    form.click("appScopeButton");
    QTRY_VERIFY(scope->active() && !scope->loading());
    form.click("scope_noLaunch");
    form.click("scopeAgentTab");
    form.click("scope_inspect");
    form.click("scopeSave");
    QTRY_VERIFY(!scope->active() && !popup->property("visible").toBool());
    auto loaded = HostOptions::load(home.state);
    QVERIFY(loaded.agentAllow.contains(toolPath) &&
            loaded.noLaunch.contains(L"tool"));
    QVERIFY(loaded.agentCapture.empty() && loaded.hide.empty());
    QVERIFY(!session.busy() && !session.announcing() && home.address.empty());
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
  }
  void consentIsolation() {
    using namespace zeph;
    ConsentChannel channel;
    const auto a = channel.begin(L"AA / BB", knownRights, true, L"", 10, true);
    QVERIFY(a);
    QVERIFY(!channel.visible(100));
    QVERIFY(channel.visible(1300));
    ConsentChannel::Decision office{standard, true};
    QVERIFY(!channel.submit(a, 1300, office)); // no peer confirmation
    channel.confirm(a, true, true, 1301, true, true, true);
    QVERIFY(!channel.visible(1301)->documentRequest);
    QVERIFY(!channel.visible(1301)->hd);
    QVERIFY(channel.visible(1301)->returning);
    QVERIFY(!channel.submit(a, 1301, office)); // watch may not elevate
    QVERIFY(channel.submit(a, 1301, {Desktop | Fusion}));
    QVERIFY(!channel.submit(a, 1302, {}));
    QVERIFY(channel.decision(a)->scope == (Desktop | Fusion));
    channel.close(a);
    auto b = channel.begin(L"CC / DD", standard, true, L"", 1400, false);
    channel.confirm(b, false, false, 1410, true, true);
    QVERIFY(!channel.visible(1410)->hd);
    QVERIFY(!channel.visible(1410)->returning);
    QVERIFY(!channel.submit(a, 1411, {Desktop}));
    QVERIFY(!channel.submit(b, 1412, office)); // temporary device
    QVERIFY(!channel.submit(b, 1412, {standard | Audio}));
    QVERIFY(!channel.submit(b, 1412, {standard, false, true}));
    QVERIFY(!channel.submit(b, 91400, {standard}));
    QVERIFY(!channel.visible(91400));
    channel.close(b);
    b = channel.begin(L"CC / DD", knownRights, true, L"", 42, false);
    channel.confirm(b, true, false, 100, true, false, false, standard | ClipText);
    auto onlyText = channel.visible(100);
    QVERIFY(onlyText && onlyText->oneUse && onlyText->returning && !onlyText->offerTrust);
    QCOMPARE(onlyText->maximum, standard | ClipText);
    QVERIFY(!channel.submit(b, 101, {standard | Audio}));
    QVERIFY(!channel.submit(b, 102, {standard, true}));
    QVERIFY(channel.submit(b, 103, {standard | ClipText}));
    channel.close(b);
    b = channel.begin(L"CC / DD", knownRights, true, L"", 42, false);
    channel.confirm(b, true, false, 100, false, false, true);
    QVERIFY(channel.visible(100)->documentRequest);
    QVERIFY(!channel.decision(b));
    ConsentChannel::Decision sendDocs{standard};
    sendDocs.documents = true;
    QVERIFY(!channel.submit(b, 101, sendDocs));
    sendDocs.scope |= FileReceive;
    QVERIFY(channel.submit(b, 102, sendDocs));
    QVERIFY(!channel.decision(b)->persist && !channel.decision(b)->writeback);
    channel.close(b);
    b = channel.begin(L"CC / DD", knownRights, true, L"personal", 42, false);
    channel.confirm(b, true, false, 100);
    office.scope |= fileRights | Audio;
    office.persist = fileRights;
    QVERIFY(!channel.submit(b, 111, office));
    office.persist = Audio;
    office.days = 88;
    QVERIFY(!channel.submit(b, 112, office));
    office.days = 90;
    office.scope |= Forward;
    QVERIFY(!channel.submit(b, 113, office));
    office.ports.insert(8080);
    QVERIFY(channel.submit(b, 114, office));
    QVERIFY(channel.decision(b)->persist == Audio);
    QVERIFY(!channel.decision(a));
    channel.close(b);
    b = channel.begin(L"EE / FF", standard, true, L"", 150, false);
    QVERIFY(channel.submit(b, 151, {}));
    channel.confirm(b, true, false, 152);
    QVERIFY(!channel.decision(b)->scope);
  }
  void localSafetyLock() {
    using namespace zeph;
    ConsentChannel channel;
    for (int i = 0; i < 5; ++i) {
      const auto id = channel.begin(L"identity", knownRights, true, L"", 1000, true);
      QVERIFY(id);
      QVERIFY(!channel.requireLocal(id, 1100, personalRights, true));
      const bool watch = i == 1;
      const auto fixed = watch ? viewingRights : i == 0 ? personalRights : 0u;
      QVERIFY(channel.requireLocal(id, 1100, fixed, watch, !fixed));
      QVERIFY(!channel.nearby(id, 1100, L"012345", true, watch));
      auto info = channel.visible(1100);
      QVERIFY(info && info->localOnly && info->pin.empty() && info->codes.empty());
      QVERIFY(!channel.allowNearby(id, 1100, true)); // never accept remote proof
      ConsentChannel::Decision fake;
      fake.scope = standard;
      QVERIFY(!channel.submit(id, 1100, fake));
      if (i == 3)
        QVERIFY(channel.submit(id, 1101, {}));
      QCOMPARE(channel.allowNearby(id, i == 4 ? 91000 : 1102), i < 3);
      if (i < 3) {
        auto accepted = channel.decision(id);
        QVERIFY(accepted && accepted->scope == (watch ? viewingRights : personalRights));
        QCOMPARE(accepted->remember, i == 2);
      }
      channel.close(id);
    }
  }
  void nearbySingleDecision() {
    using namespace zeph;
    ConsentChannel channel;
    for (int mode = 0; mode < 6; ++mode) {
      const auto id = channel.begin(L"old codes", knownRights, true, L"", 1000, false);
      QVERIFY(id && !channel.allowNearby(id, 1100));
      QVERIFY(!channel.nearby(id, 1100, L"123", true, false));
      QVERIFY(channel.nearby(id, 1100, L"001234", mode != 3, mode == 1));
      auto request = channel.visible(1100);
      QVERIFY(request && request->codes.empty() && !request->pin.empty());
      QCOMPARE(request->savePersonal, mode != 3);
      QVERIFY(!channel.allowNearby(id + 1, 1100));
      ConsentChannel::Decision altered;
      altered.scope = standard;
      QVERIFY(!channel.submit(id, 1100, altered));
      if (mode == 4)
        QVERIFY(channel.submit(id, 1101, {}));
      if (mode == 2)
        QVERIFY(channel.setRemember(id, 1101, false));
      const bool accepted = channel.allowNearby(id, mode == 5 ? 91000 : 1102);
      QCOMPARE(accepted, mode < 4);
      if (mode < 4) {
        auto result = channel.decision(id);
        QVERIFY(result && result->personal == (mode <= 1));
        QCOMPARE(result->scope, mode == 0 ? personalRights :
                 mode == 1 ? viewingRights : standard);
        QVERIFY(!(result->scope & agentRights));
        QCOMPARE(result->writeback, mode == 0);
        QVERIFY(!channel.allowNearby(id, 1103));
        QVERIFY(!channel.submit(id, 1104, {}));
      }
      channel.close(id);
    }
  }
  void trustStorage() {
    using namespace zeph;
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    const std::string mac(64, 'A');
    const auto file = home.state / L"lan-trust.dat";
    QVERIFY(writePrivate(file, "ZP-LAN-2\n" + mac + " 15 1000\n"));
    auto trust = loadTrust(home.state);
    QCOMPARE(trust.entries.at(mac).days, 30);
    QCOMPARE(trust.allows(mac, 1000), standard);
    for (int days : {7, 30, 90, -1}) {
      QVERIFY(trust.remember(mac, knownRights, 1000, days, Audio | fileRights));
      QVERIFY(saveTrust(home.state, trust));
      const auto loaded = loadTrust(home.state);
      QVERIFY(loaded.entries.at(mac) == trust.entries.at(mac));
    }
    for (auto value : {"ZP-LAN-2\n" + mac + " 32769 1000\n",
                       "ZP-LAN-3\n" + mac + " 15 1000 0\n",
                       "ZP-LAN-3\n" + mac + " 15 1000 -1 x\n",
                       "ZP-LAN-3\n" + mac + " 31 1000 7\n"}) {
      QVERIFY(writePrivate(file, value));
      QVERIFY_EXCEPTION_THROWN(loadTrust(home.state), std::runtime_error);
    }
  }
  void personalTrustRoundTripAndRefusal() {
    using namespace zeph;
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    const std::string key(64, 'B'), old(64, 'E');
    const auto now = utcSeconds();
    for (auto domain : {TrustDomain::Lan, TrustDomain::Account}) {
      LocalTrust saved;
      QVERIFY(saved.remember(old, Desktop, now, 7));
      auto grant = LocalGrant::owner(now);
      QVERIFY(grant.setAgent(true));
      QVERIFY(saved.rememberPersonal(key, grant, now));
      QVERIFY(saveTrust(home.state, saved, domain));
      auto loaded = loadTrust(home.state, domain);
      QVERIFY(loaded.entries == saved.entries);
      QVERIFY(!loaded.personalOffer(old, now).rights);
      loaded.revoke(key, domain == TrustDomain::Account);
      QVERIFY(saveTrust(home.state, loaded, domain));
      loaded = loadTrust(home.state, domain);
      QVERIFY(!loaded.allows(key, now));
      if (domain == TrustDomain::Account)
        QVERIFY(!loaded.personalOffer(key, now).rights);
      QVERIFY(loaded.allows(old, now) == Desktop);
    }
  }
  void startMenuRanks() {
    int calls = 0;
    const auto resolve = [&calls](const QString &path) {
      ++calls;
      return path == "Tool.lnk" ? QStringLiteral("C:\\Bin\\Tool.exe") : QString{};
    };
    auto pins = StartPins::parse(R"({"pinnedList":[
      {"packagedAppId":"Example!Writer"},
      {"desktopAppId":"EXAMPLE!WRITER"},
      {"desktopAppLink":"unknown.lnk"},
      {"secondaryTile":{"name":"No link resolution"}},
      {"desktopAppLink":"Tool.lnk","desktopAppId":"Ambiguous"},
      {"folder":"Office","items":[{"desktopAppId":"Editor"},
                                    {"desktopAppLink":"Tool.lnk"}]}]})", resolve);
    QCOMPARE(pins.count(), 3);
    QCOMPARE(calls, 2);
    App app;
    app.name = L"Editor";
    QCOMPARE(pins.rank(app), 0); // no display-name matching
    app.launch = L"example!writer";
    QCOMPARE(pins.rank(app), 1);
    app.launch = L"Editor";
    QCOMPARE(pins.rank(app), 2);
    app.launch.clear();
    app.exe = L"c:\\bin\\TOOL.exe";
    QCOMPARE(pins.rank(app), 3);
    app.exe += L".bak";
    QCOMPARE(pins.rank(app), 0);
    QCOMPARE(StartPins::parse("[", resolve).count(), 0);
    QCOMPARE(StartPins::parse(QByteArray(524289, 'X'), resolve).count(), 0);
    QJsonArray items;
    for (int n = 0; n < 300; ++n)
      items.append(QJsonObject{{"desktopAppId", QString::number(n)}});
    QCOMPARE(StartPins::parse(QJsonDocument(QJsonObject{{"pinnedList", items}}).toJson(),
                              resolve).count(), 256);
    StartMenu menu;
    for (int i = 0; i <= 12; ++i)
      menu.foreground(std::to_wstring(i));
    QCOMPARE(menu.recency(L"0"), 0);
    QCOMPARE(menu.recency(L"1"), 12);
    menu.foreground(L"1");
    menu.foreground(L"1");
    QCOMPARE(menu.recency(L"1"), 1);
    QCOMPARE(menu.recency(L"12"), 2);
    QCOMPARE(menu.frequency(L"1"), 1);
    QCOMPARE(menu.frequency(L"12"), 0);
    menu.foreground(L"12");
    // Equal counts favor the newest app. Polling the unchanged foreground
    // above does not count a second visit.
    QCOMPARE(menu.frequency(L"12"), 1);
    QCOMPARE(menu.frequency(L"1"), 2);
    menu.foreground(L"1");
    menu.foreground(L"11");
    QCOMPARE(menu.frequency(L"1"), 1);
    QCOMPARE(menu.frequency(L"11"), 2);
    for (int i = 0; i < 13; ++i)
      menu.foreground(L"new-" + std::to_wstring(i));
    QCOMPARE(menu.recency(L"1"), 0);
    QCOMPARE(menu.frequency(L"1"), 1);
    for (int i = 13; i < 64; ++i)
      menu.foreground(L"new-" + std::to_wstring(i));
    QCOMPARE(menu.frequency(L"1"), 0);
    menu.foreground(L"new-1");
    QCOMPARE(menu.frequency(L"new-1"), 1);
    menu.cancel();
    QCOMPARE(menu.recency(L"new-1"), 0);
    QCOMPARE(menu.frequency(L"new-1"), 0);
  }
  void personalAgentSwitch() {
    using namespace zeph;
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    const std::string key(64, 'B'), old(64, 'D'), view(64, 'E');
    const auto now = utcSeconds();
    for (auto domain : {TrustDomain::Lan, TrustDomain::Account}) {
      LocalTrust initial;
      QVERIFY(initial.rememberPersonal(key, LocalGrant::owner(now), now));
      QVERIFY(initial.remember(old, standard, now, 7));
      QVERIFY(initial.rememberPersonal(view, {viewingRights, now, -1,
                                              LocalGrant::Personal}, now));
      QVERIFY(saveTrust(home.state, initial, domain));
    }
    HostWorkspaceModel session(home, [] { return 0; });
    auto ticket = [&](bool account, char first) {
      for (auto row : session.devices()) {
        auto device = row.toMap();
        if (device["account"].toBool() == account &&
            device["name"].toString().contains(QString(6, first)))
          return device["ticket"].toString();
      }
      return QString{};
    };
    for (bool account : {false, true}) {
      auto domain = account ? TrustDomain::Account : TrustDomain::Lan;
      auto other = !account ? TrustDomain::Account : TrustDomain::Lan;
      auto id = ticket(account, 'B');
      QVERIFY(!id.isEmpty());
      QVERIFY(!session.limitDevice(ticket(account, 'D'), personalRights, LocalGrant::defaults));
      QVERIFY(!session.grantAgent(ticket(account, 'D'), true));
      QVERIFY(!session.grantAgent(ticket(account, 'E'), true));
      QVERIFY(session.grantAgent(id, true));
      QVERIFY(!session.grantAgent(id, false)); // stale control
      QCOMPARE(loadTrust(home.state, domain).allows(key, now), personalRights | interactiveAgent);
      QCOMPARE(loadTrust(home.state, other).allows(key, now), personalRights);
      QVERIFY(session.grantAgent(ticket(account, 'B'), false));
      QCOMPARE(loadTrust(home.state, domain).allows(key, now), personalRights);
      auto changed = loadTrust(home.state, domain);
      auto previous = ticket(account, 'B');
      changed.entries[key].since -= 5;
      QVERIFY(saveTrust(home.state, changed, domain));
      QVERIFY(!session.grantAgent(previous, true));
      QCOMPARE(loadTrust(home.state, domain).allows(key, now), personalRights);
    }
  }
  void independentAccountTrust() {
    using namespace zeph;
    constexpr auto hosted = TrustDomain::Account;
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    const std::string key(64, 'B');
    const auto now = utcSeconds();
    LocalTrust saved;
    QVERIFY(saved.remember(key, standard, now, 7));
    QVERIFY(saveTrust(home.state, saved, hosted));
    HostWorkspaceModel session(home, [] { return 0; });
    QVERIFY(loadTrust(home.state).entries.empty());
    QCOMPARE(loadTrust(home.state, hosted).allows(key, now), standard);
    auto *serviceModel = session.server();
    QJsonObject intent{{"binding", QString::fromStdString(key)},
                       {"temporary", false}, {"requested", int(standard)},
                       {"mask", int(standard)}};
    QCOMPARE(serviceModel->trustedLimit(intent), standard);
    {
      auto owner = intent;
      owner["personal"] = true;
      owner["requested"] = owner["mask"] = int(personalRights | interactiveAgent);
      QCOMPARE(serviceModel->trustedLimit(owner), 0u); // limited legacy device
      auto hd = owner;
      hd["requested"] = hd["mask"] = int(standard | Layout);
      QVERIFY(!serviceModel->hdOffer(hd)); // time-limited grants stay limited
      LocalTrust old;
      QVERIFY(old.remember(key, standard, now, LocalGrant::indefinite));
      QVERIFY(saveTrust(home.state, old, hosted));
      QCOMPARE(serviceModel->trustedLimit(hd), 0u); // explicit Windows consent
      auto offer = serviceModel->hdOffer(hd);
      QVERIFY(offer && offer->matches(old, key, standard | Layout, now));
      QVERIFY(!serviceModel->hdOffer(owner));
      QVERIFY(!offer->matches(old, key, personalRights, now));
      old.entries[key].since -= 1;
      QVERIFY(!offer->matches(old, key, standard | Layout, now));
      hd["temporary"] = true;
      QVERIFY(!serviceModel->hdOffer(hd));
      hd["temporary"] = false;
      hd["mask"] = int(standard);
      QVERIFY(!serviceModel->hdOffer(hd));
      QVERIFY(saveTrust(home.state, saved, hosted));
      owner["binding"] = QString(64, 'C');
      QCOMPARE(serviceModel->trustedLimit(owner), personalRights);
      owner["temporary"] = true;
      QCOMPARE(serviceModel->trustedLimit(owner), 0u);
      owner["temporary"] = false;
      owner["mask"] = int(Desktop);
      QCOMPARE(serviceModel->trustedLimit(owner), 0u);
    }
    intent["mask"] = int(Desktop);
    QCOMPARE(serviceModel->trustedLimit(intent), uint32_t(Desktop));
    // The server cannot hide a request for *any* extra permission by
    // offering only the standard subset, even one permitted for saving.
    for (uint32_t bit = Inspect; bit <= Layout; bit <<= 1) {
      intent["requested"] = int(standard | bit);
      QCOMPARE(serviceModel->trustedLimit(intent), 0u);
    }
    intent["requested"] = int(Fusion);
    QCOMPARE(serviceModel->trustedLimit(intent), 0u);
    intent["requested"] = int(Desktop);
    intent["temporary"] = true;
    QCOMPARE(serviceModel->trustedLimit(intent), 0u);
    intent.remove("temporary");
    QCOMPARE(serviceModel->trustedLimit(intent), 0u);
    intent["temporary"] = false;
    intent.remove("requested");
    QCOMPARE(serviceModel->trustedLimit(intent), 0u);
    intent["requested"] = int(viewingRights);
    QCOMPARE(serviceModel->trustedLimit(intent), uint32_t(Desktop));
    QCOMPARE(session.devices().size(), 1);
    const auto receipt = session.devices().first().toMap();
    QVERIFY(receipt["account"].toBool());
    QVERIFY(!session.resumable());
    QVERIFY(!session.ready(true));
    QVERIFY(saved.remember(key, viewingRights, now, 30));
    QVERIFY(saveTrust(home.state, saved));
    QVERIFY(serviceModel->begin());
    QVERIFY(!session.canReview());
    serviceModel->update({{"state", "online"}, {"device", QString(24, 'D')},
                          {"key", QString(43, 'A')}});
    QVERIFY(session.idleAccess() && session.canReview());
    QVERIFY(session.revokeTrust(receipt["ticket"].toString()));
    QVERIFY(serviceModel->active() && session.idleAccess());
    QVERIFY(loadTrust(home.state, hosted).entries.empty());
    QCOMPARE(loadTrust(home.state).allows(key, now), viewingRights);
    QCOMPARE(serviceModel->trustedLimit(intent), 0u);
    QVERIFY(session.resumable());
    QCOMPARE(session.devices().size(), 1);
    QVERIFY(!session.devices().first().toMap()["account"].toBool());
    serviceModel->cancel();
    const auto lan = home.state / L"lan-trust.dat";
    const auto service = home.state / L"service-grants.dat";
    const auto lanData = readPrivate(lan);
    const auto accountData = readPrivate(service);
    QVERIFY(writePrivate(service, lanData));
    QVERIFY_EXCEPTION_THROWN(loadTrust(home.state, hosted), std::runtime_error);
    QVERIFY(writePrivate(lan, accountData));
    QVERIFY_EXCEPTION_THROWN(loadTrust(home.state), std::runtime_error);
  }
  void liveAccessIndicator() {
    using namespace zeph;
    QCOMPARE(shareAccess(0), ShareAccess::Idle);
    QCOMPARE(shareAccess(standard), ShareAccess::Control);
    QCOMPARE(shareAccess(viewingRights), ShareAccess::View);
    QCOMPARE(shareAccess(Desktop | Inspect), ShareAccess::Custom);
    QCOMPARE(shareAccess(Fusion | Audio), ShareAccess::Custom);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Workspace home(dir.path().toStdWString());
    HostWorkspaceModel session(home, [&] {
      home.access = shareAccess(Desktop | fileRights);
      home.stage = Stage::Sharing;
      while (!home.cancel)
        std::this_thread::sleep_for(4ms);
      return 0;
    });
    QQmlApplicationEngine engine;
    QVERIFY(session.load(engine));
    Form form{qobject_cast<QQuickWindow *>(engine.rootObjects().first())};
    QVERIFY(session.setPreference("language", "en"));
    QVERIFY(session.setPreference("hideOnShare", false));
    QVERIFY(form.w->setProperty("section", 5));
    QVERIFY(session.share(true, "127.0.0.1"));
    QTRY_VERIFY(session.customAccess());
    auto title = [&] { return form.w->property("stateText").toString(); };
    QTRY_COMPARE(title(), QString("Custom sharing"));
    QVERIFY(!session.viewOnly() && !form.item("pauseRemote")->isVisible());
    QVERIFY(form.item("stopRemote")->isVisible());
    session.pause(true);
    QCOMPARE(home.pauseRequest.load(), -1);
    // A local revoke removes data without transitioning out of Sharing.
    home.access = shareAccess(Desktop);
    QTRY_VERIFY(session.viewOnly());
    QTRY_COMPARE(title(), QString("View only"));
    QVERIFY(!session.customAccess() && !form.item("pauseRemote")->isVisible());
    session.pause(true);
    QCOMPARE(home.pauseRequest.load(), -1);
    home.stage = Stage::Local;
    QTRY_COMPARE(session.phase(), QString("local"));
    QCOMPARE(title(), QString("View only"));
    session.stop();
    QTRY_VERIFY(!session.busy());
    QVERIFY(!session.customAccess() && !session.viewOnly());
    QCOMPARE(home.access.load(), ShareAccess::Idle);
  }
  void nearbyConsentUI() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    ConsentChannel::Decision result;
    std::atomic<int> mode{};
    HostWorkspaceModel session(home, [&] {
      home.stage = Stage::Verify;
      auto now = GetTickCount64();
      auto id = home.consent.begin(L"old codes", zeph::knownRights, true,
                                   L"", now, true);
      const bool ready = mode == 4
          ? home.consent.requireLocal(id, now, zeph::personalRights, false)
          : home.consent.nearby(id, now, L"001234", true, mode == 2);
      if (!ready)
        return 1;
      while (!home.cancel) {
        if (auto choice = home.consent.decision(id)) {
          result = *choice;
          break;
        }
        std::this_thread::sleep_for(8ms);
      }
      home.consent.close(id);
      return 0;
    });
    QQmlApplicationEngine engine;
    QStringList warnings;
    connect(&engine, &QQmlEngine::warnings, this, [&](const auto &list) {
      for (const auto &e : list) warnings << e.toString();
    });
    QVERIFY(session.load(engine));
    Form form{qobject_cast<QQuickWindow *>(engine.rootObjects().first())};
    form.w->resize(812, 555);
    auto *page = form.w->findChild<QObject *>("hostAccessPage");
    QVERIFY(page);
    QString old;
    for (int i = 0; i < 5; ++i) {
      mode = i;
      QVERIFY(session.setPreference("language", i == 1 ? "en" :
                                    i == 2 ? "zh-Hant" : "zh-Hans"));
      QVERIFY(session.setPreference("theme", i % 2 ? "dark" : "light"));
      QVERIFY(session.share(true, "127.0.0.1"));
      QTRY_VERIFY(form.item("consentAllow") && form.item("consentAllow")->isVisible());
      form.settle();
      const auto hint = page->property("guidance").toString();
      QCOMPARE(form.item("connectionGuide")->property("text").toString(), hint);
      QVERIFY(!hint.contains("001234") && !hint.contains("001 234"));
      if (i == 4) {
        QVERIFY2(hint.contains("每次确认"), qPrintable(hint));
        QVERIFY(!form.item("nearbyCode")->isVisible());
        QVERIFY(!form.item("consentCode0")->isVisible());
        form.click("consentDeny");
        QTRY_VERIFY(!session.busy());
        QCOMPARE(result.scope, 0u);
        continue;
      }
      QVERIFY2(hint.contains(i == 1 ? "six-digit" : i == 2 ? "六位碼" : "六位码"),
               qPrintable(hint));
      QVERIFY(form.item("nearbyCode") && form.item("nearbyCode")->isVisible());
      QVERIFY(!session.allowNearby(old) && !session.rememberNearby(old, false));
      old = session.request().value("ticket").toString();
      auto *code = form.item("nearbyCode");
      QCOMPARE(code->property("text").toString(), QString("001 234"));
      QVERIFY(!code->property("truncated").toBool());
      QVERIFY(!form.item("consentCode0")->isVisible());
      QVERIFY(!form.item("consentScroll")->isVisible());
      QVERIFY(form.item("rememberNearby")->property("on").toBool());
      if (i == 1) {
        form.click("rememberNearby");
        QTRY_VERIFY(!form.item("rememberNearby")->property("on").toBool());
      }
      form.click(i == 3 ? "consentDeny" : "consentAllow");
      QTRY_VERIFY(!session.busy());
      QCOMPARE(result.scope, i == 0 ? zeph::personalRights :
               i == 1 ? zeph::standard : i == 2 ? zeph::viewingRights : 0u);
      QCOMPARE(result.personal, i == 0 || i == 2);
      QVERIFY(!session.allowNearby(old));
    }
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
  }
  void unifiedConsent() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    std::atomic<int> mode{};
    std::atomic<bool> confirmed{};
    ConsentChannel::Decision result;
    HostWorkspaceModel session(home, [&] {
      home.stage = Stage::Verify;
      auto id = home.consent.begin(
          L"01:23:45:67:89:AB:CD:EF / FE:DC:BA:98:76:54:32:10",
          zeph::knownRights, true, L"", GetTickCount64(), false);
      while (!home.cancel.load()) {
        if (confirmed)
          home.consent.confirm(id, mode != 1, mode == 2, GetTickCount64(),
                               false, mode >= 4 || mode == 2);
        if (auto decision = home.consent.decision(id)) {
          result = *decision;
          break;
        }
        std::this_thread::sleep_for(8ms);
      }
      home.consent.close(id);
      return 0;
    });
    QQmlApplicationEngine engine;
    QStringList warnings;
    connect(&engine, &QQmlEngine::warnings, this, [&](const auto &list) {
      for (const auto &e : list) warnings << e.toString();
    });
    QVERIFY(session.load(engine));
    Form form{qobject_cast<QQuickWindow *>(engine.rootObjects().first())};
    auto *dialog = form.w->findChild<QObject *>("consentDialog");
    QVERIFY(dialog);
    QString oldTicket;
    for (int i = 0; i < 9; ++i) {
      confirmed = false;
      mode = i;
      QVERIFY(session.setPreference(
          "language", i == 5 || i == 7 ? "en" : i == 3 ? "zh-Hant" : "zh-Hans"));
      form.w->resize(i % 2 ? 812 : 1036, i % 2 ? 555 : 706);
      QVERIFY(session.setPreference("theme", i % 2 ? "dark" : "light"));
      QVERIFY(session.share(true, "127.0.0.1"));
      QTRY_VERIFY(dialog->property("visible").toBool());
      form.settle();
      QVERIFY(form.item("consentAllow") && !form.item("consentAllow")->isEnabled());
      QVERIFY(!session.respond(oldTicket, {}));
      oldTicket = session.request().value("ticket").toString();
      for (int index : {0, 1}) {
        auto *label = form.item("consentCode" + QString::number(index));
        QVERIFY(label && label->property("text").toString().size() == 23);
        QVERIFY(!label->property("truncated").toBool());
      }
      if (!i) {
        QTest::keyClick(form.w, Qt::Key_Escape);
        QTRY_VERIFY(!session.busy());
        QVERIFY(!result.scope);
        continue;
      }
      confirmed = true;
      QTRY_VERIFY(form.item("consentAllow")->isEnabled());
      QCOMPARE(form.item("consentRemember")->isVisible(), i != 1);
      QVERIFY(form.item("oneTimeHint"));
      QCOMPARE(form.item("oneTimeHint")->isVisible(), i == 1);
      QCOMPARE(form.item("consentDetails")->isVisible(), i != 2);
      QCOMPARE(session.request().value("hd").toBool(), i >= 4);
      if (i >= 4) {
        auto *choice = form.item("consentPreset");
        QVERIFY(choice && choice->isVisible());
        QCOMPARE(choice->property("current").toInt(), 1);
        auto *hint = form.item("consentScopeHint");
        QVERIFY(hint && hint->isVisible());
        QVERIFY(hint->property("text").toString().contains(
            i == 5 || i == 7 ? QStringLiteral("Office + HD") : QStringLiteral("办公与高清融合")));
        if (i == 5) {
          form.settle();
          auto point = choice->mapToScene(
              QPointF(choice->width() * .84, choice->height() / 2)).toPoint();
          QTest::mouseClick(form.w, Qt::LeftButton, {}, point);
          QTRY_COMPARE(choice->property("current").toInt(), 2);
        }
      }
      auto *handoff = form.item("permission256");
      QVERIFY(handoff && !handoff->isVisible() && !handoff->property("on").toBool());
      if (i == 7 || i == 8) {
        auto *scroll = form.item("consentScroll");
        QVERIFY(scroll);
        auto reveal = [&](const QString &id) {
          form.settle();
          auto *control = form.item(id);
          QVERIFY(control && control->isVisible());
          auto center = control->mapToItem(scroll, control->boundingRect().center());
          const double y = scroll->property("contentY").toDouble() + center.y();
          const double limit = scroll->property("contentHeight").toDouble() - scroll->height();
          scroll->setProperty("contentY", std::clamp(y - scroll->height() / 2,
                                                    0., std::max(0., limit)));
          form.click(id);
        };
        form.click("consentDetails");
        reveal("permission16");
        QVERIFY(!handoff->isVisible());
        reveal("permission128");
        QTRY_VERIFY(handoff->isVisible());
        QVERIFY(!handoff->isEnabled());
        reveal("consentRemember");
        QTRY_VERIFY(handoff->isEnabled());
        QVERIFY(!handoff->property("on").toBool());
        scroll->setProperty("contentY", 0.);
        form.settle();
        auto top = handoff->mapToScene(QPointF()).y();
        QVERIFY(top >= scroll->mapToScene(QPointF(0, scroll->height())).y());
        QVERIFY(top + handoff->height() < form.w->height());
        form.click("permission256");
        QVERIFY(handoff->property("on").toBool());
        if (i == 8) {
          reveal("permission16");
          QVERIFY(!handoff->isVisible() && !handoff->property("on").toBool());
          reveal("permission16");
          reveal("permission128");
          QVERIFY(handoff->isVisible() && !handoff->property("on").toBool());
        }
        reveal("consentDetails");
        QVERIFY(form.item("consentScopeHint")->property("text").toString().contains(
                    i == 7 ? QStringLiteral("One agent connection")
                           : QStringLiteral("Agent 单次接入")) == (i == 7));
      }
      if (i == 6) {
        form.click("consentDetails");
        auto *scroll = form.item("consentScroll");
        QVERIFY(scroll && form.item("consentScrollBar"));
        QTRY_VERIFY(scroll->property("contentHeight").toDouble() > scroll->height());
        QTRY_VERIFY(form.item("consentScrollBar")->isVisible());
        form.click("permission4");
        form.click("permission2");
        form.click("permission4096");
        form.click("permission8192");
        form.click("permissionWriteback");
        auto text = [&](const QString &id) {
          return form.item(id)->property("text").toString();
        };
        QVERIFY(text("consentDecisionHint").contains(QStringLiteral("写回")));
        form.click("consentDetails");
        const auto summary = text("consentScopeHint");
        QVERIFY(summary.contains(QStringLiteral("整屏桌面")));
        QVERIFY(summary.contains(QStringLiteral("从本机读取文件")));
        QVERIFY(summary.contains(QStringLiteral("在本机新建文件")));
        QVERIFY(summary.contains(QStringLiteral("允许写回")));
        QVERIFY(!summary.contains(QStringLiteral("键盘和鼠标")));
        QVERIFY(!summary.contains(QStringLiteral("窗口融合")));
      }
      if (i == 3) {
        form.click("consentRemember");
        QVERIFY(form.item("consentDuration")->isVisible());
        form.click("consentDetails");
        QVERIFY(form.item("permission16")->isVisible());
        QVERIFY(!form.item("permission32")->isEnabled());
        form.click("consentDetails");
      }
      form.click("consentAllow");
      QTRY_VERIFY(!session.busy());
      QCOMPARE(result.writeback, i == 6);
      const uint32_t expected = i >= 7   ? zeph::standard | zeph::Inspect |
                                             zeph::Background | (i == 7 ? zeph::AgentConnect : 0u)
                                : i == 6   ? zeph::Desktop | zeph::fileRights
                                : i == 2 ? zeph::viewingRights
                                : i == 5 ? zeph::standard | zeph::Layout
                                         : zeph::standard;
      QCOMPARE(result.scope, expected);
      QCOMPARE(result.remember, i == 3 || i >= 7);
      QCOMPARE(result.days, i == 3 || i >= 7 ? 30 : 0);
      QCOMPARE(result.persist, 0u);
      QVERIFY(!session.respond(oldTicket, {}));
      QVERIFY(!session.announcing());
    }
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
  }
  void liveRevocation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Workspace home(dir.path().toStdWString());
    const std::string mac(64, 'A'), sibling(64, 'B');
    const auto now = zeph::utcSeconds();
    zeph::LocalTrust trust;
    QVERIFY(trust.remember(mac, zeph::standard, now, 7));
    QVERIFY(trust.remember(sibling, zeph::Desktop, now, 90));
    QVERIFY(saveTrust(home.state, trust));
    std::atomic<bool> observed{}, finish{};
    HostWorkspaceModel session(home, [&] {
      {
        std::lock_guard guard(home.trustMutex);
        home.grantPeer = mac;
      }
      home.savedPair = true;
      home.stage = Stage::Sharing;
      while (!home.cancel && !finish)
        std::this_thread::sleep_for(3ms);
      observed = home.grantRevoked.load();
      return 0;
    });
    QVERIFY(session.share(true, "127.0.0.1:48730"));
    QTRY_COMPARE(session.phase(), QString("sharing"));
    QVERIFY(session.canReview() && !session.standby());
    auto ticket = [&](char c) {
      for (const auto &record : session.devices()) {
        auto row = record.toMap();
        if (row["name"].toString().contains(QString(8, QChar(c))))
          return row["ticket"].toString();
      }
      return QString{};
    };
    const auto stale = ticket('A');
    QVERIFY(!stale.isEmpty());
    QVERIFY(session.revokeTrust(ticket('B')));
    QVERIFY(!home.grantRevoked && session.busy() && !home.cancel);
    auto remaining = loadTrust(home.state);
    QCOMPARE(remaining.entries.size(), size_t(1));
    QVERIFY(remaining.allows(mac, now) == zeph::standard);
    QVERIFY(!session.revokeTrust(stale));
    QVERIFY(session.revokeTrust(ticket('A')));
    QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 3000);
    QVERIFY(observed && !session.resumable());
    QVERIFY(loadTrust(home.state).entries.empty());
    QVERIFY(!HostOptions::load(home.state).standby);
  }
  void firstLaunchAndPause() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto state = folder.path().toStdWString();
    for (int pass = 0; pass < 2; ++pass) {
      Workspace home(state);
      std::atomic<int> starts{};
      HostWorkspaceModel session(home, [&] {
        ++starts;
        home.waitForPair();
        while (!home.cancel)
          std::this_thread::sleep_for(5ms);
        return 0;
      }, {}, [] { return L"127.0.0.1:48730"; });
      QQmlApplicationEngine engine;
      QVERIFY(session.load(engine));
      Form form{qobject_cast<QQuickWindow *>(engine.rootObjects().first())};
      session.initializeDesktop(false);
      QVERIFY(!session.busy() && !home.prefs.standby);
      form.click("allowRemoteSwitch");
      QTRY_VERIFY(session.idleStandby());
      QVERIFY(home.prefs.nearby && !session.resumable());
      QVERIFY(loadTrust(home.state).entries.empty());
      QVERIFY(form.item("allowRemoteSwitch")->property("on").toBool());
      QVERIFY(form.item("accessAllowRemote")->property("on").toBool());
      QVERIFY(session.setPreference("confirmEach", true));
      QVERIFY(home.localApproval);
      session.showServer();
      QTRY_VERIFY(session.server()->active() && session.idleStandby());
      auto *dialog = form.w->findChild<QObject *>("accountDialog");
      QTRY_VERIFY(dialog && dialog->property("visible").toBool());
      QTest::keyClick(form.w, Qt::Key_Escape);
      QTRY_VERIFY(!session.server()->active() && session.idleStandby());
      QCOMPARE(starts.load(), 1);
      if (pass) {
        form.w->setProperty("section", 5);
        form.settle();
        auto *page = form.item("hostAccessPage");
        auto *toggle = form.item("accessAllowRemote");
        QVERIFY(page && toggle && toggle->isVisible());
        page->setProperty("contentY", toggle->mapToItem(page, QPointF()).y() - 14);
        form.click("accessAllowRemote");
      } else {
        form.click("allowRemoteSwitch");
      }
      QTRY_VERIFY(!session.busy());
      QTRY_VERIFY(!form.item("allowRemoteSwitch")->property("on").toBool());
      QVERIFY(!form.item("accessAllowRemote")->property("on").toBool());
      QVERIFY(!HostOptions::load(home.state).standby);
      QVERIFY(loadTrust(home.state).entries.empty());
    }
  }
  void installedNearby() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    for (int pass = 0; pass < 2; ++pass) {
      Workspace home(folder.path().toStdWString());
      home.managedLease = std::wstring(zeph::service::leasePrefix) +
          QUuid::createUuid().toString(QUuid::Id128).toStdWString();
      std::atomic<int> workers{};
      HostWorkspaceModel session(home, [&] {
        ++workers;
        home.waitForPair();
        while (!home.cancel)
          std::this_thread::sleep_for(5ms);
        return 0;
      }, {}, [] { return L"127.0.0.1:48730"; });
      QQmlApplicationEngine engine;
      QVERIFY(session.load(engine));
      Form form{qobject_cast<QQuickWindow *>(engine.rootObjects().first())};
      session.initializeDesktop(true);
      QVERIFY(!session.local()["canLogin"].toBool());
      QVERIFY(session.local()["managed"].toBool());
      QVERIFY(!home.prefs.standby && !session.busy());
      QVERIFY(loadTrust(home.state).entries.empty());
      if (!pass) {
        QVERIFY(!form.item("allowRemoteSwitch")->property("on").toBool());
        form.click("allowRemoteSwitch");
        QTRY_VERIFY(session.idleStandby());
        QVERIFY(home.prefs.nearby && !session.resumable());
        QVERIFY(session.muteRemote() && session.setPreference("muteRemote", false));
        QVERIFY(!home.muteRemote && !HostOptions::load(home.state).muteRemote);
        QVERIFY(session.setPreference("muteRemote", true));
        const auto oldLanguage = session.preferences()["language"].toString();
        const auto newLanguage = oldLanguage == "en" ? QString("zh-Hans") : QString("en");
        const auto oldLabel = form.item("connectionGuide")->property("text").toString();
        QVERIFY(form.item("workspaceLanguage")->isEnabled());
        QVERIFY(session.setPreference("language", newLanguage));
        QCOMPARE(session.preferences()["language"].toString(), newLanguage);
        QVERIFY(session.idleStandby() && !session.setPreference("delay", 5));
        QCOMPARE(workers.load(), 1);
        QTRY_VERIFY(form.item("connectionGuide")->property("text").toString() != oldLabel);
        const auto connectText = form.item("connectionGuide")->property("text").toString();
        QVERIFY(!connectText.isEmpty());
        form.click("allowRemoteSwitch");
        QTRY_VERIFY(form.item("connectionGuide")->property("text").toString() != connectText);
        QTRY_VERIFY(!session.busy());
        QCOMPARE(workers.load(), 1);
      } else {
        QVERIFY(!session.busy());
        QCOMPARE(workers.load(), 0);
        QVERIFY(!form.item("allowRemoteSwitch")->property("on").toBool());
      }
    }
  }
  void pairingFromDevices() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    // An existing workspace with access explicitly stopped must stay off.
    QVERIFY(home.prefs.store(home.state));
    std::wstring local = L"127.0.0.1:48730";
    std::atomic<int> starts{};
    HostWorkspaceModel session(home, [&] {
      ++starts;
      home.waitForPair();
      while (!home.cancel)
        std::this_thread::sleep_for(5ms);
      return 0;
    }, {}, [&] { return local; });
    QQmlApplicationEngine engine;
    QVERIFY(session.load(engine));
    Form form{qobject_cast<QQuickWindow *>(engine.rootObjects().first())};
    QVERIFY(form.w);
    session.initializeDesktop(false);
    QVERIFY(!session.busy() && session.listeningAddress().isEmpty());
    QVERIFY(form.item("resumeFromDevices") && !form.item("resumeFromDevices")->isVisible());
    // The current endpoint may change between opening the app and pairing.
    // The Mac must be shown the address actually used by this listener.
    local = L"127.0.0.1:48738";
    form.click("addMacFromDevices");
    QTRY_COMPARE(session.phase(), QString("waiting"));
    QCOMPARE(form.w->property("section").toInt(), 5);
    QCOMPARE(starts.load(), 1);
    QVERIFY(!session.standby() && !session.viewOnly());
    auto *field = form.item("hostAddress");
    QVERIFY(field && field->isVisible() && field->property("readOnly").toBool());
    QCOMPARE(field->property("text").toString(), QString::fromStdWString(home.address));
    QVERIFY(home.address == local);
    QVERIFY(loadTrust(home.state).entries.empty());
    form.click("stopRemote");
    QTRY_VERIFY(!session.busy());
    QVERIFY(session.listeningAddress().isEmpty() && !session.resumable());

    zeph::LocalTrust saved;
    QVERIFY(saved.remember(std::string(64, 'E'), zeph::standard, zeph::utcSeconds()));
    QVERIFY(saveTrust(home.state, saved));
    session.refresh();
    form.click("nav0");
    form.click("resumeFromDevices");
    QTRY_VERIFY(session.idleStandby());
    QCOMPARE(starts.load(), 2);
    QVERIFY(!home.acceptingPair(GetTickCount64()));
    form.click("addMacFromDevices");
    QTRY_VERIFY(session.adding() && home.acceptingPair(GetTickCount64()));
    QCOMPARE(starts.load(), 2);
    form.click("pairMac");
    QVERIFY(!session.adding() && session.idleStandby());
    QVERIFY(!home.acceptingPair(GetTickCount64()));
    form.click("stopRemote");
    QTRY_VERIFY(!session.busy());
    QVERIFY(!HostOptions::load(home.state).standby && session.resumable());
    QVERIFY(loadTrust(home.state).entries == saved.entries);
  }
  void standbyWithoutNetwork() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    std::atomic<int> starts{}, recovered{};
    Workspace home(dir.path().toStdWString());
    zeph::LocalTrust trust;
    QVERIFY(trust.remember(std::string(64, 'A'), zeph::standard,
                           zeph::utcSeconds(), 30));
    QVERIFY(saveTrust(home.state, trust));
    home.prefs.standby = true;
    QVERIFY(home.prefs.store(home.state));
    std::wstring address;
    {
      HostWorkspaceModel session(home, [&] {
        ++starts;
        home.waitForPair();
        while (!home.cancel)
          std::this_thread::sleep_for(5ms);
        return 0;
      }, {}, [&] { return address; });
      QQmlApplicationEngine engine;
      QVERIFY(session.load(engine));
      Form form{qobject_cast<QQuickWindow *>(engine.rootObjects().first())};
      QVERIFY(form.w);
      form.w->setProperty("section", 5);
      session.initializeDesktop(true);
      QVERIFY(session.busy() && session.standby() && !session.idleStandby());
      QCOMPARE(session.phase(), QString("retrying"));
      QVERIFY(!session.announcing() && session.canReview());
      QVERIFY(session.openServer() && !session.pairNearby());
      QVERIFY(session.server()->canAccept());
      session.server()->cancel();
      QVERIFY(!session.share(true, "192.0.2.1:48730"));
      QVERIFY(!form.item("readyRemote")->isVisible());
      QVERIFY(session.setPreference("hideOnShare", false));
      QVERIFY(home.layoutRecovery.schedule(120s, [&] { ++recovered; }));
      form.click("stopRemote");
      QTRY_COMPARE_WITH_TIMEOUT(recovered.load(), 1, 3000);
      home.layoutRecovery.finish();
      QVERIFY(!session.busy() && !session.standby());
      QVERIFY(!HostOptions::load(home.state).standby);
      QVERIFY(form.item("readyRemote")->isVisible());
      address = L"192.0.2.1:48730";
      QTest::qWait(5500); // Outlive the first scheduled retry.
      QCOMPARE(starts.load(), 0);
      // Resume while offline and let the saved listener return by itself.
      address.clear();
      form.click("readyRemote");
      QCOMPARE(session.phase(), QString("retrying"));
      address = L"192.0.2.2:48730";
      QTRY_VERIFY_WITH_TIMEOUT(session.idleStandby(), 8000);
      QCOMPARE(starts.load(), 1);
      QVERIFY(home.address == address);
      // The local panel ends a share from the host worker, not via stop().
      home.stage = Stage::Sharing;
      QTRY_COMPARE(session.phase(), QString("sharing"));
      home.cancel = true;
      QTRY_VERIFY(!session.busy());
      QVERIFY(!HostOptions::load(home.state).standby);
    }
    Workspace reopened(dir.path().toStdWString());
    HostWorkspaceModel again(reopened, [&] { ++starts; return 0; }, {},
                             [&] { return address; });
    QQmlApplicationEngine engine;
    QVERIFY(again.load(engine));
    again.initializeDesktop(true);
    QTest::qWait(550);
    QVERIFY(again.resumable() && !again.busy() && !again.standby());
    QCOMPARE(starts.load(), 1);
  }
  void standbyLifecycle() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Workspace home(dir.path().toStdWString());
    zeph::LocalTrust trust;
    const std::string key(64, 'C');
    QVERIFY(trust.remember(key, zeph::standard, zeph::utcSeconds(), 7));
    QVERIFY(saveTrust(home.state, trust));
    home.prefs.standby = true;
    QVERIFY(home.prefs.store(home.state));
    std::atomic<int> starts{};
    std::atomic<bool> finish{};
    // Documentation addresses are rejected by discover() before a broadcast.
    std::wstring local = L"192.0.2.1:48730";
    HostWorkspaceModel session(home, [&] {
      ++starts;
      home.waitForPair();
      while (!home.cancel && !finish.exchange(false))
        std::this_thread::sleep_for(5ms);
      return 0;
    }, {}, [&] { return local; });
    QQmlApplicationEngine engine;
    QVERIFY(session.load(engine));
    session.initializeDesktop(true);
    QTRY_VERIFY(session.idleStandby());
    QCOMPARE(starts.load(), 1);
    QCOMPARE(session.standbyGrants()["control"].toInt(), 1);
    QCOMPARE(session.standbyGrants()["watch"].toInt(), 0);
    QVERIFY(!session.adding() && !session.announcing());
    QVERIFY(session.setPreference("hideOnShare", false));
    QVERIFY(!HostOptions::load(home.state).hideOnShare);
    QVERIFY(!session.setPreference("login", true)); // never touch user Run
    QVERIFY(!session.setPreference("delay", 4));
    QVERIFY(!session.share(true, "192.168.1.25"));
    QVERIFY(session.openServer() && session.idleStandby());
    QVERIFY(session.server()->canAccept());
    session.server()->cancel();
    QVERIFY(session.pairNearby());
    QVERIFY(session.adding() && home.acceptingPair(GetTickCount64()));
    QVERIFY(!session.pairNearby());
    session.cancelPairing();
    QVERIFY(!home.takePairing(GetTickCount64()));
    QVERIFY(session.pairNearby());
    const auto deadline = home.pairingUntil.load();
    QVERIFY(!home.acceptingPair(deadline));
    QVERIFY(home.takePairing(deadline - 1));
    QVERIFY(!home.takePairing(deadline - 1));
    QTRY_VERIFY(!session.adding());
    QVERIFY(session.pairNearby());
    home.pairingUntil = GetTickCount64();
    QTRY_VERIFY(!session.adding());
    QVERIFY(session.idleStandby());
    home.stage = Stage::Sharing;
    QTRY_COMPARE(session.phase(), QString("sharing"));
    QVERIFY(!session.pairNearby() && !session.setPreference("theme", "light"));
    finish = true;
    QTRY_VERIFY(starts.load() == 2 && session.idleStandby());
    local = L"192.0.2.2:48730";
    QTRY_VERIFY_WITH_TIMEOUT(starts.load() == 3 && session.idleStandby(), 8000);
    QVERIFY(home.address == local);
    QVERIFY(session.ready(false));
    QTRY_VERIFY(!session.busy());
    QVERIFY(!HostOptions::load(home.state).standby);
    QTest::qWait(450);
    QCOMPARE(starts.load(), 3);
    QVERIFY(session.ready(true));
    QTRY_VERIFY(starts.load() == 4 && session.idleStandby());
    const auto ticket = session.devices().first().toMap()["ticket"].toString();
    QVERIFY(session.revokeTrust(ticket));
    QTRY_VERIFY(!session.busy());
    QVERIFY(!session.resumable() && !session.ready(true));
    QVERIFY(loadTrust(home.state).entries.empty());
    QVERIFY(!HostOptions::load(home.state).standby);
  }
  void workerLifecycle() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    std::atomic<int> starts{};
    HostWorkspaceModel session(home, [&] {
      ++starts;
      home.waitForPair();
      while (!home.cancel.load())
        std::this_thread::sleep_for(5ms);
      return 0;
    });
    for (bool listen : {true, false}) {
      QVERIFY(!session.share(listen, "10.2.1.1:0"));
      QVERIFY(session.share(listen, "10.2.1.1"));
      QTRY_VERIFY(home.stage.load() == Stage::Waiting);
      QTRY_COMPARE(session.phase(),
                   listen ? QString("waiting") : QString("connecting"));
      QVERIFY(home.address ==
              (listen ? L"10.2.1.1:48730" : L"dial@10.2.1.1:48730"));
      QVERIFY(!home.waiting && !session.announcing());
      QVERIFY(!session.share(false, "10.2.1.2"));
      QVERIFY(!session.setPreference("delay", 5));
      QVERIFY(!session.saveMac("10.2.1.2"));
      home.stage = Stage::Verify;
      QTRY_COMPARE(session.phase(), QString("verify"));
      session.pause(false);
      QCOMPARE(home.pauseRequest.load(), -1);
      home.access = shareAccess(zeph::standard);
      home.stage = Stage::Sharing;
      QTRY_COMPARE(session.phase(), QString("sharing"));
      session.pause(true);
      QCOMPARE(home.pauseRequest.exchange(-1), 1);
      home.stage = Stage::Link;
      QTRY_COMPARE(session.phase(), QString("link"));
      session.pause(false);
      QCOMPARE(home.pauseRequest.load(), -1);
      session.pause(true);
      QCOMPARE(home.pauseRequest.exchange(-1), 1);
      home.stage = Stage::Paused;
      QTRY_COMPARE(session.phase(), QString("paused"));
      session.pause(false);
      QCOMPARE(home.pauseRequest.exchange(-1), 0);
      session.stop();
      QTRY_VERIFY(!session.busy());
      QVERIFY(!home.cancel && home.address.empty() && !home.account &&
              !home.folder);
      QCOMPARE(session.phase(), QString("idle"));
    }
    QCOMPARE(starts.load(), 2);
  }
  void workerFailure() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    Workspace home(folder.path().toStdWString());
    HostWorkspaceModel session(
        home, []() -> int { throw std::runtime_error("test"); });
    QSignalSpy notices(&session, &HostWorkspaceModel::notice);
    QVERIFY(session.share(true, "10.0.0.1:49999"));
    QTRY_VERIFY(!session.busy());
    QCOMPARE(notices.count(), 1);
    QCOMPARE(notices.last().front().toString(), QString("failed"));
    QVERIFY(home.address.empty());
    QVERIFY(session.setPreference("delay", 1));
  }
};

QTEST_MAIN(HostWorkspaceTest)
#include "win_workspace_test.moc"
