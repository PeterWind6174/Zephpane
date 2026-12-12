#include "../../endpoints/macos/viewer/DesktopShell.h"
#include "../../endpoints/macos/viewer/Viewer.h"
#include "McpTestClient.h"
#include "policy.h"
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTcpServer>
#include <QtTest>
class ViewerTests : public QObject {
  Q_OBJECT
  void testTransfer(bool live);
private slots:
  void livePreparation();
  void workspace();
  void transferCenter();
  void silentOutput() {
    if (qEnvironmentVariableIsSet("ZP_TEST_AUDIO_DEVICE"))
      QVERIFY(silentQueueCheck());
    else
      QSKIP("Requires a live Mac output device");
  }
  void clipboardFormats() {
    QVERIFY(isolatedClipboardCheck());
    Viewer v;
    QVERIFY(!v.dataControls.synchronize(3, zeph::ClipText, true));
    QVERIFY(!v.dataControls.pasteFiles());
  }
  void liveFiles();
  void lanPairing();
  void discovery();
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
      else
        done({{"ok", true}, {"nodes", A{J{{"actions", A{"toggle"}}}}}});
    };
    QVERIFY(broker.issue("", true, true).isEmpty());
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
    auto calls = count;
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
  QVERIFY(QStringList({"all",      "desktop",  "focus",       "recover",
                       "edge",     "stop",     "expired",     "abandon",
                       "rejected", "drop",     "views",       "cycles",
                       "media",    "priority", "readonly",    "agent",
                       "ax",       "layout",   "layout-drop", "layout-crash"})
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
        stats().contains("encoded") && stats().contains("decoded"), 10000);
    QVERIFY(stats()["configured"].toBool());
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
    qint64 sample = 0;
    v.layerProbe = [&](qint64 frame, int state) {
      if (expected >= 0 && frame == track && state == expected && !sample)
        sample = timing.nsecsElapsed();
    };
    QVector<double> samples;
    for (int i = 0; i < 54; i++) {
      QVERIFY(v.connected() && ready(id));
      expected = (i + 1) % 2;
      sample = 0;
      timing.start();
      auto op = post(row, "text", {{"text", "L;"}});
      QVERIFY(accepted(op));
      QVERIFY(QTest::qWaitFor([&] { return sample != 0; }, 4200));
      auto delay = double(sample) / 1e6;
      if (i >= 4)
        samples.append(delay);
      qInfo() << "paint-sample" << i << "ms" << delay;
      QVERIFY(!v.held.contains(track) || v.held[track] != seq);
      QTest::qWait(17 + i % 5);
    }
    v.layerProbe = {};
    std::sort(samples.begin(), samples.end());
    qInfo() << "input-to-layer samples" << samples.size() << "p50"
            << samples[24] << "p95" << samples[47] << "p99" << samples[49];
    QTRY_VERIFY_WITH_TIMEOUT(v.held.contains(track), 12000);
    QVERIFY(v.held[track] > seq);
    v.updateInterest(row, 0);
    QTRY_VERIFY_WITH_TIMEOUT(stats().value("interest", -1) == 0, 5500);
    auto prior = stats().value("captured").toLongLong();
    QTest::qWait(1400);
    QCOMPARE(stats().value("captured").toLongLong(), prior);
    QVERIFY(!v.held.contains(track));
    QElapsedTimer wake;
    wake.start();
    QVERIFY(!ready(id));
    v.updateInterest(row, 3);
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
    QTRY_VERIFY_WITH_TIMEOUT(v.held.contains(track), 12000);
    v.setPreference("quality", "economy");
    QTRY_VERIFY_WITH_TIMEOUT(
        v.video()["fps"].toInt() == 15 && !v.held.contains(track), 6000);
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
    v.prefs["restoreDelay"] = which == "layout-drop" ? 4 : 30;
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
    if (which == "layout-drop") {
      qInfo() << "layout-test abrupt transport loss";
      v.peer.reset();
      v.disconnectHost();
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
          for (int y : {29, 69, 104, 142})
            for (int dx : {49, 114, 202, 279}) {
              const auto *p = &f.bgra[4 * (y * f.width + f.width - dx)];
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
        post(mainFeed(), "down", {{"x", 2485. / 2560.}, {"y", 69. / 1440.}}),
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
#include "PairTests.h"
#include "TransferTests.h"
#include "WorkspaceTests.h"
QTEST_MAIN(ViewerTests)
#include "ViewerTests.moc"
