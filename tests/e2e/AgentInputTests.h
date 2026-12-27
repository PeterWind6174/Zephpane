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
  v.held[108] = 31;
  v.held[109] = 32;
  const auto resume = [&](int track, int serial) {
    v.mediaEvent(
        {{"type", "resumeVideo"}, {"track", track}, {"serial", serial}});
  };
  resume(108, 0);
  resume(108, 30);
  resume(108, 32);
  QCOMPARE(v.held.value(108), 31);
  QCOMPARE(v.held.value(109), 32);
  resume(109, 32);
  QVERIFY(!v.held.contains(109) && v.held.contains(108));
  resume(108, 31);
  QVERIFY(v.held.empty());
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
  // A chooser has its own process. The first fresh typing gesture after
  // closing it follows the exact foreground document without activating it.
  auto closeSelector = [&] {
    v.sources[12] = J{{"id", 12}, {"epoch", 1}, {"track", 112}, {"geometry", 1},
                      {"app", ":Zephpane:WindowsChooser"}, {"systemDialog", true}};
    v.receive({{"type", "remove"}, {"key", "s12"}, {"epoch", 1},
               {"revision", qint64(v.revision + 1)}});
  };
  closeSelector();
  auto key = event(8, "key", 0);
  key["down"] = true;
  key["vk"] = 17;
  auto staleKey = key;
  staleKey["geometry"] = 0;
  auto lift = key;
  lift["down"] = false;
  post(encode(staleKey) + encode(lift) + encode(key) + encode(lift));
  verify({lift, J{{"action", "followFocus"}, {"id", 8}, {"track", 108}, {"geometry", 4}},
          key, lift});
  closeSelector();
  post(encode(down) + encode(up) + encode(key) + encode(lift));
  verify({down, up, key, lift});
  // A startup screen can give way to the editor. Only the matching
  // application gets a single check and we never retry expired input.
  v.typingFocus = {false, "other", QDeadlineTimer(10000)};
  post(encode(key) + encode(lift));
  verify({key, lift});
  v.typingFocus = {false, app, QDeadlineTimer(0)};
  post(encode(key) + encode(lift));
  verify({key, lift});
  v.typingFocus = {false, app, QDeadlineTimer(10000)};
  post(encode(key) + encode(lift) + encode(key) + encode(lift));
  verify({J{{"action", "followFocus"}, {"id", 8}, {"track", 108}, {"geometry", 4}},
          key, lift, key, lift});
  auto esc = key, escUp = lift;
  esc["vk"] = 27;
  escUp["vk"] = 27;
  post(encode(esc) + encode(escUp) + encode(key) + encode(lift) + encode(key) + encode(lift));
  verify({esc, escUp, J{{"action", "followFocus"}, {"id", 8}, {"track", 108}, {"geometry", 4}},
          key, lift, key, lift});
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
  v.applyInputBoundary(false, v.inputVersion - 1);
  auto next = event(8, "down", 20), release = event(8, "up", 20);
  post(encode(down) + encode(up) + encode(next) + encode(release));
  verify({next, release});

  // A viewer-only timeout can come and go while the host is still in the
  // same generation. Complete a partially delivered pre-pause click after
  // recovery. Only a new click should reach the ordered channel.
  auto keyHeld = event(8, "key", 21);
  keyHeld["down"] = true;
  post(encode(keyHeld));
  verify({keyHeld});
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
  verify({J{{"action", "blur"}, {"id", 8}, {"track", 208}, {"geometry", 4}}});
  const auto paused = event(8, "key", 21);
  const auto delayedBlur = event(8, "blur", 21);
  v.checkPulse(now - 300, 2, 1, 1500);
  QVERIFY(v.linkPaused());
  v.checkPulse(now, 3, 2, 1500);
  QVERIFY(!v.paused());
  QCOMPARE(v.inputVersion, 6u);
  const auto again = event(8, "down", 22), lifted = event(8, "up", 22);
  post("\n" + queuedUp + encode(paused) + encode(again) + encode(lifted));
  verify({again, lifted});
  // A surface reconfigured for resume may have a final blur in its pipe.
  // It must not unbind a window that was just activated again.
  const auto activeAgain = event(8, "activate", 22);
  const auto typed = event(8, "text", 22);
  post(encode(activeAgain) + encode(delayedBlur) + encode(typed));
  verify({activeAgain, typed});
  const auto currentBlur = event(8, "blur", 23);
  post(encode(currentBlur));
  verify({currentBlur});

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
  const auto packet = [&](J j) {
    // A legacy source without chooser fields is normalized before IPC.
    // Keep the byte-for-byte comparison, including both explicit booleans.
    if (j.value("type") == "source") {
      j["systemDialog"] = false;
      j["dialogForeground"] = false;
    }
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
  QSignalSpy receipts(&v, &Viewer::operationFinished);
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
  QCOMPARE(receipts.size(), 5);
  QCOMPARE(receipts.at(0).first().toJsonObject()["op"].toInteger(),
           previous + 1);
  QCOMPARE(receipts.at(2).first().toJsonObject()["id"].toInt(), 9);
  QVERIFY(receipts.at(3).first().toJsonObject()["ok"].toBool());
  QVERIFY(!receipts.last().first().toJsonObject()["ok"].toBool());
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
  // Minimize and restore race with the host moving the window. Both
  // commands referred to the old geometry, which the host can reject.
  v.updateInterest(v.sources[9], 2);
  verify({level(9, 2)});
  J moved = v.sources.value(9);
  moved["type"] = "source";
  moved["geometry"] = 5;
  v.source(moved);
  verify({level(9, 0), level(9, 2)});
  QVERIFY(v.retiredForWake.contains(moved["track"].toInteger()));
  v.retryWake(moved, v.viewerGeneration - 1);
  v.retryWake(v.sources.value(8), v.viewerGeneration); // still minimized
  v.retryWake(moved, v.viewerGeneration);
  verify({level(9, 0), level(9, 2)});
  // Moving an independently hidden window must not wake it.
  J hidden = v.sources.value(8);
  hidden["type"] = "source";
  hidden["geometry"] = 6;
  v.source(hidden);
  verify({level(8, 0)});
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
  const auto updates = onFirst + clear(8) + packet(moved) + packet(hidden) +
                       onSecond + clear(9) + back +
                       clear(8) + packet(limited) + observing + clear(8) +
                       packet(row) + finalCursor;
  QTRY_VERIFY(pipe.bytesAvailable() >= updates.size());
  QCOMPARE(pipe.readAllStandardOutput(), updates);

  // Simulate delayed host activation replies with no interaction with
  // the native desktop. Both windows share the same process.
  v.viewerPulse = {};
  v.sources.remove(10);
  v.apps[app] = J{{"title", app}};
  v.prefs["singleApp"] = false;
  QList<int> yields;
  v.yieldProbe = [&](int pid) {
    yields << pid;
    return true;
  };
  const auto select = [&](int id) {
    const auto r = v.sources.value(id);
    v.selectEntry({{"id", id}, {"app", app}});
    return J{{"action", "activate"},
             {"id", id},
             {"track", r["track"]},
             {"geometry", r["geometry"]}};
  };
  const auto response = [&](int id, int target) {
    const auto r = v.sources.value(target);
    return J{{"type", "ack"},
             {"action", "activate"},
             {"ok", true},
             {"op", qint64(v.activationOp)},
             {"id", id},
             {"target", target},
             {"targetTrack", r["track"]},
             {"targetGeometry", r["geometry"]}};
  };
  const auto confirmed = [&](const J &ack) {
    return packet(
        J{{"type", "activate"}, {"id", ack["target"]}, {"op", ack["op"]}});
  };
  // A just-launched editor can settle on its real size before the splash
  // frame reaches AppKit. Only the new frame can complete the selection.
  {
    J editor{{"type", "source"}, {"app", app}, {"epoch", 1}, {"id", 11},
             {"owner", 0}, {"track", 411}, {"geometry", 1}};
    v.sources[11] = editor;
    const auto launch = [&](int op) {
      v.launchOp = op;
      v.launching = app;
      v.existingAtLaunch = {8, 9};
      v.receive({{"type", "launchResult"}, {"op", op}, {"id", 11},
                 {"epoch", 1}, {"revision", qint64(v.revision + 1)}});
    };
    // First-frame replacement must not release a link pause.
    const auto wasWaiting = std::exchange(v.reselectAfterLink, true);
    const auto restore = qScopeGuard([&] { v.reselectAfterLink = wasWaiting; });
    launch(80);
    editor["geometry"] = 2;
    v.source(editor);
    QVERIFY(!v.activationOp && v.pendingActivation.isEmpty());
    const auto blocked = packet(editor);
    v.reselectAfterLink = false;
    launch(81);
    QCOMPARE(v.typingFocus.firstWindow, 11);
    QVERIFY(!v.activationOp && v.pendingActivation.value("id") == 11);
    editor["track"] = 412;
    editor["geometry"] = 3;
    v.source(editor);
    agent->displayed.insert(411);
    v.requestActivation();
    QVERIFY(!v.activationOp && v.pendingActivation.value("track") == 412);
    agent->displayed.insert(412);
    v.requestActivation();
    QVERIFY(v.activationOp);
    const auto previousAck = response(11, 11);
    verify({J{{"action", "activate"}, {"id", 11}, {"track", 412}, {"geometry", 3}}});
    const auto firstUpdate = packet(editor);
    editor["geometry"] = 4;
    v.source(editor);
    v.confirmActivation(previousAck);
    v.requestActivation();
    QVERIFY(!v.activationOp && v.pendingActivation.isEmpty() && yields.isEmpty());
    verify({});
    const auto updates = blocked + firstUpdate + packet(editor);
    QTRY_VERIFY(pipe.bytesAvailable() >= updates.size());
    QCOMPARE(pipe.readAllStandardOutput(), updates);
    v.sources.remove(11);
    v.typingFocus = {};
  }
  agent->displayed = {308, 309};
  const auto request = select(8);
  const auto accepted = response(8, 8);
  QVERIFY(v.activationOp);
  v.updateInterest(v.sources[9], 0);
  v.confirmActivation(accepted);
  v.confirmActivation(accepted);
  QCOMPARE(yields, QList<int>{int(pipe.processId())});
  // Reject a live selection before retiring any tracks. Refusal must not
  // send an activate to AppKit or retry on the wire, even on a late success.
  select(8);
  QVERIFY(v.activationOp);
  auto refused = response(8, 8);
  const auto obsolete = refused;
  refused["ok"] = false;
  refused["reason"] = "foreground";
  for (const auto *field : {"target", "targetTrack", "targetGeometry"})
    refused.remove(field);
  v.confirmActivation(refused);
  v.confirmActivation(obsolete);
  QCOMPARE(v.note, QString("Windows 未将所选窗口切到前台"));
  QVERIFY(!v.activationOp && v.pendingActivation.isEmpty());
  QCOMPARE(yields.size(), 1);
  // A response redirected to a modal child that has just been hidden
  // must not bring that child back. Nor should hiding the selected parent.
  v.sources[9]["owner"] = 8;
  select(8);
  v.confirmActivation(response(8, 9));
  select(8);
  const auto late = response(8, 8);
  v.updateInterest(v.sources[8], 0);
  const bool cancelled = !v.activationOp && v.pendingActivation.isEmpty();
  v.confirmActivation(late);
  verify({request, level(9, 0), request, request, request, level(8, 0)});
  QCOMPARE(yields.size(), 1);
  QVERIFY(cancelled);
  // A deliberate wake waits for a displayed frame on a replacement
  // track, even if the other app is still selected in single-app mode.
  v.sources[9].remove("owner");
  v.solo = "other";
  v.prefs["singleApp"] = true;
  QVERIFY(v.filtered(app));
  select(8);
  QVERIFY(!v.pendingActivation.isEmpty() && !v.activationOp);
  const auto wake = level(8, 2);
  // A live title change updates the catalog without replacing the
  // requested window while the new video track is being published.
  auto title = row;
  title["title"] = "Document";
  v.source(title);
  auto replacement = title;
  replacement["track"] = 408;
  v.source(replacement);
  v.requestActivation();
  QVERIFY(!v.pendingActivation.isEmpty() && !v.activationOp);
  agent->displayed.insert(408);
  v.requestActivation();
  QVERIFY(v.activationOp);
  const auto awakened = response(8, 8);
  v.confirmActivation(awakened);
  QCOMPARE(v.solo, app);
  const auto soloConfig = v.agentConfiguration(app);
  QVERIFY(soloConfig.value("solo").toBool());
  QCOMPARE(soloConfig.value("inputVersion").toInteger(), qint64(v.inputVersion));
  auto current = request;
  current["track"] = 408;
  verify({wake, current});
  // Changing access in place also invalidates an in-flight operation,
  // even if the original access returns before the reply.
  select(8);
  const auto old = response(8, 8);
  auto restricted = replacement;
  restricted["restricted"] = true;
  v.source(restricted);
  v.source(replacement);
  v.confirmActivation(old);
  QVERIFY(v.pendingActivation.isEmpty() && !v.activationOp);
  verify({current});
  // Occlusion alone does not cancel selection. A visible modal of
  // the same application is a legitimate activation target.
  auto modal = v.sources.value(9);
  modal["owner"] = 8;
  modal["track"] = 409;
  modal["type"] = "source";
  v.source(modal);
  select(8);
  v.updateInterest(replacement, 1);
  const auto redirected = response(8, 9);
  v.confirmActivation(redirected);
  verify({current, level(8, 1)});
  const auto reveal =
      packet(J{{"type", "local"}, {"id", 8}, {"kind", "reveal"}});
  // Choosing a view-only window is a local request. No remote activation,
  // either when the whole session is read-only or just this window.
  v.rights &= ~zeph::Input;
  select(8);
  verify({});
  QVERIFY(v.pendingActivation.isEmpty() && !v.activationOp);
  v.rights |= zeph::Input;
  v.source(restricted);
  select(8);
  verify({});
  QVERIFY(v.pendingActivation.isEmpty() && !v.activationOp);
  v.rights &= ~zeph::Fusion;
  select(8);
  verify({});
  QVERIFY(v.pendingActivation.isEmpty() && !v.activationOp);
  const auto local = [&](int op) {
    return packet(J{{"type", "activate"}, {"id", 8}, {"op", op}});
  };
  pipe.closeWriteChannel();
  QVERIFY(pipe.waitForFinished(2000));
  QCOMPARE(yields.size(), 5);
  auto output = pipe.readAllStandardOutput();
  for (const auto &expected : {confirmed(accepted), clear(8), reveal, packet(title),
                               packet(replacement), confirmed(awakened), packet(soloConfig),
                               packet(restricted),
                               packet(replacement), packet(modal), confirmed(redirected),
                               local(-1), packet(restricted), local(-2)}) {
    QVERIFY(output.size() >= 4);
    const auto length = qFromBigEndian<quint32>(output.constData());
    QCOMPARE(length, quint32(expected.size() - 4));
    QCOMPARE(output.mid(4, length), expected.mid(4));
    output.remove(0, 4 + length);
  }
  QVERIFY(output.isEmpty());
  v.agents.clear();
}
