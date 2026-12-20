#pragma once

// Requires the --layout desktop probe. A second optional hexadecimal token
// selects freshly created QA documents only. Never enumerate titles in logs
// and never send mouse, keyboard or close actions to those real applications.
void ViewerTests::checkLayoutGroup(Viewer &v, int root, int other,
                                   const QJsonObject &origin,
                                   const QString &target,
                                   QMap<quint64, QJsonObject> &acks,
                                   const QString &catalogFixture) {
  const bool fromMenu = !catalogFixture.isEmpty();
  const auto token = fromMenu ? catalogFixture : qEnvironmentVariable("ZP_TEST_TOKEN");
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  const auto title = "Zephpane QA " + token;
  const auto app = origin["app"].toString();
  const auto exe = fromMenu ? "\\ZephpaneSample-" + token + ".exe" : QString("\\desktop_probe.exe");
  QVERIFY(origin["title"] == title && app.endsWith(exe, Qt::CaseInsensitive));
  // A temporary catalog run is strictly limited to the two probe windows
  // and their own children. Never widen it to installed business apps.
  const auto samples = fromMenu ? QString{} : qEnvironmentVariable("ZP_TEST_LAYOUT_SAMPLES");
  QVERIFY(samples.isEmpty() ||
          QRegularExpression("^[a-f0-9]{6,24}$").match(samples).hasMatch());
  auto at = [&](int id) { return v.sources.value(id); };
  auto ready = [&](int id) {
    const auto row = at(id);
    const auto it = v.agents.find(row["app"].toString());
    return !row.isEmpty() && it != v.agents.end() &&
           it->second->displayed.contains(row["track"].toInteger());
  };
  auto accepted = [&](quint64 operation) {
    return operation && QTest::qWaitFor([&] { return acks.contains(operation); }, 6500)
           && acks[operation]["ok"].toBool();
  };
  auto fixture = [&](int id, QString name, QString action, QString marker = {}) {
    auto row = at(id);
    if (!ready(id) || row["title"] != title + name || row["app"] != app ||
        row["display"] != target || (id != root && action != "close"))
      return false;
    QJsonObject command{{"action", action}};
    if (action == "text")
      command["text"] = marker + ";";
    for (auto key : {"id", "track", "geometry"})
      command[key] = row[key];
    return accepted(v.send(command));
  };
  auto child = [&](QString name) {
    for (auto it = v.sources.cbegin(); it != v.sources.cend(); ++it) {
      const auto &row = it.value();
      if (row["app"] == app && row["title"] == title + name &&
          row["display"] == target && row["dpi"].toInt() == 144 &&
          ready(it.key()) && it.key() != root && it.key() != other)
        return it.key();
    }
    return 0;
  };
  auto activate = [&] {
    if (!ready(root) || at(root)["title"] != title || at(root)["app"] != app)
      return false;
    v.selectEntry({{"id", root}, {"app", app}});
    const auto op = v.activationOp;
    return accepted(op) && acks[op]["target"].toInt() == root;
  };
  for (auto [key, suffix] :
       {std::pair{"XP", " external"}, {"N", " sibling"}, {"O", " open"},
        {"A", " save"}}) {
    QVERIFY(activate());
    QTest::qWait(200);
    QVERIFY(fixture(root, {}, "text", key));
    QTRY_VERIFY_WITH_TIMEOUT(child(suffix), 15500);
    const int id = child(suffix);
    const bool sibling = QString(key) == "N";
    QCOMPARE(at(id)["owner"].toInt(), sibling ? 0 : root);
    if (sibling || QString(key) == "XP")
      QVERIFY(at(id)["migrated"].toBool());
    qInfo() << "layout-child" << key << "id" << id << "owner"
            << at(id)["owner"].toInt() << "moved" << at(id)["migrated"].toBool();
    QVERIFY(fixture(id, suffix, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!v.sources.contains(id), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(ready(root), 6000);
  }

  auto same = [&](int id, const QJsonObject &saved) {
    const auto row = at(id);
    for (auto k : {"app", "display", "dpi", "x", "y", "width", "height"})
      if (row[k] != saved[k])
        return false;
    return !row["migrated"].toBool() && ready(id);
  };
  auto large = [&] { return at(root)["width"].toInt() > 1800 && ready(root); };
  // Returning a picker can briefly enable its owner before the nested
  // modal loop has finished. Bring the specific test root forward first.
  QVERIFY(activate());
  QTest::qWait(350);
  QVERIFY(fixture(root, {}, "maximize"));
  QTRY_VERIFY_WITH_TIMEOUT(large(), 8000);
  qInfo() << "layout-max-virtual" << at(root)["width"].toInt();
  QVERIFY(accepted(v.moveToDisplay(root, {})));
  QTRY_VERIFY_WITH_TIMEOUT(same(root, origin), 14000);
  QVERIFY(v.appPreferences(app)["skipHD"].toBool());
  // B is already on the virtual screen. A failed move must not clear A's
  // deliberate decision to stay on the primary screen on the next session.
  const auto denied = v.moveToDisplay(other, target);
  QVERIFY(denied && !accepted(denied) && acks.contains(denied));
  QVERIFY(v.appPreferences(app)["skipHD"].toBool());
  QVERIFY(activate());
  QTest::qWait(350);
  const auto row = at(root);
  QVERIFY(accepted(v.send({{"action", "maximize"}, {"id", root},
                           {"track", row["track"]}, {"geometry", row["geometry"]}})));
  QTRY_VERIFY_WITH_TIMEOUT(large(), 8000);
  QTest::qWait(550);
  const auto maximized = at(root);
  QVERIFY(accepted(v.moveToDisplay(root, target)));
  QTRY_VERIFY_WITH_TIMEOUT(large() && at(root)["display"] == target, 14000);
  QVERIFY(!v.appPreferences(app)["skipHD"].toBool());
  qInfo() << "layout-maximized" << maximized["width"].toInt() << at(root)["width"].toInt();
  const auto display = v.displayInfo.value(target);
  auto within = [&](int id) {
    auto box = [](const QJsonObject &s) {
      return QRect(s["x"].toInt(), s["y"].toInt(),
                   s["width"].toInt(), s["height"].toInt());
    };
    return box(display).adjusted(-2, -2, 2, 2).contains(box(at(id)));
  };
  QMap<int, QJsonObject> moved;
  if (!samples.isEmpty()) {
    for (auto prefix : {"ZPCode", "ZPEdge", "ZPWord", "ZPExcel", "ZPPPT"}) {
      const auto label = QString(prefix) + samples;
      int id = 0;
      for (auto it = v.sources.cbegin(); it != v.sources.cend(); ++it) {
        const auto &s = it.value();
        if (s["title"].toString().startsWith(label) &&
            s["display"] == origin["display"] && s["movable"].toBool() &&
            !s["owner"].toInt() && !s["restricted"].toBool())
          id = it.key();
      }
      const auto before = at(id);
      if (!id || !ready(id) ||
          std::any_of(v.sources.cbegin(), v.sources.cend(), [&](const auto &s) {
            return s["app"] == before["app"] && s["id"].toInt() != id;
          })) {
        qInfo() << "layout-skip" << prefix << "not an isolated ready window";
        continue;
      }
      if (!accepted(v.moveToDisplay(id, target))) {
        qInfo() << "layout-refused" << prefix;
        continue;
      }
      moved[id] = before;
      QTRY_VERIFY_WITH_TIMEOUT(ready(id) && at(id)["migrated"].toBool() &&
                              at(id)["display"] == target &&
                              at(id)["dpi"].toInt() == 144, 16000);
      qInfo() << "layout-app" << prefix << before["width"].toInt()
              << before["height"].toInt() << "to" << at(id)["width"].toInt()
              << at(id)["height"].toInt();
      QTRY_VERIFY_WITH_TIMEOUT(within(id), 3000);
      if (moved.size() >= 3)
        break;
    }
  }
  QVERIFY(accepted(v.restoreLayout()));
  QTRY_VERIFY_WITH_TIMEOUT(v.layoutDisplay().isEmpty() && same(root, maximized),
                           17000);
  for (auto it = moved.cbegin(); it != moved.cend(); ++it) {
    QTRY_VERIFY_WITH_TIMEOUT(same(it.key(), it.value()), 12500);
    qInfo() << "layout-matched" << it.key();
  }
  const auto zoomed = at(root);
  QVERIFY(accepted(v.send({{"action", "maximize"}, {"id", root},
                           {"track", zoomed["track"]},
                           {"geometry", zoomed["geometry"]}})));
  QTRY_VERIFY_WITH_TIMEOUT(same(root, origin), 11000);
  if (!samples.isEmpty())
    QVERIFY(moved.size() >= 2);
  qInfo() << "layout-group-restored" << moved.size() + 1 << "normal and maximized";
}
