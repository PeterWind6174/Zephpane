#pragma once
#include "desktop-return.h"
#include "lan-presence.h"
#include "route-card.h"
#include <QCryptographicHash>
#include <poll.h>
#include <unistd.h>

// Pure settings and connection-request tests. No live host, OS input,
// credential store, desktop helper or media session is involved.
void ViewerTests::sleepIntent() {
  using namespace zeph;
  enum End { Manual, Help, Cancel, Revoked, Retry, Expired, Hd, Disabled, SleepAgain,
             InFlight, DisablePending, Offline, NoNetwork };
  for (const auto how : {Manual, Help, Cancel, Revoked, Retry, Expired, Hd, Disabled,
                         SleepAgain, InFlight, DisablePending, Offline, NoNetwork}) {
    QTemporaryDir profile;
    Viewer v(profile);
    QVERIFY(v.prefs.value("recoverPersonal").toBool());
    QVERIFY(!v.prefs.value("recoverLink").toBool());
    v.epoch = 10;
    v.remembered = v.confirmedPair = v.persistentKey = true;
    v.personalPair = how != Help;
    v.isFusion = how == Hd;
    if (v.isFusion)
      v.movedDisplay = "virtual-A";
    v.displayedScreen = "display-2";
    v.displays = {v.displayedScreen};
    v.displayInfo[v.displayedScreen]["displayKey"] = "studio-screen";
    v.rights = v.trustScope = personalRights;
    v.trustDays = -1;
    v.trustSince = utcSeconds();
    v.peerKey = QString(64,'C');
    v.keyHint = "local";
    v.pairAlias = "machine";
    const auto record = v.trustRecord();
    v.settings.setValue(record, QVariantMap{{"trusted", true}, {"personal", v.personalPair},
        {"publicKey", v.peerKey}, {"keyHint", v.keyHint}, {"trustSince", v.trustSince},
        {"trustScope", v.trustScope}, {"trustDays", v.trustDays}});
    if (how == Manual)
      v.endSession();
    if (how == Disabled) v.setPreference("recoverWake", false);
    if (how == SleepAgain || how == InFlight) {
      auto r = v.personalIntent(false);
      QVERIFY(r && v.queueReconnect(*r));
      v.recovery->waitForPath(true);
      v.recovery->attempted = how == InFlight;
    }
    v.workspaceWillSleep();
    v.workspaceWillSleep();
    QVERIFY(!v.connected() && !v.rights && !v.peer && !v.recovery);
    const bool remembered = how != Manual && how != Help && how != Disabled && how != InFlight;
    QCOMPARE(bool(v.sleepIntent), remembered);
    if (how == Revoked)
      v.settings.remove(record);
    v.workspaceDidWake();
    v.workspaceDidWake();
    QVERIFY(!v.sleepIntent);
    if (!remembered || how == Revoked) {
      QVERIFY(!v.recovery && !v.opening());
      continue;
    }
    QVERIFY(v.recovery && v.opening() && v.recovery->afterSleep && !v.recovery->attempted);
    QCOMPARE(v.recovery->view, how == Hd ? "hd" : "desktop");
    QCOMPARE(v.recovery->outputs, how == Hd ? QStringList{} : QStringList{"studio-screen"});
    QVERIFY(!v.recovery->waitingForPath && !v.recovery->beforeWait);
    QVERIFY(v.recovery->delay.remainingTime() > 0 && v.recovery->deadline.remainingTime() <= 20000);
    if (how == Hd)
      QCOMPARE(v.recovery->hdTarget, QString("virtual-A"));
    if (how == Retry) {
      using Path = Viewer::Reconnect::Path;
      auto &attempt = *v.recovery;
      QCOMPARE(attempt.nextPath(false, true, false), Path::Ready);
      QCOMPARE(attempt.nextPath(true, false, true), Path::Wait);
      attempt.linked.emplace();
      QCOMPARE(attempt.nextPath(true, false, true), Path::Account);
      QCOMPARE(attempt.nextPath(false, false, true), Path::Wait);
      attempt.linked.reset();
      attempt.waitForPath(true);
      QVERIFY(v.reconnectProgress()["waiting"].toBool());
      QVERIFY(attempt.deadline.remainingTime() > 30000);
      attempt.waitForPath(false);
      QVERIFY(!v.reconnectProgress()["waiting"].toBool());
      QVERIFY(attempt.deadline.remainingTime() <= 20000);
      attempt.waitForPath(true);
      QVERIFY(attempt.deadline.remainingTime() <= 20000);
      attempt.waitForPath(false);
      v.networkChanged(false, false);
      v.networkChanged(true, true);
      QVERIFY(v.recovery && v.recovery->delay.remainingTime() <= 250 && !v.recovery->attempted);
      QVERIFY(v.lowDataMode);
      const auto origin = v.requestClock;
      QTRY_VERIFY(origin.elapsed() > 0);
      QVERIFY(v.retryUnanswered());
      QCOMPARE(origin.msecsTo(v.requestClock), qint64(0));
      QVERIFY(v.startup().value("priorMs").toLongLong() > 0);
      QVERIFY(v.recovery && v.recovery->retries == 1 && !v.recovery->attempted);
      QCOMPARE(v.reconnectProgress()["attempt"].toInt(), 2);
    }
    if (how == DisablePending) {
      v.setPreference("recoverWake", false);
    } else if (how == Expired || how == Offline || how == NoNetwork) {
      v.recovery->waitingForDevice = how == Offline;
      v.recovery->waitForPath(how == NoNetwork);
      QCOMPARE(v.reconnectProgress()["offline"].toBool(), how == Offline);
      v.recovery->deadline = QDeadlineTimer(0);
      v.reconnectTick();
      QVERIFY(v.status().contains(how == NoNetwork ? "网络尚未恢复" :
                                  how == Offline ? "等待设备上线" : "自动重连超时"));
    } else {
      v.cancelOpening();
    }
    v.workspaceDidWake();
    v.networkChanged(false, false);
    v.networkChanged(true, false);
    QVERIFY(!v.recovery && !v.opening() && !v.connected());
    QVERIFY(v.reconnectProgress().isEmpty());
  }
}
void ViewerTests::retryReceipt() {
  using namespace zeph;
  const auto key = QString::fromStdString(DeviceKey{}.publicId());
  const auto token = QString::fromLatin1(QByteArray::fromHex(key.toLatin1()).toBase64(
      QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
  const auto now = utcSeconds();
  const QString binding(64, 'A');
  for (bool watch : {false, true}) {
    Viewer v;
    v.timer.stop();
    v.prefs["recoverPersonal"] = true;
    v.prefs["rememberDevices"] = true;
    v.accountDomain = "fixture";
    v.keyHint = "this-mac";
    const auto scope = uint32_t(standard | Audio);
    const auto rights = watch ? viewingRights : scope;
    const auto record = "serviceReceipts/" + binding;
    const QVariantMap saved{{"trusted", true}, {"personal", true},
        {"trustScope", scope}, {"trustSince", qint64(now)}, {"trustDays", -1},
        {"profile", v.accountDomain}, {"publicKey", key}, {"keyHint", v.keyHint}};
    v.settings.setValue(record, saved);
    v.accountInfo["personalDevices"] = true;
    v.accountInfo["devices"] = QVariantList{QVariantMap{
        {"device", "office"}, {"public_key", token}, {"binding", binding}}};
    Viewer::Reconnect attempt{record, key, v.keyHint, "host", v.accountDomain,
                              binding, "desktop", scope, rights, now, -1, watch, true};
    QVERIFY(v.sameGrant(attempt));
    auto changed = saved;
    changed["personal"] = false;
    // This is still a valid indefinite legacy grant. Its owner category
    // changed, so accepting it as the old personal grant would be incorrect.
    QVERIFY(Viewer::activeTrust(changed, now));
    v.settings.setValue(record, changed);
    QVERIFY(!v.sameGrant(attempt));
    v.settings.setValue(record, saved);
    v.prefs["recoverPersonal"] = false;
    QVERIFY(!v.sameGrant(attempt));
    attempt.afterDesktop = true;
    QCOMPARE(v.sameGrant(attempt), !watch);
    attempt.view = "hd";
    QVERIFY(!v.sameGrant(attempt));
    attempt.view = "desktop";
    attempt.afterDesktop = false;
    v.prefs["recoverPersonal"] = true;
    v.recovery = attempt;
    v.recovery->issuing = v.recovery->attempted = true;
    const QVariantMap connect{{"op", "connect"}, {"host", "office"},
        {"key", token}, {"view", "desktop"}, {"watch", watch}};
    auto args = connect;
    QVERIFY(v.prepareAccountConnection(args));
    QVERIFY(v.recovery && args["personal"].toBool());
    QCOMPARE(args["limit"].toUInt(), rights);
    QCOMPARE(v.expectedBinding, binding);
    QCOMPARE(v.expectedKey, key);
    // Fail before asking the server, including a formerly valid owner
    // record being republished with a different binding or view intent.
    v.recovery->binding = QString(64, 'B');
    args = connect;
    QVERIFY(!v.prepareAccountConnection(args));
    v.recovery->binding = binding;
    args = connect;
    args["watch"] = !watch;
    QVERIFY(!v.prepareAccountConnection(args));
    v.settings.setValue(record, changed);
    args = connect;
    QVERIFY(!v.prepareAccountConnection(args));
    v.settings.setValue(record, saved);
    args = connect;
    args["view"] = "hd";
    QVERIFY(!v.prepareAccountConnection(args));
    v.accountInfo["personalDevices"] = false;
    args = connect;
    QVERIFY(!v.prepareAccountConnection(args));
    v.recovery.reset();

    // A user asking to control a view-only device needs a one-time host
    // decision. Retain both the saved restriction and the direct watch path.
    auto limited = saved;
    limited["trustScope"] = uint32_t(viewingRights);
    v.settings.setValue(record, limited);
    v.accountInfo["personalDevices"] = true;
    args = connect;
    args["requestControl"] = true;
    QVERIFY(v.prepareAccountConnection(args));
    QCOMPARE(v.newApproval, !watch);
    QCOMPARE(args["personal"].toBool(), watch);
    QCOMPARE(args["limit"].toUInt(), uint32_t(watch ? viewingRights : standard));
    QCOMPARE(v.settings.value(record).toMap(), limited);
    v.settings.setValue(record, saved);
    args = connect;
    args["requestControl"] = true;
    QVERIFY(v.prepareAccountConnection(args));
    QVERIFY(!v.newApproval && args["personal"].toBool());

    // After Windows requires a new pairing the stale receipt must not turn
    // back into a first-time personal request. Keep the host in charge of
    // whether either attended choice can be remembered.
    const QString host(24, 'H');
    const QVariantMap row{{"device", host}, {"public_key", token}, {"binding", binding},
                          {"state", "active"}, {"online", true}};
    const QVariantMap again{{"op", "connect"}, {"host", host}, {"key", token},
                            {"pairAgain", binding}, {"watch", watch}};
    auto offer = [&] {
      v.accountDomain = "fixture";
      v.keyHint = "this-mac";
      v.accountInfo = {{"state", "online"}, {"device", QString(24, 'V')},
                       {"personalDevices", true}, {"devices", QVariantList{row}}};
      v.refreshAccountTrust();
      return v.accountInfo.value("devices").toList().first().toMap().value("canPairAgain").toBool();
    };
    QVERIFY(!offer() && !v.currentAccountTarget(again));
    v.peerKey = key;
    v.trustSince = now;
    v.quickPair = true;
    v.expiredPair();
    const auto invalid = v.settings.value(record).toMap();
    QVERIFY(!invalid.value("trusted").toBool() && !invalid.contains("keyHint"));
    QVERIFY(offer() && v.currentAccountTarget(again));
    for (bool advanced : {false, true}) {
      v.accountExtended = advanced;
      args = again;
      args["view"] = "hd";
      args["personal"] = true;
      args["limit"] = knownRights;
      QVERIFY(v.prepareAccountConnection(args));
      QCOMPARE(args["limit"].toUInt(), uint32_t(watch ? viewingRights : standard));
      QVERIFY(!args.contains("pairAgain") && !args.contains("personal"));
      QVERIFY(v.newApproval && v.watchOnly == watch && v.requestedView == "standard");
      QVERIFY(v.expectedBinding == binding && v.expectedKey == key);
      QCOMPARE(v.settings.value(record).toMap(), invalid);
    }
    args = again;
    args["pairAgain"] = QString(64, 'B');
    QVERIFY(!v.prepareAccountConnection(args));
    args = again;
    args["code"] = QString(16, 'C');
    QVERIFY(!v.prepareAccountConnection(args));
    v.recovery = attempt;
    QVERIFY(!v.currentAccountTarget(again));
    v.recovery.reset();
    // Refuse a stale click even before the account list has refreshed.
    v.settings.setValue(record, limited);
    args = again;
    QVERIFY(!v.prepareAccountConnection(args) && !offer());
    QCOMPARE(v.settings.value(record).toMap(), limited);
    v.settings.remove(record);
    QVERIFY(!offer() && !v.currentAccountTarget(again));
  }

  Viewer v;
  v.timer.stop();
  v.accountInfo = {{"state", "online"}, {"device", QString(24, 'V')},
                   {"personalDevices", true}};
  const QVariantMap invitation{{"op", "connect"}, {"host", QString(24, 'H')},
                               {"code", QString(16, 'C')}};
  auto ask = [&](QVariantMap request, uint32_t expected) {
    request["personal"] = true;
    request["limit"] = knownRights;
    QVERIFY(v.currentAccountTarget(request) && v.prepareAccountConnection(request));
    QCOMPARE(request["limit"].toUInt(), expected);
    QCOMPARE(v.watchOnly, expected == viewingRights);
    QVERIFY(!v.newApproval && !request.contains("watch") &&
            !request.contains("assistExtended") && !request.contains("personal"));
    QVERIFY(v.expectedBinding.isEmpty() && v.expectedKey.isEmpty());
  };
  auto once = invitation;
  once["assistExtended"] = true;
  ask(once, knownRights & ~agentRights);
  auto limited = once;
  limited["onceLimit"] = standard | ClipText;
  ask(limited, standard | ClipText);
  QVERIFY(validOneUse(standard | ClipText));
  QVERIFY(!validOneUse(standard | ClipFile));
  QVERIFY(!validOneUse(standard | Inspect));
  QVERIFY(!validOneUse((1ull << 34) | standard));
  limited["onceLimit"] = standard | Inspect;
  QVERIFY(!v.prepareAccountConnection(limited));
  QVERIFY(!v.accountExtended);
  ask(invitation, standard);
  once["watch"] = true;
  ask(once, viewingRights);
  v.accountExtended = true;
  ask(invitation, knownRights & ~agentRights);
  once["requestControl"] = true;
  once["fresh"] = true;
  ask(once, viewingRights);
  ask(invitation, knownRights & ~agentRights);
}

void ViewerTests::deviceHome() {
  using namespace zeph;
  Viewer v;
  v.setPreference("lanKey", true);
  const DeviceKey original, other, server;
  const auto lan = QString::fromStdString(original.publicId());
  const auto remote = QString::fromStdString(server.publicId());
  const auto token = QString::fromLatin1(QByteArray::fromHex(remote.toLatin1()).toBase64(
      QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
  const auto id = QString::fromLatin1(QCryptographicHash::hash(
      ("lan:" + lan).toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
  const QString pair(64, 'A');
  const QString local = "devices/" + id, receipt = "serviceReceipts/" + pair;
  const auto now = QDateTime::currentSecsSinceEpoch();
  v.accountDomain = "testRealm";
  v.keyHint = "Mac";
  QVariantMap lanGrant{{"name", "Same name"}, {"publicKey", lan}, {"key", id},
                       {"trusted", true}, {"trustDays", 7}, {"trustSince", now},
                       {"trustScope", uint32_t(viewingRights)}, {"last", 3}};
  QVariantMap accountGrant{{"publicKey", remote}, {"profile", v.accountDomain},
                           {"keyHint", v.keyHint}, {"trusted", true},
                           {"trustDays", 30}, {"trustSince", now},
                           {"trustScope", uint32_t(standard)}, {"last", 1}};
  QVariantMap host{{"device", QString(24, 'H')}, {"binding", pair},
                   {"public_key", token}, {"name", "Same name"},
                   {"state", "active"}, {"online", true}};
  auto update = [&] {
    v.settings.setValue(local, lanGrant);
    v.settings.setValue(receipt, accountGrant);
    v.accountInfo = {{"state", "online"}, {"device", QString(24, 'V')},
                     {"devices", QVariantList{host}}};
    v.refreshAccountTrust();
    return v.deviceHome();
  };
  auto separate = [&] {
    auto home = update();
    const auto rows = home.value("remote").toList();
    return home.value("local").toList().size() == 1 && rows.size() == 1 &&
           !rows[0].toMap().contains("lan");
  };
  QVERIFY(separate());
  auto unlinked = v.deviceHome();
  QCOMPARE(unlinked["local"].toList().first().toMap().value("nameTag").toString(), lan.left(6).toUpper());
  QCOMPARE(unlinked["remote"].toList().first().toMap().value("nameTag").toString(), QString(6, 'H'));
  auto peer = host;
  peer["device"] = "HHHHHHJJ" + QString(16, 'Y');
  peer["binding"] = QString(64, 'B');
  v.accountInfo["devices"] = QVariantList{host, peer};
  const auto twins = v.deviceHome()["remote"].toList();
  QCOMPARE(twins.size(), 2);
  QCOMPARE(twins[0].toMap().value("nameTag").toString(), "HHHHHHHH");
  QCOMPARE(twins[1].toMap().value("nameTag").toString(), "HHHHHHJJ");
  for (const auto &key : {QString("old1"), QString("old2")})
    v.settings.setValue("devices/" + key, QVariantMap{{"key", key}, {"name", "Old PC"}});
  QSet<QString> legacy;
  for (const auto &item : v.devices()) {
    const auto row = item.toMap();
    if (row.value("name") == "Old PC") {
      QVERIFY(row.value("nameTag").toString().startsWith('#'));
      QVERIFY(!row.value("trusted").toBool() && row.value("fingerprint").toString().isEmpty());
      legacy.insert(row.value("nameTag").toString());
    }
  }
  QCOMPARE(legacy.size(), 2);
  v.settings.remove("devices/old1");
  v.settings.remove("devices/old2");
  accountGrant["routeProof"] = QString::fromStdString(card::sign(other, pair.toStdString()));
  QVERIFY(separate());
  const auto proof = QString::fromStdString(card::sign(original, pair.toStdString()));
  QCOMPARE(proof.size(), 128);
  accountGrant["routeProof"] = proof;
  auto merged = update();
  v.peerKey = remote;
  const auto pinnedKey = v.deviceKey();
  v.peerKey.clear();
  QCOMPARE(v.shortcutAccount(pinnedKey).value("binding").toString(), pair);
  QVERIFY(v.shortcutAccount(id).isEmpty()); // even with a matched LAN proof
  host["paused"] = true;
  update();
  QVERIFY(v.shortcutAccount(pinnedKey).isEmpty());
  host["paused"] = false;
  host["online"] = false;
  update();
  QVERIFY(v.shortcutAccount(pinnedKey).isEmpty());
  host["online"] = true;
  update();
  QCOMPARE(merged["local"].toList().size(), 0);
  auto cardRow = merged["remote"].toList().first().toMap();
  QVERIFY(!cardRow.contains("nameTag"));
  QVERIFY(cardRow.value("canInput").toBool());
  QVERIFY(!cardRow.value("lan").toMap().value("canInput").toBool());
  QVERIFY(!cardRow.contains("routeProof") && !cardRow.value("lan").toMap().contains("publicKey"));
  QCOMPARE(cardRow.value("last").toInt(), 3);
  lanGrant["view"] = "desktop";
  auto selected = [&] { return update()["remote"].toList().first().toMap()["view"]; };
  QCOMPARE(selected().toString(), "desktop");
  accountGrant["last"] = 4;
  QCOMPARE(selected().toString(), "standard");
  accountGrant["view"] = "standard";
  v.setPreference("startFusion", false);
  QCOMPARE(selected().toString(), "standard");
  accountGrant["view"] = "desktop";
  v.setPreference("startFusion", true);
  QCOMPARE(selected().toString(), "desktop");
  accountGrant["view"] = "hd";
  QCOMPARE(selected().toString(), "hd");
  lanGrant["last"] = 5;
  QCOMPARE(selected().toString(), "desktop");
  v.editDevice(pair, " Work PC ", true);
  const auto named = v.deviceHome()["remote"].toList().first().toMap();
  QCOMPARE(named.value("label").toString(), "Work PC");
  QVERIFY(named.value("pinned").toBool());
  QCOMPARE(v.settings.value(local).toMap(), lanGrant);
  QCOMPARE(v.settings.value(receipt).toMap(), accountGrant);
  // A quick-panel choice made during direct LAN control supersedes a
  // stale account card only when the two identities actually match.
  QVERIFY(!v.selectDeviceView("../invalid", "hd"));
  QVERIFY(!v.selectDeviceView(pair, "other"));
  QVERIFY(v.selectDeviceView(pair, "standard"));
  QCOMPARE(v.deviceHome()["remote"].toList().first().toMap()["defaultView"], "standard");
  v.settings.setValue("deviceViews/" + id,
                      QVariantMap{{"view","hd"},{"at",QDateTime::currentMSecsSinceEpoch() + 1}});
  QCOMPARE(v.deviceHome()["remote"].toList().first().toMap()["defaultView"], "hd");
  accountGrant["routeProof"] = QString::fromStdString(card::sign(other, pair.toStdString()));
  QCOMPARE(update()["remote"].toList().first().toMap()["defaultView"], "standard");
  accountGrant["routeProof"] = proof;
  v.settings.remove("deviceViews");
  update();
  v.editDevice("../invalid", "name", true);
  QVERIFY(!v.settings.contains("serviceCards/../invalid"));
  host["binding"] = QString(64, 'B');
  QVERIFY(separate());
  QVERIFY(v.shortcutAccount(pinnedKey).isEmpty());
  host["binding"] = pair;
  host["state"] = "pending";
  QVERIFY(separate());
  host["state"] = "active";
  v.keyHint = "Another Mac";
  QVERIFY(separate());
  QVERIFY(v.shortcutAccount(pinnedKey).isEmpty());
  v.keyHint = "Mac";
  lanGrant["trustSince"] = now - 86400 * 7;
  QVERIFY(separate());
  lanGrant["trustSince"] = now;
  accountGrant["trustSince"] = now - 86400 * 30;
  QVERIFY(separate());
  accountGrant["trustSince"] = now;
  v.setPreference("lanKey", false);
  QVERIFY(separate());
  v.setPreference("lanKey", true);
  v.setPreference("rememberDevices", false);
  QVERIFY(separate());
  v.setPreference("rememberDevices", true);
  lanGrant["publicKey"] = QString::fromStdString(other.publicId());
  QVERIFY(separate());
  v.accountDomain.clear();
  QCOMPARE(v.deviceHome()["remote"].toList().size(), 0);
  QVERIFY(v.menuDevices().isEmpty());
  lanGrant["publicKey"] = lan;
  lanGrant["trustDays"] = LocalGrant::indefinite;
  lanGrant["personal"] = true;
  v.settings.setValue(local, lanGrant);
  // A saved LAN card and its authorization survive service backoff.
  v.accountDomain = "test-only";
  v.accountInfo = {{"state", "offline"}};
  v.loadingKey = true;
  v.loginRetry.start(30000);
  QVERIFY(v.busy() && v.canBrowseLan());
  QVERIFY(!v.menuDevices().isEmpty());
  v.accountInfo["login"] = "tester";
  v.accountInfo["code"] = "secret";
  v.accountInfo["devices"] = QVariantList{host};
  v.parkLobby();
  QCOMPARE(v.account().value("state").toString(), "parked");
  QCOMPARE(v.account().value("login").toString(), "tester");
  QVERIFY(!v.account().contains("code") && !v.account().contains("devices"));
  QVERIFY(!v.busy() && !v.selfHosted() && v.lobby.retry && !v.loginRetry.isActive());
  v.restoreLobby();
  QVERIFY(!v.lobby && !v.busy());
  QVERIFY(v.account().isEmpty());
  const auto viewing = v.menuDevices();
  QCOMPARE(viewing.size(), 1);
  QVERIFY(!viewing.first().control && viewing.first().desktop);
  QVERIFY(v.libraryDevices().isEmpty());
  v.openMenuDevice(viewing.first().id, false, false);
  QVERIFY(!v.busy() && !v.needsLanAddress());
  v.openMenuDevice(viewing.first().id, true, true);
  QVERIFY(v.needsLanAddress() && !v.busy() && !v.opening());
  v.findHosts(false);
  QVERIFY(!v.needsLanAddress());
  lanGrant["trustScope"] = uint32_t(personalRights);
  v.settings.setValue(local, lanGrant);
  const auto cards = v.menuDevices();
  QCOMPARE(cards.size(), 1);
  QVERIFY(cards.first().control && cards.first().bothViews);
  QVERIFY(!v.savedDocumentAccess(id)); // legacy entry without the Mac key hint
  QVERIFY(!v.savedDocumentAccess(pinnedKey));
  QCOMPARE(v.libraryDevices().size(), 1);
  QCOMPARE(cards.first().profile, id);
  QVERIFY(!v.connectLibrary(cards.first().id, "unlisted"));
  lanGrant["trustScope"] = uint32_t(zeph::Fusion | zeph::Input);
  v.settings.setValue(local, lanGrant);
  QVERIFY(!v.savedDocumentAccess(id));
  QCOMPARE(v.devices().first().toMap().value("savedViews").toStringList(), QStringList{"standard"});
  const auto restricted = v.menuDevices();
  QCOMPARE(restricted.size(), 1);
  QVERIFY(!restricted.first().desktop && !restricted.first().bothViews);
  v.openMenuDevice(cards.first().id, false, true);
  QVERIFY(!v.busy() && !v.needsLanAddress());
  lanGrant["trustScope"] = uint32_t(zeph::Desktop);
  v.settings.setValue(local, lanGrant);
  const auto desktopOnly = v.menuDevices();
  QCOMPARE(desktopOnly.size(), 1);
  QVERIFY(desktopOnly.first().desktop && !desktopOnly.first().control && !desktopOnly.first().bothViews);
  v.openMenuDevice(cards.first().id, true, false);
  QVERIFY(!v.busy() && !v.needsLanAddress());
  v.forget(id);
  v.openMenuDevice(cards.first().id, false, false);
  QVERIFY(!v.savedDocumentAccess(id));
  QVERIFY(!v.busy() && v.menuDevices().isEmpty());
  v.accountDomain = "testRealm";
  v.keyHint = "Mac";
  lanGrant["personal"] = false;
  accountGrant["trustDays"] = LocalGrant::indefinite;
  accountGrant["personal"] = true;
  accountGrant["trustScope"] = uint32_t(personalRights);
  update();
  const auto online = v.menuDevices();
  QCOMPARE(online.size(), 1);
  QCOMPARE(online.first().id, pair + "/");
  QVERIFY(online.first().control);
  // No LAN announcement yet after Stop. Keep the app suggestions only for
  // an account card linked to this exact launch-capable LAN grant.
  v.libraryCache[id] = QVariantList{QVariantMap{{"title", "Calculator"}}};
  auto suggestions = [&]() {
    update();
    for (const auto &choice : v.libraryDevices())
      if (choice.toMap().value("id") == pair + "/")
        return choice.toMap().value("items").toList().size();
    return qsizetype(-1);
  };
  QCOMPARE(suggestions(), 0);
  lanGrant["personal"] = true;
  lanGrant["trustScope"] = uint32_t(personalRights);
  QCOMPARE(suggestions(), 1);
  lanGrant["keyHint"] = "Local Mac";
  update();
  QVERIFY(v.savedDocumentAccess(id));
  QVERIFY(!v.savedDocumentAccess(pinnedKey)); // legacy account capability
  v.accountInfo["personalDevices"] = true;
  QVERIFY(v.savedDocumentAccess(pinnedKey));
  v.accountInfo.remove("personalDevices");
  const auto linked = v.verifiedPair(id, pair);
  QVERIFY(linked);
  {
    v.editDevice(pair, "Home Desktop", true);
    QCOMPARE(v.settings.value(local).toMap(), lanGrant);
    QCOMPARE(v.settings.value(receipt).toMap(), accountGrant);
    QCOMPARE(v.linkedCard(id, lanGrant), pair);
    const auto rule = "documents/" + id + "/txt";
    v.settings.setValue(rule, QVariantMap{{"handler", QString(64, 'e')}, {"mode", "copy"}});
    // On disconnect the account is online before the first LAN beacon.
    QVERIFY(!v.deviceHome().value("remote").toList().first().toMap()
                 .value("lan").toMap().value("online").toBool());
    QCOMPARE(v.documentCenter.preferredTargets("txt").first().toMap()["id"].toString(), id);
    const auto otherRule = "documents/" + pinnedKey + "/txt";
    v.accountInfo["personalDevices"] = true;
    v.settings.setValue(otherRule, QVariantMap{{"handler", QString(64, 'd')}, {"mode", "copy"}});
    QCOMPARE(v.documentCenter.preferredTargets("txt").first().toMap()["id"].toString(), pinnedKey);
    QCOMPARE(v.documentCenter.preferredTargets("txt", id).first().toMap()["id"].toString(), id);
    v.settings.remove(otherRule);
    v.accountInfo.remove("personalDevices");
    QScopedValueRollback offline(v.accountDomain, QString());
    QCOMPARE(v.devices().first().toMap().value("name").toString(), "Home Desktop");
    QVERIFY(v.devices().first().toMap().value("pinned").toBool());
    const auto file = QUrl::fromLocalFile("/not-read-by-the-dialog/Memo.txt");
    QVERIFY(v.documentCenter.offerPreference({file}));
    const auto proposal = v.documentCenter.offer();
    QCOMPARE(proposal.value("device").toString(), "Home Desktop");
    QVERIFY(!v.opening() && !v.connected());
    v.settings.remove(rule);
    QVERIFY(!v.documentCenter.connectForReview(proposal.value("connectToken").toString(), id));
    QVERIFY(!v.opening() && !v.connected());
    v.documentCenter.dismiss();
    v.pinDevice(id);
    QVERIFY(!v.devices().first().toMap().value("pinned").toBool());
    QVERIFY(!v.settings.value("serviceCards/" + pair).toMap().value("pinned").toBool());
    v.settings.remove(receipt);
    QVERIFY(v.linkedCard(id, lanGrant).isEmpty());
    QVERIFY(v.devices().first().toMap().value("name").toString() != "Home Desktop");
    v.settings.setValue(local, lanGrant);
    v.settings.setValue(receipt, accountGrant);
  }
  {
    QTemporaryDir home;
    Viewer active(home);
    active.timer.stop();
    active.epoch = 3;
    active.personalPair = active.confirmedPair = active.persistentKey = active.remembered = true;
    active.isFusion = true;
    active.rights = personalRights;
    active.accountDomain = v.accountDomain;
    active.keyHint = v.keyHint;
    active.peerKey = remote;
    active.expectedBinding = pair;
    active.presentationLan = id;
    active.settings.setValue(local, lanGrant);
    active.settings.setValue(receipt, accountGrant);
    active.setPreference("lanKey", true);
    QVERIFY(active.canSaveDevice());
    QVERIFY(!active.saveDevice("   ", "Empty"));
    QVERIFY(active.saveDevice("Studio", "Home"));
    QCOMPARE(active.deviceName(), "Studio");
    QCOMPARE(active.deviceGroup(), "Home");
    QCOMPARE(active.settings.value(local).toMap(), lanGrant);
    QCOMPARE(active.settings.value(receipt).toMap(), accountGrant);
    QVERIFY(!active.saveDevice("Unwritten", QString(43, 'a')));
    QCOMPARE(active.deviceName(), "Studio");
    QVERIFY(!active.settings.contains("devices/" + active.deviceKey()));
    active.apps["editor"] = QJsonObject{{"launchable", true}, {"title", "Editor"}};
    QVariantMap saved{{"device", id}, {"app", active.appKey("editor").section('/', -1)}, {"title", "Editor"}};
    QCOMPARE(active.linkedShortcutApp(saved), "editor");
    const auto previous = active.shortcutChoice("marker");
    ++active.epoch;
    QVERIFY(previous != active.shortcutChoice("marker"));
    active.watchOnly = true;
    QVERIFY(active.linkedShortcutApp(saved).isEmpty());
    active.watchOnly = false;
    active.apps["editor"]["title"] = "Other";
    QVERIFY(active.linkedShortcutApp(saved).isEmpty());
    active.apps["editor"]["title"] = "Editor";
    active.lobby.domain = active.accountDomain;
    active.lobby.hint = active.keyHint;
    active.alternate = linked;
    active.accountDomain.clear();
    active.keyHint = "Local Mac";
    active.peerKey = lan;
    saved["device"] = pinnedKey;
    QVERIFY(active.linkedShortcutApp(saved).isEmpty()); // no attached account
    active.device = "Station";
    active.endpoint = "127.0.0.1:48730";
    active.lobby.info = v.accountInfo;
    QCOMPARE(active.deviceName(), "Studio");
    QCOMPARE(active.sessionCardBinding(), pair);
    QVERIFY(active.saveDevice("Desk", "Research"));
    QCOMPARE(active.deviceName(), "Desk");
    QCOMPARE(active.groupBook.nameFor("lan-" + id), "Research");
    QCOMPARE(active.groupBook.nameFor(active.groupBook.accountKey(pair)), "Research");
    auto renamed = lanGrant;
    renamed["name"] = "Desk";
    QCOMPARE(active.settings.value(local).toMap(), renamed);
    QCOMPARE(active.settings.value(receipt).toMap(), accountGrant);
    active.lobby.hint = "Other";
    QVERIFY(active.sessionCardBinding().isEmpty());
    active.lobby.hint = v.keyHint;
    active.settings.remove(receipt);
    QVERIFY(active.sessionCardBinding().isEmpty());
    active.accountDomain = v.accountDomain;
    active.keyHint = v.keyHint;
    active.peerKey = remote;
    saved["device"] = id;
    QVERIFY(active.linkedShortcutApp(saved).isEmpty());
  }
  QCOMPARE(v.linkedPresentation(pair, remote), id);
  QCOMPARE(v.menuDevices().first().presentation, id);
  QVERIFY(v.menuDevices().first().profile != id);
  QString launchIdentity;
  QCOMPARE(v.workspaceProfile(pair + "/", &launchIdentity), id);
  QCOMPARE(launchIdentity, v.menuDevices().first().profile);
  {
    QScopedValueRollback oldPresence(v.presence);
    const auto before = v.libraryDevices().value(0).toMap();
    QCOMPARE(before.value("id").toString(), pair + "/");
    QVERIFY(!before.value("selection").toString().isEmpty());
    v.presence[id] = {24, "192.168.88.118:48730", QDeadlineTimer(30000)};
    const auto after = v.libraryDevices().value(0).toMap();
    QCOMPARE(after.value("id").toString(), pair + "/" + id);
    QCOMPARE(after.value("selection"), before.value("selection"));
    QVERIFY(v.workspaceProfile(pair + "/").isEmpty());
    QVERIFY(!v.connectLibrary(after.value("selection").toString(), "@start"));
    QVERIFY(!v.opening());
  }
  QVERIFY(v.linkedPresentation(pair, lan).isEmpty());
  QVERIFY(v.linkedPresentation(pair, remote, QString(32, 'c')).isEmpty());
  v.alternate = linked;
  v.lobby.domain = v.accountDomain;
  v.lobby.hint = v.keyHint;
  v.lobby.info = v.accountInfo;
  v.lobby.info["personalDevices"] = true;
  v.persistentKey = true;
  v.expectedKey = lan;
  v.requestedView = "standard";
  QVERIFY(v.hasOnlineAlternative());
  v.sessionLimit = viewingRights;
  QVERIFY(!v.hasOnlineAlternative());
  v.sessionLimit = 0;
  v.lobby.retry = true;
  QVERIFY(!v.hasOnlineAlternative());
  v.lobby = {};
  v.alternate.reset();
  v.expectedKey.clear();
  v.requestedView.clear();
  v.persistentKey = false;
  Viewer::Reconnect automatic{receipt, remote, v.keyHint, {}, v.accountDomain, pair,
      "standard", personalRights, personalRights, now, LocalGrant::indefinite, false, true};
  automatic.linked = linked;
  v.accountInfo["personalDevices"] = true;
  automatic.presenceBefore = 23;
  QVERIFY(!v.preferNearby(automatic, 23));
  {
    QScopedValueRollback savedRoster(v.accountInfo);
    auto row = host;
    row["online"] = false;
    v.accountInfo["devices"] = QVariantList{row};
    auto returned = automatic;
    QVERIFY(v.preferNearby(returned, 24));
    QCOMPARE(returned.record, local);
    QVERIFY(!v.currentAccountTarget({{"op", "connect"}, {"host", row["device"]}, {"key", token}}));
    row["paused"] = true;
    v.accountInfo["devices"] = QVariantList{row};
    QVERIFY(!v.preferNearby(automatic, 24));
    row["paused"] = false;
    row["state"] = "revoked";
    v.accountInfo["devices"] = QVariantList{row};
    QVERIFY(!v.preferNearby(automatic, 24));
    row["state"] = "active";
    row["public_key"] = QString(43, 'x');
    v.accountInfo["devices"] = QVariantList{row};
    QVERIFY(!v.preferNearby(automatic, 24));
    v.accountInfo["devices"] = QVariantList{};
    QVERIFY(!v.preferNearby(automatic, 24));
    v.accountInfo["devices"] = QVariantList{host,host};
    QVERIFY(!v.preferNearby(automatic, 24));
  }
  auto onReturn = automatic;
  QVERIFY(v.preferNearby(onReturn, 24));
  QCOMPARE(onReturn.record, local);
  QCOMPARE(onReturn.key, lan);
  QCOMPARE(onReturn.hint, "Local Mac");
  QVERIFY(onReturn.domain.isEmpty() && onReturn.binding.isEmpty() && onReturn.viaLan);
  QCOMPARE(onReturn.rights, automatic.rights);
  QCOMPARE(onReturn.view, automatic.view);
  auto duringRetry = automatic;
  duringRetry.retries = 1;
  QVERIFY(!v.preferNearby(duringRetry, 24));
  duringRetry = automatic;
  duringRetry.linked.reset();
  QVERIFY(!v.preferNearby(duringRetry, 24));
  automatic.routed = true;
  QVERIFY(!v.preferNearby(automatic, 24));
  QVERIFY(v.sameGrant(automatic));
  lanGrant["name"] = "New label";
  update();
  QVERIFY(v.sameGrant(automatic));
  lanGrant["trustSince"] = now - 1;
  update();
  QVERIFY(!v.sameGrant(automatic));
  duringRetry = automatic;
  duringRetry.routed = false;
  v.accountInfo["personalDevices"] = true;
  QVERIFY(!v.preferNearby(duringRetry, 25));
  lanGrant["trustSince"] = now;
  lanGrant["trustScope"] = uint32_t(Fusion | Input);
  QCOMPARE(suggestions(), 0);
  QVERIFY(!v.verifiedPair(id, pair));
  QVERIFY(v.linkedPresentation(pair, remote).isEmpty());
  lanGrant["trustScope"] = uint32_t(personalRights);
  accountGrant["routeProof"] = QString::fromStdString(card::sign(other, pair.toStdString()));
  QCOMPARE(suggestions(), 0);
  QVERIFY(!v.verifiedPair(id, pair));
  QVERIFY(v.linkedPresentation(pair, remote).isEmpty());
  accountGrant["routeProof"] = proof;
  host["paused"] = true;
  update();
  QVERIFY(v.menuDevices().isEmpty());
  QVERIFY(!v.peer && !v.trusted() && !v.rights);
}

// Loopback protocol only. An in-memory identity, a temporary settings file,
// no remote host, no windows, no desktop APIs and no native input.
void ViewerTests::desktopReconnectProtocol() {
  using namespace zeph;
  if (QGuiApplication::platformName() != "offscreen")
    QSKIP("Protocol fixture uses the offscreen platform only");
  enum Outcome { NetworkHd, SilentHd, RenewData, WakeFusion, DesktopOk, FusionOk, Follow, Revoked, DifferentView, LockedDesktop,
                 LockedFusion, LockedRevoked, LockedExpired, LockedDismissed,
                 LockedDuringWait, LockedMalformed, BeforeDesktop, BeforeFusion,
                 BeforeRevoked, BeforeMissingAlias, BeforeWatch };
  for (const auto outcome : {NetworkHd, SilentHd, RenewData, WakeFusion, DesktopOk, FusionOk, Follow, Revoked, DifferentView, LockedDesktop,
                             LockedFusion, LockedRevoked, LockedExpired, LockedDismissed,
                             LockedDuringWait, LockedMalformed, BeforeDesktop, BeforeFusion,
                             BeforeRevoked, BeforeMissingAlias, BeforeWatch}) {
    const bool fusion = outcome == NetworkHd || outcome == SilentHd || outcome == WakeFusion || outcome == FusionOk || outcome == LockedFusion || outcome == BeforeFusion;
    const bool before = outcome >= BeforeDesktop;
    const bool watch = outcome == BeforeWatch;
    const QString view = fusion ? "standard" : "desktop";
    QTcpServer port;
    QVERIFY(port.listen(QHostAddress::LocalHost));
    const auto address = QString("127.0.0.1:%1").arg(port.serverPort());
    port.close();
    DeviceKey machine;
    auto host = std::make_unique<Peer>(true, address.toStdString(), machine);
    Viewer v;
    v.prefs["lanKey"] = v.prefs["rememberDevices"] = true;
    v.prefs["recoverLink"] = false;
    v.memoryKey = std::make_unique<DeviceKey>();
    const auto hint = QString::fromStdString(v.memoryKey->publicId().substr(0, 16));
    const auto key = QString::fromStdString(machine.publicId());
    const auto id = QString::fromLatin1(QCryptographicHash::hash(
        ("lan:" + key).toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
    const auto record = "devices/" + id;
    const uint32_t scope = standard | Layout | (outcome == RenewData ? dataRights : 0);
    const QVariantMap receipt{{"trusted", true}, {"personal", true}, {"key", id},
        {"publicKey", key}, {"keyHint", hint}, {"trustSince", qint64(utcSeconds())},
        {"trustScope", scope}, {"trustDays", -1}};
    v.settings.setValue(record, receipt);
    QList<QJsonObject> received;
    auto poll = [&] {
      for (const auto &event : host->poll())
        if (event.kind == Event::Control)
          received << QJsonDocument::fromJson(QByteArray::fromStdString(event.text)).object();
    };
    auto send = [&](const QJsonObject &msg) {
      return host->send(QJsonDocument(msg).toJson(QJsonDocument::Compact).toStdString());
    };
    v.loadConnection(address, key, watch, view);
    QTRY_VERIFY_WITH_TIMEOUT((poll(), !received.isEmpty()), 5000);
    QVERIFY(received.front()["personal"].toBool() && received.front()["quick"].toBool());
    QCOMPARE(received.front()["desktopWait"].toInt(), watch ? 0 : 2);
    QCOMPARE(received.front()["lockReturn"].toInt(), watch ? 0 : 1);
    QCOMPARE(received.front()["desktopFollow"].toInt(), watch ? 0 : 1);
    const auto alias = QUuid::createUuid().toString().toUpper();
    QJsonObject reset{{"type", "reset"}, {"epoch", 1}, {"revision", 1}, {"device", alias},
                      {"mode", fusion ? "fusion" : "desktop"}, {"quickEntry", true},
                      {"remembered", true}, {"personal", true}, {"rights", int(scope)},
                      {"trustScope", int(scope)}, {"trustDays", -1}, {"viewOnly", false},
                      {"manual", false}, {"background", false}, {"transferView", false},
                      {"preview", false}, {"layout", false}, {"inputVersion", 3}};
    if (!before) {
      QVERIFY(send(reset));
      QTRY_VERIFY_WITH_TIMEOUT(v.connected(), 5000);
      QVERIFY(v.personalPair && v.trusted() && v.isFusion == fusion && v.agents.empty());
    }
    // A request still waiting for permissions must not start after the switch.
    v.documentCenter.readiness.start(60000);
    if (before) {
      // No reset, no incoming GUID or permission mask. Even a signed peer
      // cannot manufacture the local identity needed for a manual retry.
      v.settings.setValue("identities/" + id, alias);
      if (outcome != BeforeMissingAlias)
        v.settings.setValue("legacy/" + QCryptographicHash::hash(
            alias.toUtf8(), QCryptographicHash::Sha256).toHex(), key);
      QVERIFY(send({{"type", "desktopUnavailable"}}));
      QTRY_VERIFY_WITH_TIMEOUT(!v.peer, 4000);
      v.tick();
      QVERIFY(!v.recovery && !v.busy() && !v.desktopPause && !v.connected() &&
              !v.rights && !v.inputVersion && !v.documentCenter.requestingFiles());
      QCOMPARE(v.status().contains("普通桌面"), !watch);
      QVERIFY(!v.status().contains("锁屏"));
      if (watch || outcome == BeforeMissingAlias) {
        QVERIFY(!v.lockReturn);
        QCOMPARE(v.desktopState(), watch ? QString() : QStringLiteral("unavailableNotice"));
        v.resumeDesktop();
        QVERIFY(!v.peer && !v.recovery);
        v.dismissDesktop();
        QVERIFY(v.desktopState().isEmpty());
        continue;
      }
      QCOMPARE(v.desktopState(), "unavailable");
      QVERIFY(v.canRetryAfterLock() && v.desktopSeconds() > 0 && v.desktopSeconds() <= 120);
      if (outcome == BeforeRevoked)
        v.settings.remove(record);
      v.resumeDesktop();
      v.resumeDesktop();
      QVERIFY(!v.lockReturn && !v.peer);
      if (outcome == BeforeRevoked) {
        QVERIFY(!v.recovery && !v.busy());
        continue;
      }
      QVERIFY(v.recovery);
      v.timer.stop();
    } else if (outcome == NetworkHd || outcome == SilentHd) {
      v.timer.stop();
      v.movedDisplay = "virtual-fixture";
      v.requestedView = "hd";
      v.prefs["recoverPersonal"] = false;
      QVERIFY(!v.beginReconnect("ICE disconnected"));
      v.prefs["recoverPersonal"] = true;
      QVERIFY(!v.beginReconnect("account-closed"));
      QVERIFY(!v.beginReconnect("peer closed"));
      if (outcome == SilentHd) {
        v.checkPulse(1000, 1, 0, 1500);
        v.checkPulse(2500);
        QVERIFY(!v.beginReconnect({}, 10499));
        v.manualPause = true;
        QVERIFY(!v.beginReconnect({}, 10500));
        v.manualPause = false;
        v.sources[42] = {{"epoch", qint64(v.epoch)}, {"secureDialog", true}};
        QVERIFY(!v.beginReconnect({}, 10500));
        v.sources.remove(42);
        QVERIFY(v.beginReconnect({}, 10500));
      } else {
        QVERIFY(v.beginReconnect("ICE disconnected"));
      }
      QVERIFY(v.recovery && !v.recovery->afterSleep && v.recovery->retryTransport());
      for (int i = 1; i <= 3; ++i) {
        QVERIFY(v.retryUnanswered());
        QCOMPARE(v.recovery->retries, unsigned(i));
        QCOMPARE(v.recovery->hdTarget, "virtual-fixture");
      }
      QVERIFY(!v.retryUnanswered());
    } else if (outcome == RenewData) {
      v.timer.stop();
      v.prefs["recoverPersonal"] = false;
      QVERIFY(!v.renewSessionData());
      auto transition = reset;
      transition["rights"] = int(scope & ~dataRights);
      const auto change = [&](int sequence, bool secure) {
        transition["epoch"] = sequence;
        transition["revision"] = sequence;
        transition["secureDesktop"] = secure;
        v.receive(transition);
      };
      change(2, false); // Revocation outside of a desktop switch.
      QVERIFY(!v.renewSessionData() && !v.beforeSecureRights);
      transition["rights"] = int(scope);
      change(3, false);
      transition["rights"] = int(scope & ~dataRights);
      change(4, true);
      QVERIFY(v.secureDesktop() && !v.renewSessionData());
      change(5, false);
      QVERIFY(v.canRenewData() && !v.recovery && !v.beginReconnect("ICE disconnected"));
      v.settings.remove(record);
      QVERIFY(!v.renewSessionData() && v.connected());
      v.settings.setValue(record, receipt);
      QVERIFY(v.renewSessionData() && !v.canRenewData());
      QVERIFY(v.recovery && v.recovery->userRenewal && v.recovery->interrupted.items.isEmpty());
      QCOMPARE(v.recovery->rights, scope);
    } else if (outcome == WakeFusion) {
      v.timer.stop();
      v.workspaceWillSleep();
      QVERIFY(!v.connected() && v.sleepIntent && !v.recovery && !v.peer);
      v.workspaceDidWake();
      QVERIFY(v.recovery && v.recovery->afterSleep && !v.recovery->afterDesktop);
    } else if (outcome >= LockedDesktop) {
      if (outcome == LockedDuringWait) {
        QVERIFY(send({{"type", "desktopWait"}, {"epoch", 2}, {"revision", 2},
                      {"reconnect", true}}));
        QTRY_COMPARE_WITH_TIMEOUT(v.desktopState(), "waiting", 4000);
        v.desktopPause->grant.deadline = QDeadlineTimer(18000);
      }
      QJsonObject lock{{"type", "desktopLocked"}};
      if (outcome == LockedMalformed)
        lock["ticket"] = "untrusted";
      QVERIFY(send(lock));
      QTRY_VERIFY_WITH_TIMEOUT(!v.connected(), 4000);
      QVERIFY(!v.peer && !v.recovery && !v.desktopPause && !v.activationOp &&
              !v.rights && !v.inputVersion && !v.epoch && !v.documentCenter.requestingFiles());
      if (outcome == LockedMalformed) {
        QVERIFY(!v.lockReturn && !v.busy());
        continue;
      }
      QCOMPARE(v.desktopState(), "locked");
      QVERIFY(v.canRetryAfterLock() && !v.desktopDevice().isEmpty());
      QVERIFY(v.desktopSeconds() > 0 && v.desktopSeconds() <=
          (outcome == LockedDuringWait ? 18 : 120));
      v.tick();
      QVERIFY(!v.recovery && !v.peer && !v.busy());
      if (outcome == LockedRevoked)
        v.settings.remove(record);
      if (outcome == LockedExpired) {
        v.lockReturn->target.deadline = QDeadlineTimer(0);
        v.tick();
      }
      if (outcome == LockedDismissed)
        v.dismissDesktop();
      v.resumeDesktop();
      v.resumeDesktop();
      QVERIFY(!v.lockReturn && !v.peer);
      if (outcome == LockedRevoked || outcome == LockedExpired || outcome == LockedDismissed) {
        QVERIFY(!v.recovery && !v.busy());
        continue;
      }
      QVERIFY(v.recovery);
      v.timer.stop();
    } else {
      QJsonObject wait{{"type", "desktopWait"}, {"epoch", 2}, {"revision", 2},
                       {"reconnect", true}};
      if (outcome == Follow)
        wait["follow"] = true;
      QVERIFY(send(wait));
      QTRY_COMPARE_WITH_TIMEOUT(v.desktopState(), "waiting", 4000);
      QCOMPARE(v.desktopAutoReturn(), outcome == Follow);
      QVERIFY(!v.documentCenter.requestingFiles());
      QVERIFY(v.desktopNeedsReconnect() && !v.rights && !v.inputVersion);
      const auto ticket = QUuid::createUuid().toString().toUpper();
      QVERIFY(send({{"type", "desktopReady"}, {"epoch", 2}, {"revision", 3},
                    {"ticket", ticket}}));
      QTRY_COMPARE_WITH_TIMEOUT(v.desktopState(), outcome == Follow ? "resuming" : "ready", 4000);
      QVERIFY(v.canResumeDesktop());
      if (outcome == Revoked) {
        v.settings.remove(record);
        QVERIFY(!v.canResumeDesktop());
        v.desktopPause->review = QDeadlineTimer(0);
        v.tick();
        QVERIFY(!v.connected() && !v.recovery && !v.busy());
        continue;
      }
      if (outcome != Follow) {
        // Legacy hosts require one explicit request even if a button bounces.
        v.resumeDesktop();
        v.resumeDesktop();
      }
      QTRY_VERIFY_WITH_TIMEOUT((poll(), received.last()["action"] == "desktopReconnect"), 4000);
      const QJsonObject expected{{"action", "desktopReconnect"}, {"epoch", 2},
                                 {"ticket", ticket}};
      QCOMPARE(received.last(), expected);
      QVERIFY(send({{"type", "desktopReconnect"}, {"epoch", 2}, {"revision", 4},
                    {"ticket", ticket}}));
      QTRY_VERIFY_WITH_TIMEOUT(v.recovery.has_value(), 4000);
      v.timer.stop();
      poll();
      QCOMPARE(std::count(received.cbegin(), received.cend(), expected), 1);
    }
    QVERIFY(!v.peer && !v.desktopPause && !v.rights && !v.epoch && !v.activationOp);
    QCOMPARE(v.recovery->afterDesktop, outcome > WakeFusion);
    QVERIFY(!v.recovery->attempted && v.sameGrant(*v.recovery));
    QCOMPARE(v.recovery->key, key);
    QCOMPARE(v.recovery->scope, scope);
    QCOMPARE(v.recovery->alias, alias);
    const bool recoveringHd = outcome == NetworkHd || outcome == SilentHd;
    const auto nextView = recoveringHd ? QString("hd") : view;
    QCOMPARE(v.recovery->view, nextView);

    // The LAN picker deliberately rejects loopback. Supply only the local
    // address here, then run the real authentication and grant checks again.
    host.reset();
    received.clear();
    QVERIFY(port.listen(QHostAddress::LocalHost));
    const auto next = QString("127.0.0.1:%1").arg(port.serverPort());
    port.close();
    host = std::make_unique<Peer>(true, next.toStdString(), machine);
    v.recovery->attempted = v.recovery->issuing = true;
    v.loadConnection(next, key, false, nextView);
    QVERIFY(v.recovery && v.peer);
    v.recovery->issuing = false;
    v.timer.start();
    QTRY_VERIFY_WITH_TIMEOUT((poll(), !received.isEmpty()), 5000);
    QVERIFY(received.front()["personal"].toBool() && received.front()["quick"].toBool());
    QCOMPARE(received.front()["view"].toString(), nextView);
    for (const auto &name : {"manual", "background", "transferView", "preview",
                             "layout", "inputVersion", "viewOnly", "trustDays",
                             "trustScope", "mode", "personal", "device"}) {
      auto malformed = reset;
      malformed.remove(name);
      QVERIFY2(!v.bindDevice(malformed), name);
      malformed[name] = !reset[name].toBool();
      QVERIFY2(!v.bindDevice(malformed), name);
    }
    auto malformed = reset;
    malformed["inputVersion"] = qint64(1) << 32;
    QVERIFY(!v.bindDevice(malformed));
    malformed = reset;
    malformed["agentSession"] = true;
    QVERIFY(!v.bindDevice(malformed));
    if (outcome == DifferentView)
      reset["mode"] = "fusion";
    QVERIFY(send(reset));
    QTRY_VERIFY_WITH_TIMEOUT(!v.recovery, 5000);
    if (outcome == DifferentView) {
      QVERIFY(!v.connected() && !v.peer && !v.rights);
      continue;
    }
    QVERIFY(v.connected() && v.trusted() && v.isFusion == fusion);
    QCOMPARE(v.reselectAfterDesktop, outcome > WakeFusion);
    if (recoveringHd)
      QCOMPARE(v.plannedDisplay, "virtual-fixture");
    QVERIFY(v.reselectAfterLink && v.agents.empty());
    QVERIFY(!v.documentCenter.requestingFiles() && !v.activationOp);
    QCOMPARE(v.rights, scope);
    v.disconnectHost();
  }
}

void ViewerTests::desktopReconnectGuards() {
  Viewer v;
  v.timer.stop();
  v.epoch = 2;
  v.revision = 3;
  v.sources[1] = {{"app", ":Zephpane:WindowsChooser"}, {"systemDialog", true},
                  {"epoch", 2}, {"track", 7}, {"dialogForeground", true}};
  QVERIFY(!v.hasPendingDialog());
  v.isFusion = true;
  v.sources[2] = v.sources[1];
  v.sources[2]["dialogForeground"] = false;
  QCOMPARE(v.pendingDialogId(), 1);
  v.sources[3] = {{"app", "zephpane.uac"}, {"secureDialog", true}, {"epoch", 2}, {"track", 9}};
  QCOMPARE(v.pendingDialogId(), 3);
  QVERIFY(!v.showPendingDialog()); // No running helper. Never open a new one.
  v.sources[3]["epoch"] = 1;
  v.sources[1]["restricted"] = true;
  QCOMPARE(v.pendingDialogId(), 2);
  v.sources[2]["blankPopup"] = true;
  QVERIFY(!v.hasPendingDialog());
  v.sources[4] = {{"app", "editor"}, {"epoch", 2}, {"track", 10}};
  v.sources[5] = {{"app", "editor"}, {"epoch", 2}, {"track", 11},
                  {"activeDialog", true}, {"owner", 4}};
  QCOMPARE(v.pendingDialogId(), 5);
  v.sources[4]["app"] = "elsewhere";
  QVERIFY(!v.hasPendingDialog());
  v.sources[4]["app"] = "editor";
  v.sources[5]["popupSurface"] = true;
  QVERIFY(!v.hasPendingDialog());
  v.sources.clear();
  v.isFusion = false;
  const auto ticket = QUuid::createUuid().toString().toUpper();
  const QJsonObject reply{{"type", "desktopReconnect"}, {"epoch", 2},
                          {"revision", 4}, {"ticket", ticket}};
  QVERIFY(!v.validDesktopReconnect(reply));
  auto &pending = v.desktopPause.emplace();
  pending.grant.personal = true;
  pending.ticket = ticket;
  v.desktopWaitOffered = 2;
  QVERIFY(v.desktopNeedsReconnect());
  QVERIFY(!v.validDesktopReconnect(reply));
  pending.submitted = true;
  QVERIFY(v.validDesktopReconnect(reply));
  for (const auto &field : reply.keys()) {
    auto bad = reply;
    bad.remove(field);
    QVERIFY2(!v.validDesktopReconnect(bad), qPrintable(field));
    bad[field] = "other";
    QVERIFY2(!v.validDesktopReconnect(bad), qPrintable(field));
  }
  const QJsonObject invalid{{"epoch", 3}, {"revision", 3}, {"rights", 7},
                            {"action", "desktopResume"}, {"agentSession", true}};
  for (auto it = invalid.begin(); it != invalid.end(); ++it) {
    auto bad = reply;
    bad.insert(it.key(), it.value());
    QVERIFY2(!v.validDesktopReconnect(bad), qPrintable(it.key()));
  }
  v.desktopWaitOffered = 1;
  QVERIFY(!v.validDesktopReconnect(reply));
  v.desktopWaitOffered = 2;
  pending.grant.personal = false;
  QVERIFY(!v.validDesktopReconnect(reply));
  pending.grant.personal = true;
  pending.grant.watch = true;
  QVERIFY(!v.validDesktopReconnect(reply));
  pending.grant.watch = false;
  pending.grant.deadline = QDeadlineTimer(0);
  QVERIFY(!v.validDesktopReconnect(reply));
  // A reply without a live signed peer can never create a connection.
  v.receive(reply);
  QVERIFY(!v.recovery && !v.desktopPause && !v.connected() && !v.busy());
}

void ViewerTests::desktopReturnGuards() {
  const auto alias = QUuid::createUuid().toString().toUpper();
  const auto ticket = QUuid::createUuid().toString().toUpper();
  const QJsonObject ready{{"type", "desktopReady"}, {"epoch", 2},
                          {"revision", 3}, {"ticket", ticket}};
  QJsonObject reset{{"type", "reset"}, {"revision", 4}, {"epoch", 3},
                    {"device", alias}, {"desktopReturn", ticket},
                    {"mode", "desktop"}, {"rights", 7}, {"inputVersion", 8},
                    {"trustScope", 7}, {"trustDays", 7}};
  for (auto field : {"remembered", "quickEntry", "paused", "linkPaused"})
    reset[field] = true;
  for (auto field : {"background", "viewOnly", "manual", "preview", "layout",
                     "transferView"})
    reset[field] = false;
  Viewer v;
  v.epoch = 2;
  v.revision = 3;
  QVERIFY(!v.validDesktopReturn(reset));
  auto &pending = v.desktopPause.emplace();
  pending.grant.alias = alias;
  pending.grant.scope = pending.grant.rights = pending.grant.days = 7;
  pending.ticket = ticket;
  pending.priorVersion = 6;
  QVERIFY(!v.validDesktopReturn(reset));
  pending.submitted = true;
  v.desktopWaitOffered = 2;
  QVERIFY(!v.validDesktopReturn(reset));
  v.desktopWaitOffered = 1;
  QVERIFY(v.validDesktopReturn(reset));
  for (const auto &field : reset.keys()) {
    auto bad = reset;
    const auto value = bad.take(field);
    QVERIFY2(!v.validDesktopReturn(bad), qPrintable(field));
    bad[field] = value.isBool() ? QJsonValue(!value.toBool()) : QJsonValue("other");
    QVERIFY2(!v.validDesktopReturn(bad), qPrintable(field));
  }
  const QJsonObject invalid{{"epoch", 4}, {"revision", 3}, {"rights", 15},
                            {"inputVersion", qint64{1} << 32}, {"trustDays", 30},
                            {"trustScope", 15}, {"agentSession", true}};
  for (auto it = invalid.begin(); it != invalid.end(); ++it) {
    auto bad = reset;
    bad.insert(it.key(), it.value());
    QVERIFY2(!v.validDesktopReturn(bad), qPrintable(it.key()));
  }
  reset["inputVersion"] = 6;
  QVERIFY(!v.validDesktopReturn(reset));
  reset["inputVersion"] = 8;
  // No timer or control message may grant access without the original peer.
  pending.review = QDeadlineTimer(0);
  v.tick();
  QVERIFY(!v.connected() && !v.desktopPause && !v.rights && v.status().contains("核对"));
  v.epoch = 2;
  v.desktopPause.emplace().grant.deadline = QDeadlineTimer(0);
  v.tick();
  QVERIFY(!v.connected() && !v.desktopPause && !v.rights && v.status().contains("超时"));
  for (const auto &message : {ready, reset}) {
    v.epoch = 1;
    v.receive(message);
    QVERIFY(!v.connected() && !v.desktopPause && !v.inputVersion && !v.rights);
  }
  // The desktop agent, unlike a fusion window, cannot inspect a target's
  // rights from the frame. A rejected press must disarm the old target.
  for (const auto &cause : {"restricted", "return-target"}) {
    Viewer desk;
    desk.epoch = 31;
    desk.inputVersion = 7;
    desk.rights = zeph::standard;
    desk.ignoreInputThrough = 10;
    int rev = 0;
    auto receipt = [&](int op, const char *action, const char *reason = "") {
      desk.receive({{"epoch", 31}, {"revision", ++rev}, {"type", "ack"},
                    {"op", op}, {"action", action}, {"reason", reason},
                    {"ok", !*reason}, {"id", 5}, {"target", 5}});
    };
    receipt(10, "down", cause);
    receipt(11, "move", cause);
    QVERIFY(!desk.needsTarget());
    receipt(12, "down", cause);
    const auto blocked = desk.agentConfiguration({});
    QVERIFY(blocked["clickToResume"].toBool());
    QCOMPARE(blocked["desktopRefusal"].toString(), QString(cause));
    QVERIFY(desk.agentConfiguration("editor")["desktopRefusal"].toString().isEmpty());
    receipt(13, "up", "unpaired-up");
    receipt(14, "wheel");
    receipt(15, "key");
    QVERIFY(desk.needsTarget());
    receipt(16, "down");
    QVERIFY(!desk.needsTarget());
    QVERIFY(desk.agentConfiguration({})["desktopRefusal"].toString().isEmpty());
    desk.isFusion = true;
    receipt(17, "down", cause);
    QVERIFY(!desk.needsTarget());
    desk.isFusion = false;
    receipt(18, "zoom", cause);
    QVERIFY(desk.needsTarget());
    desk.suspended = true;
    desk.applyInputBoundary(false, 7);
    QVERIFY(desk.agentConfiguration({})["desktopRefusal"].toString().isEmpty());
  }
  // Restoring the ordinary session, regaining focus and toggling a view
  // must not silently transfer the keyboard to an old target.
  for (auto selected : {"activate", "down"}) {
    Viewer current;
    current.epoch = 44;
    current.inputVersion = 9;
    current.rights = zeph::standard;
    current.ignoreInputThrough = 10;
    current.reselectAfterLink = current.reselectAfterDesktop = true;
    current.hiddenView = true;
    current.applyInputBoundary(false, 9);
    QVERIFY(!current.reselectAfterLink && current.reselectAfterDesktop);
    current.hiddenView = false;
    current.applyInputBoundary(false, 9);
    QVERIFY(current.reselectAfterLink && current.reselectAfterDesktop);
    int revision = 0;
    auto reply = [&](int op, const char *action, bool ok = true, int epoch = 44) {
      current.receive({{"epoch", epoch}, {"revision", ++revision},
                       {"type", "ack"}, {"op", op}, {"action", action},
                       {"ok", ok}, {"id", 2}, {"target", 2}});
    };
    reply(10, selected);
    reply(11, selected, true, 43);
    reply(12, selected, false);
    for (auto action : {"key", "text", "followFocus", "blur", "move", "wheel", "up"})
      reply(12 + revision, action);
    current.suspended = true;
    reply(24, selected);
    QVERIFY(current.reselectAfterLink && current.reselectAfterDesktop);
    current.suspended = false;
    reply(25, selected);
    QVERIFY(!current.reselectAfterLink && !current.reselectAfterDesktop);
  }
}

void ViewerTests::enterNearbyCode(
    Viewer &v, const std::function<bool(const QString &)> &submit) {
  QVERIFY2(QTest::qWaitFor([&] { return !v.busy() || v.awaitingPairCode(); }, 20000),
           "No pairing offer");
  QVERIFY2(v.awaitingPairCode(), qPrintable(v.status()));
  QVERIFY(!v.connected() && !v.rights && !v.checkCodes());
  qInfo("Awaiting one nearby code on stdin");
  pollfd input{STDIN_FILENO, POLLIN, 0};
  QVERIFY(QTest::qWaitFor([&] {
    return !v.awaitingPairCode() || ::poll(&input, 1, 0) > 0;
  }, 75000));
  char digits[8]{};
  const bool valid = v.awaitingPairCode() && (input.revents & POLLIN) &&
                     ::read(STDIN_FILENO, digits, sizeof(digits)) == 7 &&
                     digits[6] == '\n';
  const auto answer = valid ? QString::fromLatin1(digits, 6) : QString{};
  std::fill(std::begin(digits), std::end(digits), 0);
  QVERIFY(valid && QRegularExpression("^[0-9]{6}$").match(answer).hasMatch());
  QVERIFY(submit ? submit(answer) : v.submitPairCode(answer));
  QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || v.connected(), 20000);
  QVERIFY2(v.connected(), qPrintable(v.status()));
  QVERIFY(v.pairVerified && !v.awaitingReceipt);
}

// Use the real six-digit workflow on an isolated, signed-in Windows
// installation. Only the operator at the test terminal supplies the code.
// Keep the PIN out of logs, arguments, history and environment variables.
void ViewerTests::liveNearby() {
  const auto address = qEnvironmentVariable("ZP_TEST_NEARBY_AT");
  if (address.isEmpty())
    QSKIP("Requires an isolated Windows nearby host and a code on stdin");
  QVERIFY(address.count(':') == 1 && address.endsWith(":48730"));
  QVERIFY(QHostAddress(address.section(':', 0, 0)).isPrivateUse());
  QVERIFY(qEnvironmentVariableIntValue("ZP_TEST_MEMORY_BOARD") == 1);
  Viewer v;
  v.setPreference("startFusion", false);
  v.setPreference("lanKey", true);
  auto cleanup = qScopeGuard([&] { v.disconnectHost(); });
  v.pairDevice(address, false);
  enterNearbyCode(v);
  if (QTest::currentTestFailed())
    return;
  QVERIFY(v.trusted() && v.personalPair && !v.watchOnly && !v.agentLink);
  QCOMPARE(v.trustDays, -1);
  QCOMPARE(v.rights, zeph::personalRights);
  QCOMPARE(v.routeKind(), QString("host/udp"));
  const auto identity = v.peerKey;
  const auto since = v.trustSince;
  QTRY_VERIFY_WITH_TIMEOUT(!v.sources.isEmpty(), 15000);
  auto displayed = [&] {
    for (const auto &row : std::as_const(v.sources)) {
      auto it = v.agents.find(row["app"].toString());
      if (it != v.agents.end() &&
          it->second->displayed.contains(row["track"].toInteger()))
        return true;
    }
    return false;
  };
  QTRY_VERIFY_WITH_TIMEOUT(displayed(), 15000);
  qInfo("Nearby initial grant and first picture verified");
  QVERIFY(!v.dataControls.isolatedBoard() && !v.dataControls.clipboardStatus().mode);
  // Explicit opt-in on the attended disposable profile only. Use the same
  // request and access acknowledgement as the Mac panel. Never infer privacy
  // from the click or keep the screen covered after the test session.
  const bool checkPrivacy = qEnvironmentVariable("ZP_TEST_QA_PRIVACY") == "1";
  bool privacyStarted = false;
  if (checkPrivacy) {
    QVERIFY(!qEnvironmentVariableIsSet("ZP_TEST_PERSONAL_RETURN") &&
            !qEnvironmentVariableIsSet("ZP_TEST_QA_FILES"));
    QSignalSpy notices(&v, &Viewer::displayNotice);
    if (QTest::qWaitFor([&] { return v.privacyAvailable(); }, 3200)) {
      v.setPrivacy(true);
      const bool replied = QTest::qWaitFor(
          [&] { return !notices.empty() || !v.connected(); }, 4500);
      if (replied && v.privacyOn())
        QTest::qWait(450); // allow one z-order check before disconnect
      privacyStarted = replied && v.privacyOn() && v.connected() && displayed();
    }
    qInfo() << "Privacy acknowledged before disconnect" << privacyStarted
            << (notices.empty() ? v.privacyReason() : notices.last().first().toString());
  }
  if (qEnvironmentVariableIsSet("ZP_TEST_QA_FILES")) {
    checkNearbyFiles(v);
    if (QTest::currentTestFailed())
      return;
  }
  // Optional, operator-driven L1. A person at Windows owns the desktop
  // switch and return. This test never requests elevation, interacts with
  // another desktop, enters a credential or retains a frame.
  const auto checkReturn = qEnvironmentVariable("ZP_TEST_PERSONAL_RETURN");
  const bool exerciseBoth = checkReturn == "both";
  QVERIFY(checkReturn.isEmpty() || exerciseBoth || checkReturn == "desktop" ||
          checkReturn == "standard");
  const bool includeDesktop = exerciseBoth || checkReturn == "desktop";
  const QList<QString> modes = includeDesktop ? QList<QString>{"desktop", "standard"}
                                             : QList<QString>{"watch", "standard"};
  for (const auto &mode : modes) {
    const bool watch = mode == "watch";
    const bool fusion = mode == "standard";
    v.disconnectHost();
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 6000);
    QTest::qWait(1750); // let the remote listener re-arm
    v.loadConnection(address, identity, watch, fusion ? "standard" : "desktop");
    QTRY_VERIFY_WITH_TIMEOUT(!v.busy() || v.connected() || v.checkCodes() ||
                              v.awaitingPairCode(), 20000);
    QVERIFY2(v.connected(), qPrintable(v.status()));
    QVERIFY(v.trusted() && v.personalPair && v.quickPair && v.peerKey == identity);
    QCOMPARE(v.watchOnly, watch);
    QCOMPARE(v.trustSince, since);
    QCOMPARE(v.rights, watch ? zeph::viewingRights : zeph::personalRights);
    QCOMPARE(v.isFusion, fusion);
    QCOMPARE(v.routeKind(), QString("host/udp"));
    QTRY_VERIFY_WITH_TIMEOUT(displayed(), 15000);
    if (checkPrivacy)
      QVERIFY(!v.privacyOn());
    qInfo() << "nearby pinned reconnect" << (watch ? "desktop-watch" :
             fusion ? "standard-control" : "desktop-control")
            << "first frame received" << v.routeKind();
    if (watch || (!exerciseBoth && checkReturn != mode))
      continue;
    QCOMPARE(v.desktopWaitOffered, zeph::reconnectControl);
    const auto prior = v.epoch;
    const auto binding = v.trustRecord();
    const auto alias = v.pairAlias;
    QTRY_VERIFY_WITH_TIMEOUT(!v.suspended, 7000);
    qInfo() << "personal-await" << mode;
    QVERIFY(QTest::qWaitFor([&] { return v.desktopPause || !v.connected(); }, 150000));
    QVERIFY2(v.desktopPause && v.desktopNeedsReconnect(), qPrintable(v.status()));
    QVERIFY(!v.rights && !v.inputVersion && v.epoch > prior &&
            v.agents.empty() && v.sources.isEmpty() && v.paused() &&
            v.broker.clients().isEmpty() && !v.send({{"action", "text"}, {"text", ""}}));
    qInfo() << "personal-parked" << mode;
    QVERIFY(QTest::qWaitFor([&] {
      return !v.connected() || v.desktopState() == "ready";
    }, 122000));
    QVERIFY2(v.connected() && v.canResumeDesktop(), qPrintable(v.status()));
    QElapsedTimer clock;
    clock.start();
    v.resumeDesktop();
    QCOMPARE(v.desktopState(), "resuming");
    QVERIFY(QTest::qWaitFor([&] { return v.recovery || !v.busy(); }, 6000));
    QVERIFY2(v.recovery && v.recovery->afterDesktop && !v.rights &&
             !v.inputVersion && !v.desktopPause && !v.epoch, qPrintable(v.status()));
    QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.busy(); }, 35000));
    QVERIFY2(v.connected() && !v.recovery && v.trusted() && v.quickPair &&
             v.personalPair && !v.watchOnly && !v.agentLink, qPrintable(v.status()));
    QCOMPARE(v.peerKey, identity);
    QCOMPARE(v.trustRecord(), binding);
    QCOMPARE(v.pairAlias, alias);
    QCOMPARE(v.trustSince, since);
    QCOMPARE(v.rights, zeph::personalRights);
    QCOMPARE(v.routeKind(), QString("host/udp"));
    QCOMPARE(v.isFusion, fusion);
    QTRY_VERIFY_WITH_TIMEOUT(displayed() && !v.suspended, 15000);
    QVERIFY(v.reselectAfterDesktop && v.needsTarget());
    qInfo() << "personal-return" << mode << "fresh-frame-ms" << clock.elapsed()
            << "identity=ok selection=required";
  }
  QVERIFY2(!checkPrivacy || privacyStarted, "Host did not acknowledge the curtain");
  const auto sample = qEnvironmentVariable("ZP_TEST_MENU_SAMPLE");
  if (sample.isEmpty())
    return;
  QVERIFY(QRegularExpression("^[a-f0-9]{6,10}$").match(sample).hasMatch());
  const auto title = "Zephpane Sample " + sample;
  auto &menu = v.startMenu;
  QTRY_VERIFY_WITH_TIMEOUT(menu.process && menu.process->state() == QProcess::Running &&
                            menu.generation == v.epoch, 8000);
  QTRY_VERIFY_WITH_TIMEOUT(std::any_of(v.apps.cbegin(), v.apps.cend(), [&](const auto &app) {
    return app["title"].toString() == title && app["launchable"].toBool();
  }), 20000);
  QString key;
  const auto rows = menu.snapshot()["apps"].toArray();
  for (const auto &item : rows) {
    auto row = item.toObject();
    if (row["title"].toString() == title) {
      QVERIFY(key.isEmpty() && !row["open"].toBool());
      key = row["key"].toString();
    }
  }
  QVERIFY(!key.isEmpty());
  const auto app = menu.targets.value(key).value("app").toString();
  QVERIFY(!app.isEmpty() && !v.suspended && v.trusted() && !v.watchOnly);
  const bool interactive = qEnvironmentVariable("ZP_TEST_MENU_OPERATOR") == "1";
  if (interactive) {
    // Leave the real Dock helper running. Only an actual menu selection
    // may launch the sample in this mode. Never fall back to direct dispatch.
    QSignalSpy receipts(&v, &Viewer::operationFinished);
    qInfo("Waiting for the operator to open the sample from the Dock menu");
    auto launched = [&] {
      for (const auto &args : receipts) {
        const auto ack = args.first().toJsonObject();
        if (ack["action"].toString() == "launch")
          return ack["ok"].toBool();
      }
      return false;
    };
    QVERIFY(QTest::qWaitFor([&] { return launched() || !v.connected(); }, 150000));
    QVERIFY(v.connected() && launched());
  } else {
    QVERIFY(menu.accept({{"action", "open"}, {"key", key}}));
    QVERIFY(v.launchOp);
  }
  auto visible = [&] {
    for (const auto &row : std::as_const(v.sources)) {
      auto it = v.agents.find(app);
      if (row["app"].toString() == app && row["title"].toString() == "Zephpane QA " + sample &&
          it != v.agents.end() && it->second->displayed.contains(row["track"].toInteger()))
        return true;
    }
    return false;
  };
  QTRY_VERIFY_WITH_TIMEOUT(visible(), 15000);
  qInfo("Start menu launched the isolated sample and its frame arrived");
  if (qEnvironmentVariable("ZP_TEST_MENU_LAYOUT") == "1") {
    // Qualify one disposable sample only. Automatic HD migration would
    // also touch unrelated windows on the user's ordinary desktop.
    QVERIFY(!interactive && v.isFusion && v.personalPair && !v.suspended &&
            !v.watchOnly && zeph::granted(v.rights, zeph::Layout) &&
            v.layoutDisplay().isEmpty() && v.fusionTarget() == "standard");
    QVERIFY(app.endsWith("\\ZephpaneSample-" + sample + ".exe", Qt::CaseInsensitive));
    QString primary, target;
    for (const auto &item : v.monitors()) {
      const auto screen = item.toMap();
      if (screen["primary"].toBool())
        primary = screen["display"].toString();
      else if (screen["virtualScreen"].toBool()) {
        QVERIFY(target.isEmpty());
        target = screen["display"].toString();
      }
    }
    QVERIFY2(!primary.isEmpty() && !target.isEmpty() && primary != target,
             "Expected a primary display and one approved virtual display");
    QCOMPARE(v.displayInfo.value(target)["dpi"].toInt(), 144);
    auto on = [&](const QString &screen) {
      int id = 0;
      const auto agent = v.agents.find(app);
      if (agent == v.agents.end())
        return 0;
      for (auto it = v.sources.cbegin(); it != v.sources.cend(); ++it) {
        const auto &row = it.value();
        if (row["app"] != app || row["title"] != "Zephpane QA " + sample ||
            row["display"] != screen || row["owner"].toInt() || row["migrated"].toBool() ||
            !agent->second->displayed.contains(row["track"].toInteger()))
          continue;
        if (id)
          return 0;
        id = it.key();
      }
      return id;
    };
    QTRY_VERIFY_WITH_TIMEOUT(on(primary) && on(target), 12000);
    const int root = on(primary), other = on(target);
    QVERIFY(root != other);
    const auto origin = v.sources.value(root);
    const auto untouched = v.sources.value(other);
    QMap<quint64, QJsonObject> replies;
    QObject observer;
    connect(&v, &Viewer::operationFinished, &observer, [&](const QJsonObject &ack) {
      replies.insert(quint64(ack["op"].toInteger()), ack);
    });
    v.prefs["restoreDelay"] = 0;
    const auto op = v.moveToDisplay(root, target);
    QVERIFY(op);
    QTRY_VERIFY_WITH_TIMEOUT(replies.contains(op), 7000);
    QVERIFY(replies[op]["ok"].toBool());
    auto migrated = [&] {
      const auto row = v.sources.value(root);
      const auto agent = v.agents.find(app);
      return row["display"] == target && row["migrated"].toBool() &&
             row["geometry"] != origin["geometry"] && row["dpi"].toInt() == 144 &&
             agent != v.agents.end() && agent->second->displayed.contains(row["track"].toInteger());
    };
    QTRY_VERIFY_WITH_TIMEOUT(migrated(), 15000);
    qInfo() << "menu-layout dpi" << origin["dpi"].toInt() << v.sources.value(root)["dpi"].toInt();
    checkLayoutGroup(v, root, other, origin, target, replies, sample);
    if (QTest::currentTestFailed())
      return;
    QCOMPARE(on(primary), root);
    QCOMPARE(on(target), other);
    for (auto k : {"app", "display", "dpi", "x", "y", "width", "height"})
      QCOMPARE(v.sources.value(other)[k], untouched[k]);
    qInfo("menu-layout verified normal, maximized, dialogs and untouched secondary window");
  }
  if (interactive) {
    qInfo("Operator sample visible. Type done on the test terminal to close");
    pollfd input{STDIN_FILENO, POLLIN, 0};
    QVERIFY(QTest::qWaitFor([&] {
      return !v.connected() || ::poll(&input, 1, 0) > 0;
    }, 120000));
    char done[6]{};
    QVERIFY(v.connected() && (input.revents & POLLIN) &&
            ::read(STDIN_FILENO, done, sizeof(done)) == 5 &&
            QByteArray(done) == "done\n");
    qInfo("Operator menu launch confirmed");
  }
}

// Loopback with synthetic IDs, using the host's real pre-session messages.
void ViewerTests::nearbyPairing() {
  using namespace zeph;
  QVERIFY(PairCode::offerMessage("").empty());
  QVERIFY(PairCode::receiptMessage(std::string(64, '"')).empty());
  for (int mode = 0; mode < 8; ++mode) {
    Viewer v;
    const bool remember = mode != 7;
    v.setPreference("lanKey", remember);
    if (!remember)
      v.setPreference("rememberDevices", false);
    QTcpServer port;
    QVERIFY(port.listen(QHostAddress::LocalHost));
    const auto address = QString("127.0.0.1:%1").arg(port.serverPort());
    port.close();
    const bool watch = mode == 2;
    DeviceKey machine;
    Peer host(true, address.toStdString(), machine);
    PairCode code;
    std::string binding;
    QVector<QJsonObject> input;
    auto poll = [&] {
      for (const auto &event : host.poll()) {
        if (event.kind == Event::Pair)
          binding = event.text;
        if (event.kind == Event::Control)
          input.push_back(QJsonDocument::fromJson(
              QByteArray::fromStdString(event.text)).object());
      }
    };
    auto send = [&](const QJsonObject &json) {
      return host.send(QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString());
    };
    v.pairDevice(address, watch);
    QVERIFY(QTest::qWaitFor([&] {poll(); return !input.empty();}, 5000));
    QCOMPARE(input.size(), 1);
    QCOMPARE(input.front()["version"].toInt(), 5);
    QCOMPARE(input.front()["pairCode"].toInt(), 1);
    QCOMPARE(input.front()["remember"].toBool(), remember);
    QCOMPARE(input.front()["viewOnly"].toBool(), watch);
    QVERIFY(!input.front()["quick"].toBool() && !v.awaitingPairCode() && !v.rights);
    auto challenge = code.offer(binding, "000123");
    QVERIFY(!challenge.empty());
    if (mode == 5) {
      QVERIFY(host.send(PairCode::localConfirmation));
      QTRY_VERIFY_WITH_TIMEOUT(v.localConfirmation, 4000);
      QVERIFY(!v.submitPairCode("000123") && !v.awaitingPairCode());
    } else if (mode == 6) {
      // Former Host::send() stamped the unapproved challenge with a display
      // epoch. A malformed challenge still has to fail closed.
      QVERIFY(send({{"type","pairOffer"}, {"challenge",QString::fromStdString(challenge)},
                    {"epoch", 0}, {"revision", 1}}));
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 4000);
      QVERIFY(!v.awaitingPairCode() && !v.trusted() && !v.rights && v.devices().empty());
      continue;
    } else {
      QVERIFY(host.send(PairCode::offerMessage(challenge)));
      QTRY_VERIFY_WITH_TIMEOUT(v.awaitingPairCode(), 4000);
    }
    QVERIFY(!v.status().contains("000123") && !v.checkCodes());
    QVERIFY(!v.submitPairCode("00012"));
    if (mode != 1 && mode != 5) {
      QVERIFY(v.submitPairCode(mode == 3 ? "100123" : "000123"));
      QVERIFY(!v.submitPairCode("000123"));
      QVERIFY(QTest::qWaitFor([&] {poll(); return input.size() == 2;}, 5000));
      QCOMPARE(input.last()["action"].toString(), "pairProof");
      const auto receipt = code.accept(input.last()["proof"].toString().toStdString());
      if (mode == 3) {
        QVERIFY(receipt.empty());
        QVERIFY(send({{"type", "consentDenied"}}));
        QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 3000);
        QVERIFY(!v.trusted() && !v.rights && v.devices().empty());
        continue;
      }
      QVERIFY(!receipt.empty());
      if (mode != 4)
        QVERIFY(host.send(PairCode::receiptMessage(receipt)));
    }
    if (!remember) {
      QVERIFY(send({{"type","reset"}, {"epoch",1}, {"revision",1},
        {"device","{01020304-0000-0000-0000-000000000001}"}, {"mode","desktop"},
        {"remembered",false}, {"personal",false}, {"rights",int(standard)}, {"viewOnly",false}}));
      QTRY_VERIFY_WITH_TIMEOUT(v.connected(), 5000);
      QVERIFY(v.pairVerified);
      QVERIFY(!v.personalPair);
      QVERIFY(!v.trusted());
      QVERIFY(v.devices().isEmpty());
      QCOMPARE(v.rights, standard);
      continue;
    }
    const auto rights = watch ? viewingRights : personalRights;
    QVERIFY(send({{"type","reset"}, {"epoch",1}, {"revision",1},
      {"device","{01020304-0000-0000-0000-000000000001}"}, {"mode","desktop"},
      {"remembered",true}, {"personal",true}, {"rights",int(rights)},
      {"trustScope",int(rights)}, {"trustDays",-1}, {"viewOnly",watch}}));
    if (mode == 4) {
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 3000);
      QVERIFY(!v.trusted() && !v.rights && v.devices().empty());
      continue;
    }
    QTRY_VERIFY_WITH_TIMEOUT(v.connected(), 5000);
    QVERIFY(!v.awaitingPairCode() && v.trusted() && v.personalPair);
    QCOMPARE(v.pairVerified, mode != 1 && mode != 5);
    QCOMPARE(v.localConfirmation, mode == 5);
    QVERIFY(!v.awaitingReceipt && !v.nearbyPair && v.pairChallenge.isEmpty());
    QCOMPARE(v.rights, rights);
    QCOMPARE(v.trustDays, -1);
    QVERIFY(Viewer::activeTrust(v.settings.value(v.trustRecord()).toMap(), utcSeconds()));
    v.disconnectHost();
    QVERIFY(!v.nearbyPair && !v.awaitingPairCode() && !v.rights);
    if (mode != 0)
      continue;
    // The same paired host may change its Agent switch between sessions.
    // Existing sessions and view switches may not acquire new rights.
    const auto expected = QString::fromStdString(machine.publicId());
    for (bool enabled : {true, false}) {
      QVERIFY(port.listen(QHostAddress::LocalHost));
      auto next = QString("127.0.0.1:%1").arg(port.serverPort());
      port.close();
      Peer again(true, next.toStdString(), machine);
      v.loadConnection(next, expected, false, "hd");
      QJsonObject request;
      QVERIFY(QTest::qWaitFor([&] {
        for (auto &e : again.poll())
          if (e.kind == Event::Control)
            request = QJsonDocument::fromJson(QByteArray::fromStdString(e.text)).object();
        return !request.isEmpty();
      }, 5000));
      QVERIFY(request["quick"].toBool() && request["personal"].toBool());
      QCOMPARE(request["view"].toString(), QString("hd"));
      const auto changed = int(personalRights | (enabled ? interactiveAgent : 0u));
      QJsonObject reset{{"type","reset"}, {"epoch",1}, {"revision",1},
        {"device","{01020304-0000-0000-0000-000000000001}"}, {"mode","desktop"},
        {"quickEntry",true}, {"remembered",true}, {"personal",true}, {"rights",changed},
        {"trustScope",changed}, {"trustDays",-1}, {"viewOnly",false}};
      QVERIFY(again.send(QJsonDocument(reset).toJson(QJsonDocument::Compact).toStdString()));
      QTRY_VERIFY_WITH_TIMEOUT(v.connected(), 4000);
      QCOMPARE(v.devices().first().toMap()["agentAllowed"].toBool(), enabled);
      QCOMPARE(v.rights, uint32_t(changed));
      if (enabled) {
        QVERIFY(again.finish(R"({"type":"trustChanged"})"));
        QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 4000);
        QVERIFY(v.devices().first().toMap()["saved"].toBool());
      } else {
        reset["trustScope"] = reset["rights"] = int(personalRights | interactiveAgent);
        QVERIFY(!v.bindDevice(reset));
        v.disconnectHost();
      }
    }
  }
}

void ViewerTests::lanPairing() {
  zeph::DeviceKey hostKey, replacement;
  QTcpServer unused;
  QVERIFY(unused.listen(QHostAddress::LocalHost));
  QString address = QString("127.0.0.1:%1").arg(unused.serverPort());
  unused.close();
  QTemporaryDir profile;
  QVERIFY(profile.isValid());
  std::unique_ptr<zeph::DeviceKey> identity;
  QString id;
  std::string pinned;
  for (int phase = 0; phase < 6; ++phase) {
    // Reopen preferences from disk with a new Viewer. Only the fixture
    // identity survives in memory, simulating a successful Keychain lookup.
    Viewer v(&profile);
    if (!phase)
      v.setPreference("lanKey", true);
    else
      QVERIFY(v.preferences()["lanKey"].toBool());
    if (phase != 5)
      v.memoryKey = std::move(identity);
    auto restore = qScopeGuard([&] { identity = std::move(v.memoryKey); });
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
    if (phase == 1 || phase == 2 || phase == 5)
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
    if (phase == 5) {
      // Copying device history without the private identity is insufficient.
      QVERIFY(host.remoteKey() != pinned);
      QVERIFY(v.checkCodes() && !v.quickPair && !v.confirmedPair &&
              control.empty() && !v.rights && v.agents.empty());
      v.disconnectHost();
      continue;
    }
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
    if (phase == 1) {
      const auto record = v.trustRecord();
      const auto saved = v.settings.value(record).toMap();
      QCOMPARE(control.first()["desktopWait"].toInt(), 1);
      const auto signedKey = v.peerKey;
      const auto token = QUuid::createUuid().toString().toUpper();
      auto sendTransition = [&](QJsonObject event) {
        return host.send(QJsonDocument(event).toJson(QJsonDocument::Compact).toStdString());
      };
      QCOMPARE(v.desktopSeconds(), 0);
      QVERIFY(sendTransition({{"type","desktopWait"},{"epoch",2},{"revision",2}}));
      QTRY_COMPARE_WITH_TIMEOUT(v.desktopState(), "waiting", 4000);
      const int initialSeconds = v.desktopSeconds();
      QVERIFY(initialSeconds > 110 && initialSeconds <= 120);
      const auto originalDeadline = v.desktopPause->grant.deadline.deadline();
      QTRY_VERIFY_WITH_TIMEOUT(v.desktopSeconds() < initialSeconds, 3500);
      QVERIFY(v.connected() && v.paused() && v.agents.empty() && !v.rights &&
              v.sources.isEmpty() && v.canResumeDesktop());
      QVERIFY(!v.send({{"action","text"},{"text",""}}));
      v.resumeDesktop(); // Not ready, no message.
      QVERIFY(sendTransition({{"type","access"},{"epoch",2},{"revision",3},
                              {"paused",false},{"rights",int(zeph::standard)}}));
      QVERIFY(sendTransition({{"type","desktopReady"},{"epoch",2},{"revision",4},
                              {"ticket",token}}));
      QTRY_COMPARE_WITH_TIMEOUT(v.desktopState(), "ready", 4000);
      QVERIFY(v.desktopSeconds() > 0 && v.desktopSeconds() < initialSeconds);
      QCOMPARE(v.desktopPause->grant.deadline.deadline(), originalDeadline);
      QVERIFY(!v.rights && !v.send({{"action","launch"}}));
      for (auto field : {"trusted", "trustSince", "trustDays", "trustScope",
                         "publicKey", "keyHint"}) {
        auto changed = saved;
        changed.remove(field);
        v.settings.setValue(record, changed);
        QVERIFY(!v.canResumeDesktop());
      }
      v.settings.setValue(record, saved);
      QVERIFY(v.canResumeDesktop());
      v.resumeDesktop();
      v.resumeDesktop();
      QCOMPARE(v.desktopState(), "resuming");
      QCOMPARE(v.desktopSeconds(), 0);
      QTRY_VERIFY_WITH_TIMEOUT((poll(), control.last()["action"] == "desktopResume"), 4000);
      const QJsonObject expected{{"action","desktopResume"},{"epoch",2},{"ticket",token}};
      QCOMPARE(control.last(), expected);
      packet["epoch"] = 3;
      packet["revision"] = 5;
      packet["inputVersion"] = 4;
      packet["desktopReturn"] = token;
      packet["trustScope"] = int(v.trustScope);
      packet["trustDays"] = v.trustDays;
      for (auto field : {"manual", "viewOnly", "background", "transferView",
                         "preview", "layout"})
        packet[field] = false;
      packet["paused"] = packet["linkPaused"] = true;
      QVERIFY(v.validDesktopReturn(packet));
      QVERIFY(sendTransition(packet));
      QTRY_VERIFY_WITH_TIMEOUT(v.desktopState().isEmpty(), 4000);
      QCOMPARE(v.desktopSeconds(), 0);
      QVERIFY(v.connected() && v.paused() && v.reselectAfterLink);
      QCOMPARE(v.peerKey, signedKey);
      QCOMPARE(v.rights, 7u);
      QVERIFY(sendTransition({{"type","access"},{"epoch",3},{"revision",6},
                              {"rights",7},{"inputVersion",5},{"paused",false}}));
      QTRY_VERIFY_WITH_TIMEOUT(!v.paused(), 4000);
      QVERIFY(v.reselectAfterLink && v.startup().contains("desktopRestored"));
      poll();
      QCOMPARE(std::count(control.begin(), control.end(), expected), 1);
      for (auto &command : control)
        QVERIFY(command == expected || command["action"] == "confirm" ||
                (command["epoch"] == 1 && command["action"] == "mode"));
      QVERIFY(!v.beginReconnect("ICE disconnected"));
      v.setPreference("recoverLink", true);
      QVERIFY(!v.beginReconnect("peer closed"));
      v.hostPaused = true;
      QVERIFY(!v.beginReconnect("ICE disconnected"));
      v.hostPaused = false;
      QVERIFY(v.beginReconnect("ICE disconnected"));
      QVERIFY(v.recovery && v.busy() && v.opening() && !v.peer);
      QCOMPARE(v.recovery->view, "desktop");
      QVERIFY(v.sameGrant(*v.recovery));
      for (auto field : {"trusted", "trustSince", "trustDays", "trustScope",
                         "publicKey", "keyHint"}) {
        auto changed = saved;
        changed.remove(field);
        v.settings.setValue(record, changed);
        QVERIFY(!v.sameGrant(*v.recovery));
      }
      auto expired = saved;
      expired["trustSince"] = zeph::utcSeconds() - 86400LL * 40;
      v.settings.setValue(record, expired);
      v.recovery->delay = QDeadlineTimer(0);
      v.reconnectTick();
      QVERIFY(!v.recovery && !v.peer && !v.busy() && !v.opening());
      v.settings.setValue(record, saved);
    }
    v.disconnectHost();
    QVERIFY(!v.connected() && !v.checkCodes() && !v.trusted() &&
            v.agents.empty());
  }
  Viewer v(&profile);
  QCOMPARE(v.devices().size(), 2);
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
  for (int days : {-1, 7, 30, 90}) {
    trust["trustDays"] = days;
    QVERIFY(Viewer::activeTrust(trust, 50));
    QVERIFY(Viewer::activeTrust(trust, 50 + 86400LL * 90) == (days == -1));
  }
  trust["trustDays"] = 0;
  QVERIFY(!Viewer::activeTrust(trust, 50));
  trust["trustDays"] = 30;
  trust["trustScope"] = unsigned(zeph::standard | zeph::Inspect);
  QVERIFY(!Viewer::activeTrust(trust, 50));
  zeph::DeviceKey known, other;
  v.peerKey = QString::fromStdString(known.publicId());
  const auto id = v.deviceKey();
  v.settings.setValue("devices/" + id, QVariantMap{
      {"key", id}, {"publicKey", v.peerKey}, {"listen", true},
      {"endpoint", "listen@192.168.88.3:48730"}, {"name", "Office PC"}});
  v.peerKey.clear();
  auto signal = [](const zeph::DeviceKey &key, QHostAddress from, qint64 when) {
    auto p = zeph::lan::presence(key, from.toIPv4Address(), 48730, when);
    return QByteArray(reinterpret_cast<const char *>(p.data()), p.size());
  };
  const auto beacon = signal(known, sender, 2900);
  const auto changed = QHostAddress("192.168.88.24");
  QVERIFY(!v.devices().first().toMap()["direct"].toBool());
  QVERIFY(!v.recordPresence(signal(other, sender, 2900), sender, {local}, 2900));
  QVERIFY(!v.recordPresence(beacon, sender, {local}, 3021));
  QVERIFY(!v.recordPresence(beacon, changed, {local}, 2900));
  QVERIFY(!v.recordPresence(beacon + "!", sender, {local}, 2900));
  QVERIFY(v.recordPresence(beacon, sender, {local}, 2900));
  QCOMPARE(v.liveEndpoint(id), QString("192.168.88.118:48730"));
  const auto card = v.devices().first().toMap();
  QVERIFY(card["direct"].toBool() && card["online"].toBool());
  QVERIFY(!card["trusted"].toBool());
  for (auto field : {"publicKey", "endpoint", "hostEndpoint", "keyHint", "trustScope"})
    QVERIFY(!card.contains(field));
  QVERIFY(v.recordPresence(signal(known, changed, 2901), changed, {local}, 2901));
  QVERIFY(!v.recordPresence(beacon, sender, {local}, 2901));
  QCOMPARE(v.liveEndpoint(id), QString("192.168.88.24:48730"));
  v.presence[id].expires = QDeadlineTimer(0);
  QVERIFY(v.liveEndpoint(id).isEmpty());
  QVERIFY(!v.recordPresence(signal(known, changed, 2901), changed, {local}, 2901));
  v.forget(id);
  QVERIFY(v.presence.empty());
  QVERIFY(!v.recordPresence(signal(known, changed, 2902), changed, {local}, 2902));
  // The user's running viewer owns the public discovery port. Exercise
  // both exclusive binding and release on one ephemeral port instead.
  QVERIFY(v.canBrowseLan());
  v.openDiscovery(true, 0);
  QVERIFY(v.finding());
  const auto port = v.discovery->localPort();
  QVERIFY(port);
  Viewer otherViewer;
  otherViewer.openDiscovery(true, port);
  QVERIFY(!otherViewer.finding());
  QCOMPARE(otherViewer.note, QString("附近设备搜索正被占用"));
  v.findHosts(false);
  QVERIFY(!v.finding() && v.nearby().isEmpty());
  otherViewer.openDiscovery(true, port);
  QVERIFY(otherViewer.finding() && otherViewer.note.isEmpty());
  otherViewer.findHosts(false);
}

void ViewerTests::savedAccess() {
  using namespace zeph;
  DeviceKey key;
  const auto expected = QString::fromStdString(key.publicId());
  constexpr auto alias = "{01020304-0000-0000-0000-000000000005}";
  QTcpServer unused;
  QVERIFY(unused.listen(QHostAddress::LocalHost));
  QString address = QString("127.0.0.1:%1").arg(unused.serverPort());
  unused.close();
  Viewer v;
  v.setPreference("lanKey", true);
  QString id;
  QString pinned;
  qint64 originalSince = 0;
  const auto scope = standard | ClipText;
  for (int step = 0; step <= 11; ++step) {
    const bool fresh = step == 6 || step == 7;
    if (step == 10) {
      auto old = v.settings.value("devices/" + id).toMap();
      old.remove("trustScope");
      v.settings.setValue("devices/" + id, old);
    }
    Peer host(true, address.toStdString(), key);
    const bool watch = step == 1 || step == 2;
    QJsonObject confirm;
    auto poll = [&] {
      for (auto &e : host.poll())
        if (e.kind == Event::Control)
          confirm = QJsonDocument::fromJson(QByteArray::fromStdString(e.text)).object();
    };
    v.loadConnection(address, step ? expected : QString{}, watch, "standard", fresh);
    QVERIFY(v.peer);
    if (!step || fresh) {
      QVERIFY(QTest::qWaitFor([&] { poll(); return v.checkCodes(); }, 8000));
      v.confirmPeer();
    }
    QVERIFY(QTest::qWaitFor([&] { poll(); return !confirm.isEmpty(); }, 8000));
    QCOMPARE(confirm["action"].toString(), QString("confirm"));
    QCOMPARE(confirm["quick"].toBool(), step != 0 && !fresh);
    QCOMPARE(confirm["retain"].toBool(), fresh);
    QCOMPARE(confirm["viewOnly"].toBool(), watch);
    QCOMPARE(confirm["version"].toInt(), watch ? 3 : 2);
    QCOMPARE(confirm["view"].toString(), QString("standard"));
    if (step == 11) {
      QVERIFY(host.send(R"({"type":"pairRequired"})"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 4000);
      QVERIFY(!v.devices().first().toMap()["trusted"].toBool());
      QVERIFY(v.status().contains("重新核对"));
      break;
    }
    const auto bits = step == 1 || step == 10 ? viewingRights :
                      step == 3 || fresh ? scope | Inspect : scope;
    const auto reported = step == 5 || step == 7 ? scope | Audio :
                          step == 10 ? viewingRights : scope;
    QJsonObject reset{{"type", "reset"}, {"epoch", 1}, {"revision", 1},
                      {"device", alias}, {"mode", "fusion"}, {"rights", int(bits)},
                      {"remembered", true}, {"quickEntry", step != 0 && !fresh},
                      {"retained", fresh || step == 8},
                      {"viewOnly", watch}, {"trustDays", step == 4 ? -1 : 7},
                      {"trustScope", int(reported)},
                      {"hostEndpoint", "127.0.0.1:5347"}};
    if (!step) {
      auto unsolicited = reset;
      unsolicited["trustScope"] = int(scope | Audio);
      QVERIFY(!v.bindDevice(unsolicited));
      QVERIFY(!v.remembered && v.pairAlias.isEmpty());
    }
    QVERIFY(host.send(QJsonDocument(reset).toJson(QJsonDocument::Compact).toStdString()));
    if ((step >= 2 && step <= 5) || step == 7 || step == 8) {
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 4000);
      QVERIFY(!v.connected() && !v.trusted());
      continue;
    }
    QTRY_VERIFY_WITH_TIMEOUT(v.connected(), 4000);
    QVERIFY(v.isFusion && v.trusted() && v.trustDays == 7);
    QVERIFY(v.hostAddress.isEmpty());
    if (!step) {
      id = v.deviceKey();
      v.catalogItem({{"app", "fixture-handler"}, {"title", "Test editor"},
                     {"launchable", true}});
      pinned = v.createShortcut("fixture-handler");
      QVERIFY(!pinned.isEmpty());
      QTRY_VERIFY_WITH_TIMEOUT(v.validShortcut(pinned), 6000);
      originalSince = v.trustSince - 120;
      auto old = v.settings.value("devices/" + id).toMap();
      old["trustSince"] = originalSince;
      v.settings.setValue("devices/" + id, old);
    } else {
      QCOMPARE(v.deviceKey(), id);
      QCOMPARE(v.trustSince, originalSince);
      QCOMPARE(v.trustScope, reported);
      QCOMPARE(v.rights, bits);
    }
    if (watch) {
      v.applyAccess({{"rights", int(knownRights)}, {"fileVersion", 6},
                     {"writeback", true}, {"openDocuments", true}});
      QCOMPARE(v.rights, viewingRights);
      QVERIFY(!v.documentCenter.supportsOpen);
    }
    QCOMPARE(v.devices().first().toMap()["days"].toInt(), 7);
    if (step == 1) {
      const auto saved = v.settings.value("devices/" + id);
      QVERIFY(host.finish(R"({"type":"desktopUnavailable"})"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 4000);
      QVERIFY(!v.connected() && !v.confirmedPair && !v.rights && !v.epoch);
      QVERIFY(v.status().contains("本机确认"));
      QVERIFY(v.startup().contains("desktopUnavailable"));
      QVERIFY(v.diagnostics().contains("desktopUnavailable"));
      QCOMPARE(v.settings.value("devices/" + id), saved);
      continue;
    }
    if (step == 9) {
      const auto record = "devices/" + id;
      const auto before = v.settings.value(record).toMap();
      QVERIFY(host.finish(R"({"type":"trustInvalid"})"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 4000);
      QVERIFY(!v.trusted() && v.status().contains("授权已撤销"));
      QVERIFY(!v.devices().first().toMap()["saved"].toBool());
      const auto after = v.settings.value(record).toMap();
      QCOMPARE(after["name"], before["name"]);
      QCOMPARE(after["publicKey"], before["publicKey"]);
      QVERIFY(!after.contains("keyHint") && !after.contains("trustScope") &&
              !after.contains("trustDays") && !after.contains("trustSince"));
      v.settings.setValue(record, before); // continue with the legacy grant
    }
    v.disconnectHost();
    QVERIFY(!v.watchOnly && !v.quickPair && v.requestedView.isEmpty());
    v.connectDevice(id, false, "standard");
    QVERIFY(!v.busy()); // A history entry cannot initiate a loopback dial.
    if (!step) {
      auto &docs = v.documentCenter;
      const auto marker = v.shortcutFile(pinned);
      const auto local = QUrl::fromLocalFile(v.bundles.filePath("unknown.txt"));
      QVERIFY(!v.requestShortcut(marker, {QUrl("https://example.invalid")}));
      QCOMPARE(docs.offer().value("error").toString(), "unsafe");
      docs.dismiss();
      QVERIFY(v.requestShortcut(marker, {local}));
      const auto ticket = docs.offer().value("connectToken").toString();
      QVERIFY(!ticket.isEmpty() && !docs.offer().contains("token"));
      QVERIFY(!v.busy() && !docs.requestingFiles() && docs.items().isEmpty());
      QVERIFY(!docs.connectForReview("stale"));
      QVERIFY(!docs.accept(ticket, "copy", {}, false, false));
      docs.dismiss();
      QVERIFY(!docs.connectForReview(ticket));
      QVERIFY(v.requestShortcut(marker, {local}));
      QVERIFY(!docs.connectForReview(docs.offer().value("connectToken").toString()));
      QVERIFY(!v.busy() && !docs.requestingFiles() && docs.items().isEmpty());
      QCOMPARE(docs.offer().value("error").toString(), "offline");
      docs.dismiss();
      QVERIFY(v.requestShortcut(marker, {local}));
      const auto removed = docs.offer().value("connectToken").toString();
      QVERIFY(v.removeShortcut(pinned));
      QVERIFY(!docs.connectForReview(removed));
      QCOMPARE(docs.offer().value("error").toString(), "shortcut");
      docs.dismiss();
    }
  }
}
