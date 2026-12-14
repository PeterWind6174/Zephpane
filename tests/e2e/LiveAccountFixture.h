#pragma once

// Opt-in live counterpart to accountSessions. Use a disposable account on
// the isolated loopback service, an isolated Windows --workspace, and a
// desktop_probe --compare. The operator checks the Mac key, both codes and
// explicitly grants seven days of office access in the Windows UI.
void ViewerTests::liveAccount() {
  if (qEnvironmentVariable("ZP_TEST_ACCOUNT_LIVE") != "1")
    QSKIP("Requires a private service and a consenting Windows test desktop");
  QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
  auto token = qEnvironmentVariable("ZP_TEST_PAIR_TOKEN");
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
  auto cleanup = qScopeGuard([&] { v.disconnectHost(); });
  connect(&v, &Viewer::operationFinished, &v, [&](const QJsonObject &ack) {
    results[ack["op"].toInteger()] = ack["ok"].toBool();
  });
  v.setPreference("rememberDevices", true);
  v.setPreference("lanKey", false);
  v.signIn(origin, config["pin"].toString(), "qaaccount", config["password"].toString(),
           "direct", {}, false);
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
    QCOMPARE(v.routeKind(), "host/udp");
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
    }
    QVERIFY(!v.checkCodes() && v.broker.clients().empty());
    QTest::qWait(350);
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
