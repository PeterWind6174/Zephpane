#pragma once
// Unknown devices must get a terminal denial without permissions or frames.
// Each request uses a newly generated identity.
void ViewerTests::standbyDenial() {
  const auto address = qEnvironmentVariable("ZP_TEST_STANDBY_AT");
  if (address.isEmpty())
    QSKIP("Requires a Windows host already in standby");
  for (int attempt = 1; attempt <= 2; ++attempt) {
    Viewer v;
    v.connectHost(address);
    QVERIFY(v.busy());
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 10000);
    QVERIFY2(v.status().contains("重新核对"), qPrintable(v.status()));
    QVERIFY(!v.connected() && v.agents.empty() && v.sources.isEmpty() &&
            v.devices().isEmpty() && !v.trusted());
    qInfo() << "unknown identity denied" << attempt;
    QTest::qWait(1500);
  }
}

// Opt-in two-machine test. The Mac uses an in-memory identity and temporary
// preferences. Pair against an isolated Windows --workspace only. The operator
// must compare both codes on the host and explicitly grant office access.
void ViewerTests::liveTrusted() {
  const auto address = qEnvironmentVariable("ZP_TEST_PAIR_AT");
  if (address.isEmpty())
    QSKIP("Requires an isolated, consenting Windows host");
  const auto token = qEnvironmentVariable("ZP_TEST_PAIR_TOKEN");
  const int rounds = qEnvironmentVariable("ZP_TEST_PAIR_ROUNDS", "10").toInt();
  const bool compare = qEnvironmentVariableIntValue("ZP_TEST_PAIR_COMPARE") == 1;
  const auto codec = qEnvironmentVariable("ZP_TEST_VIDEO", "auto");
  QVERIFY(codec == "auto" || codec == "avc" || codec == "vp8");
  QVERIFY(rounds >= 0 && rounds <= 100);
  QVERIFY(!compare || QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  const auto title = "Zephpane QA " + token;
  Viewer v;
  v.setPreference("lanKey", true);
  v.setPreference("codec", codec);
  QMap<quint64, QJsonObject> acks;
  QMap<qint64, int> paints;
  connect(&v, &Viewer::operationFinished, this, [&](const QJsonObject &ack) {
    acks[ack["op"].toInteger()] = ack;
  });
  v.layerProbe = [&](qint64 track, int state) { paints[track] = state; };
  auto cleanup = qScopeGuard([&] {
    v.dispatchProbe = {};
    v.layerProbe = {};
    v.disconnectHost();
    v.observeDevices(false);
  });
  auto ready = [&](const QJsonObject &row) {
    auto it = v.agents.find(row["app"].toString());
    return !row.isEmpty() && it != v.agents.end() &&
           it->second->displayed.contains(row["track"].toInteger());
  };
  auto displayed = [&] {
    for (const auto &row : std::as_const(v.sources))
      if (ready(row))
        return true;
    return false;
  };
  auto post = [&](const QJsonObject &row, QString action,
                  QJsonObject request = {}) {
    for (auto k : {"id", "track", "geometry"})
      request[k] = row[k];
    request["action"] = action;
    return v.send(request);
  };
  auto accepted = [&](quint64 op) {
    return op && QTest::qWaitFor([&] { return acks.contains(op); }, 4000) &&
           acks[op]["ok"].toBool();
  };
  v.pairDevice(address, false);
  QVERIFY2(v.busy(), qPrintable(v.status()));
  QVERIFY(QTest::qWaitFor([&] { return v.checkCodes() || !v.busy(); }, 90000));
  QVERIFY2(v.checkCodes(), qPrintable(v.status()));
  qInfo().noquote() << "PAIR" << v.comparison;
  v.confirmPeer();
  QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.busy(); }, 97000));
  QVERIFY2(v.connected(), qPrintable(v.status()));
  QVERIFY(v.trusted() && !v.quickPair && v.isFusion);
  QCOMPARE(v.rights, zeph::standard);
  const auto id = v.deviceKey();
  const auto since = v.trustSince;
  const auto key = v.peerKey;
  const auto initial = v.devices().first().toMap();
  QVERIFY(initial["saved"].toBool());
  QTRY_VERIFY_WITH_TIMEOUT(displayed(), 20000);
  qInfo() << "live-pair" << "reverse" << initial["listen"].toBool()
          << "direct" << initial["direct"].toBool()
          << "days" << v.trustDays << "route" << v.routeKind();
  auto standby = [&] {
    v.disconnectHost();
    v.presence[id].expires = QDeadlineTimer(0);
    v.observeDevices(true);
    return QTest::qWaitFor([&] { return !v.liveEndpoint(id).isEmpty(); }, 7800);
  };
  auto join = [&](int cycle, bool watch, const QString &view) {
    QElapsedTimer clock;
    const auto found = standby();
    if (!found)
      QTest::qWait(1000);
    acks.clear();
    paints.clear();
    clock.start();
    v.connectDevice(id, watch, view, false);
    if (!v.busy() || !QTest::qWaitFor(
            [&] { return !v.busy() || v.connected() || v.checkCodes(); }, 20000) ||
        !v.connected() || !v.trusted() || !v.quickPair || v.peerKey != key ||
        v.trustSince != since || v.watchOnly != watch ||
        v.rights != (watch ? zeph::viewingRights : zeph::standard) ||
        v.isFusion != (view != "desktop"))
      return false;
    auto connectedAt = clock.elapsed();
    const bool shown = QTest::qWaitFor([&] { return !v.busy() || displayed(); }, 20000);
    qInfo() << "quick-session" << cycle << view << "watch" << watch
            << "signed-beacon" << found << "route" << v.routeKind()
            << "open-ms" << connectedAt << "first-layer-ms" << clock.elapsed()
            << "connected" << v.connected() << "displayed" << displayed();
    return shown && v.connected() && displayed();
  };
  for (int cycle = 1; cycle <= rounds; ++cycle) {
    bool watch = cycle % 4 == 2 || cycle % 4 == 3;
    const auto view = cycle % 2 == 0 ? "standard" : "desktop";
    QVERIFY2(join(cycle, watch, view), qPrintable(v.status()));
    if (watch) {
      // An empty text message has no effect even on a broken receiver.
      const auto op = post(v.sources.first(), "text", {{"text", ""}});
      QVERIFY(op);
      QTRY_VERIFY_WITH_TIMEOUT(acks.contains(op), 4500);
      QVERIFY(!acks[op]["ok"].toBool());
      const bool prior = v.isFusion;
      v.switchMode();
      QTRY_VERIFY_WITH_TIMEOUT(v.isFusion != prior && displayed(), 16000);
      QCOMPARE(v.rights, zeph::viewingRights);
      QVERIFY(v.watchOnly);
    }
    QVERIFY(!v.checkCodes() && !v.broker.clients().size());
    QVERIFY(v.trustSince == since);
    QTest::qWait(320);
  }
  qInfo() << "quick-complete" << rounds;
  if (!compare)
    return;

  // One ICE connection, a full-size borderless probe on the primary display,
  // and the same color marker in both views. No screenshots leave memory.
  QVERIFY2(join(rounds + 1, false, "standard"), qPrintable(v.status()));
  auto find = [&] {
    for (const auto &row : std::as_const(v.sources))
      if (row["title"].toString() == title &&
          (!v.isFusion || row["width"].toInt() > 1000))
        return row;
    return QJsonObject{};
  };
  auto probe = [&] {
    return v.isFusion ? find() : v.sources.size() == 1
                                      ? v.sources.first() : QJsonObject{};
  };
  QTRY_VERIFY_WITH_TIMEOUT(ready(find()), 12000);
  const auto display = find()["display"].toString();
  const auto app = find()["app"].toString();
  QVERIFY(!display.isEmpty() && !app.isEmpty());
  const auto path = v.routeKind();
  const auto width = find()["width"].toInt(), height = find()["height"].toInt();
  const int count = qEnvironmentVariable("ZP_TEST_PAIR_SAMPLES", "50").toInt();
  QVERIFY(count >= 10 && count <= 300);
  for (const auto &mode : QStringList{"single", "desktop", "multi", "desktop"}) {
    const bool fusion = mode != "desktop";
    if (v.fusion() != fusion) {
      v.switchMode();
      QTRY_VERIFY_WITH_TIMEOUT(v.isFusion == fusion, 16000);
    }
    QTRY_VERIFY_WITH_TIMEOUT(ready(probe()), 20000);
    if (fusion) {
      v.focusApp(app);
      QTRY_VERIFY_WITH_TIMEOUT(ready(find()), 16000);
    }
    auto row = probe();
    const auto track = row["track"].toInteger();
    QCOMPARE(row["display"].toString(), display);
    QCOMPARE(row["width"].toInt(), width);
    QCOMPARE(row["height"].toInt(), height);
    QCOMPARE(v.routeKind(), path);
    QTRY_VERIFY_WITH_TIMEOUT(!v.suspended, 9000);
    int expectedActive = 1;
    if (fusion) {
      v.selectEntry({{"id", row["id"].toInt()}, {"app", app}});
      QVERIFY(accepted(v.activationOp));
      v.updateInterest(row, 3);
      for (const auto &other : std::as_const(v.sources)) {
        if (other["track"].toInteger() == track)
          continue;
        const bool sibling = mode == "multi" && other["title"].toString() == title;
        expectedActive += int(sibling);
        v.updateInterest(other, sibling ? 2 : 0);
      }
    }
    auto running = [&] {
      int n = 0;
      for (const auto &r : v.video()["rows"].toList()) {
        const auto info = r.toMap();
        if (info["interest"].toInt() > 0 && info["target"].toInt() > 0)
          ++n;
      }
      return n;
    };
    auto stats = [&] {
      const auto rows = v.video()["rows"].toList();
      for (const auto &r : rows)
        if (r.toMap()["track"].toLongLong() == track)
          return r.toMap();
      return QVariantMap{};
    };
    QTRY_VERIFY_WITH_TIMEOUT(stats().value("decoded").toInt() > 0 &&
                                 !stats().value("encoder").toString().isEmpty() &&
                                 paints.value(track, -1) >= 0, 12000);
    // Publication count includes paused tracks. Check the actual Windows
    // scheduling state before interpreting a single versus multi comparison.
    const auto settled = QTest::qWaitFor([&] { return running() == expectedActive; }, 4500);
    qInfo() << "compare-start" << mode << path << "canvas" << width << height
            << "rtp" << stats()["width"] << stats()["height"]
            << stats()["codec"] << stats()["encoder"] << stats()["decoder"]
            << "tracks" << v.video()["rows"].toList().size()
            << "active" << running() << "expected" << expectedActive
            << "target" << stats()["target"].toInt();
    QVERIFY(settled);
    if (!fusion) {
      // The synthetic surface covers the primary monitor. Require the known
      // color from the previous mode before touching any point on it.
      QVERIFY(paints.value(track, -1) >= 0);
      QJsonObject point{{"x", 0.25}, {"y", 0.5}};
      auto down = post(row, "down", point);
      auto up = post(row, "up", point);
      QVERIFY(accepted(down) && accepted(up));
    }
    QElapsedTimer clock;
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    qint64 expected = -1, layer = 0, dispatched = 0, ack = 0;
    quint64 op = 0;
    auto observer = connect(&v, &Viewer::operationFinished, &loop,
        [&](const QJsonObject &reply) {
          if (op && reply["op"].toInteger() == qint64(op)) {
            ack = clock.nsecsElapsed();
            if (layer || !reply["ok"].toBool())
              loop.quit();
          }
        });
    auto clear = qScopeGuard([&] {
      v.dispatchProbe = {};
      v.layerProbe = [&](qint64 frame, int state) { paints[frame] = state; };
      disconnect(observer);
    });
    v.dispatchProbe = [&](qint64 frame, int state) {
      if (frame == track && state == expected && !dispatched)
        dispatched = clock.nsecsElapsed();
    };
    v.layerProbe = [&](qint64 frame, int state) {
      paints[frame] = state;
      if (frame == track && state == expected && !layer)
        layer = clock.nsecsElapsed();
      if (layer && ack)
        loop.quit();
    };
    QVector<double> delays;
    for (int i = -4; i < count; ++i) {
      QVERIFY(v.connected() && ready(row) && !v.suspended);
      QCOMPARE(v.routeKind(), path);
      QVERIFY(paints.value(track, -1) >= 0);
      layer = dispatched = ack = 0;
      expected = 1 - paints[track];
      clock.start();
      op = post(row, "text", {{"text", "L;"}});
      QVERIFY(op);
      deadline.start(5000);
      loop.exec();
      deadline.stop();
      QVERIFY(ack && acks.value(op)["ok"].toBool() && dispatched > 0 && layer >= dispatched);
      auto s = stats();
      qInfo() << "compare" << mode << i << "layer" << layer / 1e6
              << "ack" << ack / 1e6 << "dispatch" << dispatched / 1e6
              << "capture" << s["inputToFrame"].toDouble()
              << "encode" << s["encodeMs"].toDouble()
              << "buffer" << s["bufferMs"].toDouble()
              << "decode" << s["decodeMs"].toDouble()
              << "rtt" << s["rtt"].toDouble()
              << "lost" << s["lost"].toDouble();
      if (i >= 0)
        delays.append(layer / 1e6);
      QTest::qWait(17 + (i + 4) % 5);
    }
    QCOMPARE(running(), expectedActive);
    std::sort(delays.begin(), delays.end());
    qInfo() << "compare-summary" << mode << count << "p50"
            << delays[(count - 1) / 2] << "p95" << delays[(count * 95 - 1) / 100]
            << "max" << delays.last();
  }

  // Optional operator checkpoints for an isolated profile. This process
  // deliberately keeps the same temporary key across a Windows app restart.
  const auto checkpoint = qEnvironmentVariable("ZP_TEST_PAIR_RESTART");
  if (!checkpoint.isEmpty()) {
    QVERIFY(!QFile::exists(checkpoint));
    QVERIFY(standby());
    qInfo() << "await-host-restart";
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(checkpoint), 180000);
    QVERIFY2(join(rounds + 2, false, "desktop"), qPrintable(v.status()));
    qInfo() << "await-host-revocation";
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 150000);
    QVERIFY(!v.connected() && v.agents.empty() && v.sources.isEmpty());
    qInfo() << "host-ended" << v.status();
    QVERIFY(v.status().contains("授权已撤销"));
    QVERIFY(!v.devices().first().toMap()["saved"].toBool());
  }
}
