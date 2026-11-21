#include "../../endpoints/macos/viewer/Viewer.h"
#include <QFile>
#include <QGuiApplication>
#include <QtTest>
class ViewerTests : public QObject {
  Q_OBJECT
private slots:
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
    row("A", 7, 71, 4);
    row("B", 8, 81, 5);
    row("A", 9, 91, 6);
    QCOMPARE(v.agents.size(), 2U);
    QCOMPARE(v.sources.size(), 3);
    auto *a = v.agents.at("A").get();
    auto *b = v.agents.at("B").get();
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
    QVERIFY(v.agents.at("A")->process.state() == QProcess::Running);
    reset(2, 9, "desktop");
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
QTEST_MAIN(ViewerTests)
#include "ViewerTests.moc"
