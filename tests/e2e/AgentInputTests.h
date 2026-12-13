#pragma once
#include <QtEndian>
#include <tuple>

// Exercise both Agent pipe formats and the actual ordered control channel
// without launching a desktop helper or generating OS input.
void ViewerTests::agentInput() {
  using J = QJsonObject;
  QTcpServer unused;
  QVERIFY(unused.listen(QHostAddress::LocalHost));
  const auto address = QString("127.0.0.1:%1").arg(unused.serverPort());
  unused.close();
  zeph::Peer host(true, address.toStdString());
  Viewer v;
  v.setPreference("rememberDevices", false);
  v.setPreference("lanKey", false);
  QList<J> received;
  QString code;
  const auto poll = [&] {
    for (const auto &e : host.poll()) {
      if (e.kind == zeph::Event::Pair)
        code = QString::fromStdString(e.text);
      if (e.kind == zeph::Event::Control)
        received << QJsonDocument::fromJson(QByteArray::fromStdString(e.text))
                        .object();
    }
  };
  v.connectHost(address);
  QVERIFY(QTest::qWaitFor(
      [&] {
        poll();
        return v.checkCodes() && !code.isEmpty();
      },
      10000));
  QVERIFY(v.status().contains(code));
  v.confirmPeer();
  QVERIFY(QTest::qWaitFor(
      [&] {
        poll();
        return !received.empty();
      },
      5000));
  QCOMPARE(received.takeFirst()["action"].toString(), "confirm");
  QVERIFY(host.send(
      R"({"type":"reset","epoch":1,"revision":1,"inputVersion":5,"device":"{01020304-0000-0000-0000-000000000001}","mode":"fusion","rights":7})"));
  QTRY_VERIFY_WITH_TIMEOUT(v.connected(), 5000);
  v.timer.stop();
  QVERIFY(v.isFusion && !v.suspended && v.agents.empty());
  const auto app = QStringLiteral("editor");
  for (int id : {8, 9, 10})
    v.sources[id] = J{{"app", id == 10 ? "other" : app},
                      {"epoch", 1},
                      {"id", id},
                      {"track", 100 + id},
                      {"geometry", 4}};
  v.supportsMedia = true;
  Viewer::Agent input;
  input.app = app;
  input.process.start("/bin/cat");
  QVERIFY(input.process.waitForStarted());
  const auto finish = qScopeGuard([&] {
    input.process.closeWriteChannel();
    input.process.waitForFinished(1000);
  });
  const auto post = [&](QByteArray bytes) {
    auto &pipe = input.process;
    const auto need = pipe.bytesAvailable() + bytes.size();
    QCOMPARE(pipe.write(bytes), bytes.size());
    QVERIFY(
        QTest::qWaitFor([&] { return pipe.bytesAvailable() >= need; }, 2000));
    v.readAgent(input);
  };
  const auto encode = [](const J &packet) {
    return QJsonDocument(packet).toJson(QJsonDocument::Compact) + '\n';
  };
  const auto event = [&](int id, QString action, int gesture) {
    const auto row = v.sources.value(id);
    return J{{"epoch", 1},
             {"id", id},
             {"track", row["track"]},
             {"geometry", row["geometry"]},
             {"inputVersion", int(v.inputVersion)},
             {"viewerGeneration", v.viewerGeneration},
             {"action", action},
             {"gesture", gesture},
             {"button", 0},
             {"x", .375},
             {"y", .25}};
  };
  // A report on the same ordered channel closes each batch, including
  // batches that must be dropped entirely. No sleeps to infer absence.
  const auto verify = [&](QList<J> expected) {
    J barrier{{"action", "report"}};
    const auto last = v.send(barrier);
    QVERIFY(last);
    expected << barrier;
    QVERIFY(QTest::qWaitFor(
        [&] {
          poll();
          return !received.empty() &&
                 quint64(received.back()["op"].toInteger()) == last;
        },
        4000));
    auto actual = std::exchange(received, {});
    QCOMPARE(actual.size(), expected.size());
    qint64 op = last - expected.size();
    for (auto &row : expected) {
      row.remove("viewerGeneration");
      row["op"] = ++op;
      row["epoch"] = 1;
      row["inputVersion"] = int(v.inputVersion);
      QCOMPARE(actual.takeFirst(), row);
    }
  };
  const auto down = event(8, "down", 1), up = event(8, "up", 1);
  auto half = encode(down);
  post(half.first(half.size() / 2));
  verify({});
  post(half.mid(half.size() / 2) + encode(up));
  verify({down, up});
  QList<J> burst;
  QByteArray bytes;
  for (int i = 2; i <= 17; ++i) {
    for (auto action : {"down", "up"}) {
      burst << event(8 + i % 2, action, i);
      bytes += encode(burst.last());
    }
  }
  post(bytes);
  verify(burst);
  // A surface can send only native input and actions on that window. All
  // session changes and data operations are owned by the viewer.
  const QStringList surfaceActions{"activate", "blur", "close",
                                   "maximize", "move", "key",
                                   "wheel",    "zoom", "text"};
  QList<J> events;
  bytes.clear();
  for (const auto &kind : surfaceActions) {
    auto j = event(8, kind, 0);
    events << j;
    bytes += encode(j);
  }
  post(bytes);
  verify(events);
  bytes.clear();
  for (const auto *kind : {"mode", "launch", "layout", "openDocument",
                           "goodbye", "confirm", "report", "unknown", "resize"})
    bytes += encode(event(8, kind, 0));
  auto other = down;
  other["type"] = "unrecognized";
  post(bytes + encode(other));
  verify({});
  bytes = encode(event(10, "down", 18));
  for (auto field : {"epoch", "geometry", "track", "inputVersion", "id"}) {
    auto stale = down;
    stale[field] = 1234;
    bytes += encode(stale);
  }
  post(bytes);
  verify({});
  // The exact same record may already be queued when a window is retired
  // or access is revoked. Blur must still be able to release held keys.
  const auto blur = event(8, "blur", 18);
  auto blocked = [&] {
    v.pendingActivation = v.sources[9];
    post(encode(down) + encode(up) + encode(blur));
    verify({blur});
    QCOMPARE(v.pendingActivation, v.sources[9]);
    v.pendingActivation = {};
  };
  v.suspended = true;
  blocked();
  v.suspended = false;
  v.hiddenView = true;
  blocked();
  v.hiddenView = false;
  v.rights &= ~zeph::Input;
  blocked();
  v.rights |= zeph::Input;
  v.sources[8]["restricted"] = true;
  blocked();
  v.sources[8].remove("restricted");
  v.parked.insert(app);
  blocked();
  v.parked.clear();
  v.solo = "other";
  blocked();
  v.solo.clear();
  v.rights &= ~zeph::Fusion;
  blocked();
  v.rights |= zeph::Fusion;
  // The timer has not yet observed the timeout. Do not clear an independent
  // pending activation for an operation that could not be sent.
  v.viewerPulse.observe(1, 1, 0, 1500);
  blocked();
  v.viewerPulse = {};
  v.isFusion = false;
  blocked();
  input.app.clear();
  v.sources[8]["app"] = "";
  auto resizeDesktop = event(8, "resize", 0);
  resizeDesktop["resizeToken"] = 1;
  post(encode(event(8, "close", 0)) + encode(event(8, "maximize", 0)) +
       encode(resizeDesktop));
  verify({});
  post(encode(down) + encode(up));
  verify({down, up});
  v.isFusion = true;
  blocked();
  v.isPreview = true;
  post(encode(down) + encode(up));
  verify({down, up});
  v.isPreview = false;
  input.app = app;
  v.sources[8]["app"] = app;
  v.updateInterest(v.sources[8], 0);
  verify({J{{"action", "visibility"},
            {"id", 8},
            {"track", 108},
            {"geometry", 4},
            {"level", 0}}});
  blocked();
  const auto sibling = event(9, "down", 19);
  post(encode(sibling));
  verify({sibling});
  // Requesting a wake is not enough. Only a replacement track may send.
  v.updateInterest(v.sources[8], 3);
  verify({J{{"action", "visibility"},
            {"id", 8},
            {"track", 108},
            {"geometry", 4},
            {"level", 3}}});
  blocked();
  v.retireVideo(108);
  v.sources[8]["track"] = 208;
  v.inputVersion++;
  auto next = event(8, "down", 20), release = event(8, "up", 20);
  post(encode(down) + encode(up) + encode(next) + encode(release));
  verify({next, release});

  // A viewer-only timeout can come and go while the host is still in the
  // same generation. Complete a partially delivered pre-pause click after
  // recovery. Only a new click should reach the ordered channel.
  auto queued = encode(event(8, "down", 21));
  auto queuedUp = encode(event(8, "up", 21));
  post(queued.chopped(1));
  using namespace std::chrono;
  const auto now =
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch())
          .count();
  v.checkPulse(now - 2400, 1, 0, 1500);
  v.checkPulse(now - 900);
  QVERIFY(v.linkPaused());
  const auto paused = event(8, "key", 21);
  v.checkPulse(now - 300, 2, 1, 1500);
  QVERIFY(v.linkPaused());
  v.checkPulse(now, 3, 2, 1500);
  QVERIFY(!v.paused());
  QCOMPARE(v.inputVersion, 6u);
  const auto again = event(8, "down", 22), lifted = event(8, "up", 22);
  post("\n" + queuedUp + encode(paused) + encode(again) + encode(lifted));
  verify({again, lifted});

  // A completed drag should only offer a review for the current surface.
  // Use a temporary sample and never authorize a transfer.
  const auto folder = QDir(v.bundles.path()).canonicalPath();
  QVERIFY(!folder.isEmpty());
  v.rights |= zeph::FileReceive;
  v.fileCenter.bind(v.peer.get(), zeph::FileReceive, false, folder, 6);
  QFile sample(folder + "/sample.txt");
  QVERIFY(sample.open(QIODevice::NewOnly | QIODevice::WriteOnly));
  QCOMPARE(sample.write("local"), 5);
  sample.close();
  const J drop{
      {"type", "dropFiles"},
      {"id", 8},
      {"epoch", 1},
      {"track", 208},
      {"geometry", 4},
      {"inputVersion", 6},
      {"viewerGeneration", v.viewerGeneration},
      {"urls", QJsonArray{QUrl::fromLocalFile(sample.fileName()).toString()}}};
  for (auto key : {"inputVersion", "viewerGeneration", "geometry", "track"}) {
    auto stale = drop;
    stale[key] = 0;
    post(encode(stale));
    QVERIFY(v.documentCenter.offer().isEmpty());
  }
  v.retiredForWake.insert(208);
  post(encode(drop));
  QVERIFY(v.documentCenter.offer().isEmpty());
  v.retiredForWake.clear();
  post(encode(drop));
  QVERIFY(!v.documentCenter.offer()["token"].toString().isEmpty());
  v.documentCenter.dismiss();
  QVERIFY(!v.fileCenter.hasWork());

  // Replies from the host travel to the window via a length-prefixed pipe.
  auto &agent = v.agents[app];
  agent = std::make_unique<Viewer::Agent>();
  agent->app = app;
  auto &pipe = agent->process;
  pipe.start("/bin/cat");
  QVERIFY(pipe.waitForStarted());
  v.configure(*agent);
  QTRY_VERIFY(pipe.bytesAvailable() >= 4);
  const auto size = qFromBigEndian<quint32>(pipe.read(4).constData());
  QVERIFY(size && size < 65536);
  QTRY_VERIFY(pipe.bytesAvailable() >= size);
  const auto config = QJsonDocument::fromJson(pipe.read(size)).object();
  QCOMPARE(config["type"].toString(), "config");
  QCOMPARE(config["viewerGeneration"].toInteger(-1), v.viewerGeneration);
  QCOMPARE(config["inputVersion"].toInteger(-1), 6);
  J reply{{"type", "local"}, {"epoch", 1},        {"id", 8},
          {"geometry", 4},   {"inputVersion", 6}, {"gesture", 20},
          {"track", 208},    {"kind", "move"}};
  auto caption = [&](J j) {
    j["revision"] = qint64(v.revision + 1);
    v.receive(j);
    j["type"] = "caption";
    return j;
  };
  const auto good = caption(reply);
  for (auto field :
       {"id", "epoch", "track", "geometry", "inputVersion", "gesture"}) {
    auto stale = reply;
    stale[field] = 0;
    caption(stale);
  }
  v.hiddenView = true;
  caption(reply);
  v.hiddenView = false;
  v.retiredForWake.insert(208);
  caption(reply);
  v.retiredForWake.clear();
  reply["kind"] = "fit";
  const auto fit = caption(reply);
  const auto packet = [&](const J &j) {
    auto data = encode(j).chopped(1);
    const auto length = qToBigEndian(quint32(data.size()));
    return QByteArray(reinterpret_cast<const char *>(&length), 4) + data;
  };
  // Releasing an edge starts an asynchronous resize. An old failed resize
  // must not snap a newer drag back, even within the same window and epoch.
  const auto captions = packet(good) + packet(fit);
  QTRY_VERIFY(pipe.bytesAvailable() >= captions.size());
  QCOMPARE(pipe.readAllStandardOutput(), captions);
  const auto previous = qint64(v.sequence);
  QList<J> sent;
  for (const auto &[id, width, token] :
       {std::tuple{8, 840, 3}, {9, 915, 1}, {8, 860, 4}}) {
    auto command = event(id, "resize", 0);
    command["width"] = width;
    command["height"] = 600;
    sent << command;
    command["resizeToken"] = token;
    const auto bytes = encode(command);
    QCOMPARE(pipe.write(bytes), bytes.size());
    QTRY_VERIFY(pipe.bytesAvailable() >= bytes.size());
    v.readAgent(*agent);
  }
  auto ack = [&](int id, int delta, bool ok, int token) {
    J j{{"type", "ack"},
        {"epoch", 1},
        {"revision", qint64(v.revision + 1)},
        {"action", "resize"},
        {"id", id},
        {"op", previous + delta},
        {"ok", ok}};
    v.receive(j);
    j["resizeToken"] = token;
    return packet(j);
  };
  ack(8, 1, false, 3);
  ack(9, 3, false, 4);
  const auto siblingResize = ack(9, 2, false, 1);
  const auto currentResize = ack(8, 3, true, 4);
  ack(8, 3, false, 4);
  const auto responses = siblingResize + currentResize;
  QTRY_VERIFY(pipe.bytesAvailable() >= responses.size());
  QCOMPARE(pipe.readAllStandardOutput(), responses);
  verify(sent);

  // Two surfaces in one process. The host may keep the same stationary
  // pointer for a second, so also clear it on a local visibility change.
  v.separatePointer = true;
  auto cursor = [&](int id, bool observe) {
    auto p = v.sources.value(id);
    p["type"] = "pointer";
    p["shape"] = 1;
    p["inputVersion"] = int(v.inputVersion);
    p["observing"] = observe;
    if (observe) {
      p["x"] = .25;
      p["y"] = .75;
    }
    v.pointerUpdate(p);
    return packet(p);
  };
  const auto clear = [&](int id) {
    return packet(J{{"type", "local"}, {"id", id}, {"kind", "clearPointer"}});
  };
  const auto onFirst = cursor(8, false);
  QCOMPARE(v.pointerTarget, 8);
  v.updateInterest(v.sources[9], 0);
  QCOMPARE(v.pointerTarget, 8);
  v.updateInterest(v.sources[8], 0);
  QCOMPARE(v.pointerTarget, 0);
  cursor(8, false);
  QCOMPARE(v.pointerTarget, 0);
  auto level = [&](int id, int value) {
    const auto row = v.sources.value(id);
    return J{{"action", "visibility"},
             {"id", id},
             {"track", row["track"]},
             {"geometry", row["geometry"]},
             {"level", value}};
  };
  verify({level(9, 0), level(8, 0)});
  // A new track wakes each surface. Model an observing-only permission
  // change without waiting for a later pointer sample to clean up.
  v.sources[8]["track"] = 308;
  v.sources[9]["track"] = 309;
  auto row = v.sources[8];
  row["type"] = "source";
  const auto onSecond = cursor(9, false);
  const auto back = cursor(8, false);
  QCOMPARE(v.pointerTarget, 8);
  auto limited = row;
  limited["restricted"] = true;
  v.source(limited);
  QCOMPARE(v.pointerTarget, 0);
  cursor(8, false);
  QCOMPARE(v.pointerTarget, 0);
  const auto observing = cursor(8, true);
  QCOMPARE(v.pointerTarget, 8);
  v.source(row);
  QCOMPARE(v.pointerTarget, 0);
  cursor(8, true);
  QCOMPARE(v.pointerTarget, 0);
  const auto finalCursor = cursor(8, false);
  pipe.closeWriteChannel();
  QVERIFY(pipe.waitForFinished(2000));
  QCOMPARE(pipe.readAllStandardOutput(),
           onFirst + clear(8) + onSecond + clear(9) + back + clear(8) +
               packet(limited) + observing + clear(8) + packet(row) +
               finalCursor);
  v.agents.clear();
}
