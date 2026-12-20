#pragma once
#include "../../endpoints/macos/viewer/FinderEvents.h"
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <functional>

void ViewerTests::checkDocuments(TransferCenter &model, Viewer &v,
                                 QQuickWindow *w, QString root, QString remote,
                                 QString captures, zeph::Exchange &host,
                                 zeph::Peer &control) {
  auto &api = *static_cast<DocumentCenter *>(v.documents());
  QTemporaryDir test;
  QVERIFY(test.isValid());
  const auto folder = QDir(test.path()).canonicalPath();
  const auto original = folder + "/overview.txt";
  const auto dest = remote + "/overview.txt";
  auto save = [](QString file, QByteArray data) {
    QFile f(file);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           f.write(data) == data.size() && f.flush();
  };
  auto read = [](QString file) {
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
  };
  auto item = [&] { return api.items().value(0).toMap(); };
  auto phase = [&] { return item().value("phase").toString(); };
  auto ticket = [&] { return api.offer().value("token").toString(); };
  auto idle = [&] {
    auto state = model.state();
    return !state["loading"].toBool() && !state["active"].toBool() &&
           !state["pending"].toBool();
  };
  auto capture = [&](QString name) {
    QTest::qWait(100);
    return captures.isEmpty() ||
           w->grabWindow().save(captures + "/" + name + ".png");
  };
  auto click = [&](QString name) {
    std::function<QQuickItem *(QQuickItem *)> find =
        [&](QQuickItem *parent) -> QQuickItem * {
      if (parent->isVisible() && parent->isEnabled() &&
          parent->objectName() == name)
        return parent;
      for (auto child : parent->childItems())
        if (auto *b = find(child))
          return b;
      return nullptr;
    };
    auto *button = find(w->contentItem());
    return button && QMetaObject::invokeMethod(button, "click");
  };
  QTRY_VERIFY(idle());
  QVERIFY(save(original, "initial"));
  const auto url = QUrl::fromLocalFile(original);
  QVERIFY(!api.preview({QUrl("https://invalid.invalid/x.txt")}));
  QCOMPARE(api.offer()["error"].toString(), "unsafe");
  api.dismiss();
  QVERIFY(!api.inspect({url}, {}, "wrong device"));
  QCOMPARE(api.offer()["error"].toString(), "device");
  api.dismiss();
  QVERIFY(QFile::link(original, folder + "/aliased.txt"));
  QVERIFY(!api.preview({QUrl::fromLocalFile(folder + "/aliased.txt")}));
  api.dismiss();
  QVERIFY(!api.preview({url, url}));
  api.dismiss();
  QTest::qWait(80);

  // Exercise the Qt Quick drop path without touching Finder or the OS
  // clipboard.
  QMimeData mime;
  mime.setUrls({url});
  QPoint center(w->width() / 2, w->height() / 2);
  QDragEnterEvent enter(center, Qt::CopyAction, &mime, Qt::LeftButton,
                        Qt::NoModifier);
  QCoreApplication::sendEvent(w, &enter);
  QVERIFY(enter.isAccepted());
  QDropEvent drop(center, Qt::CopyAction, &mime, Qt::LeftButton,
                  Qt::NoModifier);
  QCoreApplication::sendEvent(w, &drop);
  QVERIFY(drop.isAccepted());
  QTRY_VERIFY(!ticket().isEmpty());
  QCOMPARE(api.offer()["mode"].toString(), "copy");
  const auto denied = ticket();
  QVERIFY(!api.accept(denied, "edit", "not in catalog", false, false));
  api.dismiss();
  QVERIFY(!api.accept(denied, "copy", {}, false, false));
  QVERIFY(!QFileInfo::exists(dest));

  v.receiveFiles({url});
  QTRY_VERIFY(!ticket().isEmpty());
  auto *prompt = w->findChild<QObject *>("documentReview");
  QVERIFY(prompt && prompt->property("visible").toBool());
  QVERIFY(api.offer()["canEdit"].toBool());
  QVERIFY(prompt->setProperty("mode", "edit"));
  QVERIFY(capture("doc-send"));
  QVERIFY(click("commitSend"));
  QTRY_COMPARE_WITH_TIMEOUT(phase(), "sent", 8000);
  QTRY_VERIFY(idle());
  QCOMPARE(read(dest), "initial");
  auto sha = model.history().first().toMap()["sha"].toString().toStdString();
  QVERIFY(!host.claimUpload("other.txt", sha));
  QVERIFY(!host.claimUpload("overview.txt", std::string(64, '1')));
  QVERIFY(host.claimUpload("overview.txt", sha));
  QVERIFY(!host.claimUpload("overview.txt", sha));
  QString id = item()["id"].toString();
  QVERIFY(save(dest, "edited remotely"));
  QVERIFY(click("retrieveDoc"));
  QTRY_COMPARE(phase(), "review");
  QTRY_VERIFY(idle());
  auto proposed = item()["digest"].toString();
  QVERIFY(!api.publish(id, "wrong"));
  QCOMPARE(read(original), "initial");
  QVERIFY(capture("doc-return"));
  QVERIFY(click("reviewReturn"));
  QVERIFY(capture("doc-confirm"));
  QVERIFY(click("commitReturn"));
  QTRY_COMPARE(phase(), "saved");
  QTRY_VERIFY(idle());
  QVERIFY(!api.publish(id, proposed));
  QCOMPARE(read(original), "edited remotely");
  auto event = model.history().first().toMap();
  QVERIFY(event["localEdit"].toBool());
  auto backup = event["backup"].toString();
  QVERIFY(!backup.isEmpty());
  QCOMPARE(read(folder + "/" + backup), "initial");
  QVERIFY(!QFileInfo::exists(root + "/" + backup));
  QCOMPARE(event["directory"].toString(), folder);
  const auto undo = event["restore"].toString();
  QVERIFY(!undo.isEmpty() && model.restore(undo));
  QTRY_COMPARE(phase(), "restored");
  QTRY_VERIFY(idle());
  QCOMPARE(read(original), "initial");
  QCOMPARE(read(dest), "edited remotely");
  QVERIFY(!model.restore(undo));
  auto reverse = model.history().first().toMap();
  QCOMPARE(reverse["directory"].toString(), folder);
  QVERIFY(reverse["restored"].toBool());
  QVERIFY(!reverse["restore"].toString().isEmpty());
  QVERIFY(model.restore(reverse["restore"].toString()));
  QTRY_COMPARE(read(original), "edited remotely");
  QTRY_VERIFY(idle());
  QCOMPARE(read(dest), "edited remotely");
  QCOMPARE(model.history().first().toMap()["directory"].toString(), folder);

  QVERIFY(save(dest, "third"));
  QVERIFY(api.retrieve(id));
  QTRY_COMPARE(phase(), "review");
  QTRY_VERIFY(idle());
  auto staged = root + "/" + item()["incoming"].toString();
  QVERIFY(save(staged, "unexpected edit"));
  QVERIFY(api.publish(id, item()["digest"].toString()));
  QTRY_COMPARE(phase(), "error");
  QCOMPARE(item()["status"].toInt(), int(ZP_FILE_CHANGED));
  QCOMPARE(read(original), "edited remotely");
  QVERIFY(api.retrieve(id));
  QTRY_COMPARE(phase(), "review");
  QTRY_VERIFY(idle());
  QVERIFY(save(original, "new local changes"));
  QVERIFY(api.publish(id, item()["digest"].toString()));
  QTRY_COMPARE(phase(), "conflict");
  QTRY_VERIFY(idle());
  QCOMPARE(read(original), "new local changes");
  QCOMPARE(read(item()["result"].toString()), "third");
  QVERIFY(api.remove(id) && !api.retrieve(id));
  QCOMPARE(read(original), "new local changes");

  QVERIFY(QDir().mkpath(folder + "/Project/empty"));
  QVERIFY(save(folder + "/Project/test.txt", "test"));
  QVERIFY(QFile::link(original, folder + "/Project/linked.txt"));
  v.setPreference("language", "zh-Hans");
  QVERIFY(api.preview({QUrl::fromLocalFile(folder + "/Project")}));
  QVERIFY(!api.accept(ticket(), "edit", {}, false, true));
  QVERIFY(!api.accept(ticket(), "copy", {}, false, false));
  QVERIFY(capture("doc-directory"));
  QVERIFY(click("approveFolder"));
  QVERIFY(click("commitSend"));
  QTRY_COMPARE_WITH_TIMEOUT(phase(), "sent", 6000);
  QTRY_VERIFY(idle());
  auto project = remote + "/" + item()["target"].toString();
  QVERIFY(project.startsWith(remote + "/Projects/"));
  QVERIFY(QFileInfo(project + "/empty").isDir());
  QCOMPARE(read(project + "/test.txt"), "test");
  QVERIFY(!QFileInfo::exists(project + "/linked.txt"));
  QVERIFY(api.preview({url}));
  QVERIFY(api.accept(ticket(), "temporary", {}, false, false));
  QTRY_COMPARE(phase(), "sent");
  QTRY_VERIFY(idle());
  QVERIFY(item()["target"].toString().startsWith("Temporary/"));
  QCOMPARE(read(remote + "/" + item()["target"].toString()),
           "new local changes");
  QVERIFY(!api.retrieve(item()["id"].toString()));
  v.setPreference("language", "en");
  // A real control channel, with a synthetic Windows catalog and an explicit
  // response instead of dispatching to a local desktop application.
  const QString handler = "app-1";
  auto catalog = [&](QString app, QString title, bool allowed) {
    v.catalogItem({{"app", app},
                   {"title", title},
                   {"launchable", true},
                   {"documents", allowed}});
  };
  v.isFusion = true;
  v.remembered = true;
  QVERIFY(api.supportsOpen);
  catalog(handler, "Writing pad", true);
  catalog("app-2", "Editor", true);
  catalog("app-3", "No document access", false);
  QString link = v.createShortcut(handler);
  QVERIFY(!link.isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(v.validShortcut(link), 6000);
  auto linkUrl = QUrl::fromLocalFile(v.shortcutFile(link));
  QSignalSpy shortcuts(&v, &Viewer::shortcutRequested);
  v.receiveFiles({QUrl::fromLocalFile(folder + "/Fake.zplnk"), url});
  QTRY_COMPARE(api.offer()["error"].toString(), "shortcut");
  api.dismiss();
  v.receiveFiles({linkUrl, url, linkUrl});
  QTRY_COMPARE(api.offer()["error"].toString(), "unsafe");
  api.dismiss();

  FinderEvents events(v);
  auto launch = [&](QStringList files) {
    if (qEnvironmentVariable("ZP_TEST_FINDER") != "1" ||
        QGuiApplication::platformName() != "cocoa" ||
        !QCoreApplication::applicationDirPath().endsWith(
            "/FinderProbe.app/Contents/MacOS"))
      return false;
    const QString suffix = "/Contents/Resources/Target.zplnk";
    if (!linkUrl.toLocalFile().endsWith(suffix))
      return false;
    const auto launcher = linkUrl.toLocalFile().chopped(suffix.size());
    QStringList args = {"-n", "--stderr", folder + "/probe.log", "-a",
                        launcher};
    args.append(files);
    return QProcess::execute("/usr/bin/open", args) == 0;
  };
  if (qEnvironmentVariable("ZP_TEST_FINDER") == "1") {
    QVERIFY(launch({original}));
    qInfo() << "Finder dispatch through Launch Services";
  } else {
    QFileOpenEvent marker(linkUrl), document(url);
    QCoreApplication::sendEvent(qApp, &marker);
    QCoreApplication::sendEvent(qApp, &document);
  }
  if (!QTest::qWaitFor([&] { return !ticket().isEmpty(); }, 6000)) {
    qInfo() << "finder failed" << api.offer()["error"].toString()
            << "local launches" << shortcuts.size() << "marker canonical"
            << (QFileInfo(linkUrl.toLocalFile()).canonicalFilePath() ==
                linkUrl.toLocalFile());
    for (const auto &line : read(folder + "/probe.log").split('\n'))
      if (line.startsWith("fixture "))
        qInfo() << line.left(100);
    QFAIL("No document request");
  }
  QCOMPARE(shortcuts.size(), 0);
  QCOMPARE(api.offer()["selected"].toString(), handler);
  QCOMPARE(api.offer()["apps"].toList().size(), 2);
  QVERIFY(api.offer()["canRemember"].toBool());
  auto *apps = w->findChild<QObject *>("documentApplications");
  QVERIFY(apps);
  QTRY_COMPARE(apps->property("count").toInt(), 3);
  QTRY_COMPARE(apps->property("currentValue").toString(), handler);
  QVERIFY(capture("doc-shortcut"));
  QVERIFY(!api.accept(ticket(), "copy", "app-3", false, false));
  ++v.inputVersion;
  QVERIFY(!api.accept(ticket(), "copy", handler, false, false));
  api.dismiss();
  QVERIFY(api.preview({url}));
  ++v.viewerGeneration;
  QVERIFY(!api.accept(ticket(), "copy", handler, false, false));
  api.dismiss();
  v.receiveFiles({url, linkUrl});
  QTRY_VERIFY(!ticket().isEmpty());
  QVERIFY(prompt->setProperty("remember", true));
  QVERIFY(click("commitSend"));
  QTRY_COMPARE(item()["opening"].toString(), "waiting");
  QTRY_VERIFY(idle());
  const auto remoteName = item()["target"].toString();
  QCOMPARE(read(remote + "/" + remoteName), "new local changes");
  QVERIFY(remoteName != "overview.txt");
  QJsonObject request;
  auto pollOpen = [&] {
    for (auto &e : control.poll())
      if (e.kind == zeph::Event::Control) {
        const auto j =
            QJsonDocument::fromJson(QByteArray::fromStdString(e.text)).object();
        if (j["action"] == "openDocument")
          request = j;
      }
    return !request.isEmpty();
  };
  QTRY_VERIFY(pollOpen());
  QCOMPARE(request["file"].toString(), remoteName);
  QCOMPARE(request["app"].toString(), handler);
  QCOMPARE(request["epoch"].toInteger(), qint64(v.epoch));
  QCOMPARE(request["inputVersion"].toInteger(), qint64(v.inputVersion));
  QVERIFY(!QJsonDocument(request).toJson().contains(folder.toUtf8()));
  QVERIFY(host.claimUpload(request["file"].toString().toStdString(),
                           request["sha256"].toString().toStdString()));
  auto respond = [&](qint64 revision, qint64 op, bool ok) {
    QJsonObject ack{{"type", "ack"},
                    {"action", "openDocument"},
                    {"op", op},
                    {"ok", ok},
                    {"revision", revision},
                    {"epoch", qint64(v.epoch)}};
    return control.send(
        QJsonDocument(ack).toJson(QJsonDocument::Compact).toStdString());
  };
  auto op = request["op"].toInteger();
  QVERIFY(op > 0);
  auto revision = qint64(v.revision);
  QVERIFY(respond(revision + 1, op + 1, false));
  QTRY_COMPARE(qint64(v.revision), revision + 1);
  QCOMPARE(item()["opening"].toString(), "waiting");
  QVERIFY(respond(revision + 2, op, true));
  QTRY_COMPARE(item()["opening"].toString(), "launched");
  QVERIFY(api.preview({url}));
  QCOMPARE(api.offer()["selected"].toString(), handler);
  QVERIFY(api.offer()["remember"].toBool());
  const auto setting = "documents/" + v.deviceKey() + "/txt";
  auto stored = v.settings.value(setting).toMap();
  QCOMPARE(stored["handler"].toString().size(), 64);
  QCOMPARE(stored.size(), 2);
  request = {};
  QVERIFY(api.accept(ticket(), "copy", handler, true, false));
  ++v.inputVersion;
  QTRY_COMPARE(item()["opening"].toString(), "unavailable");
  QTRY_VERIFY(idle());
  QVERIFY(!pollOpen());
  // The data transfer may finish across a local-only pause. The separate
  // instruction to launch a Windows app must not be replayed afterwards.
  QVERIFY(api.preview({url}));
  QVERIFY(api.accept(ticket(), "copy", handler, true, false));
  ++v.viewerGeneration;
  QTRY_COMPARE(item()["opening"].toString(), "unavailable");
  QTRY_VERIFY(idle());
  QCOMPARE(phase(), "sent");
  QCOMPARE(read(remote + "/" + item()["target"].toString()),
           "new local changes");
  QVERIFY(!pollOpen());
  catalog(handler, "Writing pad", false);
  v.receiveFiles({linkUrl, url});
  QTRY_VERIFY(!ticket().isEmpty());
  QVERIFY(api.offer()["unavailable"].toBool());
  QVERIFY(api.offer()["selected"].toString().isEmpty());
  api.dismiss();
  if (qEnvironmentVariable("ZP_TEST_FINDER") == "1") {
    auto second = folder + "/Another sample.txt";
    QVERIFY(save(second, "another sample"));
    QVERIFY(launch({second, original}));
    QTRY_VERIFY(!ticket().isEmpty());
    QCOMPARE(api.offer()["files"].toList().size(), 2);
    QVERIFY(api.offer()["selected"].toString().isEmpty());
    QVERIFY(api.offer()["unavailable"].toBool());
    api.dismiss();
    QVERIFY(launch({}));
    QTRY_COMPARE(shortcuts.size(), 1);
    QCOMPARE(shortcuts.first().first().toString(), link);
    QTest::keyClick(w, Qt::Key_Escape);
    qInfo() << "finder-through-system single=1 multi=2 no-files=1";
  }
  QVERIFY(v.removeShortcut(link));
  v.remembered = false;
  v.isFusion = false;
  v.apps.clear();
  qInfo() << "shortcut=verified application-choice=verified "
             "request-identity=bound stale-input=rejected";
  qInfo() << "document-drop=reviewed remote-edit=returned "
             "changed-copy=rejected conflict=preserved folder=verified";
}
