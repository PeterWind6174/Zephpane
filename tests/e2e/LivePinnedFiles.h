#pragma once

// Use only an isolated workspace whose Exchange directory starts empty.
// Launching the Finder target must not imply permission to transmit data.
void ViewerTests::livePinnedFiles() {
  using namespace zeph;
  auto address = qEnvironmentVariable("ZP_TEST_PINNED_ADDRESS");
  if (address.isEmpty())
    QSKIP("Requires a fresh Windows test workspace, Notepad and two manual grants");
  const auto token = qEnvironmentVariable("ZP_TEST_PAIR_TOKEN");
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  QTemporaryDir samples;
  QVERIFY(samples.isValid());
  const auto root = QFileInfo(samples.path()).canonicalFilePath();
  const auto name = "ZPPin" + token + ".txt";
  const auto local = root + "/" + name;
  const auto url = QUrl::fromLocalFile(local);
  auto save = [](QString path, QByteArray bytes) {
    QFile out(path);
    return out.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
           out.write(bytes) == bytes.size() && out.flush();
  };
  const auto marker = QByteArray("Zephpane sample ") + token.toLatin1();
  QVERIFY(save(local, marker));
  Viewer v;
  auto &docs = v.documentCenter;
  v.setPreference("lanKey", true);
  v.setPreference("rememberDevices", true);
  v.setPreference("axEnabled", false);
  v.setPreference("axInput", false);
  v.loadConnection(address, {}, false, "standard", false);
  QVERIFY(QTest::qWaitFor([&] { return v.checkCodes() || !v.busy(); }, 30000));
  QVERIFY2(v.checkCodes(), qPrintable(v.status()));
  qInfo().noquote() << "PAIR-1" << v.comparison;
  v.confirmPeer();
  QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.busy(); }, 98000));
  QVERIFY2(v.connected() && v.trusted() && v.fusion(), qPrintable(v.status()));
  QCOMPARE(v.rights, uint32_t(standard));
  const auto dev = v.deviceKey();
  const auto original = v.trustSince;
  QString pad;
  QTRY_VERIFY_WITH_TIMEOUT([&] {
    for (auto it = v.sources.cbegin(); it != v.sources.cend(); ++it)
      if (it.value()["title"].toString().contains("ZPNote" + token)) {
        pad = it.value()["app"].toString();
        if (!pad.isEmpty() && v.apps.contains(pad))
          return true;
      }
    return false;
  }(), 18000);
  const auto key = v.createShortcut(pad);
  QVERIFY(!key.isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(v.validShortcut(key), 6000);
  const auto file = v.shortcutFile(key);
  v.endSession();
  QVERIFY(!v.connected() && !v.busy());
  v.observeDevices(true);
  QTRY_VERIFY_WITH_TIMEOUT(!v.liveEndpoint(dev).isEmpty(), 15000);
  v.receiveFiles({QUrl::fromLocalFile(file), url});
  QTRY_VERIFY(!docs.offer()["connectToken"].toString().isEmpty());
  QVERIFY(!v.busy() && docs.items().isEmpty());
  const auto ticket = docs.offer()["connectToken"].toString();
  QVERIFY(docs.connectForReview(ticket));
  QVERIFY(!docs.connectForReview(ticket));
  QVERIFY(docs.requestingFiles());
  QVERIFY(QTest::qWaitFor([&] { return v.checkCodes() || !v.busy(); }, 30000));
  QVERIFY2(v.checkCodes() && v.newApproval && !v.quickPair, qPrintable(v.status()));
  qInfo().noquote() << "PAIR-2" << v.comparison;
  v.confirmPeer();
  QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.busy(); }, 98000));
  QVERIFY2(v.connected() && v.trusted(), qPrintable(v.status()));
  QCOMPARE(v.trustSince, original);
  QCOMPARE(v.deviceKey(), dev);
  QCOMPARE(v.trustScope, uint32_t(standard));
  QCOMPARE(v.rights, uint32_t(standard | FileReceive));
  QVERIFY(!v.fileCenter.state()["writeback"].toBool() && docs.supportsOpen);
  QTRY_VERIFY_WITH_TIMEOUT(!docs.offer().isEmpty(), 12000);
  QCOMPARE(docs.offer()["error"].toString(), QString{});
  QCOMPARE(docs.offer()["selected"].toString(), pad);
  QVERIFY(!docs.requestingFiles() && docs.items().isEmpty());
  QVERIFY(!docs.accept(ticket, "copy", pad, false, false));
  auto confirm = docs.offer()["token"].toString();
  QVERIFY(!docs.accept(confirm, "edit", pad, false, false));
  QVERIFY(docs.accept(confirm, "copy", pad, false, false));
  auto first = [&] { return docs.items().first().toMap(); };
  QTRY_VERIFY_WITH_TIMEOUT(!docs.items().isEmpty() && !first()["busy"].toBool(), 22000);
  QCOMPARE(first()["phase"].toString(), "sent");
  qInfo() << "receive-only" << first()["opening"].toString()
          << "route" << v.routeKind() << "saved" << v.trustScope;
  QCOMPARE(first()["opening"].toString(), "launched");
  QTRY_VERIFY_WITH_TIMEOUT([&] {
    for (auto it = v.sources.cbegin(); it != v.sources.cend(); ++it)
      if (it.value()["title"].toString().contains("ZPPin" + token) &&
          it.value()["app"] == pad)
        return true;
    return false;
  }(), 15000);
  qInfo() << "notepad-title verified";
  const auto project = root + "/ZPFolder" + token;
  QVERIFY(QDir().mkpath(project + "/nested"));
  QVERIFY(save(project + "/nested/a.txt", marker));
  const auto extra = root + "/ZPSecond" + token + ".txt";
  QVERIFY(save(extra, marker));
  QVERIFY(docs.preview({QUrl::fromLocalFile(project), QUrl::fromLocalFile(extra)}));
  confirm = docs.offer()["token"].toString();
  QVERIFY(!docs.accept(confirm, "copy", {}, false, false));
  QVERIFY(docs.accept(confirm, "copy", {}, false, true));
  QTRY_VERIFY_WITH_TIMEOUT([&] {
    if (docs.items().size() != 3)
      return false;
    for (auto row : docs.items())
      if (row.toMap()["phase"] != "sent")
        return false;
    return true;
  }(), 14000);
  QVERIFY(v.removeShortcut(key));
  v.disconnectHost();
  QVERIFY(docs.items().isEmpty() && docs.offer().isEmpty());
  qInfo() << "folder and multi-file complete";
}
