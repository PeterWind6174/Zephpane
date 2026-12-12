#include "../../endpoints/macos/viewer/Viewer.h"
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QTcpServer>
#include <QtTest>
class ViewerTests : public QObject {
  Q_OBJECT
private slots:
  void livePreparation();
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

// Opt-in two-machine test. The Windows host is the unmodified release binary.
// It must still show its normal dialog, and both codes must be checked.
void ViewerTests::livePreparation() {
  const auto addr = qEnvironmentVariable("ZP_TEST_PREP_ADDRESS");
  if (addr.isEmpty())
    QSKIP("Requires a consenting host and the separate desktop_probe");
  const auto token = qEnvironmentVariable("ZP_TEST_TOKEN");
  const auto which = qEnvironmentVariable("ZP_TEST_CASE", "all");
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  QVERIFY(QStringList({"all", "desktop", "focus", "recover", "edge", "stop",
                       "expired", "abandon", "rejected", "drop", "views",
                       "priority", "readonly"})
              .contains(which));
  const auto title = "Zephpane QA " + token;
  Viewer v;
  QMap<quint64, QJsonObject> acks;
  connect(&v, &Viewer::operationFinished, this,
          [&](const QJsonObject &ack) { acks[ack["op"].toInteger()] = ack; });
  bool paired = false;
  QElapsedTimer consent;
  connect(&v, &Viewer::changed, this, [&] {
    if (!paired && v.status().contains('\n')) {
      paired = true;
      consent.start();
      qInfo().noquote() << "PAIR" << v.status().section('\n', -1);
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
  if (which == "priority") {
    auto a = v.sources.first();
    QVERIFY(click(a, true, "A0", 0));
    QVERIFY(shift(a));
    auto oldGeneration = v.inputVersion;
    qInfo() << "WAITING FOR LOCAL PAUSE";
    QTRY_VERIFY_WITH_TIMEOUT(v.suspended, 50000);
    QVERIFY(oldGeneration != v.inputVersion);
    QVERIFY(mark(a, "BAD", false));
    qInfo() << "WAITING FOR LOCAL RESUME";
    QTRY_VERIFY_WITH_TIMEOUT(!v.suspended, 60000);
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
    QVERIFY(click(a, true, "RET", 0));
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
  auto choose = [&](int id, int target) {
    const auto row = v.sources.value(id);
    if (!id || !ready(id) || !ready(target))
      return false;
    v.selectEntry({{"id", id}, {"app", row["app"]}});
    const auto op = v.activationOp;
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
QTEST_MAIN(ViewerTests)
#include "ViewerTests.moc"
