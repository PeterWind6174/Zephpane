#pragma once

// Opt-in live counterpart to accountSessions. Use a disposable account on
// a private service, an isolated Windows --workspace, and a
// desktop_probe --compare. The operator checks the Mac key, both codes and
// explicitly grants office access in the Windows UI. Single-use sessions
// must not create a trust receipt or contribute to reconnect statistics.
void ViewerTests::liveAccount() {
  if (qEnvironmentVariable("ZP_TEST_ACCOUNT_LIVE") != "1")
    QSKIP("Requires a private service and a consenting Windows test desktop");
  QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
  QVERIFY(QFileInfo(QCoreApplication::applicationDirPath() +
                    "/ZephpaneAgent").isExecutable());
  auto token = qEnvironmentVariable("ZP_TEST_PAIR_TOKEN");
  const auto via = qEnvironmentVariable("ZP_TEST_ACCOUNT_VIA", "direct");
  const bool external = via.startsWith("wan-");
  const auto mode = external ? via.mid(4) : via;
  QVERIFY(mode == "direct" || mode == "relay" || (external && mode == "auto"));
  bool number{};
  const int rounds = qEnvironmentVariable("ZP_TEST_ACCOUNT_ROUNDS", "10").toInt(&number);
  QVERIFY(number && rounds >= 0 && rounds <= 100);
  const int period = qEnvironmentVariable("ZP_TEST_ACCOUNT_PERIOD_MS", "0").toInt(&number);
  QVERIFY(number && period >= 0 && period <= 60000);
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  const auto title = "Zephpane QA " + token;
  std::string input;
  QVERIFY(std::getline(std::cin, input));
  auto config = QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
  const auto origin = config["origin"].toString();
  const auto login = config["login"].toString();
  const auto node = mode == "direct" ? QString{} :
                    external ? config["node"].toString() : QString("local");
  QVERIFY(config["pin"].toString().size() == 43);
  if (external) {
    // Opt-in only. The origin is pinned out of band. Never exercise a
    // personal account, and never relax the production ICE rules.
    QVERIFY(origin.startsWith("https://") &&
            origin == qEnvironmentVariable("ZP_TEST_ACCOUNT_ORIGIN"));
    QVERIFY(QRegularExpression(R"(\Atest[0-9a-f]{8}\z)").match(login).hasMatch());
    QVERIFY(config["password"].toString().size() >= 24);
  } else {
    QVERIFY(QRegularExpression("^http://127[.]0[.]0[.]1:[1-9][0-9]{3,4}$")
                .match(origin).hasMatch());
    QVERIFY(login == "qaaccount" && config["password"].toString().size() == 43);
  }
  QMap<quint64, bool> results;
  const bool compare = qEnvironmentVariableIntValue("ZP_TEST_ACCOUNT_COMPARE") == 1;
  const bool desktopReturn =
      qEnvironmentVariableIntValue("ZP_TEST_ACCOUNT_DESKTOP_RETURN") == 1;
  const bool singleUse = qEnvironmentVariable("ZP_TEST_ACCOUNT_ONCE") == "1";
  QVERIFY(!singleUse || (!rounds && !desktopReturn));
  QMap<quint64, QJsonObject> returnAcks;
  QMap<qint64, int> paints;
  Viewer v;
  if (desktopReturn) {
    // First authorization, trusted desktop, two view-only controls,
    // trusted fusion. The two interruptions are externally triggered.
    QVERIFY(!compare && rounds == 4 && mode == "relay" && token.size() == 6);
    const auto sample = token.toUInt(nullptr, 16);
    QVERIFY(deskMarker::usable(sample));
    qInfo() << "return-sample" << sample;
    v.frameMarker = [sample](const zeph::Frame &f) { return deskMarker::read(f, sample); };
    v.layerProbe = [&](qint64 track, int state) { paints[track] = state; };
  }
  if (compare) {
    const auto codec = qEnvironmentVariable("ZP_TEST_VIDEO", "auto");
    QVERIFY(codec == "auto" || codec == "vp8" || codec == "avc");
    v.setPreference("codec", codec);
    v.layerProbe = [&](qint64 track, int state) { paints[track] = state; };
  }
  v.testLoopbackTurn = !external && mode == "relay";
  auto cleanup = qScopeGuard([&] { v.disconnectHost(); });
  connect(&v, &Viewer::operationFinished, &v, [&](const QJsonObject &ack) {
    results[ack["op"].toInteger()] = ack["ok"].toBool();
    if (desktopReturn)
      returnAcks[ack["op"].toInteger()] = ack;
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
  v.setPreference("rememberDevices", !singleUse);
  v.setPreference("lanKey", false);
  v.signIn(origin, config["pin"].toString(), login, config["password"].toString(),
           mode, node, false);
  config = {};
  std::fill(input.begin(), input.end(), 0);
  auto state = [&] { return v.accountInfo.value("state").toString(); };
  if (const auto *failure = enrollmentError(v))
    QFAIL(failure);
  std::cout << "qa-public " << v.accountInfo["key"].toString().toStdString()
            << std::endl;
  auto host = [&](bool online = true) -> QVariantMap {
    QVariantMap found;
    for (const auto &item : v.accountInfo.value("devices").toList()) {
      const auto row = item.toMap();
      if (row["device"] != v.accountInfo["device"] && row["state"] == "active" &&
          row.contains("online") && row["online"].toBool() == online &&
          !row["paused"].toBool()) {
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
  for (int cycle = 0; cycle <= rounds; ++cycle) {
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
    returnAcks.clear();
    paints.clear();
    QElapsedTimer timer;
    timer.start();
    if (!cycle && !singleUse) {
      // This script and check_account_live.py specifically exercise the
      // legacy manual seven-day office receipt, including on a new server.
      // Keep owner-control trials independent from these media baselines.
      v.accountInfo["personalDevices"] = false;
    }
    if (cycle % 2) {
      QVERIFY(v.idleLobby());
      v.connectHome(target["binding"].toString(), {}, "service", watch, view, false);
      QVERIFY(v.opening());
    } else {
      v.accountCommand({{"op", "connect"}, {"host", device}, {"key", publicKey},
                        {"watch", watch}, {"view", view}});
    }
    QVERIFY2(QTest::qWaitFor([&] {
      return !v.busy() || v.checkCodes() || v.confirmedPair ||
             v.accountInfo.value("requestEnded").toBool();
    }, cycle ? (external ? 42000 : 23000) : 90000), qPrintable(v.status()));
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
    QVERIFY2(v.connected() && v.trusted() == !singleUse, qPrintable(v.status()));
    QCOMPARE(v.watchOnly, watch);
    QCOMPARE(v.isFusion, fusion);
    QCOMPARE(v.rights, watch ? zeph::viewingRights : zeph::standard);
    QCOMPARE(v.service->ceiling(), watch ? zeph::viewingRights : zeph::standard);
    if (singleUse) {
      QVERIFY(!v.persistentKey && !v.trustDays && !v.trustScope && !v.trustSince &&
              !v.quickPair && !v.desktopWaitOffered && v.devices().isEmpty());
      qInfo() << "live-single-use approved";
    } else {
      QCOMPARE(v.trustScope, zeph::standard);
      QCOMPARE(v.trustDays, 7);
    }
    if (!cycle) {
      since = v.trustSince;
      record = v.trustRecord();
      if (singleUse)
        QVERIFY(record.isEmpty() || !v.settings.contains(record));
      else
        QVERIFY(record.startsWith("serviceReceipts/"));
    }
    QVERIFY(v.devices().isEmpty() && v.trustSince == since &&
            v.trustRecord() == record);
    const auto opened = timer.elapsed();
    QVERIFY2(QTest::qWaitFor(visible, 20000), qPrintable(v.status()));
    qInfo() << "live-account" << cycle << view << "watch" << watch
            << "open-ms" << opened << "first-layer-ms" << timer.elapsed()
            << "route" << v.routeKind();
    if (external) {
      const auto kind = v.routeKind();
      QVERIFY(kind != "unknown");
      if (mode == "relay")
        QVERIFY(kind.contains("relay"));
      if (mode == "direct")
        QVERIFY(!kind.contains("relay"));
    } else {
      QCOMPARE(v.routeKind(), mode == "relay" ? QString("relay/tcp") : QString("host/udp"));
      QCOMPARE(v.peer->streamRelay(), mode == "relay");
    }
    auto failureReport = qScopeGuard([&] {
      if (QTest::currentTestFailed()) {
        const auto stats = v.viewerPulse.stats();
        qInfo() << "failed-pulse" << cycle << "max-gap-ms" << stats.maxGapMs
                << "timeouts" << stats.timeouts << "recovered" << stats.recovered;
      }
    });
    if (desktopReturn)
      QCOMPARE(v.desktopWaitOffered, cycle != 0 && !watch ? 1u : 0u);
    if (watch) {
      // Harmless empty request, explicitly denied by the host.
      QVERIFY(acknowledged(post(v.sources.first(), {}), false));
      v.switchMode();
      QTRY_VERIFY_WITH_TIMEOUT(v.isFusion != fusion && visible(), 18000);
      QVERIFY(v.watchOnly && v.rights == zeph::viewingRights);
    } else if (desktopReturn && cycle) {
      const auto binding = v.service->binding();
      const auto route = v.routeKind();
      QVERIFY(!binding.empty() && !v.service->temporary());
      checkDesktopReturn(v, cycle == 1 ? 0 : 1, view, token, paints, returnAcks);
      if (QTest::currentTestFailed())
        return;
      QVERIFY(v.selfHosted() && v.service && !v.service->temporary() &&
              v.service->binding() == binding && v.service->ceiling() == zeph::standard &&
              v.trustSince == since && v.trustRecord() == record && v.devices().isEmpty());
      QCOMPARE(v.routeKind(), route);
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
        if (compare || desktopReturn) {
          // A fresh probe starts green. Each of the 13 catalog markers
          // toggles once. The final response must reach the layer before
          // starting a timed pair of opposite colors on the same track.
          QTRY_COMPARE_WITH_TIMEOUT(paints.value(row["track"].toInteger(), -1),
                                    1, 5000);
        }
      }
    }
    if (!cycle && compare) {
      compareOffice(v, token, rounds, paints, singleUse);
      if (QTest::currentTestFailed())
        return;
      QCOMPARE(v.trustSince, since);
      QCOMPARE(v.rights, zeph::standard);
    }
    QVERIFY(!v.checkCodes() && v.broker.clients().empty());
    QTest::qWait(350);
    const auto pulse = v.viewerPulse.stats();
    qInfo() << "live-pulse" << cycle << "max-gap-ms" << pulse.maxGapMs
            << "timeouts" << pulse.timeouts << "recovered" << pulse.recovered;
    QCOMPARE(pulse.timeouts, 0ull);
    qInfo().noquote() << "startup-ms" << cycle
                      << QJsonDocument::fromVariant(v.startup()).toJson(QJsonDocument::Compact);
    v.endSession();
    QVERIFY(v.busy() && v.selfHosted() && !v.peer && !v.connected() &&
            v.sources.isEmpty() && v.comparison.isEmpty() && !v.rights);
    QTest::qWait(1000);
    // Respect the operator's relay credential window during longer runs.
    // The delay is between independent sessions and excluded from latency.
    const auto rest = period - timer.elapsed();
    if (rest > 0 && cycle < rounds)
      QTest::qWait(int(rest));
  }
  // A trusted host returns to its lobby. The one-off host signs out,
  // and its last presence can remain visible for the 25s heartbeat TTL.
  auto ended = [&] {
    const auto row = host(!singleUse);
    return state() == "online" && row["device"] == device &&
           row["public_key"] == publicKey && row.contains("trusted") &&
           row["trusted"].toBool() == !singleUse;
  };
  QVERIFY2(QTest::qWaitFor(ended, singleUse ? 42000 : 18000), qPrintable(v.status()));
  if (singleUse) {
    QVERIFY(!v.trusted() && !v.trustSince && v.devices().isEmpty() &&
            (record.isEmpty() || !v.settings.contains(record)));
    qInfo() << "live-single-use closed host-offline";
  }
  v.disconnectHost();
  QVERIFY(!v.busy() && !v.selfHosted() && v.accountInfo.isEmpty());
}
