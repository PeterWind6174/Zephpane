#pragma once
#include "MemoryBoard.h"
#include <QBuffer>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>

void ViewerTests::checkDrops(Viewer &v, QQuickWindow *w, QString root,
                             QString captures, zeph::Peer &peer) {
  using namespace zeph;
  auto &drop = v.dropCenter;
  auto &data = v.dataControls;
  MemoryBoard board;
  ClipboardSync host(peer.port(Stream::Clipboard), true, v.rights);
  bool failed = false;
  QTimer timer;
  connect(&timer, &QTimer::timeout, [&] {
    if (!host.poll(board))
      failed = true;
  });
  timer.start(7);
  auto submit = [&](QMimeData &data, Qt::DropActions ops = Qt::CopyAction) {
    QPoint point(w->width() / 2, w->height() / 2);
    QDragEnterEvent enter(point, ops, &data, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &enter);
    if (!enter.isAccepted() || enter.dropAction() != Qt::CopyAction)
      return false;
    QDropEvent event(point, ops, &data, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &event);
    return event.isAccepted() && event.dropAction() == Qt::CopyAction;
  };
  auto picture = [&](QString name) {
    QTest::qWait(85);
    return captures.isEmpty() ||
           w->grabWindow().save(captures + "/" + name + ".png");
  };
  auto token = [&] { return drop.offer()["token"].toString(); };
  auto *dialogue = w->findChild<QObject *>("clipboardDrop");
  auto *send = w->findChild<QObject *>("sendDropContent");
  QVERIFY(dialogue && send);
  QTRY_VERIFY(!v.fileCenter.state()["loading"].toBool());
  QTRY_COMPARE(v.fileCenter.local().size(), 3);
  QVERIFY(!drop.files({"../outside.txt"}));
  QVERIFY(!drop.files({"Sample.txt", "Sample.txt"}));
  auto outbound = drop.files({"Sample.txt", "Notes.txt", "Empty"});
  QVERIFY(outbound && outbound->hasUrls());
  QCOMPARE(outbound->urls().size(), 3);
  QCOMPARE(outbound->urls().first(), QUrl::fromLocalFile(root + "/Sample.txt"));
  QVERIFY(!drop.received());

  // AppKit can ask for promises in arbitrary order. All files have
  // separate temporary roots, even if a directory is included in the drag.
  auto &x = v.fileCenter;
  const auto before = x.history();
  QTemporaryDir destination;
  QVERIFY(destination.isValid());
  const auto base = QDir(destination.path()).canonicalPath() + "/";
  auto check = [](QString path, QByteArray bytes) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) && f.readAll() == bytes;
  };
  auto exportTo = [&](finder::Promise promise, QString name, bool wanted, bool cancelled = false) {
    auto result = std::make_shared<int>(0);
    finder::fulfill(std::move(promise), base + name,
                    [result](bool ok) { *result = ok ? 1 : -1; }, cancelled);
    QVERIFY(QTest::qWaitFor([&] { return *result != 0; }, 12000));
    QCOMPARE(*result, wanted ? 1 : -1);
  };
  auto single = [&] {
    auto rows = drop.remoteFiles({"Sample.txt"});
    return rows.isEmpty() ? finder::Promise{} : rows.first();
  };
  QVERIFY(drop.remoteFiles({"../outside.txt"}).isEmpty());
  QVERIFY(drop.remoteFiles({"Sample.txt", "Sample.txt"}).isEmpty());
  auto group = drop.remoteFiles({"Sample.txt", "Notes.txt", "Empty"});
  QCOMPARE(group.size(), 3);
  QCOMPARE(group[0].name, "Sample.txt");
  QVERIFY(!group[0].folder && group[2].folder);
  QVERIFY(!x.hasWork()); // drag start alone never fetches bytes
  exportTo(group[1], "Notes.txt", true);
  QTRY_VERIFY(!x.lastFinished.value("delivering").toBool());
  QVERIFY(!x.lastFinished.value("savedCopy").toBool());
  exportTo(group[0], "Sample.txt", true);
  exportTo(group[2], "Empty", true);
  QVERIFY(check(base + "Notes.txt", "Mac side"));
  QVERIFY(check(base + "Sample.txt", "another version"));
  QVERIFY(QFileInfo(base + "Empty").isDir());
  QVERIFY(check(base + "Empty/nested/测试.txt", "nested contents"));
  QCOMPARE(QDir(base + "Empty").entryList(QDir::NoDotAndDotDot | QDir::AllEntries |
                                          QDir::Hidden), QStringList{"nested"});
  exportTo(group[0], "Sample 2.txt", false); // replay
  QVERIFY(!QFileInfo::exists(base + "Sample 2.txt"));
  exportTo(single(), "different.app", false);
  QVERIFY(!QFileInfo::exists(base + "different.app"));
  QFile kept(base + "Sample 2.txt");
  QVERIFY(kept.open(QIODevice::NewOnly | QIODevice::WriteOnly));
  QCOMPARE(kept.write("existing"), 8);
  kept.close();
  exportTo(single(), "Sample 2.txt", false); // no overwrite
  QTRY_VERIFY(x.lastFinished.value("unconfirmed").toBool());
  QVERIFY(!x.lastFinished.value("savedCopy").toBool());
  QVERIFY(check(base + "Sample 2.txt", "existing"));
  exportTo(single(), "Sample 3.txt", true); // system disambiguation
  QVERIFY(check(base + "Sample 3.txt", "another version"));
  QTRY_VERIFY(x.lastFinished.value("savedCopy").toBool());
  QCOMPARE(x.lastFinished.value("name").toString(), "Sample.txt");
  QVERIFY(!QJsonDocument::fromVariant(x.lastFinished).toJson().contains("Sample 3.txt"));
  exportTo(single(), "Sample 5.txt", false, true); // cancelled drag
  QVERIFY(!QFileInfo::exists(base + "Sample 5.txt"));
  if (qEnvironmentVariable("ZP_TEST_FINDER") == "1") {
    QVERIFY(finder::readable(single()));
    QVERIFY(finder::readable(group[2]));
    QVERIFY(!x.hasWork());
    qInfo() << "finder-promises advertised types verified through AppKit";
  }
  auto rejected = single();
  QVERIFY(rejected.session);
  drop.cancelDownloads();
  exportTo(rejected, "Sample 4.txt", false);
  QVERIFY(!QFileInfo::exists(base + "Sample 4.txt"));
  v.hiddenView = true;
  QVERIFY(drop.remoteFiles({"Sample.txt"}).isEmpty());
  v.fileView = true;
  QVERIFY(drop.files({"Sample.txt"}));
  auto pending = single();
  QVERIFY(pending.request);
  x.pause(true);
  auto count = std::make_shared<int>(0);
  pending.request([count](finder::Staging staged) {
    *count += staged ? 100 : 1;
  });
  QCOMPARE(*count, 0);
  QCOMPARE(drop.downloads.size(), 1);
  v.suspended = true;
  drop.refresh();
  QCOMPARE(*count, 1);
  QVERIFY(drop.downloads.isEmpty());
  QVERIFY(drop.remoteFiles({"Sample.txt"}).isEmpty());
  v.suspended = v.fileView = v.hiddenView = false;
  x.pause(false);
  QTRY_VERIFY(!x.hasWork());
  QCOMPARE(*count, 1);
  QCOMPARE(x.history(), before);
  qInfo() << "finder-promises verified file nested-folder stale replay collision pause";
  QMimeData text;
  text.setText("融合测试甲 · Clipboard 🌙");
  QVERIFY(!submit(text));
  QVERIFY(data.synchronize(BothWays, ClipText | ClipImage, false));
  QTRY_COMPARE(drop.formats(), uint32_t(ClipText | ClipImage));
  QVERIFY(!failed);
  QVERIFY(!submit(text, Qt::MoveAction));
  QMimeData sensitive;
  sensitive.setData("org.nspasteboard.ConcealedType", "1");
  sensitive.setText("suppressed");
  QVERIFY(!submit(sensitive));
  QMimeData corrupt;
  corrupt.setData("image/png", "bad");
  corrupt.setText("not an image");
  QVERIFY(!submit(corrupt));
  QMimeData huge;
  huge.setText(QString(maxTextBytes + 1, 'a'));
  QVERIFY(!submit(huge));
  QVERIFY(drop.offer().isEmpty());
  QVERIFY(submit(text));
  QTRY_VERIFY(dialogue->property("visible").toBool());
  QVERIFY(picture("drop-text"));
  QCOMPARE(drop.offer()["sample"].toString(), text.text());
  auto ticket = token();
  QVERIFY(!ticket.isEmpty());
  QVERIFY(!drop.submit("wrong"));
  QVERIFY(!submit(text));
  QCOMPARE(board.writes, 0);
  QVERIFY(QMetaObject::invokeMethod(send, "click"));
  QTRY_COMPARE(board.writes, 1);
  QCOMPARE(board.item.text, text.text().toStdString());
  QVERIFY(!drop.submit(ticket));
  QVERIFY(!drop.received());
  QImage swatch(210, 100, QImage::Format_ARGB32);
  swatch.fill(QColor("#007470"));
  for (int x = 0; x < swatch.width(); ++x)
    for (int y = 0; y < swatch.height(); ++y)
      if (x + 2 * y > 210)
        swatch.setPixelColor(x, y, QColor("#1668d5"));
  QMimeData image;
  image.setImageData(swatch);
  QVERIFY(submit(image));
  QVERIFY(picture("drop-image"));
  QVERIFY(drop.submit(token()));
  QTRY_COMPARE(board.writes, 2);
  QCOMPARE(board.item.width, unsigned(swatch.width()));
  QCOMPARE(board.item.height, unsigned(swatch.height()));
  QVERIFY(!memcmp(board.item.bgra.data(), swatch.constBits(),
                  swatch.sizeInBytes()));
  QBuffer buf;
  QVERIFY(buf.open(QIODevice::WriteOnly) && swatch.save(&buf, "PNG"));
  QJsonObject native{{"kind", "image"},
                     {"value", QString::fromLatin1(buf.buffer().toBase64())}};
  QVERIFY(drop.fromSurface(native, {}));
  QVERIFY(drop.submit(token()));
  QTRY_COMPARE(board.writes, 3);
  QVERIFY(!memcmp(board.item.bgra.data(), swatch.constBits(),
                  swatch.sizeInBytes()));
  auto remoteImage = board.item;
  QVERIFY(drop.fromSurface({{"kind", "text"}, {"value", "trial"}}, {}));
  auto old = token();
  QVERIFY(data.synchronize(ToViewer, ClipText | ClipImage, false));
  QTRY_VERIFY(drop.offer().isEmpty());
  QTRY_VERIFY(host.status().mode == ToViewer && data.clip()["ready"].toBool());
  QVERIFY(!drop.submit(old) && !submit(text) && !drop.received());
  QCOMPARE(board.writes, 3);
  board.item = Clip{"from Windows", "<b>from Windows</b>",
                    "{\\rtf1\\b from Windows}"};
  ++board.number;
  QTRY_VERIFY(data.clip()["canDrag"].toBool());
  const auto textTicket = data.clip().value("receipt").toString();
  QVERIFY(!textTicket.isEmpty() && drop.previewReceived("retired").isEmpty());
  QCOMPARE(drop.previewReceived(textTicket).value("sample").toString(), "from Windows");
  auto *preview = w->findChild<QObject *>("previewReceived");
  QVERIFY(preview && preview->property("visible").toBool());
  QVERIFY(QMetaObject::invokeMethod(preview, "click"));
  auto received = drop.received();
  QVERIFY(received && received->hasText() &&
          received->text() == "from Windows");
  QVERIFY(!received->hasHtml() && !received->hasFormat("text/rtf"));
  QVERIFY(picture("drop-out"));
  QVERIFY(data.synchronize(ToViewer, ClipText | ClipImage, true));
  QTRY_VERIFY(host.status().rich && data.clip()["ready"].toBool());
  board.item = Clip{"Office text", "<b>Office text</b>", "{\\rtf1\\b Office text}"};
  ++board.number;
  QTRY_VERIFY(data.clip()["canDrag"].toBool());
  received = drop.received();
  QVERIFY(received && received->text() == "Office text");
  QVERIFY(drop.previewReceived(textTicket).isEmpty());
  QCOMPARE(received->html(), QString::fromStdString(board.item.html));
  QCOMPARE(received->data("text/rtf"), QByteArray::fromStdString(board.item.rtf));
  auto previous = data.clip()["received"].toInt();
  board.item = remoteImage;
  ++board.number;
  QTRY_VERIFY(data.clip()["received"].toInt() > previous);
  received = drop.received();
  QVERIFY(received && received->hasImage());
  const auto imageTicket = data.clip().value("receipt").toString();
  auto thumb = drop.previewReceived(imageTicket);
  QCOMPARE(thumb["width"].toInt(), swatch.width());
  QVERIFY(thumb["thumbnail"].toString().startsWith("data:image/png;base64,"));
  QVERIFY(qvariant_cast<QImage>(received->imageData()) == swatch);
  QVERIFY(!failed);
  QVERIFY(data.synchronize(ToHost, ClipText, false));
  QTRY_COMPARE(drop.formats(), uint32_t(ClipText));
  QVERIFY(drop.previewReceived(imageTicket).isEmpty());
  QVERIFY(!drop.received() && !submit(image));
  QVERIFY(submit(text));
  old = token();
  v.suspended = true;
  emit v.changed();
  QVERIFY(drop.offer().isEmpty() && !drop.submit(old) &&
          !drop.files({"Sample.txt"}));
  v.suspended = false;
  emit v.changed();
  QVERIFY(submit(text));
  old = token();
  QVERIFY(data.synchronize(ClipboardOff, 0, false));
  QTRY_VERIFY(drop.offer().isEmpty() && !drop.submit(old));
  QTRY_VERIFY(!host.status().mode);
  QCOMPARE(board.writes, 3);
  QVERIFY(!failed);
  qInfo() << "drop confirmed=3 revoked=blocked text=ok image=exact "
             "drag-out=verified";
}
