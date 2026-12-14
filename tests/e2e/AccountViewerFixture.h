#pragma once
#include "AccountHandshake.h"

// Only the disposable, loopback-only test controller sends login fields.
// The normal test run never contacts a service or uses a Keychain profile.
void ViewerTests::accountSessions() {
  if (qEnvironmentVariable("ZP_ACCOUNT_FIXTURE") != "1")
    QSKIP("Opt in with tests/e2e/check_workspace_account.py --scenario reconnect");
  QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
  std::string input;
  QVERIFY(std::getline(std::cin, input));
  auto config = QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
  const auto origin = config["origin"].toString();
  QVERIFY(QRegularExpression("^http://127[.]0[.]0[.]1:[0-9]{4,5}$")
              .match(origin).hasMatch());
  const auto host = config["host"].toString();
  Viewer v;
  v.setPreference("rememberDevices", true);
  v.setPreference("lanKey", false);
  v.signIn(origin, config["pin"].toString(), config["login"].toString(),
           config["password"].toString(), "direct", {}, true);
  config = {};
  std::fill(input.begin(), input.end(), 0);
  auto state = [&] { return v.accountInfo.value("state").toString(); };
  QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || state() == "pending", 20000);
  QVERIFY2(state() == "pending", qPrintable(v.status()));
  std::cout << "fixture-key " << v.accountInfo["key"].toString().toStdString()
            << std::endl;
  auto row = [&]() -> QVariantMap {
    for (auto item : v.accountInfo["devices"].toList())
      if (item.toMap()["device"].toString() == host)
        return item.toMap();
    return {};
  };
  qint64 since{};
  QString last, record;
  for (int n = 1; n <= 5; ++n) {
    if (n > 1) {
      QVERIFY(std::getline(std::cin, input));
      QVERIFY(input == "ready");
    }
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || (state() == "online" &&
                             row()["online"].toBool()), 20000);
    QVERIFY2(v.busy() && v.selfHosted() && !v.peer, qPrintable(v.status()));
    QVERIFY(v.devices().isEmpty() && !v.rights && !v.trusted());
    QCOMPARE(row()["trusted"].toBool(), n != 1);
    const bool quick = n != 1 && n != 4;
    const bool watch = n == 2;
    const auto grant = watch ? zeph::viewingRights :
                       n == 4 ? zeph::standard | zeph::Inspect : zeph::standard;
    QVariantMap request{{"op", "connect"}, {"host", host},
                        {"key", row()["public_key"]}, {"watch", watch},
                        {"fresh", n == 4}};
    if (n == 2)
      request["view"] = "desktop";
    if (n == 4)
      request["view"] = "standard";
    v.accountCommand(request);
    QVERIFY(QTest::qWaitFor([&] {
      return !v.busy() || v.checkCodes() || v.confirmedPair;
    }, 25000));
    QVERIFY2(v.peer && !v.comparison.isEmpty(), qPrintable(v.status()));
    QVERIFY(v.comparison != last);
    last = v.comparison;
    accountChallenge(last.toStdString());
    QCOMPARE(v.quickPair, quick);
    if (!quick) {
      QVERIFY(!v.connected() && v.checkCodes());
      QVERIFY(std::getline(std::cin, input));
      QVERIFY(input == "match");
      v.confirmPeer();
    }
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || v.connected(), 10000);
    QVERIFY2(v.connected() && v.trusted(), qPrintable(v.status()));
    QCOMPARE(v.watchOnly, watch);
    QCOMPARE(v.rights, grant);
    QCOMPARE(v.trustScope, zeph::standard);
    QCOMPARE(v.trustDays, 7);
    QCOMPARE(v.isFusion, n != 2 && n != 3);
    if (n == 3) {
      QJsonObject reset{{"device", v.pairAlias}, {"rights", qint64(grant)},
                        {"remembered", true}, {"quickEntry", true},
                        {"viewOnly", false}, {"trustDays", 7},
                        {"trustScope", int(zeph::standard)}};
      QVERIFY(v.bindDevice(reset));
      reset["rights"] = int(grant | zeph::Audio);
      QVERIFY(!v.bindDevice(reset));
    }
    if (n == 1) {
      since = v.trustSince;
      record = v.trustRecord();
      QVERIFY(record.startsWith("serviceReceipts/"));
    }
    QVERIFY(v.devices().isEmpty() && v.trustSince == since && v.trustRecord() == record);
    QVERIFY(v.settings.value(record).toMap().value("trusted").toBool());
    std::cout << "fixture-session " << n << ' ' << v.rights << ' ' << quick << std::endl;
    if (n < 5) {
      v.endSession();
      QVERIFY(v.busy() && v.selfHosted() && !v.peer && !v.connected() &&
              v.sources.isEmpty() && v.comparison.isEmpty() && !v.rights);
    } else {
      QVERIFY(v.peer->send(R"({"action":"test-revoke"})"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.connected(), 10000);
      QVERIFY(!v.settings.value(record).toMap().value("trusted").toBool());
    }
  }
  v.disconnectHost();
  QVERIFY(!v.busy() && !v.selfHosted() && v.accountInfo.isEmpty());
}
