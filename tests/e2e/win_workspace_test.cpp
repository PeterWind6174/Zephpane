#include "WorkspaceNavChecks.h"
#include "quick-workspace.h"
#include "trust-store.h"
#include <QQmlApplicationEngine>
#include <QTemporaryDir>
#include <thread>
#include <winrt/base.h>

using namespace std::chrono_literals;
using Stage = Workspace::Stage;

class HostWorkspaceTest final : public QObject {
  Q_OBJECT
private Q_SLOTS:
  void initTestCase() {
    QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
    winrt::init_apartment(winrt::apartment_type::single_threaded);
  }
  void cleanupTestCase() { winrt::uninit_apartment(); }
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
    auto click = [&](const char *name) {
      auto *item = window->findChild<QQuickItem *>(name);
      QVERIFY(item);
      QTRY_VERIFY(item->isVisible() && item->width() > 1);
      QTest::mouseClick(
          window, Qt::LeftButton, {},
          item->mapToScene(item->boundingRect().center()).toPoint());
    };
    click("controlPreview");
    auto *notice = window->findChild<QQuickItem *>("workspaceNotice");
    QVERIFY(notice && notice->isVisible());
    QCOMPARE(starts.load(), 0);
    QVERIFY(home.address.empty() && !home.waiting && !session.announcing());
    QVERIFY(!std::filesystem::exists(home.state / L"lan-device.dat"));
    click("accessPage");
    QTRY_COMPARE(window->property("section").toInt(), 5);
    click("nav0");
    checkWorkspaceNavigation(window);
    for (auto language : {"zh-Hans", "en", "zh-Hant"}) {
      QVERIFY(session.setPreference("language", language));
      for (auto theme : {"light", "dark", "system"}) {
        QVERIFY(session.setPreference("theme", theme));
        for (int width : {812, 920, 1036}) {
          window->resize(width, 555);
          for (int page : {0, 5, 1, 2, 4, 3}) {
            window->setProperty("section", page);
            QCoreApplication::processEvents();
            QCOMPARE(window->property("section").toInt(), page);
          }
        }
      }
    }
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
    QVERIFY(session.saveMac("  192.168.2.30  "));
    QVERIFY(session.setPreference("language", "zh-Hant"));
    QVERIFY(session.setPreference("delay", 30));
    QVERIFY(session.setPreference("theme", "dark"));
    QVERIFY(session.setPreference("listMode", true));
    QVERIFY(session.setPreference("compact", true));
    auto prefs = HostOptions::load(home.state);
    QVERIFY(prefs.dense && prefs.compact && prefs.theme == L"dark");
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
