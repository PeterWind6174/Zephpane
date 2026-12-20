#pragma once
#include "transfer.h"

static void checkFolderDiff() {
  using namespace zeph;
  FolderDiff diff;
  FileResult result{};
  std::string a(64, 'a'), b(64, 'b');
  result.entries = {
      {"Src", true},
      {"Src/a", false, 11, a},
      {"A", false, 12, a},
      {"b", false, 13, b},
      {"old (backup 0123456789abcdef0123456789abcdef).tex", false, 11, b},
      {"mixed", true},
      {"mixed/inside", false, 0, b}};
  result.remote = {{"src", true},
                   {"src/b", false, 7, b},
                   {"A", false, 8, b},
                   {"mixed", false, 3, a},
                   {"ok", false, 4, b}};
  QVERIFY(diff.compare(result, false, false));
  QCOMPARE(diff.excluded, 1);
  QCOMPARE(diff.jobs().size(), size_t(1));
  QCOMPARE(diff.jobs().front().op, FileOp::Download);
  QCOMPARE(diff.jobs().front().source, std::string("ok"));
  for (int i = 0; i < diff.rows.size(); ++i) {
    const auto &r = diff.rows[i];
    QVERIFY(!diff.choose(i, 1));
    if (r.name != "ok")
      QVERIFY(!diff.choose(i, 2));
    if (r.name.startsWith("Src") || r.name.startsWith("src") ||
        r.name.startsWith("mixed"))
      QVERIFY(r.blocked);
  }
  QVERIFY(!diff.choose(-1, 1));
  QVERIFY(!diff.choose(999, 0));
  result.remote.push_back({"dir/child", false, 11, a});
  QVERIFY(!diff.compare(result, true, true));
}

static void checkSync(TransferCenter &model, Viewer &v, QQuickWindow *w,
                      QString root, QString remote, QString captures) {
  using namespace zeph;
  checkFolderDiff();
  const auto a = root + "/Work", b = remote + "/Project";
  auto save = [](const QString &file, QByteArray bytes) {
    QFile out(file);
    return out.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           out.write(bytes) == bytes.size() && out.flush();
  };
  auto bytes = [](const QString &file) {
    QFile in(file);
    return in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray{};
  };
  QVERIFY(QDir().mkpath(a + "/docs/empty"));
  QVERIFY(QDir().mkpath(b + "/src"));
  QVERIFY(save(a + "/Readme.md", "mac"));
  QVERIFY(save(b + "/Readme.md", "windows"));
  QVERIFY(save(a + "/docs/example.txt", "mac example"));
  QVERIFY(save(b + "/src/code.txt", "windows code"));
  QVERIFY(save(a + "/shared.dat", "same"));
  QVERIFY(save(b + "/shared.dat", "same"));
  QVERIFY(save(b + "/shared (copy 1).dat", "do not sync"));
  QVERIFY(save(b + "/docs.tmp", "one file"));
  QVERIFY(QDir().mkpath(a + "/docs.tmp/sub"));
  QVERIFY(save(a + "/Size.txt", "case"));
  QVERIFY(save(b + "/size.txt", "case"));
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QVERIFY(model.browse(false, "Work"));
  QVERIFY(model.browse(true, "Project"));
  QVERIFY(!model.compareFolders());
  QTRY_VERIFY(!model.state()["loading"].toBool());
  auto plan = [&] { return model.syncState(); };
  auto at = [&](QString key) { return plan().value(key); };
  auto phase = [&] { return at("phase").toString(); };
  auto token = [&] { return at("token").toString(); };
  auto findRow = [&](QString name) {
    int i = 0;
    for (auto item : at("rows").toList()) {
      if (item.toMap()["name"] == name)
        return i;
      ++i;
    }
    return -1;
  };
  auto choose = [&](QString name, int direction) {
    return model.chooseSync(token(), findRow(name), direction);
  };
  auto *page = w->findChild<QQuickItem *>("dataPage");
  QVERIFY(page);
  QVERIFY(page->setProperty("tab", 0));
  auto press = [&](const QString &name) {
    auto *item = w->findChild<QQuickItem *>(name);
    return item && item->isVisible() && item->isEnabled() &&
           QMetaObject::invokeMethod(item, "click");
  };
  auto *folders = w->findChild<QQuickItem *>("foldersButton");
  QVERIFY(folders);
  QTRY_VERIFY(!folders->isVisible());
  QVERIFY(press("fileTools"));
  QTRY_VERIFY(folders->isVisible() && folders->isEnabled());
  QVERIFY(press("foldersButton"));
  QTRY_COMPARE(page->property("tab").toInt(), 5);
  QTRY_VERIFY(!folders->isVisible());
  QVERIFY(press("compareFolders"));
  QVERIFY(!model.browse(false, {}));
  QVERIFY(!model.compareFolders());
  QTRY_COMPARE(phase(), "ready");
  QCOMPARE(at("count").toInt(), 5);
  QCOMPARE(at("up").toInt(), 3);
  QCOMPARE(at("down").toInt(), 2);
  QCOMPARE(at("same").toInt(), 1);
  QCOMPARE(at("excluded").toInt(), 1);
  QCOMPARE(at("blocked").toInt(), 4);
  QVERIFY(!choose("size.txt", 2));
  QVERIFY(!choose("docs.tmp/sub", 1));
  QVERIFY(!choose("Readme.md", 3));
  auto old = token();
  QVERIFY(choose("docs", 0));
  QCOMPARE(at("up").toInt(), 0);
  QVERIFY(choose("docs/example.txt", 1));
  QCOMPARE(at("up").toInt(), 2);
  QVERIFY(!model.applySync(old, true));
  QVERIFY(!model.selectAdditions(old, 2));
  QVERIFY(model.selectAdditions(token(), 3));
  QVERIFY(choose("Readme.md", 1));
  QCOMPARE(at("replace").toInt(), 1);
  QVERIFY(!model.applySync(token(), false));
  for (auto lang : {"zh-Hans", "zh-Hant", "en"}) {
    v.setPreference("language", lang);
    w->resize(lang == QByteArray("en") ? 812 : 1036,
              lang == QByteArray("en") ? 555 : 706);
    QTest::qWait(95);
    if (!captures.isEmpty())
      QVERIFY(w->grabWindow().save(captures + "/sync-" + lang + ".png"));
  }
  QVERIFY(press("applySync"));
  QTest::qWait(70);
  if (!captures.isEmpty())
    QVERIFY(w->grabWindow().save(captures + "/sync-confirm.png"));
  QVERIFY(press("commitFolders"));
  QVERIFY(!model.applySync(token(), true));
  QVERIFY(!model.browse(false, {}));
  QTRY_COMPARE_WITH_TIMEOUT(phase(), "done", 9000);
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QCOMPARE(at("done").toInt(), 6);
  QCOMPARE(bytes(b + "/Readme.md"), "mac");
  QCOMPARE(bytes(b + "/docs/example.txt"), "mac example");
  QVERIFY(QFileInfo(b + "/docs/empty").isDir());
  QCOMPARE(bytes(a + "/src/code.txt"), "windows code");
  QVERIFY(!QFileInfo::exists(a + "/shared (copy 1).dat"));
  QString backup, remoteTicket;
  for (const auto &event : model.history()) {
    const auto r = event.toMap();
    if (r["target"] == "Project/Readme.md") {
      backup = r["backup"].toString();
      remoteTicket = r["restore"].toString();
    }
  }
  QVERIFY(backup.startsWith("Project/"));
  QCOMPARE(bytes(remote + "/" + backup), "windows");
  QVERIFY(save(b + "/Readme.md", "remote changed"));
  QVERIFY(model.compareFolders());
  QTRY_COMPARE(phase(), "ready");
  QCOMPARE(at("excluded").toInt(), 2);
  QCOMPARE(at("count").toInt(), 0);
  QVERIFY(choose("Readme.md", 2));
  QVERIFY(model.applySync(token(), true));
  QTRY_COMPARE(phase(), "done");
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QCOMPARE(bytes(a + "/Readme.md"), "remote changed");
  auto localBackup = model.history().front().toMap().value("backup").toString();
  QVERIFY(localBackup.startsWith("Work/"));
  QCOMPARE(bytes(root + "/" + localBackup), "mac");
  // Restore through history. Older entries cannot be forged or replayed.
  const auto localTicket =
      model.history().front().toMap()["restore"].toString();
  QVERIFY(!localTicket.isEmpty() && !remoteTicket.isEmpty());
  QVERIFY(!model.restore("unregistered ticket"));
  QVERIFY(page->setProperty("tab", 1));
  QTest::qWait(100);
  if (!captures.isEmpty())
    QVERIFY(w->grabWindow().save(captures + "/history-en.png"));
  std::function<QQuickItem *(QQuickItem *)> restoreButton =
      [&](QQuickItem *view) -> QQuickItem * {
    if (view->isVisible() && view->objectName() == "restoreBackup" &&
        view->isEnabled())
      return view;
    for (auto child : view->childItems())
      if (auto *found = restoreButton(child))
        return found;
    return nullptr;
  };
  auto *button = restoreButton(page);
  QVERIFY(button && QMetaObject::invokeMethod(button, "click"));
  QTest::qWait(85);
  if (!captures.isEmpty())
    QVERIFY(w->grabWindow().save(captures + "/restore-en.png"));
  QVERIFY(press("commitRestore"));
  QTRY_VERIFY(model.history().front().toMap()["restored"].toBool());
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QCOMPARE(bytes(a + "/Readme.md"), "mac");
  QVERIFY(!model.restore(localTicket));
  auto undone = model.history().front().toMap();
  QCOMPARE(bytes(root + "/" + undone["backup"].toString()), "remote changed");
  auto redo = undone["restore"].toString();
  QVERIFY(!redo.isEmpty() && model.restore(redo));
  QTRY_COMPARE(bytes(a + "/Readme.md"), "remote changed");
  QTRY_VERIFY(!model.state()["loading"].toBool() &&
              model.history().front().toMap()["sha"] != undone["sha"]);
  QVERIFY(model.restore(remoteTicket));
  QTRY_VERIFY(model.history().front().toMap()["conflict"].toBool());
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QCOMPARE(bytes(b + "/Readme.md"), "remote changed");
  QCOMPARE(bytes(remote + "/" +
                 model.history().front().toMap()["target"].toString()),
           "windows");
  auto staleUndo = model.history()[1].toMap()["restore"].toString();
  QVERIFY(!staleUndo.isEmpty());
  model.clearHistory();
  QVERIFY(!model.restore(staleUndo));
  QVERIFY(page->setProperty("tab", 5));

  // A change to the reviewed source aborts before staging any new bytes.
  QVERIFY(save(a + "/first.txt", "preview"));
  QVERIFY(save(a + "/last.txt", "following job"));
  QVERIFY(model.compareFolders());
  QTRY_COMPARE(phase(), "ready");
  QVERIFY(save(a + "/first.txt", "not previewed"));
  QVERIFY(model.applySync(token(), false));
  QTRY_COMPARE(phase(), "error");
  QCOMPARE(at("error").toInt(), int(ZP_FILE_CHANGED));
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QVERIFY(!QFileInfo::exists(b + "/first.txt") &&
          !QFileInfo::exists(b + "/last.txt"));
  // If a destination appears mid-review keep both copies, then stop.
  QVERIFY(model.compareFolders());
  QTRY_COMPARE(phase(), "ready");
  QVERIFY(save(b + "/first.txt", "new original"));
  QVERIFY(model.applySync(token(), false));
  QTRY_COMPARE(phase(), "conflict");
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QCOMPARE(bytes(b + "/first.txt"), "new original");
  QCOMPARE(bytes(remote + "/" + at("copy").toString()), "not previewed");
  QVERIFY(!QFileInfo::exists(b + "/last.txt"));
  QVERIFY(model.compareFolders());
  QTRY_COMPARE(phase(), "ready");
  old = token();
  QVERIFY(model.browse(false, "Work"));
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QVERIFY(!model.applySync(old, true));
  QVERIFY(model.compareFolders());
  QTRY_COMPARE(phase(), "ready");
  model.pause(true);
  QVERIFY(!model.applySync(token(), false));
  model.pause(false);
  QVERIFY(model.applySync(token(), false));
  model.cancel();
  QTRY_COMPARE(phase(), "error");
  QCOMPARE(at("error").toInt(), int(ZP_FILE_STOPPED));
  QTRY_VERIFY(!model.state()["loading"].toBool());
  QVERIFY(model.compareFolders());
  QTRY_COMPARE(phase(), "ready");
  QVERIFY(!token().isEmpty());
}
