#pragma once
#include "DesktopMarker.h"
#include "ScrollMarker.h"
#include <chrono>

namespace {
// Observe two distinct reports for the selected sender after the final
// wheel receipt. A different track or a refresh of the same UI data does
// not establish a new interval. Only compare ticks from the same host.
struct SenderTailReports {
  qint64 track;
  qint64 tick{-1};
  int reports{};
  void begin(qint64 last) {
    if (tick < 0)
      tick = last;
  }
  void observe(qint64 current, qint64 at) {
    if (tick >= 0 && track == current && at > tick) {
      tick = at;
      ++reports;
    }
  }
  bool complete() const { return reports >= 2; }
};

// send() checks the receipt's timestamp before the next Qt poll can set
// suspended. The diagnostic must notice this interval too. Never resubmit
// the operation that exposed it or turn a failed segment into a passing one.
bool inputGap(const zeph::ViewerPulse &pulse, uint64_t now, bool linkPaused) {
  return linkPaused || pulse.overdue(now);
}
} // namespace

void ViewerTests::interruptedReceipt() {
  zeph::ViewerPulse pulse;
  pulse.observe(1000, 1, 0, 1500);
  pulse.observe(1300, 2, 1, 1500);
  QVERIFY(!inputGap(pulse, 2499, false));
  QVERIFY(inputGap(pulse, 2500, false));
  QVERIFY(!pulse.waiting() && !pulse.stats().timeouts);
  pulse.poll(2501);
  pulse.observe(4300, 3, 2, 1500);
  QVERIFY(inputGap(pulse, 4300, false));
  pulse.observe(4600, 4, 3, 1500);
  QVERIFY(!inputGap(pulse, 4600, false));
  QVERIFY(inputGap(pulse, 4600, true));
  QCOMPARE(pulse.stats().recovered, 1ull);
}

void ViewerTests::senderTailReports() {
  SenderTailReports tail{5};
  tail.observe(5, 1000);
  QCOMPARE(tail.reports, 0);
  tail.begin(1000);
  tail.observe(5, 1000);
  tail.observe(3, 2000);
  tail.observe(5, 2000);
  tail.observe(5, 2000);
  tail.observe(5, 1200);
  QCOMPARE(tail.reports, 1);
  QVERIFY(!tail.complete());
  tail.begin(1000);
  tail.observe(5, 2000);
  QVERIFY(!tail.complete());
  tail.observe(5, 3000);
  QVERIFY(tail.complete());
}

void ViewerTests::scrollSampleTags() {
  zeph::Frame f;
  f.width = 640;
  f.height = 360;
  f.bgra.resize(4 * f.width * f.height);
  auto paint = [&](int code) {
    for (int bit = 0; bit < 10; ++bit)
      for (int row = 0; row < 2; ++row)
        for (int y = 135 + 90 * row - 2; y <= 135 + 90 * row + 2; ++y)
          for (int x = 320 + 20 * bit - 2; x <= 320 + 20 * bit + 2; ++x)
            std::fill_n(f.bgra.data() + 4 * (y * f.width + x), 3,
                        ((code >> bit) & 1) != row ? 71 : 181);
  };
  for (int n = 0; n < 1024; ++n) {
    paint(n);
    QCOMPARE(scrollMarker::read(f), n >= 256 && n < 512 ? n : scrollMarker::header);
  }
  paint(256);
  auto *center = f.bgra.data() + 4 * (135 * f.width + 320);
  center[1] = 180;
  QCOMPARE(scrollMarker::read(f), scrollMarker::mixed);
  QVERIFY(scrollMarker::nearbyAgrees(f));
  std::fill_n(center, 3, 71);
  QCOMPARE(scrollMarker::read(f), scrollMarker::mismatch);
  center[4 * (2 * f.width + 2)] = 72;
  QVERIFY(!scrollMarker::nearbyAgrees(f));
  paint(257);
  center[0] = 72;
  QCOMPARE(scrollMarker::read(f), scrollMarker::mixed);
  f.bgra.pop_back();
  QCOMPARE(scrollMarker::read(f), scrollMarker::invalid);
  QVERIFY(!scrollMarker::nearbyAgrees(f));
  scrollMarker::Counts sample;
  for (int code : {scrollMarker::mixed, scrollMarker::mismatch, 257,
                   scrollMarker::header, 257, scrollMarker::invalid, 0})
    sample.observe(code, code == scrollMarker::mixed);
  QCOMPARE(sample.longest, 2);
  QCOMPARE(sample.invalidSize + sample.intermediate + sample.inverse + sample.prefix + sample.other, 5);
  QCOMPARE(sample.nearby, 1);
}

// Both direct and signed account trials exercise the same ordinary-desktop
// contract. The operator handles any system dialog outside this connection.
void ViewerTests::checkDesktopReturn(Viewer &v, int index, const QString &view,
                                     const QString &token, const QMap<qint64, int> &paints,
                                     const QMap<quint64, QJsonObject> &acks) {
  const auto since = v.trustSince;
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
  QVERIFY(v.desktopWaitOffered && v.isFusion == (view == "standard"));
  QTRY_VERIFY_WITH_TIMEOUT(!v.suspended && displayed(), 8000);
  const auto oldEpoch = v.epoch;
  const auto oldInput = v.inputVersion;
  const auto previousTracks = paints.keys();
  auto *const original = v.peer.get();
  const auto identity = v.peerKey;
  qInfo() << "desk-await" << index << view << "epoch" << oldEpoch;
  QVERIFY(QTest::qWaitFor([&] { return v.desktopPause || !v.connected(); }, 180000));
  QVERIFY2(v.desktopPause && v.connected(), qPrintable(v.status()));
  QVERIFY(!v.rights && !v.inputVersion && v.epoch > oldEpoch &&
          v.agents.empty() && v.sources.isEmpty() && v.paused() &&
          v.broker.clients().isEmpty() && !v.send({{"action","text"},{"text",""}}));
  const int pausedSeconds = v.desktopSeconds();
  QVERIFY(pausedSeconds > 0 && pausedSeconds <= 120);
  qInfo() << "desk-parked" << index << v.epoch;
  QVERIFY(QTest::qWaitFor([&] {
    return !v.connected() || v.desktopState() == "ready";
  }, 122000));
  QVERIFY2(v.connected() && v.canResumeDesktop(), qPrintable(v.status()));
  QVERIFY(v.desktopSeconds() > 0 && v.desktopSeconds() <= pausedSeconds);
  const auto holdEpoch = v.epoch;
  QElapsedTimer recovery;
  recovery.start();
  v.resumeDesktop();
  QCOMPARE(v.desktopState(), "resuming");
  QCOMPARE(v.desktopSeconds(), 0);
  QVERIFY(QTest::qWaitFor([&] {
    return !v.connected() || (!v.desktopPause && !v.suspended && displayed());
  }, 20000));
  QVERIFY2(v.connected() && v.trusted() && v.peer.get() == original &&
           v.epoch > holdEpoch && v.inputVersion > oldInput &&
           v.trustSince == since && v.peerKey == identity && v.quickPair &&
           v.isFusion == (view == "standard") && v.rights == zeph::standard &&
           v.reselectAfterLink && v.reselectAfterDesktop, qPrintable(v.status()));
  qInfo() << "desk-resumed" << index << "new-layer-ms" << recovery.elapsed()
          << "versions" << oldInput << v.inputVersion << "route" << v.routeKind();
  if (!token.isEmpty()) {
    auto find = [&]() -> QJsonObject {
      QJsonObject target;
      for (const auto &row : std::as_const(v.sources)) {
        const auto track = row["track"].toInteger();
        if (!ready(row) || previousTracks.contains(track) || paints.value(track, -1) < 0)
          continue;
        if (v.isFusion) {
          if (row["title"].toString() != "Zephpane QA " + token ||
              !row["app"].toString().endsWith("\\desktop_probe.exe", Qt::CaseInsensitive))
            continue;
        } else if (!row["app"].toString().isEmpty() || v.sources.size() != 1) {
          continue;
        }
        if (!target.isEmpty())
          return {};
        target = row;
      }
      return target;
    };
    QTRY_VERIFY_WITH_TIMEOUT(!find().isEmpty() && !v.suspended, 30000);
    const auto row = find();
    const auto track = row["track"].toInteger();
    const auto version = v.inputVersion;
    const auto paint = paints.value(track, -1);
    const auto rejected = post(row, "text", {{"text", ""}});
    QVERIFY(rejected);
    QTRY_VERIFY_WITH_TIMEOUT(acks.contains(rejected), 3500);
    QVERIFY(!acks[rejected]["ok"].toBool() &&
            acks[rejected]["reason"] == "select-after-return" &&
            v.reselectAfterDesktop && v.inputVersion == version);
    const auto current = [&] {
      auto now = find();
      return v.connected() && v.trusted() && !v.suspended &&
             v.inputVersion == version && now["id"] == row["id"] &&
             now["track"] == row["track"] && now["geometry"] == row["geometry"] &&
             paints.value(track, -1) == paint;
    };
    QVERIFY(current());
    quint64 select{}, response{};
    QElapsedTimer click;
    click.start();
    if (v.isFusion) {
      v.selectEntry({{"id", row["id"].toInt()}, {"app", row["app"].toString()}});
      select = v.activationOp;
      QVERIFY(select);
      QTRY_VERIFY_WITH_TIMEOUT(acks.contains(select), 3500);
      QVERIFY(acks[select]["ok"].toBool() && acks[select]["target"] == row["id"] &&
              current() && !v.reselectAfterDesktop);
      response = post(row, "text", {{"text", "L;"}});
    } else {
      // Never type into a desktop. Only the numbered marker is clicked.
      const QJsonObject point{{"x", deskMarker::x}, {"y", deskMarker::y}};
      select = post(row, "down", point);
      response = post(row, "up", point);
    }
    QVERIFY(select > rejected && response > select);
    QTRY_VERIFY_WITH_TIMEOUT(acks.contains(response) &&
                                 paints.value(track, -1) == 1 - paint, 4500);
    QVERIFY(acks[select]["ok"].toBool() && acks[response]["ok"].toBool() &&
            !v.reselectAfterDesktop && !v.reselectAfterLink && !v.suspended &&
            v.inputVersion == version && find()["track"] == row["track"]);
    qInfo() << "desk-feedback" << index << "blocked" << rejected << "selected"
            << select << "feedback" << response << "layer-ms" << click.elapsed()
            << "track" << track << "paint" << paint << 1 - paint;
  }
  QTest::qWait(500);
}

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
  const bool singleUse = qEnvironmentVariable("ZP_TEST_PAIR_ONCE") == "1";
  if (qEnvironmentVariableIsSet("ZP_TEST_PAIR_AFTER_GAP"))
    QVERIFY(qEnvironmentVariable("ZP_TEST_PAIR_AFTER_GAP") == "1" &&
            qEnvironmentVariableIsSet("ZP_TEST_PAIR_PASSIVE_SECONDS"));
  if (qEnvironmentVariableIsSet("ZP_TEST_PAIR_AFTER_GAP_KEYS"))
    QVERIFY(qEnvironmentVariable("ZP_TEST_PAIR_AFTER_GAP_KEYS") == "1" &&
            qEnvironmentVariable("ZP_TEST_PAIR_AFTER_GAP") == "1");
  if (qEnvironmentVariableIsSet("ZP_TEST_PAIR_PASSIVE_SECONDS")) {
    const int seconds = qEnvironmentVariableIntValue("ZP_TEST_PAIR_PASSIVE_SECONDS");
    QVERIFY(singleUse && seconds >= 10 && seconds <= 1800 &&
            qEnvironmentVariable("ZP_TEST_PAIR_ROUNDS") == "0" &&
            qEnvironmentVariable("ZP_TEST_PAIR_PROFILES", "balanced") == "balanced" &&
            qEnvironmentVariableIsEmpty("ZP_TEST_PAIR_OBSERVE_SECONDS") &&
            qEnvironmentVariableIsEmpty("ZP_TEST_PAIR_SWITCHES"));
  }
  if (singleUse) {
    QVERIFY(compare && !rounds && qEnvironmentVariableIsEmpty("ZP_TEST_PAIR_RESTART") &&
            !qEnvironmentVariableIntValue("ZP_TEST_PAIR_RESELECT") &&
            !qEnvironmentVariableIntValue("ZP_TEST_OBSERVE_BLUR") &&
            !qEnvironmentVariableIntValue("ZP_TEST_OBSERVE_STALL") &&
            !qEnvironmentVariableIntValue("ZP_TEST_PAIR_IDLE_SECONDS") &&
            !qEnvironmentVariableIntValue("ZP_TEST_PAIR_STALL") &&
            qEnvironmentVariableIsEmpty("ZP_TEST_DESKTOP_WAIT"));
  }
  const auto codec = qEnvironmentVariable("ZP_TEST_VIDEO", "auto");
  QVERIFY(codec == "auto" || codec == "avc" || codec == "vp8");
  QVERIFY(rounds >= 0 && rounds <= 100);
  QVERIFY(!compare || QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  Viewer v;
  v.setPreference("lanKey", !singleUse);
  if (singleUse)
    v.setPreference("rememberDevices", false);
  v.setPreference("codec", codec);
  QMap<quint64, QJsonObject> acks;
  QMap<qint64, int> paints;
  const auto joinReceipts = connect(&v, &Viewer::operationFinished, this, [&](const QJsonObject &ack) {
    acks[ack["op"].toInteger()] = ack;
  });
  v.layerProbe = [&](qint64 track, int state) { paints[track] = state; };
  auto cleanup = qScopeGuard([&] {
    v.dispatchProbe = {};
    v.layerProbe = {};
    v.frameMarker = {};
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
  if (qEnvironmentVariableIsSet("ZP_TEST_PAIR_CODE")) {
    QVERIFY(singleUse && qEnvironmentVariable("ZP_TEST_PAIR_CODE") == "1" &&
            qEnvironmentVariableIntValue("ZP_TEST_MEMORY_BOARD") == 1 &&
            address.count(':') == 1 && address.endsWith(":48730") &&
            QHostAddress(address.section(':', 0, 0)).isPrivateUse());
    v.loadConnection(address, {}, false, "standard", false, true);
    QVERIFY2(v.busy(), qPrintable(v.status()));
    qInfo("PAIR nearby one-time code");
    enterNearbyCode(v);
    if (QTest::currentTestFailed())
      return;
  } else {
    // Keep the manual path for legacy consent and short-lived grants.
    v.loadConnection(address, {}, false, "standard");
    QVERIFY2(v.busy(), qPrintable(v.status()));
    QVERIFY(QTest::qWaitFor([&] { return v.checkCodes() || !v.busy(); }, 90000));
    QVERIFY2(v.checkCodes(), qPrintable(v.status()));
    qInfo().noquote() << "PAIR" << v.comparison;
    v.confirmPeer();
    QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.busy(); }, 97000));
    QVERIFY2(v.connected(), qPrintable(v.status()));
  }
  if (singleUse) {
    QCOMPARE(v.rights, zeph::standard);
    QCOMPARE(v.routeKind(), QString("host/udp"));
    QVERIFY(!v.trusted() && !v.quickPair && v.isFusion && !v.persistentKey &&
            !v.desktopWaitOffered && v.devices().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(displayed(), 20000);
    qInfo() << "lan-single-use approved";
    disconnect(joinReceipts);
    compareOffice(v, token, rounds, paints, true);
    if (QTest::currentTestFailed())
      return;
    QVERIFY(!v.trusted() && !v.trustSince && !v.trustDays && !v.trustScope &&
            v.connected() && v.devices().isEmpty());
    v.disconnectHost();
    QVERIFY(!v.busy() && !v.rights && !v.peer && v.devices().isEmpty());
    qInfo() << "lan-single-use closed";
    return;
  }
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
  // Opt-in operator test. A second client on Windows handles the system
  // prompt. This fixture only requests a return after Windows has already
  // announced the ordinary desktop. No privileged action is requested.
  const auto holds = qEnvironmentVariable("ZP_TEST_DESKTOP_WAIT");
  if (!holds.isEmpty()) {
    const bool feedback = qEnvironmentVariableIntValue("ZP_TEST_DESKTOP_FEEDBACK") == 1;
    if (feedback) {
      QVERIFY(QRegularExpression("^[a-f0-9]{6}$").match(token).hasMatch());
      QVERIFY(deskMarker::usable(token.toUInt(nullptr, 16)));
      qInfo() << "return-sample" << token.toUInt(nullptr, 16);
      v.frameMarker = [sample = token.toUInt(nullptr, 16)](const zeph::Frame &f) {
        return deskMarker::read(f, sample);
      };
    }
    const auto views = holds.split(',');
    QVERIFY(views.size() <= 8);
    for (qsizetype index = 0; index < views.size(); ++index) {
      const auto view = views.at(index);
      QVERIFY(view == "standard" || view == "desktop");
      QVERIFY2(join(int(index) + 1, false, view), qPrintable(v.status()));
      checkDesktopReturn(v, int(index), view, feedback ? token : QString{}, paints, acks);
      if (QTest::currentTestFailed())
        return;
    }
    return;
  }
  // The operator triggers a real desktop transition and dismisses it on
  // Windows. Do not try to reconnect until the operator signals that the
  // ordinary desktop is back. No input or elevation is generated here.
  const auto transitions = qEnvironmentVariable("ZP_TEST_DESKTOP_SWITCH");
  if (!transitions.isEmpty()) {
    QDir dir(transitions);
    QVERIFY(dir.exists() && dir.isAbsolute());
    // A saved office grant never includes moving applications. The HD
    // variant runs in livePreparation/layout-return with one-off consent.
    const QStringList views{"standard", "desktop"};
    for (int index = 0; index < views.size(); ++index) {
      // Fresh consent and a saved view-only session must both close. The
      // separate DESKTOP_WAIT case covers a saved interactive connection.
      if (index)
        QVERIFY2(join(index, true, views[index]), qPrintable(v.status()));
      QVERIFY(!v.desktopWaitOffered);
      const auto resume = dir.filePath(QString("resume-%1").arg(index));
      QVERIFY(!QFile::exists(resume));
      qInfo() << "await-desktop-switch" << index << views[index];
      QTRY_VERIFY_WITH_TIMEOUT(!v.busy(), 150000);
      QVERIFY2(v.status().contains("本机确认"), qPrintable(v.status()));
      QVERIFY(!v.peer && !v.rights && !v.epoch && !v.confirmedPair &&
              v.sources.isEmpty() && v.broker.clients().isEmpty());
      QVERIFY(v.devices().first().toMap()["trusted"].toBool());
      qInfo() << "desktop-switch-closed" << index;
      QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(resume), 150000);
    }
    QVERIFY2(join(views.size(), false, "standard"), qPrintable(v.status()));
    QVERIFY(v.trustSince == since && v.trusted() && v.quickPair);
    qInfo() << "desktop-switch-recovered" << views.size();
    return;
  }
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
  disconnect(joinReceipts); // compareOffice maintains its own receipt window.
  compareOffice(v, token, rounds, paints);
  if (QTest::currentTestFailed())
    return;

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

// Reuse the same marker, input path, geometry checks and workload for a
// locally paired host and for a verified self-hosted account connection.
void ViewerTests::compareOffice(Viewer &v, const QString &token, int rounds,
                                QMap<qint64, int> &paints, bool singleUse) {
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  auto validGrant = [&] {
    if (!v.connected() || v.watchOnly || v.rights != zeph::standard)
      return false;
    if (!singleUse)
      return v.trusted();
    return !rounds && !v.persistentKey && !v.trusted() &&
           !v.quickPair && !v.trustSince && !v.trustScope && !v.trustDays;
  };
  QVERIFY(validGrant() && v.isFusion);
  const auto title = "Zephpane QA " + token;
  const auto since = v.trustSince;
  QMap<quint64, QJsonObject> acks;
  QObject lifetime;
  connect(&v, &Viewer::operationFinished, &lifetime, [&](const QJsonObject &ack) {
    acks[ack["op"].toInteger()] = ack;
  });
  auto cleanup = qScopeGuard([&] {
    v.dispatchProbe = {};
    v.frameMarker = {};
    v.layerProbe = {};
  });
  auto ready = [&](const QJsonObject &row) {
    auto it = v.agents.find(row["app"].toString());
    return !row.isEmpty() && it != v.agents.end() &&
           it->second->displayed.contains(row["track"].toInteger());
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
  if (qEnvironmentVariableIntValue("ZP_TEST_PAIR_STALL") == 1) {
    // Block only this test's UI thread, not the network, the user's system
    // or Windows. A stale operation must not be queued before the next poll.
    QTRY_VERIFY_WITH_TIMEOUT(v.viewerPulse.enabled() && !v.suspended, 6000);
    const auto before = v.viewerPulse.stats();
    const auto version = v.inputVersion;
    const auto target = find();
    QVERIFY(!target.isEmpty() && path == "host/udp");
    QElapsedTimer pause;
    pause.start();
    QThread::msleep(1900);
    QVERIFY(!post(target, "text", {{"text", ""}}));
    const auto t = pause.elapsed();
    QTRY_VERIFY_WITH_TIMEOUT(v.viewerPulse.stats().recovered > before.recovered &&
                             !v.suspended && v.inputVersion > version, 9000);
    QVERIFY(v.connected() && v.quickPair && v.viewerPulse.stats().timeouts > before.timeouts);
    QCOMPARE(find()["id"], target["id"]);
    QVERIFY(v.reselectAfterLink);
    qInfo() << "heartbeat-recovery" << "hold-ms" << t << "return-ms"
            << pause.elapsed() - t << "generations" << version << v.inputVersion
            << "stale-input-blocked" << true;
  }
  const auto width = find()["width"].toInt(), height = find()["height"].toInt();
  const int switches = qEnvironmentVariableIntValue("ZP_TEST_PAIR_SWITCHES");
  QVERIFY(switches >= 0 && switches <= 100 && switches % 2 == 0);
  for (int i = 0; i < switches; ++i) {
    const bool toFusion = !v.isFusion;
    const auto before = v.epoch;
    QElapsedTimer switching;
    switching.start();
    v.switchMode();
    QTRY_VERIFY_WITH_TIMEOUT(v.isFusion == toFusion && v.epoch > before &&
                                 ready(probe()), 16000);
    const auto target = probe();
    QCOMPARE(v.routeKind(), path);
    QCOMPARE(target["display"].toString(), display);
    QCOMPARE(target["width"].toInt(), width);
    QCOMPARE(target["height"].toInt(), height);
    QVERIFY(validGrant());
    if (toFusion) {
      QCOMPARE(target["app"].toString(), app);
      QCOMPARE(target["title"].toString(), title);
    } else {
      QVERIFY(target["app"].toString().isEmpty());
    }
    qInfo() << "view-switch" << i + 1 << (toFusion ? "fusion" : "desktop")
            << "epoch" << v.epoch << "first-layer-ms" << switching.elapsed();
  }
  const int idleSeconds = qEnvironmentVariable("ZP_TEST_PAIR_IDLE_SECONDS", "0").toInt();
  QVERIFY(idleSeconds >= 0 && idleSeconds <= 480);
  const int count = qEnvironmentVariable("ZP_TEST_PAIR_SAMPLES", "50").toInt();
  QVERIFY(count >= 10 && count <= 300);
  const auto profiles = qEnvironmentVariable("ZP_TEST_PAIR_PROFILES", "balanced")
                            .split(',', Qt::SkipEmptyParts);
  QVERIFY(!profiles.isEmpty() && profiles.size() <= 5);
  for (int run = 0; run < profiles.size() * 4; ++run) {
    const auto mode = QStringList{"single", "desktop", "multi", "desktop"}[run % 4];
    const auto trial = profiles[run / 4].split(':');
    const auto profile = trial.first();
    const int testKbps = trial.size() == 4 ? trial[3].toInt() : 0;
    if (run % 4 == 0) {
      const QStringList choices{"balanced", "office", "smooth", "original", "auto", "custom"};
      QVERIFY(choices.contains(profile));
      QVERIFY(trial.size() == 1 || trial.size() == 3 ||
              (trial.size() == 4 && profile == "custom" &&
               testKbps >= 256 && testKbps <= 12000));
      if (trial.size() >= 3) {
        const auto codec = trial[1];
        const int cap = trial[2].toInt();
        QVERIFY(codec == "auto" || codec == "avc" || codec == "vp8");
        // Only Custom has an adjustable frame cap. Other profiles
        // carry a fixed policy, verified in the host's report below.
        QVERIFY((profile == "custom" && (cap == 30 || cap == 60)) ||
                ((profile == "balanced" || profile == "office") && cap == 30) ||
                ((profile == "original" || profile == "smooth") && cap == 60));
        // Changing a codec republishes its tracks. Don't target an old
        // geometry while the request and a pending activation cross in flight.
        if (v.isFusion && v.prefs["codec"].toString() != codec) {
          v.switchMode();
          QTRY_VERIFY_WITH_TIMEOUT(!v.isFusion && ready(probe()), 18000);
        }
        v.setPreference("frameLimit", cap);
        if (testKbps)
          v.setPreference("bitrate", testKbps);
        v.setPreference("codec", codec);
        qInfo() << "compare-settings" << codec << "cap" << cap;
      }
      v.setPreference("quality", profile);
      qInfo() << "compare-profile" << profile;
    }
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
      QVERIFY(!v.reselectAfterLink);
      if (mode == "multi")
        ++expectedActive;
    }
    // New sibling tracks can arrive after activation, including the freshly
    // republished virtual-display window. Hold the requested workload for the
    // full sample and independently check the host's actual track counts.
    auto workload = [&] {
      if (!fusion)
        return;
      for (const auto &other : std::as_const(v.sources)) {
        bool primary = other["track"].toInteger() == track;
        bool sibling = mode == "multi" && other["title"].toString() == title;
        v.updateInterest(other, primary ? 3 : sibling ? 2 : 0);
      }
    };
    QTimer refresh;
    connect(&refresh, &QTimer::timeout, &refresh, workload);
    refresh.start(100);
    workload();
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
    // After a mode switch a frame and its decoder count can arrive before
    // WebRTC has published the new inbound dimensions. Wait for the full
    // comparison workload together, not a sequence of transient states.
    const auto settled = QTest::qWaitFor([&] {
      const auto info = stats();
      return (trial.size() == 1 || v.video()["fps"].toInt() == trial[2].toInt()) &&
             (!testKbps || v.video()["kbps"].toInt() == testKbps) &&
             info.value("decoded").toInt() > 0 && paints.value(track, -1) >= 0 &&
             info.value("width").toInt() == width && info.value("height").toInt() == height &&
             !info.value("codec").toString().isEmpty() &&
             !info.value("encoder").toString().isEmpty() &&
             !info.value("decoder").toString().isEmpty() && running() == expectedActive;
    }, 12000);
    qInfo() << "compare-start" << mode << path << "canvas" << width << height
            << "rtp" << stats()["width"] << stats()["height"]
            << stats()["codec"] << stats()["encoder"] << stats()["decoder"]
            << "tracks" << v.video()["rows"].toList().size()
            << "active" << running() << "expected" << expectedActive
            << "target" << stats()["target"].toInt()
            << "kbps" << v.video()["kbps"].toInt() << "profile" << profile
            << "cap" << v.video()["fps"].toInt();
    QVERIFY(settled);
    if (!run && qEnvironmentVariableIsSet("ZP_TEST_PAIR_PASSIVE_SECONDS")) {
      // Select this named test window once before the observation. During
      // the interval never submit an operation or re-activate it. This
      // measures the idle control channel independently of typing trials.
      const int seconds = qEnvironmentVariableIntValue("ZP_TEST_PAIR_PASSIVE_SECONDS");
      QVERIFY(singleUse && seconds >= 10 && seconds <= 1800 && !rounds && fusion &&
              path == "host/udp" && v.viewerPulse.enabled() && !v.suspended &&
              !v.needsTarget() && !v.localControlHolds && !v.manualControlHolds);
      const auto start = v.viewerPulse.stats();
      const auto original = v.inputVersion;
      const auto session = v.epoch;
      const auto source = row["id"].toInt();
      const auto frames = v.shown.value(track);
      QVERIFY(session && original == 1 && !start.timeouts && !start.recovered && frames > 0);
      // Only acknowledgements for the initial activation may exist.
      QVERIFY(acks.size() == 1 && acks.first()["action"] == "activate" &&
              acks.first()["ok"].toBool() && acks.first()["id"].toInt() == source);
      QElapsedTimer watch;
      watch.start();
      qInfo() << "passive-start" << seconds << "source" << source << "track" << track
              << "version" << original << "shown" << frames
              << "utc" << QDateTime::currentMSecsSinceEpoch();
      qint64 heldAt = -1, backAt = -1, freshAt = -1;
      quint64 atReturn = 0;
      while (watch.elapsed() < seconds * 1000) {
        QTest::qWait(25);
        QVERIFY2(validGrant() && v.epoch == session && v.routeKind() == path && v.isFusion &&
                     !v.hiddenView && !v.desktopPause && !v.manualPause && !v.localControlHolds &&
                     !v.manualControlHolds && !v.reselectAfterLocal && acks.size() == 1,
                 "Unexpected activity or access change. End the passive observation.");
        const auto current = v.sources.value(source);
        QVERIFY(ready(current) && current["track"] == row["track"] &&
                current["geometry"] == row["geometry"] && current["title"] == title &&
                current["app"] == app && current["display"] == display);
        const auto pulse = v.viewerPulse.stats();
        QVERIFY(pulse.timeouts <= 1 && pulse.recovered <= pulse.timeouts);
        if (v.suspended) {
          QVERIFY(v.linkPaused() && backAt < 0);
          const auto config = v.agentConfiguration(app);
          QVERIFY(config["paused"].toBool() && config["linkPaused"].toBool() &&
                  !config["manual"].toBool() && !config["clickToResume"].toBool());
          if (heldAt < 0) {
            heldAt = watch.elapsed();
            qInfo() << "passive-hold" << heldAt << "shown" << v.shown.value(track)
                    << "utc" << QDateTime::currentMSecsSinceEpoch();
          }
        } else if (heldAt >= 0) {
          const auto config = v.agentConfiguration(app);
          QVERIFY(!config["paused"].toBool() && !config["linkPaused"].toBool() &&
                  v.reselectAfterLink && config["clickToResume"].toBool() &&
                  !config["localHandoff"].toBool() && !config["desktopReturned"].toBool());
          // Both endpoints may observe transport recovery at different
          // times. Wait for the host's new input generation as well.
          if (backAt < 0 && v.inputVersion > original && pulse.recovered == 1) {
            backAt = watch.elapsed();
            atReturn = v.shown.value(track);
            qInfo() << "passive-return" << backAt << "version" << v.inputVersion
                    << "shown" << atReturn << "click-required" << true;
          }
          if (backAt >= 0 && freshAt < 0 && v.shown.value(track) > atReturn) {
            freshAt = watch.elapsed();
            qInfo() << "passive-layer" << freshAt << "shown" << v.shown.value(track);
          }
        } else {
          QVERIFY(!v.needsTarget() && v.inputVersion == original);
        }
      }
      const auto summary = v.viewerPulse.stats();
      const bool interrupted = heldAt >= 0;
      QVERIFY(!v.suspended && v.shown.value(track) > frames &&
              summary.timeouts == uint64_t(interrupted) && summary.recovered == summary.timeouts);
      if (interrupted)
        QVERIFY(backAt >= heldAt && freshAt >= backAt && watch.elapsed() - freshAt >= 2500 &&
                v.inputVersion == original + 2 && v.needsTarget());
      qInfo() << "passive-end" << watch.elapsed() << "source" << source
              << "version" << v.inputVersion << "shown" << v.shown.value(track)
              << "holds" << summary.timeouts << "recoveries" << summary.recovered
              << "last-ms" << summary.lastHoldMs << "gap-ms" << summary.maxGapMs
              << "click-required" << v.needsTarget();
      if (qEnvironmentVariable("ZP_TEST_PAIR_AFTER_GAP") == "1") {
        // Separate, opt-in test after the idle interval. Do not issue a
        // selection if there was no link hold or if a local takeover,
        // focus change, new generation or replacement window intervened.
        QVERIFY(interrupted && app.endsWith("\\desktop_probe.exe", Qt::CaseInsensitive));
        const auto paint = paints.value(track, -1);
        QVERIFY(paint == 0 || paint == 1);
        auto unchanged = [&] {
          const auto current = v.sources.value(source);
          return validGrant() && v.epoch == session && v.isFusion && !v.hiddenView &&
                 !v.desktopPause && !v.manualPause && !v.suspended && !v.localControlHolds &&
                 !v.manualControlHolds && !v.reselectAfterLocal && !v.reselectAfterDesktop &&
                 v.routeKind() == path && v.inputVersion == original + 2 &&
                 v.viewerPulse.stats().timeouts == 1 && v.viewerPulse.stats().recovered == 1 &&
                 ready(current) && current["id"] == row["id"] && current["track"] == row["track"] &&
                 current["geometry"] == row["geometry"] && current["app"] == app &&
                 current["title"] == title && current["display"] == display;
        };
        QVERIFY(unchanged() && v.reselectAfterLink && acks.size() == 1);
        // Exercise host checks independently of the Mac input filter. Each
        // request must be rejected before trying the next one. Only use the
        // fixed probe surface, one modifier and a synthetic marker.
        qsizetype expected = 1;
        const auto deny = [&](const QString &action, const QJsonObject &request) -> quint64 {
          if (!unchanged() || !v.reselectAfterLink || !v.needsTarget() ||
              acks.size() != expected || paints.value(track, -1) != paint)
            return 0;
          const auto op = post(row, action, request);
          if (!op || !QTest::qWaitFor([&] { return acks.contains(op); }, 3500))
            return 0;
          const auto reply = acks.value(op);
          ++expected;
          return !reply["ok"].toBool(true) && reply["reason"] == "select-after-return" &&
                         reply["id"].toInt() == source && v.reselectAfterLink && unchanged() &&
                         acks.size() == expected && paints.value(track, -1) == paint
                     ? op : 0;
        };
        const auto blocked = deny("wheel", {{"x", 0.25}, {"y", 0.5}, {"delta", -120}});
        QVERIFY(blocked);
        auto lastDenied = blocked;
        if (qEnvironmentVariable("ZP_TEST_PAIR_AFTER_GAP_KEYS") == "1") {
          const auto text = deny("text", {{"text", "L;"}});
          QVERIFY(text > blocked);
          const auto down = deny("key", {{"vk", 16}, {"down", true}});
          QVERIFY(down > text);
          const auto up = deny("key", {{"vk", 16}, {"down", false}});
          QVERIFY(up > down);
          lastDenied = up;
          qInfo() << "gap-key-check" << source << "text" << text << "shift-down" << down
                  << "shift-up" << up;
        }
        QElapsedTimer click;
        click.start();
        v.selectEntry({{"id", source}, {"app", app}});
        const auto selected = v.activationOp;
        QVERIFY(selected > lastDenied && accepted(selected) && acks[selected]["target"] == row["id"] &&
                !v.needsTarget() && unchanged() && acks.size() == expected + 1 &&
                paints.value(track, -1) == paint);
        const auto response = post(row, "text", {{"text", "L;"}});
        QVERIFY(response > selected && accepted(response));
        QTRY_COMPARE_WITH_TIMEOUT(paints.value(track, -1), 1 - paint, 4500);
        QVERIFY(unchanged() && !v.needsTarget() && acks.size() == expected + 2 &&
                acks[response]["id"].toInt() == source);
        qInfo() << "post-gap" << source << "blocked" << blocked << "selected" << selected
                << "feedback" << response << "layer-ms" << click.elapsed()
                << "version" << v.inputVersion << "paint" << paint << 1 - paint;
      }
      return;
    }
    const int observe = qEnvironmentVariableIntValue("ZP_TEST_PAIR_OBSERVE_SECONDS");
    if (!run && observe) {
      // Optional continuity run on a named synthetic window. At most one
      // outstanding operation. A delayed or rejected one is never retried.
      QVERIFY(observe >= 10 && observe <= 28800 && !idleSeconds && fusion);
      QVERIFY(v.viewerPulse.enabled() && path == "host/udp" && rounds == 0);
      auto baseline = v.viewerPulse.stats();
      const auto initialGeneration = v.inputVersion;
      auto generation = initialGeneration;
      QElapsedTimer monitor;
      monitor.start();
      qInfo() << "observe-start" << observe << "utc" << QDateTime::currentMSecsSinceEpoch()
              << "source" << row["id"].toInt() << "version" << generation;
      const bool reselect = qEnvironmentVariableIntValue("ZP_TEST_PAIR_RESELECT") == 1;
      const bool inject = qEnvironmentVariableIntValue("ZP_TEST_OBSERVE_STALL") == 1;
      const bool injectBlur = qEnvironmentVariableIntValue("ZP_TEST_OBSERVE_BLUR") == 1;
      QVERIFY(!inject || (reselect && observe >= 15));
      QVERIFY(!injectBlur || (reselect && observe >= 15));
      int sent = 0, completed = 0, selections = 0;
      qint64 due = 0;
      bool stalled = false;
      bool blocked = false;
      bool blurred = false, externalBlur = false;
      quint64 testBlur = 0;
      // Only a blur deliberately issued by this fixture may be followed by
      // its simulated selection. Never take focus back from a real user.
      QObject focusObserver;
      connect(&v, &Viewer::operationFinished, &focusObserver,
              [&](const QJsonObject &ack) {
                if (ack["action"] == "blur" && ack["id"] == row["id"] &&
                    ack["op"].toInteger() != qint64(testBlur))
                  externalBlur = true;
              });
      auto changed = [&] {
        if (v.suspended != blocked || v.inputVersion != generation) {
          blocked = v.suspended;
          generation = v.inputVersion;
          qInfo() << "observe-hold" << monitor.elapsed() << blocked << "version"
                  << generation << "utc" << QDateTime::currentMSecsSinceEpoch();
        }
      };
      while (monitor.elapsed() < 1000 * observe) {
        QTest::qWait(10);
        changed();
        QVERIFY(validGrant() && v.trustSince == since);
        // A one-shot observation measures unassisted continuity. If someone
        // takes over, stop this fixture without selecting the window again.
        if (singleUse)
          QVERIFY(!blocked && generation == initialGeneration &&
                  !v.reselectAfterLink && !selections);
        QVERIFY2(!externalBlur, "Target lost focus outside the fixture. Input stopped.");
        QCOMPARE(v.rights, zeph::standard);
        QCOMPARE(v.routeKind(), path);
        if (blocked || monitor.elapsed() < due)
          continue;
        const auto current = find();
        QVERIFY(ready(current) && current["app"] == app &&
                current["id"] == row["id"] && current["track"] == row["track"] &&
                current["geometry"] == row["geometry"]);
        if (inject && !stalled && sent == 4) {
          // Block this one QtTest process only. An obsolete event may never
          // appear at the other end, even after both peers are ready again.
          stalled = true;
          const auto before = v.viewerPulse.stats().recovered;
          const auto prior = v.inputVersion;
          QThread::msleep(1900);
          QVERIFY(!post(current, "text", {{"text", ""}}));
          changed();
          QVERIFY(QTest::qWaitFor([&] {
            changed();
            return !blocked && v.inputVersion > prior &&
                   v.viewerPulse.stats().recovered > before;
          }, 9000));
          QVERIFY(v.reselectAfterLink);
          qInfo() << "observe-injected" << sent << "stale-input-blocked" << true;
          continue;
        }
        const bool testSelection =
            injectBlur && !blurred && sent >= 6 && !v.reselectAfterLink;
        if (testSelection) {
          testBlur = post(current, "blur");
          QVERIFY(accepted(testBlur));
          QVERIFY(!externalBlur && !v.suspended && !v.reselectAfterLink &&
                  v.inputVersion == generation && ready(find()) &&
                  find()["id"] == row["id"] && find()["track"] == row["track"] &&
                  find()["geometry"] == row["geometry"] && find()["app"] == app);
          qInfo() << "observe-blur" << monitor.elapsed() << "op" << testBlur
                  << "version" << generation;
          blurred = true;
        }
        if (reselect && (testSelection || v.reselectAfterLink)) {
          // Simulate a *new* selection in this opt-in test only. The app must
          // never pick the user's target or replay an interrupted action.
          const auto selectedAt = monitor.elapsed();
          v.selectEntry({{"id", current["id"].toInt()}, {"app", app}});
          const auto activation = v.activationOp;
          QVERIFY(accepted(activation));
          QVERIFY(!externalBlur && !v.reselectAfterLink && !v.suspended &&
                  v.inputVersion == generation);
          qInfo() << "observe-reselect" << ++selections << "before" << sent + 1
                  << "at" << selectedAt << "op" << activation
                  << "ack" << monitor.elapsed() - selectedAt << "version" << generation;
          continue;
        }
        const auto paint = paints.value(track, -1);
        QVERIFY(paint == 0 || paint == 1);
        const auto start = monitor.elapsed();
        auto version = v.inputVersion;
        auto op = post(current, "text", {{"text", "L;"}});
        QVERIFY(op);
        ++sent;
        qint64 ack = -1, layer = -1;
        while (monitor.elapsed() - start < 15000) {
          QTest::qWait(5);
          changed();
          QVERIFY(validGrant() && v.routeKind() == path);
          if (singleUse)
            QVERIFY(!blocked && generation == initialGeneration &&
                    !v.reselectAfterLink && !externalBlur);
          if (layer < 0 && paints.value(track, -1) == 1 - paint)
            layer = monitor.elapsed() - start;
          if (ack < 0 && acks.contains(op))
            ack = monitor.elapsed() - start;
          if (ack >= 0 && (!acks[op]["ok"].toBool() || layer >= 0))
            break;
        }
        const bool ok = acks.value(op)["ok"].toBool();
        qInfo() << "observe-mark" << sent << "at" << start << "op" << op
                << "accepted" << ok << "ack" << ack << "layer" << layer
                << "version" << version;
        QVERIFY(ack >= 0 && ok == (layer >= 0));
        completed += ok;
        QVERIFY2(ok || blocked || version != v.inputVersion,
                 "Unexpected input refusal. Stop before submitting another marker.");
        // Bound test-only bookkeeping during multi-hour observations.
        acks.clear();
        due = std::max(start + 1000, monitor.elapsed() + 75);
      }
      QTRY_VERIFY_WITH_TIMEOUT(!v.suspended && v.connected(), 12000);
      changed();
      const auto summary = v.viewerPulse.stats();
      qInfo() << "observe-end" << monitor.elapsed() << "utc" << QDateTime::currentMSecsSinceEpoch()
              << "sent" << sent << "completed" << completed << "version" << generation
              << "misses" << summary.timeouts - baseline.timeouts
              << "recoveries" << summary.recovered - baseline.recovered
              << "max-hold-ms" << summary.longestHoldMs << "gap-ms" << summary.maxGapMs;
      QVERIFY(!externalBlur && completed > 0 && ready(find()) && validGrant());
      QCOMPARE(completed, sent);
      if (injectBlur)
        QVERIFY(blurred && selections > 0);
      if (inject)
        QVERIFY(stalled && selections > 0);
      if (reselect)
        QVERIFY(!v.reselectAfterLink && !v.suspended && !v.viewerPulse.waiting());
      QCOMPARE(summary.timeouts - baseline.timeouts, summary.recovered - baseline.recovered);
      return;
    }
    const bool pauseStill = !run && idleSeconds;
    if (pauseStill) {
      // Stop the timer on the named test window only. Keep the real media
      // and control connection alive without refreshing the displayed still.
      QVERIFY(fusion && find()["id"] == row["id"] && v.viewerPulse.enabled());
      QVERIFY(accepted(post(row, "text", {{"text", "S;"}})));
      QTRY_VERIFY_WITH_TIMEOUT(v.held.contains(track), 12000);
      const auto serial = v.held.value(track);
      const auto before = v.viewerPulse.stats();
      const auto mark = paints.value(track, -1);
      QVERIFY(mark >= 0);
      QElapsedTimer elapsed;
      elapsed.start();
      qInfo() << "idle-still-start" << idleSeconds << "track" << track;
      int report = 60000;
      while (elapsed.elapsed() < idleSeconds * 1000) {
        QTest::qWait(250);
        QVERIFY(v.connected() && v.trusted() && v.trustSince == since);
        QCOMPARE(v.rights, zeph::standard);
        QCOMPARE(v.routeKind(), path);
        QCOMPARE(v.held.value(track), serial);
        QCOMPARE(paints.value(track, -1), mark);
        if (elapsed.elapsed() >= report) {
          qInfo() << "idle-still-progress" << report / 1000
                  << "extra-timeouts" << v.viewerPulse.stats().timeouts - before.timeouts;
          report += 60000;
        }
      }
      const auto after = v.viewerPulse.stats();
      qInfo() << "idle-still-finish" << elapsed.elapsed() << "max-probe-gap"
              << after.maxGapMs << "timeouts" << after.timeouts - before.timeouts;
      // Do not send even a test marker if the route or target has changed.
      QVERIFY(!v.suspended && ready(find()) && find()["app"] == app &&
              find()["id"] == row["id"] && find()["track"] == row["track"] &&
              find()["geometry"] == row["geometry"]);
    }
    // Diagnostic runs on failure only, after the local timers and marker
    // callbacks are disconnected. Do not retry a failed click, key or wheel.
    const auto session = v.epoch;
    const auto startingVersion = v.inputVersion;
    auto onFailure = qScopeGuard([&] {
      if (!QTest::currentTestFailed() || !v.connected() || v.epoch != session ||
          v.manualPause || v.desktopPause || !validGrant())
        return;
      auto gap = [&] {
        using namespace std::chrono;
        const auto ms = duration_cast<milliseconds>(steady_clock::now().time_since_epoch());
        return inputGap(v.viewerPulse, ms.count(), v.linkPaused());
      };
      if (!gap())
        return;
      QElapsedTimer elapsed;
      elapsed.start();
      const auto before = v.shown.value(track);
      const auto stillHere = [&] {
        return v.connected() && v.epoch == session && !v.manualPause && !v.desktopPause &&
               validGrant() && v.routeKind() == path && probe()["id"] == row["id"] &&
               probe()["geometry"] == row["geometry"] && probe()["track"] == row["track"];
      };
      const auto controlBack = [&] {
        return !gap() && !v.suspended && v.inputVersion > startingVersion;
      };
      const bool observed = QTest::qWaitFor([&] {
        return !stillHere() || (controlBack() && v.shown.value(track) > before);
      }, 7500);
      qInfo() << "failure-observation" << mode << "observed" << observed << "elapsed-ms" << elapsed.elapsed()
              << "same-session-target" << stillHere()
              << "control-returned" << (stillHere() && controlBack())
              << "new-layer" << (stillHere() && v.shown.value(track) > before)
              << "reselect" << v.reselectAfterLink;
    });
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
      if (!ack || !acks.value(op)["ok"].toBool() || dispatched <= 0 || layer < dispatched) {
        const auto sample = stats();
        qInfo() << "marker-mismatch" << mode << i << "expected" << expected
                << "paint" << paints.value(track, -1)
                << "accepted" << acks.value(op)["ok"].toBool() << "ack" << ack
                << "dispatch" << dispatched << "layer" << layer
                << "sender" << sample["pushed"] << "decoded" << sample["decoded"]
                << "held" << v.held.contains(track) << "lost" << sample["lost"];
      }
      QVERIFY(ack && acks.value(op)["ok"].toBool() && dispatched > 0 && layer >= dispatched);
      if (pauseStill && i == -4) {
        qInfo() << "idle-still-first-ms" << layer / 1e6 << "ack-ms" << ack / 1e6;
        QVERIFY(!v.held.contains(track));
      }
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
            << "max" << delays.last() << "p99" << delays[(count * 99 - 1) / 100];
    const int wheels = qEnvironmentVariableIntValue("ZP_TEST_PAIR_WHEELS");
    if (wheels) {
      QVERIFY(wheels >= 30 && wheels <= 240);
      const int step = qEnvironmentVariableIntValue("ZP_TEST_PAIR_WHEEL_STEP_MS");
      QVERIFY(!step || (step >= 500 && step <= 2000 && wheels == 30));
      if (step)
        qInfo() << "wheel-step" << mode << "interval-ms" << step;
      // Allow the previous marker to settle. The painted wheel index must
      // begin at zero, advance monotonically and finish at the requested
      // count. One video frame may represent several wheel events.
      v.dispatchProbe = {};
      int reducedFrames = 0, stagedWidth = 0, stagedHeight = 0;
      qint64 stagedAt = 0, nativeDispatch = -1, nativeLayer = -1;
      scrollMarker::Counts quality;
      bool adjacent = false;
      QElapsedTimer continuous;
      continuous.start();
      v.frameMarker = [&](const zeph::Frame &f) {
        if (f.track != track)
          return -1;
        // A helper permits one outstanding frame. Its serial-checked
        // acknowledgement below decides whether the layer actually changed.
        stagedAt = continuous.nsecsElapsed();
        stagedWidth = f.width;
        stagedHeight = f.height;
        if (f.width != width || f.height != height)
          ++reducedFrames;
        const int code = scrollMarker::read(f);
        adjacent = code < 0 && scrollMarker::nearbyAgrees(f);
        return code;
      };
      int observed = -1, stale = 0, rejected = 0, repeats = 0;
      QVector<qint64> sent{0}, replies{0};
      QVector<qint64> dispatches(wheels + 1, 0);
      QVector<double> motion;
      QVector<quint64> events;
      QEventLoop roll;
      QMap<quint64, qint64> wheelReceipts;
      auto finishRoll = [&] {
        if (observed == wheels && wheelReceipts.size() == wheels)
          roll.quit();
      };
      v.layerProbe = [&](qint64 frame, int code) {
        if (frame != track)
          return;
        const int seq = code - 256;
        const auto now = continuous.nsecsElapsed();
        if (observed >= 0)
          quality.observe(code, adjacent);
        // A native redraw of the last preview has the same marker. Record
        // the first such receipt before filtering duplicate motion samples.
        if (seq == wheels && seq < sent.size() && stagedAt >= sent[seq] &&
            stagedWidth == width && stagedHeight == height && nativeLayer < 0) {
          nativeDispatch = stagedAt;
          nativeLayer = now;
          qInfo() << qSetRealNumberPrecision(10) << "wheel-native" << mode << seq
                  << "pixels" << stagedWidth
                  << stagedHeight << "sent" << sent[seq] / 1e6
                  << "dispatch" << nativeDispatch / 1e6 << "layer" << now / 1e6;
        }
        if (seq < 0 || seq == observed) {
          if (observed >= 0)
            seq < 0 ? ++rejected : ++repeats;
          return;
        }
        if (seq < observed || seq >= sent.size()) {
          ++stale;
          return;
        }
        observed = seq;
        if (seq > 0) {
          dispatches[seq] = stagedAt;
          motion << (now - sent[seq]) / 1e6;
          qInfo() << "wheel-layer" << mode << seq << "latency" << motion.last()
                  << qSetRealNumberPrecision(10) << "sent" << sent[seq] / 1e6
                  << "layer" << now / 1e6
                  << "pixels" << stagedWidth << stagedHeight;
          replies << now;
          finishRoll();
        }
      };
      auto resetProbe = qScopeGuard([&] {
        v.frameMarker = {};
        v.layerProbe = {};
      });
      QVERIFY(accepted(post(row, "text", {{"text", "W;"}})));
      QTRY_COMPARE_WITH_TIMEOUT(observed, 0, 3600);
      continuous.restart();
      const bool traceTail = qEnvironmentVariable("ZP_TEST_PAIR_TAIL_REPORTS") == "1";
      SenderTailReports tail{track};
      qint64 lastTrace = v.lastHostTime;
      QTimer next;
      connect(&v, &Viewer::operationFinished, &next, [&](const QJsonObject &reply) {
        if (reply["action"] != "wheel")
          return;
        const auto op = quint64(reply["op"].toInteger());
        wheelReceipts.insert(op, continuous.nsecsElapsed());
        if (traceTail && events.size() == wheels && op == events.last())
          tail.begin(v.lastHostTime);
        finishRoll();
      });
      connect(&v, &Viewer::videoChanged, &next, [&] {
        const auto current = stats();
        // videoChanged also fires for local route/hold changes. Match each
        // publication to a new videoStats report at most once.
        if (current.isEmpty() || v.lastHostTime <= lastTrace)
          return;
        lastTrace = v.lastHostTime;
        if (traceTail && current["interest"].toInt() >= 2)
          tail.observe(current["track"].toLongLong(), v.lastHostTime);
        QVariantMap trace;
        for (auto key : {"capturedRate", "pushedRate", "encodedRate", "sentRate",
                         "decodedRate", "shownRate", "encodeMs", "decodeMs",
                         "bufferMs", "width", "height", "delayReports", "limited",
                         "decodePower", "efficient", "excessPeakMs", "processingMs",
                         "interest", "target", "lost", "rtt", "fixed"})
          trace[key] = current[key];
        for (auto key : {"hostCpu", "macCpu", "mbps", "kbps", "fps"})
          trace[key] = v.video()[key];
        trace["reportAtMs"] = lastTrace;
        for (auto key : {"packetSendMs", "encoderKbps", "track",
                         "shortSendSamples", "shortSendPeakMs"})
          if (current.contains(key))
            trace[key] = current[key];
        qInfo().noquote() << "wheel-update" << profile << mode << continuous.elapsed()
                          << QJsonDocument(QJsonObject::fromVariantMap(trace))
                                 .toJson(QJsonDocument::Compact);
      });
      next.setSingleShot(true);
      next.setTimerType(Qt::PreciseTimer);
      connect(&next, &QTimer::timeout, &roll, [&] {
        if (!v.connected() || !ready(row) || v.suspended ||
            v.routeKind() != path || probe()["track"] != row["track"] ||
            probe()["geometry"] != row["geometry"] || probe()["id"] != row["id"]) {
          roll.quit();
          return;
        }
        sent << continuous.nsecsElapsed();
        events << post(row, "wheel", {{"x", 0.25}, {"y", 0.5}, {"delta", -120}});
        if (!events.last()) {
          roll.quit();
          return;
        }
        if (events.size() == wheels) {
          // Keep processing events as the viewer does. Switching to QtTest
          // polling after the final post adds a sleep to both decoding and
          // the helper's frameRead notification. Never send another wheel.
          QTimer::singleShot(4000, &roll, [&] {
            if (wheelReceipts.size() != wheels)
              roll.quit();
          });
          QTimer::singleShot(5000, &roll, &QEventLoop::quit);
          return;
        }
        if (step) {
          next.start(step);
          return;
        }
        // Keep ~60 inputs/s without replaying an overdue burst.
        const qint64 target = events.size() * 1000 / 60;
        next.start(int(std::max<qint64>(8, target - continuous.elapsed())));
      });
      next.start(0);
      roll.exec();
      if (events.size() != wheels) {
        const auto life = v.viewerPulse.stats();
        qInfo() << "wheel-interrupt" << mode << "ms" << continuous.elapsed()
                << "connected" << v.connected() << "ready" << ready(row)
                << "suspended" << v.suspended << "route" << v.routeKind()
                << "last-layer" << observed << "gap" << life.maxGapMs;
      }
      QCOMPARE(events.size(), wheels);
      QCOMPARE(wheelReceipts.size(), events.size());
      for (auto event : events)
        QVERIFY(accepted(event));
      QCOMPARE(observed, wheels);
      // Log only synthetic scroll timings, after the visible run. A displayed
      // counter can cover several inputs. Keep the start and acknowledgement
      // of each, including inputs with no individually presented frame.
      for (int first = 1; first <= wheels; first += 30) {
        QStringList times;
        for (int i = first; i <= std::min(first + 29, wheels); ++i) {
          auto received = wheelReceipts.value(events[i - 1]);
          QVERIFY(received >= sent[i]);
          times << QString::number(sent[i]) + "/" + QString::number(received) +
                       "/" + QString::number(dispatches[i]);
        }
        qInfo().noquote() << "wheel-timeline" << mode << first << times.join(',');
      }
      if (step)
        QCOMPARE(motion.size(), wheels);
      QCOMPARE(running(), expectedActive);
      QCOMPARE(v.routeKind(), path);
      QVERIFY(motion.size() > 1);
      QCOMPARE(stale, 0);
      const double fps = (replies.size() - 2) * 1e9 / (replies.last() - replies[1]);
      const double hz = (wheels - 1) * 1e9 / (sent.last() - sent[1]);
      std::sort(motion.begin(), motion.end());
      QCOMPARE(quality.invalidSize + quality.intermediate + quality.inverse +
                   quality.prefix + quality.other, rejected);
      qInfo() << "wheel-quality" << mode << "invalid" << quality.invalidSize
              << "mixed" << quality.intermediate << "inverse" << quality.inverse
              << "prefix" << quality.prefix << "other" << quality.other
              << "nearby" << quality.nearby << "longest" << quality.longest;
      qInfo() << "wheel-summary" << mode << "events" << wheels << "hz" << hz
              << "frames" << motion.size() << "fps" << fps
              << "unreadable" << rejected << "repeated" << repeats
              << "p50" << motion[(motion.size() - 1) / 2]
              << "p95" << motion[(motion.size() * 95 - 1) / 100]
              << "max" << motion.last()
              << "p99" << motion[(motion.size() * 99 - 1) / 100];
      // Include asynchronous sender statistics. Continue normal event
      // delivery during the native redraw, including after reduced previews.
      QEventLoop settle;
      QTimer::singleShot(1150, Qt::PreciseTimer, &settle, &QEventLoop::quit);
      settle.exec();
      QTRY_VERIFY_WITH_TIMEOUT(nativeLayer >= 0, 3800);
      // Only an opt-in timing run may wait longer. Leave both the native
      // frame timeout and the measured presentation timestamps unchanged.
      if (traceTail && !tail.complete() &&
          !QTest::qWaitFor([&] { return tail.complete() || !v.connected() || v.suspended; },
                           1100))
        qInfo() << "wheel-tail-incomplete" << mode << "reports" << tail.reports;
      QCOMPARE(stale, 0);
      QCOMPARE(v.routeKind(), path);
      qInfo() << qSetRealNumberPrecision(10) << "wheel-resolution" << mode
              << "reduced" << reducedFrames
              << "native-after-last-ms" << (nativeDispatch - sent.last()) / 1e6
              << "native-layer-ms" << (nativeLayer - sent.last()) / 1e6;
      v.frameMarker = {};
      paints.remove(track);
      v.layerProbe = [&](qint64 frame, int value) { paints[frame] = value; };
      QVERIFY(accepted(post(row, "text", {{"text", "V;"}})));
      QTRY_VERIFY_WITH_TIMEOUT(paints.value(track, -1) >= 0, 4000);
    }
  }
}
