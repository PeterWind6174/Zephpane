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
  model.clearHistory();
  QVERIFY(page->setProperty("tab", 0));
  qInfo() << "mkdir=verified recycle=verified stale=blocked "
             "undo-collision=retained";
}
