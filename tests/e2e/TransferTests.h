#pragma once
#include "DocumentTests.h"
#include "DropTests.h"
#include "FileActionTests.h"
#include "SyncTests.h"
// Directory, writeback, cancel and revoke with a genuine Viewer and DTLS
// connection. For liveFiles the only allowed target is a fresh test folder.
#include "WritebackTests.h"
void ViewerTests::personalTransfer() { testTransfer(FileTest::Personal); }
void ViewerTests::transferCenter() {
  {
    TransferCenter files;
    auto &state = files.info;
    state = {{"open", true}, {"active", true}, {"name", "not-public.txt"}};
    QVERIFY(files.menuProgress("en", true).isEmpty());
    state["payload"] = true;
    state["down"] = true;
    state["total"] = 400;
    state["bytes"] = 278;
    QCOMPARE(files.menuProgress("zh", true), QStringLiteral("↓ 69%"));
    QCOMPARE(files.menuProgress("en", false), QStringLiteral("Receiving 69%"));
    state["down"] = false;
    state["batchIndex"] = 2;
    state["batchSize"] = 3;
    QCOMPARE(files.menuProgress("zh", true), QStringLiteral("↑ 2/3 69%"));
    state["paused"] = true;
    QCOMPARE(files.menuProgress("en", false), QStringLiteral("Paused"));
    state["paused"] = false;
    state["bytes"] = 400;
    QCOMPARE(files.menuProgress("en", true), QStringLiteral("Finishing…"));
    state["payload"] = false;
    state["saving"] = 1;
    QCOMPARE(files.menuProgress("en", true), QStringLiteral("Finishing…"));
    state["open"] = false;
    QVERIFY(files.menuProgress("en", true).isEmpty());
  }
  zeph::FileProgress p;
  p.id = 1;
  p.payload = true;
  TransferCenter::Rate rate;
  rate.observe(p, 100);
  p.bytes = 5000;
  p.resumed = 4000;
  rate.observe(p, 600);
  QCOMPARE(rate.perSecond, 2000.);
  rate.observe(p, 2600);
  QVERIFY(rate.waiting && !rate.perSecond);
  p.bytes += 200;
  rate.observe(p, 2800);
  QVERIFY(!rate.waiting && !rate.perSecond);
  p.bytes += 800;
  rate.observe(p, 3200);
  QCOMPARE(rate.perSecond, 2000.);
  p.paused = true;
  rate.observe(p, 3500);
  QVERIFY(!rate.waiting && !rate.perSecond && !rate.id);
  testTransfer(FileTest::Local);
}
void ViewerTests::liveFiles() { testTransfer(FileTest::LiveRead); }
void ViewerTests::scopedWriteback() { testTransfer(FileTest::LocalEdit); }
void ViewerTests::liveWriteback() { testTransfer(FileTest::LiveEdit); }
// The Windows harness creates an exclusive subdirectory in the disposable
// test installation's Exchange. Its ready.bin contains only a per-run nonce.
void ViewerTests::checkNearbyFiles(Viewer &v) {
  const auto identity = v.peerKey;
  const auto since = v.trustSince;
  const auto qa = qgetenv("ZP_TEST_QA_FILES");
  QVERIFY(qa.size() == 32 && std::all_of(qa.cbegin(), qa.cend(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  }));
  QVERIFY(!qEnvironmentVariableIsSet("ZP_TEST_PERSONAL_RETURN"));
  const auto epoch = v.epoch;
  const auto *peer = v.peer.get();
  auto authorized = [&] {
    const auto state = v.fileCenter.state();
    return peer && v.peer.get() == peer && v.epoch == epoch && v.personalControl() &&
           v.peerKey == identity && v.trustSince == since && !v.suspended &&
           v.routeKind() == "host/udp" && v.rights == zeph::personalRights &&
           zeph::granted(v.rights, zeph::fileRights) && state["download"].toBool() &&
           state["upload"].toBool() && state["newFolder"].toBool() &&
           !state["selectedFolder"].toBool() && !state["open"].toBool() &&
           !v.dataControls.isolatedBoard() && !v.dataControls.clipboardStatus().mode;
  };
  QVERIFY(authorized());
  QElapsedTimer elapsed;
  elapsed.start();
  const auto name = QByteArray("Zephpane-QA-") + qa;
  const auto root = name.toStdString();
  QTemporaryDir local(QDir::tempPath() + "/" + QString::fromLatin1(name) + "-XXXXXX");
  QVERIFY(local.isValid());
  const auto path = QDir(local.path()).canonicalPath();
  QVERIFY(!path.isEmpty());
  const auto payload = qa.repeated(2048) + QByteArray::fromHex("000aff");
  auto digest = [](const QByteArray &bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)
        .toHex().toStdString();
  };
  auto matches = [&](const QString &leaf, const QByteArray &bytes) {
    QFile file(local.filePath(leaf));
    return !QFileInfo(file).isSymLink() && file.open(QIODevice::ReadOnly) &&
           file.size() == bytes.size() && file.read(bytes.size()) == bytes;
  };
  // TransferCenter::start() would list both roots. Use only four exact-path
  // protocol requests, with no writeback, listing, clipboard or recycle support.
  std::unique_ptr<zeph::Exchange> files;
  try {
    files = std::make_unique<zeph::Exchange>(
        v.peer->port(zeph::Stream::Files), false, v.rights & zeph::fileRights,
        path.toStdString());
  } catch (...) {
    QFAIL("Cannot open the isolated file channel");
  }
  // Viewer closes TransferCenter before releasing the peer on disconnect or
  // rebind. Stop our worker synchronously while its port is still valid.
  const auto closed = QObject::connect(&v.fileCenter, &TransferCenter::closed,
      &v, [&] { files.reset(); }, Qt::DirectConnection);
  const auto release = qScopeGuard([&] {
    QObject::disconnect(closed);
    files.reset();
  });
  const auto inbox = root + "/inbox";
  const auto remote = inbox + "/probe.bin";
  auto run = [&](zeph::FileJob job, const QByteArray &bytes) {
    if (!files || !authorized() || elapsed.elapsed() >= 8500)
      return false;
    if (!job.directory)
      job.expected = digest(bytes);
    const auto id = files->submit(job);
    if (!id)
      return false;
    while (files && authorized() && elapsed.elapsed() < 8500) {
      const auto results = files->results();
      if (!results.empty()) {
        const auto &r = results.front();
        return results.size() == 1 && r.id == id && r.status == 0 &&
               r.actual == job.target && !r.conflict && r.backup.empty() &&
               (job.directory || (r.digest == job.expected && !r.progress.resumed &&
                r.progress.bytes == uint64_t(bytes.size()) && r.progress.files == 1));
      }
      QTest::qWait(10);
    }
    if (files)
      files->cancel(id);
    return false;
  };
  using Op = zeph::FileOp;
  QVERIFY(run({Op::Download, root + "/ready.bin", "ready.bin"}, qa));
  QVERIFY(matches("ready.bin", qa));
  zeph::FileJob create{Op::RemoteFolder, inbox, inbox, true};
  create.newFolder = true; // exclusive, refuse stale or same-name runs
  QVERIFY(run(create, {}));
  {
    QFile source(local.filePath("source.bin"));
    QVERIFY(source.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    QCOMPARE(source.write(payload), payload.size());
    QVERIFY(source.flush());
  }
  QVERIFY(run({Op::Upload, "source.bin", remote}, payload));
  QVERIFY(run({Op::Download, remote, "returned.bin"}, payload));
  QVERIFY(matches("returned.bin", payload));
  QVERIFY(authorized());
  files.reset();
  QVERIFY(local.remove());
  qInfo() << "nearby QA file roundtrip verified" << payload.size() << "bytes"
          << elapsed.elapsed() << "ms. Windows cleanup pending";
}

void ViewerTests::testTransfer(FileTest test) {
  using namespace zeph;
  const bool live = test == FileTest::LiveRead || test == FileTest::LiveEdit;
  const bool edit = test == FileTest::LocalEdit || test == FileTest::LiveEdit;
  auto address =
      qEnvironmentVariable(edit ? "ZP_TEST_WRITE_ADDRESS" : "ZP_TEST_FILES");
  if (live && address.isEmpty())
    QSKIP("Requires a separate approved Windows Exchange fixture");
  std::unique_ptr<Peer> host;
  std::unique_ptr<Exchange> exchange;
  QTemporaryDir files;
  QString code;
  Viewer v;
  v.setPreference("rememberDevices", false);
  v.setPreference("reduceMotion", true);
  auto save = [](QString path, QByteArray bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size();
  };
  QByteArray sample("Zephpane exchange\n");
  if (edit) {
    const auto token = live ? qEnvironmentVariable("ZP_TEST_WRITEBACK")
                            : QUuid::createUuid().toString(QUuid::Id128);
    QVERIFY(QRegularExpression(R"(\A[0-9a-f]{32}\z)").match(token).hasMatch());
    if (live)
      QVERIFY(address.startsWith("listen@"));
    sample = "Zephpane exchange " + token.toLatin1() + "\n";
  }
  if (!live) {
    QVERIFY(files.isValid());
    auto dir = QDir(files.path()).canonicalPath();
    QVERIFY(save(dir + "/Sample.txt", sample));
    QTcpServer unused;
    QVERIFY(unused.listen(QHostAddress::LocalHost));
    address = QString("127.0.0.1:%1").arg(unused.serverPort());
    unused.close();
    host = std::make_unique<Peer>(true, address.toStdString());
  }
  auto &model = v.fileCenter;
  QVERIFY(!model.start() && !model.reveal());
  v.connectHost(address);
  QVERIFY(QTest::qWaitFor(
      [&] {
        if (host)
          for (auto &e : host->poll())
            if (e.kind == Event::Pair)
              code = QString::fromStdString(e.text);
        return v.checkCodes() && (!host || !code.isEmpty());
      },
      30000));
  if (live)
    qInfo().noquote() << "PAIR" << v.status().section('\n', -1);
  else
    QVERIFY(v.status().contains(code));
  v.confirmPeer();
  auto grant =
      uint32_t(standard | fileRights | Forward | Audio | ClipText | ClipImage);
  if (test == FileTest::Personal) {
    const uint32_t allowed = standard | fileRights | clipboardRights;
    QTemporaryDir profile, source;
    QVERIFY(profile.isValid() && source.isValid());
    const auto dir = QDir(files.path()).canonicalPath();
    const auto home = QDir(profile.path()).canonicalPath();
    const auto path = QDir(source.path()).canonicalPath() + "/Note.txt";
    QVERIFY(save(path, "original") && save(home + "/Example.txt", "example"));
    exchange = std::make_unique<Exchange>(host->port(Stream::Files), true,
        allowed, dir.toStdString(), true, false, FileRoots{{"@home", home.toStdString()}});
    MemoryBoard board;
    ClipboardSync bridge(host->port(Stream::Clipboard), true, allowed);
    QTimer pump;
    bool failed = false;
    connect(&pump, &QTimer::timeout, [&] {
      failed |= !bridge.poll(board);
    });
    pump.start(5);
    QVERIFY(host->send(
        R"({"type":"reset","epoch":1,"revision":1,"device":"{BBD2F840-0000-0000-0000-000000000001}","mode":"desktop","rights":15})"));
    QTRY_VERIFY(v.connected());
    auto &data = v.dataControls;
    auto &docs = v.documentCenter;
    {
      // Same account and peer key. Only a code-based invitation lacks
      // the verified binding, including when the host is already paired.
      QTcpServer slot, target;
      QVERIFY(slot.listen(QHostAddress::LocalHost) && target.listen(QHostAddress::LocalHost));
      const int local = slot.serverPort();
      const auto port = target.serverPort();
      slot.close();
      v.accountDomain = "tcp-fixture";
      const auto record = "tcp/" + v.deviceKey();
      const QVariantList saved{QVariantMap{{"name", "Saved"}, {"local", local},
                                           {"target", int(port)}, {"automatic", true}}};
      v.settings.setValue(record, saved);
      auto rules = [&] { return data.tunnel()["rules"].toList(); };
      PortSharing ports(host->port(Stream::Tunnel), true, standard | Forward, Targets{port});
      QTimer poll;
      connect(&poll, &QTimer::timeout, [&] { ports.poll(); });
      poll.start(5);
      QVERIFY(v.expectedBinding.isEmpty());
      v.applyAccess({{"rights", int(standard | Forward)}});
      QTRY_VERIFY_WITH_TIMEOUT(data.tunnel()["ready"].toBool(), 2000);
      QVERIFY(!data.tunnel()["remember"].toBool() && rules().isEmpty() && !data.listening());
      QVERIFY(!data.addPort("Denied", local, local));
      QVERIFY(data.addPort("Once", local, port));
      QVERIFY(!data.changePort(local, "automatic"));
      QVERIFY(data.changePort(local, "start") && data.listening());
      v.applyAccess({{"rights", int(standard)}});
      QVERIFY(rules().isEmpty() && !data.listening());
      QCOMPARE(v.settings.value(record).toList(), saved);
      v.expectedBinding = QString(64, 'A');
      v.newApproval = true;
      v.applyAccess({{"rights", int(standard)}});
      QVERIFY(data.tunnel()["remember"].toBool() && !data.listening());
      QCOMPARE(rules().value(0).toMap()["name"].toString(), "Saved");
      v.accountDomain.clear();
      v.expectedBinding.clear();
      v.newApproval = false;
    }
    QJsonObject access{{"rights", int(allowed)}, {"inputVersion", 1},
                       {"fileVersion", 6}, {"writeback", true}, {"clipboardVersion", 3},
                       {"fileRoots", QJsonArray{"@home", "@malformed"}}, {"filePaste", true}};
    v.applyAccess(access);
    QCOMPARE(data.clipboardStatus().mode, 0u);
    QVERIFY(model.state()["locations"].toStringList().isEmpty());
    v.personalPair = v.remembered = true;
    v.applyAccess(access);
    QCOMPARE(model.state()["locations"].toStringList(), QStringList{"@home"});
    QTRY_VERIFY_WITH_TIMEOUT(data.clipboardStatus().ready, 1500);
    QCOMPARE(data.clipboardStatus().mode, uint32_t(BothWays));
    QCOMPARE(data.clipboardStatus().rights, uint32_t(clipboardRights));
    QVERIFY(data.clipboardStatus().confirms(ClipText) && data.clipboardStatus().confirms(ClipImage));
    QCOMPARE(board.writes, 0);
    QVERIFY(v.dropCenter.fromSurface({{"kind", "text"}, {"value", "explicit drop"}}, {}));
    QVERIFY(v.dropCenter.offer().isEmpty());
    QTRY_COMPARE(board.writes, 1);
    QCOMPARE(board.item.text, "explicit drop");
    QVERIFY(!failed);
    QVERIFY(model.start());
    auto idle = [&] { return !model.state()["loading"].toBool() && !model.hasWork(); };
    QTRY_VERIFY(idle());
    QVERIFY(model.browse(true, "@home"));
    QTRY_VERIFY(idle());
    QCOMPARE(model.remote().size(), 1);
    QCOMPARE(model.remote().first().toMap()["name"].toString(), "Example.txt");
    QVERIFY(!model.compareFolders());
    // Simulate a mixed-size batch without writing a large fixture file.
    constexpr uint64_t mib = 1024 * 1024;
    ClipboardBudget allowance;
    QVERIFY(allowance.charge(480 * mib));
    QVERIFY(!allowance.charge(32 * mib + 1));
    QVERIFY(allowance.charge(32 * mib));
    QVERIFY(!allowance.fits(1) && allowance.charge(0));
    auto copied = [&] { return isolatedFiles(data.isolatedBoard()); };
    auto offer = [&](std::vector<std::string> paths) {
      board.item = {};
      board.item.files = std::move(paths);
      ++board.number;
    };
    offer({"@home/Example.txt"});
    QTRY_COMPARE(data.clip()["files"].toInt(), 1);
    QVERIFY(copied().isEmpty());
    QVERIFY(QDir(home).mkpath("Project/空目录"));
    QVERIFY(save(home + "/Project/text.txt", "copy"));
    const auto firstOffer = data.clip()["finderOffer"].toString();
    QVERIFY(!firstOffer.isEmpty());
    offer({"@home/Example.txt", "@home/Project"});
    QTRY_COMPARE(data.clip()["files"].toInt(), 2);
    QVERIFY(copied().isEmpty());
    QVERIFY(!data.prepareFinder(firstOffer));
    const auto currentOffer = data.clip()["finderOffer"].toString();
    QVERIFY(data.prepareFinder(currentOffer));
    QVERIFY(!data.prepareFinder(currentOffer));
    QTRY_COMPARE(copied().size(), 2);
    QVERIFY(data.clip()["finderOffer"].toString().isEmpty());
    const auto staged = copied();
    QVERIFY(data.clip()["pastedFiles"].toBool());
    QVERIFY(!data.clip()["copyFailed"].toBool());
    QVERIFY(pastedPaths(data.isolatedBoard(), data.isolatedBoard()->sequence()).isEmpty());
    QCOMPARE(QFileInfo(staged.first()).fileName(), "Example.txt");
    QVERIFY(QFileInfo(staged[1] + "/空目录").isDir());
    QFile stagedFile(staged[1] + "/text.txt");
    QVERIFY(stagedFile.open(QIODevice::ReadOnly));
    QCOMPARE(stagedFile.readAll(), "copy");
    stagedFile.close();
    QVERIFY(model.state()["remote"].toString() == "@home");
    QVERIFY(idle());
    QCOMPARE(board.writes, 1);
    QCOMPARE(data.clip()["fileCount"].toInt(), 2);
    QVERIFY(save(home + "/Project/Example.txt", "second"));
    offer({"@home/Project/Example.txt"});
    QTRY_VERIFY(!data.clip()["finderOffer"].toString().isEmpty());
    QVERIFY(!data.clip()["pastedFiles"].toBool());
    QCOMPARE(copied(), staged);
    data.expectCopy();
    QCOMPARE(data.clip()["files"].toInt(), 0);
    offer({"@home/Example.txt", "@home/Project/Example.txt"});
    QTRY_VERIFY(data.clip()["pastedFiles"].toBool());
    const auto duplicate = copied();
    QCOMPARE(duplicate.size(), 2);
    QCOMPARE(QFileInfo(duplicate[1]).fileName(), "Example (2).txt");
    QFile second(duplicate[1]);
    QVERIFY(second.open(QIODevice::ReadOnly));
    QCOMPARE(second.readAll(), "second");
    second.close();
    QSignalSpy refusedCopy(&data, &DataControls::finderCopyFailed);
    data.expectCopy();
    QVERIFY(!data.clip()["pastedFiles"].toBool());
    offer({"@home/AppData/secrets.txt"});
    QTRY_COMPARE(data.clip()["files"].toInt(), 1);
    QTRY_VERIFY(!data.clip()["staging"].toBool());
    QCOMPARE(copied(), duplicate);
    QVERIFY(QFileInfo::exists(duplicate.first()));
    QVERIFY(!data.clip()["pastedFiles"].toBool());
    QVERIFY(data.clip()["copyFailed"].toBool());
    QCOMPARE(refusedCopy.count(), 1);
    model.pause(true);
    data.expectCopy();
    QVERIFY(!data.clip()["copyFailed"].toBool());
    offer({"@home/Project"});
    QTRY_VERIFY(data.clip()["staging"].toBool());
    QVERIFY(data.clip()["copyPaused"].toBool());
    const auto job = data.clip()["finderJob"].toString();
    QVERIFY(data.cancelFinder(job));
    QTRY_VERIFY(idle());
    QCOMPARE(copied(), duplicate);
    QVERIFY(data.prepareFinder(data.clip()["finderOffer"].toString()));
    QVERIFY(!data.cancelFinder(job));
    QVERIFY(data.clip()["copyPaused"].toBool());
    auto *localBoard = data.isolatedBoard();
    QVERIFY(localBoard->write(Clip{"newer copy"}, localBoard->sequence()));
    QTRY_VERIFY(!data.clip()["staging"].toBool());
    model.pause(false);
    QTRY_VERIFY(idle());
    QVERIFY(copied().isEmpty());
    QVERIFY(!QFileInfo::exists(staged[0]) && !QFileInfo::exists(duplicate[0]));
    QCOMPARE(refusedCopy.count(), 1);
    QVERIFY(!data.clip()["copyFailed"].toBool());
    QVERIFY(!data.clip()["pastedFiles"].toBool());
    QVERIFY(model.browse(true, "@home"));
    QTRY_VERIFY(idle());
    // Exercise the two-phase paste with a private pasteboard and
    // the same file service as a real host. No system clipboard or keystrokes.
    const auto project = QDir(source.path()).canonicalPath() + "/MacFolder";
    QVERIFY(QDir().mkpath(project + "/空") && save(project + "/sample.txt", "from Mac"));
    const auto otherNote = QDir(source.path()).canonicalPath() + "/Other/Note.txt";
    QVERIFY(QDir().mkpath(QFileInfo(otherNote).absolutePath()) && save(otherNote, "second"));
    QVERIFY(copyFixtureFiles(localBoard, {path, otherNote, project}));
    QSignalSpy pasteHints(&docs, &DocumentCenter::directResult);
    QJsonObject target{{"id", 3}, {"geometry", 1}, {"track", 7}};
    QVERIFY(!docs.pasteFromFinder(target, localBoard->sequence() - 1));
    QVERIFY(docs.pasteFromFinder(target, localBoard->sequence()));
    QVERIFY(!docs.pasteFromFinder(target, localBoard->sequence()));
    auto receive = [&](QString action) {
      QJsonObject found;
      const bool arrived = QTest::qWaitFor([&] {
        for (auto &e : host->poll()) {
          if (e.kind != Event::Control)
            continue;
          auto msg = QJsonDocument::fromJson(QByteArray::fromStdString(e.text)).object();
          if (msg["action"].toString() == action)
            found = msg;
        }
        return !found.isEmpty();
      }, 2800);
      return arrived ? found : QJsonObject{};
    };
    QVERIFY(docs.pastingFiles());
    QCOMPARE(pasteHints.size(), 1);
    QCOMPARE(pasteHints.takeFirst().first().toString(), "pasteSending");
    auto begin = receive("beginPaste");
    QVERIFY(!begin.isEmpty());
    const auto ticket = begin.value("ticket").toString();
    QVERIFY(!begin.contains("items") && !begin.contains("board"));
    QVERIFY(exchange->beginPaste(ticket.toStdString()));
    auto ack = [&](QJsonObject op) {
      docs.reply({{"action", op["action"]}, {"op", op["op"]}, {"ok", true}});
    };
    ack(begin);
    auto commit = receive("pasteFiles");
    QCOMPARE(commit["ticket"].toString(), ticket);
    QCOMPARE(commit["items"].toArray(), QJsonArray({"Note.txt", "Note (2).txt", "MacFolder"}));
    QVERIFY(!QJsonDocument(commit).toJson().contains(path.toUtf8()));
    const auto picked = exchange->takePaste(ticket.toStdString(),
                                              {"Note.txt", "Note (2).txt", "MacFolder"});
    QCOMPARE(picked.size(), 3u);
    QFile duplicateUpload(dir + "/" + QString::fromStdString(picked.at(1)));
    QVERIFY(duplicateUpload.open(QIODevice::ReadOnly));
    QCOMPARE(duplicateUpload.readAll(), "second");
    duplicateUpload.close();
    const auto folder = dir + "/" + QString::fromStdString(picked.back());
    QVERIFY(QFileInfo(folder + "/空").isDir());
    QFile uploaded(folder + "/sample.txt");
    QVERIFY(uploaded.open(QIODevice::ReadOnly));
    QCOMPARE(uploaded.readAll(), "from Mac");
    uploaded.close();
    ack(commit);
    QVERIFY(!docs.pastingFiles());
    QCOMPARE(pasteHints.size(), 1);
    QCOMPARE(pasteHints.takeFirst().first().toString(), "pasteDelivered");
    QTRY_VERIFY(idle());
    QVERIFY(docs.pasteFromFinder(target, localBoard->sequence()));
    auto stale = receive("beginPaste");
    QVERIFY(!stale.isEmpty());
    QVERIFY(copyFixtureFiles(localBoard, {path}));
    ack(stale);
    QVERIFY(!docs.pastingFiles());
    QCOMPARE(pasteHints.size(), 2);
    QCOMPARE(pasteHints.last().first().toString(), "pasteInterrupted");
    {
      QTemporaryDir targetDir;
      QVERIFY(targetDir.isValid());
      auto root = QDir(targetDir.path()).canonicalPath();
      QVERIFY(save(root + "/Note.txt", "keep") && QDir(root).mkdir("MacFolder"));
      v.isFusion = true;
      docs.supportsDrop = true;
      QSignalSpy sheets(&docs, &DocumentCenter::presented);
      const QList<QUrl> files{QUrl::fromLocalFile(path), QUrl::fromLocalFile(project)};
      QJsonObject item{{"app", "explorer"}, {"id", 3}, {"geometry", 1}, {"track", 7}};
      QVERIFY(!docs.dropOnWindow(files, item, {{"x", -1}, {"y", .5}}));
      item["dropPreview"] = true;
      item["width"] = 1200;
      item["height"] = 740;
      QJsonObject location{{"x", .25}, {"y", .5}};
      docs.previewDrop(item, location, 16);
      auto blocked = receive("dropPreview");
      blocked["dropInto"] = "pickFolder";
      blocked["folderName"] = "not-to-be-forwarded";
      auto warning = docs.dropHint(item, blocked);
      QCOMPARE(warning["serial"].toInt(), 16);
      QCOMPARE(warning["dropInto"].toString(), QString("pickFolder"));
      QVERIFY(!warning.contains("folderName") && !warning.contains("row"));
      docs.previewDrop(item, location, 17);
      auto hover = receive("dropPreview");
      QVERIFY(!hover.isEmpty() && !hover.contains("items") && !hover.contains("ticket"));
      QVERIFY(!hover.contains("serial") && !hover.contains("viewerGeneration"));
      hover["dropInto"] = "child";
      hover["rowLeft"] = 110;
      hover["rowTop"] = 350;
      hover["rowRight"] = 1190;
      hover["rowBottom"] = 391;
      auto oldRow = item;
      oldRow["track"] = 8;
      QVERIFY(docs.dropHint(oldRow, hover).isEmpty());
      auto hint = docs.dropHint(item, hover);
      QCOMPARE(hint["serial"].toInt(), 17);
      QCOMPARE(hint["row"].toArray(), (QJsonArray{110, 350, 1190, 391}));
      QVERIFY(docs.dropHint(item, hover).isEmpty());
      location["previewOp"] = hint["op"];
      QVERIFY(docs.dropOnWindow(files, item, location));
      auto request = receive("beginDrop");
      QCOMPARE(request["previewOp"], hover["op"]);
      QVERIFY(!request.isEmpty() && !QJsonDocument(request).toJson().contains(path.toUtf8()));
      const auto key = request["ticket"].toString().toStdString();
      QVERIFY(!exchange->beginDrop(key, root.toStdString(), {{"../Note.txt"}}));
      QVERIFY(exchange->beginDrop(key, root.toStdString(), {{"Note.txt"}, {"MacFolder", true}}));
      ack(request);
      auto ready = receive("finishDrop");
      QCOMPARE(ready["ticket"], request["ticket"]);
      QVERIFY(model.lastFinished.value("delivering").toBool());
      QCOMPARE(model.windowBatch.size(), 2);
      QCOMPARE(model.lastFinished.value("batchId").toULongLong(), model.windowBatch.front());
      QCOMPARE(model.lastFinished.value("items").toInt(), 2);
      QCOMPARE(model.lastFinished.value("bytes").toLongLong(), 16);
      model.finishDelivery("not-this-upload", true);
      QVERIFY(model.lastFinished.value("delivering").toBool());
      auto names = exchange->takeDrop(key);
      QCOMPARE(names.size(), 2u);
      QVERIFY(exchange->takeDrop(key).empty());
      QVERIFY(names.front() != "Note.txt" && names.back() != "MacFolder");
      auto content = [&](QString name) {
        QFile f(root + "/" + name);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
      };
      QCOMPARE(content("Note.txt"), "keep");
      QCOMPARE(content(QString::fromStdString(names.front())), "original");
      QCOMPARE(content(QString::fromStdString(names.back()) + "/sample.txt"), "from Mac");
      QVERIFY(QFileInfo(root + "/" + QString::fromStdString(names.back()) + "/空").isDir());
      QVERIFY(!QFileInfo::exists(root + "/MacFolder/sample.txt"));
      docs.reply({{"action", ready["action"]}, {"op", ready["op"]},
                  {"ok", true}, {"dropInto", "child"}});
      QVERIFY(!model.lastFinished.value("delivering").toBool());
      QVERIFY(!model.lastFinished.value("status").toInt());
      QVERIFY(model.lastFinished.value("savedCopy").toBool());
      QCOMPARE(model.lastFinished.value("placed").toString(), "child");
      QVERIFY(!model.locateReceipt(model.lastFinished.value("seq").toLongLong()));
      QVERIFY(model.windowBatch.isEmpty());
      QCOMPARE(model.lastFinished.value("items").toInt(), 2);
      QCOMPARE(model.lastFinished.value("bytes").toLongLong(), 16);
      QVERIFY(!model.lastFinished.contains("name"));
      const auto receipt = v.dropCenter.receipts().first().toMap();
      QVERIFY(receipt.value("ok").toBool());
      const auto detail = receipt.value("message").toString();
      QVERIFY(detail.contains("子文件夹") || detail.contains("子資料夾") || detail.contains("Subfolder"));
      QVERIFY(!docs.droppingFiles() && docs.offer().isEmpty());
      // Finder selections may change between choosing the files and the
      // destination being confirmed. The worker can outrun the UI's timer.
      const auto base = QFileInfo(path).absolutePath();
      const auto gone = base + "/Moved.txt", later = base + "/Later.txt";
      const auto before = QDir(root).entryList(QDir::Files);
      QVERIFY(save(gone, "moving") && save(later, "later"));
      QVERIFY(docs.dropOnWindow({QUrl::fromLocalFile(path), QUrl::fromLocalFile(gone),
                                 QUrl::fromLocalFile(later)}, item, {{"x", .25}, {"y", .5}}));
      const auto changed = receive("beginDrop");
      QVERIFY(exchange->beginDrop(changed["ticket"].toString().toStdString(),
                                  root.toStdString(), {{"Note.txt"}, {"Moved.txt"}, {"Later.txt"}}));
      QVERIFY(QFile::rename(gone, gone + ".moved"));
      model.tick.stop();
      ack(changed);
      QCOMPARE(model.windowBatch.size(), 3);
      const auto missingJob = model.windowBatch.at(1);
      auto workerFinished = [&] {
        const auto p = model.exchange->progress();
        return p.awaitingResult && !p.pending && !p.id;
      };
      QTRY_VERIFY_WITH_TIMEOUT(workerFinished(), 2000);
      model.process();
      model.tick.start();
      QVERIFY(!QFileInfo::exists(root + "/Later.txt"));
      auto added = QDir(root).entryList(QDir::Files);
      for (const auto &name : before)
        added.removeAll(name);
      QCOMPARE(added.size(), 1);
      QCOMPARE(content(added.front()), "original");
      QCOMPARE(model.lastFinished["id"].toULongLong(), missingJob);
      QVERIFY(model.lastFinished["status"].toInt() && model.lastFinished["status"].toInt() != ZP_FILE_STOPPED);
      QVERIFY(model.lastFinished["unconfirmed"].toBool());
      QVERIFY(!v.dropCenter.receipts().first().toMap().value("ok").toBool());
      QVERIFY(!docs.droppingFiles() && !model.hasWork());
      QVERIFY(!receive("cancelDrop").isEmpty());
      exchange->cancelDrop();
      // Only one directly received document can be claimed for application
      // activation. Bind the actual conflict-renamed file to the received bytes.
      QVERIFY(docs.dropOnWindow({QUrl::fromLocalFile(path)}, item, {{"x", .25}, {"y", .5}}));
      auto textRequest = receive("beginDrop");
      const auto textTicket = textRequest["ticket"].toString().toStdString();
      QVERIFY(exchange->beginDrop(textTicket, root.toStdString(), {{"Note.txt"}}));
      ack(textRequest);
      auto textReady = receive("finishDrop");
      std::string digest;
      auto delivered = exchange->takeDrop(textTicket, &digest);
      QCOMPARE(delivered.size(), 1u);
      QCOMPARE(digest, QCryptographicHash::hash("original", QCryptographicHash::Sha256).toHex().toStdString());
      QCOMPARE(content(QString::fromStdString(delivered.front())), "original");
      QVERIFY(exchange->takeDrop(textTicket, &digest).empty() && digest.empty());
      ack(textReady);
      QVERIFY(!v.dropCenter.receipts().isEmpty());
      QVERIFY(v.dropCenter.receipts().first().toMap().value("ok").toBool());
      QVERIFY(!QJsonDocument::fromVariant(v.dropCenter.receipts()).toJson().contains("Note.txt"));
      item["finderDrag"] = true;
      item["epoch"] = qint64(v.epoch);
      auto priorSource = v.sources.value(3);
      v.sources.insert(3, item);
      auto outgoing = item;
      outgoing["inputVersion"] = qint64(v.inputVersion);
      outgoing["gesture"] = 92;
      outgoing["items"] = QJsonArray{QJsonObject{{"path", "@home/Note.txt"}, {"folder", false}}};
      auto denied = outgoing;
      denied.remove("items");
      denied["problem"] = "scope";
      QCOMPARE(v.dropCenter.explorerOffer(denied)["problem"].toString(), "scope");
      denied["problem"] = "selection";
      denied["unclearItem"] = true;
      const auto ambiguous = v.dropCenter.explorerOffer(denied);
      QCOMPARE(ambiguous["problem"].toString(), "unclearItem");
      QVERIFY(!ambiguous.contains("items"));
      denied.remove("unclearItem");
      QCOMPARE(v.dropCenter.explorerOffer(denied)["problem"].toString(), "selection");
      denied["problem"] = "preparing";
      auto preparing = v.dropCenter.explorerOffer(denied);
      QCOMPARE(preparing["problem"].toString(), "preparing");
      QVERIFY(!preparing.contains("items"));
      denied["problem"] = "untrusted error";
      QVERIFY(v.dropCenter.explorerOffer(denied).isEmpty());
      auto offer = v.dropCenter.explorerOffer(outgoing);
      auto entry = offer["items"].toArray().first().toObject();
      QCOMPARE(entry["name"].toString(), "Note.txt");
      QVERIFY(!entry.contains("path") && !entry["token"].toString().isEmpty());
      // Use the real file channel and Finder's native promise delegate. A
      // different window cannot redeem, cancel or replay an Explorer drag.
      outgoing["items"] = QJsonArray{QJsonObject{{"path", "@home/Example.txt"}, {"folder", false}}};
      auto dragToken = [&] {
        return v.dropCenter.explorerOffer(outgoing)["items"].toArray().at(0)
            .toObject()["token"].toString();
      };
      auto &drop = v.dropCenter;
      const auto keyOut = dragToken();
      QVERIFY(!keyOut.isEmpty());
      int refused{};
      auto reject = [&](finder::Staging data) {
        QVERIFY(!data);
        ++refused;
      };
      drop.resolveExport("explorer", 4, keyOut, reject);
      QCOMPARE(refused, 1);
      finder::Promise promise{"Example.txt", false, std::make_shared<std::atomic_bool>(true),
        [&](finder::Ready ready) { drop.resolveExport("explorer", 3, keyOut, std::move(ready)); }};
      const auto result = std::make_shared<int>(0);
      finder::fulfill(promise, root + "/Example.txt", [result](bool ok) { *result = ok ? 1 : -1; });
      QTRY_COMPARE_WITH_TIMEOUT(*result, 1, 3500);
      QCOMPARE(content("Example.txt"), "example");
      QVERIFY(model.lastFinished.value("delivering").toBool());
      drop.resolveExport("explorer", 3, keyOut, reject);
      QCOMPARE(refused, 2);
      auto done = QJsonObject{{"type", "finderDone"}, {"id", 3}, {"token", keyOut}};
      drop.exportRequest("other", done, true);
      QVERIFY(drop.exports.contains(keyOut));
      QVERIFY(model.lastFinished.value("delivering").toBool());
      drop.exportRequest("explorer", done, true);
      QVERIFY(!drop.exports.contains(keyOut));
      QVERIFY(model.lastFinished.value("unconfirmed").toBool());
      QVERIFY(!model.lastFinished.value("delivering").toBool());
      // A Finder reply may cross a view change after the download finished.
      // Do not report success for a stale reply, or wait forever on cancel.
      for (int scenario = 0; scenario < 3; ++scenario) {
        const auto ticket = dragToken();
        QVERIFY(!ticket.isEmpty());
        drop.resolveExport("explorer", 3, ticket, [](finder::Staging) {});
        QTRY_VERIFY_WITH_TIMEOUT(drop.exports.value(ticket).root, 3200);
        QVERIFY(model.hasWork());
        QVERIFY(model.lastFinished.value("delivering").toBool());
        done["token"] = ticket;
        done["saved"] = true;
        done["savedCopy"] = true;
        if (scenario == 1)
          drop.cancelDownloads();
        else
          drop.exportRequest("explorer", done, scenario == 2);
        QVERIFY(!model.lastFinished.value("delivering").toBool());
        QCOMPARE(model.lastFinished.value("unconfirmed").toBool(), scenario != 2);
        QCOMPARE(model.lastFinished.value("savedCopy").toBool(), scenario == 2);
        const auto sequence = model.lastFinished.value("seq");
        drop.exportRequest("explorer", done, true);
        QCOMPARE(model.lastFinished.value("seq"), sequence);
      }
      // Finder may ask for several items, then publish the second first.
      done.remove("savedCopy");
      const auto firstSave = dragToken(), nextSave = dragToken();
      drop.resolveExport("explorer", 3, firstSave, [](finder::Staging) {});
      drop.resolveExport("explorer", 3, nextSave, [](finder::Staging) {});
      QTRY_COMPARE_WITH_TIMEOUT(model.state().value("saving").toInt(), 2, 3500);
      const auto firstId = model.confirming.value(firstSave).value("id");
      QVERIFY(firstId.isValid());
      done["token"] = nextSave;
      drop.exportRequest("explorer", done, true);
      QVERIFY(model.hasWork());
      QCOMPARE(model.state().value("saving").toInt(), 1);
      const auto remaining = model.state().value("lastFinished").toMap();
      QCOMPARE(remaining.value("id"), firstId);
      QVERIFY(remaining.value("delivering").toBool());
      drop.exportRequest("explorer", done, true);
      QCOMPARE(model.state().value("saving").toInt(), 1);
      done["token"] = firstSave;
      drop.exportRequest("explorer", done, true);
      QCOMPARE(model.state().value("saving").toInt(), 0);
      QCOMPARE(model.lastFinished.value("id"), firstId);
      QVERIFY(!model.lastFinished.value("delivering").toBool());
      const auto cancelled = dragToken();
      drop.resolveExport("explorer", 3, cancelled, reject);
      QVERIFY(!drop.downloads.isEmpty());
      drop.cancelDownloads();
      QCOMPARE(refused, 3);
      QVERIFY(drop.downloads.isEmpty() && drop.exports.isEmpty());
      drop.resolveExport("explorer", 3, cancelled, reject);
      QCOMPARE(refused, 4);
      // The exchange acknowledges cancellation on its worker tick.
      QTRY_VERIFY_WITH_TIMEOUT(!model.hasWork(), 1800);
      QCOMPARE(refused, 4);
      outgoing["geometry"] = 2;
      QVERIFY(v.dropCenter.explorerOffer(outgoing).isEmpty());
      outgoing["geometry"] = 1;
      outgoing["items"] = QJsonArray{QJsonObject{{"path", "../bad.txt"}, {"folder", false}}};
      QVERIFY(v.dropCenter.explorerOffer(outgoing).isEmpty());
      if (priorSource.isEmpty())
        v.sources.remove(3);
      else
        v.sources.insert(3, priorSource);
      QCOMPARE(sheets.size(), 0);
      v.isFusion = docs.supportsDrop = false;
    }
    QVERIFY(!model.hasWork());
    QTRY_VERIFY(idle());
    const QList<QUrl> urls{QUrl::fromLocalFile(path)};
    docs.receiveFiles(urls);
    QTRY_VERIFY(!docs.offer().isEmpty());
    QVERIFY(docs.items().isEmpty());
    docs.dismiss();
    QSignalSpy popups(&docs, &DocumentCenter::presented);
    QVERIFY(docs.preview(urls));
    QVERIFY(docs.offer().isEmpty());
    QCOMPARE(popups.size(), 0);
    auto first = [&] { return docs.items().value(0).toMap(); };
    QTRY_COMPARE(first()["phase"].toString(), "sent");
    const auto key = first()["id"].toString();
    QCOMPARE(first()["target"].toString(), "@home/Note.txt");
    auto read = [](QString p) {
      QFile f(p);
      return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
    };
    // A change after a click blocks auto-publish. A new click in the
    // current view can proceed only with the current personal grant.
    QVERIFY(save(home + "/Note.txt", "update"));
    QVERIFY(docs.retrieve(key));
    ++v.inputVersion;
    QTRY_COMPARE(first()["phase"].toString(), "review");
    QCOMPARE(read(path), "original");
    ++v.epoch;
    ++v.viewerGeneration;
    v.newApproval = true;
    QVERIFY(!docs.retrieve(key));
    v.newApproval = false;
    QVERIFY(docs.retrieve(key));
    QTRY_COMPARE(first()["phase"].toString(), "saved");
    QCOMPARE(read(path), "update");

    // Finder drops onto the two-pane browser have an explicit destination.
    // A default Open With policy must not divert them to Temporary/Exchange.
    QTRY_VERIFY(idle());
    const auto homeTicket = docs.folderTicket();
    QVERIFY(!homeTicket.isEmpty());
    const auto rule = "documents/" + v.deviceKey() + "/txt";
    v.settings.setValue(rule, QVariantMap{{"mode", "temporary"}, {"handler", "another-app"}});
    QVERIFY(model.browse(true, "@home/Project"));
    QTRY_VERIFY(idle());
    QVERIFY(!docs.copyHere(urls, homeTicket));
    QVERIFY(docs.copyHere(urls, docs.folderTicket()));
    QTRY_VERIFY(idle() && first()["phase"] == "sent");
    QCOMPARE(first()["mode"].toString(), "copy");
    QCOMPARE(first()["target"].toString(), "@home/Project/Note.txt");
    QCOMPARE(read(home + "/Project/Note.txt"), "update");
    QCOMPARE(v.settings.value(rule).toMap()["mode"].toString(), "temporary");
    QVERIFY(docs.remove(first()["id"].toString()));
    QCOMPARE(first()["id"].toString(), key);
    v.settings.remove(rule);
    QVERIFY(model.browse(true, "@home"));
    QTRY_VERIFY(idle());

    // A completed Finder copy belongs to the local pasteboard. It survives
    // tearing down the clipboard channel, but not the next local copy.
    data.expectCopy();
    offer({"@home/Example.txt"});
    QTRY_VERIFY(data.clip()["pastedFiles"].toBool());
    auto detached = data.isolatedOwner();
    const auto stagedPath = copied().value(0);
    QCOMPARE(read(stagedPath), "example");

    // Hiding the desktop retains the file grant, not a previous click.
    // A copy already on its way must not update the original in the new view.
    QVERIFY(data.synchronize(0, 0, false));
    auto filesOnly = access;
    filesOnly["rights"] = int(Desktop | fileRights);
    filesOnly["supportsTransferView"] = true;
    filesOnly["transferView"] = true;
    filesOnly["background"] = true;
    filesOnly["filePaste"] = false;
    filesOnly["inputVersion"] = 3;
    QVERIFY(save(home + "/Note.txt", "file-only"));
    QVERIFY(docs.retrieve(key));
    ++v.epoch;
    v.applyAccess(filesOnly);
    QVERIFY(v.transfersOnly() && v.inBackground() && !docs.acceptsPaste());
    QCOMPARE(read(stagedPath), "example");
    {
      auto original = detached.lock();
      QVERIFY(original && !data.isolatedBoard());
      QVERIFY(original->write(Clip{"copied locally"}, original->sequence()));
    }
    QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(stagedPath) && detached.expired(), 1800);
    QVERIFY(model.state()["writeback"].toBool());
    QTRY_COMPARE(first()["phase"].toString(), "review");
    QCOMPARE(read(path), "update");
    QVERIFY(!docs.publish(key, first()["digest"].toString()));
    filesOnly["transferView"] = false;
    v.applyAccess(filesOnly);
    QVERIFY(v.inBackground() && !v.transfersOnly() && !docs.retrieve(key));
    filesOnly["transferView"] = true;
    filesOnly["paused"] = true;
    v.applyAccess(filesOnly);
    QVERIFY(!docs.retrieve(key));
    filesOnly["paused"] = false;
    v.applyAccess(filesOnly);
    v.newApproval = true;
    QVERIFY(!docs.retrieve(key));
    v.newApproval = false;
    QVERIFY(docs.retrieve(key));
    QTRY_COMPARE(first()["phase"].toString(), "saved");
    QCOMPARE(read(path), "file-only");
    QVERIFY(save(path, "local") && save(home + "/Note.txt", "remote"));
    QVERIFY(docs.retrieve(key));
    QTRY_COMPARE(first()["phase"].toString(), "conflict");
    QCOMPARE(read(path), "local");
    QCOMPARE(read(first()["result"].toString()), "remote");
    ++v.epoch;
    v.applyAccess(access);
    QCOMPARE(data.clipboardStatus().mode, 0u);
    QTRY_VERIFY(idle());
    const QString remote = "@home/Example.txt";
    const QString local = QDir(v.bundles.path()).canonicalPath() + "/Exchange/Example.txt";
    model.pause(true);
    QCOMPARE(model.copyItems(true, {remote}), 1);
    const auto checkpoint = model.interrupted();
    QCOMPARE(checkpoint.items.size(), 1);
    QCOMPARE(model.copies.size(), 1);
    model.exchange->cancel(model.copies.constBegin().key());
    model.pause(false);
    QTRY_VERIFY(idle());
    model.clearHistory();
    auto changedRoot = checkpoint;
    changedRoot.locations.clear();
    model.offerInterrupted(changedRoot);
    QVERIFY(model.history().isEmpty());
    QCOMPARE(model.reviewCount(), 1);
    model.dismissFileNotice();
    QCOMPARE(model.reviewCount(), 0);
    auto reduced = checkpoint;
    reduced.grant &= ~FileReceive;
    model.offerInterrupted(reduced);
    QVERIFY(model.history().isEmpty());
    QCOMPARE(model.reviewCount(), 1);
    auto noticeOnly = checkpoint;
    noticeOnly.forgetJobs();
    noticeOnly.forgetJobs();
    QVERIFY(noticeOnly.root.isEmpty() && noticeOnly.items.isEmpty() && !noticeOnly.grant);
    QCOMPARE(noticeOnly.count(), 1);
    model.offerInterrupted(noticeOnly);
    QCOMPARE(model.reviewCount(), 1);
    QVERIFY(model.history().isEmpty() && !model.hasWork());
    model.dismissFileNotice();
    auto batch = checkpoint;
    for (int i = 1; i < 256; ++i) {
      auto item = checkpoint.items.first();
      item.job.target = "queued-" + std::to_string(i) + ".txt";
      batch.items.append(std::move(item));
    }
    batch.items.last().job.expected = std::string(64, 'a');
    batch.items.last().committing = true;
    model.offerInterrupted(batch);
    QVERIFY(!model.hasWork() && !QFileInfo::exists(local));
    QCOMPARE(model.waitingCopies(), 256);
    QCOMPARE(model.reviewCount(), 0);
    const auto next = model.interrupted();
    QCOMPARE(next.items.size(), 256);
    QVERIFY(next.items.last().committing);
    QVERIFY(!model.history().first().toMap().contains("status"));
    const auto discarded = model.history().at(1).toMap()["retry"].toString();
    QVERIFY(model.dismissInterrupted(discarded) && !model.retry(discarded));
    const auto changed = model.history().last().toMap()["retry"].toString();
    QVERIFY(model.retry(changed));
    QTRY_VERIFY(idle());
    QCOMPARE(model.recent.first().toMap()["status"].toInt(), ZP_FILE_CHANGED);
    QVERIFY(!QFileInfo::exists(model.folder + "/queued-255.txt"));
    QCOMPARE(model.waitingCopies(), 254);
    const auto copyTicket = model.history().first().toMap()["retry"].toString();
    QVERIFY(!copyTicket.isEmpty() && model.retry(copyTicket) && !model.retry(copyTicket));
    QTRY_VERIFY(idle());
    QCOMPARE(model.interrupted().items.size(), 253);
    QCOMPARE(model.history().size(), 255); // Two results, no duplicate canceled rows.
    model.clearHistory();
    QVERIFY(model.interrupted().items.isEmpty());
    QCOMPARE(read(local), "example");
    QVERIFY(save(local, "from Mac"));
    QSignalSpy results(&docs, &DocumentCenter::directResult);
    QVERIFY(!docs.saveToWindows("Example.txt", "@home/Note.txt"));
    v.newApproval = true;
    QVERIFY(!docs.saveToWindows("Example.txt", remote));
    v.newApproval = false;
    QVERIFY(docs.saveToWindows("Example.txt", remote));
    QVERIFY(!docs.saveToWindows("Example.txt", remote));
    QTRY_VERIFY(idle());
    QCOMPARE(results.size(), 1);
    QCOMPARE(results.takeFirst().first().toString(), "savedWindows");
    QCOMPARE(read(home + "/Example.txt"), "from Mac");
    QVERIFY(!model.history().first().toMap()["restore"].toString().isEmpty());
    QVERIFY(save(home + "/Example.txt", "outside") && save(local, "my edits"));
    QVERIFY(docs.saveToWindows("Example.txt", remote));
    QTRY_VERIFY(idle());
    QCOMPARE(results.size(), 1);
    QCOMPARE(results.first().first().toString(), "conflict");
    const auto copy = model.history().first().toMap()["target"].toString();
    QVERIFY(copy.startsWith("@home/") && copy != remote);
    QCOMPARE(read(home + "/" + copy.section('/', -1)), "my edits");
    QCOMPARE(read(home + "/Example.txt"), "outside");
    QVERIFY(!docs.saveToWindows("Example.txt", remote));
    QVERIFY(data.synchronize(0, 0, false));
    v.applyAccess(access);
    QCOMPARE(data.clipboardStatus().mode, 0u);
    v.newApproval = true;
    v.applyAccess(access);
    QVERIFY(model.state()["locations"].toStringList().isEmpty());
    QVERIFY(docs.preview(urls));
    QVERIFY(!docs.offer().isEmpty());
    v.disconnectHost();
    QVERIFY(docs.items().isEmpty());
    return;
  }
  if (edit) {
    if (host) {
      exchange = std::make_unique<Exchange>(
          host->port(Stream::Files), true, Desktop | fileRights,
          QDir(files.path()).canonicalPath().toStdString(), true);
      QVERIFY(host->send(
          R"({"type":"reset","epoch":1,"revision":1,"device":"{BBD2F840-0000-0000-0000-000000000001}","mode":"desktop","rights":12289,"writeback":true,"fileVersion":6})"));
    }
    QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.peer; }, 108000));
    QVERIFY2(v.connected(), qPrintable(v.status()));
    verifyWriteback(v, host.get(), sample);
    v.disconnectHost();
    return;
  }
  std::unique_ptr<PortSharing> testPorts;
  QTimer tcpPoll;
  QTcpServer localSlot, destination;
  auto &data = v.dataControls;
  auto rules = [&] { return data.tunnel()["rules"].toList(); };
  auto firstRule = [&] { return rules().value(0).toMap(); };
  auto testLocal = 0;
  QVERIFY(!data.addPort("ungranted", 12345, 12345));
  if (host) {
    QVERIFY(localSlot.listen(QHostAddress::LocalHost));
    QVERIFY(destination.listen(QHostAddress::LocalHost));
    testLocal = localSlot.serverPort();
    auto port = destination.serverPort();
    testPorts = std::make_unique<PortSharing>(host->port(Stream::Tunnel), true,
                                              grant, Targets{port});
    connect(&tcpPoll, &QTimer::timeout, [&] { testPorts->poll(); });
    tcpPoll.start(6);
    v.settings.setValue("tcp/" + v.deviceKey(),
                        QVariantList{QVariantMap{{"name", "QA service"},
                                                 {"local", testLocal},
                                                 {"target", int(port)},
                                                 {"automatic", true}},
                                     QVariantMap{{"name", "Denied"},
                                                 {"local", int(port)},
                                                 {"target", testLocal},
                                                 {"automatic", true}}});
    exchange = std::make_unique<Exchange>(
        host->port(Stream::Files), true, grant,
        QDir(files.path()).canonicalPath().toStdString(), true, true);
    QVERIFY(host->send(
        R"({"type":"reset","epoch":1,"revision":1,"device":"{BBD2F840-0000-0000-0000-000000000001}","mode":"desktop","rights":62991,"writeback":true,"recycle":true,"fileVersion":7,"selectedFolder":true,"openDocuments":true,"supportsTransferView":true})"));
  }
  QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.peer; }, 108000));
  QVERIFY2(v.connected(), qPrintable(v.status()));
  QCOMPARE(v.rights & fileRights, live ? uint32_t(FileSend) : fileRights);
  QCOMPARE(model.state()["writeback"].toBool(), !live);
  QCOMPARE(model.state()["recycle"].toBool(), !live);
  QCOMPARE(model.state()["selectedFolder"].toBool(), !live);
  if (!live) {
    // A selectable root is only available on a compatible peer. Changes to
    // its scope must not carry over a previous grant or edit privilege.
    TransferCenter scope;
    scope.bind(v.peer.get(), standard | fileRights, true, files.path(), 6,
               false, false, {"@disk-D", "@home", "../alias", "@disk-A/",
                              "@disk-A", "@home", "@disk-q", "@disk-中"});
    QCOMPARE(scope.state()["locations"].toStringList(),
             QStringList({"@home", "@disk-A", "@disk-D"}));
    scope.bind(v.peer.get(), standard | FileSend, false, files.path(), 6,
               false, false, {"@home"});
    QVERIFY(scope.state()["locations"].toStringList().isEmpty());
    scope.close();
    QVERIFY(scope.state()["locations"].toStringList().isEmpty());
    scope.bind(v.peer.get(), standard | fileRights, true, files.path(), 4,
               true);
    QVERIFY(!scope.state()["allowed"].toBool());
    scope.bind(v.peer.get(), standard | FileSend, true, files.path(), 5, true);
    QVERIFY(scope.state()["selectedFolder"].toBool() &&
            scope.state()["download"].toBool() &&
            !scope.state()["upload"].toBool() &&
            !scope.state()["writeback"].toBool());
    scope.bind(v.peer.get(), standard | FileReceive, true, files.path(), 5,
               true);
    QVERIFY(scope.state()["selectedFolder"].toBool() &&
            !scope.state()["download"].toBool() &&
            scope.state()["upload"].toBool() &&
            !scope.state()["writeback"].toBool());
    scope.bind(v.peer.get(), standard | fileRights, true, files.path(), 5,
               false);
    QVERIFY(!scope.state()["selectedFolder"].toBool() &&
            scope.state()["writeback"].toBool());
    scope.bind(v.peer.get(), standard | fileRights, true, files.path(), 5,
               false, true);
    QVERIFY(!scope.state()["recycle"].toBool());
    scope.bind(v.peer.get(), standard | FileSend, true, files.path(), 6, true,
               true);
    QVERIFY(!scope.state()["recycle"].toBool());
    scope.bind(v.peer.get(), standard | fileRights, false, files.path(), 6,
               false, true);
    QVERIFY(scope.state()["recycle"].toBool() &&
            !scope.state()["writeback"].toBool());
    scope.close();
    QVERIFY(!scope.state()["recycle"].toBool());
    // The diagnostics preview and the file on disk must both exclude the
    // endpoint, user titles and injected strings, even in numeric fields.
    v.supportsMedia = true;
    v.sources[88] = {{"track", 131},
                     {"id", 88},
                     {"title", "PrivateWindow42"},
                     {"width", 777},
                     {"height", 333}};
    QJsonObject stream{{"track", 131},
                       {"captured", "PrivateCounter42"},
                       {"encoded", 17},
                       {"codec", "video/VP8"},
                       {"encoder", "PrivateCodec42"},
                       {"device", "PrivateDevice42"}};
    auto originalPath = v.path;
    v.path = "host/udp 10.88.16.13:4777 -> 10.24.0.1:8000";
    auto hostCpu = [&](int tick, QJsonValue cpu) {
      v.lastReport -= 1000;
      v.mediaEvent({{"type", "videoStats"}, {"time", tick}, {"cpuMs", cpu}});
      return v.video()["hostCpu"].toDouble();
    };
    QCOMPARE(hostCpu(1, 125.25), -1.);
    // A burst must neither create a zero-duration CPU sample nor overwrite
    // the baseline used by the next valid interval.
    v.remoteMilestones.clear();
    v.mediaEvent({{"type", "videoStats"}, {"time", 501}, {"cpuMs", 251.5},
                  {"startup", QJsonObject{{"local", 184}, {"remote", "PrivateTiming42"},
                                         {"capture", 600001}, {"granted", -1},
                                         {"PrivateTag42", 589}}}});
    QCOMPARE(v.remoteMilestones.size(), 1);
    QCOMPARE(v.remoteMilestones["local"].toInt(), 184);
    QCOMPARE(v.lastHostTime, 1);
    QCOMPARE(v.video()["series"].toList().size(), 1);
    QCOMPARE(hostCpu(1001, 281.5), 15.625);
    QCOMPARE(hostCpu(2001, 300.0), 1.85);
    QCOMPARE(hostCpu(3001, 3.25), -1.);
    QCOMPARE(hostCpu(4001, QJsonValue::Null), -1.);
    QCOMPARE(hostCpu(5001, 900), -1.);
    QCOMPARE(hostCpu(5001, 920), -1.);
    auto measureQueue = [&](int t, QJsonValue ms, QJsonValue kbps, int interest = 2) {
      auto record = stream;
      record["packetSendMs"] = ms;
      record["encoderKbps"] = kbps;
      record["interest"] = interest;
      v.lastReport -= 1000;
      v.mediaEvent({{"type", "videoStats"}, {"time", t},
                    {"rows", QJsonArray{record}}});
      return v.video()["rows"].toList().first().toMap();
    };
    for (auto bad : {QJsonValue("PrivateRate42"), QJsonValue(true), QJsonValue(-1),
                     QJsonValue(64001), QJsonValue(QJsonValue::Null)}) {
      const auto row = measureQueue(6001, bad, bad);
      QVERIFY(!row.contains("packetSendMs") && !row.contains("encoderKbps") &&
              !v.video().contains("peakPacketSendMs"));
    }
    auto zero = measureQueue(7001, 0, 0);
    QVERIFY(zero.contains("packetSendMs") && !zero.contains("encoderKbps"));
    QCOMPARE(v.video().value("peakPacketSendMs").toDouble(), 0.);
    measureQueue(8001, 3.5, 450, 1);
    QVERIFY(!v.video().contains("peakPacketSendMs"));
    v.held[131] = 1;
    measureQueue(9001, 10, 450);
    QVERIFY(!v.video().contains("peakPacketSendMs"));
    v.held.remove(131);
    v.sources[89] = {{"track", 132}, {"id", 89}, {"title", "PrivateSecond42"}};
    v.lastReport -= 1000;
    v.mediaEvent({{"type", "videoStats"}, {"time", 10001},
                  {"rows", QJsonArray{
                      QJsonObject{{"track", 131}, {"interest", 3}, {"packetSendMs", 1099.367}},
                      QJsonObject{{"track", 132}, {"interest", 2}, {"packetSendMs", 13.147}},
                      QJsonObject{{"track", 133}, {"interest", 3}, {"packetSendMs", 9999}}}}});
    QCOMPARE(v.video().value("peakPacketSendMs").toDouble(), 1099.367);
    QVERIFY(!v.diagnostics().contains("Private"));
    v.sources.remove(89);
    for (int i = 0; i < 94; ++i) {
      if (i == 91)
        v.path = "PrivateName/udp 10.88.16.13:4777";
      if (i == 92)
        v.path = "host+prflx/tcp 10.88.16.13:4777 -> redacted-ip.invalid:2333";
      if (i == 93) {
        stream["packetSendMs"] = 27.25;
        stream["encoderKbps"] = 1500;
        stream["interest"] = 2;
      }
      v.lastReport -= 1000;
      v.mediaEvent({{"type", "videoStats"},
                    {"time", i * 1000},
                    {"rows", QJsonArray{stream}}});
    }
    QCOMPARE(v.video()["series"].toList().size(), 90);
    const auto point = v.video()["series"].toList().last().toMap();
    QCOMPARE(point["peakPacketSendMs"].toDouble(), 27.25);
    QVERIFY(!v.video()["series"].toList().at(88).toMap().contains("peakPacketSendMs"));
    QVERIFY(point.contains("peakShownRate") && point.contains("busyStreams") &&
            point.contains("excessPeakMs") && point.contains("fusion") &&
            point.contains("preview") && !point.contains("label"));
    QCOMPARE(v.video()["rows"].toList().first().toMap()["label"].toString(),
             QString("PrivateWindow42"));
    auto preview = v.previewStats();
    const auto firstStream = QJsonDocument::fromJson(preview.toUtf8()).object()["rows"]
                                 .toArray().first().toObject();
    QCOMPARE(firstStream["packetSendMs"].toDouble(), 27.25);
    QCOMPARE(firstStream["encoderKbps"].toInt(), 1500);
    QVERIFY(preview.contains("startupMs") && !preview.contains("PrivateTiming42") &&
            !preview.contains("PrivateTag42"));
    QVERIFY(preview.contains("host/udp") && preview.contains("video/VP8"));
    QCOMPARE(v.video()["route"].toString(), "host+prflx/tcp");
    QVERIFY(preview.contains("host+prflx/tcp") &&
            !preview.contains("redacted-ip.invalid"));
    QVERIFY(!preview.contains("Private") && !preview.contains("10.88.") &&
            !preview.contains(v.endpoint));
    QVERIFY(v.exportStats());
    QDir reports(QDir(v.bundles.path()).canonicalPath() + "/Diagnostics");
    auto list = reports.entryList({"video-*.json"}, QDir::Files);
    QCOMPARE(list.size(), 1);
    QFile report(reports.filePath(list.first()));
    QVERIFY(report.open(QIODevice::ReadOnly));
    QCOMPARE(report.readAll(), preview.toUtf8());
    report.close();
    v.path = originalPath;
    v.sources.remove(88);
    v.clearVideo(true);
    QVERIFY(!v.exportStats());
    QTRY_VERIFY_WITH_TIMEOUT(data.tunnel()["ready"].toBool(), 5000);
    QCOMPARE(rules().size(), 2);
    for (auto &item : rules()) {
      const auto r = item.toMap();
      QCOMPARE(
          r["status"].toInt(),
          int(r["allowed"].toBool() ? TcpStatus::Busy : TcpStatus::Denied));
      QVERIFY(!r["on"].toBool());
    }
    QVERIFY(data.changePort(destination.serverPort(), "remove"));
    QVERIFY(!data.addPort("invalid", 3456, testLocal));
    QVERIFY(!data.addPort("duplicate", testLocal, destination.serverPort()));
    localSlot.close();
    QVERIFY(data.changePort(testLocal, "start"));
    QVERIFY(firstRule()["on"].toBool());
    QVERIFY(data.changePort(testLocal, "manual"));
    QVERIFY(!firstRule()["automatic"].toBool());
    QVERIFY(data.changePort(testLocal, "stop"));
    QVERIFY(!firstRule()["on"].toBool());
    QVERIFY(data.changePort(testLocal, "remove"));
    QVERIFY(data.addPort("Dev server", testLocal, destination.serverPort()));
    QVERIFY(data.changePort(testLocal, "start"));
    QVERIFY(firstRule()["on"].toBool());
    QVERIFY(data.changePort(testLocal, "automatic"));
    QVERIFY(v.settings.value("tcp/" + v.deviceKey())
                .toList()
                .first()
                .toMap()["automatic"]
                .toBool());
  }
  QVERIFY(model.start());
  QTRY_VERIFY_WITH_TIMEOUT(!model.state()["loading"].toBool(), 7000);
  QCOMPARE(model.remote().size(), 1);
  QCOMPARE(model.remote().first().toMap()["name"].toString(), "Sample.txt");
  QVERIFY(model.local().isEmpty());
  auto root = QDir(v.bundles.path()).canonicalPath() + "/Exchange";
  if (!live) {
    auto write = root + "/Notes.txt";
    QVERIFY(save(write, QByteArray("Mac side")));
    QVERIFY(QDir(root).mkdir("Empty"));
    QVERIFY(model.browse(false, ""));
    QTRY_COMPARE(model.local().size(), 2);
    QCOMPARE(model.copyItems(false, {"../test"}), 0);
    model.limit(512);
    // An automatic directory refresh must not keep a desktop alive or
    // inflate its transfer queue. Pause to make this race deterministic.
    model.pause(true);
    QVERIFY(model.browse(false, "") && model.browse(true, ""));
    QVERIFY(model.state()["loading"].toBool());
    QVERIFY(!model.hasWork());
    QVERIFY(!model.state()["active"].toBool());
    QCOMPARE(model.state()["pending"].toInt(), 0);
    model.pause(false);
    QTRY_VERIFY(!model.state()["loading"].toBool());
    model.pause(true);
    QCOMPARE(model.copyItems(false, {"Notes.txt", "Empty"}), 2);
    QVERIFY(model.interrupted().items.isEmpty()); // host-selected folder
    QTest::qWait(135);
    QCOMPARE(model.state()["pending"].toInt(), 2);
    QVERIFY(model.history().isEmpty());
    QVERIFY(model.hasWork() && data.listening() && !v.transfersOnly());
    QVERIFY(!(v.rights & Background));
    // Closing the desktop must not opt into background Agent access, even
    // while a job is paused. Exercise real control packets and the grant
    // changes without replacing the Exchange or the active listener.
    auto transition = [&](bool hide, int generation) {
      QJsonObject req;
      auto received = [&] {
        for (auto &e : host->poll())
          if (e.kind == Event::Control) {
            auto item =
                QJsonDocument::fromJson(QByteArray::fromStdString(e.text))
                    .object();
            if (item["action"] == "background" || item["action"] == "goodbye")
              return false;
            if (item["action"] == "transferView")
              req = item;
          }
        return !req.isEmpty();
      };
      if (hide)
        v.closeDesktop();
      else
        v.setBackground(false);
      QTRY_VERIFY(received());
      QCOMPARE(req["epoch"].toInteger(), qint64(generation - 1));
      QCOMPARE(req["hide"].toBool(), hide);
      QJsonObject reply{
          {"type", "reset"},
          {"epoch", generation},
          {"revision", generation},
          {"mode", "desktop"},
          {"device", "{BBD2F840-0000-0000-0000-000000000001}"},
          {"rights", hide ? int(Desktop | fileRights | Forward) : int(grant)},
          {"writeback", true},
          {"recycle", true},
          {"fileVersion", 7},
          {"selectedFolder", true},
          {"openDocuments", !hide},
          {"supportsTransferView", true},
          {"transferView", hide},
          {"background", hide}};
      QVERIFY(host->send(
          QJsonDocument(reply).toJson(QJsonDocument::Compact).toStdString()));
      QTRY_COMPARE(v.transfersOnly(), hide);
      QCOMPARE(v.inBackground(), hide);
      QVERIFY(v.connected() && data.listening() &&
              model.state()["open"].toBool());
      QVERIFY(!(v.rights & Background));
    };
    QSignalSpy workspace(&v, &Viewer::showWorkspace);
    transition(true, 2);
    if (QTest::currentTestFailed())
      return;
    QCOMPARE(workspace.size(), 1);
    QCOMPARE(workspace.first().at(0).toInt(), 4);
    QVERIFY(!(v.rights & (agentRights | Input | Audio | clipboardRights)));
    QCOMPARE(model.state()["pending"].toInt(), 2);
    model.pause(false);
    QTRY_COMPARE_WITH_TIMEOUT(model.history().size(), 2, 8000);
    QVERIFY(!model.hasWork() && v.transfersOnly());
    transition(false, 3);
    if (QTest::currentTestFailed())
      return;
    QCOMPARE(model.history().size(), 2);
    QCOMPARE(v.rights, grant);
    // The two completed uploads may produce consecutive refreshes. The
    // Copy button remains disabled until both pane reads have settled.
    QTRY_VERIFY(!model.state()["loading"].toBool());
    QTRY_COMPARE(model.remote().size(), 3);
    QVERIFY(!model.writeBack("Notes.txt"));
  }
  QCOMPARE(model.copyItems(true, {"Sample.txt"}), 1);
  QTRY_COMPARE(model.history().size(), live ? 1 : 3);
  QTRY_COMPARE(model.local().size(), live ? 1 : 3);
  for (auto &entry : model.history())
    QCOMPARE(entry.toMap()["status"].toInt(), 0);
  auto path = root + "/Sample.txt";
  {
    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), sample);
  }
  DesktopShell shell(v);
  QQmlApplicationEngine engine;
  QStringList warnings;
  connect(&engine, &QQmlEngine::warnings, &engine,
          [&](const QList<QQmlError> &items) {
            for (auto &i : items)
              warnings << i.toString();
          });
  engine.setInitialProperties({{"session", QVariant::fromValue(&v)},
                               {"shell", QVariant::fromValue(&shell)}});
  engine.load(QUrl("qrc:/ui/Main.qml"));
  QVERIFY(!engine.rootObjects().isEmpty());
  auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
  QVERIFY(w);
  v.attachDrops(w);
  QTRY_VERIFY(w->isExposed());
  shell.show(4);
  auto *pane = w->findChild<QQuickItem *>("macFiles");
  QVERIFY(pane);
  QTRY_VERIFY(pane->isVisible());
  auto captures = qEnvironmentVariable("ZP_CAPTURE_WORKSPACE");
  for (auto lang : {"zh-Hans", "en"}) {
    v.setPreference("language", lang);
    w->resize(lang == QByteArray("en") ? 812 : 1036,
              lang == QByteArray("en") ? 555 : 706);
    QTest::qWait(60);
    if (!captures.isEmpty())
      QVERIFY(w->grabWindow().save(captures + "/files-" + lang + ".png"));
  }
  if (!live) {
    auto *page = w->findChild<QQuickItem *>("dataPage");
    auto *remoteRoot = w->findChild<QObject *>("remoteRootLabel");
    QVERIFY(remoteRoot);
    QCOMPARE(remoteRoot->property("text").toString(), "Shared folder");
    QVERIFY(page && page->setProperty("tab", 3));
    auto *target = w->findChild<QQuickItem *>("targetPort");
    auto *addRule = w->findChild<QQuickItem *>("addPortRule");
    auto *portWarning = w->findChild<QQuickItem *>("portWarning");
    QVERIFY(target && addRule && portWarning);
    QVERIFY(target->setProperty("text", QString::number(testLocal)));
    QTRY_VERIFY(portWarning->isVisible() && !addRule->isEnabled());
    QVERIFY(
        target->setProperty("text", QString::number(destination.serverPort())));
    QTRY_VERIFY(!portWarning->isVisible());
    QVERIFY(target->setProperty("text", ""));
    QTest::qWait(70);
    if (!captures.isEmpty())
      QVERIFY(w->grabWindow().save(captures + "/tcp-en.png"));
    auto &speaker = v.soundCenter;
    QVERIFY(speaker.granted());
    QVERIFY(!speaker.listen(9, true));
    QVERIFY(speaker.listen(0, false));
    auto token = v.sequence;
    auto channel = [&] { return speaker.channels().value(0).toMap(); };
    speaker.event({{"state", "live"}, {"token", qint64(token - 1)}});
    QCOMPARE(channel()["state"].toString(), "starting");
    speaker.event({{"state", "live"}, {"token", qint64(token)}});
    SoundBus sound(host->port(Stream::Audio), true, grant);
    QVERIFY(sound.add(token));
    speaker.volume(0, 39);
    QCOMPARE(channel()["level"].toInt(), 39);
    QVERIFY(sound.push(token, {}));
    QTRY_COMPARE(channel()["frames"].toInt(), 1);
    QCOMPARE(channel()["leftDb"].toInt(), -96);
    QCOMPARE(channel()["rightDb"].toInt(), -96);
    QVERIFY(!channel()["heard"].toBool());
    // A signal on the left must reach the meter before local gain. Wait
    // for the codec delay and verify silence resets the display.
    Stereo signal{};
    for (size_t i = 0; i < signal.size(); i += 2)
      signal[i] = (i / 48) % 2 ? 6200 : -6200;
    for (int i = 0; i < 5; ++i)
      QVERIFY(sound.push(token, signal));
    QTRY_VERIFY(channel()["leftDb"].toInt() > -26);
    QCOMPARE(channel()["reception"].toString(), "signal");
    speaker.volume(0, 0);
    QCOMPARE(channel()["reception"].toString(), "muted");
    speaker.volume(0, 39);
    QVERIFY(channel()["rightDb"].toInt() < channel()["leftDb"].toInt() - 12);
    QTRY_COMPARE(channel()["leftDb"].toInt(), -96);
    QVERIFY(channel()["heard"].toBool());
    QVERIFY(page->setProperty("tab", 4));
    QTest::qWait(70);
    if (!captures.isEmpty())
      QVERIFY(w->grabWindow().save(captures + "/sound-en.png"));
    auto slider = [](auto &&find, QQuickItem *item) -> QQuickItem * {
      if (item->objectName() == "streamLevel" && item->isVisible())
        return item;
      for (auto child : item->childItems())
        if (auto hit = find(find, child))
          return hit;
      return nullptr;
    };
    auto levelItem = slider(slider, page);
    QVERIFY(levelItem);
    QCOMPARE(levelItem->property("value").toInt(), 39);
    QVERIFY(levelItem->setProperty("value", 27.0));
    QTRY_COMPARE(channel()["level"].toInt(), 27);
    speaker.volume(0, 40);
    QTRY_COMPARE(levelItem->property("value").toInt(), 40);
    speaker.stop(0);
    QVERIFY(sound.push(token, {}));
    QVERIFY(!channel()["active"].toBool());
    speaker.bind(v.peer.get(), grant, 2, true, false);
    QMap<int, QJsonObject> windows{
        {11,
         {{"id", 11},
          {"app", "A"},
          {"track", 22},
          {"audible", true},
          {"title", "Test"}}},
        {12, {{"id", 12}, {"app", "A"}, {"track", 23}, {"audible", false}}}};
    QMap<QString, QJsonObject> apps{{"A", {{"title", "Sample"}}}};
    speaker.catalog(windows, apps);
    QCOMPARE(speaker.channels().size(), 1);
    QCOMPARE(channel()["source"].toInt(), 11);
    QVERIFY(!speaker.listen(0, true) && !speaker.listen(12, true) &&
            speaker.listen(11, true));
    auto current = v.sequence;
    speaker.event({{"state", "live"}, {"token", qint64(current)}});
    QVERIFY(sound.add(current, true));
    QVERIFY(sound.push(token, {}));
    QVERIFY(sound.push(current, {}));
    QTRY_COMPARE(channel()["frames"].toInt(), 1);
    QCOMPARE(channel()["state"].toString(), "live");
    speaker.catalog({}, apps);
    QVERIFY(speaker.channels().isEmpty());
    speaker.bind(v.peer.get(), grant, 2, true, true);
    QVERIFY(!speaker.granted());
    QJsonObject system{{"personalSound", true}, {"muteWindows", true}};
    speaker.bind(v.peer.get(), grant, 3, true, false, true, system);
    QVERIFY(speaker.personal() && speaker.listening() && speaker.muteWindows());
    const auto stream = v.sequence;
    system["systemToken"] = qint64(stream);
    system["outputMuted"] = true;
    auto liveMix = system;
    liveMix["state"] = "live";
    liveMix["token"] = qint64(stream);
    speaker.event(liveMix);
    speaker.bind(v.peer.get(), grant, 4, false, false, true, system);
    speaker.bind(v.peer.get(), grant, 5, true, false, true, system);
    speaker.catalog({}, apps);
    QCOMPARE(v.sequence, stream);
    QVERIFY(speaker.listening() && speaker.outputMuted() && channel()["state"] == "live");
    QVERIFY(speaker.setWindowsMute(false) && !speaker.muteWindows());
    QVERIFY(speaker.setListening(false));
    speaker.bind(v.peer.get(), grant, 6, false, false, true, system);
    QVERIFY(!speaker.listening() && !speaker.outputMuted());
    speaker.close();
    speaker.bind(v.peer.get(), grant, 7, true, false, false, system);
    QVERIFY(!speaker.listening() && !speaker.personal() && !speaker.listen(0, false));
    speaker.close();
    const auto before = v.sequence;
    speaker.bind(v.peer.get(), grant, 8, true, false, true, system, false);
    QVERIFY(speaker.personal() && !speaker.listening() && v.sequence == before);
    QVERIFY(speaker.setListening(true) && speaker.listening());
    speaker.bind(v.peer.get(), grant, 9, true, true, true, system, false);
    speaker.bind(v.peer.get(), grant, 10, false, false, true, system, false);
    QVERIFY(speaker.listening());
  }
  QTest::keyClick(w, Qt::Key_1, Qt::ControlModifier);
  if (!live) {
    QVERIFY(save(path, "changed by Mac"));
    QVERIFY(model.writeBack("Sample.txt"));
    QTRY_COMPARE_WITH_TIMEOUT(model.history().size(), 4, 8000);
    auto record = model.history().front().toMap();
    QCOMPARE(record["status"].toInt(), 0);
    QVERIFY(!record["backup"].toString().isEmpty());
    QCOMPARE(record["target"].toString(), "Sample.txt");
    QTRY_VERIFY(!model.state()["loading"].toBool());
    QFile original(files.filePath("Sample.txt"));
    QVERIFY(original.open(QIODevice::ReadOnly));
    QCOMPARE(original.readAll(), "changed by Mac");
    original.close();
    QVERIFY(save(files.filePath("Sample.txt"), "another version"));
    QVERIFY(model.writeBack("Sample.txt"));
    QTRY_COMPARE(model.history().size(), 5);
    QVERIFY(model.history().first().toMap()["conflict"].toBool());
    QVERIFY(original.open(QIODevice::ReadOnly));
    QCOMPARE(original.readAll(), "another version");
    original.close();
    shell.show(4);
    QTRY_VERIFY(w->findChild<QQuickItem *>("dataPage")->isVisible());
    QVERIFY(QDir(files.path()).mkpath("Empty/nested"));
    QVERIFY(save(files.filePath("Empty/nested/测试.txt"), "nested contents"));
    checkDrops(v, w, root, captures, *host);
    QVERIFY(QFile::remove(files.filePath("Empty/nested/测试.txt")));
    QVERIFY(QDir(files.path()).rmdir("Empty/nested"));
    if (QTest::currentTestFailed())
      return;
    checkDocuments(model, v, w, root, QDir(files.path()).canonicalPath(),
                   captures, *exchange, *host);
    if (QTest::currentTestFailed())
      return;
    checkFileActions(model, w, root, QDir(files.path()).canonicalPath(),
                     captures);
    if (QTest::currentTestFailed())
      return;
    checkSync(model, v, w, root, QDir(files.path()).canonicalPath(), captures);
    auto stale = model.syncState()["token"].toString();
    v.applyAccess({{"rights", int(standard)}});
    QVERIFY(model.syncState().isEmpty() && !model.applySync(stale, true));
    QVERIFY(!model.state()["selectedFolder"].toBool() &&
            !model.state()["recycle"].toBool() &&
            !model.previewRecycle("Sample.txt"));
    QVERIFY(v.documentCenter.items().isEmpty() &&
            v.documentCenter.offer().isEmpty());
    QVERIFY(!firstRule()["on"].toBool());
    QVERIFY(!data.changePort(testLocal, "start"));
    QVERIFY(localSlot.listen(QHostAddress::LocalHost, quint16(testLocal)));
    v.forget(v.deviceKey());
    QVERIFY(!v.settings.contains("documents/" + v.deviceKey() + "/txt"));
    QVERIFY(!v.settings.contains("tcp/" + v.deviceKey()));
    QVERIFY(rules().isEmpty());
    QVERIFY(model.remote().isEmpty() && !model.start());
  } else {
    QVERIFY(!model.writeBack("Sample.txt"));
    QCOMPARE(model.copyItems(false, {"Sample.txt"}), 0);
    qInfo() << "exchange=verified route=" << v.route() << "await revocation";
    QTRY_VERIFY_WITH_TIMEOUT(v.connected() && !(v.rights & fileRights), 90000);
    QVERIFY(model.local().isEmpty() && model.remote().isEmpty());
  }
  QVERIFY(model.history().isEmpty());
  QVERIFY(!model.writeBack("Sample.txt"));
  v.disconnectHost();
  QVERIFY(!model.start());
  if (!live) {
    // Drive the actual floating QML window separately from the network so a
    // fast loopback transfer cannot finish between UI ticks.
    auto *popup = w->findChild<QQuickWindow *>("transferProgressWindow");
    QVERIFY(popup && !popup->isVisible());
    auto progress = [&](int id, bool down, int seq, int bytes, bool delivering = false,
                        bool copy = false) {
      QVariantMap receipt{{"seq", seq}, {"id", seq}, {"down", down}, {"bytes", 400},
                          {"delivering", delivering}, {"savedCopy", copy},
                          {"name", "Sketch.zip"}, {"promise", down}, {"drop", !down}};
      return popup->setProperty("info", QVariantMap{
          {"open", true}, {"id", id}, {"payload", id > 0}, {"down", down},
          {"bytes", bytes}, {"total", 400}, {"bytesPerSecond", 8},
          {"leaf", "Sketch.zip"}, {"lastFinished", receipt}});
    };
    QVERIFY(popup->setProperty("suppress", true));
    QVERIFY(progress(1, false, 0, 79));
    QCoreApplication::processEvents();
    QVERIFY(!popup->isVisible());
    QVERIFY(popup->setProperty("suppress", false));
    QTRY_VERIFY(popup->isExposed());
    QCOMPARE(popup->property("pct").toInt(), 19);
    QVERIFY(popup->property("eta").toString().contains("41"));
    QVERIFY(!popup->property("down").toBool());
    QVERIFY(popup->close());
    QVERIFY(progress(1, false, 0, 312));
    QCoreApplication::processEvents();
    QVERIFY(!popup->isVisible());
    QVERIFY(QMetaObject::invokeMethod(popup, "reopen"));
    QTRY_VERIFY(popup->isVisible());
    QCOMPARE(popup->property("pct").toInt(), 78);
    QVERIFY(popup->close());
    QVERIFY(progress(0, false, 1, 0));
    QCoreApplication::processEvents();
    QVERIFY(!popup->isVisible());
    QVERIFY(QMetaObject::invokeMethod(popup, "reopen"));
    QVERIFY(!popup->isVisible());
    QVERIFY(progress(2, true, 1, 268));
    QTRY_VERIFY(popup->isExposed());
    QCOMPARE(popup->property("pct").toInt(), 67);
    QVERIFY(popup->property("down").toBool());
    if (!captures.isEmpty())
      QVERIFY(popup->grabWindow().save(captures + "/transfer-progress.png"));
    QVERIFY(progress(0, true, 2, 0, true));
    QTRY_VERIFY(popup->isVisible() && popup->property("delivering").toBool());
    QVERIFY(!popup->property("confirmed").toBool());
    QVERIFY(popup->property("indeterminate").toBool());
    QVERIFY(popup->property("eta").toString().isEmpty());
    QVERIFY(popup->property("destination").toString().isEmpty());
    QCOMPARE(popup->property("pct").toInt(), 99);
    QVERIFY(progress(0, true, 3, 0, false, true));
    QTRY_VERIFY(popup->isVisible() && popup->property("confirmed").toBool());
    QVERIFY(popup->property("fileName").toString().endsWith(" · Sketch.zip"));
    QVERIFY(popup->property("destination").toString().contains("Mac"));
    if (!captures.isEmpty())
      QVERIFY(popup->grabWindow().save(captures + "/finder-copy.png"));
    QVERIFY(!popup->property("indeterminate").toBool());
    QCOMPARE(popup->property("pct").toInt(), 100);
    QVERIFY(popup->setProperty("info", QVariantMap{{"open", false}}));
    QTRY_VERIFY(!popup->isVisible());
    // Dismissing one Finder gesture applies to the entire selection.
    QVariantMap batch{{"open", true}, {"payload", true}, {"id", 51},
                      {"batchId", 51}, {"batchIndex", 1}, {"batchSize", 2}};
    QVERIFY(popup->setProperty("info", batch));
    QTRY_VERIFY(popup->isVisible());
    auto *position = popup->findChild<QQuickItem *>("transferProgressPosition");
    QVERIFY(position && position->property("text").toString().contains("1"));
    QVERIFY(popup->close());
    batch["id"] = 52;
    batch["batchIndex"] = 2;
    QVERIFY(popup->setProperty("info", batch));
    QCoreApplication::processEvents();
    QVERIFY(!popup->isVisible());
    QVERIFY(popup->setProperty("info", QVariantMap{{"open", true}, {"lastFinished", QVariantMap{
        {"id", 52}, {"batchId", 51}, {"items", 2}, {"drop", true}, {"seq", 4}}}}));
    QCoreApplication::processEvents();
    QVERIFY(!popup->isVisible());
    QVERIFY(progress(53, false, 4, 5));
    QTRY_VERIFY(popup->isVisible());
    QVERIFY(popup->setProperty("info", QVariantMap{{"open", false}}));
    QTRY_VERIFY(!popup->isVisible());
    // Qt also closes existing hidden windows when the user chooses Quit.
    QVERIFY(popup->close());
  }
  QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
}
