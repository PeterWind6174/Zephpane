#pragma once
#include "AccountHandshake.h"
#include <QCryptographicHash>

// Windows signs an example LAN endpoint with its disposable workspace key.
// The separate account proof must have arrived in the authenticated reset.
// Never dial the example address or write a grant into a real profile.
void ViewerTests::checkDualCard(Viewer &v, const QString &binding,
                                const QString &lan, const QByteArray &beacon,
                                bool viewOnly) {
  QVERIFY(v.idleLobby() && zeph::deviceId(lan.toStdString()));
  const auto id = QString::fromLatin1(QCryptographicHash::hash(
      ("lan:" + lan).toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
  const auto storage = "devices/" + id;
  const auto receipt = "serviceReceipts/" + binding;
  const auto original = v.settings.value(receipt).toMap();
  QVERIFY(!original.isEmpty() && !v.settings.contains(storage));
  const auto now = QDateTime::currentSecsSinceEpoch();
  // Exercise both directions of a mismatched input grant.
  const auto scope = viewOnly ? zeph::standard : zeph::viewingRights;
  v.settings.setValue(storage, QVariantMap{
      {"key", id}, {"name", "Different LAN alias"}, {"publicKey", lan},
      {"trusted", true}, {"trustSince", now}, {"trustDays", 7},
      {"trustScope", unsigned(scope)}, {"listen", true}});
  v.setPreference("lanKey", true);
  auto merged = [&]() -> QVariantMap {
    auto home = v.deviceHome();
    if (!home["local"].toList().isEmpty())
      return {};
    for (const auto &entry : home["remote"].toList())
      if (entry.toMap().value("binding") == binding)
        return entry.toMap();
    return {};
  };
  const auto before = merged();
  const auto local = before.value("lan").toMap();
  QCOMPARE(local.value("key").toString(), id);
  QCOMPARE(local.value("canInput").toBool(), viewOnly);
  QCOMPARE(before.value("canInput").toBool(), !viewOnly);
  QVERIFY(!local.value("online").toBool() && !local.value("direct").toBool());
  QNetworkAddressEntry subnet;
  subnet.setIp(QHostAddress("192.168.88.3"));
  subnet.setPrefixLength(24);
  const QHostAddress sender("192.168.88.118");
  QVERIFY(!v.recordPresence(beacon, QHostAddress("192.168.88.119"), {subnet}, 2900));
  QVERIFY(v.recordPresence(beacon, sender, {subnet}, 2900));
  QVERIFY(!v.recordPresence(beacon, sender, {subnet}, 2900));
  QVERIFY(merged().value("lan").toMap().value("online").toBool());
  {
    DesktopShell shell(v);
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{"session", QVariant::fromValue(&v)},
                                 {"shell", QVariant::fromValue(&shell)}});
    engine.load(QUrl("qrc:/ui/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().front());
    QVERIFY(w);
    auto find = [&](auto &&self, QQuickItem *p) -> QQuickItem * {
      if (p->objectName().startsWith("accountChoose") && p->isVisible() &&
          p->property("target").toString().startsWith("connect/"))
        return p;
      for (auto *child : p->childItems())
        if (auto *hit = self(self, child))
          return hit;
      return nullptr;
    };
    QTRY_VERIFY(find(find, w->contentItem()));
    QPointer<QQuickItem> button = find(find, w->contentItem());
    auto localRoute = [&] {
      return button && button->property("target").toString().contains("/" + id + "/");
    };
    QCOMPARE(localRoute(), viewOnly);
    // Both paths offer a different scope. Choose LAN manually and let its
    // presence expire. It must not silently send a request via the server.
    QQuickItem *card = button;
    while (card && !card->property("path").isValid())
      card = card->parentItem();
    QVERIFY(card && card->property("path").toString() == "auto");
    // The selected path now comes from the same per-device picker as the UI.
    auto *route = card->findChild<QQuickItem *>(
        "accountRoute" + card->property("index").toString());
    QVERIFY(route);
    QVERIFY(QMetaObject::invokeMethod(route, "picked", Q_ARG(QVariant, QVariant("lan"))));
    QTRY_VERIFY(localRoute());
    QCOMPARE(card->property("canControl").toBool(), viewOnly);
    v.presence[id].expires = QDeadlineTimer(0);
    Q_EMIT v.devicesChanged();
    QTRY_VERIFY(button && !button->isEnabled());
    QVERIFY(card->property("path").toString() == "lan");
    QVERIFY(QMetaObject::invokeMethod(route, "picked", Q_ARG(QVariant, QVariant("auto"))));
    QTRY_VERIFY(button && button->isEnabled() && !localRoute());
    QCOMPARE(card->property("canControl").toBool(), !viewOnly);
    QVERIFY(v.idleLobby() && !v.opening());
  }
  QCOMPARE(v.settings.value(receipt).toMap(), original);
  v.presence.remove(id);
  v.settings.remove(storage);
  v.setPreference("lanKey", false);
  QVERIFY(v.devices().isEmpty() && !merged().contains("lan"));
  std::cout << "fixture-dual signed separate-grants stable-route" << std::endl;
}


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
  QVERIFY(QRegularExpression("^https?://127[.]0[.]0[.]1:[0-9]{4,5}$")
              .match(origin).hasMatch());
  const auto host = config["host"].toString();
  const bool viewOnly = config["viewOnly"].toBool();
  const bool pairAgain = config["pairAgain"].toBool();
  const bool personal = config["personal"].toBool();
  const auto lan = config["lanPublic"].toString();
  const auto beacon = QByteArray::fromHex(config["beacon"].toString().toLatin1());
  const auto saved = viewOnly ? zeph::viewingRights : zeph::standard;
  const auto count = AccountRound::count(viewOnly);
  Viewer v;
  v.setPreference("rememberDevices", true);
  v.setPreference("lanKey", false);
  const auto imported = v.importServer(config.value("link").toString());
  if (config.contains("link")) {
    QCOMPARE(imported["origin"].toString(), origin);
    QCOMPARE(imported["pin"].toString(), config["pin"].toString());
    QCOMPARE(imported["mode"].toString(), "auto");
  }
  v.signIn(origin, config["pin"].toString(), config["login"].toString(),
           config["password"].toString(), imported.value("mode", "direct").toString(),
           imported["node"].toString(), !viewOnly && !personal);
  config = {};
  std::fill(input.begin(), input.end(), 0);
  auto state = [&] { return v.accountInfo.value("state").toString(); };
  if (const auto *failure = enrollmentError(v))
    QFAIL(failure);
  std::cout << "fixture-key " << v.accountInfo["key"].toString().toStdString()
            << std::endl;
  auto row = [&]() -> QVariantMap {
    for (auto item : v.accountInfo["devices"].toList())
      if (item.toMap()["device"].toString() == host)
        return item.toMap();
    return {};
  };
  qint64 since{};
  QString last, record, invitation, shortcut;
  if (personal) {
    // Use the ordinary device card and a default login. No synthetic
    // capability, manual confirmation, receipt or supplied permission mask.
    const int total = AccountRound::count(false, true);
    QVERIFY(!v.accountExtended && !viewOnly);
    for (int n = 1; n <= total; ++n) {
      if (n > 1)
        QVERIFY(std::getline(std::cin, input) && input == "ready");
      QTRY_VERIFY_WITH_TIMEOUT(state() == "online" && row()["online"].toBool() &&
                               row()["canPersonal"].toBool(), 20000);
      QVERIFY(v.idleLobby() && !v.peer && !v.trusted() && !v.rights);
      QCOMPARE(row()["trusted"].toBool(), n > 1);
      const auto [ceiling, grant, quick, watch, view] = AccountRound::get(false, n, true);
      v.connectHome(row()["binding"].toString(), {}, "service", watch, view, false);
      QCOMPARE(v.requestedView, QString::fromLatin1(view));
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || v.checkCodes() || v.confirmedPair, 25000);
      QVERIFY2(v.peer && v.confirmedPair && v.quickPair && !v.checkCodes() &&
               !v.comparison.isEmpty(), qPrintable(v.status()));
      accountChallenge(v.comparison.toStdString());
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || v.connected(), 10000);
      QVERIFY2(v.connected() && v.trusted() && v.personalPair &&
               v.service->personal() && !v.newApproval, qPrintable(v.status()));
      QCOMPARE(v.service->ceiling(), ceiling);
      QCOMPARE(v.rights, grant);
      if (qEnvironmentVariableIntValue("ZP_EXPECT_LOCAL"))
        QTRY_VERIFY_WITH_TIMEOUT(v.peer && v.peer->localNetwork(), 2500);
      QCOMPARE(v.trustScope, AccountRound::ownerScope(n));
      QCOMPARE(v.personalControl(), !watch);
      QCOMPARE(v.watchOnly, watch);
      QCOMPARE(v.isFusion, QString(view) != "desktop");
      QCOMPARE(v.trustDays, zeph::LocalGrant::indefinite);
      if (n == 1) {
        since = v.trustSince;
        record = v.trustRecord();
      }
      QVERIFY(since > 0 && since == v.trustSince && v.trustRecord() == record);
      QVERIFY(v.settings.value(record).toMap().value("personal").toBool());
      std::cout << "fixture-session " << n << ' ' << v.rights << ' ' << quick << std::endl;
      if (n < total) {
        v.endSession();
        QVERIFY(!v.connected() && !v.peer && !v.rights && !v.personalControl());
      } else {
        QVERIFY(v.peer->send(R"({"action":"test-revoke"})"));
        QTRY_VERIFY_WITH_TIMEOUT(!v.connected(), 10000);
        QVERIFY(!v.settings.value(record).toMap().value("trusted").toBool());
      }
    }
    v.disconnectHost();
    return;
  }
  McpTestClient agent;
  auto status = [&] {
    return agent.call("devices")["devices"].toArray().at(0).toObject();
  };
  for (int n = 1; n <= count; ++n) {
    if (n > 1) {
      QVERIFY(std::getline(std::cin, input));
      QVERIFY(input == "ready");
    }
    if (n == count)
      QVERIFY(v.recovery && v.opening() && !v.rights && !v.connected());
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || (state() == "online" &&
                             row()["online"].toBool()), 20000);
    QVERIFY2(v.busy() && v.selfHosted() && !v.peer, qPrintable(v.status()));
    QVERIFY(v.devices().isEmpty() && !v.rights && !v.trusted());
    QCOMPARE(row()["trusted"].toBool(), n != 1);
    QCOMPARE(row()["validUntil"].toLongLong(), n == 1 ? 0 : since + 7 * 86400);
    QCOMPARE(row()["extraAccess"].toUInt(), 0u);
    if (n == 2) {
      v.setPreference("rememberDevices", false);
      QVERIFY(!row()["trusted"].toBool() && !row()["validUntil"].toLongLong());
      v.setPreference("rememberDevices", true);
      QVERIFY(row()["trusted"].toBool());
    }
    QCOMPARE(row()["canInput"].toBool(), !viewOnly || n == 1);
    // Replay the old connector's first non-owner request on a modern
    // service. Only the advertised capability seen by this test viewer
    // changes. Both peers still authenticate and require manual consent.
    if (n == 1 && !pairAgain)
      v.accountInfo["personalDevices"] = false;
    const auto [ceiling, grant, quick, watch, view] = AccountRound::get(viewOnly, n);
    QVariantMap request{{"op", "connect"}, {"host", host},
                        {"key", row()["public_key"]}, {"watch", watch},
                        {"fresh", !viewOnly && n == 4},
                        {"requestControl", viewOnly && n == 3}};
    if (!viewOnly && (n == 2 || n == 4 || n == 6))
      request["view"] = view;
    if (pairAgain && n == 1) {
      // Model the invalidated local history left by expiredPair(). No
      // grant, identity hint or key is seeded in the host's trust store.
      const auto binding = row()["binding"].toString();
      const auto key = v.accountKey(row()["public_key"].toString());
      QVERIFY(viewOnly && watch && v.accountInfo["personalDevices"].toBool() &&
              !key.isEmpty() && !binding.isEmpty() && !row()["canPairAgain"].toBool());
      v.settings.setValue("serviceReceipts/" + binding, QVariantMap{
          {"profile", v.accountDomain}, {"publicKey", key}, {"trusted", false}});
      v.refreshAccountTrust();
      QVERIFY(row()["canPairAgain"].toBool() && !row()["trusted"].toBool());
      request["pairAgain"] = binding;
      QVERIFY(v.currentAccountTarget(request));
    }
    if (viewOnly && n == 1) {
      v.accountCommand(request);
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy() ||
          v.accountInfo["requestEnded"].toBool(), 20000);
      QVERIFY(v.busy() && v.selfHosted() && state() == "online" && !v.peer);
      QVERIFY(!v.connected() && !v.trusted() && !v.rights && !v.watchOnly &&
              !v.newApproval && v.expectedKey.isEmpty() && v.expectedBinding.isEmpty() &&
              v.requestedView.isEmpty() && !v.service->ready());
      QVERIFY(v.currentAccountTarget(request));
      std::cout << "fixture-refused signed-in no-grant" << std::endl;
    }
    if (n == 2) {
      QVERIFY(v.idleLobby());
      const auto profile = v.accountDomain, hint = v.keyHint;
      const auto binding = row()["binding"].toString();
      checkDualCard(v, binding, lan, beacon, viewOnly);
      if (QTest::currentTestFailed())
        return;
      v.parkLobby();
      QVERIFY(!v.selfHosted() && !v.busy() && v.keyHint.isEmpty() && v.accountInfo.isEmpty());
      v.restoreLobby();
      QVERIFY(v.idleLobby() && v.accountDomain == profile && v.keyHint == hint);
      v.connectHome(binding, "unknown", "lan", watch, view, false);
      QVERIFY(v.idleLobby() && !v.opening());
      v.connectHome(binding, {}, "service", watch, view, false);
      QVERIFY(v.opening());
    } else if (!viewOnly && n == 5) {
      QVERIFY(v.singleAgent() && !invitation.isEmpty());
      QVERIFY(agent.start(v.clients().first().toMap()));
      const auto entry = status();
      QVERIFY(entry["device"].toString() == invitation && entry["available"].toBool() &&
              entry["capture"].toBool() && !entry["input"].toBool());
      QVERIFY(!QJsonDocument(entry).toJson().contains(v.agentLink->nonce.toUtf8()));
      QCOMPARE(agent.call("connect", {{"device", "unknown"}})["error"].toString(),
               "unknown-device");
      v.pauseAgents(true);
      QVERIFY(!status()["available"].toBool());
      QVERIFY(!agent.call("connect", {{"device", invitation}})["ok"].toBool());
      v.pauseAgents(false);
      QVERIFY(agent.call("connect", {{"device", invitation}})["ok"].toBool());
    } else if (!viewOnly && n == 7) {
      // An idle service lobby is not a pending connection. A shortcut
      // must select its paired device, even without any LAN history.
      QVERIFY(v.idleLobby() && v.devices().isEmpty() && !shortcut.isEmpty());
      QCOMPARE(v.openShortcut(shortcut), "pair");
      QVERIFY(v.opening() && !v.newApproval);
    } else if (n == count) {
      // The viewer has to request this session without an explicit command.
      QVERIFY(v.recovery && !v.peer);
      v.recovery->delay = QDeadlineTimer(0);
    } else {
      if (viewOnly && n == 1 && !pairAgain) // Refusal refreshed the advertised capabilities.
        v.accountInfo["personalDevices"] = false;
      v.accountCommand(request);
    }
    QVERIFY(QTest::qWaitFor([&] {
      return !v.busy() || v.checkCodes() || v.confirmedPair;
    }, 25000));
    QVERIFY2(v.peer && !v.comparison.isEmpty(), qPrintable(v.status()));
    QVERIFY(v.comparison != last);
    last = v.comparison;
    QCOMPARE(v.quickPair, quick);
    if (pairAgain && n == 1) {
      QVERIFY(v.newApproval && !v.retainable && !v.personalPair && !v.service->personal());
      QCOMPARE(v.service->ceiling(), zeph::viewingRights);
    }
    accountChallenge(last.toStdString());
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
    QCOMPARE(v.trustScope, saved);
    QCOMPARE(v.service->ceiling(), ceiling);
    QCOMPARE(v.trustDays, 7);
    QCOMPARE(v.isFusion, QString(view) != "desktop");
    if (!viewOnly && n == 2) {
      const auto stored = v.settings.value(record).toMap();
      QCOMPARE(v.requestedView, "desktop");
      QCOMPARE(stored.value("view").toString(), "standard");
      QCOMPARE(stored.value("trustScope").toUInt(), uint32_t(zeph::standard));
      QVERIFY(!(v.rights & zeph::Input));
    }
    if (!viewOnly && n == 3) {
      QJsonObject reset{{"device", v.pairAlias}, {"rights", qint64(grant)},
                        {"remembered", true}, {"quickEntry", true},
                        {"viewOnly", false}, {"trustDays", 7},
                        {"trustScope", int(zeph::standard)}};
      QVERIFY(v.bindDevice(reset));
      reset["rights"] = int(grant | zeph::Audio);
      QVERIFY(!v.bindDevice(reset));
    }
    if (!viewOnly && n == 5) {
      QVERIFY(v.inBackground() && v.singleAgent() && v.agents.empty());
      QVERIFY(!v.opening() && v.startup().contains("background"));
      QCOMPARE(status()["state"].toString(), "connected");
      QVERIFY(!agent.call("connect", {{"device", invitation}})["ok"].toBool());
      QVERIFY(v.enableAgent("extra-client", false, false, {}).isEmpty());
      QVERIFY(!v.canHandOff());
      std::cout << "fixture-agent scoped-once" << std::endl;
    }
    if (n == 1) {
      since = v.trustSince;
      record = v.trustRecord();
      if (!viewOnly) {
        v.catalogItem({{"app", "test-editor"}, {"title", "Pinned via service"},
                       {"launchable", true}});
        shortcut = v.createShortcut("test-editor");
        QVERIFY(!shortcut.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(v.validShortcut(shortcut), 6000);
      }
      QVERIFY(record.startsWith("serviceReceipts/"));
      QCOMPARE(v.settings.value(record).toMap().value("routeProof").toString().size(), 128);
    }
    QVERIFY(v.devices().isEmpty() && v.trustSince == since && v.trustRecord() == record);
    QVERIFY(v.settings.value(record).toMap().value("trusted").toBool());
    if (n == count) {
      QVERIFY(!v.recovery && v.milestones.contains("reconnect"));
      QCOMPARE(v.reselectAfterLink, !watch);
      QVERIFY(!v.beginReconnect("ICE disconnected")); // No retry loop.
      std::cout << "fixture-reconnect renewed-proof" << std::endl;
    }
    std::cout << "fixture-session " << n << ' ' << v.rights << ' ' << quick << std::endl;
    if (n < count) {
      if (!viewOnly && n == 4) {
        QVERIFY(v.canHandOff());
        QVERIFY(v.handOffAgent("test", true, false).isEmpty());
        invitation = v.handOffAgent("one-time", false, true);
        QVERIFY(!invitation.isEmpty() && v.clients().size() == 1 && !v.connected());
      } else if (!viewOnly && n == 5) {
        QVERIFY(agent.call("disconnect")["ok"].toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!v.singleAgent() && !v.connected(), 4000);
        QVERIFY(!QFileInfo::exists(agent.path) && v.clients().isEmpty());
        agent.close();
      } else if (n == count - 1) {
        const QString recoverySetting = v.personalPair ? "recoverPersonal" : "recoverLink";
        v.setPreference(recoverySetting, false);
        QVERIFY(!v.beginReconnect("ICE disconnected"));
        v.setPreference(recoverySetting, true);
        QVERIFY(!v.beginReconnect("peer closed"));
        QVERIFY(!v.beginReconnect("account-closed"));
        v.manualPause = true;
        QVERIFY(!v.beginReconnect("ICE disconnected"));
        v.manualPause = false;
        QVERIFY(v.beginReconnect("ICE disconnected"));
        // Wait for the Windows fixture before progressing to a new request.
        v.recovery->delay = QDeadlineTimer(30000);
      } else {
        v.endSession();
      }
      QVERIFY(v.busy() && v.selfHosted() && !v.peer && !v.connected() &&
              v.sources.isEmpty() && v.comparison.isEmpty() && !v.rights);
    } else {
      QVERIFY(v.peer->send(R"({"action":"test-revoke"})"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.connected(), 10000);
      QVERIFY(!v.settings.value(record).toMap().value("trusted").toBool());
    }
  }
  if (!viewOnly) {
    // A revoke clears the receipt before the service has finished
    // returning to the lobby. Check the settled state, plus no redial.
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || v.idleLobby(), 6000);
    QCOMPARE(v.openShortcut(shortcut), "offline");
    QVERIFY(!v.opening() && !v.peer);
    QVERIFY(v.removeShortcut(shortcut));
  }
  v.signOut();
  QVERIFY(!v.busy() && !v.selfHosted() && v.accountInfo.isEmpty());
}
