#pragma once
#include <QRegularExpression>
#include <QUuid>

// Strictly scoped to one newly seeded fixture, never a user-selected root.
// Two independent downloads provide two edits against the same initial hash.
// Re-reading all three results checks actual content as well as UI history.
void ViewerTests::verifyWriteback(Viewer &v, zeph::Peer *host,
                                  const QByteArray &sample) {
  using namespace zeph;
  auto &model = v.fileCenter;
  auto grant = [&] {
    const auto state = model.state();
    return v.connected() && v.rights == (Desktop | fileRights) &&
           state["writeback"].toBool() && !state["recycle"].toBool() &&
           !state["selectedFolder"].toBool() && !v.documentCenter.supportsOpen;
  };
  QVERIFY(grant());
  QVERIFY(v.bundles.isValid());
  const auto root = QDir(v.bundles.path()).canonicalPath() + "/Exchange";
  const QString name("Sample.txt");
  auto at = [&](QString path) { return root + "/" + path; };
  auto has = [&](QString path, const QByteArray &expected) {
    QFile file(at(path));
    return !QFileInfo(file).isSymLink() && file.open(QIODevice::ReadOnly) &&
           file.size() == expected.size() && file.readAll() == expected;
  };
  auto edit = [&](QString path, const QByteArray &next) {
    if (!has(path, sample))
      return false;
    QFile file(at(path));
    return file.open(QIODevice::WriteOnly | QIODevice::ExistingOnly |
                     QIODevice::Truncate) &&
           file.write(next) == next.size() && file.flush();
  };
  auto idle = [&] {
    const auto state = model.state();
    return state["open"].toBool() && !state["loading"].toBool() &&
           !state["active"].toBool() && !state["pending"].toInt() &&
           !state["error"].toInt();
  };
  QVERIFY(model.start());
  QTRY_VERIFY_WITH_TIMEOUT(idle(), 8000);
  QCOMPARE(model.remote().size(), 1);
  QVERIFY(model.local().isEmpty());
  const auto item = model.remote().first().toMap();
  QVERIFY(item.value("path").toString() == name &&
          !item.value("folder").toBool() &&
          item.value("size").toLongLong() == sample.size());
  QVERIFY(QDir(root).mkdir("second"));
  QVERIFY(QDir(root).mkdir("verify"));
  for (const auto &dir : {QString(), QStringLiteral("second")}) {
    QVERIFY(model.browse(false, dir));
    QTRY_VERIFY_WITH_TIMEOUT(idle(), 8000);
    QCOMPARE(model.state()["local"].toString(), dir);
    QCOMPARE(model.copyItems(true, {name}), 1);
    QTRY_COMPARE_WITH_TIMEOUT(model.history().size(), dir.isEmpty() ? 1 : 2,
                              8000);
    QTRY_VERIFY_WITH_TIMEOUT(idle(), 8000);
    const auto entry = model.history().first().toMap();
    QCOMPARE(entry.value("status").toInt(), 0);
    QVERIFY(!entry.value("conflict").toBool());
    QVERIFY(has(dir.isEmpty() ? name : dir + "/" + name, sample));
  }
  const auto first = "edit 1 " + sample;
  const auto second = "edit 2 " + sample;
  QVERIFY(edit(name, first) && edit("second/" + name, second));
  QVERIFY(grant());
  QVERIFY(model.writeBack(name));
  QTRY_COMPARE_WITH_TIMEOUT(model.history().size(), 3, 8000);
  QTRY_VERIFY_WITH_TIMEOUT(idle(), 8000);
  const auto initial = model.history().first().toMap();
  QCOMPARE(initial.value("status").toInt(), 0);
  QCOMPARE(initial.value("target").toString(), name);
  QVERIFY(!initial.value("conflict").toBool());
  const auto backup = initial.value("backup").toString();
  const auto ticket = initial.value("restore").toString();
  QVERIFY(QRegularExpression(R"(\ASample \(backup [0-9a-f]{32}\)\.txt\z)")
              .match(backup)
              .hasMatch());
  QVERIFY(!ticket.isEmpty());
  QVERIFY(grant());
  QVERIFY(model.writeBack("second/" + name));
  QTRY_COMPARE_WITH_TIMEOUT(model.history().size(), 4, 8000);
  QTRY_VERIFY_WITH_TIMEOUT(idle(), 8000);
  const auto conflict = model.history().first().toMap();
  QCOMPARE(conflict.value("status").toInt(), 0);
  QVERIFY(conflict.value("conflict").toBool());
  const auto other = conflict.value("target").toString();
  QCOMPARE(other, "Sample (copy 1).txt");
  QVERIFY(!model.writeBack("second/" + name));
  QCOMPARE(model.remote().size(), 3);
  QVERIFY(model.browse(false, "verify"));
  QTRY_VERIFY_WITH_TIMEOUT(idle(), 8000);
  QCOMPARE(model.copyItems(true, {name, backup, other}), 3);
  QTRY_COMPARE_WITH_TIMEOUT(model.history().size(), 7, 12000);
  QTRY_VERIFY_WITH_TIMEOUT(idle(), 8000);
  QVERIFY(has("verify/" + name, first));
  QVERIFY(has("verify/" + backup, sample));
  QVERIFY(has("verify/" + other, second));
  if (host) {
    v.applyAccess({{"rights", int(Desktop)}});
  } else {
    qInfo() << "writeback=verified backup=verified conflict=verified await "
               "revocation";
    QTRY_VERIFY_WITH_TIMEOUT(!v.peer || !(v.rights & fileRights), 120000);
  }
  QVERIFY(v.connected());
  QCOMPARE(v.rights, uint32_t(Desktop));
  QVERIFY(model.local().isEmpty() && model.remote().isEmpty() &&
          model.history().isEmpty());
  QVERIFY(!model.start() && !model.writeBack(name) && !model.restore(ticket));
  QCOMPARE(model.copyItems(false, {name}), 0);
  QVERIFY(has(name, first) && has("second/" + name, second));
  qInfo() << "writeback=revoked route=" << v.route();
}
