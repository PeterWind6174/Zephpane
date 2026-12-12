#pragma once
// A real loopback Peer with synthetic IDs. No keychain, remote desktop, camera
// or physical device credentials are touched by this test.
void ViewerTests::lanPairing() {
  zeph::DeviceKey hostKey, replacement;
  QTcpServer unused;
  QVERIFY(unused.listen(QHostAddress::LocalHost));
  QString address = QString("127.0.0.1:%1").arg(unused.serverPort());
  unused.close();
  Viewer v;
  v.setPreference("lanKey", true);
  QString id;
  std::string pinned;
  for (int phase = 0; phase < 5; ++phase) {
    zeph::Peer host(true, address.toStdString(),
                    (phase == 2 || phase == 4) ? replacement : hostKey);
    QString codes;
    QVector<QJsonObject> control;
    auto poll = [&] {
      for (auto &e : host.poll()) {
        if (e.kind == zeph::Event::Pair)
          codes = QString::fromStdString(e.text);
        if (e.kind == zeph::Event::Control)
          control.push_back(
              QJsonDocument::fromJson(QByteArray::fromStdString(e.text))
                  .object());
      }
    };
    if (phase == 1 || phase == 2)
      v.reconnect(id);
    else
      v.connectHost(address);
    QVERIFY(v.peer);
    if (phase == 2) {
      QVERIFY(QTest::qWaitFor(
          [&] {
            poll();
            return !v.peer;
          },
          10000));
      QVERIFY(v.status().contains("密钥已更改"));
      QVERIFY(control.empty());
      QVERIFY(v.agents.empty());
      continue;
    }
    QVERIFY(QTest::qWaitFor(
        [&] {
          poll();
          return !codes.isEmpty() && (v.checkCodes() || v.confirmedPair);
        },
        10000));
    QVERIFY(v.status().contains(codes));
    QVERIFY(!v.connected());
    if (phase == 0)
      pinned = host.remoteKey();
    else
      QCOMPARE(host.remoteKey(), pinned);
    if (phase == 3) {
      // A sender cannot skip the viewer confirmation.
      QVERIFY(host.send(
          R"({"type":"reset","epoch":1,"revision":1,"device":"early","mode":"desktop","rights":7})"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.peer, 5000);
      QVERIFY(v.agents.empty() && control.empty() && !v.connected());
      continue;
    }
    if (phase != 1) {
      QVERIFY(v.checkCodes());
      QVERIFY(control.empty());
      v.confirmPeer();
    }
    v.confirmPeer();
    QVERIFY(QTest::qWaitFor(
        [&] {
          poll();
          return !control.empty();
        },
        6000));
    QCOMPARE(control.size(), 1);
    QCOMPARE(control.first()["action"].toString(), "confirm");
    QCOMPARE(control.first()["quick"].toBool(), phase == 1);
    constexpr auto alias = "{01020304-0000-0000-0000-000000000001}";
    QJsonObject packet{{"type", "reset"},    {"epoch", 1},
                       {"revision", 1},      {"device", alias},
                       {"mode", "desktop"},  {"rights", 7},
                       {"remembered", true}, {"quickEntry", phase == 1}};
    QVERIFY(host.send(
        QJsonDocument(packet).toJson(QJsonDocument::Compact).toStdString()));
    QTRY_VERIFY_WITH_TIMEOUT(v.connected(), 5000);
    QVERIFY(v.trusted());
    if (phase == 0)
      id = v.deviceKey();
    if (phase == 4) {
      QVERIFY(v.deviceKey() != id);
      QVERIFY(v.device != QString(alias));
      QCOMPARE(v.devices().size(), 2);
    } else {
      QCOMPARE(v.deviceKey(), id);
      QCOMPARE(v.device, QString(alias));
    }
    QVERIFY(!v.devices().first().toMap().contains("publicKey"));
    v.disconnectHost();
    QVERIFY(!v.connected() && !v.checkCodes() && !v.trusted() &&
            v.agents.empty());
  }
  v.forget(id);
  v.reconnect(id);
  QVERIFY(!v.busy());
}

void ViewerTests::discovery() {
  QNetworkAddressEntry local;
  local.setIp(QHostAddress("192.168.88.3"));
  local.setPrefixLength(24);
  local.setBroadcast(QHostAddress("192.168.88.255"));
  QByteArray hello = QByteArray::fromHex("5a504c32be5a");
  const auto sender = QHostAddress("192.168.88.118");
  QCOMPARE(Viewer::advertised(hello, sender, {local}),
           QString("192.168.88.118:48730"));
  for (auto packet : {hello + "host", hello.mid(1), QByteArray("ZPL3xy"),
                      QByteArray::fromHex("5a504c320050")})
    QVERIFY(Viewer::advertised(packet, sender, {local}).isEmpty());
  for (auto from :
       {"192.168.88.0", "192.168.88.255", "192.168.88.3", "192.168.89.4",
        "0.0.0.0", "203.0.113.1", "127.0.0.1", "::1"})
    QVERIFY(Viewer::advertised(hello, QHostAddress(from), {local}).isEmpty());
  QVariantMap trust{{"trustSince", 50}, {"trusted", true}};
  QVERIFY(!Viewer::activeTrust(trust, 49));
  QVERIFY(Viewer::activeTrust(trust, 50));
  QVERIFY(Viewer::activeTrust(trust, 50 + 2591999));
  QVERIFY(!Viewer::activeTrust(trust, 50 + 2592000));
  Viewer v;
  v.findHosts(true);
  QVERIFY(v.finding());
  v.findHosts(false);
  QVERIFY(!v.finding() && v.nearby().isEmpty());
}
