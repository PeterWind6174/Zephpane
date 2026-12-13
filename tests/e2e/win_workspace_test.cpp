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
    QQmlApplicationEngine engine;
    QStringList warnings;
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
    auto item = [w](const QString &key) {
      auto find = [&](auto &&self, QQuickItem *node) -> QQuickItem * {
        if (node->objectName() == key)
          return node;
        for (auto *child : node->childItems())
          if (auto *result = self(self, child))
            return result;
        return nullptr;
      };
      return find(find, w->contentItem());
    };
    auto click = [&](const QString &id) {
      // Visibility changes synchronously. A modal's position and layout
      // settle on the following offscreen frame.
      QSignalSpy presented(w, &QQuickWindow::frameSwapped);
      w->update();
      QTRY_VERIFY_WITH_TIMEOUT(!presented.isEmpty(), 1800);
      QTRY_VERIFY(item(id) && item(id)->isVisible() && item(id)->isEnabled());
      auto *button = item(id);
      QSignalSpy fired(button, SIGNAL(clicked()));
      QVERIFY(fired.isValid());
      QVERIFY(button->width() > 1 && button->height() > 1);
      auto p = button->mapToScene(button->boundingRect().center()).toPoint();
      QVERIFY(p.x() >= 0 && p.x() < w->width() && p.y() >= 0 &&
              p.y() < w->height());
      QTest::mouseClick(w, Qt::LeftButton, {}, p);
      QCOMPARE(fired.count(), 1);
    };
    for (bool revoke : {false, true}) {
      click("trustDetails0");
      QTRY_VERIFY(popup->property("visible").toBool());
      QCOMPARE(popup->property("rights").toUInt(),
               uint32_t(zeph::Desktop | zeph::Input));
      const auto text = popup->property("permissions").toString();
      QVERIFY(text.contains("Desktop") && text.contains("Keyboard") &&
              !text.contains("Fusion") && !text.contains("Audio"));
      QTRY_VERIFY(item("trustRevoke") && item("trustRevoke")->isVisible());
      const auto pos =
          item("trustRevoke")
              ->mapToScene(item("trustRevoke")->boundingRect().center());
      click("trustRevoke");
      QTRY_VERIFY(popup->property("confirming").toBool());
      QTRY_VERIFY(item("trustConfirm") && item("trustConfirm")->isVisible());
      QTRY_VERIFY(!item("trustConfirm")
                       ->contains(item("trustConfirm")->mapFromScene(pos)));
      QCOMPARE(loadTrust(home.state).entries.size(), size_t(1));
      click(revoke ? "trustConfirm" : "trustCancel");
      QTRY_VERIFY(!popup->property("visible").toBool());
      QCOMPARE(loadTrust(home.state).entries.size(), size_t(!revoke));
    }
    QVERIFY(!session.busy() && !session.announcing() &&
            session.devices().isEmpty());
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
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
