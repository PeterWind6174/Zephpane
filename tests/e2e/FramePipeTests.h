#pragma once
#include <QtEndian>

void ViewerTests::framePipe_data() {
  QTest::addColumn<bool>("mapped");
  QTest::newRow("pipe") << false;
  QTest::newRow("shared") << true;
}

// Read the actual packet and the recipient's read-only mapping. /bin/cat is
// just a pipe peer. No AppKit process, desktop, user data or connection.
void ViewerTests::framePipe() {
  QFETCH(bool, mapped);
  Viewer v;
  v.timer.stop();
  const auto app = QStringLiteral("frame-test");
  auto &a =
      *v.agents.emplace(app, std::make_unique<Viewer::Agent>()).first->second;
  a.app = app;
  zeph::FrameMemory reader;
  if (mapped) {
    QVERIFY(a.shared.create());
    QVERIFY(reader.receive(dup(a.shared.fd())));
    a.shared.closeDescriptor();
  }
  auto &pipe = a.process;
  pipe.start("/bin/cat");
  QVERIFY(pipe.waitForStarted());
  for (int id : {1, 2})
    v.sources[id] = {{"app", app}, {"id", id}, {"track", id + 100}};

  constexpr int width = 320, height = 180, size = width * height * 4;
  auto frame = [](quint64 track, quint8 tag) {
    return zeph::Frame{track, width, height, std::vector<uint8_t>(size, tag)};
  };
  quint32 serial = 0;
  const auto readFrame = [&](quint32 track, int tag) {
    QTRY_VERIFY(pipe.bytesAvailable() >= 4);
    const auto n = qFromBigEndian<quint32>(pipe.read(4).constData());
    QCOMPARE(n, quint32(mapped ? 17 : 17 + size));
    QTRY_VERIFY(pipe.bytesAvailable() >= n);
    const auto packet = pipe.read(n);
    QCOMPARE(packet[0], mapped ? 'M' : 'F');
    QCOMPARE(qFromBigEndian<quint32>(packet.constData() + 1), quint32(track));
    QCOMPARE(qFromBigEndian<quint32>(packet.constData() + 5), quint32(width));
    QCOMPARE(qFromBigEndian<quint32>(packet.constData() + 9), quint32(height));
    ++serial;
    QCOMPARE(qFromBigEndian<quint32>(packet.constData() + 13), serial);
    // Use the receiving agent's actual parser and also validate offsets
    // independently, so coincident writer/reader mistakes are visible.
    const auto parse = [&](const QByteArray &data) {
      return reader.picture(reinterpret_cast<const uint8_t *>(data.constData()),
                            data.size());
    };
    const auto received = parse(packet);
    QCOMPARE(received.track, track);
    QCOMPARE(received.width, quint32(width));
    QCOMPARE(received.height, quint32(height));
    QCOMPARE(received.serial, serial);
    QCOMPARE(received.length, size_t(size));
    QVERIFY(received.pixels);
    QVERIFY(QByteArrayView(reinterpret_cast<const char *>(received.pixels),
                           size) == QByteArray(size, char(tag)));
    QVERIFY(!parse(packet.first(16)).pixels);
    QVERIFY(!parse(packet.chopped(1)).pixels);
    QVERIFY(!parse(packet + 'x').pixels);
    for (int offset : {1, 5, 9, 13}) {
      auto corrupt = packet;
      qToBigEndian<quint32>(0, corrupt.data() + offset);
      QVERIFY(!parse(corrupt).pixels);
    }
    auto corrupt = packet;
    qToBigEndian<quint32>(UINT32_MAX, corrupt.data() + 5);
    qToBigEndian<quint32>(UINT32_MAX, corrupt.data() + 9);
    QVERIFY(!parse(corrupt).pixels);
    corrupt[0] = 'X';
    QVERIFY(!parse(corrupt).track);
    if (mapped) {
      zeph::FrameMemory empty;
      QVERIFY(
          !empty
               .picture(reinterpret_cast<const uint8_t *>(packet.constData()),
                        packet.size())
               .pixels);
    }
  };
  const auto ack = [&](qint64 track, qint64 seq, bool shown) {
    const QJsonObject j{{"frameRead", track},
                        {"serial", seq},
                        {"shown", shown},
                        {"windows", 2}};
    const auto data = QJsonDocument(j).toJson(QJsonDocument::Compact) + '\n';
    QCOMPARE(pipe.write(data), data.size());
    QTRY_VERIFY(pipe.canReadLine());
    v.readAgent(a);
  };
  v.frame(frame(101, 7));
  readFrame(101, 7);
  v.frame(frame(101, 8));
  v.frame(frame(101, 9));
  QVERIFY(a.busy && a.frames.size() == 1);
  if (mapped)
    QCOMPARE(reader.data()[0], 7);
  ack(102, 1, true);
  QVERIFY(a.busy && v.shown.empty());
  ack(101, 1, true);
  readFrame(101, 9);
  QCOMPARE(v.shown.value(101), 1u);
  v.frame(frame(102, 10));
  // A duplicated receipt for the same track must not release the new
  // picture or let the other window overwrite the shared slot.
  ack(101, 1, true);
  QCOMPARE(v.shown.value(101), 1u);
  QCOMPARE(a.outstanding, 101);
  ack(101, 3, true);
  QVERIFY(a.busy && a.outstanding == 101);
  if (mapped)
    QCOMPARE(reader.data()[0], 9);
  ack(101, 2, false);
  readFrame(102, 10);
  QCOMPARE(v.shown.value(101), 1u);
  v.retiredForWake.insert(102);
  ack(102, 3, true);
  QVERIFY(!a.busy && !a.displayed.contains(102));
  QCOMPARE(v.shown.value(102), 0u);
  // Unsigned track IDs must survive the round trip across a signed
  // JSON reader. The next sequence must remain non-zero after wrap.
  const qint64 high = UINT32_MAX;
  v.sources[1]["track"] = high;
  a.frameSerial = UINT32_MAX;
  serial = 0;
  v.frame(frame(high, 249));
  readFrame(high, 249);
  ack(high, 1, true);
  QCOMPARE(a.shownTrack, high);
  QCOMPARE(v.shown.value(high), 1u);
  QVERIFY(!v.shown.contains(0));
  pipe.closeWriteChannel();
  QVERIFY(pipe.waitForFinished(2000));
  QVERIFY(pipe.readAllStandardOutput().isEmpty());
  v.agents.clear();
}

// Run the real proxy, with no connection or decoder. A mapped write alone
// doesn't count. The proxy must install the frame and return its serial.
void ViewerTests::localPresentation() {
  if (qEnvironmentVariable("ZP_TEST_PRESENT") != "1")
    QSKIP("Requires an interactive Mac");
  for (const auto size : {QSize(560, 340), QSize(1920, 1080), QSize(2560, 1440)}) {
    Viewer v;
    v.timer.stop();
    const int w = size.width(), h = size.height(), track = 502;
    v.receive({{"type", "reset"}, {"epoch", 1}, {"revision", 1},
               {"mode", "fusion"}, {"device", "fixture"}});
    v.receive({{"type", "app"}, {"epoch", 1}, {"revision", 2}, {"app", "bench"},
               {"title", "Zephpane QA"}, {"launchable", true}});
    v.receive({{"type", "source"}, {"epoch", 1}, {"revision", 3},
               {"id", 1}, {"app", "bench"}, {"track", track}, {"geometry", 1},
               {"title", "Zephpane QA"}, {"dpi", 96}, {"width", w}, {"height", h}});
    QVERIFY(v.agents.contains("bench"));
    auto &agent = *v.agents.at("bench");
    QVERIFY(agent.shared.data());
    QElapsedTimer timer;
    QEventLoop loop;
    QTimer limit;
    limit.setSingleShot(true);
    connect(&limit, &QTimer::timeout, &loop, &QEventLoop::quit);
    qint64 dispatch = 0, shown = 0;
    int color = -1;
    v.dispatchProbe = [&](qint64 id, int) {
      if (id == track)
        dispatch = timer.nsecsElapsed();
    };
    v.layerProbe = [&](qint64 id, int state) {
      if (id == track) {
        shown = timer.nsecsElapsed();
        color = state;
        loop.quit();
      }
    };
    auto clear = qScopeGuard([&] { v.dispatchProbe = {}; v.layerProbe = {}; });
    QVector<double> samples;
    for (int n = 0; n < 55; ++n) {
      std::vector<uint8_t> bgra(size_t(w) * h * 4, 240);
      // Change only one sample tile, avoiding flashing the entire desktop.
      const int expected = n % 2;
      for (int y = h / 2; y < h / 2 + 8; ++y)
        for (int x = w / 4; x < w / 4 + 8; ++x) {
          auto *b = bgra.data() + 4 * (y * w + x);
          b[0] = expected ? 220 : 70;
          b[1] = expected ? 70 : 220;
          b[2] = 20;
          b[3] = 255;
        }
      dispatch = shown = 0;
      timer.start();
      v.frame({track, w, h, std::move(bgra)});
      limit.start(5000);
      loop.exec();
      limit.stop();
      QVERIFY(shown > dispatch && dispatch > 0);
      QCOMPARE(color, expected);
      if (n >= 5) {
        samples << (shown - dispatch) / 1e6;
        qInfo() << "presentation" << w << n << "write" << dispatch / 1e6
                << "proxy" << (shown - dispatch) / 1e6;
      }
      QTest::qWait(19);
    }
    std::sort(samples.begin(), samples.end());
    qInfo() << "presentation-summary" << size << "ms p50" << samples[24]
            << "p95" << samples[47] << "max" << samples.last();
  }
}
