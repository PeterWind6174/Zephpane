#pragma once

// Opt-in live counterpart to accountSessions. Use a disposable account on
// the isolated loopback service, an isolated Windows --workspace, and a
// desktop_probe --compare. The operator checks the Mac key, both codes and
// explicitly grants seven days of office access in the Windows UI.
void ViewerTests::liveAccount() {
  if (qEnvironmentVariable("ZP_TEST_ACCOUNT_LIVE") != "1")
    QSKIP("Requires a private service and a consenting Windows test desktop");
  QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
  QVERIFY(QFileInfo(QCoreApplication::applicationDirPath() +
                    "/ZephpaneAgent").isExecutable());
  auto token = qEnvironmentVariable("ZP_TEST_PAIR_TOKEN");
  const auto mode = qEnvironmentVariable("ZP_TEST_ACCOUNT_VIA", "direct");
  QVERIFY(mode == "direct" || mode == "relay");
  const auto node = mode == "relay" ? QString("local") : QString{};
  const auto route = mode == "relay" ? QString("relay/tcp") : QString("host/udp");
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  const auto title = "Zephpane QA " + token;
  std::string input;
  QVERIFY(std::getline(std::cin, input));
  auto config = QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
  const auto origin = config["origin"].toString();
  QVERIFY(QRegularExpression("^http://127[.]0[.]0[.]1:[1-9][0-9]{3,4}$")
              .match(origin).hasMatch());
  QVERIFY(config["login"] == "qaaccount" && config["pin"].toString().size() == 43 &&
          config["password"].toString().size() == 43);
  QMap<quint64, bool> results;
  Viewer v;
  v.testLoopbackTurn = mode == "relay";
  auto cleanup = qScopeGuard([&] { v.disconnectHost(); });
  connect(&v, &Viewer::operationFinished, &v, [&](const QJsonObject &ack) {
    results[ack["op"].toInteger()] = ack["ok"].toBool();
  });
  connect(&v, &Viewer::videoChanged, &v, [&] {
    const auto &sample = v.videoView;
    if (sample.isEmpty())
      return;
    qint64 video{}, detail{};
    for (auto &item : sample.value("rows").toList()) {
      const auto row = item.toMap();
      video += row.value("bytes").toLongLong();
      detail += row.value("detailBytes").toLongLong();
    }
    qInfo() << "live-media" << sample.value("streams").toInt()
            << "control-ms" << sample.value("controlMs").toInt()
            << "mbps" << sample.value("mbps").toDouble()
            << "video-bytes" << video << "detail-bytes" << detail;
  });
  v.setPreference("rememberDevices", true);
  v.setPreference("lanKey", false);
  v.signIn(origin, config["pin"].toString(), "qaaccount", config["password"].toString(),
           mode, node, false);
  config = {};
  std::fill(input.begin(), input.end(), 0);
  auto state = [&] { return v.accountInfo.value("state").toString(); };
  QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || state() == "pending", 20000);
  QVERIFY2(state() == "pending", qPrintable(v.status()));
  std::cout << "qa-public " << v.accountInfo["key"].toString().toStdString()
            << std::endl;
  auto host = [&]() -> QVariantMap {
    QVariantMap found;
    for (const auto &item : v.accountInfo.value("devices").toList()) {
      const auto row = item.toMap();
      if (row["device"] != v.accountInfo["device"] && row["state"] == "active" &&
          row["online"].toBool() && !row["paused"].toBool()) {
        if (!found.isEmpty())
          return {};
        found = row;
      }
    }
    return found;
  };
  auto displayed = [&](const QJsonObject &row) {
    auto it = v.agents.find(row["app"].toString());
    return !row.isEmpty() && it != v.agents.end() &&
           it->second->displayed.contains(row["track"].toInteger());
  };
  auto probe = [&]() -> QJsonObject {
    for (const auto &row : std::as_const(v.sources))
      if (row["title"].toString() == title && row["width"].toInt() > 1000)
        return row;
    return {};
  };
  auto visible = [&] {
    if (v.isFusion)
      return displayed(probe());
    return v.sources.size() == 1 && displayed(v.sources.first());
  };
  auto post = [&](const QJsonObject &row, QString text) {
    return v.send({{"id", row["id"]}, {"track", row["track"]},
                   {"geometry", row["geometry"]}, {"action", "text"}, {"text", text}});
  };
  auto acknowledged = [&](quint64 op, bool ok) {
    return op && QTest::qWaitFor([&] { return results.contains(op); }, 5000) &&
           results.value(op) == ok;
  };
  qint64 since{};
  QString record, last, device, publicKey;
  for (int cycle = 0; cycle <= 10; ++cycle) {
    QVERIFY2(QTest::qWaitFor([&] {
      return !v.busy() || (state() == "online" && !host().isEmpty());
    }, cycle ? 20000 : 160000), qPrintable(v.status()));
    QVERIFY2(v.busy() && v.selfHosted() && !v.peer, qPrintable(v.status()));
    QVERIFY(v.devices().isEmpty() && !v.rights && !v.trusted());
    const auto target = host();
    if (!cycle) {
      device = target["device"].toString();
      publicKey = target["public_key"].toString();
    }
    QVERIFY(!device.isEmpty() && target["device"] == device &&
            !publicKey.isEmpty() && target["public_key"] == publicKey);
    QCOMPARE(target["trusted"].toBool(), cycle != 0);
    const bool watch = cycle % 4 == 2 || cycle % 4 == 3;
    const bool fusion = cycle % 2 == 0;
    const auto view = fusion ? "standard" : "desktop";
    results.clear();
    QElapsedTimer timer;
    timer.start();
    v.accountCommand({{"op", "connect"}, {"host", device}, {"key", publicKey},
                      {"watch", watch}, {"view", view}});
    QVERIFY2(QTest::qWaitFor([&] {
      return !v.busy() || v.checkCodes() || v.confirmedPair ||
             v.accountInfo.value("requestEnded").toBool();
    }, cycle ? 23000 : 90000), qPrintable(v.status()));
    QVERIFY2(v.peer && !v.comparison.isEmpty(), qPrintable(v.status()));
    QVERIFY(v.comparison != last);
    last = v.comparison;
    QCOMPARE(v.quickPair, cycle != 0);
    if (!cycle) {
      QVERIFY(!v.connected() && v.checkCodes());
      qInfo().noquote() << "PAIR" << v.comparison;
      v.confirmPeer();
    }
    QVERIFY2(QTest::qWaitFor([&] { return !v.busy() || v.connected(); },
                             cycle ? 12000 : 95000), qPrintable(v.status()));
    QVERIFY2(v.connected() && v.trusted(), qPrintable(v.status()));
    QCOMPARE(v.watchOnly, watch);
    QCOMPARE(v.isFusion, fusion);
    QCOMPARE(v.rights, watch ? zeph::viewingRights : zeph::standard);
    QCOMPARE(v.service->ceiling(), watch ? zeph::viewingRights : zeph::standard);
    QCOMPARE(v.trustScope, zeph::standard);
    QCOMPARE(v.trustDays, 7);
    if (!cycle) {
      since = v.trustSince;
      record = v.trustRecord();
      QVERIFY(record.startsWith("serviceReceipts/"));
    }
    QVERIFY(v.devices().isEmpty() && v.trustSince == since &&
            v.trustRecord() == record);
    const auto opened = timer.elapsed();
    QVERIFY2(QTest::qWaitFor(visible, 20000), qPrintable(v.status()));
    qInfo() << "live-account" << cycle << view << "watch" << watch
            << "open-ms" << opened << "first-layer-ms" << timer.elapsed()
            << "route" << v.routeKind();
    QCOMPARE(v.routeKind(), route);
    QCOMPARE(v.peer->streamRelay(), mode == "relay");
    auto failureReport = qScopeGuard([&] {
      if (QTest::currentTestFailed()) {
        const auto stats = v.viewerPulse.stats();
        qInfo() << "failed-pulse" << cycle << "max-gap-ms" << stats.maxGapMs
                << "timeouts" << stats.timeouts << "recovered" << stats.recovered;
      }
    });
    if (watch) {
      // Harmless empty request, explicitly denied by the host.
      QVERIFY(acknowledged(post(v.sources.first(), {}), false));
      v.switchMode();
      QTRY_VERIFY_WITH_TIMEOUT(v.isFusion != fusion && visible(), 18000);
      QVERIFY(v.watchOnly && v.rights == zeph::viewingRights);
    } else if (fusion) {
      const auto app = probe()["app"].toString();
      QVERIFY(!app.isEmpty());
      v.focusApp(app);
      QTRY_VERIFY_WITH_TIMEOUT(displayed(probe()) && !v.suspended, 12000);
      const auto row = probe();
      v.selectEntry({{"id", row["id"].toInt()}, {"app", app}});
      QVERIFY(acknowledged(v.activationOp, true));
      QVERIFY(displayed(probe()) && probe()["id"] == row["id"] &&
              probe()["app"] == app);
      QVERIFY(acknowledged(post(probe(), "L;"), true));
      if (!cycle && mode == "relay") {
        // Let slow background traffic drain while input remains active.
        // Only count icons. There must be no window titles or pixels in logs.
        for (int i = 0; i < 12; ++i) {
          QTest::qWait(1800);
          QVERIFY(v.connected() && displayed(probe()));
          QVERIFY(acknowledged(post(probe(), "L;"), true));
        }
        const auto loaded = std::count_if(
            v.icons.cbegin(), v.icons.cend(), [](const auto &icon) {
              return !icon.isEmpty();
            });
        qInfo() << "live-catalog" << v.apps.size() << "icons" << loaded;
        QVERIFY(loaded > 0);
      }
    }
    QVERIFY(!v.checkCodes() && v.broker.clients().empty());
    QTest::qWait(350);
    const auto pulse = v.viewerPulse.stats();
    qInfo() << "live-pulse" << cycle << "max-gap-ms" << pulse.maxGapMs
            << "timeouts" << pulse.timeouts << "recovered" << pulse.recovered;
    QCOMPARE(pulse.timeouts, 0ull);
    v.endSession();
    QVERIFY(v.busy() && v.selfHosted() && !v.peer && !v.connected() &&
            v.sources.isEmpty() && v.comparison.isEmpty() && !v.rights);
    QTest::qWait(1000);
  }
  QTRY_VERIFY_WITH_TIMEOUT(state() == "online" && host()["trusted"].toBool(),
                           18000);
  v.disconnectHost();
  QVERIFY(!v.busy() && !v.selfHosted() && v.accountInfo.isEmpty());
}
