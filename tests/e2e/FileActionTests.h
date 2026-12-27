#pragma once
// Both roots are dedicated QTemporaryDir fixtures, local to viewer_test.
static void checkFileActions(TransferCenter &model, QQuickWindow *w,
                             const QString &local, const QString &remote,
                             const QString &captures) {
  auto *page = w->findChild<QQuickItem *>("dataPage");
  auto *pane = w->findChild<QQuickItem *>("windowsFiles");
  QVERIFY(page && pane && page->setProperty("tab", 0));
  QTRY_VERIFY(pane->isVisible());
  auto idle = [&] {
    for (auto key : {"active", "pending", "loading", "mutating", "syncing"})
      if (model.state()[key].toInt())
        return false;
    return true;
  };
  auto press = [&](QString name) {
    auto *item = w->findChild<QQuickItem *>(name);
    return item && item->isVisible() && item->isEnabled() &&
           QMetaObject::invokeMethod(item, "click");
  };
  auto shot = [&](QString name) {
    QTest::qWait(64);
    return captures.isEmpty() ||
           w->grabWindow().save(captures + "/" + name + ".png");
  };
  auto top = [&] { return model.history().value(0).toMap(); };
  auto review = [&] { return model.state()["removal"].toMap(); };
  auto token = [&] { return review()["token"].toString(); };
  QTRY_VERIFY(idle());
  QVERIFY(model.browse(true, {}) && model.browse(false, {}));
  QTRY_VERIFY(idle());
  QVERIFY(!model.createFolder(true, "", "../x") &&
          !model.createFolder(false, "", "NUL") &&
          !model.createFolder(false, "gone", "child") &&
          !model.createFolder(true, "", "x/y"));
  QVERIFY(press("remoteNewFolder"));
  auto *field = w->findChild<QQuickItem *>("remoteNewName");
  QVERIFY(field);
  for (const auto &name : {"../x", "NUL", "folder/child", "end ", "a\\b"}) {
    QVERIFY(field->setProperty("text", name));
    QVERIFY(!press("remoteCreateFolder"));
  }
  QVERIFY(field->setProperty("text", "项目 123"));
  QVERIFY(shot("new-folder"));
  QVERIFY(press("remoteCreateFolder"));
  QTRY_VERIFY(QDir(remote + "/项目 123").exists() && idle());
  QVERIFY(top()["folderCreated"].toBool());
  const auto created = top();
  auto wrongFolder = created;
  wrongFolder["target"] = "not a receipt";
  QVERIFY(!model.locate(wrongFolder));
  QVERIFY(model.locate(created));
  QTRY_COMPARE(pane->property("locatedPath").toString(), QString("项目 123"));
  QTRY_VERIFY(idle());
  QVERIFY(!model.createFolder(true, "", "项目 123"));
  QVERIFY(model.createFolder(false, "", "Local"));
  QVERIFY(!model.createFolder(false, "", "local"));
  QTRY_VERIFY(QDir(local + "/Local").exists() && idle());
  QVERIFY(!model.createFolder(false, "", "local"));
  const QString name = "QA remove.txt";
  auto file = remote + "/" + name;
  auto write = [&](QByteArray bytes) {
    QFile f(file);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() &&
           f.flush();
  };
  auto contents = [&] {
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
  };
  QVERIFY(write("before") && model.browse(true, {}));
  QTRY_VERIFY(idle());
  QVERIFY(!model.previewRecycle("项目 123") && !model.previewRecycle("other"));
  QVERIFY(model.previewRecycle(name));
  QTRY_VERIFY(!token().isEmpty());
  const auto abandoned = token();
  model.dismissRecycle();
  QVERIFY(!model.confirmRecycle(abandoned) && contents() == "before");
  QVERIFY(model.previewRecycle(name));
  QTRY_VERIFY(!token().isEmpty());
  QVERIFY(!model.confirmRecycle(abandoned));
  QVERIFY(write("newer") && model.confirmRecycle(token()));
  QTRY_VERIFY(idle() && top()["status"].toInt() == ZP_FILE_CHANGED);
  QCOMPARE(contents(), "newer");
  QVERIFY(pane->setProperty("selected", QStringList{name}));
  QVERIFY(press("remoteRemoveFile"));
  QTRY_VERIFY(!token().isEmpty());
  auto oldReview = token();
  QCOMPARE(review()["bytes"].toInt(), 5);
  QCOMPARE(review()["sha"].toString().size(), 64);
  QVERIFY(shot("remove-en"));
  QVERIFY(press("remoteConfirmRemove"));
  QTRY_VERIFY(idle() && !QFileInfo::exists(file));
  QVERIFY(!model.confirmRecycle(oldReview));
  QVERIFY(top()["recycled"].toBool());
  auto ticket = top()["restore"].toString();
  QVERIFY(!ticket.isEmpty());
  QVERIFY(!model.restore("unknown") && write("keep both") &&
          model.restore(ticket));
  QTRY_VERIFY(idle() && top()["status"].toInt() != 0);
  QCOMPARE(contents(), "keep both");
  QVERIFY(QFile::rename(file, remote + "/new-file.txt"));
  QVERIFY(page->setProperty("tab", 1));
  QTest::qWait(120);
  std::function<QQuickItem *(QQuickItem *)> findRestore =
      [&](QQuickItem *view) -> QQuickItem * {
    if (view->isVisible() && view->objectName() == "restoreBackup" &&
        view->isEnabled())
      return view;
    for (auto *child : view->childItems())
      if (auto *button = findRestore(child))
        return button;
    return nullptr;
  };
  auto *button = findRestore(page);
  QVERIFY(button && QMetaObject::invokeMethod(button, "click"));
  QVERIFY(shot("undo-remove-en"));
  QVERIFY(press("commitRestore"));
  QTRY_VERIFY(idle() && top()["recovered"].toBool() &&
              !top()["status"].toInt());
  QCOMPARE(contents(), "newer");
  QVERIFY(!model.restore(ticket));
  QVERIFY(model.state()["restoreCopy"].toBool() && model.previewRecycle(name));
  QTRY_VERIFY(!token().isEmpty());
  QVERIFY(model.confirmRecycle(token()));
  QTRY_VERIFY(idle() && top()["recycled"].toBool());
  auto keep = top()["restore"].toString();
  QVERIFY(write("replacement") && model.restore(keep, true));
  QTRY_VERIFY(idle() && top()["recovered"].toBool());
  QCOMPARE(top()["status"].toInt(), 0);
  QCOMPARE(contents(), "replacement");
  QVERIFY(top()["asCopy"].toBool() && !model.restore(keep, true));
  QFile copy(remote + "/" + top()["target"].toString());
  QVERIFY(copy.open(QIODevice::ReadOnly));
  QCOMPARE(copy.readAll(), "newer");
  // A file that moved between enumeration and copy can be retried once.
  QVERIFY(QFile::rename(file, file + ".moved"));
  QCOMPARE(model.copyItems(true, {name}), 1);
  QTRY_VERIFY(idle() && !top()["retry"].toString().isEmpty());
  auto retry = top()["retry"].toString();
  QVERIFY(QFile::rename(file + ".moved", file) && model.retry(retry));
  QTRY_VERIFY(idle() && !top()["status"].toInt());
  QVERIFY(!model.retry(retry));
  QFile transferred(local + "/" + name);
  QVERIFY(transferred.open(QIODevice::ReadOnly));
  QCOMPARE(transferred.readAll(), "replacement");
  model.clearHistory();
  QVERIFY(page->setProperty("tab", 0));
  if (QGuiApplication::platformName() == "offscreen") {
    QVERIFY(QDir(local).mkdir("Left") && QDir(remote).mkdir("Right"));
    QFile source(local + "/Left/Test.txt");
    QVERIFY(source.open(QIODevice::WriteOnly) && source.write("between panes") == 13);
    source.close();
    QVERIFY(model.browse(false, "Left") && model.browse(true, "Right"));
    QTRY_VERIFY(idle() && model.local().size() == 1 && model.remote().isEmpty());
    QCOMPARE(model.copyItems(false, {"Left/Test.txt", "Left/Missing.txt"}), 0);
    auto find = [](auto &&self, QQuickItem *p, const QString &name) -> QQuickItem * {
      if (p->objectName() == name && p->isVisible()) return p;
      for (auto *child : p->childItems())
        if (auto *item = self(self, child, name)) return item;
      return nullptr;
    };
    auto pos = [](QQuickItem *i) { return i->mapToScene(i->boundingRect().center()).toPoint(); };
    auto row = [&] { return find(find, w->contentItem(), "localItem0"); };
    QTRY_VERIFY(row() && row()->width() > 30);
    QTest::mouseClick(w, Qt::RightButton, {}, pos(row()));
    QTRY_VERIFY(find(find, w->contentItem(), "localOpenEntry"));
    QVERIFY(shot("file-menu"));
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(!find(find, w->contentItem(), "localOpenEntry"));
    QTest::mouseClick(w, Qt::LeftButton, {}, pos(row()));
    auto *details = w->findChild<QObject *>("localFileDetails");
    QTRY_VERIFY(details && details->property("visible").toBool());
    QVERIFY(shot("file-details"));
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(!details->property("visible").toBool());
    const auto from = pos(row()), to = pos(pane);
    QTest::mousePress(w, Qt::LeftButton, {}, from);
    QTest::mouseMove(w, (from + to) / 2);
    QTest::mouseMove(w, to);
    QTRY_VERIFY(pane->property("accepting").toBool());
    QVERIFY(shot("file-crossing"));
    QTest::mouseRelease(w, Qt::LeftButton, {}, to);
    QFile copy(remote + "/Right/Test.txt");
    QTRY_VERIFY(idle() && copy.exists());
    auto *receipt = page->findChild<QQuickItem *>("paneCopyResult");
    QTRY_VERIFY(receipt && receipt->isVisible());
    QVERIFY(receipt->property("text").toString().contains("Windows"));
    QVERIFY(receipt->property("text").toString().endsWith("Test.txt"));
    QVERIFY(copy.open(QIODevice::ReadOnly));
    QCOMPARE(copy.readAll(), "between panes");
    copy.close();
    QVERIFY(source.rename(local + "/Left/Before.txt"));
    QVERIFY(model.browse(false, "Left"));
    QTRY_VERIFY(idle() && model.remote().size() == 1);
    auto *mac = w->findChild<QQuickItem *>("macFiles");
    QTRY_VERIFY(mac && find(find, w->contentItem(), "remoteItem0"));
    const auto start = pos(find(find, w->contentItem(), "remoteItem0"));
    const auto end = pos(mac);
    auto dragBack = [&] {
      QTest::mousePress(w, Qt::LeftButton, {}, start);
      QTest::mouseMove(w, (start + end) / 2);
      QTest::mouseMove(w, end);
    };
    dragBack();
    QTRY_VERIFY(mac->property("accepting").toBool());
    QTest::keyClick(w, Qt::Key_Escape);
    QTRY_VERIFY(!mac->property("accepting").toBool());
    QTest::mouseRelease(w, Qt::LeftButton, {}, end);
    QFile returned(local + "/Left/Test.txt");
    QVERIFY(idle() && !returned.exists());
    dragBack();
    QTRY_VERIFY(mac->property("accepting").toBool());
    QTest::mouseRelease(w, Qt::LeftButton, {}, end);
    QTRY_VERIFY(idle() && returned.exists());
    QVERIFY(returned.open(QIODevice::ReadOnly));
    QCOMPARE(returned.readAll(), "between panes");
    QTRY_VERIFY(receipt->isVisible() && receipt->property("text").toString().startsWith("Mac"));
    // A same-name copy must name the new file, even if it finishes
    // between two UI frames. The old file is still open and unchanged.
    QCOMPARE(model.copyItems(true, {"Right/Test.txt"}), 1);
    QTRY_VERIFY(idle() && top()["conflict"].toBool());
    const auto actual = QFileInfo(top()["target"].toString()).fileName();
    QVERIFY(!actual.isEmpty() && actual != "Test.txt");
    const auto done = model.state()["lastFinished"].toMap();
    QVERIFY(done["savedCopy"].toBool() && done["paneCopy"].toBool());
    QVERIFY(done["locatable"].toBool());
    const auto seq = done["seq"].toLongLong();
    QVERIFY(!model.locateReceipt(seq - 1));
    QCOMPARE(done["name"].toString(), actual);
    QTRY_VERIFY(receipt->isVisible() && receipt->property("text").toString().endsWith(actual));
    QCOMPARE(receipt->property("glyph").toString(), "copy");
    QVERIFY(shot("copy-receipt"));
    QVERIFY(press("paneCopyResult"));
    QTRY_COMPARE(page->property("tab").toInt(), 1);
    const auto completed = top();
    auto *inspection = w->findChild<QObject *>("transferInspection");
    QVERIFY(inspection && inspection->setProperty("record", completed));
    QVERIFY(QMetaObject::invokeMethod(inspection, "open"));
    auto *locate = w->findChild<QQuickItem *>("locateTransfer");
    QVERIFY(locate);
    QTRY_VERIFY(locate->isVisible() && locate->isEnabled());
    QVERIFY(press("locateTransfer"));
    QTRY_COMPARE(page->property("tab").toInt(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(mac->property("locatedPath").toString(), completed["target"].toString(), 2000);
    QCOMPARE(mac->property("selected").value<QJSValue>().property("length").toInt(), 0);
    QVERIFY(!receipt->isVisible());
    QTRY_VERIFY(idle());
    QVERIFY(model.browse(true, {}) && model.browse(false, {}));
    QTRY_VERIFY(idle());
    QVERIFY(model.locateReceipt(seq));
    QTRY_VERIFY(idle() && mac->property("locatedPath").toString() == completed["target"].toString());
    model.clearHistory();
    QVERIFY(!model.locateReceipt(seq));
    QVERIFY(!model.locate(completed));
  }
  qInfo() << "mkdir=verified recycle=verified stale=blocked "
             "undo-collision=retained";
}
