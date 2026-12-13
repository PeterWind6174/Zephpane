#pragma once
#include <QBuffer>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>

void ViewerTests::checkDrops(Viewer &v, QQuickWindow *w, QString root,
                             QString captures, zeph::Peer &peer) {
  using namespace zeph;
  auto &drop = v.dropCenter;
  auto &data = v.dataControls;
  struct Scratch final : ClipboardDevice {
    uint64_t number = 1;
    int writes{};
    Clip item{"before"};
    uint64_t sequence() const override { return number; }
    std::optional<Clip> read(uint32_t, bool) override { return item; }
    bool write(const Clip &value, uint64_t expected) override {
      if (number != expected)
        return false;
      item = value;
      ++writes;
      ++number;
      return true;
    }
  } board;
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
  board.item = Clip{"from Windows"};
  ++board.number;
  QTRY_VERIFY(data.clip()["canDrag"].toBool());
  auto received = drop.received();
  QVERIFY(received && received->hasText() &&
          received->text() == "from Windows");
  QVERIFY(picture("drop-out"));
  board.item = remoteImage;
  ++board.number;
  QTRY_VERIFY(data.clip()["received"].toInt() >= 2);
  received = drop.received();
  QVERIFY(received && received->hasImage());
  QVERIFY(qvariant_cast<QImage>(received->imageData()) == swatch);
  QVERIFY(!failed);
  QVERIFY(data.synchronize(ToHost, ClipText, false));
  QTRY_COMPARE(drop.formats(), uint32_t(ClipText));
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
