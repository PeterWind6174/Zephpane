#pragma once
// Included by the fixture-only QtTest target. No connection, native
// registrations, desktop capture or user preferences in this test.
void ViewerTests::workspace() {
  Viewer v;
  v.timer.stop();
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
    v.dismissDesktop();
    QCOMPARE(v.desktopSeconds(), 0);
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
    auto soon = card;
    const qint64 deadline = zeph::utcSeconds() + 2;
    soon["trustSince"] = deadline - 30 * 86400;
    soon["trustScope"] = int(zeph::standard | zeph::Audio | zeph::ClipText);
    v.settings.setValue(record, soon);
    emit v.devicesChanged();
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
  page->setProperty("chosenView", "desktop");
  capture("last-hd-override");
  page->setProperty("chosenView", "");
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
  dashboard->setProperty("accountMode", true);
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
  dashboard->setProperty("accountMode", false);
  auto *manual = w->findChild<QQuickItem *>("manualPairing");
  QVERIFY(manual);
  QTRY_VERIFY(manual->isVisible() && manual->isEnabled());
  QVERIFY(!address->isVisible() && !origin->isVisible());
  QVERIFY(QMetaObject::invokeMethod(manual, "click"));
  QTRY_VERIFY(address->isVisible() && !origin->isVisible());
  address->forceActiveFocus();
  QTest::keyClick(w, Qt::Key_Tab);
  QVERIFY(w->activeFocusItem() && w->activeFocusItem() != address);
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
  v.planFusion(false);
  QVERIFY(v.chooseFusion("HD"));
  QTest::keyClick(w, Qt::Key_Escape);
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
  shell.show(3);
  auto *preferences = w->findChild<QQuickItem *>("preferencesPage");
  QVERIFY(preferences && preferences->setProperty("tab", "keyboard"));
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
  QVERIFY(v.appPreferences("A")["keyBindings"].toMap().isEmpty());
  QCOMPARE(v.appPreferences("B")["keyProfile"].toString(), "office");
  v.appPreference("A", "keyProfile", "unknown");
  QCOMPARE(v.appPreferences("A")["keyProfile"].toString(), "terminal");
  v.appPreference("A", "keyProfile", QVariant());
  v.appPreference("A", "keyBindings", QVariant());
  QCOMPARE(v.appPreferences("A")["keyProfile"].toString(), "office");
  QCOMPARE(v.appPreferences("A")["keyBindings"].toMap(), bindings);
  targetKey->forceActiveFocus();
  capture("key-bindings");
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
  const auto key = v.enableAgent("Fixture", true, false, {1});
  QVERIFY(!key.isEmpty());
  QVERIFY(!v.enableAgent("All", false, false, {}).isEmpty());
  emit v.catalogChanged();
  emit v.changed();
  shell.show(1);
  auto *query = w->findChild<QQuickItem *>("appSearch");
  auto *list = w->findChild<QQuickItem *>("libraryResults");
  QVERIFY(query && list);
  QTRY_VERIFY(query->hasActiveFocus());
  auto *library = w->findChild<QQuickItem *>("appLibraryRoot");
  auto *guide = w->findChild<QQuickItem *>("fusionGuide");
  auto *emptyApps = w->findChild<QQuickItem *>("emptyApps");
  QVERIFY(library && guide && emptyApps);
  // A background icon may arrive between mouse down and mouse up.
  // Replacing the delegate at that point drops the user's one click.
  {
    auto find = [&](const QString &name) { return findItem(findItem, list, name); };
    QTRY_VERIFY(find("launcherPin0") && find("launcherArtwork0"));
    QPointer<QQuickItem> pin = find("launcherPin0");
    QPointer<QQuickItem> icon = find("launcherArtwork0");
    QVERIFY(pin->property("selected").toBool());
    const auto point = pin->mapToScene(pin->boundingRect().center()).toPoint();
    QTest::mousePress(w, Qt::LeftButton, {}, point);
    QVERIFY(pin && pin->property("pressed").toBool());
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
  QTRY_COMPARE(list->property("count").toInt(), 10);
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
  QTRY_COMPARE(list->property("count").toInt(), 10);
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
  QCOMPARE(v.clients().first().toMap()["label"].toString(), "All");
  v.applyAccess({{"rights", int(zeph::standard)}});
  QVERIFY(v.clients().isEmpty());
  v.disconnectHost();
  const auto device = v.devices().first().toMap();
  QVERIFY(!device.contains("endpoint"));
  v.forget(device["key"].toString());
  QVERIFY(v.devices().isEmpty());
  QTest::qWait(20);
  QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
}
