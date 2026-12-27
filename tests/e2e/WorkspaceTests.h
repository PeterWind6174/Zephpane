#pragma once
// Included by the fixture-only QtTest target. No connection, native
// registrations, desktop capture or user preferences in this test.
void ViewerTests::workspace() {
  Viewer v;
  v.timer.stop();
  {
    const auto lan = "lan-" + QString(32, 'a'), account = "account-" + QString(64, 'f');
    auto &groups = v.groupBook;
    QCOMPARE(groups.accountKey(QString(64, 'F')), account);
    QVERIFY(groups.accountKey(QString(63, 'F') + "/").isEmpty());
    QVERIFY(groups.accountKey("").isEmpty());
    QVERIFY(groups.save("Office"));
    QVERIFY(!groups.save(" office "));
    QVERIFY(groups.save("Lab"));
    QVERIFY(groups.move("Lab", -1));
    QVERIFY(!groups.assign({lan, "unsafe/key"}, "Lab"));
    QVERIFY(groups.nameFor(lan).isEmpty());
    QVERIFY(groups.assign({lan, groups.accountKey(QString(64, 'F'))}, "Lab"));
    QVERIFY(groups.save("研究", "Lab"));
    const auto peer = "peer-" + QString(64, 'b');
    QVERIFY(groups.setSortOrder("name"));
    QVERIFY(!groups.setSortOrder("invalid"));
    QVERIFY(!groups.editPeer(lan, "Mac", true));
    QVERIFY(groups.editPeer(peer, "Office Mac", true));
    DeviceGroups afterRestart;
    afterRestart.bind(v.settings);
    QCOMPARE(afterRestart.sortOrder(), "name");
    QCOMPARE(afterRestart.localCards()[peer].toMap()["label"], "Office Mac");
    QVERIFY(afterRestart.localCards()[peer].toMap()["pinned"].toBool());
    groups.unassign(peer);
    QVERIFY(groups.localCards().isEmpty());
    QVERIFY(groups.setSortOrder("recent"));
    QCOMPARE(afterRestart.names().front(), "研究");
    QCOMPARE(afterRestart.nameFor(account), "研究");
    QCOMPARE(afterRestart.nameFor(lan), "研究");
    QVERIFY(groups.remove("研究"));
    QVERIFY(groups.nameFor(account).isEmpty());
    groups.reset();
  }
  DesktopShell shell(v);
  QQmlApplicationEngine engine;
  QStringList warnings;
  connect(&engine, &QQmlEngine::warnings, &engine,
          [&](const QList<QQmlError> &items) {
            for (const auto &item : items)
              warnings << item.toString();
          });
  engine.setInitialProperties({{"session", QVariant::fromValue(&v)},
                               {"shell", QVariant::fromValue(&shell)}});
  engine.load(QUrl("qrc:/ui/Main.qml"));
  QVERIFY(!engine.rootObjects().isEmpty());
  auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
  QVERIFY(w);
  QTRY_VERIFY(w->isExposed());
  v.setPreference("reduceMotion", true);
  v.setPreference("theme", "light");
  auto directory = qEnvironmentVariable("ZP_CAPTURE_WORKSPACE");
  auto capture = [&](QString name) {
    QTest::qWait(28);
    const auto image = w->grabWindow();
    QVERIFY(!image.isNull());
    if (!directory.isEmpty())
      QVERIFY(image.save(directory + "/" + name + ".png"));
  };
  capture("start");
  {
    auto *sheet = w->findChild<QQuickWindow *>("desktopReturnWindow");
    QVERIFY(sheet && !sheet->isVisible());
    v.desktopPause.emplace(Viewer::DesktopPause{});
    emit v.changed();
    QTRY_VERIFY(sheet->isExposed());
    auto *go = sheet->findChild<QQuickItem *>("resumeDesktop");
    auto *end = sheet->findChild<QQuickItem *>("endDesktopWait");
    auto *time = sheet->findChild<QQuickItem *>("desktopCountdown");
    QVERIFY(time && time->isVisible());
    QVERIFY(go && !go->isEnabled() && end && end->isEnabled());
    for (const auto &lang : {"zh-Hans", "zh-Hant", "en"}) {
      v.setPreference("language", lang);
      for (const auto &theme : {"light", "dark"}) {
        v.setPreference("theme", theme);
        for (int i = 0; i != 3; ++i) {
          v.desktopPause->ticket = i ? "fixture" : "";
          v.desktopPause->submitted = i == 2;
          v.desktopPause->grant.deadline = QDeadlineTimer(i ? 12000 : 120000);
          emit v.changed();
          QTest::qWait(25);
          QCOMPARE(go->isEnabled(), i == 1);
          QCOMPARE(time->isVisible(), i != 2);
          if (i != 2) {
            QCOMPARE(time->property("seconds").toInt(), i ? 12 : 120);
            QVERIFY(!time->property("truncated").toBool());
            QVERIFY(time->mapToScene(QPointF(time->width(), 0)).x() < sheet->width());
          }
          const auto pos = go->mapToScene(QPointF(0, 0));
          const auto other = end->mapToScene(QPointF(0, 0));
          if (!directory.isEmpty())
            QVERIFY(sheet->grabWindow().save(
                directory + QString("/pause-%1-%2-%3.png").arg(lang).arg(theme).arg(i)));
          QVERIFY(pos.x() > other.x() + end->width() &&
                  pos.x() + go->width() < sheet->width() &&
                  pos.y() + go->height() < sheet->height());
        }
      }
    }
    v.desktopPause.reset();
    v.lockReturn = Viewer::LockReturn{Viewer::Reconnect{}, QStringLiteral("Office PC")};
    for (const auto &lang : {"zh-Hans", "zh-Hant", "en"}) {
      v.setPreference("language", lang);
      emit v.changed();
      QTRY_COMPARE(v.desktopState(), "locked");
      QVERIFY(go->isEnabled() && end->isEnabled() && time->isVisible());
      QCOMPARE(v.desktopDevice(), "Office PC");
      QCOMPARE(go->property("text").toString(), QString(lang) == "en" ? "Reconnect" :
          QString(lang) == "zh-Hans" ? "重新连接" : "重新連線");
      QTRY_VERIFY(go->mapToScene(QPointF(0, 0)).x() >
                  end->mapToScene(QPointF(end->width(), 0)).x());
    }
    QVERIFY(sheet->close());
    QVERIFY(v.desktopState().isEmpty());
    QCOMPARE(v.desktopSeconds(), 0);
    QTRY_VERIFY(!sheet->isVisible());
    v.desktopNotice = true;
    emit v.changed();
    QTRY_VERIFY(sheet->isVisible());
    QVERIFY(sheet->close());
    QTRY_VERIFY(!sheet->isVisible());
    // The offscreen shell has no Cocoa attachment. Mirror the explicit
    // workspace activation that DesktopShell::show performs on a real Mac.
    w->requestActivate();
    QTRY_VERIFY(w->isActive());
    v.setPreference("language", "zh-Hans");
    v.setPreference("theme", "light");
  }
  const QString mock(64, 'B');
  v.peerKey = mock;
  const auto labKey = v.deviceKey();
  v.peerKey.clear();
  const auto record = "devices/" + labKey;
  QVariantMap card{{"name", "Windows · Lab PC"}, {"key", labKey}, {"group", "Office"},
                   {"publicKey", mock}, {"listen", true}, {"hostEndpoint", "192.0.2.1:48730"},
                   {"last", QDateTime::currentMSecsSinceEpoch()}, {"trusted", true},
                   {"trustScope", int(zeph::standard)}, {"trustDays", 30},
                   {"trustSince", zeph::utcSeconds()}, {"view", "desktop"}};
  v.setPreference("lanKey", true);
  v.settings.setValue(record, card);
  emit v.devicesChanged();
  auto findItem = [&](auto &&self, QQuickItem *parent, const QString &name) -> QQuickItem * {
    if (parent->objectName() == name)
      return parent;
    for (auto *item : parent->childItems())
      if (auto *found = self(self, item, name))
        return found;
    return nullptr;
  };
  auto *page = w->findChild<QQuickItem *>("dashboard");
  QVERIFY(page);
  QTRY_VERIFY(!page->property("showPairing").toBool());
  capture("trusted-list");
  {
    auto *heading = findItem(findItem, page, "lanDevice0Heading");
    QVERIFY(heading && heading->isVisible());
    QTest::mouseClick(w, Qt::RightButton, {}, heading->mapToScene(heading->boundingRect().center()).toPoint());
    auto action = [&](const QString &suffix) { return findItem(findItem, w->contentItem(), "lanMore0" + suffix); };
    QTRY_VERIFY(action("Rename") && action("Rename")->isVisible());
    capture("device-actions");
    QVERIFY(QMetaObject::invokeMethod(action("Rename"), "click"));
    QTRY_VERIFY(action("Name") && action("Name")->hasActiveFocus());
    QCOMPARE(action("Name")->property("text").toString(), card.value("name").toString());
    action("Name")->setProperty("text", "temporary edit");
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(!action("Name") || !action("Name")->isVisible());
    QCOMPARE(v.settings.value(record).toMap().value("name"), card.value("name"));
  }
  // A verified device may come online as the user clicks its card. Updating
  // the status label must not cancel a click or move focus to a different PC.
  {
    QPointer<QQuickItem> details = findItem(findItem, page, "deviceDetails");
    QVERIFY(details && details->isVisible());
    const auto pos = details->mapToScene(details->boundingRect().center()).toPoint();
    QTest::mousePress(w, Qt::LeftButton, {}, pos);
    QVERIFY(details && details->property("pressed").toBool());
    v.presence[labKey] = {1, "192.0.2.1:48730", QDeadlineTimer(5500)};
    emit v.devicesChanged();
    QTest::qWait(35);
    const bool held = details && details->property("pressed").toBool();
    QTest::mouseRelease(w, Qt::LeftButton, {}, pos);
    QVERIFY2(held, "presence beacon cancelled the click");
    QTRY_COMPARE(page->property("detailsKey").toString(), labKey);
    auto *header = findItem(findItem, page, "lanDevice0");
    QVERIFY(header && header->property("subtitle").toString().contains("在线"));
    v.presence.remove(labKey);
    emit v.devicesChanged();

    // In contrast, a change in who or what the button would act on must
    // invalidate the press, even though the number of cards stays the same.
    QTest::qWait(30);
    QPointer<QQuickItem> control = findItem(findItem, page, "controlDevice");
    QVERIFY(control && control->isVisible());
    const auto point = control->mapToScene(control->boundingRect().center()).toPoint();
    QTest::mousePress(w, Qt::LeftButton, {}, point);
    QVERIFY(control && control->property("pressed").toBool());
    auto restricted = card;
    restricted["trustScope"] = int(zeph::viewingRights);
    v.settings.setValue(record, restricted);
    emit v.devicesChanged();
    QTest::qWait(35);
    const bool cancelled = !control || !control->property("pressed").toBool();
    QTest::mouseRelease(w, Qt::LeftButton, {}, point);
    QVERIFY(cancelled && !v.busy());
    auto *changed = findItem(findItem, page, "controlDevice");
    QVERIFY(changed && changed->property("text").toString() == "申请控制");
    v.settings.setValue(record, card);
    emit v.devicesChanged();
  }
  capture("trusted-details");
  {
    auto *request = findItem(findItem, page, "requestExtras");
    QVERIFY(request && request->isVisible());
    QVERIFY(QMetaObject::invokeMethod(request, "click"));
    auto bit = [&](uint mask) { return findItem(findItem, w->contentItem(), "oncePermission" + QString::number(mask)); };
    QTRY_VERIFY(bit(zeph::ClipFile) && bit(zeph::ClipFile)->isVisible());
    QVERIFY(QMetaObject::invokeMethod(bit(zeph::ClipFile), "click"));
    QVERIFY(bit(zeph::FileSend)->property("on").toBool() && bit(zeph::FileReceive)->property("on").toBool());
    QVERIFY(QMetaObject::invokeMethod(bit(zeph::FileReceive), "click"));
    QVERIFY(!bit(zeph::ClipFile)->property("on").toBool());
    capture("request-once");
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(!bit(zeph::ClipFile) || !bit(zeph::ClipFile)->isVisible());
    QVERIFY(!v.busy());
    QCOMPARE(v.settings.value(record).toMap(), card);
  }
  {
    auto soon = card;
    const qint64 deadline = zeph::utcSeconds() + 2;
    soon["trustSince"] = deadline - 30 * 86400;
    soon["trustScope"] = int(zeph::standard | zeph::Audio | zeph::ClipText);
    v.settings.setValue(record, soon);
    emit v.devicesChanged();
    auto *permissions = findItem(findItem, page, "devicePermissions");
    QVERIFY(permissions && permissions->isVisible());
    QVERIFY(QMetaObject::invokeMethod(permissions, "click"));
    auto label = [&]() {
      auto *info = findItem(findItem, page, "deviceTrustLimit");
      return info ? info->property("text").toString() : QString();
    };
    QVERIFY(label().contains(QDateTime::fromSecsSinceEpoch(deadline)
                                 .toString("yyyy/MM/dd hh:mm")));
    auto extras = [&]() {
      auto *line = findItem(findItem, page, "deviceSavedExtras");
      return line && line->isVisible() ? line->property("text").toString()
                                       : QString();
    };
    QVERIFY(extras().contains("声音") && extras().contains("剪贴板文字") &&
            !extras().contains("剪贴板图片"));
    capture("trust-extras");
    QTRY_VERIFY_WITH_TIMEOUT(label().contains("本次需在 Windows 确认"), 4800);
    QVERIFY(extras().isEmpty() && !v.busy());
    QVERIFY(!v.devices().first().toMap()["saved"].toBool());
    capture("trust-ended");
    soon["trustDays"] = -1;
    v.settings.setValue(record, soon);
    emit v.devicesChanged();
    QTRY_VERIFY(label().contains("长期信任"));
    v.setPreference("lanKey", false);
    QTRY_VERIFY(extras().isEmpty());
    v.setPreference("lanKey", true);
  }
  card["view"] = "hd";
  v.settings.setValue(record, card);
  emit v.devicesChanged();
  capture("last-hd");
  auto *views = findItem(findItem, page, "deviceViews");
  QVERIFY(views && QMetaObject::invokeMethod(views, "picked", Q_ARG(QVariant, QVariant("desktop"))));
  QCOMPARE(views->property("current").toString(), "desktop");
  capture("last-hd-override");
  auto *details = findItem(findItem, page, "deviceDetails");
  QVERIFY(details && QMetaObject::invokeMethod(details, "click"));
  QVERIFY(!views->isVisible());
  QVERIFY(QMetaObject::invokeMethod(details, "click"));
  QCOMPARE(views->property("current").toString(), "desktop");
  card["view"] = "desktop";
  v.settings.setValue(record, card);
  emit v.devicesChanged();
  auto *picker = w->findChild<QObject *>("viewerCommands");
  auto *field = w->findChild<QQuickItem *>("paletteQuery");
  QVERIFY(picker && field);
  shell.show(10);
  QTRY_VERIFY(field->hasActiveFocus());
  field->setProperty("text", "Lab PC");
  auto paletteActions = [&] {
    QStringList order;
    const auto rows = picker->property("results").value<QJSValue>().toVariant().toList();
    for (const auto &row : rows)
      order << row.toMap()["kind"].toString();
    return order.join("/");
  };
  QTRY_COMPARE(paletteActions(), "device/control/watch");
  capture("trusted-actions");
  card["trustScope"] = int(zeph::viewingRights);
  v.settings.setValue(record, card);
  emit v.devicesChanged();
  QTRY_COMPARE(paletteActions(), "device/watch");
  QTest::keyClick(w, Qt::Key_Escape);
  QTRY_VERIFY(!picker->property("visible").toBool());
  v.forget(labKey);
  v.setPreference("lanKey", false);
  page->setProperty("detailsKey", "");
  QVERIFY(!v.busy() && !v.connected());
  auto *address = w->findChild<QQuickItem *>("pairAddress");
  QVERIFY(address);
  auto dashboard = w->findChild<QQuickItem *>("dashboard");
  QVERIFY(dashboard);
  auto origin = w->findChild<QQuickItem *>("serverUrl");
  QVERIFY(origin);
  QVERIFY(QMetaObject::invokeMethod(dashboard, "showAccount"));
  QTRY_VERIFY(origin->isVisible() && !address->isVisible());
  capture("server-start");
  v.accountDomain = "test-only";
  v.accountStatus(
      R"({"state":"online","device":"me","key":"example","devices":[{"device":"other","name":"Lab PC","state":"active","online":true,"public_key":"fixture"}]})");
  QVERIFY(v.account()["devices"].toList().size() == 1);
  v.accountInfo.clear();
  v.accountDomain.clear();
  v.note.clear();
  emit v.changed();
  w->setProperty("section", 0);
  QVERIFY(QMetaObject::invokeMethod(dashboard, "addDevice"));
  auto *manual = w->findChild<QQuickItem *>("manualPairing");
  QVERIFY(manual);
  QTRY_VERIFY(manual->isVisible() && manual->isEnabled());
  QVERIFY(!address->isVisible() && !origin->isVisible());
  auto *manualAccess = QAccessible::queryAccessibleInterface(manual);
  QVERIFY(manualAccess && manualAccess->actionInterface());
  QSignalSpy manualDown(manual, SIGNAL(pressed()));
  QSignalSpy manualClick(manual, SIGNAL(clicked()));
  manualAccess->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
  QTRY_VERIFY(address->isVisible() && !origin->isVisible());
  QCOMPARE(manualDown.size(), 1);
  QCOMPARE(manualClick.size(), 1);
  address->forceActiveFocus();
  QTest::keyClick(w, Qt::Key_Tab);
  QVERIFY(w->activeFocusItem() && w->activeFocusItem() != address);
  QTest::keyClick(w, Qt::Key_Escape);
  QTRY_VERIFY(!address->isVisible());
  shell.show(10);
  auto *search = w->findChild<QQuickItem *>("paletteQuery");
  QVERIFY(search);
  QTRY_VERIFY(search->hasActiveFocus());
  QTest::keyClick(w, Qt::Key_A);
  QTest::keyClick(w, Qt::Key_G);
  QTest::keyClick(w, Qt::Key_E);
  capture("search");
  QTest::keyClick(w, Qt::Key_Return);
  QTRY_COMPARE(w->property("section").toInt(), 2);
  v.epoch = 21;
  v.isFusion = true;
  v.rights = zeph::standard | zeph::Layout | zeph::Inspect | zeph::Automate |
             zeph::CaptureWindow | zeph::Background;
  v.device = "fixture";
  v.endpoint = "listen@127.0.0.1:48730";
  v.saveDevice("Lab PC", "Design");
  QCOMPARE(v.deviceGroup(), "Design");
  v.displayedScreen = "HP";
  v.path = "host/udp";
  v.note = "融合视图";
  v.displays = {"HP", "HD"};
  v.displayInfo["HP"] = {{"display", "HP"},
                         {"width", 2560},
                         {"height", 1440},
                         {"dpi", 96},
                         {"primary", true}};
  v.displayInfo["HD"] = {{"display", "HD"},
                         {"width", 3024},
                         {"height", 1890},
                         {"dpi", 144},
                         {"virtualScreen", true}};
  v.catalogItem({{"app", "A"}, {"title", "计算器"}, {"launchable", true}});
  v.catalogItem({{"app", "B"}, {"title", "Editor"}, {"launchable", true}});
  v.catalogItem({{"app", "C"}, {"title", "Paint"}, {"launchable", true}});
  for (int i = 1; i <= 7; ++i) {
    v.sources[i] = {{"app", i == 1 ? "A" : "B"},
                    {"id", i},
                    {"epoch", 21},
                    {"track", i + 100},
                    {"geometry", 1},
                    {"title", i == 1   ? "计算器"
                              : i == 7 ? QString(170, 'a')
                                       : "Example"},
                    {"display", "HP"},
                    {"dpi", 96},
                    {"width", 1200},
                    {"height", 780},
                    {"inspectable", true}};
  }
  emit v.changed();
  auto *capturePermission = w->findChild<QQuickItem *>("clientCapture");
  QVERIFY(capturePermission);
  QTRY_VERIFY(capturePermission->isVisible() && capturePermission->isEnabled());
  auto *access = QAccessible::queryAccessibleInterface(capturePermission);
  QVERIFY(access && access->actionInterface());
  QCOMPARE(access->role(), QAccessible::CheckBox);
  QVERIFY(access->state().checkable && !access->state().checked);
  auto *actions = access->actionInterface();
  const QString toggle = QAccessibleActionInterface::toggleAction();
  QVERIFY(actions->actionNames().contains(toggle));
  actions->doAction(toggle);
  QTRY_VERIFY(capturePermission->property("on").toBool() &&
              access->state().checked);
  actions->doAction(QAccessibleActionInterface::pressAction());
  QTRY_VERIFY(!capturePermission->property("on").toBool() &&
              !access->state().checked);
  v.rights &= ~zeph::CaptureWindow;
  emit v.changed();
  QTRY_VERIFY(!capturePermission->isEnabled());
  actions->doAction(toggle);
  QVERIFY(!capturePermission->property("on").toBool());
  v.rights |= zeph::CaptureWindow;
  emit v.changed();
  v.sources[1]["movable"] = true;
  v.sources[2]["movable"] = true;
  v.sources[2]["owner"] = 1;
  v.isFusion = false;
  emit v.changed();
  v.switchMode();
  QCOMPARE(v.choiceEpoch, 0u);
  QCOMPARE(v.fusionTarget(), "standard");
  v.planFusion(true);
  QCOMPARE(v.choiceEpoch, 21u);
  capture("choose-fusion");
  QVERIFY(!v.chooseFusion("HP"));
  auto *standard = w->findChild<QQuickItem *>("standardFusion");
  QVERIFY(standard);
  QVERIFY(QMetaObject::invokeMethod(standard, "click"));
  QTRY_COMPARE(v.fusionTarget(), "standard");
  QVERIFY(!v.chooseFusion("HD"));
  const auto originalSection = w->property("section");
  v.planFusion(false);
  auto *applyHd = w->findChild<QQuickItem *>("applyHdFusion");
  QTRY_VERIFY(applyHd && applyHd->isVisible() && applyHd->isEnabled());
  QCOMPARE(w->property("section"), originalSection);
  QCOMPARE(v.fusionTarget(), "standard");
  QVERIFY(QMetaObject::invokeMethod(applyHd, "click"));
  QTRY_COMPARE(v.fusionTarget(), "HD");
  QVERIFY(!applyHd->isVisible());
  v.isFusion = true;
  QCOMPARE(v.fusionTarget(), "HD");
  QCOMPARE(v.nextMovable("HP"), 0);
  QCOMPARE(v.nextMovable("HD"), 1);
  v.appPreference("A", "skipHD", true);
  QCOMPARE(v.nextMovable("HD"), 0);
  auto confirm = [&](int op, bool ok) {
    v.confirmLayout({{"op", op}, {"ok", ok}, {"action", "layout"}});
  };
  v.layoutChoices["A"] = {91, v.epoch, false};
  confirm(91, false);
  QCOMPARE(v.nextMovable("HD"), 0);
  v.layoutChoices["A"] = {92, v.epoch - 1, false};
  confirm(92, true);
  QCOMPARE(v.nextMovable("HD"), 0);
  v.layoutChoices["A"] = {93, v.epoch, false};
  confirm(91, true);
  QCOMPARE(v.nextMovable("HD"), 0);
  confirm(93, true);
  QCOMPARE(v.nextMovable("HD"), 1);
  v.layoutChoices["A"] = {94, v.epoch, true};
  v.appPreference("A", "skipHD", false);
  confirm(94, true);
  QCOMPARE(v.nextMovable("HD"), 1);
  v.considered.insert(1);
  QCOMPARE(v.nextMovable("HD"), 0);
  v.considered.clear();
  v.suspended = true;
  QCOMPARE(v.nextMovable("HD"), 0);
  v.suspended = false;
  v.isPreview = true;
  QCOMPARE(v.nextMovable("HD"), 0);
  v.isPreview = false;
  v.localRestore = true;
  QCOMPARE(v.nextMovable("HD"), 0);
  v.localRestore = false;
  v.device = "elsewhere";
  QVERIFY(v.fusionTarget().isEmpty());
  v.device = "fixture";
  v.catalogItem(
      {{"app", "A"},
       {"title", "../../ A:计算器"},
       {"launchable", true},
       {"icon", QString::fromLatin1(QByteArray(4096, char(255)).toBase64())}});
  QVERIFY(v.createShortcut("not-allowed").isEmpty());
  const auto shortcut = v.createShortcut("A");
  QVERIFY(!shortcut.isEmpty());
  QCOMPARE(v.createShortcut("A"), shortcut);
  QTRY_VERIFY_WITH_TIMEOUT(v.validShortcut(shortcut), 6000);
  QCOMPARE(v.shortcuts().size(), 1);
  auto file = v.shortcutFile(shortcut);
  QVERIFY(file.startsWith(v.bundles.path() + "/Applications/Zephpane/"));
  QVERIFY(!file.contains(".."));
  QVERIFY(QFileInfo::exists(QFileInfo(file).dir().filePath("App.icns")));
  QFile target(file);
  QVERIFY(target.open(QIODevice::ReadOnly));
  auto ids = QJsonDocument::fromJson(target.readAll()).object();
  target.close();
  QCOMPARE(ids.size(), 2);
  QCOMPARE(ids["device"].toString(), v.deviceKey());
  QCOMPARE(ids["app"].toString().size(), 32);
  auto launcher =
      QFileInfo(file).dir().absoluteFilePath("../MacOS/ZephpaneShortcut");
  QCOMPARE(QProcess::execute(launcher, {"--check"}), 0);
  QSignalSpy launchRequest(&v, &Viewer::shortcutRequested);
  v.requestShortcut(file + ".other");
  v.requestShortcut(file + "/../../MacOS/ZephpaneShortcut");
  QCOMPARE(launchRequest.size(), 0);
  v.requestShortcut(file);
  QCOMPARE(launchRequest.size(), 1);
  QVERIFY(v.requestedApp().isEmpty());
  {
    const auto title = v.settings.value("shortcuts/" + shortcut).toMap()["title"].toString();
    v.libraryRequest = {v.deviceKey(), ids["app"].toString(), title, QDeadlineTimer(3000), shortcut};
    QVERIFY(v.matchesLaunchShortcut("A"));
    const auto original = v.apps.value("A");
    v.apps["A"]["title"] = "Other editor";
    QVERIFY(!v.matchesLaunchShortcut("A"));
    v.apps["A"] = original;
    QVERIFY(!v.matchesLaunchShortcut("other"));
    v.cancelLibraryLaunch();
  }
  QTest::keyClick(w, Qt::Key_Escape);
  QVERIFY(v.agents.empty());
  QVERIFY(v.pendingActivation.isEmpty());
  v.device = "second";
  QCOMPARE(v.openShortcut(shortcut), "different");
  v.device = "fixture";
  auto saved = v.rights;
  v.rights = 0;
  QCOMPARE(v.openShortcut(shortcut), "blocked");
  v.rights = saved;
  QVERIFY(!v.removeShortcut("../A"));
  QFile foreign(v.bundles.filePath("foreign.zplnk"));
  QVERIFY(foreign.open(QIODevice::WriteOnly));
  foreign.write(QJsonDocument(ids).toJson(QJsonDocument::Compact));
  foreign.close();
  QVERIFY(target.rename(file + ".saved"));
  QVERIFY(QFile::link(foreign.fileName(), file));
  v.requestShortcut(file);
  QCOMPARE(launchRequest.size(), 1);
  QVERIFY(!v.removeShortcut(shortcut));
  QVERIFY(QFile::remove(file));
  QVERIFY(target.rename(file));
  QVERIFY(v.removeShortcut(shortcut));
  QVERIFY(!QFileInfo::exists(file));
  QCOMPARE(v.openShortcut(shortcut), "missing");
  QVERIFY(v.shortcuts().isEmpty());
  v.requestShortcut(file);
  QCOMPARE(launchRequest.size(), 1);
  v.catalogItem({{"app", "A"}, {"title", "计算器"}, {"launchable", true}});
  v.pinApp("A");
  v.remember("A");
  v.appPreference("A", "zoom", 1.25);
  QCOMPARE(v.appPreferences("A")["zoom"].toDouble(), 1.25);
  QCOMPARE(v.appPreferences("B")["zoom"].toDouble(), 1.);
  v.appPreference("A", "zoom", QVariant());
  QCOMPARE(v.appPreferences("A")["zoom"].toDouble(), 1.);
  v.appPreference("A", "windowRate", 60);
  QCOMPARE(v.appPreferences("A")["windowRate"].toInt(), -1); // no personal trust
  shell.show(3);
  auto *preferences = w->findChild<QQuickItem *>("preferencesPage");
  QVERIFY(preferences);
  emit v.desktopDestination("display");
  QCOMPARE(preferences->property("tab").toString(), "display");
  emit v.desktopDestination("sound");
  auto *audioPage = w->findChild<QQuickItem *>("dataPage");
  QVERIFY(audioPage && audioPage->isVisible());
  QCOMPARE(audioPage->property("tab").toInt(), 4);
  emit v.desktopDestination("keyboard");
  QCOMPARE(preferences->property("tab").toString(), "keyboard");
  auto *editor = w->findChild<QQuickItem *>("globalKeys");
  auto *source = w->findChild<QQuickItem *>("macKey");
  auto *targetKey = w->findChild<QQuickItem *>("winKey");
  auto *save = w->findChild<QQuickItem *>("saveBinding");
  QVERIFY(editor && source && targetKey && save);
  editor->setProperty("expanded", true);
  QTRY_VERIFY(source->isVisible() && targetKey->isVisible());
  source->setProperty("text", "Cmd+Q");
  targetKey->setProperty("text", "Alt+S");
  QTRY_COMPARE(editor->property("problem").toString(), "mac");
  QVERIFY(!save->isEnabled());
  source->setProperty("text", "cmd+s");
  targetKey->setProperty("text", "Ctrl+Shift+S");
  QTRY_VERIFY(save->isEnabled());
  QSignalSpy applied(editor, SIGNAL(edit(QString, QVariant)));
  QVERIFY(applied.isValid());
  save->forceActiveFocus();
  QTest::keyClick(w, Qt::Key_Return);
  QCOMPARE(applied.size(), 1);
  const QVariantMap bindings{{"CMD+S", "CTRL+SHIFT+S"}};
  QCOMPARE(v.preferences()["keyBindings"].toMap(), bindings);
  QVERIFY(source->property("text").toString().isEmpty());
  QCOMPARE(v.appPreferences("B")["keyBindings"].toMap(), bindings);
  v.setPreference("keyBindings", QVariantMap{{"CMD+Q", "CTRL+S"}});
  QCOMPARE(v.preferences()["keyBindings"].toMap(), bindings);
  v.appPreference("A", "keyProfile", "terminal");
  v.appPreference("A", "keyBindings", QVariantMap{});
  QCOMPARE(v.appPreferences("A")["keyProfile"].toString(), "terminal");
  QVERIFY(!v.appPreferences("A")["usesGlobalKeys"].toBool());
  QVERIFY(v.appPreferences("A")["keyBindings"].toMap().isEmpty());
  QCOMPARE(v.appPreferences("B")["keyProfile"].toString(), "office");
  v.appPreference("A", "keyProfile", "unknown");
  QCOMPARE(v.appPreferences("A")["keyProfile"].toString(), "terminal");
  v.appPreference("A", "keyProfile", QVariant());
  v.appPreference("A", "keyBindings", QVariant());
  QVERIFY(v.appPreferences("A")["usesGlobalKeys"].toBool());
  QCOMPARE(v.appPreferences("A")["keyProfile"].toString(), "office");
  QCOMPARE(v.appPreferences("A")["keyBindings"].toMap(), bindings);
  targetKey->forceActiveFocus();
  capture("key-bindings");
  if (!directory.isEmpty()) {
    preferences->setProperty("tab", "appearance");
    QTest::qWait(25);
    capture("theme");
    preferences->setProperty("tab", "keyboard");
  }
  {
    const auto original = v.videoView;
    QVariantMap track{{"track", 42}, {"interest", 2}, {"codec", "H.264"}, {"label", "Editor"},
                            {"sourceW", 2560}, {"sourceH", 1440}, {"encoderKbps", 2400}, {"limited", "bandwidth"},
                            {"width", 1920}, {"height", 1080}, {"bytesRate", 160000},
                            {"receivedRate", 57.6}, {"shownRate", 56.4}, {"bufferMs", 11.8},
                            {"rtt", 13.5}, {"lost", 0.005}, {"encodeMs", 3.2}, {"decodeMs", 2.8}};
    v.videoView = {{"fps", 60}, {"fusion", true}, {"controlMs", 17},
                   {"peakShownRate", 56.4}, {"rows", QVariantList{track}},
                   {"series", QVariantList{QVariantMap{{"controlMs", 15}}, QVariantMap{{"controlMs", 22}},
                                           QVariantMap{{"controlMs", 17}}}}};
    emit v.videoChanged();
    QVERIFY(QMetaObject::invokeMethod(preferences, "diagnostics", Q_ARG(int, 0)));
    auto *details = w->findChild<QObject *>("sessionDetails");
    QTRY_VERIFY(details && details->property("visible").toBool());
    QTRY_COMPARE(details->property("observation").toString(), "bandwidth");
    auto focused = track;
    focused["interest"] = 3;
    focused["fixed"] = true;
    focused["track"] = 43;
    v.videoView["rows"] = QVariantList{track, focused};
    emit v.videoChanged();
    QTRY_COMPARE(details->property("observation").toString(), "still");
    focused["popup"] = true;
    v.videoView["rows"] = QVariantList{track, focused};
    emit v.videoChanged();
    QTRY_COMPARE(details->property("observation").toString(), "bandwidth");
    v.videoView["rows"] = QVariantList{track};
    emit v.videoChanged();
    if (!directory.isEmpty())
      capture("overview");
    details->setProperty("page", 1);
    auto expand = [&] { return findItem(findItem, w->contentItem(), "inspectTrack0"); };
    QTRY_VERIFY(expand() && expand()->isVisible());
    QPointer<QQuickItem> button = expand();
    QVERIFY(QMetaObject::invokeMethod(button, "click"));
    QCOMPARE(details->property("expandedTrack").toString(), "42");
    auto *streams = findItem(findItem, w->contentItem(), "diagnosticStreams");
    auto *card = findItem(findItem, w->contentItem(), "streamCard0");
    QVERIFY(streams && card);
    auto *sizes = findItem(findItem, card, "streamSize0");
    auto *targetRate = findItem(findItem, card, "encoderTarget0");
    QVERIFY(sizes && targetRate);
    QCOMPARE(sizes->property("value").toString(), "2560 × 1440 → 1920 × 1080");
    QVERIFY(targetRate->property("value").toString().startsWith("2400 kbps"));
    QVERIFY(!targetRate->property("reason").toString().isEmpty());
    QTRY_VERIFY(card->mapToItem(streams, QPointF{}).y() + qMin(card->height(), streams->height()) <=
                streams->height() + 1);
    v.videoView["fps"] = 30;
    emit v.videoChanged();
    QVERIFY(button && button == expand());
    QVERIFY(details->property("expandedTrack").toString() == "42");
    if (!directory.isEmpty())
      capture("stream-details");
    track["fixed"] = true;
    track["exact"] = 5;
    track["stillRetries"] = 1;
    v.videoView["rows"] = QVariantList{track};
    emit v.videoChanged();
    QTRY_COMPARE(sizes->property("value").toString(), "2560 × 1440");
    QVERIFY(!targetRate->isVisible());
    auto *receipts = findItem(findItem, card, "stillReceipts0");
    QVERIFY(button && button->isVisible() && receipts && receipts->isVisible());
    QCOMPARE(receipts->property("value").toString(), "5 / 1");
    track["fixed"] = false;
    track["width"] = 2560;
    track["height"] = 1440;
    track["limited"] = "none";
    v.videoView["rows"] = QVariantList{track};
    emit v.videoChanged();
    QTRY_COMPARE(targetRate->property("value").toString(), "2400 kbps");
    QVERIFY(targetRate->isVisible() && button == expand());
    QCOMPARE(sizes->property("value").toString(), "2560 × 1440");
    v.videoView = original;
    emit v.videoChanged();
    QTRY_VERIFY(details->property("expandedTrack").toString().isEmpty());
    QVERIFY(QMetaObject::invokeMethod(details, "close"));
  }
  v.setPreference("keyBindings", QVariantMap{});
  editor->setProperty("expanded", false);
  const auto catalog = v.entries();
  QCOMPARE(catalog.size(), 10);
  const auto first = catalog[0].toMap();
  QVERIFY(first["pinned"].toBool());
  QVERIFY(first["open"].toBool());
  QVERIFY(first["keywords"].toString().toLower().contains("jsq"));
  QVERIFY(catalog[1].toMap()["uid"] != first["uid"]);
  v.sources[1]["track"] = 999;
  v.selectEntry(first);
  QVERIFY(!v.closeEntry(first));
  QVERIFY(v.agents.empty());
  v.sources[1]["track"] = 101;
  // Stale, pre-existing and other-app results must never activate a window.
  v.existingAtLaunch.insert(1);
  v.launching = "A";
  v.launchOp = 20;
  QSignalSpy launchProgress(&v, &Viewer::launchActivity);
  v.selectEntry({{"app", "A"}, {"id", 0}});
  QCOMPARE(v.launchOp, 20u);
  QVERIFY(v.existingAtLaunch.contains(1) && launchProgress.isEmpty());
  auto result = [&](int rev, int op, int id) {
    v.receive({{"type", "launchResult"},
               {"revision", rev},
               {"epoch", 21},
               {"op", op},
               {"id", id}});
    QVERIFY(v.agents.empty());
    QVERIFY(v.pendingActivation.isEmpty());
  };
  result(1, 19, 1);
  QCOMPARE(v.launchOp, 20u);
  result(2, 20, 1);
  QCOMPARE(v.launchOp, 0u);
  QCOMPARE(launchProgress.size(), 1);
  QVERIFY(launchProgress.first().last().toBool());
  v.launching = "A";
  v.launchOp = 21;
  result(3, 21, 2);
  QCOMPARE(v.launchOp, 0u);
  v.note = "融合视图";
  // Suggested launches use app catalog names, never the window caption.
  v.remembered = v.personalPair = true;
  const int priorPage = w->property("section").toInt();
  shell.show(0);
  auto *privacySwitch = w->findChild<QQuickItem *>("sessionPrivacy");
  const auto previousPrivacy = v.supportsPrivacy;
  v.supportsPrivacy = true;
  emit v.changed();
  QTRY_VERIFY(privacySwitch && privacySwitch->isVisible() && privacySwitch->isEnabled());
  QVERIFY(!page->property("localList").toBool());
  v.supportsPrivacy = false;
  emit v.changed();
  QTRY_VERIFY(privacySwitch->isVisible() && !privacySwitch->isEnabled());
  QVERIFY(!privacySwitch->property("caption").toString().isEmpty());
  v.supportsPrivacy = previousPrivacy;
  shell.show(priorPage);
  v.rememberLibrary();
  const auto libraryHistory = v.libraryCache.value(v.deviceKey());
  QVERIFY(!libraryHistory.isEmpty());
  for (const auto &row : libraryHistory)
    QVERIFY(row.toMap()["title"] != "Example" && !row.toMap().contains("app"));
  QSignalSpy unlisted(&v, &Viewer::libraryUnavailable);
  const auto prior = libraryHistory.first().toMap();
  v.libraryRequest = {"unrelated", prior["key"].toString(), prior["title"].toString(), QDeadlineTimer(1200)};
  v.activateLibraryRequest();
  QVERIFY(v.requestedApp().isEmpty() && !v.launchOp && unlisted.count() == 1);
  // An app can arrive before its windows. A launch should be held briefly
  // and a user cancellation during that time must not be replayed.
  v.libraryRequest = {v.deviceKey(), prior["key"].toString(), prior["title"].toString(),
                      QDeadlineTimer(5000)};
  const auto previousSources = v.sources;
  v.sources.clear();
  v.activateLibraryRequest();
  QVERIFY(v.libraryRequest.windowGrace && !v.launchOp && !v.requestedApp().isEmpty());
  v.cancelLibraryLaunch();
  v.activateLibraryRequest();
  QVERIFY(!v.launchOp && v.requestedApp().isEmpty() && !v.libraryRequest.windowGrace);
  v.sources = previousSources;
  // A desktop-first handshake may send a catalog before the requested
  // Fusion view. A rejected or superseded switch must not launch later.
  v.isFusion = false;
  v.libraryRequest = {v.deviceKey(), prior["key"].toString(), prior["title"].toString(),
                      QDeadlineTimer(5000)};
  v.fusionIntent = Viewer::FusionIntent{14, QDeadlineTimer(5000)};
  v.activateLibraryRequest();
  QVERIFY(!v.requestedApp().isEmpty() && !v.launchOp && !v.libraryRequest.windowGrace);
  v.stopPendingOpen(true);
  v.stopPendingOpen(true);
  QCOMPARE(unlisted.count(), 2);
  QVERIFY(!v.fusionIntent && v.requestedApp().isEmpty());
  v.isFusion = true;
  v.activateLibraryRequest();
  QVERIFY(!v.launchOp);
  v.remembered = v.personalPair = false;
  const auto key = v.enableAgent("Fixture", true, false, {1});
  QVERIFY(!key.isEmpty());
  QVERIFY(!v.enableAgent("All", false, false, {}).isEmpty());
  emit v.catalogChanged();
  emit v.changed();
  shell.show(2);
  auto *agentSheet = w->findChild<QObject *>("clientConfigSheet");
  auto *agentPage = w->findChild<QQuickItem *>("agentPage");
  QVERIFY(agentSheet && agentPage);
  QVERIFY(QMetaObject::invokeMethod(agentPage, "showConfig", Q_ARG(QString, key)));
  QTRY_VERIFY(agentSheet->property("visible").toBool());
  QVERIFY(shell.copyAgentConfig(key));
  capture("client-config");
  QVERIFY(QMetaObject::invokeMethod(agentSheet, "close"));
  QTRY_VERIFY(!agentSheet->property("visible").toBool());
  shell.show(1);
  auto *query = w->findChild<QQuickItem *>("appSearch");
  auto *list = w->findChild<QQuickItem *>("libraryResults");
  QVERIFY(query && list);
  QTRY_VERIFY(query->hasActiveFocus());
  auto *library = w->findChild<QQuickItem *>("appLibraryRoot");
  auto *guide = w->findChild<QQuickItem *>("fusionGuide");
  auto *emptyApps = w->findChild<QQuickItem *>("emptyApps");
  QVERIFY(library && guide && emptyApps);
  auto *reveal = w->findChild<QQuickItem *>("appRevealDialog");
  QVERIFY(reveal && !reveal->isVisible());
  const auto queryY = query->mapToScene({0, 0}).y();
  v.sources[78] = {{"app", ":Zephpane:WindowsChooser"}, {"systemDialog", true},
                   {"epoch", qint64(v.epoch)}, {"track", 778}, {"dialogForeground", true}};
  QVERIFY(v.hasPendingDialog());
  emit v.catalogChanged();
  QTRY_VERIFY(reveal->isVisible());
  QCOMPARE(query->mapToScene({0, 0}).y(), queryY);
  capture("library-dialog");
  v.sources.remove(78);
  QVERIFY(!v.hasPendingDialog());
  emit v.catalogChanged();
  QTRY_VERIFY(!reveal->isVisible());
  // A background icon may arrive between mouse down and mouse up.
  // Replacing the delegate at that point drops the user's one click.
  {
    auto find = [&](const QString &name) { return findItem(findItem, list, name); };
    QTRY_VERIFY(find("launcherPin0") && find("launcherArtwork0"));
    capture("library-cards");
    QPointer<QQuickItem> pin = find("launcherPin0");
    QPointer<QQuickItem> icon = find("launcherArtwork0");
    QVERIFY(pin->property("selected").toBool());
    const auto point = pin->mapToScene(pin->boundingRect().center()).toPoint();
    QTest::mousePress(w, Qt::LeftButton, {}, point);
    QVERIFY2(pin && pin->property("pressed").toBool(),
             qPrintable(QString("pin press at %1, %2 in %3×%4 grid")
               .arg(point.x()).arg(point.y()).arg(list->width()).arg(list->height())));
    auto app = v.apps.value(first["app"].toString());
    app["icon"] = QString::fromLatin1(QByteArray(4096, char(127)).toBase64());
    v.catalogDirty = false;
    v.catalogItem(app);
    if (v.catalogDirty)
      emit v.catalogChanged();
    QTest::qWait(30);
    const bool held = pin && icon && pin->property("pressed").toBool() &&
                      icon->property("sourceUrl").toString().startsWith("data:image/png;base64,");
    QTest::mouseRelease(w, Qt::LeftButton, {}, point);
    QVERIFY(held);
    const auto pinKey = v.appKey(first["app"].toString()) + "/pin";
    QVERIFY2(!v.settings.value(pinKey).toBool(), "late icon cancelled the click");
    v.pinApp(first["app"].toString());
    QTRY_VERIFY(find("launcherArtwork0"));
    QVERIFY(find("launcherArtwork0")->property("sourceUrl").toString().startsWith("data:image/png;base64,"));
    QTest::mouseClick(w, Qt::RightButton, {}, find("launcherArtwork0")->mapToScene({18, 18}).toPoint());
    auto *contextMenu = w->findChild<QObject *>("appContextMenu");
    QVERIFY(contextMenu);
    QTRY_VERIFY(contextMenu->property("visible").toBool());
    capture("library-actions");
    auto *options = w->findChild<QQuickItem *>("appContextOptions");
    auto *appSheet = w->findChild<QObject *>("appPreferencesSheet");
    QVERIFY(options && appSheet);
    QTest::mouseClick(w, Qt::LeftButton, {}, options->mapToScene(options->boundingRect().center()).toPoint());
    QTRY_VERIFY(!contextMenu->property("visible").toBool());
    QTRY_VERIFY(appSheet->property("visible").toBool());
    auto *livePicture = w->findChild<QQuickItem *>("activeWindowPicture");
    QVERIFY(livePicture);
    const auto savedVideo = v.videoView;
    const auto sendSample = [&](bool still, bool attached) {
      QVariantList tracks{QVariantMap{{"source", 1}, {"track", 999}, {"interest", 3}, {"codec", "VP8"}},
                          QVariantMap{{"source", 2}, {"track", 102}, {"interest", 3}, {"codec", "HEVC"}}};
      if (attached)
        tracks.append(QVariantMap{{"source", 1}, {"track", 101}, {"interest", 3}, {"activityKind", 3},
                                  {"pictureCodec", "H.264"}, {"fixed", still},
                                  {"streamCeiling", 60}, {"shownRate", 28.7}});
      v.videoView = {{"fps", 120}, {"rows", tracks}};
      emit v.videoChanged();
    };
    const auto summary = [&] { return livePicture->property("text").toString(); };
    sendSample(false, true);
    QTRY_VERIFY(summary().contains("H.264") && summary().contains("60 fps") && summary().contains("29 fps"));
    sendSample(true, true);
    QTRY_VERIFY(summary().contains("H.264") && !summary().contains("29 fps"));
    sendSample(false, false);
    QTRY_VERIFY(!summary().contains("H.264") && !summary().contains("VP8") && !summary().contains("HEVC"));
    v.videoView = savedVideo;
    emit v.videoChanged();
    capture("app-options");
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(!appSheet->property("visible").toBool());
    query->forceActiveFocus();
  }
  const auto originalRights = v.rights;
  const auto originalLang = v.preferences()["language"];
  const auto firstLaunch = v.preferences()["firstLaunch"];
  v.setPreference("firstLaunch", false);
  v.sources[1]["restricted"] = true;
  QVERIFY(v.entries().first().toMap()["restricted"].toBool());
  v.sources[1].remove("restricted");
  for (auto lang : {"zh-Hans", "zh-Hant", "en"}) {
    v.setPreference("language", lang);
    v.rights = zeph::Desktop | zeph::Fusion;
    emit v.changed();
    emit v.catalogChanged();
    QTRY_VERIFY(guide->isVisible());
    auto hint = guide->property("text").toString();
    QVERIFY(hint.contains("Mac") && !hint.contains("⌘W"));
    QTRY_COMPARE(list->property("count").toInt(), 2);
    library->setProperty("filter", "open");
    QTRY_COMPARE(list->property("count").toInt(), 7);
    library->setProperty("filter", "launch");
    QTRY_COMPARE(list->property("count").toInt(), 0);
    QTRY_VERIFY(emptyApps->isVisible());
    QVERIFY(emptyApps->property("text").toString().contains("Windows"));
    capture(QString("view-only-%1").arg(lang));
    v.rights |= zeph::Input;
    emit v.changed();
    QTRY_VERIFY(!guide->isVisible());
    QVERIFY(emptyApps->property("text").toString().contains("Windows"));
    v.rights = originalRights;
    emit v.changed();
    emit v.catalogChanged();
    QTRY_COMPARE(list->property("count").toInt(), 3);
    QTRY_VERIFY(!emptyApps->isVisible());
    library->setProperty("filter", "all");
  }
  v.setPreference("language", originalLang);
  v.setPreference("firstLaunch", firstLaunch);
  QTRY_COMPARE(list->property("count").toInt(), 3);
  query->forceActiveFocus();
  // A pinned partial hit can't obscure an exact pinyin alias. Select the
  // second result with a single Down, then remove an explicit choice.
  const auto paint = v.apps.value("C");
  v.catalogItem({{"app", "C"}, {"title", "JSQ Tools"}, {"launchable", true}});
  v.pinApp("C");
  query->setProperty("text", QStringLiteral("ＪＳＱ"));
  QTRY_COMPARE(list->property("count").toInt(), 3);
  QCOMPARE(library->property("active").toInt(), 0);
  QInputMethodEvent preedit("jisuan", {}), cancelPreedit;
  QCoreApplication::sendEvent(query, &preedit);
  QVERIFY(query->property("inputMethodComposing").toBool());
  QTest::keyClick(w, Qt::Key_Down);
  QCOMPARE(library->property("active").toInt(), 0);
  QCoreApplication::sendEvent(query, &cancelPreedit);
  QVERIFY(!query->property("inputMethodComposing").toBool());
  QTest::keyClick(w, Qt::Key_Down);
  QCOMPARE(library->property("active").toInt(), 1);
  QVERIFY(library->property("selectionKey").toString().startsWith("A/"));
  QTest::keyClick(w, Qt::Key_Down);
  QVERIFY(library->property("selectionKey").toString().startsWith("C/"));
  v.catalogItem(paint);
  v.pinApp("C");
  QTRY_COMPARE(library->property("active").toInt(), -1);
  QTest::keyClick(w, Qt::Key_Return);
  QVERIFY(v.agents.empty() && v.pendingActivation.isEmpty() && !v.launchOp);
  query->setProperty("text", "jsq");
  QTRY_COMPARE(list->property("count").toInt(), 2);
  // A pause can arrive while either search surface already has a selection.
  // Enter must neither activate a remote window nor dismiss the palette.
  shell.show(10);
  QTRY_VERIFY(search->hasActiveFocus());
  search->setProperty("text", QStringLiteral("ＪＳＱ"));
  QTRY_COMPARE(paletteActions(), "app/app");
  v.suspended = v.manualPause = true;
  emit v.changed();
  QTest::keyClick(w, Qt::Key_Return);
  QTRY_VERIFY(search->hasActiveFocus());
  QVERIFY(v.agents.empty() && v.pendingActivation.isEmpty());
  capture("paused-search");
  QTest::keyClick(w, Qt::Key_Escape);
  QTRY_VERIFY(!search->hasActiveFocus());
  query->forceActiveFocus();
  QTest::keyClick(w, Qt::Key_Return);
  QVERIFY(v.agents.empty() && v.pendingActivation.isEmpty());
  v.suspended = v.manualPause = false;
  emit v.changed();
  query->setProperty("text", "Example");
  QTRY_COMPARE(list->property("count").toInt(), 5);
  QTest::keyClick(w, Qt::Key_Down);
  QTest::keyClick(w, Qt::Key_Down);
  query->setProperty("text", "");
  QTRY_COMPARE(list->property("count").toInt(), 3);
  for (auto lang : {"zh-Hans", "zh-Hant", "en"}) {
    v.setPreference("language", lang);
    for (int width : {812, 1036}) {
      w->resize(width, width == 812 ? 555 : 706);
      v.setPreference("theme", width == 812 ? "dark" : "light");
      v.setPreference("contrast",
                      width == 812 && QByteArray(lang) == "zh-Hant");
      for (int i = 0; i != 5; ++i) {
        shell.show(i);
        QCOMPARE(w->property("section").toInt(), i);
        capture(QString("%1-%2-%3").arg(lang).arg(width).arg(i));
        if (i == 4) {
          auto *page = w->findChild<QQuickItem *>("dataPage");
          QVERIFY(page);
          page->setProperty("tab", 2);
          capture(QString("%1-%2-clipboard").arg(lang).arg(width));
          page->setProperty("tab", 3);
          capture(QString("%1-%2-tcp").arg(lang).arg(width));
          page->setProperty("tab", 4);
          capture(QString("%1-%2-sound").arg(lang).arg(width));
          page->setProperty("tab", 0);
        }
      }
    }
  }
  v.receive({{"type", "reset"},
             {"revision", 4},
             {"epoch", 22},
             {"mode", "desktop"},
             {"rights", int(v.rights)}});
  QCOMPARE(v.clients().size(), 1);
  QVERIFY(!shell.copyAgentConfig(key));
  QCOMPARE(agentPage->property("expired").toString(), QString("view"));
  QCOMPARE(v.clients().first().toMap()["label"].toString(), "All");
  v.applyAccess({{"rights", int(zeph::standard)}});
  QVERIFY(v.clients().isEmpty());
  v.disconnectHost();
  const auto device = v.devices().first().toMap();
  QVERIFY(!device.contains("endpoint"));
  v.forget(device["key"].toString());
  QVERIFY(v.devices().isEmpty());
  // Stay on Apps during disconnect. Allow the LAN card to settle before
  // another home notification, just as a returning lobby can do.
  v.setPreference("lanKey", true);
  card["personal"] = true;
  card["trustScope"] = int(zeph::personalRights);
  card["trustDays"] = zeph::LocalGrant::indefinite;
  card["view"] = "standard";
  v.settings.setValue(record, card);
  v.epoch = 39;
  v.peerKey = mock;
  v.rights = zeph::personalRights;
  v.isFusion = v.personalPair = v.remembered = true;
  v.catalogItem({{"app", "A"}, {"title", "Calculator"}, {"launchable", true}});
  v.appPreference("A", "windowRate", 60);
  v.appPreference("A", "windowRate", 47);
  v.appPreference("A", "windowQuality", "office");
  v.appPreference("A", "windowQuality", "custom");
  v.appPreference("A", "launchView", "hd");
  QCOMPARE(v.appPreferences("A")["windowRate"].toInt(), 60);
  QCOMPARE(v.appPreferences("A")["windowQuality"].toString(), "office");
  QCOMPARE(v.appPreferences("A")["launchView"].toString(), "hd");
  QCOMPARE(v.appPreferences("B")["windowRate"].toInt(), -1);
  QVERIFY(!v.agentConfiguration("A").contains("macOutput"));
  {
    QScopedValueRollback<decltype(v.sources)> keep(v.sources, {});
    QScopedValueRollback<decltype(v.interest)> interests(v.interest, {});
    for (int id : {20, 21, 22, 23}) {
      v.sources[id] = {{"app", "A"}, {"id", id}, {"track", id + 70},
                       {"epoch", id == 20 ? 38 : 39}, {"width", 650}, {"height", 450},
                       {"popupSurface", id == 21}};
      v.interest[id + 70] = id == 22 ? 1 : 3;
    }
    QCOMPARE(v.appOpenTarget("A", 0), 0);
    v.appPreference("A", "launchAction", "reuse");
    QVERIFY(!v.agentConfiguration("A").contains("launchAction"));
    {
      QScopedValueRollback<QVariantList> monitors(v.localOutputs,
          {QVariantMap{{"key","A"},{"number",5}}, QVariantMap{{"key","B"},{"number",6}}});
      QVariantMap window{{"app","A"},{"id",20},{"open",true},{"session","39"}};
      QVERIFY(!v.moveMacWindow(window, "B")); // old epoch
      window["id"] = 21;
      QVERIFY(!v.moveMacWindow(window, "B")); // popup
      window["id"] = 23;
      QVERIFY(!v.moveMacWindow(window, "B")); // no local picture yet
      QVERIFY(v.appPreferences("A").value("macOutput").toString().isEmpty());
    }
    v.appPreference("A", "launchAction", "invalid");
    QCOMPARE(v.appOpenTarget("A", 0), 23);
    v.sources[23]["restricted"] = true;
    QCOMPARE(v.appOpenTarget("A", 0), 22);
    v.appPreference("A", "launchAction", "new");
    QCOMPARE(v.appOpenTarget("A", 22), 0);
    QScopedValueRollback<bool> once(v.oneTimePair, true);
    QCOMPARE(v.appOpenTarget("A", 22), 22);
  }
  v.restoreAppDefaults("A");
  QCOMPARE(v.appPreferences("A")["launchAction"].toString(), "follow");
  QCOMPARE(v.appPreferences("A")["windowQuality"].toString(), "follow");
  QCOMPARE(v.appPreferences("A")["windowRate"].toInt(), -1);
  QVERIFY(v.canSaveWorkspace());
  const auto member = v.appKey("A").section('/', -1);
  QVERIFY(!v.saveWorkspace("Design", {member, member}));
  QVERIFY(!v.saveWorkspace("Design", {"unlisted"}));
  QVERIFY(v.saveWorkspace("Design", {member}));
  QVERIFY(!v.saveWorkspace("design", {member}));
  QCOMPARE(v.workspaces().size(), 1);
  QVERIFY(v.saveWorkspace("Office", {member}, "Design"));
  QVERIFY(!v.restoreWorkspace("Design"));
  const auto officeChoice = v.workspaces().front().toMap()["choice"].toString();
  QVERIFY(!officeChoice.isEmpty());
  {
    QScopedValueRollback<bool> desktop(v.isFusion, false);
    QVERIFY(!v.canSaveWorkspace() && v.canSwitchWorkspace());
    const auto row = v.workspaces().front().toMap();
    QVERIFY(row["switchView"].toBool() && row["choice"] != officeChoice);
    QVERIFY(!v.restoreWorkspace("Office", {}, officeChoice));
    QVERIFY(!v.restoreWorkspace("Office"));
    QVERIFY(!v.saveWorkspace("Injected", {member}) && !v.removeWorkspace("Office"));
    QScopedValueRollback<bool> readOnly(v.watchOnly, true);
    QVERIFY(!v.canSwitchWorkspace() && v.workspaces().isEmpty());
  }
  {
    QScopedValueRollback<quint64> stale(v.epoch, v.epoch + 1);
    QVERIFY(!v.restoreWorkspace("Office", {}, officeChoice));
  }
  QVERIFY(v.restoreWorkspace("Office", {}, officeChoice));
  QCOMPARE(v.workspaceProgress()["app"].toString(), "Calculator");
  QCOMPARE(v.workspaceProgress()["done"].toInt(), 0);
  QCOMPARE(v.workspaceProgress()["total"].toInt(), 1);
  QVERIFY(!v.restoreWorkspace("Office"));
  v.watchOnly = true;
  QSignalSpy finishedSet(&v, &Viewer::workspaceResult);
  v.workspaceTick();
  QCOMPARE(finishedSet.count(), 1);
  QCOMPARE(finishedSet.takeFirst().last().toInt(), 1);
  QVERIFY(v.workspaceProgress().isEmpty());
  QVERIFY(v.workspaces().isEmpty());
  QVERIFY(!v.launchOp);
  v.watchOnly = false;
  QVERIFY(v.workspaceIssues().isEmpty());
  {
    // A renamed application must not be launched using a stale entry. Let
    // the user retry just one item and keep the other failure visible.
    const auto snapshot = v.apps;
    v.apps.insert("other", {{"title","Notes"}, {"launchable", true}});
    const auto other = v.appKey("other").section('/', -1);
    QVERIFY(v.saveWorkspace("Pair", {member, other}));
    auto *sheet = w->findChild<QObject *>("workspaceSheet");
    QVERIFY(sheet && QMetaObject::invokeMethod(sheet, "manage"));
    const auto pairSet = v.workspaces().first();
    QVERIFY(QMetaObject::invokeMethod(sheet, "edit", Q_ARG(QVariant, pairSet)));
    QVERIFY(QMetaObject::invokeMethod(sheet, "move", Q_ARG(QVariant, QVariant(1)),
                                      Q_ARG(QVariant, QVariant(-1))));
    const auto order = qvariant_cast<QJSValue>(sheet->property("picked")).toVariant().toStringList();
    QCOMPARE(order, QStringList({other, member}));
    QVERIFY(sheet->setProperty("showOrder", false));
    QVERIFY(QMetaObject::invokeMethod(sheet, "clearOrUndo"));
    QVERIFY(qvariant_cast<QJSValue>(sheet->property("picked")).toVariant().toList().isEmpty());
    QVERIFY(QMetaObject::invokeMethod(sheet, "clearOrUndo"));
    QCOMPARE(qvariant_cast<QJSValue>(sheet->property("picked")).toVariant().toStringList(), order);
    QVERIFY(QMetaObject::invokeMethod(sheet, "close"));
    QVERIFY(v.saveWorkspace("Pair", order, "Pair"));
    QCOMPARE(v.workspaces().first().toMap()["keys"].toStringList(), order);
    v.apps["A"]["title"] = "Another program";
    v.apps.remove("other");
    QVERIFY(v.saveWorkspace("Pair", {member, other}, "Pair", true));
    QCOMPARE(v.workspaces().first().toMap()["names"].toStringList(), QStringList({"Calculator", "Notes"}));
    QVERIFY(!v.saveWorkspace("Pair", {member, "unknown"}, "Pair"));
    QVERIFY(v.restoreWorkspace("Pair"));
    v.work.catalog = QDeadlineTimer(0);
    v.workspaceTick();
    v.work.next = QDeadlineTimer(0);
    v.workspaceTick();
    QCOMPARE(v.workspaceIssues().size(), 2);
    QCOMPARE(v.workspaceIssues().first().toMap()["reason"].toString(), "missing");
    QVERIFY(!v.launchOp && !v.retryWorkspaceApp("unrelated"));
    QVERIFY(v.retryWorkspaceApp(other));
    QCOMPARE(v.work.entries.size(), 1);
    QCOMPARE(v.work.entries.front().toMap()["key"].toString(), other);
    v.cancelWorkspace();
    QCOMPARE(v.workspaceIssues().size(), 2);
    QVERIFY(v.removeWorkspace("Pair"));
    QVERIFY(v.workspaceIssues().isEmpty());
    v.apps = snapshot;
  }
  QVERIFY(v.removeWorkspace("Office"));
  QVERIFY(v.workspaces().isEmpty());
  {
    const auto roots = v.sources;
    const QJsonArray frame{123, 0.25, 0.25, 720, 500};
    v.sources[701] = {{"id", 701}, {"app", "A"}, {"width", 1400}, {"height", 900},
                      {"track", 712}, {"geometry", 4}, {"epoch", qint64(v.epoch)}};
    v.workspaceFrames[701] = {{"epoch", qint64(v.epoch)}, {"track", 712}, {"geometry", 4},
                              {"macFrame", frame}};
    const auto setsPath = "workspaces/" + v.deviceKey();
    QVERIFY(v.saveWorkspace("Snap", {member}));
    const auto entries = v.settings.value(setsPath).toList().first().toMap()["entries"].toList();
    QCOMPARE(entries.first().toMap()["frames"].toMap()["0"].toList(), frame.toVariantList());
    const QJsonArray moved{123, 0.5, 0.45, 640, 360};
    v.workspaceFrames[701]["macFrame"] = moved;
    QVERIFY(v.saveWorkspace("Keep", {member}, "Snap"));
    QCOMPARE(v.settings.value(setsPath).toList().first().toMap()["entries"].toList(), entries);
    QVERIFY(v.saveWorkspace("Snap", {member}, "Keep", true));
    const auto revised = v.settings.value(setsPath).toList().first().toMap()["entries"].toList();
    QCOMPARE(revised.first().toMap()["frames"].toMap()["0"].toList(), moved.toVariantList());
    // Save a laptop arrangement, then a docked one. Returning to the first
    // desk must use its own slots even while one window is minimized.
    const auto originalDisplays = v.localOutputs;
    v.localOutputs = {QVariantMap{{"key","laptop"},{"number",123}}};
    QVERIFY(v.saveWorkspace("Desk", {member}));
    auto desk = [&] { return v.workspaces().first().toMap(); };
    QVERIFY(desk()["knownLayout"].toBool());
    const auto single = v.localOutputs;
    v.localOutputs.prepend(QVariantMap{{"key","monitor"},{"number",456}});
    QVERIFY(!desk()["knownLayout"].toBool());
    v.workspaceFrames[701]["macFrame"] = QJsonArray{456, 0.1, 0.3, 1000, 700};
    QVERIFY(v.saveWorkspace("Desk", {member}, "Desk", true));
    QCOMPARE(desk()["layoutCount"].toInt(), 2);
    std::reverse(v.localOutputs.begin(), v.localOutputs.end());
    QVERIFY(desk()["knownLayout"].toBool());
    v.localOutputs = single;
    v.workspaceFrames[701].remove("macFrame");
    QVERIFY(v.saveWorkspace("Desk", {member}, "Desk", true));
    const auto restored = v.settings.value(setsPath).toList().first().toMap()["entries"].toList().first().toMap();
    QCOMPARE(restored["frames"].toMap()["0"].toList(), moved.toVariantList());
    QCOMPARE(restored["outputs"].toMap()["0"].toString(), "laptop");
    QCOMPARE(desk()["layoutCount"].toInt(), 2);
    QVERIFY(v.removeWorkspace("Desk"));
    v.localOutputs = originalDisplays;
    v.workspaceFrames[701]["macFrame"] = moved;
    QVERIFY(v.restoreWorkspace("Snap"));
    v.work.frameWait.emplace(2000);
    v.work.pendingFrames.insert(701);
    auto receipt = v.sources.value(701);
    receipt["serial"] = ++v.workspaceFrameSerial;
    receipt["macFrame"] = moved;
    receipt["left"] = 80;
    receipt["top"] = 910;
    const auto previousFrame = v.settings.value(v.savedFrameKey("A", 0));
    receipt["ok"] = true;
    v.workspaceReceipt("B", receipt);
    QVERIFY(v.work.pendingFrames.contains(701));
    ++v.workspaceFrameSerial;
    v.workspaceReceipt("A", receipt);
    QVERIFY(v.work.pendingFrames.contains(701));
    receipt["serial"] = v.workspaceFrameSerial;
    receipt["ok"] = false;
    v.workspaceReceipt("A", receipt);
    QVERIFY(v.work.pendingFrames.isEmpty() && v.work.refusedPlacement);
    QCOMPARE(v.settings.value(v.savedFrameKey("A", 0)), previousFrame);
    v.work.pendingFrames.insert(701);
    receipt["ok"] = true;
    v.workspaceReceipt("A", receipt);
    QCOMPARE(v.settings.value(v.savedFrameKey("A", 0)).toMap()["bounds"].toList(),
             moved.toVariantList());
    receipt["macFrame"] = frame;
    v.workspaceReceipt("A", receipt);
    QCOMPARE(v.settings.value(v.savedFrameKey("A", 0)).toMap()["bounds"].toList(),
             moved.toVariantList());
    v.work.ticket = v.launchOp = 812;
    v.cancelWorkspace();
    QVERIFY(v.work.name.isEmpty() && !v.launchOp);
    // Updating a visible sibling must not drop a minimized window's saved
    // frame just because only the first snapshot has arrived.
    v.sources[702] = v.sources[701];
    v.sources[702]["id"] = 702;
    v.sources[702]["track"] = 713;
    v.workspaceFrames[702] = {{"epoch", qint64(v.epoch)}, {"track", 713},
                              {"geometry", 4}, {"macFrame", frame}};
    QVERIFY(v.saveWorkspace("Snap", {member}, "Snap", true));
    v.workspaceFrames.remove(702);
    v.workspaceFrames[701]["macFrame"] = frame;
    QVERIFY(v.saveWorkspace("Snap", {member}, "Snap", true));
    const auto updated = v.settings.value(setsPath).toList().first().toMap()["entries"]
                             .toList().first().toMap()["frames"].toMap();
    QCOMPARE(updated["0"].toList(), frame.toVariantList());
    QCOMPARE(updated["1"].toList(), frame.toVariantList());
    v.sources.remove(702);
    v.placement.forget(702);
    // A catalog track alone is not proof that a window is visible. Stop
    // after a close during launch instead of creating another instance.
    QVERIFY(v.restoreWorkspace("Snap"));
    v.work.ticket = 813;
    v.workspaceTick();
    QCOMPARE(v.work.selectedWindow, 701);
    QVERIFY(v.workspaceProgress()["waitingForPicture"].toBool());
    v.sources[701]["track"] = 0;
    v.work.next = QDeadlineTimer(0);
    v.workspaceTick();
    QVERIFY(v.work.frameWait && !v.launchOp);
    v.sources.remove(701);
    v.work.next = QDeadlineTimer(0);
    v.workspaceTick();
    QVERIFY(v.work.name.isEmpty() && !v.launchOp);
    QCOMPARE(v.workspaceIssues().first().toMap()["reason"].toString(), "closed");
    QVERIFY(v.removeWorkspace("Snap"));
    v.workspaceFrames.clear();
    v.placement.forget(701);
    v.sources = roots;
  }
  QVERIFY(v.saveWorkspace("From Home", {member}));
  v.remember("A");
  emit v.changed();
  emit v.catalogChanged();
  shell.show(1);
  auto *savedList = w->findChild<QQuickItem *>("savedAppList");
  QVERIFY(savedList);
  QTRY_VERIFY(!savedList->isVisible());
  v.disconnectHost();
  QTRY_VERIFY(savedList->isVisible());
  QTRY_COMPARE(savedList->property("count").toInt(), 1);
  capture("library-after-close");
  // A change of saved access must also hide the previous launch catalog.
  auto choices = v.libraryDevices();
  QVERIFY(!choices.isEmpty());
  const auto oldCard = choices.first().toMap();
  QCOMPARE(v.libraryDevices(true).size(), 1);
  v.presence[labKey] = {1, "192.0.2.1:48730", QDeadlineTimer(10000)};
  emit v.devicesChanged();
  shell.show(0);
  auto *recentStrip = w->findChild<QQuickItem *>("recentApplications");
  QVERIFY(recentStrip);
  QTRY_VERIFY(recentStrip->isVisible());
  auto *homePage = w->findChild<QQuickItem *>("dashboard");
  QVERIFY(homePage);
  homePage->setProperty("contentY", homePage->property("contentHeight").toInt() - homePage->height());
  capture("device-recent-apps");
  auto *fromHome = w->findChild<QQuickItem *>("recentWorkspaces");
  auto *savedSets = w->findChild<QObject *>("workspaceSheet");
  QVERIFY(fromHome && savedSets);
  auto *switchRecent = w->findChild<QQuickItem *>("chooseRecentDevice");
  QVERIFY(switchRecent && !switchRecent->isVisible());
  {
    const QString another(64, 'D');
    QString second;
    {
      QScopedValueRollback peer(v.peerKey, another);
      second = v.deviceKey();
    }
    auto entry = card;
    entry["name"] = "Office";
    entry["key"] = second;
    entry["publicKey"] = another;
    entry["last"] = 1;
    entry["hostEndpoint"] = "192.0.2.2:48730";
    v.settings.setValue("devices/" + second, entry);
    v.settings.setValue("workspaces/" + second, v.settings.value("workspaces/" + labKey));
    v.presence[second] = {1, "192.0.2.2:48730", QDeadlineTimer(10000)};
    emit v.devicesChanged();
    QTRY_VERIFY(switchRecent->isVisible());
    QTRY_COMPARE(recentStrip->property("deviceId").toString(), oldCard["id"].toString());
    QVERIFY(QMetaObject::invokeMethod(switchRecent, "click"));
    const auto alternate = [&] { return findItem(findItem, w->contentItem(), "pickLibraryDevice1"); };
    QTRY_VERIFY(alternate() && alternate()->isVisible());
    QVERIFY(QMetaObject::invokeMethod(alternate(), "click"));
    QTRY_COMPARE(recentStrip->property("deviceId").toString(), "/" + second);
    QVERIFY(!v.opening());
    emit v.devicesChanged();
    QVERIFY(QMetaObject::invokeMethod(fromHome, "click"));
    QTRY_VERIFY(savedSets->property("opened").toBool());
    QCOMPARE(savedSets->property("target").toString(), "/" + second);
    v.presence.remove(second);
    emit v.devicesChanged();
    QTRY_VERIFY(!savedSets->property("visible").toBool());
    QTRY_VERIFY(!switchRecent->isVisible());
    QCOMPARE(recentStrip->property("deviceId").toString(), oldCard["id"].toString());
    QVERIFY(!v.opening());
    v.forget(second);
  }
  QTRY_VERIFY(fromHome->isVisible());
  QVERIFY(QMetaObject::invokeMethod(fromHome, "click"));
  QTRY_VERIFY(savedSets->property("opened").toBool());
  QCOMPARE(savedSets->property("target").toString(), oldCard["id"].toString());
  QVERIFY(homePage->isVisible() && !v.opening());
  {
    QScopedValueRollback cache(v.libraryCache);
    v.libraryCache.clear();
    auto cold = v.libraryDevices(true);
    QCOMPARE(cold.size(), 1);
    QCOMPARE(cold.first().toMap()["id"], oldCard["id"]);
    QVERIFY(cold.first().toMap()["items"].toList().isEmpty());
    QVERIFY(cold.first().toMap()["workspace"].toBool());
  }
  v.presence.remove(labKey);
  emit v.devicesChanged();
  QTRY_VERIFY(!recentStrip->isVisible());
  QTRY_VERIFY(!savedSets->property("visible").toBool());
  QVERIFY(!v.opening());
  shell.show(1);
  card["trustScope"] = int(zeph::Fusion | zeph::Input);
  v.settings.setValue(record, card);
  emit v.devicesChanged();
  QTRY_COMPARE(savedList->property("count").toInt(), 0);
  QVERIFY(v.libraryDevices(true).isEmpty());
  QVERIFY(!v.connectLibrary(oldCard["id"].toString(), "@start"));
  v.forget(labKey);
  QVERIFY(v.devices().isEmpty());
  QTest::qWait(20);
  QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
}
