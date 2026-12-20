#pragma once
// Exercise the user-facing LAN path against an isolated, consenting desktop.
// Recreate the QML engine, Viewer and settings object for each launch. Only
// the temporary identity survives in process in lieu of a Keychain lookup.
void ViewerTests::liveDevicePage() {
  const auto address = qEnvironmentVariable("ZP_TEST_HOME_AT");
  if (address.isEmpty())
    QSKIP("Requires a dedicated Windows workspace offering Add Mac");
  const auto token = qEnvironmentVariable("ZP_TEST_PAIR_TOKEN");
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  const auto title = "Zephpane QA " + token;
  const auto method = qEnvironmentVariable("ZP_TEST_HOME_NEARBY");
  const bool personal = !method.isEmpty();
  QVERIFY(!personal || method == "pin" || method == "allow");
  if (personal) {
    QVERIFY(address.count(':') == 1 && address.endsWith(":48730"));
    QVERIFY(QHostAddress(address.section(':', 0, 0)).isPrivateUse());
    QVERIFY(qEnvironmentVariableIntValue("ZP_TEST_MEMORY_BOARD") == 1);
  }
  const auto scope = personal ? zeph::personalRights : zeph::standard;
  const auto restart = qEnvironmentVariable("ZP_TEST_HOME_RESTART");
  QVERIFY(restart.isEmpty() || !QFile::exists(restart));
  QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
  QTemporaryDir profile;
  QVERIFY(profile.isValid());
  std::unique_ptr<zeph::DeviceKey> identity;
  QString device;
  qint64 since = 0;
  for (int launch = 0; launch < 3; ++launch) {
    const bool watch = launch == 1;
    if (watch && !restart.isEmpty()) {
      // The first QML engine, Viewer, timers and sources are already gone.
      // The operator verifies a clean Windows restart on the same profile.
      QVERIFY(!QFile::exists(restart));
      qInfo() << "home-await-restart";
      QVERIFY(QTest::qWaitFor([&] { return QFile::exists(restart); }, 180000));
      qInfo() << "home-resume-after-restart";
    }
    QMap<quint64, bool> replies;
    QMap<qint64, bool> testArea;
    Viewer v(&profile);
    v.memoryKey = std::move(identity);
    connect(&v, &Viewer::operationFinished, &v, [&](const QJsonObject &operation) {
      replies.insert(operation["op"].toInteger(), operation["ok"].toBool());
    });
    DesktopShell shell(v);
    QStringList warnings;
    QQmlApplicationEngine engine;
    connect(&engine, &QQmlEngine::warnings, &engine, [&](const QList<QQmlError> &list) {
      for (const auto &item : list)
        warnings << item.toString();
    });
    engine.setInitialProperties({{"session", QVariant::fromValue(&v)},
                                 {"shell", QVariant::fromValue(&shell)}});
    engine.load(QUrl("qrc:/ui/Main.qml"));
    QVERIFY2(!engine.rootObjects().empty(), qPrintable(warnings.join("\n")));
    auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(w);
    QTRY_VERIFY(w->isExposed());
    auto *home = w->findChild<QQuickItem *>("dashboard");
    QVERIFY(home && home->isVisible());
    auto find = [&](auto &&self, QQuickItem *p, const QString &label) -> QQuickItem * {
      if (!p->isVisible())
        return nullptr;
      if (p->objectName() == label ||
          (p->property("pressed").isValid() && p->property("text").toString() == label))
        return p;
      for (auto *child : p->childItems())
        if (auto *match = self(self, child, label))
          return match;
      return nullptr;
    };
    auto item = [&](const QString &label) { return find(find, home, label); };
    auto click = [&](const QString &label) {
      // Dispatch one press/release to the rendered control. Account for
      // content that moves as the connection banner or the list is updated.
      auto frame = [&] {
        QSignalSpy paint(w, &QQuickWindow::frameSwapped);
        w->update();
        return QTest::qWaitFor([&] { return !paint.empty(); }, 1800);
      };
      if (!frame() || !item(label))
        return false;
      auto center = [&] {
        auto *target = item(label);
        return target->mapToItem(home, target->boundingRect().center());
      };
      if (!home->boundingRect().contains(center())) {
        const auto y = home->property("contentY").toDouble() + center().y() - home->height() / 2;
        const auto limit = home->property("contentHeight").toDouble() - home->height();
        home->setProperty("contentY", qBound(0., y, qMax(0., limit)));
        if (!frame())
          return false;
      }
      auto *target = item(label);
      if (!target || !target->isEnabled() || !home->boundingRect().contains(center()))
        return false;
      const auto pos = target->mapToScene(target->boundingRect().center()).toPoint();
      QTest::mouseClick(w, Qt::LeftButton, {}, pos);
      return true;
    };
    auto cleanup = qScopeGuard([&] {
      v.disconnectHost();
      v.observeDevices(false);
    });
    if (!launch) {
      QVERIFY(v.devices().isEmpty() && !v.memoryKey);
      QVERIFY(v.preferences()["lanKey"].toBool() &&
              v.preferences()["rememberDevices"].toBool());
      // The new picker scans on first display. Do not hide a broken scan by
      // calling findHosts or pre-populating the manual address.
      QTRY_VERIFY_WITH_TIMEOUT(v.nearby().contains(address), 12500);
      QVERIFY(click(address + "  ·  开始配对"));
      if (personal) {
        QTRY_VERIFY_WITH_TIMEOUT(v.awaitingPairCode() || !v.busy(), 20000);
        QVERIFY(!v.connected() && !v.rights && v.awaitingPairCode() && !v.checkCodes());
        QTRY_VERIFY(item("nearbyPin") && item("confirmNearby"));
        QVERIFY(!item("pairConfirm") && !item("confirmNearby")->isEnabled());
        if (method == "pin") {
          enterNearbyCode(v, [&](const QString &answer) {
            auto *pin = item("nearbyPin");
            if (!pin || !pin->hasActiveFocus())
              return false;
            for (auto digit : answer)
              QTest::keyClick(w, Qt::Key(Qt::Key_0 + digit.digitValue()));
            return click("confirmNearby");
          });
          if (QTest::currentTestFailed())
            return;
        } else {
          qInfo("Waiting for explicit local approval on the test PC");
        }
      } else {
        QTRY_VERIFY_WITH_TIMEOUT(v.checkCodes() || !v.busy(), 30000);
        QVERIFY2(v.checkCodes() && !v.connected(), qPrintable(v.status()));
        qInfo().noquote() << "PAIR" << v.comparison;
        QVERIFY(click("pairConfirm"));
      }
    } else {
      QVERIFY(v.memoryKey && v.preferences()["lanKey"].toBool());
      QTRY_VERIFY_WITH_TIMEOUT(v.liveEndpoint(device) == address, 8500);
      QCOMPARE(v.devices().size(), 1);
      const auto card = v.devices().first().toMap();
      QVERIFY(card["online"].toBool() && card["saved"].toBool() &&
              card["canInput"].toBool() && card["direct"].toBool());
      QCOMPARE(card["key"].toString(), device);
      QCOMPARE(card["view"].toString(), watch ? "standard" : "desktop");
      QCOMPARE(card["personal"].toBool(), personal);
      QCOMPARE(card["validUntil"].toLongLong(), personal ? -1 : since + 7 * 86400);
      if (personal) {
        QVERIFY(!card["agentAllowed"].toBool());
        QVERIFY(item("alternateView") && item("controlDevice") && item("watchDevice"));
      }
      QVERIFY(click("lanDevice0Heading"));
      QTRY_COMPARE(home->property("detailsKey").toString(), device);
      QVERIFY((personal || item("deviceTrustLimit")) && item("deviceViews"));
      QVERIFY(click(watch ? "watchDevice" : "controlDevice"));
    }
    QVERIFY(QTest::qWaitFor([&] {
      return !v.busy() || v.connected() || (launch && (v.checkCodes() || v.awaitingPairCode()));
    }, launch ? 22000 : 98000));
    QVERIFY2(v.connected() && v.trusted() && !v.checkCodes() && !v.awaitingPairCode(),
             qPrintable(v.status()));
    QCOMPARE(v.personalPair, personal);
    if (personal && !launch) {
      // Only the code path receives a pairReceipt. A click on the PC is
      // a distinct grant, without a code or a submitted proof.
      QCOMPARE(v.pairVerified, method == "pin");
      QVERIFY(v.confirmedPair && !v.awaitingReceipt && !v.nearbyPair &&
              !v.localConfirmation && v.pairChallenge.isEmpty());
      QVERIFY(!item("nearbyPin"));
      qInfo().noquote() << "home-nearby" << method;
    }
    if (!launch) {
      device = v.deviceKey();
      since = v.trustSince;
    }
    QCOMPARE(v.deviceKey(), device);
    QCOMPARE(v.trustSince, since);
    QCOMPARE(v.watchOnly, watch);
    QCOMPARE(v.quickPair, launch != 0);
    QCOMPARE(v.isFusion, launch != 2);
    QCOMPARE(v.trustDays, personal ? -1 : 7);
    QCOMPARE(v.trustScope, scope);
    QCOMPARE(v.rights, watch ? zeph::viewingRights : scope);
    auto source = [&]() -> QJsonObject {
      for (const auto &row : std::as_const(v.sources)) {
        if (v.isFusion && (row["title"] != title || row["width"].toInt() < 1000))
          continue;
        auto it = v.agents.find(row["app"].toString());
        if (it != v.agents.end() && it->second->displayed.contains(row["track"].toInteger()))
          return row;
      }
      return {};
    };
    auto send = [&](const QJsonObject &row, QString text) {
      return v.send({{"id", row["id"]}, {"track", row["track"]},
                     {"geometry", row["geometry"]}, {"action", "text"}, {"text", text}});
    };
    auto ack = [&](quint64 op, bool expected) {
      return op && QTest::qWaitFor([&] { return replies.contains(op); }, 5000) &&
             replies.value(op) == expected;
    };
    QTRY_VERIFY_WITH_TIMEOUT(!source().isEmpty(), 18000);
    QCOMPARE(v.routeKind(), QString("host/udp"));
    QTRY_VERIFY_WITH_TIMEOUT(w->property("autoTucked").toBool(), 3000);
    w->showNormal();
    QTRY_VERIFY(w->isExposed() && !w->property("autoTucked").toBool());
    qInfo() << "home-launch" << launch << "watch" << watch << "fusion" << v.isFusion
            << "trusted" << v.quickPair << "rights" << v.rights << "tucked" << true;
    if (watch) {
      QVERIFY(ack(send(source(), {}), false));
      QVERIFY(click("返回整屏"));
      QTRY_VERIFY_WITH_TIMEOUT(!v.isFusion && !source().isEmpty(), 16000);
      QVERIFY(v.watchOnly && v.rights == zeph::viewingRights);
      QVERIFY(ack(send(source(), {}), false));
    } else if (launch == 2) {
      const bool firstChoice = v.fusionTarget().isEmpty();
      QSignalSpy choice(&v, &Viewer::fusionChoiceNeeded);
      QVERIFY(click("进入融合"));
      QCOMPARE(choice.size(), firstChoice ? 1 : 0);
      if (firstChoice) {
        // Personal connections have Layout. Switching from the desktop
        // for the first time asks for a mode instead of moving any window.
        auto standard = [&] { return find(find, w->contentItem(), "standardFusion"); };
        QTRY_VERIFY(standard() && standard()->isEnabled() && standard()->hasActiveFocus());
        QTest::mouseClick(w, Qt::LeftButton, {},
                          standard()->mapToScene(standard()->boundingRect().center()).toPoint());
        QTRY_VERIFY(!standard());
        qInfo("home-choice standard");
      }
      QTRY_VERIFY_WITH_TIMEOUT(v.isFusion && !source().isEmpty(), 16000);
      QCOMPARE(v.fusionTarget(), QString("standard"));
      const auto row = source();
      const auto app = row["app"].toString();
      v.focusApp(app);
      QTRY_VERIFY_WITH_TIMEOUT(source()["id"] == row["id"] && !v.suspended, 12000);
      v.selectEntry({{"id", row["id"].toInt()}, {"app", app}});
      const quint64 activation = v.activationOp;
      QVERIFY(activation && QTest::qWaitFor([&] { return replies.contains(activation); }, 5000));
      if (!replies.value(activation)) {
        // Windows may reject foreground changes shortly after the user quit
        // the first host. Exercise the suggested *user* action in a desktop
        // test only. No control action is sent to a different window.
        QVERIFY(!restart.isEmpty() && qEnvironmentVariableIntValue("ZP_TEST_HOME_CLICK") == 1);
        auto *banner = item("deviceBanner");
        QVERIFY(banner);
        QTRY_VERIFY(banner->property("summary").toString().contains("返回整屏"));
        QVERIFY(v.connected() && v.trusted() && !v.suspended && !v.isPreview);
        const auto rw = row["width"].toInt(), rh = row["height"].toInt();
        v.frameMarker = [rw, rh](const zeph::Frame &f) {
          if (f.width != rw || f.height != rh || rw < 1024 || rh < 640)
            return -1;
          // Require the known green background in a 65 x 65 patch of
          // the live desktop before clicking the centre of that patch.
          for (int y = 3 * rh / 4 - 32; y <= 3 * rh / 4 + 32; y += 4)
            for (int x = 7 * rw / 8 - 32; x <= 7 * rw / 8 + 32; x += 4) {
              auto *p = f.bgra.data() + 4 * (size_t(y) * rw + x);
              if (p[0] > 100 || p[1] < 150 || p[2] > 90)
                return -1;
            }
          return 1;
        };
        v.layerProbe = [&](qint64 track, int mark) { testArea[track] = mark == 1; };
        QVERIFY(click("返回整屏"));
        QTRY_VERIFY_WITH_TIMEOUT(!v.isFusion && v.sources.size() == 1 && !source().isEmpty(), 16000);
        const auto desk = source();
        QTRY_VERIFY_WITH_TIMEOUT(testArea.value(desk["track"].toInteger()), 12000);
        QVERIFY(!v.suspended && v.trusted() && v.rights == scope &&
                desk["display"] == row["display"] && source()["track"] == desk["track"]);
        auto button = [&](const QString &action) {
          return v.send({{"id", desk["id"]}, {"track", desk["track"]},
                         {"geometry", desk["geometry"]}, {"action", action},
                         {"x", 0.875}, {"y", 0.75}});
        };
        const auto down = button("down"), up = button("up");
        QVERIFY(ack(down, true) && ack(up, true));
        v.layerProbe = {};
        v.frameMarker = {};
        qInfo() << "home-foreground" << "desktop-click" << true;
        QVERIFY(click("进入融合"));
        QTRY_VERIFY_WITH_TIMEOUT(v.isFusion && !source().isEmpty(), 16000);
        const auto fresh = source();
        QVERIFY(fresh["app"] == row["app"] && fresh["id"] == row["id"] &&
                fresh["display"] == row["display"] && fresh["track"] != row["track"]);
        v.selectEntry({{"id", fresh["id"].toInt()}, {"app", app}});
        QVERIFY(ack(v.activationOp, true));
      }
      QCOMPARE(source()["id"], row["id"]);
      QVERIFY(ack(send(source(), "L;"), true));
    }
    QVERIFY(click("断开"));
    QTRY_VERIFY(!v.busy() && v.agents.empty() && v.sources.isEmpty());
    QVERIFY(v.devices().first().toMap()["saved"].toBool());
    v.settings.sync();
    QCOMPARE(v.settings.status(), QSettings::NoError);
    identity = std::move(v.memoryKey);
    QVERIFY2(warnings.empty(), qPrintable(warnings.join("\n")));
  }
}
